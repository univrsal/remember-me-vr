#include "vrcore/math.h"

#include <cmath>
#include <cstring>
#include <utility>

namespace vrcore::math {

void Identity(Mat4 out) {
  for (int i = 0; i < 4; ++i) {
    for (int j = 0; j < 4; ++j) out[i][j] = i == j ? 1.0 : 0.0;
  }
}

void FromFloats(const float* in, Mat4 out) {
  for (int i = 0; i < 16; ++i) out[i / 4][i % 4] = in[i];
}

void ToFloats(const Mat4 in, float* out) {
  for (int i = 0; i < 16; ++i) out[i] = static_cast<float>(in[i / 4][i % 4]);
}

void Mul(const Mat4 a, const Mat4 b, Mat4 out) {
  Mat4 r;
  for (int i = 0; i < 4; ++i) {
    for (int j = 0; j < 4; ++j) {
      double s = 0;
      for (int k = 0; k < 4; ++k) s += a[i][k] * b[k][j];
      r[i][j] = s;
    }
  }
  std::memcpy(out, r, sizeof(Mat4));
}

bool Invert(const Mat4 m, Mat4 out) {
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

void MulF(const float* t, const float* c, float* out) {
  for (int i = 0; i < 4; ++i) {
    for (int j = 0; j < 4; ++j) {
      float s = 0;
      for (int k = 0; k < 4; ++k) s += t[i * 4 + k] * c[k * 4 + j];
      out[i * 4 + j] = s;
    }
  }
}

}  // namespace vrcore::math
