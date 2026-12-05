#include "device_yaml_snippet.h"
#include "hub_core.h"
#include "hub_pairing.h"
#include "pairing_engine.h"
#include "proto_frame.h"
#include "radio_interface.h"
#include "test_bands.h"

#include "test_helpers.h"
#include "stubs/radio_test_common.h"

#include <algorithm>
#include <array>
#include <cstring>
#include <deque>

using namespace esphome::home_io_control;

// ============================================================================
// Pairing helpers test suite
// ============================================================================
// Tests for IOHomeControlComponent pairing helper methods extracted during
// Phase 4 refactoring of discover_and_pair():
//  - wait_for_discovery_response
//  - wait_for_key_challenge
//  - parse_device_from_discovery

namespace {

// --- Testable component exposing protected helpers ---------------------------
class TestableComponent : public IOHomeControlComponent {
 public:
  using IOHomeControlComponent::discover_and_pair_;
  using IOHomeControlComponent::queue_discover_and_pair;
  using IOHomeControlComponent::op_queue_;
  using IOHomeControlComponent::initialized_;
  using IOHomeControlComponent::busy_;
  using IOHomeControlComponent::last_pairing_end_ms_;
  using IOHomeControlComponent::radio_;
  using IOHomeControlComponent::node_id_;
  using IOHomeControlComponent::system_key_;
  using IOHomeControlComponent::tuning_;
  using IOHomeControlComponent::exchange_engine_;
  using IOHomeControlComponent::pairing_telemetry_;

  // Local recent-sighting slot for the shadow engine below — independent of the base class's own
  // protected member of the same purpose, and left at its default (seen_ms == 0) so it never seeds
  // telemetry unless a test explicitly sets it.
  RecentOneWayPairingSighting recent_oneway_pairing_sighting_{};

  // Shadow the base pairing_engine_ with a TestablePairingEngine connected to the
  // same hub state via the same pointers. Tests that script individual phases use
  // this member; discover_and_pair_() internally uses the base-class member (both
  // share the same radio/registry/node_id via shared pointers/references).
  test::TestablePairingEngine pairing_engine_{
      &radio_,          node_id_,  system_key_,        &tuning_,
      exchange_engine_, registry_, pairing_telemetry_, recent_oneway_pairing_sighting_};
};

// --- Frame builders ---------------------------------------------------------
static std::array<uint8_t, DEVICE_METADATA_SIZE> encode_device_metadata(DeviceType type, uint8_t subtype) {
  return {static_cast<uint8_t>(static_cast<uint8_t>(type) >> DEVICE_TYPE_LOW_BITS_SHIFT),
          static_cast<uint8_t>(subtype | ((static_cast<uint8_t>(type) & ((1U << DEVICE_TYPE_LOW_BITS_SHIFT) - 1U))
                                          << DEVICE_TYPE_HIGH_BITS_SHIFT))};
}

static IoFrame build_discovery_response(const uint8_t src[3], const uint8_t dst[3], DeviceType type, uint8_t subtype) {
  IoFrame f{};
  init_frame(f, true, true, true, false);
  set_dst(f, dst);
  set_src(f, src);
  auto payload = encode_device_metadata(type, subtype);
  set_cmd(f, CMD_DISCOVER_RESP, payload.data(), payload.size());
  return f;
}

static IoFrame build_key_challenge(const uint8_t src[3], const uint8_t dst[3], const uint8_t challenge[6]) {
  IoFrame f{};
  init_frame(f, true, false, false, false);
  set_dst(f, dst);
  set_src(f, src);
  set_cmd(f, CMD_CHALLENGE_REQ, challenge, 6);
  return f;
}

}  // anonymous namespace

// ============================================================================
// wait_for_discovery_response tests
// ============================================================================

TEST(PairingHelpers, WaitForDiscoveryResponse_Success) {
  TestableComponent comp;
  comp.initialized_ = true;
  MockRadio radio;
  comp.radio_ = &radio;
  memcpy(comp.node_id_, test::OWN_ID, NODE_ID_SIZE);

  IoFrame resp = build_discovery_response(test::DST_ID, comp.node_id_, DeviceType::ROLLER_SHUTTER, 0x01);
  uint8_t raw[64];
  uint8_t raw_len = serialize(resp, raw, sizeof(raw));
  RadioRxPacket pkt{};
  pkt.len = raw_len;
  memcpy(pkt.data, raw, raw_len);
  pkt.freq_hz = FREQ_CH2;
  radio.queue_rx(pkt);

  RadioRxPacket out_pkt{};
  IoFrame out_frame{};
  auto result =
      comp.pairing_engine_.wait_for_discovery_response_(PAIRING_DISCOVERY_RESPONSE_TIMEOUT_MS, out_pkt, out_frame);

  // Expect: valid discovery response yields ACCEPT disposition and populates outputs
  EXPECT_EQ(result, decisions::PairingDiscoveryDisposition::ACCEPT)
      << "valid discovery frame should produce ACCEPT disposition";
  EXPECT_EQ(out_pkt.len, raw_len) << "output packet length should match input raw length";
  EXPECT_EQ(memcmp(out_pkt.data, raw, raw_len), 0) << "output packet data should match input raw bytes";
  EXPECT_EQ(out_frame.cmd, CMD_DISCOVER_RESP) << "parsed frame command should be CMD_DISCOVER_RESP";
  EXPECT_EQ(out_frame.data_len, DEVICE_METADATA_SIZE)
      << "discovery response data length should be 2 bytes (packed type+subtype)";
}

TEST(PairingHelpers, WaitForDiscoveryResponse_TimeoutNoTraffic) {
  TestableComponent comp;
  comp.initialized_ = true;
  MockRadio radio;
  comp.radio_ = &radio;
  memcpy(comp.node_id_, test::OWN_ID, NODE_ID_SIZE);

  RadioRxPacket out_pkt{};
  IoFrame out_frame{};
  auto result =
      comp.pairing_engine_.wait_for_discovery_response_(PAIRING_DISCOVERY_RESPONSE_TIMEOUT_MS, out_pkt, out_frame);

  // Expect: no packets seen → NO_RESPONSE disposition
  EXPECT_EQ(result, decisions::PairingDiscoveryDisposition::NO_RESPONSE)
      << "timeout with no radio traffic should yield NO_RESPONSE";
}

TEST(PairingHelpers, WaitForDiscoveryResponse_SkipsRequestChannelByDefault) {
  TestableComponent comp;
  comp.initialized_ = true;
  MockRadio radio;
  comp.radio_ = &radio;
  memcpy(comp.node_id_, test::OWN_ID, NODE_ID_SIZE);

  // Nothing ever arrives, so the wait spends the whole window hopping.
  RadioRxPacket out_pkt{};
  IoFrame out_frame{};
  comp.pairing_engine_.wait_for_discovery_response_(PAIRING_DISCOVERY_RESPONSE_TIMEOUT_MS, out_pkt, out_frame);

  const auto &hops = radio.freq_history();
  ASSERT_FALSE(hops.empty()) << "a rotating listen must retune at least once";
  EXPECT_EQ(std::count(hops.begin(), hops.end(), FREQ_CH2), 0)
      << "the default skips the request channel: a broadcast's replies land there about 1 in 149 times";
}

TEST(PairingHelpers, WaitForDiscoveryResponse_ListenChannelsAllCoversRequestChannel) {
  TestableComponent comp;
  comp.initialized_ = true;
  MockRadio radio;
  comp.radio_ = &radio;
  memcpy(comp.node_id_, test::OWN_ID, NODE_ID_SIZE);
  comp.tuning_.pairing_discovery_listen_channels = DiscoveryListenChannels::ALL;

  RadioRxPacket out_pkt{};
  IoFrame out_frame{};
  comp.pairing_engine_.wait_for_discovery_response_(PAIRING_DISCOVERY_RESPONSE_TIMEOUT_MS, out_pkt, out_frame);

  const auto &hops = radio.freq_history();
  EXPECT_GT(std::count(hops.begin(), hops.end(), FREQ_CH2), 0)
      << "`all` exists to cover the one channel the default never listens on";
}

TEST(PairingHelpers, WaitForDiscoveryResponse_InvalidFramesIgnoredThenAccept) {
  TestableComponent comp;
  comp.initialized_ = true;
  MockRadio radio;
  comp.radio_ = &radio;
  memcpy(comp.node_id_, test::OWN_ID, NODE_ID_SIZE);

  // Build a frame that's not a discovery response (wrong command)
  IoFrame wrong_cmd{};
  init_frame(wrong_cmd, true, true, true, false);
  set_dst(wrong_cmd, comp.node_id_);
  set_src(wrong_cmd, test::DST_ID);
  set_cmd(wrong_cmd, CMD_PRIVATE_RESP, nullptr, 0);
  uint8_t raw1[64];
  uint8_t len1 = serialize(wrong_cmd, raw1, sizeof(raw1));
  RadioRxPacket pkt1{};
  pkt1.len = len1;
  memcpy(pkt1.data, raw1, len1);
  radio.queue_rx(pkt1);

  // Valid discovery response
  IoFrame valid = build_discovery_response(test::DST_ID, comp.node_id_, DeviceType::ROLLER_SHUTTER, 0x02);
  uint8_t raw2[64];
  uint8_t len2 = serialize(valid, raw2, sizeof(raw2));
  RadioRxPacket pkt2{};
  pkt2.len = len2;
  memcpy(pkt2.data, raw2, len2);
  radio.queue_rx(pkt2);

  RadioRxPacket out_pkt{};
  IoFrame out_frame{};
  auto result =
      comp.pairing_engine_.wait_for_discovery_response_(PAIRING_DISCOVERY_RESPONSE_TIMEOUT_MS, out_pkt, out_frame);

  // Expect: invalid frames ignored; first valid discovery response yields ACCEPT
  EXPECT_EQ(result, decisions::PairingDiscoveryDisposition::ACCEPT)
      << "after invalid frames, first valid discovery response should be accepted";
  EXPECT_EQ(decode_packed_device_subtype(out_frame.data[1]), 0x02u)
      << "subtype from valid frame should be preserved in parsed output";
}

TEST(PairingHelpers, WaitForDiscoveryResponse_AllInvalidReturnsInvalid) {
  TestableComponent comp;
  comp.initialized_ = true;
  MockRadio radio;
  comp.radio_ = &radio;
  memcpy(comp.node_id_, test::OWN_ID, NODE_ID_SIZE);

  // Send two invalid frames (wrong command)
  IoFrame wrong1{};
  init_frame(wrong1, true, true, true, false);
  set_dst(wrong1, comp.node_id_);
  set_src(wrong1, test::DST_ID);
  set_cmd(wrong1, CMD_PRIVATE_RESP, nullptr, 0);
  uint8_t raw1[64];
  uint8_t len1 = serialize(wrong1, raw1, sizeof(raw1));
  RadioRxPacket pkt1{};
  pkt1.len = len1;
  memcpy(pkt1.data, raw1, len1);
  radio.queue_rx(pkt1);

  IoFrame wrong2{};
  init_frame(wrong2, true, true, true, false);
  set_dst(wrong2, comp.node_id_);
  set_src(wrong2, test::DST_ID);
  set_cmd(wrong2, CMD_STATUS_UPDATE, nullptr, 0);
  uint8_t raw2[64];
  uint8_t len2 = serialize(wrong2, raw2, sizeof(raw2));
  RadioRxPacket pkt2{};
  pkt2.len = len2;
  memcpy(pkt2.data, raw2, len2);
  radio.queue_rx(pkt2);

  RadioRxPacket out_pkt{};
  IoFrame out_frame{};
  auto result =
      comp.pairing_engine_.wait_for_discovery_response_(PAIRING_DISCOVERY_RESPONSE_TIMEOUT_MS, out_pkt, out_frame);

  // Expect: traffic seen but no valid discovery response → INVALID disposition
  EXPECT_EQ(result, decisions::PairingDiscoveryDisposition::INVALID)
      << "when traffic contains only non-discovery frames, INVALID should be returned";
}

TEST(PairingHelpers, WaitForKeyChallenge_Success) {
  TestableComponent comp;
  comp.initialized_ = true;
  MockRadio radio;
  comp.radio_ = &radio;
  memcpy(comp.node_id_, test::OWN_ID, NODE_ID_SIZE);

  uint8_t device_id[3] = {0x44, 0x55, 0x66};
  uint8_t challenge[6] = {0xAA, 0xBB, 0xCC, 0xDD, 0xEE, 0xFF};

  IoFrame chal = build_key_challenge(device_id, comp.node_id_, challenge);
  uint8_t raw[64];
  uint8_t raw_len = serialize(chal, raw, sizeof(raw));
  RadioRxPacket pkt{};
  pkt.len = raw_len;
  memcpy(pkt.data, raw, raw_len);
  pkt.freq_hz = FREQ_CH2;
  radio.queue_rx(pkt);

  RadioRxPacket out_pkt{};
  IoFrame out_frame{};
  bool ok =
      comp.pairing_engine_.wait_for_key_challenge_(PAIRING_KEY_CHALLENGE_TIMEOUT_MS, out_pkt, out_frame, device_id);

  // Expect: challenge frame accepted and parsed correctly
  EXPECT_TRUE(ok) << "valid key challenge from expected device should be accepted";
  EXPECT_EQ(out_frame.cmd, CMD_CHALLENGE_REQ) << "challenge command should be 0x3C";
  EXPECT_EQ(memcmp(out_frame.src, device_id, NODE_ID_SIZE), 0)
      << "challenge source node ID should match the device we are pairing";
  EXPECT_EQ(memcmp(out_frame.dst, comp.node_id_, NODE_ID_SIZE), 0)
      << "challenge destination should be the controller's node ID";
}

TEST(PairingHelpers, WaitForKeyChallenge_WrongDeviceIgnored) {
  TestableComponent comp;
  comp.initialized_ = true;
  MockRadio radio;
  comp.radio_ = &radio;
  memcpy(comp.node_id_, test::OWN_ID, NODE_ID_SIZE);

  uint8_t expected_device_id[3] = {0x44, 0x55, 0x66};
  uint8_t wrong_device_id[3] = {0x77, 0x88, 0x99};
  uint8_t challenge[6] = {1, 2, 3, 4, 5, 6};

  IoFrame chal = build_key_challenge(wrong_device_id, comp.node_id_, challenge);
  uint8_t raw[64];
  uint8_t raw_len = serialize(chal, raw, sizeof(raw));
  RadioRxPacket pkt{};
  pkt.len = raw_len;
  memcpy(pkt.data, raw, raw_len);
  radio.queue_rx(pkt);

  RadioRxPacket out_pkt{};
  IoFrame out_frame{};
  bool ok = comp.pairing_engine_.wait_for_key_challenge_(PAIRING_KEY_CHALLENGE_TIMEOUT_MS, out_pkt, out_frame,
                                                         expected_device_id);

  // Expect: frame from wrong device is ignored → failure return
  EXPECT_FALSE(ok) << "challenge from wrong node ID should be ignored and cause failure";
}

TEST(PairingHelpers, WaitForKeyChallenge_NonChallengeIgnored) {
  TestableComponent comp;
  comp.initialized_ = true;
  MockRadio radio;
  comp.radio_ = &radio;
  memcpy(comp.node_id_, test::OWN_ID, NODE_ID_SIZE);

  uint8_t device_id[3] = {0x44, 0x55, 0x66};

  // Non-challenge frame (status response)
  IoFrame resp{};
  init_frame(resp, true, false, true, false);
  set_dst(resp, comp.node_id_);
  set_src(resp, device_id);
  set_cmd(resp, CMD_PRIVATE_RESP, nullptr, 0);

  uint8_t raw[64];
  uint8_t raw_len = serialize(resp, raw, sizeof(raw));
  RadioRxPacket pkt{};
  pkt.len = raw_len;
  memcpy(pkt.data, raw, raw_len);
  radio.queue_rx(pkt);

  RadioRxPacket out_pkt{};
  IoFrame out_frame{};
  bool ok =
      comp.pairing_engine_.wait_for_key_challenge_(PAIRING_KEY_CHALLENGE_TIMEOUT_MS, out_pkt, out_frame, device_id);

  // Expect: non‑challenge command is ignored → failure return
  EXPECT_FALSE(ok) << "non‑challenge frame should be ignored during key‑challenge wait";
}

TEST(PairingHelpers, WaitForKeyChallengeStaysOnRequestChannel) {
  TestableComponent comp;
  comp.initialized_ = true;
  MockRadio radio;
  comp.radio_ = &radio;
  memcpy(comp.node_id_, test::OWN_ID, NODE_ID_SIZE);

  uint8_t device_id[3] = {0x44, 0x55, 0x66};

  // No challenge ever arrives — the wait runs the full window across several empty slices.
  RadioRxPacket out_pkt{};
  IoFrame out_frame{};
  bool ok =
      comp.pairing_engine_.wait_for_key_challenge_(PAIRING_KEY_CHALLENGE_TIMEOUT_MS, out_pkt, out_frame, device_id);

  EXPECT_FALSE(ok);
  EXPECT_TRUE(radio.freq_history().empty())
      << "key challenge wait must never retune: it is a unicast reply and always answers on the request channel";
}

// ============================================================================
// parse_device_from_discovery tests
// ============================================================================

TEST(PairingHelpers, ParseDeviceFromDiscovery_SetsBasicFields) {
  TestableComponent comp;
  IoDevice device{};
  std::string device_id;

  uint8_t node_id[3] = {0x11, 0x22, 0x33};
  IoFrame frame{};
  init_frame(frame, true, true, true, false);
  set_src(frame, node_id);
  set_dst(frame, test::DST_ID);
  auto payload = encode_device_metadata(DeviceType::ROLLER_SHUTTER, 0);
  set_cmd(frame, CMD_DISCOVER_RESP, payload.data(), payload.size());

  PairingEngine::parse_device_from_discovery(frame, device, device_id);

  // Verify device metadata populated from discovery payload
  EXPECT_EQ(memcmp(device.node_id, node_id, 3), 0) << "node ID should match source address";
  EXPECT_EQ(device.type, DeviceType::ROLLER_SHUTTER) << "type should decode to ROLLER_SHUTTER (0x02)";
  EXPECT_EQ(device.subtype, 0u) << "subtype should be zero as encoded";
  EXPECT_EQ(device.position, UNKNOWN_POSITION) << "position should start as UNKNOWN_POSITION";
  EXPECT_EQ(device.target, UNKNOWN_POSITION) << "target should start as UNKNOWN_POSITION";
  EXPECT_TRUE(device.is_stopped) << "device should be marked stopped initially";
  EXPECT_EQ(device_id, "112233") << "device ID string should be hex representation of node ID";
}

TEST(PairingHelpers, ParseDeviceFromDiscovery_InvertedKindIsResolvedFromTheType) {
  TestableComponent comp;
  IoDevice device{};
  std::string device_id;

  uint8_t node_id[3] = {0xAA, 0xBB, 0xCC};
  IoFrame frame{};
  init_frame(frame, true, true, true, false);
  set_src(frame, node_id);
  set_dst(frame, test::DST_ID);
  auto payload = encode_device_metadata(DeviceType::HORIZONTAL_AWNING, 5);
  set_cmd(frame, CMD_DISCOVER_RESP, payload.data(), payload.size());

  PairingEngine::parse_device_from_discovery(frame, device, device_id);

  // The decoder reports type and subtype; the registry resolves the rest when it stores the record.
  EXPECT_EQ(device.type, DeviceType::HORIZONTAL_AWNING) << "type should decode to HORIZONTAL_AWNING (0x10)";
  EXPECT_EQ(device.subtype, 5u) << "subtype should be 5 as encoded";
  EXPECT_FALSE(device.inverted) << "inversion is not the decoder's decision";
  resolve_device_features(device);
  EXPECT_TRUE(device.inverted) << "HORIZONTAL_AWNING should be inverted by default";
  EXPECT_EQ(device_id, "AABBCC") << "device ID string should match node ID hex";
}

TEST(PairingHelpers, ParseDeviceFromDiscovery_ShortPayloadFallsBackToUnknown) {
  TestableComponent comp;
  IoDevice device{};
  std::string device_id;

  uint8_t node_id[3] = {0x11, 0x22, 0x33};
  IoFrame frame{};
  init_frame(frame, true, true, true, false);
  set_src(frame, node_id);
  set_dst(frame, test::DST_ID);
  // Payload length < 2: won't set type/subtype
  uint8_t payload[1] = {0x00};
  set_cmd(frame, CMD_DISCOVER_RESP, payload, 1);

  PairingEngine::parse_device_from_discovery(frame, device, device_id);

  // Short payload → type stays UNKNOWN, other fields default
  EXPECT_EQ(device.type, DeviceType::UNKNOWN) << "insufficient payload should leave type as UNKNOWN";
  EXPECT_EQ(device.subtype, 0u) << "subtype should be zero when payload insufficient";
  EXPECT_EQ(device_id, "112233") << "node ID string should still be extracted from source address";
}

TEST(PairingHelpers, ParseDeviceFromDiscovery_ReturnsLowPowerClassFromFlagsByte) {
  TestableComponent comp;
  IoDevice device{};
  std::string device_id;

  uint8_t node_id[3] = {0x11, 0x22, 0x33};
  IoFrame frame{};
  init_frame(frame, true, true, true, false);
  set_src(frame, node_id);
  set_dst(frame, test::DST_ID);
  // Full DISCOVERY_RESP_FULL_SIZE payload: metadata[0..1], backbone[2..4], manufacturer[5],
  // Multi Information Byte at DISCOVERY_RESP_FLAGS_OFFSET (6), timestamp[7..8]. Flags bit 0 set
  // → power_save == POWER_SAVE_LOW_POWER.
  uint8_t payload[DISCOVERY_RESP_FULL_SIZE] = {0x02, 0x00, 0x00, 0x00, 0x00, 0x02, 0x01, 0x00, 0x00};
  set_cmd(frame, CMD_DISCOVER_RESP, payload, sizeof(payload));

  const DiscoveryResponseInfo info = PairingEngine::parse_device_from_discovery(frame, device, device_id);

  EXPECT_TRUE(info.has_extended) << "a DISCOVERY_RESP_FULL_SIZE payload carries the Multi Information Byte";
  EXPECT_EQ(discovery_power_save_mode(info.flags), POWER_SAVE_LOW_POWER)
      << "the returned info must expose the self-reported low-power class; it feeds "
         "PairingContext::discovery_low_power and the pre-filled snippet";
}

TEST(PairingHelpers, ParseDeviceFromDiscovery_ReturnsAlwaysAliveWhenFlagsByteClear) {
  TestableComponent comp;
  IoDevice device{};
  std::string device_id;

  uint8_t node_id[3] = {0x11, 0x22, 0x33};
  IoFrame frame{};
  init_frame(frame, true, true, true, false);
  set_src(frame, node_id);
  set_dst(frame, test::DST_ID);
  uint8_t payload[DISCOVERY_RESP_FULL_SIZE] = {0x02, 0x00, 0x00, 0x00, 0x00, 0x02, 0x00, 0x00, 0x00};
  set_cmd(frame, CMD_DISCOVER_RESP, payload, sizeof(payload));

  const DiscoveryResponseInfo info = PairingEngine::parse_device_from_discovery(frame, device, device_id);

  EXPECT_TRUE(info.has_extended);
  EXPECT_EQ(discovery_power_save_mode(info.flags), POWER_SAVE_ALWAYS_ALIVE)
      << "a clear power-save field must stay always-alive so no low_power line is pre-filled";
}

// ============================================================================
// build_device_yaml_snippet tests
// ============================================================================

TEST(PairingHelpers, BuildDeviceYamlSnippet_IncompleteMetadata_ContainsDeviceIdAndName) {
  const std::string snippet = build_device_yaml_snippet(DeviceType::UNKNOWN, 0, "38B4A1", /*metadata_complete=*/false,
                                                        /*low_power=*/false);

  EXPECT_NE(snippet.find("io_device_id: \"38B4A1\""), std::string::npos)
      << "the one thing the user can't guess (the device ID) must be present verbatim";
  EXPECT_NE(snippet.find("name: \"My Device\""), std::string::npos)
      << "snippet should still include the standard name placeholder";
  EXPECT_NE(snippet.find("platform: home_io_control"), std::string::npos);
}

TEST(PairingHelpers, BuildDeviceYamlSnippet_IncompleteMetadata_DoesNotGuessAPlatform) {
  const std::string snippet = build_device_yaml_snippet(DeviceType::UNKNOWN, 0, "38B4A1", /*metadata_complete=*/false,
                                                        /*low_power=*/false);

  // A wrong guess (e.g. defaulting to "cover") would be worse than no guess: the user might
  // paste it under the wrong platform's schema without noticing. Only the placeholder token
  // should appear, not a real platform key at the top level.
  EXPECT_NE(snippet.find("<cover|light|switch|lock>:"), std::string::npos)
      << "platform must be left as an explicit placeholder, never guessed";
}

TEST(PairingHelpers, BuildDeviceYamlSnippet_IncompleteMetadata_DoesNotEmitUncommentedDeviceType) {
  const std::string snippet = build_device_yaml_snippet(DeviceType::UNKNOWN, 0, "38B4A1", /*metadata_complete=*/false,
                                                        /*low_power=*/false);

  EXPECT_EQ(snippet.find("\n    io_device_type:"), std::string::npos)
      << "io_device_type is unknown here and must stay commented out, never a bare guessed line";
  EXPECT_NE(snippet.find("# io_device_type:"), std::string::npos)
      << "the commented-out io_device_type line should still explain why it's missing";
}

TEST(PairingHelpers, BuildDeviceYamlSnippet_IncompleteMetadata_DifferentDeviceIdsProduceDifferentSnippets) {
  const std::string snippet_a = build_device_yaml_snippet(DeviceType::UNKNOWN, 0, "112233", /*metadata_complete=*/false,
                                                          /*low_power=*/false);
  const std::string snippet_b = build_device_yaml_snippet(DeviceType::UNKNOWN, 0, "AABBCC", /*metadata_complete=*/false,
                                                          /*low_power=*/false);

  EXPECT_NE(snippet_a, snippet_b);
  EXPECT_NE(snippet_a.find("112233"), std::string::npos);
  EXPECT_NE(snippet_b.find("AABBCC"), std::string::npos);
}

TEST(PairingHelpers, BuildDeviceYamlSnippet_CompleteMetadataInvertedCover) {
  // HORIZONTAL_AWNING is a cover type; inverted=true should emit invert_position.
  const std::string snippet = build_device_yaml_snippet(DeviceType::HORIZONTAL_AWNING, 5, "30E1F2",
                                                        /*metadata_complete=*/true, /*low_power=*/false);

  EXPECT_NE(snippet.find("  cover:\n"), std::string::npos) << "cover-class device should name the cover platform";
  EXPECT_NE(snippet.find("io_device_id: \"30E1F2\""), std::string::npos);
  EXPECT_NE(snippet.find("io_device_type: \"horizontal_awning\""), std::string::npos);
  EXPECT_NE(snippet.find("io_subtype: 5"), std::string::npos);
  EXPECT_NE(snippet.find("invert_position: true"), std::string::npos)
      << "inverted cover should emit invert_position: true";
}

TEST(PairingHelpers, BuildDeviceYamlSnippet_CompleteMetadataNonInvertedLight) {
  const std::string snippet = build_device_yaml_snippet(DeviceType::LIGHT, 0, "415CE4", /*metadata_complete=*/true,
                                                        /*low_power=*/false);

  EXPECT_NE(snippet.find("  light:\n"), std::string::npos) << "light-class device should name the light platform";
  EXPECT_NE(snippet.find("io_device_id: \"415CE4\""), std::string::npos);
  EXPECT_NE(snippet.find("io_device_type: \"light\""), std::string::npos);
  EXPECT_NE(snippet.find("io_subtype: 0"), std::string::npos);
  EXPECT_EQ(snippet.find("invert_position"), std::string::npos) << "non-inverted device must not emit invert_position";
}

TEST(PairingHelpers, BuildDeviceYamlSnippet_CompleteMetadataNoPlatformReturnsEmpty) {
  // The Atlantic heat pump (22/1) is a named row the table marks as not driven by any platform.
  const std::string snippet = build_device_yaml_snippet(DeviceType::HEAT_PUMP, 1, "AABBCC",
                                                        /*metadata_complete=*/true, /*low_power=*/false);

  EXPECT_TRUE(snippet.empty()) << "a type with no known ESPHome platform must yield an empty snippet";
}

TEST(PairingHelpers, BuildDeviceYamlSnippet_CompleteMetadataLock) {
  // LOCK maps to DeviceCapabilityClass::LOCK, which has a dedicated ESPHome platform
  // (components/home_io_control/platform_lock.{h,cpp}).
  const std::string snippet = build_device_yaml_snippet(DeviceType::LOCK, 0, "AABBCC", /*metadata_complete=*/true,
                                                        /*low_power=*/false);

  EXPECT_NE(snippet.find("  lock:\n"), std::string::npos) << "lock-class device should name the lock platform";
  EXPECT_NE(snippet.find("io_device_id: \"AABBCC\""), std::string::npos);
  EXPECT_NE(snippet.find("io_device_type: \"lock\""), std::string::npos);
  EXPECT_NE(snippet.find("io_subtype: 0"), std::string::npos);
  EXPECT_EQ(snippet.find("invert_position"), std::string::npos) << "lock must not emit invert_position";
}

TEST(PairingHelpers, BuildDeviceYamlSnippet_LowPowerEmitsLowPowerLine) {
  const std::string snippet =
      build_device_yaml_snippet(DeviceType::LIGHT, 0, "415CE4", /*metadata_complete=*/true, /*low_power=*/true);
  EXPECT_NE(snippet.find("\n    low_power: true\n"), std::string::npos)
      << "a device that reported POWER_SAVE_LOW_POWER must get a paste-ready low_power line";
}

TEST(PairingHelpers, BuildDeviceYamlSnippet_NotLowPowerOmitsLowPowerLine) {
  const std::string snippet =
      build_device_yaml_snippet(DeviceType::LIGHT, 0, "415CE4", /*metadata_complete=*/true, /*low_power=*/false);
  EXPECT_EQ(snippet.find("low_power"), std::string::npos)
      << "low_power's absence is a valid config — no line, no 'unknown' comment";
}

TEST(PairingHelpers, BuildDeviceYamlSnippet_LowPowerCoverAlsoGetsTheBatteryLine) {
  const std::string snippet = build_device_yaml_snippet(DeviceType::VERTICAL_INTERIOR_BLIND, 0, "47E4F1",
                                                        /*metadata_complete=*/true, /*low_power=*/true);
  EXPECT_NE(snippet.find("  cover:\n"), std::string::npos);
  EXPECT_NE(snippet.find("\n    low_power: true\n    battery: true\n"), std::string::npos)
      << "a battery or solar cover shows its battery level without the user adding the key by hand";
}

TEST(PairingHelpers, BuildDeviceYamlSnippet_BatteryLineOnlyForALowPowerCover) {
  EXPECT_EQ(build_device_yaml_snippet(DeviceType::ROLLER_SHUTTER, 0, "38B4A1", /*metadata_complete=*/true,
                                      /*low_power=*/false)
                .find("battery"),
            std::string::npos)
      << "a mains cover gets no battery line";
  EXPECT_EQ(build_device_yaml_snippet(DeviceType::LIGHT, 0, "415CE4", /*metadata_complete=*/true, /*low_power=*/true)
                .find("battery"),
            std::string::npos)
      << "battery is a cover-only key: a light's snippet must still validate";
  EXPECT_EQ(build_device_yaml_snippet(DeviceType::UNKNOWN, 0, "38B4A1", /*metadata_complete=*/false,
                                      /*low_power=*/true)
                .find("battery"),
            std::string::npos)
      << "the placeholder shape may become any platform, so it carries no cover-only key";
}

TEST(PairingHelpers, BuildDeviceYamlSnippet_LowPowerLineAppearsEvenWithoutMetadata) {
  const std::string snippet =
      build_device_yaml_snippet(DeviceType::UNKNOWN, 0, "38B4A1", /*metadata_complete=*/false, /*low_power=*/true);
  EXPECT_NE(snippet.find("<cover|light|switch|lock>:"), std::string::npos) << "still the placeholder-platform shape";
  EXPECT_NE(snippet.find("\n    low_power: true\n"), std::string::npos)
      << "a low-power device that withheld its type is exactly the case a user most needs told";
}

// ============================================================================
// Frequency hopping and preamble/sync gating tests
// ============================================================================

namespace {

/// MockRadio variant that simulates preamble/sync detection. Hop counting is MockRadio's own
/// freq_history().size() — no separate counter needed since Step 0 gave every MockRadio that for
/// free.
class SignalDetectRadio : public MockRadio {
 public:
  bool is_sync_detected() override { return sync_detected_; }
  bool is_preamble_detected() override { return preamble_detected_; }

  void set_sync_detected(bool v) { sync_detected_ = v; }
  void set_preamble_detected(bool v) { preamble_detected_ = v; }

 private:
  bool sync_detected_{false};
  bool preamble_detected_{false};
};

}  // anonymous namespace

TEST(PairingHelpers, WaitForDiscoveryResponse_NoHopWhenPreambleDetected) {
  TestableComponent comp;
  comp.initialized_ = true;
  SignalDetectRadio radio;
  comp.radio_ = &radio;
  memcpy(comp.node_id_, test::OWN_ID, NODE_ID_SIZE);

  // Simulate preamble detected — radio should not hop *within the loop*
  radio.set_preamble_detected(true);

  RadioRxPacket out_pkt{};
  IoFrame out_frame{};
  auto result = comp.pairing_engine_.wait_for_discovery_response_(150, out_pkt, out_frame);

  EXPECT_EQ(result, decisions::PairingDiscoveryDisposition::NO_RESPONSE);
  // ROTATE_SKIPPING_REQUEST retunes once, unconditionally, before the first dwell (away from the
  // request channel FREQ_CH2) — that one hop happens regardless of the preamble guard, which only
  // suppresses hops *inside* the loop. FREQ_CH3 is the correct target: MockRadio starts at CH2,
  // and hop_frequency()'s rotation goes CH2->CH3->CH1->CH2 skipping whichever is `request_freq`.
  EXPECT_EQ(radio.freq_history(), std::vector<uint32_t>{FREQ_CH3})
      << "should hop exactly once (the mandatory pre-loop skip away from the request channel), "
         "then never again while preamble is detected";
}

TEST(PairingHelpers, WaitForDiscoveryResponse_NoHopWhenSyncDetected) {
  TestableComponent comp;
  comp.initialized_ = true;
  SignalDetectRadio radio;
  comp.radio_ = &radio;
  memcpy(comp.node_id_, test::OWN_ID, NODE_ID_SIZE);

  // Simulate sync word detected — radio should not hop *within the loop*
  radio.set_sync_detected(true);

  RadioRxPacket out_pkt{};
  IoFrame out_frame{};
  auto result = comp.pairing_engine_.wait_for_discovery_response_(150, out_pkt, out_frame);

  EXPECT_EQ(result, decisions::PairingDiscoveryDisposition::NO_RESPONSE);
  // Same mandatory pre-loop skip-hop as the preamble case above — see its comment for why.
  EXPECT_EQ(radio.freq_history(), std::vector<uint32_t>{FREQ_CH3})
      << "should hop exactly once (the mandatory pre-loop skip away from the request channel), "
         "then never again while sync is detected";
}

TEST(PairingHelpers, WaitForDiscoveryResponseSkipsRequestChannel) {
  TestableComponent comp;
  comp.initialized_ = true;
  MockRadio radio;
  comp.radio_ = &radio;
  memcpy(comp.node_id_, test::OWN_ID, NODE_ID_SIZE);

  // No packets queued → hops every slice (SX1276_DISCOVERY_HOP_SLICE_MS = 5 ms) for the whole
  // 150 ms window. Discovery's request always goes out on FREQ_CH2 (run_discovery_phase_()), and a
  // broadcast reply almost never lands back on the requesting channel, so this rotates over the
  // other two channels only.
  RadioRxPacket out_pkt{};
  IoFrame out_frame{};
  auto result = comp.pairing_engine_.wait_for_discovery_response_(150, out_pkt, out_frame);

  EXPECT_EQ(result, decisions::PairingDiscoveryDisposition::NO_RESPONSE);
  const auto &history = radio.freq_history();
  EXPECT_NE(std::find(history.begin(), history.end(), FREQ_CH1), history.end());
  EXPECT_NE(std::find(history.begin(), history.end(), FREQ_CH3), history.end());
  EXPECT_EQ(std::find(history.begin(), history.end(), FREQ_CH2), history.end())
      << "must not dwell on the request channel — a broadcast reply almost never lands there";
}

// A preamble/sync detection responds by extending the current dwell a short, fixed amount
// (PREAMBLE_LINGER_DWELL_MS = 15 ms) rather than by taking another full per-channel hop-slice
// dwell. The extension is fixed while the hop slice is per-chip and tunable, so modeling
// "preamble detected" as "skip the hop, take another full dwell" produces a different,
// chip-dependent sequence instead of the intended one. wait_timeouts() below verifies the actual
// sequence: it must alternate hop-slice, 15, hop-slice, 15, … and never repeat the same value
// twice in a row.
TEST(PairingHelpers, WaitForDiscoveryResponse_PreambleLingerUsesShortExtensionDwell) {
  TestableComponent comp;
  comp.initialized_ = true;
  SignalDetectRadio radio;  // preamble asserted throughout; nothing is ever received
  radio.set_preamble_detected(true);
  comp.radio_ = &radio;
  memcpy(comp.node_id_, test::OWN_ID, NODE_ID_SIZE);

  RadioRxPacket out_pkt{};
  IoFrame out_frame{};
  auto result = comp.pairing_engine_.wait_for_discovery_response_(150, out_pkt, out_frame);

  EXPECT_EQ(result, decisions::PairingDiscoveryDisposition::NO_RESPONSE);
  // Same mandatory pre-loop skip-hop as the two tests above; the preamble guard suppresses every
  // hop *after* that one for the whole window.
  EXPECT_EQ(radio.freq_history(), std::vector<uint32_t>{FREQ_CH3})
      << "the preamble guard must suppress every hop after the mandatory pre-loop skip";

  // Walk pairs of (hop-slice, extension) timeouts as long as both come through unclamped. Near
  // the very end of the window std::min() against the shrinking remaining time clamps the last
  // one or two entries to less than their canonical value — that is the window closing, not a
  // different alternation, so it ends the walk without failing the test.
  const auto &timeouts = radio.wait_timeouts();
  size_t canonical_pairs = 0;
  for (size_t i = 0; i + 1 < timeouts.size(); i += 2) {
    if (timeouts[i] != SX1276_DISCOVERY_HOP_SLICE_MS || timeouts[i + 1] != 15u)
      break;
    canonical_pairs++;
  }
  EXPECT_GE(canonical_pairs, 4u) << "need several unclamped hop-slice/extension pairs — alternating "
                                 << SX1276_DISCOVERY_HOP_SLICE_MS << ", 15, " << SX1276_DISCOVERY_HOP_SLICE_MS
                                 << ", 15, … — to prove this is the short extension wait and not a repeat "
                                 << "of the same dwell";
}

// ============================================================================
// Discovery retry tests
// ============================================================================

TEST(PairingHelpers, RunDiscoveryPhase_RetriesOnNoResponse) {
  TestableComponent comp;
  comp.initialized_ = true;
  MockRadio radio;
  comp.radio_ = &radio;
  memcpy(comp.node_id_, test::OWN_ID, NODE_ID_SIZE);

  // No packets queued — all attempts will fail
  pairing::PairingContext context;
  auto result = comp.pairing_engine_.run_discovery_phase_(context);

  EXPECT_NE(result, decisions::PairingDiscoveryDisposition::ACCEPT);
  // Should have sent one discovery TX per attempt (3 attempts)
  EXPECT_EQ(radio.get_send_count(), PAIRING_DISCOVERY_MAX_ATTEMPTS)
      << "should transmit discovery frame once per retry attempt";
}

namespace {

/// The channels one failed discovery phase sent its requests on and listened on for the replies.
struct DiscoveryChannels {
  std::vector<uint32_t> sent;
  std::vector<uint32_t> listened;
};

/// @param wifi_on_second_band_ch2 Run on test_bands::second_band() with the hub's Wi-Fi on its CH2, so the
///        band's set leaves a request CH1 and CH3 only.
DiscoveryChannels run_failed_discovery(DiscoverySendChannels send_channels, bool wifi_on_second_band_ch2 = false) {
  TestableComponent comp;
  comp.initialized_ = true;
  MockRadio radio;
  comp.radio_ = &radio;
  memcpy(comp.node_id_, test::OWN_ID, NODE_ID_SIZE);
  comp.tuning_.pairing_discovery_send_channels = send_channels;
  if (wifi_on_second_band_ch2) {
    radio.set_band(test_bands::second_band());
    comp.exchange_engine_.set_avoid_frequency_provider([]() -> uint32_t { return test_bands::SECOND_BAND_CH2_HZ; });
  }
  pairing::PairingContext context;
  comp.pairing_engine_.run_discovery_phase_(context);
  DiscoveryChannels channels;
  for (const RadioTxConfig &config : radio.get_tx_configs())
    channels.sent.push_back(config.freq_hz);
  channels.listened = radio.freq_history();
  return channels;
}

}  // namespace

TEST(PairingHelpers, RunDiscoveryPhase_SendsEveryAttemptOnCh2ByDefault) {
  const DiscoveryChannels channels = run_failed_discovery(DiscoverySendChannels::REQUEST);
  EXPECT_EQ(channels.sent, (std::vector<uint32_t>{FREQ_CH2, FREQ_CH2, FREQ_CH2}));
  ASSERT_FALSE(channels.listened.empty());
  EXPECT_EQ(std::count(channels.listened.begin(), channels.listened.end(), FREQ_CH2), 0)
      << "every reply wait skips CH2, the channel of every request";
}

TEST(PairingHelpers, RunDiscoveryPhase_SendChannelsAllSendsTheAttemptsOnCh2Ch1Ch3) {
  const DiscoveryChannels channels = run_failed_discovery(DiscoverySendChannels::ALL);
  EXPECT_EQ(channels.sent, (std::vector<uint32_t>{FREQ_CH2, FREQ_CH1, FREQ_CH3}));
  EXPECT_GT(std::count(channels.listened.begin(), channels.listened.end(), FREQ_CH2), 0)
      << "the waits after the CH1 and CH3 requests listen on CH2: each skips its own attempt's channel";
}

TEST(PairingHelpers, RunDiscoveryPhase_NeverSendsOnTheChannelTheBandsSetExcludesNearTheWifi) {
  EXPECT_EQ(run_failed_discovery(DiscoverySendChannels::REQUEST, true).sent,
            (std::vector<uint32_t>{FREQ_CH1, FREQ_CH1, FREQ_CH1}))
      << "the default takes the first allowed channel when CH2 is excluded";
  EXPECT_EQ(run_failed_discovery(DiscoverySendChannels::ALL, true).sent,
            (std::vector<uint32_t>{FREQ_CH1, FREQ_CH3, FREQ_CH1}))
      << "the rotation skips the excluded CH2";
}

TEST(PairingHelpers, RunDiscoveryPhase_TheReplyWaitSkipsTheChannelOfItsOwnAttempt) {
  TestableComponent comp;
  comp.initialized_ = true;
  MockRadio radio;
  comp.radio_ = &radio;
  memcpy(comp.node_id_, test::OWN_ID, NODE_ID_SIZE);
  RadioRxPacket out_pkt{};
  IoFrame out_frame{};

  comp.pairing_engine_.wait_for_discovery_response_(PAIRING_DISCOVERY_RESPONSE_TIMEOUT_MS, out_pkt, out_frame,
                                                    FREQ_CH1);

  const auto &hops = radio.freq_history();
  ASSERT_FALSE(hops.empty());
  EXPECT_EQ(std::count(hops.begin(), hops.end(), FREQ_CH1), 0) << "a request sent on CH1 is not listened for on CH1";
  EXPECT_GT(std::count(hops.begin(), hops.end(), FREQ_CH2), 0) << "CH2 is an ordinary listen channel then";
}

TEST(PairingHelpers, RunDiscoveryPhase_SucceedsOnFirstAttempt) {
  TestableComponent comp;
  comp.initialized_ = true;
  MockRadio radio;
  comp.radio_ = &radio;
  memcpy(comp.node_id_, test::OWN_ID, NODE_ID_SIZE);

  // Queue a valid discovery response that will be found after the TX
  IoFrame resp = build_discovery_response(test::DST_ID, comp.node_id_, DeviceType::ROLLER_SHUTTER, 0x01);
  uint8_t raw[64];
  uint8_t raw_len = serialize(resp, raw, sizeof(raw));
  RadioRxPacket pkt{};
  pkt.len = raw_len;
  memcpy(pkt.data, raw, raw_len);
  radio.queue_rx(pkt);

  pairing::PairingContext context;
  auto result = comp.pairing_engine_.run_discovery_phase_(context);

  EXPECT_EQ(result, decisions::PairingDiscoveryDisposition::ACCEPT);
  EXPECT_EQ(radio.get_send_count(), 1) << "should stop after first successful discovery";
  EXPECT_EQ(context.device_id, node_id_to_string(test::DST_ID));
}

// ============================================================================
// Queue priority tests
// ============================================================================

TEST(PairingHelpers, QueueDiscoverAndPair_FlushesStatusPolls) {
  TestableComponent comp;
  comp.initialized_ = true;
  MockRadio radio;
  comp.radio_ = &radio;

  // Pre-fill queue with status and name requests
  comp.op_queue_.enqueue_request_status("AABBCC");
  comp.op_queue_.enqueue_request_name("DDEEFF");
  comp.op_queue_.enqueue_set_position("112233", 50);

  comp.queue_discover_and_pair();

  // Status and name polls should be flushed, position command kept
  EXPECT_EQ(comp.op_queue_.size(), 2u) << "status/name polls should be removed, position + discovery remain";
  EXPECT_EQ(comp.op_queue_.front().type, PendingOperationType::DISCOVER_AND_PAIR)
      << "discovery should be at the front of the queue";
  EXPECT_EQ(comp.op_queue_.back().type, PendingOperationType::SET_POSITION) << "position command should be preserved";
}

TEST(PairingHelpers, QueueDiscoverAndPair_NoDuplicates) {
  TestableComponent comp;
  comp.initialized_ = true;
  MockRadio radio;
  comp.radio_ = &radio;

  comp.queue_discover_and_pair();
  comp.queue_discover_and_pair();  // second call should be ignored

  int count = 0;
  for (const auto &op : comp.op_queue_) {
    if (op.type == PendingOperationType::DISCOVER_AND_PAIR)
      count++;
  }
  EXPECT_EQ(count, 1) << "should not queue duplicate discovery requests";
}

TEST(PairingHelpers, QueueDiscoverAndPair_DropsAPressMadeDuringTheLastAttempt) {
  // Pairing blocks loop(), so a press made while it ran is handled right after it ends (issue #165).
  esphome::test_clock::ManualClock clock(20000);
  TestableComponent comp;
  comp.initialized_ = true;
  MockRadio radio;
  comp.radio_ = &radio;
  comp.last_pairing_end_ms_ = esphome::millis();

  comp.queue_discover_and_pair();
  EXPECT_EQ(comp.op_queue_.size(), 0u) << "a press handled straight after an attempt is dropped";

  esphome::test_clock::advance_ms(PAIRING_STALE_PRESS_MS);
  comp.queue_discover_and_pair();
  ASSERT_EQ(comp.op_queue_.size(), 1u) << "a press made after reading the result is queued";
  EXPECT_EQ(comp.op_queue_.front().type, PendingOperationType::DISCOVER_AND_PAIR);
}

// ============================================================================
// discover_and_pair_() end-to-end flow (pinning tests)
// ============================================================================

namespace {

/// Build a raw RadioRxPacket from a serialised IoFrame.
static RadioRxPacket frame_to_rx_packet(const IoFrame &frame, uint32_t freq_hz = FREQ_CH2) {
  RadioRxPacket pkt{};
  pkt.len = serialize(frame, pkt.data, sizeof(pkt.data));
  pkt.freq_hz = freq_hz;
  return pkt;
}

/// Build the 0x33 key-confirm frame device→controller with matching endpoints for the 0x32 key-transfer.
static IoFrame build_key_confirm(const uint8_t src[3], const uint8_t dst[3]) {
  IoFrame f{};
  init_frame(f, true, false, false, false);
  set_dst(f, dst);
  set_src(f, src);
  set_cmd(f, CMD_KEY_CONFIRM, nullptr, 0);
  return f;
}

}  // anonymous namespace

TEST(DiscoverAndPair, NotInitializedReturnsFalse) {
  TestableComponent comp;
  // comp.initialized_ stays false
  MockRadio radio;
  comp.radio_ = &radio;
  EXPECT_FALSE(comp.discover_and_pair_()) << "should return false when hub is not initialized";
}

TEST(DiscoverAndPair, DiscoveryTimeoutReturnsFalse) {
  TestableComponent comp;
  comp.initialized_ = true;
  MockRadio radio;
  comp.radio_ = &radio;
  memcpy(comp.node_id_, test::OWN_ID, NODE_ID_SIZE);
  // No packets queued — discovery times out immediately (MockRadio returns false on every wait_for_packet)
  EXPECT_FALSE(comp.discover_and_pair_()) << "should return false when discovery receives no response";
}

TEST(DiscoverAndPair, KeyExchangeNoChallenge_ReturnsFalse) {
  TestableComponent comp;
  comp.initialized_ = true;
  MockRadio radio;
  comp.radio_ = &radio;
  memcpy(comp.node_id_, test::OWN_ID, NODE_ID_SIZE);

  const uint8_t device_bytes[NODE_ID_SIZE] = {test::DST_ID[0], test::DST_ID[1], test::DST_ID[2]};

  // Discovery succeeds — then no key challenge arrives
  radio.queue_rx(
      frame_to_rx_packet(build_discovery_response(device_bytes, comp.node_id_, DeviceType::ROLLER_SHUTTER, 1)));

  EXPECT_FALSE(comp.discover_and_pair_()) << "should return false when key challenge is never received";
}

TEST(DiscoverAndPair, HappyPath_RegistersDevice) {
  TestableComponent comp;
  comp.initialized_ = true;
  MockRadio radio;
  comp.radio_ = &radio;
  memcpy(comp.node_id_, test::OWN_ID, NODE_ID_SIZE);
  // system_key_ stays all zeros — AES with a zero key is still a valid operation

  const uint8_t device_bytes[NODE_ID_SIZE] = {test::DST_ID[0], test::DST_ID[1], test::DST_ID[2]};

  // 1. Discovery response (0x29): device → controller
  radio.queue_rx(
      frame_to_rx_packet(build_discovery_response(device_bytes, comp.node_id_, DeviceType::ROLLER_SHUTTER, 1)));

  // 1a. Discover-confirm ack (0x2D): device → controller. Default tuning (`send`) now transmits
  // a 0x2C and waits for this before proceeding — without it queued here, the discover-confirm
  // wait would swallow the queued 0x3C below as an unrelated frame.
  IoFrame discover_confirm_ack{};
  ASSERT_TRUE(create_discover_confirm_ack(discover_confirm_ack, device_bytes, comp.node_id_));
  radio.queue_rx(frame_to_rx_packet(discover_confirm_ack));

  // 2. Key challenge (0x3C): device → controller
  uint8_t challenge[HMAC_SIZE] = {0x01, 0x02, 0x03, 0x04, 0x05, 0x06};
  radio.queue_rx(frame_to_rx_packet(build_key_challenge(device_bytes, comp.node_id_, challenge)));

  // 3. Key confirm (0x33): device → controller, consumed by send_and_receive_ for the 0x32 key-transfer.
  //    Endpoints must be the reverse of the 0x32 request (src=device, dst=controller).
  radio.queue_rx(frame_to_rx_packet(build_key_confirm(device_bytes, comp.node_id_)));

  // 4. finalize_pairing_configuration (0x6F) ignores its exchange result — no response needed.

  EXPECT_TRUE(comp.discover_and_pair_()) << "full happy-path pairing flow should succeed";

  // Device must appear in the registry after successful pairing.
  const IoDevice *paired = comp.get_device(node_id_to_string(device_bytes));
  ASSERT_NE(paired, nullptr) << "paired device should be registered after discover_and_pair_()";
  // It just sent its 0x33, so it counts as heard from: the follow-up exchanges start from a "maybe
  // awake" wake belief instead of "asleep".
  EXPECT_NE(paired->last_seen_ms, 0u) << "a freshly paired device must be stamped as seen";
}

// ============================================================================
// wait_for_key_confirm timeout (SX1262 dedicated path)
// ============================================================================

namespace {
/// A minimal 0x32 key-transfer frame as the wait_for_key_confirm_() request context — real
/// encrypted payload not needed, only the frame endpoints matter for the confirm-wait endpoint
/// check. `own_id` must be the same node ID already copied into `comp.node_id_`.
pairing::PairingContext make_key_transfer_context(const uint8_t own_id[NODE_ID_SIZE],
                                                  const uint8_t device_id[NODE_ID_SIZE]) {
  pairing::PairingContext context;
  init_frame(context.req, true, false, false, false);
  set_dst(context.req, device_id);
  set_src(context.req, own_id);
  set_cmd(context.req, CMD_KEY_TRANSFER, nullptr, 0);
  context.session_freq = FREQ_CH2;  // The channel the key-init's session opened on, as open_pairing_session() keeps it.
  return context;
}
}  // namespace

TEST(PairingHelpers, WaitForKeyConfirm_TimeoutNoConfirm) {
  TestableComponent comp;
  comp.initialized_ = true;
  MockRadio radio;
  comp.radio_ = &radio;
  memcpy(comp.node_id_, test::OWN_ID, NODE_ID_SIZE);
  memcpy(comp.system_key_, test::TEST_SYSTEM_KEY, AES_KEY_SIZE);

  pairing::PairingContext context = make_key_transfer_context(comp.node_id_, test::DST_ID);

  // No 0x33 ever arrives — MockRadio returns false from wait_for_packet immediately.
  bool ok = comp.pairing_engine_.wait_for_key_confirm_(context);

  EXPECT_FALSE(ok) << "timeout without receiving CMD_KEY_CONFIRM (0x33) should return false";
  EXPECT_EQ(radio.get_send_count(), EXCHANGE_RETRY_COUNT)
      << "should attempt the key-transfer TX once per retry before giving up";
}

// ============================================================================
// wait_for_key_confirm channel policy (regression coverage for the removed hop)
// ============================================================================

// MockRadioSX1262 is used throughout this section — not for any dwell it reports (this loop
// holds the request channel and never dwells), but because has_fast_tx_rx_turnaround() == false
// is the only configuration production ever reaches this function in: fast-turnaround radios
// (SX1276) take the standard send_and_receive_() / wait_for_first_response_() exchange path
// instead and never call wait_for_key_confirm_() at all. Testing this loop under the plain
// MockRadio (which reports has_fast_tx_rx_turnaround() == true) would be testing a configuration
// that can't occur.

TEST(PairingHelpers, KeyConfirmWaitStaysOnRequestChannel) {
  TestableComponent comp;
  comp.initialized_ = true;
  MockRadioSX1262 radio;
  comp.radio_ = &radio;
  memcpy(comp.node_id_, test::OWN_ID, NODE_ID_SIZE);
  memcpy(comp.system_key_, test::TEST_SYSTEM_KEY, AES_KEY_SIZE);

  pairing::PairingContext context = make_key_transfer_context(comp.node_id_, test::DST_ID);

  // No 0x33 ever arrives, so the wait runs the full window with nothing received.
  bool ok = comp.pairing_engine_.wait_for_key_confirm_(context);

  EXPECT_FALSE(ok);
  EXPECT_TRUE(radio.freq_history().empty())
      << "key confirm wait must never retune: it is a unicast reply and always answers on the request channel";
}

TEST(PairingHelpers, KeyConfirmWaitAcceptsLateReply) {
  TestableComponent comp;
  comp.initialized_ = true;
  MockRadioSX1262 radio;
  comp.radio_ = &radio;
  memcpy(comp.node_id_, test::OWN_ID, NODE_ID_SIZE);
  memcpy(comp.system_key_, test::TEST_SYSTEM_KEY, AES_KEY_SIZE);

  const uint8_t device_bytes[NODE_ID_SIZE] = {test::DST_ID[0], test::DST_ID[1], test::DST_ID[2]};

  pairing::PairingContext context = make_key_transfer_context(comp.node_id_, device_bytes);

  // Old code hopped on every empty slice, so it would have left the request channel well before
  // this reply arrives. Queue genuine silence first — wait_for_packet() returning false, not a
  // frame that gets rejected for an unrelated reason — since a rejected frame is consumed
  // immediately and never leaves a slice empty; three empty slices is comfortably past where the
  // old 150 ms slicing would have hopped at least once.
  radio.queue_rx_silence(3);
  radio.queue_rx(frame_to_rx_packet(build_key_confirm(device_bytes, comp.node_id_)));

  bool ok = comp.pairing_engine_.wait_for_key_confirm_(context);

  EXPECT_TRUE(ok) << "a reply arriving after several empty slices must still be accepted, since the wait no "
                     "longer hops away from the channel it is on";
  EXPECT_TRUE(radio.freq_history().empty())
      << "confirms the acceptance above wasn't a coincidental hop back onto the right channel";
}

TEST(PairingHelpers, KeyConfirmWaitStillReturnsFalseOnErrorResponse) {
  TestableComponent comp;
  comp.initialized_ = true;
  MockRadioSX1262 radio;
  comp.radio_ = &radio;
  memcpy(comp.node_id_, test::OWN_ID, NODE_ID_SIZE);
  memcpy(comp.system_key_, test::TEST_SYSTEM_KEY, AES_KEY_SIZE);

  const uint8_t device_bytes[NODE_ID_SIZE] = {test::DST_ID[0], test::DST_ID[1], test::DST_ID[2]};

  pairing::PairingContext context = make_key_transfer_context(comp.node_id_, device_bytes);

  IoFrame error_resp{};
  init_frame(error_resp, true, false, false, false);
  set_dst(error_resp, comp.node_id_);
  set_src(error_resp, device_bytes);
  const uint8_t error_code[1] = {0x01};
  set_cmd(error_resp, CMD_ERROR_RESP, error_code, 1);
  radio.queue_rx(frame_to_rx_packet(error_resp));

  bool ok = comp.pairing_engine_.wait_for_key_confirm_(context);

  EXPECT_FALSE(ok) << "an explicit ERROR_RESP must still return false immediately, without exhausting retries";
  EXPECT_EQ(radio.get_send_count(), 1) << "the wait must not retry after an explicit refusal";
}

// ============================================================================
// wait_for_key_confirm device-challenge handling (F2: slow-turnaround post-0x32 challenge)
// ============================================================================

TEST(PairingHelpers, KeyConfirmWaitAnswersDeviceChallengeThenAcceptsConfirm) {
  TestableComponent comp;
  comp.initialized_ = true;
  MockRadioSX1262 radio;
  comp.radio_ = &radio;
  memcpy(comp.node_id_, test::OWN_ID, NODE_ID_SIZE);
  memcpy(comp.system_key_, test::TEST_SYSTEM_KEY, AES_KEY_SIZE);

  pairing::PairingContext context = make_key_transfer_context(comp.node_id_, test::DST_ID);

  uint8_t challenge[HMAC_SIZE] = {0x11, 0x22, 0x33, 0x44, 0x55, 0x66};
  radio.queue_rx(frame_to_rx_packet(build_key_challenge(test::DST_ID, comp.node_id_, challenge)));
  radio.queue_rx(frame_to_rx_packet(build_key_confirm(test::DST_ID, comp.node_id_)));

  EXPECT_TRUE(comp.pairing_engine_.wait_for_key_confirm_(context))
      << "a device challenge must be answered, not treated as a refusal";

  ASSERT_EQ(radio.get_sent_data().size(), 2u) << "sends: 0x32 (key transfer), 0x3D (challenge response)";
  EXPECT_EQ(radio.get_sent_data()[0][FRAME_CMD_OFFSET], CMD_KEY_TRANSFER);
  EXPECT_EQ(radio.get_sent_data()[1][FRAME_CMD_OFFSET], CMD_CHALLENGE_RESP);

  IoFrame expected_resp{};
  ASSERT_TRUE(
      create_challenge_resp(expected_resp, context.req.dst, comp.node_id_, challenge, context.req, comp.system_key_));
  uint8_t expected_raw[64];
  const uint8_t expected_len = serialize(expected_resp, expected_raw, sizeof(expected_raw));
  ASSERT_EQ(radio.get_sent_data()[1].size(), expected_len);
  EXPECT_EQ(0, memcmp(radio.get_sent_data()[1].data(), expected_raw, expected_len))
      << "the 0x3D must equal create_challenge_resp() recomputed over the 0x32 with the system key";

  ASSERT_EQ(radio.get_tx_configs().size(), 2u);
  EXPECT_EQ(radio.get_tx_configs()[1].preamble_len, radio.response_preamble())
      << "the 0x3D must use the driver's response_preamble(), same as any other continuation frame";
}

TEST(PairingHelpers, KeyConfirmWaitSecondChallengeInSameTryEndsTheTry) {
  TestableComponent comp;
  comp.initialized_ = true;
  MockRadioSX1262 radio;
  comp.radio_ = &radio;
  memcpy(comp.node_id_, test::OWN_ID, NODE_ID_SIZE);
  memcpy(comp.system_key_, test::TEST_SYSTEM_KEY, AES_KEY_SIZE);

  pairing::PairingContext context = make_key_transfer_context(comp.node_id_, test::DST_ID);

  uint8_t challenge1[HMAC_SIZE] = {0x11, 0x22, 0x33, 0x44, 0x55, 0x66};
  uint8_t challenge2[HMAC_SIZE] = {0x66, 0x55, 0x44, 0x33, 0x22, 0x11};
  radio.queue_rx(frame_to_rx_packet(build_key_challenge(test::DST_ID, comp.node_id_, challenge1)));
  radio.queue_rx(frame_to_rx_packet(build_key_challenge(test::DST_ID, comp.node_id_, challenge2)));
  radio.queue_rx(frame_to_rx_packet(build_key_confirm(test::DST_ID, comp.node_id_)));

  EXPECT_TRUE(comp.pairing_engine_.wait_for_key_confirm_(context))
      << "a second challenge in the same try must end that try, not the whole wait -- the next try "
         "re-sends 0x32 and succeeds";

  ASSERT_EQ(radio.get_sent_data().size(), 3u);
  EXPECT_EQ(radio.get_sent_data()[0][FRAME_CMD_OFFSET], CMD_KEY_TRANSFER) << "try 1: 0x32";
  EXPECT_EQ(radio.get_sent_data()[1][FRAME_CMD_OFFSET], CMD_CHALLENGE_RESP)
      << "try 1: 0x3D answering the first challenge";
  EXPECT_EQ(radio.get_sent_data()[2][FRAME_CMD_OFFSET], CMD_KEY_TRANSFER)
      << "try 2: a fresh 0x32, not a second 0x3D for the second challenge";
}

TEST(PairingHelpers, KeyConfirmWaitRefusalAfterAnsweredChallengeReturnsFalse) {
  TestableComponent comp;
  comp.initialized_ = true;
  MockRadioSX1262 radio;
  comp.radio_ = &radio;
  memcpy(comp.node_id_, test::OWN_ID, NODE_ID_SIZE);
  memcpy(comp.system_key_, test::TEST_SYSTEM_KEY, AES_KEY_SIZE);

  pairing::PairingContext context = make_key_transfer_context(comp.node_id_, test::DST_ID);

  uint8_t challenge[HMAC_SIZE] = {0x11, 0x22, 0x33, 0x44, 0x55, 0x66};
  radio.queue_rx(frame_to_rx_packet(build_key_challenge(test::DST_ID, comp.node_id_, challenge)));

  IoFrame error_resp{};
  init_frame(error_resp, true, false, false, false);
  set_dst(error_resp, comp.node_id_);
  set_src(error_resp, test::DST_ID);
  const uint8_t error_code[1] = {0x01};
  set_cmd(error_resp, CMD_ERROR_RESP, error_code, 1);
  radio.queue_rx(frame_to_rx_packet(error_resp));

  EXPECT_FALSE(comp.pairing_engine_.wait_for_key_confirm_(context))
      << "an explicit refusal in the post-challenge listen must still end the whole wait, not just the try";

  ASSERT_EQ(radio.get_sent_data().size(), 2u)
      << "sends: 0x32 (key transfer), 0x3D (challenge response) -- no further try after the refusal";
  EXPECT_EQ(radio.get_sent_data()[0][FRAME_CMD_OFFSET], CMD_KEY_TRANSFER);
  EXPECT_EQ(radio.get_sent_data()[1][FRAME_CMD_OFFSET], CMD_CHALLENGE_RESP);
}

// ============================================================================
// Key-exchange confirm-wait strategy selection (RadioDriver::has_fast_tx_rx_turnaround)
// ============================================================================

namespace {

// Wire layout: [CTRL0][CTRL1][DST 3B][SRC 3B][CMD ...] — command byte at offset 8.
constexpr size_t WIRE_CMD_OFFSET = 8;

std::vector<uint8_t> sent_command_bytes(const MockRadio &radio) {
  std::vector<uint8_t> cmds;
  for (const auto &frame : radio.get_sent_data()) {
    cmds.push_back(frame.size() > WIRE_CMD_OFFSET ? frame[WIRE_CMD_OFFSET] : 0);
  }
  return cmds;
}

// Shared setup: device answers the key-init with a challenge; the key-confirm
// (0x33) never arrives, so the phase exhausts its confirm strategy and fails.
void run_key_exchange_without_confirm(TestableComponent &comp, MockRadio &radio, pairing::PairingContext &context) {
  comp.initialized_ = true;
  comp.radio_ = &radio;
  memcpy(comp.node_id_, test::OWN_ID, NODE_ID_SIZE);
  memcpy(comp.system_key_, test::TEST_SYSTEM_KEY, AES_KEY_SIZE);

  uint8_t device_id[3] = {0x44, 0x55, 0x66};
  uint8_t challenge[6] = {0xAA, 0xBB, 0xCC, 0xDD, 0xEE, 0xFF};
  memcpy(context.device.node_id, device_id, NODE_ID_SIZE);

  IoFrame chal = build_key_challenge(device_id, comp.node_id_, challenge);
  uint8_t raw[64];
  uint8_t raw_len = serialize(chal, raw, sizeof(raw));
  RadioRxPacket pkt{};
  pkt.len = raw_len;
  memcpy(pkt.data, raw, raw_len);
  pkt.freq_hz = FREQ_CH2;
  radio.queue_rx(pkt);

  EXPECT_FALSE(comp.pairing_engine_.run_key_exchange_phase_(context))
      << "key exchange must fail when the key-confirm (0x33) never arrives";
}

}  // anonymous namespace

TEST(PairingHelpers, KeyExchangePhase_FastTurnaroundUsesStandardExchange) {
  TestableComponent comp;
  MockRadio radio;  // fast turnaround: standard send_and_receive path
  pairing::PairingContext context;
  run_key_exchange_without_confirm(comp, radio, context);

  // Expected TX sequence: one 0x31 key-init, then only 0x32 key-transfer retries
  // from send_and_receive — no key-init re-trigger.
  std::vector<uint8_t> expected = {CMD_KEY_INIT};
  for (uint8_t i = 0; i < EXCHANGE_RETRY_COUNT; i++)
    expected.push_back(CMD_KEY_TRANSFER);
  EXPECT_EQ(sent_command_bytes(radio), expected)
      << "fast-turnaround driver should await the 0x33 via the standard exchange";
}

TEST(PairingHelpers, KeyExchangePhase_SlowTurnaroundUsesDedicatedConfirmWait) {
  TestableComponent comp;
  MockRadioSX1262 radio;  // slow turnaround: dedicated confirm wait + key-init re-trigger
  pairing::PairingContext context;
  run_key_exchange_without_confirm(comp, radio, context);

  // Expected TX sequence: one 0x31 key-init, EXCHANGE_RETRY_COUNT × 0x32 from the
  // dedicated confirm wait, then two 0x31 re-sends to trigger the device's auto-confirm.
  std::vector<uint8_t> expected = {CMD_KEY_INIT};
  for (uint8_t i = 0; i < EXCHANGE_RETRY_COUNT; i++)
    expected.push_back(CMD_KEY_TRANSFER);
  expected.push_back(CMD_KEY_INIT);
  expected.push_back(CMD_KEY_INIT);
  EXPECT_EQ(sent_command_bytes(radio), expected)
      << "slow-turnaround driver should use the dedicated confirm wait with key-init re-trigger";
}

/// run_key_exchange_phase_()'s slow-turnaround retry loop must replay the key-transfer against a
/// freshly re-issued CHALLENGE_REQ (0x3C) drawn by its key-init resend, not discard it. This is the
/// scenario where that matters: the device never received the first 0x32 at all, so on a repeat
/// 0x31 it re-issues its stored challenge (0x3C) rather than auto-confirming with 0x33.
///
/// The first key-transfer is made to draw silence via TX failure, not RX silence: HOLD_REQUEST_
/// CHANNEL's listen() is not sliced, so any frame already sitting in MockRadio's rx_queue_ gets
/// consumed by whichever wait_for_packet() call happens to run next, regardless of which logical
/// "try" is asking -- there is no way to park a second real RX frame safely behind an unknown
/// number of genuinely-silent polls. Forcing the TX itself to fail sidesteps that entirely: the
/// three key-transfer tries never call wait_for_packet() at all, so the queued second challenge
/// survives untouched for the retry loop's own wait, exactly where this test needs it.
TEST(PairingHelpers, KeyExchangePhase_ReplaysKeyTransferAgainstFreshlyReissuedChallenge) {
  TestableComponent comp;
  MockRadioSX1262 radio;  // slow turnaround: only this path ever reaches the retry loop
  comp.initialized_ = true;
  comp.radio_ = &radio;
  memcpy(comp.node_id_, test::OWN_ID, NODE_ID_SIZE);
  memcpy(comp.system_key_, test::TEST_SYSTEM_KEY, AES_KEY_SIZE);

  pairing::PairingContext context;
  uint8_t device_id[3] = {0x44, 0x55, 0x66};
  memcpy(context.device.node_id, device_id, NODE_ID_SIZE);

  uint8_t challenge1[6] = {0xAA, 0xBB, 0xCC, 0xDD, 0xEE, 0xFF};
  // A distinct value from challenge1, standing in for the device's freshly re-issued challenge --
  // the mechanism under test doesn't depend on the bytes differing, but a distinct value makes
  // clear this isn't accidentally reusing challenge1.
  uint8_t challenge2[6] = {0x10, 0x20, 0x30, 0x40, 0x50, 0x60};

  radio.queue_rx(frame_to_rx_packet(build_key_challenge(device_id, comp.node_id_, challenge1)));
  radio.queue_tx_result(true);   // CMD_KEY_INIT (initial) succeeds.
  radio.queue_tx_result(false);  // CMD_KEY_TRANSFER try 1/3: TX fails, so no RX wait happens at all.
  radio.queue_tx_result(false);  // CMD_KEY_TRANSFER try 2/3: same.
  radio.queue_tx_result(false);  // CMD_KEY_TRANSFER try 3/3: same -- wait_for_key_confirm_() now
                                 // exhausts its retries and transfer_key_and_wait_confirm_() returns
                                 // false without ever touching the RX queue.
  // The re-issued challenge the retry loop's key-init resend draws. Queued right behind
  // challenge1 with nothing else ahead of it in the RX queue, since nothing above consumed a slot.
  radio.queue_rx(frame_to_rx_packet(build_key_challenge(device_id, comp.node_id_, challenge2)));

  EXPECT_FALSE(comp.pairing_engine_.run_key_exchange_phase_(context))
      << "no confirm ever arrives even after the replay, so the phase still ultimately fails -- "
         "this test is about what got tried, not about eventually succeeding";

  // KEY_INIT, then 3x KEY_TRANSFER (silent tries), then the retry loop's key-init resend draws
  // challenge2 and *replays* the key-transfer (3 more KEY_TRANSFER) instead of discarding it, then
  // one final key-init resend (retry loop's re=1) that draws nothing and ends the loop.
  std::vector<uint8_t> expected = {CMD_KEY_INIT,     CMD_KEY_TRANSFER, CMD_KEY_TRANSFER, CMD_KEY_TRANSFER, CMD_KEY_INIT,
                                   CMD_KEY_TRANSFER, CMD_KEY_TRANSFER, CMD_KEY_TRANSFER, CMD_KEY_INIT};
  EXPECT_EQ(sent_command_bytes(radio), expected)
      << "a freshly re-issued challenge (0x3C) drawn by the key-init retry must trigger a replayed "
         "key-transfer against it, not be discarded as if the retry itself had simply failed";
}

// ============================================================================
// Discover-confirm step (0x2C -> 0x2D)
// ============================================================================

TEST(PairingHelpers, DiscoverConfirm_AckOnFirstTry) {
  const uint8_t device_bytes[NODE_ID_SIZE] = {test::DST_ID[0], test::DST_ID[1], test::DST_ID[2]};

  // Isolated call: one 0x2C, ACKed immediately.
  {
    TestableComponent comp;
    comp.initialized_ = true;
    MockRadio radio;
    comp.radio_ = &radio;
    memcpy(comp.node_id_, test::OWN_ID, NODE_ID_SIZE);

    pairing::PairingContext context;
    memcpy(context.device.node_id, device_bytes, NODE_ID_SIZE);

    IoFrame ack{};
    ASSERT_TRUE(create_discover_confirm_ack(ack, device_bytes, comp.node_id_));
    radio.queue_rx(frame_to_rx_packet(ack));

    EXPECT_EQ(comp.pairing_engine_.run_discover_confirm_step_(context), pairing::DiscoverConfirmResult::ACKED);
    EXPECT_EQ(radio.get_send_count(), 1) << "an ACK on the first try must not retry the discover-confirm";
  }

  // Full flow: 0x28, 0x2C, 0x31, ... in order, plus the default 300 ms post-step pause recorded.
  {
    TestableComponent comp;
    comp.initialized_ = true;
    MockRadio radio;
    comp.radio_ = &radio;
    memcpy(comp.node_id_, test::OWN_ID, NODE_ID_SIZE);
    memcpy(comp.system_key_, test::TEST_SYSTEM_KEY, AES_KEY_SIZE);
    esphome::test_hal::reset_delays();

    radio.queue_rx(
        frame_to_rx_packet(build_discovery_response(device_bytes, comp.node_id_, DeviceType::ROLLER_SHUTTER, 1)));
    IoFrame ack{};
    ASSERT_TRUE(create_discover_confirm_ack(ack, device_bytes, comp.node_id_));
    radio.queue_rx(frame_to_rx_packet(ack));
    uint8_t challenge[HMAC_SIZE] = {0x01, 0x02, 0x03, 0x04, 0x05, 0x06};
    radio.queue_rx(frame_to_rx_packet(build_key_challenge(device_bytes, comp.node_id_, challenge)));
    radio.queue_rx(frame_to_rx_packet(build_key_confirm(device_bytes, comp.node_id_)));

    EXPECT_TRUE(comp.discover_and_pair_());

    const std::vector<uint8_t> expected_prefix = {CMD_DISCOVER_REQ, CMD_DISCOVER_CONFIRM, CMD_KEY_INIT};
    const auto actual = sent_command_bytes(radio);
    ASSERT_GE(actual.size(), expected_prefix.size());
    EXPECT_EQ(std::vector<uint8_t>(actual.begin(), actual.begin() + expected_prefix.size()), expected_prefix)
        << "0x28, 0x2C, 0x31 in order";

    const auto &delays = esphome::test_hal::recorded_delays();
    EXPECT_NE(std::find(delays.begin(), delays.end(), 300u), delays.end())
        << "the default pairing_key_init_delay_ms (300) should have been applied after the step";
  }
}

TEST(PairingHelpers, DiscoverConfirm_SilenceRetriesThenContinues) {
  // The step's own NO_REPLY return is pinned directly by
  // DiscoverConfirm_OnlyTheRotatingTryRetunes's fully-silent case below; this test is about what
  // happens *around* that result — the step must exhaust its tries without ever failing the
  // pairing attempt, and the frames queued behind the hold must survive to be used afterward.
  TestableComponent comp;
  comp.initialized_ = true;
  MockRadio radio;
  comp.radio_ = &radio;
  memcpy(comp.node_id_, test::OWN_ID, NODE_ID_SIZE);
  memcpy(comp.system_key_, test::TEST_SYSTEM_KEY, AES_KEY_SIZE);

  const uint8_t device_bytes[NODE_ID_SIZE] = {test::DST_ID[0], test::DST_ID[1], test::DST_ID[2]};

  radio.queue_rx(
      frame_to_rx_packet(build_discovery_response(device_bytes, comp.node_id_, DeviceType::ROLLER_SHUTTER, 1)));
  // Silent through every discover-confirm try (transmits #2-#4: three 0x2C), then answer once
  // 0x31 (transmit #5) goes out. queue_rx_hold_until_sent() is required here: a fixed count of
  // queue_rx_silence() entries can't stand in for "however many silent polls a 1500 ms window
  // takes" on the host, and without the hold the discover-confirm wait would swallow the 0x3C/0x33
  // below as unrelated frames instead of leaving them for the key-exchange phase.
  radio.queue_rx_hold_until_sent(5);
  uint8_t challenge[HMAC_SIZE] = {0x01, 0x02, 0x03, 0x04, 0x05, 0x06};
  radio.queue_rx(frame_to_rx_packet(build_key_challenge(device_bytes, comp.node_id_, challenge)));
  radio.queue_rx(frame_to_rx_packet(build_key_confirm(device_bytes, comp.node_id_)));

  EXPECT_TRUE(comp.discover_and_pair_()) << "the discover-confirm step must never fail the pairing attempt";

  const std::vector<uint8_t> expected = {CMD_DISCOVER_REQ, CMD_DISCOVER_CONFIRM, CMD_DISCOVER_CONFIRM,
                                         CMD_DISCOVER_CONFIRM, CMD_KEY_INIT};
  const auto actual = sent_command_bytes(radio);
  ASSERT_GE(actual.size(), expected.size());
  EXPECT_EQ(std::vector<uint8_t>(actual.begin(), actual.begin() + expected.size()), expected)
      << "0x28, three silent 0x2C tries, then 0x31 -- the step must exhaust its tries, not stall";
}

TEST(PairingHelpers, DiscoverConfirm_ErrorContinuesImmediately) {
  TestableComponent comp;
  comp.initialized_ = true;
  MockRadio radio;
  comp.radio_ = &radio;
  memcpy(comp.node_id_, test::OWN_ID, NODE_ID_SIZE);
  memcpy(comp.system_key_, test::TEST_SYSTEM_KEY, AES_KEY_SIZE);

  const uint8_t device_bytes[NODE_ID_SIZE] = {test::DST_ID[0], test::DST_ID[1], test::DST_ID[2]};
  pairing::PairingContext context;
  memcpy(context.device.node_id, device_bytes, NODE_ID_SIZE);

  IoFrame error_resp{};
  init_frame(error_resp, true, false, true, false);
  set_dst(error_resp, comp.node_id_);
  set_src(error_resp, device_bytes);
  const uint8_t error_code[1] = {0x01};
  set_cmd(error_resp, CMD_ERROR_RESP, error_code, 1);
  radio.queue_rx(frame_to_rx_packet(error_resp));

  EXPECT_EQ(comp.pairing_engine_.run_discover_confirm_step_(context), pairing::DiscoverConfirmResult::ERROR_REPLY);
  EXPECT_EQ(radio.get_send_count(), 1) << "an explicit error must not spend the remaining discover-confirm retries";

  // Key exchange proceeds immediately afterward, regardless of the discover-confirm outcome.
  uint8_t challenge[HMAC_SIZE] = {0x01, 0x02, 0x03, 0x04, 0x05, 0x06};
  radio.queue_rx(frame_to_rx_packet(build_key_challenge(device_bytes, comp.node_id_, challenge)));
  radio.queue_rx(frame_to_rx_packet(build_key_confirm(device_bytes, comp.node_id_)));
  EXPECT_TRUE(comp.pairing_engine_.run_key_exchange_phase_(context));
  EXPECT_EQ(sent_command_bytes(radio), (std::vector<uint8_t>{CMD_DISCOVER_CONFIRM, CMD_KEY_INIT, CMD_KEY_TRANSFER}))
      << "one 0x2C (the error), then key exchange proceeding normally (0x31, 0x32), with no further "
         "discover-confirm retries in between";
}

TEST(PairingHelpers, DiscoverConfirm_IgnoresUnrelatedFrames) {
  TestableComponent comp;
  comp.initialized_ = true;
  MockRadio radio;
  comp.radio_ = &radio;
  memcpy(comp.node_id_, test::OWN_ID, NODE_ID_SIZE);

  const uint8_t device_bytes[NODE_ID_SIZE] = {test::DST_ID[0], test::DST_ID[1], test::DST_ID[2]};
  pairing::PairingContext context;
  memcpy(context.device.node_id, device_bytes, NODE_ID_SIZE);

  // Other-src 0x2D: wrong sender, must be ignored rather than accepted as this device's answer.
  IoFrame foreign_ack{};
  ASSERT_TRUE(create_discover_confirm_ack(foreign_ack, test::FOREIGN_ID, comp.node_id_));
  radio.queue_rx(frame_to_rx_packet(foreign_ack));

  // A repeated 0x29 from the right device: not an answer to this step, must also be ignored.
  radio.queue_rx(
      frame_to_rx_packet(build_discovery_response(device_bytes, comp.node_id_, DeviceType::ROLLER_SHUTTER, 1)));

  // The real 0x2D.
  IoFrame ack{};
  ASSERT_TRUE(create_discover_confirm_ack(ack, device_bytes, comp.node_id_));
  radio.queue_rx(frame_to_rx_packet(ack));

  EXPECT_EQ(comp.pairing_engine_.run_discover_confirm_step_(context), pairing::DiscoverConfirmResult::ACKED);
  EXPECT_EQ(radio.get_send_count(), 1) << "all three rx frames should be consumed within the first try's window";
}

TEST(PairingHelpers, DiscoverConfirm_FramingFollowsPowerClassAndMode) {
  struct Case {
    DiscoverConfirmMode mode;
    bool low_power;
    uint8_t expected_ctrl1;
    uint16_t expected_preamble;
  };
  const uint8_t device_bytes[NODE_ID_SIZE] = {test::DST_ID[0], test::DST_ID[1], test::DST_ID[2]};
  const Case cases[] = {
      {DiscoverConfirmMode::SEND, false, 0x00, MOCK_START_PREAMBLE},
      {DiscoverConfirmMode::SEND, true, CTRL1_LOW_POWER, TEST_LONG_PREAMBLE_BYTES},
      {DiscoverConfirmMode::SEND_WITH_ACK, false, CTRL1_ACK, MOCK_START_PREAMBLE},
      {DiscoverConfirmMode::SEND_WITH_ACK, true, CTRL1_LOW_POWER, TEST_LONG_PREAMBLE_BYTES},
  };
  for (const Case &c : cases) {
    SCOPED_TRACE(::testing::Message() << "mode=" << static_cast<int>(c.mode) << " low_power=" << c.low_power);
    TestableComponent comp;
    comp.initialized_ = true;
    MockRadio radio;
    comp.radio_ = &radio;
    memcpy(comp.node_id_, test::OWN_ID, NODE_ID_SIZE);
    comp.tuning_.pairing_discover_confirm = c.mode;
    // Tuned to the knob's ceiling, TEST_LONG_PREAMBLE_BYTES, the one wake-up value it can take: with the default
    // (the start preamble) the cap would shorten the low-power 0x2C to a start preamble, and this case
    // pins the power-class framing itself. The low-power 0x2C's wake-up preamble is capped to it.
    comp.tuning_.pairing_discovery_preamble_ms = mock_preamble_ms(TEST_LONG_PREAMBLE_BYTES);
    comp.tuning_.pairing_discovery_preamble_set = true;

    pairing::PairingContext context;
    memcpy(context.device.node_id, device_bytes, NODE_ID_SIZE);
    context.discovery_low_power = c.low_power;

    IoFrame ack{};
    ASSERT_TRUE(create_discover_confirm_ack(ack, device_bytes, comp.node_id_));
    radio.queue_rx(frame_to_rx_packet(ack));

    EXPECT_EQ(comp.pairing_engine_.run_discover_confirm_step_(context), pairing::DiscoverConfirmResult::ACKED);
    ASSERT_EQ(radio.get_tx_configs().size(), 1u);
    ASSERT_FALSE(radio.get_sent_data().empty());
    EXPECT_EQ(radio.get_sent_data()[0][1], c.expected_ctrl1) << "CTRL1 byte";
    EXPECT_EQ(radio.get_tx_configs()[0].preamble_len, c.expected_preamble) << "preamble";
  }
}

TEST(PairingHelpers, DiscoverConfirm_OnlyTheRotatingTryRetunes) {
  const uint8_t device_bytes[NODE_ID_SIZE] = {test::DST_ID[0], test::DST_ID[1], test::DST_ID[2]};

  {
    TestableComponent comp;
    comp.initialized_ = true;
    MockRadio radio;
    comp.radio_ = &radio;
    memcpy(comp.node_id_, test::OWN_ID, NODE_ID_SIZE);
    pairing::PairingContext context;
    memcpy(context.device.node_id, device_bytes, NODE_ID_SIZE);

    IoFrame ack{};
    ASSERT_TRUE(create_discover_confirm_ack(ack, device_bytes, comp.node_id_));
    radio.queue_rx(frame_to_rx_packet(ack));

    EXPECT_EQ(comp.pairing_engine_.run_discover_confirm_step_(context), pairing::DiscoverConfirmResult::ACKED);
    EXPECT_TRUE(radio.freq_history().empty()) << "try 1 holds the request channel — an ACK there must not retune";
  }
  {
    TestableComponent comp;
    comp.initialized_ = true;
    MockRadio radio;
    comp.radio_ = &radio;
    memcpy(comp.node_id_, test::OWN_ID, NODE_ID_SIZE);
    pairing::PairingContext context;
    memcpy(context.device.node_id, device_bytes, NODE_ID_SIZE);

    // Nothing queued: all three tries are silent, so try 2's rotating listen must retune at least
    // once even though nothing was ever heard. The per-try hold/rotate mapping itself (which try
    // is which) is pinned directly in decisions_attempts_test.cpp; this only checks the visible effect.
    EXPECT_EQ(comp.pairing_engine_.run_discover_confirm_step_(context), pairing::DiscoverConfirmResult::NO_REPLY);
    EXPECT_FALSE(radio.freq_history().empty()) << "try 2 rotates all channels even with nothing to hear";
  }
}

TEST(PairingHelpers, DiscoverConfirm_SkipKeepsLegacySequence) {
  TestableComponent comp;
  comp.initialized_ = true;
  MockRadio radio;
  comp.radio_ = &radio;
  memcpy(comp.node_id_, test::OWN_ID, NODE_ID_SIZE);
  comp.tuning_.pairing_discover_confirm = DiscoverConfirmMode::SKIP;

  const uint8_t device_bytes[NODE_ID_SIZE] = {test::DST_ID[0], test::DST_ID[1], test::DST_ID[2]};
  pairing::PairingContext context;
  memcpy(context.device.node_id, device_bytes, NODE_ID_SIZE);

  esphome::test_hal::reset_delays();
  EXPECT_EQ(comp.pairing_engine_.run_discover_confirm_step_(context), pairing::DiscoverConfirmResult::SKIPPED);
  EXPECT_EQ(radio.get_send_count(), 0) << "skip must not transmit a 0x2C";
  EXPECT_TRUE(esphome::test_hal::recorded_delays().empty())
      << "skip must not apply the post-step pause either — no 0x2C means nothing to pause after";
}

TEST(PairingHelpers, DiscoverConfirm_SetsPhaseOncePerStateNotPerTry) {
  TestableComponent comp;
  comp.initialized_ = true;
  MockRadio radio;
  comp.radio_ = &radio;
  memcpy(comp.node_id_, test::OWN_ID, NODE_ID_SIZE);
  // Wires ExchangeEngine::transmit_frame()'s TX-recording hook to the same PairingTelemetry
  // object the shadow pairing_engine_ below shares with it, exactly as PairingEngine::discover_and_pair() does
  // for the real hub member -- record_tx() only fires when this is set.
  comp.exchange_engine_.set_transmit_observer(&comp.pairing_telemetry_);

  const uint8_t device_bytes[NODE_ID_SIZE] = {test::DST_ID[0], test::DST_ID[1], test::DST_ID[2]};
  pairing::PairingContext context;
  memcpy(context.device.node_id, device_bytes, NODE_ID_SIZE);

  // Nothing queued: all three discover-confirm tries are silent.
  EXPECT_EQ(comp.pairing_engine_.run_discover_confirm_step_(context), pairing::DiscoverConfirmResult::NO_REPLY);

  uint8_t tx_phase_count = 0;
  uint8_t wait_phase_count = 0;
  uint8_t tx_event_count = 0;
  for (uint8_t i = 0; i < comp.pairing_telemetry_.event_count(); i++) {
    const PairingTelemetryEvent &event = comp.pairing_telemetry_.events()[i];
    if (event.kind == PairingTelemetryEventKind::TX) {
      tx_event_count++;
    } else if (event.kind == PairingTelemetryEventKind::PHASE) {
      if (event.aux == static_cast<uint8_t>(pairing::PairingState::TX_DISCOVER_CONFIRM))
        tx_phase_count++;
      else if (event.aux == static_cast<uint8_t>(pairing::PairingState::WAIT_DISCOVER_CONFIRM))
        wait_phase_count++;
    }
  }

  EXPECT_EQ(tx_event_count, 3u) << "each of the three tries still transmits its own 0x2C";
  EXPECT_EQ(tx_phase_count, 1u) << "TX_DISCOVER_CONFIRM must record a PHASE event once for the whole step, not per try";
  EXPECT_EQ(wait_phase_count, 1u)
      << "WAIT_DISCOVER_CONFIRM must record a PHASE event once for the whole step, not per try";
}

TEST(PairingHelpers, DiscoverConfirm_FailedFirstTransmitCountsAsASilentTry) {
  TestableComponent comp;
  comp.initialized_ = true;
  MockRadio radio;
  comp.radio_ = &radio;
  memcpy(comp.node_id_, test::OWN_ID, NODE_ID_SIZE);

  const uint8_t device_bytes[NODE_ID_SIZE] = {test::DST_ID[0], test::DST_ID[1], test::DST_ID[2]};
  pairing::PairingContext context;
  memcpy(context.device.node_id, device_bytes, NODE_ID_SIZE);

  radio.queue_tx_result(false);  // try 1's 0x2C transmit fails outright.

  EXPECT_EQ(comp.pairing_engine_.run_discover_confirm_step_(context), pairing::DiscoverConfirmResult::NO_REPLY);
  EXPECT_EQ(radio.get_send_count(), PAIRING_DISCOVER_CONFIRM_TRIES)
      << "a failed transmit is a silent try, not a skipped one -- all three tries still attempt a TX";

  uint8_t wait_phase_count = 0;
  for (uint8_t i = 0; i < comp.pairing_telemetry_.event_count(); i++) {
    const PairingTelemetryEvent &event = comp.pairing_telemetry_.events()[i];
    if (event.kind == PairingTelemetryEventKind::PHASE &&
        event.aux == static_cast<uint8_t>(pairing::PairingState::WAIT_DISCOVER_CONFIRM))
      wait_phase_count++;
  }
  EXPECT_EQ(wait_phase_count, 1u)
      << "WAIT_DISCOVER_CONFIRM must still fire exactly once, even though try 1 never reached the listen";
}

TEST(PairingHelpers, DiscoverConfirm_DelayFeedingWdtChunksInThousandMsSteps) {
  TestableComponent comp;
  comp.initialized_ = true;
  MockRadio radio;
  comp.radio_ = &radio;
  memcpy(comp.node_id_, test::OWN_ID, NODE_ID_SIZE);
  comp.tuning_.pairing_key_init_delay_ms = 2500;

  const uint8_t device_bytes[NODE_ID_SIZE] = {test::DST_ID[0], test::DST_ID[1], test::DST_ID[2]};
  pairing::PairingContext context;
  memcpy(context.device.node_id, device_bytes, NODE_ID_SIZE);

  IoFrame ack{};
  ASSERT_TRUE(create_discover_confirm_ack(ack, device_bytes, comp.node_id_));
  radio.queue_rx(frame_to_rx_packet(ack));

  esphome::test_hal::reset_delays();
  EXPECT_EQ(comp.pairing_engine_.run_discover_confirm_step_(context), pairing::DiscoverConfirmResult::ACKED);

  // The 0x2C's channel check (ADR 0133) waits in 1 ms readings first; the pause itself is what is chunked.
  std::vector<uint32_t> pause_chunks;
  for (const uint32_t delay_ms : esphome::test_hal::recorded_delays()) {
    if (delay_ms > CHANNEL_CHECK_READING_GAP_MS)
      pause_chunks.push_back(delay_ms);
  }
  EXPECT_EQ(pause_chunks, (std::vector<uint32_t>{1000, 1000, 500}))
      << "a 2500 ms pause should be chunked into feed-wdt steps of at most 1000 ms each";
}

// ============================================================================
// Directed pairing start frames reuse the discovery preamble the device answered
// ============================================================================

namespace {

/// Preamble of every transmitted frame carrying `cmd`, in transmit order.
std::vector<uint16_t> tx_preambles_for(const MockRadio &radio, uint8_t cmd) {
  std::vector<uint16_t> preambles;
  const auto &sent = radio.get_sent_data();
  for (size_t i = 0; i < sent.size(); i++) {
    if (sent[i].size() > FRAME_CMD_OFFSET && sent[i][FRAME_CMD_OFFSET] == cmd)
      preambles.push_back(radio.get_tx_configs()[i].preamble_len);
  }
  return preambles;
}

/// Queue a full, successful fast-turnaround pairing conversation with a device that reports itself
/// low-power in its 0x29, so the power-class rule alone would pick MOCK_WAKE_PREAMBLE for its 0x2C.
void queue_low_power_device_pairing(MockRadio &radio, const uint8_t hub[NODE_ID_SIZE],
                                    const uint8_t device[NODE_ID_SIZE]) {
  IoFrame discover_resp{};
  // 0xDD: the Multi Information Byte with the power-save bits set to low power.
  ASSERT_TRUE(
      create_discover_resp(discover_resp, device, hub, DeviceType::ROLLER_SHUTTER, 0, MANUFACTURER_VELUX, 0xDD));
  radio.queue_rx(frame_to_rx_packet(discover_resp));
  IoFrame confirm_ack{};
  ASSERT_TRUE(create_discover_confirm_ack(confirm_ack, device, hub));
  radio.queue_rx(frame_to_rx_packet(confirm_ack));
  uint8_t challenge[HMAC_SIZE] = {0x01, 0x02, 0x03, 0x04, 0x05, 0x06};
  radio.queue_rx(frame_to_rx_packet(build_key_challenge(device, hub, challenge)));
  radio.queue_rx(frame_to_rx_packet(build_key_confirm(device, hub)));
}

}  // namespace

namespace {

/// Run a full pairing with a low-power device and return the preamble of every START frame it sent,
/// keyed by command, for a component whose tuning the caller prepared.
struct PairingPreambles {
  std::vector<uint16_t> discover, confirm, key_init, set_config;
};

PairingPreambles pair_low_power_device(TestableComponent &comp, MockRadio &radio) {
  comp.initialized_ = true;
  comp.radio_ = &radio;
  memcpy(comp.node_id_, test::OWN_ID, NODE_ID_SIZE);
  memcpy(comp.system_key_, test::TEST_SYSTEM_KEY, AES_KEY_SIZE);
  queue_low_power_device_pairing(radio, comp.node_id_, test::DST_ID);
  EXPECT_TRUE(comp.discover_and_pair_());
  return {tx_preambles_for(radio, CMD_DISCOVER_REQ), tx_preambles_for(radio, CMD_DISCOVER_CONFIRM),
          tx_preambles_for(radio, CMD_KEY_INIT), tx_preambles_for(radio, CMD_SET_CONFIG1)};
}

void expect_all(const std::vector<uint16_t> &preambles, uint16_t expected, const char *what) {
  ASSERT_FALSE(preambles.empty()) << what;
  for (uint16_t preamble : preambles)
    EXPECT_EQ(preamble, expected) << what;
}

}  // namespace

TEST(PairingHelpers, DiscoveryAndPairingStartFramesFollowTheDriverStartPreamble) {
  // The start preamble is a duration (ADR 0097): the default 10 ms is 48 B on this raw-stream
  // radio, and a tuned 5 ms is 24 B; discovery and the frames after it follow it either way.
  for (const uint16_t start_preamble : {MOCK_START_PREAMBLE, static_cast<uint16_t>(24)}) {
    TestableComponent comp;
    MockRadio radio;
    comp.tuning_.start_preamble_ms = mock_preamble_ms(start_preamble);
    ASSERT_FALSE(comp.tuning_.pairing_discovery_preamble_set);

    const PairingPreambles sent = pair_low_power_device(comp, radio);

    expect_all(sent.discover, start_preamble, "discovery broadcast");
    // A low-power target would otherwise take the wake-up burst for 0x2C/0x31/0x6F; the cap keeps
    // them at the length the discovery was answered at.
    expect_all(sent.confirm, start_preamble, "0x2C");
    expect_all(sent.key_init, start_preamble, "0x31");
    expect_all(sent.set_config, start_preamble, "0x6F");
  }
}

TEST(PairingHelpers, TunedDiscoveryPreambleWinsOverTheStartPreamble) {
  for (const uint16_t tuned : {static_cast<uint16_t>(24), TEST_LONG_PREAMBLE_BYTES}) {
    TestableComponent comp;
    MockRadio radio;
    comp.tuning_.start_preamble_ms = mock_preamble_ms(48);
    comp.tuning_.pairing_discovery_preamble_ms = mock_preamble_ms(tuned);
    comp.tuning_.pairing_discovery_preamble_set = true;

    const PairingPreambles sent = pair_low_power_device(comp, radio);

    expect_all(sent.discover, tuned, "discovery broadcast");
    expect_all(sent.confirm, tuned, "0x2C follows the tuned value, 1024 included");
    expect_all(sent.set_config, tuned, "0x6F");
  }
}

TEST(PairingHelpers, LowPowerDiscoveryWithoutATunedPreambleUsesTheWakeUpPreamble) {
  TestableComponent comp;
  MockRadio radio;
  comp.tuning_.start_preamble_ms = mock_preamble_ms(32);
  comp.tuning_.pairing_discovery_low_power = true;

  const PairingPreambles sent = pair_low_power_device(comp, radio);

  expect_all(sent.discover, mock_preamble_bytes(comp.tuning_.low_power_wake_ms), "discovery with the low-power flag");
  expect_all(sent.confirm, MOCK_WAKE_PREAMBLE, "0x2C to a low-power target keeps the wake-up preamble");
}

TEST(PairingHelpers, DirectedStartFramesUseShorterDiscoveryPreamble) {
  TestableComponent comp;
  comp.initialized_ = true;
  MockRadio radio;
  comp.radio_ = &radio;
  memcpy(comp.node_id_, test::OWN_ID, NODE_ID_SIZE);
  memcpy(comp.system_key_, test::TEST_SYSTEM_KEY, AES_KEY_SIZE);
  comp.tuning_.pairing_discovery_preamble_ms = mock_preamble_ms(32);
  comp.tuning_.pairing_discovery_preamble_set = true;
  queue_low_power_device_pairing(radio, comp.node_id_, test::DST_ID);

  ASSERT_TRUE(comp.discover_and_pair_());

  EXPECT_EQ(tx_preambles_for(radio, CMD_DISCOVER_REQ), (std::vector<uint16_t>{32}));
  EXPECT_EQ(tx_preambles_for(radio, CMD_DISCOVER_CONFIRM), (std::vector<uint16_t>{32}))
      << "the low-power target's 0x2C must not use a longer preamble than the discovery it answered";
  EXPECT_EQ(tx_preambles_for(radio, CMD_KEY_INIT), (std::vector<uint16_t>{32}));
  const std::vector<uint16_t> config = tx_preambles_for(radio, CMD_SET_CONFIG1);
  ASSERT_FALSE(config.empty());
  for (uint16_t preamble : config)
    EXPECT_EQ(preamble, 32u) << "every 0x6F retry uses the shortened preamble";
  EXPECT_EQ(tx_preambles_for(radio, CMD_KEY_TRANSFER), (std::vector<uint16_t>{radio.response_preamble()}))
      << "continuation frames keep the driver's response preamble";

  IoFrame first_confirm{};
  for (const auto &raw : radio.get_sent_data()) {
    if (raw.size() > FRAME_CMD_OFFSET && raw[FRAME_CMD_OFFSET] == CMD_DISCOVER_CONFIRM) {
      ASSERT_TRUE(parse(raw.data(), static_cast<uint8_t>(raw.size()), first_confirm));
      break;
    }
  }
  EXPECT_EQ(first_confirm.ctrl1, CTRL1_LOW_POWER) << "only the preamble changes, not the frame bytes";
}

TEST(PairingHelpers, SlowTurnaroundKeyInitRetriggerUsesShorterDiscoveryPreamble) {
  TestableComponent comp;
  comp.initialized_ = true;
  MockRadioSX1262 radio;
  comp.radio_ = &radio;
  memcpy(comp.node_id_, test::OWN_ID, NODE_ID_SIZE);
  memcpy(comp.system_key_, test::TEST_SYSTEM_KEY, AES_KEY_SIZE);
  comp.tuning_.pairing_discovery_preamble_ms = mock_preamble_ms(32);
  comp.tuning_.pairing_discovery_preamble_set = true;

  pairing::PairingContext context;
  memcpy(context.device.node_id, test::DST_ID, NODE_ID_SIZE);
  uint8_t challenge[HMAC_SIZE] = {0x01, 0x02, 0x03, 0x04, 0x05, 0x06};
  radio.queue_rx(frame_to_rx_packet(build_key_challenge(test::DST_ID, comp.node_id_, challenge)));
  // Nothing more: the 0x33 is never heard, so the slow-turnaround loop re-sends the key-init.

  EXPECT_FALSE(comp.pairing_engine_.run_key_exchange_phase_(context));

  const std::vector<uint16_t> key_inits = tx_preambles_for(radio, CMD_KEY_INIT);
  ASSERT_EQ(key_inits.size(), 3u) << "initial key-init plus two re-triggers";
  for (uint16_t preamble : key_inits)
    EXPECT_EQ(preamble, 32u);
}
