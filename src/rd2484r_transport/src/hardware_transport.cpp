#include "rd2484r_transport/hardware_transport.hpp"

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cstdint>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

#include "rd2484r_core/t40r_bridge.hpp"

#ifndef _WIN32
#include <arpa/inet.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <unistd.h>
#if !defined(MSG_NOSIGNAL)
#define MSG_NOSIGNAL 0
#endif
#endif

namespace rd2484r::transport
{
#ifndef _WIN32

namespace
{

using Clock = std::chrono::steady_clock;
using Ms = std::chrono::milliseconds;

constexpr int kMaxReconnectBackoffMs = 30000;
constexpr int kMaxPollWaitMs = 60000;      // upper bound for a single ::poll() wait
constexpr int kMaxConnectWaitMs = 1000;    // upper bound for waiting on a pending connect
constexpr std::size_t kMaxDatagramsPerPoll = 1024;
constexpr std::size_t kMaxRecvReadsPerPoll = 64;
constexpr auto kHeartbeatInterval = std::chrono::seconds(1);

std::uint64_t steady_now_ns(Clock::time_point tp)
{
  return static_cast<std::uint64_t>(
    std::chrono::duration_cast<std::chrono::nanoseconds>(tp.time_since_epoch()).count());
}

std::string errno_text(int err)
{
  return std::generic_category().message(err);
}

// Convert a time until a deadline to whole milliseconds, rounded up and clamped.
int ceil_ms(Clock::duration duration)
{
  if (duration <= Clock::duration::zero()) {
    return 0;
  }
  const auto ns = std::chrono::duration_cast<std::chrono::nanoseconds>(duration).count();
  auto ms = (ns + 999999) / 1000000;
  if (ms > kMaxPollWaitMs) {
    ms = kMaxPollWaitMs;
  }
  return static_cast<int>(ms);
}

int clamp_timeout_ms(Ms timeout)
{
  if (timeout.count() <= 0) {
    return 0;
  }
  if (timeout.count() > kMaxPollWaitMs) {
    return kMaxPollWaitMs;
  }
  return static_cast<int>(timeout.count());
}

}  // namespace

// ---------------------------------------------------------------------------
// POSIX implementation.
//
// READ-ONLY GUARANTEE: the only bytes this class ever transmits are T40R
// HEARTBEAT frames built by rd2484r::build_t40r_heartbeat() (type 0x02) in
// maybe_heartbeat(). There is no code path that builds or sends T40R Command
// (0x40), CAN (0x10), RPM or any other control frame, and Udp40204 mode never
// calls send()/sendto() at all.
// ---------------------------------------------------------------------------
struct HardwareTransport::Impl
{
  explicit Impl(HardwareTransportOptions opts)
  : options(std::move(opts))
  {
  }

  HardwareTransportOptions options;
  bool is_open{false};
  std::string open_error;

  // ---- Udp40204 (passive listener) ----
  int udp_fd{-1};
  std::string udp_message;

  // ---- T40RBridge (TCP client, HEARTBEAT keepalive only) ----
  int bridge_fd{-1};
  bool bridge_connecting{false};
  bool bridge_connected{false};
  bool bridge_retry_pending{false};
  Clock::time_point next_connect_attempt{};
  int reconnect_backoff_ms{1000};
  std::string bridge_message;
  rd2484r::T40RStreamParser parser;
  std::vector<std::uint8_t> tx_pending;  // pending HEARTBEAT bytes only
  std::size_t tx_offset{0};
  Clock::time_point last_heartbeat{};
  std::uint32_t heartbeat_seq{0};
  Clock::time_point opened_at{};

  // -------------------------------------------------------------------------
  // Shared
  // -------------------------------------------------------------------------
  bool open(std::string * error)
  {
    close();
    bool ok = false;
    if (options.mode == HardwareTransportOptions::Udp40204) {
      ok = open_udp(error);
    } else if (options.mode == HardwareTransportOptions::T40RBridge) {
      ok = open_bridge(error);
    } else {
      if (error != nullptr) {
        *error = "unknown hardware transport mode";
      }
    }
    is_open = ok;
    if (!ok) {
      if (error != nullptr) {
        open_error = *error;
      } else {
        open_error = (options.mode == HardwareTransportOptions::T40RBridge)
          ? bridge_message : udp_message;
      }
    }
    return ok;
  }

  void close()
  {
    if (udp_fd >= 0) {
      ::close(udp_fd);
      udp_fd = -1;
    }
    close_bridge_socket();
    is_open = false;
    open_error.clear();
    udp_message.clear();
    bridge_message.clear();
    bridge_retry_pending = false;
    next_connect_attempt = Clock::time_point{};
    last_heartbeat = Clock::time_point{};
    opened_at = Clock::time_point{};
  }

  PollResult poll(std::chrono::milliseconds timeout)
  {
    if (!is_open) {
      PollResult result;
      result.connected = false;
      result.finished = false;
      result.message = open_error.empty()
        ? std::string("hardware transport is not open") : open_error;
      return result;
    }
    if (options.mode == HardwareTransportOptions::Udp40204) {
      return poll_udp(timeout);
    }
    return poll_bridge(timeout);
  }

  std::string description() const
  {
    if (options.mode == HardwareTransportOptions::Udp40204) {
      return "hardware_udp: passive UDP listener on " + udp_endpoint_text() +
             " (read-only, nothing transmitted)";
    }
    return "hardware_bridge: T40R TCP client of " + options.bridge_host + ":" +
           std::to_string(options.bridge_port) +
           " (read-only, T40R HEARTBEAT keepalive only)";
  }

  void send_heartbeat()
  {
    if (!is_open) {
      return;
    }
    if (options.mode != HardwareTransportOptions::T40RBridge) {
      return;  // Udp40204 is a passive listener and never transmits anything
    }
    send_heartbeat_bridge();
  }

  // -------------------------------------------------------------------------
  // Udp40204
  // -------------------------------------------------------------------------
  std::string udp_endpoint_text() const
  {
    const std::string address = options.udp_bind_address.empty()
      ? std::string("0.0.0.0") : options.udp_bind_address;
    return address + ":" + std::to_string(options.udp_port);
  }

  bool open_udp(std::string * error)
  {
    udp_message.clear();
    if (options.udp_port <= 0 || options.udp_port > 65535) {
      return fail_udp_open(
        "invalid udp_port " + std::to_string(options.udp_port) + " (expected 1..65535)", error);
    }
    in_addr addr{};
    const std::string & bind_address = options.udp_bind_address;
    if (bind_address.empty()) {
      addr.s_addr = htonl(INADDR_ANY);
    } else if (bind_address == "localhost") {
      addr.s_addr = htonl(INADDR_LOOPBACK);
    } else if (::inet_pton(AF_INET, bind_address.c_str(), &addr) != 1) {
      return fail_udp_open(
        "invalid udp_bind_address '" + bind_address +
        "' (expected an IPv4 address such as 0.0.0.0)", error);
    }

    const int fd = ::socket(AF_INET, SOCK_DGRAM, 0);
    if (fd < 0) {
      return fail_udp_open(
        "socket(AF_INET, SOCK_DGRAM) failed: " + errno_text(errno), error);
    }
    const int one = 1;
    if (::setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one)) != 0) {
      const int err = errno;
      ::close(fd);
      return fail_udp_open(
        "setsockopt(SO_REUSEADDR) failed on UDP " + udp_endpoint_text() + ": " +
        errno_text(err), error);
    }
    const int flags = ::fcntl(fd, F_GETFL, 0);
    if (flags < 0 || ::fcntl(fd, F_SETFL, flags | O_NONBLOCK) != 0) {
      const int err = errno;
      ::close(fd);
      return fail_udp_open("fcntl(O_NONBLOCK) failed on UDP socket: " + errno_text(err), error);
    }
    sockaddr_in local{};
    local.sin_family = AF_INET;
    local.sin_port = htons(static_cast<std::uint16_t>(options.udp_port));
    local.sin_addr = addr;
    if (::bind(fd, reinterpret_cast<sockaddr *>(&local), sizeof(local)) != 0) {
      const int err = errno;
      ::close(fd);
      return fail_udp_open(
        "bind UDP " + udp_endpoint_text() + " failed: " + errno_text(err), error);
    }
    udp_fd = fd;
    return true;
  }

  bool fail_udp_open(const std::string & message, std::string * error)
  {
    udp_message = message;
    if (error != nullptr) {
      *error = message;
    }
    return false;
  }

  // Drain every datagram currently queued on the non-blocking UDP socket.
  // Returns false on a fatal socket error (text stored in udp_message).
  bool drain_udp(PollResult & result)
  {
    std::uint8_t buffer[65535];
    for (std::size_t i = 0; i < kMaxDatagramsPerPoll; ++i) {
      sockaddr_in from{};
      socklen_t from_len = sizeof(from);
      const ssize_t n = ::recvfrom(
        udp_fd, buffer, sizeof(buffer), 0, reinterpret_cast<sockaddr *>(&from), &from_len);
      if (n >= 0) {
        rd2484r::RawDatagram datagram;
        datagram.bytes.assign(buffer, buffer + static_cast<std::size_t>(n));
        datagram.receive_time_ns = steady_now_ns(Clock::now());
        result.datagrams.push_back(std::move(datagram));
        continue;
      }
      const int err = errno;
      if (err == EINTR) {
        continue;
      }
      if (err == EAGAIN || err == EWOULDBLOCK) {
        return true;
      }
      udp_message = "recvfrom on UDP " + udp_endpoint_text() + " failed: " + errno_text(err);
      return false;
    }
    return true;  // per-poll bound reached; further datagrams remain queued in the socket
  }

  PollResult poll_udp(std::chrono::milliseconds timeout)
  {
    PollResult result;
    if (udp_fd < 0) {
      result.connected = false;
      result.finished = false;
      result.message = udp_message.empty()
        ? std::string("hardware UDP transport is not open") : udp_message;
      return result;
    }
    if (timeout.count() < 0) {
      timeout = Ms(0);
    }

    if (!drain_udp(result)) {
      // Passive socket error: report it, keep the bound socket for the next poll.
      result.connected = false;
      result.finished = false;
      result.message = udp_message;
      return result;
    }
    if (result.datagrams.empty() && timeout.count() > 0) {
      pollfd pfd{};
      pfd.fd = udp_fd;
      pfd.events = POLLIN;
      pfd.revents = 0;
      int rc = 0;
      do {
        rc = ::poll(&pfd, 1, clamp_timeout_ms(timeout));
      } while (rc < 0 && errno == EINTR);
      if (rc < 0) {
        const std::string message = "poll on UDP " + udp_endpoint_text() + " failed: " +
          errno_text(errno);
        udp_message = message;
        result.connected = false;
        result.finished = false;
        result.message = message;
        return result;
      }
      if (rc > 0) {
        // POLLIN, or an error/hangup condition: recvfrom() reports what happened.
        if (!drain_udp(result)) {
          result.connected = false;
          result.finished = false;
          result.message = udp_message;
          return result;
        }
      }
    }

    result.connected = true;
    result.finished = false;
    result.message = "UDP " + udp_endpoint_text() +
      " listening (passive read-only, nothing transmitted)";
    return result;
  }

  // -------------------------------------------------------------------------
  // T40RBridge
  // -------------------------------------------------------------------------
  int base_backoff_ms() const
  {
    return std::max(1, options.reconnect_interval_ms);
  }

  std::string bridge_healthy_message() const
  {
    return "T40R bridge " + options.bridge_host + ":" + std::to_string(options.bridge_port) +
           " connected (read-only, T40R HEARTBEAT keepalive only)";
  }

  std::uint32_t uptime_ms(Clock::time_point now) const
  {
    const auto ms = std::chrono::duration_cast<Ms>(now - opened_at).count();
    if (ms <= 0) {
      return 0U;
    }
    return static_cast<std::uint32_t>(static_cast<std::uint64_t>(ms) & 0xFFFFFFFFULL);
  }

  void close_bridge_socket()
  {
    if (bridge_fd >= 0) {
      ::close(bridge_fd);
      bridge_fd = -1;
    }
    bridge_connecting = false;
    bridge_connected = false;
    tx_pending.clear();
    tx_offset = 0;
    parser.reset();
  }

  void schedule_bridge_retry(Clock::time_point now)
  {
    const int base = base_backoff_ms();
    const int cap = std::max(base, kMaxReconnectBackoffMs);
    const int wait_ms = std::clamp(reconnect_backoff_ms, base, cap);
    bridge_retry_pending = true;
    next_connect_attempt = now + Ms(wait_ms);
    const long long doubled = static_cast<long long>(wait_ms) * 2LL;
    reconnect_backoff_ms = static_cast<int>(
      std::min<long long>(doubled, static_cast<long long>(cap)));
  }

  void handle_bridge_disconnect(Clock::time_point now, const std::string & reason)
  {
    close_bridge_socket();
    reconnect_backoff_ms = base_backoff_ms();
    bridge_message = reason + "; retrying with backoff";
    schedule_bridge_retry(now);
  }

  // Queue at most one T40R HEARTBEAT (type 0x02) when one second elapsed since
  // the previous one. This is the ONLY frame type this transport ever builds.
  void maybe_heartbeat(Clock::time_point now)
  {
    if (!bridge_connected || bridge_fd < 0) {
      return;
    }
    if (now - last_heartbeat < kHeartbeatInterval) {
      return;
    }
    last_heartbeat = now;
    // Read-only keepalive: build_t40r_heartbeat() emits T40R type 0x02 with the
    // 4-byte uptime_ms payload. NEVER build/send Command, CAN or RPM frames here.
    auto frame = rd2484r::build_t40r_heartbeat(
      static_cast<std::uint32_t>(uptime_ms(now)), heartbeat_seq);
    if (!frame.ok()) {
      bridge_message = std::string("failed to build T40R HEARTBEAT: ") + frame.error.message;
      return;
    }
    ++heartbeat_seq;
    tx_pending.insert(tx_pending.end(), frame->begin(), frame->end());
  }

  // Send pending HEARTBEAT bytes without blocking. Partial writes / EAGAIN are
  // resumed on a later poll(); any hard socket error triggers a reconnect.
  void flush_tx(Clock::time_point now)
  {
    while (bridge_fd >= 0 && tx_offset < tx_pending.size()) {
      const ssize_t n = ::send(
        bridge_fd, tx_pending.data() + tx_offset, tx_pending.size() - tx_offset, MSG_NOSIGNAL);
      if (n > 0) {
        tx_offset += static_cast<std::size_t>(n);
        continue;
      }
      if (n < 0 && errno == EINTR) {
        continue;
      }
      if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
        break;  // keep the remainder queued; POLLOUT or the next poll resumes it
      }
      const int err = (n < 0) ? errno : EPIPE;
      handle_bridge_disconnect(now, "send to T40R bridge failed: " + errno_text(err));
      return;
    }
    if (tx_offset >= tx_pending.size()) {
      tx_pending.clear();
      tx_offset = 0;
    }
  }

  void on_bridge_connected(Clock::time_point now)
  {
    bridge_connected = true;
    bridge_connecting = false;
    bridge_retry_pending = false;
    reconnect_backoff_ms = base_backoff_ms();
    tx_pending.clear();
    tx_offset = 0;
    parser.reset();  // drop any partial frame from a previous connection
    // Send the first HEARTBEAT right away, then one per second.
    last_heartbeat = now - std::chrono::duration_cast<Clock::duration>(kHeartbeatInterval);
    maybe_heartbeat(now);
    flush_tx(now);
  }

  // Called after ::poll() reported the non-blocking connect socket as ready.
  void check_connect_result(Clock::time_point now)
  {
    int so_error = 0;
    socklen_t len = sizeof(so_error);
    if (::getsockopt(bridge_fd, SOL_SOCKET, SO_ERROR, &so_error, &len) != 0) {
      so_error = errno;
    }
    if (so_error == 0) {
      on_bridge_connected(now);
      return;
    }
    close_bridge_socket();
    bridge_message = "T40R bridge connect to " + options.bridge_host + ":" +
      std::to_string(options.bridge_port) + " failed: " + errno_text(so_error) +
      "; retrying with backoff";
    schedule_bridge_retry(now);
  }

  // Start one non-blocking connect attempt; schedules a retry with backoff on
  // immediate failure.
  void begin_connect(Clock::time_point now)
  {
    close_bridge_socket();
    bridge_retry_pending = false;
    addrinfo hints{};
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_protocol = IPPROTO_TCP;
    addrinfo * resolved = nullptr;
    const std::string port_text = std::to_string(options.bridge_port);
    const int gai = ::getaddrinfo(
      options.bridge_host.c_str(), port_text.c_str(), &hints, &resolved);
    if (gai != 0 || resolved == nullptr) {
      const std::string reason = (gai != 0)
        ? std::string(::gai_strerror(gai)) : std::string("no address");
      bridge_message = "cannot resolve T40R bridge host '" + options.bridge_host +
        "': " + reason + "; retrying with backoff";
      schedule_bridge_retry(now);
      return;
    }

    std::string last_error = "no usable IPv4 address";
    for (addrinfo * ai = resolved; ai != nullptr; ai = ai->ai_next) {
      const int fd = ::socket(ai->ai_family, ai->ai_socktype, ai->ai_protocol);
      if (fd < 0) {
        last_error = "socket(): " + errno_text(errno);
        continue;
      }
      const int flags = ::fcntl(fd, F_GETFL, 0);
      if (flags < 0 || ::fcntl(fd, F_SETFL, flags | O_NONBLOCK) != 0) {
        last_error = "fcntl(O_NONBLOCK): " + errno_text(errno);
        ::close(fd);
        continue;
      }
      const int rc = ::connect(fd, ai->ai_addr, ai->ai_addrlen);
      if (rc == 0) {
        // Immediate loopback/local connect.
        ::freeaddrinfo(resolved);
        bridge_fd = fd;
        on_bridge_connected(now);
        return;
      }
      const int err = errno;
      if (err == EINPROGRESS) {
        ::freeaddrinfo(resolved);
        bridge_fd = fd;
        bridge_connecting = true;
        bridge_connected = false;
        bridge_message = "connecting to T40R bridge " + options.bridge_host + ":" +
          port_text + " ...";
        return;
      }
      last_error = "connect(): " + errno_text(err);
      ::close(fd);
    }
    ::freeaddrinfo(resolved);
    bridge_message = "T40R bridge " + options.bridge_host + ":" + port_text +
      " unavailable: " + last_error + "; retrying with backoff";
    schedule_bridge_retry(now);
  }

  bool open_bridge(std::string * error)
  {
    bridge_message.clear();
    if (options.bridge_host.empty()) {
      const std::string message = "bridge_host is empty";
      bridge_message = message;
      if (error != nullptr) {
        *error = message;
      }
      return false;
    }
    if (options.bridge_port <= 0 || options.bridge_port > 65535) {
      const std::string message = "invalid bridge_port " + std::to_string(options.bridge_port) +
        " (expected 1..65535)";
      bridge_message = message;
      if (error != nullptr) {
        *error = message;
      }
      return false;
    }
    // Resolve once up front so configuration errors are reported by open().
    addrinfo hints{};
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_protocol = IPPROTO_TCP;
    addrinfo * resolved = nullptr;
    const std::string port_text = std::to_string(options.bridge_port);
    const int gai = ::getaddrinfo(
      options.bridge_host.c_str(), port_text.c_str(), &hints, &resolved);
    if (gai != 0 || resolved == nullptr) {
      const std::string reason = (gai != 0)
        ? std::string(::gai_strerror(gai)) : std::string("no address");
      const std::string message = "cannot resolve T40R bridge host '" + options.bridge_host +
        "': " + reason;
      bridge_message = message;
      if (error != nullptr) {
        *error = message;
      }
      return false;
    }
    ::freeaddrinfo(resolved);

    const Clock::time_point now = Clock::now();
    opened_at = now;
    reconnect_backoff_ms = base_backoff_ms();
    next_connect_attempt = now;
    bridge_retry_pending = false;
    begin_connect(now);
    return true;
  }

  void parse_bridge_bytes(
    const std::uint8_t * data, std::size_t size, Clock::time_point now, PollResult & result)
  {
    const rd2484r::T40RFeedResult feed = parser.feed(data, size);
    for (const rd2484r::T40RFrame & frame : feed.frames) {
      std::vector<std::uint8_t> payload;
      // Emit ONLY RADAR_UDP (0x20) payloads tagged with source port 40204.
      // Every other T40R frame type (HELLO/STATUS/LOG/CAN/...) is ignored.
      if (rd2484r::extract_radar_udp_40204(frame, payload)) {
        rd2484r::RawDatagram datagram;
        datagram.bytes = std::move(payload);
        datagram.receive_time_ns = steady_now_ns(now);
        result.datagrams.push_back(std::move(datagram));
      }
    }
  }

  // Non-blocking receive loop, bounded in bytes and datagrams per call.
  void drain_bridge(Clock::time_point now, PollResult & result)
  {
    std::uint8_t buffer[65536];
    std::size_t reads = 0;
    while (bridge_connected && bridge_fd >= 0 && reads < kMaxRecvReadsPerPoll) {
      const ssize_t n = ::recv(bridge_fd, buffer, sizeof(buffer), 0);
      if (n > 0) {
        ++reads;
        parse_bridge_bytes(buffer, static_cast<std::size_t>(n), now, result);
        if (result.datagrams.size() >= kMaxDatagramsPerPoll) {
          break;  // remaining bytes stay in the kernel socket buffer for the next poll
        }
        continue;
      }
      if (n == 0) {
        // EOF: report collected datagrams, then reconnect with backoff.
        handle_bridge_disconnect(now, "T40R bridge closed the connection (EOF)");
        return;
      }
      const int err = errno;
      if (err == EINTR) {
        continue;
      }
      if (err == EAGAIN || err == EWOULDBLOCK) {
        break;
      }
      handle_bridge_disconnect(now, "recv from T40R bridge failed: " + errno_text(err));
      return;
    }
  }

  PollResult poll_bridge(std::chrono::milliseconds timeout)
  {
    PollResult result;
    if (timeout.count() < 0) {
      timeout = Ms(0);
    }
    auto now = Clock::now();
    const auto deadline = now + timeout;

    // (1) Start a connection attempt when no socket exists and the backoff elapsed.
    if (bridge_fd < 0 && !bridge_connecting && now >= next_connect_attempt) {
      begin_connect(now);
      now = Clock::now();
    }

    // (2) Progress a pending non-blocking connect, waiting at most until the
    //     deadline (and at most 1 s so reconnect logic stays responsive).
    if (bridge_connecting && bridge_fd >= 0) {
      pollfd pfd{};
      pfd.fd = bridge_fd;
      pfd.events = POLLOUT;
      pfd.revents = 0;
      const int connect_wait_ms = std::min(
        ceil_ms(deadline - Clock::now()), kMaxConnectWaitMs);
      int rc = 0;
      do {
        rc = ::poll(&pfd, 1, connect_wait_ms);
      } while (rc < 0 && errno == EINTR && Clock::now() < deadline);
      if (rc < 0) {
        handle_bridge_disconnect(
          Clock::now(), "poll() while connecting to T40R bridge failed: " + errno_text(errno));
      } else if (rc > 0) {
        check_connect_result(Clock::now());
      }
    }

    // (3) Connected: HEARTBEAT keepalive, drain received bytes, then wait at most
    //     once (bounded by the deadline and the next HEARTBEAT due time).
    if (bridge_connected && bridge_fd >= 0) {
      now = Clock::now();
      maybe_heartbeat(now);
      flush_tx(now);
      if (bridge_connected) {
        drain_bridge(Clock::now(), result);
      }

      if (bridge_connected && result.datagrams.empty()) {
        auto wait_until = deadline;
        const auto heartbeat_due = last_heartbeat +
          std::chrono::duration_cast<Clock::duration>(kHeartbeatInterval);
        if (heartbeat_due < wait_until) {
          wait_until = heartbeat_due;
        }
        const int wait_ms = ceil_ms(wait_until - Clock::now());
        if (wait_ms > 0) {
          pollfd pfd{};
          pfd.fd = bridge_fd;
          pfd.events = static_cast<short>(
            POLLIN | ((tx_offset < tx_pending.size()) ? POLLOUT : 0));
          pfd.revents = 0;
          int rc = 0;
          do {
            rc = ::poll(&pfd, 1, wait_ms);
          } while (rc < 0 && errno == EINTR && Clock::now() < deadline);
          if (rc < 0) {
            handle_bridge_disconnect(
              Clock::now(), "poll() on T40R bridge socket failed: " + errno_text(errno));
          } else if (rc > 0) {
            now = Clock::now();
            maybe_heartbeat(now);
            flush_tx(now);
            if (bridge_connected) {
              drain_bridge(Clock::now(), result);
            }
          }
        }
      }
      if (bridge_connected) {
        // Covers a wait that ended at the HEARTBEAT due time (no data arrived).
        now = Clock::now();
        maybe_heartbeat(now);
        flush_tx(now);
      }
    }

    result.connected = bridge_connected;
    result.finished = false;
    result.message = bridge_connected ? bridge_healthy_message() : bridge_message;
    return result;
  }

  void send_heartbeat_bridge()
  {
    if (!bridge_connected || bridge_fd < 0) {
      return;
    }
    const auto now = Clock::now();
    last_heartbeat = now - std::chrono::duration_cast<Clock::duration>(kHeartbeatInterval);
    maybe_heartbeat(now);
    flush_tx(now);
  }
};

#else  // _WIN32

// ---------------------------------------------------------------------------
// Non-POSIX stub: compiles everywhere, refuses to open.
// ---------------------------------------------------------------------------
struct HardwareTransport::Impl
{
  explicit Impl(HardwareTransportOptions opts)
  : options(std::move(opts))
  {
  }

  static constexpr const char * kUnsupported = "hardware transport requires Linux/POSIX";

  HardwareTransportOptions options;
  bool is_open{false};

  bool open(std::string * error)
  {
    is_open = false;
    if (error != nullptr) {
      *error = kUnsupported;
    }
    return false;
  }

  void close()
  {
    is_open = false;
  }

  PollResult poll(std::chrono::milliseconds)
  {
    PollResult result;
    result.connected = false;
    result.finished = false;
    result.message = kUnsupported;
    return result;
  }

  std::string description() const
  {
    return std::string("hardware transport unavailable (") + kUnsupported + ")";
  }

  void send_heartbeat()
  {
  }
};

#endif  // _WIN32

HardwareTransport::HardwareTransport(HardwareTransportOptions options)
: options_(std::move(options)), impl_(std::make_unique<Impl>(options_))
{
}

HardwareTransport::~HardwareTransport()
{
  close();
}

bool HardwareTransport::open(std::string * error)
{
  return impl_->open(error);
}

void HardwareTransport::close()
{
  impl_->close();
}

PollResult HardwareTransport::poll(std::chrono::milliseconds timeout)
{
  return impl_->poll(timeout);
}

std::string HardwareTransport::description() const
{
  return impl_->description();
}

void HardwareTransport::send_heartbeat()
{
  impl_->send_heartbeat();
}

bool HardwareTransport::is_open() const noexcept
{
  return impl_->is_open;
}

}  // namespace rd2484r::transport
