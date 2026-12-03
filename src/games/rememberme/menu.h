#pragma once

#include <atomic>

#include "scene_view_hooks.h"
#include "vrcore/compositor.h"
#include "vrcore/config.h"

namespace rm::menu {

// Remember Me's tabs of the in-game config menu (vrcore/menu.h: rendering,
// input, Save / Close): Camera (free camera), Visibility (hide actors,
// Sensen hints), VR, Display.

struct Targets {
  vrcore::Compositor* compositor = nullptr;   // null without VR
  SceneViewHooks* sceneViews = nullptr;
  std::atomic<bool>* disableMotionBlur = nullptr;
};

// Configures vrcore::menu with these tabs. Game::OnAttach.
void Configure(const vrcore::Config& config, const Targets& targets);

}  // namespace rm::menu
