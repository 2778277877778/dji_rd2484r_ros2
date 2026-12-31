#include <algorithm>
#include <chrono>
#include <cstdint>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "rclcpp/rclcpp.hpp"
#include "diagnostic_msgs/msg/diagnostic_array.hpp"
#include "diagnostic_msgs/msg/diagnostic_status.hpp"
#include "diagnostic_msgs/msg/key_value.hpp"
#include "dji_rd2484r_msgs/msg/radar_status.hpp"

namespace rd2484r_driver
{

class DiagnosticsNode : public rclcpp::Node
{
public:
  DiagnosticsNode()
  : rclcpp::Node("diagnostics_node")
  {
    declare_parameter<std::string>("status_topic", "/dji_radar/status");
    declare_parameter<std::string>("diagnostics_topic", "/diagnostics");
    declare_parameter<std::int64_t>("status_timeout_ms", 3000);
    status_topic_ = get_parameter("status_topic").as_string();
    diagnostics_topic_ = get_parameter("diagnostics_topic").as_string();
    const auto timeout = get_parameter("status_timeout_ms").as_int();
    status_timeout_ms_ = static_cast<std::uint32_t>(
      std::max<std::int64_t>(100, std::min<std::int64_t>(timeout, 600000)));

    auto sub_qos = rclcpp::QoS(10).reliable();
    auto pub_qos = rclcpp::QoS(10).reliable();
    subscription_ = create_subscription<dji_rd2484r_msgs::msg::RadarStatus>(
      status_topic_, sub_qos,
      [this](dji_rd2484r_msgs::msg::RadarStatus::ConstSharedPtr msg) {
        last_status_ = std::make_shared<dji_rd2484r_msgs::msg::RadarStatus>(*msg);
        last_status_received_ = std::chrono::steady_clock::now();
        has_status_ = true;
      });
    publisher_ = create_publisher<diagnostic_msgs::msg::DiagnosticArray>(
      diagnostics_topic_, pub_qos);
    timer_ = create_wall_timer(std::chrono::milliseconds(1000), [this]() {publish_diagnostics();});
    RCLCPP_INFO(
      get_logger(), "diagnostics_node started: status=%s diagnostics=%s timeout=%ums",
      status_topic_.c_str(), diagnostics_topic_.c_str(), status_timeout_ms_);
  }

private:
  static void add_value(
    diagnostic_msgs::msg::DiagnosticStatus & status, const std::string & key,
    const std::string & value)
  {
    diagnostic_msgs::msg::KeyValue kv;
    kv.key = key;
    kv.value = value;
    status.values.push_back(std::move(kv));
  }

  void publish_diagnostics()
  {
    const auto now_steady = std::chrono::steady_clock::now();
    diagnostic_msgs::msg::DiagnosticArray array;
    array.header.stamp = now();
    diagnostic_msgs::msg::DiagnosticStatus status;
    status.name = "dji_rd2484r: radar";
    status.hardware_id = "rd2484r";
    status.level = diagnostic_msgs::msg::DiagnosticStatus::OK;
    status.message = "OK";

    if (!has_status_ || !last_status_) {
      status.level = diagnostic_msgs::msg::DiagnosticStatus::ERROR;
      status.message = "No radar status received yet";
      add_value(status, "connected", "false");
      add_value(status, "data_valid", "false");
      add_value(status, "source_topic", status_topic_);
      add_value(status, "last_error", "no status message");
    } else {
      const auto & s = *last_status_;
      const auto age_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
        now_steady - last_status_received_).count();
      if (age_ms > static_cast<std::int64_t>(status_timeout_ms_)) {
        status.level = diagnostic_msgs::msg::DiagnosticStatus::ERROR;
        status.message = "Radar status timeout: no status for " + std::to_string(age_ms) +
          " ms (limit " + std::to_string(status_timeout_ms_) + " ms)";
      } else if (!s.connected) {
        status.level = diagnostic_msgs::msg::DiagnosticStatus::ERROR;
        status.message = "Radar transport disconnected: " + s.status_message;
      } else if (!s.data_valid) {
        status.level = diagnostic_msgs::msg::DiagnosticStatus::WARN;
        status.message = "Connected but no valid recent data: " + s.status_message;
      } else if (s.dropped_packets > 0U || s.rejected_packets > 0U) {
        status.level = diagnostic_msgs::msg::DiagnosticStatus::WARN;
        status.message = "Data valid with loss/rejections: " + s.status_message;
      } else {
        status.level = diagnostic_msgs::msg::DiagnosticStatus::OK;
        status.message = s.status_message;
      }
      if (status.level == diagnostic_msgs::msg::DiagnosticStatus::OK && !s.last_error.empty()) {
        status.level = diagnostic_msgs::msg::DiagnosticStatus::WARN;
        status.message += " | last_error: " + s.last_error;
      }
      add_value(status, "source_kind", std::to_string(static_cast<unsigned>(s.source_kind)));
      add_value(status, "simulated", s.simulated ? "true" : "false");
      add_value(status, "connected", s.connected ? "true" : "false");
      add_value(status, "data_valid", s.data_valid ? "true" : "false");
      add_value(status, "packet_count", std::to_string(s.packet_count));
      add_value(status, "dropped_packets", std::to_string(s.dropped_packets));
      add_value(status, "rejected_packets", std::to_string(s.rejected_packets));
      add_value(status, "ignored_packets", std::to_string(s.ignored_packets));
      add_value(status, "source_frame_seq", std::to_string(s.source_frame_seq));
      add_value(status, "last_frame_points", std::to_string(s.last_frame_points));
      add_value(status, "observed_azimuth_bins", std::to_string(s.observed_azimuth_bins));
      add_value(status, "azimuth_bin_count", std::to_string(s.azimuth_bin_count));
      add_value(status, "data_age_ms", std::to_string(s.data_age_ms));
      add_value(status, "msg_age_ms", std::to_string(age_ms));
      add_value(
        status, "measured_rate_hz",
        s.has_rate ? std::to_string(s.measured_rate_hz) : std::string("n/a"));
      add_value(status, "last_error", s.last_error);
      add_value(status, "status_topic", status_topic_);
    }

    const std::uint8_t level = status.level;
    array.status.push_back(std::move(status));
    publisher_->publish(array);

    if (level == diagnostic_msgs::msg::DiagnosticStatus::OK) {
      RCLCPP_INFO_THROTTLE(get_logger(), *get_clock(), 2000, "diagnostics OK: %s", status_topic_.c_str());
    } else if (level == diagnostic_msgs::msg::DiagnosticStatus::WARN) {
      RCLCPP_WARN_THROTTLE(
        get_logger(), *get_clock(), 2000, "diagnostics WARN: %s", status_topic_.c_str());
    } else {
      RCLCPP_ERROR_THROTTLE(
        get_logger(), *get_clock(), 2000, "diagnostics ERROR: %s", status_topic_.c_str());
    }
  }

  std::string status_topic_;
  std::string diagnostics_topic_;
  std::uint32_t status_timeout_ms_{3000};
  rclcpp::Subscription<dji_rd2484r_msgs::msg::RadarStatus>::SharedPtr subscription_;
  rclcpp::Publisher<diagnostic_msgs::msg::DiagnosticArray>::SharedPtr publisher_;
  rclcpp::TimerBase::SharedPtr timer_;
  std::shared_ptr<dji_rd2484r_msgs::msg::RadarStatus> last_status_;
  std::chrono::steady_clock::time_point last_status_received_{};
  bool has_status_{false};
};

}  // namespace rd2484r_driver

int main(int argc, char ** argv)
{
  rclcpp::init(argc, argv);
  auto node = std::make_shared<rd2484r_driver::DiagnosticsNode>();
  rclcpp::spin(node);
  rclcpp::shutdown();
  return 0;
}
