#include "render_size.h"

#include <windows.h>

#include <algorithm>
#include <atomic>
#include <cstdio>

#include "engine.h"
#include "vrcore/hook.h"
#include "vrcore/letterbox.h"
#include "vrcore/log.h"
#include "vrcore/memory.h"
#include "vrcore/process.h"
#include "vrcore/ue3_render_size.h"

namespace rm::render_size {
namespace {

std::atomic<bool> g_forceWindowed{true};

// The window settings as the game loaded them and as the mod replaced them
// (game thread: loaded once in UGameEngine::Init, saved by the game menu).
struct WindowPatch {
  bool active = false;
  int32_t fullscreen = 0, width = 0, height = 0;                  // the mod's
  int32_t origFullscreen = 0, origWidth = 0, origHeight = 0;     // the player's
};
WindowPatch g_patch;

UpdateViewportRhiFn g_origUpdate = nullptr;
GfxSettingsFn g_origGfxLoad = nullptr;
GfxSettingsFn g_origGfxSave = nullptr;

// GSystemSettings-like gfx config's SuperSampleCount (what UpdateViewportRHI multiplies by).
uint32_t SuperSampleCount() {
  uintptr_t settings = 0;
  int32_t count = 1;
  if (!vrcore::mem::Read(reinterpret_cast<uintptr_t>(vrcore::Exe().FromPreferredVA(kGfxSettings)), settings) ||
      !settings || !vrcore::mem::Read(settings + kGfxSettingsSuperSampleCount, count)) {
    return 1;
  }
  return static_cast<uint32_t>(std::clamp(count, 1, 8));
}

HWND WindowOf(void* viewport) {
  HWND window = nullptr;
  vrcore::mem::Read(reinterpret_cast<uintptr_t>(viewport) + kViewportWindow, window);
  return window;
}

void __fastcall HookUpdateViewportRhi(void* viewport, void* /*edx*/, int destroyed, uint32_t sizeX, uint32_t sizeY,
                                      int fullscreen) {
  if (destroyed) {
    vrcore::render_size::ViewportDestroyed();
  } else {
    // The engine multiplies by SuperSampleCount itself.
    vrcore::render_size::ViewportSize(WindowOf(viewport), sizeX, sizeY, fullscreen != 0, sizeX, sizeY,
                                      SuperSampleCount());
  }
  g_origUpdate(viewport, destroyed, sizeX, sizeY, fullscreen);
}

// --- Game window (ForceWindowed) ---------------------------------------------

int32_t& SettingsField(void* settings, uint32_t offset) {
  return *reinterpret_cast<int32_t*>(static_cast<char*>(settings) + offset);
}

// A window at the render aspect taking ~3/4 of the primary monitor's work area.
void ComfortableWindow(int32_t& width, int32_t& height) {
  RECT work{0, 0, 1280, 720};
  SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
  uint32_t tw = 0, th = 0;
  if (!vrcore::render_size::TargetSize(tw, th)) {
    tw = 16;
    th = 9;
  }
  const RECT r = vrcore::FitRect(static_cast<LONG>(tw), static_cast<LONG>(th), (work.right - work.left) * 3 / 4,
                                 (work.bottom - work.top) * 3 / 4);
  width = std::max<int32_t>(320, (r.right - r.left) & ~1);
  height = std::max<int32_t>(180, r.bottom - r.top);
}

// True if a client area of `width` x `height` (plus a title bar and borders)
// fits the work area.
bool FitsScreen(int32_t width, int32_t height) {
  RECT work{0, 0, 0, 0};
  if (!SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0)) return true;
  RECT frame{0, 0, width, height};
  AdjustWindowRect(&frame, WS_OVERLAPPEDWINDOW, FALSE);
  return width > 0 && height > 0 && frame.right - frame.left <= work.right - work.left &&
         frame.bottom - frame.top <= work.bottom - work.top;
}

// After the game loaded ExampleAdriftGfxConfig.ini, before it creates its window.
void __fastcall HookGfxLoad(void* settings, void* /*edx*/) {
  g_origGfxLoad(settings);
  if (!settings || !g_forceWindowed) return;
  int32_t& fullscreen = SettingsField(settings, kGfxSettingsFullscreen);
  int32_t& width = SettingsField(settings, kGfxSettingsResWinWidth);
  int32_t& height = SettingsField(settings, kGfxSettingsResWinHeight);
  const bool wasFullscreen = fullscreen != 0;
  if (!wasFullscreen && FitsScreen(width, height)) {
    VR_LOG_INFO("game window: %dx%d windowed, as configured", width, height);
    return;
  }
  g_patch.origFullscreen = fullscreen;
  g_patch.origWidth = width;
  g_patch.origHeight = height;
  int32_t w = 0, h = 0;
  ComfortableWindow(w, h);
  fullscreen = 0;
  width = w;
  height = h;
  g_patch.fullscreen = 0;
  g_patch.width = w;
  g_patch.height = h;
  g_patch.active = true;
  char was[64] = "fullscreen";
  if (!wasFullscreen) {
    std::snprintf(was, sizeof(was), "%dx%d doesn't fit the screen", g_patch.origWidth, g_patch.origHeight);
  }
  VR_LOG_INFO("game window: %s -> %dx%d windowed (the VR render size needs a window; [VR] ForceWindowed). The "
              "game's config keeps its own values",
              was, w, h);
}

// The game saves its gfx config (at startup when it filled in sizes, or from
// its graphics menu): write the player's values where the mod's are still in place.
void __fastcall HookGfxSave(void* settings, void* /*edx*/) {
  if (!settings || !g_patch.active) {
    g_origGfxSave(settings);
    return;
  }
  int32_t& fullscreen = SettingsField(settings, kGfxSettingsFullscreen);
  int32_t& width = SettingsField(settings, kGfxSettingsResWinWidth);
  int32_t& height = SettingsField(settings, kGfxSettingsResWinHeight);
  const int32_t f = fullscreen, w = width, h = height;
  if (f == g_patch.fullscreen) fullscreen = g_patch.origFullscreen;
  if (w == g_patch.width && h == g_patch.height) {
    width = g_patch.origWidth;
    height = g_patch.origHeight;
  }
  g_origGfxSave(settings);
  fullscreen = f;
  width = w;
  height = h;
}

bool CheckPrologue(uint32_t va, const uint8_t* bytes, size_t size, const char* name) {
  if (vrcore::mem::Matches(reinterpret_cast<uintptr_t>(vrcore::Exe().FromPreferredVA(va)), bytes, size)) return true;
  VR_LOG_ERROR("render size: %s prologue doesn't match this build; window-sized rendering", name);
  return false;
}

// `detour` is the __fastcall stand-in for the __thiscall `original`.
template <typename Detour, typename Fn>
bool Hook(const char* name, uint32_t va, Detour detour, Fn* original) {
  return vrcore::hook::Install(name, vrcore::Exe().FromPreferredVA(va), reinterpret_cast<void*>(detour),
                               reinterpret_cast<void**>(original));
}

bool CheckResize() {
  return CheckPrologue(kUpdateViewportRhi, kUpdateViewportRhiPrologueA, sizeof(kUpdateViewportRhiPrologueA),
                       "UpdateViewportRHI") &&
         CheckPrologue(kUpdateViewportRhi + kUpdateViewportRhiPrologueBOffset, kUpdateViewportRhiPrologueB,
                       sizeof(kUpdateViewportRhiPrologueB), "UpdateViewportRHI");
}

bool InstallResize() { return Hook("UpdateViewportRHI", kUpdateViewportRhi, &HookUpdateViewportRhi, &g_origUpdate); }

}  // namespace

void Configure(const vrcore::Config& config) { g_forceWindowed = config.GetBool("VR", "ForceWindowed", true); }

void Install(bool knownBuild) {
  vrcore::render_size::Engine engine;
  engine.appName = "Remember Me VR";
  engine.getMouseX = kViewportGetMouseX;
  engine.getMouseY = kViewportGetMouseY;
  engine.getMousePos = kViewportGetMousePos;
  engine.setMouse = kViewportSetMouse;
  engine.viewportWindow = kViewportWindow;
  engine.checkResize = &CheckResize;
  engine.installResize = &InstallResize;
  vrcore::render_size::Install(knownBuild, engine);
  // The game window: windowed, at a size that fits (before UGameEngine::Init loads the settings).
  if (!vrcore::render_size::Installed() || !g_forceWindowed || g_origGfxLoad) return;
  const bool ok =
      CheckPrologue(kGfxSettingsLoad, kGfxSettingsLoadPrologueA, sizeof(kGfxSettingsLoadPrologueA), "gfx load") &&
      CheckPrologue(kGfxSettingsLoad + kGfxSettingsLoadPrologueBOffset, kGfxSettingsLoadPrologueB,
                    sizeof(kGfxSettingsLoadPrologueB), "gfx load") &&
      CheckPrologue(kGfxSettingsSave, kGfxSettingsSavePrologueA, sizeof(kGfxSettingsSavePrologueA), "gfx save") &&
      CheckPrologue(kGfxSettingsSave + kGfxSettingsSavePrologueBOffset, kGfxSettingsSavePrologueB,
                    sizeof(kGfxSettingsSavePrologueB), "gfx save") &&
      Hook("gfx settings save", kGfxSettingsSave, &HookGfxSave, &g_origGfxSave) &&
      Hook("gfx settings load", kGfxSettingsLoad, &HookGfxLoad, &g_origGfxLoad);
  if (!ok) VR_LOG_WARN("game window: hooks failed; the game's fullscreen/window settings apply");
}

bool ForceWindowed() { return g_forceWindowed; }
void SetForceWindowed(bool on) { g_forceWindowed = on; }

void Save(const vrcore::Config& config) {
  config.SetBool("VR", "ForceWindowed", g_forceWindowed);
  vrcore::render_size::Save(config);
}

}  // namespace rm::render_size
