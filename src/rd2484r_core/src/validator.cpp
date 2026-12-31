#include "rd2484r_core/validator.hpp"

#include <algorithm>
#include <cmath>
#include <limits>

#include "rd2484r_core/coordinate.hpp"

namespace rd2484r
{
namespace
{

constexpr std::size_t kMaxReportedErrors = 16;

void add_capped(ValidationReport & report, std::string message)
{
  if (report.errors.size() < kMaxReportedErrors) {
    report.add_error(std::move(message));
  } else if (report.errors.size() == kMaxReportedErrors) {
    report.add_error("further validation errors omitted");
  }
}

}  // namespace

RadarFrameValidator::RadarFrameValidator(ValidationConfig config)
: config_(config)
{
}

ValidationReport RadarFrameValidator::validate(const RadarFrame & frame) const
{
  ValidationReport report;
  if (frame.points.size() > config_.max_points_per_frame) {
    add_capped(
      report, "frame has " + std::to_string(frame.points.size()) +
      " points, limit is " + std::to_string(config_.max_points_per_frame));
    return report;
  }
  if (frame.points.empty()) {
    report.warnings.push_back("valid frame contains zero detections");
    return report;
  }
  for (std::size_t i = 0; i < frame.points.size(); ++i) {
    const RadarPoint & point = frame.points[i];
    const std::string prefix = "point " + std::to_string(i) + ": ";
    if (!std::isfinite(point.range_m)) {
      add_capped(report, prefix + "range is not finite");
      continue;
    }
    if (!(point.range_m > config_.min_range_m) || point.range_m > config_.max_range_m
      || !std::isfinite(point.range_m))
    {
      add_capped(
        report, prefix + "range " + std::to_string(point.range_m) +
        " m outside (" + std::to_string(config_.min_range_m) + ", " +
        std::to_string(config_.max_range_m) + "] m");
    }
    if (!std::isfinite(point.azimuth_rad) || point.azimuth_rad < -kPi - 1e-6 ||
      point.azimuth_rad >= kPi + 1e-6)
    {
      add_capped(report, prefix + "azimuth is not finite in [-pi, pi)");
    }
    if (!std::isfinite(point.elevation_rad) ||
      point.elevation_rad < config_.min_elevation_rad - 1e-6 ||
      point.elevation_rad > config_.max_elevation_rad + 1e-6)
    {
      add_capped(
        report, prefix + "elevation " + std::to_string(point.elevation_rad) +
        " rad outside configured range");
    }
    if (point.has_cartesian) {
      if (!std::isfinite(point.x_m) || !std::isfinite(point.y_m) || !std::isfinite(point.z_m)) {
        add_capped(report, prefix + "Cartesian coordinate is not finite");
      } else if (std::isfinite(point.range_m) && std::isfinite(point.elevation_rad) &&
        std::isfinite(point.azimuth_rad))
      {
        const Cartesian expected = spherical_to_flu(
          point.range_m, point.elevation_rad, point.azimuth_rad);
        const double dx = point.x_m - expected.x;
        const double dy = point.y_m - expected.y;
        const double dz = point.z_m - expected.z;
        const double error = std::sqrt(dx * dx + dy * dy + dz * dz);
        const double tolerance = 2e-4 * std::max(1.0, point.range_m);
        if (error > tolerance) {
          add_capped(
            report, prefix + "Cartesian xyz inconsistent with spherical geometry (error " +
            std::to_string(error) + " m)");
        }
      }
    }
    if (point.has_confidence &&
      (!std::isfinite(point.confidence) || point.confidence < 0.0 || point.confidence > 1.0))
    {
      add_capped(report, prefix + "confidence present but outside [0, 1]");
    }
    if (!point.has_confidence && std::isfinite(point.confidence)) {
      add_capped(report, prefix + "has_confidence=false but confidence is finite");
    }
    if (point.has_intensity && !std::isfinite(point.intensity)) {
      add_capped(report, prefix + "has_intensity=true but intensity is not finite");
    }
    if (point.has_secondary_metric && !std::isfinite(point.secondary_metric)) {
      add_capped(report, prefix + "has_secondary_metric=true but value is not finite");
    }
    if (static_cast<std::uint8_t>(point.label) > static_cast<std::uint8_t>(Label::Obstacle)) {
      add_capped(report, prefix + "label value is outside the supported enum");
    }
  }
  return report;
}

SequenceUpdate SequenceTracker::update(std::uint16_t seq)
{
  SequenceUpdate update;
  if (!has_prev_) {
    has_prev_ = true;
    prev_ = seq;
    update.first = true;
    return update;
  }
  const std::uint32_t delta =
    (static_cast<std::uint32_t>(seq) - static_cast<std::uint32_t>(prev_)) & 0xFFFFU;
  if (delta == 0U) {
    update.duplicate = true;
    return update;
  }
  const std::uint32_t missing = delta - 1U;
  if (missing > kMaxReasonableGap) {
    update.discontinuity = true;
  } else {
    update.missing = missing;
  }
  prev_ = seq;
  return update;
}

TimestampUpdate SourceTimestampTracker::update(std::uint32_t timestamp_us)
{
  TimestampUpdate update;
  if (!has_prev_) {
    has_prev_ = true;
    prev_ = timestamp_us;
    update.first = true;
    return update;
  }
  const std::int64_t raw_delta =
    static_cast<std::int64_t>(timestamp_us) - static_cast<std::int64_t>(prev_);
  const std::int64_t two32 = static_cast<std::int64_t>(1) << 32;
  const std::int64_t half32 = static_cast<std::int64_t>(1) << 31;
  std::int64_t delta_us = raw_delta;
  if (raw_delta < -half32) {
    delta_us = raw_delta + two32;
    update.wrapped = true;
  } else if (raw_delta > half32) {
    delta_us = raw_delta - two32;
    update.wrapped = true;
  }
  update.delta_s = static_cast<double>(delta_us) / 1e6;
  if (delta_us <= 0) {
    update.suspicious = true;
    update.warning = "radar timestamp stalled or went backwards (delta " +
      std::to_string(update.delta_s) + " s)";
  } else if (update.delta_s > max_forward_gap_s_) {
    update.suspicious = true;
    update.warning = "radar timestamp jump " + std::to_string(update.delta_s) +
      " s exceeds " + std::to_string(max_forward_gap_s_) + " s";
  }
  prev_ = timestamp_us;
  return update;
}

}  // namespace rd2484r
