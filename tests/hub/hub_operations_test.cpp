/// @file hub_operations_test.cpp
/// @brief Tests for the position commands of hub_operations.cpp: set_device_position(), the frame a command sends
/// (garage opener, extended position frame, speed block) and the capability gating.
///
/// The other subjects are in the hub_operations_*_test.cpp files, the heater commands in
/// hub_heating_operations_test.cpp.

#include "hub_core.h"
#include "hub_internal.h"
#include "proto_frame.h"
#include "proto_commands.h"
#include "proto_private_registers.h"

#include "corpus_test_helpers.h"
#include "log_capture.h"
#include "test_helpers.h"
#include "reading_store.h"
#include "stubs/radio_test_common.h"

#include <cmath>
#include <cstring>
#include <functional>
#include <utility>
#include <vector>

#include "hub_operations_fixture.h"

using namespace esphome::home_io_control;
using namespace hub_operations_test;

// ========================================================================================
// set_device_position() tests
// ========================================================================================

TEST(HubOperations, SetDevicePositionSuccess) {
  TestableComponent comp;
  MockRadio radio;
  setup_cover_component(comp, radio);

  // Build a valid status response and queue it
  IoFrame resp = build_status_response(comp.node_id_);
  uint8_t raw[64];
  uint8_t raw_len = serialize(resp, raw, sizeof(raw));
  RadioRxPacket pkt{};
  pkt.len = raw_len;
  memcpy(pkt.data, raw, raw_len);
  pkt.freq_hz = FREQ_CH2;
  radio.queue_rx(pkt);

  bool ok = comp.actuators_.set_device_position("ABC123", 50);
  EXPECT_TRUE(ok) << "set_device_position() should succeed with valid response";
}

TEST(HubOperations, SetDevicePositionRejectsUnknownDevice) {
  TestableComponent comp;
  MockRadio radio;
  setup_cover_component(comp, radio);

  bool ok = comp.actuators_.set_device_position("000000", 50);
  EXPECT_FALSE(ok) << "set_device_position() should fail for unregistered device";
}

TEST(HubOperations, SetDevicePositionRejectedForLight) {
  TestableComponent comp;
  MockRadio radio;
  setup_cover_component(comp, radio);
  auto *dev = comp.get_device("ABC123");
  ASSERT_NE(dev, nullptr);
  test::set_kind(*dev, DeviceType::LIGHT);

  bool ok = comp.actuators_.set_device_position("ABC123", 50);
  EXPECT_FALSE(ok) << "set_device_position() should reject mid position for light device";
}

TEST(HubOperations, LightBinaryPositionExchangeFails) {
  TestableComponent comp;
  MockRadio radio;
  setup_cover_component(comp, radio);
  auto *dev = comp.get_device("ABC123");
  ASSERT_NE(dev, nullptr);
  test::set_kind(*dev, DeviceType::LIGHT);

  bool ok = comp.actuators_.set_device_position("ABC123", 0);
  EXPECT_FALSE(ok) << "set_device_position() fails because send_and_receive_ gets no response";
}

TEST(HubOperations, SetLockStateSuccess) {
  TestableComponent comp;
  MockRadio radio;
  setup_cover_component(comp, radio);
  auto *dev = comp.get_device("ABC123");
  ASSERT_NE(dev, nullptr);
  test::set_kind(*dev, DeviceType::LOCK);

  IoFrame resp = build_status_response(comp.node_id_);
  uint8_t raw[64];
  uint8_t raw_len = serialize(resp, raw, sizeof(raw));
  RadioRxPacket pkt{};
  pkt.len = raw_len;
  memcpy(pkt.data, raw, raw_len);
  pkt.freq_hz = FREQ_CH2;
  radio.queue_rx(pkt);

  EXPECT_TRUE(comp.actuators_.set_lock_state("ABC123", true))
      << "lock devices should support lock commands via shared execute path";
}

TEST(HubOperations, SetLockStateRejectsLightDevice) {
  TestableComponent comp;
  MockRadio radio;
  setup_cover_component(comp, radio);
  auto *dev = comp.get_device("ABC123");
  ASSERT_NE(dev, nullptr);
  test::set_kind(*dev, DeviceType::LIGHT);

  EXPECT_FALSE(comp.actuators_.set_lock_state("ABC123", true))
      << "non-lock devices should be rejected by lock entity gating";
}

TEST(HubOperations, SetLockStateRejectsTheCarControllerSubtypeOfTheLockType) {
  // The table gives lock subtype 2 (car controller) no entity class, so a `lock:` entry bound to it
  // is refused although the bare lock type would be accepted.
  TestableComponent comp;
  MockRadio radio;
  setup_cover_component(comp, radio);
  auto *dev = comp.get_device("ABC123");
  ASSERT_NE(dev, nullptr);
  test::set_kind(*dev, DeviceType::LOCK, 2);

  EXPECT_FALSE(comp.actuators_.set_lock_state("ABC123", true));
  EXPECT_TRUE(radio.get_tx_configs().empty()) << "a refused command puts no frame on air";
}

TEST(HubOperations, SetLockStateAcceptsTheWindowLockSubtypeOfTheLockType) {
  // Lock subtype 1 (window lock) keeps the lock class of its type, so it is driven like a lock.
  TestableComponent comp;
  MockRadio radio;
  setup_cover_component(comp, radio);
  auto *dev = comp.get_device("ABC123");
  ASSERT_NE(dev, nullptr);
  test::set_kind(*dev, DeviceType::LOCK, 1);

  IoFrame resp = build_status_response(comp.node_id_);
  uint8_t raw[64];
  uint8_t raw_len = serialize(resp, raw, sizeof(raw));
  RadioRxPacket pkt{};
  pkt.len = raw_len;
  memcpy(pkt.data, raw, raw_len);
  pkt.freq_hz = FREQ_CH2;
  radio.queue_rx(pkt);

  EXPECT_TRUE(comp.actuators_.set_lock_state("ABC123", true));
  EXPECT_FALSE(radio.get_tx_configs().empty());
}

TEST(HubOperations, StatusRequestIsRefusedForTheCarControllerSubtypeOfTheLockType) {
  // A kind with no entity class takes no EXECUTE position and is not polled with a status request.
  TestableComponent comp;
  MockRadio radio;
  setup_cover_component(comp, radio);
  auto *dev = comp.get_device("ABC123");
  ASSERT_NE(dev, nullptr);
  test::set_kind(*dev, DeviceType::LOCK, 2);

  EXPECT_FALSE(comp.request_device_status_("ABC123"));
  EXPECT_TRUE(radio.get_tx_configs().empty()) << "a refused status request puts no frame on air";
}

TEST(HubOperations, SilentDeviceSendsTheSilentExecutePayload) {
  // End-to-end: the YAML-declared per-cover flag has to reach the wire, not just the builder.
  TestableComponent comp;
  MockRadio radio;
  setup_cover_component(comp, radio);

  auto *dev = comp.get_device("ABC123");
  ASSERT_NE(dev, nullptr);
  dev->travel_speed = TravelSpeed::SILENT;

  comp.actuators_.set_device_position("ABC123", 100);

  ASSERT_FALSE(radio.get_sent_data().empty());
  const auto &frame = radio.get_sent_data().front();
  ASSERT_GE(frame.size(), 17u) << "an execute frame is 9 header bytes plus an 8-byte payload";
  EXPECT_EQ(frame[14], POS_FAVORITE) << "the secondary-target byte is unaffected";
  EXPECT_EQ(frame[15], 0x05) << "silent devices travel on the slow profile";
}

TEST(HubOperations, ACoverWithoutAChosenSpeedSendsTheShortFrame) {
  TestableComponent comp;
  MockRadio radio;
  setup_cover_component(comp, radio);

  auto *dev = comp.get_device("ABC123");
  ASSERT_NE(dev, nullptr);
  ASSERT_EQ(dev->travel_speed, TravelSpeed::MOTOR_DEFAULT) << "a speed block is opt-in";

  comp.actuators_.set_device_position("ABC123", 100);

  ASSERT_FALSE(radio.get_sent_data().empty());
  EXPECT_EQ(radio.get_sent_data().front().size(), 15u) << "9 header bytes plus the 6-byte main-parameter payload";
}

TEST(HubOperations, AFastCoverSendsTheSpeedBlockWithTheFastProfile) {
  TestableComponent comp;
  MockRadio radio;
  setup_cover_component(comp, radio);
  comp.get_device("ABC123")->travel_speed = TravelSpeed::FAST;

  comp.actuators_.set_device_position("ABC123", 100);

  const auto &frame = radio.get_sent_data().front();
  ASSERT_GE(frame.size(), 17u) << "an execute frame is 9 header bytes plus an 8-byte payload";
  EXPECT_EQ(frame[14], POS_FAVORITE);
  EXPECT_EQ(frame[15], 0x06);
}

// ========================================================================================
// Garage opener: main-parameter-only movement (issue #163)
// ========================================================================================

namespace {

// Wire layout: [CTRL0][CTRL1][DST 3B][SRC 3B][CMD][DATA...] — data starts at offset 9.
constexpr size_t WIRE_DATA_OFFSET = 9;

std::vector<uint8_t> first_sent_payload(const MockRadio &radio) {
  if (radio.get_sent_data().empty())
    return {};
  const auto &frame = radio.get_sent_data()[0];
  return {frame.begin() + WIRE_DATA_OFFSET, frame.end()};
}

void make_garage(TestableComponent &comp, MockRadio &radio) {
  setup_cover_component(comp, radio);
  test::set_kind(*comp.get_device("ABC123"), DeviceType::GARAGE_OPENER);
}

}  // namespace

TEST(HubOperations, GarageOpenerPositionSendsMainParameterOnly) {
  TestableComponent comp;
  MockRadio radio;
  make_garage(comp, radio);

  comp.actuators_.set_device_position("ABC123", 100);  // no reply queued: only the transmitted frame matters

  ASSERT_FALSE(radio.get_sent_data().empty());
  EXPECT_EQ(radio.get_sent_data()[0][WIRE_DATA_OFFSET - 1], CMD_EXECUTE);
  EXPECT_EQ(first_sent_payload(radio), (std::vector<uint8_t>{0x01, 0x63, 0xC8, 0x00, 0x00, 0x00}))
      << "a garage opener gets the 6-byte form, without the functional-parameter block";
}

TEST(HubOperations, RollerShutterPositionAtFastSpeedCarriesTheExtendedBlock) {
  TestableComponent comp;
  MockRadio radio;
  setup_cover_component(comp, radio);
  comp.get_device("ABC123")->travel_speed = TravelSpeed::FAST;

  comp.actuators_.set_device_position("ABC123", 0);

  EXPECT_EQ(first_sent_payload(radio), (std::vector<uint8_t>{0x01, 0x63, 0x00, 0x00, 0x80, 0xD8, 0x06, 0x00}));
}

TEST(HubOperations, GarageOpenerFavoriteIsRefusedWithoutTransmitting) {
  TestableComponent comp;
  MockRadio radio;
  make_garage(comp, radio);

  EXPECT_FALSE(comp.actuators_.execute_device_command("ABC123", CoverCommand::FAVORITE).accepted());
  EXPECT_TRUE(radio.get_sent_data().empty()) << "the favourite alias is refused by the device, so it is never sent";
}

TEST(HubOperations, GarageOpenerStopIsUnchanged) {
  TestableComponent comp;
  MockRadio radio;
  make_garage(comp, radio);

  comp.actuators_.execute_device_command("ABC123", CoverCommand::STOP);

  EXPECT_EQ(first_sent_payload(radio), (std::vector<uint8_t>{0x01, 0x63, 0xD2, 0x00, 0x00, 0x00}));
}

TEST(HubOperations, GarageOpenerForceOpenUsesMainParameterAtForcePriority) {
  TestableComponent comp;
  MockRadio radio;
  make_garage(comp, radio);

  comp.actuators_.execute_device_command("ABC123", CoverCommand::FORCE_OPEN);

  const std::vector<uint8_t> payload = first_sent_payload(radio);
  ASSERT_EQ(payload.size(), 6u);
  EXPECT_EQ(payload[1], 0x03) << "force-open priority";
  EXPECT_EQ(payload[2], 0x00) << "fully open";
  EXPECT_EQ(payload[4], 0x00);
  EXPECT_EQ(payload[5], 0x00);
}

// ========================================================================================
// Rain override (device_feature::RAIN_OVERRIDE, ADR 0154)
// ========================================================================================

namespace {

void queue_reply(MockRadio &radio, const IoFrame &reply) {
  uint8_t raw[64];
  const uint8_t raw_len = serialize(reply, raw, sizeof(raw));
  RadioRxPacket pkt{};
  pkt.len = raw_len;
  memcpy(pkt.data, raw, raw_len);
  pkt.freq_hz = FREQ_CH2;
  radio.queue_rx(pkt);
}

/// A VELUX window with an integrated rain sensor (type 4, subtype 1), the kind that takes the rain override.
void make_rain_window(TestableComponent &comp, MockRadio &radio) {
  setup_cover_component(comp, radio);
  test::set_kind(*comp.get_device("ABC123"), DeviceType::WINDOW_OPENER, 1);
}

/// The data bytes of the @p index-th frame the hub sent.
std::vector<uint8_t> sent_payload(const MockRadio &radio, size_t index) {
  const auto &frame = radio.get_sent_data().at(index);
  return {frame.begin() + WIRE_DATA_OFFSET, frame.end()};
}

/// The normal open of a window: the 6-byte position EXECUTE at the normal priority, fully open.
const std::vector<uint8_t> RAIN_NORMAL_OPEN_FRAME{0x01, 0x63, 0x00, 0x00, 0x00, 0x00};
const std::vector<uint8_t> RAIN_OVERRIDE_FRAME{0x01, 0x63, 0xD4, 0x00, 0x00, 0x80, 0x03, 0x84};
const std::vector<uint8_t> RAIN_OVERRIDE_OPEN_FRAME{0x01, 0x63, 0x64, 0x00, 0x00, 0x00};

/// The wire bytes of a captured frame (the generated arrays carry no CRC, as the frames the hub hands the radio).
template<size_t N> std::vector<uint8_t> captured_bytes(const uint8_t (&bytes)[N]) { return {bytes, bytes + N}; }

}  // namespace

TEST(HubOperations, OpenInRainSendsAFullNormalOpenAndNothingMoreWhenTheWindowTakesIt) {
  TestableComponent comp;
  MockRadio radio;
  make_rain_window(comp, radio);
  queue_reply(radio, build_status_response(comp.node_id_));
  queue_reply(radio, build_status_response(comp.node_id_));

  const CommandAnswer answer = comp.actuators_.execute_device_command("ABC123", CoverCommand::RAIN_OVERRIDE_OPEN);

  EXPECT_EQ(answer.kind, CommandAnswer::Kind::TAKEN);
  EXPECT_EQ(answer.way, RainOpeningWay::NORMAL_OPEN);
  ASSERT_EQ(radio.get_sent_data().size(), 1u) << "a window that took the open needs no override";
  EXPECT_EQ(sent_payload(radio, 0), RAIN_NORMAL_OPEN_FRAME);
}

TEST(HubOperations, OpenInRainSendsTheRemotesTwoFramesAfterTheWindowKeptToItsLimitOnTheNormalOpen) {
  TestableComponent comp;
  MockRadio radio;
  make_rain_window(comp, radio);
  queue_reply(radio, build_limited_status_response(comp.node_id_));
  queue_reply(radio, build_status_response(comp.node_id_));
  queue_reply(radio, build_status_response(comp.node_id_));

  const CommandAnswer answer = comp.actuators_.execute_device_command("ABC123", CoverCommand::RAIN_OVERRIDE_OPEN);

  EXPECT_TRUE(answer.accepted());
  EXPECT_EQ(answer.way, RainOpeningWay::OVERRIDE);
  ASSERT_EQ(radio.get_sent_data().size(), 3u);
  EXPECT_EQ(sent_payload(radio, 0), RAIN_NORMAL_OPEN_FRAME);
  EXPECT_EQ(sent_payload(radio, 1), RAIN_OVERRIDE_FRAME);
  EXPECT_EQ(sent_payload(radio, 2), RAIN_OVERRIDE_OPEN_FRAME);
}

TEST(HubOperations, RainOverrideSendsTheFramesTheReportersWindowTookFromTheHub) {
  // The hub F2B3FF and the window 9592D3 of the capture (issue #272): the window answers with its captured replies, and
  // the hub's two commands must be the captured ones byte for byte, addresses, control bytes and data included.
  TestableComponent comp;
  MockRadio radio;
  setup_cover_component(comp, radio);
  constexpr uint8_t HUB[NODE_ID_SIZE] = {0xF2, 0xB3, 0xFF};
  std::memcpy(comp.node_id_, HUB, NODE_ID_SIZE);
  DeviceConfig window_config;
  window_config.type = DeviceType::WINDOW_OPENER;
  comp.add_device("9592D3", window_config);
  test::set_kind(*comp.get_device("9592D3"), DeviceType::WINDOW_OPENER, 1);
  // The normal open that leads to the override is answered with the window's limit; the captured exchange follows.
  IoFrame limited = build_limited_status_response(HUB);
  constexpr uint8_t WINDOW[NODE_ID_SIZE] = {0x95, 0x92, 0xD3};
  set_src(limited, WINDOW);
  queue_reply(radio, limited);
  queue_reply(radio, corpus_test::frame_of(corpus::velux_window_exchange_rain_override_by_hub_frame1_bytes));
  queue_reply(radio, corpus_test::frame_of(corpus::velux_window_exchange_rain_override_by_hub_frame3_bytes));

  EXPECT_TRUE(comp.actuators_.execute_device_command("9592D3", CoverCommand::RAIN_OVERRIDE_OPEN).accepted());

  ASSERT_EQ(radio.get_sent_data().size(), 3u);
  EXPECT_EQ(sent_payload(radio, 0), RAIN_NORMAL_OPEN_FRAME);
  EXPECT_EQ(radio.get_sent_data()[1], captured_bytes(corpus::velux_window_exchange_rain_override_by_hub_frame0_bytes));
  EXPECT_EQ(radio.get_sent_data()[2], captured_bytes(corpus::velux_window_exchange_rain_override_by_hub_frame2_bytes));
}

TEST(HubOperations, RainOverrideSendsNoMoveWhenTheWindowRefusesTheFirstFrame) {
  TestableComponent comp;
  MockRadio radio;
  make_rain_window(comp, radio);
  queue_reply(radio, build_limited_status_response(comp.node_id_));
  queue_reply(radio, build_error_response(comp.node_id_, RESULT_PARAMETER_LIMITATION_ADJUSTMENT));
  queue_reply(radio, build_status_response(comp.node_id_));

  EXPECT_FALSE(comp.actuators_.execute_device_command("ABC123", CoverCommand::RAIN_OVERRIDE_OPEN).accepted());

  ASSERT_EQ(radio.get_sent_data().size(), 2u) << "the move is never sent after a refusal";
  EXPECT_EQ(sent_payload(radio, 1), RAIN_OVERRIDE_FRAME);
}

TEST(HubOperations, RainOverrideSendsNoMoveWhenTheWindowKeepsToItsLimitOnTheFirstFrame) {
  TestableComponent comp;
  MockRadio radio;
  make_rain_window(comp, radio);
  queue_reply(radio, build_limited_status_response(comp.node_id_));
  queue_reply(radio, build_limited_status_response(comp.node_id_));
  queue_reply(radio, build_status_response(comp.node_id_));

  const CommandAnswer answer = comp.actuators_.execute_device_command("ABC123", CoverCommand::RAIN_OVERRIDE_OPEN);

  EXPECT_EQ(answer.kind, CommandAnswer::Kind::LIMITED);
  EXPECT_EQ(answer.result_code, RESULT_PARAMETER_LIMITATION_ADJUSTMENT);
  ASSERT_EQ(radio.get_sent_data().size(), 2u) << "the limit stands, so the move would only meet it";
  EXPECT_EQ(sent_payload(radio, 1), RAIN_OVERRIDE_FRAME);
}

TEST(HubOperations, ACoverCommandAnsweredWithALimitStillCountsAsDelivered) {
  // The cover entity's path sees a reply: the command counts as accepted and nothing is rolled back.
  TestableComponent comp;
  MockRadio radio;
  setup_cover_component(comp, radio);
  queue_reply(radio, build_limited_status_response(comp.node_id_));

  const CommandAnswer answer = comp.actuators_.execute_device_command("ABC123", CoverCommand::FORCE_OPEN);

  EXPECT_EQ(answer.kind, CommandAnswer::Kind::LIMITED);
  EXPECT_TRUE(answer.accepted());
  EXPECT_EQ(radio.get_sent_data().size(), 1u);
}

TEST(HubOperations, OpenInRainSendsNoOverrideWhenTheWindowDoesNotAnswerTheNormalOpen) {
  TestableComponent comp;
  MockRadio radio;
  make_rain_window(comp, radio);  // no reply queued

  const CommandAnswer answer = comp.actuators_.execute_device_command("ABC123", CoverCommand::RAIN_OVERRIDE_OPEN);

  EXPECT_EQ(answer.kind, CommandAnswer::Kind::NONE);
  EXPECT_EQ(answer.way, RainOpeningWay::NORMAL_OPEN);
  ASSERT_FALSE(radio.get_sent_data().empty());
  for (size_t i = 0; i < radio.get_sent_data().size(); i++)
    EXPECT_EQ(sent_payload(radio, i), RAIN_NORMAL_OPEN_FRAME) << "only the normal open goes out, try " << i;
}

TEST(HubOperations, OpenInRainSendsNoOverrideWhenTheWindowRefusesTheNormalOpenForAnotherReason) {
  TestableComponent comp;
  MockRadio radio;
  make_rain_window(comp, radio);
  queue_reply(radio, build_error_response(comp.node_id_, RESULT_PRIORITY_LOCKED));
  queue_reply(radio, build_status_response(comp.node_id_));

  const CommandAnswer answer = comp.actuators_.execute_device_command("ABC123", CoverCommand::RAIN_OVERRIDE_OPEN);

  EXPECT_EQ(answer.kind, CommandAnswer::Kind::REFUSED);
  EXPECT_EQ(answer.way, RainOpeningWay::NORMAL_OPEN);
  ASSERT_EQ(radio.get_sent_data().size(), 1u);
  EXPECT_EQ(sent_payload(radio, 0), RAIN_NORMAL_OPEN_FRAME);
}

TEST(HubOperations, OpenInRainSendsNoOverrideWhenTheNormalOpenWasChallengedAndNeverClosed) {
  TestableComponent comp;
  MockRadio radio;
  make_rain_window(comp, radio);
  const IoDevice *dev = comp.get_device("ABC123");
  ASSERT_NE(dev, nullptr);
  queue_reply(radio, build_challenge_request(dev->node_id, comp.node_id_));

  const CommandAnswer answer = comp.actuators_.execute_device_command("ABC123", CoverCommand::RAIN_OVERRIDE_OPEN);

  EXPECT_EQ(answer.kind, CommandAnswer::Kind::UNCONFIRMED) << "an open the window may have taken counts as delivered";
  EXPECT_EQ(answer.way, RainOpeningWay::NORMAL_OPEN);
  ASSERT_FALSE(radio.get_sent_data().empty());
  EXPECT_EQ(sent_payload(radio, 0), RAIN_NORMAL_OPEN_FRAME);
  for (size_t i = 0; i < radio.get_sent_data().size(); i++)
    EXPECT_NE(sent_payload(radio, i), RAIN_OVERRIDE_FRAME) << "no override after the open, frame " << i;
}

TEST(HubOperations, RainOverrideSendsNoMoveWhenTheWindowDoesNotAnswerTheFirstFrame) {
  TestableComponent comp;
  MockRadio radio;
  make_rain_window(comp, radio);
  queue_reply(radio, build_limited_status_response(comp.node_id_));  // then nothing

  EXPECT_FALSE(comp.actuators_.execute_device_command("ABC123", CoverCommand::RAIN_OVERRIDE_OPEN).accepted());

  ASSERT_GT(radio.get_sent_data().size(), 1u);
  EXPECT_EQ(sent_payload(radio, 0), RAIN_NORMAL_OPEN_FRAME);
  for (size_t i = 1; i < radio.get_sent_data().size(); i++)
    EXPECT_EQ(sent_payload(radio, i), RAIN_OVERRIDE_FRAME) << "only the override frame goes out after it, try " << i;
}

TEST(HubOperations, RainOverrideSendsNoMoveWhenTheWindowChallengesTheFirstFrameButNeverClosesIt) {
  // A challenge that is never closed counts as accepted for an ordinary command, but it does not say the window took
  // the override: it may never have heard the hub's answer, and a move then would only meet its rain limit.
  TestableComponent comp;
  MockRadio radio;
  make_rain_window(comp, radio);
  const IoDevice *dev = comp.get_device("ABC123");
  ASSERT_NE(dev, nullptr);
  queue_reply(radio, build_limited_status_response(comp.node_id_));
  queue_reply(radio, build_challenge_request(dev->node_id, comp.node_id_));  // authenticated, never closed

  EXPECT_FALSE(comp.actuators_.execute_device_command("ABC123", CoverCommand::RAIN_OVERRIDE_OPEN).accepted());

  ASSERT_GT(radio.get_sent_data().size(), 1u);
  EXPECT_EQ(sent_payload(radio, 1), RAIN_OVERRIDE_FRAME);
  for (size_t i = 0; i < radio.get_sent_data().size(); i++)
    EXPECT_NE(sent_payload(radio, i), RAIN_OVERRIDE_OPEN_FRAME) << "no move after an unconfirmed override, frame " << i;
}

TEST(HubOperations, RainOverrideFailsWhenTheWindowRefusesTheMove) {
  TestableComponent comp;
  MockRadio radio;
  make_rain_window(comp, radio);
  queue_reply(radio, build_limited_status_response(comp.node_id_));
  queue_reply(radio, build_status_response(comp.node_id_));
  queue_reply(radio, build_error_response(comp.node_id_, RESULT_PARAMETER_LIMITATION_ADJUSTMENT));

  EXPECT_FALSE(comp.actuators_.execute_device_command("ABC123", CoverCommand::RAIN_OVERRIDE_OPEN).accepted());

  ASSERT_EQ(radio.get_sent_data().size(), 3u);
  EXPECT_EQ(sent_payload(radio, 2), RAIN_OVERRIDE_OPEN_FRAME);
}

TEST(HubOperations, RainOverrideIsRefusedWithoutTransmittingForADeviceWithoutTheCapability) {
  TestableComponent comp;
  MockRadio radio;
  setup_cover_component(comp, radio);  // a roller shutter
  queue_reply(radio, build_status_response(comp.node_id_));

  EXPECT_FALSE(comp.actuators_.execute_device_command("ABC123", CoverCommand::RAIN_OVERRIDE_OPEN).accepted());
  test::set_kind(*comp.get_device("ABC123"), DeviceType::WINDOW_OPENER, 0);  // a window without a rain sensor
  EXPECT_FALSE(comp.actuators_.execute_device_command("ABC123", CoverCommand::RAIN_OVERRIDE_OPEN).accepted());

  EXPECT_TRUE(radio.get_sent_data().empty());
}

// ========================================================================================
// Capability bits decide the frame shape (device_feature::EXTENDED_POSITION_FRAME)
// ========================================================================================

TEST(HubOperations, AnUndeclaredCoverKeepsTheSliderTheSpeedBlockOnRequestAndTheFavourite) {
  TestableComponent comp;
  MockRadio radio;
  setup_declared_component(comp, radio, {.entity_class = DeviceCapabilityClass::COVER});
  const IoDevice *dev = comp.get_device("ABC123");
  ASSERT_NE(dev, nullptr);
  EXPECT_EQ(dev->type, DeviceType::UNKNOWN);

  comp.actuators_.set_device_position("ABC123", 50);
  EXPECT_EQ(first_sent_payload(radio), (std::vector<uint8_t>{0x01, 0x63, 0x64, 0x00, 0x00, 0x00}))
      << "a cover that has not learned its type still gets a slider position, in the short form";

  MockRadio fast_radio;
  TestableComponent fast_comp;
  setup_declared_component(fast_comp, fast_radio,
                           {.entity_class = DeviceCapabilityClass::COVER, .travel_speed = TravelSpeed::FAST});
  fast_comp.actuators_.set_device_position("ABC123", 50);
  EXPECT_EQ(first_sent_payload(fast_radio), (std::vector<uint8_t>{0x01, 0x63, 0x64, 0x00, 0x80, 0xD8, 0x06, 0x00}))
      << "a chosen speed puts the speed block on the frame";

  MockRadio favourite_radio;
  TestableComponent favourite_comp;
  setup_declared_component(favourite_comp, favourite_radio, {.entity_class = DeviceCapabilityClass::COVER});
  favourite_comp.actuators_.execute_device_command("ABC123", CoverCommand::FAVORITE);
  EXPECT_EQ(first_sent_payload(favourite_radio), (std::vector<uint8_t>{0x01, 0x63, 0xD8, 0x00, 0x00, 0x00}));
}

TEST(HubOperations, ALightSwitchOrLockSendsZeroAndHundredInTheShortFrameWhateverTheSpeed) {
  // These kinds have no speed to choose, so even a stray FAST never puts the speed block on the frame.
  for (const DeviceCapabilityClass entity_class :
       {DeviceCapabilityClass::LIGHT, DeviceCapabilityClass::SWITCH, DeviceCapabilityClass::LOCK}) {
    for (const TravelSpeed speed : {TravelSpeed::MOTOR_DEFAULT, TravelSpeed::FAST}) {
      TestableComponent comp;
      MockRadio radio;
      setup_declared_component(comp, radio, {.entity_class = entity_class, .travel_speed = speed});

      comp.actuators_.set_device_position("ABC123", 100);
      EXPECT_EQ(first_sent_payload(radio), (std::vector<uint8_t>{0x01, 0x63, 0xC8, 0x00, 0x00, 0x00}))
          << static_cast<unsigned>(entity_class) << " " << travel_speed_name(speed);
    }
  }
}

TEST(HubOperations, AFastCoverForceOpensWithTheSpeedBlockAndADefaultCoverWithoutIt) {
  const std::vector<std::pair<TravelSpeed, std::vector<uint8_t>>> cases = {
      {TravelSpeed::MOTOR_DEFAULT, {0x01, 0x03, 0x00, 0x00, 0x00, 0x00}},
      {TravelSpeed::FAST, {0x01, 0x03, 0x00, 0x00, 0x80, 0xD8, 0x06, 0x00}},
  };
  for (const auto &[speed, payload] : cases) {
    TestableComponent comp;
    MockRadio radio;
    setup_declared_component(comp, radio, {.type = DeviceType::ROLLER_SHUTTER, .travel_speed = speed});

    comp.actuators_.execute_device_command("ABC123", CoverCommand::FORCE_OPEN);
    EXPECT_EQ(first_sent_payload(radio), payload) << travel_speed_name(speed);
  }
}

TEST(HubOperations, ASubtype58CoverHasNoTiltBecauseItTakesTheMainParameterOnly) {
  // VELUX KLF 200 API specification, Appendix 2: subtype 58 is main parameter only, so no slat angle.
  for (const DeviceType type : {DeviceType::INTERIOR_VENETIAN_BLIND, DeviceType::VERTICAL_INTERIOR_BLIND,
                                DeviceType::EXTERIOR_VENETIAN_BLIND, DeviceType::LOUVRE_BLIND}) {
    TestableComponent comp;
    MockRadio radio;
    setup_declared_component(comp, radio, {.type = type, .subtype = SUBTYPE_MAIN_PARAMETER_ONLY});

    EXPECT_FALSE(comp.actuators_.set_device_tilt("ABC123", 50)) << static_cast<unsigned>(type);
    EXPECT_TRUE(radio.get_sent_data().empty());
  }
}

TEST(HubOperations, ASilentMoveToAnUnsilentableKindUsesTheShortFrame) {
  TestableComponent comp;
  MockRadio radio;
  setup_declared_component(comp, radio, {.type = DeviceType::GARAGE_OPENER, .travel_speed = TravelSpeed::SILENT});

  comp.actuators_.set_device_position("ABC123", 0);
  EXPECT_EQ(first_sent_payload(radio), (std::vector<uint8_t>{0x01, 0x63, 0x00, 0x00, 0x00, 0x00}))
      << "the silent profile is a functional parameter, which a main-parameter-only device does not take";
}

TEST(HubOperations, InteriorVenetianAndDualShutterPositionsUseTheShortFrameEvenWhenSilent) {
  // VELUX KLF 200 API specification, Appendix 2: functional parameter 1 is the slat orientation on type 1 and
  // the upper curtain on type 13, not a travel speed, so neither takes the 8-byte form or `silent:`.
  for (const DeviceType type : {DeviceType::INTERIOR_VENETIAN_BLIND, DeviceType::DUAL_ROLLER_SHUTTER}) {
    TestableComponent comp;
    MockRadio radio;
    setup_declared_component(comp, radio, {.type = type, .travel_speed = TravelSpeed::SILENT});

    comp.actuators_.set_device_position("ABC123", 50);
    EXPECT_EQ(first_sent_payload(radio), (std::vector<uint8_t>{0x01, 0x63, 0x64, 0x00, 0x00, 0x00}))
        << static_cast<unsigned>(type);
  }
}

TEST(HubOperations, InteriorVenetianAndDualShutterForceOpenUsesTheShortFrameAtForcePriority) {
  for (const DeviceType type : {DeviceType::INTERIOR_VENETIAN_BLIND, DeviceType::DUAL_ROLLER_SHUTTER}) {
    TestableComponent comp;
    MockRadio radio;
    setup_declared_component(comp, radio, {.type = type});

    comp.actuators_.execute_device_command("ABC123", CoverCommand::FORCE_OPEN);
    EXPECT_EQ(first_sent_payload(radio), (std::vector<uint8_t>{0x01, 0x03, 0x00, 0x00, 0x00, 0x00}))
        << static_cast<unsigned>(type);
  }
}

TEST(HubOperations, ARollerShutterAtFastSpeedStillSendsTheEightByteFrame) {
  TestableComponent comp;
  MockRadio radio;
  setup_declared_component(comp, radio, {.type = DeviceType::ROLLER_SHUTTER, .travel_speed = TravelSpeed::FAST});

  comp.actuators_.set_device_position("ABC123", 50);
  EXPECT_EQ(first_sent_payload(radio), (std::vector<uint8_t>{0x01, 0x63, 0x64, 0x00, 0x80, 0xD8, 0x06, 0x00}));
}

TEST(HubOperations, EachTravelSpeedSendsItsOwnPositionFrame) {
  // A VELUX KLR 200 pad moves a window with the 6-byte frame; the window then runs at its own speed
  // (44.5 s full travel), against 26.5 s on profile 0x06 and about 65 s on 0x05.
  const std::vector<std::pair<TravelSpeed, std::vector<uint8_t>>> cases = {
      {TravelSpeed::MOTOR_DEFAULT, {0x01, 0x63, 0x64, 0x00, 0x00, 0x00}},
      {TravelSpeed::SILENT, {0x01, 0x63, 0x64, 0x00, 0x80, 0xD8, 0x05, 0x00}},
      {TravelSpeed::FAST, {0x01, 0x63, 0x64, 0x00, 0x80, 0xD8, 0x06, 0x00}},
  };
  for (const auto &[speed, payload] : cases) {
    TestableComponent comp;
    MockRadio radio;
    setup_declared_component(comp, radio, {.type = DeviceType::WINDOW_OPENER, .travel_speed = speed});

    comp.actuators_.set_device_position("ABC123", 50);
    EXPECT_EQ(first_sent_payload(radio), payload) << travel_speed_name(speed);
  }
}

TEST(HubOperations, ASpeedSetAtRuntimeShapesTheNextMove) {
  TestableComponent comp;
  MockRadio radio;
  setup_declared_component(comp, radio, {.type = DeviceType::WINDOW_OPENER});

  comp.set_device_travel_speed("ABC123", TravelSpeed::MOTOR_DEFAULT);
  comp.actuators_.set_device_position("ABC123", 100);
  EXPECT_EQ(first_sent_payload(radio), (std::vector<uint8_t>{0x01, 0x63, 0xC8, 0x00, 0x00, 0x00}))
      << "the select changes what the next move sends";
}

TEST(HubOperations, OnlyTheSilentSpeedExtendsTheFavoritePosition) {
  // The favorite position goes out in the 6-byte form unless silent; a Somfy hub sends exactly that pair.
  const std::vector<std::pair<TravelSpeed, std::vector<uint8_t>>> cases = {
      {TravelSpeed::MOTOR_DEFAULT, {0x01, 0x63, 0xD8, 0x00, 0x00, 0x00}},
      {TravelSpeed::SILENT, {0x01, 0x63, 0xD8, 0x00, 0x80, 0xD8, 0x05, 0x00}},
      {TravelSpeed::FAST, {0x01, 0x63, 0xD8, 0x00, 0x00, 0x00}},
  };
  for (const auto &[speed, payload] : cases) {
    TestableComponent comp;
    MockRadio radio;
    setup_declared_component(comp, radio, {.type = DeviceType::WINDOW_OPENER, .travel_speed = speed});

    comp.actuators_.execute_device_command("ABC123", CoverCommand::FAVORITE);
    EXPECT_EQ(first_sent_payload(radio), payload) << travel_speed_name(speed);
  }
}

TEST(HubOperations, AnInteriorVenetianBlindKeepsTheTiltFrameOnFunctionalParameterThree) {
  TestableComponent comp;
  MockRadio radio;
  setup_declared_component(comp, radio, {.type = DeviceType::INTERIOR_VENETIAN_BLIND});

  comp.actuators_.set_device_tilt("ABC123", 25);  // no device answers; the sent frame is what is asserted
  const std::vector<uint8_t> payload = first_sent_payload(radio);
  ASSERT_EQ(payload.size(), 8u);
  EXPECT_EQ(payload[2], POS_UNKNOWN) << "tilt leaves the main position alone";
  EXPECT_EQ(payload[4], STATUS_TILT_SELECTOR);
  EXPECT_EQ(payload[5], 0x96) << "25 % open is 75 % closed, 0x9600";
}

TEST(HubOperations, AVerticalInteriorBlindHasNoTilt) {
  // VELUX KLF 200 API specification, Appendix 2: type 10 lists no slat parameter.
  TestableComponent comp;
  MockRadio radio;
  setup_declared_component(comp, radio, {.type = DeviceType::VERTICAL_INTERIOR_BLIND});

  EXPECT_FALSE(comp.actuators_.set_device_tilt("ABC123", 50));
  EXPECT_TRUE(radio.get_sent_data().empty());
}

// ========================================================================================
// set_favorite_position() tests
// ========================================================================================

TEST(HubOperations, SetFavoritePositionSendsTheSelectorAndThePositionToStore) {
  TestableComponent comp;
  MockRadio radio;
  setup_cover_component(comp, radio);

  comp.actuators_.set_favorite_position("ABC123", 50);

  EXPECT_EQ(first_sent_payload(radio), (std::vector<uint8_t>{0x01, 0x63, POS_FAVORITE, 0x00, 0x64, 0x00, 0x00, 0x00}));
}

TEST(HubOperations, SetFavoritePositionIsRefusedForADeviceWithoutAFavorite) {
  // A garage opener answers the favourite selector with RESULT_PARAMETER_UNKNOWN (issue #163).
  TestableComponent comp;
  MockRadio radio;
  make_garage(comp, radio);

  EXPECT_FALSE(comp.actuators_.set_favorite_position("ABC123", 50).accepted());
  EXPECT_FALSE(comp.queue_set_favorite_position("ABC123", 50));
  EXPECT_TRUE(radio.get_sent_data().empty()) << "a device without a favourite is refused before transmitting";
}

TEST(HubOperations, SetFavoritePositionDoesNotMarkTheCoverAsTravelling) {
  TestableComponent comp;
  MockRadio radio;
  setup_cover_component(comp, radio);
  IoFrame resp = build_status_response(comp.node_id_);
  uint8_t raw[64];
  const uint8_t raw_len = serialize(resp, raw, sizeof(raw));
  RadioRxPacket pkt{};
  pkt.len = raw_len;
  memcpy(pkt.data, raw, raw_len);
  radio.queue_rx(pkt);

  ASSERT_TRUE(comp.actuators_.set_favorite_position("ABC123", 25).accepted());

  const auto *dev = comp.get_device("ABC123");
  ASSERT_NE(dev, nullptr);
  EXPECT_TRUE(dev->optimistic.empty()) << "no entity predicted this write, so no prediction is left behind";
}

namespace {
/// A CMD_PRIVATE2_RESP from the cover "ABC123" to the hub, as the answer to a favorite position write.
RadioRxPacket stored_position_answer(const uint8_t dst[3], std::initializer_list<uint8_t> data) {
  IoFrame f{};
  init_frame(f, true, false, true, false);
  const uint8_t device_node_id[3] = {0xAB, 0xC1, 0x23};
  set_dst(f, dst);
  set_src(f, device_node_id);
  const std::vector<uint8_t> payload(data);
  set_cmd(f, CMD_PRIVATE2_RESP, payload.data(), payload.size());
  return test::make_rx_packet(f);
}
}  // namespace

TEST(HubOperations, SetFavoritePositionLogsThePositionTheMotorAcknowledged) {
  // somfy_rs100_exchange_set_favorite_position_sx1276: the write of 0x6600 (51.0 % on the IO scale, so 49 % open) is
  // answered 05 66 00 00 00. The log speaks the action's scale: 49 in reads 49 back.
  TestableComponent comp;
  MockRadio radio;
  setup_cover_component(comp, radio);
  radio.queue_rx(stored_position_answer(comp.node_id_, {0x05, 0x66, 0x00, 0x00, 0x00}));
  const test::LogCapture log(true);

  ASSERT_TRUE(comp.actuators_.set_favorite_position("ABC123", 51).accepted());

  size_t acknowledged = 0;
  for (const auto &line : log.lines()) {
    if (line.text.find("favorite position acknowledged, result 0, state done, stored position 49.0 %") !=
        std::string::npos) {
      EXPECT_EQ(line.level, 'I');
      acknowledged++;
    }
  }
  EXPECT_EQ(acknowledged, 1u);
  EXPECT_EQ(log.count('W'), 0u);
}

TEST(HubOperations, SetFavoritePositionLogsTheAcknowledgedPositionOnAnInvertedCoversScale) {
  // An inverted cover's IO scale runs the other way, so 0x6600 (51.0 % IO) is 51 % open for it.
  TestableComponent comp;
  MockRadio radio;
  setup_cover_component(comp, radio);
  comp.get_device("ABC123")->inverted = true;
  radio.queue_rx(stored_position_answer(comp.node_id_, {0x05, 0x66, 0x00, 0x00, 0x00}));
  const test::LogCapture log(true);

  ASSERT_TRUE(comp.actuators_.set_favorite_position("ABC123", 51).accepted());

  size_t acknowledged = 0;
  for (const auto &line : log.lines()) {
    if (line.text.find("favorite position acknowledged, result 0, state done, stored position 51.0 %") !=
        std::string::npos)
      acknowledged++;
  }
  EXPECT_EQ(acknowledged, 1u);
}

TEST(HubOperations, SetFavoritePositionWarnsWhenTheAnswerCarriesAResultCode) {
  // somfy_awning_probe_private2_short_index7_sx1262 shows the shape: 6D D4 00 00 00 is result code 13.
  TestableComponent comp;
  MockRadio radio;
  setup_cover_component(comp, radio);
  radio.queue_rx(stored_position_answer(comp.node_id_, {0x6D, 0xD4, 0x00, 0x00, 0x00}));
  const test::LogCapture log(true);

  EXPECT_TRUE(comp.actuators_.set_favorite_position("ABC123", 51).accepted()) << "the write still counts as delivered";

  size_t warnings = 0;
  for (const auto &line : log.lines()) {
    if (line.level == 'W' && line.text.find("result 13 ALIAS_INCOHERENCE") != std::string::npos)
      warnings++;
  }
  EXPECT_EQ(warnings, 1u);
}

TEST(HubOperations, SetFavoritePositionLogsNothingNewForAnAnswerOfAnotherShape) {
  TestableComponent comp;
  MockRadio radio;
  setup_cover_component(comp, radio);
  radio.queue_rx(test::make_rx_packet(build_status_response(comp.node_id_)));
  const test::LogCapture log(true);

  ASSERT_TRUE(comp.actuators_.set_favorite_position("ABC123", 51).accepted());

  for (const auto &line : log.lines())
    EXPECT_EQ(line.text.find("favorite position acknowledged"), std::string::npos);
  EXPECT_EQ(log.count('W'), 0u);
}

TEST(HubOperations, QueuedFavoritePositionReachesTheWireThroughTheDispatch) {
  TestableComponent comp;
  MockRadio radio;
  setup_cover_component(comp, radio);

  ASSERT_TRUE(comp.queue_set_favorite_position("ABC123", 100));
  EXPECT_TRUE(radio.get_sent_data().empty()) << "queued, not sent, until loop() dispatches it";
  comp.process_pending_operation_();

  EXPECT_EQ(first_sent_payload(radio), (std::vector<uint8_t>{0x01, 0x63, POS_FAVORITE, 0x00, 0xC8, 0x00, 0x00, 0x00}));
}

TEST(HubOperations, ClearFavoritePositionSendsTheCapturedClearWrite) {
  // somfy_awning_exchange_clear_favorite_position_sx1262: the write that carries D1 00 in place of a position.
  TestableComponent comp;
  MockRadio radio;
  setup_cover_component(comp, radio);

  comp.actuators_.clear_favorite_position("ABC123");

  EXPECT_EQ(first_sent_payload(radio), (std::vector<uint8_t>{0x01, 0x63, POS_FAVORITE, 0x00, 0xD1, 0x00, 0x00, 0x00}));
}

TEST(HubOperations, ClearFavoritePositionLogsTheAcknowledgementAsAClearedFavorite) {
  // The motor answers 05 D1 00 00 00 (somfy_awning_exchange_clear_favorite_position_sx1262).
  TestableComponent comp;
  MockRadio radio;
  setup_cover_component(comp, radio);
  radio.queue_rx(stored_position_answer(comp.node_id_, {0x05, 0xD1, 0x00, 0x00, 0x00}));
  const test::LogCapture log(true);

  ASSERT_TRUE(comp.actuators_.clear_favorite_position("ABC123").accepted());

  size_t acknowledged = 0;
  for (const auto &line : log.lines()) {
    if (line.text.find("favorite position acknowledged, result 0, state done, favorite position cleared") !=
        std::string::npos) {
      EXPECT_EQ(line.level, 'I');
      acknowledged++;
    }
    EXPECT_EQ(line.text.find("selector 0xD100"), std::string::npos);
  }
  EXPECT_EQ(acknowledged, 1u);
  EXPECT_EQ(log.count('W'), 0u);
}

TEST(HubOperations, ClearFavoritePositionIsRefusedForADeviceWithoutAFavorite) {
  TestableComponent comp;
  MockRadio radio;
  make_garage(comp, radio);

  EXPECT_FALSE(comp.actuators_.clear_favorite_position("ABC123").accepted());
  EXPECT_FALSE(comp.queue_clear_favorite_position("ABC123"));
  EXPECT_TRUE(radio.get_sent_data().empty()) << "a device without a favourite is refused before transmitting";
}

TEST(HubOperations, QueuedClearFavoritePositionReachesTheWireThroughTheDispatch) {
  TestableComponent comp;
  MockRadio radio;
  setup_cover_component(comp, radio);

  ASSERT_TRUE(comp.queue_clear_favorite_position("ABC123"));
  EXPECT_TRUE(radio.get_sent_data().empty()) << "queued, not sent, until loop() dispatches it";
  comp.process_pending_operation_();

  EXPECT_EQ(first_sent_payload(radio), (std::vector<uint8_t>{0x01, 0x63, POS_FAVORITE, 0x00, 0xD1, 0x00, 0x00, 0x00}));
}

TEST(HubOperations, QueuedClearFavoritePositionIsRefusedForAnUnknownDevice) {
  TestableComponent comp;
  MockRadio radio;
  setup_cover_component(comp, radio);

  EXPECT_FALSE(comp.queue_clear_favorite_position("FFFFFF"));
  EXPECT_TRUE(radio.get_sent_data().empty());
}

TEST(HubOperations, QueuedFavoritePositionIsRefusedForAnUnknownDevice) {
  TestableComponent comp;
  MockRadio radio;
  setup_cover_component(comp, radio);

  EXPECT_FALSE(comp.queue_set_favorite_position("FFFFFF", 50));
  EXPECT_TRUE(radio.get_sent_data().empty());
}
