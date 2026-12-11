#pragma once

/// @file management_test_fixture.h
/// @brief Shared fixture for the management-action and diagnostic-probe tests.
///
/// TestableManagementComponent exposes the hub's ManagementActions collaborator;
/// setup_component() gives a component one registered device ("ABC123") on a MockRadio. Both test files include this
/// header.

#include "hub_core.h"
#include "proto_commands.h"
#include "proto_crypto.h"
#include "proto_frame.h"

#include "test_helpers.h"
#include "stubs/radio_test_common.h"

#include <cstring>

namespace management_test {

using namespace esphome::home_io_control;

/// The hub with its protected members opened (hub_rig.h); the management tests and the heater suites name it so.
using TestableManagementComponent = test::TestableHub;

inline void setup_component(TestableManagementComponent &component, MockRadio &radio) {
  static const uint8_t node_id[NODE_ID_SIZE] = {0xC0, 0xFF, 0xEE};
  static const uint8_t key[] = {0xD1, 0x74, 0x34, 0x93, 0xFA, 0x94, 0x38, 0x45,
                                0xAC, 0x43, 0x50, 0xEE, 0xFF, 0x34, 0x29, 0x34};
  test::start_hub(component, radio, node_id, key);
  // Small window so scan_paired_devices() tests don't spend thousands of no-op host-test
  // iterations waiting out the default 2000 ms discovery window: in host tests millis()
  // advances by exactly 1 per call.
  component.tuning_.pairing_discovery_wait_ms = 20;
  component.add_device("ABC123");
}

/// Arguments that make every action of the table fail without touching the radio on an uninitialised hub: an ID no
/// registry holds for the device actions, a handle no `oneway_controllers:` identity has for the 1W ones.
inline ManagementArgs refused_arguments(const ManagementActionRow &row) {
  ManagementArgs args(row.arg_names.size(), "1");
  if (!args.empty())
    args[0] = std::string(row.name).starts_with("oneway_") ? "nope" : "123456";
  return args;
}

inline RadioRxPacket frame_to_packet(const IoFrame &frame) {
  RadioRxPacket packet{};
  packet.len = serialize(frame, packet.data, sizeof(packet.data));
  packet.freq_hz = FREQ_CH2;
  return packet;
}

inline IoFrame make_error_response(const uint8_t dst[3], uint8_t result_code) {
  IoFrame frame{};
  init_frame(frame, true, false, true, false);
  const uint8_t device_node_id[3] = {0xAB, 0xC1, 0x23};
  set_dst(frame, dst);
  set_src(frame, device_node_id);
  uint8_t payload[1] = {result_code};
  set_cmd(frame, CMD_ERROR_RESP, payload, sizeof(payload));
  return frame;
}

inline void make_climate_device(TestableManagementComponent &component) {
  auto *dev = component.get_device("ABC123");
  ASSERT_NE(dev, nullptr);
  test::set_kind(*dev, DeviceType::ELECTRICAL_HEATER, 1);
}

}  // namespace management_test
