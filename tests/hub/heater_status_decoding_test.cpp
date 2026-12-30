/// @file heater_status_decoding_test.cpp
/// @brief HeaterController: what the status answer of a level, temperature, register or water heater stores
/// (HeaterControllerFixture).

#include "heater_controller.h"
#include "payload_frame.h"
#include "reading_store.h"
#include "water_heater_values.h"
#include "decisions_status.h"
#include "proto_codecs.h"
#include "proto_commands.h"
#include "device_readings.h"
#include "device_dhw.h"
#include "proto_frame.h"
#include "device_heating.h"
#include "device_heating_profiles.h"
#include "proto_private_registers.h"

#include "heater_controller_fixture.h"
#include "heater_controller_helpers.h"

#include <array>
#include <cmath>
#include <functional>
#include <vector>

using namespace esphome::home_io_control;
using namespace heater_controller_test;

// === Decoding a status answer ===

TEST(HeaterStatusDecoding, ALevelHeaterKeepsTheLevelTheReplyCarries) {
  IoDevice dev;
  test::set_kind(dev, DeviceType::ELECTRICAL_HEATER, 0);

  // A level heater reads the current field; the target field is not looked at.
  const auto current = test::main_parameter_bytes(heating_level_main_parameter(heating_level::ECO));
  const auto target = test::main_parameter_bytes(heating_level_main_parameter(heating_level::COMFORT));
  apply_heating_main_parameter("ABC123", dev, target, current);

  EXPECT_EQ(test::wire_read(dev, DeviceReading::HEATING_LEVEL), heating_level::ECO);
  EXPECT_TRUE(std::isnan(test::number_read(dev, DeviceReading::STATUS_SETPOINT))) << "a level is no setpoint";
  EXPECT_TRUE(std::isnan(test::number_read(dev, DeviceReading::STATUS_ROOM_TEMPERATURE)))
      << "a level heater has no room temperature in its status";
}

TEST(HeaterStatusDecoding, APilotWireInterfaceTakesNoLevelFromItsStatus) {
  // The interface's status carries no level (issue #228: the one answered read had 0xC800), so even a main parameter
  // that decodes as one is not kept: neither the card nor a sensor shows it.
  IoDevice dev;
  test::set_kind(dev, DeviceType::ELECTRICAL_HEATER, 0, DeviceModel::PILOT_WIRE_INTERFACE);

  const auto eco = test::main_parameter_bytes(heating_level_main_parameter(heating_level::ECO));
  const auto closed = test::main_parameter_bytes(0xC800);
  apply_heating_main_parameter("ABC123", dev, eco, eco);
  apply_heating_main_parameter("ABC123", dev, closed, closed);

  EXPECT_EQ(test::wire_read(dev, DeviceReading::HEATING_LEVEL), -1);
  EXPECT_TRUE(std::isnan(test::number_read(dev, DeviceReading::STATUS_SETPOINT)));
}

namespace {

/// The two bytes of the main parameter that encode @p celsius over the device's range.
std::array<uint8_t, 2> temperature_bytes(const IoDevice &dev, float celsius) {
  uint16_t mp = 0;
  EXPECT_TRUE(encode_temperature_main_parameter(celsius, dev.temperature_range_min_c, dev.temperature_range_max_c, mp));
  return test::main_parameter_bytes(mp);
}

/// The two temperature heaters: a thermostat and a generic heat pump.
constexpr DeviceType TEMPERATURE_HEATERS[] = {DeviceType::HEATING_TEMPERATURE_INTERFACE, DeviceType::HEAT_PUMP};

}  // namespace

TEST(HeaterStatusDecoding, ATemperatureHeaterTakesTheSetpointFromTheTargetFieldAndTheRoomFromTheCurrentField) {
  for (const DeviceType type : TEMPERATURE_HEATERS) {
    IoDevice dev;
    test::set_kind(dev, type, 0);
    test::store_reading(dev, DeviceReading::HEATING_LEVEL, 3);

    apply_heating_main_parameter("ABC123", dev, temperature_bytes(dev, 21.0F), temperature_bytes(dev, 18.5F));

    EXPECT_NEAR(test::number_read(dev, DeviceReading::STATUS_SETPOINT), 21.0F, 0.1F);
    EXPECT_NEAR(test::number_read(dev, DeviceReading::STATUS_ROOM_TEMPERATURE), 18.5F, 0.1F);
    EXPECT_EQ(test::wire_read(dev, DeviceReading::HEATING_LEVEL), -1) << "a plain temperature clears a stale alias";
    EXPECT_TRUE(std::isnan(test::number_read(dev, DeviceReading::SETPOINT)))
        << "the status setpoint is not the comfort-setpoint register";
  }
}

TEST(HeaterStatusDecoding, ATemperatureHeaterTakesTheAliasFromTheTargetFieldOnly) {
  for (const DeviceType type : TEMPERATURE_HEATERS) {
    IoDevice dev;
    test::set_kind(dev, type, 0);
    test::store_reading(dev, DeviceReading::STATUS_SETPOINT, 19.0F);
    const auto alias = test::main_parameter_bytes(0xD80E);

    apply_heating_main_parameter("ABC123", dev, alias, temperature_bytes(dev, 18.0F));
    EXPECT_EQ(test::wire_read(dev, DeviceReading::HEATING_LEVEL), 0x0E);
    EXPECT_FLOAT_EQ(test::number_read(dev, DeviceReading::STATUS_SETPOINT), 19.0F) << "an alias says no temperature";
    EXPECT_NEAR(test::number_read(dev, DeviceReading::STATUS_ROOM_TEMPERATURE), 18.0F, 0.1F);

    // An alias in the current field is no preset and no room temperature.
    clear_reading(dev, DeviceReading::HEATING_LEVEL);
    apply_heating_main_parameter("ABC123", dev, temperature_bytes(dev, 20.0F), alias);
    EXPECT_EQ(test::wire_read(dev, DeviceReading::HEATING_LEVEL), -1);
    EXPECT_TRUE(std::isnan(test::number_read(dev, DeviceReading::STATUS_ROOM_TEMPERATURE)));
    EXPECT_NEAR(test::number_read(dev, DeviceReading::STATUS_SETPOINT), 20.0F, 0.1F);
  }
}

TEST(HeaterStatusDecoding, ASpecialValueInTheTargetFieldLeavesTheTargetAndTheCurrentFieldNeverStandsInForIt) {
  for (const DeviceType type : TEMPERATURE_HEATERS) {
    for (const uint16_t special : {0xD100, 0xD200, 0xD300, 0xD400, 0xD8FF}) {
      IoDevice dev;
      test::set_kind(dev, type, 0);
      test::store_reading(dev, DeviceReading::STATUS_SETPOINT, 19.0F);
      const auto answers = [&dev] {
        return reading_answers(dev, DeviceReading::STATUS_SETPOINT) +
               reading_answers(dev, DeviceReading::HEATING_LEVEL);  // 0xD8FF is an alias to a heat pump
      };
      const int before = answers();

      apply_heating_main_parameter("ABC123", dev, test::main_parameter_bytes(special), temperature_bytes(dev, 17.0F));

      EXPECT_EQ(answers(), before + 1) << "but it is an answer (ADR 0179)";

      EXPECT_FLOAT_EQ(test::number_read(dev, DeviceReading::STATUS_SETPOINT), 19.0F)
          << "the target stays as it was, the room temperature is not the target (0x" << std::hex << special << ")";
      EXPECT_NEAR(test::number_read(dev, DeviceReading::STATUS_ROOM_TEMPERATURE), 17.0F, 0.1F);
    }
  }
}

TEST(HeaterStatusDecoding, AStatusWithoutALevelKeepsTheLevelOfALevelHeaterAndIsAnAnswer) {
  IoDevice dev;
  test::set_kind(dev, DeviceType::ELECTRICAL_HEATER, 0);
  test::store_reading(dev, DeviceReading::HEATING_LEVEL, heating_level::ECO);
  const uint8_t answers = reading_answers(dev, DeviceReading::HEATING_LEVEL);
  const auto no_level = test::main_parameter_bytes(0xD400);

  apply_heating_main_parameter("ABC123", dev, no_level, no_level);

  EXPECT_EQ(test::wire_read(dev, DeviceReading::HEATING_LEVEL), heating_level::ECO);
  EXPECT_EQ(reading_answers(dev, DeviceReading::HEATING_LEVEL), answers + 1) << "ADR 0179";
}

TEST(HeaterStatusDecoding, ASpecialValueInTheCurrentFieldShowsNoRoomTemperatureAndTheTargetNeverStandsInForIt) {
  for (const DeviceType type : TEMPERATURE_HEATERS) {
    for (const uint16_t special : {0xD100, 0xD200, 0xD300, 0xD400, 0xD80E, 0xFFFF}) {
      IoDevice dev;
      test::set_kind(dev, type, 0);
      test::store_reading(dev, DeviceReading::STATUS_ROOM_TEMPERATURE, 17.0F);

      apply_heating_main_parameter("ABC123", dev, temperature_bytes(dev, 21.0F), test::main_parameter_bytes(special));

      EXPECT_TRUE(std::isnan(test::number_read(dev, DeviceReading::STATUS_ROOM_TEMPERATURE)))
          << "a lost room temperature is cleared, not kept (0x" << std::hex << special << ")";
      EXPECT_NEAR(test::number_read(dev, DeviceReading::STATUS_SETPOINT), 21.0F, 0.1F);
    }
  }
}

TEST(HeaterStatusDecoding, TheRoomTemperatureUsesTheDevicesRangeAndIsNotLimitedByTheTargetsLimits) {
  IoDevice dev;
  test::set_kind(dev, DeviceType::HEATING_TEMPERATURE_INTERFACE, 0);
  dev.temperature_range_min_c = 0.0F;
  dev.temperature_range_max_c = 40.0F;

  // 2 C is below the card's lowest target (5 C): still a room temperature.
  apply_heating_main_parameter("ABC123", dev, temperature_bytes(dev, 25.0F), temperature_bytes(dev, 2.0F));
  EXPECT_NEAR(test::number_read(dev, DeviceReading::STATUS_ROOM_TEMPERATURE), 2.0F, 0.1F);
  EXPECT_NEAR(test::number_read(dev, DeviceReading::STATUS_SETPOINT), 25.0F, 0.1F);

  // The scale is the YAML range: the same bytes mean another temperature over another range.
  apply_heating_main_parameter("ABC123", dev, temperature_bytes(dev, 25.0F), temperature_bytes(dev, 38.0F));
  EXPECT_NEAR(test::number_read(dev, DeviceReading::STATUS_ROOM_TEMPERATURE), 38.0F, 0.1F)
      << "above the card's highest target (30 C)";
}

TEST(HeaterStatusDecoding, ARegisterHeaterAndADeviceWithoutAProfileAreLeftAlone) {
  const auto bytes = test::main_parameter_bytes(0x1234);
  IoDevice radiator;
  test::set_kind(radiator, DeviceType::ELECTRICAL_HEATER, 1);
  apply_heating_main_parameter("ABC123", radiator, bytes, bytes);
  EXPECT_EQ(test::wire_read(radiator, DeviceReading::HEATING_LEVEL), -1);
  EXPECT_TRUE(std::isnan(test::number_read(radiator, DeviceReading::STATUS_SETPOINT)));

  IoDevice cover;
  test::set_kind(cover, DeviceType::ROLLER_SHUTTER, 0);
  apply_heating_main_parameter("ABC123", cover, bytes, bytes);
  EXPECT_EQ(test::wire_read(cover, DeviceReading::HEATING_LEVEL), -1);
  EXPECT_TRUE(std::isnan(test::number_read(cover, DeviceReading::STATUS_SETPOINT)));
}

TEST(HeaterStatusDecoding, AWaterHeaterStatusReplyGivesTheTargetCapabilitiesAndBoostAndAway) {
  IoDevice dev = test::water_heater_record();
  IoFrame frame{};
  const uint8_t payload[] = {0x05,
                             0x00,
                             0xA1,
                             0xE8,
                             DHW_STATUS_FPI1,
                             DHW_STATUS_FPI2,
                             0x00,
                             0x00,
                             static_cast<uint8_t>(DHW_CAPABILITY_BOOST >> 8U),
                             static_cast<uint8_t>(DHW_CAPABILITY_BOOST),
                             static_cast<uint8_t>(DHW_OPERATING_MODE_BOOST_ON >> 8U),
                             static_cast<uint8_t>(DHW_OPERATING_MODE_BOOST_ON)};
  set_cmd(frame, CMD_PRIVATE_RESP, payload, sizeof(payload));

  apply_dhw_status_reply("ABC123", dev, frame, true);

  EXPECT_FLOAT_EQ(test::water_heater_values(dev).target_c, 54.0F);
  EXPECT_EQ(test::water_heater_values(dev).capabilities, DHW_CAPABILITY_BOOST);
  EXPECT_EQ(test::water_heater_values(dev).boost, 1);
  EXPECT_EQ(test::water_heater_values(dev).away, 0);
}

TEST(HeaterStatusDecoding, TheAckOfAnExecuteIsNotDecodedAndANonTemperatureLeavesTheTargetUnknown) {
  IoDevice dev = test::water_heater_record();
  test::seed_water_heater(dev, {.target_c = 54.0F});
  IoFrame frame{};
  const uint8_t payload[] = {0x2D, 0x00, 0xD8, 0x12, 0x00, 0x00};
  set_cmd(frame, CMD_PRIVATE_RESP, payload, sizeof(payload));

  apply_dhw_status_reply("ABC123", dev, frame, false);
  EXPECT_FLOAT_EQ(test::water_heater_values(dev).target_c, 54.0F)
      << "an EXECUTE ack echoes the request and carries no report";

  const uint8_t answers = reading_answers(dev, DeviceReading::HOT_WATER_TARGET);
  apply_dhw_status_reply("ABC123", dev, frame, true);
  EXPECT_TRUE(std::isnan(test::water_heater_values(dev).target_c)) << "an alias is not a target temperature";
  EXPECT_NE(reading_answers(dev, DeviceReading::HOT_WATER_TARGET), answers) << "but it is an answer (ADR 0179)";
}

TEST(HeaterStatusDecoding, AnExplorerV4ReadsAwayFromItsMainParameterAndBoostFromItsOwnField) {
  IoDevice dev;
  test::set_kind(dev, DeviceType::DOMESTIC_HOT_WATER, 0, DeviceModel::EXPLORER_V4);
  // The poll's status reads as the heater answered them (pull request #246): FP10, FP15 800C and FP16 follow the
  // main parameter.
  const auto reply = [](uint8_t mp_high, uint8_t fp16_high) {
    return test::make_payload_frame(CMD_PRIVATE_RESP, {0x05, 0x00, mp_high, 0x00, DHW_STATUS_FPI1, DHW_STATUS_FPI2,
                                                       0x00, 0x00, 0x80, 0x0C, fp16_high, 0x00});
  };

  // Away: main parameter 0000, FP16 4900 as at rest.
  test::apply_status_reply(dev, reply(0x00, 0x49));
  EXPECT_EQ(test::water_heater_values(dev).away, 1);
  EXPECT_EQ(test::water_heater_values(dev).boost, 0);
  EXPECT_FLOAT_EQ(test::water_heater_values(dev).target_c, 20.0F) << "what the heater reports; the card hides it";

  // A boost: the 62 C it heats to, FP16 4A00.
  test::apply_status_reply(dev, reply(0xA8, 0x4A));
  EXPECT_EQ(test::water_heater_values(dev).away, 0);
  EXPECT_EQ(test::water_heater_values(dev).boost, 1);
  EXPECT_FLOAT_EQ(test::water_heater_values(dev).target_c, 62.0F);

  // At rest: its 55 C target, FP16 4900.
  test::apply_status_reply(dev, reply(0x8C, 0x49));
  EXPECT_EQ(test::water_heater_values(dev).away, 0);
  EXPECT_EQ(test::water_heater_values(dev).boost, 0);
  EXPECT_FLOAT_EQ(test::water_heater_values(dev).target_c, 55.0F);
}
