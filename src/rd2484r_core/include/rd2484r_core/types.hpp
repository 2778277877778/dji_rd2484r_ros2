#pragma once

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <string>
#include <utility>
#include <vector>

namespace rd2484r
{

inline constexpr double kPi = 3.14159265358979323846;
inline constexpr double kTwoPi = 6.28318530717958647692;
// Upstream decoders subtract the literal 6.28319 stored in the firmware's
// float pipeline.  Keeping the same constant matches expected.txt to <2e-6 rad.
inline constexpr double kStoredElevationOffsetRad = 6.28319;
inline constexpr double kNaN = std::numeric_limits<double>::quiet_NaN();

enum class SourceKind : std::uint8_t
{
  Unknown = 0,
  Simulation = 1,
  RecordedReal = 2,
  LiveReadOnly = 3,
};

enum class Label : std::uint8_t
{
  Unclassified = 0,
  Ground = 1,
  Wire = 2,
  Obstacle = 3,
};

inline const char * to_string(SourceKind kind)
{
  switch (kind) {
    case SourceKind::Simulation: return "SIMULATION";
    case SourceKind::RecordedReal: return "RECORDED_REAL";
    case SourceKind::LiveReadOnly: return "LIVE_READ_ONLY";
    default: return "UNKNOWN";
  }
}

inline const char * to_string(Label label)
{
  switch (label) {
    case Label::Ground: return "ground";
    case Label::Wire: return "wire";
    case Label::Obstacle: return "obstacle";
    default: return "unclassified";
  }
}

enum class ErrorCode : std::uint8_t
{
  None = 0,
  EmptyInput,
  Truncated,
  BadMagic,
  UnsupportedVersion,
  LengthMismatch,
  ChecksumMismatch,
  UnsupportedMessage,
  InvalidField,
  TooManyPoints,
  IoError,
};

inline const char * to_string(ErrorCode code)
{
  switch (code) {
    case ErrorCode::None: return "none";
    case ErrorCode::EmptyInput: return "empty_input";
    case ErrorCode::Truncated: return "truncated";
    case ErrorCode::BadMagic: return "bad_magic";
    case ErrorCode::UnsupportedVersion: return "unsupported_version";
    case ErrorCode::LengthMismatch: return "length_mismatch";
    case ErrorCode::ChecksumMismatch: return "checksum_mismatch";
    case ErrorCode::UnsupportedMessage: return "unsupported_message";
    case ErrorCode::InvalidField: return "invalid_field";
    case ErrorCode::TooManyPoints: return "too_many_points";
    case ErrorCode::IoError: return "io_error";
  }
  return "unknown";
}

struct Error
{
  ErrorCode code{ErrorCode::None};
  std::string message;
  std::size_t offset{0};

  bool ok() const { return code == ErrorCode::None; }
  static Error none() { return {}; }
  static Error make(ErrorCode c, std::string msg, std::size_t at = 0)
  {
    return Error{c, std::move(msg), at};
  }
};

template<typename T>
struct Result
{
  T value{};
  Error error{};

  bool ok() const { return error.ok(); }
  const T & operator*() const { return value; }
  T & operator*() { return value; }
  const T * operator->() const { return &value; }
  T * operator->() { return &value; }

  static Result success(T v)
  {
    Result r;
    r.value = std::move(v);
    r.error = Error::none();
    return r;
  }
  static Result failure(Error e)
  {
    Result r;
    r.error = std::move(e);
    return r;
  }
};

// One radar echo expressed in the sensor FLU frame.
//   +x forward, +y left, +z up
//   azimuth [rad] is normalised to [-pi, pi), CCW from +x
//   elevation [rad] is measured from the horizontal plane, positive above
//   range [m] is slant range
struct RadarPoint
{
  double range_m{kNaN};
  double azimuth_rad{kNaN};
  double elevation_rad{kNaN};
  double x_m{kNaN};
  double y_m{kNaN};
  double z_m{kNaN};
  bool has_cartesian{false};

  double confidence{kNaN};
  bool has_confidence{false};
  double intensity{kNaN};
  bool has_intensity{false};
  double secondary_metric{kNaN};
  bool has_secondary_metric{false};
  Label label{Label::Unclassified};
  bool label_known{false};

  std::uint8_t subtype{0};
  std::uint16_t source_id{0};
  std::uint32_t source_time_us{0};
  bool has_source_time{false};
};

struct RadarFrame
{
  SourceKind source_kind{SourceKind::Unknown};
  std::uint32_t source_seq{0};
  std::uint32_t timestamp_a_us{0};
  std::uint32_t timestamp_b_us{0};
  bool has_header_timestamps{false};
  std::uint8_t ring_head{0};
  std::uint8_t batch_count{0};
  std::vector<RadarPoint> points;

  bool simulated() const { return source_kind == SourceKind::Simulation; }
};

// One datagram/message received from a transport, before protocol decoding.
struct RawDatagram
{
  std::vector<std::uint8_t> bytes;
  std::uint64_t receive_time_ns{0};
};

}  // namespace rd2484r
