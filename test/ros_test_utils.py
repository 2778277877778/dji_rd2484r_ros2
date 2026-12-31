"""Shared helpers for ROS 2 integration tests (Linux / sourced workspace only)."""

from __future__ import annotations

import os
import signal
import subprocess
import tempfile
import time
from collections import defaultdict, deque
from pathlib import Path

import rclpy
from diagnostic_msgs.msg import DiagnosticArray
from rclpy.node import Node
from rclpy.qos import DurabilityPolicy, HistoryPolicy, QoSProfile, ReliabilityPolicy
from dji_rd2484r_msgs.msg import RadarDetectionArray, RadarStatus
from sensor_msgs.msg import PointCloud2
from visualization_msgs.msg import MarkerArray

TOPICS = {
    "/dji_radar/status": RadarStatus,
    "/dji_radar/detections": RadarDetectionArray,
    "/dji_radar/points": PointCloud2,
    "/dji_radar/visualization": MarkerArray,
    "/diagnostics": DiagnosticArray,
}

PROBE_QOS = QoSProfile(
    depth=120,
    history=HistoryPolicy.KEEP_LAST,
    reliability=ReliabilityPolicy.BEST_EFFORT,
    durability=DurabilityPolicy.VOLATILE,
)


class LaunchRunner:
    """Start a ros2 launch invocation in its own process group and tear it down."""

    def __init__(self, package: str, launch_file: str, args=None, env=None, log_dir=None):
        self.package = package
        self.launch_file = launch_file
        self.args = list(args or [])
        self.env = dict(env or {})
        self.log_dir = Path(log_dir or tempfile.mkdtemp(prefix="rd2484r_it_"))
        self.log_dir.mkdir(parents=True, exist_ok=True)
        self.log_path = self.log_dir / f"{package}__{launch_file}.log"
        self.proc = None
        self._log_handle = None

    def start(self):
        self._log_handle = open(self.log_path, "w", encoding="utf-8")
        env = os.environ.copy()
        env.update(self.env)
        env["PYTHONUNBUFFERED"] = "1"
        cmd = ["ros2", "launch", self.package, self.launch_file, *self.args]
        self._log_handle.write("$ " + " ".join(cmd) + "\n")
        self._log_handle.flush()
        self.proc = subprocess.Popen(
            cmd,
            stdout=self._log_handle,
            stderr=subprocess.STDOUT,
            env=env,
            start_new_session=True,
        )
        return self

    def logs(self) -> str:
        try:
            return self.log_path.read_text(encoding="utf-8", errors="replace")
        except OSError:
            return ""

    def tail(self, lines: int = 90) -> str:
        text = self.logs()
        return "\n".join(text.splitlines()[-lines:])

    def stop(self, timeout: float = 12.0):
        if self.proc is None:
            return
        pgid = None
        try:
            pgid = os.getpgid(self.proc.pid)
        except ProcessLookupError:
            pass
        if self.proc.poll() is None and pgid is not None:
            try:
                os.killpg(pgid, signal.SIGINT)
            except ProcessLookupError:
                pass
            try:
                self.proc.wait(timeout=timeout)
            except subprocess.TimeoutExpired:
                try:
                    os.killpg(pgid, signal.SIGTERM)
                except ProcessLookupError:
                    pass
                try:
                    self.proc.wait(timeout=5.0)
                except subprocess.TimeoutExpired:
                    try:
                        os.killpg(pgid, signal.SIGKILL)
                    except ProcessLookupError:
                        pass
                    try:
                        self.proc.wait(timeout=5.0)
                    except subprocess.TimeoutExpired:
                        pass
        if self._log_handle is not None:
            self._log_handle.close()
            self._log_handle = None


class Probe:
    """A passive rclpy subscriber that keeps bounded recent messages per topic."""

    def __init__(self, name: str, topics=None, depth: int = 120):
        self.node = Node(f"{name}_{os.getpid()}")
        self._data = defaultdict(deque)
        qos = QoSProfile(
            depth=depth,
            history=HistoryPolicy.KEEP_LAST,
            reliability=ReliabilityPolicy.BEST_EFFORT,
            durability=DurabilityPolicy.VOLATILE,
        )
        for topic, msg_type in (topics or TOPICS).items():
            def callback(msg, topic=topic):
                self._data[topic].append((time.monotonic(), msg))

            self.node.create_subscription(msg_type, topic, callback, qos)

    def spin_once(self, timeout: float = 0.05):
        rclpy.spin_once(self.node, timeout_sec=timeout)

    def spin_for(self, seconds: float):
        deadline = time.monotonic() + seconds
        while time.monotonic() < deadline:
            rclpy.spin_once(self.node, timeout_sec=min(0.05, max(0.0, deadline - time.monotonic())))

    def wait_until(self, predicate, timeout: float = 15.0, spin: float = 0.05) -> bool:
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            if predicate(self):
                return True
            rclpy.spin_once(self.node, timeout_sec=spin)
        return bool(predicate(self))

    def msgs(self, topic: str):
        return [msg for _, msg in list(self._data[topic])]

    def stamped(self, topic: str):
        return list(self._data[topic])

    def latest(self, topic: str):
        items = self._data[topic]
        return items[-1][1] if items else None

    def count(self, topic: str) -> int:
        return len(self._data[topic])

    def clear(self, topic: str | None = None):
        if topic is None:
            self._data.clear()
        else:
            self._data[topic].clear()

    def destroy(self):
        try:
            self.node.destroy_node()
        except Exception:
            pass


def run_cmd(cmd, timeout: float = 30.0, env=None):
    full_env = os.environ.copy()
    full_env.update(env or {})
    return subprocess.run(
        cmd,
        stdout=subprocess.PIPE,
        stderr=subprocess.STDOUT,
        text=True,
        timeout=timeout,
        env=full_env,
    )


def run_with_sigint(cmd, duration_s: float, env=None, log_path=None):
    """Run a command for duration_s then send SIGINT to its process group."""
    full_env = os.environ.copy()
    full_env.update(env or {})
    full_env["PYTHONUNBUFFERED"] = "1"
    log_path = Path(log_path) if log_path else Path(tempfile.mkdtemp(prefix="rd2484r_cmd_")) / "cmd.log"
    log_path.parent.mkdir(parents=True, exist_ok=True)
    with open(log_path, "w", encoding="utf-8") as handle:
        handle.write("$ " + " ".join(cmd) + "\n")
        handle.flush()
        proc = subprocess.Popen(
            cmd,
            stdout=handle,
            stderr=subprocess.STDOUT,
            text=True,
            env=full_env,
            start_new_session=True,
        )
        pgid = os.getpgid(proc.pid)
        time.sleep(duration_s)
        try:
            os.killpg(pgid, signal.SIGINT)
        except ProcessLookupError:
            pass
        try:
            proc.wait(timeout=20.0)
        except subprocess.TimeoutExpired:
            try:
                os.killpg(pgid, signal.SIGTERM)
            except ProcessLookupError:
                pass
            try:
                proc.wait(timeout=8.0)
            except subprocess.TimeoutExpired:
                try:
                    os.killpg(pgid, signal.SIGKILL)
                except ProcessLookupError:
                    pass
                proc.wait(timeout=5.0)
    return proc.returncode, log_path.read_text(encoding="utf-8", errors="replace")


def markers_by_namespace(marker_array):
    result = defaultdict(list)
    for marker in marker_array.markers:
        result[marker.ns].append(marker)
    return result


def diag_level(status) -> int:
    """DiagnosticStatus.level is uint8 (bytes in Python) on some RMW bindings."""
    level = status.level
    if isinstance(level, (bytes, bytearray)):
        return int(level[0]) if level else 0
    return int(level)
