#include "vrcore/ue3_stereo.h"

#include <algorithm>
#include <string>

#include "vrcore/math.h"

namespace vrcore::ue3 {

void StereoSettings::Configure(const vrcore::Config& config) {
  const float scale = config.GetFloat("VR", "WorldScale", WorldScale());
  if (scale >= 5.0f && scale <= 1000.0f) unitsPerMeter_ = scale;
  base_ = config.GetString("VR", "CameraOrientation", "yaw") == "full" ? BaseOrientation::Full
                                                                      : BaseOrientation::YawOnly;
  sideBySide_ = config.GetBool("Stereo", "TestSideBySide", false);
  const float separation = config.GetFloat("Stereo", "EyeSeparation", EyeSeparation());
  if (separation >= 0.0f && separation <= 1000.0f) eyeSeparation_ = separation;
  toggleKey_ = config.GetInt("Stereo", "ToggleKey", toggleKey_);
}

void StereoSettings::SetWorldScale(float unitsPerMeter) { unitsPerMeter_ = std::clamp(unitsPerMeter, 5.0f, 1000.0f); }

void StereoSettings::SetFullOrientation(bool full) {
  base_ = full ? BaseOrientation::Full : BaseOrientation::YawOnly;
}

bool StereoSettings::ToggleSideBySide() {
  const bool now = !SideBySide();
  sideBySide_ = now;
  return now;
}

void StereoSettings::SetEyeSeparation(float units) { eyeSeparation_ = std::clamp(units, 0.0f, 1000.0f); }

void StereoSettings::Save(const vrcore::Config& config) const {
  config.SetFloat("VR", "WorldScale", WorldScale());
  config.Set("VR", "CameraOrientation", FullOrientation() ? "full" : "yaw");
}

void StereoSettings::SaveTest(const vrcore::Config& config) const {
  config.SetBool("Stereo", "TestSideBySide", SideBySide());
  config.SetFloat("Stereo", "EyeSeparation", EyeSeparation());
}

void ApplyEyeView(const EyeView& eye, const StereoSettings& settings, Vec& location, Rot& rotation) {
  if (eye.vr) {
    Vec loc;
    Rot rot;
    EyeViewPoint(location, rotation, settings.Base(), eye.pose, settings.WorldScale(), loc, rot);
    location = loc;
    rotation = rot;
  } else if (eye.testOffset != 0.0f) {
    // Level strafe along the camera's right axis (yaw only).
    const Basis axes = RotatorBasis(0.0f, rotation.yaw * vrcore::math::kUnitsToRad, 0.0f);
    location.x += axes.r.x * eye.testOffset;
    location.y += axes.r.y * eye.testOffset;
  }
}

}  // namespace vrcore::ue3
