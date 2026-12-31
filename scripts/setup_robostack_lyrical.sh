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
JOBS="${MICROMAMBA_JOBS:-4}"
MAMBA="${HOME}/.local/bin/micromamba"
MAMBA_ROOT="${MAMBA_ROOT_PREFIX:-${HOME}/.local/share/mamba}"

if ! command -v "${MAMBA}" >/dev/null 2>&1; then
  echo "micromamba not found at ${MAMBA}; install micromamba first (see docs/installation.md)." >&2
  exit 1
fi

export MAMBA_ROOT_PREFIX="${MAMBA_ROOT}"
"${MAMBA}" create -y -p "${PREFIX}" -c https://prefix.dev/robostack-lyrical -c conda-forge \
  ros-lyrical-desktop

# shellcheck disable=SC1091
source "${PREFIX}/etc/conda/activate.d/activate_ros2.sh" 2>/dev/null || true
export PATH="${PREFIX}/bin:${PATH}"
"${PREFIX}/bin/python" --version
"${PREFIX}/bin/ros2" --help >/dev/null
echo "RoboStack Lyrical environment ready at ${PREFIX}"
echo "Activate with: export PATH=\"${PREFIX}/bin:\$PATH\" && source \"${PREFIX}/etc/conda/activate.d/activate_ros2.sh\""
