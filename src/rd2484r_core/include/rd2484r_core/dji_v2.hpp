#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

#include "rd2484r_core/types.hpp"

namespace rd2484r
{

// DJI V2 wire frame as observed on RD2484R UDP 40204 in the upstream research.
//   0      magic 0x55
//   1      (b & 0x3F) == 0x18
//   2      (b & 0xFC) == 0x08
//   3..4   total_len u16 LE (whole frame, including this header and CRC16)
//   7..10  seq u32 LE
//   12..13 sender u16 LE
//   18..19 receiver u16 LE
//   23     header CRC8 over bytes [0, 23)
//   24..25 msg_id (big-endian on the wire)
//   27..   payload
//   -2..-1 CRC16 over all preceding bytes, u16 LE
//
// This is a community-reverse-engineered format, not a DJI open specification.
inline constexpr std::size_t kDjiV2HeaderSize = 27;
inline constexpr std::size_t kDjiV2MinFrameSize = 29;
inline constexpr std::size_t kDjiV2MaxFrameSize = 65535;
inline constexpr std::uint16_t kMsgPerceptionV2 = 0x1E61;
inline constexpr std::uint16_t kMsgBlackboxV2 = 0x00F0;

struct DjiV2Frame
{
  std::uint32_t seq{0};
  std::uint16_t sender{0};
  std::uint16_t receiver{0};
  std::uint16_t msg_id{0};
  std::vector<std::uint8_t> payload;
};

Result<DjiV2Frame> parse_dji_v2_frame(const std::uint8_t * data, std::size_t size);
Result<DjiV2Frame> parse_dji_v2_frame(const std::vector<std::uint8_t> & bytes);

// Build a valid V2 frame for tests, simulation and tooling. Header fields not
// needed for parsing (bytes 5,6,11,14..17,20..22,26) are written as zero; the
// observed masks and both checksums are valid.
Result<std::vector<std::uint8_t>> build_dji_v2_frame(
  std::uint16_t msg_id, std::uint32_t seq, const std::uint8_t * payload,
  std::size_t payload_size, std::uint16_t sender = 0, std::uint16_t receiver = 0);

}  // namespace rd2484r
