#pragma once

// OpenXR quaternion/vector helpers shared by the core and the game mods.
// OpenXR space: right-handed, +X right, +Y up, -Z forward. Header-only and
// host-testable (only the OpenXR structs are used, no runtime calls).

#include <cmath>

#include <openxr/openxr.h>

namespace vrcore::xr_math {

inline XrQuaternionf Multiply(const XrQuaternionf& a, const XrQuaternionf& b) {
  return {a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y, a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x,
          a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w, a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z};
}

// Inverse of a unit quaternion.
inline XrQuaternionf Conjugate(const XrQuaternionf& q) { return {-q.x, -q.y, -q.z, q.w}; }

// Rotates `v` by the unit quaternion `q`: v' = v + 2w(q x v) + 2 q x (q x v).
inline XrVector3f Rotate(const XrQuaternionf& q, const XrVector3f& v) {
  const XrVector3f u{q.x, q.y, q.z};
  const XrVector3f t{2 * (u.y * v.z - u.z * v.y), 2 * (u.z * v.x - u.x * v.z), 2 * (u.x * v.y - u.y * v.x)};
  return {v.x + q.w * t.x + (u.y * t.z - u.z * t.y), v.y + q.w * t.y + (u.z * t.x - u.x * t.z),
          v.z + q.w * t.z + (u.x * t.y - u.y * t.x)};
}

// Rotation of `yaw` radians about +Y (counter-clockwise seen from above).
inline XrQuaternionf FromYaw(float yaw) { return {0.0f, std::sin(yaw * 0.5f), 0.0f, std::cos(yaw * 0.5f)}; }

// Heading of the forward (-Z) axis rotated by `q`, such that FromYaw(Yaw(q))
// faces the same way on the horizon. If given, `planarLength2` receives the
// squared length of the forward axis projected on the XZ plane: near 0 when
// looking straight up or down, where the heading is meaningless.
inline float Yaw(const XrQuaternionf& q, float* planarLength2 = nullptr) {
  // Forward (0,0,-1) rotated by q, x and z terms only.
  const float fx = -2.0f * (q.x * q.z + q.w * q.y);
  const float fz = -(1.0f - 2.0f * (q.x * q.x + q.y * q.y));
  if (planarLength2) *planarLength2 = fx * fx + fz * fz;
  return std::atan2(-fx, -fz);
}

}  // namespace vrcore::xr_math
