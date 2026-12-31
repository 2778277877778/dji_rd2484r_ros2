#include "rd2484r_core/simulator.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>

#include "rd2484r_core/blackbox_0x00f0.hpp"
#include "rd2484r_core/coordinate.hpp"
#include "rd2484r_core/dji_v2.hpp"

namespace rd2484r
{
namespace
{

class Lcg
{
public:
  explicit Lcg(std::uint32_t seed) : state_(seed == 0U ? 0x6D2B79F5U : seed) {}
  std::uint32_t next_u32()
  {
    state_ = state_ * 1664525U + 1013904223U;
    return state_;
  }
  double uniform()
  {
    return static_cast<double>(next_u32() >> 8U) / 16777216.0;
  }

private:
  std::uint32_t state_;
};

std::uint16_t clamp_u16(double value)
{
  if (!(value > 0.0)) {
    return 0U;
  }
  if (value >= 65535.0) {
    return 65535U;
  }
  return static_cast<std::uint16_t>(std::llround(value));
}

void add_point(
  RadarFrame & frame, Label label, bool label_known, double azimuth_deg, double range_m,
  double elevation_rad, double confidence, bool has_confidence, double intensity,
  bool has_intensity, double secondary, bool has_secondary, std::uint16_t source_id)
{
  RadarPoint point;
  point.azimuth_rad = normalize_azimuth_rad(azimuth_deg * kPi / 180.0);
  point.elevation_rad = elevation_rad;
  point.range_m = range_m;
  const Cartesian xyz = spherical_to_flu(range_m, elevation_rad, point.azimuth_rad);
  point.x_m = xyz.x;
  point.y_m = xyz.y;
  point.z_m = xyz.z;
  point.has_cartesian = true;
  point.label = label;
  point.label_known = label_known;
  point.confidence = has_confidence ? confidence : kNaN;
  point.has_confidence = has_confidence;
  point.intensity = has_intensity ? intensity : kNaN;
  point.has_intensity = has_intensity;
  point.secondary_metric = has_secondary ? secondary : kNaN;
  point.has_secondary_metric = has_secondary;
  point.subtype = 0;  // synthetic structured data has no DJI subtype
  point.source_id = source_id;
  // Synthetic within-frame microsecond offset (u16 domain), monotonic in azimuth.
  point.source_time_us = static_cast<std::uint32_t>(
    std::floor(azimuth_to_0_2pi(point.azimuth_rad) / kTwoPi * 60000.0)) & 0xFFFFU;
  point.has_source_time = true;
  frame.points.push_back(point);
}

}  // namespace

SampleDataLoader::SampleDataLoader(std::uint32_t seed)
: seed_(seed)
{
}

RadarFrame SampleDataLoader::make_frame(std::uint32_t seq) const
{
  RadarFrame frame;
  frame.source_kind = SourceKind::Simulation;
  frame.source_seq = seq;
  frame.timestamp_a_us = (seq * 100000U + 1234U) & 0xFFFFFFFFU;  // synthetic 10 Hz tick
  frame.timestamp_b_us = (frame.timestamp_a_us + 2000U) & 0xFFFFFFFFU;
  frame.has_header_timestamps = true;
  frame.ring_head = 1;
  frame.batch_count = 1;
  frame.points.reserve(444);

  const std::uint32_t mixed_seed =
    seed_ * 2654435761U ^ static_cast<std::uint32_t>(seq + 1U) * 2246822519U ^ 0x9E3779B9U;
  Lcg rng(mixed_seed);
  const double phase = static_cast<double>(seq) * 0.045;

  // Ground ring: one synthetic echo per 1-degree bin, full 360 degrees.
  // This deliberately tests complete-circle rendering and coverage accounting.
  for (int deg = 0; deg < 360; ++deg) {
    const double az = static_cast<double>(deg) + 0.5 + (rng.uniform() - 0.5) * 0.4;
    const double rad = static_cast<double>(deg) * kPi / 180.0;
    const double range = 3.0 + 0.7 * std::sin(3.0 * rad + phase) +
      0.1 * std::sin(7.0 * rad - 2.0 * phase) + 0.15 * rng.uniform();
    const double elevation = -0.28 + 0.12 * std::sin(2.0 * rad + phase) +
      0.06 * rng.uniform();
    add_point(
      frame, Label::Ground, true, az, range, elevation,
      0.55 + 0.40 * rng.uniform(), true, 40.0 + 180.0 * rng.uniform(), true,
      10.0 + 40.0 * rng.uniform(), true, 0);
  }

  // Six synthetic obstacle clusters around the full circle.
  for (int cluster = 0; cluster < 6; ++cluster) {
    const double center = 25.0 + static_cast<double>(cluster) * 60.0 +
      4.0 * std::sin(phase + static_cast<double>(cluster) * 0.9);
    const double base_range = 10.5 + 3.0 * std::sin(phase * 0.7 + cluster * 1.3);
    for (int k = 0; k < 8; ++k) {
      const double az = center + (rng.uniform() - 0.5) * 6.0;
      const double range = std::max(2.0, base_range + (rng.uniform() - 0.5) * 1.4);
      const double elevation = -0.16 + 0.36 * rng.uniform();
      add_point(
        frame, Label::Obstacle, true, az, range, elevation,
        0.72 + 0.25 * rng.uniform(), true, 250.0 + 550.0 * rng.uniform(), true,
        40.0 + 80.0 * rng.uniform(), true, static_cast<std::uint16_t>(100 + cluster));
    }
  }

  // Two synthetic thin wire arcs with positive elevation.
  const double wire_centers[2] = {70.0 + 3.0 * std::sin(phase), 250.0 + 3.0 * std::sin(phase)};
  for (int w = 0; w < 2; ++w) {
    for (int k = 0; k < 12; ++k) {
      const double t = static_cast<double>(k) / 11.0 - 0.5;
      const double az = wire_centers[w] + t * 28.0 + (rng.uniform() - 0.5) * 0.6;
      const double range = 7.2 + 1.4 * static_cast<double>(w) + t * 1.2 +
        (rng.uniform() - 0.5) * 0.2;
      const double elevation = 0.08 + 0.24 * rng.uniform();
      add_point(
        frame, Label::Wire, true, az, range, elevation,
        0.60 + 0.30 * rng.uniform(), true, 180.0 + 300.0 * rng.uniform(), true,
        20.0 + 60.0 * rng.uniform(), true, static_cast<std::uint16_t>(200 + w));
    }
  }

  // A few deliberately unclassified echoes with no confidence/intensity at all.
  for (int k = 0; k < 4; ++k) {
    const double az = 20.0 + static_cast<double>(k) * 90.0 + 8.0 * std::sin(phase);
    const double range = 5.0 + static_cast<double>(k) * 0.9;
    const double elevation = 0.10 + 0.08 * static_cast<double>(k);
    add_point(
      frame, Label::Unclassified, false, az, range, elevation,
      kNaN, false, kNaN, false, kNaN, false, 0);
  }
  return frame;
}

Result<std::vector<std::uint8_t>> SampleDataLoader::make_raw_datagram(const RadarFrame & frame) const
{
  std::vector<RawBlackboxRecord> records;
  records.reserve(frame.points.size());
  for (const auto & point : frame.points) {
    RawBlackboxRecord rec;
    const double az02 = azimuth_to_0_2pi(point.azimuth_rad);
    rec.azimuth_mrad = static_cast<std::uint16_t>(
      std::min<std::uint32_t>(6283U, static_cast<std::uint32_t>(std::llround(az02 * 1000.0))));
    rec.elevation_unwrapped_mrad = clamp_u16(
      (point.elevation_rad + kStoredElevationOffsetRad) * 1000.0);
    rec.range_mm = clamp_u16(point.range_m * 1000.0);
    rec.c3 = clamp_u16(point.has_intensity ? point.intensity : 0.0);
    rec.c4 = clamp_u16(point.has_secondary_metric ? point.secondary_metric : 0.0);
    rec.c5 = static_cast<std::uint16_t>(point.has_source_time ? (point.source_time_us & 0xFFFFU) : 0U);
    records.push_back(rec);
  }
  auto inner = build_blackbox_payload(
    static_cast<std::uint16_t>(frame.source_seq & 0xFFFFU), frame.timestamp_a_us,
    frame.timestamp_b_us, records, 1, 0);
  if (!inner.ok()) {
    return Result<std::vector<std::uint8_t>>::failure(inner.error);
  }
  return build_dji_v2_frame(kMsgBlackboxV2, frame.source_seq, inner->data(), inner->size());
}

}  // namespace rd2484r
