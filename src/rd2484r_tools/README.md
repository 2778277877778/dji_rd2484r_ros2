# dji_rd2484r_tools

Offline diagnostics for RD2484R captures and rosbag2 recordings. The package is
`ament_cmake` and installs two executable Python scripts into
`lib/dji_rd2484r_tools`.

## `data_inspector.py`

Pure Python standard library; works standalone (before sourcing ROS 2) and via
`ros2 run dji_rd2484r_tools data_inspector.py`.

```text
data_inspector.py INPUT [--json] [--limit N] [--dump-points N] [--csv PATH]
```

* `INPUT` — `.bin` file of repeated `u32 LE length + UDP payload` records, or
  `.jsonl` where every non-comment line is either a raw hex payload or a JSON
  object with `payload_hex` or `hex` (other keys such as `seq` are ignored).
  Blank lines and lines starting with `#` or `//` are comments.
* Outer framing: DJI DUML V2 (`0x55`, masks `(b1 & 0x3F) == 0x18`,
  `(b2 & 0xFC) == 0x08`, `total_len == len`, header CRC8 init `0x77` / poly
  `0x8C` at byte 23, big-endian `msg_id` at bytes 24..25, payload CRC16 init
  `0x3692` / reflected poly `0x8408` as a LE u16 trailer). Valid V2 frames with
  another message id (e.g. `0x1E61`) are counted as **ignored**. Raw inner
  `0x00F0` payloads starting with `03 10 07` are accepted as tooling input.
* Inner `0x00F0`: 19-byte header, `record_bytes` multiple of 12,
  `19 + record_bytes == payload length`, `sum8(records) == byte 17`,
  `sum8(payload[1:18]) == byte 18`, and per-record limits `c0 <= 6283`,
  elevation in `[-pi/2, pi/2]` (1e-6 rad tolerance), `c2 > 0`. Any failure
  rejects the whole datagram.
* Geometry: `az = normalize(c0 / 1000)` to `[-pi, pi)`,
  `el = c1 / 1000 - 6.28319`, `r = c2 / 1000`,
  `x = r cos(el) cos(az)`, `y = r cos(el) sin(az)`, `z = r sin(el)`.

Exit codes: `0` processed with no rejected datagrams (ignored allowed), `2` at
least one datagram rejected (including a truncated `.bin` stream), `1` I/O or
usage error.

With `--json`, stdout is exactly one JSON object:

```text
input, format, datagrams, accepted, ignored, rejected, total_points,
frames: [{
  index, outer_seq, seq, points, checksums_ok,
  azimuth_min_rad, azimuth_max_rad,
  normalized_azimuth_min_rad, normalized_azimuth_max_rad,
  elevation_min_rad, elevation_max_rad, range_min_m, range_max_m,
  c3_min, c3_max, c4_min, c4_max, c5_min, c5_max,
  observed_azimuth_bins, largest_gap_deg, gap_start_deg, gap_end_deg,
  timestamp_a_us, timestamp_b_us
}],
rejected_details: [{index, error}],
ignored_details: [{index, msg_id, reason}],
coverage: {
  frame_count, azimuth_bin_count, observed_azimuth_bins,
  largest_gap_deg, gap_start_deg, gap_end_deg,
  azimuth_min_rad, azimuth_max_rad,
  normalized_azimuth_min_rad, normalized_azimuth_max_rad
}
```

Notes:

* `index` (and the CSV `frame_index`) is the 0-based **datagram** index, so it
  matches entries in `rejected_details`/`ignored_details` even when bad
  datagrams precede accepted frames. `outer_seq` is the V2 header sequence
  (`null` for raw inner payloads); `seq` is the inner 16-bit frame sequence.
* `azimuth_*_rad` are raw `c0 / 1000`; `normalized_azimuth_*_rad` are wrapped to
  `[-pi, pi)`. `c*_min/max` are `null` when a frame has zero records.
* Per-frame `observed_azimuth_bins` follows `rd2484r_core`: 360 equal bins over
  `[0, 360)` degrees, counting occupied bins. `largest_gap_deg` is the largest
  nearest-echo gap of that frame with wrap-around, reported on `[0, 360)` when
  echoes exist; an empty frame reports `360.0` with `0.0 -> 0.0` (same
  convention as `rd2484r_core::find_azimuth_gaps`).
* Individual scans are sparse, so per-frame gaps/bins differ from the capture
  coverage. `coverage` aggregates unique echoes of all accepted frames using the
  same rules. On the real 60-frame fixture: per-frame gaps 120.90..151.79 deg,
  coverage gap 120.905 deg (`298.167 -> 59.072 deg`), union bins 178 of 360
  (per frame 77..95).
* `--dump-points N` adds a top-level `points` array (only when requested) in
  JSON mode; in human mode it prints a "Decoded points" section. Point keys are
  `frame_index, seq, azimuth_rad, elevation_rad, range_m, x_m, y_m, z_m, c3, c4,
  c5`; `azimuth_rad` is normalized.
* `--csv PATH` writes `frame_index,seq,azimuth_rad,elevation_rad,range_m,x_m,y_m,z_m,c3,c4,c5`
  for every accepted record (normalized azimuth; XYZ derived from it).
* `--limit N` processes at most the first N datagrams of the input.

## `bag_analyzer.py`

Uses `rosbag2_py.SequentialReader` and `rosidl_runtime_py.utilities.get_message`;
no `rclpy` initialization is required. `--help` works without ROS installed.

```text
bag_analyzer.py BAG_PATH [--json] [--expect-topic TOPIC ...]
```

Opens the bag with `StorageOptions(uri=BAG_PATH, storage_id="")` and
`ConverterOptions("cdr", "cdr")`, retrying `sqlite3` and then `mcap` if the
automatic storage selection fails. `--expect-topic` accepts one or more topics
per flag and may be repeated; leading `/` is optional.

Exit codes: `0` bag read, non-empty, all expected topics present and no decode
errors; `2` any `--expect-topic` missing, or any message failed to deserialize
(or the reader failed mid-bag) — the JSON still contains the partial statistics
and error details; `1` I/O or usage error (missing path, empty bag, unopenable
bag, unavailable ROS 2 Python modules).

JSON top level:

```text
bag, storage_id ("auto" | "sqlite3" | "mcap"), ok, error,
duration_ns, duration_sec, message_count,
start_time_ns, end_time_ns, start_time_iso, end_time_iso,
expected_topics, missing_topics,
deserialization_errors, read_errors,
error_details: [{topic, message_index, error}], error_details_truncated,
topics: { "<topic>": {
  name, type, analysis, count, decoded_count, deserialization_errors,
  approx_rate_hz, first_timestamp_ns, last_timestamp_ns,
  first_timestamp_iso, last_timestamp_iso, ... type-specific fields }
}
```

* `count` is every message seen on the topic; `decoded_count` counts messages
  successfully deserialized/analyzed. `approx_rate_hz = (count - 1) / (last -
  first)` in seconds, or `null` when fewer than two timestamps exist.
* `RadarStatus`: `valid_count`, `connected_count`, `simulated_count`,
  `source_kinds` (histogram `{UNKNOWN|SIMULATION|RECORDED_REAL|LIVE_READ_ONLY: n}`),
  `max_rejected_packets`, `max_dropped_packets`, `max_last_frame_points`,
  `max_points` (alias of `max_last_frame_points`), `last_status_message`.
* `RadarDetectionArray`: `total_detections`, `simulated_arrays`,
  `source_kinds`, `label_histogram` (initialized with `unclassified`, `ground`,
  `wire`, `obstacle`; unexpected codes add `unknown_<code>`),
  `label_known_count`, `has_confidence_count`, `mean_point_count`,
  `min_point_count`, `max_point_count`, `last_seq`.
* `PointCloud2`: `total_points` (`width * height` summed), `min_width`,
  `max_width`, `min_height`, `max_height`, `fields` (distinct field names in
  first-seen order).
* `MarkerArray`: `total_markers`, `unique_namespaces`, `namespaces` (sorted).
* Other topic types get `analysis: "count_only"` and are not deserialized.
  At most 100 entries are kept in `error_details`; the total counts stay exact.
