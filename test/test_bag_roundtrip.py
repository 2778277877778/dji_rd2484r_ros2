"""rosbag2 record -> inspect/analyze -> replay -> RViz marker pipeline test."""

from __future__ import annotations

import json
import os
import subprocess
import time
from pathlib import Path

import pytest

os.environ.setdefault("ROS_DOMAIN_ID", str(110 + os.getpid() % 80))
os.environ.setdefault("PYTHONUNBUFFERED", "1")

rclpy = pytest.importorskip("rclpy")
from ros_test_utils import (  # noqa: E402
    LaunchRunner,
    Probe,
    diag_level,
    markers_by_namespace,
    run_cmd,
    run_with_sigint,
)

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


def test_record_analyze_and_replay_bag_into_viewer(tmp_path):
    artifacts = Path(os.environ.get("RD2484R_ARTIFACTS_DIR", tmp_path))
    artifacts.mkdir(parents=True, exist_ok=True)
    bag_dir = artifacts / "simulation_demo_bag"
    if bag_dir.exists():
        # The test owns this path; refuse silent reuse so counts stay meaningful.
        raise AssertionError(f"bag path already exists: {bag_dir}")

    # 1) Start simulation and ensure all three recorded topics are flowing.
    sim = LaunchRunner(
        "dji_rd2484r_bringup",
        "simulation.launch.py",
        ["rviz:=false", "rate_hz:=10.0", "seed:=2484", "range_max_m:=25.0"],
        log_dir=artifacts / "logs",
    )
    probe = Probe("bag_probe")
    try:
        sim.start()
        ok = probe.wait_until(
            lambda p: p.count(STATUS) >= 2 and p.count(DETECTIONS) >= 2 and p.count(POINTS) >= 2,
            timeout=20.0,
        )
        assert ok, f"simulation did not produce data\n{sim.tail(100)}"

        # 2) Record with rosbag2 (default storage plugin; Lyrical defaults to mcap).
        rec_rc, rec_log = run_with_sigint(
            [
                "ros2", "bag", "record", "-o", str(bag_dir),
                "--topics", STATUS, DETECTIONS, POINTS,
            ],
            duration_s=4.5,
            log_path=artifacts / "logs" / "bag_record.log",
        )
        print(rec_log[-2500:])
        assert (bag_dir / "metadata.yaml").is_file(), f"no bag produced\n{rec_log}"
        assert any(bag_dir.glob("*.mcap")) or any(bag_dir.glob("*.db3")), list(bag_dir.iterdir())
    finally:
        probe.destroy()
        sim.stop()

    # 3) Standard rosbag info and the repository analyzer.
    info = run_cmd(["ros2", "bag", "info", str(bag_dir)], timeout=30)
    print(info.stdout[-2000:])
    assert info.returncode == 0, info.stdout
    for topic in (STATUS, DETECTIONS, POINTS):
        assert topic in info.stdout

    analyzed = run_cmd(
        [
            "ros2", "run", "dji_rd2484r_tools", "bag_analyzer.py", str(bag_dir),
            "--json", "--expect-topic", STATUS, "--expect-topic", DETECTIONS,
        ],
        timeout=40,
    )
    print(analyzed.stdout[-3000:])
    assert analyzed.returncode == 0, (analyzed.stdout or "") + (analyzed.stderr or "")
    report = json.loads(analyzed.stdout)
    assert report["ok"] is True, report.get("error")
    assert report["message_count"] > 0 and report["duration_sec"] > 0
    topics = {name.lstrip("/"): stats for name, stats in report["topics"].items()}
    status_stats = topics["dji_radar/status"]
    det_stats = topics["dji_radar/detections"]
    cloud_stats = topics["dji_radar/points"]
    assert status_stats["count"] >= 12, status_stats["count"]
    assert status_stats["simulated_count"] == status_stats["count"]
    assert status_stats["valid_count"] >= 1
    assert status_stats["max_rejected_packets"] == 0
    assert status_stats["max_dropped_packets"] == 0
    assert det_stats["count"] >= 10 and det_stats["simulated_arrays"] == det_stats["count"]
    assert det_stats["label_known_count"] > 0 and det_stats["has_confidence_count"] > 0
    for label in ("unclassified", "ground", "wire", "obstacle"):
        assert det_stats["label_histogram"][label] > 0, det_stats["label_histogram"]
    assert det_stats["mean_point_count"] >= 400
    assert cloud_stats["count"] >= 8
    assert cloud_stats["fields"] == ["x", "y", "z", "intensity"], cloud_stats["fields"]
    assert cloud_stats["total_points"] >= 8 * 400

    # 4) Replay the bag into the viewer-only launch and observe regenerated outputs.
    viewer = LaunchRunner(
        "dji_rd2484r_bringup",
        "viewer.launch.py",
        ["rviz:=false", "range_max_m:=25.0"],
        log_dir=artifacts / "logs",
    )
    replay_probe = Probe("replay_probe")
    try:
        viewer.start()
        time.sleep(1.5)
        assert viewer.proc.poll() is None, f"viewer exited early\n{viewer.tail(80)}"
        played = run_cmd(["ros2", "bag", "play", str(bag_dir), "--rate", "2.0"], timeout=40)
        print(played.stdout[-1500:])
        assert played.returncode == 0, (played.stdout or "") + (played.stderr or "")
        ok = replay_probe.wait_until(
            lambda p: p.count(DETECTIONS) > 0 and p.count(STATUS) > 0 and p.count(POINTS) > 0
            and p.count(VIZ) > 0 and p.count(DIAGS) > 0,
            timeout=15.0,
        )
        assert ok, (
            "viewer did not regenerate all topics from the bag; counts="
            f"{ {t: replay_probe.count(t) for t in (DETECTIONS, STATUS, POINTS, VIZ, DIAGS)} }\n"
            f"--- viewer log ---\n{viewer.tail(100)}"
        )
        # The bag holds status+detections+points; the viewer must rebuild markers
        # from the replayed detections/status rather than receiving them from bag.
        viz = replay_probe.latest(VIZ)
        by_ns = markers_by_namespace(viz)
        status_markers = [m for m in by_ns["status_text"] if m.action == 0]
        assert status_markers and "SIMULATED DATA - NOT REAL RADAR" in status_markers[0].text
        assert "configured range_max_m=25" in status_markers[0].text
        assert len([m for m in by_ns["detections"] if m.action == 0]) == 4
        assert any(m.id == 0 and m.ns == "no_data" for m in viz.markers) is False
        assert replay_probe.latest(POINTS).width >= 400
        dets = replay_probe.msgs(DETECTIONS)
        assert all(a.simulated and a.source_kind == 1 for a in dets)
        assert replay_probe.latest(STATUS).simulated is True
        # Historical state markers: data_age_ms comes from the recorded message,
        # so the marker text keeps the recorded-age field rather than deriving it
        # from the current wall clock.
        assert "data_age_ms " in status_markers[0].text
        # diagnostics_node publishes at 1 Hz; give it one tick after the replay
        # so an OK/WARN reaction to the replayed status is observed (pre-replay
        # diagnostics are ERROR "no status yet").
        diag_seen = replay_probe.wait_until(
            lambda p: any(
                any(diag_level(s) in (0, 1) for s in arr.status) for arr in p.msgs(DIAGS)
            ),
            timeout=5.0,
        )
        assert diag_seen, "viewer diagnostics did not react to replayed status"
    finally:
        replay_probe.destroy()
        viewer.stop()
