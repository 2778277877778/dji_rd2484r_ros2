#include "rd2484r_core/t40r_bridge.hpp"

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

std::uint32_t read_u32_le(const std::uint8_t * p)
{
  return static_cast<std::uint32_t>(p[0]) |
         static_cast<std::uint32_t>(static_cast<std::uint32_t>(p[1]) << 8U) |
         static_cast<std::uint32_t>(static_cast<std::uint32_t>(p[2]) << 16U) |
         static_cast<std::uint32_t>(static_cast<std::uint32_t>(p[3]) << 24U);
}

std::uint64_t read_u64_le(const std::uint8_t * p)
{
  std::uint64_t value = 0;
  for (int i = 7; i >= 0; --i) {
    value = (value << 8U) | static_cast<std::uint64_t>(p[i]);
  }
  return value;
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

bool has_magic(const std::uint8_t * p, std::size_t size)
{
  return size >= 4 && p[0] == 'T' && p[1] == '4' && p[2] == '0' && p[3] == 'R';
}

}  // namespace

Result<T40RFrame> parse_t40r_frame(const std::uint8_t * data, std::size_t size)
{
  if (data == nullptr || size == 0) {
    return Result<T40RFrame>::failure(Error::make(ErrorCode::EmptyInput, "empty T40R frame"));
  }
  if (size < kT40RHeaderSize + kT40RTrailerSize) {
    return Result<T40RFrame>::failure(
      Error::make(ErrorCode::Truncated, "T40R frame shorter than 28 bytes", size));
  }
  if (!has_magic(data, size)) {
    return Result<T40RFrame>::failure(Error::make(ErrorCode::BadMagic, "T40R magic not found", 0));
  }
  if (data[4] != kT40RVersion) {
    return Result<T40RFrame>::failure(
      Error::make(
        ErrorCode::UnsupportedVersion,
        "unsupported T40R bridge version " + std::to_string(data[4]), 4));
  }
  const std::uint32_t payload_len = read_u32_le(data + 20);
  if (payload_len > kT40RMaxPayload) {
    return Result<T40RFrame>::failure(
      Error::make(
        ErrorCode::LengthMismatch,
        "T40R payload length " + std::to_string(payload_len) + " exceeds 65536", 20));
  }
  const std::size_t expected = kT40RHeaderSize + payload_len + kT40RTrailerSize;
  if (expected != size) {
    return Result<T40RFrame>::failure(
      Error::make(
        ErrorCode::LengthMismatch,
        "T40R declared length " + std::to_string(expected) + " != input size " +
        std::to_string(size),
        20));
  }
  const std::size_t crc_off = kT40RHeaderSize + payload_len;
  const std::uint32_t expected_crc = read_u32_le(data + crc_off);
  const std::uint32_t actual_crc = crc32_ieee(data + 4, crc_off - 4);
  if (expected_crc != actual_crc) {
    return Result<T40RFrame>::failure(
      Error::make(ErrorCode::ChecksumMismatch, "T40R CRC32 mismatch", crc_off));
  }
  T40RFrame frame;
  frame.version = data[4];
  frame.type = data[5];
  frame.flags = read_u16_le(data + 6);
  frame.seq = read_u32_le(data + 8);
  frame.ts_ns = read_u64_le(data + 12);
  frame.payload.assign(data + kT40RHeaderSize, data + crc_off);
  return Result<T40RFrame>::success(std::move(frame));
}

Result<T40RFrame> parse_t40r_frame(const std::vector<std::uint8_t> & bytes)
{
  return parse_t40r_frame(bytes.data(), bytes.size());
}

Result<std::vector<std::uint8_t>> build_t40r_frame(
  std::uint8_t type, std::uint32_t seq, std::uint64_t ts_ns,
  const std::uint8_t * payload, std::size_t payload_size, std::uint16_t flags)
{
  if (payload_size > 0 && payload == nullptr) {
    return Result<std::vector<std::uint8_t>>::failure(
      Error::make(ErrorCode::InvalidField, "null T40R payload with non-zero size"));
  }
  if (payload_size > kT40RMaxPayload) {
    return Result<std::vector<std::uint8_t>>::failure(
      Error::make(ErrorCode::LengthMismatch, "T40R payload exceeds 65536 bytes"));
  }
  const std::size_t total = kT40RHeaderSize + payload_size + kT40RTrailerSize;
  std::vector<std::uint8_t> out(total, 0);
  out[0] = 'T';
  out[1] = '4';
  out[2] = '0';
  out[3] = 'R';
  out[4] = kT40RVersion;
  out[5] = type;
  write_u16_le(out.data() + 6, flags);
  write_u32_le(out.data() + 8, seq);
  for (int i = 0; i < 8; ++i) {
    out[12 + i] = static_cast<std::uint8_t>((ts_ns >> (8U * static_cast<unsigned>(i))) & 0xFFU);
  }
  write_u32_le(out.data() + 20, static_cast<std::uint32_t>(payload_size));
  if (payload_size > 0) {
    std::memcpy(out.data() + kT40RHeaderSize, payload, payload_size);
  }
  const std::size_t crc_off = kT40RHeaderSize + payload_size;
  write_u32_le(out.data() + crc_off, crc32_ieee(out.data() + 4, crc_off - 4));
  return Result<std::vector<std::uint8_t>>::success(std::move(out));
}

Result<std::vector<std::uint8_t>> build_t40r_heartbeat(std::uint32_t uptime_ms, std::uint32_t seq)
{
  std::uint8_t payload[4];
  write_u32_le(payload, uptime_ms);
  return build_t40r_frame(
    static_cast<std::uint8_t>(T40RType::Heartbeat), seq, 0, payload, sizeof(payload));
}

bool extract_radar_udp_40204(const T40RFrame & frame, std::vector<std::uint8_t> & datagram)
{
  if (frame.type != static_cast<std::uint8_t>(T40RType::RadarUdp) || frame.payload.size() <= 2) {
    return false;
  }
  const std::uint16_t port = read_u16_le(frame.payload.data());
  if (port != 40204U) {
    return false;
  }
  datagram.assign(frame.payload.begin() + 2, frame.payload.end());
  return true;
}

T40RFeedResult T40RStreamParser::feed(const std::uint8_t * data, std::size_t size)
{
  T40RFeedResult result;
  if (data != nullptr && size > 0) {
    buffer_.insert(buffer_.end(), data, data + size);
  }
  std::size_t consumed = 0;
  while (buffer_.size() - consumed >= kT40RHeaderSize) {
    const std::uint8_t * p = buffer_.data() + consumed;
    const std::size_t remaining = buffer_.size() - consumed;
    if (!has_magic(p, remaining)) {
      const auto begin_it = buffer_.begin() + static_cast<std::ptrdiff_t>(consumed + 1);
      const auto found = std::search(
        begin_it, buffer_.end(), reinterpret_cast<const std::uint8_t *>("T40R"),
        reinterpret_cast<const std::uint8_t *>("T40R") + 4);
      if (found != buffer_.end()) {
        const std::size_t skip = static_cast<std::size_t>(
          found - (buffer_.begin() + static_cast<std::ptrdiff_t>(consumed)));
        result.discarded_bytes += skip;
        consumed += skip;
        continue;
      }
      // No complete magic: keep a 3-byte tail that could be the start of one.
      const std::size_t keep = std::min<std::size_t>(3, remaining);
      const std::size_t skip = remaining - keep;
      result.discarded_bytes += skip;
      consumed += skip;
      break;
    }
    if (p[4] != kT40RVersion) {
      result.errors.push_back(
        Error::make(ErrorCode::UnsupportedVersion, "unsupported T40R bridge version", consumed + 4));
      ++consumed;
      ++result.discarded_bytes;
      continue;
    }
    const std::uint32_t payload_len = read_u32_le(p + 20);
    if (payload_len > kT40RMaxPayload) {
      result.errors.push_back(
        Error::make(ErrorCode::LengthMismatch, "T40R payload length exceeds 65536", consumed + 20));
      consumed += 4;
      result.discarded_bytes += 4;
      continue;
    }
    const std::size_t frame_size = kT40RHeaderSize + payload_len + kT40RTrailerSize;
    if (remaining < frame_size) {
      break;  // wait for more bytes
    }
    auto parsed = parse_t40r_frame(p, frame_size);
    if (!parsed.ok()) {
      result.errors.push_back(parsed.error);
      // Drop only the 4 magic bytes and rescan for the next frame.
      consumed += 4;
      result.discarded_bytes += 4;
      continue;
    }
    result.frames.push_back(std::move(*parsed));
    consumed += frame_size;
  }
  if (consumed > 0) {
    buffer_.erase(buffer_.begin(), buffer_.begin() + static_cast<std::ptrdiff_t>(consumed));
  }
  // Bound the reassembly buffer even if a peer never sends a valid length.
  const std::size_t hard_cap = kT40RHeaderSize + kT40RMaxPayload + kT40RTrailerSize + 4096;
  if (buffer_.size() > hard_cap) {
    const std::size_t excess = buffer_.size() - kT40RHeaderSize;
    result.discarded_bytes += excess;
    buffer_.erase(buffer_.begin(), buffer_.begin() + static_cast<std::ptrdiff_t>(excess));
  }
  return result;
}

}  // namespace rd2484r
