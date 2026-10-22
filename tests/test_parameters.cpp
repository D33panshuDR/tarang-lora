#include "tarang/errors.hpp"
#include "tarang/parameters.hpp"

#include <gtest/gtest.h>

using namespace tarang;

TEST(Parameters, RegistryCoversAllDocumentedCommands) {
  const CommandId documented[] = {CommandId::RestoreDefaults, CommandId::Restart,  CommandId::FlashWrite,
                                  CommandId::BaudRate,        CommandId::DeviceEui, CommandId::HardwareVersion,
                                  CommandId::FirmwareVersion, CommandId::ConfirmMessage, CommandId::DataRate,
                                  CommandId::MaxPower,        CommandId::RssiSnr,  CommandId::Channel,
                                  CommandId::Role,            CommandId::PanId};
  EXPECT_EQ(all_params().size(), std::size(documented));
  for (const auto id : documented) EXPECT_NO_THROW(spec_for(id));
}

TEST(Parameters, ConfigParamsAreTheReadWriteOnes) {
  const auto params = config_params();
  EXPECT_EQ(params.size(), 7u);
  for (const auto* p : params) {
    EXPECT_TRUE(p->is_config()) << p->key;
    EXPECT_FALSE(p->help.empty()) << p->key;
  }
}

TEST(Parameters, DataRateTableMatchesDocument) {
  // §4.22: 0x00 SF12/BW125 ... 0x11 SF7/BW500, three bandwidths per SF.
  EXPECT_EQ(data_rate_for_index(0x00).spreading_factor, 12);
  EXPECT_EQ(data_rate_for_index(0x00).bandwidth_khz, 125);
  EXPECT_EQ(data_rate_for_index(0x01).spreading_factor, 12);
  EXPECT_EQ(data_rate_for_index(0x01).bandwidth_khz, 250);
  EXPECT_EQ(data_rate_for_index(0x09).spreading_factor, 9);
  EXPECT_EQ(data_rate_for_index(0x09).bandwidth_khz, 125);
  EXPECT_EQ(data_rate_for_index(0x11).spreading_factor, 7);
  EXPECT_EQ(data_rate_for_index(0x11).bandwidth_khz, 500);
  EXPECT_THROW(data_rate_for_index(0x12), std::out_of_range);
  EXPECT_NEAR(data_rate_for_index(0x00).bit_rate_bps(), 293.0, 1.0);
  EXPECT_EQ(spec_for(CommandId::DataRate).format(0x0E), "SF8 / BW500");
}

TEST(Parameters, ChannelTableMatchesDocument) {
  EXPECT_DOUBLE_EQ(channel_frequency_mhz(0x00), 865.1);
  EXPECT_DOUBLE_EQ(channel_frequency_mhz(0x09), 866.9);
  EXPECT_DOUBLE_EQ(channel_frequency_mhz(0x0A), 867.3);  // documented jump
  EXPECT_DOUBLE_EQ(channel_frequency_mhz(0x0D), 867.9);
  EXPECT_THROW(channel_frequency_mhz(0x0E), std::out_of_range);
}

TEST(Parameters, BaudTable) {
  EXPECT_EQ(baud_rate_for_index(3), 9600);
  EXPECT_EQ(baud_rate_for_index(7), 115200);
  EXPECT_EQ(baud_index_for_rate(19200), std::optional<std::uint8_t>(4));
  EXPECT_FALSE(baud_index_for_rate(12345).has_value());
}

TEST(Parameters, ParsesHumanInput) {
  EXPECT_EQ(spec_for(CommandId::BaudRate).parse("115200"), 7u);
  EXPECT_EQ(spec_for(CommandId::DataRate).parse("sf9/bw250"), 0x0Au);
  EXPECT_EQ(spec_for(CommandId::DataRate).parse("SF9 / BW250"), 0x0Au);
  EXPECT_EQ(spec_for(CommandId::DataRate).parse("0x0A"), 0x0Au);
  EXPECT_EQ(spec_for(CommandId::Channel).parse("866.1"), 5u);
  EXPECT_EQ(spec_for(CommandId::Channel).parse("866.1 MHz"), 5u);
  EXPECT_EQ(spec_for(CommandId::Channel).parse("13"), 13u);
  EXPECT_EQ(spec_for(CommandId::Role).parse("root"), 1u);
  EXPECT_EQ(spec_for(CommandId::ConfirmMessage).parse("on"), 1u);
  EXPECT_EQ(spec_for(CommandId::ConfirmMessage).parse("Disabled"), 0u);
  EXPECT_EQ(spec_for(CommandId::PanId).parse("1234"), 0x1234u);
  EXPECT_EQ(spec_for(CommandId::PanId).parse("0xBEEF"), 0xBEEFu);
  EXPECT_EQ(spec_for(CommandId::MaxPower).parse("20"), 20u);
  EXPECT_EQ(spec_for(CommandId::MaxPower).parse("0x14"), 20u);
}

TEST(Parameters, RejectsInvalidInput) {
  EXPECT_THROW(spec_for(CommandId::BaudRate).parse("12345"), std::invalid_argument);
  EXPECT_THROW(spec_for(CommandId::Channel).parse("14"), std::invalid_argument);
  EXPECT_THROW(spec_for(CommandId::PanId).parse("12345"), std::invalid_argument);
  EXPECT_THROW(spec_for(CommandId::Role).parse("boss"), std::invalid_argument);
  EXPECT_THROW(spec_for(CommandId::MaxPower).parse("23"), std::invalid_argument);  // hw rejects 0x17+
  EXPECT_THROW(spec_for(CommandId::DeviceEui).validate(0), std::invalid_argument);
}

TEST(Parameters, EncodesBigEndian) {
  EXPECT_EQ(spec_for(CommandId::PanId).encode(0x1234), (Bytes{0x12, 0x34}));
  EXPECT_EQ(spec_for(CommandId::PanId).decode({0xFF, 0xFE}), 0xFFFEu);
  EXPECT_EQ(spec_for(CommandId::Role).encode(1), (Bytes{0x01}));
  EXPECT_THROW(spec_for(CommandId::PanId).decode({0xFF}), ProtocolError);
}

TEST(Parameters, Formatting) {
  EXPECT_EQ(spec_for(CommandId::PanId).format(0xFF), "00FF");
  EXPECT_EQ(spec_for(CommandId::MaxPower).format(0x16), "22 dBm (0x16)");
  EXPECT_EQ(spec_for(CommandId::Role).format(0), "SLAVE");
  EXPECT_EQ(spec_for(CommandId::Channel).format(0x0A), "867.3 MHz");
  EXPECT_EQ(spec_for(CommandId::Channel).format(0x20), "unknown (0x20)");
}

TEST(Parameters, FindByKeyAndAlias) {
  ASSERT_NE(find_param("sf"), nullptr);
  EXPECT_EQ(find_param("sf")->id, CommandId::DataRate);
  EXPECT_EQ(find_param("frequency")->id, CommandId::Channel);
  EXPECT_EQ(find_param("PAN_ID")->id, CommandId::PanId);
  EXPECT_EQ(find_param("bogus"), nullptr);
}

TEST(ModuleConfig, DefaultsAndDiff) {
  const auto defaults = ModuleConfig::factory_defaults();
  EXPECT_EQ(defaults.baud_rate(), 9600);
  EXPECT_EQ(defaults.role(), Role::Slave);
  EXPECT_EQ(defaults.pan_id(), 0xFFFF);
  EXPECT_EQ(defaults.get(CommandId::MaxPower), 0x16u);
  EXPECT_FALSE(defaults.confirm_messages());

  auto changed = defaults;
  changed.set(CommandId::PanId, 0x1234);
  changed.set(CommandId::Role, 1);
  const auto diff = changed.diff(defaults);
  ASSERT_EQ(diff.size(), 2u);
  EXPECT_EQ(diff[0], CommandId::Role);  // config_params() order
  EXPECT_EQ(diff[1], CommandId::PanId);
  EXPECT_TRUE(defaults.diff(defaults).empty());
}

TEST(ModuleConfig, SetValidates) {
  ModuleConfig config;
  EXPECT_THROW(config.set(CommandId::Channel, 99), std::invalid_argument);
  EXPECT_THROW(config.set(CommandId::FirmwareVersion, 1), std::invalid_argument);
  EXPECT_THROW(config.get(CommandId::Channel), std::out_of_range);
  config.assign_unchecked(CommandId::Channel, 99);  // as reported by a module
  EXPECT_EQ(config.get(CommandId::Channel), 99u);
}
