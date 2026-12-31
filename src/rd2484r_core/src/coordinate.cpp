#include "rd2484r_core/coordinate.hpp"

#include <algorithm>
#include <cmath>

namespace rd2484r
{

double normalize_azimuth_rad(double azimuth_rad)
{
  if (!std::isfinite(azimuth_rad)) {
    return kNaN;
  }
  double wrapped = std::fmod(azimuth_rad + kPi, kTwoPi);
  if (wrapped < 0.0) {
    wrapped += kTwoPi;
  }
  return wrapped - kPi;
}

double azimuth_to_0_2pi(double azimuth_rad)
{
  if (!std::isfinite(azimuth_rad)) {
    return kNaN;
  }
  double wrapped = std::fmod(azimuth_rad, kTwoPi);
  if (wrapped < 0.0) {
    wrapped += kTwoPi;
  }
  return wrapped;
}

Cartesian spherical_to_flu(double range_m, double elevation_rad, double azimuth_rad)
{
  const double horizontal = range_m * std::cos(elevation_rad);
  return Cartesian{
    horizontal * std::cos(azimuth_rad),
    horizontal * std::sin(azimuth_rad),
    range_m * std::sin(elevation_rad)};
}

void apply_azimuth_offset(RadarPoint & point, double offset_rad)
{
  if (!std::isfinite(point.azimuth_rad) || !std::isfinite(offset_rad)) {
    return;
  }
  point.azimuth_rad = normalize_azimuth_rad(point.azimuth_rad + offset_rad);
  if (point.has_cartesian && std::isfinite(point.range_m) && std::isfinite(point.elevation_rad)) {
    const Cartesian xyz = spherical_to_flu(point.range_m, point.elevation_rad, point.azimuth_rad);
    point.x_m = xyz.x;
    point.y_m = xyz.y;
    point.z_m = xyz.z;
  }
}

std::uint32_t count_observed_azimuth_bins(
  const std::vector<RadarPoint> & points, std::uint32_t bin_count)
{
  if (bin_count == 0) {
    return 0;
  }
  std::vector<std::uint8_t> seen(bin_count, 0);
  std::uint32_t count = 0;
  for (const auto & point : points) {
    if (!std::isfinite(point.azimuth_rad)) {
      continue;
    }
    const double az = azimuth_to_0_2pi(point.azimuth_rad);
    auto bin = static_cast<std::uint32_t>(std::floor(az / kTwoPi * static_cast<double>(bin_count)));
    if (bin >= bin_count) {
      bin = bin_count - 1;
    }
    if (!seen[bin]) {
      seen[bin] = 1;
      ++count;
    }
  }
  return count;
}

std::vector<AzimuthGap> find_azimuth_gaps(
  const std::vector<RadarPoint> & points, double gap_threshold_deg)
{
  std::vector<double> azimuths_deg;
  azimuths_deg.reserve(points.size());
  for (const auto & point : points) {
    if (!std::isfinite(point.azimuth_rad)) {
      continue;
    }
    azimuths_deg.push_back(azimuth_to_0_2pi(point.azimuth_rad) * 180.0 / kPi);
  }
  if (azimuths_deg.empty()) {
    return {AzimuthGap{0.0, 0.0, 360.0}};
  }
  std::sort(azimuths_deg.begin(), azimuths_deg.end());
  const double threshold = std::max(0.0, std::min(gap_threshold_deg, 360.0));
  std::vector<AzimuthGap> gaps;
  for (std::size_t i = 0; i < azimuths_deg.size(); ++i) {
    const double start = azimuths_deg[i];
    const double raw_end = (i + 1 < azimuths_deg.size()) ? azimuths_deg[i + 1] : azimuths_deg[0] + 360.0;
    const double width = raw_end - start;
    if (width > threshold + 1e-9) {
      gaps.push_back(AzimuthGap{start, std::fmod(raw_end, 360.0), width});
    }
  }
  return gaps;
}

}  // namespace rd2484r
