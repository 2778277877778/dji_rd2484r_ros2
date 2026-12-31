#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdint>
#include <deque>
#include <limits>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "rclcpp/rclcpp.hpp"
#include "dji_rd2484r_msgs/msg/radar_detection.hpp"
#include "dji_rd2484r_msgs/msg/radar_detection_array.hpp"
#include "dji_rd2484r_msgs/msg/radar_status.hpp"
#include "rd2484r_core/blackbox_0x00f0.hpp"
#include "rd2484r_core/coordinate.hpp"
#include "rd2484r_core/simulator.hpp"
#include "rd2484r_core/types.hpp"
#include "rd2484r_core/validator.hpp"
#include "rd2484r_transport/hardware_transport.hpp"
#include "rd2484r_transport/offline_transport.hpp"

namespace rd2484r_driver
{

namespace
{

std::uint32_t sat_add_u32(std::uint32_t a, std::uint32_t b)
{
  const std::uint64_t sum = static_cast<std::uint64_t>(a) + static_cast<std::uint64_t>(b);
  return sum > std::numeric_limits<std::uint32_t>::max()
    ? std::numeric_limits<std::uint32_t>::max()
    : static_cast<std::uint32_t>(sum);
}

std::chrono::nanoseconds period_from_hz(double hz)
{
  const double safe_hz = std::max(0.1, std::min(hz, 200.0));
  return std::chrono::duration_cast<std::chrono::nanoseconds>(
    std::chrono::duration<double>(1.0 / safe_hz));
}

}  // namespace

class RadarNode : public rclcpp::Node
{
public:
  RadarNode()
  : rclcpp::Node("radar_node")
  {
    declare_parameters();
    read_parameters();
    configure_qos();
    create_publishers();

    validator_ = std::make_unique<rd2484r::RadarFrameValidator>(validation_config_);
    sequence_tracker_ = std::make_unique<rd2484r::SequenceTracker>();
    timestamp_tracker_ = std::make_unique<rd2484r::SourceTimestampTracker>();

    configure_mode();

    status_timer_ = create_wall_timer(
      period_from_hz(status_rate_hz_), [this]() {publish_status();});
    if (mode_ == "simulation") {
      simulator_ = std::make_unique<rd2484r::SampleDataLoader>(sim_seed_);
      sim_timer_ = create_wall_timer(
        period_from_hz(sim_rate_hz_), [this]() {on_sim_tick();});
    } else {
      poll_timer_ = create_wall_timer(
        std::chrono::milliseconds(10), [this]() {on_poll_tick();});
    }

    RCLCPP_INFO(
      get_logger(),
      "radar_node started: mode=%s frame_id=%s source=%s (read-only; no motor/CAN/firmware control)",
      mode_.c_str(), frame_id_.c_str(), rd2484r::to_string(source_kind_));
    publish_status();
  }

  ~RadarNode() override
  {
    if (transport_) {
      transport_->close();
    }
  }

private:
  void declare_parameters()
  {
    declare_parameter<std::string>("mode", "simulation");
    declare_parameter<std::string>("frame_id", "rd2484r_link");
    declare_parameter<std::string>("status_topic", "/dji_radar/status");
    declare_parameter<std::string>("detections_topic", "/dji_radar/detections");
    declare_parameter<std::string>("qos_reliability", "reliable");
    declare_parameter<std::string>("qos_durability", "volatile");
    declare_parameter<std::int64_t>("qos_depth", 10);
    declare_parameter<std::int64_t>("stale_timeout_ms", 1500);
    declare_parameter<double>("sim_rate_hz", 10.0);
    declare_parameter<std::int64_t>("sim_seed", 2484);
    declare_parameter<std::int64_t>("sim_drop_every_n", 0);
    declare_parameter<std::string>("offline_path", "");
    declare_parameter<double>("offline_rate_hz", 10.0);
    declare_parameter<bool>("loop", true);
    declare_parameter<bool>("mark_simulated", false);
    declare_parameter<std::string>("bridge_host", "192.168.9.1");
    declare_parameter<std::int64_t>("bridge_port", 46000);
    declare_parameter<std::string>("udp_bind_address", "0.0.0.0");
    declare_parameter<std::int64_t>("udp_port", 40204);
    declare_parameter<double>("azimuth_offset_rad", 0.0);
    declare_parameter<double>("validate_max_range_m", 65.535);
    declare_parameter<std::int64_t>("max_points_per_frame", 8192);
    declare_parameter<double>("status_rate_hz", 5.0);
  }

  void read_parameters()
  {
    mode_ = get_parameter("mode").as_string();
    if (mode_ != "simulation" && mode_ != "offline" &&
      mode_ != "hardware_udp" && mode_ != "hardware_bridge")
    {
      RCLCPP_ERROR(
        get_logger(), "unknown mode '%s'; falling back to simulation", mode_.c_str());
      last_error_ = "unknown mode '" + mode_ + "'; using simulation";
      mode_ = "simulation";
    }
    frame_id_ = get_parameter("frame_id").as_string();
    status_topic_ = get_parameter("status_topic").as_string();
    detections_topic_ = get_parameter("detections_topic").as_string();
    qos_reliability_ = get_parameter("qos_reliability").as_string();
    qos_durability_ = get_parameter("qos_durability").as_string();
    const auto depth = get_parameter("qos_depth").as_int();
    qos_depth_ = static_cast<std::size_t>(std::max<std::int64_t>(1, std::min<std::int64_t>(depth, 1000)));

    const auto stale = get_parameter("stale_timeout_ms").as_int();
    stale_timeout_ms_ = static_cast<std::uint32_t>(std::max<std::int64_t>(1, std::min<std::int64_t>(stale, 3600000)));

    sim_rate_hz_ = get_parameter("sim_rate_hz").as_double();
    if (!std::isfinite(sim_rate_hz_) || sim_rate_hz_ <= 0.0) {
      RCLCPP_WARN(get_logger(), "sim_rate_hz must be > 0; using 10.0");
      sim_rate_hz_ = 10.0;
    }
    sim_rate_hz_ = std::max(0.1, std::min(sim_rate_hz_, 200.0));
    sim_seed_ = static_cast<std::uint32_t>(get_parameter("sim_seed").as_int());
    const auto drop = get_parameter("sim_drop_every_n").as_int();
    sim_drop_every_n_ = drop <= 0 ? 0 : static_cast<std::uint32_t>(drop);

    offline_path_ = get_parameter("offline_path").as_string();
    offline_rate_hz_ = get_parameter("offline_rate_hz").as_double();
    loop_ = get_parameter("loop").as_bool();
    mark_simulated_ = get_parameter("mark_simulated").as_bool();
    bridge_host_ = get_parameter("bridge_host").as_string();
    const auto bridge_port = get_parameter("bridge_port").as_int();
    if (bridge_port < 1 || bridge_port > 65535) {
      RCLCPP_WARN(get_logger(), "bridge_port out of range; using 46000");
      bridge_port_ = 46000;
    } else {
      bridge_port_ = static_cast<int>(bridge_port);
    }
    udp_bind_address_ = get_parameter("udp_bind_address").as_string();
    const auto udp_port = get_parameter("udp_port").as_int();
    if (udp_port < 1 || udp_port > 65535) {
      RCLCPP_WARN(get_logger(), "udp_port out of range; using 40204");
      udp_port_ = 40204;
    } else {
      udp_port_ = static_cast<int>(udp_port);
    }
    azimuth_offset_rad_ = get_parameter("azimuth_offset_rad").as_double();
    if (!std::isfinite(azimuth_offset_rad_)) {
      RCLCPP_WARN(get_logger(), "azimuth_offset_rad must be finite; using 0.0");
      azimuth_offset_rad_ = 0.0;
    }
    validation_config_.max_range_m = get_parameter("validate_max_range_m").as_double();
    if (!std::isfinite(validation_config_.max_range_m) || validation_config_.max_range_m <= 0.0) {
      RCLCPP_WARN(get_logger(), "validate_max_range_m must be > 0; using 65.535");
      validation_config_.max_range_m = 65.535;
    }
    const auto max_points = get_parameter("max_points_per_frame").as_int();
    validation_config_.max_points_per_frame = static_cast<std::size_t>(
      std::max<std::int64_t>(1, std::min<std::int64_t>(max_points, 1000000)));

    status_rate_hz_ = get_parameter("status_rate_hz").as_double();
    if (!std::isfinite(status_rate_hz_) || status_rate_hz_ <= 0.0) {
      status_rate_hz_ = 5.0;
    }
    status_rate_hz_ = std::max(0.1, std::min(status_rate_hz_, 50.0));

    if (mode_ == "simulation") {
      source_kind_ = rd2484r::SourceKind::Simulation;
    } else if (mode_ == "offline") {
      source_kind_ = mark_simulated_ ? rd2484r::SourceKind::Simulation : rd2484r::SourceKind::RecordedReal;
    } else {
      source_kind_ = rd2484r::SourceKind::LiveReadOnly;
    }
  }

  void configure_qos()
  {
    qos_ = rclcpp::QoS(rclcpp::KeepLast(qos_depth_));
    if (qos_reliability_ == "reliable") {
      qos_.reliable();
    } else if (qos_reliability_ == "best_effort") {
      qos_.best_effort();
    } else {
      RCLCPP_ERROR(
        get_logger(), "unknown qos_reliability '%s'; using reliable", qos_reliability_.c_str());
      qos_.reliable();
    }
    if (qos_durability_ == "volatile") {
      qos_.durability(rclcpp::DurabilityPolicy::Volatile);
    } else if (qos_durability_ == "transient_local") {
      qos_.durability(rclcpp::DurabilityPolicy::TransientLocal);
    } else {
      RCLCPP_ERROR(
        get_logger(), "unknown qos_durability '%s'; using volatile", qos_durability_.c_str());
      qos_.durability(rclcpp::DurabilityPolicy::Volatile);
    }
  }

  void create_publishers()
  {
    detections_pub_ = create_publisher<dji_rd2484r_msgs::msg::RadarDetectionArray>(
      detections_topic_, qos_);
    status_pub_ = create_publisher<dji_rd2484r_msgs::msg::RadarStatus>(status_topic_, qos_);
  }

  void configure_mode()
  {
    if (mode_ == "simulation") {
      connected_ = true;
      transport_message_ = "synthetic simulator";
      return;
    }

    std::string error;
    if (mode_ == "offline") {
      rd2484r::transport::OfflineTransportOptions options;
      options.path = offline_path_;
      options.rate_hz = offline_rate_hz_;
      options.loop = loop_;
      auto transport = std::make_unique<rd2484r::transport::OfflineTransport>(options);
      transport_opened_ = transport->open(&error);
      transport_ = std::move(transport);
      if (!transport_opened_) {
        connected_ = false;
        last_error_ = error.empty() ? "failed to open offline capture" : error;
        transport_message_ = "offline open failed: " + last_error_;
      } else {
        connected_ = true;
        transport_message_ = transport_->description();
      }
      return;
    }

    rd2484r::transport::HardwareTransportOptions options;
    options.udp_bind_address = udp_bind_address_;
    options.udp_port = udp_port_;
    options.bridge_host = bridge_host_;
    options.bridge_port = bridge_port_;
    options.mode = (mode_ == "hardware_udp")
      ? rd2484r::transport::HardwareTransportOptions::Udp40204
      : rd2484r::transport::HardwareTransportOptions::T40RBridge;
    auto transport = std::make_unique<rd2484r::transport::HardwareTransport>(options);
    transport_opened_ = transport->open(&error);
    transport_ = std::move(transport);
    if (!transport_opened_) {
      connected_ = false;
      last_error_ = error.empty() ? "failed to open hardware transport" : error;
      transport_message_ = "hardware open failed: " + last_error_;
    } else {
      // Final state is refreshed by poll(); do not claim data before any arrives.
      connected_ = true;
      transport_message_ = transport_->description();
    }
    RCLCPP_INFO(
      get_logger(), "hardware ingress %s is read-only and UNVERIFIED on real hardware: %s",
      mode_.c_str(), transport_->description().c_str());
  }

  void on_sim_tick()
  {
    const std::uint32_t seq = sim_ticks_++;
    if (sim_drop_every_n_ > 0 && seq % sim_drop_every_n_ == sim_drop_every_n_ - 1U) {
      last_info_ = "synthetic drop tick seq=" + std::to_string(seq);
      return;
    }
    rd2484r::RadarFrame frame = simulator_->make_frame(seq);
    frame.source_kind = rd2484r::SourceKind::Simulation;
    handle_frame(std::move(frame));
  }

  void on_poll_tick()
  {
    if (!transport_) {
      return;
    }
    const auto result = transport_->poll(std::chrono::milliseconds(0));
    if (mode_ == "offline" && !transport_opened_) {
      connected_ = false;
    } else {
      connected_ = result.connected;
    }
    if (!result.message.empty()) {
      transport_message_ = result.message;
    }
    if (result.finished) {
      transport_message_ = result.message.empty()
        ? std::string("offline capture finished (EOF)") : result.message;
    }

    for (const auto & datagram : result.datagrams) {
      auto decoded = rd2484r::decode_radar_udp_datagram(datagram.bytes);
      if (decoded.kind == rd2484r::DatagramKind::Accepted) {
        rd2484r::RadarFrame frame = std::move(decoded.frame);
        frame.source_kind = source_kind_;
        handle_frame(std::move(frame));
      } else if (decoded.kind == rd2484r::DatagramKind::IgnoredUnsupported) {
        ignored_packets_ = sat_add_u32(ignored_packets_, 1U);
        last_info_ = decoded.info;
        RCLCPP_INFO_THROTTLE(
          get_logger(), *get_clock(), 5000, "ignored unsupported message: %s",
          decoded.info.c_str());
      } else {
        rejected_packets_ = sat_add_u32(rejected_packets_, 1U);
        last_error_ = decoded.error.ok()
          ? std::string("datagram rejected")
          : std::string(rd2484r::to_string(decoded.error.code)) + ": " + decoded.error.message;
        RCLCPP_WARN_THROTTLE(
          get_logger(), *get_clock(), 2000, "rejected radar datagram: %s",
          last_error_.c_str());
      }
    }
  }

  void handle_frame(rd2484r::RadarFrame frame)
  {
    if (azimuth_offset_rad_ != 0.0) {
      for (auto & point : frame.points) {
        rd2484r::apply_azimuth_offset(point, azimuth_offset_rad_);
      }
    }
    const rd2484r::ValidationReport report = validator_->validate(frame);
    if (!report.ok) {
      rejected_packets_ = sat_add_u32(rejected_packets_, 1U);
      last_error_ = "validation failed: " + (report.errors.empty() ? std::string("unknown") : report.errors.front());
      RCLCPP_WARN_THROTTLE(
        get_logger(), *get_clock(), 2000, "radar frame rejected: %s", last_error_.c_str());
      return;
    }

    const auto seq_update = sequence_tracker_->update(
      static_cast<std::uint16_t>(frame.source_seq & 0xFFFFU));
    if (seq_update.duplicate) {
      last_info_ = "duplicate source_seq " + std::to_string(frame.source_seq) + " ignored";
      return;
    }
    if (seq_update.missing > 0U) {
      dropped_packets_ = sat_add_u32(dropped_packets_, seq_update.missing);
      last_info_ = "sequence gap detected: " + std::to_string(seq_update.missing) +
        " missing frame(s) before seq " + std::to_string(frame.source_seq);
    }
    if (seq_update.discontinuity) {
      last_info_ = "source sequence discontinuity at seq " + std::to_string(frame.source_seq) +
        "; resynchronised without inventing dropped count";
    }

    timestamp_warning_.clear();
    if (frame.has_header_timestamps) {
      const auto ts_update = timestamp_tracker_->update(frame.timestamp_b_us);
      if (ts_update.suspicious) {
        timestamp_warning_ = ts_update.warning;
        RCLCPP_WARN_THROTTLE(
          get_logger(), *get_clock(), 5000, "radar source timestamp warning: %s",
          timestamp_warning_.c_str());
      }
    }

    const auto now_steady = std::chrono::steady_clock::now();
    const auto stamp = now();
    packet_count_ = sat_add_u32(packet_count_, 1U);
    has_valid_ = true;
    last_valid_steady_ = now_steady;
    source_kind_ = frame.source_kind;
    source_frame_seq_ = frame.source_seq;
    last_frame_points_ = static_cast<std::uint32_t>(frame.points.size());
    observed_azimuth_bins_ = rd2484r::count_observed_azimuth_bins(frame.points, 360U);
    recent_accepts_.push_back(now_steady);
    prune_accept_history(now_steady);

    dji_rd2484r_msgs::msg::RadarDetectionArray array_msg;
    array_msg.header.stamp = stamp;
    array_msg.header.frame_id = frame_id_;
    array_msg.source_kind = static_cast<std::uint8_t>(frame.source_kind);
    array_msg.simulated = frame.simulated();
    array_msg.source_seq = frame.source_seq;
    array_msg.detections.reserve(frame.points.size());
    const float nan_f = std::numeric_limits<float>::quiet_NaN();
    for (const auto & p : frame.points) {
      dji_rd2484r_msgs::msg::RadarDetection d;
      d.header = array_msg.header;
      d.range = static_cast<float>(p.range_m);
      d.azimuth = static_cast<float>(p.azimuth_rad);
      d.elevation = static_cast<float>(p.elevation_rad);
      d.x = p.has_cartesian ? static_cast<float>(p.x_m) : nan_f;
      d.y = p.has_cartesian ? static_cast<float>(p.y_m) : nan_f;
      d.z = p.has_cartesian ? static_cast<float>(p.z_m) : nan_f;
      d.has_cartesian = p.has_cartesian;
      d.confidence = p.has_confidence ? static_cast<float>(p.confidence) : nan_f;
      d.has_confidence = p.has_confidence;
      d.intensity = p.has_intensity ? static_cast<float>(p.intensity) : nan_f;
      d.has_intensity = p.has_intensity;
      d.secondary_metric = p.has_secondary_metric ? static_cast<float>(p.secondary_metric) : nan_f;
      d.has_secondary_metric = p.has_secondary_metric;
      d.label = static_cast<std::uint8_t>(p.label);
      d.label_known = p.label_known;
      d.subtype = p.subtype;
      d.source_id = p.source_id;
      d.source_time_us = p.source_time_us;
      d.has_source_time = p.has_source_time;
      d.simulated = frame.simulated();
      array_msg.detections.push_back(std::move(d));
    }
    detections_pub_->publish(std::move(array_msg));
    publish_status();
  }

  void prune_accept_history(std::chrono::steady_clock::time_point now)
  {
    while (!recent_accepts_.empty() &&
      std::chrono::duration_cast<std::chrono::milliseconds>(now - recent_accepts_.front()).count() > 2000)
    {
      recent_accepts_.pop_front();
    }
  }

  std::uint32_t age_ms(std::chrono::steady_clock::time_point now) const
  {
    if (!has_valid_) {
      return 0U;
    }
    const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
      now - last_valid_steady_).count();
    if (elapsed <= 0) {
      return 0U;
    }
    if (elapsed > static_cast<std::int64_t>(std::numeric_limits<std::uint32_t>::max())) {
      return std::numeric_limits<std::uint32_t>::max();
    }
    return static_cast<std::uint32_t>(elapsed);
  }

  std::string source_banner() const
  {
    switch (source_kind_) {
      case rd2484r::SourceKind::Simulation:
        return "SIMULATED DATA - NOT REAL RADAR";
      case rd2484r::SourceKind::RecordedReal:
        return "RECORDED_REAL";
      case rd2484r::SourceKind::LiveReadOnly:
        return "LIVE_READ_ONLY";
      default:
        return "UNKNOWN SOURCE";
    }
  }

  std::string build_status_text(bool data_valid, std::uint32_t age, bool has_rate, double rate) const
  {
    std::string text = source_banner();
    text += " | ";
    text += connected_ ? "CONNECTED" : "DISCONNECTED";
    text += data_valid ? " | DATA_VALID" : " | DATA_INVALID";
    if (has_valid_) {
      text += " | points=" + std::to_string(last_frame_points_) +
        " seq=" + std::to_string(source_frame_seq_) +
        " bins=" + std::to_string(observed_azimuth_bins_) + "/360";
      if (has_rate) {
        char rate_buf[64];
        std::snprintf(rate_buf, sizeof(rate_buf), " rate=%.2fHz", rate);
        text += rate_buf;
      }
      if (!data_valid) {
        text += " STALE age=" + std::to_string(age) + "ms";
      }
    } else {
      text += " | WAITING for valid 0x00F0 data";
    }
    if (!transport_message_.empty()) {
      text += " | " + transport_message_;
    }
    if (!timestamp_warning_.empty()) {
      text += " | timestamp warning: " + timestamp_warning_;
    }
    if (!last_info_.empty()) {
      text += " | " + last_info_;
    }
    if (!last_error_.empty()) {
      text += " | last_error: " + last_error_;
    }
    return text;
  }

  void publish_status()
  {
    const auto now_steady = std::chrono::steady_clock::now();
    prune_accept_history(now_steady);
    bool has_rate = false;
    double rate = 0.0;
    if (recent_accepts_.size() >= 2U) {
      const double seconds = std::chrono::duration<double>(
        recent_accepts_.back() - recent_accepts_.front()).count();
      if (seconds > 1e-4) {
        rate = static_cast<double>(recent_accepts_.size() - 1U) / seconds;
        has_rate = std::isfinite(rate);
      }
    }
    const std::uint32_t age = age_ms(now_steady);
    const bool data_valid = has_valid_ && age <= stale_timeout_ms_;

    dji_rd2484r_msgs::msg::RadarStatus msg;
    msg.header.stamp = now();
    msg.header.frame_id = frame_id_;
    msg.connected = connected_;
    msg.data_valid = data_valid;
    msg.packet_count = packet_count_;
    msg.dropped_packets = dropped_packets_;
    msg.rejected_packets = rejected_packets_;
    msg.ignored_packets = ignored_packets_;
    msg.source_kind = static_cast<std::uint8_t>(source_kind_);
    msg.simulated = source_kind_ == rd2484r::SourceKind::Simulation;
    msg.source_frame_seq = source_frame_seq_;
    msg.last_frame_points = last_frame_points_;
    msg.observed_azimuth_bins = observed_azimuth_bins_;
    msg.azimuth_bin_count = 360U;
    msg.has_rate = has_rate;
    msg.measured_rate_hz = has_rate ? static_cast<float>(rate)
                                    : std::numeric_limits<float>::quiet_NaN();
    msg.data_age_ms = age;
    msg.last_error = last_error_;
    msg.status_message = build_status_text(data_valid, age, has_rate, rate);
    status_pub_->publish(msg);
  }

  // Parameters / configuration
  std::string mode_;
  std::string frame_id_;
  std::string status_topic_;
  std::string detections_topic_;
  std::string qos_reliability_;
  std::string qos_durability_;
  std::size_t qos_depth_{10};
  std::uint32_t stale_timeout_ms_{1500};
  double sim_rate_hz_{10.0};
  std::uint32_t sim_seed_{2484};
  std::uint32_t sim_drop_every_n_{0};
  std::string offline_path_;
  double offline_rate_hz_{10.0};
  bool loop_{true};
  bool mark_simulated_{false};
  std::string bridge_host_;
  int bridge_port_{46000};
  std::string udp_bind_address_;
  int udp_port_{40204};
  double azimuth_offset_rad_{0.0};
  rd2484r::ValidationConfig validation_config_;
  double status_rate_hz_{5.0};
  rclcpp::QoS qos_{rclcpp::KeepLast(10)};

  // Runtime objects
  rclcpp::Publisher<dji_rd2484r_msgs::msg::RadarDetectionArray>::SharedPtr detections_pub_;
  rclcpp::Publisher<dji_rd2484r_msgs::msg::RadarStatus>::SharedPtr status_pub_;
  rclcpp::TimerBase::SharedPtr sim_timer_;
  rclcpp::TimerBase::SharedPtr poll_timer_;
  rclcpp::TimerBase::SharedPtr status_timer_;
  std::unique_ptr<rd2484r::transport::TransportInterface> transport_;
  std::unique_ptr<rd2484r::SampleDataLoader> simulator_;
  std::unique_ptr<rd2484r::RadarFrameValidator> validator_;
  std::unique_ptr<rd2484r::SequenceTracker> sequence_tracker_;
  std::unique_ptr<rd2484r::SourceTimestampTracker> timestamp_tracker_;
  bool transport_opened_{false};

  // State
  rd2484r::SourceKind source_kind_{rd2484r::SourceKind::Unknown};
  bool connected_{false};
  bool has_valid_{false};
  std::chrono::steady_clock::time_point last_valid_steady_{};
  std::uint32_t packet_count_{0};
  std::uint32_t dropped_packets_{0};
  std::uint32_t rejected_packets_{0};
  std::uint32_t ignored_packets_{0};
  std::uint32_t source_frame_seq_{0};
  std::uint32_t last_frame_points_{0};
  std::uint32_t observed_azimuth_bins_{0};
  std::uint32_t sim_ticks_{0};
  std::string transport_message_;
  std::string last_error_;
  std::string last_info_;
  std::string timestamp_warning_;
  std::deque<std::chrono::steady_clock::time_point> recent_accepts_;
};

}  // namespace rd2484r_driver

int main(int argc, char ** argv)
{
  rclcpp::init(argc, argv);
  auto node = std::make_shared<rd2484r_driver::RadarNode>();
  rclcpp::spin(node);
  rclcpp::shutdown();
  return 0;
}
