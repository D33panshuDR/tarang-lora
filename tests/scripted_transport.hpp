/// Test double: a Transport whose replies are produced by a user-supplied
/// responder, for protocol edge cases the simulator does not model.
#pragma once

#include "tarang/errors.hpp"
#include "tarang/transport.hpp"

#include <condition_variable>
#include <deque>
#include <functional>
#include <mutex>
#include <vector>

namespace tarang::test {

class ScriptedTransport final : public Transport {
 public:
  /// Called for every write; returns the bytes the "module" sends back.
  using Responder = std::function<Bytes(const Bytes& written)>;

  explicit ScriptedTransport(Responder responder = {}) : responder_(std::move(responder)) {}

  void open() override { std::lock_guard l(m_); open_ = true; }
  void close() noexcept override { std::lock_guard l(m_); open_ = false; }
  bool is_open() const noexcept override { std::lock_guard l(m_); return open_; }
  void set_baud_rate(int baud) override { std::lock_guard l(m_); baud_ = baud; }
  int baud_rate() const noexcept override { std::lock_guard l(m_); return baud_; }
  std::string name() const override { return "scripted"; }
  void flush_input() override {}

  void write(const Bytes& bytes) override {
    Bytes reply;
    {
      std::lock_guard l(m_);
      writes_.push_back(bytes);
    }
    if (responder_) reply = responder_(bytes);
    inject(reply);
  }

  Bytes read_some(std::chrono::milliseconds timeout) override {
    std::unique_lock l(m_);
    cv_.wait_for(l, timeout, [&] { return !rx_.empty() || fail_; });
    if (fail_) throw TransportError("scripted failure");
    Bytes out(rx_.begin(), rx_.end());
    rx_.clear();
    return out;
  }

  void inject(const Bytes& bytes) {
    if (bytes.empty()) return;
    {
      std::lock_guard l(m_);
      rx_.insert(rx_.end(), bytes.begin(), bytes.end());
    }
    cv_.notify_all();
  }

  void fail() {
    { std::lock_guard l(m_); fail_ = true; }
    cv_.notify_all();
  }

  std::vector<Bytes> writes() const { std::lock_guard l(m_); return writes_; }

 private:
  Responder responder_;
  mutable std::mutex m_;
  std::condition_variable cv_;
  std::deque<std::uint8_t> rx_;
  std::vector<Bytes> writes_;
  bool open_ = false;
  bool fail_ = false;
  int baud_ = 9600;
};

}  // namespace tarang::test
