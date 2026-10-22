#include "scripted_transport.hpp"

#include "tarang/device.hpp"
#include "tarang/errors.hpp"
#include "tarang/sim_transport.hpp"

#include <gtest/gtest.h>

#include <condition_variable>
#include <mutex>

using namespace tarang;
using namespace std::chrono_literals;

namespace {

DeviceOptions fast_options() {
  DeviceOptions o;
  o.response_timeout = 300ms;
  o.probe_timeout = 150ms;
  o.restart_delay = 20ms;
  o.restore_timeout = 300ms;
  return o;
}

/// Records listener events for assertions.
class Recorder : public DeviceListener {
 public:
  void on_data_received(const RxPacket& p) override {
    std::lock_guard l(m);
    rx.push_back(p);
    cv.notify_all();
  }
  void on_unsolicited_frame(const Frame& f) override {
    std::lock_guard l(m);
    unsolicited.push_back(f);
    cv.notify_all();
  }
  void on_bytes_discarded(const Bytes& b) override {
    std::lock_guard l(m);
    discarded.insert(discarded.end(), b.begin(), b.end());
  }
  void on_send_completed(const TxRecord& r) override {
    std::lock_guard l(m);
    tx.push_back(r);
  }
  void on_connection_changed(bool c, const std::string&) override {
    std::lock_guard l(m);
    connection.push_back(c);
    cv.notify_all();
  }
  template <typename Pred>
  bool wait(Pred pred) {
    std::unique_lock l(m);
    return cv.wait_for(l, 2s, pred);
  }

  std::mutex m;
  std::condition_variable cv;
  std::vector<RxPacket> rx;
  std::vector<Frame> unsolicited;
  std::vector<TxRecord> tx;
  std::vector<bool> connection;
  Bytes discarded;
};

struct SimFixture : ::testing::Test {
  SimFixture() {
    auto transport = std::make_unique<SimulatedTransport>();
    sim = transport.get();
    device = std::make_unique<TarangDevice>(std::move(transport), fast_options());
    recorder = std::make_shared<Recorder>();
    device->add_listener(recorder);
  }
  SimulatedTransport* sim;
  std::unique_ptr<TarangDevice> device;
  std::shared_ptr<Recorder> recorder;
};

}  // namespace

TEST_F(SimFixture, ConnectsAndReadsIdentity) {
  EXPECT_EQ(device->connect(false), 9600);
  EXPECT_TRUE(device->is_connected());
  const auto info = device->read_info();
  EXPECT_EQ(info.firmware_version, "TarangConnect_LoRaNET_SIM");
  EXPECT_EQ(info.eui.to_string(), "3C:C1:F6:05:00:00:00:01");
  EXPECT_EQ(device->read_config(), ModuleConfig::factory_defaults());
}

TEST_F(SimFixture, FirstFrameIsDocumentedFirmwareRead) {
  device->connect(false);
  ASSERT_FALSE(sim->written_frames().empty());
  EXPECT_EQ(to_hex(sim->written_frames().front()), "2B 05 02 00 00 0B");
}

TEST_F(SimFixture, SystemCommandsUseReadSelector) {
  // Regression: the original driver sent 2B 05 02 01 00 02 and the module
  // answered "invalid value". The vendor example is 2B 05 02 00 00 02.
  device->connect(false);
  device->flash_write();
  device->restart();
  const auto frames = sim->written_frames();
  EXPECT_EQ(to_hex(frames[frames.size() - 2]), "2B 05 02 00 00 02");
  EXPECT_EQ(to_hex(frames.back()), "2B 05 02 00 00 01");
}

TEST_F(SimFixture, RestartWaitsForBootBannerNotFullDelay) {
  DeviceOptions slow = fast_options();
  slow.restart_delay = std::chrono::milliseconds(3000);
  auto transport = std::make_unique<SimulatedTransport>();
  TarangDevice dev(std::move(transport), slow);
  auto rec = std::make_shared<Recorder>();
  dev.add_listener(rec);
  dev.connect(false);
  const auto t0 = std::chrono::steady_clock::now();
  dev.restart();
  EXPECT_LT(std::chrono::steady_clock::now() - t0, std::chrono::milliseconds(1500));
  EXPECT_TRUE(rec->unsolicited.empty());  // the banner is not "unsolicited"
}

TEST_F(SimFixture, WriteFrameMatchesDocumentedExample) {
  device->connect(false);
  device->write_value(CommandId::BaudRate, 3);
  EXPECT_EQ(to_hex(sim->written_frames().back()), "2B 06 02 01 00 03 03");
  device->write_value(CommandId::PanId, 0x1234);
  EXPECT_EQ(to_hex(sim->written_frames().back()), "2B 07 02 01 00 62 12 34");
}

TEST_F(SimFixture, RejectedWriteRaisesCommandRejected) {
  device->connect(false);
  try {
    device->write_raw(CommandId::MaxPower, {0x30});  // above the emulated maximum
    FAIL() << "expected CommandRejected";
  } catch (const CommandRejected& e) {
    EXPECT_EQ(e.command(), CommandId::MaxPower);
    EXPECT_EQ(e.status(), AtStatus::InvalidValue);
  }
}

TEST_F(SimFixture, ApplyWritesOnlyChangesThenFlashesRestartsAndVerifies) {
  device->connect(false);
  const auto current = device->read_config();
  auto desired = current;
  desired.set(CommandId::DataRate, 0x09);
  desired.set(CommandId::PanId, 0x1234);
  std::vector<std::string> progress;
  const auto before = sim->written_frames().size();
  const auto result = device->apply(desired, current, [&](const std::string& m) { progress.push_back(m); });

  EXPECT_TRUE(result.ok());
  EXPECT_EQ(result.written, (std::vector<CommandId>{CommandId::DataRate, CommandId::PanId}));
  EXPECT_EQ(result.verified, desired);
  EXPECT_EQ(sim->flashed_value(CommandId::PanId), 0x1234u);
  EXPECT_FALSE(progress.empty());

  const auto frames = sim->written_frames();
  EXPECT_EQ(to_hex(frames[before]), "2B 06 02 01 00 13 09");
  EXPECT_EQ(to_hex(frames[before + 1]), "2B 07 02 01 00 62 12 34");
  EXPECT_EQ(to_hex(frames[before + 2]), "2B 05 02 00 00 02");
  EXPECT_EQ(to_hex(frames[before + 3]), "2B 05 02 00 00 01");
}

TEST_F(SimFixture, ApplyWithoutChangesDoesNothing) {
  device->connect(false);
  const auto current = device->read_config();
  const auto before = sim->written_frames().size();
  const auto result = device->apply(current, current);
  EXPECT_TRUE(result.written.empty());
  EXPECT_EQ(sim->written_frames().size(), before);
}

TEST_F(SimFixture, ApplyBaudChangeSwitchesHostRate) {
  device->connect(false);
  const auto current = device->read_config();
  auto desired = current;
  desired.set(CommandId::BaudRate, *baud_index_for_rate(115200));
  const auto result = device->apply(desired, current);
  EXPECT_TRUE(result.ok());
  EXPECT_EQ(result.host_baud_rate, 115200);
  EXPECT_EQ(device->baud_rate(), 115200);
  EXPECT_EQ(device->read_info().firmware_version, "TarangConnect_LoRaNET_SIM");
}

TEST(Device, AutoBaudFindsModule) {
  SimulatedTransport::Settings settings;
  settings.module_baud = 57600;
  auto transport = std::make_unique<SimulatedTransport>(settings, 9600);
  TarangDevice device(std::move(transport), fast_options());
  EXPECT_THROW(device.connect(false), TimeoutError);
  EXPECT_EQ(device.connect(true), 57600);
  EXPECT_TRUE(device.is_connected());
}

TEST_F(SimFixture, FactoryResetRestoresDefaults) {
  device->connect(false);
  auto desired = device->read_config();
  desired.set(CommandId::Channel, 5);
  device->apply(desired, device->read_config());
  EXPECT_EQ(sim->module_value(CommandId::Channel), 5u);
  const auto config = device->factory_reset();
  EXPECT_EQ(config, ModuleConfig::factory_defaults());
}

TEST_F(SimFixture, SlaveSendGetsAckAndEchoArrives) {
  device->connect(false);
  const auto result = device->send({'h', 'i'}, std::nullopt, 1s);
  EXPECT_EQ(result.outcome, SendResult::Outcome::Ack);
  EXPECT_EQ(to_hex(sim->written_frames().back()), "2B 04 04 68 69");
  ASSERT_TRUE(recorder->wait([&] { return !recorder->rx.empty(); }));
  EXPECT_EQ(recorder->rx[0].data, (Bytes{'h', 'i'}));
  EXPECT_FALSE(recorder->rx[0].source.has_value());  // SLAVE receivers get no source address
  ASSERT_EQ(recorder->tx.size(), 1u);
  EXPECT_TRUE(recorder->tx[0].result.ok());
}

TEST_F(SimFixture, RootSendPrependsDestination) {
  device->connect(false);
  auto desired = device->read_config();
  desired.set(CommandId::Role, 1);
  device->apply(desired, device->read_config());
  const auto dest = Eui::parse("3C:C1:F6:05:00:00:00:02");
  EXPECT_TRUE(device->send({0x99, 0x98, 0x97, 0x96}, dest, 1s).ok());
  EXPECT_EQ(to_hex(sim->written_frames().back()), "2B 0E 05 3C C1 F6 05 00 00 00 02 99 98 97 96");
}

TEST_F(SimFixture, SuccessStatusCodeIsKept) {
  device->connect(false);
  const auto r = device->send({1}, std::nullopt, 1s);
  EXPECT_EQ(r.outcome, SendResult::Outcome::Ack);
  EXPECT_EQ(r.status_code, std::optional<std::uint8_t>(0x07));
}

TEST_F(SimFixture, ConfirmedSendToAbsentPeerTimesOut) {
  device->connect(false);
  auto desired = device->read_config();
  desired.set(CommandId::ConfirmMessage, 1);
  device->apply(desired, device->read_config());
  sim->set_peer_absent(true);
  EXPECT_EQ(device->send({1}, std::nullopt, 300ms).outcome, SendResult::Outcome::Timeout);
}

TEST_F(SimFixture, UnconfirmedSendToAbsentPeerStillReportsTransmitted) {
  device->connect(false);
  sim->set_peer_absent(true);
  EXPECT_EQ(device->send({1}, std::nullopt, 300ms).outcome, SendResult::Outcome::Ack);
}

TEST_F(SimFixture, ConfirmedBroadcastDoesNotWaitForStatus) {
  device->connect(false);
  auto desired = device->read_config();
  desired.set(CommandId::ConfirmMessage, 1);
  desired.set(CommandId::Role, 1);
  device->apply(desired, device->read_config());
  const auto dest = Eui::broadcast();
  ASSERT_FALSE(expects_send_status(true, dest));
  const auto r = device->send({1}, dest, SendOptions{300ms, expects_send_status(true, dest)});
  EXPECT_EQ(r.outcome, SendResult::Outcome::Sent);
  EXPECT_TRUE(r.ok());
}

TEST(SendStatus, Interpretation) {
  EXPECT_EQ(interpret_send_status(0x00), SendResult::Outcome::Ack);
  EXPECT_EQ(interpret_send_status(0x07), SendResult::Outcome::Ack);  // firmware v0_0_9
  EXPECT_EQ(interpret_send_status(0x01), SendResult::Outcome::Nack);
  EXPECT_EQ(interpret_send_status(0x42), SendResult::Outcome::Nack);
  EXPECT_TRUE(expects_send_status(false, Eui::broadcast()));
  EXPECT_TRUE(expects_send_status(true, Eui::parse("3C:C1:F6:05:00:00:00:02")));
  EXPECT_TRUE(expects_send_status(true, std::nullopt));
}

TEST_F(SimFixture, WrongRoleFrameIsRejectedAsInvalid) {
  device->connect(false);  // module is SLAVE
  EXPECT_THROW(device->send({1}, Eui::broadcast(), 1s), ProtocolError);
}

TEST_F(SimFixture, SendValidatesPayload) {
  device->connect(false);
  EXPECT_THROW(device->send({}, std::nullopt, 1s), std::invalid_argument);
  EXPECT_THROW(device->send(Bytes(TarangDevice::max_payload(false) + 1), std::nullopt, 1s), std::invalid_argument);
  EXPECT_THROW(device->send(Bytes(TarangDevice::max_payload(true) + 1), Eui::broadcast(), 1s), std::invalid_argument);
}

TEST_F(SimFixture, RootRxFrameCarriesSourceEui) {
  device->connect(false);
  auto desired = device->read_config();
  desired.set(CommandId::Role, 1);
  device->apply(desired, device->read_config());
  ASSERT_EQ(device->role(), std::optional<Role>(Role::Root));
  // Documented example (§5.2).
  sim->inject(parse_hex("2D 0F 80 00 3C C1 F6 05 00 00 00 02 95 94 93 92"));
  ASSERT_TRUE(recorder->wait([&] { return !recorder->rx.empty(); }));
  EXPECT_EQ(recorder->rx[0].data, (Bytes{0x95, 0x94, 0x93, 0x92}));
  ASSERT_TRUE(recorder->rx[0].source.has_value());
  EXPECT_EQ(recorder->rx[0].source->to_string(), "3C:C1:F6:05:00:00:00:02");
  EXPECT_FALSE(recorder->rx[0].multicast);
}

TEST_F(SimFixture, SlaveRxFrameHasNoSourceEui) {
  // Captured from a SLAVE module (firmware v0_0_9) receiving "ABC".
  device->connect(false);
  ASSERT_EQ(device->role(), std::optional<Role>(Role::Slave));
  sim->inject(parse_hex("2D 06 80 00 41 42 43"));
  ASSERT_TRUE(recorder->wait([&] { return !recorder->rx.empty(); }));
  EXPECT_EQ(recorder->rx[0].data, (Bytes{'A', 'B', 'C'}));
  EXPECT_FALSE(recorder->rx[0].source.has_value());
  // A 16-byte payload must not be mistaken for an address.
  sim->inject(parse_hex("2D 13 80 00 30 31 32 33 34 35 36 37 38 39 41 42 43 44 45 46"));
  ASSERT_TRUE(recorder->wait([&] { return recorder->rx.size() >= 2; }));
  EXPECT_EQ(recorder->rx[1].data.size(), 16u);
}

TEST_F(SimFixture, LinkFailureIsReported) {
  device->connect(false);
  sim->fail_link();
  ASSERT_TRUE(recorder->wait([&] { return recorder->connection.size() >= 2; }));
  EXPECT_FALSE(recorder->connection.back());
  EXPECT_FALSE(device->is_connected());
  EXPECT_THROW(device->read_info(), TransportError);
}

TEST(Device, OperationsRequireConnection) {
  TarangDevice device(std::make_unique<SimulatedTransport>(), fast_options());
  EXPECT_THROW(device.read_info(), TransportError);
  EXPECT_THROW(device.send({1}, std::nullopt, 100ms), TransportError);
}

// --- Edge cases with a scripted module -----------------------------------------

namespace {
/// Answers the Role read issued by connect() (ROOT), or returns nothing.
Bytes role_reply(const Bytes& written) {
  if (written.size() >= 6 && written[3] == 0x00 && written[5] == 0x61) return parse_hex("2B 06 82 00 61 00 01");
  return {};
}
bool is_role_read(const Bytes& w) { return w.size() >= 6 && w[5] == 0x61; }
}  // namespace

TEST(Device, RxDataInterleavedWithResponseIsNotMistakenForIt) {
  // The module pushes over-the-air data right before answering the command.
  auto transport = std::make_unique<test::ScriptedTransport>([](const Bytes& w) {
    if (is_role_read(w)) return role_reply(w);
    Bytes reply = parse_hex("2D 0C 80 00 3C C1 F6 05 00 00 00 02 AA");
    if (w.size() >= 6 && w[5] == 0x0B) {
      const auto r = parse_hex("2B 08 82 00 0B 00 76 31 30");  // "v10"
      reply.insert(reply.end(), r.begin(), r.end());
    }
    return reply;
  });
  TarangDevice device(std::move(transport), fast_options());
  auto recorder = std::make_shared<Recorder>();
  device.add_listener(recorder);
  device.connect(false);
  EXPECT_EQ(device.read_raw(CommandId::FirmwareVersion), (Bytes{'v', '1', '0'}));
  ASSERT_TRUE(recorder->wait([&] { return recorder->rx.size() >= 2; }));
  EXPECT_EQ(recorder->rx[0].data, Bytes{0xAA});
  EXPECT_EQ(recorder->rx[0].source->to_string(), "3C:C1:F6:05:00:00:00:02");
}

TEST(Device, NoiseBeforeResponseIsDiscarded) {
  auto transport = std::make_unique<test::ScriptedTransport>([](const Bytes& w) {
    if (is_role_read(w)) return role_reply(w);
    return parse_hex("00 FF 13 2B 06 82 00 0B 00 41");
  });
  TarangDevice device(std::move(transport), fast_options());
  auto recorder = std::make_shared<Recorder>();
  device.add_listener(recorder);
  device.connect(false);
  EXPECT_EQ(device.read_raw(CommandId::FirmwareVersion), Bytes{'A'});
  EXPECT_FALSE(recorder->discarded.empty());
}

TEST(Device, ResponseForAnotherCommandDoesNotSatisfyRequest) {
  int calls = 0;
  auto transport = std::make_unique<test::ScriptedTransport>([&calls](const Bytes& w) {
    if (is_role_read(w)) return role_reply(w);
    ++calls;
    // First reply belongs to command 00 0A (stale) and must be ignored.
    return calls == 1 ? parse_hex("2B 06 82 00 0B 00 41") : parse_hex("2B 06 82 00 0A 00 42");
  });
  TarangDevice device(std::move(transport), fast_options());
  device.connect(false);
  EXPECT_THROW(device.read_raw(CommandId::FirmwareVersion), TimeoutError);
}

TEST(Device, TimeoutWhenModuleSilent) {
  TarangDevice device(std::make_unique<test::ScriptedTransport>(), fast_options());
  EXPECT_THROW(device.connect(false), TimeoutError);
  EXPECT_FALSE(device.is_connected());
}

TEST(Device, InvalidResponseFailsPendingRequest) {
  auto transport = std::make_unique<test::ScriptedTransport>([](const Bytes& w) {
    if (is_role_read(w)) return role_reply(w);
    if (w.size() >= 6 && w[5] == 0x0B) return parse_hex("2B 06 82 00 0B 00 41");
    return parse_hex("2B 02 88");
  });
  TarangDevice device(std::move(transport), fast_options());
  device.connect(false);
  EXPECT_THROW(device.read_raw(CommandId::PanId), ProtocolError);
}
