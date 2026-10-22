/// @file controller.hpp
/// @brief Application logic of the TUI, independent of FTXUI.
///
/// The Controller owns the TarangDevice, the file logger and a TaskQueue. UI
/// intents (connect, apply, send, ping...) become background jobs, so the UI
/// thread never blocks on the serial port. Results flow back through AppModel.
#pragma once

#include "app_model.hpp"

#include "tarang/device.hpp"
#include "tarang/logger.hpp"
#include "tarang/task_queue.hpp"

#include <atomic>
#include <memory>
#include <optional>
#include <string>
#include <thread>

namespace tarang::tui {

struct ControllerOptions {
  std::string port = "/dev/ttyUSB0";
  int baud = 9600;
  bool auto_baud = true;
  bool simulate = false;   ///< Use SimulatedTransport instead of a serial port.
  std::string log_dir;     ///< Empty disables file logging.
};

struct PingSettings {
  int count = 20;
  int interval_ms = 1000;
  int payload_size = 16;
  std::optional<Eui> destination;
};

class Controller {
 public:
  Controller(AppModel& model, ControllerOptions options);
  ~Controller();

  Controller(const Controller&) = delete;
  Controller& operator=(const Controller&) = delete;

  /// Connects to `port` (or the simulator) and loads identity + configuration.
  void connect(const std::string& port);
  void disconnect();
  /// Re-reads identity, configuration and link quality.
  void reload();
  /// Writes the differences between `desired` and the last read configuration,
  /// then flash write -> restart -> verify.
  void apply(const ModuleConfig& desired);
  void restart();
  void factory_reset();
  void read_link_quality();
  /// Sends a payload. ROOT modules require a destination; SLAVE modules ignore it.
  void send(const Bytes& payload, const std::optional<Eui>& destination);
  void start_ping(const PingSettings& settings);
  void stop_ping();

  void set_auto_rssi(bool enabled) { auto_rssi_ = enabled; }
  bool auto_rssi() const { return auto_rssi_; }
  bool busy() const { return queue_.busy(); }
  bool simulated() const { return options_.simulate; }
  const ControllerOptions& options() const { return options_; }
  std::string log_path() const { return logger_ ? options_.log_dir : std::string(); }

 private:
  class RxWatcher;

  void post(const std::string& what, std::function<void()> job);
  void load_all();
  TarangDevice& device();
  void send_now(const Bytes& payload, const std::optional<Eui>& destination);
  void join_ping();

  AppModel& model_;
  ControllerOptions options_;
  std::shared_ptr<FileLogger> logger_;
  std::shared_ptr<RxWatcher> watcher_;
  std::unique_ptr<TarangDevice> device_;  ///< Only touched from queue jobs.
  std::atomic<bool> auto_rssi_{true};
  std::atomic<bool> rssi_pending_{false};
  std::atomic<bool> ping_stop_{false};
  std::thread ping_thread_;
  TaskQueue queue_;  ///< Declared last: destroyed (joined) first.
};

}  // namespace tarang::tui
