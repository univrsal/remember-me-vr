#pragma once

#include <windows.h>
#include <d3d9.h>

#include <cstdint>

#include "vrcore/config.h"

// A UE3 game's render size, independent of its window.
//
// The engine sizes everything (scene buffers, view rects, UI layout and the
// D3D9 backbuffer) from the size its viewport is resized to: the window size.
// With [VR] RenderSize set, the game's viewport resize hook asks ViewportSize
// for the VR size instead, while the window keeps its own size; the
// backbuffer is presented scaled to fit the window (letterboxed; the game's
// Game::LetterboxPresent returns Managed()), and the engine's mouse position
// is mapped between window and render pixels (UWindowsViewport GetMouseX /
// GetMouseY / GetMousePos / SetMouse, hooked here).
//
// The game provides the engine-specific part: where the viewport is resized
// (Remember Me: FViewport::UpdateViewportRHI; Enslaved: FWindowsViewport's
// resize to the RHI), passed to Install as `Engine`.
//
// [VR] RenderSize: "auto" (the headset's recommended eye size x RenderScale,
// both eyes side by side), "window" (follow the window), or WxH (both eyes).
// [VR] DisableVSync: present without waiting for the monitor while VR runs.
namespace vrcore::render_size {

struct Engine {
  const char* appName = "VR";  // for the OpenXR probe of the eye size (RenderSize=auto)
  // UWindowsViewport mouse functions, __thiscall on the FViewport, in window
  // client pixels (GetMouseX() / GetMouseY() -> LONG, GetMousePos(POINT*),
  // SetMouse(x, y)); preferred-base VAs. Their code is checked against the
  // prologues of Remember Me's and Enslaved's (identical) builds.
  uint32_t getMouseX = 0, getMouseY = 0, getMousePos = 0, setMouse = 0;
  // FViewport -> its window (HWND).
  uint32_t viewportWindow = 0x64;
  // The game's viewport resize hooks: check their code (no hooking yet), and
  // install them. Install calls installResize only once everything checked out.
  bool (*checkResize)() = nullptr;
  bool (*installResize)() = nullptr;
};

// DllMain: read [VR] RenderSize / RenderScale / DisableVSync.
// `enabled`: decouple the render size (VR on, stereo); `vr`: VR on (vsync).
void Configure(const vrcore::Config& config, bool enabled, bool vr);
// Configured to decouple the render size from the window.
bool Requested();
// Before the engine creates its viewport (first Direct3DCreate9, or
// Game::OnAttach when the code is final then; again for a hot-reloaded
// generation): checks and hooks, and for RenderSize=auto asks the headset for
// its eye size.
void Install(bool knownBuild, const Engine& engine);
bool Installed();

// From the game's viewport resize hook (game thread), for a resize to the
// window's `windowX` x `windowY` (`fullscreen`): true if the render size is
// managed, with the size to give the engine instead in `sizeX` x `sizeY`
// (the render size divided by `divisor`, rounded up, for an engine that
// multiplies by e.g. its SuperSampleCount). False: resize to the window as
// asked (`sizeX`/`sizeY` = the window size). `window`: the viewport's, if known.
bool ViewportSize(HWND window, uint32_t windowX, uint32_t windowY, bool fullscreen, uint32_t& sizeX,
                  uint32_t& sizeY, uint32_t divisor = 1);
// From the resize hook: the viewport is destroyed.
void ViewportDestroyed();
// A resize was requested through a posted WM_SIZE (RequestResize): true once,
// so the game's WM_SIZE handler can resize even if the sizes match.
bool TakeForcedResize();

// The total render size (both eyes side by side), false if not known (yet).
bool TargetSize(uint32_t& width, uint32_t& height);
// The render size is decoupled from the window right now (letterbox the window).
bool Managed();
// `width` x `height` is the managed size given to the engine (which some
// games resize their window to).
bool IsRenderSize(uint32_t width, uint32_t height);

// The compositor knows the headset's eye size (its session started): use it
// if the startup probe had none, and resize.
void OnEyeSize(uint32_t eyeWidth, uint32_t eyeHeight);
// After CreateDevice/Reset (and for an adopted device after a hot reload):
// re-apply the size if the viewport was sized without the hook.
void OnDevice(HWND window, uint32_t backbufferWidth, uint32_t backbufferHeight);
// Before CreateDevice/Reset: backbuffer = the engine viewport; DisableVSync.
void AdjustPresentParameters(D3DPRESENT_PARAMETERS& params);

// Config menu (any thread). RenderSize=auto: the render scale takes effect at
// the next start (Save first): shrinking the viewport live doesn't shrink the
// engine's backbuffer.
bool AutoSize();
float RenderScale();
void SetRenderScale(float scale);
// Takes effect at the next device creation/reset (in practice the next start).
bool DisableVSync();
void SetDisableVSync(bool on);
// [VR] RenderScale, DisableVSync.
void Save(const vrcore::Config& config);

}  // namespace vrcore::render_size
