#pragma once

#include <chrono>
#include <string>
#include <vector>

#include "rd2484r_core/types.hpp"

namespace rd2484r::transport
{

/// Result of a single TransportInterface::poll() call.
struct PollResult
{
  /// Raw datagrams/payloads that became available during this poll.
  std::vector<rd2484r::RawDatagram> datagrams;
  /// Whether the transport currently has a usable link/source.
  bool connected{false};
  /// True once a finite source (offline file with loop=false) reached EOF.
  bool finished{false};
  /// Human readable state or error text (reason when disconnected).
  std::string message;
};

/// Abstract datagram source feeding the RD2484R driver.
///
/// Implementations are single-threaded: open(), close() and poll() must be
/// called from the same thread. open() reports failures through its return
/// value and *error instead of throwing; poll() reports link errors through
/// PollResult::connected / PollResult::message and never blocks longer than
/// the requested timeout.
class TransportInterface
{
public:
  virtual ~TransportInterface() = default;

  /// Prepare the transport. Returns false and fills *error (when non-null) on failure.
  virtual bool open(std::string * error) = 0;

  /// Release all resources. Safe to call more than once and on a closed transport.
  virtual void close() = 0;

  /// Wait at most `timeout` for due datagrams. A zero or negative timeout
  /// performs a non-blocking poll.
  virtual PollResult poll(std::chrono::milliseconds timeout) = 0;

  /// Human readable description of the configured source.
  virtual std::string description() const = 0;

  /// Optional keepalive hook. The default implementation does nothing.
  /// HardwareTransport uses it to send one T40R HEARTBEAT when connected in
  /// bridge mode; passive transports never transmit anything.
  virtual void send_heartbeat() {}
};

}  // namespace rd2484r::transport
