#pragma once

#include <cstdint>
#include <vector>

#include "rd2484r_core/types.hpp"

namespace rd2484r
{

struct Cartesian
{
  double x{0.0};
  double y{0.0};
  double z{0.0};
};

// Normalise an angle in radians to [-pi, pi).
double normalize_azimuth_rad(double azimuth_rad);

// Convert an arbitrary radian angle to [0, 2*pi).
double azimuth_to_0_2pi(double azimuth_rad);

// Spherical -> sensor FLU (+x forward, +y left, +z up).
// azimuth is CCW from +x; elevation is from the horizontal plane.
Cartesian spherical_to_flu(double range_m, double elevation_rad, double azimuth_rad);

// Recompute Cartesian coordinates after adding a mounting offset to azimuth.
void apply_azimuth_offset(RadarPoint & point, double offset_rad);

// One-degree angular coverage: count bins in [0, 2*pi) hit by at least one
// finite-azimuth detection.  bin_count must be > 0.
std::uint32_t count_observed_azimuth_bins(
  const std::vector<RadarPoint> & points, std::uint32_t bin_count = 360);

struct AzimuthGap
{
  // Degrees in [0, 360). The gap opens at start_deg and runs CCW to end_deg;
  // a wrap-around gap has end_deg < start_deg and width_deg reflects wrapping.
  double start_deg{0.0};
  double end_deg{360.0};
  double width_deg{360.0};
};

// Find angular intervals with no detection using a nearest-echo gap test.
// Example: echoes at 59 deg and 298 deg leave a 121 deg gap across 0 deg.
// gap_threshold_deg is clamped to [0, 360].
// If there are no points, one 360 deg gap is returned.
std::vector<AzimuthGap> find_azimuth_gaps(
  const std::vector<RadarPoint> & points, double gap_threshold_deg = 10.0);

}  // namespace rd2484r
