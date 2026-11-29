// Host-side test for vrcore/math and the UE3 view-correction code that was
// moved out of sensen_stereo.cpp. The "Old*" functions below are verbatim
// copies of the original implementations; the shared code must reproduce their
// output bit for bit. Run with meta/tools/space-test.sh.

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <algorithm>
#include <cstring>
#include <random>
#include <utility>

#include "vrcore/math.h"
#include "vrcore/ue3_space.h"
#include "vrcore/xr_math.h"

namespace {

int failures = 0;
void Check(bool ok, const char* what) {
  std::printf("%s  %s\n", ok ? "ok  " : "FAIL", what);
  failures += ok ? 0 : 1;
}

// ---- Verbatim originals (sensen_stereo.cpp before the move) ---------------
using Mat = double[4][4];

void OldMul(const Mat a, const Mat b, Mat out) {
  Mat r;
  for (int i = 0; i < 4; ++i) {
    for (int j = 0; j < 4; ++j) {
      double s = 0;
      for (int k = 0; k < 4; ++k) s += a[i][k] * b[k][j];
      r[i][j] = s;
    }
  }
  std::memcpy(out, r, sizeof(Mat));
}

bool OldInvert(const Mat m, Mat out) {
  double a[4][8];
  for (int i = 0; i < 4; ++i) {
    for (int j = 0; j < 4; ++j) {
      a[i][j] = m[i][j];
      a[i][j + 4] = i == j ? 1.0 : 0.0;
    }
  }
  for (int c = 0; c < 4; ++c) {
    int pivot = c;
    for (int r = c + 1; r < 4; ++r) {
      if (std::fabs(a[r][c]) > std::fabs(a[pivot][c])) pivot = r;
    }
    if (std::fabs(a[pivot][c]) < 1e-12) return false;
    if (pivot != c) {
      for (int j = 0; j < 8; ++j) std::swap(a[c][j], a[pivot][j]);
    }
    const double d = a[c][c];
    for (int j = 0; j < 8; ++j) a[c][j] /= d;
    for (int r = 0; r < 4; ++r) {
      if (r == c) continue;
      const double f = a[r][c];
      for (int j = 0; j < 8; ++j) a[r][j] -= f * a[c][j];
    }
  }
  for (int i = 0; i < 4; ++i) {
    for (int j = 0; j < 4; ++j) out[i][j] = a[i][j + 4];
  }
  return true;
}

bool OldTranslatedViewProjection(const float* viewM, const float* projM, Mat tvp, double origin[3]) {
  Mat view, rot, proj;
  for (int i = 0; i < 16; ++i) {
    view[i / 4][i % 4] = viewM[i];
    proj[i / 4][i % 4] = projM[i];
  }
  std::memcpy(rot, view, sizeof(Mat));
  rot[3][0] = rot[3][1] = rot[3][2] = 0.0;
  rot[3][3] = 1.0;
  Mat inv;
  if (!OldInvert(rot, inv)) return false;
  for (int j = 0; j < 3; ++j) {
    origin[j] = -(view[3][0] * inv[0][j] + view[3][1] * inv[1][j] + view[3][2] * inv[2][j]);
  }
  OldMul(rot, proj, tvp);
  return true;
}

bool OldCorrection(const float* fromView, const float* fromProj, const float* toView, const float* toProj,
                   float* out) {
  Mat tvpFrom, tvpTo, invFrom, shift, c;
  double oFrom[3], oTo[3];
  if (!OldTranslatedViewProjection(fromView, fromProj, tvpFrom, oFrom) ||
      !OldTranslatedViewProjection(toView, toProj, tvpTo, oTo) || !OldInvert(tvpFrom, invFrom)) {
    return false;
  }
  for (int i = 0; i < 4; ++i) {
    for (int j = 0; j < 4; ++j) shift[i][j] = i == j ? 1.0 : 0.0;
  }
  for (int j = 0; j < 3; ++j) shift[3][j] = oFrom[j] - oTo[j];
  OldMul(invFrom, shift, c);
  OldMul(c, tvpTo, c);
  for (int i = 0; i < 16; ++i) out[i] = static_cast<float>(c[i / 4][i % 4]);
  return true;
}

void OldMultiply(const float* t, const float* c, float* out) {
  for (int i = 0; i < 4; ++i) {
    for (int j = 0; j < 4; ++j) {
      float s = 0;
      for (int k = 0; k < 4; ++k) s += t[i * 4 + k] * c[k * 4 + j];
      out[i * 4 + j] = s;
    }
  }
}

// ---- Test data -----------------------------------------------------------
std::mt19937 rng(12345);
float Rand(float lo, float hi) { return std::uniform_real_distribution<float>(lo, hi)(rng); }

// A UE3-style view matrix: Translate(-origin) x rotation, row-vector convention.
void RandomView(float* v) {
  const float yaw = Rand(-3.14f, 3.14f), pitch = Rand(-1.2f, 1.2f), roll = Rand(-0.5f, 0.5f);
  const float sy = std::sin(yaw), cy = std::cos(yaw), sp = std::sin(pitch), cp = std::cos(pitch);
  const float sr = std::sin(roll), cr = std::cos(roll);
  const float f[3] = {cp * cy, cp * sy, sp};
  const float r[3] = {sr * sp * cy - cr * sy, sr * sp * sy + cr * cy, -sr * cp};
  const float u[3] = {-(cr * sp * cy + sr * sy), cy * sr - cr * sp * sy, cr * cp};
  const float o[3] = {Rand(-50000, 50000), Rand(-50000, 50000), Rand(-5000, 5000)};
  // View space: x right, y up, z forward; columns are the world axes.
  const float R[3][3] = {{r[0], u[0], f[0]}, {r[1], u[1], f[1]}, {r[2], u[2], f[2]}};
  std::memset(v, 0, 16 * sizeof(float));
  for (int i = 0; i < 3; ++i)
    for (int j = 0; j < 3; ++j) v[i * 4 + j] = R[i][j];
  for (int j = 0; j < 3; ++j) v[12 + j] = -(o[0] * R[0][j] + o[1] * R[1][j] + o[2] * R[2][j]);
  v[15] = 1;
}

// UE3 FPerspectiveMatrix layout: clip.w = z.
void RandomProj(float* p) {
  const float hx = Rand(0.5f, 1.3f), hy = Rand(0.5f, 1.3f);
  const float zn = Rand(1.0f, 20.0f);
  std::memset(p, 0, 16 * sizeof(float));
  p[0] = 1.0f / std::tan(hx);
  p[5] = 1.0f / std::tan(hy);
  p[8] = Rand(-0.3f, 0.3f);
  p[9] = Rand(-0.3f, 0.3f);
  p[10] = 0.0f;
  p[11] = 1.0f;
  p[14] = zn;
}

// ---- Verbatim quaternion originals ---------------------------------------
// space.cpp / menu.cpp:
XrVector3f OldRotate(const XrQuaternionf& q, const XrVector3f& v) {
  const XrVector3f u{q.x, q.y, q.z};
  const XrVector3f t{2 * (u.y * v.z - u.z * v.y), 2 * (u.z * v.x - u.x * v.z), 2 * (u.x * v.y - u.y * v.x)};
  return {v.x + q.w * t.x + (u.y * t.z - u.z * t.y), v.y + q.w * t.y + (u.z * t.x - u.x * t.z),
          v.z + q.w * t.z + (u.x * t.y - u.y * t.x)};
}
// xr_context.cpp:
XrQuaternionf OldMultiply(const XrQuaternionf& a, const XrQuaternionf& b) {
  return {a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y, a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x,
          a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w, a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z};
}
XrVector3f OldSandwichRotate(const XrQuaternionf& q, const XrVector3f& v) {
  const XrQuaternionf p{v.x, v.y, v.z, 0.0f};
  const XrQuaternionf conj{-q.x, -q.y, -q.z, q.w};
  const XrQuaternionf r = OldMultiply(OldMultiply(q, p), conj);
  return {r.x, r.y, r.z};
}

XrQuaternionf RandomQuat() {
  float x = Rand(-1, 1), y = Rand(-1, 1), z = Rand(-1, 1), w = Rand(-1, 1);
  const float n = std::sqrt(x * x + y * y + z * z + w * w);
  return {x / n, y / n, z / n, w / n};
}

bool SameBytes(const void* a, const void* b, size_t n) { return std::memcmp(a, b, n) == 0; }

}  // namespace

int main() {
  using namespace vrcore;

  // Angle constants must equal the literals they replace.
  Check(math::kUnitsToRad == 6.28318530718f / 65536.0f, "kUnitsToRad == old 6.28318530718f / 65536");
  Check(math::kUnitsToRad == 6.2831853f / 65536.0f, "kUnitsToRad == old 6.2831853f / 65536 (scene_view_hooks)");
  Check(math::kDegToUnits == 65536.0f / 360.0f, "kDegToUnits == old 65536 / 360");
  Check(math::kDegToRad == 3.14159265f / 180.0f, "kDegToRad == old kPi / 180");

  bool mulSame = true, mulInPlaceSame = true, invSame = true, singularSame = true, tvpSame = true,
       corrSame = true, mulFSame = true;
  for (int n = 0; n < 2000; ++n) {
    Mat a, b, oldR, newR;
    for (int i = 0; i < 16; ++i) {
      a[i / 4][i % 4] = Rand(-100, 100);
      b[i / 4][i % 4] = Rand(-100, 100);
    }
    OldMul(a, b, oldR);
    math::Mul(a, b, newR);
    mulSame = mulSame && SameBytes(oldR, newR, sizeof(Mat));

    Mat oa, na;
    std::memcpy(oa, a, sizeof(Mat));
    std::memcpy(na, a, sizeof(Mat));
    OldMul(oa, b, oa);
    math::Mul(na, b, na);
    mulInPlaceSame = mulInPlaceSame && SameBytes(oa, na, sizeof(Mat));

    Mat oi, ni;
    const bool ok1 = OldInvert(a, oi), ok2 = math::Invert(a, ni);
    invSame = invSame && ok1 == ok2 && (!ok1 || SameBytes(oi, ni, sizeof(Mat)));

    float t[16], c[16], om[16], nm[16];
    for (int i = 0; i < 16; ++i) {
      t[i] = Rand(-10, 10);
      c[i] = Rand(-10, 10);
    }
    OldMultiply(t, c, om);
    math::MulF(t, c, nm);
    mulFSame = mulFSame && SameBytes(om, nm, sizeof(om));

    float v1[16], p1[16], v2[16], p2[16], oc[16], nc[16];
    RandomView(v1);
    RandomProj(p1);
    RandomView(v2);
    RandomProj(p2);
    Mat otvp, ntvp;
    double oo[3], no[3];
    const bool t1 = OldTranslatedViewProjection(v1, p1, otvp, oo);
    const bool t2 = ue3::TranslatedViewProjection(v1, p1, ntvp, no);
    tvpSame = tvpSame && t1 == t2 && SameBytes(otvp, ntvp, sizeof(Mat)) && SameBytes(oo, no, sizeof(oo));
    const bool c1 = OldCorrection(v1, p1, v2, p2, oc);
    const bool c2 = ue3::ViewCorrection(v1, p1, v2, p2, nc);
    corrSame = corrSame && c1 == c2 && SameBytes(oc, nc, sizeof(oc));
  }
  Check(mulSame, "Mul matches the old Mul bit for bit (2000 random pairs)");
  Check(mulInPlaceSame, "Mul with out aliasing a matches the old in-place use");
  Check(invSame, "Invert matches the old Invert bit for bit");
  Check(mulFSame, "MulF matches the old float Multiply bit for bit");
  Check(tvpSame, "TranslatedViewProjection matches the old one bit for bit (random UE3 cameras)");
  Check(corrSame, "ViewCorrection matches the old Correction bit for bit (random UE3 cameras)");

  // Singular inputs behave the same (rejected, `out` untouched).
  {
    Mat z = {}, o1, n1;
    std::memset(o1, 0x5A, sizeof(o1));
    std::memset(n1, 0x5A, sizeof(n1));
    const bool a = OldInvert(z, o1), b = math::Invert(z, n1);
    singularSame = !a && !b && SameBytes(o1, n1, sizeof(Mat));
    float v[16] = {}, p[16] = {};  // zero rotation: singular
    float oc[16], nc[16];
    singularSame = singularSame && !OldCorrection(v, p, v, p, oc) && !ue3::ViewCorrection(v, p, v, p, nc);
  }
  Check(singularSame, "singular matrices rejected the same way, output untouched");

  // Sanity (independent of the old code): a camera corrected to itself is the identity,
  // and Invert really inverts.
  {
    float v[16], p[16], c[16];
    RandomView(v);
    RandomProj(p);
    bool ok = ue3::ViewCorrection(v, p, v, p, c);
    for (int i = 0; i < 16; ++i) ok = ok && std::fabs(c[i] - (i % 5 == 0 ? 1.0f : 0.0f)) < 1e-3f;
    Check(ok, "ViewCorrection of a camera onto itself is the identity");

    Mat m, inv, prod;
    for (int i = 0; i < 16; ++i) m[i / 4][i % 4] = Rand(-5, 5);
    bool inverted = math::Invert(m, inv);
    math::Mul(m, inv, prod);
    for (int i = 0; i < 16; ++i) inverted = inverted && std::fabs(prod[i / 4][i % 4] - (i % 5 == 0 ? 1.0 : 0.0)) < 1e-9;
    Check(inverted, "m x Invert(m) is the identity");
  }

  // ---- xr_math --------------------------------------------------------
  {
    bool rotSame = true, rotNear = true, multSame = true, conjSame = true, yawSame = true, yawOnlyNear = true,
         fromYawSame = true;
    for (int n = 0; n < 2000; ++n) {
      const XrQuaternionf q = RandomQuat(), r = RandomQuat();
      const XrVector3f v{Rand(-10, 10), Rand(-10, 10), Rand(-10, 10)};
      const XrVector3f a = OldRotate(q, v), b = xr_math::Rotate(q, v), c = OldSandwichRotate(q, v);
      rotSame = rotSame && SameBytes(&a, &b, sizeof(a));
      rotNear = rotNear && std::fabs(b.x - c.x) < 1e-4f && std::fabs(b.y - c.y) < 1e-4f && std::fabs(b.z - c.z) < 1e-4f;
      const XrQuaternionf m1 = OldMultiply(q, r), m2 = xr_math::Multiply(q, r);
      multSame = multSame && SameBytes(&m1, &m2, sizeof(m1));
      const XrQuaternionf inv1{-q.x, -q.y, -q.z, q.w}, inv2 = xr_math::Conjugate(q);
      conjSame = conjSame && SameBytes(&inv1, &inv2, sizeof(inv1));

      // compositor.cpp original: closed-form forward, guarded heading.
      const float fx = -2.0f * (q.x * q.z + q.w * q.y);
      const float fz = -(1.0f - 2.0f * (q.x * q.x + q.y * q.y));
      const float oldYaw = std::atan2(-fx, -fz), oldLen2 = fx * fx + fz * fz;
      float len2 = 0;
      const float newYaw = xr_math::Yaw(q, &len2);
      yawSame = yawSame && SameBytes(&oldYaw, &newYaw, sizeof(float)) && SameBytes(&oldLen2, &len2, sizeof(float));
      // xr_context.cpp original: heading from the sandwich-rotated forward.
      const XrVector3f fwd = OldSandwichRotate(q, {0.0f, 0.0f, -1.0f});
      if (oldLen2 > 1e-2f) {  // away from the straight up/down singularity, where both are noisy
        const float d = std::fabs(std::atan2(-fwd.x, -fwd.z) - newYaw);
        yawOnlyNear = yawOnlyNear && std::min(d, 6.2831853f - d) < 1e-4f;
      }
      const float yaw = Rand(-3.14f, 3.14f);
      const XrQuaternionf y1{0.0f, std::sin(yaw * 0.5f), 0.0f, std::cos(yaw * 0.5f)}, y2 = xr_math::FromYaw(yaw);
      fromYawSame = fromYawSame && SameBytes(&y1, &y2, sizeof(y1));
    }
    Check(rotSame, "xr_math::Rotate matches the space.cpp/menu.cpp Rotate bit for bit");
    Check(rotNear, "xr_math::Rotate agrees with xr_context's sandwich Rotate within 1e-4 (not bit-exact)");
    Check(multSame, "xr_math::Multiply matches the old Multiply bit for bit");
    Check(conjSame, "xr_math::Conjugate matches the inline conjugates bit for bit");
    Check(yawSame, "xr_math::Yaw matches compositor's closed-form heading bit for bit");
    Check(yawOnlyNear, "xr_math::Yaw agrees with xr_context's old heading within 1e-4 rad");
    Check(fromYawSame, "xr_math::FromYaw matches the old inline quaternion bit for bit");

    // Round trip and the straight-up guard.
    const XrQuaternionf up{-0.70710678f, 0.0f, 0.0f, 0.70710678f};  // pitch +90 deg about X
    float len2 = 1;
    xr_math::Yaw(up, &len2);
    Check(len2 < 1e-6f, "looking straight up: planarLength2 below the compositor's guard");
    bool roundTrip = true;
    for (float y = -3.0f; y <= 3.0f; y += 0.25f) roundTrip = roundTrip && std::fabs(xr_math::Yaw(xr_math::FromYaw(y)) - y) < 1e-5f;
    Check(roundTrip, "Yaw(FromYaw(y)) == y");
  }

  // ---- RotatorBasis: the inline direction math it replaces -------------
  {
    bool freeCamSame = true, lookAtSame = true, strafeSame = true;
    for (int n = 0; n < 5000; ++n) {
      const float pitch = Rand(-1.55f, 1.55f), yaw = Rand(-7.0f, 7.0f), dist = Rand(100.0f, 5000.0f);
      // free_cam.cpp: forward and level-right from pitch/yaw radians.
      const float fx = std::cos(pitch) * std::cos(yaw), fy = std::cos(pitch) * std::sin(yaw), fz = std::sin(pitch);
      const float rx = -std::sin(yaw), ry = std::cos(yaw);
      const ue3::Basis b = ue3::RotatorBasis(pitch, yaw, 0.0f);
      freeCamSame = freeCamSame && SameBytes(&fx, &b.f.x, 4) && SameBytes(&fy, &b.f.y, 4) &&
                    SameBytes(&fz, &b.f.z, 4) && SameBytes(&rx, &b.r.x, 4) && SameBytes(&ry, &b.r.y, 4);
      // scene_view_hooks.cpp look-at target offsets.
      const float ox = std::cos(pitch) * std::cos(yaw) * dist, oy = std::cos(pitch) * std::sin(yaw) * dist,
                  oz = std::sin(pitch) * dist;
      const float nx = b.f.x * dist, ny = b.f.y * dist, nz = b.f.z * dist;
      lookAtSame = lookAtSame && SameBytes(&ox, &nx, 4) && SameBytes(&oy, &ny, 4) && SameBytes(&oz, &nz, 4);
      // scene_view_hooks.cpp test-offset strafe (pitch 0).
      const float off = Rand(-50.0f, 50.0f);
      const float sx = -std::sin(yaw) * off, sy = std::cos(yaw) * off;
      const ue3::Basis lvl = ue3::RotatorBasis(0.0f, yaw, 0.0f);
      const float tx = lvl.r.x * off, ty = lvl.r.y * off;
      strafeSame = strafeSame && SameBytes(&sx, &tx, 4) && SameBytes(&sy, &ty, 4);
    }
    Check(freeCamSame, "RotatorBasis(pitch, yaw, 0) forward/right match free_cam's inline math bit for bit");
    Check(lookAtSame, "RotatorBasis forward x distance matches the look-at override's inline math bit for bit");
    Check(strafeSame, "RotatorBasis(0, yaw, 0).r x offset matches the test-offset strafe bit for bit");

    // The basis is orthonormal for any roll.
    bool ortho = true;
    for (int n = 0; n < 1000; ++n) {
      const ue3::Basis b = ue3::RotatorBasis(Rand(-1.5f, 1.5f), Rand(-7, 7), Rand(-3, 3));
      const auto dot = [](const ue3::Vec& a, const ue3::Vec& c) { return a.x * c.x + a.y * c.y + a.z * c.z; };
      ortho = ortho && std::fabs(dot(b.f, b.f) - 1) < 1e-5f && std::fabs(dot(b.r, b.r) - 1) < 1e-5f &&
              std::fabs(dot(b.u, b.u) - 1) < 1e-5f && std::fabs(dot(b.f, b.r)) < 1e-5f &&
              std::fabs(dot(b.f, b.u)) < 1e-5f && std::fabs(dot(b.r, b.u)) < 1e-5f;
    }
    Check(ortho, "RotatorBasis axes are orthonormal for any rotator");
  }

  std::printf("%s (%d failure%s)\n", failures ? "FAILED" : "PASSED", failures, failures == 1 ? "" : "s");
  return failures ? 1 : 0;
}
