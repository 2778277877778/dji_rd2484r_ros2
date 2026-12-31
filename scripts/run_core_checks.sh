#!/usr/bin/env bash
# Pure C++20 core + Python tool checks; no ROS installation required.
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
BUILD_DIR="${ROOT}/build_core"

cmake -S "${ROOT}/src/rd2484r_core" -B "${BUILD_DIR}" \
  -DCMAKE_BUILD_TYPE=RelWithDebInfo -DBUILD_TESTING=ON
cmake --build "${BUILD_DIR}" --parallel
ctest --test-dir "${BUILD_DIR}" --output-on-failure

python3 -m pytest "${ROOT}/test/test_tools.py" -q
