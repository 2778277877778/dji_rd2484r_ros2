#pragma once

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "rd2484r_transport/transport_interface.hpp"

namespace rd2484r::transport
{

/// Options for replaying a length-prefixed datagram stream:
/// repeated records of `u32 little-endian payload length` followed by exactly
/// `length` payload bytes (length 1..65535).
struct OfflineTransportOptions
{
  /// Path of the length-prefixed capture file.
  std::string path;
  /// Playback rate in Hz. Values <= 0 (or non-finite) disable pacing and
  /// poll() then returns at most one frame per call.
  double rate_hz{10.0};
  /// Wrap to the first frame at EOF instead of finishing.
  bool loop{true};
};

/// Deterministic file replay transport.
///
/// Pacing uses std::chrono::steady_clock:
///   * the first paced poll() makes the first frame due immediately,
///   * every following frame becomes due one period (1 / rate_hz) later,
///   * poll(timeout) sleeps at most `timeout` or until the next frame is due,
///   * all frames that are due when poll() returns are returned in order
///     (paced catch-up is bounded per call; the schedule, never a frame, is
///     dropped if the catch-up bound is hit),
///   * when loop=true, reaching EOF wraps index_ back to 0 while the pacing
///     schedule keeps advancing (no burst at the wrap point),
///   * when loop=false and the last frame has been delivered, the same poll
///     reports finished=true and connected=false; later polls keep reporting
///     finished=true with no datagrams.
///
/// open() never throws. It rejects missing/empty files, truncated length
/// prefixes or payloads, zero-length datagrams, and datagram lengths above
/// 65535 bytes; *error then contains a descriptive message.
class OfflineTransport final : public TransportInterface
{
public:
  static constexpr std::size_t kMaxDatagramBytes = 65535;

  explicit OfflineTransport(OfflineTransportOptions options);
  ~OfflineTransport() override;

  OfflineTransport(const OfflineTransport &) = delete;
  OfflineTransport & operator=(const OfflineTransport &) = delete;

  /// Load and validate the capture file. Never throws.
  bool open(std::string * error) override;

  /// Close the transport and release the loaded frames.
  void close() override;

  /// Non-blocking when timeout <= 0; otherwise waits at most `timeout` or
  /// until the next frame is due.
  PollResult poll(std::chrono::milliseconds timeout) override;

  /// Contains the path, the number of loaded frames, the rate and loop flag.
  std::string description() const override;

  bool is_open() const noexcept { return opened_; }
  bool finished() const noexcept { return finished_; }
  std::size_t frame_count() const noexcept { return frames_.size(); }
  const OfflineTransportOptions & options() const noexcept { return options_; }

private:
  OfflineTransportOptions options_;
  std::vector<std::vector<std::uint8_t>> frames_;
  bool opened_{false};
  bool finished_{false};
  bool pacing_started_{false};
  std::size_t index_{0};
  std::chrono::steady_clock::time_point next_due_{};
  std::chrono::steady_clock::duration interval_{};
};

}  // namespace rd2484r::transport
