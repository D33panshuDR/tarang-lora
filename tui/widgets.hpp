/// @file widgets.hpp
/// @brief Reusable FTXUI widgets: parameter editor rows, gauges, sparklines.
#pragma once

#include "tarang/parameters.hpp"

#include <ftxui/component/component.hpp>
#include <ftxui/dom/elements.hpp>

#include <deque>
#include <functional>
#include <map>
#include <string>

namespace tarang::tui {

/// Editable copy of the module configuration backing the form.
struct ConfigForm {
  ModuleConfig draft;                      ///< Values the user wants.
  ModuleConfig device;                     ///< Values last read from the module.
  std::map<CommandId, std::string> text;   ///< Text of free-form inputs (PAN ID).
  std::map<CommandId, std::string> error;  ///< Validation error per parameter.
  const ParamSpec* focused = nullptr;      ///< Parameter whose row has focus (for help).

  /// Replaces both draft and device values (after a read from the module).
  void load(const ModuleConfig& config);
  bool modified(CommandId id) const { return draft.find(id) != device.find(id); }
  bool any_modified() const { return !draft.diff(device).empty(); }
  bool valid() const { return error.empty(); }
};

/// One configuration row: "Name   ◀ value ▶  ●".
/// Enum/Integer parameters are changed with ←/→ (or +/-, mouse clicks on the
/// arrows); Hex parameters (PAN ID) are typed.
ftxui::Component ParamRow(const ParamSpec& spec, ConfigForm& form, std::function<void()> on_submit);

/// Horizontal bar coloured by quality; `ratio` in [0,1].
ftxui::Element quality_gauge(float ratio, ftxui::Color color);

/// Text sparkline (▁▂▃▄▅▆▇█) of values between `low` and `high`.
ftxui::Element sparkline(const std::deque<int>& values, int low, int high, int width);

/// Colour for an RSSI value (green good .. red poor).
ftxui::Color rssi_color(int rssi_dbm);

/// Single-line text input (Enter calls on_enter, never inserts a newline).
ftxui::Component LineInput(std::string* content, const std::string& placeholder,
                           std::function<void()> on_enter = {});

}  // namespace tarang::tui
