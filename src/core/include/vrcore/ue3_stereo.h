#pragma once

#include <atomic>

#include "vrcore/config.h"
#include "vrcore/ue3_space.h"
#include "vrcore/xr.h"

namespace vrcore::ue3 {

// Live settings of a UE3 game's stereo view setup (its CalcSceneView hooks),
// shared by the game thread (reads) and the config menu (writes):
//  - VR: [VR] WorldScale (Unreal units per metre of tracked movement) and
//    CameraOrientation ("yaw": level horizon, "full": follow the game
//    camera's pitch/roll);
//  - the flat side-by-side test: [Stereo] TestSideBySide, EyeSeparation
//    (Unreal units) and ToggleKey (F10).
class StereoSettings {
 public:
  void Configure(const vrcore::Config& config);

  float WorldScale() const { return unitsPerMeter_.load(std::memory_order_relaxed); }
  void SetWorldScale(float unitsPerMeter);  // clamped to 5..1000
  BaseOrientation Base() const { return base_.load(std::memory_order_relaxed); }
  bool FullOrientation() const { return Base() == BaseOrientation::Full; }
  void SetFullOrientation(bool full);

  bool SideBySide() const { return sideBySide_.load(std::memory_order_relaxed); }
  void SetSideBySide(bool on) { sideBySide_ = on; }
  // Returns the new state.
  bool ToggleSideBySide();
  float EyeSeparation() const { return eyeSeparation_.load(std::memory_order_relaxed); }
  void SetEyeSeparation(float units);  // clamped to 0..1000
  int ToggleKey() const { return toggleKey_; }

  // [VR] WorldScale, CameraOrientation.
  void Save(const vrcore::Config& config) const;
  // [Stereo] TestSideBySide, EyeSeparation.
  void SaveTest(const vrcore::Config& config) const;

 private:
  std::atomic<float> unitsPerMeter_{50.0f};
  std::atomic<BaseOrientation> base_{BaseOrientation::YawOnly};
  std::atomic<bool> sideBySide_{false};
  std::atomic<float> eyeSeparation_{6.4f};
  int toggleKey_ = 0x79;  // F10
};

// One eye of a stereo pair, as the view-point hook applies it.
struct EyeView {
  bool vr = false;           // the tracked eye pose (else the flat test)
  XrPosef pose{};            // VR: the eye's pose in the recentred LOCAL space
  float testOffset = 0.0f;   // flat test: shift along the camera's level right axis (Unreal units)
};

// Turns the game camera (`location`, `rotation`) into `eye`'s: VR combines it
// with the tracked pose (EyeViewPoint, with the settings' base orientation and
// world scale); the flat test strafes it along its yaw-only right axis.
void ApplyEyeView(const EyeView& eye, const StereoSettings& settings, Vec& location, Rot& rotation);

}  // namespace vrcore::ue3
