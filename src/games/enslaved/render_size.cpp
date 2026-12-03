#include "render_size.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <string>

#include "vrcore/hook.h"
#include "vrcore/letterbox.h"
#include "vrcore/log.h"
#include "vrcore/memory.h"
#include "vrcore/process.h"
#include "vrcore/xr.h"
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
using MouseAxisFn = LONG(__thiscall*)(void* viewport);
using MousePosFn = void(__thiscall*)(void* viewport, POINT* out);
using SetMouseFn = void(__thiscall*)(void* viewport, LONG x, LONG y);
constexpr uint32_t kGetMouseX = 0x01589030;
constexpr uint32_t kGetMouseY = 0x01589060;
constexpr uint32_t kGetMousePos = 0x01589090;
constexpr uint32_t kSetMouse = 0x015890D0;
// sub esp,8; push esi; lea eax,[esp+4]; push eax; mov esi,ecx (then call [GetCursorPos])
constexpr uint8_t kGetMousePrologue[] = {0x83, 0xEC, 0x08, 0x56, 0x8D, 0x44, 0x24, 0x04, 0x50, 0x8B, 0xF1};
constexpr uint8_t kSetMousePrologue[] = {0x8B, 0x44, 0x24, 0x04, 0x56, 0x8B, 0xF1, 0x8B, 0x56, 0x64,
                                         0x8B, 0x4C, 0x24, 0x0C, 0x57, 0x8D, 0xBE, 0xA8, 0x04, 0x00, 0x00};
constexpr uint32_t kViewportWindow = 0x64;

enum class Mode { Window, Auto, Fixed };

Mode g_mode = Mode::Window;
std::atomic<float> g_scale{1.0f};
// The config menu's render scale: applies at the next start. Shrinking the
// viewport live leaves the engine's D3D9 backbuffer at its old size (a
// windowed UE3 backbuffer never shrinks; no device reset), with the frame in
// its top-left corner, while the compositor splits the whole backbuffer.
std::atomic<float> g_pendingScale{1.0f};
uint32_t g_fixedWidth = 0, g_fixedHeight = 0;
bool g_enabled = false;
bool g_installed = false;
bool g_vr = false;
std::atomic<bool> g_disableVSync{true};

// Headset eye size (auto): from the startup probe, or later the compositor.
std::atomic<uint32_t> g_eyeWidth{0}, g_eyeHeight{0};
// What the last resize got from us (the render size); 0 = not overridden.
std::atomic<uint32_t> g_outWidth{0}, g_outHeight{0};
std::atomic<HWND> g_window{nullptr};
std::atomic<bool> g_resizePosted{false};
// Set with the posted WM_SIZE: the handler resizes even if the sizes match.
std::atomic<bool> g_forceResize{false};

ResizeRhiFn g_origResizeRhi = nullptr;
SizeToClientFn g_origSizeToClient = nullptr;

MouseAxisFn g_origMouseX = nullptr;
MouseAxisFn g_origMouseY = nullptr;
MousePosFn g_origMousePos = nullptr;
SetMouseFn g_origSetMouse = nullptr;

// Total render size (both eyes side by side), or false if not known (yet).
bool Target(uint32_t& width, uint32_t& height) {
  switch (g_mode) {
    case Mode::Fixed:
      width = g_fixedWidth;
      height = g_fixedHeight;
      return true;
    case Mode::Auto: {
      const uint32_t ew = g_eyeWidth, eh = g_eyeHeight;
      if (!ew || !eh) return false;
      const float scale = g_scale.load();
      width = 2 * static_cast<uint32_t>(std::lround(static_cast<float>(ew) * scale));
      height = static_cast<uint32_t>(std::lround(static_cast<float>(eh) * scale));
      return width > 0 && height > 0;
    }
    case Mode::Window:
    default:
      return false;
  }
}

template <typename T>
T ReadAt(void* base, uint32_t offset) {
  T value{};
  if (base) vrcore::mem::Read(reinterpret_cast<uintptr_t>(base) + offset, value);
  return value;
}

void __fastcall HookResizeRhi(void* viewport, void*, uint32_t sizeX, uint32_t sizeY, int fullscreen, int flag) {
  if (sizeX == 0) {  // destroyed
    g_outWidth = g_outHeight = 0;
  } else {
    if (HWND window = ReadAt<HWND>(viewport, kWindowsViewportWindow)) g_window = window;
    uint32_t width = 0, height = 0;
    if (!fullscreen && Target(width, height)) {
      const bool changed = width != g_outWidth || height != g_outHeight;
      g_outWidth = width;
      g_outHeight = height;
      if (changed) {
        VR_LOG_INFO("render size: %ux%u (both eyes) instead of the %ux%u window; backbuffer scaled into the window",
                    width, height, sizeX, sizeY);
      }
      sizeX = width;
      sizeY = height;
    } else {
      if (g_outWidth) {
        VR_LOG_INFO("render size: back to the window (%ux%u%s)", sizeX, sizeY, fullscreen ? ", fullscreen" : "");
      }
      g_outWidth = g_outHeight = 0;
    }
  }
  g_origResizeRhi(viewport, sizeX, sizeY, fullscreen, flag);
}

void __fastcall HookSizeToClient(void* viewport, void*) {
  if (g_forceResize.exchange(false)) {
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
  if (g_outWidth.load() != 0) return;
  g_origSizeToClient(viewport);
}


// Mouse: the engine's cursor position is in client pixels; while the render
// size is managed it must be in backbuffer pixels (where the UI lives). The
// image fills `image` (letterboxed) within the client area.
bool Mapping(void* viewport, RECT& image, LONG& width, LONG& height) {
  width = static_cast<LONG>(g_outWidth.load());
  height = static_cast<LONG>(g_outHeight.load());
  if (width <= 0 || height <= 0) return false;
  RECT client{};
  HWND window = ReadAt<HWND>(viewport, kViewportWindow);
  if (!window || !GetClientRect(window, &client) || client.right <= 0 || client.bottom <= 0) return false;
  image = vrcore::FitRect(width, height, client.right, client.bottom);
  return image.right > image.left && image.bottom > image.top;
}

LONG ToRender(LONG v, LONG imageStart, LONG imageEnd, LONG size) {
  return static_cast<LONG>(static_cast<long long>(v - imageStart) * size / (imageEnd - imageStart));
}

LONG ToClient(LONG v, LONG imageStart, LONG imageEnd, LONG size) {
  return imageStart + static_cast<LONG>(static_cast<long long>(v) * (imageEnd - imageStart) / size);
}

LONG __fastcall HookMouseX(void* viewport, void*) {
  LONG x = g_origMouseX(viewport);
  RECT image;
  LONG w, h;
  if (Mapping(viewport, image, w, h)) x = ToRender(x, image.left, image.right, w);
  return x;
}

LONG __fastcall HookMouseY(void* viewport, void*) {
  LONG y = g_origMouseY(viewport);
  RECT image;
  LONG w, h;
  if (Mapping(viewport, image, w, h)) y = ToRender(y, image.top, image.bottom, h);
  return y;
}

void __fastcall HookMousePos(void* viewport, void*, POINT* out) {
  g_origMousePos(viewport, out);
  RECT image;
  LONG w, h;
  if (out && Mapping(viewport, image, w, h)) {
    out->x = ToRender(out->x, image.left, image.right, w);
    out->y = ToRender(out->y, image.top, image.bottom, h);
  }
}

void __fastcall HookSetMouse(void* viewport, void*, LONG x, LONG y) {
  RECT image;
  LONG w, h;
  if (Mapping(viewport, image, w, h)) {
    x = ToClient(x, image.left, image.right, w);
    y = ToClient(y, image.top, image.bottom, h);
  }
  g_origSetMouse(viewport, x, y);
}

// Makes the game resize its viewport on its own (game) thread: a WM_SIZE,
// which the hooked handler turns into a resize whatever the sizes.
void RequestResize(const char* why) {
  HWND window = g_window;
  if (!window) return;
  RECT client{};
  GetClientRect(window, &client);
  g_forceResize = true;
  if (PostMessageW(window, WM_SIZE, SIZE_RESTORED, MAKELPARAM(client.right, client.bottom))) {
    g_resizePosted = true;
    VR_LOG_INFO("render size: resizing the game's viewport (%s)", why);
  }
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

}  // namespace

void Configure(const vrcore::Config& config, bool enabled, bool vr) {
  g_enabled = enabled;
  g_vr = vr;
  g_disableVSync = config.GetBool("VR", "DisableVSync", true);
  const std::string size = config.GetString("VR", "RenderSize", "auto");
  unsigned w = 0, h = 0;
  if (size == "window") {
    g_mode = Mode::Window;
  } else if (std::sscanf(size.c_str(), "%ux%u", &w, &h) == 2 && w >= 64 && h >= 64 && w <= 16384 && h <= 16384) {
    g_mode = Mode::Fixed;
    g_fixedWidth = w & ~1u;  // two equal halves
    g_fixedHeight = h;
  } else {
    if (size != "auto") VR_LOG_WARN("[VR] RenderSize=%s not understood; using auto", size.c_str());
    g_mode = Mode::Auto;
  }
  g_scale = std::clamp(config.GetFloat("VR", "RenderScale", 1.0f), 0.25f, 2.0f);
  g_pendingScale = g_scale.load();
}

bool Managed() { return g_installed && g_outWidth.load() != 0; }

bool IsRenderSize(uint32_t width, uint32_t height) {
  return Managed() && width == g_outWidth.load() && height == g_outHeight.load();
}

void Install(bool knownBuild) {
  if (!g_enabled || g_mode == Mode::Window || g_installed) {
    if (g_enabled && g_mode == Mode::Window) VR_LOG_INFO("render size: follows the window (RenderSize=window)");
    return;
  }
  if (!knownBuild) {
    VR_LOG_WARN("render size: unknown game build; rendering at the window size");
    return;
  }
  if (!Check(kResizeRhi, kResizeRhiPrologueA, sizeof(kResizeRhiPrologueA), "viewport resize") ||
      !Check(kResizeRhi + kResizeRhiPrologueBOffset, kResizeRhiPrologueB, sizeof(kResizeRhiPrologueB),
             "viewport resize") ||
      !Check(kGetMouseX, kGetMousePrologue, sizeof(kGetMousePrologue), "GetMouseX") ||
      !Check(kGetMouseY, kGetMousePrologue, sizeof(kGetMousePrologue), "GetMouseY") ||
      !Check(kGetMousePos, kGetMousePrologue, sizeof(kGetMousePrologue), "GetMousePos") ||
      !Check(kSetMouse, kSetMousePrologue, sizeof(kSetMousePrologue), "SetMouse") ||
      !Check(kSizeToClient, kSizeToClientPrologue, sizeof(kSizeToClientPrologue), "WM_SIZE handler")) {
    return;
  }
  if (g_mode == Mode::Auto && !g_eyeWidth) {
    uint32_t ew = 0, eh = 0;
    if (vrcore::xr::Context::ProbeRecommendedEyeSize("Enslaved VR", ew, eh)) {
      g_eyeWidth = ew;
      g_eyeHeight = eh;
    } else {
      VR_LOG_WARN("render size: no headset found at startup; window size until the VR session starts");
    }
  }
  // Mouse first: once the viewport is resized, positions must be mapped.
  g_installed = Hook("GetMouseX", kGetMouseX, &HookMouseX, &g_origMouseX) &&
                Hook("GetMouseY", kGetMouseY, &HookMouseY, &g_origMouseY) &&
                Hook("GetMousePos", kGetMousePos, &HookMousePos, &g_origMousePos) &&
                Hook("SetMouse", kSetMouse, &HookSetMouse, &g_origSetMouse) &&
                Hook("WM_SIZE handler", kSizeToClient, &HookSizeToClient, &g_origSizeToClient) &&
                Hook("viewport resize (RHI)", kResizeRhi, &HookResizeRhi, &g_origResizeRhi);
  uint32_t w = 0, h = 0;
  if (!Target(w, h)) {
    VR_LOG_INFO("render size hooks %s; size not known yet", g_installed ? "installed" : "FAILED");
  } else if (g_mode == Mode::Auto) {
    VR_LOG_INFO("render size hooks %s; %ux%u (headset eyes %ux%u x RenderScale %.2f, side by side)",
                g_installed ? "installed" : "FAILED", w, h, g_eyeWidth.load(), g_eyeHeight.load(), g_scale.load());
  } else {
    VR_LOG_INFO("render size hooks %s; %ux%u (RenderSize)", g_installed ? "installed" : "FAILED", w, h);
  }
}

void AdjustPresentParameters(D3DPRESENT_PARAMETERS& params) {
  // UE3's windowed D3D9 backbuffer is the largest viewport (or window) and may
  // not shrink; the compositor and the UI redirect split it at half its
  // width, so make it exactly the render size.
  const uint32_t vw = g_outWidth, vh = g_outHeight;
  if (params.Windowed && vw && vh && (params.BackBufferWidth != vw || params.BackBufferHeight != vh)) {
    VR_LOG_INFO("render size: backbuffer %ux%u -> %ux%u (the render size)", params.BackBufferWidth,
                params.BackBufferHeight, vw, vh);
    params.BackBufferWidth = vw;
    params.BackBufferHeight = vh;
  }
  if (!g_vr || !g_disableVSync || params.PresentationInterval == D3DPRESENT_INTERVAL_IMMEDIATE) return;
  static bool logged = false;
  if (!logged) {
    logged = true;
    VR_LOG_INFO("vsync off while VR runs (game asked for present interval 0x%lx; [VR] DisableVSync)",
                static_cast<unsigned long>(params.PresentationInterval));
  }
  params.PresentationInterval = D3DPRESENT_INTERVAL_IMMEDIATE;
}

bool AutoSize() { return g_installed && g_mode == Mode::Auto; }
float RenderScale() { return g_pendingScale; }

void SetRenderScale(float scale) { g_pendingScale = std::clamp(scale, 0.25f, 2.0f); }

bool DisableVSync() { return g_disableVSync; }
void SetDisableVSync(bool on) { g_disableVSync = on; }

void Save(const vrcore::Config& config) {
  config.SetFloat("VR", "RenderScale", g_pendingScale);
  config.SetBool("VR", "DisableVSync", g_disableVSync);
}

void OnEyeSize(uint32_t eyeWidth, uint32_t eyeHeight) {
  if (!g_installed || g_mode != Mode::Auto || !eyeWidth || !eyeHeight) return;
  if (eyeWidth == g_eyeWidth && eyeHeight == g_eyeHeight) return;
  g_eyeWidth = eyeWidth;
  g_eyeHeight = eyeHeight;
  RequestResize("headset eye size now known");
}

void OnDevice(HWND window, uint32_t backbufferWidth, uint32_t backbufferHeight) {
  if (!g_installed) return;
  if (window && !g_window.load()) g_window = window;
  uint32_t w = 0, h = 0;
  // The viewport was sized without the hook (e.g. a hot-reloaded generation): once.
  if (Target(w, h) && g_outWidth == 0 && !g_resizePosted) {
    VR_LOG_INFO("render size: backbuffer %ux%u was sized before the hook", backbufferWidth, backbufferHeight);
    RequestResize("hooked after the viewport was created");
  }
}

}  // namespace ens::render_size
