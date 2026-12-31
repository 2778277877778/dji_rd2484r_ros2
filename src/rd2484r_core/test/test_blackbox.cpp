#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <map>
#include <stdexcept>
#include <vector>

#include "rd2484r_core/blackbox_0x00f0.hpp"
#include "rd2484r_core/coordinate.hpp"
#include "rd2484r_core/crc.hpp"
#include "rd2484r_core/dji_v2.hpp"
#include "test_helpers.hpp"

namespace
{

using namespace rd2484r;
using namespace rd2484r_test;

RawBlackboxRecord rec(
  std::uint16_t az, std::uint16_t el, std::uint16_t range, std::uint16_t c3 = 0,
  std::uint16_t c4 = 0, std::uint16_t c5 = 0)
{
  return RawBlackboxRecord{az, el, range, c3, c4, c5};
}

std::vector<std::uint8_t> build_payload_ok(
  std::uint16_t seq, std::uint32_t ta, std::uint32_t tb,
  const std::vector<RawBlackboxRecord> & records, std::uint8_t ring_head = 1,
  std::uint8_t batch_count = 0)
{
  auto built = build_blackbox_payload(seq, ta, tb, records, ring_head, batch_count);
  if (!built.ok()) {
    throw std::runtime_error("build_blackbox_payload failed: " + built.error.message);
  }
  return *built;
}

std::vector<std::uint8_t> wrap_v2(
  const std::vector<std::uint8_t> & inner, std::uint32_t seq = 0x01020304U)
{
  auto wrapped = build_dji_v2_frame(kMsgBlackboxV2, seq, inner.data(), inner.size());
  if (!wrapped.ok()) {
    throw std::runtime_error("build_dji_v2_frame failed: " + wrapped.error.message);
  }
  return *wrapped;
}

// Recompute the inner header's two sum8 bytes so a mutated header can only
// fail for the specific field under test.
void fix_checksums(std::vector<std::uint8_t> & payload)
{
  ASSERT_GE(payload.size(), kBlackboxHeaderSize);
  const std::size_t record_bytes = rd_u16_le(payload.data() + 13);
  if (payload.size() >= kBlackboxHeaderSize + record_bytes) {
    payload[17] = sum8(payload.data() + kBlackboxHeaderSize, record_bytes);
  }
  payload[18] = sum8(payload.data() + 1, 17);
}

// Exact transcription of qiaoen_python/RD2484R t40_cloud_view.py
// rpm_from_c5(az, c5): unique raw mrad values as x, unwrapped c5 as y, least
// squares slope => rpm.  Note that upstream keys with int(a * 1000) applied to
// a = c0 / 1000.0, so the key is rebuilt from the same double expression here
// to reproduce the expected.txt column exactly.
double rpm_from_c5_upstream(const RadarFrame & frame)
{
  if (frame.points.size() < 12U) {
    return -1.0;
  }
  std::map<int, double> pair;
  for (const auto & point : frame.points) {
    const double az02 = azimuth_to_0_2pi(point.azimuth_rad);
    const long long raw_mrad = std::llround(az02 * 1000.0);
    const double a = static_cast<double>(raw_mrad) / 1000.0;
    const int key = static_cast<int>(a * 1000.0);
    pair.emplace(key, static_cast<double>(point.source_time_us));
  }
  if (pair.size() < 8U) {
    return -1.0;
  }
  std::vector<std::pair<int, double>> points(pair.begin(), pair.end());
  std::vector<double> ys;
  ys.reserve(points.size());
  double base = 0.0;
  double prev = points.front().second;
  for (const auto & entry : points) {
    const double t = entry.second;
    double d = std::fmod(t - prev, 65536.0);
    if (d < 0.0) {
      d += 65536.0;
    }
    if (d > 32768.0) {
      d -= 65536.0;
    }
    base += d;
    prev = t;
    ys.push_back(base);
  }
  const double n = static_cast<double>(points.size());
  double mx = 0.0;
  double my = 0.0;
  for (std::size_t i = 0; i < points.size(); ++i) {
    mx += static_cast<double>(points[i].first);
    my += ys[i];
  }
  mx /= n;
  my /= n;
  double num = 0.0;
  double den = 0.0;
  for (std::size_t i = 0; i < points.size(); ++i) {
    const double dx = static_cast<double>(points[i].first) - mx;
    num += dx * (ys[i] - my);
    den += dx * dx;
  }
  if (den <= 0.0 || num <= 0.0) {
    return -1.0;
  }
  return 60e6 / (num / den * 6283.19);
}

TEST(BlackboxTest, RealFixtureMatchesExpectedForAllSixtyFrames)
{
  const auto & datagrams = real_fixture().datagrams;
  const auto & expected = expected_frames();
  ASSERT_EQ(real_fixture().sha256, kFixtureSha256);
  ASSERT_EQ(datagrams.size(), 60U);
  ASSERT_EQ(expected.size(), 60U);

  std::vector<RadarPoint> all_points;
  all_points.reserve(15418);

  for (std::size_t i = 0; i < datagrams.size(); ++i) {
    SCOPED_TRACE("fixture frame index " + std::to_string(i));
    const auto & datagram = datagrams[i];
    const auto decoded = decode_radar_udp_datagram(datagram);
    ASSERT_EQ(decoded.kind, DatagramKind::Accepted);
    ASSERT_TRUE(decoded.error.ok());
    const RadarFrame & frame = decoded.frame;
    ASSERT_EQ(frame.points.size(), expected[i].n);
    ASSERT_FALSE(frame.points.empty());

    // Independently verify both inner sum8 checksums from the raw payload.
    const std::vector<std::uint8_t> inner(datagram.begin() + 27, datagram.end() - 2);
    auto header = parse_blackbox_header(inner);
    ASSERT_TRUE(header.ok()) << header.error.message;
    ASSERT_EQ(header->record_bytes, frame.points.size() * kBlackboxRecordSize);
    ASSERT_EQ(inner.size(), kBlackboxHeaderSize + header->record_bytes);
    const std::uint8_t record_sum = sum8(inner.data() + kBlackboxHeaderSize, header->record_bytes);
    const std::uint8_t header_sum = sum8(inner.data() + 1, 17);
    EXPECT_EQ(record_sum, header->record_checksum) << "record-area sum8";
    EXPECT_EQ(header_sum, header->header_checksum) << "header sum8";
    EXPECT_EQ(record_sum, inner[17]);
    EXPECT_EQ(header_sum, inner[18]);
    EXPECT_EQ(expected[i].sum_ok, 1);
    EXPECT_EQ(header->ring_head, 1U);
    EXPECT_EQ(header->batch_count, 1U);
    EXPECT_EQ(frame.ring_head, 1U);
    EXPECT_EQ(frame.batch_count, 1U);
    EXPECT_TRUE(frame.has_header_timestamps);
    EXPECT_EQ(frame.source_kind, SourceKind::Unknown);
    EXPECT_FALSE(frame.simulated());

    // Expected-file columns: n sumOk seq az0 el0 r0 c30 c50 rpm.
    EXPECT_EQ(frame.points.size(), expected[i].n);
    EXPECT_EQ(frame.source_seq, expected[i].seq);
    EXPECT_EQ(frame.source_seq, 37960U + static_cast<std::uint32_t>(i));
    EXPECT_NEAR(frame.points[0].azimuth_rad, expected[i].az0, 2e-6);
    EXPECT_NEAR(frame.points[0].elevation_rad, expected[i].el0, 2e-6);
    EXPECT_NEAR(frame.points[0].range_m, expected[i].r0, 2e-6);
    EXPECT_DOUBLE_EQ(frame.points[0].intensity, expected[i].c30);
    EXPECT_EQ(static_cast<double>(frame.points[0].source_time_us), expected[i].c50);
    const double rpm = rpm_from_c5_upstream(frame);
    EXPECT_GT(rpm, 0.0);
    EXPECT_NEAR(rpm, expected[i].rpm, 2e-5);

    // Compare every decoded point against the raw 12-byte records and check
    // the real-data invariants (no labels, no calibrated confidence).
    for (std::size_t j = 0; j < frame.points.size(); ++j) {
      const std::uint8_t * raw = inner.data() + kBlackboxHeaderSize + j * kBlackboxRecordSize;
      const std::uint16_t c0 = rd_u16_le(raw + 0);
      const std::uint16_t c1 = rd_u16_le(raw + 2);
      const std::uint16_t c2 = rd_u16_le(raw + 4);
      const std::uint16_t c3 = rd_u16_le(raw + 6);
      const std::uint16_t c4 = rd_u16_le(raw + 8);
      const std::uint16_t c5 = rd_u16_le(raw + 10);
      const RadarPoint & point = frame.points[j];
      ASSERT_LE(c0, 6283U);
      ASSERT_NE(c2, 0U);
      const double az = normalize_azimuth_rad(static_cast<double>(c0) / 1000.0);
      const double el = static_cast<double>(c1) / 1000.0 - kStoredElevationOffsetRad;
      const double range = static_cast<double>(c2) / 1000.0;
      const Cartesian xyz = spherical_to_flu(range, el, az);

      EXPECT_EQ(point.range_m, range);
      EXPECT_EQ(point.azimuth_rad, az);
      EXPECT_EQ(point.elevation_rad, el);
      EXPECT_EQ(point.x_m, xyz.x);
      EXPECT_EQ(point.y_m, xyz.y);
      EXPECT_EQ(point.z_m, xyz.z);
      EXPECT_TRUE(point.has_cartesian);
      EXPECT_EQ(point.intensity, static_cast<double>(c3));
      EXPECT_TRUE(point.has_intensity);
      EXPECT_EQ(point.secondary_metric, static_cast<double>(c4));
      EXPECT_TRUE(point.has_secondary_metric);
      EXPECT_EQ(point.source_time_us, static_cast<std::uint32_t>(c5));
      EXPECT_TRUE(point.has_source_time);
      EXPECT_EQ(point.label, Label::Unclassified);
      EXPECT_FALSE(point.label_known);
      EXPECT_FALSE(point.has_confidence);
      EXPECT_TRUE(std::isnan(point.confidence));
      EXPECT_EQ(point.subtype, 0U);
      EXPECT_EQ(point.source_id, 0U);
    }
    all_points.insert(all_points.end(), frame.points.begin(), frame.points.end());
  }

  EXPECT_EQ(all_points.size(), 15418U);
  std::size_t expected_total = 0;
  for (const auto & row : expected) {
    expected_total += row.n;
  }
  EXPECT_EQ(expected_total, 15418U);
}

TEST(BlackboxTest, RealFixtureFirstFrameAndFirstPoint)
{
  const auto & first_datagram = real_fixture().datagrams.front();
  const std::vector<std::uint8_t> inner(first_datagram.begin() + 27, first_datagram.end() - 2);
  auto header = parse_blackbox_header(inner);
  ASSERT_TRUE(header.ok());
  EXPECT_EQ(header->seq, 37960U);
  EXPECT_EQ(header->timestamp_a_us, 1919895359U);
  EXPECT_EQ(header->timestamp_b_us, 1916966827U);
  EXPECT_EQ(header->record_bytes, 3024U);
  EXPECT_EQ(header->record_count, 252U);
  EXPECT_EQ(header->ring_head, 1U);
  EXPECT_EQ(header->batch_count, 1U);
  EXPECT_EQ(header->record_checksum, 220U);
  EXPECT_EQ(header->header_checksum, 9U);
  EXPECT_EQ(rd_u16_le(inner.data() + 19), 1031U);  // first record: c0
  EXPECT_EQ(rd_u16_le(inner.data() + 21), 6314U);  // c1
  EXPECT_EQ(rd_u16_le(inner.data() + 23), 1466U);  // c2

  auto decoded = decode_blackbox_0x00f0(inner);
  ASSERT_TRUE(decoded.ok()) << decoded.error.message;
  const RadarFrame & frame = *decoded;
  EXPECT_EQ(frame.source_seq, 37960U);
  EXPECT_EQ(frame.timestamp_a_us, 1919895359U);
  EXPECT_EQ(frame.timestamp_b_us, 1916966827U);
  EXPECT_TRUE(frame.has_header_timestamps);
  EXPECT_EQ(frame.ring_head, 1U);
  EXPECT_EQ(frame.batch_count, 1U);
  EXPECT_EQ(frame.source_kind, SourceKind::Unknown);
  ASSERT_EQ(frame.points.size(), 252U);

  const RadarPoint & p = frame.points.front();
  EXPECT_NEAR(p.range_m, 1.466, 1e-12);
  EXPECT_NEAR(p.azimuth_rad, 1.031, 1e-12);
  EXPECT_NEAR(p.elevation_rad, 0.03081, 1e-12);
  EXPECT_NEAR(p.x_m, 0.7531096608520931, 1e-12);
  EXPECT_NEAR(p.y_m, 1.2569575906657748, 1e-12);
  EXPECT_NEAR(p.z_m, 0.04516031442466941, 1e-12);
  EXPECT_TRUE(p.has_cartesian);
  EXPECT_DOUBLE_EQ(p.intensity, 5117.0);
  EXPECT_DOUBLE_EQ(p.secondary_metric, 444.0);
  EXPECT_TRUE(p.has_intensity);
  EXPECT_TRUE(p.has_secondary_metric);
  EXPECT_EQ(p.source_time_us, 7610U);
  EXPECT_TRUE(p.has_source_time);
  EXPECT_EQ(p.label, Label::Unclassified);
  EXPECT_FALSE(p.label_known);
  EXPECT_FALSE(p.has_confidence);
  EXPECT_TRUE(std::isnan(p.confidence));
  EXPECT_EQ(p.subtype, 0U);
  EXPECT_EQ(p.source_id, 0U);
}

TEST(BlackboxTest, RealFixtureAggregateGeometryAndCoverage)
{
  const auto & datagrams = real_fixture().datagrams;
  ASSERT_EQ(datagrams.size(), 60U);
  std::vector<RadarPoint> pts;
  pts.reserve(15418);
  for (const auto & datagram : datagrams) {
    const auto decoded = decode_radar_udp_datagram(datagram);
    ASSERT_EQ(decoded.kind, DatagramKind::Accepted);
    pts.insert(pts.end(), decoded.frame.points.begin(), decoded.frame.points.end());
  }
  ASSERT_EQ(pts.size(), 15418U);

  double az_min = 1e9;
  double az_max = -1e9;
  double el_min = 1e9;
  double el_max = -1e9;
  double r_min = 1e9;
  double r_max = -1e9;
  double c3_min = 1e9;
  double c3_max = -1e9;
  double c4_min = 1e9;
  double c4_max = -1e9;
  double c5_min = 1e9;
  double c5_max = -1e9;
  std::size_t z_positive = 0;
  std::size_t z_negative = 0;
  for (const auto & p : pts) {
    EXPECT_GE(p.azimuth_rad, -kPi);
    EXPECT_LT(p.azimuth_rad, kPi);
    EXPECT_GE(p.elevation_rad, -kPi / 2.0);
    EXPECT_LE(p.elevation_rad, kPi / 2.0);
    EXPECT_GT(p.range_m, 0.0);
    EXPECT_TRUE(std::isfinite(p.x_m));
    EXPECT_TRUE(std::isfinite(p.y_m));
    EXPECT_TRUE(std::isfinite(p.z_m));
    EXPECT_EQ(p.label, Label::Unclassified);
    EXPECT_FALSE(p.label_known);
    EXPECT_FALSE(p.has_confidence);
    EXPECT_TRUE(std::isnan(p.confidence));
    EXPECT_TRUE(p.has_intensity);
    EXPECT_TRUE(p.has_secondary_metric);
    EXPECT_TRUE(p.has_source_time);
    EXPECT_TRUE(p.has_cartesian);
    // Compare in the raw [0, 2*pi) domain so the reported capture span is
    // directly comparable to the upstream expected.txt raw mrad values.
    const double az_raw = azimuth_to_0_2pi(p.azimuth_rad);
    az_min = std::min(az_min, az_raw);
    az_max = std::max(az_max, az_raw);
    el_min = std::min(el_min, p.elevation_rad);
    el_max = std::max(el_max, p.elevation_rad);
    r_min = std::min(r_min, p.range_m);
    r_max = std::max(r_max, p.range_m);
    c3_min = std::min(c3_min, p.intensity);
    c3_max = std::max(c3_max, p.intensity);
    c4_min = std::min(c4_min, p.secondary_metric);
    c4_max = std::max(c4_max, p.secondary_metric);
    c5_min = std::min(c5_min, static_cast<double>(p.source_time_us));
    c5_max = std::max(c5_max, static_cast<double>(p.source_time_us));
    // Cartesian z must be r * sin(el): positive above, negative below horizon.
    EXPECT_NEAR(p.z_m, p.range_m * std::sin(p.elevation_rad), 1e-12);
    EXPECT_NEAR(std::sqrt(p.x_m * p.x_m + p.y_m * p.y_m + p.z_m * p.z_m), p.range_m, 1e-9);
    if (p.z_m > 0.0) {
      ++z_positive;
    } else if (p.z_m < 0.0) {
      ++z_negative;
    }
  }

  // Raw azimuths are 1031..5204 mrad (1.031..5.204 rad = 59.07..298.17 deg).
  // The decoded field is normalised to [-pi, pi), so we map it back to
  // [0, 2*pi) before comparing with the raw capture span.
  EXPECT_NEAR(az_min, 1.031, 1e-12);
  EXPECT_NEAR(az_max, 5.204, 1e-12);
  EXPECT_NEAR(el_min, -1.03419, 1e-12);
  EXPECT_NEAR(el_max, 0.92081, 1e-12);
  EXPECT_NEAR(r_min, 1.308, 1e-12);
  EXPECT_NEAR(r_max, 62.691, 1e-12);
  EXPECT_DOUBLE_EQ(c3_min, 28.0);
  EXPECT_DOUBLE_EQ(c3_max, 6978.0);
  EXPECT_DOUBLE_EQ(c4_min, 4.0);
  EXPECT_DOUBLE_EQ(c4_max, 652.0);
  EXPECT_DOUBLE_EQ(c5_min, 7610.0);
  EXPECT_DOUBLE_EQ(c5_max, 39863.0);
  EXPECT_GT(z_positive, 0U);
  EXPECT_GT(z_negative, 0U);
  EXPECT_EQ(z_positive, 8315U);
  EXPECT_EQ(z_negative, 7103U);
  EXPECT_EQ(z_positive + z_negative, pts.size());

  // One-degree bin coverage: 178 of the 360 bins are hit in the real capture.
  EXPECT_EQ(count_observed_azimuth_bins(pts, 360), 178U);
  EXPECT_EQ(count_observed_azimuth_bins(pts), 178U);

  // The capture only covers ~59.07..298.17 degrees: one >10 degree gap of
  // ~120.9 degrees that wraps across 0 degrees (298.17 -> 59.07 + 360).
  const auto gaps = find_azimuth_gaps(pts, 10.0);
  ASSERT_EQ(gaps.size(), 1U);
  EXPECT_GT(gaps[0].start_deg, 298.0);
  EXPECT_LT(gaps[0].start_deg, 298.5);
  EXPECT_GT(gaps[0].end_deg, 59.0);
  EXPECT_LT(gaps[0].end_deg, 59.5);
  EXPECT_LT(gaps[0].end_deg, gaps[0].start_deg);
  EXPECT_NEAR(gaps[0].width_deg, 120.9047120919, 1e-5);
  EXPECT_NEAR((gaps[0].end_deg - gaps[0].start_deg) + 360.0, gaps[0].width_deg, 1e-9);
}

TEST(BlackboxTest, BuildParseRoundtripAndFieldMapping)
{
  const std::vector<RawBlackboxRecord> records = {
    rec(0, 4713, 1, 0, 0, 0),
    rec(6283, 7853, 65535, 65535, 65535, 65535),
    rec(3141, 6283, 1000, 42, 43, 44),
    rec(3142, 6000, 2000, 5117, 444, 7610),
    rec(5000, 7000, 12345, 1, 2, 3),
  };
  const std::uint16_t seq = 0xABCDU;
  const std::uint32_t ta = 0x89ABCDEFU;
  const std::uint32_t tb = 0x01234567U;
  const auto payload = build_payload_ok(seq, ta, tb, records, 3, 7);
  ASSERT_EQ(payload.size(), kBlackboxHeaderSize + records.size() * kBlackboxRecordSize);

  // Raw wire layout (little-endian, 19-byte header + 12-byte records).
  EXPECT_EQ(payload[0], kBlackboxMagic0);
  EXPECT_EQ(payload[1], kBlackboxMagic1);
  EXPECT_EQ(payload[2], kBlackboxMagic2);
  EXPECT_EQ(rd_u16_le(payload.data() + 3), seq);
  EXPECT_EQ(rd_u32_le(payload.data() + 5), ta);
  EXPECT_EQ(rd_u32_le(payload.data() + 9), tb);
  EXPECT_EQ(rd_u16_le(payload.data() + 13), records.size() * 12U);
  EXPECT_EQ(payload[15], 3U);
  EXPECT_EQ(payload[16], 7U);
  EXPECT_EQ(payload[17], sum8(payload.data() + 19, records.size() * 12U));
  EXPECT_EQ(payload[18], sum8(payload.data() + 1, 17));
  for (std::size_t i = 0; i < records.size(); ++i) {
    const std::uint8_t * raw = payload.data() + 19 + i * 12;
    EXPECT_EQ(rd_u16_le(raw + 0), records[i].azimuth_mrad);
    EXPECT_EQ(rd_u16_le(raw + 2), records[i].elevation_unwrapped_mrad);
    EXPECT_EQ(rd_u16_le(raw + 4), records[i].range_mm);
    EXPECT_EQ(rd_u16_le(raw + 6), records[i].c3);
    EXPECT_EQ(rd_u16_le(raw + 8), records[i].c4);
    EXPECT_EQ(rd_u16_le(raw + 10), records[i].c5);
  }

  auto header = parse_blackbox_header(payload);
  ASSERT_TRUE(header.ok()) << header.error.message;
  EXPECT_EQ(header->seq, seq);
  EXPECT_EQ(header->timestamp_a_us, ta);
  EXPECT_EQ(header->timestamp_b_us, tb);
  EXPECT_EQ(header->record_bytes, 60U);
  EXPECT_EQ(header->record_count, records.size());
  EXPECT_EQ(header->ring_head, 3U);
  EXPECT_EQ(header->batch_count, 7U);
  EXPECT_EQ(header->record_checksum, payload[17]);
  EXPECT_EQ(header->header_checksum, payload[18]);

  auto decoded = decode_blackbox_0x00f0(payload);
  ASSERT_TRUE(decoded.ok()) << decoded.error.message;
  const RadarFrame & frame = *decoded;
  EXPECT_EQ(frame.source_kind, SourceKind::Unknown);
  EXPECT_EQ(frame.source_seq, seq);
  EXPECT_EQ(frame.timestamp_a_us, ta);
  EXPECT_EQ(frame.timestamp_b_us, tb);
  EXPECT_TRUE(frame.has_header_timestamps);
  EXPECT_EQ(frame.ring_head, 3U);
  EXPECT_EQ(frame.batch_count, 7U);
  ASSERT_EQ(frame.points.size(), records.size());

  for (std::size_t i = 0; i < records.size(); ++i) {
    const auto & r = records[i];
    const RadarPoint & p = frame.points[i];
    const double az = normalize_azimuth_rad(static_cast<double>(r.azimuth_mrad) / 1000.0);
    const double el = static_cast<double>(r.elevation_unwrapped_mrad) / 1000.0 - kStoredElevationOffsetRad;
    const double range = static_cast<double>(r.range_mm) / 1000.0;
    const Cartesian xyz = spherical_to_flu(range, el, az);
    EXPECT_NEAR(p.range_m, range, 1e-15);
    EXPECT_NEAR(p.azimuth_rad, az, 1e-15);
    EXPECT_NEAR(p.elevation_rad, el, 1e-15);
    EXPECT_NEAR(p.x_m, xyz.x, 1e-12);
    EXPECT_NEAR(p.y_m, xyz.y, 1e-12);
    EXPECT_NEAR(p.z_m, xyz.z, 1e-12);
    EXPECT_NEAR(std::sqrt(p.x_m * p.x_m + p.y_m * p.y_m + p.z_m * p.z_m), range, 1e-9);
    EXPECT_TRUE(p.has_cartesian);
    EXPECT_EQ(p.intensity, static_cast<double>(r.c3));
    EXPECT_TRUE(p.has_intensity);
    EXPECT_EQ(p.secondary_metric, static_cast<double>(r.c4));
    EXPECT_TRUE(p.has_secondary_metric);
    EXPECT_EQ(p.source_time_us, static_cast<std::uint32_t>(r.c5));
    EXPECT_TRUE(p.has_source_time);
    EXPECT_FALSE(p.has_confidence);
    EXPECT_TRUE(std::isnan(p.confidence));
    EXPECT_EQ(p.label, Label::Unclassified);
    EXPECT_FALSE(p.label_known);
    EXPECT_EQ(p.subtype, 0U);
    EXPECT_EQ(p.source_id, 0U);
  }

  // Azimuth normalisation details at the raw boundaries.
  EXPECT_NEAR(frame.points[0].azimuth_rad, 0.0, 1e-15);
  EXPECT_NEAR(frame.points[1].azimuth_rad, 6.283 - kTwoPi, 1e-12);  // -0.0001853 rad
  EXPECT_LT(frame.points[1].azimuth_rad, 0.0);
  EXPECT_LT(frame.points[1].y_m, 0.0);
  EXPECT_NEAR(frame.points[2].azimuth_rad, 3.141, 1e-12);  // below +pi: unchanged
  EXPECT_GT(frame.points[2].azimuth_rad, 0.0);
  EXPECT_NEAR(frame.points[3].azimuth_rad, 3.142 - kTwoPi, 1e-12);  // wraps to -3.1411853 rad
  EXPECT_LT(frame.points[3].azimuth_rad, 0.0);
  EXPECT_NEAR(
    frame.points[1].elevation_rad,
    7.853 - kStoredElevationOffsetRad, 1e-12);
  EXPECT_NEAR(frame.points[1].range_m, 65.535, 1e-12);
}

TEST(BlackboxTest, BuilderBatchCountDefaultsAndOverrides)
{
  const auto zeros = [](std::size_t n) {
      return std::vector<RawBlackboxRecord>(n, RawBlackboxRecord{1000, 6300, 1000, 0, 0, 0});
    };
  struct Case
  {
    std::size_t n;
    std::uint8_t expected_default_batch;
  };
  const Case cases[] = {
    {0, 0}, {1, 1}, {435, 1}, {436, 1}, {4999, 1}, {5000, 1}, {5001, 2}, {5461, 2}};
  for (const auto & c : cases) {
    SCOPED_TRACE("records=" + std::to_string(c.n));
    auto built = build_blackbox_payload(1, 2, 3, zeros(c.n));
    ASSERT_TRUE(built.ok()) << built.error.message;
    ASSERT_EQ(built->size(), kBlackboxHeaderSize + c.n * kBlackboxRecordSize);
    EXPECT_EQ((*built)[15], 1U);  // default ring_head
    EXPECT_EQ((*built)[16], c.expected_default_batch);
    auto decoded = decode_blackbox_0x00f0(*built);
    ASSERT_TRUE(decoded.ok()) << decoded.error.message;
    EXPECT_EQ(decoded->points.size(), c.n);
    EXPECT_EQ(decoded->ring_head, 1U);
    EXPECT_EQ(decoded->batch_count, c.expected_default_batch);
  }

  auto overridden = build_blackbox_payload(1, 2, 3, zeros(3), 5, 9);
  ASSERT_TRUE(overridden.ok());
  EXPECT_EQ((*overridden)[15], 5U);
  EXPECT_EQ((*overridden)[16], 9U);
  auto decoded = decode_blackbox_0x00f0(*overridden);
  ASSERT_TRUE(decoded.ok());
  EXPECT_EQ(decoded->ring_head, 5U);
  EXPECT_EQ(decoded->batch_count, 9U);
}

TEST(BlackboxTest, BuilderRejectsMoreThanMaximumRecordsAndAcceptsTheLimit)
{
  EXPECT_EQ(kBlackboxMaxRecords, 5461U);
  EXPECT_EQ(kBlackboxMaxRecords * kBlackboxRecordSize, 65532U);

  std::vector<RawBlackboxRecord> too_many(kBlackboxMaxRecords + 1U, rec(1000, 6300, 1000));
  auto rejected = build_blackbox_payload(1, 2, 3, too_many);
  ASSERT_FALSE(rejected.ok());
  EXPECT_EQ(rejected.error.code, ErrorCode::TooManyPoints);

  std::vector<RawBlackboxRecord> limit(kBlackboxMaxRecords);
  for (std::size_t i = 0; i < limit.size(); ++i) {
    limit[i] = rec(
      static_cast<std::uint16_t>(i % 6284U), 6000,
      static_cast<std::uint16_t>(1U + i),
      static_cast<std::uint16_t>(i), static_cast<std::uint16_t>(i * 2U),
      static_cast<std::uint16_t>(i * 3U));
  }
  auto built = build_blackbox_payload(0x4321U, 0x11111111U, 0x22222222U, limit, 2, 2);
  ASSERT_TRUE(built.ok()) << built.error.message;
  EXPECT_EQ(built->size(), 19U + 65532U);
  EXPECT_EQ(built->size(), 65551U);
  auto decoded = decode_blackbox_0x00f0(*built);
  ASSERT_TRUE(decoded.ok()) << decoded.error.message;
  ASSERT_EQ(decoded->points.size(), kBlackboxMaxRecords);
  EXPECT_EQ(decoded->points.front().range_m, 0.001);
  EXPECT_NEAR(decoded->points.back().range_m, 5.461, 1e-12);
  EXPECT_EQ(decoded->points.back().intensity, static_cast<double>(5460));
  EXPECT_EQ(decoded->points.back().source_time_us, (5460U * 3U) & 0xFFFFU);
}

TEST(BlackboxTest, EmptyAndShortInputs)
{
  auto null_zero = decode_blackbox_0x00f0(nullptr, 0);
  EXPECT_FALSE(null_zero.ok());
  EXPECT_EQ(null_zero.error.code, ErrorCode::EmptyInput);

  const std::vector<std::uint8_t> empty;
  auto empty_vec = decode_blackbox_0x00f0(empty);
  EXPECT_FALSE(empty_vec.ok());
  EXPECT_EQ(empty_vec.error.code, ErrorCode::EmptyInput);

  auto empty_header = parse_blackbox_header(nullptr, 0);
  EXPECT_FALSE(empty_header.ok());
  EXPECT_EQ(empty_header.error.code, ErrorCode::EmptyInput);

  const auto valid = build_payload_ok(1, 2, 3, {rec(1000, 6300, 1000)});
  ASSERT_EQ(valid.size(), 31U);
  for (std::size_t cut = 1; cut < kBlackboxHeaderSize; ++cut) {
    SCOPED_TRACE("cut length " + std::to_string(cut));
    auto decoded = decode_blackbox_0x00f0(valid.data(), cut);
    EXPECT_FALSE(decoded.ok());
    EXPECT_EQ(decoded.error.code, ErrorCode::Truncated);
    EXPECT_EQ(decoded.error.offset, cut);
    auto header = parse_blackbox_header(valid.data(), cut);
    EXPECT_FALSE(header.ok());
    EXPECT_EQ(header.error.code, ErrorCode::Truncated);
  }
  // A payload of exactly 19 zero bytes passes the header length check and is
  // rejected for the missing magic, not reported as truncated.
  const std::vector<std::uint8_t> zero_header(kBlackboxHeaderSize, 0);
  auto zero_result = decode_blackbox_0x00f0(zero_header);
  EXPECT_FALSE(zero_result.ok());
  EXPECT_EQ(zero_result.error.code, ErrorCode::BadMagic);
}

TEST(BlackboxTest, RejectsBadMagicInEachOfTheThreeBytes)
{
  const auto valid = build_payload_ok(1, 2, 3, {rec(1000, 6300, 1000)});
  for (std::size_t index = 0; index < 3U; ++index) {
    auto payload = valid;
    payload[index] ^= 0x01U;
    SCOPED_TRACE("magic byte " + std::to_string(index));
    auto header = parse_blackbox_header(payload);
    ASSERT_FALSE(header.ok());
    EXPECT_EQ(header.error.code, ErrorCode::BadMagic);
    EXPECT_EQ(header.error.offset, 0U);
    auto decoded = decode_blackbox_0x00f0(payload);
    ASSERT_FALSE(decoded.ok());
    EXPECT_EQ(decoded.error.code, ErrorCode::BadMagic);
    EXPECT_EQ(decoded.error.offset, 0U);
  }
}

TEST(BlackboxTest, RejectsRecordBytesNotMultipleOfTwelve)
{
  const auto valid = build_payload_ok(1, 2, 3, {rec(1000, 6300, 1000)});
  ASSERT_EQ(valid.size(), 31U);

  // Declare 13 record bytes (not a multiple of 12) and supply 13 bytes.
  auto payload = valid;
  payload.push_back(0x00U);
  wr_u16_le(payload.data() + 13, 13U);
  fix_checksums(payload);
  ASSERT_EQ(payload.size(), 32U);
  auto header = parse_blackbox_header(payload);
  ASSERT_FALSE(header.ok());
  EXPECT_EQ(header.error.code, ErrorCode::LengthMismatch);
  EXPECT_EQ(header.error.offset, 13U);
  EXPECT_NE(header.error.message.find("multiple of 12"), std::string::npos);
  auto decoded = decode_blackbox_0x00f0(payload);
  ASSERT_FALSE(decoded.ok());
  EXPECT_EQ(decoded.error.code, ErrorCode::LengthMismatch);

  // Same for a tiny non-multiple value with an exactly sized body.
  std::vector<std::uint8_t> small(valid.begin(), valid.begin() + kBlackboxHeaderSize);
  small.resize(kBlackboxHeaderSize + 10U, 0);
  wr_u16_le(small.data() + 13, 10U);
  fix_checksums(small);
  auto decoded_small = decode_blackbox_0x00f0(small);
  ASSERT_FALSE(decoded_small.ok());
  EXPECT_EQ(decoded_small.error.code, ErrorCode::LengthMismatch);
  EXPECT_EQ(decoded_small.error.offset, 13U);
}

TEST(BlackboxTest, RejectsDeclaredLengthMismatch)
{
  const auto valid = build_payload_ok(1, 2, 3, {rec(1000, 6300, 1000), rec(1100, 6200, 2000)});
  ASSERT_EQ(valid.size(), 43U);

  // Trailing bytes are never ignored.
  {
    auto payload = valid;
    payload.push_back(0x00U);
    auto decoded = decode_blackbox_0x00f0(payload);
    ASSERT_FALSE(decoded.ok());
    EXPECT_EQ(decoded.error.code, ErrorCode::LengthMismatch);
    EXPECT_EQ(decoded.error.offset, 13U);
  }
  {
    auto payload = valid;
    payload.insert(payload.end(), 12U, 0x00U);
    auto decoded = decode_blackbox_0x00f0(payload);
    ASSERT_FALSE(decoded.ok());
    EXPECT_EQ(decoded.error.code, ErrorCode::LengthMismatch);
  }
  // Missing bytes.
  {
    auto payload = valid;
    payload.pop_back();
    auto decoded = decode_blackbox_0x00f0(payload);
    ASSERT_FALSE(decoded.ok());
    EXPECT_EQ(decoded.error.code, ErrorCode::LengthMismatch);
    EXPECT_EQ(decoded.error.offset, 13U);
  }
  {
    auto payload = valid;
    payload.resize(payload.size() - 12U);
    auto decoded = decode_blackbox_0x00f0(payload);
    ASSERT_FALSE(decoded.ok());
    EXPECT_EQ(decoded.error.code, ErrorCode::LengthMismatch);
  }
  // Declared record_bytes disagrees with the actual body in both directions.
  for (const std::uint16_t declared : {std::uint16_t{0}, std::uint16_t{12}, std::uint16_t{36},
      std::uint16_t{65532}})
  {
    auto payload = valid;
    wr_u16_le(payload.data() + 13, declared);
    fix_checksums(payload);
    SCOPED_TRACE("declared record_bytes " + std::to_string(declared));
    auto decoded = decode_blackbox_0x00f0(payload);
    ASSERT_FALSE(decoded.ok());
    EXPECT_EQ(decoded.error.code, ErrorCode::LengthMismatch);
    EXPECT_EQ(decoded.error.offset, 13U);
  }
  // The V2-wrapped datagram path surfaces the same rejection.
  {
    auto inner = valid;
    inner.push_back(0xAAU);
    auto wrapped = wrap_v2(inner);
    const auto decoded = decode_radar_udp_datagram(wrapped);
    EXPECT_EQ(decoded.kind, DatagramKind::Rejected);
    EXPECT_EQ(decoded.error.code, ErrorCode::LengthMismatch);
  }
}

TEST(BlackboxTest, RejectsCorruptRecordChecksum)
{
  const auto valid = build_payload_ok(1, 2, 3, {rec(1000, 6300, 1000, 10, 20, 30),
    rec(1100, 6200, 2000, 11, 21, 31)});
  ASSERT_EQ(valid.size(), 43U);
  // Baseline checksums are valid.
  ASSERT_EQ(valid[17], sum8(valid.data() + 19, 24U));
  ASSERT_EQ(valid[18], sum8(valid.data() + 1, 17));

  // Flip the stored record-area checksum byte itself.
  {
    auto payload = valid;
    payload[17] ^= 0x01U;
    auto decoded = decode_blackbox_0x00f0(payload);
    ASSERT_FALSE(decoded.ok());
    EXPECT_EQ(decoded.error.code, ErrorCode::ChecksumMismatch);
    EXPECT_EQ(decoded.error.offset, 17U);
    EXPECT_NE(decoded.error.message.find("record sum8"), std::string::npos);
  }
  // Flip record payload bytes without updating checksum byte 17.
  for (const std::size_t index : {std::size_t{19}, std::size_t{30}, std::size_t{31}, std::size_t{42}}) {
    auto payload = valid;
    payload[index] ^= 0x01U;
    SCOPED_TRACE("record byte " + std::to_string(index));
    auto decoded = decode_blackbox_0x00f0(payload);
    ASSERT_FALSE(decoded.ok());
    EXPECT_EQ(decoded.error.code, ErrorCode::ChecksumMismatch);
    EXPECT_EQ(decoded.error.offset, 17U);
  }
  // A valid record area with a wrong header checksum byte (byte 18 itself).
  {
    auto payload = valid;
    payload[18] ^= 0x01U;
    ASSERT_EQ(payload[17], sum8(payload.data() + 19, 24U));
    auto decoded = decode_blackbox_0x00f0(payload);
    ASSERT_FALSE(decoded.ok());
    EXPECT_EQ(decoded.error.code, ErrorCode::ChecksumMismatch);
    EXPECT_EQ(decoded.error.offset, 18U);
    EXPECT_NE(decoded.error.message.find("header sum8"), std::string::npos);
  }
}

TEST(BlackboxTest, RejectsCorruptHeaderChecksumForCoveredHeaderFields)
{
  const auto valid = build_payload_ok(0x1234U, 0x11111111U, 0x22222222U,
    {rec(1000, 6300, 1000, 10, 20, 30), rec(1100, 6200, 2000, 11, 21, 31)}, 1, 1);
  // Header fields covered by byte 18's sum8.  Magic bytes [0..2] are rejected
  // earlier as BadMagic; record_bytes [13..14] are length-checked first; byte
  // 17 is itself the record checksum and is reported at record checksum stage.
  for (const std::size_t index : {std::size_t{3}, std::size_t{4}, std::size_t{5},
      std::size_t{6}, std::size_t{7}, std::size_t{8}, std::size_t{9}, std::size_t{10},
      std::size_t{11}, std::size_t{12}, std::size_t{15}, std::size_t{16}})
  {
    auto payload = valid;
    payload[index] ^= 0x01U;
    SCOPED_TRACE("header byte " + std::to_string(index));
    ASSERT_EQ(payload.size(), 43U);
    // The record checksum only covers bytes [19, end), so it is still valid.
    ASSERT_EQ(payload[17], sum8(payload.data() + 19, 24U));
    ASSERT_NE(payload[18], sum8(payload.data() + 1, 17));
    auto decoded = decode_blackbox_0x00f0(payload);
    ASSERT_FALSE(decoded.ok());
    EXPECT_EQ(decoded.error.code, ErrorCode::ChecksumMismatch);
    EXPECT_EQ(decoded.error.offset, 18U);
  }
  // Magic bytes [1,2] are detected as BadMagic before checksum verification.
  for (const std::size_t index : {std::size_t{1}, std::size_t{2}}) {
    auto payload = valid;
    payload[index] ^= 0x01U;
    auto decoded = decode_blackbox_0x00f0(payload);
    ASSERT_FALSE(decoded.ok());
    EXPECT_EQ(decoded.error.code, ErrorCode::BadMagic);
  }
  // Changing byte 17 (the record checksum field) is caught by the record sum8 check.
  {
    auto payload = valid;
    payload[17] ^= 0x01U;
    ASSERT_NE(payload[17], sum8(payload.data() + 19, 24U));
    auto decoded = decode_blackbox_0x00f0(payload);
    ASSERT_FALSE(decoded.ok());
    EXPECT_EQ(decoded.error.code, ErrorCode::ChecksumMismatch);
    EXPECT_EQ(decoded.error.offset, 17U);
  }
  // Sanity: the untouched payload remains valid.
  {
    auto decoded = decode_blackbox_0x00f0(valid);
    ASSERT_TRUE(decoded.ok()) << decoded.error.message;
  }
}

TEST(BlackboxTest, RejectsAzimuthAbove6283AndAcceptsBoundary)
{
  for (const std::uint16_t az : {std::uint16_t{6284}, std::uint16_t{6285}, std::uint16_t{7000},
      std::uint16_t{65535}})
  {
    auto payload = build_payload_ok(1, 2, 3, {rec(az, 6300, 1000)});
    SCOPED_TRACE("azimuth " + std::to_string(az));
    auto decoded = decode_blackbox_0x00f0(payload);
    ASSERT_FALSE(decoded.ok());
    EXPECT_EQ(decoded.error.code, ErrorCode::InvalidField);
    EXPECT_EQ(decoded.error.offset, 19U + 0U);
    EXPECT_NE(decoded.error.message.find("azimuth"), std::string::npos);
  }
  // The invalid value can be in any record; the reported offset identifies it.
  {
    auto payload = build_payload_ok(1, 2, 3, {rec(1000, 6300, 1000), rec(1000, 6300, 1000),
      rec(6284, 6300, 1000)});
    auto decoded = decode_blackbox_0x00f0(payload);
    ASSERT_FALSE(decoded.ok());
    EXPECT_EQ(decoded.error.code, ErrorCode::InvalidField);
    EXPECT_EQ(decoded.error.offset, 19U + 2U * 12U);
  }
  // 6283 mrad = 2*pi - 0.0001853 is the largest representable in-range value.
  for (const std::uint16_t az : {std::uint16_t{0}, std::uint16_t{1}, std::uint16_t{3141},
      std::uint16_t{3142}, std::uint16_t{6282}, std::uint16_t{6283}})
  {
    auto payload = build_payload_ok(1, 2, 3, {rec(az, 6300, 1000)});
    auto decoded = decode_blackbox_0x00f0(payload);
    ASSERT_TRUE(decoded.ok()) << "azimuth " << az << ": " << decoded.error.message;
    ASSERT_EQ(decoded->points.size(), 1U);
    EXPECT_NEAR(decoded->points[0].azimuth_rad, normalize_azimuth_rad(az / 1000.0), 1e-15);
    EXPECT_GE(decoded->points[0].azimuth_rad, -kPi);
    EXPECT_LT(decoded->points[0].azimuth_rad, kPi);
  }
  auto payload_6283 = build_payload_ok(1, 2, 3, {rec(6283, 6300, 1000)});
  auto decoded_6283 = decode_blackbox_0x00f0(payload_6283);
  ASSERT_TRUE(decoded_6283.ok());
  EXPECT_NEAR(decoded_6283->points[0].azimuth_rad, 6.283 - kTwoPi, 1e-12);
}

TEST(BlackboxTest, RejectsElevationOutsideHalfPiAndAcceptsBoundaries)
{
  const std::uint16_t bad_c1[] = {0, 1, 4711, 4712, 7854, 7855, 9000, 65535};
  for (const std::uint16_t c1 : bad_c1) {
    SCOPED_TRACE("c1=" + std::to_string(c1));
    auto payload = build_payload_ok(1, 2, 3, {rec(1000, c1, 1000)});
    auto decoded = decode_blackbox_0x00f0(payload);
    ASSERT_FALSE(decoded.ok());
    EXPECT_EQ(decoded.error.code, ErrorCode::InvalidField);
    EXPECT_EQ(decoded.error.offset, 19U + 2U);
    EXPECT_NE(decoded.error.message.find("elevation"), std::string::npos);
  }
  // Second record bad: offset moves by one 12-byte record.
  {
    auto payload = build_payload_ok(1, 2, 3, {rec(1000, 6300, 1000), rec(1000, 4712, 1000)});
    auto decoded = decode_blackbox_0x00f0(payload);
    ASSERT_FALSE(decoded.ok());
    EXPECT_EQ(decoded.error.code, ErrorCode::InvalidField);
    EXPECT_EQ(decoded.error.offset, 19U + 12U + 2U);
  }
  // Integer c1 values that map inside [-pi/2, pi/2] (within the decoder's 1e-6
  // slack) are 4713..7853.
  for (const std::uint16_t c1 : {std::uint16_t{4713}, std::uint16_t{5000}, std::uint16_t{6283},
      std::uint16_t{7000}, std::uint16_t{7853}})
  {
    SCOPED_TRACE("c1=" + std::to_string(c1));
    auto payload = build_payload_ok(1, 2, 3, {rec(1000, c1, 1000)});
    auto decoded = decode_blackbox_0x00f0(payload);
    ASSERT_TRUE(decoded.ok()) << decoded.error.message;
    const double expected_el = static_cast<double>(c1) / 1000.0 - kStoredElevationOffsetRad;
    EXPECT_NEAR(decoded->points[0].elevation_rad, expected_el, 1e-15);
    EXPECT_GE(expected_el, -kPi / 2.0 - 1e-6);
    EXPECT_LE(expected_el, kPi / 2.0 + 1e-6);
  }
}

TEST(BlackboxTest, RejectsZeroRangeAndAcceptsNonZeroBoundaries)
{
  {
    auto payload = build_payload_ok(1, 2, 3, {rec(1000, 6300, 0)});
    auto decoded = decode_blackbox_0x00f0(payload);
    ASSERT_FALSE(decoded.ok());
    EXPECT_EQ(decoded.error.code, ErrorCode::InvalidField);
    EXPECT_EQ(decoded.error.offset, 19U + 4U);
    EXPECT_NE(decoded.error.message.find("zero slant range"), std::string::npos);
  }
  {
    auto payload = build_payload_ok(1, 2, 3, {rec(1000, 6300, 1000), rec(1000, 6300, 0)});
    auto decoded = decode_blackbox_0x00f0(payload);
    ASSERT_FALSE(decoded.ok());
    EXPECT_EQ(decoded.error.code, ErrorCode::InvalidField);
    EXPECT_EQ(decoded.error.offset, 19U + 12U + 4U);
  }
  for (const std::uint16_t c2 : {std::uint16_t{1}, std::uint16_t{2}, std::uint16_t{65535}}) {
    auto payload = build_payload_ok(1, 2, 3, {rec(1000, 6300, c2)});
    auto decoded = decode_blackbox_0x00f0(payload);
    ASSERT_TRUE(decoded.ok()) << decoded.error.message;
    ASSERT_EQ(decoded->points.size(), 1U);
    EXPECT_NEAR(decoded->points[0].range_m, static_cast<double>(c2) / 1000.0, 1e-15);
    EXPECT_GT(decoded->points[0].range_m, 0.0);
  }
}

TEST(BlackboxTest, ValidEmptyFrameWithZeroRecords)
{
  auto built = build_blackbox_payload(0x1234U, 0xAAAAAAAAU, 0xBBBBBBBBU, {});
  ASSERT_TRUE(built.ok()) << built.error.message;
  const auto & payload = *built;
  ASSERT_EQ(payload.size(), kBlackboxHeaderSize);
  EXPECT_EQ(payload[17], 0U);
  EXPECT_EQ(payload[18], sum8(payload.data() + 1, 17));
  EXPECT_EQ(payload[16], 0U);  // default batch count for zero records

  auto header = parse_blackbox_header(payload);
  ASSERT_TRUE(header.ok()) << header.error.message;
  EXPECT_EQ(header->record_count, 0U);
  EXPECT_EQ(header->record_bytes, 0U);
  EXPECT_EQ(header->seq, 0x1234U);
  EXPECT_EQ(header->timestamp_a_us, 0xAAAAAAAAU);
  EXPECT_EQ(header->timestamp_b_us, 0xBBBBBBBBU);
  EXPECT_EQ(header->ring_head, 1U);

  auto decoded = decode_blackbox_0x00f0(payload);
  ASSERT_TRUE(decoded.ok()) << decoded.error.message;
  EXPECT_TRUE(decoded->points.empty());
  EXPECT_EQ(decoded->source_seq, 0x1234U);
  EXPECT_EQ(decoded->timestamp_a_us, 0xAAAAAAAAU);
  EXPECT_EQ(decoded->timestamp_b_us, 0xBBBBBBBBU);
  EXPECT_TRUE(decoded->has_header_timestamps);
  EXPECT_EQ(decoded->ring_head, 1U);
  EXPECT_EQ(decoded->batch_count, 0U);
  EXPECT_EQ(decoded->source_kind, SourceKind::Unknown);

  // Explicit ring_head/batch_count are preserved even without records.
  auto explicit_meta = build_blackbox_payload(1, 2, 3, {}, 9, 4);
  ASSERT_TRUE(explicit_meta.ok());
  auto decoded_meta = decode_blackbox_0x00f0(*explicit_meta);
  ASSERT_TRUE(decoded_meta.ok());
  EXPECT_TRUE(decoded_meta->points.empty());
  EXPECT_EQ(decoded_meta->ring_head, 9U);
  EXPECT_EQ(decoded_meta->batch_count, 4U);

  // Raw and V2-wrapped empty frames are accepted datagrams.
  const auto raw = decode_radar_udp_datagram(payload);
  EXPECT_EQ(raw.kind, DatagramKind::Accepted);
  EXPECT_TRUE(raw.error.ok());
  EXPECT_TRUE(raw.frame.points.empty());
  EXPECT_EQ(raw.frame.source_seq, 0x1234U);

  const auto wrapped = wrap_v2(payload);
  const auto via_v2 = decode_radar_udp_datagram(wrapped);
  EXPECT_EQ(via_v2.kind, DatagramKind::Accepted);
  EXPECT_TRUE(via_v2.error.ok());
  EXPECT_TRUE(via_v2.frame.points.empty());
  EXPECT_EQ(via_v2.frame.source_seq, 0x1234U);
  EXPECT_EQ(via_v2.frame.timestamp_a_us, 0xAAAAAAAAU);
  EXPECT_EQ(via_v2.frame.timestamp_b_us, 0xBBBBBBBBU);
}

TEST(BlackboxTest, RawAndWrappedDatagramsRejectCorruptInnerChecksums)
{
  // Raw inner payload with a cooked record checksum.
  auto inner = build_payload_ok(0x2222U, 5, 6, {rec(1000, 6300, 1000, 1, 2, 3),
    rec(1100, 6200, 2000, 4, 5, 6)});
  {
    auto bad = inner;
    bad[19 + 3] ^= 0x20U;
    const auto raw = decode_radar_udp_datagram(bad);
    EXPECT_EQ(raw.kind, DatagramKind::Rejected);
    EXPECT_EQ(raw.error.code, ErrorCode::ChecksumMismatch);
    EXPECT_EQ(raw.error.offset, 17U);

    // Same corrupt inner payload inside a valid V2 frame is also rejected.
    const auto wrapped = wrap_v2(bad);
    const auto via_v2 = decode_radar_udp_datagram(wrapped);
    EXPECT_EQ(via_v2.kind, DatagramKind::Rejected);
    EXPECT_EQ(via_v2.error.code, ErrorCode::ChecksumMismatch);
    EXPECT_EQ(via_v2.error.offset, 17U);
  }
  {
    auto bad = inner;
    bad[18] ^= 0x40U;
    const auto raw = decode_radar_udp_datagram(bad);
    EXPECT_EQ(raw.kind, DatagramKind::Rejected);
    EXPECT_EQ(raw.error.code, ErrorCode::ChecksumMismatch);
    EXPECT_EQ(raw.error.offset, 18U);
  }
  // And the pristine payload is accepted through both paths.
  {
    const auto raw = decode_radar_udp_datagram(inner);
    EXPECT_EQ(raw.kind, DatagramKind::Accepted);
    EXPECT_TRUE(raw.error.ok());
    EXPECT_EQ(raw.frame.source_seq, 0x2222U);
    EXPECT_EQ(raw.frame.points.size(), 2U);
    const auto via_v2 = decode_radar_udp_datagram(wrap_v2(inner));
    EXPECT_EQ(via_v2.kind, DatagramKind::Accepted);
    EXPECT_TRUE(via_v2.error.ok());
    EXPECT_EQ(via_v2.frame.source_seq, 0x2222U);
    EXPECT_EQ(via_v2.frame.points.size(), 2U);
  }
}

}  // namespace
