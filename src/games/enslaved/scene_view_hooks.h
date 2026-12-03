#pragma once

#include "vrcore/compositor.h"
#include "vrcore/config.h"

namespace ens::scene_views {

// Hooks on the engine's per-player view setup (meta/docs/enslaved-engine-map.md):
//  - ULocalPlayer::CalcSceneView (0x00984AB0): the per-frame call from
//    UGameViewportClient::Draw can become a stereo pair; other callers
//    (temporary families) always get one full view;
//  - eventGetPlayerViewPoint (0x005D7930) inside it: the per-eye camera;
//  - FPerspectiveMatrix (0x0096A370) inside it: the per-eye projection.
//
// VR (with a compositor whose OpenXR session runs): both eyes are added to the
// same view family as the left and right halves of the viewport, each with
// the tracked eye pose (on the game camera, yaw only by default; [VR]
// WorldScale, CameraOrientation) and the eye's asymmetric FOV, and the frame
// is submitted to the compositor. Without a session the game renders mono.
//
// Side-by-side test ([Stereo] TestSideBySide, toggled with ToggleKey): both
// eyes are rendered as in VR, but with the camera shifted by EyeSeparation
// along its level right axis and the game's projection. VR takes precedence.
// In both, the right eye gets its own FSceneViewState (AllocateViewState,
// 0x00C84330).
//
// Logging ([Debug] LogSceneViews): the first calls and each new caller in
// full, then calls per caller every SceneViewSummarySeconds with one
// per-frame call sampled in full, and a per-frame call in full whenever what
// the view depends on changes (controller, camera, letterboxing, FOV,
// viewport rect, debug camera) or the test is toggled.
//
// Call Configure and Install from Game::OnAttach (no SteamStub: the code is
// final, and the engine only calls these after init).
// `compositor`: null = no VR.
void Configure(const vrcore::Config& config, vrcore::Compositor* compositor);
void Install(bool knownBuild);

// Thread-safe (called from the render-thread key poll).
void ToggleSideBySide();
// The toggle key's virtual-key code, 0 if the hooks aren't installed.
int ToggleKey();

// Live settings for the config menu (any thread).
bool Installed();
float WorldScale();  // Unreal units per metre
void SetWorldScale(float unitsPerMeter);
bool FullOrientation();  // [VR] CameraOrientation=full
void SetFullOrientation(bool full);
bool SideBySide();
void SetSideBySide(bool on);
float EyeSeparation();  // side-by-side test, Unreal units
void SetEyeSeparation(float uu);
// Writes the settings above to the INI.
void Save(const vrcore::Config& config);

}  // namespace ens::scene_views
