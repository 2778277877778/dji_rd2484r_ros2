"""ROS 2 Lyrical integration tests for the RD2484R research pipeline.

These tests run real nodes/processes through `ros2 launch`, observe the public
topics with an rclpy probe, and assert on message content.  They require a
sourced colcon workspace and Linux (CI: official Lyrical desktop-full image).
"""

from __future__ import annotations

import math
import os
import re
import struct
import time
from pathlib import Path

import pytest

# Keep the DDS domain isolated before rclpy initialises.
os.environ.setdefault("ROS_DOMAIN_ID", str(40 + os.getpid() % 100))
os.environ.setdefault("PYTHONUNBUFFERED", "1")

rclpy = pytest.importorskip("rclpy")
from rclpy.node import Node  # noqa: E402

from ros_test_utils import (  # noqa: E402
    LaunchRunner,
    Probe,
    diag_level,
    markers_by_namespace,
    run_cmd,
)

SIM_ARGS = ["rviz:=false", "rate_hz:=10.0", "seed:=2484", "range_max_m:=25.0"]
DETECTIONS = "/dji_radar/detections"
STATUS = "/dji_radar/status"
POINTS = "/dji_radar/points"
VIZ = "/dji_radar/visualization"
DIAGS = "/diagnostics"


@pytest.fixture(scope="module", autouse=True)
def ros_context():
    rclpy.init()
    yield
    rclpy.shutdown()


def fail_with_logs(message: str, runner: LaunchRunner, probe: Probe) -> None:
    stats = {
        topic: probe.count(topic)
        for topic in (DETECTIONS, STATUS, POINTS, VIZ, DIAGS)
    }
    raise AssertionError(
        f"{message}\nprobe message counts: {stats}\n--- launch log tail ---\n{runner.tail(100)}"
    )


def wait_msgs(probe, predicate, timeout, message, runner):
    if not probe.wait_until(predicate, timeout=timeout):
        fail_with_logs(message, runner, probe)


def latest_status(probe):
    return probe.latest(STATUS)


def test_simulation_pipeline_topics_markers_cloud_params_diagnostics():
    runner = LaunchRunner("dji_rd2484r_bringup", "simulation.launch.py", SIM_ARGS)
    probe = Probe("sim_probe")
    try:
        runner.start()
        wait_msgs(
            probe,
            lambda p: p.count(STATUS) >= 4 and p.count(DETECTIONS) >= 4
            and p.count(POINTS) >= 2 and p.count(VIZ) >= 3 and p.count(DIAGS) >= 1,
            20.0,
            "simulation pipeline did not publish all topics",
            runner,
        )
        probe.spin_for(0.4)

        # ---- status ----
        statuses = probe.msgs(STATUS)
        latest = statuses[-1]
        assert latest.connected and latest.data_valid, latest.status_message
        assert latest.source_kind == 1 and latest.simulated
        assert latest.packet_count >= 4
        assert latest.rejected_packets == 0 and latest.dropped_packets == 0
        assert latest.azimuth_bin_count == 360
        assert latest.observed_azimuth_bins == 360, latest.observed_azimuth_bins
        assert "SIMULATED DATA - NOT REAL RADAR" in latest.status_message
        assert latest.data_age_ms < 1500
        assert latest.has_rate and 4.0 <= latest.measured_rate_hz <= 15.0, latest.measured_rate_hz
        assert any("SIMULATED DATA - NOT REAL RADAR" in s.status_message for s in statuses)

        # ---- detections ----
        arrays = probe.msgs(DETECTIONS)
        valid_arrays = [a for a in arrays if len(a.detections) > 0]
        assert valid_arrays, "no non-empty detection arrays"
        arr = valid_arrays[-1]
        assert arr.simulated and arr.source_kind == 1
        assert len(arr.detections) >= 400, len(arr.detections)
        # status and array can be from adjacent frames; both should be plausible.
        assert latest.last_frame_points >= 400
        labels_seen = set()
        label0 = []
        for d in arr.detections:
            labels_seen.add(int(d.label))
            assert d.has_cartesian
            assert all(math.isfinite(v) for v in (d.range, d.azimuth, d.elevation, d.x, d.y, d.z))
            assert -math.pi - 1e-6 <= d.azimuth < math.pi + 1e-6
            assert -math.pi / 2 - 1e-6 <= d.elevation <= math.pi / 2 + 1e-6
            ex = d.range * math.cos(d.elevation) * math.cos(d.azimuth)
            ey = d.range * math.cos(d.elevation) * math.sin(d.azimuth)
            ez = d.range * math.sin(d.elevation)
            assert abs(ex - d.x) < 2e-3 and abs(ey - d.y) < 2e-3 and abs(ez - d.z) < 2e-3
            assert d.simulated
            if d.label == 0:
                label0.append(d)
                assert not d.label_known
                assert not d.has_confidence and math.isnan(d.confidence)
                assert not d.has_intensity and math.isnan(d.intensity)
            else:
                assert d.label_known and 1 <= d.label <= 3
                assert d.has_confidence and 0.0 <= d.confidence <= 1.0
                assert d.has_intensity and math.isfinite(d.intensity)
        assert labels_seen == {0, 1, 2, 3}, labels_seen
        assert label0, "expected some unclassified synthetic points"
        # Every 1-degree azimuth bin is hit by the synthetic ground ring.
        bins = {
            min(359, int(math.floor(((float(d.azimuth) + 2 * math.pi) % (2 * math.pi))
                                    / (2 * math.pi) * 360.0)))
            for d in arr.detections
        }
        assert len(bins) == 360, len(bins)
        # consecutive arrays have increasing source_seq (allowing for subscription discovery)
        seqs = [a.source_seq for a in valid_arrays]
        assert all(b > a for a, b in zip(seqs, seqs[1:])), seqs

        # ---- markers ----
        viz_msgs = probe.msgs(VIZ)
        markers = viz_msgs[-1].markers
        assert markers and markers[0].action == 3, "MarkerArray must start with DELETEALL"
        by_ns = markers_by_namespace(viz_msgs[-1])
        assert all(m.header.frame_id == "rd2484r_link" for m in markers)
        geo = [m for m in by_ns["radar_geometry"] if m.action == 0]
        assert any(m.type == 4 for m in geo), "expected a LINE_STRIP range ring"
        assert any(m.type == 5 for m in geo), "expected LINE_LIST spokes"
        assert len(by_ns["range_labels"]) >= 2
        assert len(by_ns["azimuth_labels"]) == 12
        det_markers = {m.id: m for m in by_ns["detections"] if m.action == 0}
        assert set(det_markers) == {0, 1, 2, 3}, set(det_markers)
        for m in det_markers.values():
            assert m.type == 7, "SPHERE_LIST"
            assert len(m.points) == len(m.colors) > 0
        assert len(det_markers[1].points) == 360
        assert len(det_markers[2].points) == 24
        assert len(det_markers[3].points) == 48
        # different base colors per class
        colors = {k: (m.colors[0].r, m.colors[0].g, m.colors[0].b)
                  for k, m in det_markers.items()}
        assert len(set(colors.values())) == 4, colors
        assert 1 <= len(by_ns["detection_labels"]) <= 12
        assert all(re.search(r"R\s+[0-9.]+m\s+A\s+-?[0-9.]+deg", m.text) for m in by_ns["detection_labels"])
        assert not [m for m in by_ns.get("no_data", []) if m.action == 0], "sim full circle has no gaps"
        assert not [m for m in by_ns.get("no_data_labels", []) if m.action == 0]
        status_marker = [m for m in by_ns["status_text"] if m.action == 0][0]
        text = status_marker.text
        assert "SIMULATED DATA - NOT REAL RADAR" in text
        assert "configured range_max_m=25" in text
        assert "data_valid true" in text and "connected true" in text
        assert "UNCLASSIFIED cyan" in by_ns["legend_text"][0].text
        assert "\n" in text and "coverage 360/360" in text

        # ---- point cloud ----
        clouds = probe.msgs(POINTS)
        cloud = clouds[-1]
        assert cloud.header.frame_id == "rd2484r_link"
        assert [f.name for f in cloud.fields] == ["x", "y", "z", "intensity"]
        assert cloud.width >= 400 and cloud.height == 1 and cloud.point_step == 16
        assert cloud.row_step == cloud.width * cloud.point_step
        assert len(cloud.data) == cloud.row_step * cloud.height
        x0, y0, z0, i0 = struct.unpack_from("<ffff", bytes(cloud.data), 0)
        assert math.isfinite(x0) and math.isfinite(y0) and math.isfinite(z0)
        assert abs(x0) < 100 and abs(y0) < 100 and abs(z0) < 20

        # ---- diagnostics ----
        diag_arrays = probe.msgs(DIAGS)
        assert any(
            any(diag_level(s) == 0 and "dji_rd2484r" in s.name for s in arr.status)
            for arr in diag_arrays
        ), [([(s.name, diag_level(s), s.message) for s in a.status]) for a in diag_arrays[-5:]]

        # ---- dynamic range adjustment ----
        from rcl_interfaces.msg import Parameter, ParameterType, ParameterValue
        from rcl_interfaces.srv import SetParameters

        client = probe.node.create_client(SetParameters, "/marker_publisher/set_parameters")
        assert client.wait_for_service(timeout_sec=5.0), "marker_publisher parameter service unavailable"

        def call_set_range(value: float):
            pv = ParameterValue()
            pv.type = ParameterType.PARAMETER_DOUBLE
            pv.double_value = value
            request = SetParameters.Request()
            request.parameters = [Parameter(name="range_max_m", value=pv)]
            future = client.call_async(request)
            deadline = time.monotonic() + 6.0
            while not future.done() and time.monotonic() < deadline:
                probe.spin_once(0.05)
            assert future.done(), "SetParameters service did not answer"
            response = future.result()
            assert response is not None and len(response.results) == 1
            return response.results[0]

        before = probe.count(VIZ)
        good = call_set_range(40.0)
        assert good.successful, good.reason
        wait_msgs(
            probe,
            lambda p: any(
                "configured range_max_m=40" in m.text
                for v in list(p._data[VIZ])[before:] for m in v[1].markers
                if m.ns == "status_text" and m.action == 0
            ),
            8.0,
            "dynamic range_max_m change was not rendered",
            runner,
        )
        # Invalid value is rejected by the node's on-set callback and keeps the
        # previous valid range.  The standard rcl_interfaces service exercises
        # the node directly, independent of ros2cli discovery timing.
        bad = call_set_range(-1.0)
        assert bad.successful is False, "negative range_max_m must be rejected"
        assert bad.reason, "rejection should include a reason"
        probe.spin_for(0.5)
        latest_text = [
            m.text for m in probe.latest(VIZ).markers
            if m.ns == "status_text" and m.action == 0
        ][0]
        assert "configured range_max_m=40" in latest_text, latest_text
    finally:
        probe.destroy()
        runner.stop()


def test_real_capture_replay_preserves_provenance_gap_and_fields():
    expected_path = Path(__file__).resolve().parents[1] / "test" / "data" / "qiaoen_real_0x00f0_expected.txt"
    expected = {}
    for line in expected_path.read_text(encoding="utf-8").splitlines():
        if not line.strip() or line.startswith("#"):
            continue
        cols = line.split()
        expected[int(cols[2])] = {
            "n": int(cols[0]), "az0": float(cols[3]), "el0": float(cols[4]),
            "r0": float(cols[5]), "c30": float(cols[6]), "c50": float(cols[7]),
        }
    assert len(expected) == 60 and 37960 in expected and 38019 in expected

    runner = LaunchRunner(
        "dji_rd2484r_bringup",
        "replay.launch.py",
        ["rviz:=false", "loop:=false", "rate_hz:=15.0", "range_max_m:=70.0"],
    )
    probe = Probe("real_probe")
    try:
        runner.start()
        wait_msgs(
            probe,
            lambda p: p.count(STATUS) > 0 and p.count(DETECTIONS) >= 3,
            20.0,
            "real capture frames did not arrive",
            runner,
        )
        # DDS discovery can lose the first few best-effort samples after launch,
        # so compare every array that WAS received to the upstream expected.txt
        # row for its own source_seq rather than assuming seq 37960 was observed.
        first = probe.msgs(DETECTIONS)[0]
        assert first.simulated is False and first.source_kind == 2
        assert first.source_seq in expected
        for a in probe.msgs(DETECTIONS):
            row = expected[a.source_seq]
            assert a.simulated is False and a.source_kind == 2
            assert len(a.detections) == row["n"], (a.source_seq, len(a.detections), row["n"])
            d0 = a.detections[0]
            az_norm = ((row["az0"] + math.pi) % (2 * math.pi)) - math.pi
            assert abs(d0.range - row["r0"]) < 1e-4
            assert abs(d0.azimuth - az_norm) < 1e-4
            assert abs(d0.elevation - row["el0"]) < 1e-4
            assert d0.has_cartesian and d0.label == 0 and d0.label_known is False
            assert d0.has_confidence is False and math.isnan(d0.confidence)
            assert d0.has_intensity and abs(d0.intensity - row["c30"]) < 1e-3
            assert d0.has_secondary_metric and d0.secondary_metric > 0
            assert d0.has_source_time and abs(d0.source_time_us - row["c50"]) < 1e-3
            assert d0.simulated is False

        wait_msgs(
            probe,
            lambda p: p.count(VIZ) >= 2
            and any(m.ns == "no_data" and m.action == 0 for m in p.latest(VIZ).markers),
            15.0,
            "real-data MarkerArray with no-data wedge did not arrive",
            runner,
        )
        probe.spin_for(0.25)
        viz = probe.latest(VIZ)
        by_ns = markers_by_namespace(viz)
        no_data = [m for m in by_ns["no_data"] if m.action == 0]
        assert no_data and any(m.type == 11 for m in no_data)  # TRIANGLE_LIST
        gap_texts = [m.text for m in by_ns["no_data_labels"] if m.action == 0]
        assert gap_texts and any(t.startswith("NO DATA ") and t.endswith("deg") for t in gap_texts), gap_texts
        gap_widths = []
        for t in gap_texts:
            gap_match = re.search(r"NO DATA ([0-9.]+)deg", t)
            if gap_match:
                gap_widths.append(float(gap_match.group(1)))
        # Real frames are sparse, so several >10deg gaps can exist in one frame.
        # The capture's wide uncovered arc (~121deg) must be among them.
        assert any(100.0 <= w <= 150.0 for w in gap_widths), gap_texts
        assert all(10.0 < w <= 180.0 for w in gap_widths), gap_widths
        det_markers = {m.id: m for m in by_ns["detections"] if m.action == 0}
        assert set(det_markers) == {0}, "0x00F0 has no semantic classes: only UNCLASSIFIED may appear"
        status_text = [m.text for m in by_ns["status_text"] if m.action == 0][0]
        assert "RECORDED REAL CAPTURE" in status_text and "SIMULATED DATA" not in status_text
        assert "UNCLASSIFIED only" in status_text
        assert "configured range_max_m=70" in status_text
        legend = [m.text for m in by_ns["legend_text"] if m.action == 0][0]
        assert "UNCLASSIFIED cyan" in legend

        # Wait for all 60 frames and EOF.
        wait_msgs(
            probe,
            lambda p: p.count(STATUS) > 0 and p.latest(STATUS).packet_count == 60
            and p.latest(STATUS).source_frame_seq == 38019
            and any(a.source_seq == 38019 for a in p.msgs(DETECTIONS)),
            15.0,
            "all 60 real frames were not published",
            runner,
        )
        stack = probe.msgs(STATUS)
        assert all(s.source_kind == 2 and not s.simulated for s in stack)
        final_counts = max(s.packet_count for s in stack)
        assert final_counts == 60
        assert max(s.dropped_packets for s in stack) == 0
        assert max(s.rejected_packets for s in stack) == 0
        assert max(s.ignored_packets for s in stack) == 0
        seqs_in_order = [a.source_seq for a in probe.msgs(DETECTIONS)]
        seqs = sorted(set(seqs_in_order))
        assert seqs[-1] == 38019
        assert seqs == sorted(seqs_in_order), "duplicate or reordered source_seq observed"
        assert len(seqs) >= 40, len(seqs)
        assert all(37960 <= s <= 38019 for s in seqs)
        # Any missing samples must be an initial discovery loss prefix, not a gap
        # in the tail that the node actually published.
        assert seqs == list(range(seqs[0], 38020)), (seqs[0], len(seqs))
        # Each real frame exposes an honestly partial 1-degree coverage.
        cov = [s.observed_azimuth_bins for s in stack if s.packet_count > 0]
        assert min(cov) < 360 and all(1 <= c <= 359 for c in cov), (min(cov), max(cov))
        # After EOF: disconnected, then stale data_valid=false with a reason.
        wait_msgs(
            probe,
            lambda p: p.latest(STATUS).connected is False and p.latest(STATUS).data_valid is False,
            12.0,
            "EOF/stale status was not reported",
            runner,
        )
        stale = probe.latest(STATUS)
        assert stale.packet_count == 60 and stale.source_frame_seq == 38019
        assert "STALE" in stale.status_message
        assert "RECORDED_REAL" in stale.status_message
        # No fake market labels / confidence anywhere in received real data.
        for a in probe.msgs(DETECTIONS)[-5:]:
            assert not a.simulated and a.source_kind == 2
            for d in a.detections:
                assert d.label == 0 and not d.label_known
                assert not d.has_confidence and math.isnan(d.confidence)
    finally:
        probe.destroy()
        runner.stop()


def test_missing_offline_capture_reports_error_without_crashing():
    runner = LaunchRunner(
        "dji_rd2484r_bringup",
        "replay.launch.py",
        ["rviz:=false", "loop:=false", "capture_path:=/nonexistent/rd2484r_missing.bin"],
    )
    probe = Probe("missing_file_probe")
    try:
        runner.start()
        wait_msgs(
            probe,
            lambda p: p.count(STATUS) >= 2 and p.latest(STATUS).connected is False,
            12.0,
            "missing capture path did not yield a disconnected error status",
            runner,
        )
        st = probe.latest(STATUS)
        assert st.data_valid is False and st.packet_count == 0
        assert st.source_kind == 2
        combined = (st.status_message + " " + st.last_error).lower()
        assert "open" in combined or "no such file" in combined or "capture" in combined, combined
        assert "SIMULATED" not in st.status_message
        assert probe.count(DETECTIONS) == 0
        assert runner.proc.poll() is None, "radar node should stay alive to report the error"
        assert probe.count(VIZ) == 0, "no fake markers should be rendered without detections"
    finally:
        probe.destroy()
        runner.stop()


def test_fault_injection_counts_sequence_gaps_and_recovers():
    runner = LaunchRunner(
        "dji_rd2484r_bringup",
        "simulation.launch.py",
        ["rviz:=false", "rate_hz:=10.0", "seed:=2484", "range_max_m:=25.0", "drop_every_n:=5"],
    )
    probe = Probe("drop_probe")
    try:
        runner.start()
        wait_msgs(
            probe,
            lambda p: p.count(STATUS) > 0 and p.latest(STATUS).packet_count >= 8
            and p.latest(STATUS).dropped_packets >= 2,
            15.0,
            "injected drops were not counted as sequence gaps",
            runner,
        )
        probe.spin_for(0.5)
        st = probe.latest(STATUS)
        assert st.rejected_packets == 0
        assert st.packet_count >= 8 and st.dropped_packets >= 2
        assert st.data_valid, "0.5 s gaps must stay within the 1.5 s stale timeout"
        assert "sequence gap" in st.status_message
        seqs = [a.source_seq for a in probe.msgs(DETECTIONS)]
        gaps = [b - a for a, b in zip(seqs, seqs[1:]) if b > a]
        assert any(g == 2 for g in gaps), seqs
        assert all(g in (1, 2, 5) for g in gaps), gaps
        # Detections still flow after gaps (fault recovery).
        count_before = len(seqs)
        probe.spin_for(1.0)
        assert len(probe.msgs(DETECTIONS)) > count_before
    finally:
        probe.destroy()
        runner.stop()


def test_hardware_udp_listener_is_passive_and_never_invents_data():
    port = 42000 + (os.getpid() % 1000)
    runner = LaunchRunner(
        "dji_rd2484r_bringup",
        "hardware.launch.py",
        ["rviz:=false", "mode:=hardware_udp", "bind_address:=127.0.0.1", f"udp_port:={port}"],
    )
    probe = Probe("hw_udp_probe")
    try:
        runner.start()
        wait_msgs(
            probe,
            lambda p: p.count(STATUS) >= 2 and p.latest(STATUS).source_kind == 3,
            15.0,
            "hardware_udp mode did not publish status",
            runner,
        )
        st = probe.latest(STATUS)
        assert st.source_kind == 3 and st.simulated is False
        assert st.connected is True, st.status_message
        assert st.data_valid is False and st.packet_count == 0
        assert st.last_frame_points == 0 and st.observed_azimuth_bins == 0
        assert "LIVE_READ_ONLY" in st.status_message
        assert "WAITING for valid 0x00F0 data" in st.status_message
        assert probe.count(DETECTIONS) == 0
        assert probe.count(POINTS) == 0
        assert probe.count(VIZ) == 0
        probe.spin_for(1.2)
        st2 = probe.latest(STATUS)
        assert st2.packet_count == 0 and st2.rejected_packets == 0 and st2.ignored_packets == 0
        assert probe.count(DETECTIONS) == 0
    finally:
        probe.destroy()
        runner.stop()
