#pragma once

#include <gtest/gtest.h>

#include "hub_core.h"
#include "proto_frame.h"
#include "proto_commands.h"
#include "proto_crypto.h"
#include "../stubs/radio_test_common.h"

#include <cstring>
#include <vector>

#include "esphome/core/application.h"

namespace test {
using namespace esphome::home_io_control;

// Byte 0 of a status reply as real devices send it: a result code of 0 over execution state 4 (executing)
// or 5 (done). Every captured status reply carries one of the two (with a result code above 0 on some
// devices, such as 0x2C and 0x2D).
constexpr uint8_t STATUS_BYTE_MOVING = 0x04;
constexpr uint8_t STATUS_BYTE_AT_REST = 0x05;

// Node identifiers (non-zero, not all-ones)
const uint8_t OWN_ID[3] = {0x11, 0x22, 0x33};
const uint8_t DST_ID[3] = {0x44, 0x55, 0x66};
const uint8_t FOREIGN_ID[3] = {0x77, 0x88, 0x99};

// Crypto test values (6-byte challenge, 16-byte system key)
const uint8_t TEST_CHALLENGE[6] = {0x01, 0x23, 0x45, 0x67, 0x89, 0xAB};
// "corpus key" — the one well-known key shared by the entire test suite and the
// golden-frame corpus (tests/corpus/README.md); re-keyed own-hardware captures are rewritten
// to verify under this value so no real system key is ever committed. Community-supplied
// captures are never re-keyed — they carry `key: unknown` and are never HMAC-verified against
// this value; only the maintainer's own hardware qualifies for `--rekey`.
const uint8_t TEST_SYSTEM_KEY[16] = {0xDE, 0xCA, 0xFC, 0x0F, 0xFE, 0xE0, 0xFF, 0x1C,
                                     0xEB, 0xAD, 0xBE, 0xEF, 0xF0, 0x0D, 0xBA, 0x11};

// Build a standard execute command frame (start frame, not end) for the given position (0-100).
/// Give a stored device a kind and resolve its features, as the registry and the INFO2 path do.
/// Writing `type` / `subtype` directly leaves the features of the previous kind in place.
inline void set_kind(IoDevice &dev, DeviceType type, uint8_t subtype = 0) {
  dev.type = type;
  dev.subtype = subtype;
  resolve_device_features(dev);
}

/// The same for a kind of product that shares its type and subtype with others (a model).
inline void set_kind(IoDevice &dev, DeviceType type, uint8_t subtype, DeviceModel model) {
  dev.model = model;
  set_kind(dev, type, subtype);
}

/// A water heater's record with nothing read yet, its capabilities as the hub resolves them for the kind.
inline IoDevice water_heater_record() {
  IoDevice dev;
  set_kind(dev, DeviceType::DOMESTIC_HOT_WATER);
  return dev;
}

/// The node id the hub tests give their one registered device (key "ABC123").
const uint8_t DEVICE_ABC123_ID[3] = {0xAB, 0xC1, 0x23};

/// A frame from the device `src` to `dst` carrying `cmd` and `payload`, as a reply on air has it.
inline IoFrame make_device_reply(const uint8_t dst[3], uint8_t cmd, const std::vector<uint8_t> &payload,
                                 const uint8_t src[3]) {
  IoFrame frame{};
  init_frame(frame, true, false, true, false);
  set_dst(frame, dst);
  set_src(frame, src);
  EXPECT_TRUE(set_cmd(frame, cmd, payload.data(), static_cast<uint8_t>(payload.size())));
  return frame;
}

inline IoFrame make_execute(uint8_t position) {
  IoFrame frame{};
  create_execute_position(frame, OWN_ID, DST_ID, true, position);
  return frame;
}

// Build a key-init command frame.
inline IoFrame make_key_init() {
  IoFrame frame{};
  create_key_init(frame, OWN_ID, DST_ID);
  return frame;
}

// Build a generic frame. Arguments order: src, dst, command, payload length.
inline IoFrame make_frame(const uint8_t src[3], const uint8_t dst[3], uint8_t cmd, uint8_t data_len) {
  IoFrame frame{};
  std::memcpy(frame.src, src, NODE_ID_SIZE);
  std::memcpy(frame.dst, dst, NODE_ID_SIZE);
  frame.cmd = cmd;
  frame.data_len = data_len;
  return frame;
}

/// A remote's 1W frame to all devices: @p cmd with the parameter block @p params, then a rolling sequence and a
/// placeholder MAC (nothing on the receive path checks it), so the data length is params + ONEWAY_TRAILER_SIZE.
inline IoFrame make_oneway_signed_frame(const uint8_t src[3], uint8_t cmd, const std::vector<uint8_t> &params,
                                        uint16_t sequence = 0x1234) {
  static constexpr uint8_t ALL_DEVICES[NODE_ID_SIZE] = {0x00, 0x00, 0x3F};
  IoFrame frame{};
  init_frame(frame, /*is_2w=*/false, /*start=*/true, /*end=*/true, /*low_power=*/false);
  set_src(frame, src);
  set_dst(frame, ALL_DEVICES);
  std::vector<uint8_t> data = params;
  data.push_back(static_cast<uint8_t>(sequence >> 8));
  data.push_back(static_cast<uint8_t>(sequence & 0xFF));
  data.insert(data.end(), HMAC_SIZE, 0xA5);
  EXPECT_TRUE(set_cmd(frame, cmd, data.data(), static_cast<uint8_t>(data.size())));
  return frame;
}

/// The temperature report of the layout in issue #282: command 0x80, `D1 7F 01 0F tt tt`, sequence, MAC.
inline IoFrame make_oneway_temperature_report(const uint8_t src[3], uint16_t sequence = 0x1234) {
  return make_oneway_signed_frame(src, ONEWAY_TEMPERATURE_REPORT_CMD, {0xD1, 0x7F, 0x01, 0x0F, 0x00, 0xD2}, sequence);
}

// Build a CMD_LIMITATION_STATUS_RESP from `device` to `dst`, carrying the assumed data layout
// `[status] [value hi] [value lo] [originator] [time]` (see LimitationStatus in proto_codecs.h).
inline IoFrame make_limitation_reply(const uint8_t dst[3], const uint8_t device[3], uint16_t value_raw,
                                     uint8_t originator = 0, uint8_t time_raw = 0, uint8_t status_byte = 0) {
  IoFrame frame{};
  init_frame(frame, true, false, true, false);
  set_dst(frame, dst);
  set_src(frame, device);
  const uint8_t data[LIMITATION_RESP_DATA_SIZE] = {status_byte, static_cast<uint8_t>(value_raw >> 8),
                                                   static_cast<uint8_t>(value_raw & 0xFF), originator, time_raw};
  set_cmd(frame, CMD_LIMITATION_STATUS_RESP, data, sizeof(data));
  return frame;
}

/// Burn `n` calls to esphome::micros() without caring about the return values. Legacy-clock-mode
/// only: micros() advances by one per *call* there, not per unit of real time, so a test that
/// needs a real deadline (e.g. HOP_TIME_US, RX_HOP_HOLDOFF_US) to elapse has to spend that many
/// calls, not that many microseconds. A test on a ManualClock (tests/include/esphome/core/hal.h)
/// should use test_clock::advance_us()/advance_ms() instead, which are exact and O(1); this
/// remains for the driver tests that must stay on the legacy clock (a busy-poll loop under a
/// manual clock that never advances on its own would spin until the clock's own guard aborts it).
inline void burn_micros(uint32_t n) {
  for (uint32_t i = 0; i < n; i++)
    (void) esphome::micros();
}

/// PairingEngine subclass that promotes protected phase helpers to public.
///
/// Used by the pairing test suite as a shadow member in TestableComponent so
/// tests can script individual phases (discovery, key exchange, confirm wait)
/// without going through the discover_and_pair() orchestrator.
class TestablePairingEngine : public PairingEngine {
 public:
  using PairingEngine::PairingEngine;
  using PairingEngine::run_discovery_phase_;
  using PairingEngine::run_discover_confirm_step_;
  using PairingEngine::run_key_exchange_phase_;
  using PairingEngine::resend_key_init_;
  using PairingEngine::finalize_pairing_configuration_;
  using PairingEngine::wait_for_discovery_response_;
  using PairingEngine::wait_for_discover_confirm_ack_;
  using PairingEngine::wait_for_key_challenge_;
  using PairingEngine::wait_for_key_confirm_;
  using PairingEngine::verify_device_holds_key_;
  using PairingEngine::register_pulled_key_devices_;
};

/// Hub subclass exposing protected members and methods for unit tests.
///
/// Use in place of IOHomeControlComponent in tests that need to inject a mock
/// radio, preset node-ID/key, or call internal helper methods without setup().
/// All promoted members/methods remain protected in the production hub.
class TestableHubComponent : public IOHomeControlComponent {
 public:
  /// Give the hub its radio the way setup() does: the hub is the radio's state listener, and the first loop() pass
  /// reports the state the radio starts in. The caller still owns the radio.
  void attach_radio(RadioDriver *radio) {
    this->radio_ = radio;
    radio->set_state_listener(this);
    this->radio_state_dirty_ = true;
  }

  using IOHomeControlComponent::discover_and_pair_;
  using IOHomeControlComponent::request_device_reading_;
  using IOHomeControlComponent::set_device_position_;
  using IOHomeControlComponent::initialized_;
  using IOHomeControlComponent::busy_;
  using IOHomeControlComponent::radio_;
  using IOHomeControlComponent::radio_state_dirty_;
  using IOHomeControlComponent::idle_loop_;
  using IOHomeControlComponent::radio_failure_reason_;
  using IOHomeControlComponent::warn_if_blocking_over_;
  using IOHomeControlComponent::node_id_;
  using IOHomeControlComponent::system_key_;
  using IOHomeControlComponent::tuning_;
  using IOHomeControlComponent::convert_legacy_preamble_bytes_;
  using IOHomeControlComponent::start_initialized_radio_;
  using IOHomeControlComponent::select_and_construct_radio_;
  using IOHomeControlComponent::wifi_centre_hz;
  using IOHomeControlComponent::log_wifi_coexistence_hint_;
  using IOHomeControlComponent::wifi_hint_done_;
  using IOHomeControlComponent::op_queue_;
  using IOHomeControlComponent::poll_policy_;
  using IOHomeControlComponent::exchange_engine_;
  using IOHomeControlComponent::pairing_engine_;
  using IOHomeControlComponent::transmit_frame_;
  using IOHomeControlComponent::process_received_packet_;
  using IOHomeControlComponent::key_extraction_;
  using IOHomeControlComponent::key_extraction_awaiting_reply_;
  using IOHomeControlComponent::oneway_key_adoption_;
  using IOHomeControlComponent::update_device_status_;
  using IOHomeControlComponent::notify_device_update_;
  using IOHomeControlComponent::begin_status_poll_tracking_;
  using IOHomeControlComponent::settle_ended_status_tracking_;
  using IOHomeControlComponent::send_and_receive_;
  using IOHomeControlComponent::process_pending_operation_;
  using IOHomeControlComponent::authenticate_request_;
  using IOHomeControlComponent::register_management_actions_;
  using IOHomeControlComponent::oneway_receiver_;
  using IOHomeControlComponent::defer_background_poll_;
  using IOHomeControlComponent::background_radio_allowed_;
  using IOHomeControlComponent::transfer_reader_;
  using IOHomeControlComponent::device_reading_poll_policy_;
  using IOHomeControlComponent::apply_device_reading_answer_;
  using IOHomeControlComponent::make_heater_controller_hub_;
  using IOHomeControlComponent::device_reading_key;
  using IOHomeControlComponent::act_on_foreign_frame_;
  using IOHomeControlComponent::request_device_status_;
#ifdef IOHOME_LR1121_FIRMWARE_UPDATE
  // The LR1121 feature moved to the Lr1121FirmwareUpdateController collaborator (F5). Its state
  // and describe_*/debug_lines are reached through comp.lr1121_firmware_update_.<x>; the hub keeps
  // thin forwarders for the two setup()-called entry points, promoted here as before.
  using IOHomeControlComponent::lr1121_firmware_update_;
  using IOHomeControlComponent::run_lr1121_boot_time_bootloader_read_;
  using IOHomeControlComponent::cache_lr1121_flash_verdict_;
#endif
};

/// Hub subclass for RX-path tests: exposes process_received_packet_/update_device_status_ plus
/// the node ID/system key/radio/queue/poll-policy state a full RX dispatch touches. Shared by
/// hub_core_test.cpp (exchange-internal filtering) and hub_status_test.cpp (status/remote-
/// activity/link-health handling) — both drive real frames through the same RX entry points.
class RxTestableComponent : public IOHomeControlComponent {
 public:
  using IOHomeControlComponent::process_received_packet_;
  using IOHomeControlComponent::update_device_status_;
  using IOHomeControlComponent::node_id_;
  using IOHomeControlComponent::system_key_;
  using IOHomeControlComponent::initialized_;
  using IOHomeControlComponent::radio_;
  using IOHomeControlComponent::idle_loop_;
  using IOHomeControlComponent::op_queue_;
  using IOHomeControlComponent::poll_policy_;
  using IOHomeControlComponent::oneway_receiver_;
};

/// Build a RadioRxPacket from a constructed IoFrame.
inline RadioRxPacket make_rx_packet(const IoFrame &frame) {
  RadioRxPacket pkt{};
  pkt.len = serialize(frame, pkt.data, sizeof(pkt.data));
  pkt.freq_hz = FREQ_CH2;
  return pkt;
}

/// Create a minimal RX-test component with one registered device ("054E17") and a mock radio.
inline void setup_rx_test_component(RxTestableComponent &comp, MockRadio &radio) {
  comp.node_id_[0] = 0xC0;
  comp.node_id_[1] = 0xFF;
  comp.node_id_[2] = 0xEE;
  static const uint8_t key[] = {0x5B, 0x8E, 0x21, 0xF7, 0x6C, 0x0A, 0x93, 0x4D,
                                0x18, 0xF5, 0xA2, 0xE9, 0xB3, 0x17, 0xC6, 0xD0};
  std::memcpy(comp.system_key_, key, AES_KEY_SIZE);
  comp.initialized_ = true;
  comp.radio_ = &radio;
  comp.add_device("054E17");
}

/// Pack a device type/subtype pair into the shared 2-byte metadata layout (used by GetInfo2Resp
/// and discovery-response frames).
inline void encode_device_metadata(DeviceType type, uint8_t subtype, uint8_t *payload) {
  payload[0] = static_cast<uint8_t>(static_cast<uint8_t>(type) >> DEVICE_TYPE_LOW_BITS_SHIFT);
  payload[1] = static_cast<uint8_t>(subtype | ((static_cast<uint8_t>(type) & ((1U << DEVICE_TYPE_LOW_BITS_SHIFT) - 1U))
                                               << DEVICE_TYPE_HIGH_BITS_SHIFT));
}

/// Let the key-extraction responder's pending discovery answer have its slot: fire the timer that
/// transmits the 0x29. No-op when none is pending.
template<typename Hub> void fire_discover_reply(Hub &comp) {
  if (const auto pending = esphome::test_scheduler::pending(&comp, "key_extraction_discover_reply"))
    pending->fire();
}

}  // namespace test
