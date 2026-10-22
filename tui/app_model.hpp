/// @file app_model.hpp
/// @brief Thread-safe state shared between device callbacks, background jobs and the UI.
#pragma once

#include "tarang/device.hpp"

#include <chrono>
#include <deque>
#include <functional>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace tarang::tui {

/// One line of the Tx/Rx terminal.
struct LogEntry {
  enum class Kind { Tx, Rx, Status, System, Warning, Error };
  std::chrono::system_clock::time_point time;
  Kind kind = Kind::System;
  std::string peer;   ///< EUI of the other side, if any.
  std::string text;   ///< Printable rendering / message.
  std::string hex;    ///< Hex rendering of the payload, if any.
  std::string trailer;  ///< e.g. "ACK 339 ms".
};

/// Packet counters for range testing.
struct Stats {
  int tx = 0;
  int ack = 0;
  int nack = 0;
  int timeout = 0;
  int rx = 0;
  long long rx_bytes = 0;
  long long tx_bytes = 0;
  std::optional<long long> last_latency_ms;
  long long latency_sum_ms = 0;

  /// Acknowledged/transmitted share of status-bearing transmissions, in percent.
  std::optional<int> success_percent() const {
    const int total = ack + nack + timeout;
    if (total == 0) return std::nullopt;
    return 100 * ack / total;
  }
  std::optional<long long> average_latency_ms() const {
    if (ack == 0) return std::nullopt;
    return latency_sum_ms / ack;
  }
};

/// Immutable copy of the model used for rendering one frame.
struct Snapshot {
  bool connected = false;
  std::string port;
  int baud = 0;
  std::string busy;  ///< Description of the running background job.
  std::vector<std::string> progress;  ///< Progress lines of the running job.
  std::optional<DeviceInfo> info;
  ModuleConfig device_config;  ///< Last configuration read from the module.
  std::uint64_t config_version = 0;  ///< Increments whenever device_config is replaced.
  LinkQuality link;
  std::deque<int> rssi_history;
  Stats stats;
  std::vector<LogEntry> log;
  std::optional<std::string> last_peer;  ///< Source EUI of the most recent RX packet.
  std::set<std::string> peers;
  std::string status_line;  ///< Last notable message (errors in red).
  bool status_is_error = false;
  bool ping_running = false;
};

/// Thread-safe model. Every mutation triggers the change callback, which the
/// UI uses to schedule a redraw (ScreenInteractive::PostEvent).
class AppModel final : public DeviceListener {
 public:
  static constexpr std::size_t kMaxLog = 2000;
  static constexpr std::size_t kMaxHistory = 60;

  void set_on_change(std::function<void()> on_change);

  Snapshot snapshot() const;

  void set_connection(bool connected, const std::string& port, int baud);
  void set_busy(const std::string& job);
  void add_progress(const std::string& line);
  void set_info(const DeviceInfo& info);
  void set_device_config(const ModuleConfig& config);
  void set_link_quality(const LinkQuality& quality);
  void set_ping_running(bool running);
  void reset_stats();
  void clear_log();

  void log(LogEntry::Kind kind, const std::string& text, const std::string& peer = {});
  void status(const std::string& text, bool error = false);

  // DeviceListener (reader thread / sender thread)
  void on_data_received(const RxPacket& packet) override;
  void on_send_completed(const TxRecord& record) override;
  void on_unsolicited_frame(const Frame& frame) override;
  void on_bytes_discarded(const Bytes& bytes) override;
  void on_connection_changed(bool connected, const std::string& reason) override;
  void on_module_started() override;

 private:
  void push(LogEntry entry);  // requires mutex_
  void changed();

  mutable std::mutex mutex_;
  Snapshot state_;
  std::function<void()> on_change_;
};

}  // namespace tarang::tui
