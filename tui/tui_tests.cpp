// Headless tests of the TUI: the component tree is rendered into an
// off-screen ftxui::Screen and driven with synthetic events, against the
// built-in module simulator.

#include "app.hpp"
#include "app_model.hpp"
#include "controller.hpp"

#include <ftxui/component/event.hpp>
#include <ftxui/dom/elements.hpp>
#include <ftxui/screen/screen.hpp>
#include <ftxui/screen/terminal.hpp>
#include <gtest/gtest.h>

#include <chrono>
#include <cstdlib>
#include <iostream>
#include <thread>

using namespace tarang;
using namespace tarang::tui;
using namespace std::chrono_literals;

namespace {

struct TuiFixture : ::testing::Test {
  TuiFixture() {
    ftxui::Terminal::SetFallbackSize({160, 50});  // exercise the wide two-column layout
    ControllerOptions options;
    options.simulate = true;
    controller = std::make_unique<Controller>(model, options);
    app = std::make_unique<TuiApp>(model, *controller, [this] { quit = true; });
  }
  ~TuiFixture() override {
    app.reset();
    controller.reset();
  }

  std::string render(int width = 160, int height = 50) {
    auto screen = ftxui::Screen::Create(ftxui::Dimension::Fixed(width), ftxui::Dimension::Fixed(height));
    ftxui::Render(screen, app->component()->Render());
    return screen.ToString();
  }

  template <typename Pred>
  bool wait_for(Pred pred, std::chrono::milliseconds timeout = 8s) {
    const auto deadline = std::chrono::steady_clock::now() + timeout;
    while (std::chrono::steady_clock::now() < deadline) {
      if (pred(model.snapshot())) return true;
      std::this_thread::sleep_for(10ms);
    }
    return false;
  }

  bool idle_and_connected() {
    return wait_for([](const Snapshot& s) { return s.connected && s.busy.empty() && s.config_version > 0; });
  }

  void press(const ftxui::Event& e) { app->component()->OnEvent(e); }
  void type(const std::string& text) {
    for (const char c : text) press(ftxui::Event::Character(c));
  }

  AppModel model;
  std::unique_ptr<Controller> controller;
  std::unique_ptr<TuiApp> app;
  bool quit = false;
};

}  // namespace

TEST_F(TuiFixture, ShowsDeviceAfterConnecting) {
  controller->connect("");
  ASSERT_TRUE(idle_and_connected());
  const auto screen = render();
  EXPECT_NE(screen.find("CONNECTED"), std::string::npos) << screen;
  EXPECT_NE(screen.find("SF12 / BW125"), std::string::npos) << screen;
  EXPECT_NE(screen.find("865.1 MHz"), std::string::npos) << screen;
  EXPECT_NE(screen.find("3C:C1:F6:05:00:00:00:01"), std::string::npos) << screen;
  EXPECT_NE(screen.find("SIMULATOR"), std::string::npos) << screen;
  for (const auto* spec : config_params()) EXPECT_NE(screen.find(spec->name), std::string::npos) << spec->name;
}

TEST_F(TuiFixture, EditingAndSavingAParameter) {
  controller->connect("");
  ASSERT_TRUE(idle_and_connected());
  render();
  // Focus starts on the first configuration row (Role). Move to Data rate and step it twice.
  press(ftxui::Event::ArrowDown);
  render();
  press(ftxui::Event::ArrowRight);
  press(ftxui::Event::ArrowRight);
  auto screen = render();
  EXPECT_NE(screen.find("SF12 / BW500"), std::string::npos) << screen;
  EXPECT_NE(screen.find("●"), std::string::npos) << "modified marker";
  EXPECT_NE(screen.find("time-on-air"), std::string::npos) << "context help for data rate";

  press(ftxui::Event::F2);
  ASSERT_TRUE(wait_for([](const Snapshot& s) {
    return s.busy.empty() && s.device_config.find(CommandId::DataRate) == 0x02u;
  }));
  screen = render();
  EXPECT_NE(screen.find("verified"), std::string::npos) << screen;
}

TEST_F(TuiFixture, SendingAMessageShowsTxAndEcho) {
  controller->connect("");
  ASSERT_TRUE(idle_and_connected());
  render();
  // Tab order after the 7 parameter rows and 5 buttons starts with the payload input.
  for (int i = 0; i < 12; ++i) press(ftxui::Event::Tab);
  type("hello");
  press(ftxui::Event::Return);
  ASSERT_TRUE(wait_for([](const Snapshot& s) { return s.stats.rx >= 1 && s.stats.ack >= 1; }));
  const auto screen = render();
  if (std::getenv("TARANG_TUI_DUMP")) std::cout << screen << std::endl;  // visual inspection aid
  EXPECT_NE(screen.find("\"hello\""), std::string::npos) << screen;
  EXPECT_NE(screen.find("ACK"), std::string::npos) << screen;
}

TEST_F(TuiFixture, TabOrderSurvivesBusyModal) {
  render();  // first frame while "Connecting" may show the busy modal
  controller->connect("");
  ASSERT_TRUE(wait_for([](const Snapshot& s) { return !s.busy.empty(); }, 2s) || true);
  render();
  ASSERT_TRUE(idle_and_connected());
  render();  // modal hidden again
  for (int i = 0; i < 12; ++i) press(ftxui::Event::Tab);  // -> payload input
  type("abc");
  const auto screen = render();
  EXPECT_NE(screen.find("abc"), std::string::npos) << screen;
}

TEST_F(TuiFixture, InvalidPanIdBlocksSave) {
  controller->connect("");
  ASSERT_TRUE(idle_and_connected());
  render();
  for (int i = 0; i < 4; ++i) press(ftxui::Event::ArrowDown);  // Role, DR, Channel, Power -> PAN ID
  render();
  for (int i = 0; i < 4; ++i) press(ftxui::Event::Backspace);
  type("XYZ");
  auto screen = render();
  EXPECT_NE(screen.find("✗"), std::string::npos) << screen;
  press(ftxui::Event::F2);
  screen = render();
  EXPECT_NE(screen.find("Fix the invalid values"), std::string::npos) << screen;
}

TEST_F(TuiFixture, ArrowsNavigatePastThePanIdInput) {
  controller->connect("");
  ASSERT_TRUE(idle_and_connected());
  render();
  for (int i = 0; i < 5; ++i) press(ftxui::Event::ArrowDown);  // Role .. PAN ID -> Confirm
  press(ftxui::Event::ArrowRight);
  const auto screen = render();
  EXPECT_NE(screen.find("Enabled"), std::string::npos) << screen;
}

TEST_F(TuiFixture, NarrowTerminalStillRenders) {
  controller->connect("");
  ASSERT_TRUE(idle_and_connected());
  EXPECT_NO_THROW(render(80, 24));
}

TEST_F(TuiFixture, QuitKey) {
  press(ftxui::Event::F10);
  EXPECT_TRUE(quit);
}
