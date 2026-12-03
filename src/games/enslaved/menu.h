#pragma once

#include "vrcore/compositor.h"
#include "vrcore/config.h"

namespace ens::menu {

// Enslaved's tabs of the in-game config menu (vrcore/menu.h: rendering,
// input, Save / Close): VR, Rendering, Stereo test.

// Configures vrcore::menu with these tabs. Game::OnAttach.
// `compositor`: null without VR.
void Configure(const vrcore::Config& config, vrcore::Compositor* compositor);

}  // namespace ens::menu
