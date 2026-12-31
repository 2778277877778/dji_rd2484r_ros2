#include "rd2484r_transport/offline_transport.hpp"

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <fstream>
#include <new>
#include <sstream>
#include <string>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

namespace rd2484r::transport
{
namespace
{

using Clock = std::chrono::steady_clock;

// Upper bound of datagrams returned by one paced poll() call. If the caller
// falls far behind the schedule, the remaining due frames are still delivered
// on the following polls; only the stale schedule is resynchronised.
constexpr std::size_t kMaxPacedDatagramsPerPoll = 512;

std::uint64_t steady_now_ns(Clock::time_point tp)
{
  return static_cast<std::uint64_t>(
    std::chrono::duration_cast<std::chrono::nanoseconds>(tp.time_since_epoch()).count());
}

std::uint32_t read_u32_le(const char * p)
{
  const auto * b = reinterpret_cast<const unsigned char *>(p);
  return static_cast<std::uint32_t>(b[0]) |
         (static_cast<std::uint32_t>(b[1]) << 8U) |
         (static_cast<std::uint32_t>(b[2]) << 16U) |
         (static_cast<std::uint32_t>(b[3]) << 24U);
}

std::string errno_text(int err)
{
  return std::generic_category().message(err);
}

bool load_capture(
  const std::string & path,
  std::vector<std::vector<std::uint8_t>> & frames,
  std::string & error)
{
  frames.clear();
  if (path.empty()) {
    error = "offline capture path is empty";
    return false;
  }
  std::ifstream in(path, std::ios::binary);
  if (!in.is_open()) {
    error = "cannot open offline capture '" + path + "': " + errno_text(errno);
    return false;
  }

  std::size_t offset = 0;
  char prefix[4];
  for (;;) {
    in.read(prefix, sizeof(prefix));
    const std::streamsize got_prefix = in.gcount();
    if (got_prefix == 0) {
      if (in.bad()) {
        error = "read error in offline capture '" + path + "' at byte offset " +
          std::to_string(offset) + ": " + errno_text(errno);
        return false;
      }
      break;  // clean EOF on a record boundary
    }
    if (got_prefix != static_cast<std::streamsize>(sizeof(prefix))) {
      error = "truncated length prefix in offline capture '" + path + "' at byte offset " +
        std::to_string(offset) + " (need 4 bytes, got " + std::to_string(got_prefix) + ")";
      return false;
    }
    const std::uint32_t length = read_u32_le(prefix);
    const std::size_t header_offset = offset;
    offset += sizeof(prefix);
    if (length == 0U) {
      error = "invalid zero-length datagram in offline capture '" + path + "' at byte offset " +
        std::to_string(header_offset);
      return false;
    }
    if (static_cast<std::size_t>(length) > OfflineTransport::kMaxDatagramBytes) {
      error = "oversized datagram in offline capture '" + path + "' at byte offset " +
        std::to_string(header_offset) + ": declared length " + std::to_string(length) +
        " exceeds maximum " + std::to_string(OfflineTransport::kMaxDatagramBytes);
      return false;
    }
    std::vector<std::uint8_t> payload(length);
    in.read(reinterpret_cast<char *>(payload.data()), static_cast<std::streamsize>(length));
    const std::streamsize got_payload = in.gcount();
    if (got_payload != static_cast<std::streamsize>(length)) {
      error = "truncated datagram payload in offline capture '" + path + "' at byte offset " +
        std::to_string(offset) + ": declared " + std::to_string(length) + " bytes, got " +
        std::to_string(got_payload);
      return false;
    }
    offset += length;
    frames.push_back(std::move(payload));
  }

  if (frames.empty()) {
    error = "offline capture '" + path + "' contains no frames";
    frames.clear();
    return false;
  }
  return true;
}

}  // namespace

OfflineTransport::OfflineTransport(OfflineTransportOptions options)
: options_(std::move(options))
{
}

OfflineTransport::~OfflineTransport()
{
  close();
}

bool OfflineTransport::open(std::string * error)
{
  close();
  try {
    std::vector<std::vector<std::uint8_t>> loaded;
    std::string load_error;
    if (!load_capture(options_.path, loaded, load_error)) {
      if (error != nullptr) {
        *error = load_error;
      }
      return false;
    }

    if (std::isfinite(options_.rate_hz) && options_.rate_hz > 0.0) {
      const auto period = std::chrono::duration<double>(1.0 / options_.rate_hz);
      interval_ = std::chrono::duration_cast<Clock::duration>(period);
      if (interval_.count() <= 0) {
        interval_ = std::chrono::nanoseconds(1);  // absurdly high rate: stay paced, never busy-loop
      }
    } else {
      interval_ = Clock::duration::zero();  // unpaced
    }

    frames_ = std::move(loaded);
    opened_ = true;
    finished_ = false;
    pacing_started_ = false;
    index_ = 0;
    next_due_ = Clock::time_point{};
    return true;
  } catch (const std::exception & e) {
    close();
    if (error != nullptr) {
      *error = std::string("failed to open offline capture '") + options_.path + "': " + e.what();
    }
    return false;
  } catch (...) {
    close();
    if (error != nullptr) {
      *error = std::string("failed to open offline capture '") + options_.path +
        "': unknown error";
    }
    return false;
  }
}

void OfflineTransport::close()
{
  opened_ = false;
  finished_ = false;
  pacing_started_ = false;
  index_ = 0;
  next_due_ = Clock::time_point{};
  interval_ = Clock::duration::zero();
  std::vector<std::vector<std::uint8_t>>().swap(frames_);
}

std::string OfflineTransport::description() const
{
  std::ostringstream out;
  out << "offline transport [path=\"" << options_.path << "\", frames=" << frames_.size()
      << ", rate_hz=" << options_.rate_hz << ", loop=" << (options_.loop ? "true" : "false")
      << "]";
  return out.str();
}

PollResult OfflineTransport::poll(std::chrono::milliseconds timeout)
{
  PollResult result;
  if (!opened_ || frames_.empty()) {
    result.connected = false;
    result.finished = false;
    result.message = "offline transport is not open";
    return result;
  }
  if (timeout.count() < 0) {
    timeout = std::chrono::milliseconds(0);
  }

  const std::size_t count = frames_.size();
  auto now = Clock::now();

  if (finished_) {
    result.connected = false;
    result.finished = true;
    result.message = "offline capture finished at end of stream (loop=false)";
    return result;
  }

  // ---- Unpaced: at most one frame per poll, as fast as the caller polls. ----
  if (interval_ <= Clock::duration::zero()) {
    rd2484r::RawDatagram datagram;
    datagram.bytes = frames_[index_];
    datagram.receive_time_ns = steady_now_ns(now);
    result.datagrams.push_back(std::move(datagram));
    ++index_;
    if (index_ >= count) {
      if (options_.loop) {
        index_ = 0;
      } else {
        finished_ = true;
      }
    }
    result.connected = !finished_;
    result.finished = finished_;
    if (finished_) {
      result.message = "offline capture finished at end of stream (loop=false)";
    }
    return result;
  }

  // ---- Paced replay on steady_clock. ----
  if (!pacing_started_) {
    pacing_started_ = true;
    next_due_ = now;  // the first frame is due immediately
  }
  if (now < next_due_) {
    if (timeout.count() > 0) {
      const auto wait = std::min(
        next_due_ - now, std::chrono::duration_cast<Clock::duration>(timeout));
      if (wait > Clock::duration::zero()) {
        std::this_thread::sleep_for(wait);
      }
      now = Clock::now();
    }
    if (now < next_due_) {
      // Not due yet: report healthy, still connected, nothing to deliver.
      result.connected = true;
      result.finished = false;
      return result;
    }
  }

  for (std::size_t delivered = 0; delivered < kMaxPacedDatagramsPerPoll; ++delivered) {
    if (now < next_due_) {
      break;
    }
    rd2484r::RawDatagram datagram;
    datagram.bytes = frames_[index_];
    datagram.receive_time_ns = steady_now_ns(now);
    result.datagrams.push_back(std::move(datagram));

    ++index_;
    if (index_ >= count) {
      if (options_.loop) {
        index_ = 0;  // wrap while the pacing schedule keeps advancing
      } else {
        finished_ = true;
        break;
      }
    }
    next_due_ += interval_;
  }

  if (!finished_ && now >= next_due_) {
    // Catch-up bound reached and more frames are already due: drop the stale
    // schedule (never a frame) so the next poll resumes pacing from "now".
    next_due_ = now;
  }

  result.connected = !finished_;
  result.finished = finished_;
  if (finished_) {
    result.message = "offline capture finished at end of stream (loop=false)";
  }
  return result;
}

}  // namespace rd2484r::transport
