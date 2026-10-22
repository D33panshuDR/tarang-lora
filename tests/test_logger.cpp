#include "tarang/logger.hpp"

#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <sstream>
#include <unistd.h>

using namespace tarang;
namespace fs = std::filesystem;

namespace {
std::string slurp(const std::string& path) {
  std::ifstream in(path);
  std::stringstream ss;
  ss << in.rdbuf();
  return ss.str();
}
}  // namespace

TEST(FileLogger, WritesRawAndAppLogs) {
  const auto dir = fs::temp_directory_path() / ("tarang_log_test_" + std::to_string(::getpid()));
  fs::remove_all(dir);
  {
    FileLogger logger(dir.string());
    logger.on_bytes_sent({0x2B, 0x05, 0x02, 0x00, 0x00, 0x0B});
    logger.on_frame_received(Frame{0x2B, 0x81, {0x00}});
    RxPacket packet;
    packet.source = Eui::parse("3C:C1:F6:05:00:00:00:02");
    packet.data = {'h', 'i'};
    logger.on_data_received(packet);
    logger.note("hello");
  }
  const auto raw = slurp((dir / "tarang_raw_hex.log").string());
  const auto app = slurp((dir / "tarang_app_data.log").string());
  EXPECT_NE(raw.find("TX  2B 05 02 00 00 0B"), std::string::npos);
  EXPECT_NE(raw.find("RX  2B 03 81 00"), std::string::npos);
  EXPECT_NE(app.find("from 3C:C1:F6:05:00:00:00:02 [2 B] 68 69  \"hi\""), std::string::npos);
  EXPECT_NE(app.find("NOTE hello"), std::string::npos);
  fs::remove_all(dir);
}

TEST(RotatingFile, RotatesWhenFull) {
  const auto dir = fs::temp_directory_path() / ("tarang_rot_test_" + std::to_string(::getpid()));
  fs::remove_all(dir);
  fs::create_directories(dir);
  const auto path = (dir / "x.log").string();
  {
    RotatingFile file(path, 100);
    for (int i = 0; i < 20; ++i) file.write_line("0123456789");
  }
  EXPECT_TRUE(fs::exists(path + ".1"));
  EXPECT_LT(fs::file_size(path), 200u);
  fs::remove_all(dir);
}
