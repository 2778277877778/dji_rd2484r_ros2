#pragma once

#include <cstdint>
#include <vector>

#include "rd2484r_core/types.hpp"

namespace rd2484r
{

// Deterministic synthetic scene generator.  Every frame it produces has
// source_kind == Simulation and every point is synthetic.  It is NOT a model
// of RD2484R RF, beamforming, detection probability or measured scan rate.
//
// The scene contains obstacles, wires, ground clutter and a few unclassified
// echoes around the full 360 degrees, plus near/far and positive/negative
// elevation cases.  Default naming: 2484; the scene changes smoothly per seq.
class SampleDataLoader
{
public:
  explicit SampleDataLoader(std::uint32_t seed = 2484);

  // Generate the next full synthetic frame; seq is embedded in source_seq and
  // source timestamps (simulated 10 Hz argument is not asserted as real rate).
  RadarFrame make_frame(std::uint32_t seq) const;

  // Wrap a synthetic frame in a valid, community-format DJI V2 0x00F0 UDP
  // datagram so the simulator/test code can exercise the same parser path as
  // a capture.  The returned datagram still decodes as unclassified; labels
  // exist only in structured simulation frames.
  Result<std::vector<std::uint8_t>> make_raw_datagram(const RadarFrame & frame) const;

  std::uint32_t seed() const { return seed_; }

private:
  std::uint32_t seed_{2484};
};

}  // namespace rd2484r
