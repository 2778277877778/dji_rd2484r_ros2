#!/usr/bin/env python3
"""Offline inspector for captured RD2484R radar UDP datagrams.

This tool is deliberately dependency-free (Python standard library only) so it
can be used before a ROS 2 environment is sourced, and through
``ros2 run dji_rd2484r_tools data_inspector.py`` once the package is installed.

It implements the same strict wire validation as ``rd2484r_core``:

* outer DJI DUML V2 framing (magic, masks, declared length, header CRC8 and
  payload CRC16), with ``msg_id == 0x00F0`` decoded and other valid message
  ids (for example ``0x1E61``) counted as ignored;
* raw ``0x00F0`` inner payloads starting with ``03 10 07`` (tooling/tests);
* inner 19-byte blackbox header, length, both sum8 checks and per-record
  physical range validation.  Any failure rejects the whole datagram.

Exit codes: 0 = processed with no rejected datagram (ignored datagrams are
allowed), 2 = at least one datagram was rejected, 1 = I/O or usage error.
"""

from __future__ import annotations

import argparse
import csv
import json
import math
import os
import struct
import sys

PROG = "data_inspector.py"

# ---------------------------------------------------------------------------
# Protocol constants (keep in sync with rd2484r_core)
# ---------------------------------------------------------------------------
DJI_V2_MAGIC = 0x55
DJI_V2_HEADER_SIZE = 27
DJI_V2_MIN_FRAME_SIZE = 29
DJI_V2_MAX_FRAME_SIZE = 65535
DJI_V2_HEADER_CRC_COVERED = 23
MSG_BLACKBOX_V2 = 0x00F0
MSG_PERCEPTION_V2 = 0x1E61

BLACKBOX_HEADER_SIZE = 19
BLACKBOX_RECORD_SIZE = 12
BLACKBOX_MAX_RECORDS = 65532 // BLACKBOX_RECORD_SIZE  # 5461
BLACKBOX_MAGIC = b"\x03\x10\x07"

TWO_PI = 2.0 * math.pi
ELEVATION_STORED_OFFSET_RAD = 6.28319
AZIMUTH_BIN_COUNT = 360
ELEVATION_TOLERANCE_RAD = 1e-6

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


class WireError(ValueError):
    """Raised when a datagram violates the observed wire format."""


# ---------------------------------------------------------------------------
# Checksums
# ---------------------------------------------------------------------------
def crc8_dji(data) -> int:
    """DJI header CRC8: reflected polynomial 0x8C, init 0x77."""
    crc = 0x77
    for byte in data:
        crc ^= byte
        for _ in range(8):
            crc = ((crc >> 1) ^ 0x8C) if (crc & 1) else (crc >> 1)
    return crc & 0xFF


def crc16_dji(data) -> int:
    """DJI payload CRC16: reflected polynomial 0x8408, init 0x3692."""
    crc = 0x3692
    for byte in data:
        crc ^= byte
        for _ in range(8):
            crc = ((crc >> 1) ^ 0x8408) if (crc & 1) else (crc >> 1)
    return crc & 0xFFFF


def sum8(data) -> int:
    return sum(data) & 0xFF


# ---------------------------------------------------------------------------
# Geometry helpers (same arithmetic order as rd2484r_core/src/coordinate.cpp)
# ---------------------------------------------------------------------------
def normalize_azimuth_rad(azimuth_rad: float) -> float:
    """Wrap an angle to [-pi, pi)."""
    if not math.isfinite(azimuth_rad):
        return float("nan")
    wrapped = math.fmod(azimuth_rad + math.pi, TWO_PI)
    if wrapped < 0.0:
        wrapped += TWO_PI
    return wrapped - math.pi


def azimuth_to_0_2pi(azimuth_rad: float) -> float:
    wrapped = math.fmod(azimuth_rad, TWO_PI)
    if wrapped < 0.0:
        wrapped += TWO_PI
    return wrapped


def observed_azimuth_bins(azimuths, bin_count: int = AZIMUTH_BIN_COUNT) -> int:
    """Count occupied azimuth bins over [0, 360) degrees (core default: 360)."""
    if bin_count <= 0:
        return 0
    seen = set()
    for az in azimuths:
        if not math.isfinite(az):
            continue
        wrapped = azimuth_to_0_2pi(az)
        index = int(math.floor(wrapped / TWO_PI * bin_count))
        if index >= bin_count:
            index = bin_count - 1
        elif index < 0:
            index = 0
        seen.add(index)
    return len(seen)


def azimuth_gap_stats(azimuths):
    """Return (largest_gap_deg, gap_start_deg, gap_end_deg) with wrap-around.

    Azimuths are sorted by nearest echo in [0, 360).  For a frame without any
    echo the whole circle is empty: (360.0, 0.0, 0.0), matching
    rd2484r_core::find_azimuth_gaps.
    """
    if not azimuths:
        return 360.0, 0.0, 0.0
    degrees = sorted(azimuth_to_0_2pi(az) * 180.0 / math.pi for az in azimuths)
    best_width = -1.0
    best_start = degrees[0]
    best_end = degrees[0]
    count = len(degrees)
    for i, start in enumerate(degrees):
        raw_end = degrees[i + 1] if i + 1 < count else degrees[0] + 360.0
        width = raw_end - start
        if width > best_width:
            best_width = width
            best_start = start
            best_end = math.fmod(raw_end, 360.0)
    return best_width, best_start, best_end


# ---------------------------------------------------------------------------
# Wire decoding
# ---------------------------------------------------------------------------
def parse_dji_v2_frame(data: bytes) -> dict:
    """Validate and strip one outer DJI V2 frame."""
    size = len(data)
    if size == 0:
        raise WireError("empty V2 frame")
    if size < DJI_V2_MIN_FRAME_SIZE:
        raise WireError(
            f"V2 frame shorter than 29 bytes ({size} bytes)"
        )
    if (
        data[0] != DJI_V2_MAGIC
        or (data[1] & 0x3F) != 0x18
        or (data[2] & 0xFC) != 0x08
    ):
        raise WireError("not a DJI V2 frame (magic/mask mismatch)")
    total_len = data[3] | (data[4] << 8)
    if total_len != size:
        raise WireError(f"V2 total_len {total_len} != input size {size}")
    header_crc = crc8_dji(data[:DJI_V2_HEADER_CRC_COVERED])
    if header_crc != data[23]:
        raise WireError(
            f"V2 header CRC8 mismatch (header 0x{data[23]:02X}, computed 0x{header_crc:02X})"
        )
    trailer_off = size - 2
    expected_crc16 = data[trailer_off] | (data[trailer_off + 1] << 8)
    actual_crc16 = crc16_dji(data[:trailer_off])
    if actual_crc16 != expected_crc16:
        raise WireError(
            f"V2 payload CRC16 mismatch (trailer 0x{expected_crc16:04X}, "
            f"computed 0x{actual_crc16:04X})"
        )
    seq = struct.unpack_from("<I", data, 7)[0]
    sender = struct.unpack_from("<H", data, 12)[0]
    receiver = struct.unpack_from("<H", data, 18)[0]
    msg_id = (data[24] << 8) | data[25]
    payload = bytes(data[DJI_V2_HEADER_SIZE:trailer_off])
    return {
        "seq": seq,
        "sender": sender,
        "receiver": receiver,
        "msg_id": msg_id,
        "payload": payload,
    }


def decode_blackbox_0x00f0(payload: bytes) -> dict:
    """Strictly decode one inner 0x00F0 blackbox payload (19-byte header + records)."""
    size = len(payload)
    if size == 0:
        raise WireError("empty 0x00F0 payload")
    if size < BLACKBOX_HEADER_SIZE:
        raise WireError(
            f"0x00F0 payload shorter than 19-byte header ({size} bytes)"
        )
    if payload[0:3] != BLACKBOX_MAGIC:
        raise WireError("0x00F0 magic 03 10 07 not found")

    seq = struct.unpack_from("<H", payload, 3)[0]
    timestamp_a_us = struct.unpack_from("<I", payload, 5)[0]
    timestamp_b_us = struct.unpack_from("<I", payload, 9)[0]
    record_bytes = struct.unpack_from("<H", payload, 13)[0]
    ring_head = payload[15]
    batch_count = payload[16]
    record_checksum = payload[17]
    header_checksum = payload[18]

    if record_bytes % BLACKBOX_RECORD_SIZE != 0:
        raise WireError(
            f"0x00F0 record_bytes {record_bytes} is not a multiple of 12"
        )
    record_count = record_bytes // BLACKBOX_RECORD_SIZE
    declared = BLACKBOX_HEADER_SIZE + record_bytes
    if declared != size:
        raise WireError(
            f"0x00F0 declared length {declared} != payload size {size}"
        )
    if record_count > BLACKBOX_MAX_RECORDS:
        raise WireError(
            f"0x00F0 record count {record_count} exceeds {BLACKBOX_MAX_RECORDS}"
        )

    record_sum = sum8(payload[BLACKBOX_HEADER_SIZE:BLACKBOX_HEADER_SIZE + record_bytes])
    if record_sum != record_checksum:
        raise WireError(
            f"0x00F0 record sum8 mismatch (header {record_checksum}, computed {record_sum})"
        )
    header_sum = sum8(payload[1:18])
    if header_sum != header_checksum:
        raise WireError(
            f"0x00F0 header sum8 mismatch (header {header_checksum}, computed {header_sum})"
        )

    points = []
    for i in range(record_count):
        offset = BLACKBOX_HEADER_SIZE + i * BLACKBOX_RECORD_SIZE
        c0, c1, c2, c3, c4, c5 = struct.unpack_from("<6H", payload, offset)

        if c0 > 6283:
            raise WireError(
                f"0x00F0 record {i} azimuth {c0} mrad outside [0, 6283]"
            )
        az_unwrapped = c0 / 1000.0
        elevation = c1 / 1000.0 - ELEVATION_STORED_OFFSET_RAD
        range_m = c2 / 1000.0
        if c2 == 0:
            raise WireError(f"0x00F0 record {i} has zero slant range")
        if (
            not math.isfinite(elevation)
            or elevation < -math.pi / 2.0 - ELEVATION_TOLERANCE_RAD
            or elevation > math.pi / 2.0 + ELEVATION_TOLERANCE_RAD
        ):
            raise WireError(
                f"0x00F0 record {i} elevation {elevation!r} rad outside [-pi/2, pi/2]"
            )

        azimuth = normalize_azimuth_rad(az_unwrapped)
        horizontal = range_m * math.cos(elevation)
        x_m = horizontal * math.cos(azimuth)
        y_m = horizontal * math.sin(azimuth)
        z_m = range_m * math.sin(elevation)
        points.append(
            {
                "azimuth_raw_rad": az_unwrapped,
                "azimuth_rad": azimuth,
                "elevation_rad": elevation,
                "range_m": range_m,
                "x_m": x_m,
                "y_m": y_m,
                "z_m": z_m,
                "c3": c3,
                "c4": c4,
                "c5": c5,
            }
        )

    return {
        "seq": seq,
        "timestamp_a_us": timestamp_a_us,
        "timestamp_b_us": timestamp_b_us,
        "record_bytes": record_bytes,
        "ring_head": ring_head,
        "batch_count": batch_count,
        "points": points,
    }


def classify_datagram(payload: bytes) -> dict:
    """Classify one UDP payload: accepted 0x00F0, ignored other V2, or rejected."""
    if len(payload) == 0:
        return {"kind": "rejected", "error": "empty UDP datagram"}
    if payload[0] == DJI_V2_MAGIC:
        try:
            frame = parse_dji_v2_frame(payload)
        except WireError as exc:
            return {"kind": "rejected", "error": str(exc)}
        if frame["msg_id"] != MSG_BLACKBOX_V2:
            return {
                "kind": "ignored",
                "msg_id": frame["msg_id"],
                "reason": f"unsupported DJI V2 msg_id 0x{frame['msg_id']:04X}",
            }
        try:
            decoded = decode_blackbox_0x00f0(frame["payload"])
        except WireError as exc:
            return {"kind": "rejected", "error": str(exc)}
        return {
            "kind": "accepted",
            "outer_seq": frame["seq"],
            "decoded": decoded,
        }
    if len(payload) >= 3 and payload[0:3] == BLACKBOX_MAGIC:
        try:
            decoded = decode_blackbox_0x00f0(payload)
        except WireError as exc:
            return {"kind": "rejected", "error": str(exc)}
        return {"kind": "accepted", "outer_seq": None, "decoded": decoded}
    return {
        "kind": "rejected",
        "error": (
            "datagram is neither a DJI V2 frame (0x55...) nor a raw 0x00F0 payload"
        ),
    }


# ---------------------------------------------------------------------------
# Per-frame and per-point summaries
# ---------------------------------------------------------------------------
def _min_max(values):
    if not values:
        return None, None
    return min(values), max(values)


def build_coverage_summary(azimuths, frames) -> dict:
    """Union-of-echoes coverage across all accepted frames.

    Individual scans are sparse: a single frame may not contain echoes at the
    edges of the sensor's total coverage.  This union therefore answers "what
    does the capture cover?" while each ``frames[i]`` entry keeps its own
    frame-local gap and bin count.
    """
    unique_azimuths = list(set(azimuths))
    raw_mins = [f["azimuth_min_rad"] for f in frames if f["azimuth_min_rad"] is not None]
    raw_maxs = [f["azimuth_max_rad"] for f in frames if f["azimuth_max_rad"] is not None]
    norm_mins = [
        f["normalized_azimuth_min_rad"] for f in frames
        if f["normalized_azimuth_min_rad"] is not None
    ]
    norm_maxs = [
        f["normalized_azimuth_max_rad"] for f in frames
        if f["normalized_azimuth_max_rad"] is not None
    ]
    largest_gap_deg, gap_start_deg, gap_end_deg = azimuth_gap_stats(unique_azimuths)
    return {
        "frame_count": len(frames),
        "azimuth_bin_count": AZIMUTH_BIN_COUNT,
        "observed_azimuth_bins": observed_azimuth_bins(unique_azimuths, AZIMUTH_BIN_COUNT),
        "largest_gap_deg": largest_gap_deg,
        "gap_start_deg": gap_start_deg,
        "gap_end_deg": gap_end_deg,
        "azimuth_min_rad": min(raw_mins) if raw_mins else None,
        "azimuth_max_rad": max(raw_maxs) if raw_maxs else None,
        "normalized_azimuth_min_rad": min(norm_mins) if norm_mins else None,
        "normalized_azimuth_max_rad": max(norm_maxs) if norm_maxs else None,
    }


def build_frame_summary(index: int, outer_seq, decoded: dict) -> dict:
    points = decoded["points"]
    raw_az = [p["azimuth_raw_rad"] for p in points]
    norm_az = [p["azimuth_rad"] for p in points]
    elevations = [p["elevation_rad"] for p in points]
    ranges = [p["range_m"] for p in points]
    c3 = [p["c3"] for p in points]
    c4 = [p["c4"] for p in points]
    c5 = [p["c5"] for p in points]

    az_raw_min, az_raw_max = _min_max(raw_az)
    az_norm_min, az_norm_max = _min_max(norm_az)
    el_min, el_max = _min_max(elevations)
    range_min, range_max = _min_max(ranges)
    c3_min, c3_max = _min_max(c3)
    c4_min, c4_max = _min_max(c4)
    c5_min, c5_max = _min_max(c5)
    largest_gap_deg, gap_start_deg, gap_end_deg = azimuth_gap_stats(norm_az)

    return {
        "index": index,
        "outer_seq": outer_seq,
        "seq": decoded["seq"],
        "points": len(points),
        "checksums_ok": True,
        "azimuth_min_rad": az_raw_min,
        "azimuth_max_rad": az_raw_max,
        "normalized_azimuth_min_rad": az_norm_min,
        "normalized_azimuth_max_rad": az_norm_max,
        "elevation_min_rad": el_min,
        "elevation_max_rad": el_max,
        "range_min_m": range_min,
        "range_max_m": range_max,
        "c3_min": c3_min,
        "c3_max": c3_max,
        "c4_min": c4_min,
        "c4_max": c4_max,
        "c5_min": c5_min,
        "c5_max": c5_max,
        "observed_azimuth_bins": observed_azimuth_bins(norm_az, AZIMUTH_BIN_COUNT),
        "largest_gap_deg": largest_gap_deg,
        "gap_start_deg": gap_start_deg,
        "gap_end_deg": gap_end_deg,
        "timestamp_a_us": decoded["timestamp_a_us"],
        "timestamp_b_us": decoded["timestamp_b_us"],
    }


def point_to_public(frame_index: int, seq: int, point: dict) -> dict:
    """Point dict with exactly the keys of the CSV header (plus frame/seq)."""
    return {
        "frame_index": frame_index,
        "seq": seq,
        "azimuth_rad": point["azimuth_rad"],
        "elevation_rad": point["elevation_rad"],
        "range_m": point["range_m"],
        "x_m": point["x_m"],
        "y_m": point["y_m"],
        "z_m": point["z_m"],
        "c3": point["c3"],
        "c4": point["c4"],
        "c5": point["c5"],
    }


# ---------------------------------------------------------------------------
# Input readers (each yields (payload, read_error) per datagram)
# ---------------------------------------------------------------------------
def detect_format(path: str) -> str:
    suffix = os.path.splitext(path)[1].lower()
    if suffix == ".bin":
        return "bin"
    if suffix in (".jsonl", ".ndjson"):
        return "jsonl"
    raise ValueError(
        f"unsupported input format {suffix or '(no extension)'!r}: expected .bin or .jsonl"
    )


def iter_bin_records(path: str, limit):
    """Yield (payload, read_error) from repeated u32-LE-length-prefixed datagrams."""
    with open(path, "rb") as handle:
        size = os.fstat(handle.fileno()).st_size
        offset = 0
        index = 0
        while limit is None or index < limit:
            if offset >= size:
                return
            prefix = handle.read(4)
            if len(prefix) < 4:
                yield (
                    b"",
                    f"truncated .bin stream at offset {offset}: incomplete length prefix "
                    f"({len(prefix)} of 4 bytes)",
                )
                return
            length = struct.unpack("<I", prefix)[0]
            record_offset = offset
            offset += 4
            remaining = size - offset
            if length > remaining:
                yield (
                    b"",
                    f"truncated .bin stream at offset {record_offset}: length prefix declares "
                    f"{length} bytes but only {remaining} remain",
                )
                return
            payload = handle.read(length)
            if len(payload) != length:
                yield (
                    b"",
                    f"truncated .bin stream at offset {record_offset}: length prefix declares "
                    f"{length} bytes but only {len(payload)} remain",
                )
                return
            offset += length
            index += 1
            yield payload, None


def parse_hex_payload(text: str) -> bytes:
    compact = "".join(text.split())
    if compact[:2].lower() == "0x":
        compact = compact[2:]
    if len(compact) % 2 != 0:
        raise ValueError(f"hex payload has odd length ({len(compact)} nibbles)")
    try:
        return bytes.fromhex(compact)
    except ValueError:
        raise ValueError("invalid hex payload (non-hex characters)") from None


def _parse_jsonl_line(line: str, lineno: int):
    def bad(message):
        return None, f"JSONL line {lineno}: {message}"

    if line.startswith("{"):
        try:
            obj = json.loads(line)
        except json.JSONDecodeError as exc:
            return bad(f"invalid JSON ({exc.msg} at column {exc.colno})")
        if not isinstance(obj, dict):
            return bad("JSON value is not an object")
        text = None
        for key in ("payload_hex", "hex"):
            if key in obj and obj[key] is not None:
                text = obj[key]
                break
        if text is None:
            return bad("JSON object lacks 'payload_hex' or 'hex'")
        if not isinstance(text, str):
            return bad("'payload_hex'/'hex' must be a hex string")
        try:
            return parse_hex_payload(text), None
        except ValueError as exc:
            return bad(str(exc))
    try:
        return parse_hex_payload(line), None
    except ValueError as exc:
        return bad(str(exc))


def iter_jsonl_records(path: str, limit):
    """Yield (payload, read_error) from a JSONL file.

    Blank lines and lines starting with '#' or '//' are comments.  Every other
    line is either a raw hex payload or a JSON object with ``payload_hex`` or
    ``hex``; any other keys (such as ``seq``) are ignored.
    """
    with open(path, "r", encoding="utf-8-sig") as handle:
        index = 0
        for lineno, raw_line in enumerate(handle, 1):
            if limit is not None and index >= limit:
                return
            line = raw_line.strip()
            if not line or line.startswith("#") or line.startswith("//"):
                continue
            payload, error = _parse_jsonl_line(line, lineno)
            index += 1
            yield (payload if payload is not None else b""), error


# ---------------------------------------------------------------------------
# Human-readable rendering
# ---------------------------------------------------------------------------
def _span(lo, hi, spec=".3f"):
    if lo is None or hi is None:
        return "n/a"
    return f"{lo:{spec}}..{hi:{spec}}"


def _overall(frames, key_min, key_max):
    lows = [f[key_min] for f in frames if f[key_min] is not None]
    highs = [f[key_max] for f in frames if f[key_max] is not None]
    if not lows or not highs:
        return None, None
    return min(lows), max(highs)


def format_human(result: dict) -> str:
    frames = result["frames"]
    lines = []
    lines.append("RD2484R data inspector")
    lines.append(f"  input:     {result['input']}")
    lines.append(f"  format:    {result['format']}")
    lines.append(
        f"  datagrams: {result['datagrams']}  accepted={result['accepted']} "
        f"ignored={result['ignored']} rejected={result['rejected']}"
    )
    lines.append(
        f"  accepted points: {result['total_points']} in {len(frames)} frame(s)"
    )

    if frames:
        lines.append("")
        lines.append(
            "Accepted frames "
            f"(azimuth bins: {AZIMUTH_BIN_COUNT} equal bins over [0, 360) deg; "
            "gap: largest nearest-echo gap with wrap):"
        )
        header = (
            f"{'idx':>4} {'outer_seq':>10} {'seq':>6} {'pts':>5} {'checksums':>9} "
            f"{'az_raw[rad]':>17} {'az_norm[rad]':>20} {'el[rad]':>18} "
            f"{'range[m]':>18} {'bins':>4} {'gap[deg]':>8} "
            f"{'gap start->end[deg]':>24} {'ts_a_us':>10} {'ts_b_us':>10}"
        )
        lines.append(header)
        for f in frames:
            outer = "n/a" if f["outer_seq"] is None else str(f["outer_seq"])
            gap_desc = f"{f['largest_gap_deg']:.2f} {f['gap_start_deg']:.2f}->{f['gap_end_deg']:.2f}"
            lines.append(
                f"{f['index']:>4} {outer:>10} {f['seq']:>6} {f['points']:>5} "
                f"{'ok' if f['checksums_ok'] else 'bad':>9} "
                f"{_span(f['azimuth_min_rad'], f['azimuth_max_rad']):>17} "
                f"{_span(f['normalized_azimuth_min_rad'], f['normalized_azimuth_max_rad']):>20} "
                f"{_span(f['elevation_min_rad'], f['elevation_max_rad']):>18} "
                f"{_span(f['range_min_m'], f['range_max_m']):>18} "
                f"{f['observed_azimuth_bins']:>4} {f['largest_gap_deg']:>8.2f} "
                f"{gap_desc:>24} {f['timestamp_a_us']:>10} {f['timestamp_b_us']:>10}"
            )

    lines.append("")
    lines.append("Rejected datagrams: " + (str(len(result["rejected_details"])) if result["rejected_details"] else "none"))
    for detail in result["rejected_details"]:
        lines.append(f"  [{detail['index']}] {detail['error']}")

    lines.append("Ignored datagrams: " + (str(len(result["ignored_details"])) if result["ignored_details"] else "none"))
    for detail in result["ignored_details"]:
        lines.append(f"  [{detail['index']}] {detail['reason']}")

    lines.append("")
    lines.append("Aggregate statistics (accepted frames only):")
    if frames:
        counts = [f["points"] for f in frames]
        non_empty = [c for c in counts if c > 0]
        lines.append(
            f"  points/frame: min={min(counts)} mean={sum(counts) / len(counts):.3f} "
            f"max={max(counts)} (non-empty frames: {len(non_empty)}/{len(frames)})"
        )
        az_raw = _overall(frames, "azimuth_min_rad", "azimuth_max_rad")
        az_norm = _overall(frames, "normalized_azimuth_min_rad", "normalized_azimuth_max_rad")
        el = _overall(frames, "elevation_min_rad", "elevation_max_rad")
        rg = _overall(frames, "range_min_m", "range_max_m")
        c3 = _overall(frames, "c3_min", "c3_max")
        c4 = _overall(frames, "c4_min", "c4_max")
        c5 = _overall(frames, "c5_min", "c5_max")
        lines.append(f"  raw azimuth [rad]:        {_span(az_raw[0], az_raw[1])}")
        lines.append(f"  normalized azimuth [rad]: {_span(az_norm[0], az_norm[1])}")
        lines.append(f"  elevation [rad]:          {_span(el[0], el[1])}")
        lines.append(f"  slant range [m]:          {_span(rg[0], rg[1])}")
        lines.append(f"  c3 (raw amplitude):       {_span(c3[0], c3[1])}")
        lines.append(f"  c4 (secondary metric):    {_span(c4[0], c4[1])}")
        lines.append(f"  c5 (within-frame us):     {_span(c5[0], c5[1])}")
        worst = max(frames, key=lambda f: f["largest_gap_deg"])
        coverage = result["coverage"]
        lines.append(
            f"  observed azimuth bins:    per frame {min(f['observed_azimuth_bins'] for f in frames)}.."
            f"{max(f['observed_azimuth_bins'] for f in frames)} of {AZIMUTH_BIN_COUNT}; "
            f"union of all echoes {coverage['observed_azimuth_bins']} of {AZIMUTH_BIN_COUNT}"
        )
        lines.append(
            f"  largest per-frame gap:    {worst['largest_gap_deg']:.3f} deg "
            f"(frame {worst['index']}, {worst['gap_start_deg']:.3f} -> {worst['gap_end_deg']:.3f} deg)"
        )
        lines.append(
            f"  coverage gap (all echoes): {coverage['largest_gap_deg']:.3f} deg "
            f"({coverage['gap_start_deg']:.3f} -> {coverage['gap_end_deg']:.3f} deg)"
        )
        lines.append(
            "  timestamps:               frame-local counters only (no UTC); "
            f"timestamp_a_us {min(f['timestamp_a_us'] for f in frames)}.."
            f"{max(f['timestamp_a_us'] for f in frames)}, timestamp_b_us "
            f"{min(f['timestamp_b_us'] for f in frames)}.."
            f"{max(f['timestamp_b_us'] for f in frames)}"
        )
    else:
        lines.append("  no accepted frames")

    if "points" in result:
        lines.append("")
        lines.append(f"Decoded points (first {len(result['points'])}):")
        for point in result["points"]:
            lines.append("  " + json.dumps(point, ensure_ascii=False, allow_nan=False))

    lines.append("")
    if result["rejected"]:
        lines.append(
            f"RESULT: FAIL - {result['rejected']} datagram(s) rejected, "
            f"{result['accepted']} accepted, {result['ignored']} ignored"
        )
    else:
        lines.append(
            f"RESULT: OK - {result['accepted']} accepted, {result['ignored']} ignored, "
            f"{result['total_points']} points"
        )
    return "\n".join(lines)


# ---------------------------------------------------------------------------
# CLI
# ---------------------------------------------------------------------------
class _ArgumentParser(argparse.ArgumentParser):
    """ArgumentParser whose usage errors exit 1 (2 means rejected datagrams)."""

    def error(self, message):
        self.print_usage(sys.stderr)
        self.exit(1, f"{self.prog}: error: {message}\n")


def build_parser() -> argparse.ArgumentParser:
    parser = _ArgumentParser(
        prog=PROG,
        description=(
            "Inspect captured RD2484R radar UDP datagrams (DJI DUML V2 + 0x00F0 blackbox). "
            "Pure Python standard library; works standalone or via ros2 run."
        ),
        epilog=(
            "Input formats: .bin = repeated u32 LE length + UDP payload; .jsonl = one raw hex "
            "payload or JSON object (payload_hex/hex) per line, '#' comments allowed. "
            "Exit codes: 0 ok (ignored datagrams allowed), 2 any rejected datagram, "
            "1 I/O or usage error."
        ),
    )
    parser.add_argument("input", help="capture file to inspect (.bin or .jsonl)")
    parser.add_argument(
        "--json",
        action="store_true",
        help="print exactly one JSON object on stdout (no other stdout output)",
    )
    parser.add_argument(
        "--limit",
        type=int,
        default=None,
        metavar="N",
        help="process at most the first N datagrams",
    )
    parser.add_argument(
        "--dump-points",
        type=int,
        default=None,
        metavar="N",
        help=(
            "show the first N decoded point dicts (human section, or a 'points' array in "
            "JSON mode)"
        ),
    )
    parser.add_argument(
        "--csv",
        default=None,
        metavar="PATH",
        help="write all accepted decoded points to PATH as CSV",
    )
    return parser


def run_inspection(args) -> int:
    try:
        input_format = detect_format(args.input)
    except ValueError as exc:
        print(f"error: {exc}", file=sys.stderr)
        return 1

    frames = []
    rejected_details = []
    ignored_details = []
    dumped_points = []
    coverage_azimuths = set()
    datagrams = 0
    accepted = 0
    ignored = 0
    rejected = 0
    total_points = 0

    csv_handle = None
    csv_writer = None
    csv_path = args.csv
    if csv_path is not None:
        try:
            csv_handle = open(csv_path, "w", encoding="utf-8", newline="")
            csv_writer = csv.writer(csv_handle, lineterminator="\n")
            csv_writer.writerow(CSV_HEADER)
        except OSError as exc:
            print(f"error: cannot write CSV '{csv_path}': {exc}", file=sys.stderr)
            if csv_handle is not None:
                csv_handle.close()
            return 1

    dump_count = args.dump_points
    try:
        if input_format == "bin":
            records = iter_bin_records(args.input, args.limit)
        else:
            records = iter_jsonl_records(args.input, args.limit)

        for index, (payload, read_error) in enumerate(records):
            datagrams += 1
            if read_error is not None:
                rejected += 1
                rejected_details.append({"index": index, "error": read_error})
                continue

            outcome = classify_datagram(payload)
            kind = outcome["kind"]
            if kind == "rejected":
                rejected += 1
                rejected_details.append({"index": index, "error": outcome["error"]})
                continue
            if kind == "ignored":
                ignored += 1
                ignored_details.append(
                    {
                        "index": index,
                        "msg_id": outcome["msg_id"],
                        "reason": outcome["reason"],
                    }
                )
                continue

            accepted += 1
            decoded = outcome["decoded"]
            points = decoded["points"]
            frame = build_frame_summary(index, outcome["outer_seq"], decoded)
            frames.append(frame)
            total_points += len(points)
            for point in points:
                coverage_azimuths.add(point["azimuth_rad"])

            if csv_writer is not None:
                seq = decoded["seq"]
                for point in points:
                    csv_writer.writerow(
                        [
                            index,
                            seq,
                            point["azimuth_rad"],
                            point["elevation_rad"],
                            point["range_m"],
                            point["x_m"],
                            point["y_m"],
                            point["z_m"],
                            point["c3"],
                            point["c4"],
                            point["c5"],
                        ]
                    )

            if dump_count is not None and len(dumped_points) < dump_count:
                seq = decoded["seq"]
                for point in points:
                    if len(dumped_points) >= dump_count:
                        break
                    dumped_points.append(point_to_public(index, seq, point))
    except (OSError, UnicodeDecodeError) as exc:
        print(f"error: failed to read '{args.input}': {exc}", file=sys.stderr)
        return 1
    finally:
        if csv_handle is not None:
            try:
                csv_handle.close()
            except OSError:
                pass

    result = {
        "input": args.input,
        "format": input_format,
        "datagrams": datagrams,
        "accepted": accepted,
        "ignored": ignored,
        "rejected": rejected,
        "total_points": total_points,
        "frames": frames,
        "rejected_details": rejected_details,
        "ignored_details": ignored_details,
        # Union-of-echoes coverage across accepted frames (see
        # build_coverage_summary); per-frame gaps/bins remain frame-local.
        "coverage": build_coverage_summary(coverage_azimuths, frames),
    }
    if dump_count is not None:
        result["points"] = dumped_points

    if args.json:
        try:
            output = json.dumps(result, indent=2, ensure_ascii=False, allow_nan=False)
        except ValueError as exc:  # defensive: wire values should never be NaN
            print(f"error: cannot serialize JSON output: {exc}", file=sys.stderr)
            return 1
        print(output)
    else:
        print(format_human(result))

    return 2 if rejected > 0 else 0


def main(argv=None) -> int:
    parser = build_parser()
    args = parser.parse_args(argv)
    if args.limit is not None and args.limit < 0:
        parser.error("--limit must be >= 0")
    if args.dump_points is not None and args.dump_points < 0:
        parser.error("--dump-points must be >= 0")
    return run_inspection(args)


if __name__ == "__main__":
    sys.exit(main())
