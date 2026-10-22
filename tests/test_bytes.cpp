#include "tarang/bytes.hpp"

#include <gtest/gtest.h>

using namespace tarang;

TEST(Bytes, FormatsHex) {
  EXPECT_EQ(to_hex(Bytes{0x2B, 0x05, 0x0A}), "2B 05 0A");
  EXPECT_EQ(to_hex(Bytes{0xAB, 0xCD}, ':'), "AB:CD");
  EXPECT_EQ(to_hex(Bytes{0xAB, 0xCD}, '\0'), "ABCD");
  EXPECT_EQ(to_hex(Bytes{}), "");
}

TEST(Bytes, ParsesHexInManyForms) {
  const Bytes expected{0x2B, 0x05, 0x02};
  EXPECT_EQ(parse_hex("2B 05 02"), expected);
  EXPECT_EQ(parse_hex("2b:05:02"), expected);
  EXPECT_EQ(parse_hex("2B0502"), expected);
  EXPECT_EQ(parse_hex("0x2B 0x05 0x02"), expected);
  EXPECT_EQ(parse_hex("2B 5 2"), expected);
  EXPECT_EQ(parse_hex("  "), Bytes{});
}

TEST(Bytes, RejectsBadHex) {
  EXPECT_THROW(parse_hex("2B0"), std::invalid_argument);
  EXPECT_THROW(parse_hex("ZZ"), std::invalid_argument);
  EXPECT_THROW(parse_hex("2B 123"), std::invalid_argument);
}

TEST(Bytes, Printable) {
  EXPECT_TRUE(is_printable(Bytes{'h', 'i', '\n'}));
  EXPECT_FALSE(is_printable(Bytes{'h', 0x01}));
  EXPECT_EQ(to_printable(Bytes{'a', 0x00, 'b'}), "a.b");
}

TEST(Eui, ParsesAndFormats) {
  const auto eui = Eui::parse("3c:c1:f6:05:00:00:00:02");
  EXPECT_EQ(eui.to_string(), "3C:C1:F6:05:00:00:00:02");
  EXPECT_EQ(Eui::parse("3CC1F60500000002"), eui);
  EXPECT_EQ(Eui::parse("3C C1 F6 05 00 00 00 02"), eui);
  EXPECT_FALSE(eui.is_broadcast());
  EXPECT_TRUE(Eui::broadcast().is_broadcast());
}

TEST(Eui, RejectsWrongLength) {
  EXPECT_THROW(Eui::parse("3C:C1:F6"), std::invalid_argument);
  EXPECT_THROW(Eui::parse("3C:C1:F6:05:00:00:00:02:FF"), std::invalid_argument);
  EXPECT_THROW(Eui::from_bytes(Bytes(7)), std::invalid_argument);
}
