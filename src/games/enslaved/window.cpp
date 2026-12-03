#include "window.h"

#include "render_size.h"

#include <cstdint>

#include "vrcore/hook.h"
#include "vrcore/log.h"
#include "vrcore/memory.h"
#include "vrcore/process.h"

namespace ens::window {
namespace {

constexpr uint32_t kViewportResize = 0x0158ACE0;  // FWindowsViewport::Resize
// sub esp,38h; push ebx; push ebp; push esi; mov ebp,ecx; xor esi,esi; mov ebx,1
constexpr uint8_t kViewportResizePrologue[] = {0x83, 0xEC, 0x38, 0x53, 0x55, 0x56, 0x8B, 0xE9,
                                               0x33, 0xF6, 0xBB, 0x01, 0x00, 0x00, 0x00};

using Resize_t = void(__thiscall*)(void* self, uint32_t sizeX, uint32_t sizeY, uint32_t fullscreen, int32_t posX,
                                   int32_t posY);
Resize_t g_origResize = nullptr;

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
  } else if (ens::render_size::IsRenderSize(sizeX, sizeY)) {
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
}

}  // namespace

void Configure(const vrcore::Config& config) {
  g_enabled = config.GetBool("Window", "Windowed", true);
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

bool ConfiguredSize(uint32_t& width, uint32_t& height) {
  if (!g_enabled || !g_origResize) return false;
  width = g_width;
  height = g_height;
  return true;
}

}  // namespace ens::window
