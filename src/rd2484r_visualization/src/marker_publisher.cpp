// Copyright 2026 dji_rd2484r_ros2 contributors. MIT License.
//
// marker_publisher: renders the latest RadarDetectionArray + RadarStatus pair as
// one visualization_msgs/MarkerArray for RViz2 (ROS 2 Lyrical).
//
// Honesty rules implemented here:
//   * Every marker is derived only from the two subscribed messages and the
//     current node configuration.  No synthetic radar points are invented.
//   * Only detections with has_cartesian == true and finite x/y/z are drawn as
//     points or annotated; polar-only detections only contribute their finite
//     azimuth to the angular coverage / gap calculation.
//   * All age information comes from RadarStatus.data_age_ms.  No wall-clock
//     age is computed, so rosbag replay shows the historical state.
//   * Every marker carries lifetime 0 (forever) and every array starts with
//     DELETEALL, so markers of absent labels/gaps disappear on the next frame.
//   * All marker text is printable ASCII.

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <iomanip>
#include <limits>
#include <memory>
#include <mutex>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "rclcpp/rclcpp.hpp"

#include "rcl_interfaces/msg/set_parameters_result.hpp"
#include "builtin_interfaces/msg/time.hpp"
#include "geometry_msgs/msg/point.hpp"
#include "std_msgs/msg/color_rgba.hpp"
#include "visualization_msgs/msg/marker.hpp"
#include "visualization_msgs/msg/marker_array.hpp"

#include "rd2484r_core/coordinate.hpp"
#include "rd2484r_core/types.hpp"
#include "dji_rd2484r_msgs/msg/radar_detection.hpp"
#include "dji_rd2484r_msgs/msg/radar_detection_array.hpp"
#include "dji_rd2484r_msgs/msg/radar_status.hpp"

namespace
{

using dji_rd2484r_msgs::msg::RadarDetection;
using dji_rd2484r_msgs::msg::RadarDetectionArray;
using dji_rd2484r_msgs::msg::RadarStatus;
using visualization_msgs::msg::Marker;
using visualization_msgs::msg::MarkerArray;

constexpr double kDegToRad = rd2484r::kPi / 180.0;
constexpr double kRadToDeg = 180.0 / rd2484r::kPi;

// Marker namespaces (one marker namespace per visual role; ids are unique
// inside each namespace).
constexpr const char * kNsDelete = "radar_scene";
constexpr const char * kNsGeometry = "radar_geometry";
constexpr const char * kNsRangeLabels = "range_labels";
constexpr const char * kNsAzimuthLabels = "azimuth_labels";
constexpr const char * kNsDetections = "detections";
constexpr const char * kNsDetectionLabels = "detection_labels";
constexpr const char * kNsNoData = "no_data";
constexpr const char * kNsNoDataLabels = "no_data_labels";
constexpr const char * kNsStatusText = "status_text";
constexpr const char * kNsLegendText = "legend_text";

constexpr int32_t kSpokesMarkerId = 1000;
constexpr int32_t kGapIdOffset = 300;
constexpr std::size_t kMaxStatusFieldChars = 140;

// ---------------------------------------------------------------------------
// Node configuration and validation
// ---------------------------------------------------------------------------

struct Config
{
  std::string detections_topic{"/dji_radar/detections"};
  std::string status_topic{"/dji_radar/status"};
  std::string visualization_topic{"/dji_radar/visualization"};
  std::string frame_id{"rd2484r_link"};
  double range_max_m{70.0};
  double ring_step_m{10.0};
  double gap_threshold_deg{10.0};
  int max_detection_labels{12};
};

struct Rgb
{
  double r;
  double g;
  double b;
};

constexpr Rgb kGridColor{0.38, 0.46, 0.56};
constexpr Rgb kAzimuthTickColor{0.65, 0.85, 1.0};
constexpr Rgb kGapColor{0.35, 0.35, 0.42};
constexpr Rgb kGapLabelColor{0.85, 0.85, 0.9};
constexpr Rgb kLegendColor{0.82, 0.84, 0.88};

std::string format_compact(double value, int max_decimals = 2)
{
  if (std::isnan(value)) {
    return "nan";
  }
  if (std::isinf(value)) {
    return value < 0.0 ? "-inf" : "inf";
  }
  std::ostringstream oss;
  oss.setf(std::ios::fixed);
  oss << std::setprecision(max_decimals) << value;
  std::string text = oss.str();
  if (text.find('.') != std::string::npos) {
    while (!text.empty() && text.back() == '0') {
      text.pop_back();
    }
    if (!text.empty() && text.back() == '.') {
      text.pop_back();
    }
  }
  if (text == "-0") {
    text = "0";
  }
  return text;
}

// Number of range rings drawn for the given geometry:
//   k * ring_step_m <= range_max_m + 1e-9,  k >= 1.
// Returned value is clamped to [0, 1000000] to keep unvalidated inputs safe.
int compute_ring_count(double range_max_m, double ring_step_m)
{
  if (!(std::isfinite(range_max_m) && std::isfinite(ring_step_m)) ||
    !(range_max_m > 0.0) || !(ring_step_m > 0.0))
  {
    return 0;
  }
  const double ratio = std::floor(range_max_m / ring_step_m + 1e-9);
  if (!std::isfinite(ratio) || ratio <= 0.0) {
    return 0;
  }
  if (ratio > 1000000.0) {
    return 1000000;
  }
  return static_cast<int>(ratio);
}

bool validate_limits(const Config & cfg, std::string & error)
{
  if (!std::isfinite(cfg.range_max_m) || !(cfg.range_max_m > 0.5) || !(cfg.range_max_m <= 200.0)) {
    error = "range_max_m must be > 0.5 and <= 200 (got " +
      format_compact(cfg.range_max_m, 4) + ")";
    return false;
  }
  if (!std::isfinite(cfg.ring_step_m) || !(cfg.ring_step_m > 0.1)) {
    error = "ring_step_m must be > 0.1 (got " +
      format_compact(cfg.ring_step_m, 4) + ")";
    return false;
  }
  const double ring_count = std::floor(cfg.range_max_m / cfg.ring_step_m + 1e-9);
  if (!std::isfinite(ring_count) || ring_count > 100.0) {
    error = "ring count floor(range_max_m / ring_step_m) must be <= 100 (got " +
      format_compact(ring_count, 0) + " for range_max_m=" +
      format_compact(cfg.range_max_m, 4) + ", ring_step_m=" +
      format_compact(cfg.ring_step_m, 4) + ")";
    return false;
  }
  if (!std::isfinite(cfg.gap_threshold_deg) ||
    !(cfg.gap_threshold_deg >= 0.1) || !(cfg.gap_threshold_deg <= 180.0))
  {
    error = "gap_threshold_deg must be in [0.1, 180] (got " +
      format_compact(cfg.gap_threshold_deg, 4) + ")";
    return false;
  }
  if (cfg.max_detection_labels < 0 || cfg.max_detection_labels > 64) {
    error = "max_detection_labels must be in [0, 64] (got " +
      std::to_string(cfg.max_detection_labels) + ")";
    return false;
  }
  return true;
}

bool validate_topic_name(const std::string & name, const std::string & param, std::string & error)
{
  if (name.empty()) {
    error = param + " must not be empty";
    return false;
  }
  for (const unsigned char c : name) {
    const bool allowed =
      (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
      (c >= '0' && c <= '9') || c == '_' || c == '/' || c == '~';
    if (!allowed) {
      error = param + " contains an unsupported character (allowed: letters, digits, '_', '/', '~')";
      return false;
    }
  }
  if (name.find("//") != std::string::npos) {
    error = param + " must not contain '//'";
    return false;
  }
  if (name.back() == '/') {
    error = param + " must not end with '/'";
    return false;
  }
  return true;
}

bool validate_frame_id(const std::string & frame_id, const std::string & param, std::string & error)
{
  if (frame_id.empty()) {
    error = param + " must not be empty";
    return false;
  }
  for (const unsigned char c : frame_id) {
    const bool allowed =
      (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
      (c >= '0' && c <= '9') || c == '_' || c == '/' || c == '-' || c == '.';
    if (!allowed) {
      error = param + " contains an unsupported character (allowed: letters, digits, '_', '/', '-', '.')";
      return false;
    }
  }
  if (frame_id.front() == '/') {
    error = param + " must not start with '/'";
    return false;
  }
  if (frame_id.back() == '/') {
    error = param + " must not end with '/'";
    return false;
  }
  if (frame_id.find("//") != std::string::npos) {
    error = param + " must not contain '//'";
    return false;
  }
  return true;
}

bool validate_strings(const Config & cfg, std::string & error)
{
  if (!validate_topic_name(cfg.detections_topic, "detections_topic", error)) {
    return false;
  }
  if (!validate_topic_name(cfg.status_topic, "status_topic", error)) {
    return false;
  }
  if (!validate_topic_name(cfg.visualization_topic, "visualization_topic", error)) {
    return false;
  }
  if (!validate_frame_id(cfg.frame_id, "frame_id", error)) {
    return false;
  }
  return true;
}

std::string parameter_type_name(rclcpp::ParameterType type)
{
  switch (type) {
    case rclcpp::ParameterType::PARAMETER_NOT_SET: return "not_set";
    case rclcpp::ParameterType::PARAMETER_BOOL: return "bool";
    case rclcpp::ParameterType::PARAMETER_INTEGER: return "integer";
    case rclcpp::ParameterType::PARAMETER_DOUBLE: return "double";
    case rclcpp::ParameterType::PARAMETER_STRING: return "string";
    case rclcpp::ParameterType::PARAMETER_BYTE_ARRAY: return "byte_array";
    case rclcpp::ParameterType::PARAMETER_BOOL_ARRAY: return "bool_array";
    case rclcpp::ParameterType::PARAMETER_INTEGER_ARRAY: return "integer_array";
    case rclcpp::ParameterType::PARAMETER_DOUBLE_ARRAY: return "double_array";
    case rclcpp::ParameterType::PARAMETER_STRING_ARRAY: return "string_array";
    default: return "unknown";
  }
}

// ---------------------------------------------------------------------------
// Message helpers
// ---------------------------------------------------------------------------

bool stamp_is_zero(const builtin_interfaces::msg::Time & stamp)
{
  return stamp.sec == 0 && stamp.nanosec == 0;
}

std::string format_stamp(const builtin_interfaces::msg::Time & stamp)
{
  std::ostringstream oss;
  oss << stamp.sec << "." << std::setw(9) << std::setfill('0') << stamp.nanosec;
  return oss.str();
}

// Printable ASCII only; control characters become spaces, non-ASCII bytes '?'.
std::string ascii_sanitize(const std::string & text, std::size_t max_len = kMaxStatusFieldChars)
{
  std::string out;
  out.reserve(std::min(text.size(), max_len));
  for (const unsigned char c : text) {
    if (out.size() >= max_len) {
      break;
    }
    if (c >= 0x20 && c <= 0x7E) {
      out.push_back(static_cast<char>(c));
    } else if (c == '\n' || c == '\r' || c == '\t') {
      out.push_back(' ');
    } else {
      out.push_back('?');
    }
  }
  while (!out.empty() && out.back() == ' ') {
    out.pop_back();
  }
  return out;
}

// Unknown label codes (> 3) are rendered and reported as UNCLASSIFIED so a
// stray value cannot hide a detection.
std::uint8_t normalized_label(std::uint8_t label)
{
  switch (label) {
    case RadarDetection::LABEL_UNCLASSIFIED:
    case RadarDetection::LABEL_GROUND:
    case RadarDetection::LABEL_WIRE:
    case RadarDetection::LABEL_OBSTACLE:
      return label;
    default:
      return RadarDetection::LABEL_UNCLASSIFIED;
  }
}

Rgb base_color_for_label(std::uint8_t label)
{
  switch (normalized_label(label)) {
    case RadarDetection::LABEL_GROUND: return Rgb{0.25, 0.85, 0.35};
    case RadarDetection::LABEL_WIRE: return Rgb{1.0, 0.72, 0.15};
    case RadarDetection::LABEL_OBSTACLE: return Rgb{1.0, 0.22, 0.18};
    case RadarDetection::LABEL_UNCLASSIFIED:
    default:
      return Rgb{0.2, 0.85, 1.0};
  }
}

const char * label_name(std::uint8_t label)
{
  switch (normalized_label(label)) {
    case RadarDetection::LABEL_GROUND: return "ground";
    case RadarDetection::LABEL_WIRE: return "wire";
    case RadarDetection::LABEL_OBSTACLE: return "obstacle";
    case RadarDetection::LABEL_UNCLASSIFIED:
    default:
      return "unclassified";
  }
}

struct SourceInfo
{
  const char * header;
  const char * short_name;
};

SourceInfo source_info(std::uint8_t source_kind)
{
  switch (source_kind) {
    case RadarDetectionArray::SOURCE_SIMULATION:
      return SourceInfo{"SIMULATED DATA - NOT REAL RADAR", "SIMULATION"};
    case RadarDetectionArray::SOURCE_RECORDED_REAL:
      return SourceInfo{"RECORDED REAL CAPTURE", "RECORDED_REAL"};
    case RadarDetectionArray::SOURCE_LIVE_READ_ONLY:
      return SourceInfo{"LIVE READ ONLY", "LIVE_READ_ONLY"};
    default:
      return SourceInfo{"UNKNOWN SOURCE", "UNKNOWN"};
  }
}

geometry_msgs::msg::Point make_point(double x, double y, double z)
{
  geometry_msgs::msg::Point p;
  p.x = x;
  p.y = y;
  p.z = z;
  return p;
}

std_msgs::msg::ColorRGBA make_color(const Rgb & rgb, double alpha, double brightness = 1.0)
{
  std_msgs::msg::ColorRGBA c;
  c.r = static_cast<float>(rgb.r * brightness);
  c.g = static_cast<float>(rgb.g * brightness);
  c.b = static_cast<float>(rgb.b * brightness);
  c.a = static_cast<float>(alpha);
  return c;
}

// Marker with lifetime 0 (forever until replaced or cleared by DELETEALL).
visualization_msgs::msg::Marker make_marker(
  const std::string & ns, int32_t id, int32_t type, int32_t action,
  const std::string & frame_id, const builtin_interfaces::msg::Time & stamp)
{
  visualization_msgs::msg::Marker m;
  m.header.frame_id = frame_id;
  m.header.stamp = stamp;
  m.ns = ns;
  m.id = id;
  m.type = type;
  m.action = action;
  m.frame_locked = false;
  m.lifetime = rclcpp::Duration(0, 0);
  return m;
}

visualization_msgs::msg::Marker make_text_marker(
  const std::string & ns, int32_t id, double x, double y, double z,
  double text_height, const Rgb & rgb, const std::string & text,
  const std::string & frame_id, const builtin_interfaces::msg::Time & stamp)
{
  visualization_msgs::msg::Marker m = make_marker(
    ns, id, Marker::TEXT_VIEW_FACING, Marker::ADD, frame_id, stamp);
  m.pose.position = make_point(x, y, z);
  m.pose.orientation.w = 1.0;
  m.scale.x = 1.0;
  m.scale.y = 1.0;
  m.scale.z = text_height;
  m.color = make_color(rgb, 1.0);
  m.text = text;
  return m;
}

// ---------------------------------------------------------------------------
// Detection grouping (shared by sphere markers, labels and status text)
// ---------------------------------------------------------------------------

struct RenderableDetection
{
  const RadarDetection * detection{nullptr};
  std::uint8_t label{RadarDetection::LABEL_UNCLASSIFIED};
  double x{0.0};
  double y{0.0};
  double z{0.0};
  double range_m{0.0};
  double azimuth_deg{0.0};
};

bool is_finite_cartesian(const RadarDetection & d)
{
  return d.has_cartesian && std::isfinite(d.x) && std::isfinite(d.y) &&
         std::isfinite(d.z);
}

RenderableDetection to_renderable(const RadarDetection & d)
{
  RenderableDetection r;
  r.detection = &d;
  r.label = normalized_label(d.label);
  r.x = static_cast<double>(d.x);
  r.y = static_cast<double>(d.y);
  r.z = static_cast<double>(d.z);
  r.range_m = std::sqrt(r.x * r.x + r.y * r.y + r.z * r.z);
  double az_deg = std::atan2(r.y, r.x) * kRadToDeg;
  if (az_deg < 0.0) {
    az_deg += 360.0;
  }
  if (az_deg >= 360.0) {
    az_deg -= 360.0;
  }
  r.azimuth_deg = az_deg;
  return r;
}

// Build the list of gaps from ALL detections with a finite azimuth (cartesian
// or polar-only).  The gap computation itself lives in rd2484r_core.
std::vector<rd2484r::AzimuthGap> compute_gaps(
  const RadarDetectionArray & det, double gap_threshold_deg)
{
  std::vector<rd2484r::RadarPoint> points;
  points.reserve(det.detections.size());
  for (const auto & d : det.detections) {
    const double az = static_cast<double>(d.azimuth);
    if (!std::isfinite(az)) {
      continue;
    }
    rd2484r::RadarPoint p;
    p.range_m = static_cast<double>(d.range);
    p.azimuth_rad = az;
    p.elevation_rad = static_cast<double>(d.elevation);
    p.x_m = static_cast<double>(d.x);
    p.y_m = static_cast<double>(d.y);
    p.z_m = static_cast<double>(d.z);
    p.has_cartesian = d.has_cartesian;
    p.intensity = static_cast<double>(d.intensity);
    p.has_intensity = d.has_intensity;
    p.secondary_metric = static_cast<double>(d.secondary_metric);
    p.has_secondary_metric = d.has_secondary_metric;
    p.label = static_cast<rd2484r::Label>(normalized_label(d.label));
    p.label_known = d.label_known;
    points.push_back(p);
  }
  return rd2484r::find_azimuth_gaps(points, gap_threshold_deg);
}

// ---------------------------------------------------------------------------
// Status / legend text
// ---------------------------------------------------------------------------

std::string build_status_text(
  const RadarDetectionArray & det,
  const RadarStatus & status,
  const Config & cfg,
  const builtin_interfaces::msg::Time & stamp,
  int ring_count,
  std::size_t cartesian_count,
  std::size_t known_label_count,
  std::size_t unknown_label_code_count)
{
  const SourceInfo source = source_info(det.source_kind);
  std::ostringstream out;
  out << "DJI RD2484R | " << source.header << "\n";
  out << "source_kind " << static_cast<int>(det.source_kind) << " (" << source.short_name
      << "), simulated flag " << (det.simulated ? "true" : "false")
      << ", status source_kind " << static_cast<int>(status.source_kind) << "\n";
  out << "connected " << (status.connected ? "true" : "false")
      << ", data_valid " << (status.data_valid ? "true" : "false") << "\n";
  out << "stamp " << format_stamp(stamp) << " (detections header, markers)\n";
  out << "data_age_ms " << status.data_age_ms
      << " (reported by status, not wall clock)\n";
  out << "status stamp " << format_stamp(status.header.stamp) << "\n";
  out << "detections source_seq " << det.source_seq
      << ", points " << det.detections.size()
      << ", cartesian finite " << cartesian_count << "\n";
  out << "status source_frame_seq " << status.source_frame_seq
      << ", last_frame_points " << status.last_frame_points << "\n";
  out << "coverage " << status.observed_azimuth_bins << "/" << status.azimuth_bin_count
      << " bins observed\n";

  out << "rate ";
  if (!status.has_rate) {
    out << "n/a (has_rate=false)";
  } else if (!std::isfinite(status.measured_rate_hz)) {
    out << "n/a (has_rate=true, non-finite measured_rate_hz)";
  } else {
    out << format_compact(static_cast<double>(status.measured_rate_hz), 2) << " Hz";
  }
  out << ", packets " << status.packet_count
      << ", dropped " << status.dropped_packets
      << ", rejected " << status.rejected_packets
      << ", ignored " << status.ignored_packets << "\n";

  std::string status_message = ascii_sanitize(status.status_message);
  if (status_message.empty()) {
    status_message = "(empty)";
  }
  out << "status_message: " << status_message << "\n";
  const std::string last_error = ascii_sanitize(status.last_error);
  if (!last_error.empty()) {
    out << "last_error: " << last_error << "\n";
  }

  if (det.detections.empty()) {
    out << "classes: no detections in frame\n";
  } else if (known_label_count == 0) {
    out << "classes: UNCLASSIFIED only (0x00F0 has no class)\n";
  } else {
    out << "classes: " << known_label_count << "/" << det.detections.size()
        << " detections have label_known=true";
    if (unknown_label_code_count > 0) {
      out << ", " << unknown_label_code_count << " code(s) > 3 shown as UNCLASSIFIED";
    }
    out << "\n";
  }

  out << "configured range_max_m=" << format_compact(cfg.range_max_m, 4)
      << ", gap_threshold_deg=" << format_compact(cfg.gap_threshold_deg, 4)
      << ", ring_step_m=" << format_compact(cfg.ring_step_m, 4)
      << ", ring_count=" << ring_count
      << ", max_detection_labels=" << cfg.max_detection_labels;
  return out.str();
}

std::string build_legend_text()
{
  return
    "CLASS COLORS\n"
    "UNCLASSIFIED cyan\n"
    "GROUND green\n"
    "WIRE amber\n"
    "OBSTACLE red\n"
    "brightness = intensity if present\n"
    "markers only show where has_cartesian\n"
    "gap wedges show missing azimuth data\n"
    "azimuth ticks: degrees CCW from +X (FLU)";
}

// ---------------------------------------------------------------------------
// MarkerArray renderer
// ---------------------------------------------------------------------------

MarkerArray build_marker_array(
  const RadarDetectionArray & det,
  const RadarStatus & status,
  const Config & cfg,
  const builtin_interfaces::msg::Time & stamp)
{
  MarkerArray array;
  const std::string & frame_id = cfg.frame_id;
  const double range_max_m = cfg.range_max_m;
  const int ring_count = compute_ring_count(range_max_m, cfg.ring_step_m);
  array.markers.reserve(
    static_cast<std::size_t>(
      2 + 3 * ring_count + 1 + 12 + 4 + std::max(0, cfg.max_detection_labels) + 16));

  // 1) Clear every marker previously published on this topic.
  {
    Marker clear = make_marker(
      kNsDelete, 0, Marker::ARROW, Marker::DELETEALL, frame_id, stamp);
    clear.pose.orientation.w = 1.0;
    array.markers.push_back(std::move(clear));
  }

  // 2) Radar geometry: concentric range rings (181 points each, 2 deg step).
  for (int k = 1; k <= ring_count; ++k) {
    const double radius = static_cast<double>(k) * cfg.ring_step_m;
    Marker ring = make_marker(
      kNsGeometry, k - 1, Marker::LINE_STRIP, Marker::ADD, frame_id, stamp);
    ring.pose.orientation.w = 1.0;
    ring.scale.x = 0.04;
    ring.color = make_color(kGridColor, 0.8);
    ring.points.reserve(181);
    for (int i = 0; i < 181; ++i) {
      const double angle_rad = static_cast<double>(i * 2) * kDegToRad;
      ring.points.push_back(
        make_point(radius * std::cos(angle_rad), radius * std::sin(angle_rad), 0.0));
    }
    array.markers.push_back(std::move(ring));
  }

  // 3) Twelve spokes every 30 deg as one LINE_LIST (dim).
  {
    Marker spokes = make_marker(
      kNsGeometry, kSpokesMarkerId, Marker::LINE_LIST, Marker::ADD, frame_id, stamp);
    spokes.pose.orientation.w = 1.0;
    spokes.scale.x = 0.02;
    spokes.color = make_color(kGridColor, 0.32);
    spokes.points.reserve(24);
    for (int k = 0; k < 12; ++k) {
      const double angle_rad = static_cast<double>(k * 30) * kDegToRad;
      spokes.points.push_back(make_point(0.0, 0.0, 0.0));
      spokes.points.push_back(
        make_point(
          range_max_m * std::cos(angle_rad), range_max_m * std::sin(angle_rad), 0.0));
    }
    array.markers.push_back(std::move(spokes));
  }

  // 4) Range ring labels at azimuth ~5 deg.
  for (int k = 1; k <= ring_count; ++k) {
    const double radius = static_cast<double>(k) * cfg.ring_step_m;
    const double angle_rad = 5.0 * kDegToRad;
    array.markers.push_back(
      make_text_marker(
        kNsRangeLabels, k - 1,
        radius * std::cos(angle_rad), radius * std::sin(angle_rad), 0.1,
        0.8, Rgb{1.0, 1.0, 1.0}, format_compact(radius) + " m",
        frame_id, stamp));
  }

  // 5) Azimuth ticks every 30 deg outside the outer range ring.
  for (int k = 0; k < 12; ++k) {
    const int deg = k * 30;
    const double angle_rad = static_cast<double>(deg) * kDegToRad;
    const double radius = range_max_m * 1.035;
    array.markers.push_back(
      make_text_marker(
        kNsAzimuthLabels, k,
        radius * std::cos(angle_rad), radius * std::sin(angle_rad), 0.1,
        0.75, kAzimuthTickColor, std::to_string(deg) + "deg",
        frame_id, stamp));
  }

  // 6) Detection classification: only has_cartesian detections with finite
  //    x/y/z take part in point, label and status rendering.
  std::array<std::vector<RenderableDetection>, 4> by_label;
  std::vector<RenderableDetection> renderable;
  renderable.reserve(det.detections.size());
  std::size_t cartesian_count = 0;
  std::size_t known_label_count = 0;
  std::size_t unknown_label_code_count = 0;
  for (const auto & d : det.detections) {
    if (!is_finite_cartesian(d)) {
      continue;
    }
    ++cartesian_count;
    if (d.label_known) {
      ++known_label_count;
    }
    if (d.label > RadarDetection::LABEL_OBSTACLE) {
      ++unknown_label_code_count;
    }
    RenderableDetection r = to_renderable(d);
    by_label[r.label].push_back(r);
    renderable.push_back(r);
  }

  // 7) One SPHERE_LIST per present label, id == label enum (0..3).
  static constexpr std::array<std::uint8_t, 4> kLabelOrder{
    RadarDetection::LABEL_UNCLASSIFIED,
    RadarDetection::LABEL_GROUND,
    RadarDetection::LABEL_WIRE,
    RadarDetection::LABEL_OBSTACLE};
  for (const std::uint8_t label : kLabelOrder) {
    const auto & group = by_label[label];
    if (group.empty()) {
      continue;
    }
    double intensity_min = std::numeric_limits<double>::infinity();
    double intensity_max = -std::numeric_limits<double>::infinity();
    bool has_any_intensity = false;
    for (const auto & r : group) {
      const RadarDetection & d = *r.detection;
      if (d.has_intensity && std::isfinite(d.intensity)) {
        const double value = static_cast<double>(d.intensity);
        intensity_min = std::min(intensity_min, value);
        intensity_max = std::max(intensity_max, value);
        has_any_intensity = true;
      }
    }
    const double spread = intensity_max - intensity_min;

    const Rgb base = base_color_for_label(label);
    const double diameter =
      (label == RadarDetection::LABEL_GROUND) ? 0.22 : 0.4;

    Marker m = make_marker(
      kNsDetections, static_cast<int32_t>(label), Marker::SPHERE_LIST,
      Marker::ADD, frame_id, stamp);
    m.pose.orientation.w = 1.0;
    m.scale.x = diameter;
    m.scale.y = diameter;
    m.scale.z = diameter;
    m.color = make_color(base, 0.95);
    m.points.reserve(group.size());
    m.colors.reserve(group.size());
    for (const auto & r : group) {
      const RadarDetection & d = *r.detection;
      double brightness = 1.0;
      if (has_any_intensity && spread > 0.0 && d.has_intensity &&
        std::isfinite(d.intensity))
      {
        const double t = std::clamp(
          (static_cast<double>(d.intensity) - intensity_min) / spread, 0.0, 1.0);
        brightness = 0.55 + 0.45 * t;
      }
      m.points.push_back(make_point(r.x, r.y, r.z));
      m.colors.push_back(make_color(base, 0.95, brightness));
    }
    array.markers.push_back(std::move(m));
  }

  // 8) Detection labels: up to max_detection_labels, evenly spaced in azimuth
  //    order (0 = +X, CCW), computed from the finite cartesian detections.
  if (cfg.max_detection_labels > 0 && !renderable.empty()) {
    std::stable_sort(
      renderable.begin(), renderable.end(),
      [](const RenderableDetection & a, const RenderableDetection & b) {
        return a.azimuth_deg < b.azimuth_deg;
      });
    const std::size_t total = renderable.size();
    const std::size_t wanted = std::min<std::size_t>(
      static_cast<std::size_t>(cfg.max_detection_labels), total);
    for (std::size_t j = 0; j < wanted; ++j) {
      const std::size_t index = (j * total) / wanted;
      const RenderableDetection & r = renderable[index];
      std::ostringstream text;
      text << "R " << std::fixed << std::setprecision(1) << r.range_m << "m A "
           << (static_cast<int>(std::lround(r.azimuth_deg)) % 360) << "deg";
      if (r.detection->label_known) {
        text << " " << label_name(r.label);
      }
      array.markers.push_back(
        make_text_marker(
          kNsDetectionLabels, static_cast<int32_t>(j),
          r.x, r.y, r.z + 0.8,
          0.75, base_color_for_label(r.label), text.str(),
          frame_id, stamp));
    }
  }

  // 9) Honest no-data wedges from the core's nearest-echo gap finder.
  const std::vector<rd2484r::AzimuthGap> gaps = compute_gaps(det, cfg.gap_threshold_deg);
  const double wedge_radius = range_max_m * 0.985;
  for (std::size_t i = 0; i < gaps.size(); ++i) {
    const rd2484r::AzimuthGap & gap = gaps[i];
    if (!(gap.width_deg > cfg.gap_threshold_deg) || !std::isfinite(gap.width_deg)) {
      continue;
    }
    const int32_t id = kGapIdOffset + static_cast<int32_t>(i);
    int steps = static_cast<int>(std::ceil(gap.width_deg / 1.0));
    steps = std::clamp(steps, 1, 360);

    Marker wedge = make_marker(
      kNsNoData, id, Marker::TRIANGLE_LIST, Marker::ADD, frame_id, stamp);
    wedge.pose.orientation.w = 1.0;
    wedge.scale.x = 1.0;
    wedge.scale.y = 1.0;
    wedge.scale.z = 1.0;
    wedge.color = make_color(kGapColor, 0.20);
    wedge.points.reserve(static_cast<std::size_t>(steps) * 3);
    for (int s = 0; s < steps; ++s) {
      const double a0_deg =
        gap.start_deg + gap.width_deg * (static_cast<double>(s) / steps);
      const double a1_deg =
        gap.start_deg + gap.width_deg * (static_cast<double>(s + 1) / steps);
      const double a0 = a0_deg * kDegToRad;
      const double a1 = a1_deg * kDegToRad;
      wedge.points.push_back(make_point(0.0, 0.0, -0.03));
      wedge.points.push_back(
        make_point(wedge_radius * std::cos(a0), wedge_radius * std::sin(a0), -0.03));
      wedge.points.push_back(
        make_point(wedge_radius * std::cos(a1), wedge_radius * std::sin(a1), -0.03));
    }
    array.markers.push_back(std::move(wedge));

    const double mid_deg = gap.start_deg + gap.width_deg * 0.5;
    const double mid = mid_deg * kDegToRad;
    const double label_radius = range_max_m * 0.55;
    std::ostringstream text;
    text << "NO DATA " << std::fixed << std::setprecision(1) << gap.width_deg << "deg";
    array.markers.push_back(
      make_text_marker(
        kNsNoDataLabels, id,
        label_radius * std::cos(mid), label_radius * std::sin(mid), 0.2,
        1.0, kGapLabelColor, text.str(),
        frame_id, stamp));
  }

  // 10) Status text block (top-left) and legend (top-right), positioned
  //     relative to the currently configured maximum range.
  const std::string status_text = build_status_text(
    det, status, cfg, stamp, ring_count, cartesian_count,
    known_label_count, unknown_label_code_count);
  array.markers.push_back(
    make_text_marker(
      kNsStatusText, 0, -0.62 * range_max_m, 1.02 * range_max_m, 1.5,
      0.85, Rgb{1.0, 1.0, 1.0}, status_text, frame_id, stamp));
  array.markers.push_back(
    make_text_marker(
      kNsLegendText, 0, 0.62 * range_max_m, 1.02 * range_max_m, 1.5,
      0.8, kLegendColor, build_legend_text(), frame_id, stamp));

  return array;
}

// ---------------------------------------------------------------------------
// ROS 2 node
// ---------------------------------------------------------------------------

class MarkerPublisherNode : public rclcpp::Node
{
public:
  MarkerPublisherNode()
  : rclcpp::Node("marker_publisher")
  {
    Config cfg;
    cfg.detections_topic = declare_parameter<std::string>(
      "detections_topic", cfg.detections_topic);
    cfg.status_topic = declare_parameter<std::string>(
      "status_topic", cfg.status_topic);
    cfg.visualization_topic = declare_parameter<std::string>(
      "visualization_topic", cfg.visualization_topic);
    cfg.frame_id = declare_parameter<std::string>("frame_id", cfg.frame_id);
    cfg.range_max_m = declare_parameter<double>("range_max_m", cfg.range_max_m);
    cfg.ring_step_m = declare_parameter<double>("ring_step_m", cfg.ring_step_m);
    cfg.gap_threshold_deg = declare_parameter<double>(
      "gap_threshold_deg", cfg.gap_threshold_deg);
    const int64_t raw_max_detection_labels = declare_parameter<int64_t>(
      "max_detection_labels", static_cast<int64_t>(cfg.max_detection_labels));
    if (raw_max_detection_labels < 0 || raw_max_detection_labels > 64) {
      throw std::invalid_argument(
              "invalid marker_publisher configuration: max_detection_labels must be in "
              "[0, 64] (got " + std::to_string(raw_max_detection_labels) + ")");
    }
    cfg.max_detection_labels = static_cast<int>(raw_max_detection_labels);

    std::string error;
    if (!validate_strings(cfg, error) || !validate_limits(cfg, error)) {
      throw std::invalid_argument("invalid marker_publisher configuration: " + error);
    }
    config_ = cfg;

    visualization_publisher_ = create_publisher<MarkerArray>(
      cfg.visualization_topic, rclcpp::QoS(rclcpp::KeepLast(5)).reliable());

    detections_subscription_ = create_subscription<RadarDetectionArray>(
      cfg.detections_topic, rclcpp::SensorDataQoS(),
      [this](const RadarDetectionArray & msg) {on_detections(msg); });
    status_subscription_ = create_subscription<RadarStatus>(
      cfg.status_topic, rclcpp::SensorDataQoS(),
      [this](const RadarStatus & msg) {on_status(msg); });

    parameter_callback_handle_ = add_on_set_parameters_callback(
      [this](const std::vector<rclcpp::Parameter> & parameters) {
        return on_set_parameters(parameters);
      });

    RCLCPP_INFO(
      get_logger(),
      "marker_publisher: detections=%s status=%s visualization=%s frame_id=%s "
      "range_max_m=%.3f ring_step_m=%.3f gap_threshold_deg=%.3f max_detection_labels=%d",
      config_.detections_topic.c_str(), config_.status_topic.c_str(),
      config_.visualization_topic.c_str(), config_.frame_id.c_str(),
      config_.range_max_m, config_.ring_step_m, config_.gap_threshold_deg,
      config_.max_detection_labels);
  }

  ~MarkerPublisherNode() override
  {
    // Drop the callback before the node (and its mutex) goes away.
    parameter_callback_handle_.reset();
    std::lock_guard<std::mutex> lock(state_mutex_);
    detections_subscription_.reset();
    status_subscription_.reset();
    visualization_publisher_.reset();
  }

private:
  void on_detections(const RadarDetectionArray & msg)
  {
    std::lock_guard<std::mutex> lock(state_mutex_);
    latest_detections_ = msg;
    publish_latest_locked();
  }

  void on_status(const RadarStatus & msg)
  {
    std::lock_guard<std::mutex> lock(state_mutex_);
    latest_status_ = msg;
    publish_latest_locked();
  }

  // Caller must hold state_mutex_.
  void publish_latest_locked()
  {
    if (!latest_detections_.has_value() || !latest_status_.has_value() ||
      !visualization_publisher_)
    {
      return;
    }
    const RadarDetectionArray & det = *latest_detections_;
    const RadarStatus & status = *latest_status_;

    builtin_interfaces::msg::Time stamp = det.header.stamp;
    if (stamp_is_zero(stamp)) {
      const int64_t ns = now().nanoseconds();
      int64_t sec = ns / 1000000000LL;
      int64_t nsec = ns % 1000000000LL;
      if (nsec < 0) {
        nsec += 1000000000LL;
        sec -= 1;
      }
      stamp.sec = static_cast<int32_t>(sec);
      stamp.nanosec = static_cast<uint32_t>(nsec);
    }

    MarkerArray array = build_marker_array(det, status, config_, stamp);
    visualization_publisher_->publish(array);
  }

  rcl_interfaces::msg::SetParametersResult on_set_parameters(
    const std::vector<rclcpp::Parameter> & parameters)
  {
    rcl_interfaces::msg::SetParametersResult result;
    result.successful = true;

    std::lock_guard<std::mutex> lock(state_mutex_);
    Config candidate = config_;
    bool limits_changed = false;

    for (const auto & parameter : parameters) {
      const std::string & name = parameter.get_name();

      if (name == "range_max_m" || name == "ring_step_m" ||
        name == "gap_threshold_deg")
      {
        if (parameter.get_type() != rclcpp::ParameterType::PARAMETER_DOUBLE) {
          result.successful = false;
          result.reason = name + " must be a double parameter (got " +
            parameter_type_name(parameter.get_type()) + "); change rejected";
          return result;
        }
        const double value = parameter.as_double();
        if (name == "range_max_m") {
          candidate.range_max_m = value;
        } else if (name == "ring_step_m") {
          candidate.ring_step_m = value;
        } else {
          candidate.gap_threshold_deg = value;
        }
        limits_changed = true;
      } else if (name == "max_detection_labels") {
        if (parameter.get_type() != rclcpp::ParameterType::PARAMETER_INTEGER) {
          result.successful = false;
          result.reason =
            "max_detection_labels must be an integer parameter (got " +
            parameter_type_name(parameter.get_type()) + "); change rejected";
          return result;
        }
        const int64_t raw = parameter.as_int();
        if (raw < 0 || raw > 64) {
          result.successful = false;
          result.reason = "max_detection_labels must be in [0, 64] (got " +
            std::to_string(raw) + "); change rejected";
          return result;
        }
        candidate.max_detection_labels = static_cast<int>(raw);
        limits_changed = true;
      } else if (
        name == "detections_topic" || name == "status_topic" ||
        name == "visualization_topic" || name == "frame_id")
      {
        result.successful = false;
        result.reason = name +
          " is not dynamically reconfigurable; restart the node to change it";
        return result;
      }
      // Unrelated parameters are left to rclcpp's own validation.
    }

    if (!limits_changed) {
      return result;
    }

    std::string error;
    if (!validate_limits(candidate, error)) {
      result.successful = false;
      result.reason = error + "; change rejected";
      return result;
    }

    config_ = candidate;
    RCLCPP_INFO(
      get_logger(),
      "marker_publisher: parameters updated range_max_m=%.3f ring_step_m=%.3f "
      "gap_threshold_deg=%.3f max_detection_labels=%d; re-rendering latest state",
      config_.range_max_m, config_.ring_step_m, config_.gap_threshold_deg,
      config_.max_detection_labels);
    publish_latest_locked();
    return result;
  }

  Config config_;
  std::mutex state_mutex_;
  std::optional<RadarDetectionArray> latest_detections_;
  std::optional<RadarStatus> latest_status_;
  rclcpp::Publisher<MarkerArray>::SharedPtr visualization_publisher_;
  rclcpp::Subscription<RadarDetectionArray>::SharedPtr detections_subscription_;
  rclcpp::Subscription<RadarStatus>::SharedPtr status_subscription_;
  // Type-erased handle: rclcpp versions differ in the callback handle's name
  // (OnSetParametersCallbackHandle vs ParameterCallbackHandle).  A
  // shared_ptr<void> keeps the cookie alive until reset without depending on it.
  std::shared_ptr<void> parameter_callback_handle_;
};

}  // namespace

int main(int argc, char ** argv)
{
  rclcpp::init(argc, argv);
  int return_code = 0;
  try {
    auto node = std::make_shared<MarkerPublisherNode>();
    rclcpp::spin(node);
  } catch (const std::exception & ex) {
    RCLCPP_ERROR(
      rclcpp::get_logger("marker_publisher"),
      "marker_publisher failed to start: %s", ex.what());
    return_code = 1;
  }
  rclcpp::shutdown();
  return return_code;
}
