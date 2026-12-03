#include "window.h"

#include <atomic>
#include <cstdint>
#include <cwchar>

#include "vrcore/hook.h"
#include "vrcore/log.h"
#include "vrcore/memory.h"
#include "vrcore/process.h"
#include "vrcore/ue3_render_size.h"

namespace ens::window {
namespace {

constexpr uint32_t kViewportResize = 0x0158ACE0;  // FWindowsViewport::Resize
// sub esp,38h; push ebx; push ebp; push esi; mov ebp,ecx; xor esi,esi; mov ebx,1
constexpr uint8_t kViewportResizePrologue[] = {0x83, 0xEC, 0x38, 0x53, 0x55, 0x56, 0x8B, 0xE9,
                                               0x33, 0xF6, 0xBB, 0x01, 0x00, 0x00, 0x00};

using Resize_t = void(__thiscall*)(void* self, uint32_t sizeX, uint32_t sizeY, uint32_t fullscreen, int32_t posX,
                                   int32_t posY);
Resize_t g_origResize = nullptr;
std::atomic<HWND> g_window{nullptr};  // the game window (from Resize / UpdateMouseLock)

// FWindowsViewport::UpdateMouseLock (vtable slot after Resize, 0x020AC120;
// __thiscall, game thread): confines the cursor to the window (ClipCursor)
// while it's in the foreground, but in a window only if a capture flag
// (+0x490) is set as well; fullscreen (FViewport vtable +0x54) always. The
// game is fullscreen-only, so it never locked in our window.
using UpdateMouseLock_t = void(__thiscall*)(void* self);
constexpr uint32_t kUpdateMouseLock = 0x01588BD0;
// sub esp,24h; push ebx..edi; mov esi,ecx; call [GetFocus] (address skipped); xor ebp,ebp; cmp eax,[esi+68h]
constexpr uint8_t kUpdateMouseLockPrologueA[] = {0x83, 0xEC, 0x24, 0x53, 0x55, 0x56, 0x57, 0x8B, 0xF1, 0xFF, 0x15};
constexpr uint32_t kUpdateMouseLockPrologueBOffset = 15;
constexpr uint8_t kUpdateMouseLockPrologueB[] = {0x33, 0xED, 0x3B, 0x46, 0x68};
constexpr uint32_t kViewportWindow = 0x68;  // FWindowsViewport: HWND
UpdateMouseLock_t g_origUpdateMouseLock = nullptr;
bool g_lockMouse = true;  // [Window] LockMouse
int g_lockLogs = 0;

// Hides the OS cursor over the game's windows (this thread), as the game's
// fullscreen path does (ShowCursor is a per-thread counter).
void HideCursor() {
  for (int i = 0; i < 64 && ShowCursor(FALSE) >= 0; ++i) {
  }
}

// As in fullscreen: the cursor is confined to the window whenever it's in the
// foreground (ClipCursor is per desktop: any thread).
void Confine(HWND window) {
  if (!window || GetForegroundWindow() != window) return;
  RECT client{};
  if (!GetClientRect(window, &client) || client.right <= 0 || client.bottom <= 0) return;
  MapWindowPoints(window, nullptr, reinterpret_cast<POINT*>(&client), 2);
  RECT current{};
  if (GetClipCursor(&current) && EqualRect(&current, &client)) return;
  ClipCursor(&client);
  if (g_lockLogs < 5) {
    ++g_lockLogs;
    VR_LOG_INFO("window: mouse confined to the window (%ld,%ld-%ld,%ld)", client.left, client.top, client.right,
                client.bottom);
  }
}

void __fastcall HookUpdateMouseLock(void* self, void*) {
  g_origUpdateMouseLock(self);
  if (!g_lockMouse) return;
  HWND window = nullptr;
  vrcore::mem::Read(reinterpret_cast<uintptr_t>(self) + kViewportWindow, window);
  if (window) g_window = window;
  Confine(window);
}

// Wine: a non-exclusive DirectInput mouse (the game's, both fullscreen and
// windowed: cooperative level 6 at 0x015882A4 / 0x0158D508) gets its motion
// from cursor movement, which stops at the window's (or screen's) edge.
// MouseWarpOverride=force makes Wine re-centre the cursor as for an exclusive
// mouse, so mouse look doesn't run out. Read when the game creates the device
// (after DllMain). Only Wine reads it.
void SetWineMouseWarp(bool force) {
  HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
  if (!ntdll || !GetProcAddress(ntdll, "wine_get_version")) return;  // not Wine
  HKEY key = nullptr;
  if (RegCreateKeyExW(HKEY_CURRENT_USER, L"Software\\Wine\\AppDefaults\\Enslaved.exe\\DirectInput", 0, nullptr, 0,
                      KEY_SET_VALUE, nullptr, &key, nullptr) != ERROR_SUCCESS) {
    VR_LOG_WARN("window: couldn't set Wine's DirectInput MouseWarpOverride");
    return;
  }
  const wchar_t* value = force ? L"force" : L"enable";  // enable = Wine's default
  RegSetValueExW(key, L"MouseWarpOverride", 0, REG_SZ, reinterpret_cast<const BYTE*>(value),
                 static_cast<DWORD>((wcslen(value) + 1) * sizeof(wchar_t)));
  RegCloseKey(key);
  VR_LOG_INFO("window: Wine DirectInput MouseWarpOverride=%ls for Enslaved.exe", value);
}

bool g_enabled = true;
uint32_t g_width = 1280;
uint32_t g_height = 720;
int g_logs = 0;

// __fastcall stand-in for the __thiscall original (edx unused).
void __fastcall HookResize(void* self, void*, uint32_t sizeX, uint32_t sizeY, uint32_t fullscreen, int32_t posX,
                           int32_t posY) {
  if (fullscreen) {
    if (g_logs < 20) {
      ++g_logs;
      VR_LOG_INFO("window: game asked for %ux%u fullscreen; %ux%u windowed instead", sizeX, sizeY, g_width, g_height);
    }
    sizeX = g_width;
    sizeY = g_height;
    fullscreen = 0;
  } else if (vrcore::render_size::IsRenderSize(sizeX, sizeY)) {
    // The game re-applies its viewport's size, which is the VR render size:
    // the window gets the configured size instead (the render size hook
    // still gives the engine the VR size).
    if (g_logs < 20) {
      ++g_logs;
      VR_LOG_INFO("window: game asked for the %ux%u render size as its window; %ux%u instead", sizeX, sizeY, g_width,
                  g_height);
    }
    sizeX = g_width;
    sizeY = g_height;
  } else if (g_logs < 20) {
    ++g_logs;
    VR_LOG_DEBUG("window: game resized to %ux%u windowed", sizeX, sizeY);
  }
  g_origResize(self, sizeX, sizeY, fullscreen, posX, posY);
  // The windowed path shows the cursor; in game it's the game's own (or none).
  if (g_lockMouse) {
    HideCursor();
    HWND window = nullptr;
    vrcore::mem::Read(reinterpret_cast<uintptr_t>(self) + kViewportWindow, window);
    if (window) g_window = window;
  }
}

}  // namespace

void Configure(const vrcore::Config& config) {
  g_enabled = config.GetBool("Window", "Windowed", true);
  g_lockMouse = config.GetBool("Window", "LockMouse", true);
  SetWineMouseWarp(g_enabled && g_lockMouse);
  const int width = config.GetInt("Window", "Width", 1280);
  const int height = config.GetInt("Window", "Height", 720);
  if (width < 320 || height < 200 || width > 16384 || height > 16384) {
    VR_LOG_WARN("[Window] %dx%d is not a usable size; using %ux%u", width, height, g_width, g_height);
    return;
  }
  g_width = static_cast<uint32_t>(width);
  g_height = static_cast<uint32_t>(height);
}

void Install(bool knownBuild) {
  if (!g_enabled || g_origResize) return;
  if (!knownBuild) {
    VR_LOG_WARN("window: unknown game build; the game's fullscreen settings apply");
    return;
  }
  void* resize = vrcore::Exe().FromPreferredVA(kViewportResize);
  if (!vrcore::mem::Matches(reinterpret_cast<uintptr_t>(resize), kViewportResizePrologue,
                            sizeof(kViewportResizePrologue))) {
    VR_LOG_ERROR("window: FWindowsViewport::Resize doesn't match this build; the game's fullscreen settings apply");
    return;
  }
  const bool ok = vrcore::hook::Install("FWindowsViewport::Resize", resize, reinterpret_cast<void*>(&HookResize),
                                        reinterpret_cast<void**>(&g_origResize));
  VR_LOG_INFO("window: %s", ok ? "fullscreen requests become a window" : "hook FAILED; fullscreen");
  if (ok) VR_LOG_INFO("window: %ux%u windowed", g_width, g_height);
  if (!ok || !g_lockMouse) return;
  void* lock = vrcore::Exe().FromPreferredVA(kUpdateMouseLock);
  if (!vrcore::mem::Matches(reinterpret_cast<uintptr_t>(lock), kUpdateMouseLockPrologueA,
                            sizeof(kUpdateMouseLockPrologueA)) ||
      !vrcore::mem::Matches(reinterpret_cast<uintptr_t>(lock) + kUpdateMouseLockPrologueBOffset,
                            kUpdateMouseLockPrologueB, sizeof(kUpdateMouseLockPrologueB))) {
    VR_LOG_ERROR("window: UpdateMouseLock doesn't match this build; the mouse isn't locked");
    return;
  }
  const bool locked = vrcore::hook::Install("FWindowsViewport::UpdateMouseLock", lock,
                                            reinterpret_cast<void*>(&HookUpdateMouseLock),
                                            reinterpret_cast<void**>(&g_origUpdateMouseLock));
  VR_LOG_INFO("window: mouse lock %s", locked ? "installed (cursor confined and hidden while focused)" : "hook FAILED");
}

bool Enabled() { return g_enabled; }
void SetEnabled(bool on) { g_enabled = on; }
uint32_t Width() { return g_width; }
uint32_t Height() { return g_height; }
void SetSize(uint32_t width, uint32_t height) {
  if (width < 320 || height < 200 || width > 16384 || height > 16384) return;
  g_width = width;
  g_height = height;
}

void Save(const vrcore::Config& config) {
  config.SetBool("Window", "Windowed", g_enabled);
  config.SetInt("Window", "Width", static_cast<int>(g_width));
  config.SetInt("Window", "Height", static_cast<int>(g_height));
}

void Tick() {
  if (g_lockMouse && g_origUpdateMouseLock) Confine(g_window.load());
}

bool ConfiguredSize(uint32_t& width, uint32_t& height) {
  if (!g_enabled || !g_origResize) return false;
  width = g_width;
  height = g_height;
  return true;
}

}  // namespace ens::window
