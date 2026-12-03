#include "render_size.h"

#include <windows.h>

#include <algorithm>
#include <cstdint>

#include "vrcore/hook.h"
#include "vrcore/log.h"
#include "vrcore/memory.h"
#include "vrcore/process.h"
#include "vrcore/ue3_render_size.h"
#include "window.h"

namespace ens::render_size {
namespace {

// FWindowsViewport resize to the RHI: (NewSizeX, NewSizeY, bFullscreen, flag),
// __thiscall on the FWindowsViewport, ret 0x10. NewSizeX == 0: viewport destroyed.
using ResizeRhiFn = void(__thiscall*)(void* viewport, uint32_t sizeX, uint32_t sizeY, int fullscreen, int flag);
constexpr uint32_t kResizeRhi = 0x0158A430;
// sub esp,14h; cmp dword [GIsEditor],0 (absolute address skipped); push ebx..edi; mov [esp+10h],ecx
constexpr uint8_t kResizeRhiPrologueA[] = {0x83, 0xEC, 0x14, 0x83, 0x3D};
constexpr uint32_t kResizeRhiPrologueBOffset = 9;
constexpr uint8_t kResizeRhiPrologueB[] = {0x00, 0x53, 0x55, 0x56, 0x57, 0x89, 0x4C, 0x24, 0x10};
// FWindowsViewport: the window.
constexpr uint32_t kWindowsViewportWindow = 0x68;

// The window procedure's WM_SIZE handling (0x0158D676 -> 0x01589130,
// __thiscall on the FWindowsViewport, game thread): resizes the viewport to
// the window's client size, but only if that differs from the viewport's
// current size. Resize is the FWindowsViewport vtable's slot 1 (0x0158ACE0):
// (SizeX, SizeY, bFullscreen, PosX, PosY), PosX/PosY -1 = keep.
using SizeToClientFn = void(__thiscall*)(void* viewport);
using ResizeFn = void(__thiscall*)(void* viewport, uint32_t sizeX, uint32_t sizeY, int fullscreen, int posX,
                                   int posY);
constexpr uint32_t kSizeToClient = 0x01589130;
// sub esp,10h; push esi; mov esi,ecx; cmp dword [esi+20h],0; je +7Bh
constexpr uint8_t kSizeToClientPrologue[] = {0x83, 0xEC, 0x10, 0x56, 0x8B, 0xF1, 0x83, 0x7E, 0x20, 0x00, 0x74, 0x7B};
constexpr uint32_t kResizeSlot = 1;

// Mouse position, __thiscall on the FViewport (FWindowsViewport+0x4), client
// pixels (the window at FViewport+0x64).
constexpr uint32_t kGetMouseX = 0x01589030;
constexpr uint32_t kGetMouseY = 0x01589060;
constexpr uint32_t kGetMousePos = 0x01589090;
constexpr uint32_t kSetMouse = 0x015890D0;
constexpr uint32_t kViewportWindow = 0x64;

ResizeRhiFn g_origResizeRhi = nullptr;
SizeToClientFn g_origSizeToClient = nullptr;

template <typename T>
T ReadAt(void* base, uint32_t offset) {
  T value{};
  if (base) vrcore::mem::Read(reinterpret_cast<uintptr_t>(base) + offset, value);
  return value;
}

void __fastcall HookResizeRhi(void* viewport, void*, uint32_t sizeX, uint32_t sizeY, int fullscreen, int flag) {
  if (sizeX == 0) {  // destroyed
    vrcore::render_size::ViewportDestroyed();
  } else {
    vrcore::render_size::ViewportSize(ReadAt<HWND>(viewport, kWindowsViewportWindow), sizeX, sizeY, fullscreen != 0,
                                      sizeX, sizeY);
  }
  g_origResizeRhi(viewport, sizeX, sizeY, fullscreen, flag);
}

void __fastcall HookSizeToClient(void* viewport, void*) {
  if (vrcore::render_size::TakeForcedResize()) {
    // The configured window size, else the window's current one.
    uint32_t width = 0, height = 0;
    if (!ens::window::ConfiguredSize(width, height)) {
      HWND window = ReadAt<HWND>(viewport, kWindowsViewportWindow);
      RECT client{};
      if (window && GetClientRect(window, &client)) {
        width = static_cast<uint32_t>(std::max<LONG>(client.right, 0));
        height = static_cast<uint32_t>(std::max<LONG>(client.bottom, 0));
      }
    }
    if (width && height) {
      // Through the vtable, so the window and render size hooks see it.
      auto resize = reinterpret_cast<ResizeFn>((*reinterpret_cast<void***>(viewport))[kResizeSlot]);
      resize(viewport, width, height, 0, -1, -1);
      return;
    }
  }
  // While the render size is managed, the window's size doesn't size the
  // viewport (it always differs from it): don't resize on every WM_SIZE.
  if (vrcore::render_size::Managed()) return;
  g_origSizeToClient(viewport);
}

bool Check(uint32_t va, const uint8_t* bytes, size_t size, const char* name) {
  if (vrcore::mem::Matches(reinterpret_cast<uintptr_t>(vrcore::Exe().FromPreferredVA(va)), bytes, size)) return true;
  VR_LOG_ERROR("render size: %s doesn't match this build; window-sized rendering", name);
  return false;
}

template <typename Detour, typename Fn>
bool Hook(const char* name, uint32_t va, Detour detour, Fn* original) {
  return vrcore::hook::Install(name, vrcore::Exe().FromPreferredVA(va), reinterpret_cast<void*>(detour),
                               reinterpret_cast<void**>(original));
}

bool CheckResize() {
  return Check(kResizeRhi, kResizeRhiPrologueA, sizeof(kResizeRhiPrologueA), "viewport resize") &&
         Check(kResizeRhi + kResizeRhiPrologueBOffset, kResizeRhiPrologueB, sizeof(kResizeRhiPrologueB),
               "viewport resize") &&
         Check(kSizeToClient, kSizeToClientPrologue, sizeof(kSizeToClientPrologue), "WM_SIZE handler");
}

bool InstallResize() {
  return Hook("WM_SIZE handler", kSizeToClient, &HookSizeToClient, &g_origSizeToClient) &&
         Hook("viewport resize (RHI)", kResizeRhi, &HookResizeRhi, &g_origResizeRhi);
}

}  // namespace

void Install(bool knownBuild) {
  vrcore::render_size::Engine engine;
  engine.appName = "Enslaved VR";
  engine.getMouseX = kGetMouseX;
  engine.getMouseY = kGetMouseY;
  engine.getMousePos = kGetMousePos;
  engine.setMouse = kSetMouse;
  engine.viewportWindow = kViewportWindow;
  engine.checkResize = &CheckResize;
  engine.installResize = &InstallResize;
  vrcore::render_size::Install(knownBuild, engine);
}

}  // namespace ens::render_size
