#!/usr/bin/env bash
# Build and unit-test the colcon workspace in an already sourced ROS 2 Lyrical
# environment (RoboStack, official container, or a source build).
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "${ROOT}"

if ! command -v ros2 >/dev/null 2>&1; then
  echo "ros2 not found. Source your ROS 2 Lyrical environment first." >&2
  exit 1
fi

CMAKE_ARGS=(-DCMAKE_BUILD_TYPE=RelWithDebInfo -DBUILD_TESTING=ON)
if command -v ninja >/dev/null 2>&1; then
  CMAKE_ARGS+=(-G Ninja)
fi
colcon build --symlink-install \
  --event-handlers console_direct+ \
  --cmake-args "${CMAKE_ARGS[@]}"
# shellcheck disable=SC1091
source "${ROOT}/install/setup.bash"
colcon test --event-handlers console_direct+
colcon test-result --verbose

echo
echo "Workspace built and tested. For the live demo run:"
echo "  source ${ROOT}/install/setup.bash"
echo "  ros2 launch dji_rd2484r_bringup simulation.launch.py"
