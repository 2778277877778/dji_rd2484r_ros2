#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "rd2484r_core/types.hpp"

namespace rd2484r
{

struct ValidationConfig
{
  // 0x00F0 range is a u16 in millimetres.  The encoding wraps at 65.536 m and
  // the wrap resolution is unresolved upstream, so the default ceiling is
  // 65.535 m.  A wider value never makes an ambiguous echo unambiguous.
  double max_range_m{65.535};
  double min_range_m{0.0};  // must be strictly greater than this value
  double min_elevation_rad{-kPi / 2.0};
  double max_elevation_rad{kPi / 2.0};
  std::size_t max_points_per_frame{8192};
};

struct ValidationReport
{
  bool ok{true};
  std::vector<std::string> errors;
  std::vector<std::string> warnings;

  void add_error(std::string text)
  {
    errors.push_back(std::move(text));
    ok = false;
  }
};

class RadarFrameValidator
{
public:
  explicit RadarFrameValidator(ValidationConfig config = {});
  ValidationReport validate(const RadarFrame & frame) const;
  const ValidationConfig & config() const { return config_; }

private:
  ValidationConfig config_;
};

struct SequenceUpdate
{
  std::uint32_t missing{0};
  bool duplicate{false};
  bool discontinuity{false};
  bool first{false};
};

// Tracks the 16-bit 0x00F0 frame sequence counter.  Gaps are reported modulo
// 65536; jumps larger than kMaxReasonableGap are treated as a resync rather
// than inventing tens of thousands of lost frames.
class SequenceTracker
{
public:
  static constexpr std::uint32_t kMaxReasonableGap = 1000;
  SequenceUpdate update(std::uint16_t seq);

private:
  bool has_prev_{false};
  std::uint16_t prev_{0};
};

struct TimestampUpdate
{
  bool first{false};
  bool wrapped{false};
  bool suspicious{false};
  double delta_s{0.0};
  std::string warning;
};

// Tracks the 32-bit radar-local microsecond counter (header timestamp B).
// This detects stalls/jumps/wraps; it is not an absolute ROS time source.
class SourceTimestampTracker
{
public:
  explicit SourceTimestampTracker(double max_forward_gap_s = 5.0)
  : max_forward_gap_s_(max_forward_gap_s) {}
  TimestampUpdate update(std::uint32_t timestamp_us);

private:
  bool has_prev_{false};
  std::uint32_t prev_{0};
  double max_forward_gap_s_{5.0};
};

}  // namespace rd2484r
