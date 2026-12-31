#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <initializer_list>
#include <limits>
#include <vector>

#include "rd2484r_core/blackbox_0x00f0.hpp"
#include "rd2484r_core/coordinate.hpp"
#include "rd2484r_core/crc.hpp"
#include "rd2484r_core/dji_v2.hpp"
#include "rd2484r_core/simulator.hpp"
#include "rd2484r_core/validator.hpp"
#include "test_helpers.hpp"

namespace
{

using namespace rd2484r;
using namespace rd2484r_test;

bool same_double(double a, double b)
{
  return (std::isnan(a) && std::isnan(b)) || a == b;
}

bool same_point(const RadarPoint & a, const RadarPoint & b)
{
  return same_double(a.range_m, b.range_m) &&
         same_double(a.azimuth_rad, b.azimuth_rad) &&
         same_double(a.elevation_rad, b.elevation_rad) &&
         same_double(a.x_m, b.x_m) &&
         same_double(a.y_m, b.y_m) &&
         same_double(a.z_m, b.z_m) &&
         a.has_cartesian == b.has_cartesian &&
         same_double(a.confidence, b.confidence) &&
         a.has_confidence == b.has_confidence &&
         same_double(a.intensity, b.intensity) &&
         a.has_intensity == b.has_intensity &&
         same_double(a.secondary_metric, b.secondary_metric) &&
         a.has_secondary_metric == b.has_secondary_metric &&
         a.label == b.label &&
         a.label_known == b.label_known &&
         a.subtype == b.subtype &&
         a.source_id == b.source_id &&
         a.source_time_us == b.source_time_us &&
         a.has_source_time == b.has_source_time;
}

bool frames_identical(const RadarFrame & a, const RadarFrame & b)
{
  if (a.source_kind != b.source_kind || a.source_seq != b.source_seq ||
    a.timestamp_a_us != b.timestamp_a_us || a.timestamp_b_us != b.timestamp_b_us ||
    a.has_header_timestamps != b.has_header_timestamps || a.ring_head != b.ring_head ||
    a.batch_count != b.batch_count || a.points.size() != b.points.size())
  {
    return false;
  }
  for (std::size_t i = 0; i < a.points.size(); ++i) {
    if (!same_point(a.points[i], b.points[i])) {
      return false;
    }
  }
  return true;
}

std::size_t count_differing_points(const RadarFrame & a, const RadarFrame & b)
{
  const std::size_t n = std::min(a.points.size(), b.points.size());
  std::size_t differing = std::abs(static_cast<long>(a.points.size()) -
    static_cast<long>(b.points.size()));
  for (std::size_t i = 0; i < n; ++i) {
    if (!same_point(a.points[i], b.points[i])) {
      ++differing;
    }
  }
  return differing;
}

double deg_to_rad(double deg)
{
  return deg * kPi / 180.0;
}

std::vector<RadarPoint> points_at_degrees(std::initializer_list<double> degrees)
{
  std::vector<RadarPoint> points;
  points.reserve(degrees.size());
  for (const double deg : degrees) {
    RadarPoint p;
    p.azimuth_rad = normalize_azimuth_rad(deg_to_rad(deg));
    points.push_back(p);
  }
  return points;
}

std::uint16_t quantize_u16(double value)
{
  // Mirrors the simulator's raw-wire quantization for c1/c2/c3/c4.
  if (!(value > 0.0)) {
    return 0;
  }
  if (value >= 65535.0) {
    return 65535U;
  }
  return static_cast<std::uint16_t>(std::llround(value));
}

TEST(SimulatorTest, DefaultAndCustomSeedsAreReportedAndDeterministic)
{
  const SampleDataLoader default_loader;
  EXPECT_EQ(default_loader.seed(), 2484U);

  const SampleDataLoader explicit_default(2484);
  EXPECT_EQ(explicit_default.seed(), 2484U);

  const SampleDataLoader custom_a(12345);
  const SampleDataLoader custom_b(12345);
  EXPECT_EQ(custom_a.seed(), 12345U);
  EXPECT_EQ(custom_b.seed(), 12345U);

  const SampleDataLoader zero(0);
  EXPECT_EQ(zero.seed(), 0U);

  // Same seed -> identical frame, including after other frames were generated
  // (make_frame is stateless and deterministic).
  const RadarFrame first = default_loader.make_frame(7);
  (void)default_loader.make_frame(8);
  (void)default_loader.make_frame(9);
  const RadarFrame second = default_loader.make_frame(7);
  EXPECT_TRUE(frames_identical(first, second));
  EXPECT_TRUE(frames_identical(first, explicit_default.make_frame(7)));

  const RadarFrame custom_frame_a = custom_a.make_frame(7);
  const RadarFrame custom_frame_b = custom_b.make_frame(7);
  EXPECT_TRUE(frames_identical(custom_frame_a, custom_frame_b));
  for (const std::uint32_t seq : {std::uint32_t{0}, std::uint32_t{1}, std::uint32_t{40}}) {
    EXPECT_TRUE(frames_identical(custom_a.make_frame(seq), custom_b.make_frame(seq)));
  }

  // Different seeds must produce different scenes for the same seq.
  const RadarFrame other_seed = SampleDataLoader(12346).make_frame(7);
  EXPECT_FALSE(frames_identical(first, custom_frame_a));
  EXPECT_FALSE(frames_identical(first, other_seed));
  EXPECT_FALSE(frames_identical(custom_frame_a, other_seed));
  EXPECT_GT(count_differing_points(first, custom_frame_a), 0U);
  EXPECT_GT(count_differing_points(first, other_seed), 0U);

  // Seed zero is usable and deterministic as well.
  const RadarFrame zero_frame = zero.make_frame(3);
  EXPECT_TRUE(frames_identical(zero_frame, SampleDataLoader(0).make_frame(3)));
  EXPECT_EQ(zero_frame.source_seq, 3U);
  EXPECT_EQ(zero_frame.points.size(), 436U);
}

TEST(SimulatorTest, FrameMetadataEmbedsSeqAndSyntheticTimestamps)
{
  const SampleDataLoader loader;
  for (const std::uint32_t seq : {std::uint32_t{0}, std::uint32_t{1}, std::uint32_t{7},
      std::uint32_t{100}, std::uint32_t{0xFFFFFFFEU}, std::uint32_t{0xFFFFFFFFU}})
  {
    SCOPED_TRACE("seq " + std::to_string(seq));
    const RadarFrame frame = loader.make_frame(seq);
    EXPECT_EQ(frame.source_kind, SourceKind::Simulation);
    EXPECT_TRUE(frame.simulated());
    EXPECT_EQ(frame.source_seq, seq);
    EXPECT_TRUE(frame.has_header_timestamps);
    const std::uint32_t expected_a = seq * 100000U + 1234U;
    const std::uint32_t expected_b = expected_a + 2000U;
    EXPECT_EQ(frame.timestamp_a_us, expected_a);
    EXPECT_EQ(frame.timestamp_b_us, expected_b);
    EXPECT_EQ(frame.ring_head, 1U);
    EXPECT_EQ(frame.batch_count, 1U);
    EXPECT_EQ(frame.points.size(), 436U);
  }
  // Concrete header values for the first two sequence numbers.
  const RadarFrame f0 = loader.make_frame(0);
  EXPECT_EQ(f0.timestamp_a_us, 1234U);
  EXPECT_EQ(f0.timestamp_b_us, 3234U);
  const RadarFrame f1 = loader.make_frame(1);
  EXPECT_EQ(f1.timestamp_a_us, 101234U);
  EXPECT_EQ(f1.timestamp_b_us, 103234U);
}

TEST(SimulatorTest, EveryFrameIsValidCoversFullCircleAndAllLabels)
{
  const RadarFrameValidator validator;
  for (const std::uint32_t seed : {2484U, 12345U, 0U, 1U}) {
    const SampleDataLoader loader(seed);
    for (const std::uint32_t seq : {0U, 1U, 5U, 77U, 100000U}) {
      SCOPED_TRACE("seed " + std::to_string(seed) + " seq " + std::to_string(seq));
      const RadarFrame frame = loader.make_frame(seq);
      ASSERT_EQ(frame.points.size(), 436U);

      // 360-degree coverage is achieved with the 360-bin counter.
      EXPECT_EQ(count_observed_azimuth_bins(frame.points, 360), 360U);
      EXPECT_EQ(count_observed_azimuth_bins(frame.points), 360U);

      std::array<std::size_t, 4> label_counts = {0, 0, 0, 0};
      bool has_negative_z = false;
      bool has_positive_z = false;
      bool has_negative_el = false;
      bool has_positive_el = false;
      bool has_far_point = false;
      bool has_near_point = false;
      for (std::size_t i = 0; i < frame.points.size(); ++i) {
        const RadarPoint & p = frame.points[i];
        const std::size_t label_index = static_cast<std::size_t>(p.label);
        ASSERT_LT(label_index, label_counts.size()) << "point " << i;
        ++label_counts[label_index];

        // Geometry is finite, physically plausible and spherical/FLU consistent.
        EXPECT_TRUE(std::isfinite(p.range_m)) << "point " << i;
        EXPECT_GT(p.range_m, 0.0) << "point " << i;
        EXPECT_LE(p.range_m, 65.535) << "point " << i;
        EXPECT_GE(p.azimuth_rad, -kPi) << "point " << i;
        EXPECT_LT(p.azimuth_rad, kPi) << "point " << i;
        EXPECT_GE(p.elevation_rad, -kPi / 2.0) << "point " << i;
        EXPECT_LE(p.elevation_rad, kPi / 2.0) << "point " << i;
        EXPECT_TRUE(p.has_cartesian) << "point " << i;
        EXPECT_TRUE(std::isfinite(p.x_m));
        EXPECT_TRUE(std::isfinite(p.y_m));
        EXPECT_TRUE(std::isfinite(p.z_m));
        const Cartesian xyz = spherical_to_flu(p.range_m, p.elevation_rad, p.azimuth_rad);
        EXPECT_NEAR(p.x_m, xyz.x, 1e-12) << "point " << i;
        EXPECT_NEAR(p.y_m, xyz.y, 1e-12) << "point " << i;
        EXPECT_NEAR(p.z_m, xyz.z, 1e-12) << "point " << i;
        EXPECT_NEAR(std::sqrt(p.x_m * p.x_m + p.y_m * p.y_m + p.z_m * p.z_m), p.range_m, 1e-9);
        EXPECT_TRUE(p.has_source_time) << "point " << i;
        EXPECT_LT(p.source_time_us, 60000U) << "point " << i;
        EXPECT_EQ(p.subtype, 0U) << "point " << i;
        // x is forward: the ground ring starts at azimuth 0.3..0.7 degrees (+x).
        if (i == 0U) {
          EXPECT_GT(p.x_m, 0.0);
        }
        has_negative_z = has_negative_z || p.z_m < 0.0;
        has_positive_z = has_positive_z || p.z_m > 0.0;
        has_negative_el = has_negative_el || p.elevation_rad < 0.0;
        has_positive_el = has_positive_el || p.elevation_rad > 0.0;
        has_far_point = has_far_point || p.range_m > 5.0;
        has_near_point = has_near_point || p.range_m < 5.0;

        // Label/measurement contract: every known class has synthetic
        // confidence and intensity in range; UNCLASSIFIED is the only label
        // with label_known=false and has no confidence/intensity/secondary.
        if (p.label == Label::Unclassified) {
          EXPECT_FALSE(p.label_known) << "point " << i;
          EXPECT_FALSE(p.has_confidence) << "point " << i;
          EXPECT_TRUE(std::isnan(p.confidence)) << "point " << i;
          EXPECT_FALSE(p.has_intensity) << "point " << i;
          EXPECT_TRUE(std::isnan(p.intensity)) << "point " << i;
          EXPECT_FALSE(p.has_secondary_metric) << "point " << i;
          EXPECT_TRUE(std::isnan(p.secondary_metric)) << "point " << i;
        } else {
          EXPECT_TRUE(
            p.label == Label::Ground || p.label == Label::Wire || p.label == Label::Obstacle);
          EXPECT_TRUE(p.label_known) << "point " << i;
          EXPECT_TRUE(p.has_confidence) << "point " << i;
          EXPECT_TRUE(std::isfinite(p.confidence)) << "point " << i;
          EXPECT_GE(p.confidence, 0.0) << "point " << i;
          EXPECT_LE(p.confidence, 1.0) << "point " << i;
          EXPECT_TRUE(p.has_intensity) << "point " << i;
          EXPECT_TRUE(std::isfinite(p.intensity)) << "point " << i;
          EXPECT_TRUE(p.has_secondary_metric) << "point " << i;
          EXPECT_TRUE(std::isfinite(p.secondary_metric)) << "point " << i;
        }
      }

      // All four labels are represented, with the documented scene counts.
      EXPECT_EQ(label_counts[static_cast<std::size_t>(Label::Ground)], 360U);
      EXPECT_EQ(label_counts[static_cast<std::size_t>(Label::Obstacle)], 48U);
      EXPECT_EQ(label_counts[static_cast<std::size_t>(Label::Wire)], 24U);
      EXPECT_EQ(label_counts[static_cast<std::size_t>(Label::Unclassified)], 4U);
      EXPECT_TRUE(has_negative_z);
      EXPECT_TRUE(has_positive_z);
      EXPECT_TRUE(has_negative_el);
      EXPECT_TRUE(has_positive_el);
      EXPECT_TRUE(has_far_point);
      EXPECT_TRUE(has_near_point);

      // The whole synthetic frame passes the same validator as real frames.
      const ValidationReport report = validator.validate(frame);
      EXPECT_TRUE(report.ok);
      EXPECT_TRUE(report.errors.empty());
      EXPECT_TRUE(report.warnings.empty());
    }
  }
}

TEST(SimulatorTest, LabelKnownIsFalseOnlyForUnclassifiedWithoutConfidenceOrIntensity)
{
  const SampleDataLoader loader;
  for (const std::uint32_t seq : {0U, 1U, 2U, 3U, 100U}) {
    const RadarFrame frame = loader.make_frame(seq);
    std::size_t unclassified = 0;
    std::size_t unknown_label = 0;
    for (const RadarPoint & p : frame.points) {
      if (!p.label_known) {
        ++unknown_label;
        EXPECT_EQ(p.label, Label::Unclassified) << "seq " << seq;
        EXPECT_FALSE(p.has_confidence);
        EXPECT_TRUE(std::isnan(p.confidence));
        EXPECT_FALSE(p.has_intensity);
        EXPECT_TRUE(std::isnan(p.intensity));
        EXPECT_FALSE(p.has_secondary_metric);
        EXPECT_TRUE(std::isnan(p.secondary_metric));
      }
      if (p.label == Label::Unclassified) {
        ++unclassified;
        EXPECT_FALSE(p.label_known) << "seq " << seq;
        EXPECT_FALSE(p.has_confidence);
        EXPECT_FALSE(p.has_intensity);
      }
    }
    EXPECT_EQ(unknown_label, unclassified);
    EXPECT_EQ(unclassified, 4U);
  }
}

TEST(SimulatorTest, FramesVaryWithSequenceNumberButStayDeterministic)
{
  const SampleDataLoader loader;
  const RadarFrame a = loader.make_frame(1);
  const RadarFrame b = loader.make_frame(2);
  const RadarFrame c = loader.make_frame(3);
  const RadarFrame a_again = loader.make_frame(1);

  EXPECT_TRUE(frames_identical(a, a_again));
  EXPECT_FALSE(frames_identical(a, b));
  EXPECT_FALSE(frames_identical(b, c));
  EXPECT_FALSE(frames_identical(a, c));
  EXPECT_EQ(a.source_seq, 1U);
  EXPECT_EQ(b.source_seq, 2U);
  EXPECT_EQ(c.source_seq, 3U);
  EXPECT_EQ(b.timestamp_a_us - a.timestamp_a_us, 100000U);
  EXPECT_EQ(c.timestamp_a_us - b.timestamp_a_us, 100000U);
  EXPECT_GT(count_differing_points(a, b), 0U);
  EXPECT_GT(count_differing_points(b, c), 0U);
  // Not just metadata: the first ground echo's range changes with seq.
  EXPECT_NE(a.points[0].range_m, b.points[0].range_m);
  EXPECT_NE(a.points[0].azimuth_rad, b.points[0].azimuth_rad);
}

TEST(SimulatorTest, RawDatagramDecodesThroughDjiV2BlackboxAndValidator)
{
  const SampleDataLoader loader;
  const std::uint32_t seq = 123U;
  const RadarFrame frame = loader.make_frame(seq);
  ASSERT_EQ(frame.points.size(), 436U);

  auto datagram_result = loader.make_raw_datagram(frame);
  ASSERT_TRUE(datagram_result.ok()) << datagram_result.error.message;
  const std::vector<std::uint8_t> & datagram = *datagram_result;

  // Outer DJI V2 framing: 27-byte header + (19 + 12 * N) inner bytes + 2 CRC.
  const std::size_t expected_inner_size = kBlackboxHeaderSize + frame.points.size() * kBlackboxRecordSize;
  EXPECT_EQ(datagram.size(), kDjiV2HeaderSize + expected_inner_size + 2U);
  EXPECT_EQ(datagram.size(), 27U + 19U + 436U * 12U + 2U);
  auto v2 = parse_dji_v2_frame(datagram);
  ASSERT_TRUE(v2.ok()) << v2.error.message;
  EXPECT_EQ(v2->msg_id, kMsgBlackboxV2);
  EXPECT_EQ(v2->seq, seq);
  EXPECT_EQ(v2->sender, 0U);
  EXPECT_EQ(v2->receiver, 0U);
  ASSERT_EQ(v2->payload.size(), expected_inner_size);
  EXPECT_EQ(v2->payload[0], 0x03U);
  EXPECT_EQ(v2->payload[1], 0x10U);
  EXPECT_EQ(v2->payload[2], 0x07U);
  EXPECT_EQ(rd_u16_le(v2->payload.data() + 3), 123U);  // inner seq is u16
  EXPECT_EQ(rd_u32_le(v2->payload.data() + 5), frame.timestamp_a_us);
  EXPECT_EQ(rd_u32_le(v2->payload.data() + 9), frame.timestamp_b_us);
  EXPECT_EQ(rd_u16_le(v2->payload.data() + 13), frame.points.size() * 12U);
  EXPECT_EQ(v2->payload[15], 1U);
  EXPECT_EQ(v2->payload[16], 1U);
  EXPECT_EQ(v2->payload[17], sum8(v2->payload.data() + 19, frame.points.size() * 12U));
  EXPECT_EQ(v2->payload[18], sum8(v2->payload.data() + 1, 17));

  // Raw datagram -> generic decoder: accepted, validated, still unclassified.
  const auto decoded = decode_radar_udp_datagram(datagram);
  ASSERT_EQ(decoded.kind, DatagramKind::Accepted);
  EXPECT_TRUE(decoded.error.ok());
  const RadarFrame & out = decoded.frame;
  EXPECT_EQ(out.source_kind, SourceKind::Unknown);  // raw bytes carry no simulation tag
  EXPECT_FALSE(out.simulated());
  EXPECT_EQ(out.source_seq, seq);
  EXPECT_EQ(out.timestamp_a_us, frame.timestamp_a_us);
  EXPECT_EQ(out.timestamp_b_us, frame.timestamp_b_us);
  EXPECT_TRUE(out.has_header_timestamps);
  EXPECT_EQ(out.ring_head, 1U);
  EXPECT_EQ(out.batch_count, 1U);
  ASSERT_EQ(out.points.size(), frame.points.size());
  EXPECT_EQ(count_observed_azimuth_bins(out.points, 360), 360U);

  const RadarFrameValidator validator;
  const ValidationReport validation = validator.validate(out);
  EXPECT_TRUE(validation.ok);
  EXPECT_TRUE(validation.errors.empty());
  EXPECT_TRUE(validation.warnings.empty());

  std::size_t checked_unclassified = 0;
  for (std::size_t i = 0; i < out.points.size(); ++i) {
    const RadarPoint & src = frame.points[i];
    const RadarPoint & dst = out.points[i];
    SCOPED_TRACE("point " + std::to_string(i));

    // Wire-level quantization expectations for the synthetic source point.
    const double az02 = azimuth_to_0_2pi(src.azimuth_rad);
    const std::uint16_t expected_c0 = static_cast<std::uint16_t>(
      std::min<std::uint32_t>(6283U, static_cast<std::uint32_t>(std::llround(az02 * 1000.0))));
    const std::uint16_t expected_c1 = quantize_u16((src.elevation_rad + kStoredElevationOffsetRad) * 1000.0);
    const std::uint16_t expected_c2 = quantize_u16(src.range_m * 1000.0);
    const std::uint16_t expected_c3 = quantize_u16(src.has_intensity ? src.intensity : 0.0);
    const std::uint16_t expected_c4 = quantize_u16(src.has_secondary_metric ? src.secondary_metric : 0.0);
    const std::uint16_t expected_c5 = static_cast<std::uint16_t>(src.has_source_time ? (src.source_time_us & 0xFFFFU) : 0U);
    const std::uint8_t * raw = v2->payload.data() + kBlackboxHeaderSize + i * kBlackboxRecordSize;
    EXPECT_EQ(rd_u16_le(raw + 0), expected_c0);
    EXPECT_EQ(rd_u16_le(raw + 2), expected_c1);
    EXPECT_EQ(rd_u16_le(raw + 4), expected_c2);
    EXPECT_EQ(rd_u16_le(raw + 6), expected_c3);
    EXPECT_EQ(rd_u16_le(raw + 8), expected_c4);
    EXPECT_EQ(rd_u16_le(raw + 10), expected_c5);

    // Decoded geometry approximates the source within mrad/mm quantization.
    EXPECT_NEAR(dst.range_m, src.range_m, 0.0006);
    EXPECT_NEAR(dst.elevation_rad, src.elevation_rad, 0.0006);
    const double az_diff = normalize_azimuth_rad(dst.azimuth_rad - src.azimuth_rad);
    EXPECT_NEAR(az_diff, 0.0, 0.0006);
    EXPECT_TRUE(dst.has_cartesian);
    const Cartesian xyz = spherical_to_flu(dst.range_m, dst.elevation_rad, dst.azimuth_rad);
    EXPECT_NEAR(dst.x_m, xyz.x, 1e-12);
    EXPECT_NEAR(dst.y_m, xyz.y, 1e-12);
    EXPECT_NEAR(dst.z_m, xyz.z, 1e-12);

    // Raw 0x00F0 never carries labels or calibrated confidence.
    EXPECT_EQ(dst.label, Label::Unclassified);
    EXPECT_FALSE(dst.label_known);
    EXPECT_FALSE(dst.has_confidence);
    EXPECT_TRUE(std::isnan(dst.confidence));
    EXPECT_TRUE(dst.has_intensity);
    EXPECT_TRUE(dst.has_secondary_metric);
    EXPECT_TRUE(dst.has_source_time);
    EXPECT_EQ(dst.source_time_us, static_cast<std::uint32_t>(expected_c5));
    EXPECT_EQ(dst.source_time_us, src.source_time_us & 0xFFFFU);
    EXPECT_DOUBLE_EQ(dst.intensity, static_cast<double>(expected_c3));
    EXPECT_DOUBLE_EQ(dst.secondary_metric, static_cast<double>(expected_c4));
    EXPECT_EQ(dst.subtype, 0U);
    EXPECT_EQ(dst.source_id, 0U);

    if (src.label == Label::Unclassified) {
      ++checked_unclassified;
      // Unclassified synthetic points had no metrics; they serialize as 0.
      EXPECT_FALSE(src.has_intensity);
      EXPECT_EQ(expected_c3, 0U);
      EXPECT_EQ(expected_c4, 0U);
      EXPECT_DOUBLE_EQ(dst.intensity, 0.0);
      EXPECT_DOUBLE_EQ(dst.secondary_metric, 0.0);
    } else {
      EXPECT_LE(std::abs(dst.intensity - src.intensity), 0.5 + 1e-9);
      EXPECT_LE(std::abs(dst.secondary_metric - src.secondary_metric), 0.5 + 1e-9);
    }
  }
  EXPECT_EQ(checked_unclassified, 4U);
}

TEST(SimulatorTest, RawDatagramWiresOuterSequenceAndTruncatesInnerSequenceToU16)
{
  const SampleDataLoader loader;
  const std::uint32_t seq = 0x00010005U;  // 65541
  const RadarFrame frame = loader.make_frame(seq);
  auto datagram_result = loader.make_raw_datagram(frame);
  ASSERT_TRUE(datagram_result.ok()) << datagram_result.error.message;

  auto v2 = parse_dji_v2_frame(*datagram_result);
  ASSERT_TRUE(v2.ok());
  EXPECT_EQ(v2->seq, 0x00010005U);           // outer V2 seq is full u32
  EXPECT_EQ(rd_u16_le(v2->payload.data() + 3), 0x0005U);  // inner 0x00F0 seq is u16

  const auto decoded = decode_radar_udp_datagram(*datagram_result);
  ASSERT_EQ(decoded.kind, DatagramKind::Accepted);
  EXPECT_EQ(decoded.frame.source_seq, 0x0005U);
  EXPECT_EQ(decoded.frame.points.size(), frame.points.size());
  EXPECT_EQ(decoded.frame.timestamp_a_us, frame.timestamp_a_us);
  EXPECT_EQ(decoded.frame.timestamp_b_us, frame.timestamp_b_us);
}

// ---------------------------------------------------------------------------
// Coordinate helpers (tested here alongside their use by the simulator).
// ---------------------------------------------------------------------------

TEST(CoordinateTest, NormalizeAzimuthRad)
{
  EXPECT_DOUBLE_EQ(normalize_azimuth_rad(0.0), 0.0);
  EXPECT_DOUBLE_EQ(normalize_azimuth_rad(0.5), 0.5);
  EXPECT_DOUBLE_EQ(normalize_azimuth_rad(-0.5), -0.5);
  EXPECT_NEAR(normalize_azimuth_rad(kPi / 2.0), kPi / 2.0, 1e-15);
  EXPECT_NEAR(normalize_azimuth_rad(-kPi / 2.0), -kPi / 2.0, 1e-15);
  EXPECT_NEAR(normalize_azimuth_rad(kPi), -kPi, 1e-12);
  EXPECT_NEAR(normalize_azimuth_rad(-kPi), -kPi, 1e-12);
  EXPECT_NEAR(normalize_azimuth_rad(kTwoPi), 0.0, 1e-12);
  EXPECT_NEAR(normalize_azimuth_rad(-kTwoPi), 0.0, 1e-12);
  EXPECT_NEAR(normalize_azimuth_rad(kTwoPi + 0.25), 0.25, 1e-12);
  EXPECT_NEAR(normalize_azimuth_rad(-(kTwoPi + 0.25)), -0.25, 1e-12);
  EXPECT_NEAR(normalize_azimuth_rad(3.0 * kPi), -kPi, 1e-12);
  EXPECT_NEAR(normalize_azimuth_rad(1.5 * kPi + 0.1), -0.5 * kPi + 0.1, 1e-12);

  const double values[] = {
    0.0, 0.3, -0.3, kPi, -kPi, kPi - 1e-9, -kPi + 1e-9, kTwoPi, -kTwoPi, 7.0, -7.0,
    100.5, -100.5, 1000.123, -1000.123, 1.0e6, -1.0e6, 2.5 * kPi + 0.75};
  for (const double value : values) {
    SCOPED_TRACE("value " + std::to_string(value));
    const double normalized = normalize_azimuth_rad(value);
    EXPECT_GE(normalized, -kPi);
    EXPECT_LT(normalized, kPi);
    EXPECT_TRUE(std::isfinite(normalized));
    // The normalized angle is congruent to the input modulo 2*pi.
    const double remainder = normalize_azimuth_rad(normalized - value);
    EXPECT_NEAR(remainder, 0.0, 1e-9);
  }

  for (const double bad : {kNaN, std::numeric_limits<double>::infinity(),
      -std::numeric_limits<double>::infinity()})
  {
    EXPECT_TRUE(std::isnan(normalize_azimuth_rad(bad)));
    EXPECT_TRUE(std::isnan(azimuth_to_0_2pi(bad)));
  }
}

TEST(CoordinateTest, AzimuthTo0To2Pi)
{
  EXPECT_DOUBLE_EQ(azimuth_to_0_2pi(0.0), 0.0);
  EXPECT_NEAR(azimuth_to_0_2pi(0.5), 0.5, 1e-15);
  EXPECT_NEAR(azimuth_to_0_2pi(kPi / 2.0), kPi / 2.0, 1e-15);
  EXPECT_NEAR(azimuth_to_0_2pi(kPi), kPi, 1e-15);
  EXPECT_NEAR(azimuth_to_0_2pi(-kPi), kPi, 1e-12);
  EXPECT_NEAR(azimuth_to_0_2pi(-kPi / 2.0), 1.5 * kPi, 1e-12);
  EXPECT_NEAR(azimuth_to_0_2pi(kTwoPi), 0.0, 1e-12);
  EXPECT_NEAR(azimuth_to_0_2pi(-kTwoPi), 0.0, 1e-12);
  EXPECT_NEAR(azimuth_to_0_2pi(kTwoPi + 0.25), 0.25, 1e-12);
  EXPECT_NEAR(azimuth_to_0_2pi(-0.25), kTwoPi - 0.25, 1e-12);
  EXPECT_NEAR(azimuth_to_0_2pi(3.0 * kPi), kPi, 1e-12);

  const double values[] = {
    0.0, 0.5, -0.5, kPi, -kPi, kTwoPi, -kTwoPi, 5.204, -7.0, 7.0, 100.5, -100.5, 1.0e6};
  for (const double value : values) {
    SCOPED_TRACE("value " + std::to_string(value));
    const double wrapped = azimuth_to_0_2pi(value);
    EXPECT_GE(wrapped, 0.0);
    EXPECT_LT(wrapped, kTwoPi);
    EXPECT_NEAR(normalize_azimuth_rad(wrapped - value), 0.0, 1e-9);
    // 0..2pi and -pi..pi representations of the same direction agree.
    EXPECT_NEAR(normalize_azimuth_rad(wrapped), normalize_azimuth_rad(value), 1e-9);
  }
}

TEST(CoordinateTest, SphericalToFluAxisConventionsAndGeneralGeometry)
{
  auto expect_xyz = [](const Cartesian & c, double x, double y, double z, double tol) {
      EXPECT_NEAR(c.x, x, tol);
      EXPECT_NEAR(c.y, y, tol);
      EXPECT_NEAR(c.z, z, tol);
    };

  // Azimuth 0 points forward (+x); +pi/2 points left (+y); -pi/2 right (-y).
  expect_xyz(spherical_to_flu(10.0, 0.0, 0.0), 10.0, 0.0, 0.0, 1e-12);
  expect_xyz(spherical_to_flu(10.0, 0.0, kPi / 2.0), 0.0, 10.0, 0.0, 1e-12);
  expect_xyz(spherical_to_flu(10.0, 0.0, -kPi / 2.0), 0.0, -10.0, 0.0, 1e-12);
  expect_xyz(spherical_to_flu(10.0, 0.0, kPi), -10.0, 0.0, 0.0, 1e-12);
  // Positive elevation points up (+z), negative down (-z).
  expect_xyz(spherical_to_flu(10.0, kPi / 2.0, 0.0), 0.0, 0.0, 10.0, 1e-12);
  expect_xyz(spherical_to_flu(10.0, kPi / 2.0, 0.7), 0.0, 0.0, 10.0, 1e-12);
  expect_xyz(spherical_to_flu(10.0, -kPi / 2.0, 0.7), 0.0, 0.0, -10.0, 1e-12);
  // General point: r=2, el=pi/6, az=pi/3 -> (sqrt(3)/2, 3/2, 1).
  const Cartesian general = spherical_to_flu(2.0, kPi / 6.0, kPi / 3.0);
  expect_xyz(general, std::sqrt(3.0) / 2.0, 1.5, 1.0, 1e-12);
  // Formula check against explicit r*cos(el)*cos(az), r*cos(el)*sin(az), r*sin(el).
  const double r = 4.321;
  const double el = 0.37;
  const double az = 1.11;
  const Cartesian formula = spherical_to_flu(r, el, az);
  EXPECT_NEAR(formula.x, r * std::cos(el) * std::cos(az), 1e-14);
  EXPECT_NEAR(formula.y, r * std::cos(el) * std::sin(az), 1e-14);
  EXPECT_NEAR(formula.z, r * std::sin(el), 1e-14);
  EXPECT_NEAR(
    std::sqrt(formula.x * formula.x + formula.y * formula.y + formula.z * formula.z), r, 1e-12);
  // +az rotates counter-clockwise (from +x toward +y); +el raises z.
  const Cartesian low = spherical_to_flu(r, 0.1, 0.2);
  const Cartesian higher_az = spherical_to_flu(r, 0.1, 0.5);
  EXPECT_GT(higher_az.y, low.y);
  EXPECT_LT(higher_az.x, low.x);
  const Cartesian higher_el = spherical_to_flu(r, 0.4, 0.2);
  EXPECT_GT(higher_el.z, low.z);
  EXPECT_LT(std::hypot(higher_el.x, higher_el.y), std::hypot(low.x, low.y));
}

TEST(CoordinateTest, ApplyAzimuthOffsetRecomputesCartesianForNormalizedAzimuth)
{
  RadarPoint p;
  p.range_m = 10.0;
  p.elevation_rad = 0.2;
  p.azimuth_rad = 1.2;
  const Cartesian before = spherical_to_flu(p.range_m, p.elevation_rad, p.azimuth_rad);
  p.x_m = before.x;
  p.y_m = before.y;
  p.z_m = before.z;
  p.has_cartesian = true;

  apply_azimuth_offset(p, 0.5);
  EXPECT_NEAR(p.azimuth_rad, 1.7, 1e-12);
  const Cartesian expected = spherical_to_flu(10.0, 0.2, 1.7);
  EXPECT_NEAR(p.x_m, expected.x, 1e-12);
  EXPECT_NEAR(p.y_m, expected.y, 1e-12);
  EXPECT_NEAR(p.z_m, expected.z, 1e-12);
  EXPECT_NEAR(p.range_m, 10.0, 0.0);
  EXPECT_NEAR(p.elevation_rad, 0.2, 0.0);

  // Offset across the +pi boundary wraps the azimuth to [-pi, pi) and updates xyz.
  apply_azimuth_offset(p, 2.0);  // 1.7 + 2.0 = 3.7 -> 3.7 - 2*pi = -2.5831853...
  EXPECT_NEAR(p.azimuth_rad, 3.7 - kTwoPi, 1e-12);
  EXPECT_GE(p.azimuth_rad, -kPi);
  EXPECT_LT(p.azimuth_rad, kPi);
  const Cartesian wrapped = spherical_to_flu(10.0, 0.2, p.azimuth_rad);
  EXPECT_NEAR(p.x_m, wrapped.x, 1e-12);
  EXPECT_NEAR(p.y_m, wrapped.y, 1e-12);
  EXPECT_NEAR(p.z_m, wrapped.z, 1e-12);

  // Without Cartesian coordinates only the azimuth changes.
  RadarPoint spherical_only;
  spherical_only.range_m = 8.0;
  spherical_only.elevation_rad = 0.1;
  spherical_only.azimuth_rad = 0.4;
  spherical_only.x_m = 123.0;
  spherical_only.y_m = 456.0;
  spherical_only.z_m = 789.0;
  spherical_only.has_cartesian = false;
  apply_azimuth_offset(spherical_only, 0.25);
  EXPECT_NEAR(spherical_only.azimuth_rad, 0.65, 1e-12);
  EXPECT_DOUBLE_EQ(spherical_only.x_m, 123.0);
  EXPECT_DOUBLE_EQ(spherical_only.y_m, 456.0);
  EXPECT_DOUBLE_EQ(spherical_only.z_m, 789.0);

  // Invalid offsets or az-imuths leave the point untouched.
  const RadarPoint snapshot = p;
  apply_azimuth_offset(p, kNaN);
  apply_azimuth_offset(p, std::numeric_limits<double>::infinity());
  EXPECT_TRUE(same_point(p, snapshot));
  RadarPoint bad_azimuth = spherical_only;
  bad_azimuth.azimuth_rad = kNaN;
  apply_azimuth_offset(bad_azimuth, 0.5);
  EXPECT_TRUE(std::isnan(bad_azimuth.azimuth_rad));
  EXPECT_DOUBLE_EQ(bad_azimuth.x_m, 123.0);
}

TEST(CoordinateTest, CountObservedAzimuthBins)
{
  const std::vector<RadarPoint> empty;
  EXPECT_EQ(count_observed_azimuth_bins(empty), 0U);
  EXPECT_EQ(count_observed_azimuth_bins(empty, 0), 0U);

  // Full circle: one echo in every 1-degree bin -> 360 bins.
  std::vector<RadarPoint> full_circle;
  for (int deg = 0; deg < 360; ++deg) {
    RadarPoint p;
    p.azimuth_rad = normalize_azimuth_rad((static_cast<double>(deg) + 0.5) * kPi / 180.0);
    full_circle.push_back(p);
  }
  EXPECT_EQ(count_observed_azimuth_bins(full_circle, 360), 360U);
  EXPECT_EQ(count_observed_azimuth_bins(full_circle), 360U);
  // Removing the echo in bin 180 leaves 359 observed bins.
  std::vector<RadarPoint> missing_one = full_circle;
  missing_one.erase(missing_one.begin() + 180);
  EXPECT_EQ(count_observed_azimuth_bins(missing_one, 360), 359U);
  // Every second degree echo -> 180 bins.
  std::vector<RadarPoint> even_degrees;
  for (int deg = 0; deg < 360; deg += 2) {
    RadarPoint p;
    p.azimuth_rad = normalize_azimuth_rad((static_cast<double>(deg) + 0.5) * kPi / 180.0);
    even_degrees.push_back(p);
  }
  EXPECT_EQ(count_observed_azimuth_bins(even_degrees, 360), 180U);
  // Coarser bin counts merge the full circle into fewer bins.
  EXPECT_EQ(count_observed_azimuth_bins(full_circle, 72), 72U);
  EXPECT_EQ(count_observed_azimuth_bins(full_circle, 10), 10U);
  EXPECT_EQ(count_observed_azimuth_bins(full_circle, 1), 1U);

  // Single and duplicate echoes count once.  Bin 0 covers [0, 1 degree).
  std::vector<RadarPoint> one;
  RadarPoint p0;
  p0.azimuth_rad = 0.0;
  one.push_back(p0);
  EXPECT_EQ(count_observed_azimuth_bins(one, 360), 1U);
  RadarPoint p0_dup = p0;
  p0_dup.azimuth_rad = 2.0 * kTwoPi;  // same direction as 0
  one.push_back(p0_dup);
  RadarPoint p0_small = p0;
  p0_small.azimuth_rad = 0.001;  // still within bin 0
  one.push_back(p0_small);
  EXPECT_EQ(count_observed_azimuth_bins(one, 360), 1U);
  // A tiny negative azimuth wraps to bin 359, adding a second observed bin.
  RadarPoint p_neg = p0;
  p_neg.azimuth_rad = -0.001;
  one.push_back(p_neg);
  EXPECT_EQ(count_observed_azimuth_bins(one, 360), 2U);
  // -pi and +pi map to the same direction (bin 180 for 360 bins).
  std::vector<RadarPoint> half_turn;
  RadarPoint p_pi;
  p_pi.azimuth_rad = kPi;
  half_turn.push_back(p_pi);
  RadarPoint p_neg_pi;
  p_neg_pi.azimuth_rad = -kPi;
  half_turn.push_back(p_neg_pi);
  EXPECT_EQ(count_observed_azimuth_bins(half_turn, 360), 1U);
  // Non-finite azimuths are ignored; they never create an observed bin.
  std::vector<RadarPoint> non_finite;
  for (const double bad : {kNaN, std::numeric_limits<double>::infinity(),
      -std::numeric_limits<double>::infinity()})
  {
    RadarPoint p;
    p.azimuth_rad = bad;
    non_finite.push_back(p);
  }
  EXPECT_EQ(count_observed_azimuth_bins(non_finite, 360), 0U);
  non_finite.push_back(p0);
  EXPECT_EQ(count_observed_azimuth_bins(non_finite, 360), 1U);
}

TEST(CoordinateTest, FindAzimuthGapsNoPointsSinglePointAndWrap)
{
  // No points (or only non-finite azimuths): one full-circle gap.
  {
    const auto gaps = find_azimuth_gaps({});
    ASSERT_EQ(gaps.size(), 1U);
    EXPECT_DOUBLE_EQ(gaps[0].start_deg, 0.0);
    EXPECT_DOUBLE_EQ(gaps[0].end_deg, 0.0);
    EXPECT_DOUBLE_EQ(gaps[0].width_deg, 360.0);
  }
  {
    std::vector<RadarPoint> only_nan(3U);
    for (auto & p : only_nan) {
      p.azimuth_rad = kNaN;
    }
    const auto gaps = find_azimuth_gaps(only_nan);
    ASSERT_EQ(gaps.size(), 1U);
    EXPECT_DOUBLE_EQ(gaps[0].width_deg, 360.0);
  }
  // A single echo leaves a 360-degree gap that starts and ends at that echo.
  {
    const auto gaps = find_azimuth_gaps(points_at_degrees({100.0}));
    ASSERT_EQ(gaps.size(), 1U);
    EXPECT_NEAR(gaps[0].start_deg, 100.0, 1e-9);
    EXPECT_NEAR(gaps[0].end_deg, 100.0, 1e-9);
    EXPECT_DOUBLE_EQ(gaps[0].width_deg, 360.0);
  }
  // Echoes at 59 and 298 degrees: the wrap gap is 298 -> 59 across 0 (121 deg);
  // the other direction is a 239-degree gap 59 -> 298 that also exceeds the
  // default 10-degree threshold.
  {
    const auto points = points_at_degrees({59.0, 298.0});
    const auto default_gaps = find_azimuth_gaps(points);
    ASSERT_EQ(default_gaps.size(), 2U);
    // Sorted ascending: 59 -> 298 (width 239), then 298 -> 59+360 (width 121).
    EXPECT_NEAR(default_gaps[0].start_deg, 59.0, 1e-9);
    EXPECT_NEAR(default_gaps[0].end_deg, 298.0, 1e-9);
    EXPECT_NEAR(default_gaps[0].width_deg, 239.0, 1e-9);
    EXPECT_GT(default_gaps[0].end_deg, default_gaps[0].start_deg);

    EXPECT_NEAR(default_gaps[1].start_deg, 298.0, 1e-9);
    EXPECT_NEAR(default_gaps[1].end_deg, 59.0, 1e-9);
    EXPECT_NEAR(default_gaps[1].width_deg, 121.0, 1e-9);
    EXPECT_LT(default_gaps[1].end_deg, default_gaps[1].start_deg);
    EXPECT_NEAR(
      (default_gaps[1].end_deg - default_gaps[1].start_deg) + 360.0,
      default_gaps[1].width_deg, 1e-9);

    // With only two echoes the other arc is the larger empty arc (239 deg).
    // A threshold of 200 degrees therefore keeps only that 59 -> 298 gap.
    const auto only_wide = find_azimuth_gaps(points, 200.0);
    ASSERT_EQ(only_wide.size(), 1U);
    EXPECT_NEAR(only_wide[0].start_deg, 59.0, 1e-9);
    EXPECT_NEAR(only_wide[0].end_deg, 298.0, 1e-9);
    EXPECT_NEAR(only_wide[0].width_deg, 239.0, 1e-9);

    // The threshold comparison is strict: neither 239 nor 121 is > 239.
    EXPECT_TRUE(find_azimuth_gaps(points, 239.0).empty());
  }
  // Negative azimuths normalise into [0, 360) before sorting: -10 == 350,
  // -170 == 190.  Echoes {10, 20, 190, 350} leave 3 gaps of 170, 160 and 20
  // degrees, the last wrapping across 0 from 350 to 10.
  {
    const auto points = points_at_degrees({-10.0, 10.0, 20.0, -170.0});
    const auto gaps = find_azimuth_gaps(points, 10.0);
    ASSERT_EQ(gaps.size(), 3U);
    EXPECT_NEAR(gaps[0].start_deg, 20.0, 1e-9);
    EXPECT_NEAR(gaps[0].end_deg, 190.0, 1e-9);
    EXPECT_NEAR(gaps[0].width_deg, 170.0, 1e-9);
    EXPECT_NEAR(gaps[1].start_deg, 190.0, 1e-9);
    EXPECT_NEAR(gaps[1].end_deg, 350.0, 1e-9);
    EXPECT_NEAR(gaps[1].width_deg, 160.0, 1e-9);
    EXPECT_NEAR(gaps[2].start_deg, 350.0, 1e-9);
    EXPECT_NEAR(gaps[2].end_deg, 10.0, 1e-9);
    EXPECT_NEAR(gaps[2].width_deg, 20.0, 1e-9);
    EXPECT_LT(gaps[2].end_deg, gaps[2].start_deg);
  }
  // Regular 90-degree spacing: four equal 90-degree gaps, including the wrap.
  {
    const auto gaps = find_azimuth_gaps(points_at_degrees({0.0, 90.0, 180.0, 270.0}), 10.0);
    ASSERT_EQ(gaps.size(), 4U);
    for (std::size_t i = 0; i < gaps.size(); ++i) {
      EXPECT_NEAR(gaps[i].width_deg, 90.0, 1e-9) << "gap " << i;
    }
    EXPECT_NEAR(gaps[3].start_deg, 270.0, 1e-9);
    EXPECT_NEAR(gaps[3].end_deg, 0.0, 1e-9);
    EXPECT_LT(gaps[3].end_deg, gaps[3].start_deg);
  }
  // Regular 12-degree spacing with the default 10-degree threshold: 30 gaps.
  {
    std::vector<RadarPoint> regular;
    for (int deg = 0; deg < 360; deg += 12) {
      RadarPoint p;
      p.azimuth_rad = normalize_azimuth_rad(deg_to_rad(static_cast<double>(deg)));
      regular.push_back(p);
    }
    const auto gaps = find_azimuth_gaps(regular);
    ASSERT_EQ(gaps.size(), 30U);
    for (const auto & gap : gaps) {
      EXPECT_NEAR(gap.width_deg, 12.0, 1e-9);
    }
  }
  // Echoes closer than the threshold (or duplicates) produce no gap there.
  {
    const auto gaps = find_azimuth_gaps(points_at_degrees({0.0, 5.0, 10.0, 20.0}));
    // Gaps: 20 -> 0+360 = 340 degrees; the 10 -> 20 step equals the threshold
    // and is not reported because the comparison is strictly greater.
    ASSERT_EQ(gaps.size(), 1U);
    EXPECT_NEAR(gaps[0].start_deg, 20.0, 1e-9);
    EXPECT_NEAR(gaps[0].end_deg, 0.0, 1e-9);
    EXPECT_NEAR(gaps[0].width_deg, 340.0, 1e-9);
  }
  {
    const auto gaps = find_azimuth_gaps(points_at_degrees({0.0, 0.0, 30.0, 30.0}));
    ASSERT_EQ(gaps.size(), 2U);  // duplicate echoes collapse into zero-width steps
    EXPECT_NEAR(gaps[0].start_deg, 0.0, 1e-9);
    EXPECT_NEAR(gaps[0].end_deg, 30.0, 1e-9);
    EXPECT_NEAR(gaps[0].width_deg, 30.0, 1e-9);
    EXPECT_NEAR(gaps[1].start_deg, 30.0, 1e-9);
    EXPECT_NEAR(gaps[1].end_deg, 0.0, 1e-9);
    EXPECT_NEAR(gaps[1].width_deg, 330.0, 1e-9);
  }
}

}  // namespace
