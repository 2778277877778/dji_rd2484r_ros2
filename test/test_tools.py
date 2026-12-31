"""Tests for dji_rd2484r_tools (data_inspector.py and bag_analyzer.py).

The data_inspector tests run the script as a subprocess (as a user would) and
use only temporary synthetic fixtures plus the real 60-frame capture in
test/data/.  The bag_analyzer tests exercise the aggregation logic with an
in-memory fake SequentialReader; if rosbag2_py is unavailable only the
ROS-independent CLI/help/syntax paths can be executed locally.
"""

from __future__ import annotations

import ast
import csv
import hashlib
import importlib.util
import json
import math
import os
import struct
import subprocess
import sys
import types
import xml.etree.ElementTree as ET
from pathlib import Path

import pytest

REPO_ROOT = Path(__file__).resolve().parents[1]
PACKAGE_DIR = REPO_ROOT / "src" / "rd2484r_tools"
SCRIPTS_DIR = PACKAGE_DIR / "scripts"
DATA_INSPECTOR = SCRIPTS_DIR / "data_inspector.py"
BAG_ANALYZER = SCRIPTS_DIR / "bag_analyzer.py"
FIXTURE_BIN = REPO_ROOT / "test" / "data" / "qiaoen_real_0x00f0_frames.bin"
FIXTURE_EXPECTED = REPO_ROOT / "test" / "data" / "qiaoen_real_0x00f0_expected.txt"

# SHA-256 values recorded in docs/feasibility_report.md (upstream fixture identity).
FIXTURE_SHA256 = "b25de0c97d16fca45dded0016f32d4e036d9330a58a1de1803f211d55692081a"
EXPECTED_SHA256 = "fde3251753ad870105ce467ceea97577b6aad63e0cc6b766e70b3c897a1fed85"

CSV_HEADER = [
    "frame_index",
    "seq",
    "azimuth_rad",
    "elevation_rad",
    "range_m",
    "x_m",
    "y_m",
    "z_m",
    "c3",
    "c4",
    "c5",
]
FRAME_KEYS = {
    "index",
    "outer_seq",
    "seq",
    "points",
    "checksums_ok",
    "azimuth_min_rad",
    "azimuth_max_rad",
    "normalized_azimuth_min_rad",
    "normalized_azimuth_max_rad",
    "elevation_min_rad",
    "elevation_max_rad",
    "range_min_m",
    "range_max_m",
    "c3_min",
    "c3_max",
    "c4_min",
    "c4_max",
    "c5_min",
    "c5_max",
    "observed_azimuth_bins",
    "largest_gap_deg",
    "gap_start_deg",
    "gap_end_deg",
    "timestamp_a_us",
    "timestamp_b_us",
}


def _load_module(name: str, path: Path):
    spec = importlib.util.spec_from_file_location(name, path)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


inspector = _load_module("rd2484r_data_inspector_under_test", DATA_INSPECTOR)
bag_analyzer = _load_module("rd2484r_bag_analyzer_under_test", BAG_ANALYZER)


# ---------------------------------------------------------------------------
# Subprocess helpers
# ---------------------------------------------------------------------------
def _tool_env(extra=None):
    env = os.environ.copy()
    env["PYTHONIOENCODING"] = "utf-8"
    env["PYTHONUTF8"] = "1"
    if extra:
        env.update(extra)
    return env


def run_tool(script: Path, *args, cwd=None, env_extra=None, timeout=120):
    cmd = [sys.executable, str(script), *[str(arg) for arg in args]]
    return subprocess.run(
        cmd,
        cwd=str(cwd) if cwd is not None else None,
        env=_tool_env(env_extra),
        capture_output=True,
        text=True,
        encoding="utf-8",
        errors="replace",
        timeout=timeout,
    )


def run_inspector_json(input_path: Path, *args, cwd=None):
    proc = run_tool(DATA_INSPECTOR, input_path, "--json", *args, cwd=cwd)
    assert proc.stderr == "", proc.stderr
    try:
        data = json.loads(proc.stdout)
    except json.JSONDecodeError as exc:  # pragma: no cover - diagnostic helper
        raise AssertionError(f"stdout is not pure JSON: {exc}\n{proc.stdout[:500]!r}") from exc
    assert isinstance(data, dict)
    return proc, data


# ---------------------------------------------------------------------------
# Independent reference encoders used only to build synthetic fixtures
# ---------------------------------------------------------------------------
def ref_crc8(data: bytes) -> int:
    crc = 0x77
    for byte in data:
        crc ^= byte
        for _ in range(8):
            crc = ((crc >> 1) ^ 0x8C) if (crc & 1) else (crc >> 1)
    return crc & 0xFF


def ref_crc16(data: bytes) -> int:
    crc = 0x3692
    for byte in data:
        crc ^= byte
        for _ in range(8):
            crc = ((crc >> 1) ^ 0x8408) if (crc & 1) else (crc >> 1)
    return crc & 0xFFFF


def build_payload(
    records=(),
    *,
    seq=100,
    ts_a=111_111,
    ts_b=222_222,
    ring_head=1,
    batch_count=None,
    record_bytes=None,
    record_checksum=None,
    header_checksum=None,
    magic=b"\x03\x10\x07",
):
    """Build a 0x00F0 inner payload, optionally with corrupted header fields."""
    record_area = b"".join(struct.pack("<6H", *record) for record in records)
    declared_record_bytes = len(record_area) if record_bytes is None else record_bytes
    if batch_count is None:
        batch_count = (len(records) + 4999) // 5000
    rec_sum = (sum(record_area) & 0xFF) if record_checksum is None else record_checksum
    header17 = struct.pack(
        "<3sHIIHBBBB",
        magic,
        seq,
        ts_a,
        ts_b,
        declared_record_bytes,
        ring_head,
        batch_count,
        rec_sum,
        0,
    )
    hdr_sum = (sum(header17[1:18]) & 0xFF) if header_checksum is None else header_checksum
    return header17[:18] + bytes([hdr_sum]) + record_area


def build_v2(msg_id: int, seq: int, payload: bytes, sender=0x1234, receiver=0x5678) -> bytes:
    total = 27 + len(payload) + 2
    buf = bytearray(total)
    buf[0] = 0x55
    buf[1] = 0x18
    buf[2] = 0x08
    buf[3:5] = struct.pack("<H", total)
    buf[7:11] = struct.pack("<I", seq)
    buf[12:14] = struct.pack("<H", sender)
    buf[18:20] = struct.pack("<H", receiver)
    buf[24:26] = struct.pack(">H", msg_id)
    buf[27:27 + len(payload)] = payload
    buf[23] = ref_crc8(bytes(buf[:23]))
    buf[-2:] = struct.pack("<H", ref_crc16(bytes(buf[:-2])))
    return bytes(buf)


def pack_bin(payloads) -> bytes:
    parts = []
    for payload in payloads:
        parts.append(struct.pack("<I", len(payload)))
        parts.append(payload)
    return b"".join(parts)


def write_bin(path: Path, payloads) -> Path:
    path.write_bytes(pack_bin(payloads))
    return path


# Two valid records used by several tests.  c1=6300 -> el=0.01681 rad.
REC_A = (1000, 6300, 10000, 100, 10, 500)
# Raw azimuth 4.000 rad wraps to 4.0 - 2*pi = -2.2831853 rad.
REC_B = (4000, 6000, 20000, 200, 20, 900)
REC_C = (6283, 7853, 65535, 300, 30, 1300)  # boundary values


# ===========================================================================
# Packaging / static checks
# ===========================================================================
def test_package_xml_and_cmake_install():
    root = ET.parse(PACKAGE_DIR / "package.xml").getroot()
    assert root.tag == "package"
    assert root.attrib.get("format") == "3"
    assert root.findtext("name") == "dji_rd2484r_tools"
    assert root.findtext("license") == "MIT"
    buildtools = {elem.text for elem in root.findall("buildtool_depend")}
    assert "ament_cmake" in buildtools
    exec_deps = {elem.text for elem in root.findall("exec_depend")}
    assert {"rclpy", "rosbag2_py", "dji_rd2484r_msgs", "python3"} <= exec_deps
    export = root.find("export")
    assert export is not None and export.findtext("build_type") == "ament_cmake"

    cmake_text = (PACKAGE_DIR / "CMakeLists.txt").read_text(encoding="utf-8")
    normalized = " ".join(cmake_text.split())
    assert "find_package(ament_cmake REQUIRED)" in normalized
    assert (
        "install(PROGRAMS scripts/data_inspector.py scripts/bag_analyzer.py "
        "DESTINATION lib/${PROJECT_NAME})"
    ) in normalized
    assert "ament_package()" in normalized


def test_scripts_are_executable_python3_with_stdlib_top_level_imports():
    stdlib = set(sys.stdlib_module_names) | {"__future__"}
    for script in (DATA_INSPECTOR, BAG_ANALYZER):
        source = script.read_text(encoding="utf-8")
        assert source.startswith("#!/usr/bin/env python3\n")
        if os.name == "posix":
            assert os.access(script, os.X_OK), f"{script} lacks the executable bit"
        tree = ast.parse(source)
        top_imports = set()
        for node in tree.body:
            if isinstance(node, ast.Import):
                top_imports.update(alias.name.split(".")[0] for alias in node.names)
            elif isinstance(node, ast.ImportFrom) and node.module:
                top_imports.add(node.module.split(".")[0])
        assert top_imports <= stdlib, f"{script.name} top-level non-stdlib imports: {top_imports - stdlib}"

    # data_inspector must be pure stdlib at every level.
    tree = ast.parse(DATA_INSPECTOR.read_text(encoding="utf-8"))
    all_imports = set()
    for node in ast.walk(tree):
        if isinstance(node, ast.Import):
            all_imports.update(alias.name.split(".")[0] for alias in node.names)
        elif isinstance(node, ast.ImportFrom) and node.module:
            all_imports.add(node.module.split(".")[0])
    assert all_imports <= stdlib, f"data_inspector non-stdlib imports: {all_imports - stdlib}"

    # bag_analyzer imports the ROS modules lazily inside functions.
    bag_source = BAG_ANALYZER.read_text(encoding="utf-8")
    assert "import rosbag2_py" in bag_source
    assert "from rosidl_runtime_py.utilities import get_message" in bag_source


def test_crc_vectors_and_geometry_helpers():
    assert inspector.crc8_dji(b"123456789") == 0xFB
    assert inspector.crc16_dji(b"123456789") == 0x7109
    assert inspector.crc8_dji(bytes(range(23))) == 0x7E
    assert inspector.crc16_dji(bytes(range(37))) == 0x6EAA
    assert inspector.crc8_dji(b"123456789") == ref_crc8(b"123456789")
    assert inspector.crc16_dji(b"123456789") == ref_crc16(b"123456789")
    assert inspector.sum8(b"\xff\x02\x03") == 4

    assert inspector.normalize_azimuth_rad(1.031) == pytest.approx(1.031)
    assert inspector.normalize_azimuth_rad(5.204) == pytest.approx(5.204 - 2.0 * math.pi)
    assert inspector.normalize_azimuth_rad(math.pi) == pytest.approx(-math.pi)
    assert inspector.normalize_azimuth_rad(-math.pi) == pytest.approx(-math.pi)
    assert -math.pi <= inspector.normalize_azimuth_rad(6.283) < math.pi

    # Gap across 0/2pi: echoes at 5 deg and 185 deg leave a 180 deg gap.
    az = [math.radians(value) for value in (5.0, 185.0, 175.0)]
    largest, start, end = inspector.azimuth_gap_stats(az)
    assert largest == pytest.approx(180.0)
    assert start == pytest.approx(185.0)
    assert end == pytest.approx(5.0)
    assert inspector.azimuth_gap_stats([]) == (360.0, 0.0, 0.0)
    # A single echo leaves the whole circle as one gap starting/ending at itself.
    largest, start, end = inspector.azimuth_gap_stats([math.radians(90.0)])
    assert largest == pytest.approx(360.0)
    assert start == pytest.approx(90.0)
    assert end == pytest.approx(90.0)
    # 360 bins over [0, 360) degrees.
    assert inspector.observed_azimuth_bins([0.0, math.radians(0.5), math.radians(180.0)]) == 2
    assert inspector.observed_azimuth_bins([math.radians(359.9)]) == 1
    assert inspector.observed_azimuth_bins([]) == 0


# ===========================================================================
# Real fixture
# ===========================================================================
def test_real_fixture_hashes_match_documented_provenance():
    assert hashlib.sha256(FIXTURE_BIN.read_bytes()).hexdigest() == FIXTURE_SHA256
    assert hashlib.sha256(FIXTURE_EXPECTED.read_bytes()).hexdigest() == EXPECTED_SHA256


def test_real_fixture_json_contract_and_stats(tmp_path):
    # Run from a different cwd with absolute paths to prove cwd independence.
    proc, data = run_inspector_json(FIXTURE_BIN, cwd=tmp_path)
    assert proc.returncode == 0
    assert proc.stderr == ""

    assert data["input"] == str(FIXTURE_BIN)
    assert data["format"] == "bin"
    assert data["datagrams"] == 60
    assert data["accepted"] == 60
    assert data["ignored"] == 0
    assert data["rejected"] == 0
    assert data["total_points"] == 15418
    assert data["rejected_details"] == []
    assert data["ignored_details"] == []
    assert "points" not in data
    assert len(data["frames"]) == 60
    assert all(set(frame) == FRAME_KEYS for frame in data["frames"])

    frames = data["frames"]
    assert [frame["index"] for frame in frames] == list(range(60))
    assert [frame["seq"] for frame in frames] == list(range(37960, 38020))
    # Outer V2 sequence numbers advance by the capture's pace (2..7 per emitted
    # frame, because other V2 message traffic shares the counter), not by 1.
    outer_seqs = [frame["outer_seq"] for frame in frames]
    assert outer_seqs[:5] == [46508, 46513, 46517, 46523, 46527]
    assert outer_seqs[-1] == 46780
    assert all(b > a for a, b in zip(outer_seqs, outer_seqs[1:]))
    assert all(frame["checksums_ok"] is True for frame in frames)
    assert all(frame["points"] > 0 for frame in frames)
    assert sum(frame["points"] for frame in frames) == 15418
    assert min(frame["points"] for frame in frames) == 230
    assert max(frame["points"] for frame in frames) == 281

    first = frames[0]
    assert first["seq"] == 37960
    assert first["outer_seq"] == 46508
    assert first["points"] == 252
    assert first["azimuth_min_rad"] == pytest.approx(1.031)
    assert first["azimuth_max_rad"] == pytest.approx(4.853)
    assert first["elevation_min_rad"] == pytest.approx(-0.73719)
    assert first["elevation_max_rad"] == pytest.approx(0.65481)
    assert first["range_min_m"] == pytest.approx(1.348)
    assert first["range_max_m"] == pytest.approx(60.669)
    assert first["c3_min"] == 49 and first["c3_max"] == 5117
    assert first["c4_min"] == 6 and first["c4_max"] == 444
    assert first["c5_min"] == 7610 and first["c5_max"] == 37145
    assert first["timestamp_a_us"] == 1919895359
    assert first["timestamp_b_us"] == 1916966827
    assert first["observed_azimuth_bins"] == 80
    # Frame 0 has no echo beyond raw azimuth 4.853 rad: its own wrap gap is 141.016 deg.
    assert first["largest_gap_deg"] == pytest.approx(141.0155307, abs=1e-6)
    assert first["gap_start_deg"] == pytest.approx(278.05641798, abs=1e-6)
    assert first["gap_end_deg"] == pytest.approx(59.07194868, abs=1e-6)

    last = frames[-1]
    assert last["seq"] == 38019
    assert last["outer_seq"] == 46780
    assert last["points"] == 258
    assert last["azimuth_min_rad"] == pytest.approx(1.031)
    assert last["azimuth_max_rad"] == pytest.approx(5.204)
    assert last["elevation_min_rad"] == pytest.approx(-0.92219)
    assert last["elevation_max_rad"] == pytest.approx(0.75681)
    assert last["range_min_m"] == pytest.approx(1.308)
    assert last["range_max_m"] == pytest.approx(62.176)
    assert last["c3_min"] == 49 and last["c3_max"] == 6964
    assert last["c4_min"] == 6 and last["c4_max"] == 637
    assert last["c5_min"] == 7610 and last["c5_max"] == 39862
    assert last["timestamp_a_us"] == 1922779228
    assert last["timestamp_b_us"] == 1919851228
    assert last["largest_gap_deg"] == pytest.approx(120.90471209, abs=1e-6)
    assert last["gap_start_deg"] == pytest.approx(298.16723659, abs=1e-6)
    assert last["gap_end_deg"] == pytest.approx(59.07194868, abs=1e-6)
    assert last["observed_azimuth_bins"] == 86

    # Fixture-wide ranges (docs/feasibility_report.md section 3.3).
    assert min(f["azimuth_min_rad"] for f in frames) == pytest.approx(1.031)
    assert max(f["azimuth_max_rad"] for f in frames) == pytest.approx(5.204)
    assert min(f["normalized_azimuth_min_rad"] for f in frames) == pytest.approx(
        3.165 - 2.0 * math.pi
    )
    assert max(f["normalized_azimuth_max_rad"] for f in frames) == pytest.approx(3.141)
    assert min(f["elevation_min_rad"] for f in frames) == pytest.approx(-1.0341900000000006)
    assert max(f["elevation_max_rad"] for f in frames) == pytest.approx(0.92081)
    assert min(f["range_min_m"] for f in frames) == pytest.approx(1.308)
    assert max(f["range_max_m"] for f in frames) == pytest.approx(62.691)
    assert (min(f["c3_min"] for f in frames), max(f["c3_max"] for f in frames)) == (28, 6978)
    assert (min(f["c4_min"] for f in frames), max(f["c4_max"] for f in frames)) == (4, 652)
    assert (min(f["c5_min"] for f in frames), max(f["c5_max"] for f in frames)) == (7610, 39863)
    assert all(frame["c3_max"] > 0 for frame in frames)

    # Per-frame bins/gaps are frame-local: dense frames reach the 120.905 deg
    # capture gap; sparse frames show larger gaps.  Union coverage is stable.
    gaps = [f["largest_gap_deg"] for f in frames]
    assert min(gaps) == pytest.approx(120.90471209, abs=1e-6)
    assert max(gaps) == pytest.approx(151.78713725, abs=1e-6)
    assert sum(1 for gap in gaps if gap == pytest.approx(120.90471209, abs=1e-6)) == 23
    bins = [f["observed_azimuth_bins"] for f in frames]
    assert min(bins) == 77 and max(bins) == 95

    coverage = data["coverage"]
    assert coverage["frame_count"] == 60
    assert coverage["azimuth_bin_count"] == 360
    assert coverage["observed_azimuth_bins"] == 178
    assert coverage["largest_gap_deg"] == pytest.approx(120.90471209, abs=1e-6)
    assert coverage["gap_start_deg"] == pytest.approx(298.16723659, abs=1e-6)
    assert coverage["gap_end_deg"] == pytest.approx(59.07194868, abs=1e-6)
    assert coverage["azimuth_min_rad"] == pytest.approx(1.031)
    assert coverage["azimuth_max_rad"] == pytest.approx(5.204)


def test_real_fixture_deterministic_json(tmp_path):
    first = run_tool(DATA_INSPECTOR, FIXTURE_BIN, "--json", cwd=tmp_path)
    second = run_tool(DATA_INSPECTOR, FIXTURE_BIN, "--json", cwd=tmp_path)
    assert first.returncode == second.returncode == 0
    assert first.stdout == second.stdout
    assert first.stderr == second.stderr == ""


def test_real_fixture_csv_and_expected_first_records(tmp_path):
    csv_path = tmp_path / "points.csv"
    proc, data = run_inspector_json(
        FIXTURE_BIN, "--dump-points", "20000", "--csv", csv_path, cwd=tmp_path
    )
    assert proc.returncode == 0
    assert proc.stderr == ""
    assert csv_path.exists()

    with csv_path.open("r", encoding="utf-8", newline="") as handle:
        rows = list(csv.reader(handle))
    assert rows[0] == CSV_HEADER
    point_rows = rows[1:]
    assert len(point_rows) == 15418

    # Group CSV rows by frame_index; indices must be the accepted frame indices.
    grouped = {}
    for row in point_rows:
        grouped.setdefault(int(row[0]), []).append(row)
    assert sorted(grouped) == list(range(60))

    expected_lines = [
        line.split()
        for line in FIXTURE_EXPECTED.read_text(encoding="utf-8").splitlines()
        if line.strip() and not line.strip().startswith("#")
    ]
    assert len(expected_lines) == 60
    for i, parts in enumerate(expected_lines):
        n, sum_ok, seq, az0, el0, r0, c30, c50 = parts[:8]
        assert sum_ok == "1"
        frame_rows = grouped[i]
        frame = data["frames"][i]
        assert len(frame_rows) == int(n) == frame["points"]
        assert int(frame_rows[0][1]) == int(seq) == frame["seq"]
        assert int(frame_rows[-1][1]) == int(seq)
        first_row = frame_rows[0]
        assert float(first_row[2]) == pytest.approx(float(az0), abs=1e-6)
        assert float(first_row[3]) == pytest.approx(float(el0), abs=1e-6)
        assert float(first_row[4]) == pytest.approx(float(r0), abs=1e-6)
        assert int(first_row[8]) == int(float(c30))
        assert int(first_row[10]) == int(float(c50))
        assert frame["checksums_ok"] is True

    # The dumps (JSON points) must agree with the CSV rows.
    points = data["points"]
    assert len(points) == 15418
    first_point = points[0]
    assert set(first_point) == {
        "frame_index", "seq", "azimuth_rad", "elevation_rad", "range_m",
        "x_m", "y_m", "z_m", "c3", "c4", "c5",
    }
    assert first_point["frame_index"] == 0 and first_point["seq"] == 37960
    assert first_point["azimuth_rad"] == pytest.approx(1.031)
    assert first_point["elevation_rad"] == pytest.approx(0.03081)
    assert first_point["range_m"] == pytest.approx(1.466)
    assert first_point["c3"] == 5117
    assert first_point["c4"] == 444
    assert first_point["c5"] == 7610
    r0, el0, az0 = first_point["range_m"], first_point["elevation_rad"], first_point["azimuth_rad"]
    assert first_point["x_m"] == pytest.approx(r0 * math.cos(el0) * math.cos(az0), rel=1e-12)
    assert first_point["y_m"] == pytest.approx(r0 * math.cos(el0) * math.sin(az0), rel=1e-12)
    assert first_point["z_m"] == pytest.approx(r0 * math.sin(el0), rel=1e-12)
    for point, row in zip(points[:50] + points[-50:], point_rows[:50] + point_rows[-50:]):
        assert [point["frame_index"], point["seq"]] == [int(row[0]), int(row[1])]
        assert point["azimuth_rad"] == float(row[2])
        assert point["elevation_rad"] == float(row[3])
        assert point["range_m"] == float(row[4])
        assert [point["x_m"], point["y_m"], point["z_m"]] == [float(row[5]), float(row[6]), float(row[7])]
        assert [point["c3"], point["c4"], point["c5"]] == [int(row[8]), int(row[9]), int(row[10])]

    # First record values called out in the task.
    assert first_point["azimuth_rad"] == pytest.approx(1.031)
    assert first_point["elevation_rad"] == pytest.approx(0.03081)
    assert first_point["range_m"] == pytest.approx(1.466)
    assert first_point["c3"] == 5117
    assert first_point["c5"] == 7610

    # Last frame's first record from the expected table (n=258, seq=38019, ...).
    last_first = grouped[59][0]
    assert int(last_first[0]) == 59 and int(last_first[1]) == 38019
    assert float(last_first[2]) == pytest.approx(1.031, abs=1e-6)
    assert float(last_first[3]) == pytest.approx(0.03081, abs=1e-6)
    assert float(last_first[4]) == pytest.approx(1.507, abs=1e-6)
    assert int(last_first[8]) == 6964
    assert int(last_first[10]) == 7610

    # Cartesian formula check on rows including wrapped (negative) azimuths.
    checked = 0
    for row in point_rows[::137]:
        az = float(row[2])
        el = float(row[3])
        r = float(row[4])
        x = r * math.cos(el) * math.cos(az)
        y = r * math.cos(el) * math.sin(az)
        z = r * math.sin(el)
        assert -math.pi <= az < math.pi
        assert float(row[5]) == pytest.approx(x, rel=1e-12, abs=1e-12)
        assert float(row[6]) == pytest.approx(y, rel=1e-12, abs=1e-12)
        assert float(row[7]) == pytest.approx(z, rel=1e-12, abs=1e-12)
        checked += 1
    assert checked > 100


def test_real_fixture_limit_and_dump_points_options(tmp_path):
    proc, data = run_inspector_json(FIXTURE_BIN, "--limit", "5")
    assert proc.returncode == 0
    assert data["datagrams"] == 5
    assert data["accepted"] == 5
    assert data["total_points"] == 252 + 271 + 251 + 266 + 230
    assert [frame["index"] for frame in data["frames"]] == [0, 1, 2, 3, 4]
    assert data["frames"][-1]["seq"] == 37964
    assert data["coverage"]["frame_count"] == 5

    proc, data = run_inspector_json(FIXTURE_BIN, "--limit", "0")
    assert proc.returncode == 0
    assert data["datagrams"] == 0
    assert data["accepted"] == 0
    assert data["total_points"] == 0
    assert data["frames"] == []
    assert data["coverage"]["observed_azimuth_bins"] == 0
    assert data["coverage"]["largest_gap_deg"] == pytest.approx(360.0)
    assert data["coverage"]["azimuth_min_rad"] is None

    # --dump-points in JSON mode adds a top-level "points" array only when asked.
    proc, data = run_inspector_json(FIXTURE_BIN, "--limit", "2", "--dump-points", "3")
    assert proc.returncode == 0
    assert len(data["points"]) == 3
    assert [p["frame_index"] for p in data["points"]] == [0, 0, 0]
    assert data["points"][0]["c3"] == 5117 and data["points"][0]["c5"] == 7610
    assert data["points"][0]["azimuth_rad"] == pytest.approx(1.031)
    assert data["points"][0]["elevation_rad"] == pytest.approx(0.03081)
    assert data["points"][0]["range_m"] == pytest.approx(1.466)

    proc, data = run_inspector_json(FIXTURE_BIN, "--limit", "1", "--dump-points", "0")
    assert proc.returncode == 0
    assert data["points"] == []

    csv_path = tmp_path / "limited.csv"
    proc, data = run_inspector_json(FIXTURE_BIN, "--limit", "2", "--csv", csv_path)
    assert proc.returncode == 0
    rows = list(csv.reader(csv_path.read_text(encoding="utf-8").splitlines()))
    assert rows[0] == CSV_HEADER
    assert len(rows) - 1 == 252 + 271 == data["total_points"]


def test_human_output_is_readable_and_dumps_points(tmp_path):
    proc = run_tool(DATA_INSPECTOR, FIXTURE_BIN, "--limit", "3", "--dump-points", "2", cwd=tmp_path)
    assert proc.returncode == 0
    assert proc.stderr == ""
    assert not proc.stdout.lstrip().startswith("{")
    assert "RD2484R data inspector" in proc.stdout
    assert "datagrams: 3" in proc.stdout
    assert "accepted=3 ignored=0 rejected=0" in proc.stdout
    assert "Accepted frames" in proc.stdout
    assert "Decoded points (first 2):" in proc.stdout
    point_lines = [line for line in proc.stdout.splitlines() if line.startswith('  {"frame_index"')]
    assert len(point_lines) == 2
    assert json.loads(point_lines[0])["seq"] == 37960
    assert "RESULT: OK" in proc.stdout

    proc = run_tool(DATA_INSPECTOR, "--help")
    assert proc.returncode == 0
    assert "usage:" in proc.stdout
    for option in ("--json", "--limit", "--dump-points", "--csv"):
        assert option in proc.stdout


# ===========================================================================
# Synthetic datagram fixtures
# ===========================================================================
def test_raw_inner_payload_in_bin_is_accepted(tmp_path):
    payload = build_payload([REC_A, REC_B], seq=4242, ts_a=1234567, ts_b=7654321)
    bin_path = write_bin(tmp_path / "raw_inner.bin", [payload])
    proc, data = run_inspector_json(bin_path, "--dump-points", "5")
    assert proc.returncode == 0
    assert data["format"] == "bin"
    assert data["datagrams"] == 1
    assert data["accepted"] == 1
    assert data["ignored"] == 0
    assert data["rejected"] == 0
    assert data["total_points"] == 2
    frame = data["frames"][0]
    assert frame["index"] == 0
    assert frame["outer_seq"] is None
    assert frame["seq"] == 4242
    assert frame["points"] == 2
    assert frame["checksums_ok"] is True
    assert frame["timestamp_a_us"] == 1234567
    assert frame["timestamp_b_us"] == 7654321
    assert frame["azimuth_min_rad"] == pytest.approx(1.0)
    assert frame["azimuth_max_rad"] == pytest.approx(4.0)
    assert frame["normalized_azimuth_min_rad"] == pytest.approx(4.0 - 2.0 * math.pi)
    assert frame["normalized_azimuth_max_rad"] == pytest.approx(1.0)
    assert frame["elevation_min_rad"] == pytest.approx(6.0 - 6.28319)
    assert frame["elevation_max_rad"] == pytest.approx(6.3 - 6.28319)
    assert frame["range_min_m"] == pytest.approx(10.0)
    assert frame["range_max_m"] == pytest.approx(20.0)
    assert (frame["c3_min"], frame["c3_max"]) == (100, 200)
    assert (frame["c4_min"], frame["c4_max"]) == (10, 20)
    assert (frame["c5_min"], frame["c5_max"]) == (500, 900)

    points = data["points"]
    assert len(points) == 2
    for point, record in zip(points, (REC_A, REC_B)):
        c0, c1, c2, c3, c4, c5 = record
        az = inspector.normalize_azimuth_rad(c0 / 1000.0)
        el = c1 / 1000.0 - 6.28319
        r = c2 / 1000.0
        assert point["frame_index"] == 0 and point["seq"] == 4242
        assert point["azimuth_rad"] == pytest.approx(az, abs=1e-12)
        assert point["elevation_rad"] == pytest.approx(el, abs=1e-12)
        assert point["range_m"] == pytest.approx(r, abs=1e-12)
        assert point["x_m"] == pytest.approx(r * math.cos(el) * math.cos(az), rel=1e-12, abs=1e-12)
        assert point["y_m"] == pytest.approx(r * math.cos(el) * math.sin(az), rel=1e-12, abs=1e-12)
        assert point["z_m"] == pytest.approx(r * math.sin(el), rel=1e-12, abs=1e-12)
        assert (point["c3"], point["c4"], point["c5"]) == (c3, c4, c5)
    assert points[1]["azimuth_rad"] == pytest.approx(4.0 - 2.0 * math.pi)
    assert points[1]["y_m"] < 0 < points[0]["y_m"]


def test_valid_v2_frame_built_in_python_is_accepted(tmp_path):
    inner = build_payload([REC_A, REC_B], seq=777, ts_a=1000, ts_b=2000)
    frame = build_v2(0x00F0, 0x01020304, inner)
    assert len(frame) == 27 + len(inner) + 2
    assert frame[0] == 0x55 and (frame[1] & 0x3F) == 0x18 and (frame[2] & 0xFC) == 0x08
    bin_path = write_bin(tmp_path / "v2.bin", [frame])
    proc, data = run_inspector_json(bin_path, "--dump-points", "2", cwd=tmp_path)
    assert proc.returncode == 0
    assert data["accepted"] == 1 and data["total_points"] == 2
    out = data["frames"][0]
    assert out["outer_seq"] == 0x01020304 == 16909060
    assert out["seq"] == 777
    assert out["checksums_ok"] is True
    assert out["points"] == 2
    assert data["points"][1]["azimuth_rad"] == pytest.approx(4.0 - 2.0 * math.pi)


def test_valid_v2_frame_with_modulated_mask_bits_still_accepted(tmp_path):
    # Only the masked bit ranges are fixed by the wire format.
    inner = build_payload([REC_A], seq=1)
    frame = bytearray(build_v2(0x00F0, 5, inner))
    frame[1] = 0xD8  # low 6 bits 0x18, upper bits arbitrary
    frame[2] = 0x0B  # high 6 bits 0x08, low 2 bits arbitrary
    frame[23] = ref_crc8(bytes(frame[:23]))
    frame[-2:] = struct.pack("<H", ref_crc16(bytes(frame[:-2])))
    bin_path = write_bin(tmp_path / "masks.bin", [bytes(frame)])
    proc, data = run_inspector_json(bin_path)
    assert proc.returncode == 0
    assert data["accepted"] == 1 and data["total_points"] == 1


def test_jsonl_raw_hex_and_json_objects(tmp_path):
    payloads = [
        build_payload([REC_A], seq=11, ts_a=1),
        build_payload([REC_B], seq=22, ts_a=2),
        build_payload([REC_C], seq=33, ts_a=3),
        build_payload([REC_A, REC_B], seq=44, ts_a=4),
    ]
    lines = [
        "# comment line",
        "",
        payloads[0].hex(),
        "// another comment style",
        json.dumps({"payload_hex": payloads[1].hex(), "seq": 999}),
        json.dumps({"hex": "0x" + " ".join(f"{b:02X}" for b in payloads[2]), "seq": 12345}),
        "   " + " ".join(payloads[3].hex().upper()[i:i + 2] for i in range(0, len(payloads[3]) * 2, 2)),
    ]
    jsonl_path = tmp_path / "frames.jsonl"
    jsonl_path.write_text("\n".join(lines) + "\n", encoding="utf-8")
    proc, data = run_inspector_json(jsonl_path, "--dump-points", "10", cwd=tmp_path)
    assert proc.returncode == 0
    assert data["input"] == str(jsonl_path)
    assert data["format"] == "jsonl"
    assert data["datagrams"] == 4
    assert data["accepted"] == 4
    assert data["ignored"] == 0
    assert data["rejected"] == 0
    assert data["total_points"] == 1 + 1 + 1 + 2
    # The JSON "seq" fields are ignored: outer_seq stays null and inner seq is used.
    assert [f["index"] for f in data["frames"]] == [0, 1, 2, 3]
    assert [f["outer_seq"] for f in data["frames"]] == [None, None, None, None]
    assert [f["seq"] for f in data["frames"]] == [11, 22, 33, 44]
    assert [p["seq"] for p in data["points"]] == [11, 22, 33, 44, 44]


def test_jsonl_v2_frames_get_outer_seq(tmp_path):
    frames = [
        build_v2(0x00F0, 1001, build_payload([REC_A], seq=1)),
        build_v2(0x1E61, 1002, b"\x01\x02\x03"),
        build_v2(0x00F0, 1003, build_payload([REC_B, REC_C], seq=2)),
    ]
    jsonl_path = tmp_path / "v2.jsonl"
    jsonl_path.write_text(
        "\n".join(json.dumps({"payload_hex": f.hex()}) for f in frames) + "\n",
        encoding="utf-8",
    )
    proc, data = run_inspector_json(jsonl_path)
    assert proc.returncode == 0
    assert data["datagrams"] == 3
    assert data["accepted"] == 2
    assert data["ignored"] == 1
    assert data["rejected"] == 0
    assert data["ignored_details"] == [
        {"index": 1, "msg_id": 0x1E61, "reason": "unsupported DJI V2 msg_id 0x1E61"}
    ]
    assert [(f["index"], f["outer_seq"], f["seq"]) for f in data["frames"]] == [
        (0, 1001, 1),
        (2, 1003, 2),
    ]


def test_jsonl_malformed_lines_are_rejected_without_stopping(tmp_path):
    valid_hex = build_payload([REC_A], seq=5).hex()
    lines = [
        "# leading comment",
        "{not json at all}",
        json.dumps({"payload_hex": valid_hex, "comment": 1})[:-1] + ",",  # broken JSON
        json.dumps({"not_a_payload": valid_hex}),
        json.dumps({"payload_hex": 12345}),
        json.dumps({"hex": "zz-not-hex"}),
        valid_hex,
    ]
    jsonl_path = tmp_path / "bad.jsonl"
    jsonl_path.write_text("\n".join(lines) + "\n", encoding="utf-8")
    proc, data = run_inspector_json(jsonl_path)
    assert proc.returncode == 2
    assert data["datagrams"] == 6
    assert data["accepted"] == 1
    assert data["rejected"] == 5
    assert data["ignored"] == 0
    assert [d["index"] for d in data["rejected_details"]] == [0, 1, 2, 3, 4]
    assert [f["index"] for f in data["frames"]] == [5]
    errors = [d["error"] for d in data["rejected_details"]]
    assert "JSONL line 2" in errors[0] and "invalid JSON" in errors[0]
    assert "JSONL line 3" in errors[1] and "invalid JSON" in errors[1]
    assert "lacks 'payload_hex' or 'hex'" in errors[2]
    assert "must be a hex string" in errors[3]
    assert "hex payload" in errors[4]
    # File line numbers (not datagram indices) appear in JSONL diagnostics.
    assert "JSONL line 6" in errors[4]


def test_unknown_v2_msg_id_is_ignored_and_exit_is_zero(tmp_path):
    frame = build_v2(0x1E61, 55, bytes(range(32)))
    bin_path = write_bin(tmp_path / "perception.bin", [frame])
    proc, data = run_inspector_json(bin_path)
    assert proc.returncode == 0
    assert data["datagrams"] == 1
    assert data["accepted"] == 0
    assert data["ignored"] == 1
    assert data["rejected"] == 0
    assert data["total_points"] == 0
    assert data["frames"] == []
    assert data["rejected_details"] == []
    assert data["ignored_details"] == [
        {"index": 0, "msg_id": 0x1E61, "reason": "unsupported DJI V2 msg_id 0x1E61"}
    ]
    assert data["coverage"]["observed_azimuth_bins"] == 0

    proc = run_tool(DATA_INSPECTOR, bin_path)
    assert proc.returncode == 0
    assert "ignored=1 rejected=0" in proc.stdout
    assert "unsupported DJI V2 msg_id 0x1E61" in proc.stdout
    assert "RESULT: OK" in proc.stdout


def test_mixed_accepted_ignored_and_rejected_indices(tmp_path):
    ignored_a = build_v2(0x1E61, 1, b"\x00" * 8)
    raw_ok = build_payload([REC_A, REC_B], seq=10)
    ignored_b = build_v2(0x1E62, 2, b"\x00" * 8)
    v2_ok = build_v2(0x00F0, 0x11223344, build_payload([REC_C], seq=11))
    bad = bytearray(build_v2(0x00F0, 3, build_payload([REC_A], seq=12)))
    bad[23] ^= 0xFF  # corrupt header CRC8
    csv_path = tmp_path / "mixed.csv"
    bin_path = write_bin(
        tmp_path / "mixed.bin", [ignored_a, raw_ok, ignored_b, v2_ok, bytes(bad)]
    )
    proc, data = run_inspector_json(bin_path, "--csv", csv_path)
    assert proc.returncode == 2
    assert data["datagrams"] == 5
    assert data["accepted"] == 2
    assert data["ignored"] == 2
    assert data["rejected"] == 1
    assert data["total_points"] == 3
    assert [(f["index"], f["outer_seq"], f["seq"]) for f in data["frames"]] == [
        (1, None, 10),
        (3, 0x11223344, 11),
    ]
    assert [d["index"] for d in data["ignored_details"]] == [0, 2]
    assert [d["msg_id"] for d in data["ignored_details"]] == [0x1E61, 0x1E62]
    assert data["rejected_details"][0]["index"] == 4
    assert "CRC8" in data["rejected_details"][0]["error"]

    rows = list(csv.reader(csv_path.read_text(encoding="utf-8").splitlines()))
    assert rows[0] == CSV_HEADER
    assert len(rows) - 1 == 3
    assert [row[0] for row in rows[1:]] == ["1", "1", "3"]


@pytest.mark.parametrize("corruption", ["header", "payload"])
def test_malformed_outer_crc_is_rejected(tmp_path, corruption):
    frame = bytearray(build_v2(0x00F0, 7, build_payload([REC_A, REC_B], seq=8)))
    if corruption == "header":
        frame[23] ^= 0xFF
        expected_text = "header CRC8 mismatch"
        untouched_crc = "CRC8"
    else:
        frame[27] ^= 0x01  # payload byte changed, trailer CRC16 now stale
        expected_text = "payload CRC16 mismatch"
        untouched_crc = "CRC16"
    bin_path = write_bin(tmp_path / f"crc_{corruption}.bin", [bytes(frame)])
    proc, data = run_inspector_json(bin_path)
    assert proc.returncode == 2
    assert data["datagrams"] == 1
    assert data["accepted"] == 0
    assert data["rejected"] == 1
    assert data["total_points"] == 0
    assert data["frames"] == []
    assert data["rejected_details"][0]["index"] == 0
    assert expected_text in data["rejected_details"][0]["error"]
    assert untouched_crc in data["rejected_details"][0]["error"]

    proc_human = run_tool(DATA_INSPECTOR, bin_path)
    assert proc_human.returncode == 2
    assert "Rejected datagrams: 1" in proc_human.stdout
    assert expected_text in proc_human.stdout
    assert "RESULT: FAIL" in proc_human.stdout


def test_bad_v2_magic_and_declared_length(tmp_path):
    good = build_v2(0x00F0, 1, build_payload([REC_A], seq=1))
    wrong_magic = bytearray(good)
    wrong_magic[0] = 0x54
    wrong_mask = bytearray(good)
    wrong_mask[1] = 0x19  # low 6 bits 0x19 instead of 0x18
    wrong_len = bytearray(good)
    wrong_len[3:5] = struct.pack("<H", len(good) + 1)
    wrong_len[23] = ref_crc8(bytes(wrong_len[:23]))
    wrong_len[-2:] = struct.pack("<H", ref_crc16(bytes(wrong_len[:-2])))
    bin_path = write_bin(
        tmp_path / "magic.bin", [bytes(wrong_magic), bytes(wrong_mask), bytes(wrong_len)]
    )
    proc, data = run_inspector_json(bin_path)
    assert proc.returncode == 2
    assert data["accepted"] == 0 and data["rejected"] == 3
    errors = [d["error"] for d in data["rejected_details"]]
    assert "neither a DJI V2 frame" in errors[0]
    assert "magic/mask mismatch" in errors[1]
    assert "total_len" in errors[2] and f"!= input size {len(good)}" in errors[2]


def test_truncated_v2_datagrams_are_rejected(tmp_path):
    good = build_v2(0x00F0, 1, build_payload([REC_A, REC_B], seq=1))
    short_prefix = good[:20]  # < 29 bytes -> "V2 frame shorter than 29 bytes"
    cut_tail = good[:-3]  # >= 29 but total_len != size
    tiny = b"\x55\x18\x08"
    bin_path = write_bin(tmp_path / "trunc.bin", [short_prefix, cut_tail, tiny])
    proc, data = run_inspector_json(bin_path)
    assert proc.returncode == 2
    assert data["datagrams"] == 3
    assert data["accepted"] == 0
    assert data["rejected"] == 3
    errors = [d["error"] for d in data["rejected_details"]]
    assert "shorter than 29 bytes" in errors[0]
    assert "total_len" in errors[1]
    assert "shorter than 29 bytes" in errors[2]


def test_truncated_bin_stream_and_trailing_bytes(tmp_path):
    good_frame = build_v2(0x00F0, 9, build_payload([REC_A], seq=9))
    good_record = struct.pack("<I", len(good_frame)) + good_frame

    # A length prefix that promises more bytes than remain in the file.
    declared_too_long = tmp_path / "too_long.bin"
    declared_too_long.write_bytes(good_record + struct.pack("<I", 5000) + b"\x00" * 10)
    proc, data = run_inspector_json(declared_too_long)
    assert proc.returncode == 2
    assert data["datagrams"] == 2
    assert data["accepted"] == 1
    assert data["rejected"] == 1
    assert data["frames"][0]["seq"] == 9
    assert data["rejected_details"][0]["index"] == 1
    assert "truncated .bin stream" in data["rejected_details"][0]["error"]
    assert "5000" in data["rejected_details"][0]["error"]
    assert "10 remain" in data["rejected_details"][0]["error"]

    # A partial 2-byte length prefix at EOF.
    partial_prefix = tmp_path / "partial_prefix.bin"
    partial_prefix.write_bytes(good_record + b"\x01\x02")
    proc, data = run_inspector_json(partial_prefix)
    assert proc.returncode == 2
    assert data["datagrams"] == 2 and data["accepted"] == 1 and data["rejected"] == 1
    assert data["rejected_details"][0]["index"] == 1
    assert "incomplete length prefix (2 of 4 bytes)" in data["rejected_details"][0]["error"]

    # Even a file consisting only of a truncated record prefix is reported as
    # rejected JSON (exit 2), not as a crash.
    only_prefix = tmp_path / "only_prefix.bin"
    only_prefix.write_bytes(b"\x10\x00")
    proc, data = run_inspector_json(only_prefix)
    assert proc.returncode == 2
    assert data["datagrams"] == 1 and data["rejected"] == 1
    assert data["rejected_details"][0]["index"] == 0


def test_zero_length_bin_records_and_garbage_payloads(tmp_path):
    good = build_payload([REC_A], seq=1)
    payloads = [
        b"",  # u32 length 0
        b"\xde\xad\xbe\xef",  # neither V2 nor raw 0x00F0
        b"\x55\x00\x00" + b"\x00" * 30,  # 0x55 magic forces V2 parse -> bad mask
        # Valid outer V2 0x00F0 whose inner payload has the wrong magic.
        build_v2(0x00F0, 1, build_payload([REC_A], seq=2, magic=b"\x03\x10\x08")),
        b"\x03\x10\x07\x00\x00",  # raw inner magic but shorter than 19 bytes
        build_payload([REC_A], seq=3)[:25],  # magic present, declared length mismatch
        good,
    ]
    bin_path = write_bin(tmp_path / "garbage.bin", payloads)
    proc, data = run_inspector_json(bin_path)
    assert proc.returncode == 2
    assert data["datagrams"] == 7
    assert data["accepted"] == 1
    assert data["rejected"] == 6
    assert data["total_points"] == 1
    errors = [d["error"] for d in data["rejected_details"]]
    assert errors[0] == "empty UDP datagram"
    assert "neither a DJI V2 frame" in errors[1]
    assert "magic/mask mismatch" in errors[2]
    assert "0x00F0 magic 03 10 07 not found" in errors[3]
    assert "shorter than 19-byte header" in errors[4]
    assert "declared length" in errors[5]
    assert data["frames"][0]["index"] == 6


@pytest.mark.parametrize(
    "record_bytes, error_text",
    [
        (24, "declared length 43 != payload size 55"),  # 3 records on the wire, header says 2
        (13, "record_bytes 13 is not a multiple of 12"),
        (48, "declared length 67 != payload size 55"),
    ],
)
def test_wrong_record_bytes_is_rejected(tmp_path, record_bytes, error_text):
    payload = build_payload([REC_A, REC_B, REC_C], seq=20, record_bytes=record_bytes)
    bin_path = write_bin(tmp_path / f"rb_{record_bytes}.bin", [build_v2(0x00F0, 1, payload)])
    proc, data = run_inspector_json(bin_path)
    assert proc.returncode == 2
    assert data["accepted"] == 0 and data["rejected"] == 1
    assert error_text in data["rejected_details"][0]["error"]


def test_bad_record_sum8_and_header_sum8_are_rejected(tmp_path):
    record_area = struct.pack("<6H", *REC_A) + struct.pack("<6H", *REC_B)
    real_record_sum = sum(record_area) & 0xFF

    # Case 1: header stores a wrong record checksum.  Recompute the header sum
    # over that corrupted header so only the record sum8 check can fail.
    bad_record_sum = build_payload(
        [REC_A, REC_B], seq=30, record_checksum=(real_record_sum + 1) & 0xFF
    )
    bad_record_sum = (
        bad_record_sum[:18]
        + bytes([sum(bad_record_sum[1:18]) & 0xFF])
        + bad_record_sum[19:]
    )

    # Case 2: records are intact, but the header checksum byte 18 is wrong.
    good_for_header = build_payload([REC_A, REC_B], seq=31)
    bad_header_sum = build_payload(
        [REC_A, REC_B],
        seq=31,
        header_checksum=(sum(good_for_header[1:18]) + 1) & 0xFF,
    )

    # Case 3: flip a record byte on the wire without updating the checksum.
    good = build_payload([REC_A, REC_B], seq=32)
    flipped = bytearray(good)
    flipped[19 + 12 + 1] ^= 0x01

    payloads = [bad_record_sum, bad_header_sum, bytes(flipped)]
    bin_path = write_bin(
        tmp_path / "sum8.bin", [build_v2(0x00F0, i, p) for i, p in enumerate(payloads)]
    )
    proc, data = run_inspector_json(bin_path)
    assert proc.returncode == 2
    assert data["accepted"] == 0 and data["rejected"] == 3
    errors = [d["error"] for d in data["rejected_details"]]
    assert "record sum8 mismatch" in errors[0]
    assert "header sum8 mismatch" in errors[1]
    assert "record sum8 mismatch" in errors[2]

    # Sanity check: the unmodified payload is accepted.
    ok_path = write_bin(tmp_path / "sum8_ok.bin", [build_v2(0x00F0, 1, good)])
    proc_ok, data_ok = run_inspector_json(ok_path)
    assert proc_ok.returncode == 0 and data_ok["accepted"] == 1 and data_ok["total_points"] == 2


@pytest.mark.parametrize(
    "record, error_fragment",
    [
        ((6284, 6300, 10000, 1, 2, 3), "azimuth 6284 mrad outside [0, 6283]"),
        ((6284, 6300, 10000, 1, 2, 3), "record 1"),
        ((1000, 4712, 10000, 1, 2, 3), "elevation"),
        ((1000, 4712, 10000, 1, 2, 3), "outside [-pi/2, pi/2]"),
        ((1000, 7854, 10000, 1, 2, 3), "outside [-pi/2, pi/2]"),
        ((1000, 6300, 0, 1, 2, 3), "zero slant range"),
    ],
)
def test_invalid_record_fields_reject_the_whole_frame(tmp_path, record, error_fragment):
    # The first record is valid; the bad record is second (index 1).
    payload = build_payload([REC_A, record], seq=40)
    frame = build_v2(0x00F0, 40, payload)
    bin_path = write_bin(tmp_path / "invalid.bin", [frame])
    proc, data = run_inspector_json(bin_path)
    assert proc.returncode == 2
    assert data["accepted"] == 0
    assert data["rejected"] == 1
    assert data["total_points"] == 0
    assert error_fragment in data["rejected_details"][0]["error"]


def test_already_published_fixture_is_not_mutated_by_tests():
    # Guard against accidental writes to shared fixtures during test authoring.
    assert hashlib.sha256(FIXTURE_BIN.read_bytes()).hexdigest() == FIXTURE_SHA256
    assert hashlib.sha256(FIXTURE_EXPECTED.read_bytes()).hexdigest() == EXPECTED_SHA256


def test_boundary_record_values_are_accepted(tmp_path):
    # c0=6283 (max azimuth), c1=4713 (min elevation inside tolerance),
    # c2=65535 (max u16 range) must be accepted.
    rec_low = (6283, 4713, 65535, 7, 8, 9)
    # c1=7853 is the highest elevation that passes the [-pi/2, pi/2] + 1e-6 check.
    rec_high = (0, 7853, 1, 10, 11, 12)
    payload = build_payload([rec_low, rec_high], seq=50)
    bin_path = write_bin(tmp_path / "bounds.bin", [build_v2(0x00F0, 50, payload)])
    proc, data = run_inspector_json(bin_path, "--dump-points", "5")
    assert proc.returncode == 0
    assert data["accepted"] == 1 and data["total_points"] == 2
    first, second = data["points"]
    assert first["azimuth_rad"] == pytest.approx(6.283 - 2.0 * math.pi, abs=1e-12)
    assert -math.pi <= first["azimuth_rad"] < 0.0
    assert first["elevation_rad"] == pytest.approx(4.713 - 6.28319, abs=1e-12)
    assert first["range_m"] == pytest.approx(65.535)
    assert second["azimuth_rad"] == 0.0
    assert second["elevation_rad"] == pytest.approx(7.853 - 6.28319, abs=1e-12)
    assert second["range_m"] == pytest.approx(0.001)


def test_zero_record_v2_frame_is_accepted_with_no_points(tmp_path):
    payload = build_payload([], seq=60, ts_a=900, ts_b=901)
    assert len(payload) == 19
    assert payload[17] == 0
    frame = build_v2(0x00F0, 0xAABBCCDD, payload)
    bin_path = write_bin(tmp_path / "empty_frame.bin", [frame])
    csv_path = tmp_path / "empty.csv"
    proc, data = run_inspector_json(bin_path, "--csv", csv_path, "--dump-points", "3")
    assert proc.returncode == 0
    assert data["datagrams"] == 1
    assert data["accepted"] == 1
    assert data["ignored"] == 0
    assert data["rejected"] == 0
    assert data["total_points"] == 0
    assert data["points"] == []
    out = data["frames"][0]
    assert out["index"] == 0
    assert out["outer_seq"] == 0xAABBCCDD
    assert out["seq"] == 60
    assert out["points"] == 0
    assert out["checksums_ok"] is True
    for key in (
        "azimuth_min_rad", "azimuth_max_rad",
        "normalized_azimuth_min_rad", "normalized_azimuth_max_rad",
        "elevation_min_rad", "elevation_max_rad",
        "range_min_m", "range_max_m",
        "c3_min", "c3_max", "c4_min", "c4_max", "c5_min", "c5_max",
    ):
        assert out[key] is None, key
    assert out["observed_azimuth_bins"] == 0
    assert out["largest_gap_deg"] == pytest.approx(360.0)
    assert out["gap_start_deg"] == pytest.approx(0.0)
    assert out["gap_end_deg"] == pytest.approx(0.0)
    assert out["timestamp_a_us"] == 900 and out["timestamp_b_us"] == 901
    cov = data["coverage"]
    assert cov["frame_count"] == 1
    assert cov["observed_azimuth_bins"] == 0
    assert cov["largest_gap_deg"] == pytest.approx(360.0)
    assert cov["gap_start_deg"] == pytest.approx(0.0)
    assert cov["gap_end_deg"] == pytest.approx(0.0)
    assert cov["azimuth_min_rad"] is None and cov["azimuth_max_rad"] is None

    rows = list(csv.reader(csv_path.read_text(encoding="utf-8").splitlines()))
    assert rows == [CSV_HEADER]

    proc_human = run_tool(DATA_INSPECTOR, bin_path)
    assert proc_human.returncode == 0
    assert "accepted=1 ignored=0 rejected=0" in proc_human.stdout
    assert "accepted points: 0 in 1 frame(s)" in proc_human.stdout
    assert "RESULT: OK" in proc_human.stdout


def test_usage_and_io_errors_exit_1(tmp_path):
    # No arguments is a usage error (argparse would default to 2; must be 1).
    proc = run_tool(DATA_INSPECTOR)
    assert proc.returncode == 1
    assert "usage:" in proc.stderr
    assert proc.stdout == ""

    proc = run_tool(DATA_INSPECTOR, tmp_path / "missing.bin", "--json")
    assert proc.returncode == 1
    assert proc.stdout == ""
    assert "error:" in proc.stderr

    unknown = tmp_path / "capture.txt"
    unknown.write_text("hello", encoding="utf-8")
    proc = run_tool(DATA_INSPECTOR, unknown, "--json")
    assert proc.returncode == 1
    assert proc.stdout == ""
    assert "unsupported input format" in proc.stderr

    good = write_bin(tmp_path / "ok.bin", [build_payload([REC_A])])
    for bad_args in (
        ("--limit", "-1"),
        ("--limit", "abc"),
        ("--limit",),
        ("--dump-points", "-2"),
        ("--dump-points", "xyz"),
        ("--json", "--unknown-flag"),
    ):
        proc = run_tool(DATA_INSPECTOR, good, *bad_args)
        assert proc.returncode == 1, bad_args
        assert "usage:" in proc.stderr, bad_args

    # Unwritable CSV destination is an I/O error (1), reported before output.
    missing_dir = tmp_path / "no_such_dir" / "out.csv"
    proc = run_tool(DATA_INSPECTOR, good, "--json", "--csv", missing_dir)
    assert proc.returncode == 1
    assert proc.stdout == ""
    assert "CSV" in proc.stderr


# ===========================================================================
# bag_analyzer.py: ROS-independent tests
# ===========================================================================
def test_bag_analyzer_help_and_syntax_without_ros():
    source = BAG_ANALYZER.read_text(encoding="utf-8")
    compile(source, str(BAG_ANALYZER), "exec")
    ast.parse(source)
    proc = run_tool(BAG_ANALYZER, "--help")
    assert proc.returncode == 0
    assert proc.stderr == ""
    assert "usage:" in proc.stdout
    assert "--json" in proc.stdout
    assert "--expect-topic" in proc.stdout
    assert "bag_analyzer.py" in proc.stdout


def test_bag_analyzer_missing_bag_and_usage_errors(tmp_path):
    missing = tmp_path / "does_not_exist"
    proc = run_tool(BAG_ANALYZER, missing, "--json")
    assert proc.returncode == 1
    assert proc.stderr == ""
    data = json.loads(proc.stdout)
    assert data["ok"] is False
    assert data["bag"] == str(missing)
    assert "does not exist" in data["error"]
    assert data["message_count"] == 0
    assert data["topics"] == {}

    proc = run_tool(BAG_ANALYZER, missing, "--json", "--expect-topic", "/a", "b")
    assert proc.returncode == 1
    data = json.loads(proc.stdout)
    assert data["expected_topics"] == ["/a", "/b"]
    assert data["missing_topics"] == []

    proc = run_tool(BAG_ANALYZER)
    assert proc.returncode == 1
    assert "usage:" in proc.stderr

    proc = run_tool(BAG_ANALYZER, tmp_path, "--expect-topic")
    assert proc.returncode == 1
    assert "usage:" in proc.stderr


def test_bag_analyzer_aggregation_with_fake_reader():
    ns = types.SimpleNamespace

    class JsonMessage:
        """Stands in for a generated ROS message class (CDR -> attributes)."""

        def deserialize(self, data):
            parsed = json.loads(bytes(data).decode("utf-8"))

            def convert(value):
                if isinstance(value, dict):
                    return ns(**{key: convert(item) for key, item in value.items()})
                if isinstance(value, list):
                    return [convert(item) for item in value]
                return value

            self.__dict__.update(vars(convert(parsed)))

    def resolver(type_name):
        assert bag_analyzer.type_basename(type_name) in bag_analyzer.ANALYZED_TYPES
        return JsonMessage

    def enc(obj):
        return json.dumps(obj).encode("utf-8")

    # Timestamps in integer nanoseconds (interleaved topics, 1.000 s .. 1.400 s).
    T = 1_000_000_000
    ms = 1_000_000

    metadata = [
        ns(name="/dji_radar/status", type="dji_rd2484r_msgs/msg/RadarStatus"),
        ns(name="/dji_radar/detections", type="dji_rd2484r_msgs/msg/RadarDetectionArray"),
        ns(name="/dji_radar/points", type="sensor_msgs/msg/PointCloud2"),
        ns(name="/dji_radar/markers", type="visualization_msgs/msg/MarkerArray"),
        ns(name="/diagnostics_other", type="std_msgs/msg/String"),
        ns(name="/silent", type="std_msgs/msg/Empty"),
    ]

    def status(connected, valid, simulated, source_kind, rejected, dropped, points, message):
        return enc({
            "connected": connected, "data_valid": valid, "simulated": simulated,
            "source_kind": source_kind, "rejected_packets": rejected,
            "dropped_packets": dropped, "last_frame_points": points,
            "status_message": message,
        })

    def det_array(source_kind, simulated, seq, detections):
        return enc({
            "source_kind": source_kind, "simulated": simulated, "source_seq": seq,
            "detections": detections,
        })

    def det(label, label_known, has_confidence):
        return {"label": label, "label_known": label_known, "has_confidence": has_confidence}

    def cloud(width, height, fields):
        return enc({"width": width, "height": height, "fields": [{"name": f} for f in fields]})

    def markers(*entries):
        return enc({"markers": [{"ns": ns_value, "id": i} for i, (ns_value, _) in enumerate(entries)]})

    messages = [
        ("/dji_radar/status", status(True, True, True, 1, 0, 2, 250, "SIM ok"), T + 0 * ms),
        ("/dji_radar/detections", det_array(1, True, 42, [
            det(0, False, False), det(1, True, True), det(2, True, False),
        ]), T + 50 * ms),
        ("/dji_radar/points", cloud(100, 1, ["x", "y", "z", "intensity"]), T + 80 * ms),
        ("/dji_radar/status", status(True, False, True, 1, 5, 7, 260, "SIM degraded"), T + 100 * ms),
        ("/dji_radar/detections", det_array(2, False, 43, [det(3, True, True)]), T + 150 * ms),
        ("/dji_radar/points", cloud(120, 2, ["x", "y", "z", "x"]), T + 200 * ms),
        ("/dji_radar/markers", markers(("radar", 1), ("radar", 2)), T + 230 * ms),
        ("/dji_radar/status", status(False, False, False, 3, 2, 1, 255, "LIVE no data"), T + 250 * ms),
        ("/dji_radar/detections", det_array(2, False, 44, [det(7, False, True)]), T + 300 * ms),
        ("/dji_radar/markers", markers(("axes", 3)), T + 350 * ms),
        ("/diagnostics_other", b"\xff\xfe\x00not-json", T + 390 * ms),
        ("/diagnostics_other", b"still not decoded", T + 400 * ms),
    ]

    class FakeReader:
        def __init__(self):
            self.index = 0

        def get_all_topics_and_types(self):
            return metadata

        def has_next(self):
            return self.index < len(messages)

        def read_next(self):
            item = messages[self.index]
            self.index += 1
            return item

    summary, code = bag_analyzer.summarize_reader(
        FakeReader(), "/tmp/fake_bag", "auto", ["dji_radar/status", "/dji_radar/detections"],
        message_class_resolver=resolver,
    )
    assert code == 0
    assert summary["ok"] is True
    assert summary["error"] is None
    assert summary["bag"] == "/tmp/fake_bag"
    assert summary["storage_id"] == "auto"
    assert summary["message_count"] == 12
    assert summary["duration_ns"] == 400_000_000
    assert summary["duration_sec"] == pytest.approx(0.4)
    assert summary["start_time_ns"] == T and summary["end_time_ns"] == T + 400 * ms
    assert summary["start_time_iso"] == "1970-01-01T00:00:01.000Z"
    assert summary["end_time_iso"] == "1970-01-01T00:00:01.400Z"
    assert summary["expected_topics"] == ["/dji_radar/status", "/dji_radar/detections"]
    assert summary["missing_topics"] == []
    assert summary["deserialization_errors"] == 0
    assert summary["read_errors"] == 0
    assert summary["error_details"] == []
    assert summary["error_details_truncated"] is False
    assert list(summary["topics"]) == [
        "/dji_radar/status", "/dji_radar/detections", "/dji_radar/points",
        "/dji_radar/markers", "/diagnostics_other", "/silent",
    ]

    status_stats = summary["topics"]["/dji_radar/status"]
    assert status_stats["analysis"] == "RadarStatus"
    assert status_stats["count"] == 3 and status_stats["decoded_count"] == 3
    assert status_stats["deserialization_errors"] == 0
    assert status_stats["valid_count"] == 1
    assert status_stats["connected_count"] == 2
    assert status_stats["simulated_count"] == 2
    assert status_stats["source_kinds"] == {"SIMULATION": 2, "LIVE_READ_ONLY": 1}
    assert status_stats["max_rejected_packets"] == 5
    assert status_stats["max_dropped_packets"] == 7
    assert status_stats["max_last_frame_points"] == 260
    assert status_stats["max_points"] == 260
    assert status_stats["last_status_message"] == "LIVE no data"
    assert status_stats["approx_rate_hz"] == pytest.approx(8.0)
    assert status_stats["first_timestamp_ns"] == T
    assert status_stats["last_timestamp_ns"] == T + 250 * ms
    assert status_stats["first_timestamp_iso"] == "1970-01-01T00:00:01.000Z"
    assert status_stats["last_timestamp_iso"] == "1970-01-01T00:00:01.250Z"
    assert not any(key.startswith("_") for key in status_stats)

    det_stats = summary["topics"]["/dji_radar/detections"]
    assert det_stats["analysis"] == "RadarDetectionArray"
    assert det_stats["count"] == 3 and det_stats["decoded_count"] == 3
    assert det_stats["total_detections"] == 5
    assert det_stats["simulated_arrays"] == 1
    assert det_stats["source_kinds"] == {"SIMULATION": 1, "RECORDED_REAL": 2}
    assert det_stats["label_histogram"] == {
        "unclassified": 1, "ground": 1, "wire": 1, "obstacle": 1, "unknown_7": 1,
    }
    assert det_stats["label_known_count"] == 3
    assert det_stats["has_confidence_count"] == 3
    assert det_stats["mean_point_count"] == pytest.approx(5 / 3, abs=1e-3)
    assert det_stats["min_point_count"] == 1
    assert det_stats["max_point_count"] == 3
    assert det_stats["last_seq"] == 44
    assert det_stats["approx_rate_hz"] == pytest.approx(8.0)

    pc_stats = summary["topics"]["/dji_radar/points"]
    assert pc_stats["analysis"] == "PointCloud2"
    assert pc_stats["count"] == 2 and pc_stats["decoded_count"] == 2
    assert pc_stats["total_points"] == 100 * 1 + 120 * 2
    assert pc_stats["min_width"] == 100 and pc_stats["max_width"] == 120
    assert pc_stats["min_height"] == 1 and pc_stats["max_height"] == 2
    assert pc_stats["fields"] == ["x", "y", "z", "intensity"]
    assert pc_stats["approx_rate_hz"] == pytest.approx(8.333, abs=1e-3)

    marker_stats = summary["topics"]["/dji_radar/markers"]
    assert marker_stats["analysis"] == "MarkerArray"
    assert marker_stats["count"] == 2 and marker_stats["decoded_count"] == 2
    assert marker_stats["total_markers"] == 3
    assert marker_stats["unique_namespaces"] == 2
    assert marker_stats["namespaces"] == ["axes", "radar"]
    assert marker_stats["approx_rate_hz"] == pytest.approx(8.333, abs=1e-3)

    other = summary["topics"]["/diagnostics_other"]
    assert other["analysis"] == "count_only"
    assert other["count"] == 2 and other["decoded_count"] == 0
    assert other["deserialization_errors"] == 0
    assert other["approx_rate_hz"] == pytest.approx(100.0)

    silent = summary["topics"]["/silent"]
    assert silent["count"] == 0 and silent["decoded_count"] == 0
    assert silent["approx_rate_hz"] is None
    assert silent["first_timestamp_ns"] is None and silent["last_timestamp_ns"] is None

    # Result must be strictly JSON-serializable without NaN/Infinity.
    encoded = json.dumps(summary, allow_nan=False)
    assert json.loads(encoded)["topics"]["/dji_radar/detections"]["total_detections"] == 5

    human = bag_analyzer.format_human(summary)
    assert "RD2484R rosbag2 analyzer" in human
    assert "/dji_radar/status" in human
    assert "total_detections=5" in human
    assert "fields=['x', 'y', 'z', 'intensity']" in human
    assert "RESULT: OK - 12 messages across 6 topic(s)" in human


def test_bag_analyzer_decode_errors_missing_topics_and_read_errors():
    ns = types.SimpleNamespace
    T = 2_000_000_000

    def enc(obj):
        return json.dumps(obj).encode("utf-8")

    class FakeMessage:
        def deserialize(self, data):
            self.__dict__.update(json.loads(bytes(data).decode("utf-8")))

    class Reader:
        def __init__(self, metadata, messages):
            self.metadata = metadata
            self.messages = list(messages)
            self.index = 0

        def get_all_topics_and_types(self):
            return self.metadata

        def has_next(self):
            return self.index < len(self.messages)

        def read_next(self):
            item = self.messages[self.index]
            self.index += 1
            return item

    def resolver(type_name):
        return FakeMessage

    status_meta = [ns(name="/status", type="dji_rd2484r_msgs/msg/RadarStatus")]
    good_status = enc({
        "connected": True, "data_valid": True, "simulated": True, "source_kind": 1,
        "rejected_packets": 0, "dropped_packets": 0, "last_frame_points": 10,
        "status_message": "ok",
    })

    # One good message, one undecodable message, plus one missing expected topic.
    reader = Reader(
        status_meta,
        [
            ("/status", good_status, T),
            ("/status", b"this is not valid json", T + 50_000_000),
        ],
    )
    summary, code = bag_analyzer.summarize_reader(
        reader, "/tmp/bag", "sqlite3", ["/status", "missing/topic"],
        message_class_resolver=resolver,
    )
    assert code == 2
    assert summary["ok"] is False
    assert summary["error"] is None
    assert summary["missing_topics"] == ["/missing/topic"]
    assert summary["deserialization_errors"] == 1
    assert summary["read_errors"] == 0
    assert summary["message_count"] == 2
    assert summary["duration_ns"] == 50_000_000
    stats = summary["topics"]["/status"]
    assert stats["count"] == 2 and stats["decoded_count"] == 1
    assert stats["deserialization_errors"] == 1
    assert stats["valid_count"] == 1 and stats["last_status_message"] == "ok"
    # The failed message still counts for the topic rate: (2 messages - 1) / 50 ms.
    assert stats["approx_rate_hz"] == pytest.approx(20.0)
    assert len(summary["error_details"]) == 1
    detail = summary["error_details"][0]
    assert detail["topic"] == "/status" and detail["message_index"] == 1
    assert "JSONDecodeError" in detail["error"]
    assert "topic=/status" in bag_analyzer.format_human(summary)
    assert "missing expected topics: /missing/topic" in bag_analyzer.format_human(summary)

    # Missing expected topic alone also yields exit 2 (no error_details).
    reader = Reader(status_meta, [("/status", good_status, T)])
    summary, code = bag_analyzer.summarize_reader(
        reader, "/tmp/bag", "auto", ["/status", "/absent/a", "/absent/b"],
        message_class_resolver=resolver,
    )
    assert code == 2 and summary["ok"] is False
    assert summary["missing_topics"] == ["/absent/a", "/absent/b"]
    assert summary["deserialization_errors"] == 0
    assert summary["error_details"] == []

    # Empty bag (metadata only) is exit 1, not 2, even with expected topics.
    reader = Reader(status_meta, [])
    summary, code = bag_analyzer.summarize_reader(
        reader, "/tmp/bag", "auto", ["/status"], message_class_resolver=resolver,
    )
    assert code == 1 and summary["ok"] is False
    assert "bag contains no messages" in summary["error"]
    assert summary["message_count"] == 0
    assert summary["topics"]["/status"]["count"] == 0
    assert "RESULT: FAILED" in bag_analyzer.format_human(summary)

    # Reader failure mid-bag keeps statistics already gathered and exits 2.
    class FailingReader(Reader):
        def read_next(self):
            if self.index >= 1:
                raise RuntimeError("storage blew up")
            return super().read_next()

    reader = FailingReader(status_meta, [("/status", good_status, T), ("/status", good_status, T)])
    summary, code = bag_analyzer.summarize_reader(
        reader, "/tmp/bag", "auto", [], message_class_resolver=resolver,
    )
    assert code == 2 and summary["ok"] is False
    assert summary["message_count"] == 1
    assert summary["read_errors"] == 1 and summary["deserialization_errors"] == 0
    assert summary["topics"]["/status"]["valid_count"] == 1
    assert summary["error_details"][0]["topic"] is None
    assert "read_next: RuntimeError: storage blew up" == summary["error_details"][0]["error"]

    # Metadata retrieval failure is counted as a reader error, not a crash.
    class BadMetadataReader(Reader):
        def get_all_topics_and_types(self):
            raise RuntimeError("metadata unavailable")

    reader = BadMetadataReader(status_meta, [("/status", good_status, T)])
    summary, code = bag_analyzer.summarize_reader(
        reader, "/tmp/bag", "auto", [], message_class_resolver=resolver,
    )
    assert code == 2 and summary["ok"] is False
    assert summary["read_errors"] == 1
    assert summary["topics"]["/status"]["analysis"] == "count_only"
    assert "get_all_topics_and_types" in summary["error_details"][0]["error"]

    # Unknown message type name from get_message: counted per message, no crash.
    def failing_resolver(type_name):
        raise ModuleNotFoundError(f"No module named '{type_name}'")

    reader = Reader(status_meta, [("/status", good_status, T), ("/status", good_status, T + 1)])
    summary, code = bag_analyzer.summarize_reader(
        reader, "/tmp/bag", "auto", [], message_class_resolver=failing_resolver,
    )
    assert code == 2
    assert summary["deserialization_errors"] == 2
    assert summary["topics"]["/status"]["count"] == 2
    assert summary["topics"]["/status"]["decoded_count"] == 0
    assert all("ModuleNotFoundError" in d["error"] for d in summary["error_details"])


def test_bag_analyzer_error_details_are_bounded():
    ns = types.SimpleNamespace
    metadata = [ns(name="/status", type="dji_rd2484r_msgs/msg/RadarStatus")]
    messages = [("/status", b"bad", index * 1000) for index in range(130)]

    class Reader:
        def __init__(self):
            self.index = 0

        def get_all_topics_and_types(self):
            return metadata

        def has_next(self):
            return self.index < len(messages)

        def read_next(self):
            item = messages[self.index]
            self.index += 1
            return item

    class BadMessage:
        def deserialize(self, data):
            raise ValueError("cannot decode")

    summary, code = bag_analyzer.summarize_reader(
        Reader(), "/tmp/bag", "auto", [], message_class_resolver=lambda type_name: BadMessage,
    )
    assert code == 2
    assert summary["message_count"] == 130
    assert summary["deserialization_errors"] == 130
    assert summary["topics"]["/status"]["deserialization_errors"] == 130
    assert len(summary["error_details"]) == bag_analyzer.ERROR_DETAIL_LIMIT == 100
    assert summary["error_details_truncated"] is True
    assert summary["error_details"][-1]["message_index"] == 99


def test_open_reader_retries_explicit_storage_ids(monkeypatch):
    calls = []

    def make_fake_module(failing_ids):
        module = types.ModuleType("rosbag2_py")

        class StorageOptions:
            def __init__(self, uri, storage_id):
                self.uri = uri
                self.storage_id = storage_id

        class ConverterOptions:
            def __init__(self, input_serialization_format, output_serialization_format):
                self.input_serialization_format = input_serialization_format
                self.output_serialization_format = output_serialization_format

        class SequentialReader:
            def open(self, storage_options, converter_options):
                calls.append((
                    storage_options.uri,
                    storage_options.storage_id,
                    converter_options.input_serialization_format,
                    converter_options.output_serialization_format,
                ))
                if storage_options.storage_id in failing_ids:
                    raise RuntimeError(f"cannot open storage_id={storage_options.storage_id!r}")
                self.opened_with = storage_options.storage_id

        module.StorageOptions = StorageOptions
        module.ConverterOptions = ConverterOptions
        module.SequentialReader = SequentialReader
        return module

    # Auto detection fails (RuntimeError) -> sqlite3 succeeds.
    monkeypatch.setitem(sys.modules, "rosbag2_py", make_fake_module({""}))
    reader, label, attempts = bag_analyzer.open_reader("/tmp/some_bag")
    assert label == "sqlite3" and reader.opened_with == "sqlite3"
    assert calls == [
        ("/tmp/some_bag", "", "cdr", "cdr"),
        ("/tmp/some_bag", "sqlite3", "cdr", "cdr"),
    ]
    assert len(attempts) == 1 and attempts[0]["storage_id"] == "auto"
    assert "RuntimeError" in attempts[0]["error"]

    # Auto and sqlite3 fail -> mcap succeeds.
    calls.clear()
    monkeypatch.setitem(sys.modules, "rosbag2_py", make_fake_module({"", "sqlite3"}))
    reader, label, attempts = bag_analyzer.open_reader("/tmp/mcap_bag")
    assert label == "mcap" and reader.opened_with == "mcap"
    assert [call[1] for call in calls] == ["", "sqlite3", "mcap"]
    assert [a["storage_id"] for a in attempts] == ["auto", "sqlite3"]

    # All attempts fail -> BagOpenError carrying all three attempts.
    calls.clear()
    monkeypatch.setitem(sys.modules, "rosbag2_py", make_fake_module({"", "sqlite3", "mcap"}))
    with pytest.raises(bag_analyzer.BagOpenError) as excinfo:
        bag_analyzer.open_reader("/tmp/broken_bag")
    assert [call[1] for call in calls] == ["", "sqlite3", "mcap"]
    assert [a["storage_id"] for a in excinfo.value.attempts] == ["auto", "sqlite3", "mcap"]
