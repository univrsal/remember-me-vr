#pragma once

#include "vrcore/config.h"

namespace ens::scene_view_probe {

// Logging-only hooks that confirm the view-setup functions found by static
// analysis (meta/docs/enslaved-engine-map.md) before stereo is built on them:
//  - ULocalPlayer::CalcSceneView (0x00984AB0): arguments, caller, views in the
//    family before/after, the returned view's State against LocalPlayer.ViewState;
//  - eventGetPlayerViewPoint (0x005D7930) inside it: the view point;
//  - FPerspectiveMatrix (0x0096A370) inside it: the projection arguments.
// The first calls and each new caller are logged in full, then a summary of
// calls per caller every few seconds, with one per-frame call sampled in full.
// A per-frame call is also logged in full whenever what the view depends on
// changes (controller, camera, letterboxing, FOV, viewport rect, debug
// camera). Nothing is changed.
//
// [Debug] LogSceneViews. Call Configure and Install from Game::OnAttach (no
// SteamStub: the code is final, and the engine only calls these after init).
void Configure(const vrcore::Config& config);
void Install(bool knownBuild);

}  // namespace ens::scene_view_probe
