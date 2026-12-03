#pragma once

// Enslaved's part of the render size (vrcore/ue3_render_size.h: the mouse
// mapping, presentation and settings are vrcore's).
//
// FWindowsViewport's resize path (Resize 0x0158ACE0) ends in 0x0158A430
// (__thiscall on the FWindowsViewport: NewSizeX, NewSizeY, bFullscreen, flag;
// ret 0x10). It sizes the D3D9 backbuffer to the largest viewport (RHI vtable
// +0x1C4) and calls FViewport::UpdateViewportRHI (0x007C4640), from which the
// engine sizes everything else: scene buffers, view rects, UI layout. With
// [VR] RenderSize set, that function gets the VR size instead of the window
// size, while the window keeps its own ([Window] Width/Height). The engine's
// mouse functions (FWindowsViewport GetMouseX/GetMouseY/GetMousePos/SetMouse,
// 0x01589030..0x015890D0) are the same code as Remember Me's. The window
// procedure's WM_SIZE handler (0x01589130) is hooked so the mod can make the
// game resize on its own thread (posted WM_SIZE), and so window size changes
// don't resize the viewport while the render size is managed.
namespace ens::render_size {

// Before the engine creates its viewport (first Direct3DCreate9; again for
// a hot-reloaded generation): vrcore::render_size::Install with Enslaved's
// engine hooks.
void Install(bool knownBuild);

}  // namespace ens::render_size
