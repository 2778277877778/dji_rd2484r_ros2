#!/usr/bin/env bash
# Headless RViz2 smoke test: launch the full simulation chain + RViz2 with the
# packaged radar.rviz on a private Xvfb display, capture a screenshot, and
# check the launch log for critical errors.
#
# Run in a sourced ROS 2 Lyrical workspace (or after sourcing install/setup.bash).
# Requires: Xvfb, ImageMagick `import`/`identify`, software GL libraries.
set -uo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
ARTIFACTS="${RD2484R_ARTIFACTS:-${ROOT}/artifacts}"
mkdir -p "${ARTIFACTS}"
LOG="${ARTIFACTS}/rviz_launch.log"
PNG="${ARTIFACTS}/rviz_simulation.png"
XVFB_LOG="${ARTIFACTS}/xvfb.log"
rm -f "${LOG}" "${PNG}"

LAUNCH_PID=""
XVFB_PID=""
cleanup() {
  if [[ -n "${LAUNCH_PID}" ]] && kill -0 "${LAUNCH_PID}" 2>/dev/null; then
    kill -INT -- "-${LAUNCH_PID}" 2>/dev/null || kill -INT "${LAUNCH_PID}" 2>/dev/null || true
    for _ in $(seq 1 25); do kill -0 "${LAUNCH_PID}" 2>/dev/null || break; sleep 0.4; done
    kill -TERM -- "-${LAUNCH_PID}" 2>/dev/null || kill -TERM "${LAUNCH_PID}" 2>/dev/null || true
    for _ in $(seq 1 10); do kill -0 "${LAUNCH_PID}" 2>/dev/null || break; sleep 0.3; done
    kill -KILL -- "-${LAUNCH_PID}" 2>/dev/null || kill -KILL "${LAUNCH_PID}" 2>/dev/null || true
    wait "${LAUNCH_PID}" 2>/dev/null || true
  fi
  if [[ -n "${XVFB_PID}" ]] && kill -0 "${XVFB_PID}" 2>/dev/null; then
    kill -TERM "${XVFB_PID}" 2>/dev/null || true
    wait "${XVFB_PID}" 2>/dev/null || true
  fi
}
trap cleanup EXIT

echo "[rviz_smoke] ROOT=${ROOT} ARTIFACTS=${ARTIFACTS}"

# Always use a private Xvfb so the test does not depend on a runner display.
if [[ "${RD2484R_USE_EXISTING_DISPLAY:-0}" == "1" && -n "${DISPLAY:-}" ]]; then
  echo "[rviz_smoke] using existing DISPLAY=${DISPLAY}"
else
  command -v Xvfb >/dev/null || { echo "Xvfb not found and DISPLAY is unset" >&2; exit 1; }
  DISP=":$((90 + $$ % 60))"
  export DISPLAY="${DISP}"
  Xvfb "${DISP}" -screen 0 1600x1000x24 -ac -nolisten tcp > "${XVFB_LOG}" 2>&1 &
  XVFB_PID=$!
  sleep 2
  if ! kill -0 "${XVFB_PID}" 2>/dev/null; then
    echo "Xvfb failed to start on ${DISP}" >&2
    cat "${XVFB_LOG}" >&2 || true
    exit 1
  fi
  echo "[rviz_smoke] started Xvfb on ${DISP}"
fi

# shellcheck disable=SC1091
set +u
if [[ -f /opt/ros/lyrical/setup.bash ]]; then
  source /opt/ros/lyrical/setup.bash
fi
if [[ ! -f "${ROOT}/install/setup.bash" ]]; then
  echo "Missing ${ROOT}/install/setup.bash; build the workspace first" >&2
  exit 1
fi
# shellcheck disable=SC1091
source "${ROOT}/install/setup.bash"
set -u

export ROS_DOMAIN_ID="${RD2484R_DOMAIN_ID:-$((150 + $$ % 60))}"
export LIBGL_ALWAYS_SOFTWARE=1
export QT_X11_NO_MITSHM=1
export LIBGL_ALWAYS_INDIRECT=0
export PYTHONUNBUFFERED=1

SETSID=()
if command -v setsid >/dev/null 2>&1; then
  SETSID=(setsid)
fi
"${SETSID[@]}" ros2 launch dji_rd2484r_bringup simulation.launch.py \
  rviz:=true rate_hz:=10.0 range_max_m:=25.0 > "${LOG}" 2>&1 &
LAUNCH_PID=$!
echo "[rviz_smoke] launch pid=${LAUNCH_PID} ROS_DOMAIN_ID=${ROS_DOMAIN_ID}"

for _ in $(seq 1 40); do
  sleep 1
  if grep -q "radar_node started" "${LOG}" 2>/dev/null; then
    break
  fi
done
if ! grep -q "radar_node started" "${LOG}" 2>/dev/null; then
  echo "radar_node did not start within 40s" >&2
  tail -n 100 "${LOG}" >&2 || true
  exit 2
fi
sleep 15

if ! kill -0 "${LAUNCH_PID}" 2>/dev/null; then
  echo "launch process exited before screenshot" >&2
  tail -n 120 "${LOG}" >&2 || true
  exit 2
fi
echo "[rviz_smoke] capturing root window on ${DISPLAY}"
if ! import -window root "${PNG}" 2> "${ARTIFACTS}/import.stderr"; then
  echo "ImageMagick import failed" >&2
  cat "${ARTIFACTS}/import.stderr" >&2 || true
  tail -n 120 "${LOG}" >&2 || true
  exit 2
fi
sleep 1

cleanup
trap - EXIT
LAUNCH_PID=""
XVFB_PID=""

if [[ ! -s "${PNG}" ]]; then
  echo "RViz screenshot missing or empty" >&2
  tail -n 120 "${LOG}" >&2 || true
  exit 3
fi

COLORS="$(identify -format '%k' "${PNG}" 2>/dev/null || echo 0)"
echo "[rviz_smoke] screenshot: $(identify "${PNG}" 2>/dev/null | head -n 1) unique_colors=${COLORS}"
if [[ "${COLORS}" -lt 100 ]]; then
  echo "RViz screenshot looks blank (unique colors=${COLORS})" >&2
  tail -n 120 "${LOG}" >&2 || true
  exit 4
fi

if grep -Eqi "process has died|Failed to load.*radar\.rviz|Could not load.*radar\.rviz|invalid rviz config|Configuration file.*does not exist|Traceback \(most recent call last\)" "${LOG}"; then
  echo "critical errors detected in RViz launch log:" >&2
  grep -Ein "process has died|Failed to load|Could not load|invalid rviz|does not exist|Traceback" "${LOG}" | head -n 30 >&2
  exit 5
fi
echo "[rviz_smoke] PASS: RViz2 launched, rendered on Xvfb and was captured"
exit 0
