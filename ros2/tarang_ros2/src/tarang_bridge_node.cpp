/// @file tarang_bridge_node.cpp
/// @brief ROS 2 node exposing a TarangConnect-LN module as topics.
///
/// Topics (relative to the node namespace):
///   ~/rx            tarang_ros2/RxPacket     received over-the-air data
///   ~/rx_text       std_msgs/String          same, as text (printable payloads)
///   ~/tx            tarang_ros2/TxRequest    payload to transmit
///   ~/tx_text       std_msgs/String          text to transmit (default destination)
///   ~/tx_result     tarang_ros2/TxResult     ACK/NACK/TIMEOUT per transmission
///   ~/link_quality  tarang_ros2/LinkQuality  RSSI/SNR after each reception
///   ~/connected     std_msgs/Bool            latched link state
///   ~/config        std_msgs/String          latched "key=value" module configuration
/// Services:
///   ~/reload        std_srvs/Trigger         re-read the module configuration
///
/// All serial I/O runs on a tarang::TaskQueue worker, so executor callbacks
/// never block on the UART. Device listener callbacks publish directly
/// (rclcpp publishers are thread-safe).

#include "tarang/tarang.hpp"

#include <rclcpp/rclcpp.hpp>
#include <std_msgs/msg/bool.hpp>
#include <std_msgs/msg/string.hpp>
#include <std_srvs/srv/trigger.hpp>
#include <tarang_ros2/msg/link_quality.hpp>
#include <tarang_ros2/msg/rx_packet.hpp>
#include <tarang_ros2/msg/tx_request.hpp>
#include <tarang_ros2/msg/tx_result.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <sstream>
#include <string>

namespace tarang_ros2 {

using namespace std::chrono_literals;

class TarangBridge final : public rclcpp::Node {
 public:
  TarangBridge() : rclcpp::Node("tarang_bridge"), queue_([this](const std::string& job, const std::string& error) {
                                                    RCLCPP_ERROR(get_logger(), "%s failed: %s", job.c_str(),
                                                                 error.c_str());
                                                  }) {
    port_ = declare_parameter<std::string>("port", "/dev/ttyUSB0");
    baud_ = static_cast<int>(declare_parameter<int>("baud", 9600));
    auto_baud_ = declare_parameter<bool>("auto_baud", true);
    simulate_ = declare_parameter<bool>("simulate", false);
    poll_link_quality_ = declare_parameter<bool>("poll_link_quality_on_rx", true);
    const auto destination = declare_parameter<std::string>("default_destination", "");
    const auto reconnect_s = declare_parameter<double>("reconnect_period_s", 2.0);
    const auto log_dir = declare_parameter<std::string>("log_dir", "");
    if (!destination.empty()) default_destination_ = tarang::Eui::parse(destination);

    // One "config.<key>" parameter per writable module parameter, straight from the registry.
    for (const auto* spec : tarang::config_params()) {
      const auto value = declare_parameter<std::string>("config." + spec->key, "");
      if (!value.empty()) requested_[spec->id] = spec->parse(value);  // throws on invalid input
    }

    const auto latched = rclcpp::QoS(1).transient_local();
    rx_pub_ = create_publisher<msg::RxPacket>("~/rx", 50);
    rx_text_pub_ = create_publisher<std_msgs::msg::String>("~/rx_text", 50);
    tx_result_pub_ = create_publisher<msg::TxResult>("~/tx_result", 50);
    link_pub_ = create_publisher<msg::LinkQuality>("~/link_quality", 10);
    connected_pub_ = create_publisher<std_msgs::msg::Bool>("~/connected", latched);
    config_pub_ = create_publisher<std_msgs::msg::String>("~/config", latched);

    tx_sub_ = create_subscription<msg::TxRequest>("~/tx", 50, [this](msg::TxRequest::ConstSharedPtr m) {
      std::optional<tarang::Eui> dest;
      if (m->has_destination) {
        std::array<std::uint8_t, tarang::Eui::kSize> raw{};
        std::copy(m->destination.begin(), m->destination.end(), raw.begin());
        dest = tarang::Eui(raw);
      }
      enqueue_send(tarang::Bytes(m->data.begin(), m->data.end()), dest);
    });
    tx_text_sub_ = create_subscription<std_msgs::msg::String>("~/tx_text", 50, [this](std_msgs::msg::String::ConstSharedPtr m) {
      enqueue_send(tarang::Bytes(m->data.begin(), m->data.end()), std::nullopt);
    });
    reload_srv_ = create_service<std_srvs::srv::Trigger>(
        "~/reload", [this](const std::shared_ptr<std_srvs::srv::Trigger::Request>,
                           std::shared_ptr<std_srvs::srv::Trigger::Response> response) {
          response->success = connected_;
          response->message = connected_ ? "reload queued" : "not connected";
          if (connected_) queue_.post("reload", [this] { publish_config(device_->read_config()); });
        });

    listener_ = std::make_shared<Listener>(*this);
    if (!log_dir.empty()) logger_ = std::make_shared<tarang::FileLogger>(log_dir);

    reconnect_timer_ = create_wall_timer(std::chrono::duration<double>(reconnect_s), [this] {
      if (!connected_ && !queue_.busy()) queue_.post("connect", [this] { connect(); });
    });
    queue_.post("connect", [this] { connect(); });
  }

  ~TarangBridge() override {
    queue_.shutdown();
    if (device_) device_->disconnect();
  }

 private:
  /// Bridges device events (reader thread) to ROS topics.
  class Listener final : public tarang::DeviceListener {
   public:
    explicit Listener(TarangBridge& node) : node_(node) {}
    void on_data_received(const tarang::RxPacket& packet) override { node_.publish_rx(packet); }
    void on_send_completed(const tarang::TxRecord& record) override { node_.publish_tx_result(record); }
    void on_connection_changed(bool connected, const std::string& reason) override {
      node_.set_connected(connected, reason);
    }
    void on_module_started() override { RCLCPP_INFO(node_.get_logger(), "module booted"); }

   private:
    TarangBridge& node_;
  };

  void connect() {
    std::unique_ptr<tarang::Transport> transport;
    if (simulate_) {
      transport = std::make_unique<tarang::SimulatedTransport>();
    } else {
      transport = std::make_unique<tarang::SerialPort>(port_, baud_);
    }
    device_ = std::make_unique<tarang::TarangDevice>(std::move(transport));
    device_->add_listener(listener_);
    if (logger_) device_->add_listener(logger_);
    try {
      baud_ = device_->connect(auto_baud_);
    } catch (const std::exception& e) {
      RCLCPP_WARN_THROTTLE(get_logger(), *get_clock(), 10000, "cannot connect to %s: %s", port_.c_str(), e.what());
      device_.reset();
      return;
    }
    const auto info = device_->read_info();
    RCLCPP_INFO(get_logger(), "connected to %s @ %d bps: %s, EUI %s", port_.c_str(), baud_,
                info.firmware_version.c_str(), info.eui.to_string().c_str());
    auto config = device_->read_config();
    if (!requested_.empty()) {
      auto desired = config;
      for (const auto& [id, value] : requested_) desired.set(id, value);
      const auto result = device_->apply(desired, config, [this](const std::string& line) {
        RCLCPP_INFO(get_logger(), "%s", line.c_str());
      });
      if (!result.ok()) RCLCPP_ERROR(get_logger(), "configuration read-back mismatch");
      config = result.verified;
      requested_.clear();  // apply once, not on every reconnect
    }
    {
      std::lock_guard lock(config_mutex_);
      config_ = config;
    }
    set_connected(true, "connected");
    publish_config(config);
  }

  void enqueue_send(tarang::Bytes payload, std::optional<tarang::Eui> destination) {
    if (!destination) destination = default_destination_;
    queue_.post("send", [this, payload = std::move(payload), destination] {
      if (!device_ || !connected_) throw tarang::TransportError("not connected");
      tarang::ModuleConfig config;
      {
        std::lock_guard lock(config_mutex_);
        config = config_;
      }
      const bool root = config.find(tarang::CommandId::Role) == 1u;
      if (root && !destination) {
        throw std::invalid_argument("module is ROOT: set TxRequest.destination or default_destination");
      }
      const auto dest = root ? destination : std::nullopt;
      const bool confirm = config.find(tarang::CommandId::ConfirmMessage).value_or(0) != 0;
      tarang::DataRate rate{12, 125};
      try {
        rate = config.data_rate();
      } catch (const std::exception&) {
      }
      tarang::SendOptions options;
      options.timeout = tarang::recommended_send_timeout(rate, payload.size(), confirm);
      options.wait_for_status = tarang::expects_send_status(confirm, dest);
      device_->send(payload, dest, options);  // result published by the listener
    });
  }

  void publish_rx(const tarang::RxPacket& packet) {
    msg::RxPacket m;
    m.stamp = now();
    m.has_source = packet.source.has_value();
    if (packet.source) std::copy(packet.source->bytes().begin(), packet.source->bytes().end(), m.source.begin());
    m.multicast = packet.multicast;
    m.data.assign(packet.data.begin(), packet.data.end());
    rx_pub_->publish(m);
    if (tarang::is_printable(packet.data)) {
      std_msgs::msg::String text;
      text.data.assign(packet.data.begin(), packet.data.end());
      rx_text_pub_->publish(text);
    }
    if (poll_link_quality_ && !rssi_pending_.exchange(true)) {
      queue_.post("link quality", [this] {
        rssi_pending_ = false;
        if (!device_) return;
        const auto q = device_->read_link_quality();
        msg::LinkQuality lq;
        lq.stamp = now();
        lq.valid = q.valid();
        lq.rssi_dbm = static_cast<std::int16_t>(q.rssi_dbm.value_or(0));
        lq.snr_db = static_cast<float>(q.snr_db.value_or(0.0));
        lq.raw = q.raw;
        link_pub_->publish(lq);
      });
    }
  }

  void publish_tx_result(const tarang::TxRecord& record) {
    msg::TxResult m;
    m.stamp = now();
    switch (record.result.outcome) {
      case tarang::SendResult::Outcome::Ack: m.outcome = msg::TxResult::ACK; break;
      case tarang::SendResult::Outcome::Nack: m.outcome = msg::TxResult::NACK; break;
      case tarang::SendResult::Outcome::Timeout: m.outcome = msg::TxResult::TIMEOUT; break;
      case tarang::SendResult::Outcome::Sent: m.outcome = msg::TxResult::SENT; break;
    }
    m.status_code = record.result.status_code ? static_cast<std::int16_t>(*record.result.status_code) : -1;
    m.latency_ms = static_cast<std::uint32_t>(record.result.latency.count());
    m.payload_size = static_cast<std::uint32_t>(record.payload.size());
    tx_result_pub_->publish(m);
  }

  void publish_config(const tarang::ModuleConfig& config) {
    std::ostringstream text;
    for (const auto* spec : tarang::config_params()) {
      if (const auto v = config.find(spec->id)) text << spec->key << "=" << spec->format(*v) << "\n";
    }
    std_msgs::msg::String m;
    m.data = text.str();
    config_pub_->publish(m);
  }

  void set_connected(bool connected, const std::string& reason) {
    connected_ = connected;
    std_msgs::msg::Bool m;
    m.data = connected;
    connected_pub_->publish(m);
    if (!connected) RCLCPP_WARN(get_logger(), "link down: %s", reason.c_str());
  }

  // Parameters
  std::string port_;
  int baud_ = 9600;
  bool auto_baud_ = true;
  bool simulate_ = false;
  bool poll_link_quality_ = true;
  std::optional<tarang::Eui> default_destination_;
  std::map<tarang::CommandId, std::uint32_t> requested_;

  // Device state (device_ is only touched from queue jobs)
  std::unique_ptr<tarang::TarangDevice> device_;
  std::shared_ptr<Listener> listener_;
  std::shared_ptr<tarang::FileLogger> logger_;
  std::mutex config_mutex_;
  tarang::ModuleConfig config_;
  std::atomic<bool> connected_{false};
  std::atomic<bool> rssi_pending_{false};

  // ROS interfaces
  rclcpp::Publisher<msg::RxPacket>::SharedPtr rx_pub_;
  rclcpp::Publisher<std_msgs::msg::String>::SharedPtr rx_text_pub_;
  rclcpp::Publisher<msg::TxResult>::SharedPtr tx_result_pub_;
  rclcpp::Publisher<msg::LinkQuality>::SharedPtr link_pub_;
  rclcpp::Publisher<std_msgs::msg::Bool>::SharedPtr connected_pub_;
  rclcpp::Publisher<std_msgs::msg::String>::SharedPtr config_pub_;
  rclcpp::Subscription<msg::TxRequest>::SharedPtr tx_sub_;
  rclcpp::Subscription<std_msgs::msg::String>::SharedPtr tx_text_sub_;
  rclcpp::Service<std_srvs::srv::Trigger>::SharedPtr reload_srv_;
  rclcpp::TimerBase::SharedPtr reconnect_timer_;

  tarang::TaskQueue queue_;  ///< Declared last: its worker is joined first.
};

}  // namespace tarang_ros2

int main(int argc, char** argv) {
  rclcpp::init(argc, argv);
  try {
    rclcpp::spin(std::make_shared<tarang_ros2::TarangBridge>());
  } catch (const std::exception& e) {
    RCLCPP_FATAL(rclcpp::get_logger("tarang_bridge"), "%s", e.what());
    rclcpp::shutdown();
    return 1;
  }
  rclcpp::shutdown();
  return 0;
}
