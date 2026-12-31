#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "rd2484r_core/types.hpp"

namespace rd2484r
{

// RD2484R 0x00F0 (blackbox_over_net_v2) inner payload after the 27-byte DJI V2
// header has been validated and stripped.
//
// Header (19 bytes):
//   0..2    03 10 07
//   3..4    seq u16 LE
//   5..8    timestamp A u32 LE, microseconds (radar-local counter)
//   9..12   timestamp B u32 LE, microseconds (second radar-local counter)
//   13..14  record_bytes u16 LE == record_count * 12
//   15      ring-buffer head (normally 1)
//   16      batch count = ceil(points/5000) (normally 1)
//   17      sum8(record area) & 0xFF
//   18      sum8(header bytes [1..17]) & 0xFF
//   19..    N records of 12 bytes, each six u16 LE:
//             c0 azimuth mrad (raw / 1000 radii, CCW)
//             c1 (elevation + 6.28319) mrad
//             c2 slant range mm (u16 wraps at 65.536 m; unresolved for >65.535 m)
//             c3 amplitude-like raw value (not calibrated, physical unit unknown)
//             c4 secondary amplitude-like raw value (not calibrated)
//             c5 within-frame time offset us (u16 wrapping at 65.536 ms)
//
// Geometry used here (matching the executable upstream decoders and tests):
//   az = c0 / 1000                    (normalised to [-pi, pi))
//   el = c1 / 1000 - 6.28319          (radians from horizontal)
//   r  = c2 / 1000                    (metres)
//   x = r cos(el) cos(az), y = r cos(el) sin(az), z = r sin(el)
inline constexpr std::size_t kBlackboxHeaderSize = 19;
inline constexpr std::size_t kBlackboxRecordSize = 12;
inline constexpr std::size_t kBlackboxMaxRecords = 65532 / kBlackboxRecordSize;
inline constexpr std::uint8_t kBlackboxMagic0 = 0x03;
inline constexpr std::uint8_t kBlackboxMagic1 = 0x10;
inline constexpr std::uint8_t kBlackboxMagic2 = 0x07;

struct BlackboxHeader
{
  std::uint16_t seq{0};
  std::uint32_t timestamp_a_us{0};
  std::uint32_t timestamp_b_us{0};
  std::uint16_t record_bytes{0};
  std::uint8_t ring_head{0};
  std::uint8_t batch_count{0};
  std::uint8_t record_checksum{0};
  std::uint8_t header_checksum{0};
  std::size_t record_count{0};
};

struct RawBlackboxRecord
{
  std::uint16_t azimuth_mrad{0};
  std::uint16_t elevation_unwrapped_mrad{0};
  std::uint16_t range_mm{0};
  std::uint16_t c3{0};
  std::uint16_t c4{0};
  std::uint16_t c5{0};
};

Result<BlackboxHeader> parse_blackbox_header(const std::uint8_t * data, std::size_t size);
Result<BlackboxHeader> parse_blackbox_header(const std::vector<std::uint8_t> & bytes);

// Strict parser: checks magic, exact declared length, both sum8 checksums and
// per-record physical ranges.  Any failure rejects the whole frame; the driver
// counts it and can continue with the next datagram.
Result<RadarFrame> decode_blackbox_0x00f0(const std::uint8_t * data, std::size_t size);
Result<RadarFrame> decode_blackbox_0x00f0(const std::vector<std::uint8_t> & bytes);

// Build an inner payload (header + records + checksums).  Used by tests,
// inspector fixtures and the simulator's raw-wire mode, never on live radar.
Result<std::vector<std::uint8_t>> build_blackbox_payload(
  std::uint16_t seq, std::uint32_t timestamp_a_us, std::uint32_t timestamp_b_us,
  const std::vector<RawBlackboxRecord> & records, std::uint8_t ring_head = 1,
  std::uint8_t batch_count = 0);

enum class DatagramKind : std::uint8_t
{
  Accepted = 0,
  IgnoredUnsupported = 1,
  Rejected = 2,
};

struct DatagramDecodeResult
{
  DatagramKind kind{DatagramKind::Rejected};
  RadarFrame frame;
  Error error;
  std::string info;
};

// Classify a raw UDP payload from the radar's V2 port (40204):
//   - valid DJI V2 0x00F0 -> decode inner payload
//   - valid DJI V2 with another msg_id (e.g. 0x1E61) -> IgnoredUnsupported
//   - raw inner 0x00F0 payload without V2 wrapper -> accepted (tooling/tests)
//   - anything else -> Rejected
DatagramDecodeResult decode_radar_udp_datagram(const std::vector<std::uint8_t> & datagram);
DatagramDecodeResult decode_radar_udp_datagram(const std::uint8_t * data, std::size_t size);

}  // namespace rd2484r
