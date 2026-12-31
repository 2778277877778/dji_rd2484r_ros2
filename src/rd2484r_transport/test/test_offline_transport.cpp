// Plain C++ tests for the platform independent OfflineTransport and the
// non-POSIX HardwareTransport stub. No test framework dependency.
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <thread>
#include <vector>

#include "rd2484r_transport/hardware_transport.hpp"
#include "rd2484r_transport/offline_transport.hpp"

namespace
{

using Clock = std::chrono::steady_clock;
using rd2484r::transport::HardwareTransport;
using rd2484r::transport::HardwareTransportOptions;
using rd2484r::transport::OfflineTransport;
using rd2484r::transport::OfflineTransportOptions;

int g_failures = 0;

void check(bool condition, const std::string & what, int line)
{
  if (!condition) {
    ++g_failures;
    std::cerr << "FAILED (line " << line << "): " << what << "\n";
  }
}

#define CHECK(cond) check((cond), #cond, __LINE__)

void append_u32_le(std::vector<std::uint8_t> & out, std::uint32_t value)
{
  out.push_back(static_cast<std::uint8_t>(value & 0xFFU));
  out.push_back(static_cast<std::uint8_t>((value >> 8U) & 0xFFU));
  out.push_back(static_cast<std::uint8_t>((value >> 16U) & 0xFFU));
  out.push_back(static_cast<std::uint8_t>((value >> 24U) & 0xFFU));
}

std::vector<std::uint8_t> bytes_for(std::uint8_t tag, std::size_t length)
{
  std::vector<std::uint8_t> data(length);
  for (std::size_t i = 0; i < length; ++i) {
    data[i] = static_cast<std::uint8_t>((tag + i) & 0xFFU);
  }
  return data;
}

std::vector<std::uint8_t> encode_stream(const std::vector<std::vector<std::uint8_t>> & frames)
{
  std::vector<std::uint8_t> out;
  for (const auto & frame : frames) {
    append_u32_le(out, static_cast<std::uint32_t>(frame.size()));
    out.insert(out.end(), frame.begin(), frame.end());
  }
  return out;
}

void write_file(const std::filesystem::path & path, const std::vector<std::uint8_t> & bytes)
{
  std::ofstream out(path, std::ios::binary | std::ios::trunc);
  if (!bytes.empty()) {
    out.write(reinterpret_cast<const char *>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
  }
}

std::filesystem::path temp_path(const std::string & name)
{
  const auto stamp = std::chrono::duration_cast<std::chrono::nanoseconds>(
    Clock::now().time_since_epoch()).count();
  return std::filesystem::temp_directory_path() /
         ("rd2484r_transport_test_" + std::to_string(stamp) + "_" + name);
}

std::vector<std::vector<std::uint8_t>> sample_frames()
{
  return {bytes_for(1, 8), bytes_for(2, 17), bytes_for(3, 300)};
}

void test_missing_file()
{
  const auto path = temp_path("does_not_exist.bin");
  OfflineTransport transport(OfflineTransportOptions{path.string(), 10.0, true});
  std::string error;
  bool opened = true;
  try {
    opened = transport.open(&error);
  } catch (...) {
    opened = true;
  }
  CHECK(!opened);
  CHECK(!error.empty());
  CHECK(!transport.is_open());
  auto result = transport.poll(std::chrono::milliseconds(0));
  CHECK(!result.connected);
  CHECK(!result.finished);
  CHECK(result.datagrams.empty());
  CHECK(!result.message.empty());
  CHECK(transport.description().find(path.string()) != std::string::npos);
}

void test_invalid_streams()
{
  const auto dir = std::filesystem::temp_directory_path();
  (void)dir;
  const auto frames = sample_frames();
  const auto valid = encode_stream(frames);

  // Empty file.
  {
    const auto path = temp_path("empty.bin");
    write_file(path, {});
    OfflineTransport transport(OfflineTransportOptions{path.string(), 0.0, true});
    std::string error;
    CHECK(!transport.open(&error));
    CHECK(error.find("no frames") != std::string::npos);
    std::filesystem::remove(path);
  }
  // Truncated length prefix (valid frames followed by 2 stray bytes).
  {
    auto bytes = valid;
    bytes.push_back(0xAA);
    bytes.push_back(0xBB);
    const auto path = temp_path("truncated_prefix.bin");
    write_file(path, bytes);
    OfflineTransport transport(OfflineTransportOptions{path.string(), 0.0, true});
    std::string error;
    CHECK(!transport.open(&error));
    CHECK(error.find("truncated length prefix") != std::string::npos);
    std::filesystem::remove(path);
  }
  // Truncated payload.
  {
    auto bytes = valid;
    bytes.resize(bytes.size() - 5);
    const auto path = temp_path("truncated_payload.bin");
    write_file(path, bytes);
    OfflineTransport transport(OfflineTransportOptions{path.string(), 0.0, true});
    std::string error;
    CHECK(!transport.open(&error));
    CHECK(error.find("truncated datagram payload") != std::string::npos);
    std::filesystem::remove(path);
  }
  // Oversized datagram length.
  {
    std::vector<std::uint8_t> bytes;
    append_u32_le(bytes, 65536U);
    bytes.insert(bytes.end(), 10, 0);
    const auto path = temp_path("oversized.bin");
    write_file(path, bytes);
    OfflineTransport transport(OfflineTransportOptions{path.string(), 0.0, true});
    std::string error;
    CHECK(!transport.open(&error));
    CHECK(error.find("oversized") != std::string::npos);
    CHECK(error.find("65535") != std::string::npos);
    std::filesystem::remove(path);
  }
  // Zero-length datagram.
  {
    std::vector<std::uint8_t> bytes;
    append_u32_le(bytes, 0U);
    const auto path = temp_path("zero_length.bin");
    write_file(path, bytes);
    OfflineTransport transport(OfflineTransportOptions{path.string(), 0.0, true});
    std::string error;
    CHECK(!transport.open(&error));
    CHECK(error.find("zero-length") != std::string::npos);
    std::filesystem::remove(path);
  }
  // Empty path and null error pointer must not crash.
  {
    OfflineTransport transport(OfflineTransportOptions{"", 0.0, true});
    CHECK(!transport.open(nullptr));
    CHECK(!transport.is_open());
  }
  // Maximum datagram size is accepted.
  {
    const auto path = temp_path("max_datagram.bin");
    const std::vector<std::vector<std::uint8_t>> big = {bytes_for(7, 65535)};
    write_file(path, encode_stream(big));
    OfflineTransport transport(OfflineTransportOptions{path.string(), 0.0, true});
    std::string error;
    CHECK(transport.open(&error));
    CHECK(error.empty());
    CHECK(transport.frame_count() == 1);
    auto result = transport.poll(std::chrono::milliseconds(0));
    CHECK(result.datagrams.size() == 1);
    CHECK(result.datagrams.size() == 1 && result.datagrams[0].bytes == big[0]);
    std::filesystem::remove(path);
  }
}

void test_unpaced_order_and_finish()
{
  const auto frames = sample_frames();
  const auto path = temp_path("unpaced.bin");
  write_file(path, encode_stream(frames));

  OfflineTransport transport(OfflineTransportOptions{path.string(), 0.0, false});
  std::string error;
  CHECK(transport.open(&error));
  CHECK(error.empty());
  CHECK(transport.frame_count() == frames.size());
  const std::string description = transport.description();
  CHECK(description.find(path.string()) != std::string::npos);
  CHECK(description.find("frames=3") != std::string::npos);

  for (std::size_t i = 0; i < frames.size(); ++i) {
    auto result = transport.poll(std::chrono::milliseconds(0));
    CHECK(result.datagrams.size() == 1);
    if (!result.datagrams.empty()) {
      CHECK(result.datagrams[0].bytes == frames[i]);
      CHECK(result.datagrams[0].receive_time_ns > 0);
    }
    CHECK(result.connected == (i + 1 < frames.size()));
    CHECK(result.finished == (i + 1 == frames.size()));
    CHECK(result.message.empty() == (i + 1 < frames.size()));
  }
  for (int i = 0; i < 3; ++i) {
    auto result = transport.poll(std::chrono::milliseconds(5));
    CHECK(result.datagrams.empty());
    CHECK(!result.connected);
    CHECK(result.finished);
    CHECK(!result.message.empty());
  }
  transport.close();
  CHECK(!transport.is_open());
  auto closed_result = transport.poll(std::chrono::milliseconds(0));
  CHECK(!closed_result.connected);
  CHECK(closed_result.datagrams.empty());
  std::filesystem::remove(path);
}

void test_unpaced_loop()
{
  const auto frames = sample_frames();
  const auto path = temp_path("unpaced_loop.bin");
  write_file(path, encode_stream(frames));

  OfflineTransport transport(OfflineTransportOptions{path.string(), -5.0, true});
  std::string error;
  CHECK(transport.open(&error));
  for (int i = 0; i < 10; ++i) {
    auto result = transport.poll(std::chrono::milliseconds(0));
    CHECK(result.datagrams.size() == 1);
    if (!result.datagrams.empty()) {
      CHECK(result.datagrams[0].bytes == frames[static_cast<std::size_t>(i) % frames.size()]);
    }
    CHECK(result.connected);
    CHECK(!result.finished);
  }
  std::filesystem::remove(path);
}

void test_paced_replay()
{
  const auto frames = sample_frames();
  const auto path = temp_path("paced.bin");
  write_file(path, encode_stream(frames));

  OfflineTransport transport(OfflineTransportOptions{path.string(), 50.0, false});
  std::string error;
  CHECK(transport.open(&error));
  std::vector<std::vector<std::uint8_t>> received;
  const auto start = Clock::now();
  auto first = transport.poll(std::chrono::milliseconds(0));
  CHECK(first.datagrams.size() == 1);
  CHECK(first.connected);
  CHECK(!first.finished);
  if (!first.datagrams.empty()) {
    received.push_back(first.datagrams[0].bytes);
  }
  // Immediately polling again must not deliver the next frame (20 ms period).
  auto early = transport.poll(std::chrono::milliseconds(0));
  CHECK(early.datagrams.empty());
  CHECK(early.connected);

  const auto before_wait = Clock::now();
  auto waited = transport.poll(std::chrono::milliseconds(100));
  const auto waited_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
    Clock::now() - before_wait).count();
  CHECK(waited.datagrams.size() == 1);
  CHECK(waited_ms >= 5);
  CHECK(waited_ms < 90);
  if (!waited.datagrams.empty()) {
    received.push_back(waited.datagrams[0].bytes);
  }

  while (received.size() < frames.size()) {
    auto result = transport.poll(std::chrono::milliseconds(100));
    for (const auto & datagram : result.datagrams) {
      received.push_back(datagram.bytes);
    }
    if (result.finished) {
      CHECK(!result.connected);
      CHECK(!result.message.empty());
    }
  }
  const auto total_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
    Clock::now() - start).count();
  CHECK(received == frames);
  CHECK(total_ms >= 30);   // 2 intervals of 20 ms between 3 frames (allowing scheduling slack)
  CHECK(total_ms < 600);
  auto after = transport.poll(std::chrono::milliseconds(10));
  CHECK(after.datagrams.empty());
  CHECK(after.finished);
  CHECK(!after.connected);
  std::filesystem::remove(path);
}

void test_paced_loop_catchup()
{
  const auto frames = sample_frames();
  const auto path = temp_path("paced_loop.bin");
  write_file(path, encode_stream(frames));

  OfflineTransport transport(OfflineTransportOptions{path.string(), 100.0, true});  // 10 ms period
  std::string error;
  CHECK(transport.open(&error));
  auto first = transport.poll(std::chrono::milliseconds(0));
  CHECK(first.datagrams.size() == 1);
  CHECK(first.connected);
  CHECK(!first.finished);
  std::this_thread::sleep_for(std::chrono::milliseconds(25));
  auto catchup = transport.poll(std::chrono::milliseconds(0));
  CHECK(!catchup.datagrams.empty());
  CHECK(catchup.connected);
  CHECK(!catchup.finished);
  // The frames that follow must continue the loop order (never jump, never stop).
  for (std::size_t i = 0; i < catchup.datagrams.size(); ++i) {
    CHECK(catchup.datagrams[i].bytes == frames[(1 + i) % frames.size()]);
  }
  // Pacing continues after the wrap: nothing arrives instantly twice in a row.
  std::size_t delivered = 1 + catchup.datagrams.size();
  auto previous = Clock::now();
  while (delivered < 12) {
    auto result = transport.poll(std::chrono::milliseconds(20));
    for (const auto & datagram : result.datagrams) {
      CHECK(datagram.bytes == frames[delivered % frames.size()]);
      ++delivered;
    }
    CHECK(result.connected);
    CHECK(!result.finished);
  }
  const auto elapsed_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
    Clock::now() - previous).count();
  CHECK(elapsed_ms >= 20);  // 12 delivered frames at 100 Hz cannot happen instantly
  std::filesystem::remove(path);
}

void test_reopen_and_close()
{
  const auto frames = sample_frames();
  const auto path = temp_path("reopen.bin");
  write_file(path, encode_stream(frames));
  OfflineTransport transport(OfflineTransportOptions{path.string(), 0.0, false});
  std::string error;
  CHECK(transport.open(&error));
  CHECK(transport.poll(std::chrono::milliseconds(0)).datagrams.size() == 1);
  CHECK(transport.open(&error));  // re-open resets the stream to frame 0
  CHECK(transport.poll(std::chrono::milliseconds(0)).datagrams.size() == 1);
  transport.close();
  transport.close();  // idempotent
  CHECK(!transport.is_open());
  CHECK(transport.frame_count() == 0);
  std::filesystem::remove(path);
}

void test_hardware_stub_windows()
{
#ifdef _WIN32
  HardwareTransportOptions options;
  options.mode = HardwareTransportOptions::T40RBridge;
  options.bridge_host = "127.0.0.1";
  HardwareTransport transport(options);
  std::string error;
  CHECK(!transport.open(&error));
  CHECK(error == "hardware transport requires Linux/POSIX");
  CHECK(!transport.is_open());
  auto result = transport.poll(std::chrono::milliseconds(10));
  CHECK(!result.connected);
  CHECK(!result.finished);
  CHECK(result.message == "hardware transport requires Linux/POSIX");
  transport.send_heartbeat();
  transport.close();
  CHECK(!transport.open(nullptr));
#endif
}

}  // namespace

int main()
{
  test_missing_file();
  test_invalid_streams();
  test_unpaced_order_and_finish();
  test_unpaced_loop();
  test_paced_replay();
  test_paced_loop_catchup();
  test_reopen_and_close();
  test_hardware_stub_windows();
  if (g_failures != 0) {
    std::cerr << g_failures << " check(s) failed\n";
    return 1;
  }
  std::cout << "test_offline_transport: all checks passed\n";
  return 0;
}
