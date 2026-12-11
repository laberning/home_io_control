/// @file device_model_test.cpp
/// @brief Tests for device_model.h: the names of cover commands, battery states and travel speeds, the
/// discovery-answer decode into a device record, the position and tilt report decode and the defaults of a new device
/// record.

#include "device_model.h"
#include "device_readings.h"
#include "proto_constants.h"
#include "proto_frame.h"

#include <gtest/gtest.h>

#include <cstring>
#include <string>

using namespace esphome::home_io_control;

TEST(DeviceModel, CoverCommandNameLookup) {
  EXPECT_STREQ(cover_command_name(CoverCommand::STOP), "STOP");
  EXPECT_STREQ(cover_command_name(CoverCommand::FAVORITE), "FAVORITE");
  EXPECT_STREQ(cover_command_name(CoverCommand::VENT), "VENT");
  EXPECT_STREQ(cover_command_name(CoverCommand::PARTIAL), "PARTIAL");
  EXPECT_STREQ(cover_command_name(CoverCommand::PEDESTRIAN), "PEDESTRIAN");
  EXPECT_STREQ(cover_command_name(CoverCommand::FORCE_OPEN), "FORCE_OPEN");
}

TEST(DeviceModel, BatteryStateNameLookup) {
  EXPECT_STREQ(battery_state_name(BatteryState::NOT_REPORTED), "not_reported");
  EXPECT_STREQ(battery_state_name(BatteryState::LOW_CHARGE), "low");
  EXPECT_STREQ(battery_state_name(BatteryState::NORMAL_CHARGE), "normal");
  EXPECT_STREQ(battery_state_name(BatteryState::FULL_CHARGE), "full");
}

TEST(DeviceModel, TravelSpeedNamesAreTheYamlValues) {
  // cover.py's TRAVEL_SPEEDS uses the same three names, so the select's state reads back as YAML.
  EXPECT_STREQ(travel_speed_name(TravelSpeed::MOTOR_DEFAULT), "default");
  EXPECT_STREQ(travel_speed_name(TravelSpeed::SILENT), "silent");
  EXPECT_STREQ(travel_speed_name(TravelSpeed::FAST), "fast");
}

TEST(DeviceModel, ParseTravelSpeedAcceptsOnlyTheThreeNames) {
  TravelSpeed speed = TravelSpeed::FAST;
  EXPECT_TRUE(parse_travel_speed("default", speed));
  EXPECT_EQ(speed, TravelSpeed::MOTOR_DEFAULT);
  EXPECT_TRUE(parse_travel_speed("silent", speed));
  EXPECT_EQ(speed, TravelSpeed::SILENT);
  EXPECT_TRUE(parse_travel_speed("fast", speed));
  EXPECT_EQ(speed, TravelSpeed::FAST);
  EXPECT_FALSE(parse_travel_speed("Fast", speed));
  EXPECT_FALSE(parse_travel_speed("", speed));
  EXPECT_EQ(speed, TravelSpeed::FAST) << "a failed parse leaves the speed alone";
}

TEST(DeviceModel, NewDeviceTravelsAtTheMotorsOwnSpeed) {
  EXPECT_EQ(IoDevice{}.travel_speed, TravelSpeed::MOTOR_DEFAULT)
      << "a cover without travel_speed: gets the short frame, with no speed block";
}

TEST(DeviceModel, DecodeBatteryStateReadsBitsFiveAndSix) {
  EXPECT_EQ(decode_battery_state(0x00), BatteryState::NOT_REPORTED);
  EXPECT_EQ(decode_battery_state(0x20), BatteryState::LOW_CHARGE);
  EXPECT_EQ(decode_battery_state(0x40), BatteryState::NORMAL_CHARGE);
  EXPECT_EQ(decode_battery_state(0x60), BatteryState::FULL_CHARGE);
}

TEST(DeviceModel, DecodeBatteryStateIgnoresTheOtherBits) {
  // Seen on real devices: 0x61 (RS100 Solar EXECUTE ack, bit 0 undecoded) and 0x80 (mains Sunea,
  // STATUS_EXPECTED).
  EXPECT_EQ(decode_battery_state(0x61), BatteryState::FULL_CHARGE);
  EXPECT_EQ(decode_battery_state(0x80), BatteryState::NOT_REPORTED);
  EXPECT_EQ(decode_battery_state(0x9F), BatteryState::NOT_REPORTED);
}

TEST(DeviceModel, NewDeviceStartsWithNoBatteryReported) {
  EXPECT_EQ(battery_state_of(IoDevice{}), BatteryState::NOT_REPORTED);
}

TEST(DeviceModel, DecodeTiltReport) {
  // STATUS_POS_MAX = 0xC800 = 51200, tilt_raw = 0 → closed (100 - 0) = 100% tilt → 100
  EXPECT_FLOAT_EQ(decode_tilt_report(0), 100.0f) << "tilt_raw=0 should decode to 100% (fully closed in tilt)";

  // tilt_raw = STATUS_POS_MAX → open (100 - 100) = 0% tilt → 0
  EXPECT_FLOAT_EQ(decode_tilt_report(STATUS_POS_MAX), 0.0f)
      << "tilt_raw=STATUS_POS_MAX should decode to 0% (fully open in tilt)";

  // tilt_raw = STATUS_POS_MAX / 2 → halfway: 100 - 50 = 50%
  EXPECT_FLOAT_EQ(decode_tilt_report(STATUS_POS_MAX / 2), 50.0f)
      << "tilt_raw=half should decode to 50% (mid position in tilt)";

  // tilt_raw > STATUS_POS_MAX → UNKNOWN_POSITION
  EXPECT_FLOAT_EQ(decode_tilt_report(STATUS_POS_MAX + 1), UNKNOWN_POSITION)
      << "tilt_raw exceeding max should return UNKNOWN_POSITION";
}

// ============================================================================
// decode_discovery_response tests
// ============================================================================
// Payload bytes match the real somfy_awning_discovery_spe_paired_rollcall corpus fixture
// (04 00 30 E1 F2 02 CC FC 03): a CMD_DISCOVER_SPE_RESP with the full 9-byte
// DISCOVERY_RESP_FULL_SIZE layout, identical to a CMD_DISCOVER_RESP payload.

TEST(DeviceModel, DecodeDiscoveryResponseFullPayload) {
  IoFrame frame{};
  init_frame(frame, true, true, true, false);
  frame.src[0] = 0x30;
  frame.src[1] = 0xE1;
  frame.src[2] = 0xF2;
  frame.dst[0] = 0x00;
  frame.dst[1] = 0x00;
  frame.dst[2] = 0x3B;
  frame.cmd = CMD_DISCOVER_SPE_RESP;
  const uint8_t payload[] = {0x04, 0x00, 0x30, 0xE1, 0xF2, 0x02, 0xCC, 0xFC, 0x03};
  memcpy(frame.data, payload, sizeof(payload));
  frame.data_len = sizeof(payload);

  IoDevice device{};
  std::string device_id;
  DiscoveryResponseInfo info = decode_discovery_response(frame, device, device_id);

  EXPECT_TRUE(info.metadata_complete);
  EXPECT_TRUE(info.has_extended);
  EXPECT_EQ(device.type, DeviceType::HORIZONTAL_AWNING);
  EXPECT_EQ(device.subtype, 0u);
  EXPECT_EQ(device_id, "30E1F2");
  EXPECT_EQ(info.backbone[0], 0x30);
  EXPECT_EQ(info.backbone[1], 0xE1);
  EXPECT_EQ(info.backbone[2], 0xF2);
  EXPECT_EQ(info.manufacturer, MANUFACTURER_SOMFY);
  EXPECT_EQ(info.flags, 0xCC);
  EXPECT_EQ(info.timestamp, 0xFC03);
  EXPECT_EQ(device.position, UNKNOWN_POSITION);
  EXPECT_EQ(device.target, UNKNOWN_POSITION);
  EXPECT_TRUE(device.is_stopped);
}

TEST(DeviceModel, DecodeDiscoveryResponseTruncatedPayload) {
  IoFrame frame{};
  init_frame(frame, true, true, true, false);
  frame.src[0] = 0x9D;
  frame.src[1] = 0x60;
  frame.src[2] = 0x85;
  frame.cmd = CMD_DISCOVER_SPE_RESP;
  frame.data[0] = 0x04;
  frame.data[1] = 0x00;
  frame.data_len = DEVICE_METADATA_SIZE;  // 2 bytes: type/subtype only, no extended fields

  IoDevice device{};
  std::string device_id;
  DiscoveryResponseInfo info = decode_discovery_response(frame, device, device_id);

  EXPECT_TRUE(info.metadata_complete);
  EXPECT_FALSE(info.has_extended);
  EXPECT_EQ(device.type, DeviceType::HORIZONTAL_AWNING);
  EXPECT_EQ(device_id, "9D6085");
}

TEST(DeviceModel, DecodeDiscoveryResponseEmptyPayload) {
  IoFrame frame{};
  init_frame(frame, true, true, true, false);
  frame.src[0] = 0x11;
  frame.src[1] = 0x22;
  frame.src[2] = 0x33;
  frame.cmd = CMD_DISCOVER_SPE_RESP;
  frame.data_len = 0;

  IoDevice device{};
  std::string device_id;
  DiscoveryResponseInfo info = decode_discovery_response(frame, device, device_id);

  EXPECT_FALSE(info.metadata_complete);
  EXPECT_FALSE(info.has_extended);
  EXPECT_EQ(device.type, DeviceType::UNKNOWN);
  EXPECT_EQ(device.subtype, 0u);
  EXPECT_FALSE(device.inverted);
  EXPECT_EQ(device_id, "112233");
}

TEST(DeviceModel, StatusPositionDecoding) {
  float target = UNKNOWN_POSITION;
  float position = UNKNOWN_POSITION;

  decode_position_report(STATUS_POS_MAX, STATUS_POS_MAX / 2, false, target, position);
  EXPECT_FLOAT_EQ(target, 100.0f) << "max target raw value should decode to 100 percent";
  EXPECT_FLOAT_EQ(position, 50.0f) << "half current raw value should decode to 50 percent";

  decode_position_report(STATUS_POS_MAX / 4, STATUS_POS_MAX + 1, true, target, position);
  EXPECT_FLOAT_EQ(target, 25.0f) << "quarter target raw value should decode to 25 percent";
  EXPECT_FLOAT_EQ(position, 25.0f) << "stopped device with invalid current raw value should fall back to target";

  decode_position_report(POS_UNKNOWN << 8, STATUS_POS_MAX / 2, true, target, position);
  EXPECT_FLOAT_EQ(target, 50.0f) << "marker target should fall back to current position when stopped";
  EXPECT_FLOAT_EQ(position, 50.0f) << "valid current raw value should still decode normally";

  decode_position_report(STATUS_POS_MAX + 1, STATUS_POS_MAX + 1, false, target, position);
  EXPECT_FLOAT_EQ(target, UNKNOWN_POSITION) << "invalid target raw value should stay unknown";
  EXPECT_FLOAT_EQ(position, UNKNOWN_POSITION) << "invalid current raw value should stay unknown while moving";
}

TEST(DeviceModel, ReachedTargetTolerance) {
  EXPECT_TRUE(has_reached_target_position(50.0f, 50.1f))
      << "small differences inside tolerance should count as reached";
  EXPECT_FALSE(has_reached_target_position(50.0f, 51.0f)) << "larger differences should not count as reached";
  EXPECT_FALSE(has_reached_target_position(UNKNOWN_POSITION, 50.0f)) << "unknown target should never count as reached";
}
