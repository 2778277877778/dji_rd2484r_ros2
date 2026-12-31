#include <gtest/gtest.h>

#include <algorithm>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <vector>

#include "rd2484r_core/blackbox_0x00f0.hpp"
#include "rd2484r_core/crc.hpp"
#include "rd2484r_core/t40r_bridge.hpp"
#include "test_helpers.hpp"

namespace
{

using namespace rd2484r;
using namespace rd2484r_test;

// Fixed header 24 bytes + 4-byte CRC32 trailer.
constexpr std::size_t kT40ROverhead = kT40RHeaderSize + kT40RTrailerSize;
// 24 + 65536 + 4 + 4096: the stream parser's documented reassembly bound.
constexpr std::size_t kStreamHardCap =
  kT40RHeaderSize + kT40RMaxPayload + kT40RTrailerSize + 4096U;

std::vector<std::uint8_t> make_payload(std::size_t size, std::uint8_t seed = 0x5A)
{
  std::vector<std::uint8_t> payload(size);
  for (std::size_t i = 0; i < size; ++i) {
    payload[i] = static_cast<std::uint8_t>((seed + i * 13U) & 0xFFU);
  }
  return payload;
}

std::vector<std::uint8_t> build_ok(
  std::uint8_t type, std::uint32_t seq, std::uint64_t ts_ns,
  const std::vector<std::uint8_t> & payload, std::uint16_t flags = 0)
{
  auto built = build_t40r_frame(type, seq, ts_ns, payload.data(), payload.size(), flags);
  if (!built.ok()) {
    throw std::runtime_error("build_t40r_frame failed: " + built.error.message);
  }
  return *built;
}

std::vector<std::uint8_t> heartbeat_ok(std::uint32_t uptime_ms, std::uint32_t seq = 0)
{
  auto built = build_t40r_heartbeat(uptime_ms, seq);
  if (!built.ok()) {
    throw std::runtime_error("build_t40r_heartbeat failed: " + built.error.message);
  }
  return *built;
}

std::vector<std::uint8_t> concat(std::initializer_list<std::vector<std::uint8_t>> parts)
{
  std::vector<std::uint8_t> out;
  for (const auto & part : parts) {
    out.insert(out.end(), part.begin(), part.end());
  }
  return out;
}

std::vector<std::uint8_t> bytes_of(std::initializer_list<int> values)
{
  std::vector<std::uint8_t> out;
  for (const int value : values) {
    out.push_back(static_cast<std::uint8_t>(value));
  }
  return out;
}

// A syntactically plausible 24-byte T40R header whose length field is huge
// and whose remaining bytes contain no "T40R" magic.
std::vector<std::uint8_t> fake_header(std::uint32_t payload_len, std::uint8_t version = 1)
{
  std::vector<std::uint8_t> header(kT40RHeaderSize, 0);
  header[0] = 'T';
  header[1] = '4';
  header[2] = '0';
  header[3] = 'R';
  header[4] = version;
  header[5] = static_cast<std::uint8_t>(T40RType::RadarUdp);
  wr_u32_le(header.data() + 20, payload_len);
  return header;
}

TEST(T40RTest, BuildParseRoundtripAndWireLayout)
{
  struct Case
  {
    std::uint8_t type;
    std::size_t payload_size;
    std::uint32_t seq;
    std::uint64_t ts_ns;
    std::uint16_t flags;
  };
  const Case cases[] = {
    {static_cast<std::uint8_t>(T40RType::Hello), 0, 0, 0, 0},
    {static_cast<std::uint8_t>(T40RType::Heartbeat), 1, 1, 1, 1},
    {static_cast<std::uint8_t>(T40RType::CanFrame), 2, 0x01020304U, 0x0102030405060708ULL, 0x1234},
    {static_cast<std::uint8_t>(T40RType::RadarUdp), 40, 0xFFFFFFFFU, 0xFFFFFFFFFFFFFFFFULL, 0xFFFF},
    {static_cast<std::uint8_t>(T40RType::Status), 255, 0xDEADBEEFU, 1234567890123456789ULL, 0x8000},
    {static_cast<std::uint8_t>(T40RType::Command), 1500, 42, 7, 0},
    {static_cast<std::uint8_t>(T40RType::CommandAck), 13, 0x7FFFFFFFU, 0x8000000000000000ULL, 0x0001},
    {static_cast<std::uint8_t>(T40RType::Log), 14, 0x80000000U, 0x00FF00FF00FF00FFULL, 0x00F0},
    {0xEEU, 24, 99, 1000, 0x5555},  // unknown types pass through untouched
    {static_cast<std::uint8_t>(T40RType::RadarUdp), kT40RMaxPayload, 0x11223344U,
      0x1122334455667788ULL, 0x0007},
  };

  for (std::size_t i = 0; i < std::size(cases); ++i) {
    const auto & c = cases[i];
    SCOPED_TRACE("case index " + std::to_string(i) + " payload " + std::to_string(c.payload_size));
    const auto payload = make_payload(c.payload_size, static_cast<std::uint8_t>(0x30 + i));
    // payload.data() is valid even for the empty payload vector.
    auto built = build_t40r_frame(c.type, c.seq, c.ts_ns, payload.data(), payload.size(), c.flags);
    ASSERT_TRUE(built.ok()) << built.error.message;
    const auto & bytes = *built;
    ASSERT_EQ(bytes.size(), kT40ROverhead + c.payload_size);
    ASSERT_GE(bytes.size(), kT40ROverhead);

    // Wire format: "T40R", version, type, flags u16, seq u32, ts u64, len u32,
    // payload, CRC32/IEEE over [4, 24 + len) stored little-endian.
    EXPECT_EQ(bytes[0], 'T');
    EXPECT_EQ(bytes[1], '4');
    EXPECT_EQ(bytes[2], '0');
    EXPECT_EQ(bytes[3], 'R');
    EXPECT_EQ(bytes[4], kT40RVersion);
    EXPECT_EQ(bytes[5], c.type);
    EXPECT_EQ(rd_u16_le(bytes.data() + 6), c.flags);
    EXPECT_EQ(rd_u32_le(bytes.data() + 8), c.seq);
    EXPECT_EQ(rd_u64_le(bytes.data() + 12), c.ts_ns);
    EXPECT_EQ(rd_u32_le(bytes.data() + 20), c.payload_size);
    EXPECT_TRUE(std::equal(payload.begin(), payload.end(), bytes.begin() + 24));
    const std::size_t crc_off = kT40RHeaderSize + c.payload_size;
    EXPECT_EQ(rd_u32_le(bytes.data() + crc_off), crc32_ieee(bytes.data() + 4, crc_off - 4));
    // The CRC covers version..payload, not the four magic bytes.
    EXPECT_EQ(rd_u32_le(bytes.data() + crc_off), crc32_ieee(bytes.data() + 4, bytes.size() - 8));

    auto parsed = parse_t40r_frame(bytes);
    ASSERT_TRUE(parsed.ok()) << parsed.error.message;
    EXPECT_EQ(parsed->version, kT40RVersion);
    EXPECT_EQ(parsed->type, c.type);
    EXPECT_EQ(parsed->flags, c.flags);
    EXPECT_EQ(parsed->seq, c.seq);
    EXPECT_EQ(parsed->ts_ns, c.ts_ns);
    EXPECT_EQ(parsed->payload, payload);
  }
}

TEST(T40RTest, BuilderRejectsInvalidArgumentsAndOversizePayload)
{
  // Null payload with a non-zero size is an invalid argument.
  auto null_nonzero = build_t40r_frame(0x20, 1, 2, nullptr, 1);
  ASSERT_FALSE(null_nonzero.ok());
  EXPECT_EQ(null_nonzero.error.code, ErrorCode::InvalidField);

  // Null payload with size zero produces a valid 28-byte frame.
  auto null_zero = build_t40r_frame(0x20, 5, 6, nullptr, 0, 0x0003);
  ASSERT_TRUE(null_zero.ok()) << null_zero.error.message;
  EXPECT_EQ(null_zero->size(), 28U);
  auto parsed = parse_t40r_frame(*null_zero);
  ASSERT_TRUE(parsed.ok()) << parsed.error.message;
  EXPECT_EQ(parsed->type, 0x20U);
  EXPECT_EQ(parsed->flags, 0x0003U);
  EXPECT_EQ(parsed->seq, 5U);
  EXPECT_EQ(parsed->ts_ns, 6U);
  EXPECT_TRUE(parsed->payload.empty());

  // 65536 payload bytes is the maximum and must build successfully.
  const auto max_payload = make_payload(kT40RMaxPayload + 1U);
  auto at_limit = build_t40r_frame(0x20, 1, 2, max_payload.data(), kT40RMaxPayload);
  ASSERT_TRUE(at_limit.ok()) << at_limit.error.message;
  EXPECT_EQ(at_limit->size(), kT40ROverhead + kT40RMaxPayload);
  auto parsed_limit = parse_t40r_frame(*at_limit);
  ASSERT_TRUE(parsed_limit.ok()) << parsed_limit.error.message;
  EXPECT_EQ(parsed_limit->payload.size(), kT40RMaxPayload);

  // 65537 payload bytes exceeds the protocol bound.
  auto over = build_t40r_frame(
    0x20, 1, 2, max_payload.data(), kT40RMaxPayload + 1U);
  ASSERT_FALSE(over.ok());
  EXPECT_EQ(over.error.code, ErrorCode::LengthMismatch);
}

TEST(T40RTest, HeartbeatIsReadOnlyType0x02WithUptimePayload)
{
  struct Case
  {
    std::uint32_t uptime_ms;
    std::uint32_t seq;
  };
  const Case cases[] = {{0, 0}, {1, 1}, {123456, 42}, {0xFFFFFFFFU, 0xFFFFFFFFU}};
  for (const auto & c : cases) {
    SCOPED_TRACE("uptime " + std::to_string(c.uptime_ms) + " seq " + std::to_string(c.seq));
    const auto bytes = heartbeat_ok(c.uptime_ms, c.seq);
    ASSERT_EQ(bytes.size(), 28U + 4U);
    // Header wires: magic, version 1, type HEARTBEAT (0x02), flags 0, seq,
    // ts_ns 0, payload length 4.
    EXPECT_EQ(bytes[4], 1U);
    EXPECT_EQ(bytes[5], 0x02U);
    EXPECT_EQ(bytes[5], static_cast<std::uint8_t>(T40RType::Heartbeat));
    EXPECT_NE(bytes[5], static_cast<std::uint8_t>(T40RType::Command));
    EXPECT_NE(bytes[5], static_cast<std::uint8_t>(T40RType::CanFrame));
    EXPECT_EQ(rd_u16_le(bytes.data() + 6), 0U);
    EXPECT_EQ(rd_u32_le(bytes.data() + 8), c.seq);
    EXPECT_EQ(rd_u64_le(bytes.data() + 12), 0U);
    EXPECT_EQ(rd_u32_le(bytes.data() + 20), 4U);
    // Payload is u32 LE uptime_ms.
    EXPECT_EQ(bytes[24], static_cast<std::uint8_t>(c.uptime_ms & 0xFFU));
    EXPECT_EQ(bytes[25], static_cast<std::uint8_t>((c.uptime_ms >> 8U) & 0xFFU));
    EXPECT_EQ(bytes[26], static_cast<std::uint8_t>((c.uptime_ms >> 16U) & 0xFFU));
    EXPECT_EQ(bytes[27], static_cast<std::uint8_t>((c.uptime_ms >> 24U) & 0xFFU));
    EXPECT_EQ(rd_u32_le(bytes.data() + 24), c.uptime_ms);
    EXPECT_EQ(rd_u32_le(bytes.data() + 28), crc32_ieee(bytes.data() + 4, 24));

    auto parsed = parse_t40r_frame(bytes);
    ASSERT_TRUE(parsed.ok()) << parsed.error.message;
    EXPECT_EQ(parsed->version, 1U);
    EXPECT_EQ(parsed->type, 0x02U);
    EXPECT_EQ(parsed->flags, 0U);
    EXPECT_EQ(parsed->seq, c.seq);
    EXPECT_EQ(parsed->ts_ns, 0U);
    ASSERT_EQ(parsed->payload.size(), 4U);
    EXPECT_EQ(rd_u32_le(parsed->payload.data()), c.uptime_ms);
  }
}

TEST(T40RTest, RejectsEmptyInput)
{
  auto from_null = parse_t40r_frame(nullptr, 0);
  EXPECT_FALSE(from_null.ok());
  EXPECT_EQ(from_null.error.code, ErrorCode::EmptyInput);

  auto from_null_nonzero = parse_t40r_frame(nullptr, 10);
  EXPECT_FALSE(from_null_nonzero.ok());
  EXPECT_EQ(from_null_nonzero.error.code, ErrorCode::EmptyInput);

  const std::vector<std::uint8_t> empty;
  auto from_empty = parse_t40r_frame(empty);
  EXPECT_FALSE(from_empty.ok());
  EXPECT_EQ(from_empty.error.code, ErrorCode::EmptyInput);

  const auto valid = build_ok(0x02, 1, 2, make_payload(6));
  auto from_zero_size = parse_t40r_frame(valid.data(), 0);
  EXPECT_FALSE(from_zero_size.ok());
  EXPECT_EQ(from_zero_size.error.code, ErrorCode::EmptyInput);
}

TEST(T40RTest, RejectsTruncatedPrefixesAndDeclaredLengthMismatch)
{
  const auto valid = build_ok(
    static_cast<std::uint8_t>(T40RType::RadarUdp), 0x01020304U, 0x1112131415161718ULL,
    make_payload(12, 0x21), 0x0042);
  ASSERT_EQ(valid.size(), 24U + 12U + 4U);

  // Anything below the 28-byte minimum frame is reported as Truncated.
  for (std::size_t cut = 1; cut < kT40ROverhead; ++cut) {
    SCOPED_TRACE("cut " + std::to_string(cut));
    auto parsed = parse_t40r_frame(valid.data(), cut);
    ASSERT_FALSE(parsed.ok());
    EXPECT_EQ(parsed.error.code, ErrorCode::Truncated);
    EXPECT_EQ(parsed.error.offset, cut);
  }
  // From 28 bytes upward the minimum-size check passes and the declared
  // payload length no longer matches the supplied buffer.
  for (const std::size_t cut : {std::size_t{28}, std::size_t{30}, std::size_t{35},
      valid.size() - 1U})
  {
    SCOPED_TRACE("cut " + std::to_string(cut));
    auto parsed = parse_t40r_frame(valid.data(), cut);
    ASSERT_FALSE(parsed.ok());
    EXPECT_EQ(parsed.error.code, ErrorCode::LengthMismatch);
    EXPECT_EQ(parsed.error.offset, 20U);
  }

  // Extra trailing bytes are not ignored.
  auto extended = valid;
  extended.push_back(0x00U);
  auto parsed_ext = parse_t40r_frame(extended);
  ASSERT_FALSE(parsed_ext.ok());
  EXPECT_EQ(parsed_ext.error.code, ErrorCode::LengthMismatch);
  EXPECT_EQ(parsed_ext.error.offset, 20U);

  // Header length field changed in either direction while bytes stay the same.
  for (const std::uint32_t declared : {0U, 11U, 13U, 100U, 65537U, 0xFFFFFFFFU}) {
    auto bytes = valid;
    wr_u32_le(bytes.data() + 20, declared);
    SCOPED_TRACE("declared payload length " + std::to_string(declared));
    auto parsed = parse_t40r_frame(bytes);
    ASSERT_FALSE(parsed.ok());
    EXPECT_EQ(parsed.error.code, ErrorCode::LengthMismatch);
    EXPECT_EQ(parsed.error.offset, 20U);
  }
}

TEST(T40RTest, RejectsBadMagic)
{
  const auto valid = build_ok(0x01, 7, 8, make_payload(16));
  for (std::size_t index = 0; index < 4U; ++index) {
    auto bytes = valid;
    bytes[index] ^= 0x01U;
    SCOPED_TRACE("magic byte " + std::to_string(index));
    auto parsed = parse_t40r_frame(bytes);
    ASSERT_FALSE(parsed.ok());
    EXPECT_EQ(parsed.error.code, ErrorCode::BadMagic);
    EXPECT_EQ(parsed.error.offset, 0U);
  }
  // Even a frame with a valid CRC over [4, end) is rejected when magic differs.
  auto swapped = valid;
  swapped[0] = 'U';
  wr_u32_le(swapped.data() + swapped.size() - 4, crc32_ieee(swapped.data() + 4, swapped.size() - 8));
  auto parsed_swapped = parse_t40r_frame(swapped);
  ASSERT_FALSE(parsed_swapped.ok());
  EXPECT_EQ(parsed_swapped.error.code, ErrorCode::BadMagic);

  std::vector<std::uint8_t> zeros(kT40ROverhead + 8U, 0x00);
  auto parsed_zeros = parse_t40r_frame(zeros);
  ASSERT_FALSE(parsed_zeros.ok());
  EXPECT_EQ(parsed_zeros.error.code, ErrorCode::BadMagic);
}

TEST(T40RTest, RejectsUnsupportedVersion)
{
  const auto valid = build_ok(0x30, 1, 2, make_payload(10));
  for (const std::uint8_t version : {std::uint8_t{0x00}, std::uint8_t{0x02}, std::uint8_t{0xFF}}) {
    // The version byte is checked before the CRC, so changing it alone is
    // enough to reach the UnsupportedVersion branch.
    auto bytes = valid;
    bytes[4] = version;
    SCOPED_TRACE("version " + std::to_string(version));
    auto parsed = parse_t40r_frame(bytes);
    ASSERT_FALSE(parsed.ok());
    EXPECT_EQ(parsed.error.code, ErrorCode::UnsupportedVersion);
    EXPECT_EQ(parsed.error.offset, 4U);

    // Re-signing the frame proves the rejection is not caused by the CRC.
    wr_u32_le(bytes.data() + bytes.size() - 4, crc32_ieee(bytes.data() + 4, bytes.size() - 8));
    auto resigned = parse_t40r_frame(bytes);
    ASSERT_FALSE(resigned.ok());
    EXPECT_EQ(resigned.error.code, ErrorCode::UnsupportedVersion);
    EXPECT_EQ(resigned.error.offset, 4U);
  }
}

TEST(T40RTest, RejectsOversizePayloadAndChecksDeclaredLengthBeforeCrc)
{
  const auto valid = build_ok(0x20, 9, 10, make_payload(8));
  for (const std::uint32_t declared : {std::uint32_t{65537}, std::uint32_t{65538},
      std::uint32_t{100000}, std::uint32_t{0xFFFFFFFF}})
  {
    auto bytes = valid;
    wr_u32_le(bytes.data() + 20, declared);
    SCOPED_TRACE("payload length " + std::to_string(declared));
    auto parsed = parse_t40r_frame(bytes);
    ASSERT_FALSE(parsed.ok());
    EXPECT_EQ(parsed.error.code, ErrorCode::LengthMismatch);
    EXPECT_EQ(parsed.error.offset, 20U);
  }
  // A header only (24 bytes) declaring the maximum 65536 payload bytes is
  // truncated (it is shorter than the 28-byte minimum frame), never read out of bounds.
  const auto header_only = fake_header(kT40RMaxPayload);
  auto parsed_header = parse_t40r_frame(header_only);
  ASSERT_FALSE(parsed_header.ok());
  EXPECT_EQ(parsed_header.error.code, ErrorCode::Truncated);
  EXPECT_EQ(parsed_header.error.offset, header_only.size());
}

TEST(T40RTest, RejectsBadCrc32)
{
  const auto valid = build_ok(
    static_cast<std::uint8_t>(T40RType::RadarUdp), 0x01020304U, 0x1112131415161718ULL,
    make_payload(20, 0x21), 0x0042);
  const std::size_t crc_off = valid.size() - 4U;
  ASSERT_EQ(crc_off, 24U + 20U);
  ASSERT_EQ(rd_u32_le(valid.data() + crc_off), crc32_ieee(valid.data() + 4, crc_off - 4));

  // Corrupt the stored CRC32 in either little-endian byte.
  for (const std::size_t index : {crc_off, crc_off + 1U, crc_off + 2U, crc_off + 3U}) {
    auto bytes = valid;
    bytes[index] ^= 0x04U;
    SCOPED_TRACE("crc byte " + std::to_string(index - crc_off));
    auto parsed = parse_t40r_frame(bytes);
    ASSERT_FALSE(parsed.ok());
    EXPECT_EQ(parsed.error.code, ErrorCode::ChecksumMismatch);
    EXPECT_EQ(parsed.error.offset, crc_off);
  }
  // Corrupt payload bytes (not covered by any other check).
  for (const std::size_t index : {std::size_t{24}, std::size_t{30}, std::size_t{43}}) {
    auto bytes = valid;
    bytes[index] ^= 0x80U;
    auto parsed = parse_t40r_frame(bytes);
    ASSERT_FALSE(parsed.ok());
    EXPECT_EQ(parsed.error.code, ErrorCode::ChecksumMismatch);
    EXPECT_EQ(parsed.error.offset, crc_off);
  }
  // Corrupt covered header bytes: type, flags, seq, ts_ns, length high byte is
  // avoided because a changed length fails the earlier length comparison.
  for (const std::size_t index : {std::size_t{5}, std::size_t{6}, std::size_t{8},
      std::size_t{12}, std::size_t{19}})
  {
    auto bytes = valid;
    bytes[index] ^= 0x01U;
    SCOPED_TRACE("header byte " + std::to_string(index));
    auto parsed = parse_t40r_frame(bytes);
    ASSERT_FALSE(parsed.ok());
    EXPECT_EQ(parsed.error.code, ErrorCode::ChecksumMismatch);
    EXPECT_EQ(parsed.error.offset, crc_off);
  }
  // Changing magic bytes does not affect the CRC coverage: a zero-payload
  // frame with corrupted trailer still fails with CRC at offset 24.
  auto zero_payload = build_ok(0x20, 1, 2, {});
  ASSERT_EQ(zero_payload.size(), 28U);
  zero_payload[27] ^= 0x10U;
  auto parsed_zero = parse_t40r_frame(zero_payload);
  ASSERT_FALSE(parsed_zero.ok());
  EXPECT_EQ(parsed_zero.error.code, ErrorCode::ChecksumMismatch);
  EXPECT_EQ(parsed_zero.error.offset, 24U);
}

TEST(T40RTest, ExtractsRadarUdpFramesForPort40204Only)
{
  const auto data = make_payload(50, 0x40);
  // 40204 == 0x9D0C, little-endian bytes 0x0C 0x9D.
  const auto payload = concat({bytes_of({0x0C, 0x9D}), data});
  const auto bytes = build_ok(
    static_cast<std::uint8_t>(T40RType::RadarUdp), 0xCAFEU, 0xBEEFULL, payload);
  auto frame = parse_t40r_frame(bytes);
  ASSERT_TRUE(frame.ok()) << frame.error.message;
  ASSERT_EQ(frame->payload.size(), 2U + data.size());

  std::vector<std::uint8_t> datagram = {0xAA, 0xBB};  // sentinel overwritten on success
  EXPECT_TRUE(extract_radar_udp_40204(*frame, datagram));
  EXPECT_EQ(datagram, data);

  // Smallest accepted payload is the 2-byte port plus at least one data byte.
  const auto one_byte_payload = concat({bytes_of({0x0C, 0x9D}), bytes_of({0x77})});
  const auto one_byte_frame = build_ok(0x20, 1, 2, one_byte_payload);
  auto one_byte_parsed = parse_t40r_frame(one_byte_frame);
  ASSERT_TRUE(one_byte_parsed.ok());
  datagram = {0xEE};
  EXPECT_TRUE(extract_radar_udp_40204(*one_byte_parsed, datagram));
  EXPECT_EQ(datagram, bytes_of({0x77}));

  // Port field alone or empty payload is not a datagram to extract.
  for (const auto & short_payload : {std::vector<std::uint8_t>{},
      bytes_of({0x0C}), bytes_of({0x0C, 0x9D})})
  {
    const auto short_frame = build_ok(0x20, 1, 2, short_payload);
    auto parsed = parse_t40r_frame(short_frame);
    ASSERT_TRUE(parsed.ok());
    datagram = {0xAA, 0xBB};
    EXPECT_FALSE(extract_radar_udp_40204(*parsed, datagram));
    EXPECT_EQ(datagram, (std::vector<std::uint8_t>{0xAA, 0xBB}));
  }

  // Other source ports, including the byte-swapped value 0x0C9D == 3229.
  const auto port_cases = [&](std::uint16_t port) {
      auto p = concat({bytes_of({static_cast<int>(port & 0xFFU),
        static_cast<int>((port >> 8U) & 0xFFU)}), data});
      auto b = build_ok(0x20, 1, 2, p);
      auto parsed = parse_t40r_frame(b);
      if (!parsed.ok()) {
        throw std::runtime_error(parsed.error.message);
      }
      std::vector<std::uint8_t> out = {0xAA, 0xBB};
      EXPECT_FALSE(extract_radar_udp_40204(*parsed, out)) << "port " << port;
      EXPECT_EQ(out, (std::vector<std::uint8_t>{0xAA, 0xBB}));
    };
  for (const std::uint16_t port : {std::uint16_t{0}, std::uint16_t{3229}, std::uint16_t{40203},
      std::uint16_t{40205}, std::uint16_t{50007}, std::uint16_t{0xFFFF}})
  {
    port_cases(port);
  }
  // Reversed-endian 40204 bytes decode as 3229, not 40204.
  {
    auto p = concat({bytes_of({0x9D, 0x0C}), data});
    auto b = build_ok(0x20, 1, 2, p);
    auto parsed = parse_t40r_frame(b);
    ASSERT_TRUE(parsed.ok());
    datagram = {0xAA};
    EXPECT_FALSE(extract_radar_udp_40204(*parsed, datagram));
    EXPECT_EQ(datagram, bytes_of({0xAA}));
  }

  // Correct port with any other message type is not extracted.
  for (const std::uint8_t type : {std::uint8_t{0x00}, std::uint8_t{0x01}, std::uint8_t{0x02},
      std::uint8_t{0x10}, std::uint8_t{0x30}, std::uint8_t{0x40}, std::uint8_t{0x41},
      std::uint8_t{0x50}, std::uint8_t{0xFF}})
  {
    const auto other = build_ok(type, 3, 4, payload);
    auto parsed = parse_t40r_frame(other);
    ASSERT_TRUE(parsed.ok());
    datagram = {0xAA, 0xBB};
    EXPECT_FALSE(extract_radar_udp_40204(*parsed, datagram)) << "type " << static_cast<int>(type);
    EXPECT_EQ(datagram, (std::vector<std::uint8_t>{0xAA, 0xBB}));
  }
}

TEST(T40RTest, ExtractedRealRadarDatagramStillDecodesEndToEnd)
{
  const auto & real = real_fixture().datagrams.front();
  ASSERT_EQ(real_fixture().sha256, kFixtureSha256);
  const auto t40r_payload = concat({bytes_of({0x0C, 0x9D}), real});
  const auto bytes = build_ok(
    static_cast<std::uint8_t>(T40RType::RadarUdp), 100, 200, t40r_payload, 0x0001);
  auto frame = parse_t40r_frame(bytes);
  ASSERT_TRUE(frame.ok()) << frame.error.message;

  std::vector<std::uint8_t> datagram;
  ASSERT_TRUE(extract_radar_udp_40204(*frame, datagram));
  ASSERT_EQ(datagram, real);
  const auto decoded = decode_radar_udp_datagram(datagram);
  ASSERT_EQ(decoded.kind, DatagramKind::Accepted);
  EXPECT_EQ(decoded.frame.source_seq, 37960U);
  EXPECT_EQ(decoded.frame.points.size(), 252U);
  EXPECT_EQ(decoded.frame.points.front().intensity, 5117.0);
}

TEST(T40RTest, StreamParserFeedsOneFrameOneByteAtATime)
{
  const auto payload = make_payload(40, 0x6B);
  const auto frame = build_ok(
    static_cast<std::uint8_t>(T40RType::RadarUdp), 0x01020304U, 0x0F1E2D3C4B5A6978ULL,
    payload, 0x1357);
  ASSERT_EQ(frame.size(), 68U);

  T40RStreamParser parser;
  std::vector<T40RFrame> frames;
  std::size_t errors = 0;
  std::uint64_t discarded = 0;
  for (std::size_t i = 0; i < frame.size(); ++i) {
    // Empty feeds must be harmless no-ops at any point.
    if (i % 5U == 0U) {
      const auto empty1 = parser.feed(nullptr, 0);
      EXPECT_TRUE(empty1.frames.empty());
      EXPECT_TRUE(empty1.errors.empty());
      EXPECT_EQ(empty1.discarded_bytes, 0U);
      const auto empty2 = parser.feed(frame.data() + i, 0);
      EXPECT_TRUE(empty2.frames.empty());
      EXPECT_TRUE(empty2.errors.empty());
      EXPECT_EQ(empty2.discarded_bytes, 0U);
    }
    const auto result = parser.feed(frame.data() + i, 1);
    EXPECT_TRUE(result.errors.empty());
    EXPECT_EQ(result.discarded_bytes, 0U);
    if (i + 1U < frame.size()) {
      // Nothing is emitted until the final CRC byte arrives.
      EXPECT_TRUE(result.frames.empty()) << "byte " << i;
      EXPECT_EQ(parser.buffered_bytes(), i + 1U);
    } else {
      ASSERT_EQ(result.frames.size(), 1U);
      EXPECT_EQ(parser.buffered_bytes(), 0U);
    }
    frames.insert(frames.end(), result.frames.begin(), result.frames.end());
    errors += result.errors.size();
    discarded += result.discarded_bytes;
  }
  ASSERT_EQ(frames.size(), 1U);
  EXPECT_EQ(errors, 0U);
  EXPECT_EQ(discarded, 0U);
  EXPECT_EQ(frames[0].type, 0x20U);
  EXPECT_EQ(frames[0].flags, 0x1357U);
  EXPECT_EQ(frames[0].seq, 0x01020304U);
  EXPECT_EQ(frames[0].ts_ns, 0x0F1E2D3C4B5A6978ULL);
  EXPECT_EQ(frames[0].payload, payload);
}

TEST(T40RTest, StreamParserHandlesArbitraryChunkBoundaries)
{
  const auto payload = make_payload(60, 0x29);
  const auto frame = build_ok(
    static_cast<std::uint8_t>(T40RType::Status), 0xA0B0C0D0U, 0x1122334455667788ULL,
    payload, 0x0021);
  ASSERT_EQ(frame.size(), 88U);

  const std::size_t chunk_sizes[] = {1, 2, 3, 5, 7, 13, 23, 24, 25, 31, 44, 87, 88, 200};
  for (const std::size_t chunk_size : chunk_sizes) {
    SCOPED_TRACE("chunk size " + std::to_string(chunk_size));
    T40RStreamParser parser;
    std::vector<T40RFrame> frames;
    std::size_t errors = 0;
    std::uint64_t discarded = 0;
    std::size_t pos = 0;
    while (pos < frame.size()) {
      const std::size_t n = std::min(chunk_size, frame.size() - pos);
      const auto result = parser.feed(frame.data() + pos, n);
      frames.insert(frames.end(), result.frames.begin(), result.frames.end());
      errors += result.errors.size();
      discarded += result.discarded_bytes;
      EXPECT_LE(parser.buffered_bytes(), frame.size());
      pos += n;
    }
    EXPECT_EQ(parser.buffered_bytes(), 0U);
    EXPECT_EQ(errors, 0U);
    EXPECT_EQ(discarded, 0U);
    ASSERT_EQ(frames.size(), 1U);
    EXPECT_EQ(frames[0].type, 0x30U);
    EXPECT_EQ(frames[0].flags, 0x0021U);
    EXPECT_EQ(frames[0].seq, 0xA0B0C0D0U);
    EXPECT_EQ(frames[0].ts_ns, 0x1122334455667788ULL);
    EXPECT_EQ(frames[0].payload, payload);
  }
}

TEST(T40RTest, StreamParserMultipleFramesWithGarbagePrefixAndSuffix)
{
  const auto p1 = make_payload(5, 0x01);
  const auto p2 = make_payload(40, 0x02);
  const auto p3 = make_payload(4, 0x03);
  const auto p4 = make_payload(10, 0x04);
  const auto f1 = build_ok(0x01, 1, 100, p1, 0x0001);
  const auto f2 = build_ok(0x20, 2, 200, p2, 0x0002);
  const auto f3 = build_ok(0x02, 3, 300, p3, 0x0003);
  const auto f4 = build_ok(0x50, 4, 400, p4, 0x0004);
  ASSERT_EQ(f1.size(), 33U);
  ASSERT_EQ(f2.size(), 68U);
  ASSERT_EQ(f3.size(), 32U);
  ASSERT_EQ(f4.size(), 38U);

  // prefix "junk!" (5) + f1 + "xx" (2) + f2 + f3 + "TXYZ" (4) + f4 + suffix "z" (1)
  const auto stream = concat({
    bytes_of({'j', 'u', 'n', 'k', '!'}), f1, bytes_of({'x', 'x'}), f2, f3,
    bytes_of({'T', 'X', 'Y', 'Z'}), f4, bytes_of({'z'})});
  T40RStreamParser parser;
  const auto result = parser.feed(stream.data(), stream.size());
  ASSERT_EQ(result.frames.size(), 4U);
  EXPECT_TRUE(result.errors.empty());
  EXPECT_EQ(result.discarded_bytes, 11U);  // 5 + 2 + 4 garbage bytes
  EXPECT_EQ(parser.buffered_bytes(), 1U);  // trailing 'z' kept as possible magic start

  const std::uint8_t types[4] = {0x01, 0x20, 0x02, 0x50};
  const std::uint32_t seqs[4] = {1, 2, 3, 4};
  const std::uint64_t tss[4] = {100, 200, 300, 400};
  const std::uint16_t flags[4] = {0x0001, 0x0002, 0x0003, 0x0004};
  const std::vector<std::uint8_t> * payloads[4] = {&p1, &p2, &p3, &p4};
  for (std::size_t i = 0; i < 4U; ++i) {
    EXPECT_EQ(result.frames[i].type, types[i]) << "frame " << i;
    EXPECT_EQ(result.frames[i].seq, seqs[i]) << "frame " << i;
    EXPECT_EQ(result.frames[i].ts_ns, tss[i]) << "frame " << i;
    EXPECT_EQ(result.frames[i].flags, flags[i]) << "frame " << i;
    EXPECT_EQ(result.frames[i].payload, *payloads[i]) << "frame " << i;
  }

  // Feeding a fifth frame must consume the retained suffix 'z' as garbage.
  const auto p5 = make_payload(7, 0x05);
  const auto f5 = build_ok(0x30, 5, 500, p5, 0x0005);
  const auto next = parser.feed(f5.data(), f5.size());
  ASSERT_EQ(next.frames.size(), 1U);
  EXPECT_TRUE(next.errors.empty());
  EXPECT_EQ(next.discarded_bytes, 1U);  // the buffered 'z'
  EXPECT_EQ(next.frames[0].seq, 5U);
  EXPECT_EQ(next.frames[0].payload, p5);
  EXPECT_EQ(parser.buffered_bytes(), 0U);

  // A large garbage-only suffix without any magic is almost fully discarded,
  // leaving only the last three bytes as a possible partial magic.
  T40RStreamParser tail_parser;
  std::vector<std::uint8_t> garbage(100U, static_cast<std::uint8_t>('x'));
  const auto garbage_result = tail_parser.feed(garbage.data(), garbage.size());
  EXPECT_TRUE(garbage_result.frames.empty());
  EXPECT_TRUE(garbage_result.errors.empty());
  EXPECT_EQ(garbage_result.discarded_bytes, 97U);
  EXPECT_EQ(tail_parser.buffered_bytes(), 3U);
  // Feeding another 100 garbage bytes discards exactly those 100 new bytes.
  std::vector<std::uint8_t> more(100U, static_cast<std::uint8_t>('y'));
  const auto more_result = tail_parser.feed(more.data(), more.size());
  EXPECT_TRUE(more_result.frames.empty());
  EXPECT_TRUE(more_result.errors.empty());
  EXPECT_EQ(more_result.discarded_bytes, 100U);
  EXPECT_EQ(tail_parser.buffered_bytes(), 3U);
  // A valid frame afterwards recovers and discards the retained 3 bytes.
  const auto recovered = tail_parser.feed(f5.data(), f5.size());
  ASSERT_EQ(recovered.frames.size(), 1U);
  EXPECT_TRUE(recovered.errors.empty());
  EXPECT_EQ(recovered.discarded_bytes, 3U);
  EXPECT_EQ(recovered.frames[0].seq, 5U);
  EXPECT_EQ(tail_parser.buffered_bytes(), 0U);
}

TEST(T40RTest, StreamParserRecoversAfterBadCrcFrame)
{
  auto bad = build_ok(
    static_cast<std::uint8_t>(T40RType::RadarUdp), 10, 1000, make_payload(32, 0x77));
  bad[24 + 5] ^= 0x01U;  // corrupt payload byte -> CRC32 mismatch
  ASSERT_EQ(bad.size(), 60U);
  const auto good_payload = make_payload(16, 0x12);
  const auto good = build_ok(0x02, 11, 2000, good_payload, 0x0003);

  // Variant 1: bad frame and good frame in one feed.
  {
    T40RStreamParser parser;
    const auto stream = concat({bad, good});
    const auto result = parser.feed(stream.data(), stream.size());
    ASSERT_EQ(result.frames.size(), 1U);
    EXPECT_EQ(result.frames[0].seq, 11U);
    EXPECT_EQ(result.frames[0].payload, good_payload);
    ASSERT_EQ(result.errors.size(), 1U);
    EXPECT_EQ(result.errors[0].code, ErrorCode::ChecksumMismatch);
    EXPECT_EQ(result.discarded_bytes, bad.size());
    EXPECT_EQ(parser.buffered_bytes(), 0U);
  }

  // Variant 2: the bad frame arrives alone, then the good frame arrives.
  {
    T40RStreamParser parser;
    const auto first = parser.feed(bad.data(), bad.size());
    EXPECT_TRUE(first.frames.empty());
    ASSERT_EQ(first.errors.size(), 1U);
    EXPECT_EQ(first.errors[0].code, ErrorCode::ChecksumMismatch);
    EXPECT_EQ(first.discarded_bytes, bad.size() - 3U);
    EXPECT_EQ(parser.buffered_bytes(), 3U);

    const auto second = parser.feed(good.data(), good.size());
    ASSERT_EQ(second.frames.size(), 1U);
    EXPECT_TRUE(second.errors.empty());
    EXPECT_EQ(second.discarded_bytes, 3U);
    EXPECT_EQ(first.discarded_bytes + second.discarded_bytes, bad.size());
    EXPECT_EQ(second.frames[0].seq, 11U);
    EXPECT_EQ(second.frames[0].payload, good_payload);
    EXPECT_EQ(parser.buffered_bytes(), 0U);
  }

  // Variant 3: two bad frames followed by two good frames; errors accumulate
  // per bad frame and every good frame is still delivered in order.
  {
    T40RStreamParser parser;
    const auto good2 = build_ok(0x30, 12, 3000, make_payload(9, 0x34));
    const auto stream = concat({bad, bad, good, good2});
    const auto result = parser.feed(stream.data(), stream.size());
    ASSERT_EQ(result.frames.size(), 2U);
    EXPECT_EQ(result.frames[0].seq, 11U);
    EXPECT_EQ(result.frames[1].seq, 12U);
    ASSERT_EQ(result.errors.size(), 2U);
    EXPECT_EQ(result.errors[0].code, ErrorCode::ChecksumMismatch);
    EXPECT_EQ(result.errors[1].code, ErrorCode::ChecksumMismatch);
    EXPECT_EQ(result.discarded_bytes, 2U * bad.size());
    EXPECT_EQ(parser.buffered_bytes(), 0U);
  }
}

TEST(T40RTest, StreamParserRecoversAfterBadVersionAndOversizeLength)
{
  const auto good_payload = make_payload(12, 0x55);
  const auto good = build_ok(0x20, 77, 888, good_payload);

  // Bad version frame arrives alone: error is reported, only a small tail stays
  // buffered, and the next valid frame is still parsed.
  {
    auto bad_version = build_ok(0x20, 1, 2, make_payload(8));
    bad_version[4] = 0x02U;
    T40RStreamParser parser;
    const auto first = parser.feed(bad_version.data(), bad_version.size());
    EXPECT_TRUE(first.frames.empty());
    ASSERT_EQ(first.errors.size(), 1U);
    EXPECT_EQ(first.errors[0].code, ErrorCode::UnsupportedVersion);
    EXPECT_EQ(first.discarded_bytes, bad_version.size() - 3U);
    EXPECT_EQ(parser.buffered_bytes(), 3U);

    const auto second = parser.feed(good.data(), good.size());
    ASSERT_EQ(second.frames.size(), 1U);
    EXPECT_TRUE(second.errors.empty());
    EXPECT_EQ(second.frames[0].seq, 77U);
    EXPECT_EQ(second.frames[0].payload, good_payload);
    EXPECT_EQ(second.discarded_bytes, 3U);
    EXPECT_EQ(first.discarded_bytes + second.discarded_bytes, bad_version.size());
    EXPECT_EQ(parser.buffered_bytes(), 0U);
  }

  // Bad version frame followed immediately by a good frame in one feed.
  {
    auto bad_version = build_ok(0x20, 1, 2, make_payload(8));
    bad_version[4] = 0x00U;
    T40RStreamParser parser;
    const auto stream = concat({bad_version, good});
    const auto result = parser.feed(stream.data(), stream.size());
    ASSERT_EQ(result.frames.size(), 1U);
    EXPECT_EQ(result.frames[0].seq, 77U);
    ASSERT_EQ(result.errors.size(), 1U);
    EXPECT_EQ(result.errors[0].code, ErrorCode::UnsupportedVersion);
    EXPECT_EQ(result.discarded_bytes, bad_version.size());
    EXPECT_EQ(parser.buffered_bytes(), 0U);
  }

  // Oversize length field (65537 > 65536): rejected without waiting for bytes
  // that will never arrive, and the following valid frame is recovered.
  for (const std::uint32_t oversize : {std::uint32_t{kT40RMaxPayload + 1U},
      std::uint32_t{0xFFFFFFFF}})
  {
    SCOPED_TRACE("oversize length " + std::to_string(oversize));
    const auto fake = fake_header(oversize);
    T40RStreamParser parser;
    const auto stream = concat({fake, good});
    const auto result = parser.feed(stream.data(), stream.size());
    ASSERT_EQ(result.frames.size(), 1U);
    EXPECT_EQ(result.frames[0].seq, 77U);
    EXPECT_EQ(result.frames[0].payload, good_payload);
    ASSERT_EQ(result.errors.size(), 1U);
    EXPECT_EQ(result.errors[0].code, ErrorCode::LengthMismatch);
    EXPECT_EQ(result.discarded_bytes, fake.size());
    EXPECT_EQ(parser.buffered_bytes(), 0U);
  }
}

TEST(T40RTest, StreamParserPartialMagicSplitAcrossFeeds)
{
  const auto payload = make_payload(20, 0x31);
  const auto frame = build_ok(0x50, 0x55AAU, 0x0102030405060708ULL, payload, 0x0009);
  ASSERT_EQ(frame.size(), 48U);

  // Split inside the four magic bytes at every possible position.
  for (std::size_t split = 1; split <= 3U; ++split) {
    SCOPED_TRACE("split at " + std::to_string(split));
    T40RStreamParser parser;
    const auto first = parser.feed(frame.data(), split);
    EXPECT_TRUE(first.frames.empty());
    EXPECT_TRUE(first.errors.empty());
    EXPECT_EQ(first.discarded_bytes, 0U);
    EXPECT_EQ(parser.buffered_bytes(), split);

    const auto second = parser.feed(frame.data() + split, frame.size() - split);
    ASSERT_EQ(second.frames.size(), 1U);
    EXPECT_TRUE(second.errors.empty());
    EXPECT_EQ(second.discarded_bytes, 0U);
    EXPECT_EQ(parser.buffered_bytes(), 0U);
    EXPECT_EQ(second.frames[0].seq, 0x55AAU);
    EXPECT_EQ(second.frames[0].payload, payload);
  }

  // Garbage followed by "T40" ends a feed with the 3-byte partial magic kept;
  // the next feed starts with "R" and the rest of the frame.
  {
    std::vector<std::uint8_t> garbage(30U, static_cast<std::uint8_t>('x'));
    garbage.insert(garbage.end(), {'T', '4', '0'});
    T40RStreamParser parser;
    const auto first = parser.feed(garbage.data(), garbage.size());
    EXPECT_TRUE(first.frames.empty());
    EXPECT_TRUE(first.errors.empty());
    EXPECT_EQ(first.discarded_bytes, 30U);
    EXPECT_EQ(parser.buffered_bytes(), 3U);

    std::vector<std::uint8_t> rest = {'R'};
    rest.insert(rest.end(), frame.begin() + 4, frame.end());
    const auto second = parser.feed(rest.data(), rest.size());
    ASSERT_EQ(second.frames.size(), 1U);
    EXPECT_TRUE(second.errors.empty());
    EXPECT_EQ(second.discarded_bytes, 0U);
    EXPECT_EQ(second.frames[0].seq, 0x55AAU);
    EXPECT_EQ(second.frames[0].payload, payload);
    EXPECT_EQ(parser.buffered_bytes(), 0U);
  }

  // Short garbage (< 24 bytes, so the scanner has not run yet) that ends in
  // "T4"; the next feed supplies "0R" plus the rest of the frame.
  {
    T40RStreamParser parser;
    const std::vector<std::uint8_t> first_bytes = {'a', 'b', 'c', 'T', '4'};
    const auto first = parser.feed(first_bytes.data(), first_bytes.size());
    EXPECT_TRUE(first.frames.empty());
    EXPECT_TRUE(first.errors.empty());
    EXPECT_EQ(first.discarded_bytes, 0U);
    EXPECT_EQ(parser.buffered_bytes(), 5U);

    std::vector<std::uint8_t> rest = {'0', 'R'};
    rest.insert(rest.end(), frame.begin() + 4, frame.end());
    const auto second = parser.feed(rest.data(), rest.size());
    ASSERT_EQ(second.frames.size(), 1U);
    EXPECT_TRUE(second.errors.empty());
    EXPECT_EQ(second.discarded_bytes, 3U);
    EXPECT_EQ(second.frames[0].seq, 0x55AAU);
    EXPECT_EQ(second.frames[0].payload, payload);
    EXPECT_EQ(parser.buffered_bytes(), 0U);
  }
}

TEST(T40RTest, StreamParserKeepsBufferBoundedOnHostileInput)
{
  // A fake header claiming the maximum legal payload (65536), followed by
  // zeros that never form a valid CRC32 or a new magic.
  const auto fake = fake_header(kT40RMaxPayload);
  std::vector<std::uint8_t> hostile = fake;
  hostile.insert(hostile.end(), 8U * 8200U, 0x00U);  // 24 + 65600 = 65624 bytes
  ASSERT_EQ(hostile.size(), 65624U);

  T40RStreamParser parser;
  std::vector<T40RFrame> frames;
  std::vector<Error> errors;
  std::uint64_t discarded = 0;
  bool saw_crc_error = false;
  std::size_t pos = 0;
  while (pos < hostile.size()) {
    const std::size_t n = std::min<std::size_t>(8200U, hostile.size() - pos);
    const auto result = parser.feed(hostile.data() + pos, n);
    frames.insert(frames.end(), result.frames.begin(), result.frames.end());
    errors.insert(errors.end(), result.errors.begin(), result.errors.end());
    discarded += result.discarded_bytes;
    for (const auto & error : result.errors) {
      if (error.code == ErrorCode::ChecksumMismatch) {
        saw_crc_error = true;
      }
    }
    EXPECT_LE(parser.buffered_bytes(), kStreamHardCap);
    pos += n;
  }
  EXPECT_TRUE(frames.empty());
  EXPECT_TRUE(saw_crc_error);
  EXPECT_FALSE(errors.empty());
  // Every hostile byte is either discarded or still buffered; the buffer is small.
  EXPECT_EQ(discarded + parser.buffered_bytes(), hostile.size());
  EXPECT_LE(parser.buffered_bytes(), 3U);

  // A valid frame arriving after the hostile bytes must still be extracted.
  const auto good_payload = make_payload(16, 0x66);
  const auto good = build_ok(0x02, 0x1234U, 0x5678ULL, good_payload);
  const auto tail = parser.feed(good.data(), good.size());
  ASSERT_EQ(tail.frames.size(), 1U);
  EXPECT_TRUE(tail.errors.empty());
  EXPECT_EQ(tail.frames[0].seq, 0x1234U);
  EXPECT_EQ(tail.frames[0].payload, good_payload);
  EXPECT_EQ(parser.buffered_bytes(), 0U);
  EXPECT_EQ(discarded + tail.discarded_bytes, hostile.size());

  // Fake header with maximum length followed by a huge single garbage feed
  // larger than the hard cap must not grow the buffer without bound.
  T40RStreamParser cap_parser;
  const auto hostile_header = fake_header(kT40RMaxPayload);
  const auto first = cap_parser.feed(hostile_header.data(), hostile_header.size());
  EXPECT_TRUE(first.frames.empty());
  EXPECT_TRUE(first.errors.empty());
  EXPECT_EQ(cap_parser.buffered_bytes(), 24U);
  std::vector<std::uint8_t> bulk(200000U, 0x00U);
  const auto bulk_result = cap_parser.feed(bulk.data(), bulk.size());
  EXPECT_TRUE(bulk_result.frames.empty());
  EXPECT_LE(cap_parser.buffered_bytes(), kStreamHardCap);
  EXPECT_EQ(bulk_result.discarded_bytes + cap_parser.buffered_bytes(),
    hostile_header.size() + bulk.size());
  // Still able to resynchronise on a valid frame afterwards.
  const auto after_bulk = cap_parser.feed(good.data(), good.size());
  ASSERT_EQ(after_bulk.frames.size(), 1U);
  EXPECT_EQ(after_bulk.frames[0].seq, 0x1234U);
  EXPECT_EQ(cap_parser.buffered_bytes(), 0U);
}

TEST(T40RTest, StreamParserResetAndEmptyFeeds)
{
  const auto frame = build_ok(0x20, 0x9999U, 42, make_payload(20, 0x77));
  T40RStreamParser parser;
  const auto empty_ptr = parser.feed(nullptr, 10);
  EXPECT_TRUE(empty_ptr.frames.empty());
  EXPECT_TRUE(empty_ptr.errors.empty());
  EXPECT_EQ(empty_ptr.discarded_bytes, 0U);
  EXPECT_EQ(parser.buffered_bytes(), 0U);
  const auto partial = parser.feed(frame.data(), 10);
  EXPECT_TRUE(partial.frames.empty());
  EXPECT_EQ(parser.buffered_bytes(), 10U);
  const auto zero = parser.feed(frame.data(), 0);
  EXPECT_TRUE(zero.frames.empty());
  EXPECT_EQ(zero.discarded_bytes, 0U);
  EXPECT_EQ(parser.buffered_bytes(), 10U);

  parser.reset();
  EXPECT_EQ(parser.buffered_bytes(), 0U);

  // After reset only fresh bytes are parsed: no stale partial frame remains.
  const auto parsed = parser.feed(frame.data(), frame.size());
  ASSERT_EQ(parsed.frames.size(), 1U);
  EXPECT_TRUE(parsed.errors.empty());
  EXPECT_EQ(parsed.discarded_bytes, 0U);
  EXPECT_EQ(parsed.frames[0].seq, 0x9999U);
  EXPECT_EQ(parsed.frames[0].payload, make_payload(20, 0x77));
  EXPECT_EQ(parser.buffered_bytes(), 0U);
}

}  // namespace
