#!/usr/bin/env bash
# Record a short simulated session with rosbag2, inspect it, then play it back
# through the RViz2 viewer.  Run in a sourced workspace on a machine with ROS 2
# Lyrical, colcon-built packages, and a working display (or xvfb-run).
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
BAG_DIR="${1:-${ROOT}/bags/simulation_demo}"
if [[ -e "${BAG_DIR}" ]]; then
  echo "Refusing to overwrite existing bag dir: ${BAG_DIR}" >&2
  exit 1
fi
mkdir -p "$(dirname "${BAG_DIR}")"

cleanup() {
  if [[ -n "${SIM_PID:-}" ]] && kill -0 "${SIM_PID}" 2>/dev/null; then
    kill -INT "${SIM_PID}" 2>/dev/null || true
    wait "${SIM_PID}" 2>/dev/null || true
  fi
}
trap cleanup EXIT

ros2 launch dji_rd2484r_bringup simulation.launch.py rviz:=false > /tmp/rd2484r_demo_sim.log 2>&1 &
SIM_PID=$!
sleep 3

ros2 bag record -o "${BAG_DIR}" \
  --topics /dji_radar/status /dji_radar/detections /dji_radar/points > /tmp/rd2484r_demo_record.log 2>&1 &
REC_PID=$!
sleep 4
kill -INT "${REC_PID}" 2>/dev/null || true
wait "${REC_PID}" 2>/dev/null || true

cleanup
trap - EXIT

ros2 bag info "${BAG_DIR}"
ros2 run dji_rd2484r_tools bag_analyzer.py "${BAG_DIR}"

echo "Playing bag in RViz2. Press Ctrl-C to stop."
ros2 launch dji_rd2484r_bringup viewer.launch.py > /tmp/rd2484r_demo_viewer.log 2>&1 &
VIEW_PID=$!
sleep 2
ros2 bag play "${BAG_DIR}" --loop
# If the player is stopped with Ctrl-C, the trap below stops the viewer.
trap 'kill -INT "${VIEW_PID}" 2>/dev/null || true' EXIT INT TERM
wait "${VIEW_PID}"
