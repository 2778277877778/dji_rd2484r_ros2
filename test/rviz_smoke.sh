#!/usr/bin/env bash
# Headless RViz2 smoke test: the whole simulation chain + RViz2 with the
# packaged radar.rviz is launched under Xvfb, screenshotted, and checked for
# critical errors.  Requires a sourced ROS 2 workspace and Xvfb/ImageMagick.
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
ARTIFACTS="${RD2484R_ARTIFACTS:-${ROOT}/artifacts}"
mkdir -p "${ARTIFACTS}"
export ROOT ARTIFACTS
export RD2484R_DOMAIN_ID="${RD2484R_DOMAIN_ID:-$((150 + $$ % 60))}"

if [[ -n "${DISPLAY:-}" ]]; then
  RUNNER=()
else
  command -v xvfb-run >/dev/null || { echo "xvfb-run not found and DISPLAY is unset" >&2; exit 1; }
  RUNNER=(xvfb-run -a -s "-screen 0 1440x1000x24")
fi

set +e
"${RUNNER[@]}" bash -s <<'INNER'
set -euo pipefail
# shellcheck disable=SC1091
source /opt/ros/lyrical/setup.bash 2>/dev/null || true
# Non-/opt workspaces (e.g. RoboStack): trust the caller's already sourced env.
# shellcheck disable=SC1091
source "${ROOT}/install/setup.bash"
export ROS_DOMAIN_ID="${RD2484R_DOMAIN_ID}"
export LIBGL_ALWAYS_SOFTWARE=1
export QT_X11_NO_MITSHM=1
export LIBGL_ALWAYS_INDIRECT=0

ros2 launch dji_rd2484r_bringup simulation.launch.py \
  rviz:=true rate_hz:=10.0 range_max_m:=25.0 > "${ARTIFACTS}/rviz_launch.log" 2>&1 &
LP=$!
cleanup() {
  if kill -0 "${LP}" 2>/dev/null; then
    kill -INT "${LP}" 2>/dev/null || true
    for _ in $(seq 1 30); do kill -0 "${LP}" 2>/dev/null || break; sleep 0.5; done
    kill -TERM "${LP}" 2>/dev/null || true
    for _ in $(seq 1 10); do kill -0 "${LP}" 2>/dev/null || break; sleep 0.5; done
    kill -KILL "${LP}" 2>/dev/null || true
  fi
  wait "${LP}" 2>/dev/null || true
}
trap cleanup EXIT

# Give ROS nodes, Fast DDS discovery, RViz2 (Qt6+Ogre) and several marker frames time.
for i in $(seq 1 35); do
  sleep 1
  if grep -q "radar_node started" "${ARTIFACTS}/rviz_launch.log" 2>/dev/null; then
    break
  fi
done
sleep 14

if ! kill -0 "${LP}" 2>/dev/null; then
  echo "launch process exited before screenshot" >&2
  cat "${ARTIFACTS}/rviz_launch.log" >&2
  exit 2
fi

import -window root "${ARTIFACTS}/rviz_simulation.png"
sleep 1
INNER
rc=$?
set -e

if [[ ! -s "${ARTIFACTS}/rviz_simulation.png" ]]; then
  echo "RViz screenshot missing or empty" >&2
  tail -80 "${ARTIFACTS}/rviz_launch.log" >&2 || true
  exit 3
fi

# Basic image sanity: a blank root window has 1-2 colours; RViz UI + markers have many.
COLORS="$(identify -format '%k' "${ARTIFACTS}/rviz_simulation.png" 2>/dev/null || echo 0)"
echo "RViz screenshot: $(identify "${ARTIFACTS}/rviz_simulation.png" 2>/dev/null | head -1) unique_colors=${COLORS}"
if [[ "${COLORS}" -lt 100 ]]; then
  echo "RViz screenshot looks blank (unique colors=${COLORS})" >&2
  exit 4
fi

# Critical launch errors only (Xvfb/Mesa warnings are tolerated and shown for audit).
if grep -Eqi "process has died|process has died \[|Failed to load.*radar\.rviz|Could not load.*radar\.rviz|invalid rviz config|Configuration file.*does not exist|Traceback \(most recent call last\)" "${ARTIFACTS}/rviz_launch.log"; then
  echo "critical errors detected in RViz launch log:" >&2
  grep -Ein "process has died|Failed to load|Could not load|invalid rviz|does not exist|Traceback" "${ARTIFACTS}/rviz_launch.log" | head -30 >&2
  exit 5
fi
if ! grep -q "SIMULATED DATA - NOT REAL RADAR" "${ARTIFACTS}/rviz_launch.log"; then
  # Marker text is not necessarily logged by RViz, so this is informational only.
  echo "note: simulation banner is rendered in markers; not found in textual launch log"
fi
echo "RViz2 headless smoke test completed (launch exit rc=${rc})"
exit 0
