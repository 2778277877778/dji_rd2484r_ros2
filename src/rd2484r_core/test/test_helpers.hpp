#pragma once

// Shared helpers for the rd2484r_core GoogleTest suite.
//
// Everything here is self-contained test infrastructure (fixture loading,
// small hash helpers, and independent reference implementations of the
// upstream Python algorithms).  It must not depend on the library internals
// being tested.

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

#ifndef RD2484R_TEST_DATA_DIR
#error "RD2484R_TEST_DATA_DIR must be defined by the build (see CMakeLists.txt)"
#endif

namespace rd2484r_test
{

inline constexpr const char * kFixtureFile = "qiaoen_real_0x00f0_frames.bin";
inline constexpr const char * kExpectedFile = "qiaoen_real_0x00f0_expected.txt";
// SHA-256 of the upstream qiaoen_python/RD2484R fixture frames.bin.
inline constexpr const char * kFixtureSha256 =
  "b25de0c97d16fca45dded0016f32d4e036d9330a58a1de1803f211d55692081a";

// ---------------------------------------------------------------------------
// Little-endian helpers (independent of the library under test).
// ---------------------------------------------------------------------------
inline std::uint16_t rd_u16_le(const std::uint8_t * p)
{
  return static_cast<std::uint16_t>(
    static_cast<std::uint16_t>(p[0]) |
    static_cast<std::uint16_t>(static_cast<std::uint16_t>(p[1]) << 8U));
}

inline std::uint32_t rd_u32_le(const std::uint8_t * p)
{
  return static_cast<std::uint32_t>(p[0]) |
         (static_cast<std::uint32_t>(p[1]) << 8U) |
         (static_cast<std::uint32_t>(p[2]) << 16U) |
         (static_cast<std::uint32_t>(p[3]) << 24U);
}

inline std::uint64_t rd_u64_le(const std::uint8_t * p)
{
  std::uint64_t value = 0;
  for (int i = 7; i >= 0; --i) {
    value = (value << 8U) | static_cast<std::uint64_t>(p[i]);
  }
  return value;
}

inline void wr_u16_le(std::uint8_t * p, std::uint16_t value)
{
  p[0] = static_cast<std::uint8_t>(value & 0xFFU);
  p[1] = static_cast<std::uint8_t>((value >> 8U) & 0xFFU);
}

inline void wr_u32_le(std::uint8_t * p, std::uint32_t value)
{
  p[0] = static_cast<std::uint8_t>(value & 0xFFU);
  p[1] = static_cast<std::uint8_t>((value >> 8U) & 0xFFU);
  p[2] = static_cast<std::uint8_t>((value >> 16U) & 0xFFU);
  p[3] = static_cast<std::uint8_t>((value >> 24U) & 0xFFU);
}

inline void wr_u64_le(std::uint8_t * p, std::uint64_t value)
{
  for (unsigned i = 0; i < 8; ++i) {
    p[i] = static_cast<std::uint8_t>((value >> (8U * i)) & 0xFFU);
  }
}

// ---------------------------------------------------------------------------
// Reference CRC implementations, transcribed from the upstream Python code:
//   research/upstream/RD2484R/bridge/host/duml_v2.py (crc8 / crc16)
//   qiaoen_python/RD2484R t40_cloud_view.py / t40_bridge.py (RPM formula)
// ---------------------------------------------------------------------------
inline std::uint8_t ref_crc8_dji(
  const std::uint8_t * data, std::size_t size, std::uint8_t init = 0x77)
{
  std::uint32_t c = init & 0xFFU;
  for (std::size_t i = 0; i < size; ++i) {
    c ^= data[i];
    for (int bit = 0; bit < 8; ++bit) {
      c = (c & 1U) ? (((c >> 1U) ^ 0x8CU) & 0xFFU) : ((c >> 1U) & 0xFFU);
    }
  }
  return static_cast<std::uint8_t>(c);
}

inline std::uint16_t ref_crc16_dji(
  const std::uint8_t * data, std::size_t size, std::uint16_t init = 0x3692)
{
  std::uint32_t c = init & 0xFFFFU;
  for (std::size_t i = 0; i < size; ++i) {
    c ^= data[i];
    for (int bit = 0; bit < 8; ++bit) {
      c = (c & 1U) ? (((c >> 1U) ^ 0x8408U) & 0xFFFFU) : ((c >> 1U) & 0xFFFFU);
    }
  }
  return static_cast<std::uint16_t>(c);
}

inline std::vector<std::uint8_t> bytes_from_string(const std::string & text)
{
  return std::vector<std::uint8_t>(text.begin(), text.end());
}

// ---------------------------------------------------------------------------
// Minimal SHA-256 (FIPS 180-4) so tests can pin the real fixture digest without
// adding a dependency.
// ---------------------------------------------------------------------------
inline std::string sha256_hex(const std::uint8_t * data, std::size_t size)
{
  static constexpr std::uint32_t k[64] = {
    0x428a2f98U, 0x71374491U, 0xb5c0fbcfU, 0xe9b5dba5U, 0x3956c25bU, 0x59f111f1U,
    0x923f82a4U, 0xab1c5ed5U, 0xd807aa98U, 0x12835b01U, 0x243185beU, 0x550c7dc3U,
    0x72be5d74U, 0x80deb1feU, 0x9bdc06a7U, 0xc19bf174U, 0xe49b69c1U, 0xefbe4786U,
    0x0fc19dc6U, 0x240ca1ccU, 0x2de92c6fU, 0x4a7484aaU, 0x5cb0a9dcU, 0x76f988daU,
    0x983e5152U, 0xa831c66dU, 0xb00327c8U, 0xbf597fc7U, 0xc6e00bf3U, 0xd5a79147U,
    0x06ca6351U, 0x14292967U, 0x27b70a85U, 0x2e1b2138U, 0x4d2c6dfcU, 0x53380d13U,
    0x650a7354U, 0x766a0abbU, 0x81c2c92eU, 0x92722c85U, 0xa2bfe8a1U, 0xa81a664bU,
    0xc24b8b70U, 0xc76c51a3U, 0xd192e819U, 0xd6990624U, 0xf40e3585U, 0x106aa070U,
    0x19a4c116U, 0x1e376c08U, 0x2748774cU, 0x34b0bcb5U, 0x391c0cb3U, 0x4ed8aa4aU,
    0x5b9cca4fU, 0x682e6ff3U, 0x748f82eeU, 0x78a5636fU, 0x84c87814U, 0x8cc70208U,
    0x90befffaU, 0xa4506cebU, 0xbef9a3f7U, 0xc67178f2U};
  const auto rotr = [](std::uint32_t x, unsigned n) {
      return (x >> n) | (x << (32U - n));
    };
  std::uint32_t h[8] = {
    0x6a09e667U, 0xbb67ae85U, 0x3c6ef372U, 0xa54ff53aU,
    0x510e527fU, 0x9b05688cU, 0x1f83d9abU, 0x5be0cd19U};

  std::vector<std::uint8_t> message;
  message.reserve(size + 72);
  if (size > 0) {
    message.assign(data, data + size);
  }
  const std::uint64_t bit_len = static_cast<std::uint64_t>(size) * 8U;
  message.push_back(0x80U);
  while (message.size() % 64U != 56U) {
    message.push_back(0U);
  }
  for (int i = 7; i >= 0; --i) {
    message.push_back(static_cast<std::uint8_t>((bit_len >> (8U * static_cast<unsigned>(i))) & 0xFFU));
  }

  for (std::size_t chunk = 0; chunk < message.size(); chunk += 64U) {
    std::uint32_t w[64];
    for (int i = 0; i < 16; ++i) {
      const std::uint8_t * p = message.data() + chunk + static_cast<std::size_t>(i) * 4U;
      w[i] = (static_cast<std::uint32_t>(p[0]) << 24U) |
             (static_cast<std::uint32_t>(p[1]) << 16U) |
             (static_cast<std::uint32_t>(p[2]) << 8U) |
             static_cast<std::uint32_t>(p[3]);
    }
    for (int i = 16; i < 64; ++i) {
      const std::uint32_t s0 = rotr(w[i - 15], 7U) ^ rotr(w[i - 15], 18U) ^ (w[i - 15] >> 3U);
      const std::uint32_t s1 = rotr(w[i - 2], 17U) ^ rotr(w[i - 2], 19U) ^ (w[i - 2] >> 10U);
      w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    std::uint32_t a = h[0];
    std::uint32_t b = h[1];
    std::uint32_t c = h[2];
    std::uint32_t d = h[3];
    std::uint32_t e = h[4];
    std::uint32_t f = h[5];
    std::uint32_t g = h[6];
    std::uint32_t hh = h[7];
    for (int i = 0; i < 64; ++i) {
      const std::uint32_t s1 = rotr(e, 6U) ^ rotr(e, 11U) ^ rotr(e, 25U);
      const std::uint32_t ch = (e & f) ^ ((~e) & g);
      const std::uint32_t temp1 = hh + s1 + ch + k[i] + w[i];
      const std::uint32_t s0 = rotr(a, 2U) ^ rotr(a, 13U) ^ rotr(a, 22U);
      const std::uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
      const std::uint32_t temp2 = s0 + maj;
      hh = g;
      g = f;
      f = e;
      e = d + temp1;
      d = c;
      c = b;
      b = a;
      a = temp1 + temp2;
    }
    h[0] += a;
    h[1] += b;
    h[2] += c;
    h[3] += d;
    h[4] += e;
    h[5] += f;
    h[6] += g;
    h[7] += hh;
  }

  std::ostringstream out;
  out << std::hex << std::setfill('0');
  for (int i = 0; i < 8; ++i) {
    out << std::setw(8) << h[i];
  }
  return out.str();
}

// ---------------------------------------------------------------------------
// Fixture loading.  Each loader throws std::runtime_error when the checked-in
// data is missing or malformed; GoogleTest reports that as a test failure.
// ---------------------------------------------------------------------------
inline std::filesystem::path test_data_path(const std::string & filename)
{
  return std::filesystem::path(RD2484R_TEST_DATA_DIR) / filename;
}

inline std::vector<std::uint8_t> read_binary_file(const std::string & filename)
{
  const auto path = test_data_path(filename);
  std::ifstream in(path, std::ios::binary);
  if (!in) {
    throw std::runtime_error("cannot open test data file: " + path.string());
  }
  in.seekg(0, std::ios::end);
  const std::streamoff end = in.tellg();
  if (end < 0) {
    throw std::runtime_error("cannot size test data file: " + path.string());
  }
  in.seekg(0, std::ios::beg);
  std::vector<std::uint8_t> bytes(static_cast<std::size_t>(end));
  if (end > 0 && !in.read(reinterpret_cast<char *>(bytes.data()), end)) {
    throw std::runtime_error("cannot read test data file: " + path.string());
  }
  return bytes;
}

inline std::string read_text_file(const std::string & filename)
{
  const auto bytes = read_binary_file(filename);
  return std::string(bytes.begin(), bytes.end());
}

struct RealFixture
{
  std::vector<std::uint8_t> raw;
  std::string sha256;
  std::vector<std::vector<std::uint8_t>> datagrams;
};

inline RealFixture load_real_fixture()
{
  RealFixture fixture;
  fixture.raw = read_binary_file(kFixtureFile);
  fixture.sha256 = sha256_hex(fixture.raw.data(), fixture.raw.size());
  std::size_t off = 0;
  while (off < fixture.raw.size()) {
    if (fixture.raw.size() - off < 4U) {
      throw std::runtime_error("truncated length prefix in fixture at offset " + std::to_string(off));
    }
    const std::uint32_t len = rd_u32_le(fixture.raw.data() + off);
    off += 4U;
    if (len > fixture.raw.size() - off) {
      throw std::runtime_error("truncated datagram in fixture at offset " + std::to_string(off));
    }
    fixture.datagrams.emplace_back(
      fixture.raw.begin() + static_cast<std::ptrdiff_t>(off),
      fixture.raw.begin() + static_cast<std::ptrdiff_t>(off + len));
    off += len;
  }
  return fixture;
}

inline const RealFixture & real_fixture()
{
  static const RealFixture fixture = load_real_fixture();
  return fixture;
}

struct ExpectedFrame
{
  std::size_t n{0};
  int sum_ok{0};
  std::uint32_t seq{0};
  double az0{0.0};
  double el0{0.0};
  double r0{0.0};
  double c30{0.0};
  double c50{0.0};
  double rpm{0.0};
};

inline std::vector<ExpectedFrame> load_expected_frames()
{
  const std::string text = read_text_file(kExpectedFile);
  std::istringstream lines(text);
  std::vector<ExpectedFrame> rows;
  std::string line;
  while (std::getline(lines, line)) {
    if (line.empty() || line[0] == '#') {
      continue;
    }
    std::istringstream fields(line);
    ExpectedFrame row;
    if (!(fields >> row.n >> row.sum_ok >> row.seq >> row.az0 >> row.el0 >> row.r0 >>
      row.c30 >> row.c50 >> row.rpm))
    {
      throw std::runtime_error("malformed expected.txt row: " + line);
    }
    rows.push_back(row);
  }
  return rows;
}

inline const std::vector<ExpectedFrame> & expected_frames()
{
  static const std::vector<ExpectedFrame> rows = load_expected_frames();
  return rows;
}

}  // namespace rd2484r_test
