#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

#include "rd2484r_core/types.hpp"

namespace rd2484r
{

// Independent bridge-board protocol used by qiaoen_python/RD2484R's
// `bridge/t40_bridge.py` (TCP 46000).  This is NOT a DJI protocol.
//
//  0..3    "T40R"
//  4       version (0x01)
//  5       type (see T40RType)
//  6..7    flags u16 LE
//  8..11   seq u32 LE
//  12..19  ts_ns u64 LE, bridge CLOCK_MONOTONIC
//  20..23  payload length u32 LE (<= 65536)
//  24..    payload
//  end-4   CRC32/IEEE over bytes [4, 24 + length), u32 LE
inline constexpr std::size_t kT40RHeaderSize = 24;
inline constexpr std::size_t kT40RTrailerSize = 4;
inline constexpr std::uint32_t kT40RMaxPayload = 65536;
inline constexpr std::uint8_t kT40RVersion = 1;

enum class T40RType : std::uint8_t
{
  Hello = 0x01,
  Heartbeat = 0x02,
  CanFrame = 0x10,
  RadarUdp = 0x20,
  Status = 0x30,
  Command = 0x40,
  CommandAck = 0x41,
  Log = 0x50,
};

struct T40RFrame
{
  std::uint8_t version{kT40RVersion};
  std::uint8_t type{0};
  std::uint16_t flags{0};
  std::uint32_t seq{0};
  std::uint64_t ts_ns{0};
  std::vector<std::uint8_t> payload;
};

Result<T40RFrame> parse_t40r_frame(const std::uint8_t * data, std::size_t size);
Result<T40RFrame> parse_t40r_frame(const std::vector<std::uint8_t> & bytes);

// Builds a valid frame.  Used for heartbeat/read-only keepalive and for tests.
Result<std::vector<std::uint8_t>> build_t40r_frame(
  std::uint8_t type, std::uint32_t seq, std::uint64_t ts_ns,
  const std::uint8_t * payload, std::size_t payload_size, std::uint16_t flags = 0);

// Read-only keepalive: sends only HEARTBEAT (0x02), never CMD/CAN/RPM.
Result<std::vector<std::uint8_t>> build_t40r_heartbeat(std::uint32_t uptime_ms, std::uint32_t seq = 0);

// Extract the RADAR_UDP (0x20) payload carrying source port 40204.
// Returns false for other message types/ports without treating them as errors.
bool extract_radar_udp_40204(const T40RFrame & frame, std::vector<std::uint8_t> & datagram);

struct T40RFeedResult
{
  std::vector<T40RFrame> frames;
  std::vector<Error> errors;
  std::uint64_t discarded_bytes{0};
};

// Incremental length-delimited TCP stream parser.  Resynchronises on the next
// "T40R" magic after garbage, counts skipped bytes, and bounds buffer growth.
class T40RStreamParser
{
public:
  T40RFeedResult feed(const std::uint8_t * data, std::size_t size);
  void reset() { buffer_.clear(); }
  std::size_t buffered_bytes() const { return buffer_.size(); }

private:
  std::vector<std::uint8_t> buffer_;
};

}  // namespace rd2484r
