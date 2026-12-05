#pragma once

#include <cstdint>

#include "vrcore/config.h"

namespace vrcore::ue3::motion_blur {

// Turns a UE3 game's motion blur off: clears GSystemSettings.bAllowMotionBlur
// (the [SystemSettings] MotionBlur value) and keeps it that way, remembering
// the game's own value to put back. Setting: [VR] DisableMotionBlur.

// `flagAddress`: bAllowMotionBlur (UBOOL) at the exe's preferred base; 0 if
// unknown (unknown game build), which leaves the game alone.
void Configure(const vrcore::Config& config, uint32_t flagAddress);
void Save(const vrcore::Config& config);

// Once per frame, after the engine has loaded its settings (it may reapply
// them, e.g. after a resolution change).
void Update();

// Hot reload: puts the game's value back (the next generation forces it off
// again if it should be).
void Restore();

// Config menu: the on/off checkbox.
void MenuControls();

}  // namespace vrcore::ue3::motion_blur
