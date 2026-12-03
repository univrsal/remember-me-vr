#pragma once

#include <windows.h>
#include <d3d9.h>

#include <cstdint>

#include "vrcore/config.h"

// The game's render size, independent of its window (as in Remember Me).
//
// FWindowsViewport's resize path (Resize 0x0158ACE0) ends in 0x0158A430
// (__thiscall on the FWindowsViewport: NewSizeX, NewSizeY, bFullscreen, flag;
// ret 0x10). It sizes the D3D9 backbuffer to the largest viewport (RHI vtable
// +0x1C4) and calls FViewport::UpdateViewportRHI (0x007C4640), from which the
// engine sizes everything else: scene buffers, view rects, UI layout. With
// [VR] RenderSize set, that function gets the VR size instead of the window
// size, while the window keeps its own ([Window] Width/Height). The backbuffer
// is presented scaled to fit the window (letterboxed), and the engine's mouse
// position is mapped between window and render pixels (FWindowsViewport
// GetMouseX/GetMouseY/GetMousePos/SetMouse, 0x01589030..0x015890D0, the same
// code as Remember Me's). The window procedure's WM_SIZE handler (0x01589130)
// is hooked so the mod can make the game resize on its own thread (posted
// WM_SIZE), and so window size changes don't resize the viewport while the
// render size is managed.
namespace ens::render_size {

// DllMain: read [VR] RenderSize / RenderScale / DisableVSync.
// `enabled`: VR on, stereo mode (render size); `vr`: VR on (vsync).
void Configure(const vrcore::Config& config, bool enabled, bool vr);
// Before the engine creates its viewport (first Direct3DCreate9; again for
// a hot-reloaded generation): hook, and for RenderSize=auto ask the headset
// for its eye size.
void Install(bool knownBuild);
// The compositor knows the headset's eye size (its session started): use it
// if the startup probe had none, and resize.
void OnEyeSize(uint32_t eyeWidth, uint32_t eyeHeight);
// After CreateDevice/Reset (and for an adopted device after a hot reload):
// re-apply the size if the viewport was sized without the hook.
void OnDevice(HWND window, uint32_t backbufferWidth, uint32_t backbufferHeight);
// The render size is decoupled from the window right now (letterbox the window).
bool Managed();
// `width` x `height` is the managed render size (the viewport's size, which
// the game sometimes resizes its window to).
bool IsRenderSize(uint32_t width, uint32_t height);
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
void Save(const vrcore::Config& config);

}  // namespace ens::render_size
