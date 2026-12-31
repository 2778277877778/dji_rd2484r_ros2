#pragma once

#include <chrono>
#include <memory>
#include <string>

#include "rd2484r_transport/transport_interface.hpp"

namespace rd2484r::transport
{

/// Options for the read-only hardware ingress.
struct HardwareTransportOptions
{
  enum Mode { Udp40204, T40RBridge };

  /// Udp40204 = passive UDP listener, T40RBridge = TCP client of the T40R bridge.
  Mode mode{Udp40204};
  /// Local IPv4 address for the passive UDP listener ("0.0.0.0" = all interfaces).
  std::string udp_bind_address{"0.0.0.0"};
  /// Local UDP port of the passive listener.
  int udp_port{40204};
  /// Host of the upstream qiaoen_python/RD2484R T40R bridge (TCP).
  std::string bridge_host{"192.168.9.1"};
  /// TCP port of the T40R bridge.
  int bridge_port{46000};
  /// Initial reconnect delay in milliseconds for the bridge (grows exponentially
  /// up to 30 s after consecutive failures and resets after a successful connect).
  int reconnect_interval_ms{1000};
};

/// EXPERIMENTAL / UNVERIFIED-ON-HARDWARE read-only hardware ingress.
///
/// Udp40204 (passive listener):
///   * Creates a non-blocking UDP socket with SO_REUSEADDR, binds it to
///     udp_bind_address:udp_port and drains available datagrams with recvfrom().
///   * NOTHING is ever transmitted on this socket.
///   * connected=true after a successful bind; socket errors are reported through
///     PollResult::message with connected=false.
///
/// T40RBridge (TCP client, keepalive only):
///   * Non-blocking TCP connect to bridge_host:bridge_port. On disconnect, EOF,
///     connect failure or socket error the transport closes the socket and
///     reconnects with exponential backoff; poll() never blocks longer than its
///     timeout argument.
///   * Received bytes are parsed with rd2484r::T40RStreamParser. Only RADAR_UDP
///     (type 0x20) payloads tagged with source port 40204 are emitted, extracted
///     with rd2484r::extract_radar_udp_40204(). Every other T40R frame type is
///     ignored.
///   * The ONLY bytes this transport ever transmits are T40R HEARTBEAT frames
///     (type 0x02), built with rd2484r::build_t40r_heartbeat(uptime_ms, seq) and
///     sent once per second while the TCP connection is established, to keep the
///     upstream bridge connection alive. The first HEARTBEAT is sent right after
///     a connection is established and further heartbeats follow at 1 s intervals.
///   * It NEVER builds or sends Command/CMD (0x40), CAN (0x10), RPM or any other
///     control/configuration frame, and it never writes radar data upstream.
///
/// On platforms without POSIX sockets (_WIN32) open() fails with the error
/// "hardware transport requires Linux/POSIX" and poll() reports the same message
/// with connected=false. open()/poll() never throw.
///
/// Single-threaded: open(), poll(), close() and send_heartbeat() must be called
/// from the same thread. UNVERIFIED against real radar or bridge hardware.
class HardwareTransport final : public TransportInterface
{
public:
  explicit HardwareTransport(HardwareTransportOptions options);
  ~HardwareTransport() override;

  HardwareTransport(const HardwareTransport &) = delete;
  HardwareTransport & operator=(const HardwareTransport &) = delete;

  bool open(std::string * error) override;
  void close() override;
  PollResult poll(std::chrono::milliseconds timeout) override;
  std::string description() const override;

  /// T40RBridge only: queue and try to send one T40R HEARTBEAT immediately when
  /// connected. No-op for Udp40204 (passive listener, never sends) or when the
  /// bridge socket is not connected. This is the same keepalive frame poll()
  /// sends once per second; nothing else is ever transmitted.
  void send_heartbeat() override;

  const HardwareTransportOptions & options() const noexcept { return options_; }
  bool is_open() const noexcept;

private:
  struct Impl;
  HardwareTransportOptions options_;
  std::unique_ptr<Impl> impl_;
};

}  // namespace rd2484r::transport
