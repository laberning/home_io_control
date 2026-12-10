/// @file oneway_rx_test.cpp
/// @brief Tests for the 1W sender Home Assistant event (hub_status.cpp, hub_internal.h).

#include "hub_core.h"
#include "hub_event_fields.h"
#include "hub_internal.h"
#include "proto_frame.h"

#include "esphome/components/api/custom_api_device.h"

#include "corpus_generated.h"
#include "corpus_test_helpers.h"
#include "log_capture.h"
#include "recording_event_listener.h"
#include "test_helpers.h"
#include "stubs/radio_test_common.h"

#include <algorithm>
#include <cstring>

using namespace esphome::home_io_control;

namespace {

class RxTestableComponent : public IOHomeControlComponent {
 public:
  using IOHomeControlComponent::hub_events_;
  using IOHomeControlComponent::process_received_packet_;
  using IOHomeControlComponent::resolve_1w_target_devices_;
  using IOHomeControlComponent::update_device_status_;
  using IOHomeControlComponent::node_id_;
  using IOHomeControlComponent::initialized_;
  using IOHomeControlComponent::radio_;
  using IOHomeControlComponent::poll_policy_;
};

void setup_component(RxTestableComponent &comp, MockRadio &radio) {
  memcpy(comp.node_id_, test::OWN_ID, NODE_ID_SIZE);
  comp.initialized_ = true;
  comp.radio_ = &radio;
}

RadioRxPacket make_rx_packet(const IoFrame &frame) {
  RadioRxPacket pkt{};
  pkt.len = serialize(frame, pkt.data, sizeof(pkt.data));
  pkt.freq_hz = FREQ_CH2;
  return pkt;
}

const uint8_t REMOTE_ID[NODE_ID_SIZE] = {0xAA, 0xBB, 0xCC};
const uint8_t BROADCAST_ROLLER[NODE_ID_SIZE] = {0x00, 0x00, 0xBF};  // typed broadcast: ROLLER_SHUTTER
const uint8_t BROADCAST_ALL_ID[NODE_ID_SIZE] = {0x00, 0x00, 0x3F};  // all-devices broadcast

/// Build a 1W execute frame: originator, ACEI, main0/main1 select the decoded intent.
IoFrame make_1w_execute(uint8_t main0, uint8_t main1 = 0x00) {
  IoFrame f{};
  init_frame(f, /*is_2w=*/false, /*start=*/true, /*end=*/true, /*low_power=*/false);
  set_dst(f, BROADCAST_ROLLER);
  set_src(f, REMOTE_ID);
  const uint8_t payload[4] = {ORIGINATOR_USER_REMOTE, 0x41, main0, main1};
  set_cmd(f, CMD_EXECUTE, payload, sizeof(payload));
  return f;
}

/// Build a remote's 1W execute frame as it goes on air: 6 parameters, the rolling sequence, then a
/// placeholder 6-byte MAC (nothing on this path checks it).
IoFrame make_1w_execute_with_sequence(uint8_t main0, uint16_t sequence) {
  IoFrame f{};
  init_frame(f, /*is_2w=*/false, /*start=*/true, /*end=*/true, /*low_power=*/false);
  set_dst(f, BROADCAST_ROLLER);
  set_src(f, REMOTE_ID);
  const uint8_t payload[14] = {ORIGINATOR_USER_REMOTE,
                               0x41,
                               main0,
                               0x00,
                               0x00,
                               0x00,
                               static_cast<uint8_t>(sequence >> 8),
                               static_cast<uint8_t>(sequence & 0xFF),
                               0xA1,
                               0xA2,
                               0xA3,
                               0xA4,
                               0xA5,
                               0xA6};
  set_cmd(f, CMD_EXECUTE, payload, sizeof(payload));
  return f;
}

/// Build the EXECUTE STOP a Somfy Smoove A/M io switch sends when its slider is flipped: ACEI 0x5B
/// (service type 3), empty FPI1/FPI2, the trailer `FF <state> FF`, the sequence and a placeholder MAC
/// (tests/corpus/captures/oneway/somfy_smoove_am_oneway_switch_to_auto_sx1262.yaml).
IoFrame make_1w_mode_switch(uint8_t state, uint8_t acei = 0x5B, uint8_t lead = 0xFF) {
  IoFrame f{};
  init_frame(f, /*is_2w=*/false, /*start=*/true, /*end=*/true, /*low_power=*/false);
  set_dst(f, BROADCAST_ALL_ID);
  set_src(f, REMOTE_ID);
  const uint8_t payload[17] = {ORIGINATOR_USER_REMOTE,
                               acei,
                               POS_STOP,
                               0x00,
                               0x00,
                               0x00,
                               lead,
                               state,
                               0xFF,
                               0x37,
                               0x0A,
                               0xA1,
                               0xA2,
                               0xA3,
                               0xA4,
                               0xA5,
                               0xA6};
  set_cmd(f, CMD_EXECUTE, payload, sizeof(payload));
  return f;
}

/// Build a 1W frame with a command that carries no decodable intent (e.g. write-private).
IoFrame make_1w_non_intent_frame() {
  IoFrame f{};
  init_frame(f, /*is_2w=*/false, /*start=*/true, /*end=*/true, /*low_power=*/false);
  set_dst(f, BROADCAST_ROLLER);
  set_src(f, REMOTE_ID);
  const uint8_t payload[2] = {0x00, 0x00};
  set_cmd(f, CMD_WRITE_PRIVATE, payload, sizeof(payload));
  return f;
}

}  // namespace

// ============================================================================
// Temperature report: decode_1w_frame() marks exactly the layout of issue #282
// ============================================================================

TEST(OnewayRx, TemperatureReport_IsMarkedWhenCommandLengthAndFixedBytesMatch) {
  const OneWayFrameInfo info = decode_1w_frame(test::make_oneway_temperature_report(REMOTE_ID));
  EXPECT_EQ(info.report, OneWayReport::TEMPERATURE);
  EXPECT_FALSE(info.has_intent) << "a report carries no command";
}

TEST(OnewayRx, TemperatureReport_NearMissesAreNotMarked) {
  const auto report_of = [](uint8_t cmd, std::vector<uint8_t> params) {
    return decode_1w_frame(test::make_oneway_signed_frame(REMOTE_ID, cmd, params)).report;
  };
  EXPECT_EQ(report_of(0x80, {0xD1, 0x7F, 0x01, 0x0F, 0x00, 0xD2}), OneWayReport::TEMPERATURE);
  EXPECT_EQ(report_of(0x81, {0xD1, 0x7F, 0x01, 0x0F, 0x00, 0xD2}), OneWayReport::NONE) << "other command";
  EXPECT_EQ(report_of(CMD_WRITE_PRIVATE, {0xD1, 0x7F, 0x01, 0x0F, 0x00, 0xD2}), OneWayReport::NONE);
  EXPECT_EQ(report_of(0x80, {0xD1, 0x7F, 0x01, 0x0F, 0x00}), OneWayReport::NONE) << "value one byte short";
  EXPECT_EQ(report_of(0x80, {0xD1, 0x7F, 0x01, 0x0F, 0x00, 0xD2, 0x00}), OneWayReport::NONE) << "value one byte long";
  EXPECT_EQ(report_of(0x80, {}), OneWayReport::NONE) << "nothing but the trailer";
  EXPECT_EQ(report_of(0x80, {0xD0, 0x7F, 0x01, 0x0F, 0x00, 0xD2}), OneWayReport::NONE) << "first fixed byte";
  EXPECT_EQ(report_of(0x80, {0xD1, 0x7E, 0x01, 0x0F, 0x00, 0xD2}), OneWayReport::NONE) << "second fixed byte";
  EXPECT_EQ(report_of(0x80, {0xD1, 0x7F, 0x00, 0x0F, 0x00, 0xD2}), OneWayReport::NONE) << "third fixed byte";
  EXPECT_EQ(report_of(0x80, {0xD1, 0x7F, 0x01, 0x0E, 0x00, 0xD2}), OneWayReport::NONE) << "fourth fixed byte";
}

TEST(OnewayRx, TemperatureReport_AFrameWithADecodedCommandIsNeverMarked) {
  EXPECT_EQ(decode_1w_frame(make_1w_execute_with_sequence(0xC8, 0x1F44)).report, OneWayReport::NONE);
  EXPECT_EQ(decode_1w_frame(make_1w_mode_switch(0x55)).report, OneWayReport::NONE);
}

// ============================================================================
// build_sender_event_data() — pure mapping from decoded info to event data
// ============================================================================

TEST(OnewayRx, BuildEventData_MapsAllFieldsForCloseIntent) {
  IoFrame frame = make_1w_execute(0xC8, 0x00);  // main0=200 -> CLOSE
  const OneWayFrameInfo info = decode_1w_frame(frame);
  ASSERT_TRUE(info.has_intent);

  const auto data = detail::build_sender_event_data(info, /*linked=*/true);

  EXPECT_EQ(data.at("remote_id"), node_id_to_string(REMOTE_ID));
  EXPECT_EQ(data.at("target_class"), std::string(address_class_name(AddressClass::BROADCAST_TYPE)));
  EXPECT_EQ(data.at("target_type"), std::string(device_type_name(DeviceType::ROLLER_SHUTTER)));
  EXPECT_EQ(data.at("cmd"), std::string(command_name(CMD_EXECUTE)) + "(0x00)");
  EXPECT_EQ(data.at("intent"), "CLOSE");
  EXPECT_EQ(data.at("originator"), std::string(originator_name(ORIGINATOR_USER_REMOTE)));
  EXPECT_EQ(data.at("acei_level"), std::string(acei_level_name(ACEI_LEVEL_USER_HIGH)));
  EXPECT_EQ(data.at("linked"), "true");
}

TEST(OnewayRx, BuildEventData_LinkedFalse) {
  IoFrame frame = make_1w_execute(0x00, 0x00);  // main0=0 -> OPEN
  const OneWayFrameInfo info = decode_1w_frame(frame);

  const auto data = detail::build_sender_event_data(info, /*linked=*/false);
  EXPECT_EQ(data.at("intent"), "OPEN");
  EXPECT_EQ(data.at("linked"), "false");
}

TEST(OnewayRx, BuildEventData_StopIntent) {
  IoFrame frame = make_1w_execute(POS_STOP, 0x00);
  const OneWayFrameInfo info = decode_1w_frame(frame);

  const auto data = detail::build_sender_event_data(info, /*linked=*/false);
  EXPECT_EQ(data.at("intent"), "STOP");
}

TEST(OnewayRx, BuildEventData_OrdinaryStopHasNoAmState) {
  const OneWayFrameInfo info = decode_1w_frame(make_1w_execute_with_sequence(POS_STOP, 0x1234));
  EXPECT_EQ(info.mode_switch, OneWayModeSwitch::NONE);
  const auto data = detail::build_sender_event_data(info, /*linked=*/false);
  EXPECT_EQ(data.count("am_state"), 0u) << "only an A/M switch's flip carries am_state";
}

// ============================================================================
// A/M switch report: decode_1w_frame() and the sender event
// ============================================================================

TEST(OnewayRx, ModeSwitch_DecodesAutoAndManual) {
  const OneWayFrameInfo to_auto = decode_1w_frame(make_1w_mode_switch(0x55));
  EXPECT_EQ(to_auto.mode_switch, OneWayModeSwitch::AUTO);
  EXPECT_EQ(to_auto.mode_switch_raw, 0x55);
  EXPECT_STREQ(to_auto.intent, "STOP");
  EXPECT_EQ(to_auto.acei_level, ACEI_LEVEL_USER_HIGH);

  const OneWayFrameInfo to_manual = decode_1w_frame(make_1w_mode_switch(0x00));
  EXPECT_EQ(to_manual.mode_switch, OneWayModeSwitch::MANUAL);
  EXPECT_EQ(to_manual.mode_switch_raw, 0x00);
}

TEST(OnewayRx, ModeSwitch_UnseenStateByteIsUnknownNotGuessed) {
  const OneWayFrameInfo info = decode_1w_frame(make_1w_mode_switch(0x2A));
  EXPECT_EQ(info.mode_switch, OneWayModeSwitch::UNKNOWN);
  EXPECT_EQ(info.mode_switch_raw, 0x2A);
  EXPECT_STREQ(oneway_mode_switch_name(info.mode_switch), "unknown");
}

TEST(OnewayRx, ModeSwitch_NearMissesAreNotReports) {
  // Same trailer, but the ACEI of an ordinary Smoove press (0x43, service type 0).
  EXPECT_EQ(decode_1w_frame(make_1w_mode_switch(0x55, /*acei=*/0x43)).mode_switch, OneWayModeSwitch::NONE);
  // Service type 3, but the first marker byte is not FF.
  EXPECT_EQ(decode_1w_frame(make_1w_mode_switch(0x55, 0x5B, /*lead=*/0x00)).mode_switch, OneWayModeSwitch::NONE);
  // A remote's ordinary 6-parameter STOP (the corpus Smoove's shape): no trailer at all.
  EXPECT_EQ(decode_1w_frame(make_1w_execute_with_sequence(POS_STOP, 0x5994)).mode_switch, OneWayModeSwitch::NONE);
}

TEST(OnewayRx, ModeSwitch_EventCarriesAmState) {
  esphome::api::APIServer api_server;
  esphome::api::ScopedGlobalApiServer scoped_api_server(api_server);
  api_server.reset();

  RxTestableComponent comp;
  MockRadio radio;
  setup_component(comp, radio);
  comp.add_exposed_sender(node_id_to_string(REMOTE_ID));

  comp.process_received_packet_(make_rx_packet(make_1w_mode_switch(0x00)));

  ASSERT_EQ(api_server.events_.size(), 1u);
  const auto &event = api_server.events_.front();
  EXPECT_EQ(event.data.at("intent"), "STOP");
  EXPECT_EQ(event.data.at("am_state"), "manual");
}

TEST(OnewayRx, RemoteButtonEvent_ReachesEveryListenerWithTheFieldsTheApiGets) {
  esphome::api::APIServer api_server;
  esphome::api::ScopedGlobalApiServer scoped_api_server(api_server);
  api_server.reset();

  RxTestableComponent comp;
  MockRadio radio;
  setup_component(comp, radio);
  test::RecordingEventListener listener;
  comp.hub_events_.add_listener(listener);
  comp.add_exposed_sender(node_id_to_string(REMOTE_ID));

  comp.process_received_packet_(make_rx_packet(make_1w_execute(0xC8, 0x00)));  // CLOSE

  ASSERT_EQ(listener.received.size(), 1u);
  EXPECT_EQ(listener.received.front().kind, HubEventKind::SENDER_EVENT);
  ASSERT_EQ(api_server.events_.size(), 1u);
  EXPECT_EQ(api_server.events_.front().event_type, "esphome.home_io_control_sender_event");
  EXPECT_EQ(api_server.events_.front().data, listener.received.front().fields);
}

TEST(OnewayRx, RemoteButtonEvent_WithoutAnApiClientStillReachesAListenerThatWantsIt) {
  esphome::api::APIServer api_server;
  esphome::api::ScopedGlobalApiServer scoped_api_server(api_server);
  api_server.reset();
  api_server.set_connected(false);

  RxTestableComponent comp;
  MockRadio radio;
  setup_component(comp, radio);
  test::RecordingEventListener listener;
  comp.hub_events_.add_listener(listener);
  comp.add_exposed_sender(node_id_to_string(REMOTE_ID));

  comp.process_received_packet_(make_rx_packet(make_1w_execute(0xC8, 0x00)));

  EXPECT_EQ(listener.received.size(), 1u);
  EXPECT_TRUE(api_server.events_.empty()) << "nothing is sent to the API while no client is connected";
}

TEST(OnewayRx, RemoteButtonEvent_AListenerNeverSeesASenderOutsideTheAllowlist) {
  RxTestableComponent comp;
  MockRadio radio;
  setup_component(comp, radio);
  test::RecordingEventListener listener;
  comp.hub_events_.add_listener(listener);

  comp.process_received_packet_(make_rx_packet(make_1w_execute(0xC8, 0x00)));

  EXPECT_TRUE(listener.received.empty());
}

// ============================================================================
// End-to-end: process_received_packet_() -> fire_homeassistant_event()
// ============================================================================

TEST(OnewayRx, RemoteButtonEvent_NotFiredByDefaultEvenWithIntent) {
  esphome::api::APIServer api_server;
  esphome::api::ScopedGlobalApiServer scoped_api_server(api_server);
  api_server.reset();

  RxTestableComponent comp;
  MockRadio radio;
  setup_component(comp, radio);
  // exposed_senders is empty by default — no add_exposed_sender() call.

  IoFrame frame = make_1w_execute(0xC8, 0x00);  // CLOSE
  RadioRxPacket pkt = make_rx_packet(frame);
  ASSERT_GT(pkt.len, 0);

  comp.process_received_packet_(pkt);

  EXPECT_TRUE(api_server.events_.empty())
      << "a remote not on the exposed_senders allowlist must not fire an event, even with a decodable intent";
}

TEST(OnewayRx, RemoteButtonEvent_FiresOnceForAllowlistedRemote) {
  esphome::api::APIServer api_server;
  esphome::api::ScopedGlobalApiServer scoped_api_server(api_server);
  api_server.reset();

  RxTestableComponent comp;
  MockRadio radio;
  setup_component(comp, radio);
  comp.add_exposed_sender(node_id_to_string(REMOTE_ID));

  IoFrame frame = make_1w_execute(0xC8, 0x00);  // CLOSE
  RadioRxPacket pkt = make_rx_packet(frame);
  ASSERT_GT(pkt.len, 0);

  comp.process_received_packet_(pkt);

  ASSERT_EQ(api_server.events_.size(), 1u);
  const auto &event = api_server.events_.front();
  EXPECT_EQ(event.event_type, "esphome.home_io_control_sender_event");
  EXPECT_EQ(event.data.at("intent"), "CLOSE");
  EXPECT_EQ(event.data.at("linked"), "false");
}

TEST(OnewayRx, RemoteButtonEvent_LinkedTrueWhenRemoteLinkedToDevice) {
  esphome::api::APIServer api_server;
  esphome::api::ScopedGlobalApiServer scoped_api_server(api_server);
  api_server.reset();

  RxTestableComponent comp;
  MockRadio radio;
  setup_component(comp, radio);
  comp.add_device("112233");
  comp.add_linked_remote(node_id_to_string(REMOTE_ID), "112233");
  comp.add_exposed_sender(node_id_to_string(REMOTE_ID));

  IoFrame frame = make_1w_execute(0xC8, 0x00);
  RadioRxPacket pkt = make_rx_packet(frame);
  comp.process_received_packet_(pkt);

  ASSERT_EQ(api_server.events_.size(), 1u);
  EXPECT_EQ(api_server.events_.front().data.at("linked"), "true");
}

TEST(OnewayRx, RemoteButtonEvent_LinkedButNotAllowlistedStillSuppressesEvent) {
  esphome::api::APIServer api_server;
  esphome::api::ScopedGlobalApiServer scoped_api_server(api_server);
  api_server.reset();

  RxTestableComponent comp;
  MockRadio radio;
  setup_component(comp, radio);
  comp.add_device("112233");
  comp.add_linked_remote(node_id_to_string(REMOTE_ID), "112233");
  // Deliberately no add_exposed_sender(): linking a remote to a device must not, by itself,
  // grant it HA-event access — the two mechanisms are independent.

  IoFrame frame = make_1w_execute(0xC8, 0x00);
  RadioRxPacket pkt = make_rx_packet(frame);
  comp.process_received_packet_(pkt);

  EXPECT_TRUE(api_server.events_.empty()) << "linked_remotes must not implicitly grant exposed_senders access";
}

TEST(OnewayRx, RemoteButtonEvent_NoEventForNonIntentFrame) {
  esphome::api::APIServer api_server;
  esphome::api::ScopedGlobalApiServer scoped_api_server(api_server);
  api_server.reset();

  RxTestableComponent comp;
  MockRadio radio;
  setup_component(comp, radio);
  comp.add_exposed_sender(node_id_to_string(REMOTE_ID));

  IoFrame frame = make_1w_non_intent_frame();
  RadioRxPacket pkt = make_rx_packet(frame);
  ASSERT_GT(pkt.len, 0);

  comp.process_received_packet_(pkt);

  EXPECT_TRUE(api_server.events_.empty()) << "a 1W frame without a decodable intent must not fire an event";
}

TEST(OnewayRx, RemoteButtonEvent_SkippedWhenApiDisconnected) {
  esphome::api::APIServer api_server;
  esphome::api::ScopedGlobalApiServer scoped_api_server(api_server);
  api_server.reset();
  api_server.set_connected(false);

  RxTestableComponent comp;
  MockRadio radio;
  setup_component(comp, radio);
  comp.add_exposed_sender(node_id_to_string(REMOTE_ID));
  test::LogCapture log;

  IoFrame frame = make_1w_execute(0xC8, 0x00);
  RadioRxPacket pkt = make_rx_packet(frame);
  comp.process_received_packet_(pkt);

  EXPECT_TRUE(api_server.events_.empty());
  // The debug line says why nothing was sent, in the words a build with `api:` has always used.
  EXPECT_TRUE(std::ranges::any_of(log.lines(), [](const test::LogCapture::Line &line) {
    return line.level == 'D' && line.format == "1W sender %s has intent but the API is not connected, skipping %s";
  }));
}

TEST(OnewayRx, RemoteButtonEvent_BurstOfFourYieldsOneEvent) {
  esphome::api::APIServer api_server;
  esphome::api::ScopedGlobalApiServer scoped_api_server(api_server);
  api_server.reset();

  RxTestableComponent comp;
  MockRadio radio;
  setup_component(comp, radio);
  comp.add_exposed_sender(node_id_to_string(REMOTE_ID));

  IoFrame frame = make_1w_execute(0xC8, 0x00);
  RadioRxPacket pkt = make_rx_packet(frame);

  // 1W remotes repeat each command 4x, a few milliseconds apart; the existing dedup window (2s)
  // collapses this into a single logical press, so the event must fire only once.
  for (int i = 0; i < 4; i++)
    comp.process_received_packet_(pkt);

  EXPECT_EQ(api_server.events_.size(), 1u) << "dedup window should collapse the 4x burst to one event";
}

TEST(OnewayRx, RemoteButtonEvent_VeluxPrivateOpenFiresOneOpenWithoutOriginatorAndLevel) {
  esphome::api::APIServer api_server;
  esphome::api::ScopedGlobalApiServer scoped_api_server(api_server);
  api_server.reset();

  const auto *capture = corpus_test::capture_by_id("velux_3ur_b01_oneway_up_write_private_sx1262");
  ASSERT_NE(capture, nullptr);
  const IoFrame up = corpus_test::parse_capture_frame(capture->frames[0]);

  RxTestableComponent comp;
  MockRadio radio;
  setup_component(comp, radio);
  comp.add_exposed_sender(node_id_to_string(up.src));

  test::LogCapture log;
  for (int i = 0; i < 4; i++)
    comp.process_received_packet_(make_rx_packet(up));

  ASSERT_EQ(api_server.events_.size(), 1u) << "the copies of one press are one event";
  const auto &data = api_server.events_.front().data;
  EXPECT_EQ(data.at("intent"), "OPEN");
  EXPECT_EQ(data.at("cmd"), "WRITE_PRIVATE(0x20)");
  EXPECT_EQ(data.count("originator"), 0u) << "the frame carries none";
  EXPECT_EQ(data.count("acei_level"), 0u) << "the frame carries none";
  int press_lines = 0;
  for (const auto &line : log.lines()) {
    if (line.format.find("rx 1W remote") == std::string::npos)
      continue;
    press_lines++;
    EXPECT_EQ(line.format.find("originator="), std::string::npos) << "the log shows only what was received";
    EXPECT_EQ(line.format.find("priority="), std::string::npos) << "the log shows only what was received";
  }
  EXPECT_EQ(press_lines, 1);
}

TEST(OnewayRx, LogLine_AnExecutePressShowsOriginatorAndPriority) {
  RxTestableComponent comp;
  MockRadio radio;
  setup_component(comp, radio);

  test::LogCapture log;
  comp.process_received_packet_(make_rx_packet(make_1w_execute_with_sequence(POS_STOP, 0x0102)));

  int press_lines = 0;
  for (const auto &line : log.lines()) {
    if (line.format.find("rx 1W remote") == std::string::npos)
      continue;
    press_lines++;
    EXPECT_NE(line.format.find("originator=%s priority=%s"), std::string::npos) << line.format;
  }
  EXPECT_EQ(press_lines, 1);
}

TEST(OnewayRx, RemoteButtonEvent_VeluxQuickUpPressesAreTwoEvents) {
  esphome::api::APIServer api_server;
  esphome::api::ScopedGlobalApiServer scoped_api_server(api_server);
  api_server.reset();

  const auto *capture = corpus_test::capture_by_id("velux_3ur_b01_oneway_up_write_private_sx1262");
  ASSERT_NE(capture, nullptr);
  const IoFrame first = corpus_test::parse_capture_frame(capture->frames[0]);
  const IoFrame second = corpus_test::parse_capture_frame(capture->frames[1]);

  RxTestableComponent comp;
  MockRadio radio;
  setup_component(comp, radio);
  comp.add_exposed_sender(node_id_to_string(first.src));

  comp.process_received_packet_(make_rx_packet(first));
  comp.process_received_packet_(make_rx_packet(second));

  EXPECT_EQ(api_server.events_.size(), 2u) << "each press has its own sequence";
}

// ============================================================================
// Optimistic state for linked 1W remotes
// ============================================================================

TEST(OnewayRx, OptimisticState_VeluxPrivateOpenMovesALinkedCoverToOpen) {
  const auto *capture = corpus_test::capture_by_id("velux_3ur_b01_oneway_up_write_private_sx1262");
  ASSERT_NE(capture, nullptr);
  const IoFrame up = corpus_test::parse_capture_frame(capture->frames[0]);

  RxTestableComponent comp;
  MockRadio radio;
  setup_component(comp, radio);
  comp.add_device("112233", {DeviceType::ROLLER_SHUTTER, 0});
  comp.add_linked_remote(node_id_to_string(up.src), "112233");

  comp.process_received_packet_(make_rx_packet(up));

  const auto *dev = comp.get_device("112233");
  ASSERT_NE(dev, nullptr);
  EXPECT_FLOAT_EQ(effective_target(*dev), 0.0f) << "OPEN is IO position 0";
  EXPECT_FALSE(effective_is_stopped(*dev));
}

TEST(OnewayRx, OptimisticState_LinkedDeviceGetsTargetFromCloseIntent) {
  RxTestableComponent comp;
  MockRadio radio;
  setup_component(comp, radio);
  comp.add_device("112233", {DeviceType::ROLLER_SHUTTER, 0});
  comp.add_linked_remote(node_id_to_string(REMOTE_ID), "112233");

  IoFrame frame = make_1w_execute(0xC8, 0x00);  // CLOSE -> IO target 100
  RadioRxPacket pkt = make_rx_packet(frame);
  comp.process_received_packet_(pkt);

  const auto *dev = comp.get_device("112233");
  ASSERT_NE(dev, nullptr);
  EXPECT_FLOAT_EQ(effective_target(*dev), 100.0f) << "CLOSE intent should set an optimistic target of 100 (closed)";
  EXPECT_FALSE(effective_is_stopped(*dev)) << "optimistic apply should mark the device as moving";
  EXPECT_EQ(dev->target, UNKNOWN_POSITION) << "the prediction must not be written into the observed target";
  EXPECT_TRUE(dev->is_stopped) << "the prediction must not be written into the observed is_stopped";
  EXPECT_EQ(comp.last_timeout_ms_, REMOTE_ACTIVITY_STATUS_POLL_DELAY_MS)
      << "the confirmation poll should still be scheduled at the normal delay for a non-STOP intent";
}

// §7.11 — a prediction applied by the 1W path is superseded by the next status observation,
// exactly as a command-applied one is. The 1W producer has no failure to attribute, so nothing
// rolls it back — only a real observation clears it.
TEST(OnewayRx, OptimisticState_OneWayPredictionSupersededByStatusObservation) {
  RxTestableComponent comp;
  MockRadio radio;
  setup_component(comp, radio);
  comp.add_device("112233", {DeviceType::ROLLER_SHUTTER, 0});
  comp.add_linked_remote(node_id_to_string(REMOTE_ID), "112233");

  comp.process_received_packet_(make_rx_packet(make_1w_execute(0xC8, 0x00)));  // CLOSE
  auto *dev = comp.get_device("112233");
  ASSERT_NE(dev, nullptr);
  ASSERT_FLOAT_EQ(effective_target(*dev), 100.0f) << "precondition: the 1W press applied a prediction";
  ASSERT_EQ(dev->optimistic.motion, OptimisticState::Motion::MOVING);

  // The status poll schedule_device_polls_() armed eventually lands as a real observation.
  IoFrame obs{};
  init_frame(obs, /*is_2w=*/true, /*start=*/false, /*end=*/false, /*low_power=*/false);
  uint8_t device[NODE_ID_SIZE] = {0x11, 0x22, 0x33};
  set_dst(obs, test::OWN_ID);
  set_src(obs, device);
  uint8_t payload[8] = {test::STATUS_BYTE_AT_REST, 0x00, 0xC8, 0x00, 0xC8, 0x00, 0x00, 0x00};
  ASSERT_TRUE(set_cmd(obs, CMD_PRIVATE_RESP, payload, sizeof(payload)));
  comp.update_device_status_(obs);

  EXPECT_EQ(dev->optimistic.target, UNKNOWN_POSITION)
      << "a real status observation supersedes a 1W-applied prediction, same as a command-applied one";
  EXPECT_EQ(dev->optimistic.motion, OptimisticState::Motion::NONE);
  EXPECT_FLOAT_EQ(dev->position, 100.0f);
}

// An overheard linked-remote movement is real evidence the receiver is travelling — unlike the hub's
// own prediction — and counts even where the optimistic overlay is switched off. A STOP follows the
// one rule of every STOP (ADR 0145): the remaining-time hold ends, the evidence stays and the next
// poll is a settle read.
TEST(OnewayRx, LinkedRemoteMoveStampsMovingEvidenceAndStopEndsTheHoldButKeepsIt) {
  esphome::test_clock::ManualClock clock(9000);
  RxTestableComponent comp;
  MockRadio radio;
  setup_component(comp, radio);
  comp.add_device("112233", {.type = DeviceType::ROLLER_SHUTTER, .subtype = 0, .optimistic_state = false});
  comp.add_linked_remote(node_id_to_string(REMOTE_ID), "112233");
  auto *dev = comp.get_device("112233");
  ASSERT_NE(dev, nullptr);

  comp.process_received_packet_(make_rx_packet(make_1w_execute(0xC8, 0x00)));  // CLOSE
  EXPECT_EQ(dev->last_moving_evidence_ms, 9000u);
  note_moving_until(*dev, 9000u + 60000u);  // a status report's remaining time

  esphome::test_clock::advance_ms(3000);
  comp.process_received_packet_(make_rx_packet(make_1w_execute(POS_STOP, 0x00)));
  EXPECT_EQ(dev->last_moving_evidence_ms, 9000u) << "a STOP keeps the moving evidence (ADR 0145)";
  EXPECT_EQ(dev->moving_until_ms, 0u) << "the STOP voids the remaining-time hold";
  EXPECT_TRUE(comp.poll_policy_.take_stop_settle("112233")) << "the next poll is the post-STOP settle read";
}

TEST(OnewayRx, OptimisticState_StopClearsTargetAndPollsImmediately) {
  RxTestableComponent comp;
  MockRadio radio;
  setup_component(comp, radio);
  comp.add_device("112233", {DeviceType::ROLLER_SHUTTER, 0});
  comp.add_linked_remote(node_id_to_string(REMOTE_ID), "112233");
  auto *seed = comp.get_device("112233");
  ASSERT_NE(seed, nullptr);
  seed->target = 50.0f;                           // a genuine wire-reported target the STOP must not discard
  seed->is_stopped = false;                       // wire-reported movement state
  comp.apply_optimistic_target("112233", 50.0f);  // a prior overheard move

  IoFrame frame = make_1w_execute(POS_STOP, 0x00);
  RadioRxPacket pkt = make_rx_packet(frame);
  comp.process_received_packet_(pkt);

  const auto *dev = comp.get_device("112233");
  ASSERT_NE(dev, nullptr);
  EXPECT_EQ(dev->optimistic.target, UNKNOWN_POSITION) << "STOP intent should withdraw any optimistic target";
  EXPECT_TRUE(effective_is_stopped(*dev)) << "STOP must predict stopped, or the HA cover UI keeps animating";
  EXPECT_FLOAT_EQ(dev->target, 50.0f) << "a wire-reported target must survive a predicted stop";
  EXPECT_FALSE(dev->is_stopped) << "the prediction must not be written into the observed is_stopped";
  EXPECT_EQ(comp.last_timeout_ms_, 0u) << "STOP should schedule the confirmation poll immediately";
}

TEST(OnewayRx, OptimisticState_TypeMismatchSkipsOptimisticApplyButStillPolls) {
  RxTestableComponent comp;
  MockRadio radio;
  setup_component(comp, radio);
  // BROADCAST_ROLLER targets ROLLER_SHUTTER; link a device of a different known type.
  comp.add_device("112233", {DeviceType::VERTICAL_EXTERIOR_AWNING, 0});
  comp.add_linked_remote(node_id_to_string(REMOTE_ID), "112233");

  IoFrame frame = make_1w_execute(0xC8, 0x00);  // CLOSE
  RadioRxPacket pkt = make_rx_packet(frame);
  comp.process_received_packet_(pkt);

  const auto *dev = comp.get_device("112233");
  ASSERT_NE(dev, nullptr);
  EXPECT_EQ(dev->target, UNKNOWN_POSITION)
      << "a typed broadcast for a different device type must not optimistically move a linked device";
  EXPECT_EQ(comp.last_timeout_ms_, REMOTE_ACTIVITY_STATUS_POLL_DELAY_MS) << "the device should still be polled";
}

TEST(OnewayRx, OptimisticState_UnlinkedRemoteAppliesNoState) {
  RxTestableComponent comp;
  MockRadio radio;
  setup_component(comp, radio);
  comp.add_device("112233", {DeviceType::ROLLER_SHUTTER, 0});
  // Deliberately no add_linked_remote(): REMOTE_ID is not linked to "112233".

  IoFrame frame = make_1w_execute(0xC8, 0x00);  // CLOSE
  RadioRxPacket pkt = make_rx_packet(frame);
  comp.process_received_packet_(pkt);

  const auto *dev = comp.get_device("112233");
  ASSERT_NE(dev, nullptr);
  EXPECT_EQ(dev->target, UNKNOWN_POSITION) << "an unlinked remote's traffic must not apply optimistic state";
}

TEST(OnewayRx, OptimisticState_FavoriteIntentAppliesNoTargetButStillPolls) {
  RxTestableComponent comp;
  MockRadio radio;
  setup_component(comp, radio);
  comp.add_device("112233", {DeviceType::ROLLER_SHUTTER, 0});
  comp.add_linked_remote(node_id_to_string(REMOTE_ID), "112233");

  IoFrame frame = make_1w_execute(POS_FAVORITE, 0x00);  // FAVORITE: no resolvable numeric target
  RadioRxPacket pkt = make_rx_packet(frame);
  comp.process_received_packet_(pkt);

  const auto *dev = comp.get_device("112233");
  ASSERT_NE(dev, nullptr);
  EXPECT_EQ(dev->target, UNKNOWN_POSITION) << "FAVORITE has no known numeric target, so no optimistic claim is made";
  EXPECT_EQ(comp.last_timeout_ms_, REMOTE_ACTIVITY_STATUS_POLL_DELAY_MS) << "the device should still be polled";
}

TEST(OnewayRx, OptimisticState_RespectsOptimisticStateFalse) {
  RxTestableComponent comp;
  MockRadio radio;
  setup_component(comp, radio);
  comp.add_device("112233", {.type = DeviceType::ROLLER_SHUTTER, .subtype = 0, .optimistic_state = false});
  comp.add_linked_remote(node_id_to_string(REMOTE_ID), "112233");

  IoFrame frame = make_1w_execute(0xC8, 0x00);  // CLOSE
  RadioRxPacket pkt = make_rx_packet(frame);
  comp.process_received_packet_(pkt);

  const auto *dev = comp.get_device("112233");
  ASSERT_NE(dev, nullptr);
  EXPECT_EQ(dev->target, UNKNOWN_POSITION) << "optimistic_state=false must leave target untouched (poll-only)";
  EXPECT_EQ(comp.last_timeout_ms_, REMOTE_ACTIVITY_STATUS_POLL_DELAY_MS) << "the device should still be polled";
}

// ============================================================================
// Class-target linked remotes
// ============================================================================

TEST(OnewayRx, OptimisticState_ClassLinkedDeviceGetsOptimisticStateWithoutIdLink) {
  RxTestableComponent comp;
  MockRadio radio;
  setup_component(comp, radio);
  comp.add_device("112233", {DeviceType::ROLLER_SHUTTER, 0});
  comp.add_linked_remote_class(DeviceType::ROLLER_SHUTTER, "112233");
  // Deliberately no add_linked_remote(): "112233" is only linked by class, not by REMOTE_ID.

  IoFrame frame = make_1w_execute(0xC8, 0x00);  // CLOSE, broadcast to typed ROLLER_SHUTTER
  RadioRxPacket pkt = make_rx_packet(frame);
  comp.process_received_packet_(pkt);

  const auto *dev = comp.get_device("112233");
  ASSERT_NE(dev, nullptr);
  EXPECT_FLOAT_EQ(effective_target(*dev), 100.0f)
      << "a class-linked device should get optimistic state from a typed broadcast";
  EXPECT_EQ(dev->target, UNKNOWN_POSITION) << "the prediction must not be written into the observed target";
}

TEST(OnewayRx, ResolveTargetDevices_DedupsDeviceLinkedByBothIdAndClass) {
  RxTestableComponent comp;
  MockRadio radio;
  setup_component(comp, radio);
  comp.add_device("112233", {DeviceType::ROLLER_SHUTTER, 0});
  comp.add_linked_remote(node_id_to_string(REMOTE_ID), "112233");
  comp.add_linked_remote_class(DeviceType::ROLLER_SHUTTER, "112233");

  IoFrame frame = make_1w_execute(0xC8, 0x00);
  const OneWayFrameInfo info = decode_1w_frame(frame);

  const auto devices = comp.resolve_1w_target_devices_(info, node_id_to_string(REMOTE_ID));
  ASSERT_EQ(devices.size(), 1u) << "a device linked both by id and by class must be resolved exactly once";
  EXPECT_EQ(devices[0], "112233");
}

TEST(OnewayRx, ResolveTargetDevices_UnionsIdLinkedAndClassLinkedDevices) {
  RxTestableComponent comp;
  MockRadio radio;
  setup_component(comp, radio);
  comp.add_device("112233", {DeviceType::ROLLER_SHUTTER, 0});
  comp.add_device("445566", {DeviceType::ROLLER_SHUTTER, 0});
  comp.add_linked_remote(node_id_to_string(REMOTE_ID), "112233");
  comp.add_linked_remote_class(DeviceType::ROLLER_SHUTTER, "445566");

  IoFrame frame = make_1w_execute(0xC8, 0x00);
  const OneWayFrameInfo info = decode_1w_frame(frame);

  const auto devices = comp.resolve_1w_target_devices_(info, node_id_to_string(REMOTE_ID));
  ASSERT_EQ(devices.size(), 2u);
  EXPECT_NE(std::find(devices.begin(), devices.end(), "112233"), devices.end());
  EXPECT_NE(std::find(devices.begin(), devices.end(), "445566"), devices.end());
}

TEST(OnewayRx, ResolveTargetDevices_UnicastFrameDoesNotFanOutToClassLinks) {
  RxTestableComponent comp;
  MockRadio radio;
  setup_component(comp, radio);
  comp.add_device("445566", {DeviceType::ROLLER_SHUTTER, 0});
  comp.add_linked_remote_class(DeviceType::ROLLER_SHUTTER, "445566");

  // A unicast (non-broadcast) 1W frame must not resolve any class-linked devices, even if the
  // sender happens to also address a ROLLER_SHUTTER-typed device elsewhere.
  IoFrame frame{};
  init_frame(frame, /*is_2w=*/false, /*start=*/true, /*end=*/true, /*low_power=*/false);
  const uint8_t unicast_dst[NODE_ID_SIZE] = {0x11, 0x22, 0x33};
  set_dst(frame, unicast_dst);
  set_src(frame, REMOTE_ID);
  const uint8_t payload[4] = {ORIGINATOR_USER_REMOTE, 0x41, 0xC8, 0x00};
  set_cmd(frame, CMD_EXECUTE, payload, sizeof(payload));
  const OneWayFrameInfo info = decode_1w_frame(frame);

  const auto devices = comp.resolve_1w_target_devices_(info, node_id_to_string(REMOTE_ID));
  EXPECT_TRUE(devices.empty()) << "a unicast 1W frame must not fan out to class-linked devices";
}

// ============================================================================
// Burst suppression must not swallow a change of intent
// ============================================================================
// A move and a stop are both CMD_EXECUTE and differ only in main0, so the dedup key has to
// include the decoded intent. Keying on src+cmd alone silently discarded the stop.

TEST(OnewayRx, StopAfterMoveInsideDedupWindowStillFiresItsEvent) {
  esphome::api::APIServer api_server;
  esphome::api::ScopedGlobalApiServer scoped_api_server(api_server);
  api_server.reset();

  RxTestableComponent comp;
  MockRadio radio;
  setup_component(comp, radio);
  comp.add_exposed_sender(node_id_to_string(REMOTE_ID));

  RadioRxPacket move = make_rx_packet(make_1w_execute(0xC8, 0x00));  // CLOSE
  RadioRxPacket stop = make_rx_packet(make_1w_execute(POS_STOP, 0x00));
  comp.process_received_packet_(move);
  comp.process_received_packet_(stop);

  ASSERT_EQ(api_server.events_.size(), 2u)
      << "the stop is a different intent from the same remote, so it is not a burst repeat";
}

TEST(OnewayRx, StopAfterMoveInsideDedupWindowClearsTargetAndPollsImmediately) {
  RxTestableComponent comp;
  MockRadio radio;
  setup_component(comp, radio);
  comp.add_device("112233", {DeviceType::ROLLER_SHUTTER, 0});
  comp.add_linked_remote(node_id_to_string(REMOTE_ID), "112233");

  RadioRxPacket move = make_rx_packet(make_1w_execute(0xC8, 0x00));  // CLOSE
  comp.process_received_packet_(move);
  ASSERT_FLOAT_EQ(effective_target(*comp.get_device("112233")), 100.0f) << "precondition: the move set a target";

  RadioRxPacket stop = make_rx_packet(make_1w_execute(POS_STOP, 0x00));
  comp.process_received_packet_(stop);

  const auto *dev = comp.get_device("112233");
  ASSERT_NE(dev, nullptr);
  EXPECT_EQ(dev->optimistic.target, UNKNOWN_POSITION)
      << "a swallowed stop leaves the HA cover animating toward a target the device abandoned";
  EXPECT_TRUE(effective_is_stopped(*dev)) << "the stop must predict stopped";
  EXPECT_TRUE(dev->is_stopped) << "the prediction must not be written into the observed is_stopped";
  EXPECT_EQ(comp.last_timeout_ms_, 0u) << "the stop must still get its immediate confirmation poll";
}

TEST(OnewayRx, RepeatedIdenticalIntentIsStillCollapsed) {
  // The intent in the dedup key must not weaken the burst suppression it exists for: copies of the
  // same intent without a readable sequence still read as one press.
  esphome::api::APIServer api_server;
  esphome::api::ScopedGlobalApiServer scoped_api_server(api_server);
  api_server.reset();

  RxTestableComponent comp;
  MockRadio radio;
  setup_component(comp, radio);
  comp.add_exposed_sender(node_id_to_string(REMOTE_ID));

  RadioRxPacket pkt = make_rx_packet(make_1w_execute(0xC8, 0x00));
  for (int i = 0; i < 8; i++)
    comp.process_received_packet_(pkt);

  EXPECT_EQ(api_server.events_.size(), 1u) << "eight copies without a sequence are one logical press";
}

TEST(OnewayRx, TwoQuickPressesOfTheSameButtonFireTwoEventsAndTwoFollowUps) {
  esphome::test_clock::ManualClock clock;
  const uint32_t t0 = esphome::test_clock::peek_ms();
  esphome::api::APIServer api_server;
  esphome::api::ScopedGlobalApiServer scoped_api_server(api_server);
  api_server.reset();

  RxTestableComponent comp;
  MockRadio radio;
  setup_component(comp, radio);
  comp.add_exposed_sender(node_id_to_string(REMOTE_ID));
  comp.add_device("112233", {DeviceType::ROLLER_SHUTTER, 0});
  comp.add_linked_remote(node_id_to_string(REMOTE_ID), "112233");

  // Each press arrives as two copies sharing its rolling sequence; the second press counts up.
  constexpr uint32_t SECOND_PRESS_MS = 200;
  const RadioRxPacket first = make_rx_packet(make_1w_execute_with_sequence(0xC8, 0x1F44));
  const RadioRxPacket second = make_rx_packet(make_1w_execute_with_sequence(0xC8, 0x1F47));
  comp.process_received_packet_(first);
  esphome::test_clock::advance_ms(40);
  comp.process_received_packet_(first);
  esphome::test_clock::advance_ms(SECOND_PRESS_MS - 40);
  comp.process_received_packet_(second);
  esphome::test_clock::advance_ms(40);
  comp.process_received_packet_(second);

  EXPECT_EQ(api_server.events_.size(), 2u) << "two presses 200 ms apart are two sender events";

  // The second press's follow-up re-arms the linked device's poll from its own time.
  const uint32_t delay = REMOTE_ACTIVITY_STATUS_POLL_DELAY_MS;
  EXPECT_EQ(esphome::test_scheduler::run_until(t0 + delay), 0u)
      << "the second press must have moved the poll out; a dropped press leaves it at the first";
  EXPECT_EQ(esphome::test_scheduler::run_until(t0 + SECOND_PRESS_MS + delay), 1u);
}

TEST(OnewayRx, ModeSwitch_FlipSetsTheLinkedCoversAutomationLockAtOnce) {
  RxTestableComponent comp;
  MockRadio radio;
  setup_component(comp, radio);
  comp.add_device("30E1F2");
  comp.add_linked_remote(node_id_to_string(REMOTE_ID), "30E1F2");
  comp.add_device("445566");  // Not linked to the switch: its lock stays unknown.

  comp.process_received_packet_(make_rx_packet(make_1w_mode_switch(0x00)));
  EXPECT_EQ(comp.get_device("30E1F2")->automation_lock, AutomationLock::LOCKED);
  EXPECT_EQ(comp.get_device("445566")->automation_lock, AutomationLock::UNKNOWN);

  IoFrame to_auto = make_1w_mode_switch(0x55);
  to_auto.data[10] = 0x0B;  // The next press carries the next rolling sequence, or the duplicate filter drops it.
  comp.process_received_packet_(make_rx_packet(to_auto));
  EXPECT_EQ(comp.get_device("30E1F2")->automation_lock, AutomationLock::FREE);
}

TEST(OnewayRx, Decode1wFrame_AbsoluteTiltAndCombinedPositionAndTilt) {
  const uint8_t key[AES_KEY_SIZE] = {0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77, 0x88,
                                     0x99, 0xAA, 0xBB, 0xCC, 0xDD, 0xEE, 0xFF, 0x00};

  // Absolute tilt-only frames (0%, 50%, 100%).
  for (uint8_t pct : {uint8_t{0}, uint8_t{50}, uint8_t{100}}) {
    IoFrame frame{};
    ASSERT_TRUE(create_1w_execute_tilt(frame, REMOTE_ID, DeviceType::EXTERIOR_VENETIAN_BLIND, pct, 0x0100, key));
    const OneWayFrameInfo info = decode_1w_frame(frame);
    EXPECT_TRUE(info.has_intent);
    EXPECT_TRUE(info.has_fp3);
    EXPECT_TRUE(info.has_tilt);
    EXPECT_FALSE(info.has_relative_tilt);
    EXPECT_EQ(info.tilt_percent, pct);
    EXPECT_EQ(std::string(info.intent), "tilt " + std::to_string(pct) + "%");
  }

  // Combined position + tilt frames, including 50% (0x64) which must not be mislabeled FORCE_OPEN.
  {
    IoFrame frame{};
    ASSERT_TRUE(create_1w_execute_position_and_tilt(frame, REMOTE_ID, DeviceType::EXTERIOR_VENETIAN_BLIND, 50, 50,
                                                    0x0101, key));
    const OneWayFrameInfo info = decode_1w_frame(frame);
    EXPECT_TRUE(info.has_intent);
    EXPECT_TRUE(info.has_fp3);
    EXPECT_TRUE(info.has_tilt);
    EXPECT_EQ(info.tilt_percent, 50);
    EXPECT_STREQ(info.intent, "position 50%, tilt 50%");
  }
  {
    IoFrame frame{};
    ASSERT_TRUE(create_1w_execute_position_and_tilt(frame, REMOTE_ID, DeviceType::EXTERIOR_VENETIAN_BLIND, 0, 100,
                                                    0x0102, key));
    const OneWayFrameInfo info = decode_1w_frame(frame);
    EXPECT_STREQ(info.intent, "OPEN, tilt 100%");
  }
  {
    IoFrame frame{};
    ASSERT_TRUE(create_1w_execute_position_and_tilt(frame, REMOTE_ID, DeviceType::EXTERIOR_VENETIAN_BLIND, 100, 0,
                                                    0x0103, key));
    const OneWayFrameInfo info = decode_1w_frame(frame);
    EXPECT_STREQ(info.intent, "CLOSE, tilt 0%");
  }

  // Relative zero (0xCCE8) carries no non-zero delta and keeps STOP.
  {
    IoFrame frame{};
    init_frame(frame, false, true, true, false);
    set_src(frame, REMOTE_ID);
    const uint8_t dst[NODE_ID_SIZE] = {0x00, 0x00, 0x3F};
    set_dst(frame, dst);
    const uint8_t payload[16] = {ORIGINATOR_USER_REMOTE,
                                 ONEWAY_EXECUTE_ACEI,
                                 POS_STOP,
                                 0x00,
                                 ONEWAY_EXECUTE_FPI1_FP3,
                                 0xCC,
                                 0xE8,
                                 ONEWAY_EXECUTE_FPI_NONE,
                                 0x01,
                                 0x04,
                                 0,
                                 0,
                                 0,
                                 0,
                                 0,
                                 0};
    ASSERT_TRUE(set_cmd(frame, CMD_EXECUTE, payload, sizeof(payload)));
    const OneWayFrameInfo info = decode_1w_frame(frame);
    EXPECT_TRUE(info.has_fp3);
    EXPECT_EQ(info.fp3, ONEWAY_FP3_RELATIVE_ZERO);
    EXPECT_FALSE(info.has_tilt);
    EXPECT_FALSE(info.has_relative_tilt);
    EXPECT_STREQ(info.intent, "STOP");
  }

  // Fractional relative delta: 0xCCE8 - 15 = 0xCCD9 -> +1.5% HA.
  {
    IoFrame frame{};
    init_frame(frame, false, true, true, false);
    set_src(frame, REMOTE_ID);
    const uint8_t dst[NODE_ID_SIZE] = {0x00, 0x00, 0x3F};
    set_dst(frame, dst);
    const uint8_t payload[16] = {ORIGINATOR_USER_REMOTE,
                                 ONEWAY_EXECUTE_ACEI,
                                 POS_STOP,
                                 0x00,
                                 ONEWAY_EXECUTE_FPI1_FP3,
                                 0xCC,
                                 0xD9,
                                 ONEWAY_EXECUTE_FPI_NONE,
                                 0x01,
                                 0x05,
                                 0,
                                 0,
                                 0,
                                 0,
                                 0,
                                 0};
    ASSERT_TRUE(set_cmd(frame, CMD_EXECUTE, payload, sizeof(payload)));
    const OneWayFrameInfo info = decode_1w_frame(frame);
    EXPECT_TRUE(info.has_relative_tilt);
    EXPECT_EQ(info.relative_tilt_tenths, 15);
    EXPECT_STREQ(info.intent, "tilt +1.5%");
  }
}

TEST(OnewayRx, DedupDistinguishesDifferentFp3AcrossDestinationsAndCollapsesRepeats) {
  esphome::api::APIServer api_server;
  esphome::api::ScopedGlobalApiServer scoped_api_server(api_server);
  api_server.reset();

  RxTestableComponent comp;
  MockRadio radio;
  setup_component(comp, radio);
  comp.add_exposed_sender(node_id_to_string(REMOTE_ID));

  // Build full 25-byte (16-byte payload) EXECUTE frames carrying FP3.
  auto make_fp3 = [](uint16_t fp3, uint16_t seq, uint8_t dst2) {
    IoFrame f{};
    init_frame(f, false, true, true, false);
    set_src(f, REMOTE_ID);
    const uint8_t dst[NODE_ID_SIZE] = {0x00, 0x00, dst2};
    set_dst(f, dst);
    const uint8_t payload[16] = {ORIGINATOR_USER_REMOTE,
                                 ONEWAY_EXECUTE_ACEI,
                                 POS_STOP,
                                 0x00,
                                 ONEWAY_EXECUTE_FPI1_FP3,
                                 static_cast<uint8_t>(fp3 >> 8),
                                 static_cast<uint8_t>(fp3 & 0xFF),
                                 ONEWAY_EXECUTE_FPI_NONE,
                                 static_cast<uint8_t>(seq >> 8),
                                 static_cast<uint8_t>(seq & 0xFF),
                                 0,
                                 0,
                                 0,
                                 0,
                                 0,
                                 0};
    EXPECT_TRUE(set_cmd(f, CMD_EXECUTE, payload, sizeof(payload)));
    return f;
  };

  comp.process_received_packet_(make_rx_packet(make_fp3(0x6400, 0x1000, 0x3F)));
  comp.process_received_packet_(make_rx_packet(make_fp3(0x6400, 0x1000, 0x3F)));  // same seq repeat -> dropped
  comp.process_received_packet_(
      make_rx_packet(make_fp3(0x6400, 0x1001, 0x7F)));  // cross-class sweep, same FP3 -> dropped
  comp.process_received_packet_(make_rx_packet(make_fp3(0x0000, 0x1002, 0x7F)));  // cross-class, distinct FP3 -> kept

  ASSERT_EQ(api_server.events_.size(), 2u);
  EXPECT_EQ(api_server.events_[0].data.at("intent"), "tilt 50%");
  EXPECT_EQ(api_server.events_[1].data.at("intent"), "tilt 100%");
}

namespace {

/// Build a 25-byte (16-byte payload) 1W EXECUTE frame carrying FP3 addressed to EXTERIOR_VENETIAN_BLIND.
IoFrame make_1w_fp3_frame(uint8_t main0, uint16_t fp3, uint16_t seq) {
  IoFrame f{};
  init_frame(f, /*is_2w=*/false, /*start=*/true, /*end=*/true, /*low_power=*/false);
  set_src(f, REMOTE_ID);
  uint8_t dst[NODE_ID_SIZE]{};
  encode_broadcast_address(DeviceType::EXTERIOR_VENETIAN_BLIND, dst);
  set_dst(f, dst);
  const uint8_t payload[16] = {ORIGINATOR_USER_REMOTE,
                               0x43,
                               main0,
                               0x00,
                               ONEWAY_EXECUTE_FPI1_FP3,
                               static_cast<uint8_t>(fp3 >> 8),
                               static_cast<uint8_t>(fp3 & 0xFF),
                               ONEWAY_EXECUTE_FPI_NONE,
                               static_cast<uint8_t>(seq >> 8),
                               static_cast<uint8_t>(seq & 0xFF),
                               0,
                               0,
                               0,
                               0,
                               0,
                               0};
  EXPECT_TRUE(set_cmd(f, CMD_EXECUTE, payload, sizeof(payload)));
  return f;
}

}  // namespace

TEST(OnewayRx, LinkedTwoWayCover_SituoRelativeWheelTiltUsesDelayedPollNotImmediateStop) {
  RxTestableComponent comp;
  MockRadio radio;
  setup_component(comp, radio);
  comp.add_device("112233", {DeviceType::EXTERIOR_VENETIAN_BLIND, 0});
  comp.add_linked_remote(node_id_to_string(REMOTE_ID), "112233");

  // Situo 5 Variation relative wheel tilt open 4 steps: MP=0xD200, FP3=0xCBD0.
  comp.process_received_packet_(make_rx_packet(make_1w_fp3_frame(POS_STOP, 0xCBD0, 0x3AB0)));

  const auto *dev = comp.get_device("112233");
  ASSERT_NE(dev, nullptr);
  EXPECT_EQ(dev->optimistic.motion, OptimisticState::Motion::NONE)
      << "a relative tilt frame must not apply an optimistic STOP";
  EXPECT_EQ(comp.last_timeout_ms_, REMOTE_ACTIVITY_STATUS_POLL_DELAY_MS)
      << "wait for the tilt motion to settle instead of polling immediately";
}

TEST(OnewayRx, LinkedTwoWayCover_AbsoluteTiltUpdatesOptimisticTiltAndUsesDelayedPoll) {
  RxTestableComponent comp;
  MockRadio radio;
  setup_component(comp, radio);
  comp.add_device("112233", {DeviceType::EXTERIOR_VENETIAN_BLIND, 0});
  comp.add_linked_remote(node_id_to_string(REMOTE_ID), "112233");

  // Absolute 1W tilt to 50%: MP=0xD200, FP3=0x6400.
  comp.process_received_packet_(make_rx_packet(make_1w_fp3_frame(POS_STOP, 0x6400, 0x3AB1)));

  const auto *dev = comp.get_device("112233");
  ASSERT_NE(dev, nullptr);
  EXPECT_EQ(dev->optimistic.motion, OptimisticState::Motion::NONE) << "an absolute tilt-only frame is not a plain STOP";
  EXPECT_FLOAT_EQ(dev->optimistic.tilt, 50.0F);
  EXPECT_EQ(comp.last_timeout_ms_, REMOTE_ACTIVITY_STATUS_POLL_DELAY_MS)
      << "poll after remote_activity_poll_delay_ms rather than mid-tilt";

  // Combined position (50%, wire 0x6400) + tilt (75%, FP3 0x3200) updates both optimistic target and tilt.
  comp.process_received_packet_(make_rx_packet(make_1w_fp3_frame(POS_FORCE_OPEN, 0x3200, 0x3AB2)));
  EXPECT_FLOAT_EQ(effective_target(*dev), 50.0F);
  EXPECT_FLOAT_EQ(dev->optimistic.tilt, 75.0F);
  EXPECT_EQ(comp.last_timeout_ms_, REMOTE_ACTIVITY_STATUS_POLL_DELAY_MS);
}

TEST(OnewayRx, LinkedTwoWayCover_SituoFp3StopStillTriggersImmediateStopPoll) {
  RxTestableComponent comp;
  MockRadio radio;
  setup_component(comp, radio);
  comp.add_device("112233", {DeviceType::EXTERIOR_VENETIAN_BLIND, 0});
  comp.add_linked_remote(node_id_to_string(REMOTE_ID), "112233");

  // Move first so optimistic target is active (addressed to EXTERIOR_VENETIAN_BLIND).
  IoFrame move = make_1w_execute(0xC8, 0x00);
  uint8_t evb_dst[NODE_ID_SIZE]{};
  encode_broadcast_address(DeviceType::EXTERIOR_VENETIAN_BLIND, evb_dst);
  set_dst(move, evb_dst);
  comp.process_received_packet_(make_rx_packet(move));
  ASSERT_FLOAT_EQ(effective_target(*comp.get_device("112233")), 100.0F);

  // Real Situo STOP: MP=0xD200, FP3=0xD200.
  comp.process_received_packet_(make_rx_packet(make_1w_fp3_frame(POS_STOP, ONEWAY_FP3_STOP, 0x3AA4)));

  const auto *dev = comp.get_device("112233");
  ASSERT_NE(dev, nullptr);
  EXPECT_EQ(dev->optimistic.target, UNKNOWN_POSITION);
  EXPECT_TRUE(effective_is_stopped(*dev));
  EXPECT_EQ(comp.last_timeout_ms_, 0u) << "a real STOP must still schedule an immediate confirmation poll";
}
