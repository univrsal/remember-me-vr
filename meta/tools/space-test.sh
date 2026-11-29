#!/usr/bin/env bash
# Builds and runs the host-side unit tests for vrcore/ue3_space and vrcore/math
# (needs a prior `cmake --preset mingw-i686-release` so the OpenXR headers are fetched).
set -euo pipefail
repo="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
deps="$repo/build/mingw-i686-release/_deps"
for t in space math; do
  g++ -std=c++20 -Wall -Wextra -DXR_NO_PROTOTYPES -I"$repo/src/core/include" -I"$deps/openxr_sdk-src/include" \
    "$repo/src/tests/${t}_test.cpp" "$repo/src/core/src/ue3/space.cpp" "$repo/src/core/src/math.cpp" \
    -o "$repo/build/${t}_test"
  "$repo/build/${t}_test"
done
