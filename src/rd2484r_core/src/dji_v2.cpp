#include "rd2484r_core/dji_v2.hpp"

#include <algorithm>
#include <cstring>

#include "rd2484r_core/crc.hpp"

namespace rd2484r
{
namespace
{

std::uint16_t read_u16_le(const std::uint8_t * p)
{
  return static_cast<std::uint16_t>(p[0]) |
         static_cast<std::uint16_t>(static_cast<std::uint16_t>(p[1]) << 8U);
}

void write_u16_le(std::uint8_t * p, std::uint16_t value)
{
  p[0] = static_cast<std::uint8_t>(value & 0xFFU);
  p[1] = static_cast<std::uint8_t>((value >> 8U) & 0xFFU);
}

void write_u32_le(std::uint8_t * p, std::uint32_t value)
{
  p[0] = static_cast<std::uint8_t>(value & 0xFFU);
  p[1] = static_cast<std::uint8_t>((value >> 8U) & 0xFFU);
  p[2] = static_cast<std::uint8_t>((value >> 16U) & 0xFFU);
  p[3] = static_cast<std::uint8_t>((value >> 24U) & 0xFFU);
}

}  // namespace

Result<DjiV2Frame> parse_dji_v2_frame(const std::uint8_t * data, std::size_t size)
{
  if (data == nullptr || size == 0) {
    return Result<DjiV2Frame>::failure(Error::make(ErrorCode::EmptyInput, "empty V2 frame"));
  }
  if (size < kDjiV2MinFrameSize) {
    return Result<DjiV2Frame>::failure(
      Error::make(ErrorCode::Truncated, "V2 frame shorter than 29 bytes", size));
  }
  if (data[0] != 0x55 || (data[1] & 0x3FU) != 0x18U || (data[2] & 0xFCU) != 0x08U) {
    return Result<DjiV2Frame>::failure(
      Error::make(ErrorCode::BadMagic, "not a DJI V2 frame (magic/mask mismatch)", 0));
  }
  const std::size_t total_len = read_u16_le(data + 3);
  if (total_len != size) {
    return Result<DjiV2Frame>::failure(
      Error::make(
        ErrorCode::LengthMismatch,
        "V2 total_len " + std::to_string(total_len) + " != input size " +
        std::to_string(size),
        3));
  }
  const std::uint8_t header_crc = crc8_dji(data, 23);
  if (header_crc != data[23]) {
    return Result<DjiV2Frame>::failure(
      Error::make(ErrorCode::ChecksumMismatch, "V2 header CRC8 mismatch", 23));
  }
  const std::size_t trailer_off = size - 2;
  const std::uint16_t expected_crc16 = read_u16_le(data + trailer_off);
  const std::uint16_t actual_crc16 = crc16_dji(data, trailer_off);
  if (actual_crc16 != expected_crc16) {
    return Result<DjiV2Frame>::failure(
      Error::make(ErrorCode::ChecksumMismatch, "V2 payload CRC16 mismatch", trailer_off));
  }

  DjiV2Frame frame;
  frame.seq = static_cast<std::uint32_t>(data[7]) |
              (static_cast<std::uint32_t>(data[8]) << 8U) |
              (static_cast<std::uint32_t>(data[9]) << 16U) |
              (static_cast<std::uint32_t>(data[10]) << 24U);
  frame.sender = read_u16_le(data + 12);
  frame.receiver = read_u16_le(data + 18);
  frame.msg_id = static_cast<std::uint16_t>(
    (static_cast<std::uint16_t>(data[24]) << 8U) | static_cast<std::uint16_t>(data[25]));
  frame.payload.assign(data + kDjiV2HeaderSize, data + trailer_off);
  return Result<DjiV2Frame>::success(std::move(frame));
}

Result<DjiV2Frame> parse_dji_v2_frame(const std::vector<std::uint8_t> & bytes)
{
  return parse_dji_v2_frame(bytes.data(), bytes.size());
}

Result<std::vector<std::uint8_t>> build_dji_v2_frame(
  std::uint16_t msg_id, std::uint32_t seq, const std::uint8_t * payload,
  std::size_t payload_size, std::uint16_t sender, std::uint16_t receiver)
{
  if (payload_size > 0 && payload == nullptr) {
    return Result<std::vector<std::uint8_t>>::failure(
      Error::make(ErrorCode::InvalidField, "null payload with non-zero size"));
  }
  const std::size_t total = kDjiV2HeaderSize + payload_size + 2;
  if (total > kDjiV2MaxFrameSize) {
    return Result<std::vector<std::uint8_t>>::failure(
      Error::make(ErrorCode::LengthMismatch, "V2 frame exceeds 65535 bytes"));
  }
  std::vector<std::uint8_t> out(total, 0);
  out[0] = 0x55;
  out[1] = 0x18;
  out[2] = 0x08;
  write_u16_le(out.data() + 3, static_cast<std::uint16_t>(total));
  write_u32_le(out.data() + 7, seq);
  write_u16_le(out.data() + 12, sender);
  write_u16_le(out.data() + 18, receiver);
  out[24] = static_cast<std::uint8_t>((msg_id >> 8U) & 0xFFU);
  out[25] = static_cast<std::uint8_t>(msg_id & 0xFFU);
  if (payload_size > 0) {
    std::memcpy(out.data() + kDjiV2HeaderSize, payload, payload_size);
  }
  out[23] = crc8_dji(out.data(), 23);
  const std::size_t trailer_off = total - 2;
  write_u16_le(out.data() + trailer_off, crc16_dji(out.data(), trailer_off));
  return Result<std::vector<std::uint8_t>>::success(std::move(out));
}

}  // namespace rd2484r
