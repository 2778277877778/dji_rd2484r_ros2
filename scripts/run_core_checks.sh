#!/usr/bin/env bash
# Pure C++20 core + Python tool checks; no ROS installation required.
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
BUILD_DIR="${ROOT}/build_core"

GEN_ARGS=()
if command -v ninja >/dev/null 2>&1; then
  GEN_ARGS=(-G Ninja)
fi
cmake -S "${ROOT}/src/rd2484r_core" -B "${BUILD_DIR}" "${GEN_ARGS[@]}" \
  -DCMAKE_BUILD_TYPE=RelWithDebInfo -DBUILD_TESTING=ON
cmake --build "${BUILD_DIR}" --parallel
ctest --test-dir "${BUILD_DIR}" --output-on-failure

python3 -m pytest "${ROOT}/test/test_tools.py" -q
