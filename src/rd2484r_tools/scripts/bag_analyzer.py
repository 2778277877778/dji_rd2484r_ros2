#!/usr/bin/env python3
"""Offline rosbag2 analyzer for RD2484R recordings.

The analyzer opens a rosbag2 bag with ``rosbag2_py.SequentialReader`` (CDR
deserialization), counts every topic/message and computes summary statistics
for the project's message types:

* ``dji_rd2484r_msgs/msg/RadarStatus``
* ``dji_rd2484r_msgs/msg/RadarDetectionArray``
* ``sensor_msgs/msg/PointCloud2``
* ``visualization_msgs/msg/MarkerArray``

Other topic types are counted without being deserialized.  The script needs
``rosbag2_py`` and ``rosidl_runtime_py`` (both Python dependencies of a normal
ROS 2 installation) but does not initialize ``rclpy`` and ``--help`` works
without a ROS 2 environment.

Exit codes:
  0 : bag read, not empty, all --expect-topic present, no message decode/read errors
  2 : a requested topic is missing, or at least one message failed to decode
      (or the reader failed mid-bag); summary/error statistics are still emitted
  1 : I/O or usage error (missing bag path, empty bag, ROS 2 Python packages
      unavailable, bag could not be opened)
"""

from __future__ import annotations

import argparse
import json
import os
import sys
from datetime import datetime, timezone

PROG = "bag_analyzer.py"
ERROR_DETAIL_LIMIT = 100

ANALYZED_TYPES = (
    "RadarStatus",
    "RadarDetectionArray",
    "PointCloud2",
    "MarkerArray",
)

SOURCE_KIND_NAMES = {
    0: "UNKNOWN",
    1: "SIMULATION",
    2: "RECORDED_REAL",
    3: "LIVE_READ_ONLY",
}
SOURCE_KIND_ORDER = {
    "UNKNOWN": 0,
    "SIMULATION": 1,
    "RECORDED_REAL": 2,
    "LIVE_READ_ONLY": 3,
}

LABEL_NAMES = {
    0: "unclassified",
    1: "ground",
    2: "wire",
    3: "obstacle",
}


class BagOpenError(RuntimeError):
    """Raised when a bag cannot be opened with auto, sqlite3 or mcap storage."""

    def __init__(self, message, attempts=None):
        super().__init__(message)
        self.attempts = attempts or []


class _ArgumentParser(argparse.ArgumentParser):
    """ArgumentParser whose usage errors exit 1 (2 is a data/validation failure)."""

    def error(self, message):
        self.print_usage(sys.stderr)
        self.exit(1, f"{self.prog}: error: {message}\n")


# ---------------------------------------------------------------------------
# Formatting / naming helpers
# ---------------------------------------------------------------------------
def type_basename(type_name) -> str:
    """Return the message basename from 'pkg/msg/Name' (or 'pkg.msg.Name')."""
    text = str(type_name or "").strip()
    if "/" in text:
        return text.rsplit("/", 1)[-1]
    if "." in text:
        return text.rsplit(".", 1)[-1]
    return text


def normalize_topic_name(topic) -> str:
    text = str(topic or "").strip()
    if not text:
        return text
    if not text.startswith("/"):
        return "/" + text
    return text


def source_kind_name(code: int) -> str:
    return SOURCE_KIND_NAMES.get(code, f"UNKNOWN_{code}")


def label_name(code: int) -> str:
    return LABEL_NAMES.get(code, f"unknown_{code}")


def timestamp_to_iso(timestamp_ns):
    """Convert ROS bag nanoseconds to a UTC ISO-8601 string (or None)."""
    if timestamp_ns is None:
        return None
    try:
        dt = datetime.fromtimestamp(timestamp_ns / 1_000_000_000.0, tz=timezone.utc)
    except (OverflowError, OSError, ValueError):
        return None
    return (
        f"{dt.year:04d}-{dt.month:02d}-{dt.day:02d}T"
        f"{dt.hour:02d}:{dt.minute:02d}:{dt.second:02d}."
        f"{dt.microsecond // 1000:03d}Z"
    )


def _format_exception(exc: BaseException) -> str:
    text = f"{type(exc).__name__}: {exc}"
    if len(text) > 300:
        text = text[:297] + "..."
    return text


def _bump(mapping: dict, key: str, amount: int = 1) -> None:
    mapping[key] = mapping.get(key, 0) + amount


def _ordered_source_kinds(counts: dict) -> dict:
    def sort_key(item):
        name = item[0]
        if name in SOURCE_KIND_ORDER:
            return (0, SOURCE_KIND_ORDER[name], name)
        return (1, 0, name)

    return {name: counts[name] for name in sorted(counts, key=lambda n: sort_key((n, counts[n])))}


# ---------------------------------------------------------------------------
# Per-topic accumulators
# ---------------------------------------------------------------------------
def _init_type_fields(stats: dict, base: str) -> None:
    if base == "RadarStatus":
        stats.update(
            {
                "analysis": "RadarStatus",
                "valid_count": 0,
                "connected_count": 0,
                "simulated_count": 0,
                "source_kinds": {},
                "max_rejected_packets": None,
                "max_dropped_packets": None,
                "max_last_frame_points": None,
                # Convenience alias: max of RadarStatus.last_frame_points.
                "max_points": None,
                "last_status_message": None,
            }
        )
    elif base == "RadarDetectionArray":
        stats.update(
            {
                "analysis": "RadarDetectionArray",
                "total_detections": 0,
                "simulated_arrays": 0,
                "source_kinds": {},
                "label_histogram": {
                    "unclassified": 0,
                    "ground": 0,
                    "wire": 0,
                    "obstacle": 0,
                },
                "label_known_count": 0,
                "has_confidence_count": 0,
                "mean_point_count": None,
                "min_point_count": None,
                "max_point_count": None,
                "last_seq": None,
            }
        )
    elif base == "PointCloud2":
        stats.update(
            {
                "analysis": "PointCloud2",
                "total_points": 0,
                "min_width": None,
                "max_width": None,
                "min_height": None,
                "max_height": None,
                "fields": [],
            }
        )
        stats["_field_seen"] = set()
    elif base == "MarkerArray":
        stats.update(
            {
                "analysis": "MarkerArray",
                "total_markers": 0,
                "unique_namespaces": 0,
                "namespaces": [],
            }
        )
        stats["_namespaces"] = set()
    else:
        stats["analysis"] = "count_only"


def new_topic_stats(topic: str, type_name: str) -> dict:
    """Create the mutable accumulator for one topic."""
    stats = {
        "name": topic,
        "type": str(type_name or ""),
        "analysis": "count_only",
        "count": 0,
        "decoded_count": 0,
        "deserialization_errors": 0,
        "approx_rate_hz": None,
        "first_timestamp_ns": None,
        "last_timestamp_ns": None,
        "first_timestamp_iso": None,
        "last_timestamp_iso": None,
        "_first_ns": None,
        "_last_ns": None,
    }
    _init_type_fields(stats, type_basename(type_name))
    return stats


def update_topic_stats(stats: dict, msg) -> None:
    """Accumulate one successfully deserialized message into *stats*.

    ``count``, timestamps and decode-error accounting are handled by the reader
    loop; this function updates decoded_count and the type-specific fields.
    """
    analysis = stats.get("analysis", "count_only")
    if analysis == "RadarStatus":
        code = int(getattr(msg, "source_kind", 0) or 0)
        _bump(stats["source_kinds"], source_kind_name(code))
        if bool(getattr(msg, "data_valid", False)):
            stats["valid_count"] += 1
        if bool(getattr(msg, "connected", False)):
            stats["connected_count"] += 1
        if bool(getattr(msg, "simulated", False)):
            stats["simulated_count"] += 1
        rejected = int(getattr(msg, "rejected_packets", 0) or 0)
        dropped = int(getattr(msg, "dropped_packets", 0) or 0)
        points = int(getattr(msg, "last_frame_points", 0) or 0)
        current = stats["max_rejected_packets"]
        stats["max_rejected_packets"] = rejected if current is None else max(current, rejected)
        current = stats["max_dropped_packets"]
        stats["max_dropped_packets"] = dropped if current is None else max(current, dropped)
        current = stats["max_last_frame_points"]
        stats["max_last_frame_points"] = points if current is None else max(current, points)
        stats["max_points"] = stats["max_last_frame_points"]
        status_message = getattr(msg, "status_message", None)
        if status_message is not None:
            stats["last_status_message"] = str(status_message)
        stats["decoded_count"] += 1

    elif analysis == "RadarDetectionArray":
        code = int(getattr(msg, "source_kind", 0) or 0)
        _bump(stats["source_kinds"], source_kind_name(code))
        if bool(getattr(msg, "simulated", False)):
            stats["simulated_arrays"] += 1
        detections = getattr(msg, "detections", None) or []
        count = len(detections)
        stats["total_detections"] += count
        current = stats["min_point_count"]
        stats["min_point_count"] = count if current is None else min(current, count)
        current = stats["max_point_count"]
        stats["max_point_count"] = count if current is None else max(current, count)
        histogram = stats["label_histogram"]
        for detection in detections:
            label = int(getattr(detection, "label", 0) or 0)
            _bump(histogram, label_name(label))
            if bool(getattr(detection, "label_known", False)):
                stats["label_known_count"] += 1
            if bool(getattr(detection, "has_confidence", False)):
                stats["has_confidence_count"] += 1
        seq = getattr(msg, "source_seq", None)
        if seq is not None:
            stats["last_seq"] = int(seq)
        stats["decoded_count"] += 1

    elif analysis == "PointCloud2":
        width = int(getattr(msg, "width", 0) or 0)
        height = int(getattr(msg, "height", 0) or 0)
        # PointCloud2 holds width*height points; height is 1 for unorganized clouds.
        stats["total_points"] += width * height
        current = stats["min_width"]
        stats["min_width"] = width if current is None else min(current, width)
        current = stats["max_width"]
        stats["max_width"] = width if current is None else max(current, width)
        current = stats["min_height"]
        stats["min_height"] = height if current is None else min(current, height)
        current = stats["max_height"]
        stats["max_height"] = height if current is None else max(current, height)
        seen = stats["_field_seen"]
        for field in getattr(msg, "fields", None) or []:
            name = getattr(field, "name", None)
            if name is None:
                continue
            name = str(name)
            if name not in seen:
                seen.add(name)
                stats["fields"].append(name)
        stats["decoded_count"] += 1

    elif analysis == "MarkerArray":
        markers = getattr(msg, "markers", None) or []
        stats["total_markers"] += len(markers)
        namespaces = stats["_namespaces"]
        for marker in markers:
            namespaces.add(str(getattr(marker, "ns", "")))
        stats["decoded_count"] += 1


def finalize_topic_stats(stats: dict) -> dict:
    """Return a JSON-friendly copy of *stats* with derived fields filled in."""
    out = {key: value for key, value in stats.items() if not key.startswith("_")}
    first_ns = stats.get("_first_ns")
    last_ns = stats.get("_last_ns")
    count = stats.get("count", 0)
    out["first_timestamp_ns"] = first_ns
    out["last_timestamp_ns"] = last_ns
    out["first_timestamp_iso"] = timestamp_to_iso(first_ns)
    out["last_timestamp_iso"] = timestamp_to_iso(last_ns)
    if count >= 2 and first_ns is not None and last_ns is not None and last_ns > first_ns:
        out["approx_rate_hz"] = round((count - 1) / ((last_ns - first_ns) / 1e9), 3)
    else:
        out["approx_rate_hz"] = None
    if "source_kinds" in out:
        out["source_kinds"] = _ordered_source_kinds(out["source_kinds"])
    analysis = stats.get("analysis", "count_only")
    if analysis == "RadarDetectionArray":
        decoded = stats.get("decoded_count", 0)
        out["mean_point_count"] = (
            round(stats["total_detections"] / decoded, 3) if decoded > 0 else None
        )
    elif analysis == "MarkerArray":
        namespaces = sorted(stats.get("_namespaces", set()))
        out["namespaces"] = namespaces
        out["unique_namespaces"] = len(namespaces)
    return out


# ---------------------------------------------------------------------------
# ROS 2 access (imported lazily so --help and unit helpers work without ROS)
# ---------------------------------------------------------------------------
def _load_message_class(type_name: str):
    from rosidl_runtime_py.utilities import get_message

    return get_message(type_name)


def _deserialize_message(data, cls):
    """Decode one CDR payload across rclpy versions.

    Recent rosidl Python generators no longer expose a per-message
    ``deserialize`` method; ``rclpy.serialization.deserialize_message`` is the
    supported entry point.  Keep the old instance-method fallback for
    environments that only provide the pre-Lyrical API.
    """
    try:
        from rclpy.serialization import deserialize_message
    except ImportError:
        msg = cls()
        msg.deserialize(bytes(data))
        return msg
    return deserialize_message(bytes(data), cls)


def open_reader(bag_path: str):
    """Open *bag_path* with SequentialReader, trying auto/sqlite3/mcap storage.

    Returns ``(reader, storage_label, attempts)``.  Raises BagOpenError with
    per-attempt details when all three attempts fail.  ImportError propagates
    when rosbag2_py is not installed.
    """
    import rosbag2_py

    converter_options = rosbag2_py.ConverterOptions(
        input_serialization_format="cdr",
        output_serialization_format="cdr",
    )
    attempts = []
    # Empty storage_id selects rosbag2's automatic storage detection.  Some
    # rosbag2 versions fail auto-detection (RuntimeError); retry explicit ids.
    for storage_id, label in (("", "auto"), ("sqlite3", "sqlite3"), ("mcap", "mcap")):
        try:
            reader = rosbag2_py.SequentialReader()
            storage_options = rosbag2_py.StorageOptions(uri=bag_path, storage_id=storage_id)
            reader.open(storage_options, converter_options)
            return reader, label, attempts
        except Exception as exc:  # RuntimeError and friends from the storage plugin
            attempts.append({"storage_id": label, "error": _format_exception(exc)})
    raise BagOpenError(
        "could not open bag with automatic, sqlite3 or mcap storage", attempts
    )


# ---------------------------------------------------------------------------
# Bag summarization
# ---------------------------------------------------------------------------
def _append_error(details: list, error_count: int, topic, message_index, error: str) -> None:
    if len(details) < ERROR_DETAIL_LIMIT:
        details.append(
            {
                "topic": topic,
                "message_index": message_index,
                "error": error,
            }
        )


def summarize_reader(
    reader,
    bag_path: str,
    storage_id: str,
    expected_topics=None,
    message_class_resolver=None,
):
    """Read all messages from an opened SequentialReader-like object.

    Returns ``(summary_dict, exit_code)``.  ``message_class_resolver`` defaults
    to ``rosidl_runtime_py.utilities.get_message``; it can be injected in tests.
    """
    if message_class_resolver is None:
        message_class_resolver = _load_message_class

    expected = []
    seen_expected = set()
    for topic in expected_topics or []:
        normalized = normalize_topic_name(topic)
        if normalized and normalized not in seen_expected:
            seen_expected.add(normalized)
            expected.append(normalized)

    topics = {}  # ordered by first appearance (metadata first)
    class_cache = {}
    error_details = []
    decode_errors = 0
    reader_errors = 0
    total_messages = 0
    first_global = None
    last_global = None

    def register_topic(topic: str, type_name: str) -> dict:
        if topic not in topics:
            topics[topic] = new_topic_stats(topic, type_name)
        return topics[topic]

    # Topic metadata first, so declared-but-silent topics are listed too.
    try:
        metadata = list(reader.get_all_topics_and_types() or [])
    except Exception as exc:
        metadata = []
        reader_errors += 1
        _append_error(
            error_details, reader_errors, None, None,
            "get_all_topics_and_types: " + _format_exception(exc),
        )
    for meta in metadata:
        name = str(getattr(meta, "name", "") or "")
        type_name = str(getattr(meta, "type", "") or "")
        if name:
            register_topic(name, type_name)

    while True:
        try:
            if not reader.has_next():
                break
            # Newer rosbag2_py deprecates read_next() in favour of
            # read_next_ext(), which returns (topic, data, receive_ts, send_ts).
            # Normalise to the historical 3-tuple shape used below.
            if hasattr(reader, "read_next_ext"):
                ext_item = reader.read_next_ext()
                item = (ext_item[0], ext_item[1], ext_item[2]) if len(ext_item) >= 3 else ext_item
            else:
                item = reader.read_next()
        except Exception as exc:
            # A failing read_next may be a DeserializationError/RuntimeError from
            # the storage plugin; keep all statistics gathered so far.
            reader_errors += 1
            _append_error(
                error_details, decode_errors + reader_errors, None, None,
                "read_next: " + _format_exception(exc),
            )
            break

        try:
            topic = str(item[0])
            data = item[1]
            timestamp_ns = None
            if len(item) >= 3 and item[2] is not None:
                timestamp_ns = int(item[2])
        except Exception as exc:
            reader_errors += 1
            _append_error(
                error_details, decode_errors + reader_errors, None, None,
                "malformed read_next record: " + _format_exception(exc),
            )
            break

        stats = topics.get(topic)
        if stats is None:
            stats = register_topic(topic, "")
        stats["count"] += 1
        total_messages += 1
        message_index = stats["count"] - 1

        if timestamp_ns is not None:
            if stats["_first_ns"] is None or timestamp_ns < stats["_first_ns"]:
                stats["_first_ns"] = timestamp_ns
            if stats["_last_ns"] is None or timestamp_ns > stats["_last_ns"]:
                stats["_last_ns"] = timestamp_ns
            if first_global is None or timestamp_ns < first_global:
                first_global = timestamp_ns
            if last_global is None or timestamp_ns > last_global:
                last_global = timestamp_ns

        analysis = stats["analysis"]
        if analysis == "count_only":
            # Not one of the analyzed RD2484R/visualization types: count only.
            continue

        type_name = stats["type"]
        try:
            if isinstance(data, (bytes, bytearray, memoryview)):
                cls = class_cache.get(type_name)
                if cls is None:
                    cls = message_class_resolver(type_name)
                    class_cache[type_name] = cls
                msg = _deserialize_message(data, cls)
            else:
                # Non-standard reader that already hands back message objects.
                msg = data
            update_topic_stats(stats, msg)
        except Exception as exc:
            # Includes rosidl DeserializationError, get_message lookup failures
            # and malformed CDR buffers; one bad message never aborts the bag.
            stats["deserialization_errors"] += 1
            decode_errors += 1
            _append_error(
                error_details, decode_errors + reader_errors, topic, message_index,
                _format_exception(exc),
            )

    public_topics = {name: finalize_topic_stats(stats) for name, stats in topics.items()}
    available = set(topics.keys())
    normalized_available = {normalize_topic_name(name) for name in available}
    missing = [
        topic for topic in expected
        if topic not in available and topic not in normalized_available
    ]

    duration_ns = 0
    if first_global is not None and last_global is not None and last_global >= first_global:
        duration_ns = last_global - first_global

    total_errors = decode_errors + reader_errors
    summary = {
        "bag": bag_path,
        "storage_id": storage_id,
        "ok": False,
        "error": None,
        "duration_ns": duration_ns,
        "duration_sec": round(duration_ns / 1e9, 6),
        "message_count": total_messages,
        "start_time_ns": first_global,
        "end_time_ns": last_global,
        "start_time_iso": timestamp_to_iso(first_global),
        "end_time_iso": timestamp_to_iso(last_global),
        "expected_topics": expected,
        "missing_topics": missing,
        "deserialization_errors": decode_errors,
        "read_errors": reader_errors,
        "error_details": error_details,
        "error_details_truncated": total_errors > len(error_details),
        "topics": public_topics,
    }

    if total_messages == 0:
        summary["error"] = "bag contains no messages"
        exit_code = 1
    elif missing or total_errors > 0:
        exit_code = 2
    else:
        summary["ok"] = True
        exit_code = 0
    return summary, exit_code


def build_fatal_summary(bag_path: str, message: str, expected_topics=None, extra=None) -> dict:
    """Summary object used for I/O/usage/open failures (exit code 1)."""
    expected = []
    for topic in expected_topics or []:
        normalized = normalize_topic_name(topic)
        if normalized and normalized not in expected:
            expected.append(normalized)
    summary = {
        "bag": bag_path,
        "storage_id": None,
        "ok": False,
        "error": message,
        "duration_ns": 0,
        "duration_sec": None,
        "message_count": 0,
        "start_time_ns": None,
        "end_time_ns": None,
        "start_time_iso": None,
        "end_time_iso": None,
        "expected_topics": expected,
        "missing_topics": [],
        "deserialization_errors": 0,
        "read_errors": 0,
        "error_details": [],
        "error_details_truncated": False,
        "topics": {},
    }
    if extra:
        summary.update(extra)
    return summary


# ---------------------------------------------------------------------------
# Human-readable rendering
# ---------------------------------------------------------------------------
def _rate_text(value):
    return "n/a" if value is None else f"{value:.3f} Hz"


def _json_or_text(value):
    if value is None:
        return "n/a"
    return json.dumps(value, ensure_ascii=False)


def format_human(summary: dict) -> str:
    lines = []
    lines.append("RD2484R rosbag2 analyzer")
    lines.append(f"  bag:          {summary['bag']}")
    lines.append(f"  storage_id:   {summary['storage_id']}")
    if summary.get("error"):
        lines.append(f"  error:        {summary['error']}")
    lines.append(f"  messages:     {summary['message_count']}")
    if summary["duration_sec"] is None:
        lines.append("  duration:     n/a")
    else:
        lines.append(f"  duration:     {summary['duration_sec']:.6f} s ({summary['duration_ns']} ns)")
    lines.append(
        f"  time range:   {summary['start_time_iso']} .. {summary['end_time_iso']} "
        f"(bag ns {summary['start_time_ns']} .. {summary['end_time_ns']})"
    )
    if "open_attempts" in summary:
        lines.append("  open attempts:")
        for attempt in summary["open_attempts"]:
            lines.append(f"    - {attempt.get('storage_id')}: {attempt.get('error')}")

    lines.append("")
    topics = summary["topics"]
    lines.append(f"Topics ({len(topics)}):")
    if not topics:
        lines.append("  (none)")
    for name, stats in topics.items():
        errors_text = (
            f"  decode_errors={stats['deserialization_errors']}"
            if stats["deserialization_errors"] else ""
        )
        lines.append(
            f"  {name}  [{stats['type'] or 'unknown type'}]  count={stats['count']}  "
            f"rate={_rate_text(stats['approx_rate_hz'])}  "
            f"first_ns={stats['first_timestamp_ns']}  last_ns={stats['last_timestamp_ns']}"
            f"{errors_text}"
        )
        analysis = stats["analysis"]
        if analysis == "RadarStatus":
            lines.append(
                "      RadarStatus: "
                f"decoded={stats['decoded_count']} valid={stats['valid_count']} "
                f"connected={stats['connected_count']} simulated={stats['simulated_count']} "
                f"source_kinds={json.dumps(stats['source_kinds'])} "
                f"max_rejected={stats['max_rejected_packets']} "
                f"max_dropped={stats['max_dropped_packets']} "
                f"max_points={stats['max_last_frame_points']} "
                f"last_status_message={stats['last_status_message']!r}"
            )
        elif analysis == "RadarDetectionArray":
            lines.append(
                "      RadarDetectionArray: "
                f"decoded={stats['decoded_count']} total_detections={stats['total_detections']} "
                f"simulated_arrays={stats['simulated_arrays']} "
                f"source_kinds={json.dumps(stats['source_kinds'])} "
                f"labels={json.dumps(stats['label_histogram'])} "
                f"label_known={stats['label_known_count']} "
                f"has_confidence={stats['has_confidence_count']} "
                f"points/array(mean/min/max)={stats['mean_point_count']}/"
                f"{stats['min_point_count']}/{stats['max_point_count']} "
                f"last_seq={stats['last_seq']}"
            )
        elif analysis == "PointCloud2":
            lines.append(
                "      PointCloud2: "
                f"decoded={stats['decoded_count']} total_points={stats['total_points']} "
                f"width={stats['min_width']}..{stats['max_width']} "
                f"height={stats['min_height']}..{stats['max_height']} "
                f"fields={stats['fields']}"
            )
        elif analysis == "MarkerArray":
            lines.append(
                "      MarkerArray: "
                f"decoded={stats['decoded_count']} total_markers={stats['total_markers']} "
                f"unique_namespaces={stats['unique_namespaces']} "
                f"namespaces={stats['namespaces']}"
            )
        else:
            lines.append("      (count only; message type is not deserialized)")

    lines.append("")
    if summary["expected_topics"]:
        missing = summary["missing_topics"]
        verdict = "all present" if not missing else "MISSING " + ", ".join(missing)
        lines.append("  expected topics: " + ", ".join(summary["expected_topics"]) + f" -> {verdict}")
    else:
        lines.append("  expected topics: (none specified)")
    lines.append(
        f"  deserialization errors: {summary['deserialization_errors']}  "
        f"reader errors: {summary['read_errors']}"
    )
    for detail in summary["error_details"]:
        lines.append(
            f"    - topic={detail['topic']} message_index={detail['message_index']}: {detail['error']}"
        )
    if summary["error_details_truncated"]:
        lines.append(f"    ... more than {ERROR_DETAIL_LIMIT} errors (list truncated)")
    lines.append("")
    if summary["ok"]:
        lines.append(
            f"RESULT: OK - {summary['message_count']} messages across "
            f"{len(summary['topics'])} topic(s)"
        )
    else:
        reason = summary.get("error") or (
            "missing expected topics: " + ", ".join(summary["missing_topics"])
            if summary["missing_topics"] else "message/reader errors"
        )
        lines.append(f"RESULT: FAILED - {reason}")
    return "\n".join(lines)


# ---------------------------------------------------------------------------
# CLI
# ---------------------------------------------------------------------------
def build_parser() -> argparse.ArgumentParser:
    parser = _ArgumentParser(
        prog=PROG,
        description=(
            "Analyze an RD2484R rosbag2 recording: per-topic counts, approximate rates, "
            "timestamps and summary statistics for RadarStatus, RadarDetectionArray, "
            "PointCloud2 and MarkerArray. Does not require rclpy initialization."
        ),
        epilog=(
            "Examples: bag_analyzer.py /path/to/bag --json; "
            "bag_analyzer.py /path/to/bag --expect-topic /dji_radar/status "
            "/dji_radar/detections. Exit codes: 0 ok, 2 missing --expect-topic or "
            "deserialization/reader errors, 1 I/O or usage error (missing bag, empty bag, "
            "open failure)."
        ),
    )
    parser.add_argument("bag_path", help="rosbag2 bag directory or file to analyze")
    parser.add_argument(
        "--json",
        action="store_true",
        help="print exactly one JSON object on stdout (no other stdout output)",
    )
    parser.add_argument(
        "--expect-topic",
        action="extend",
        nargs="+",
        default=[],
        metavar="TOPIC",
        help=(
            "topic that must exist in the bag; may be repeated or given several topics "
            "after one flag"
        ),
    )
    return parser


def _emit(payload: dict, json_mode: bool, human_text: str = None) -> None:
    if json_mode:
        print(json.dumps(payload, indent=2, ensure_ascii=False, allow_nan=False))
    else:
        print(human_text if human_text is not None else format_human(payload))


def main(argv=None) -> int:
    parser = build_parser()
    args = parser.parse_args(argv)
    expected_topics = list(args.expect_topic or [])
    json_mode = bool(args.json)

    def fatal(message: str, extra=None) -> int:
        summary = build_fatal_summary(args.bag_path, message, expected_topics, extra)
        if json_mode:
            print(json.dumps(summary, indent=2, ensure_ascii=False, allow_nan=False))
        else:
            print(f"error: {message}", file=sys.stderr)
            for attempt in (extra or {}).get("open_attempts", []):
                print(
                    f"  [{attempt.get('storage_id')}] {attempt.get('error')}",
                    file=sys.stderr,
                )
        return 1

    if not os.path.exists(args.bag_path):
        return fatal(f"bag path does not exist: {args.bag_path}")

    try:
        reader, storage_label, open_attempts = open_reader(args.bag_path)
    except ImportError as exc:
        return fatal(
            "rosbag2_py/rosidl_runtime_py are not available in this Python environment "
            f"({type(exc).__name__}: {exc}); source a ROS 2 installation first"
        )
    except BagOpenError as exc:
        return fatal(str(exc), {"open_attempts": exc.attempts})
    except Exception as exc:
        return fatal("failed to initialize rosbag2 reader: " + _format_exception(exc))

    try:
        summary, exit_code = summarize_reader(
            reader,
            args.bag_path,
            storage_label,
            expected_topics,
        )
    except Exception as exc:
        return fatal("failed while reading bag: " + _format_exception(exc), {
            "open_attempts": open_attempts,
        })
    if open_attempts:
        summary["open_attempts"] = open_attempts

    if json_mode:
        print(json.dumps(summary, indent=2, ensure_ascii=False, allow_nan=False))
    else:
        print(format_human(summary))
    return exit_code


if __name__ == "__main__":
    sys.exit(main())
