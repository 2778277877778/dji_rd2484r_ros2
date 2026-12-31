#!/usr/bin/env bash
# Optional rootless ROS 2 Lyrical environment for Debian 13 using RoboStack.
#
# This does NOT install system packages and does NOT use sudo.  It fetches
# conda-forge/RoboStack binaries from prefix.dev.  RoboStack packages are
# community conda builds; they are not Debian-native ROS packages and may lag
# upstream patch releases.  See docs/installation.md for official source-build
# and official Ubuntu container alternatives.
set -euo pipefail

PREFIX="${ROBOSTACK_PREFIX:-${HOME}/ros-lyrical-env}"
MAMBA="${HOME}/.local/bin/micromamba"
MAMBA_ROOT="${MAMBA_ROOT_PREFIX:-${HOME}/.local/share/mamba}"

if ! command -v "${MAMBA}" >/dev/null 2>&1; then
  echo "micromamba not found at ${MAMBA}; install micromamba first (see docs/installation.md)." >&2
  exit 1
fi

export MAMBA_ROOT_PREFIX="${MAMBA_ROOT}"
"${MAMBA}" create -y -p "${PREFIX}" -c https://prefix.dev/robostack-lyrical -c conda-forge \
  ros-lyrical-desktop colcon-common-extensions ninja gxx_linux-64 gcc_linux-64 pytest

"${MAMBA}" run -p "${PREFIX}" python --version
"${MAMBA}" run -p "${PREFIX}" ros2 --help >/dev/null
echo "RoboStack Lyrical environment ready at ${PREFIX}"
echo "Activate with: micromamba activate \"${PREFIX}\" (after eval \"\$(micromamba shell hook --shell bash)\")"
echo "Or run one command with: micromamba run -p \"${PREFIX}\" bash -c '...'"
