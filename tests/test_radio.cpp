#include "tarang/device.hpp"
#include "tarang/radio.hpp"

#include <gtest/gtest.h>

using namespace tarang;
using namespace std::chrono;

TEST(LinkQuality, ParsesLabelledForms) {
  auto q = parse_link_quality("RSSI: -45 dBm, SNR: 12 dB");
  ASSERT_TRUE(q.valid());
  EXPECT_EQ(*q.rssi_dbm, -45);
  EXPECT_DOUBLE_EQ(*q.snr_db, 12.0);

  q = parse_link_quality("SNR:-7.5 RSSI:-118");
  EXPECT_EQ(*q.rssi_dbm, -118);
  EXPECT_DOUBLE_EQ(*q.snr_db, -7.5);
}

TEST(LinkQuality, ParsesBareNumbers) {
  auto q = parse_link_quality("-80,3");
  EXPECT_EQ(*q.rssi_dbm, -80);
  EXPECT_DOUBLE_EQ(*q.snr_db, 3.0);
  q = parse_link_quality("-45 dBm");
  EXPECT_EQ(*q.rssi_dbm, -45);
  EXPECT_FALSE(q.snr_db.has_value());
}

TEST(LinkQuality, FirmwareFormatBeforeFirstPacket) {
  const auto q = parse_link_quality("0,0");  // v0_0_9 before any reception
  EXPECT_FALSE(q.valid());
  const auto r = parse_link_quality("-61,7");
  ASSERT_TRUE(r.valid());
  EXPECT_EQ(*r.rssi_dbm, -61);
  EXPECT_DOUBLE_EQ(*r.snr_db, 7.0);
}

TEST(LinkQuality, EmptyReportIsInvalid) {
  const auto q = parse_link_quality("");
  EXPECT_FALSE(q.valid());
  EXPECT_FALSE(q.snr_db.has_value());
}

TEST(LinkQuality, Grades) {
  EXPECT_EQ(rssi_grade(-50), 3);
  EXPECT_EQ(rssi_grade(-85), 2);
  EXPECT_EQ(rssi_grade(-100), 1);
  EXPECT_EQ(rssi_grade(-125), 0);
}

TEST(Airtime, MatchesSemtechCalculator) {
  // Reference values from the Semtech LoRa calculator (CR 4/5, 8 preamble, CRC, explicit header).
  const auto sf7 = duration_cast<microseconds>(lora_time_on_air({7, 125}, 20)).count();
  EXPECT_NEAR(static_cast<double>(sf7) / 1000.0, 56.6, 0.2);
  const auto sf12 = duration_cast<microseconds>(lora_time_on_air({12, 125}, 20)).count();
  EXPECT_NEAR(static_cast<double>(sf12) / 1000.0, 1318.9, 1.0);
}

TEST(Airtime, SendTimeoutGrowsWithConfirmAndSlowRates) {
  const auto fast = recommended_send_timeout({7, 500}, 10, false);
  const auto slow = recommended_send_timeout({12, 125}, 10, false);
  const auto slow_confirm = recommended_send_timeout({12, 125}, 10, true);
  EXPECT_LT(fast, slow);
  EXPECT_LT(slow, slow_confirm);
  EXPECT_GE(fast, milliseconds(1500));
}
