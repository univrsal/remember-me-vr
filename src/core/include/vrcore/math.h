#pragma once

// Engine-independent math shared by the whole mod. No dependencies beyond the
// standard library, so it is host-testable.
//
// Matrix convention (matches UE3 and D3D9): row-major, used as row vectors
// (v * M), translation in the last row.

#include <cstddef>

namespace vrcore::math {

// --- Angles ----------------------------------------------------------------
constexpr float kPi = 3.14159265f;
constexpr float kTwoPi = 6.28318530718f;
constexpr float kDegToRad = kPi / 180.0f;
constexpr float kRotatorUnitsPerTurn = 65536.0f;               // UE3 FRotator components
constexpr float kUnitsToRad = kTwoPi / kRotatorUnitsPerTurn;   // rotator units -> radians
constexpr float kDegToUnits = kRotatorUnitsPerTurn / 360.0f;   // degrees -> rotator units

// --- 4x4 matrices ----------------------------------------------------------
// Double precision on purpose: view-projection inverses are ill-conditioned.
using Mat4 = double[4][4];

void Identity(Mat4 out);
// Row-major float[16] <-> Mat4.
void FromFloats(const float* in, Mat4 out);
void ToFloats(const Mat4 in, float* out);
// out = a * b. `out` may alias `a` or `b`.
void Mul(const Mat4 a, const Mat4 b, Mat4 out);
// Gauss-Jordan with partial pivoting. False (out untouched) if singular.
// `out` must not alias `m`.
bool Invert(const Mat4 m, Mat4 out);

// out = t * c on row-major float[16]s, in float precision. `out` must not alias.
void MulF(const float* t, const float* c, float* out);

}  // namespace vrcore::math
