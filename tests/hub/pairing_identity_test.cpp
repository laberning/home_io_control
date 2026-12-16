/// @file pairing_identity_test.cpp
/// @brief What a finished pairing asks of the device for its block (ADR 0167): the product number and the name, and
///        that a device that does not answer leaves the pairing as complete and the block as it was.

#include "decisions_identity.h"
#include "pairing_test_support.h"
#include "proto_codecs.h"
#include "proto_commands.h"
#include "proto_frame.h"

#include "corpus_generated.h"
#include "corpus_test_helpers.h"
#include "log_capture.h"
#include "test_helpers.h"
#include "stubs/radio_test_common.h"

#include <algorithm>
#include <string>
#include <vector>

using namespace esphome::home_io_control;
using namespace pairing_test;

namespace {

/// The context a pairing leaves: an awning (3/0) that reported its type and low power.
pairing::PairingContext paired_awning_context() {
  pairing::PairingContext context;
  memcpy(context.device.node_id, DEVICE_ID, NODE_ID_SIZE);
  context.device_id = node_id_to_string(DEVICE_ID);
  context.device.type = DeviceType::VERTICAL_EXTERIOR_AWNING;
  context.device.subtype = 0;
  context.discovery_metadata_complete = true;
  context.discovery_low_power = true;
  return context;
}

void setup(PairingTestHub &comp, MockRadio &radio) {
  comp.initialized_ = true;
  comp.radio_ = &radio;
  memcpy(comp.node_id_, test::OWN_ID, NODE_ID_SIZE);
  memcpy(comp.system_key_, test::TEST_SYSTEM_KEY, AES_KEY_SIZE);
}

bool logged(const test::LogCapture &log, const std::string &needle) {
  return std::any_of(log.lines().begin(), log.lines().end(),
                     [&](const auto &line) { return line.text.find(needle) != std::string::npos; });
}

}  // namespace

TEST(PairingIdentity, TheBlockOfAPairedRs100SolarNamesItsModelAndItsDevice) {
  PairingTestHub comp;
  MockRadio radio;
  setup(comp, radio);
  pairing::PairingContext context = paired_awning_context();
  const IoFrame captured = corpus_test::frame_of(corpus::somfy_rs100_probe_get_info1_sx1262_frame0_bytes);
  uint8_t name[DEVICE_NAME_WRITE_PAYLOAD_SIZE]{};
  std::string normalized;
  ASSERT_EQ(encode_device_name_payload("Terrace", name, normalized), DeviceNameValidationError::NONE);
  radio.queue_rx_hold_until_sent(1);
  radio.queue_rx(to_packet(device_frame(comp.node_id_, CMD_GET_NAME_RESP, name, sizeof(name))));
  radio.queue_rx_hold_until_sent(2);
  radio.queue_rx(to_packet(device_frame(comp.node_id_, CMD_GET_INFO1_RESP, captured.data, captured.data_len)));
  test::LogCapture log(/*with_text=*/true);

  comp.pairing_engine_.report_paired_(context);

  EXPECT_TRUE(logged(log, "    io_model: rs100_solar"));
  EXPECT_TRUE(logged(log, "    name: \"Terrace\""));
  EXPECT_TRUE(logged(log, "    # sun_level_poll_interval: 1h"));
  EXPECT_EQ(context.state, pairing::PairingState::COMPLETE) << "the pairing ends as paired";
}

TEST(PairingIdentity, ASilentDeviceLeavesThePairingCompleteAndTheBlockAsItWas) {
  PairingTestHub comp;
  MockRadio radio;
  setup(comp, radio);
  pairing::PairingContext context = paired_awning_context();
  test::LogCapture log(/*with_text=*/true);

  comp.pairing_engine_.report_paired_(context);

  EXPECT_EQ(context.state, pairing::PairingState::COMPLETE);
  // One device and no budget: each question is asked with its tries, in the order name, number.
  EXPECT_EQ(sent_frames_of(radio, CMD_GET_NAME).size(), static_cast<size_t>(decisions::IDENTITY_MAX_TRIES));
  EXPECT_EQ(sent_frames_of(radio, CMD_GET_INFO1).size(), static_cast<size_t>(decisions::IDENTITY_MAX_TRIES));
  EXPECT_EQ(sent_commands(radio).front(), CMD_GET_NAME);
  EXPECT_TRUE(logged(log, "    name: \"My Device\""));
  EXPECT_FALSE(logged(log, "io_model")) << "neither a line nor an option: the block of an awning";
}

TEST(PairingIdentity, ADeviceThatNoPlatformDrivesIsNotAskedAnything) {
  PairingTestHub comp;
  MockRadio radio;
  setup(comp, radio);
  pairing::PairingContext context = paired_awning_context();
  context.device.type = DeviceType::INTRUSION_ALARM;

  comp.pairing_engine_.report_paired_(context);

  EXPECT_TRUE(radio.get_sent_data().empty()) << "no block is printed for it, so there is nothing to ask for";
  EXPECT_EQ(context.state, pairing::PairingState::COMPLETE);
}

TEST(PairingIdentity, ADeviceThatWithheldItsTypeIsAskedForItsNameOnly) {
  PairingTestHub comp;
  MockRadio radio;
  setup(comp, radio);
  pairing::PairingContext context = paired_awning_context();
  context.discovery_metadata_complete = false;

  comp.pairing_engine_.report_paired_(context);

  EXPECT_TRUE(sent_frames_of(radio, CMD_GET_INFO1).empty());
  EXPECT_FALSE(sent_frames_of(radio, CMD_GET_NAME).empty());
}

TEST(PairingIdentity, ThePairingOfATowelDryerNamesItsModelFromItsModeRegister) {
  PairingTestHub comp;
  MockRadio radio;
  setup(comp, radio);
  pairing::PairingContext context = paired_awning_context();
  context.device.type = DeviceType::ELECTRICAL_HEATER;
  context.device.subtype = 1;
  context.discovery_low_power = false;
  uint8_t name[DEVICE_NAME_WRITE_PAYLOAD_SIZE]{};
  std::string normalized;
  ASSERT_EQ(encode_device_name_payload("Bathroom", name, normalized), DeviceNameValidationError::NONE);
  radio.queue_rx_hold_until_sent(1);
  radio.queue_rx(to_packet(device_frame(comp.node_id_, CMD_GET_NAME_RESP, name, sizeof(name))));
  // The product number of a heater kind goes unanswered (two tries), then the mode register is read.
  const uint8_t mode[] = {0x0C, 0x60, 0x01, 0x36, 0x02};
  radio.queue_rx_hold_until_sent(1 + decisions::IDENTITY_MAX_TRIES + 1);
  radio.queue_rx(to_packet(device_frame(comp.node_id_, CMD_WRITE_PRIVATE_ACK, mode, sizeof(mode))));
  test::LogCapture log(/*with_text=*/true);

  comp.pairing_engine_.report_paired_(context);

  EXPECT_TRUE(logged(log, "    io_model: towel_dryer"));
  EXPECT_TRUE(logged(log, "    name: \"Bathroom\""));
}

TEST(PairingIdentity, ASilentDeviceChangesNothingInTheResultOfThePairingOrTheRecordOfTheDevice) {
  esphome::test_clock::ManualClock clock;
  PairingTestHub comp;
  MockRadio radio;
  setup(comp, radio);
  pairing::PairingContext context = paired_awning_context();
  comp.registry_.put(context.device_id, context.device);
  comp.pairing_telemetry_.begin();
  comp.exchange_engine_.set_transmit_observer(&comp.pairing_telemetry_);
  const uint32_t before = esphome::millis();

  comp.pairing_engine_.report_paired_(context);

  ASSERT_GT(esphome::millis() - before, 500u) << "the silent requests took their time";
  const PairingTelemetry &telemetry = comp.pairing_telemetry();
  EXPECT_EQ(telemetry.outcome(), PairingOutcome::PAIRED);
  EXPECT_EQ(telemetry.duration_ms(), 0u) << "the questions after the pairing are not part of its duration";
  EXPECT_EQ(telemetry.lbt_retries(), 0u);
  for (uint8_t i = 0; i < telemetry.event_count(); i++)
    EXPECT_NE(telemetry.events()[i].kind, PairingTelemetryEventKind::TX) << "nor of its trace";
  const IoDevice *device = comp.get_device(context.device_id);
  ASSERT_NE(device, nullptr);
  EXPECT_EQ(device->exchange_timeout_count, 0u);
}
