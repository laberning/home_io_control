/// @file pairing_key_holders_test.cpp
/// @brief KeyHolderSearch on its own: the heater probe, the roll-call under a key, and which of the
/// devices that answer are registered. No PairingEngine is built.

#include "hub_pairing.h"
#include "pairing_key_holders.h"
#include "pairing_test_support.h"
#include "proto_commands.h"
#include "decisions_identity.h"
#include "device_types.h"
#include "proto_frame.h"

#include "corpus_generated.h"
#include "corpus_test_helpers.h"
#include "log_capture.h"
#include "proto_codecs.h"
#include "test_helpers.h"
#include "stubs/radio_test_common.h"

#include <algorithm>
#include <cstring>
#include <string>
#include <vector>

using namespace esphome::home_io_control;
using namespace pairing_test;

namespace {

/// A KeyHolderSearch standing alone on the rig's exchange engine, registry and telemetry.
struct KeyHoldersRig : PairingPartsRig {
  using PairingPartsRig::PairingPartsRig;
  KeyHolderSearch holders{&radio_ptr, node_id, system_key, &tuning, engine, registry, telemetry};
};

/// The context after discovery of an Atlantic remote-controller node (the AGILIA pairing node), whose
/// heater is at the next address.
pairing::PairingContext context_of_atlantic_node() {
  pairing::PairingContext context;
  memcpy(context.device.node_id, DEVICE_ID, NODE_ID_SIZE);
  context.device_id = node_id_to_string(DEVICE_ID);
  context.device.type = DeviceType::REMOTE_CONTROLLER;
  context.discovery_manufacturer = MANUFACTURER_ATLANTIC_GROUP;
  return context;
}

/// Sends the unanswered heater probe makes before the roll-call's first 0x2A: three tries of its 0x20.
constexpr int PROBE_SENDS = 3;

/// Queue `reply` to arrive once the unanswered probe is over, i.e. during the roll-call.
void queue_roll_call_reply(MockRadio &radio, const IoFrame &reply) {
  radio.queue_rx_hold_until_sent(PROBE_SENDS + 1);
  radio.queue_rx(to_packet(reply));
}

}  // namespace

TEST(KeyHolderSearch, AHeaterThatAnswersTheProbeIsRegisteredWithTheKeyAndNoRollCallRuns) {
  MockRadio radio;
  KeyHoldersRig rig(radio);
  pairing::PairingContext context = context_of_atlantic_node();
  queue_heater_answers_probe(radio, rig.node_id);

  const KeyHolderSearch::Result found = rig.holders.search_and_register(context, OTHER_KEY, /*device_key=*/true, true);

  EXPECT_EQ(found.answered, 1);
  EXPECT_EQ(found.registered, 1);
  const IoDevice *heater = rig.registry.get("B6BDFC");
  ASSERT_NE(heater, nullptr);
  EXPECT_EQ(heater->type, DeviceType::ELECTRICAL_HEATER);
  ASSERT_TRUE(heater->has_system_key);
  EXPECT_EQ(0, memcmp(heater->system_key, OTHER_KEY, AES_KEY_SIZE));
  EXPECT_TRUE(heater->registered_by_pairing);
  EXPECT_TRUE(sent_frames_of(radio, CMD_DISCOVER_SPE_REQ).empty()) << "the probe found it: no roll-call";
  EXPECT_EQ(context.state, pairing::PairingState::SCAN_PULLED_KEY);
}

TEST(KeyHolderSearch, AHubKeyHeaterCarriesNoKeyOfItsOwn) {
  MockRadio radio;
  KeyHoldersRig rig(radio);
  pairing::PairingContext context = context_of_atlantic_node();
  queue_heater_answers_probe(radio, rig.node_id);

  const KeyHolderSearch::Result found =
      rig.holders.search_and_register(context, test::TEST_SYSTEM_KEY, /*device_key=*/false, true);

  EXPECT_EQ(found.registered, 1);
  const IoDevice *heater = rig.registry.get("B6BDFC");
  ASSERT_NE(heater, nullptr);
  EXPECT_FALSE(heater->has_system_key) << "it uses the hub key";
}

TEST(KeyHolderSearch, ASilentProbeFallsBackToTheRollCall) {
  MockRadio radio;
  KeyHoldersRig rig(radio);
  pairing::PairingContext context = context_of_atlantic_node();
  queue_roll_call_reply(radio, heater_roll_call_reply(rig.node_id));

  const KeyHolderSearch::Result found = rig.holders.search_and_register(context, OTHER_KEY, /*device_key=*/true, true);

  EXPECT_EQ(sent_frames_of(radio, CMD_WRITE_PRIVATE).size(), static_cast<size_t>(PROBE_SENDS));
  EXPECT_FALSE(sent_frames_of(radio, CMD_DISCOVER_SPE_REQ).empty());
  EXPECT_EQ(found.answered, 1);
  EXPECT_EQ(found.registered, 1);
  ASSERT_NE(rig.registry.get("B6BDFC"), nullptr);
}

TEST(KeyHolderSearch, ADeviceOfAnotherMakerIsFoundByTheRollCallOnly) {
  MockRadio radio;
  KeyHoldersRig rig(radio);
  pairing::PairingContext context = context_of_atlantic_node();
  context.discovery_manufacturer = 2;  // Somfy: no heater is known at the next address
  radio.queue_rx_hold_until_sent(1);
  radio.queue_rx(to_packet(heater_roll_call_reply(rig.node_id)));

  const KeyHolderSearch::Result found = rig.holders.search_and_register(context, OTHER_KEY, /*device_key=*/true, true);

  EXPECT_TRUE(sent_frames_of(radio, CMD_WRITE_PRIVATE).empty()) << "nothing is probed";
  EXPECT_EQ(found.registered, 1);
}

TEST(KeyHolderSearch, AResponderOfATypeWithoutAPlatformIsCountedButNotRegistered) {
  MockRadio radio;
  KeyHoldersRig rig(radio);
  pairing::PairingContext context = context_of_atlantic_node();
  // Type 23 subtype 0 (packed 05 C0): an intrusion alarm, which no platform drives.
  queue_roll_call_reply(radio, heater_roll_call_reply(rig.node_id, 0x05, 0xC0));

  const KeyHolderSearch::Result found = rig.holders.search_and_register(context, OTHER_KEY, /*device_key=*/true, true);

  EXPECT_EQ(found.answered, 1);
  EXPECT_EQ(found.registered, 0);
  EXPECT_EQ(rig.registry.get("B6BDFC"), nullptr);
}

TEST(KeyHolderSearch, ADeviceTheYamlDeclaresKeepsItsRecordAndIsNotProbed) {
  MockRadio radio;
  KeyHoldersRig rig(radio);
  pairing::PairingContext context = context_of_atlantic_node();
  DeviceConfig cfg;
  cfg.type = DeviceType::ELECTRICAL_HEATER;
  cfg.subtype = 1;
  rig.registry.add("B6BDFC", cfg);
  radio.queue_rx_hold_until_sent(1);
  radio.queue_rx(to_packet(heater_roll_call_reply(rig.node_id)));

  const KeyHolderSearch::Result found = rig.holders.search_and_register(context, OTHER_KEY, /*device_key=*/true, true);

  EXPECT_EQ(found.answered, 1);
  EXPECT_EQ(found.registered, 0);
  EXPECT_FALSE(rig.registry.get("B6BDFC")->has_system_key) << "the YAML record is left alone";
  EXPECT_TRUE(sent_frames_of(radio, CMD_WRITE_PRIVATE).empty());
}

TEST(KeyHolderSearch, ARecordAnEarlierPairingAddedIsReplaced) {
  MockRadio radio;
  KeyHoldersRig rig(radio);
  pairing::PairingContext context = context_of_atlantic_node();
  IoDevice earlier{};
  memcpy(earlier.node_id, HEATER_ID, NODE_ID_SIZE);
  earlier.type = DeviceType::ELECTRICAL_HEATER;
  earlier.subtype = 1;
  earlier.registered_by_pairing = true;
  rig.registry.put("B6BDFC", earlier);
  queue_heater_answers_probe(radio, rig.node_id);

  const KeyHolderSearch::Result found = rig.holders.search_and_register(context, OTHER_KEY, /*device_key=*/true, true);

  EXPECT_EQ(found.registered, 1);
  const IoDevice *heater = rig.registry.get("B6BDFC");
  ASSERT_NE(heater, nullptr);
  ASSERT_TRUE(heater->has_system_key);
  EXPECT_EQ(0, memcmp(heater->system_key, OTHER_KEY, AES_KEY_SIZE));
}

TEST(KeyHolderSearch, AnUnprovenKeyNoDeviceAnswersUnderRegistersNothing) {
  MockRadio radio;
  KeyHoldersRig rig(radio);
  pairing::PairingContext context = context_of_atlantic_node();

  const KeyHolderSearch::Result found =
      rig.holders.search_and_register(context, OTHER_KEY, /*device_key=*/true, /*key_proven=*/false);

  EXPECT_EQ(found.answered, 0);
  EXPECT_EQ(found.registered, 0);
  EXPECT_EQ(rig.registry.size(), 0u);
}

TEST(KeyHolderSearch, AnUnprovenKeyIsProvenByTheDeviceThatAnswersUnderIt) {
  MockRadio radio;
  KeyHoldersRig rig(radio);
  pairing::PairingContext context = context_of_atlantic_node();
  queue_heater_answers_probe(radio, rig.node_id);

  const KeyHolderSearch::Result found =
      rig.holders.search_and_register(context, OTHER_KEY, /*device_key=*/true, /*key_proven=*/false);

  EXPECT_EQ(found.answered, 1);
  EXPECT_EQ(found.registered, 1);
}

// === The identity step of a device that answered under a key (ADR 0167) ===

namespace {

/// What one search of an RS100 Solar under `key` left behind: the lines of the block, and the proof the hub sent to the
/// challenge the device made of its name request.
struct SearchedRs100 {
  std::vector<std::string> block;
  std::vector<uint8_t> proof;
};

/// The roll-call reply of an awning (type 3, subtype 0, packed 00 C0) at B6BDFC.
IoFrame awning_roll_call_reply(const uint8_t dst[NODE_ID_SIZE]) { return heater_roll_call_reply(dst, 0x00, 0xC0); }

/// Searches under `key` for a Somfy device whose roll-call answer is an RS100 Solar that challenges its name request,
/// answers it, then answers its product number. `roll_call_sends` is the number of frames the roll-call takes.
SearchedRs100 search_rs100(const uint8_t *key, bool device_key, int roll_call_sends) {
  MockRadio radio;
  KeyHoldersRig rig(radio);
  pairing::PairingContext context = context_of_atlantic_node();
  context.discovery_manufacturer = 2;  // Somfy: no heater probe, the roll-call finds it
  radio.queue_rx_hold_until_sent(1);
  radio.queue_rx(to_packet(awning_roll_call_reply(rig.node_id)));
  // The name request comes after the roll-call; the device challenges it, the hub proves the key, the device answers.
  radio.queue_rx_hold_until_sent(roll_call_sends + 1);
  radio.queue_rx(to_packet(heater_frame(rig.node_id, CMD_CHALLENGE_REQ, HEATER_CHALLENGE, HMAC_SIZE)));
  uint8_t name[DEVICE_NAME_WRITE_PAYLOAD_SIZE]{};
  std::string normalized;
  EXPECT_EQ(encode_device_name_payload("Terrace", name, normalized), DeviceNameValidationError::NONE);
  radio.queue_rx_hold_until_sent(roll_call_sends + 2);
  radio.queue_rx(to_packet(heater_frame(rig.node_id, CMD_GET_NAME_RESP, name, sizeof(name))));
  const IoFrame captured = corpus_test::frame_of(corpus::somfy_rs100_probe_get_info1_sx1262_frame0_bytes);
  radio.queue_rx_hold_until_sent(roll_call_sends + 3);
  radio.queue_rx(to_packet(heater_frame(rig.node_id, CMD_GET_INFO1_RESP, captured.data, captured.data_len)));
  test::LogCapture log(/*with_text=*/true);

  pairing::PairingContext searched = context;
  (void) rig.holders.search_and_register(searched, key, device_key, /*key_proven=*/true);

  SearchedRs100 result;
  for (const auto &line : log.lines())
    result.block.push_back(line.text);
  for (const IoFrame &proof : sent_frames_of(radio, CMD_CHALLENGE_RESP))
    result.proof.assign(proof.data, proof.data + proof.data_len);
  return result;
}

bool has_text(const std::vector<std::string> &lines, const std::string &needle) {
  return std::any_of(lines.begin(), lines.end(),
                     [&](const std::string &l) { return l.find(needle) != std::string::npos; });
}

/// The frames the roll-call of a search sends when nothing answers the identity requests after it.
int roll_call_sends_of_a_search() {
  MockRadio radio;
  KeyHoldersRig rig(radio);
  pairing::PairingContext context = context_of_atlantic_node();
  context.discovery_manufacturer = 2;
  radio.queue_rx_hold_until_sent(1);
  radio.queue_rx(to_packet(awning_roll_call_reply(rig.node_id)));
  (void) rig.holders.search_and_register(context, OTHER_KEY, /*device_key=*/true, /*key_proven=*/true);
  // The device is silent on its name: the scan step asks it twice and nothing more.
  return static_cast<int>(radio.get_sent_data().size()) - static_cast<int>(decisions::IDENTITY_MAX_TRIES);
}

}  // namespace

TEST(KeyHolderSearch, ADeviceThatAnsweredUnderAPulledKeyIsAskedUnderThatKeyAndItsBlockNamesTheModel) {
  const int roll_call_sends = roll_call_sends_of_a_search();
  ASSERT_GT(roll_call_sends, 0);

  const SearchedRs100 device_key = search_rs100(OTHER_KEY, /*device_key=*/true, roll_call_sends);
  const SearchedRs100 hub_key = search_rs100(test::TEST_SYSTEM_KEY, /*device_key=*/false, roll_call_sends);

  EXPECT_TRUE(has_text(device_key.block, "    io_model: rs100_solar")) << "the block names the model";
  EXPECT_TRUE(has_text(device_key.block, "    name: \"Terrace\"")) << "and the device";
  EXPECT_TRUE(has_text(hub_key.block, "    io_model: rs100_solar"));
  ASSERT_FALSE(device_key.proof.empty()) << "the device challenged the name request";
  ASSERT_FALSE(hub_key.proof.empty());
  EXPECT_NE(device_key.proof, hub_key.proof) << "the proof is made with the key the device answered under";
}

TEST(KeyHolderSearch, TheQuestionsToTheDevicesItFoundAreNoPartOfTheMeasuredAttempt) {
  esphome::test_clock::ManualClock clock;
  MockRadio radio;
  KeyHoldersRig rig(radio);
  pairing::PairingContext context = context_of_atlantic_node();
  context.discovery_manufacturer = 2;
  radio.queue_rx_hold_until_sent(1);
  radio.queue_rx(to_packet(awning_roll_call_reply(rig.node_id)));
  rig.telemetry.begin();
  rig.engine.set_transmit_observer(&rig.telemetry);

  (void) rig.holders.search_and_register(context, OTHER_KEY, /*device_key=*/true, /*key_proven=*/true);

  ASSERT_FALSE(sent_frames_of(radio, CMD_GET_NAME).empty());
  for (uint8_t i = 0; i < rig.telemetry.event_count(); i++)
    EXPECT_NE(rig.telemetry.events()[i].cmd, CMD_GET_NAME);
  const uint32_t measured = rig.telemetry.duration_ms();
  esphome::test_clock::advance_ms(1000);
  EXPECT_EQ(rig.telemetry.duration_ms(), measured) << "the clock of the attempt has stopped";
}
