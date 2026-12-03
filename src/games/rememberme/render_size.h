#pragma once

#include "vrcore/config.h"

// Remember Me's part of the render size (vrcore/ue3_render_size.h): the
// engine sizes everything from FViewport::UpdateViewportRHI (the window size,
// times SuperSampleCount for the scene), which is hooked to get the VR size
// instead; the mouse mapping, presentation and settings are vrcore's.
// See meta/docs/08-engine-map.md, "Render size".
namespace rm::render_size {

// DllMain: read [VR] ForceWindowed (vrcore::render_size::Configure reads the rest).
void Configure(const vrcore::Config& config);
// Game code unpacked, no viewport yet (first Direct3DCreate9, before the
// engine loads its gfx config): vrcore::render_size::Install with Remember
// Me's engine hooks, then the game window hooks.
void Install(bool knownBuild);

// Game window while VR runs, so the game's own display settings (fullscreen
// by default) don't get in the way. [VR] ForceWindowed: with RenderSize
// auto/fixed, the game starts windowed (the render size only applies to a
// window), in a window at the render aspect that fits the screen; also when a
// windowed size doesn't fit. Done in memory after the game loads its gfx
// config; when the game saves that config, it writes the player's own values
// back, not the mod's. Takes effect at the next start.
bool ForceWindowed();
void SetForceWindowed(bool on);
// [VR] ForceWindowed, and vrcore::render_size::Save.
void Save(const vrcore::Config& config);

}  // namespace rm::render_size
