#include "controller.hpp"

#include "tarang/errors.hpp"
#include "tarang/serial_port.hpp"
#include "tarang/sim_transport.hpp"

#include <algorithm>
#include <chrono>

namespace tarang::tui {

/// Schedules an RSSI/SNR read after every received packet (when enabled).
class Controller::RxWatcher final : public DeviceListener {
 public:
  explicit RxWatcher(Controller& owner) : owner_(owner) {}
  void on_data_received(const RxPacket&) override {
    if (owner_.auto_rssi_ && !owner_.rssi_pending_.exchange(true)) owner_.read_link_quality();
  }

 private:
  Controller& owner_;
};

Controller::Controller(AppModel& model, ControllerOptions options)
    : model_(model),
      options_(std::move(options)),
      queue_([this](const std::string& job, const std::string& error) {
        model_.status(job + " failed: " + error, true);
      }) {
  if (!options_.log_dir.empty()) {
    try {
      logger_ = std::make_shared<FileLogger>(options_.log_dir);
    } catch (const std::exception& e) {
      model_.status("File logging disabled: " + std::string(e.what()), true);
    }
  }
  watcher_ = std::make_shared<RxWatcher>(*this);
}

Controller::~Controller() {
  stop_ping();
  join_ping();
  queue_.shutdown();
  if (device_) device_->disconnect();
}

void Controller::post(const std::string& what, std::function<void()> job) {
  queue_.post(what, [this, what, job = std::move(job)] {
    model_.set_busy(what);
    try {
      job();
    } catch (...) {
      model_.set_busy("");
      throw;  // reported by the queue's error handler
    }
    model_.set_busy("");
  });
}

TarangDevice& Controller::device() {
  if (!device_ || !device_->is_connected()) throw TransportError("not connected - press Connect");
  return *device_;
}

void Controller::connect(const std::string& port) {
  if (!port.empty()) options_.port = port;
  post("Connecting", [this] {
    if (device_) device_->disconnect();
    std::unique_ptr<Transport> transport;
    if (options_.simulate) {
      transport = std::make_unique<SimulatedTransport>();
    } else {
      transport = std::make_unique<SerialPort>(options_.port, options_.baud);
    }
    device_ = std::make_unique<TarangDevice>(std::move(transport));
    device_->add_listener(std::shared_ptr<DeviceListener>(&model_, [](DeviceListener*) {}));
    device_->add_listener(watcher_);
    if (logger_) device_->add_listener(logger_);
    model_.add_progress("Opening " + device_->port_name() + "...");
    const int baud = device_->connect(options_.auto_baud);
    options_.baud = baud;
    model_.set_connection(true, device_->port_name(), baud);
    load_all();
    model_.status("Connected to " + device_->port_name() + " at " + std::to_string(baud) + " bps");
    if (logger_) logger_->note("connected to " + device_->port_name());
  });
}

void Controller::disconnect() {
  stop_ping();
  queue_.clear();
  post("Disconnecting", [this] {
    if (device_) device_->disconnect();
    model_.set_connection(false, options_.port, options_.baud);
  });
}

void Controller::load_all() {
  auto& dev = device();
  model_.add_progress("Reading identity...");
  model_.set_info(dev.read_info());
  model_.add_progress("Reading configuration...");
  model_.set_device_config(dev.read_config());
  try {
    model_.set_link_quality(dev.read_link_quality());
  } catch (const Error&) {
    // Not fatal: some firmware may not support it before the first packet.
  }
}

void Controller::reload() {
  post("Reloading", [this] {
    load_all();
    model_.status("Configuration reloaded");
  });
}

void Controller::apply(const ModuleConfig& desired) {
  post("Saving configuration", [this, desired] {
    auto& dev = device();
    const auto current = dev.read_config();  // never trust a stale snapshot
    const auto changes = desired.diff(current);
    if (changes.empty()) {
      model_.set_device_config(current);
      model_.status("Nothing to save: module already has these values");
      return;
    }
    if (logger_) {
      std::string text;
      for (const auto id : changes) text += " " + spec_for(id).key + "=" + spec_for(id).format(desired.get(id));
      logger_->note("apply" + text);
    }
    const auto result = dev.apply(desired, current, [this](const std::string& line) { model_.add_progress(line); });
    model_.set_connection(true, dev.port_name(), dev.baud_rate());
    options_.baud = dev.baud_rate();
    model_.set_device_config(result.verified);
    if (!result.ok()) {
      std::string bad;
      for (const auto id : result.mismatched) bad += " " + spec_for(id).name + ";";
      model_.status("Saved, but read-back differs for:" + bad, true);
      return;
    }
    model_.status("Saved " + std::to_string(result.written.size()) + " parameter(s) to flash; module restarted and verified");
    model_.log(LogEntry::Kind::System, "configuration saved and verified");
  });
}

void Controller::restart() {
  post("Restarting module", [this] {
    device().restart();
    load_all();
    model_.status("Module restarted");
  });
}

void Controller::factory_reset() {
  stop_ping();
  post("Factory reset", [this] {
    auto& dev = device();
    const auto config = dev.factory_reset([this](const std::string& line) { model_.add_progress(line); });
    model_.set_connection(true, dev.port_name(), dev.baud_rate());
    model_.set_device_config(config);
    model_.status("Factory defaults restored and saved");
    if (logger_) logger_->note("factory reset");
  });
}

void Controller::read_link_quality() {
  queue_.post("Reading RSSI/SNR", [this] {
    rssi_pending_ = false;
    model_.set_link_quality(device().read_link_quality());
  });
}

void Controller::send_now(const Bytes& payload, const std::optional<Eui>& destination) {
  auto& dev = device();
  const auto snapshot = model_.snapshot();
  const auto& config = snapshot.device_config;
  const bool root = config.find(CommandId::Role) == static_cast<std::uint32_t>(Role::Root);
  const bool confirm = config.find(CommandId::ConfirmMessage).value_or(0) != 0;
  DataRate rate{12, 125};
  try {
    rate = config.data_rate();
  } catch (const std::exception&) {
    // unknown/undocumented data rate: assume the slowest for timeouts
  }
  if (root && !destination) throw std::invalid_argument("ROOT mode needs a destination EUI");
  const auto dest = root ? destination : std::nullopt;
  SendOptions send_options;
  send_options.timeout = recommended_send_timeout(rate, payload.size(), confirm);
  send_options.wait_for_status = expects_send_status(confirm, dest);
  dev.send(payload, dest, send_options);
}

void Controller::send(const Bytes& payload, const std::optional<Eui>& destination) {
  post("Transmitting", [this, payload, destination] { send_now(payload, destination); });
}

void Controller::start_ping(const PingSettings& settings) {
  stop_ping();
  join_ping();
  ping_stop_ = false;
  model_.set_ping_running(true);
  model_.log(LogEntry::Kind::System, "ping test: " + std::to_string(settings.count) + " x " +
                                         std::to_string(settings.payload_size) + " B every " +
                                         std::to_string(settings.interval_ms) + " ms");
  ping_thread_ = std::thread([this, settings] {
    using namespace std::chrono;
    for (int i = 1; i <= settings.count && !ping_stop_; ++i) {
      std::string text = "PING " + std::to_string(i) + "/" + std::to_string(settings.count) + " ";
      while (text.size() < static_cast<std::size_t>(settings.payload_size)) {
        text.push_back(static_cast<char>('a' + text.size() % 26));
      }
      text.resize(static_cast<std::size_t>(std::max(settings.payload_size, 1)));
      const Bytes payload(text.begin(), text.end());
      // Wait until the previous ping (and anything else) has finished.
      while (queue_.busy() && !ping_stop_) std::this_thread::sleep_for(milliseconds(10));
      if (ping_stop_) break;
      post("Ping " + std::to_string(i) + "/" + std::to_string(settings.count),
           [this, payload, dest = settings.destination] { send_now(payload, dest); });
      const auto deadline = steady_clock::now() + milliseconds(settings.interval_ms);
      while (!ping_stop_ && (steady_clock::now() < deadline || queue_.busy())) {
        std::this_thread::sleep_for(milliseconds(10));
      }
    }
    // Let the last transmission finish so the summary includes it.
    while (queue_.busy()) std::this_thread::sleep_for(milliseconds(10));
    model_.set_ping_running(false);
    const auto s = model_.snapshot().stats;
    model_.status("Ping finished: " + std::to_string(s.ack) + "/" + std::to_string(s.ack + s.nack + s.timeout) +
                  " acknowledged");
  });
}

void Controller::stop_ping() { ping_stop_ = true; }

void Controller::join_ping() {
  if (ping_thread_.joinable()) ping_thread_.join();
}

}  // namespace tarang::tui
