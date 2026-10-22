/// @file app.hpp
/// @brief FTXUI view of the TarangNet configurator & tester.
#pragma once

#include "app_model.hpp"
#include "controller.hpp"
#include "widgets.hpp"

#include <ftxui/component/component.hpp>

#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace tarang::tui {

/// Builds and owns the component tree. Rendering reads an AppModel snapshot;
/// user actions are forwarded to the Controller.
class TuiApp {
 public:
  /// @param quit  Called when the user asks to exit (F10 / Ctrl+Q / Quit).
  TuiApp(AppModel& model, Controller& controller, std::function<void()> quit);

  ftxui::Component component() const { return root_; }

 private:
  void build();
  ftxui::Element render();
  ftxui::Element render_header(const Snapshot& s);
  ftxui::Element render_config(const Snapshot& s);
  ftxui::Element render_help();
  ftxui::Element render_link(const Snapshot& s);
  ftxui::Element render_terminal(const Snapshot& s);
  ftxui::Element render_footer(const Snapshot& s);
  ftxui::Element render_busy_modal(const Snapshot& s);
  ftxui::Element render_confirm_modal();

  void refresh();  ///< Pulls a model snapshot and derived UI state.
  bool handle_global(const ftxui::Event& event);
  void focus_step(int direction);
  void apply();
  void send_message();
  void toggle_ping();
  std::optional<Eui> destination(bool required);
  bool is_root() const;

  AppModel& model_;
  Controller& controller_;
  std::function<void()> quit_;
  ConfigForm form_;
  std::uint64_t form_version_ = 0;
  Snapshot snapshot_;  ///< Snapshot used by the current frame.

  // Terminal / test state
  std::string port_text_;
  std::string destination_text_;
  std::string message_text_;
  std::string ping_count_text_ = "20";
  std::string ping_interval_text_ = "1000";
  std::string ping_size_text_ = "16";
  int format_index_ = 0;  ///< 0 = text, 1 = hex payload input.
  std::vector<std::string> format_entries_{"Text", "Hex"};
  std::string ping_label_ = "▶ Ping test F8";
  bool hex_view_ = false;
  bool auto_rssi_ = true;
  int log_scroll_ = 0;  ///< Lines scrolled up from the newest entry.
  bool confirm_reset_ = false;
  bool busy_modal_ = false;  ///< Derived from the model on every frame.

  std::vector<ftxui::Component> focus_ring_;
  int focus_index_ = 0;
  ftxui::Component root_;
  ftxui::Component config_rows_;
  ftxui::Component confirm_dialog_;
};

}  // namespace tarang::tui
