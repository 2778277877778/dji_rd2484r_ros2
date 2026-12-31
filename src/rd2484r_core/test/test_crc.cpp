#include <gtest/gtest.h>

#include <cstdint>
#include <string>
#include <vector>

#include "rd2484r_core/crc.hpp"
#include "test_helpers.hpp"

namespace
{

using namespace rd2484r;
using namespace rd2484r_test;

TEST(CrcTest, IeeeCrc32KnownVectors)
{
  const std::vector<std::uint8_t> check = bytes_from_string("123456789");
  EXPECT_EQ(crc32_ieee(check.data(), check.size()), 0xCBF43926U);

  // Values produced by Python zlib.crc32 on the same byte strings.
  EXPECT_EQ(crc32_ieee(nullptr, 0), 0x00000000U);
  const std::vector<std::uint8_t> empty;
  EXPECT_EQ(crc32_ieee(empty.data(), empty.size()), 0x00000000U);

  const std::pair<const char *, std::uint32_t> vectors[] = {
    {"a", 0xE8B7BE43U},
    {"abc", 0x352441C2U},
    {"hello", 0x3610A686U},
    {"12345678", 0x9AE0DAAFU},
    {"T40R", 0x1C6A0C8EU},
  };
  for (const auto & [text, expected] : vectors) {
    const auto bytes = bytes_from_string(text);
    EXPECT_EQ(crc32_ieee(bytes.data(), bytes.size()), expected) << "text=" << text;
  }
}

TEST(CrcTest, DjiCrcMatchesUpstreamPythonAlgorithm)
{
  // Expected values were computed by importing the upstream Python module
  // research/upstream/RD2484R/bridge/host/duml_v2.py (crc8 / crc16) with its
  // default initial values 0x77 and 0x3692.
  struct Vector
  {
    std::vector<std::uint8_t> bytes;
    std::uint8_t crc8;
    std::uint16_t crc16;
  };
  const std::vector<Vector> vectors = {
    {{}, 0x77, 0x3692},
    {{0x00}, 0x7B, 0xB7AD},
    {{0xFF}, 0x4E, 0xB8D5},
    {bytes_from_string("12345678"), 0x62, 0x9E6B},
    {bytes_from_string("123456789"), 0xFB, 0x7109},
    {bytes_from_string("abc"), 0xD7, 0x865A},
    {bytes_from_string("Hello"), 0xD7, 0xB4AE},
    {bytes_from_string("RD2484R"), 0x44, 0x9032},
    {bytes_from_string("T40R RADAR"), 0x44, 0x8FE1},
    {{0x03, 0x10, 0x07, 0x55, 0xAA}, 0x69, 0xDA82},
    {{0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07,
      0x08, 0x09, 0x0A, 0x0B, 0x0C, 0x0D, 0x0E, 0x0F}, 0x8B, 0x7A3C},
  };
  for (const auto & v : vectors) {
    EXPECT_EQ(crc8_dji(v.bytes.data(), v.bytes.size()), v.crc8);
    EXPECT_EQ(crc16_dji(v.bytes.data(), v.bytes.size()), v.crc16);
    // The defaults must be exactly the upstream initial values.
    EXPECT_EQ(crc8_dji(v.bytes.data(), v.bytes.size(), 0x77), v.crc8);
    EXPECT_EQ(crc16_dji(v.bytes.data(), v.bytes.size(), 0x3692), v.crc16);
  }
}

TEST(CrcTest, DjiCrcRespectsCustomInitialValues)
{
  // Expected values from calling upstream duml_v2.crc8/crc16 with init=...
  const auto abc = bytes_from_string("abc");
  EXPECT_EQ(crc8_dji(abc.data(), abc.size(), 0x00), 0x42);
  EXPECT_EQ(crc8_dji(abc.data(), abc.size(), 0xFF), 0x90);
  EXPECT_EQ(crc16_dji(abc.data(), abc.size(), 0x0000), 0x58E9);
  EXPECT_EQ(crc16_dji(abc.data(), abc.size(), 0xFFFF), 0x61DA);

  // Empty input returns the initial value.
  EXPECT_EQ(crc8_dji(nullptr, 0, 0x12), 0x12);
  EXPECT_EQ(crc16_dji(nullptr, 0, 0x1234), 0x1234);
}

TEST(CrcTest, Sum8SimpleValues)
{
  EXPECT_EQ(sum8(nullptr, 0), 0x00);
  const std::vector<std::uint8_t> empty;
  EXPECT_EQ(sum8(empty.data(), empty.size()), 0x00);
  const std::vector<std::uint8_t> single{0x01};
  EXPECT_EQ(sum8(single.data(), single.size()), 0x01);
  const std::vector<std::uint8_t> carry{0xFF, 0x02};
  EXPECT_EQ(sum8(carry.data(), carry.size()), 0x01);
  const std::vector<std::uint8_t> all_ones{0xFF, 0xFF};
  EXPECT_EQ(sum8(all_ones.data(), all_ones.size()), 0xFE);
  const std::vector<std::uint8_t> sequence{0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07};
  EXPECT_EQ(sum8(sequence.data(), sequence.size()), 0x1C);
}

TEST(CrcTest, DjiCrcOverEveryRealOuterFrame)
{
  const auto & fixture = real_fixture();
  ASSERT_EQ(fixture.datagrams.size(), 60U);
  ASSERT_EQ(fixture.sha256, kFixtureSha256);

  for (std::size_t i = 0; i < fixture.datagrams.size(); ++i) {
    const auto & frame = fixture.datagrams[i];
    ASSERT_GE(frame.size(), 29U) << "frame " << i;
    const std::size_t total_len = rd_u16_le(frame.data() + 3);
    ASSERT_EQ(total_len, frame.size()) << "frame " << i;

    // Header CRC8 covers bytes [0, 23); the stored value sits at byte 23.
    const std::uint8_t stored_crc8 = frame[23];
    EXPECT_EQ(crc8_dji(frame.data(), 23), stored_crc8) << "frame " << i;
    EXPECT_EQ(ref_crc8_dji(frame.data(), 23), stored_crc8) << "frame " << i;

    // CRC16 covers every byte before the 2-byte little-endian trailer.
    const std::size_t trailer_off = frame.size() - 2;
    const std::uint16_t stored_crc16 = rd_u16_le(frame.data() + trailer_off);
    EXPECT_EQ(crc16_dji(frame.data(), trailer_off), stored_crc16) << "frame " << i;
    EXPECT_EQ(ref_crc16_dji(frame.data(), trailer_off), stored_crc16) << "frame " << i;
  }

  // Pin the independently computed Python values for the first and last frames.
  const auto & first = fixture.datagrams.front();
  EXPECT_EQ(first[23], 0x78);
  EXPECT_EQ(rd_u16_le(first.data() + first.size() - 2), 0x523C);
  const auto & last = fixture.datagrams.back();
  EXPECT_EQ(last[23], 0x97);
  EXPECT_EQ(rd_u16_le(last.data() + last.size() - 2), 0x5EB5);
}

TEST(CrcTest, Sum8OverRealInnerHeaderAndRecordAreas)
{
  const auto & fixture = real_fixture();
  for (std::size_t i = 0; i < fixture.datagrams.size(); ++i) {
    const auto & datagram = fixture.datagrams[i];
    const std::vector<std::uint8_t> payload(datagram.begin() + 27, datagram.end() - 2);
    ASSERT_GE(payload.size(), 19U) << "frame " << i;
    const std::size_t record_bytes = rd_u16_le(payload.data() + 13);
    ASSERT_EQ(payload.size(), 19U + record_bytes) << "frame " << i;
    // Header byte 17 is sum8 over the record area; byte 18 is sum8 over
    // header bytes [1, 18).
    EXPECT_EQ(sum8(payload.data() + 19, record_bytes), payload[17]) << "frame " << i;
    EXPECT_EQ(sum8(payload.data() + 1, 17), payload[18]) << "frame " << i;
  }
}

TEST(CrcTest, Sha256HelperKnownVectors)
{
  const auto abc = bytes_from_string("abc");
  EXPECT_EQ(
    sha256_hex(abc.data(), abc.size()),
    "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
  const std::vector<std::uint8_t> empty;
  EXPECT_EQ(
    sha256_hex(empty.data(), empty.size()),
    "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
  const auto long_msg = bytes_from_string(
    "abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq");
  EXPECT_EQ(
    sha256_hex(long_msg.data(), long_msg.size()),
    "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1");
}

}  // namespace
