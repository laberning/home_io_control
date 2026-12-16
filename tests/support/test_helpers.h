#pragma once

#include <gtest/gtest.h>

#include "hub_core.h"
#include "hub_rig.h"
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

// Build a 7-byte CMD_LIMITATION_STATUS_RESP, the window's answer to the entry read: `[status] [value hi] [value lo]
// 00 00 [originator] [time]` (see LimitationEntry in proto_codecs.h).
inline IoFrame make_limitation_entry_reply(const uint8_t dst[3], const uint8_t device[3], uint16_t value_raw,
                                           uint8_t originator = 0, uint8_t time_raw = 0, uint8_t status_byte = 0) {
  IoFrame frame{};
  init_frame(frame, true, false, true, false);
  set_dst(frame, dst);
  set_src(frame, device);
  const uint8_t data[LIMITATION_ENTRY_RESP_DATA_SIZE] = {
      status_byte, static_cast<uint8_t>(value_raw >> 8), static_cast<uint8_t>(value_raw & 0xFF), 0x00, 0x00, originator,
      time_raw};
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
  using PairingEngine::report_paired_;
};

/// The hub with its protected members opened (see hub_rig.h); the name tests have long used for it.
using TestableHubComponent = TestableHub;

/// The hub of the RX-path tests, shared by hub_core_test.cpp (exchange-internal filtering) and hub_status_test.cpp
/// (status, remote-activity and link-health handling).
using RxTestableComponent = TestableHub;

/// Build a RadioRxPacket from a constructed IoFrame, received on @p freq_hz.
inline RadioRxPacket frame_to_rx_packet(const IoFrame &frame, uint32_t freq_hz = FREQ_CH2) {
  RadioRxPacket pkt{};
  pkt.len = serialize(frame, pkt.data, sizeof(pkt.data));
  pkt.freq_hz = freq_hz;
  return pkt;
}

/// Build a RadioRxPacket from a constructed IoFrame, received on channel 2.
inline RadioRxPacket make_rx_packet(const IoFrame &frame) { return frame_to_rx_packet(frame); }

/// Create a minimal RX-test component with one registered device ("054E17") and a mock radio.
inline void setup_rx_test_component(RxTestableComponent &comp, MockRadio &radio) {
  static const uint8_t node_id[NODE_ID_SIZE] = {0xC0, 0xFF, 0xEE};
  static const uint8_t key[] = {0x5B, 0x8E, 0x21, 0xF7, 0x6C, 0x0A, 0x93, 0x4D,
                                0x18, 0xF5, 0xA2, 0xE9, 0xB3, 0x17, 0xC6, 0xD0};
  start_hub(comp, radio, node_id, key);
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
