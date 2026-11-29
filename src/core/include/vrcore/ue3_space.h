#pragma once

// Conversions between OpenXR tracking space and UE3 world/view conventions.
//
// OpenXR: right-handed, metres, +X right, +Y up, -Z forward.
// UE3:    left-handed, Unreal units, +X forward, +Y right, +Z up; FRotator in
//         65536ths of a turn (pitch up positive, yaw toward +Y positive).
// UE3 view space (projection input): x right, y up, z forward; matrices are
// row-major and used as row vectors (v * M).

#include <cstdint>

#include <openxr/openxr.h>  // XrPosef/XrFovf only; keeps this host-testable

namespace vrcore::ue3 {

struct Vec {
  float x = 0, y = 0, z = 0;
};
struct Rot {
  int32_t pitch = 0, yaw = 0, roll = 0;
};

// Axes of a UE3 rotation in world space (UE3 FRotationMatrix: x forward, y right, z up).
struct Basis {
  Vec f, r, u;  // forward, right, up
};

// Basis for a rotator given in radians (pitch up positive, yaw toward +Y
// positive, roll right side down positive). Convert FRotator units with
// vrcore::math::kUnitsToRad.
Basis RotatorBasis(float pitch, float yaw, float roll);

enum class BaseOrientation {
  YawOnly,  // keep the horizon level: game camera pitch/roll ignored (default, comfortable)
  Full,     // follow the game camera's full orientation
};

// Eye camera = game camera (location + orientation, reduced per `base`)
// combined with the tracked eye pose (relative to the recentred LOCAL space).
// `unitsPerMeter` scales tracked positions into Unreal units.
void EyeViewPoint(const Vec& baseLocation, const Rot& baseRotation, BaseOrientation base, const XrPosef& eye,
                  float unitsPerMeter, Vec& outLocation, Rot& outRotation);

// Overwrites the x/y terms of a UE3 FPerspectiveMatrix (16 floats, row-major)
// with the asymmetric frustum `fov`, keeping its depth terms.
void ApplyAsymmetricFov(float* matrix, const XrFovf& fov);

// Translated view-projection (camera at the origin: rotation-only view x
// projection) and the view origin, from a UE3 view matrix (Translate(-origin)
// x R) and projection (both row-major float[16]). False if the rotation part
// is singular.
bool TranslatedViewProjection(const float* view, const float* proj, double outTvp[4][4], double outOrigin[3]);

// Row-major float[16] correction that maps a clip-space position under the
// `from` camera to the same world point under the `to` camera:
//   C = inverse(TVP_from) x Translate(origin_from - origin_to) x TVP_to
// False if either camera is singular.
bool ViewCorrection(const float* fromView, const float* fromProj, const float* toView, const float* toProj,
                    float* out);

}  // namespace vrcore::ue3
