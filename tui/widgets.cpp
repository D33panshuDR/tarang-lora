#include "widgets.hpp"

#include <ftxui/component/component_base.hpp>
#include <ftxui/component/event.hpp>
#include <ftxui/component/mouse.hpp>

#include <algorithm>
#include <cstdio>

namespace tarang::tui {

using namespace ftxui;

void ConfigForm::load(const ModuleConfig& config) {
  device = config;
  draft = config;
  error.clear();
  for (const auto* spec : config_params()) {
    if (spec->kind == ValueKind::Hex) {
      const auto value = config.find(spec->id);
      text[spec->id] = value ? spec->format(*value) : std::string();
    }
  }
}

namespace {

constexpr int kNameWidth = 24;
constexpr int kValueWidth = 22;

/// Steps an Enum/Integer value by `delta`, wrapping around for enums.
std::uint32_t step_value(const ParamSpec& spec, std::uint32_t value, int delta) {
  if (spec.kind == ValueKind::Enum && !spec.options.empty()) {
    auto it = std::find_if(spec.options.begin(), spec.options.end(),
                           [&](const Option& o) { return o.value == value; });
    long index = it == spec.options.end() ? 0 : std::distance(spec.options.begin(), it) + delta;
    const long size = static_cast<long>(spec.options.size());
    index = ((index % size) + size) % size;
    return spec.options[static_cast<std::size_t>(index)].value;
  }
  const long next = static_cast<long>(value) + delta;
  return static_cast<std::uint32_t>(std::clamp<long>(next, spec.min_value, spec.max_value));
}

class ParamRowBase : public ComponentBase {
 public:
  ParamRowBase(const ParamSpec& spec, ConfigForm& form, std::function<void()> on_submit)
      : spec_(spec), form_(form), on_submit_(std::move(on_submit)) {
    if (spec_.kind == ValueKind::Hex) {
      InputOption option;
      option.content = &form_.text[spec_.id];
      option.placeholder = std::string(spec_.width * 2, 'F');
      option.multiline = false;
      option.on_change = [this] { parse_text(); };
      option.on_enter = [this] {
        if (on_submit_) on_submit_();
      };
      option.transform = [](InputState state) {
        state.element |= size(WIDTH, EQUAL, kValueWidth - 4);
        if (state.focused) state.element |= inverted;
        return state.element;
      };
      input_ = Input(option);
      Add(input_);
    }
  }

  bool Focusable() const override { return true; }

  Element Render() override {
    const bool focused = Focused();
    if (focused) form_.focused = &spec_;
    const auto value = form_.draft.find(spec_.id);
    const bool modified = form_.modified(spec_.id);
    const bool has_error = form_.error.count(spec_.id) != 0;

    Element name = text(" " + spec_.name) | size(WIDTH, EQUAL, kNameWidth);
    if (focused) name = name | bold | color(Color::Cyan);

    Element editor;
    if (input_) {
      editor = hbox({text("  0x") | dim, input_->Render() | (has_error ? color(Color::Red) : nothing)});
    } else {
      const std::string label = value ? spec_.format(*value) : std::string("?");
      auto left = text(" ◀ ") | reflect(left_box_);
      auto right = text(" ▶ ") | reflect(right_box_);
      auto body = text(label) | center | size(WIDTH, EQUAL, kValueWidth - 6);
      if (focused) {
        body = body | inverted;
        left = left | color(Color::Cyan);
        right = right | color(Color::Cyan);
      } else {
        left = left | dim;
        right = right | dim;
      }
      editor = hbox({left, body, right});
    }
    Element marker = text(modified ? " ● " : "   ");
    if (modified) marker = marker | color(Color::Yellow) | bold;
    if (has_error) marker = text(" ✗ ") | color(Color::Red) | bold;

    auto row = hbox({text(focused ? "▸" : " ") | color(Color::Cyan), name, editor, marker});
    return row | reflect(row_box_);
  }

  bool OnEvent(Event event) override {
    if (event.is_mouse()) return OnMouse(event);
    if (input_) {
      // Up/Down always navigate between rows; the input only edits text.
      if (event == Event::ArrowUp || event == Event::ArrowDown) return false;
      return ComponentBase::OnEvent(event);
    }
    if (!Focused()) return false;
    if (event == Event::ArrowLeft || event == Event::Character('-')) {
      change(-1);
      return true;
    }
    if (event == Event::ArrowRight || event == Event::Character('+') ||
        event == Event::Character(' ')) {
      change(+1);
      return true;
    }
    if (event == Event::Return && on_submit_) {
      on_submit_();
      return true;
    }
    return false;
  }

 private:
  bool OnMouse(Event event) {
    auto& mouse = event.mouse();
    if (!row_box_.Contain(mouse.x, mouse.y)) return false;
    if (input_) {
      TakeFocus();
      return ComponentBase::OnEvent(event);
    }
    if (mouse.button == Mouse::WheelUp || mouse.button == Mouse::WheelDown) {
      TakeFocus();
      change(mouse.button == Mouse::WheelUp ? +1 : -1);
      return true;
    }
    if (mouse.button != Mouse::Left || mouse.motion != Mouse::Pressed) return false;
    TakeFocus();
    if (left_box_.Contain(mouse.x, mouse.y)) change(-1);
    if (right_box_.Contain(mouse.x, mouse.y)) change(+1);
    return true;
  }

  void change(int delta) {
    const auto current = form_.draft.find(spec_.id).value_or(spec_.default_value);
    form_.draft.assign_unchecked(spec_.id, step_value(spec_, current, delta));
    form_.error.erase(spec_.id);
  }

  void parse_text() {
    try {
      form_.draft.set(spec_.id, spec_.parse(form_.text[spec_.id]));
      form_.error.erase(spec_.id);
    } catch (const std::exception& e) {
      form_.error[spec_.id] = e.what();
    }
  }

  const ParamSpec& spec_;
  ConfigForm& form_;
  std::function<void()> on_submit_;
  Component input_;
  Box row_box_;
  Box left_box_;
  Box right_box_;
};

}  // namespace

Component ParamRow(const ParamSpec& spec, ConfigForm& form, std::function<void()> on_submit) {
  return Make<ParamRowBase>(spec, form, std::move(on_submit));
}

Element quality_gauge(float ratio, Color color) {
  return gauge(std::clamp(ratio, 0.0F, 1.0F)) | ftxui::color(color) | flex;
}

Element sparkline(const std::deque<int>& values, int low, int high, int width) {
  static const char* kBars[] = {"▁", "▂", "▃", "▄", "▅", "▆", "▇", "█"};
  Elements cells;
  const auto count = std::min<std::size_t>(values.size(), static_cast<std::size_t>(std::max(width, 1)));
  for (std::size_t i = values.size() - count; i < values.size(); ++i) {
    const int v = std::clamp(values[i], low, high);
    const int level = high == low ? 0 : (v - low) * 7 / (high - low);
    cells.push_back(text(kBars[level]) | color(rssi_color(values[i])));
  }
  if (cells.empty()) cells.push_back(text("no samples yet") | dim);
  return hbox(std::move(cells));
}

Color rssi_color(int rssi_dbm) {
  if (rssi_dbm >= -80) return Color::Green;
  if (rssi_dbm >= -100) return Color::Yellow;
  if (rssi_dbm >= -110) return Color::Orange1;
  return Color::Red;
}

Component LineInput(std::string* content, const std::string& placeholder, std::function<void()> on_enter) {
  InputOption option;
  option.content = content;
  option.placeholder = placeholder;
  option.multiline = false;
  if (on_enter) option.on_enter = std::move(on_enter);
  option.transform = [](InputState state) {
    if (state.is_placeholder) state.element |= dim;
    if (state.focused) {
      state.element |= inverted;
    } else {
      state.element |= underlined;
    }
    return state.element;
  };
  return Input(option);
}

}  // namespace tarang::tui
