// Copyright 2026 dji_rd2484r_ros2 contributors. MIT License.
//
// pointcloud_publisher: converts finite has_cartesian detections of
// RadarDetectionArray into sensor_msgs/PointCloud2 (ROS 2 Lyrical).
//
// Honesty rules implemented here:
//   * Only detections with has_cartesian == true and finite x/y/z are
//     published.  Polar-only detections are never converted into estimated
//     XYZ points here (that derivation belongs to the driver/core).
//   * A cloud is published only if at least one valid point exists; an empty
//     or synthetic cloud is never emitted.
//   * Missing intensity is encoded as NaN (matching is_dense=false); it is
//     never replaced by a fabricated zero.
//   * If target_frame is set and differs from the detections header frame, the
//     points are rigidly transformed with the latest TF (100 ms lookup
//     timeout).  On lookup failure the cloud is skipped and a throttled WARN
//     is logged.

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <memory>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "rclcpp/rclcpp.hpp"

#include "rcl_interfaces/msg/set_parameters_result.hpp"
#include "geometry_msgs/msg/quaternion.hpp"
#include "geometry_msgs/msg/transform_stamped.hpp"
#include "sensor_msgs/msg/point_cloud2.hpp"
#include "sensor_msgs/msg/point_field.hpp"

#include "tf2/exceptions.hpp"
#include "tf2/time.hpp"
#include "tf2_ros/buffer.hpp"
#include "tf2_ros/transform_listener.hpp"

#include "dji_rd2484r_msgs/msg/radar_detection.hpp"
#include "dji_rd2484r_msgs/msg/radar_detection_array.hpp"

namespace
{

constexpr uint32_t kPointStep = 16;  // x, y, z, intensity as float32 (little endian)
constexpr uint32_t kFieldCount = 4;
constexpr double kTransformTimeoutSec = 0.1;
constexpr int64_t kTfWarnThrottleMs = 2000;

bool stamp_is_zero(const builtin_interfaces::msg::Time & stamp)
{
  return stamp.sec == 0 && stamp.nanosec == 0;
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

// target_frame may be empty (keep the detections header frame).
bool validate_target_frame(const std::string & frame_id, std::string & error)
{
  if (frame_id.empty()) {
    return true;
  }
  for (const unsigned char c : frame_id) {
    const bool allowed =
      (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
      (c >= '0' && c <= '9') || c == '_' || c == '/' || c == '-' || c == '.';
    if (!allowed) {
      error = "target_frame contains an unsupported character "
        "(allowed: letters, digits, '_', '/', '-', '.')";
      return false;
    }
  }
  if (frame_id.front() == '/') {
    error = "target_frame must not start with '/'";
    return false;
  }
  if (frame_id.back() == '/') {
    error = "target_frame must not end with '/'";
    return false;
  }
  if (frame_id.find("//") != std::string::npos) {
    error = "target_frame must not contain '//'";
    return false;
  }
  return true;
}

// Rotate v by quaternion q (x, y, z, w):  v' = v + 2*w*(u x v) + 2*(u x (u x v)).
// The quaternion is normalised defensively; a degenerate quaternion is
// treated as identity.
std::array<double, 3> rotate_by_quaternion(
  const geometry_msgs::msg::Quaternion & q, double vx, double vy, double vz)
{
  double qx = q.x;
  double qy = q.y;
  double qz = q.z;
  double qw = q.w;
  const double norm = std::sqrt(qx * qx + qy * qy + qz * qz + qw * qw);
  if (std::isfinite(norm) && norm > 0.0) {
    qx /= norm;
    qy /= norm;
    qz /= norm;
    qw /= norm;
  } else {
    qx = 0.0;
    qy = 0.0;
    qz = 0.0;
    qw = 1.0;
  }
  const double tx = 2.0 * (qy * vz - qz * vy);
  const double ty = 2.0 * (qz * vx - qx * vz);
  const double tz = 2.0 * (qx * vy - qy * vx);
  return {
    vx + qw * tx + (qy * tz - qz * ty),
    vy + qw * ty + (qz * tx - qx * tz),
    vz + qw * tz + (qx * ty - qy * tx)};
}

void fill_field(
  sensor_msgs::msg::PointField & field, const std::string & name, uint32_t offset)
{
  field.name = name;
  field.offset = offset;
  field.datatype = sensor_msgs::msg::PointField::FLOAT32;
  field.count = 1;
}

struct CloudPoint
{
  float x;
  float y;
  float z;
  float intensity;
};

class PointCloudPublisherNode : public rclcpp::Node
{
public:
  PointCloudPublisherNode()
  : rclcpp::Node("pointcloud_publisher")
  {
    detections_topic_ = declare_parameter<std::string>(
      "detections_topic", "/dji_radar/detections");
    points_topic_ = declare_parameter<std::string>(
      "points_topic", "/dji_radar/points");
    target_frame_ = declare_parameter<std::string>("target_frame", "");

    std::string error;
    if (!validate_topic_name(detections_topic_, "detections_topic", error) ||
      !validate_topic_name(points_topic_, "points_topic", error) ||
      !validate_target_frame(target_frame_, error))
    {
      throw std::invalid_argument("invalid pointcloud_publisher configuration: " + error);
    }

    publisher_ = create_publisher<sensor_msgs::msg::PointCloud2>(
      points_topic_, rclcpp::QoS(rclcpp::KeepLast(10)).reliable());

    if (!target_frame_.empty()) {
      tf_buffer_ = std::make_unique<tf2_ros::Buffer>(get_clock());
      // The listener runs its own executor thread and marks the buffer as
      // having a dedicated thread, which is required for lookup timeouts.
      tf_listener_ = std::make_shared<tf2_ros::TransformListener>(*tf_buffer_);
    }

    subscription_ = create_subscription<dji_rd2484r_msgs::msg::RadarDetectionArray>(
      detections_topic_, rclcpp::SensorDataQoS(),
      [this](const dji_rd2484r_msgs::msg::RadarDetectionArray & msg) {
        on_detections(msg);
      });

    parameter_callback_handle_ = add_on_set_parameters_callback(
      [this](const std::vector<rclcpp::Parameter> & parameters) {
        return on_set_parameters(parameters);
      });

    RCLCPP_INFO(
      get_logger(),
      "pointcloud_publisher: detections=%s points=%s target_frame='%s' "
      "(empty target_frame keeps the detections frame; TF %s)",
      detections_topic_.c_str(), points_topic_.c_str(), target_frame_.c_str(),
      target_frame_.empty() ? "disabled" : "enabled");
  }

  ~PointCloudPublisherNode() override
  {
    parameter_callback_handle_.reset();
    subscription_.reset();
    publisher_.reset();
    tf_listener_.reset();
    tf_buffer_.reset();
  }

private:
  void on_detections(const dji_rd2484r_msgs::msg::RadarDetectionArray & msg)
  {
    std::vector<CloudPoint> points;
    points.reserve(msg.detections.size());
    for (const auto & detection : msg.detections) {
      if (!detection.has_cartesian) {
        continue;
      }
      if (!std::isfinite(detection.x) || !std::isfinite(detection.y) ||
        !std::isfinite(detection.z))
      {
        continue;
      }
      CloudPoint point;
      point.x = detection.x;
      point.y = detection.y;
      point.z = detection.z;
      // Missing intensity is represented by NaN, never by a fabricated value.
      point.intensity = detection.has_intensity ?
        detection.intensity : std::numeric_limits<float>::quiet_NaN();
      points.push_back(point);
    }

    // Never publish an empty / synthetic cloud for polar-only frames.
    if (points.empty()) {
      return;
    }

    const std::string & source_frame = msg.header.frame_id;
    const bool need_transform = !target_frame_.empty() && target_frame_ != source_frame;

    if (need_transform) {
      if (source_frame.empty()) {
        RCLCPP_WARN_THROTTLE(
          get_logger(), *get_clock(), kTfWarnThrottleMs,
          "pointcloud_publisher: detections header.frame_id is empty while "
          "target_frame='%s'; skipping point cloud",
          target_frame_.c_str());
        return;
      }
      if (!tf_buffer_) {
        RCLCPP_WARN_THROTTLE(
          get_logger(), *get_clock(), kTfWarnThrottleMs,
          "pointcloud_publisher: TF buffer unavailable for target_frame='%s'; "
          "skipping point cloud", target_frame_.c_str());
        return;
      }

      geometry_msgs::msg::TransformStamped transform;
      try {
        transform = tf_buffer_->lookupTransform(
          target_frame_, source_frame, tf2::TimePointZero,
          tf2::durationFromSec(kTransformTimeoutSec));
      } catch (const tf2::TransformException & ex) {
        RCLCPP_WARN_THROTTLE(
          get_logger(), *get_clock(), kTfWarnThrottleMs,
          "pointcloud_publisher: TF lookup '%s' <- '%s' failed: %s; "
          "skipping point cloud",
          target_frame_.c_str(), source_frame.c_str(), ex.what());
        return;
      }

      const auto & translation = transform.transform.translation;
      const auto & rotation = transform.transform.rotation;
      for (auto & point : points) {
        const std::array<double, 3> rotated = rotate_by_quaternion(
          rotation, point.x, point.y, point.z);
        point.x = static_cast<float>(rotated[0] + translation.x);
        point.y = static_cast<float>(rotated[1] + translation.y);
        point.z = static_cast<float>(rotated[2] + translation.z);
      }
    }

    auto cloud = std::make_shared<sensor_msgs::msg::PointCloud2>();
    if (stamp_is_zero(msg.header.stamp)) {
      cloud->header.stamp = now();
    } else {
      cloud->header.stamp = msg.header.stamp;
    }
    cloud->header.frame_id = target_frame_.empty() ? source_frame : target_frame_;
    cloud->height = 1;
    cloud->width = static_cast<uint32_t>(points.size());
    cloud->is_bigendian = false;
    cloud->point_step = kPointStep;
    cloud->row_step = kPointStep * cloud->width;
    cloud->fields.resize(kFieldCount);
    fill_field(cloud->fields[0], "x", 0);
    fill_field(cloud->fields[1], "y", 4);
    fill_field(cloud->fields[2], "z", 8);
    fill_field(cloud->fields[3], "intensity", 12);

    bool all_finite = true;
    cloud->data.resize(static_cast<std::size_t>(cloud->row_step));
    for (std::size_t i = 0; i < points.size(); ++i) {
      const CloudPoint & point = points[i];
      if (!std::isfinite(point.x) || !std::isfinite(point.y) ||
        !std::isfinite(point.z) || !std::isfinite(point.intensity))
      {
        all_finite = false;
      }
      const float values[4] = {point.x, point.y, point.z, point.intensity};
      std::memcpy(
        cloud->data.data() + i * static_cast<std::size_t>(kPointStep),
        values, sizeof(values));
    }
    cloud->is_dense = all_finite;

    publisher_->publish(*cloud);
  }

  rcl_interfaces::msg::SetParametersResult on_set_parameters(
    const std::vector<rclcpp::Parameter> & parameters)
  {
    rcl_interfaces::msg::SetParametersResult result;
    result.successful = true;
    for (const auto & parameter : parameters) {
      const std::string & name = parameter.get_name();
      if (name == "detections_topic" || name == "points_topic" ||
        name == "target_frame")
      {
        // Subscriptions / TF setup are bound once at construction time;
        // rejecting runtime edits avoids silently divergent behaviour.
        result.successful = false;
        result.reason = name +
          " is not dynamically reconfigurable; restart the node to change it";
        return result;
      }
    }
    return result;
  }

  std::string detections_topic_;
  std::string points_topic_;
  std::string target_frame_;
  rclcpp::Publisher<sensor_msgs::msg::PointCloud2>::SharedPtr publisher_;
  rclcpp::Subscription<dji_rd2484r_msgs::msg::RadarDetectionArray>::SharedPtr subscription_;
  std::unique_ptr<tf2_ros::Buffer> tf_buffer_;
  std::shared_ptr<tf2_ros::TransformListener> tf_listener_;
  // Type-erased to stay compatible across rclcpp callback-handle renames.
  std::shared_ptr<void> parameter_callback_handle_;
};

}  // namespace

int main(int argc, char ** argv)
{
  rclcpp::init(argc, argv);
  int return_code = 0;
  try {
    auto node = std::make_shared<PointCloudPublisherNode>();
    rclcpp::spin(node);
  } catch (const std::exception & ex) {
    RCLCPP_ERROR(
      rclcpp::get_logger("pointcloud_publisher"),
      "pointcloud_publisher failed to start: %s", ex.what());
    return_code = 1;
  }
  rclcpp::shutdown();
  return return_code;
}
