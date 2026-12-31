#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <stdexcept>
#include <utility>
#include <vector>

#include "rd2484r_core/blackbox_0x00f0.hpp"
#include "rd2484r_core/crc.hpp"
#include "rd2484r_core/dji_v2.hpp"
#include "test_helpers.hpp"

namespace
{

using namespace rd2484r;
using namespace rd2484r_test;

std::vector<std::uint8_t> make_payload(std::size_t size, std::uint8_t seed = 0x11)
{
  std::vector<std::uint8_t> payload(size);
  for (std::size_t i = 0; i < size; ++i) {
    payload[i] = static_cast<std::uint8_t>((seed + i * 7U) & 0xFFU);
  }
  return payload;
}

std::vector<std::uint8_t> build_ok(
  std::uint16_t msg_id, std::uint32_t seq, const std::vector<std::uint8_t> & payload,
  std::uint16_t sender = 0, std::uint16_t receiver = 0)
{
  auto built = build_dji_v2_frame(msg_id, seq, payload.data(), payload.size(), sender, receiver);
  if (!built.ok()) {
    throw std::runtime_error("build_dji_v2_frame failed: " + built.error.message);
  }
  return *built;
}

// Recompute both checksums so a deliberately mutated frame fails only for the
// reason the test wants to exercise.
void resign(std::vector<std::uint8_t> & frame)
{
  ASSERT_GE(frame.size(), kDjiV2MinFrameSize);
  frame[23] = crc8_dji(frame.data(), 23);
  const std::size_t trailer_off = frame.size() - 2;
  wr_u16_le(frame.data() + trailer_off, crc16_dji(frame.data(), trailer_off));
}

TEST(DjiV2Test, RealFixtureIntegrity)
{
  const auto & fixture = real_fixture();
  ASSERT_EQ(fixture.datagrams.size(), 60U);
  EXPECT_EQ(fixture.sha256, kFixtureSha256);
  EXPECT_EQ(fixture.raw.size(), 188136U);
  EXPECT_EQ(sha256_hex(fixture.raw.data(), fixture.raw.size()), kFixtureSha256);
  EXPECT_EQ(expected_frames().size(), 60U);
}

TEST(DjiV2Test, ParsesAllSixtyRealFixtureFrames)
{
  const auto & datagrams = real_fixture().datagrams;
  ASSERT_EQ(datagrams.size(), 60U);

  std::uint32_t previous_outer_seq = 0;
  for (std::size_t i = 0; i < datagrams.size(); ++i) {
    const auto & bytes = datagrams[i];
    SCOPED_TRACE("fixture frame index " + std::to_string(i));

    // Independently check the outer wire checksums before parsing.
    ASSERT_GE(bytes.size(), kDjiV2MinFrameSize);
    EXPECT_EQ(bytes[0], 0x55U);
    EXPECT_EQ(bytes[1] & 0x3FU, 0x18U);
    EXPECT_EQ(bytes[2] & 0xFCU, 0x08U);
    EXPECT_EQ(rd_u16_le(bytes.data() + 3), bytes.size());
    EXPECT_EQ(bytes[23], crc8_dji(bytes.data(), 23));
    EXPECT_EQ(rd_u16_le(bytes.data() + bytes.size() - 2), crc16_dji(bytes.data(), bytes.size() - 2));

    auto parsed = parse_dji_v2_frame(bytes);
    ASSERT_TRUE(parsed.ok()) << parsed.error.message;
    EXPECT_EQ(parsed->msg_id, kMsgBlackboxV2);
    EXPECT_EQ(parsed->msg_id, 0x00F0U);
    EXPECT_EQ(parsed->payload.size(), bytes.size() - kDjiV2MinFrameSize);
    ASSERT_GE(parsed->payload.size(), 3U);
    EXPECT_EQ(parsed->payload[0], 0x03U);
    EXPECT_EQ(parsed->payload[1], 0x10U);
    EXPECT_EQ(parsed->payload[2], 0x07U);
    EXPECT_EQ(parsed->payload.size(), 19U + static_cast<std::size_t>(rd_u16_le(parsed->payload.data() + 13)));
    EXPECT_EQ(parsed->sender, 0x1806U);
    EXPECT_EQ(parsed->receiver, 0x1D00U);
    EXPECT_EQ(parsed->sender, 6150U);
    EXPECT_EQ(parsed->receiver, 7424U);
    if (i > 0) {
      EXPECT_GT(parsed->seq, previous_outer_seq);
    }
    previous_outer_seq = parsed->seq;
  }

  auto first = parse_dji_v2_frame(datagrams.front());
  ASSERT_TRUE(first.ok());
  EXPECT_EQ(first->seq, 46508U);
  auto last = parse_dji_v2_frame(datagrams.back());
  ASSERT_TRUE(last.ok());
  EXPECT_EQ(last->seq, 46780U);
}

TEST(DjiV2Test, BuildParseRoundtripAcrossPayloadSizes)
{
  const std::size_t max_payload = kDjiV2MaxFrameSize - kDjiV2HeaderSize - 2U;
  const std::size_t sizes[] = {
    0, 1, 2, 3, 7, 11, 12, 19, 100, 257, 1024, 4096, max_payload};
  const std::uint16_t msg_ids[] = {
    0x00F0, 0x1E61, 0x0000, 0xFFFF, 0x1234, 0xABCD, 0x00F1, 0x8000, 0x7FFF,
    0x0010, 0x0100, 0x00F0, 0x1E61};
  const std::uint32_t seqs[] = {
    0, 1, 0xFFFFFFFFU, 0x01020304U, 0x7FFFFFFFU, 0x80000000U, 0xDEADBEEFU,
    0x12345678U, 0xFFFFFFFEU, 42, 43, 44, 45};
  const std::uint16_t senders[] = {
    0, 0x1806, 0xFFFF, 0x1D00, 0, 1, 2, 3, 4, 5, 6, 7, 0x1806};
  const std::uint16_t receivers[] = {
    0, 0x1D00, 0, 0xFFFF, 0x1806, 1, 2, 3, 4, 5, 6, 7, 0x1D00};

  for (std::size_t i = 0; i < std::size(sizes); ++i) {
    SCOPED_TRACE("payload size " + std::to_string(sizes[i]));
    const auto payload = make_payload(sizes[i], static_cast<std::uint8_t>(i));
    auto built = build_dji_v2_frame(
      msg_ids[i], seqs[i], payload.empty() ? nullptr : payload.data(), payload.size(),
      senders[i], receivers[i]);
    ASSERT_TRUE(built.ok()) << built.error.message;
    const auto & bytes = *built;

    ASSERT_EQ(bytes.size(), kDjiV2HeaderSize + payload.size() + 2U);
    EXPECT_EQ(bytes[0], 0x55U);
    EXPECT_EQ(bytes[1] & 0x3FU, 0x18U);
    EXPECT_EQ(bytes[2] & 0xFCU, 0x08U);
    EXPECT_EQ(rd_u16_le(bytes.data() + 3), bytes.size());
    EXPECT_EQ(rd_u32_le(bytes.data() + 7), seqs[i]);
    EXPECT_EQ(rd_u16_le(bytes.data() + 12), senders[i]);
    EXPECT_EQ(rd_u16_le(bytes.data() + 18), receivers[i]);
    EXPECT_EQ(bytes[23], crc8_dji(bytes.data(), 23));
    // msg_id is the only big-endian field: bytes [24,25] = high, low.
    EXPECT_EQ((static_cast<std::uint16_t>(bytes[24]) << 8U) | bytes[25], msg_ids[i]);
    ASSERT_EQ(bytes[24], static_cast<std::uint8_t>((msg_ids[i] >> 8U) & 0xFFU));
    ASSERT_EQ(bytes[25], static_cast<std::uint8_t>(msg_ids[i] & 0xFFU));
    EXPECT_TRUE(std::equal(payload.begin(), payload.end(), bytes.begin() + 27));
    EXPECT_EQ(
      rd_u16_le(bytes.data() + bytes.size() - 2),
      crc16_dji(bytes.data(), bytes.size() - 2));

    auto parsed = parse_dji_v2_frame(bytes);
    ASSERT_TRUE(parsed.ok()) << parsed.error.message;
    EXPECT_EQ(parsed->msg_id, msg_ids[i]);
    EXPECT_EQ(parsed->seq, seqs[i]);
    EXPECT_EQ(parsed->sender, senders[i]);
    EXPECT_EQ(parsed->receiver, receivers[i]);
    EXPECT_EQ(parsed->payload, payload);
  }
}

TEST(DjiV2Test, BuilderFieldsNotNeededForParsingAreZero)
{
  const auto payload = make_payload(8);
  const auto bytes = build_ok(0x00F0, 0x01020304U, payload, 0x1806, 0x1D00);
  // Bytes 5, 6, 11, 14..17, 20..22 and 26 are written as zero by the builder.
  const std::size_t zero_bytes[] = {5, 6, 11, 14, 15, 16, 17, 20, 21, 22, 26};
  for (const auto index : zero_bytes) {
    EXPECT_EQ(bytes[index], 0U) << "byte " << index;
  }
}

TEST(DjiV2Test, BuildRejectsInvalidArgumentsAndOversizeFrames)
{
  const auto null_nonzero = build_dji_v2_frame(0x00F0, 0, nullptr, 1);
  EXPECT_FALSE(null_nonzero.ok());
  EXPECT_EQ(null_nonzero.error.code, ErrorCode::InvalidField);

  const auto null_zero = build_dji_v2_frame(0x00F0, 7, nullptr, 0);
  ASSERT_TRUE(null_zero.ok());
  EXPECT_EQ(null_zero->size(), kDjiV2MinFrameSize);
  auto parsed = parse_dji_v2_frame(*null_zero);
  ASSERT_TRUE(parsed.ok());
  EXPECT_TRUE(parsed->payload.empty());
  EXPECT_EQ(parsed->seq, 7U);

  const std::size_t max_payload = kDjiV2MaxFrameSize - kDjiV2HeaderSize - 2U;
  const auto payload = make_payload(max_payload + 1U);
  const auto oversize = build_dji_v2_frame(0x00F0, 0, payload.data(), payload.size());
  EXPECT_FALSE(oversize.ok());
  EXPECT_EQ(oversize.error.code, ErrorCode::LengthMismatch);

  // Exactly 65535 bytes is still a legal frame.
  const auto at_limit = build_dji_v2_frame(0x00F0, 0, payload.data(), max_payload);
  ASSERT_TRUE(at_limit.ok());
  EXPECT_EQ(at_limit->size(), kDjiV2MaxFrameSize);
  auto parsed_limit = parse_dji_v2_frame(*at_limit);
  ASSERT_TRUE(parsed_limit.ok());
  EXPECT_EQ(parsed_limit->payload.size(), max_payload);
}

TEST(DjiV2Test, RejectsEmptyInput)
{
  auto from_null = parse_dji_v2_frame(nullptr, 0);
  EXPECT_FALSE(from_null.ok());
  EXPECT_EQ(from_null.error.code, ErrorCode::EmptyInput);

  auto from_null_nonzero = parse_dji_v2_frame(nullptr, 10);
  EXPECT_FALSE(from_null_nonzero.ok());
  EXPECT_EQ(from_null_nonzero.error.code, ErrorCode::EmptyInput);

  const std::vector<std::uint8_t> empty;
  auto from_empty_vector = parse_dji_v2_frame(empty);
  EXPECT_FALSE(from_empty_vector.ok());
  EXPECT_EQ(from_empty_vector.error.code, ErrorCode::EmptyInput);

  const auto valid = build_ok(0x00F0, 1, make_payload(16));
  auto from_valid_zero_size = parse_dji_v2_frame(valid.data(), 0);
  EXPECT_FALSE(from_valid_zero_size.ok());
  EXPECT_EQ(from_valid_zero_size.error.code, ErrorCode::EmptyInput);
}

TEST(DjiV2Test, RejectsEveryTruncatedPrefix)
{
  const auto valid = build_ok(0x00F0, 9, make_payload(32));
  ASSERT_EQ(valid.size(), 61U);
  for (std::size_t cut = 1; cut < kDjiV2MinFrameSize; ++cut) {
    SCOPED_TRACE("cut length " + std::to_string(cut));
    auto parsed = parse_dji_v2_frame(valid.data(), cut);
    EXPECT_FALSE(parsed.ok());
    EXPECT_EQ(parsed.error.code, ErrorCode::Truncated);
    EXPECT_EQ(parsed.error.offset, cut);
  }
  // At 28 bytes a 29-byte empty-payload frame is still below the minimum.
  const auto minimal = build_ok(0x00F0, 1, {});
  ASSERT_EQ(minimal.size(), kDjiV2MinFrameSize);
  auto parsed_min = parse_dji_v2_frame(minimal.data(), kDjiV2MinFrameSize - 1U);
  EXPECT_FALSE(parsed_min.ok());
  EXPECT_EQ(parsed_min.error.code, ErrorCode::Truncated);
}

TEST(DjiV2Test, RejectsBadMagicAndMaskButAcceptsReservedBits)
{
  const auto valid = build_ok(0x00F0, 0x11223344U, make_payload(20));
  ASSERT_GE(valid.size(), 48U);

  {
    auto bytes = valid;
    bytes[0] = 0x54U;
    auto parsed = parse_dji_v2_frame(bytes);
    ASSERT_FALSE(parsed.ok());
    EXPECT_EQ(parsed.error.code, ErrorCode::BadMagic);
    EXPECT_EQ(parsed.error.offset, 0U);
  }
  {
    auto bytes = valid;
    bytes[0] = 0x00U;
    auto parsed = parse_dji_v2_frame(bytes);
    ASSERT_FALSE(parsed.ok());
    EXPECT_EQ(parsed.error.code, ErrorCode::BadMagic);
  }
  // Byte 1 must satisfy (b & 0x3F) == 0x18.
  for (const std::uint8_t bad : {std::uint8_t{0x00}, std::uint8_t{0x19},
      std::uint8_t{0x38}, std::uint8_t{0x59}, std::uint8_t{0xD9}})
  {
    auto bytes = valid;
    bytes[1] = bad;
    auto parsed = parse_dji_v2_frame(bytes);
    EXPECT_FALSE(parsed.ok()) << "byte1=0x" << std::hex << static_cast<int>(bad);
    EXPECT_EQ(parsed.error.code, ErrorCode::BadMagic);
  }
  // Byte 2 must satisfy (b & 0xFC) == 0x08.
  for (const std::uint8_t bad : {std::uint8_t{0x00}, std::uint8_t{0x0C},
      std::uint8_t{0x18}, std::uint8_t{0x88}})
  {
    auto bytes = valid;
    bytes[2] = bad;
    auto parsed = parse_dji_v2_frame(bytes);
    EXPECT_FALSE(parsed.ok()) << "byte2=0x" << std::hex << static_cast<int>(bad);
    EXPECT_EQ(parsed.error.code, ErrorCode::BadMagic);
  }

  // Reserved bits that are outside the masks are tolerated: 0xD8 & 0x3F == 0x18
  // and 0x0B & 0xFC == 0x08.  With both checksums recomputed the frame parses.
  auto reserved = valid;
  reserved[1] = 0xD8U;
  reserved[2] = 0x0BU;
  resign(reserved);
  auto parsed_reserved = parse_dji_v2_frame(reserved);
  ASSERT_TRUE(parsed_reserved.ok()) << parsed_reserved.error.message;
  EXPECT_EQ(parsed_reserved->seq, 0x11223344U);
  EXPECT_EQ(parsed_reserved->msg_id, kMsgBlackboxV2);
  EXPECT_EQ(parsed_reserved->payload, make_payload(20));
}

TEST(DjiV2Test, RejectsDeclaredLengthMismatch)
{
  const auto valid = build_ok(0x00F0, 0x01020304U, make_payload(16));
  ASSERT_EQ(valid.size(), 45U);

  for (const std::uint16_t declared : {std::uint16_t{0}, std::uint16_t{28},
      std::uint16_t{44}, std::uint16_t{46}, std::uint16_t{65535}})
  {
    auto bytes = valid;
    wr_u16_le(bytes.data() + 3, declared);
    resign(bytes);
    auto parsed = parse_dji_v2_frame(bytes);
    ASSERT_FALSE(parsed.ok()) << "declared=" << declared;
    EXPECT_EQ(parsed.error.code, ErrorCode::LengthMismatch);
    EXPECT_EQ(parsed.error.offset, 3U);
  }

  // Trailing byte after an otherwise valid frame.
  auto extended = valid;
  extended.push_back(0x00U);
  auto parsed_ext = parse_dji_v2_frame(extended);
  ASSERT_FALSE(parsed_ext.ok());
  EXPECT_EQ(parsed_ext.error.code, ErrorCode::LengthMismatch);

  // A frame cut inside the payload is a declared-length mismatch (>= 29 bytes).
  auto truncated_in_payload = parse_dji_v2_frame(valid.data(), valid.size() - 1U);
  ASSERT_FALSE(truncated_in_payload.ok());
  EXPECT_EQ(truncated_in_payload.error.code, ErrorCode::LengthMismatch);

  // Shrinking and re-signing keeps the declared length equal to the old total.
  auto shrunk = valid;
  shrunk.pop_back();
  resign(shrunk);
  auto parsed_shrunk = parse_dji_v2_frame(shrunk);
  ASSERT_FALSE(parsed_shrunk.ok());
  EXPECT_EQ(parsed_shrunk.error.code, ErrorCode::LengthMismatch);
}

TEST(DjiV2Test, RejectsBadHeaderCrc8AndBadCrc16)
{
  const auto valid = build_ok(0x00F0, 0x01020304U, make_payload(16));
  ASSERT_EQ(valid.size(), 45U);

  // Corrupting the stored header CRC byte fails the header CRC8 check.
  {
    auto bytes = valid;
    bytes[23] ^= 0x5AU;
    auto parsed = parse_dji_v2_frame(bytes);
    ASSERT_FALSE(parsed.ok());
    EXPECT_EQ(parsed.error.code, ErrorCode::ChecksumMismatch);
    EXPECT_EQ(parsed.error.offset, 23U);
    EXPECT_NE(parsed.error.message.find("CRC8"), std::string::npos);
  }
  // Corrupting any covered header byte (bytes [0, 23)) also fails CRC8 first.
  for (const std::size_t index : {std::size_t{7}, std::size_t{12}, std::size_t{19}, std::size_t{22}}) {
    auto bytes = valid;
    bytes[index] ^= 0x01U;
    auto parsed = parse_dji_v2_frame(bytes);
    ASSERT_FALSE(parsed.ok()) << "index " << index;
    EXPECT_EQ(parsed.error.code, ErrorCode::ChecksumMismatch);
    EXPECT_EQ(parsed.error.offset, 23U);
  }
  // Corrupting a payload byte leaves the header CRC valid but fails CRC16.
  for (const std::size_t index : {std::size_t{27}, std::size_t{28}, std::size_t{42}}) {
    auto bytes = valid;
    bytes[index] ^= 0x80U;
    EXPECT_EQ(bytes[23], crc8_dji(bytes.data(), 23));
    auto parsed = parse_dji_v2_frame(bytes);
    ASSERT_FALSE(parsed.ok()) << "index " << index;
    EXPECT_EQ(parsed.error.code, ErrorCode::ChecksumMismatch);
    EXPECT_EQ(parsed.error.offset, bytes.size() - 2U);
    EXPECT_NE(parsed.error.message.find("CRC16"), std::string::npos);
  }
  // Corrupting either byte of the stored little-endian CRC16 trailer.
  for (const std::size_t index : {valid.size() - 2U, valid.size() - 1U}) {
    auto bytes = valid;
    bytes[index] ^= 0x01U;
    auto parsed = parse_dji_v2_frame(bytes);
    ASSERT_FALSE(parsed.ok());
    EXPECT_EQ(parsed.error.code, ErrorCode::ChecksumMismatch);
    EXPECT_EQ(parsed.error.offset, valid.size() - 2U);
  }
  // Zero-payload frames also carry and verify the CRC16 trailer.
  auto minimal = build_ok(0x00F0, 1, {});
  minimal.back() ^= 0xFFU;
  auto parsed_min = parse_dji_v2_frame(minimal);
  ASSERT_FALSE(parsed_min.ok());
  EXPECT_EQ(parsed_min.error.code, ErrorCode::ChecksumMismatch);
  EXPECT_EQ(parsed_min.error.offset, kDjiV2HeaderSize);
}

TEST(DjiV2Test, UnknownMessageIdsBecomeIgnoredUnsupported)
{
  struct Case
  {
    std::uint16_t msg_id;
    const char * hex_text;
  };
  const Case cases[] = {
    {0x1E61, "0x1E61"}, {0x00F1, "0x00F1"}, {0x0000, "0x0000"}, {0xFFFF, "0xFFFF"},
    {0x1E62, "0x1E62"}, {0x1234, "0x1234"}};
  for (const auto & c : cases) {
    SCOPED_TRACE(c.hex_text);
    // Even a perfectly valid 0x00F0 inner payload is ignored under another id.
    const auto good_inner = *build_blackbox_payload(1, 2, 3, {RawBlackboxRecord{1000, 6300, 5000, 1, 2, 3}});
    for (const auto & payload : {std::vector<std::uint8_t>{},
        make_payload(5), good_inner, make_payload(200)})
    {
      const auto bytes = build_ok(c.msg_id, 99, payload);
      const auto decoded = decode_radar_udp_datagram(bytes);
      EXPECT_EQ(decoded.kind, DatagramKind::IgnoredUnsupported);
      EXPECT_TRUE(decoded.error.ok());
      EXPECT_TRUE(decoded.frame.points.empty());
      EXPECT_EQ(decoded.frame.source_kind, SourceKind::Unknown);
      EXPECT_FALSE(decoded.info.empty());
      EXPECT_NE(decoded.info.find(c.hex_text), std::string::npos) << decoded.info;
    }
  }

  // An invalid outer frame is Rejected, not IgnoredUnsupported: the outer
  // checksums are validated before the message id is classified.
  auto corrupt = build_ok(0x1E61, 99, make_payload(24));
  corrupt[27] ^= 0x01U;
  const auto rejected = decode_radar_udp_datagram(corrupt);
  EXPECT_EQ(rejected.kind, DatagramKind::Rejected);
  EXPECT_EQ(rejected.error.code, ErrorCode::ChecksumMismatch);
}

TEST(DjiV2Test, DatagramAcceptsDirectInnerAndWrappedV2Equally)
{
  const std::vector<RawBlackboxRecord> records = {
    RawBlackboxRecord{1031, 6314, 1466, 5117, 444, 7610},
    RawBlackboxRecord{1101, 6300, 2500, 120, 30, 7630},
    RawBlackboxRecord{5204, 5249, 62691, 51, 99, 39863},
  };
  auto inner_result = build_blackbox_payload(0xBEEFU, 0x11111111U, 0x22222222U, records, 1, 1);
  ASSERT_TRUE(inner_result.ok());
  const auto & inner = *inner_result;

  const auto raw = decode_radar_udp_datagram(inner);
  ASSERT_EQ(raw.kind, DatagramKind::Accepted);
  EXPECT_TRUE(raw.error.ok());
  ASSERT_EQ(raw.frame.points.size(), 3U);
  EXPECT_EQ(raw.frame.source_seq, 0xBEEFU);
  EXPECT_EQ(raw.frame.timestamp_a_us, 0x11111111U);
  EXPECT_EQ(raw.frame.timestamp_b_us, 0x22222222U);
  EXPECT_EQ(raw.frame.source_kind, SourceKind::Unknown);

  const auto wrapped = build_ok(kMsgBlackboxV2, 0xCAFEBABEU, inner, 0x1806, 0x1D00);
  const auto via_v2 = decode_radar_udp_datagram(wrapped);
  ASSERT_EQ(via_v2.kind, DatagramKind::Accepted);
  EXPECT_TRUE(via_v2.error.ok());
  EXPECT_EQ(via_v2.frame.source_seq, raw.frame.source_seq);
  EXPECT_EQ(via_v2.frame.timestamp_a_us, raw.frame.timestamp_a_us);
  EXPECT_EQ(via_v2.frame.timestamp_b_us, raw.frame.timestamp_b_us);
  EXPECT_EQ(via_v2.frame.ring_head, raw.frame.ring_head);
  EXPECT_EQ(via_v2.frame.batch_count, raw.frame.batch_count);
  EXPECT_EQ(via_v2.frame.source_kind, SourceKind::Unknown);
  ASSERT_EQ(via_v2.frame.points.size(), raw.frame.points.size());
  for (std::size_t i = 0; i < records.size(); ++i) {
    const auto & a = raw.frame.points[i];
    const auto & b = via_v2.frame.points[i];
    EXPECT_DOUBLE_EQ(a.range_m, b.range_m);
    EXPECT_DOUBLE_EQ(a.azimuth_rad, b.azimuth_rad);
    EXPECT_DOUBLE_EQ(a.elevation_rad, b.elevation_rad);
    EXPECT_DOUBLE_EQ(a.x_m, b.x_m);
    EXPECT_DOUBLE_EQ(a.y_m, b.y_m);
    EXPECT_DOUBLE_EQ(a.z_m, b.z_m);
    EXPECT_DOUBLE_EQ(a.intensity, b.intensity);
    EXPECT_DOUBLE_EQ(a.secondary_metric, b.secondary_metric);
    EXPECT_EQ(a.source_time_us, b.source_time_us);
    EXPECT_EQ(a.label, Label::Unclassified);
    EXPECT_FALSE(a.label_known);
    EXPECT_FALSE(a.has_confidence);
    EXPECT_TRUE(std::isnan(a.confidence));
  }

  // The 60 real fixture frames decode identically from the V2 frame and from
  // the raw inner payload at bytes [27, size - 2).
  const auto & datagrams = real_fixture().datagrams;
  std::size_t total_points = 0;
  for (std::size_t i = 0; i < datagrams.size(); ++i) {
    const auto & bytes = datagrams[i];
    const std::vector<std::uint8_t> real_inner(bytes.begin() + 27, bytes.end() - 2);
    const auto d_inner = decode_radar_udp_datagram(real_inner);
    const auto d_v2 = decode_radar_udp_datagram(bytes);
    ASSERT_EQ(d_inner.kind, DatagramKind::Accepted) << "frame " << i;
    ASSERT_EQ(d_v2.kind, DatagramKind::Accepted) << "frame " << i;
    ASSERT_EQ(d_inner.frame.points.size(), d_v2.frame.points.size()) << "frame " << i;
    EXPECT_EQ(d_inner.frame.source_seq, d_v2.frame.source_seq) << "frame " << i;
    EXPECT_EQ(d_inner.frame.timestamp_a_us, d_v2.frame.timestamp_a_us) << "frame " << i;
    EXPECT_EQ(d_inner.frame.timestamp_b_us, d_v2.frame.timestamp_b_us) << "frame " << i;
    total_points += d_v2.frame.points.size();
    if (!d_v2.frame.points.empty()) {
      EXPECT_DOUBLE_EQ(d_inner.frame.points.front().x_m, d_v2.frame.points.front().x_m);
      EXPECT_DOUBLE_EQ(d_inner.frame.points.back().z_m, d_v2.frame.points.back().z_m);
      EXPECT_EQ(d_inner.frame.points.front().intensity, d_v2.frame.points.front().intensity);
      EXPECT_EQ(d_inner.frame.points.back().source_time_us, d_v2.frame.points.back().source_time_us);
    }
  }
  EXPECT_EQ(total_points, 15418U);
}

TEST(DjiV2Test, DatagramRejectsMalformedInputs)
{
  // Null / empty.
  {
    const auto decoded = decode_radar_udp_datagram(nullptr, 0);
    EXPECT_EQ(decoded.kind, DatagramKind::Rejected);
    EXPECT_EQ(decoded.error.code, ErrorCode::EmptyInput);
  }
  {
    const auto decoded = decode_radar_udp_datagram(std::vector<std::uint8_t>{});
    EXPECT_EQ(decoded.kind, DatagramKind::Rejected);
    EXPECT_EQ(decoded.error.code, ErrorCode::EmptyInput);
  }
  {
    std::uint8_t byte = 0x55;
    const auto decoded = decode_radar_udp_datagram(&byte, 0);
    EXPECT_EQ(decoded.kind, DatagramKind::Rejected);
    EXPECT_EQ(decoded.error.code, ErrorCode::EmptyInput);
  }
  // Neither 0x55... nor 03 10 07.
  {
    const auto garbage = bytes_from_string("this is not a radar datagram at all!!");
    const auto decoded = decode_radar_udp_datagram(garbage);
    EXPECT_EQ(decoded.kind, DatagramKind::Rejected);
    EXPECT_EQ(decoded.error.code, ErrorCode::BadMagic);
  }
  {
    const std::vector<std::uint8_t> only_two_magic{0x03, 0x10};
    const auto decoded = decode_radar_udp_datagram(only_two_magic);
    EXPECT_EQ(decoded.kind, DatagramKind::Rejected);
    EXPECT_EQ(decoded.error.code, ErrorCode::BadMagic);
  }
  {
    const std::vector<std::uint8_t> wrong_magic{0x03, 0x10, 0x08, 0, 0, 0, 0};
    const auto decoded = decode_radar_udp_datagram(wrong_magic);
    EXPECT_EQ(decoded.kind, DatagramKind::Rejected);
    EXPECT_EQ(decoded.error.code, ErrorCode::BadMagic);
  }
  // A datagram starting with 0x55 must be a complete, valid DJI V2 frame.
  {
    const std::vector<std::uint8_t> one_55{0x55};
    const auto decoded = decode_radar_udp_datagram(one_55);
    EXPECT_EQ(decoded.kind, DatagramKind::Rejected);
    EXPECT_EQ(decoded.error.code, ErrorCode::Truncated);
  }
  const auto & fixture = real_fixture();
  const auto & real = fixture.datagrams.front();
  {
    const std::vector<std::uint8_t> short_v2(real.begin(), real.begin() + 20);
    const auto decoded = decode_radar_udp_datagram(short_v2);
    EXPECT_EQ(decoded.kind, DatagramKind::Rejected);
    EXPECT_EQ(decoded.error.code, ErrorCode::Truncated);
  }
  {
    const std::vector<std::uint8_t> cut_v2(real.begin(), real.begin() + 100);
    const auto decoded = decode_radar_udp_datagram(cut_v2);
    EXPECT_EQ(decoded.kind, DatagramKind::Rejected);
    EXPECT_EQ(decoded.error.code, ErrorCode::LengthMismatch);
  }
  // Valid V2 outer frame whose 0x00F0 body has a corrupted record checksum:
  // re-sign the outer frame so only the inner sum8 can catch the corruption.
  {
    auto bytes = real;
    bytes[27 + 19 + 5] ^= 0x01U;
    ASSERT_EQ(bytes[23], crc8_dji(bytes.data(), 23));
    wr_u16_le(bytes.data() + bytes.size() - 2, crc16_dji(bytes.data(), bytes.size() - 2));
    const auto decoded = decode_radar_udp_datagram(bytes);
    EXPECT_EQ(decoded.kind, DatagramKind::Rejected);
    EXPECT_EQ(decoded.error.code, ErrorCode::ChecksumMismatch);
  }
  // Raw inner payload with a corrupted header checksum byte.
  {
    std::vector<std::uint8_t> inner(real.begin() + 27, real.end() - 2);
    inner[18] ^= 0xFFU;
    const auto decoded = decode_radar_udp_datagram(inner);
    EXPECT_EQ(decoded.kind, DatagramKind::Rejected);
    EXPECT_EQ(decoded.error.code, ErrorCode::ChecksumMismatch);
  }
  // Raw inner payload that is too short.
  {
    std::vector<std::uint8_t> inner(real.begin() + 27, real.begin() + 27 + 10);
    const auto decoded = decode_radar_udp_datagram(inner);
    EXPECT_EQ(decoded.kind, DatagramKind::Rejected);
    EXPECT_EQ(decoded.error.code, ErrorCode::Truncated);
  }
}

}  // namespace
