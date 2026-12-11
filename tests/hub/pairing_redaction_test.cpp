/// @file pairing_redaction_test.cpp
/// @brief The key-material redaction guarantee over a full mocked pairing attempt: the transmitted key-transfer
/// frame's rendered log text and the pairing telemetry never expose the system key.

#include "hub_core.h"
#include "hub_internal.h"
#include "log_frame.h"
#include "pairing_telemetry.h"
#include "proto_commands.h"
#include "proto_frame.h"
#include "redaction.h"

#include "key_text_check.h"
#include "test_helpers.h"
#include "stubs/radio_test_common.h"
#include "hub_rig.h"
#include "pairing_test_support.h"

#include <cstring>
#include <string>

using namespace esphome::home_io_control;
using pairing_test::build_discovery_response_with_raw_metadata;
using pairing_test::build_key_challenge;
using pairing_test::build_key_confirm;
using test::frame_to_rx_packet;
using test::text_contains_key_hex;

// ============================================================================
// Full mocked pairing exchange — end-to-end redaction guarantee
// ============================================================================

TEST(Redaction, FullPairingExchange_KeyTransferFrameNeverExposesSystemKey) {
  test::TestableHub comp;
  comp.initialized_ = true;
  MockRadio radio;
  comp.radio_ = &radio;
  memcpy(comp.node_id_, test::OWN_ID, NODE_ID_SIZE);
  memcpy(comp.system_key_, test::TEST_SYSTEM_KEY, AES_KEY_SIZE);

  const uint8_t device_bytes[NODE_ID_SIZE] = {test::DST_ID[0], test::DST_ID[1], test::DST_ID[2]};

  radio.queue_rx(frame_to_rx_packet(build_discovery_response_with_raw_metadata(device_bytes, comp.node_id_)));

  // Default tuning (`send`) transmits a discover-confirm (0x2C) and waits for this 0x2D before
  // proceeding — without it queued here, that wait would swallow the queued 0x3C below.
  IoFrame discover_confirm_ack{};
  ASSERT_TRUE(create_discover_confirm_ack(discover_confirm_ack, device_bytes, comp.node_id_));
  radio.queue_rx(frame_to_rx_packet(discover_confirm_ack));

  uint8_t challenge[HMAC_SIZE] = {0x01, 0x02, 0x03, 0x04, 0x05, 0x06};
  radio.queue_rx(frame_to_rx_packet(build_key_challenge(device_bytes, comp.node_id_, challenge)));

  radio.queue_rx(frame_to_rx_packet(build_key_confirm(device_bytes, comp.node_id_)));

  ASSERT_TRUE(comp.discover_and_pair_()) << "full happy-path pairing flow should succeed";

  // Find the CMD_KEY_TRANSFER (0x32) frame among everything transmitted during pairing and
  // confirm its rendered frame-log text never exposes the plaintext system key.
  bool found_key_transfer = false;
  for (const auto &sent : radio.get_sent_data()) {
    if (sent.size() <= FRAME_CMD_OFFSET || sent[FRAME_CMD_OFFSET] != CMD_KEY_TRANSFER)
      continue;
    found_key_transfer = true;

    // The system key must never appear on the wire in plaintext (sanity: it's AES-encrypted).
    EXPECT_FALSE(contains_key_material(sent.data(), sent.size(), test::TEST_SYSTEM_KEY));

    char out[FRAME_LOG_HEX_BUFFER_SIZE];
    render_frame_hex_redacted(sent.data(), static_cast<uint8_t>(sent.size()), out, sizeof(out));
    std::string rendered(out);

    EXPECT_NE(rendered.find("bytes masked"), std::string::npos) << "key-transfer frame-log text must mask its payload";
    EXPECT_FALSE(contains_key_material(reinterpret_cast<const uint8_t *>(rendered.data()), rendered.size(),
                                       test::TEST_SYSTEM_KEY));
  }
  EXPECT_TRUE(found_key_transfer) << "pairing flow should have transmitted a CMD_KEY_TRANSFER frame";
}

// ============================================================================
// Pairing telemetry — key material cannot appear by construction
// ============================================================================

TEST(Redaction, PairingTelemetryResultStringNeverExposesSystemKey) {
  test::TestableHub comp;
  comp.initialized_ = true;
  MockRadio radio;
  comp.radio_ = &radio;
  memcpy(comp.node_id_, test::OWN_ID, NODE_ID_SIZE);
  memcpy(comp.system_key_, test::TEST_SYSTEM_KEY, AES_KEY_SIZE);

  const uint8_t device_bytes[NODE_ID_SIZE] = {test::DST_ID[0], test::DST_ID[1], test::DST_ID[2]};
  radio.queue_rx(frame_to_rx_packet(build_discovery_response_with_raw_metadata(device_bytes, comp.node_id_)));
  // Default tuning (`send`) transmits a discover-confirm (0x2C) and waits for this 0x2D before
  // proceeding — without it queued here, that wait would swallow the queued 0x3C below.
  IoFrame discover_confirm_ack{};
  ASSERT_TRUE(create_discover_confirm_ack(discover_confirm_ack, device_bytes, comp.node_id_));
  radio.queue_rx(frame_to_rx_packet(discover_confirm_ack));
  uint8_t challenge[HMAC_SIZE] = {0x01, 0x02, 0x03, 0x04, 0x05, 0x06};
  radio.queue_rx(frame_to_rx_packet(build_key_challenge(device_bytes, comp.node_id_, challenge)));
  radio.queue_rx(frame_to_rx_packet(build_key_confirm(device_bytes, comp.node_id_)));

  ASSERT_TRUE(comp.discover_and_pair_());

  // PairingTelemetry only ever records cmd/src/rssi/phase metadata — never frame payload
  // bytes — so the real system key cannot appear in its output by construction. This test
  // locks that invariant down as a regression guard rather than trusting the design note.
  const std::string result = comp.pairing_telemetry().result_sensor_string();
  EXPECT_FALSE(
      contains_key_material(reinterpret_cast<const uint8_t *>(result.data()), result.size(), test::TEST_SYSTEM_KEY));
  EXPECT_FALSE(text_contains_key_hex(result, test::TEST_SYSTEM_KEY, AES_KEY_SIZE));

  // Every recorded event's fields are limited to cmd/src_node/rssi/aux — none of which can
  // hold key-derived bytes (src_node is a 3-byte node ID, never 16 bytes of key material).
  const PairingTelemetry &telemetry = comp.pairing_telemetry();
  for (uint8_t i = 0; i < telemetry.event_count(); i++) {
    const PairingTelemetryEvent &event = telemetry.events()[i];
    EXPECT_FALSE(contains_key_material(event.src_node, sizeof(event.src_node), test::TEST_SYSTEM_KEY));
    EXPECT_FALSE(contains_key_material(event.dst_node, sizeof(event.dst_node), test::TEST_SYSTEM_KEY));
  }
}
