/// @file hot_water_calypso_extra_readings_test.cpp
/// @brief The operating hours, the air temperature, the evaporator temperature, the tank size and the anti-legionella
/// setting of the Atlantic Calypso heat pumps: which kinds carry which capability, that the poll reads them only for an
/// entity that asks, and how the evaporator register decodes. The values are those the Connecte answered (issue #198,
/// corpus `atlantic_calypso_exchange_register_read`) and the wall-mounted unit's display (issue #313).

#include "device_features.h"
#include "device_heating.h"
#include "device_readings.h"
#include "device_types.h"
#include "reading_store.h"
#include "test_helpers.h"

#include <gtest/gtest.h>

#include <cmath>
#include <vector>

using namespace esphome::home_io_control;

namespace {

/// A water heater record of one model of the domestic hot water kind (no model: the Connecte and the wall-mounted
/// unit).
IoDevice water_heater_of(DeviceModel model) {
  IoDevice dev;
  dev.entity_class = DeviceCapabilityClass::WATER_HEATER;
  test::set_kind(dev, DeviceType::DOMESTIC_HOT_WATER, 0, model);
  return dev;
}

/// The device after it has read one register reply.
IoDevice read_with(DeviceModel model, DeviceRegister fn, const std::vector<uint8_t> &value) {
  IoDevice dev = water_heater_of(model);
  EXPECT_TRUE(store_register_reply(dev, fn, value));
  return dev;
}

/// Declare an entity for a reading as the hub does (HeaterController::enable_device_reading()): the register is
/// asked for, whichever slice of it the entity shows.
void ask(IoDevice &dev, DeviceReading reading) {
  for (const DeviceRegister fn : reading_polled_registers(*find_device_reading(reading)))
    ask_register_reading(dev, fn);
}

constexpr DeviceReading EXTRA_READINGS[] = {
    DeviceReading::HOT_WATER_HEAT_PUMP_HOURS, DeviceReading::HOT_WATER_ELECTRIC_BACKUP_HOURS,
    DeviceReading::HOT_WATER_AIR_TEMPERATURE, DeviceReading::HOT_WATER_EVAPORATOR_TEMPERATURE,
    DeviceReading::HOT_WATER_TOP_TEMPERATURE};

}  // namespace

// === Who has which capability ===

TEST(CalypsoExtraReadings, TheNormalEntryHasTheHoursTheAirAndTheEvaporatorAndNotTheTopOfTheTank) {
  const DeviceFeatures features = device_features(DeviceType::DOMESTIC_HOT_WATER, 0, DeviceModel::NONE);
  EXPECT_TRUE(has_feature(features, DeviceFeature::HOT_WATER_HOURS_AND_AIR));
  EXPECT_TRUE(has_feature(features, DeviceFeature::HOT_WATER_EVAPORATOR_PROBE));
  EXPECT_FALSE(has_feature(features, DeviceFeature::HOT_WATER_TOP_PROBE)) << "the Connecte answers 0x18 empty";
}

TEST(CalypsoExtraReadings, TheSplitHasTheHoursTheAirAndTheTopAndNotTheEvaporator) {
  const DeviceFeatures features = device_features(DeviceType::DOMESTIC_HOT_WATER, 0, DeviceModel::CALYPSO_SPLIT);
  EXPECT_TRUE(has_feature(features, DeviceFeature::HOT_WATER_HOURS_AND_AIR));
  EXPECT_TRUE(has_feature(features, DeviceFeature::HOT_WATER_TOP_PROBE));
  EXPECT_FALSE(has_feature(features, DeviceFeature::HOT_WATER_EVAPORATOR_PROBE)) << "the Split answers 0x1B empty";
}

TEST(CalypsoExtraReadings, TheExplorerAndTheElectricStorageHeaterHaveNoneOfThemUntilSomeoneHasReadThem) {
  for (const DeviceModel model : {DeviceModel::EXPLORER_V4, DeviceModel::ELECTRIC_WATER_HEATER}) {
    const DeviceFeatures features = device_features(DeviceType::DOMESTIC_HOT_WATER, 0, model);
    EXPECT_FALSE(has_feature(features, DeviceFeature::HOT_WATER_HOURS_AND_AIR)) << static_cast<int>(model);
    EXPECT_FALSE(has_feature(features, DeviceFeature::HOT_WATER_TOP_PROBE)) << static_cast<int>(model);
    EXPECT_FALSE(has_feature(features, DeviceFeature::HOT_WATER_EVAPORATOR_PROBE)) << static_cast<int>(model);
    const IoDevice dev = water_heater_of(model);
    for (const DeviceReading reading : EXTRA_READINGS)
      EXPECT_FALSE(device_can_have_reading(dev, *find_device_reading(reading)))
          << static_cast<int>(model) << " " << static_cast<int>(reading);
  }
}

TEST(CalypsoExtraReadings, EachReadingBelongsToTheKindsThatCarryItsCapability) {
  const IoDevice normal = water_heater_of(DeviceModel::NONE);
  const IoDevice split = water_heater_of(DeviceModel::CALYPSO_SPLIT);
  const struct {
    DeviceReading reading;
    bool normal;
    bool split;
  } expected[] = {
      {DeviceReading::HOT_WATER_HEAT_PUMP_HOURS, true, true},
      {DeviceReading::HOT_WATER_ELECTRIC_BACKUP_HOURS, true, true},
      {DeviceReading::HOT_WATER_AIR_TEMPERATURE, true, true},
      {DeviceReading::HOT_WATER_EVAPORATOR_TEMPERATURE, true, false},
      {DeviceReading::HOT_WATER_TOP_TEMPERATURE, false, true},
  };
  for (const auto &row : expected) {
    EXPECT_EQ(device_can_have_reading(normal, *find_device_reading(row.reading)), row.normal)
        << static_cast<int>(row.reading);
    EXPECT_EQ(device_can_have_reading(split, *find_device_reading(row.reading)), row.split)
        << static_cast<int>(row.reading);
  }
}

// === Read only when an entity asks ===

TEST(CalypsoExtraReadings, ThePollReadsNoneOfThemUntilAnEntityAsksAndNeverForTheEveryPollPhase) {
  IoDevice dev = water_heater_of(DeviceModel::NONE);
  for (const DeviceReading reading : EXTRA_READINGS)
    EXPECT_EQ(find_device_reading(reading)->poll, ReadingPoll::WHEN_ASKED) << static_cast<int>(reading);
  EXPECT_EQ(test::polled_registers(dev, ReadingPoll::EVERY_POLL),
            (std::vector<DeviceRegister>{DeviceRegister::DHW_WATER_TEMPERATURE, DeviceRegister::DHW_MODE,
                                         DeviceRegister::DHW_HEATING, DeviceRegister::DHW_BOOST_DURATION,
                                         DeviceRegister::DHW_AWAY_DURATION, DeviceRegister::DHW_ENERGY}));
  EXPECT_TRUE(test::polled_registers(dev, ReadingPoll::WHEN_ASKED).empty()) << "nothing declared, nothing read";
}

TEST(CalypsoExtraReadings, AnAskedReadingIsReadOnceForTheRegisterItsSlicesShare) {
  IoDevice dev = water_heater_of(DeviceModel::NONE);
  ask(dev, DeviceReading::HOT_WATER_ELECTRIC_BACKUP_HOURS);
  EXPECT_EQ(test::polled_registers(dev, ReadingPoll::WHEN_ASKED),
            (std::vector<DeviceRegister>{DeviceRegister::DHW_OPERATING_HOURS}));
  ask(dev, DeviceReading::HOT_WATER_EVAPORATOR_TEMPERATURE);
  ask(dev, DeviceReading::HOT_WATER_AIR_TEMPERATURE);
  EXPECT_EQ(
      test::polled_registers(dev, ReadingPoll::WHEN_ASKED),
      (std::vector<DeviceRegister>{DeviceRegister::DHW_AIR_TEMPERATURE, DeviceRegister::DHW_EVAPORATOR_TEMPERATURE,
                                   DeviceRegister::DHW_OPERATING_HOURS}));
}

TEST(CalypsoExtraReadings, AReadingThatTheKindLacksIsNotReadEvenWhenAsked) {
  IoDevice split = water_heater_of(DeviceModel::CALYPSO_SPLIT);
  ask(split, DeviceReading::HOT_WATER_EVAPORATOR_TEMPERATURE);
  EXPECT_TRUE(test::polled_registers(split, ReadingPoll::WHEN_ASKED).empty());
  IoDevice normal = water_heater_of(DeviceModel::NONE);
  ask(normal, DeviceReading::HOT_WATER_TOP_TEMPERATURE);
  EXPECT_TRUE(test::polled_registers(normal, ReadingPoll::WHEN_ASKED).empty());
}

TEST(CalypsoExtraReadings, ARegisterThatAnsweredEmptyIsNotAskedAgain) {
  IoDevice dev = water_heater_of(DeviceModel::NONE);
  ask(dev, DeviceReading::HOT_WATER_EVAPORATOR_TEMPERATURE);
  mark_register_reading_absent(dev, DeviceRegister::DHW_EVAPORATOR_TEMPERATURE);
  EXPECT_TRUE(test::polled_registers(dev, ReadingPoll::WHEN_ASKED).empty());
}

// === The evaporator register ===

TEST(CalypsoExtraReadings, TheEvaporatorIsSignedTenthsInTheFirstTwoBytesAndFallsWhileTheHeatPumpRuns) {
  // The Connecte's answers with the heat pump idle and running (issue #198): 10.7 and 7.8.
  EXPECT_FLOAT_EQ(test::number_read(read_with(DeviceModel::NONE, DeviceRegister::DHW_EVAPORATOR_TEMPERATURE,
                                              {0x00, 0x6B, 0xFF, 0x8C, 0x02, 0x5F}),
                                    DeviceReading::HOT_WATER_EVAPORATOR_TEMPERATURE),
                  10.7F);
  EXPECT_FLOAT_EQ(test::number_read(read_with(DeviceModel::NONE, DeviceRegister::DHW_EVAPORATOR_TEMPERATURE,
                                              {0x00, 0x4E, 0xFF, 0x8C, 0x02, 0x5F}),
                                    DeviceReading::HOT_WATER_EVAPORATOR_TEMPERATURE),
                  7.8F);
  // The wall-mounted unit's display agreed with 00 AC (issue #313): 17.2.
  EXPECT_FLOAT_EQ(test::number_read(read_with(DeviceModel::NONE, DeviceRegister::DHW_EVAPORATOR_TEMPERATURE,
                                              {0x00, 0xAC, 0xFF, 0xBD, 0x01, 0xAD}),
                                    DeviceReading::HOT_WATER_EVAPORATOR_TEMPERATURE),
                  17.2F);
}

TEST(CalypsoExtraReadings, AnEvaporatorBelowZeroIsNegative) {
  // The lowest value of the same display, -6.7 as `FF BD`, read as the first value.
  EXPECT_FLOAT_EQ(test::number_read(read_with(DeviceModel::NONE, DeviceRegister::DHW_EVAPORATOR_TEMPERATURE,
                                              {0xFF, 0xBD, 0x00, 0xAC, 0x01, 0xAD}),
                                    DeviceReading::HOT_WATER_EVAPORATOR_TEMPERATURE),
                  -6.7F);
}

TEST(CalypsoExtraReadings, AShortOrEmptyEvaporatorReplyHoldsNoValue) {
  IoDevice dev = water_heater_of(DeviceModel::NONE);
  EXPECT_FALSE(store_register_reply(dev, DeviceRegister::DHW_EVAPORATOR_TEMPERATURE, std::vector<uint8_t>{0x00}));
  EXPECT_FALSE(store_register_reply(dev, DeviceRegister::DHW_EVAPORATOR_TEMPERATURE, std::vector<uint8_t>{}));
  EXPECT_TRUE(std::isnan(test::number_read(dev, DeviceReading::HOT_WATER_EVAPORATOR_TEMPERATURE)));
}

// === The hours and the air on the normal entry ===

TEST(CalypsoExtraReadings, TheConnectesHoursAndAirDecodeAsTheSplitsDo) {
  // The Connecte's answers (issue #198): 0x1012 = 4114 hours of the heat pump, none of the element; 11.7 degrees.
  const IoDevice hours = read_with(DeviceModel::NONE, DeviceRegister::DHW_OPERATING_HOURS, {0x10, 0x12, 0x00, 0x00});
  EXPECT_FLOAT_EQ(test::number_read(hours, DeviceReading::HOT_WATER_HEAT_PUMP_HOURS), 4114.0F);
  EXPECT_FLOAT_EQ(test::number_read(hours, DeviceReading::HOT_WATER_ELECTRIC_BACKUP_HOURS), 0.0F);
  EXPECT_FLOAT_EQ(test::number_read(read_with(DeviceModel::NONE, DeviceRegister::DHW_AIR_TEMPERATURE,
                                              {0x00, 0x75, 0xFF, 0xF2, 0x01, 0x69}),
                                    DeviceReading::HOT_WATER_AIR_TEMPERATURE),
                  11.7F);
}

// === The tank size and the anti-legionella setting ===

TEST(CalypsoExtraReadings, EveryHeatPumpWaterHeaterHasTheTankSizeAndTheAntiLegionellaSettingOnceAsked) {
  for (const DeviceModel model : {DeviceModel::NONE, DeviceModel::CALYPSO_SPLIT, DeviceModel::EXPLORER_V4}) {
    IoDevice dev = water_heater_of(model);
    EXPECT_TRUE(test::polled_registers(dev, ReadingPoll::WHEN_ASKED).empty()) << static_cast<int>(model);
    ask(dev, DeviceReading::HOT_WATER_TANK_SIZE);
    ask(dev, DeviceReading::HOT_WATER_ANTI_LEGIONELLA);
    EXPECT_EQ(test::polled_registers(dev, ReadingPoll::WHEN_ASKED),
              (std::vector<DeviceRegister>{DeviceRegister::DHW_ANTI_LEGIONELLA, DeviceRegister::DHW_TANK_SIZE}))
        << static_cast<int>(model);
  }
}

TEST(CalypsoExtraReadings, TheElectricStorageHeaterHasNoTankSize) {
  IoDevice dev = water_heater_of(DeviceModel::ELECTRIC_WATER_HEATER);
  EXPECT_FALSE(device_can_have_reading(dev, *find_device_reading(DeviceReading::HOT_WATER_TANK_SIZE)));
  ask(dev, DeviceReading::HOT_WATER_TANK_SIZE);
  EXPECT_TRUE(test::polled_registers(dev, ReadingPoll::WHEN_ASKED).empty());
}

TEST(CalypsoExtraReadings, TheWallMountedUnitsTankIsOneHundredLitresAndTheSplitsSettingTwoCycles) {
  // Both values match the owner's heaters (issue #313).
  EXPECT_FLOAT_EQ(test::number_read(read_with(DeviceModel::NONE, DeviceRegister::DHW_TANK_SIZE, {0x00, 0x64}),
                                    DeviceReading::HOT_WATER_TANK_SIZE),
                  100.0F);
  EXPECT_FLOAT_EQ(test::number_read(read_with(DeviceModel::CALYPSO_SPLIT, DeviceRegister::DHW_ANTI_LEGIONELLA, {0x02}),
                                    DeviceReading::HOT_WATER_ANTI_LEGIONELLA),
                  2.0F);
}

TEST(CalypsoExtraReadings, AnExplorerThatAnswersTheTankSizeEmptyIsNotAskedAgain) {
  IoDevice dev = water_heater_of(DeviceModel::EXPLORER_V4);
  ask(dev, DeviceReading::HOT_WATER_TANK_SIZE);
  mark_register_reading_absent(dev, DeviceRegister::DHW_TANK_SIZE);
  EXPECT_TRUE(test::polled_registers(dev, ReadingPoll::WHEN_ASKED).empty());
}
