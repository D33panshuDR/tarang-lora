/// @file main.cpp
/// @brief Entry point of the TarangNet TUI configurator & tester.

#include "app.hpp"
#include "app_model.hpp"
#include "controller.hpp"

#include "tarang/serial_port.hpp"

#include <ftxui/component/screen_interactive.hpp>

#include <atomic>
#include <chrono>
#include <cstdlib>
#include <iostream>
#include <string>
#include <thread>

namespace {

const char* kUsage = R"(tarang_tui - configure and field-test TarangConnect-LN LoRa modules

Usage: tarang_tui [PORT] [options]

Options:
  -p, --port PATH     serial port (default /dev/ttyUSB0)
  -b, --baud RATE     UART rate to try first (default 9600)
      --no-auto-baud  do not scan other rates when the module is silent
      --simulate      run against the built-in module simulator
      --log-dir DIR   directory for raw/app logs (default ./tarang_logs)
      --no-log        disable file logging
  -h, --help          show this help

Keys: Tab/Shift+Tab move, ↑/↓ select, ←/→ change value, F2 save, F5 reload,
      F6 RSSI, F8 ping test, F9 hex view, PgUp/PgDn scroll, F10 or Ctrl+Q quit.
)";

}  // namespace

int main(int argc, char** argv) {
  using namespace tarang::tui;
  ControllerOptions options;
  options.log_dir = "tarang_logs";
  try {
    for (int i = 1; i < argc; ++i) {
      const std::string a = argv[i];
      auto value = [&]() -> std::string {
        if (i + 1 >= argc) throw std::invalid_argument(a + " needs a value");
        return argv[++i];
      };
      if (a == "-h" || a == "--help") {
        std::cout << kUsage;
        return EXIT_SUCCESS;
      } else if (a == "-p" || a == "--port") {
        options.port = value();
      } else if (a == "-b" || a == "--baud") {
        options.baud = std::stoi(value());
      } else if (a == "--no-auto-baud") {
        options.auto_baud = false;
      } else if (a == "--simulate" || a == "--sim") {
        options.simulate = true;
      } else if (a == "--log-dir") {
        options.log_dir = value();
      } else if (a == "--no-log") {
        options.log_dir.clear();
      } else if (!a.empty() && a[0] != '-') {
        options.port = a;
      } else {
        throw std::invalid_argument("unknown option " + a);
      }
    }
  } catch (const std::exception& e) {
    std::cerr << "error: " << e.what() << "\n\n" << kUsage;
    return 2;
  }

  auto screen = ftxui::ScreenInteractive::Fullscreen();
  AppModel model;
  model.set_on_change([&screen] { screen.PostEvent(ftxui::Event::Custom); });
  int exit_code = EXIT_SUCCESS;
  {
    Controller controller(model, options);
    TuiApp app(model, controller, screen.ExitLoopClosure());

    // Animate the busy spinner while background jobs run.
    std::atomic<bool> running{true};
    std::thread ticker([&] {
      while (running) {
        std::this_thread::sleep_for(std::chrono::milliseconds(120));
        if (!model.snapshot().busy.empty()) screen.PostEvent(ftxui::Event::Custom);
      }
    });

    if (!options.simulate && tarang::SerialPort::list_ports().empty()) {
      model.status("No USB serial adapter found - plug in the module and press Connect", true);
    }
    controller.connect(options.port);
    try {
      screen.Loop(app.component());
    } catch (const std::exception& e) {
      std::cerr << "fatal: " << e.what() << "\n";
      exit_code = EXIT_FAILURE;
    }
    running = false;
    ticker.join();
    model.set_on_change({});  // the screen stops accepting events from here on
  }
  return exit_code;
}
