#include "app.hpp"

#include "tarang/logger.hpp"
#include "tarang/radio.hpp"

#include <ftxui/component/component_base.hpp>
#include <ftxui/component/event.hpp>
#include <ftxui/dom/elements.hpp>
#include <ftxui/screen/terminal.hpp>

#include <algorithm>
#include <cstdio>

namespace tarang::tui {

using namespace ftxui;

namespace {

/// Jobs that occupy the module for a while get a modal progress dialog.
bool is_modal_job(const std::string& job) {
  return job == "Connecting" || job == "Saving configuration" || job == "Factory reset" ||
         job == "Restarting module" || job == "Reloading";
}

std::string short_eui(const std::string& eui) {
  return eui.size() > 9 && eui.find(':') != std::string::npos ? "…" + eui.substr(eui.size() - 8) : eui;
}

std::string fmt_ms(double ms) {
  char buffer[32];
  std::snprintf(buffer, sizeof(buffer), ms < 10 ? "%.1f ms" : "%.0f ms", ms);
  return buffer;
}

Element key_hint(const std::string& key, const std::string& label) {
  return hbox({text(" " + key + " ") | inverted, text(" " + label + "  ")});
}

ButtonOption button_style(Color accent) {
  auto option = ButtonOption::Simple();
  option.transform = [accent](const EntryState& s) {
    auto e = text("[" + s.label + "]");
    if (s.focused) return e | bold | inverted | color(accent);
    return e | color(accent);
  };
  return option;
}

}  // namespace

TuiApp::TuiApp(AppModel& model, Controller& controller, std::function<void()> quit)
    : model_(model), controller_(controller), quit_(std::move(quit)) {
  port_text_ = controller_.simulated() ? "sim://tarang" : controller_.options().port;
  build();
}

// --- Component tree --------------------------------------------------------------------

void TuiApp::build() {
  // Configuration form: one row per writable parameter (from the registry).
  Components rows;
  for (const auto* spec : config_params()) {
    auto row = ParamRow(*spec, form_, [this] { apply(); });
    rows.push_back(row);
    focus_ring_.push_back(row);
  }
  config_rows_ = Container::Vertical(rows);

  auto apply_button = Button("Apply & Save F2", [this] { apply(); }, button_style(Color::Green));
  auto revert_button = Button("Revert", [this] { form_.load(form_.device); }, button_style(Color::Yellow));
  auto reload_button = Button("Reload F5", [this] { controller_.reload(); }, button_style(Color::Cyan));
  auto restart_button = Button("Restart", [this] { controller_.restart(); }, button_style(Color::Cyan));
  auto reset_button = Button("Factory reset", [this] { confirm_reset_ = true; }, button_style(Color::Red));
  auto config_buttons = Container::Horizontal({apply_button, revert_button, reload_button, restart_button, reset_button});

  // Connection controls.
  auto port_input = LineInput(&port_text_, "/dev/ttyUSB0", [this] { controller_.connect(port_text_); });
  auto connect_button = Button("Connect", [this] { controller_.connect(port_text_); }, button_style(Color::Green));
  auto disconnect_button = Button("Disconnect", [this] { controller_.disconnect(); }, button_style(Color::Yellow));
  auto connection = Container::Horizontal({port_input, connect_button, disconnect_button});

  // Terminal controls.
  auto dest_input = LineInput(&destination_text_, "destination EUI, e.g. 3C:C1:F6:05:00:05:D9:69",
                              [this] { send_message(); });
  auto reply_button = Button("↩ last sender", [this] {
    if (snapshot_.last_peer) destination_text_ = *snapshot_.last_peer;
  }, button_style(Color::Cyan));
  auto bcast_button = Button("broadcast", [this] { destination_text_ = Eui::broadcast().to_string(); },
                             button_style(Color::Cyan));
  auto format_toggle = Toggle(&format_entries_, &format_index_);
  auto message_input = LineInput(&message_text_, "payload, Enter to send", [this] { send_message(); });
  auto send_button = Button("Send", [this] { send_message(); }, button_style(Color::Green));
  auto count_input = LineInput(&ping_count_text_, "20");
  auto interval_input = LineInput(&ping_interval_text_, "1000");
  auto size_input = LineInput(&ping_size_text_, "16");
  auto ping_button = Button(&ping_label_, [this] { toggle_ping(); }, button_style(Color::Magenta));
  auto rssi_button = Button("RSSI F6", [this] { controller_.read_link_quality(); }, button_style(Color::Cyan));
  auto hex_checkbox = Checkbox("hex view F9", &hex_view_);
  auto auto_rssi_checkbox = Checkbox("auto RSSI", &auto_rssi_);
  auto clear_button = Button("Clear", [this] {
    model_.clear_log();
    model_.reset_stats();
    log_scroll_ = 0;
  }, button_style(Color::Yellow));
  auto terminal = Container::Vertical({
      Container::Horizontal({dest_input, reply_button, bcast_button}),
      Container::Horizontal({format_toggle, message_input, send_button}),
      Container::Horizontal({count_input, interval_input, size_input, ping_button}),
      Container::Horizontal({rssi_button, hex_checkbox, auto_rssi_checkbox, clear_button}),
  });

  // Global Tab order (FTXUI's Tab only cycles inside the innermost container).
  for (const auto& c : {apply_button, revert_button, reload_button, restart_button, reset_button}) {
    focus_ring_.push_back(c);
  }
  for (const auto& c : {message_input, send_button, dest_input, reply_button, bcast_button, format_toggle, count_input,
                        interval_input, size_input, ping_button, rssi_button, hex_checkbox, auto_rssi_checkbox,
                        clear_button, port_input, connect_button, disconnect_button}) {
    focus_ring_.push_back(c);
  }

  auto layout = Container::Horizontal({
      Container::Vertical({connection, config_rows_, config_buttons}),
      terminal,
  });

  auto main = Renderer(layout, [=] {
    form_.focused = nullptr;  // set again by the focused row while rendering

    auto connection_box =
        window(text(" Connection "), hbox({text(" Port ") | bold, port_input->Render() | flex, text(" "),
                                           connect_button->Render(), text(" "), disconnect_button->Render()}));

    auto config_box = window(text(" Configuration "), vbox({
                                                          config_rows_->Render(),
                                                          separatorLight(),
                                                          render_help() | size(HEIGHT, GREATER_THAN, 7) | flex,
                                                          separatorLight(),
                                                          config_buttons->Render() | center,
                                                      }));

    Element dest_row;
    if (is_root()) {
      dest_row = hbox({text(" To ") | bold, dest_input->Render() | flex, text(" "), reply_button->Render(),
                       text(" "), bcast_button->Render()});
    } else {
      dest_row = hbox({text(" To ") | bold, text("SLAVE: sends to its pre-configured peer (no address)") | dim});
    }
    auto controls = vbox({
        dest_row,
        hbox({text(" "), format_toggle->Render(), text(" ▸ ") | bold, message_input->Render() | flex, text(" "),
              send_button->Render()}),
        hbox({text(" Ping ") | bold, text("n "), count_input->Render() | size(WIDTH, EQUAL, 5), text(" every "),
              interval_input->Render() | size(WIDTH, EQUAL, 6), text("ms  size "),
              size_input->Render() | size(WIDTH, EQUAL, 4), text("B "), filler(),
              ping_button->Render()}),
        hbox({text(" "), rssi_button->Render(), text("  "), hex_checkbox->Render(), text("  "),
              auto_rssi_checkbox->Render(), filler(), clear_button->Render()}),
    });
    auto terminal_box =
        window(text(" Tx / Rx terminal "), vbox({render_terminal(snapshot_) | flex, separatorLight(), controls}));

    auto left = vbox({connection_box, config_box | flex});
    auto right = vbox({render_link(snapshot_), terminal_box | flex});
    const bool narrow = Terminal::Size().dimx < 120;
    Element body = narrow ? vbox({left, right | flex}) : hbox({left | size(WIDTH, EQUAL, 64), right | flex});
    return vbox({render_header(snapshot_), body | flex, render_footer(snapshot_)});
  });

  auto busy_modal = Renderer([this] { return render_busy_modal(snapshot_); });
  auto yes = Button("Yes, erase configuration", [this] {
    confirm_reset_ = false;
    controller_.factory_reset();
  }, button_style(Color::Red));
  auto no = Button("Cancel", [this] { confirm_reset_ = false; }, button_style(Color::Green));
  confirm_dialog_ = Renderer(Container::Horizontal({no, yes}), [this, yes, no] {
    return vbox({render_confirm_modal(), hbox({filler(), no->Render(), text("   "), yes->Render(), filler()})}) |
           borderDouble | color(Color::Red) | size(WIDTH, EQUAL, 60);
  });

  root_ = main | Modal(busy_modal, &busy_modal_) | Modal(confirm_dialog_, &confirm_reset_);
  root_ = CatchEvent(root_, [this](Event event) {
    refresh();
    return handle_global(event);
  });
  // Refresh model-derived state *before* the Modal wrappers read busy_modal_.
  root_ = Renderer(root_, [this, inner = root_] {
    refresh();
    return inner->Render();
  });
  rows.front()->TakeFocus();  // start on the first parameter
}

// --- Rendering ----------------------------------------------------------------------------

void TuiApp::refresh() {
  snapshot_ = model_.snapshot();
  busy_modal_ = is_modal_job(snapshot_.busy);
  ping_label_ = snapshot_.ping_running ? "■ Stop ping F8" : "▶ Ping test F8";
  if (snapshot_.config_version != form_version_) {
    form_.load(snapshot_.device_config);
    form_version_ = snapshot_.config_version;
  }
  controller_.set_auto_rssi(auto_rssi_);
}

Element TuiApp::render_header(const Snapshot& s) {
  Elements parts{text(" ◆ TarangNet ") | bold | color(Color::Cyan)};
  parts.push_back(text(s.connected ? " ● CONNECTED " : " ○ OFFLINE ") |
                  color(s.connected ? Color::Green : Color::Red) | bold);
  if (!s.port.empty()) parts.push_back(text(s.port + " @ " + std::to_string(s.baud) + " bps ") | dim);
  if (const auto role = s.device_config.find(CommandId::Role)) {
    parts.push_back(text(" " + spec_for(CommandId::Role).format(*role) + " ") | inverted |
                    color(*role == 1 ? Color::Magenta : Color::Blue));
  }
  if (s.info) parts.push_back(text("  EUI " + s.info->eui.to_string()) | bold);
  parts.push_back(filler());
  if (!s.busy.empty()) {
    static const char* kSpinner[] = {"⠋", "⠙", "⠹", "⠸", "⠼", "⠴", "⠦", "⠧", "⠇", "⠏"};
    const auto tick = std::chrono::steady_clock::now().time_since_epoch() / std::chrono::milliseconds(100);
    parts.push_back(text(std::string(kSpinner[tick % 10]) + " " + s.busy + " ") | color(Color::Yellow));
  }
  if (controller_.simulated()) parts.push_back(text(" SIMULATOR ") | inverted | color(Color::Yellow));
  return hbox(std::move(parts)) | border;
}

Element TuiApp::render_help() {
  const ParamSpec* spec = form_.focused;
  if (spec == nullptr) {
    return paragraph("Select a parameter (↑/↓) and change it with ←/→. Changed values are marked ●. "
                     "Apply & Save writes only the changes, saves them to flash, restarts the module and "
                     "verifies the result.") |
           dim;
  }
  Elements lines;
  lines.push_back(hbox({text(spec->name) | bold | color(Color::Cyan), text("  " + command_label(spec->id)) | dim,
                        filler(), text(spec->needs_restart ? "takes effect after save+restart" : "") | dim}));
  const auto value = form_.draft.find(spec->id);
  if (const auto it = form_.error.find(spec->id); it != form_.error.end()) {
    lines.push_back(paragraph(it->second) | color(Color::Red));
  } else if (value && spec->option(*value) && !spec->option(*value)->detail.empty()) {
    lines.push_back(paragraph("▸ " + spec->option(*value)->detail) | color(Color::Yellow));
  }
  if (spec->id == CommandId::DataRate && value) {
    try {
      const auto rate = data_rate_for_index(static_cast<std::uint8_t>(*value));
      const auto toa16 = std::chrono::duration<double, std::milli>(estimate_time_on_air(rate, 16)).count();
      const auto toa64 = std::chrono::duration<double, std::milli>(estimate_time_on_air(rate, 64)).count();
      lines.push_back(text("▸ time-on-air ≈ " + fmt_ms(toa16) + " (16 B), " + fmt_ms(toa64) + " (64 B)") |
                      color(Color::Yellow));
    } catch (const std::exception&) {
    }
  }
  if (spec->id == CommandId::BaudRate && form_.modified(spec->id)) {
    lines.push_back(paragraph("▸ The host port follows automatically after the restart.") | color(Color::Yellow));
  }
  lines.push_back(paragraph(spec->help) | dim);
  return vbox(std::move(lines));
}

Element TuiApp::render_link(const Snapshot& s) {
  const auto& q = s.link;
  Element rssi_line;
  Element snr_line;
  if (q.valid()) {
    const float rssi_ratio = static_cast<float>(*q.rssi_dbm + 130) / 110.0F;
    rssi_line = hbox({text(" RSSI ") | bold, text(std::to_string(*q.rssi_dbm) + " dBm") | size(WIDTH, EQUAL, 9),
                      quality_gauge(rssi_ratio, rssi_color(*q.rssi_dbm))});
    const double snr = q.snr_db.value_or(0.0);
    char snr_text[16];
    std::snprintf(snr_text, sizeof(snr_text), "%+.0f dB", snr);
    snr_line = hbox({text(" SNR  ") | bold, text(snr_text) | size(WIDTH, EQUAL, 9),
                     quality_gauge(static_cast<float>((snr + 20.0) / 35.0),
                                   snr >= 0 ? Color::Green : (snr > -10 ? Color::Yellow : Color::Red))});
  } else {
    rssi_line = hbox({text(" RSSI ") | bold, text("no packet received yet") | dim});
    snr_line = hbox({text(" SNR  ") | bold, text("—") | dim});
  }

  const auto& st = s.stats;
  auto stat = [](const std::string& label, const std::string& value, Color c) {
    return hbox({text(label) | dim, text(value) | bold | color(c), text("  ")});
  };
  const auto success = st.success_percent();
  const auto avg = st.average_latency_ms();
  auto stats_line = hbox({text(" "), stat("TX ", std::to_string(st.tx), Color::Cyan),
                          stat("ACK ", std::to_string(st.ack), Color::Green),
                          stat("NACK ", std::to_string(st.nack), Color::Red),
                          stat("no-ack ", std::to_string(st.timeout), Color::Orange1),
                          stat("RX ", std::to_string(st.rx), Color::Green),
                          stat("success ", success ? std::to_string(*success) + "%" : "—",
                               success && *success < 90 ? Color::Red : Color::Green),
                          stat("latency ", avg ? std::to_string(*avg) + " ms avg" : "—", Color::White)});

  Elements identity;
  if (s.info) {
    identity.push_back(text(" FW ") | dim);
    identity.push_back(text(s.info->firmware_version));
    identity.push_back(text("  HW ") | dim);
    identity.push_back(text(s.info->hardware_version));
  } else {
    identity.push_back(text(" not connected") | dim);
  }
  if (const auto dr = s.device_config.find(CommandId::DataRate)) {
    identity.push_back(text("  ") );
    identity.push_back(text(spec_for(CommandId::DataRate).format(*dr)) | color(Color::Cyan));
  }
  if (const auto ch = s.device_config.find(CommandId::Channel)) {
    identity.push_back(text("  ") );
    identity.push_back(text(spec_for(CommandId::Channel).format(*ch)) | color(Color::Cyan));
  }
  if (const auto pan = s.device_config.find(CommandId::PanId)) {
    identity.push_back(text("  PAN ") | dim);
    identity.push_back(text(spec_for(CommandId::PanId).format(*pan)) | color(Color::Cyan));
  }

  return window(text(" Link & device "),
                vbox({hbox(std::move(identity)), rssi_line, snr_line,
                      hbox({text(" RSSI history ") | dim, sparkline(s.rssi_history, -130, -20, 60)}),
                      stats_line}));
}

Element TuiApp::render_terminal(const Snapshot& s) {
  Elements lines;
  const std::size_t start = s.log.size() > 400 ? s.log.size() - 400 : 0;
  for (std::size_t i = start; i < s.log.size(); ++i) {
    const auto& e = s.log[i];
    Element tag;
    Color c = Color::White;
    switch (e.kind) {
      case LogEntry::Kind::Tx: tag = text(" TX ▶ "); c = Color::Cyan; break;
      case LogEntry::Kind::Rx: tag = text(" RX ◀ "); c = Color::Green; break;
      case LogEntry::Kind::Status: tag = text(" ST   "); c = Color::Blue; break;
      case LogEntry::Kind::System: tag = text(" SYS  "); c = Color::GrayLight; break;
      case LogEntry::Kind::Warning: tag = text(" WARN "); c = Color::Yellow; break;
      case LogEntry::Kind::Error: tag = text(" ERR  "); c = Color::Red; break;
    }
    Elements row{text(clock_time(e.time)) | dim, tag | bold | color(c)};
    if (!e.peer.empty()) row.push_back(text(short_eui(e.peer) + " ") | color(Color::Magenta));
    const bool payload = e.kind == LogEntry::Kind::Tx || e.kind == LogEntry::Kind::Rx;
    if (payload) {
      row.push_back(text(hex_view_ ? e.hex : "\"" + e.text + "\"") | color(c));
    } else {
      row.push_back(text(e.text) | (e.kind == LogEntry::Kind::System ? dim : color(c)));
    }
    if (!e.trailer.empty()) {
      const bool bad = e.trailer.rfind("NACK", 0) == 0 || e.trailer.rfind("NO ACK", 0) == 0;
      row.push_back(text("  " + e.trailer) | bold | color(bad ? Color::Red : Color::Green));
    }
    lines.push_back(hbox(std::move(row)));
  }
  if (lines.empty()) {
    lines.push_back(text(" Received and transmitted packets appear here. "
                         "Type a payload below and press Enter.") | dim);
  }
  const int focus_index = std::max(0, static_cast<int>(lines.size()) - 1 - log_scroll_);
  lines[static_cast<std::size_t>(focus_index)] = lines[static_cast<std::size_t>(focus_index)] | focus;
  auto view = vbox(std::move(lines)) | yframe | vscroll_indicator;
  if (log_scroll_ > 0) {
    return vbox({view | flex,
                 text(" ↑ scrolled " + std::to_string(log_scroll_) + " lines — End to follow ") | inverted | dim});
  }
  return view;
}

Element TuiApp::render_footer(const Snapshot& s) {
  auto status = text(" " + s.status_line) | (s.status_is_error ? color(Color::Red) : color(Color::Green));
  auto keys = hbox({key_hint("Tab", "next"), key_hint("←→", "change"), key_hint("F2", "save"),
                    key_hint("F5", "reload"), key_hint("F6", "RSSI"), key_hint("F8", "ping"),
                    key_hint("F9", "hex"), key_hint("PgUp/Dn", "scroll"), key_hint("F10", "quit")});
  Elements right;
  if (!controller_.log_path().empty()) right.push_back(text("logs: " + controller_.log_path() + " ") | dim);
  return vbox({hbox({status | flex, hbox(std::move(right))}), keys | dim});
}

Element TuiApp::render_busy_modal(const Snapshot& s) {
  Elements lines{text(" " + s.busy + "… ") | bold | color(Color::Yellow), separatorLight()};
  for (const auto& line : s.progress) lines.push_back(text(" ✓ " + line) | dim);
  lines.push_back(text(" Please wait; the module serves one command at a time.") | dim);
  return vbox(std::move(lines)) | borderRounded | size(WIDTH, GREATER_THAN, 50) | clear_under;
}

Element TuiApp::render_confirm_modal() {
  return vbox({
      text(" Factory reset ") | bold | center,
      separatorLight(),
      paragraph("Restore the module's factory defaults, save them to flash and restart it? "
                "The resulting configuration is read back and shown. Note: firmware v0_0_9 was observed to "
                "reset the role to SLAVE but keep its vendor-provisioned data rate, channel and PAN ID."),
      text(""),
  });
}

// --- Actions ------------------------------------------------------------------------------

bool TuiApp::is_root() const {
  return form_.device.find(CommandId::Role) == static_cast<std::uint32_t>(Role::Root);
}

void TuiApp::apply() {
  if (!form_.valid()) {
    model_.status("Fix the invalid values (marked ✗) before saving", true);
    return;
  }
  if (!form_.any_modified()) {
    model_.status("No changes to save");
    return;
  }
  controller_.apply(form_.draft);
}

std::optional<Eui> TuiApp::destination(bool required) {
  if (destination_text_.empty()) {
    if (required) throw std::invalid_argument("ROOT mode: enter a destination EUI (or press ↩ last sender)");
    return std::nullopt;
  }
  return Eui::parse(destination_text_);
}

void TuiApp::send_message() {
  try {
    if (message_text_.empty()) return;
    const Bytes payload = format_index_ == 1 ? parse_hex(message_text_)
                                             : Bytes(message_text_.begin(), message_text_.end());
    const bool root = is_root();
    const auto limit = TarangDevice::max_payload(root);
    if (payload.size() > limit) {
      throw std::invalid_argument("payload too long: " + std::to_string(payload.size()) + " > " +
                                  std::to_string(limit) + " bytes");
    }
    controller_.send(payload, root ? destination(true) : std::nullopt);
    message_text_.clear();
    log_scroll_ = 0;
  } catch (const std::exception& e) {
    model_.status(e.what(), true);
  }
}

void TuiApp::toggle_ping() {
  if (snapshot_.ping_running) {
    controller_.stop_ping();
    return;
  }
  try {
    PingSettings settings;
    settings.count = std::stoi(ping_count_text_);
    settings.interval_ms = std::stoi(ping_interval_text_);
    settings.payload_size = std::stoi(ping_size_text_);
    if (settings.count < 1 || settings.interval_ms < 0 || settings.payload_size < 1 ||
        settings.payload_size > static_cast<int>(TarangDevice::max_payload(is_root()))) {
      throw std::invalid_argument("invalid ping settings");
    }
    settings.destination = is_root() ? destination(true) : std::nullopt;
    model_.reset_stats();
    controller_.start_ping(settings);
  } catch (const std::exception& e) {
    model_.status(std::string("Ping: ") + e.what(), true);
  }
}

void TuiApp::focus_step(int direction) {
  if (focus_ring_.empty()) return;
  int current = focus_index_;  // fallback when focus sits outside the ring
  for (std::size_t i = 0; i < focus_ring_.size(); ++i) {
    if (focus_ring_[i]->Focused()) current = static_cast<int>(i);
  }
  const int n = static_cast<int>(focus_ring_.size());
  focus_index_ = ((current + direction) % n + n) % n;
  focus_ring_[static_cast<std::size_t>(focus_index_)]->TakeFocus();
}

bool TuiApp::handle_global(const Event& event) {
  if (confirm_reset_) {
    if (event == Event::Escape) {
      confirm_reset_ = false;
      return true;
    }
    return false;
  }
  if (busy_modal_) {
    // Swallow keyboard input while the module is busy, but allow quitting.
    if (event == Event::F10 || event.input() == "\x11") {
      quit_();
      return true;
    }
    return !event.is_mouse();
  }
  if (event == Event::Tab) {
    focus_step(+1);
    return true;
  }
  if (event == Event::TabReverse) {
    focus_step(-1);
    return true;
  }
  if (event == Event::F2) {
    apply();
    return true;
  }
  if (event == Event::F5) {
    controller_.reload();
    return true;
  }
  if (event == Event::F6) {
    controller_.read_link_quality();
    return true;
  }
  if (event == Event::F8) {
    toggle_ping();
    return true;
  }
  if (event == Event::F9) {
    hex_view_ = !hex_view_;
    return true;
  }
  if (event == Event::F10 || event.input() == "\x11") {  // Ctrl+Q
    quit_();
    return true;
  }
  if (event == Event::PageUp) {
    log_scroll_ += 10;
    return true;
  }
  if (event == Event::PageDown) {
    log_scroll_ = std::max(0, log_scroll_ - 10);
    return true;
  }
  if (event == Event::End) {
    log_scroll_ = 0;
    return false;
  }
  return false;
}

}  // namespace tarang::tui
