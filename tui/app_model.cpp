#include "app_model.hpp"

#include "tarang/bytes.hpp"

#include <iterator>

namespace tarang::tui {
namespace {

LogEntry payload_entry(LogEntry::Kind kind, const Bytes& data, const std::string& peer) {
  LogEntry e;
  e.time = std::chrono::system_clock::now();
  e.kind = kind;
  e.peer = peer;
  e.hex = to_hex(data);
  e.text = is_printable(data) ? std::string(data.begin(), data.end()) : to_printable(data);
  return e;
}

}  // namespace

void AppModel::set_on_change(std::function<void()> on_change) {
  std::lock_guard lock(mutex_);
  on_change_ = std::move(on_change);
}

Snapshot AppModel::snapshot() const {
  std::lock_guard lock(mutex_);
  return state_;
}

void AppModel::changed() {
  std::function<void()> callback;
  {
    std::lock_guard lock(mutex_);
    callback = on_change_;
  }
  if (callback) callback();
}

void AppModel::push(LogEntry entry) {
  // Keep chronological order: a TX record is only complete after its status,
  // which can arrive after the reply it triggered.
  auto it = state_.log.end();
  while (it != state_.log.begin() && std::prev(it)->time > entry.time) --it;
  state_.log.insert(it, std::move(entry));
  if (state_.log.size() > kMaxLog) state_.log.erase(state_.log.begin(), state_.log.begin() + 100);
}

void AppModel::set_connection(bool connected, const std::string& port, int baud) {
  {
    std::lock_guard lock(mutex_);
    state_.connected = connected;
    state_.port = port;
    state_.baud = baud;
  }
  changed();
}

void AppModel::set_busy(const std::string& job) {
  {
    std::lock_guard lock(mutex_);
    state_.busy = job;
    state_.progress.clear();
  }
  changed();
}

void AppModel::add_progress(const std::string& line) {
  {
    std::lock_guard lock(mutex_);
    state_.progress.push_back(line);
  }
  changed();
}

void AppModel::set_info(const DeviceInfo& info) {
  {
    std::lock_guard lock(mutex_);
    state_.info = info;
  }
  changed();
}

void AppModel::set_device_config(const ModuleConfig& config) {
  {
    std::lock_guard lock(mutex_);
    state_.device_config = config;
    ++state_.config_version;
  }
  changed();
}

void AppModel::set_link_quality(const LinkQuality& quality) {
  {
    std::lock_guard lock(mutex_);
    state_.link = quality;
    if (quality.valid()) {
      state_.rssi_history.push_back(*quality.rssi_dbm);
      if (state_.rssi_history.size() > kMaxHistory) state_.rssi_history.pop_front();
    }
  }
  changed();
}

void AppModel::set_ping_running(bool running) {
  {
    std::lock_guard lock(mutex_);
    state_.ping_running = running;
  }
  changed();
}

void AppModel::reset_stats() {
  {
    std::lock_guard lock(mutex_);
    state_.stats = {};
    state_.rssi_history.clear();
  }
  changed();
}

void AppModel::clear_log() {
  {
    std::lock_guard lock(mutex_);
    state_.log.clear();
  }
  changed();
}

void AppModel::log(LogEntry::Kind kind, const std::string& text, const std::string& peer) {
  {
    std::lock_guard lock(mutex_);
    LogEntry e;
    e.time = std::chrono::system_clock::now();
    e.kind = kind;
    e.text = text;
    e.peer = peer;
    push(std::move(e));
  }
  changed();
}

void AppModel::status(const std::string& text, bool error) {
  {
    std::lock_guard lock(mutex_);
    state_.status_line = text;
    state_.status_is_error = error;
    if (error) {
      LogEntry e;
      e.time = std::chrono::system_clock::now();
      e.kind = LogEntry::Kind::Error;
      e.text = text;
      push(std::move(e));
    }
  }
  changed();
}

void AppModel::on_data_received(const RxPacket& packet) {
  {
    std::lock_guard lock(mutex_);
    const auto peer = packet.source ? packet.source->to_string() : std::string("(peer)");
    auto entry = payload_entry(LogEntry::Kind::Rx, packet.data, peer);
    entry.time = packet.time;
    if (packet.multicast) entry.trailer = "multicast";
    push(std::move(entry));
    ++state_.stats.rx;
    state_.stats.rx_bytes += static_cast<long long>(packet.data.size());
    if (packet.source) {
      state_.last_peer = peer;
      state_.peers.insert(peer);
    }
  }
  changed();
}

void AppModel::on_send_completed(const TxRecord& record) {
  {
    std::lock_guard lock(mutex_);
    auto entry = payload_entry(LogEntry::Kind::Tx, record.payload,
                               record.destination ? record.destination->to_string() : std::string("(slave peer)"));
    entry.time = record.time;
    auto& s = state_.stats;
    ++s.tx;
    s.tx_bytes += static_cast<long long>(record.payload.size());
    switch (record.result.outcome) {
      case SendResult::Outcome::Ack:
        ++s.ack;
        s.last_latency_ms = record.result.latency.count();
        s.latency_sum_ms += record.result.latency.count();
        entry.trailer = "ACK " + std::to_string(record.result.latency.count()) + " ms";
        break;
      case SendResult::Outcome::Nack:
        ++s.nack;
        entry.trailer = "NACK";
        break;
      case SendResult::Outcome::Timeout:
        ++s.timeout;
        entry.trailer = "NO ACK";
        break;
      case SendResult::Outcome::Sent:
        entry.trailer = "SENT";
        break;
    }
    if (record.result.status_code) entry.trailer += " [0x" + to_hex(*record.result.status_code) + "]";
    push(std::move(entry));
  }
  changed();
}

void AppModel::on_unsolicited_frame(const Frame& frame) {
  log(LogEntry::Kind::Warning, "unexpected " + to_string(frame.type()) + ": " + to_hex(frame.encode()));
}

void AppModel::on_bytes_discarded(const Bytes& bytes) {
  log(LogEntry::Kind::Warning, "dropped " + std::to_string(bytes.size()) + " stray byte(s): " + to_hex(bytes));
}

void AppModel::on_connection_changed(bool connected, const std::string& reason) {
  {
    std::lock_guard lock(mutex_);
    state_.connected = connected;
  }
  if (connected) {
    log(LogEntry::Kind::System, reason);
  } else {
    status("Link down: " + reason, reason != "disconnected");
  }
}

void AppModel::on_module_started() { log(LogEntry::Kind::System, "module booted (TarangNetStart)"); }

}  // namespace tarang::tui
