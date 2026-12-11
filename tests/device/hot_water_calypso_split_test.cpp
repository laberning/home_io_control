/// @file hot_water_calypso_split_test.cpp
/// @brief The Atlantic Calypso Split V2 as a model of the domestic hot water heater (issue #308): its capabilities,
/// the readings that are its three extra registers, the heating register without the heat pump bytes, and the
/// absence of a target. The replies are the bytes the reporter's heater answered (corpus
/// `atlantic_calypso_exchange_split_v2_register_read`); the states the logs do not hold are written out here with the
/// values the reporter gave.

#include "device_dhw.h"
#include "device_readings.h"
#include "device_types.h"
#include "device_heating.h"
#include "reading_store.h"
#include "test_helpers.h"
#include "water_heater_values.h"

#include <gtest/gtest.h>

#include <cmath>
#include <vector>

using namespace esphome::home_io_control;

namespace {

/// An Atlantic Calypso Split V2's record, its capabilities as the hub resolves them for the model.
IoDevice calypso_split() {
  IoDevice dev;
  dev.entity_class = DeviceCapabilityClass::WATER_HEATER;
  test::set_kind(dev, DeviceType::DOMESTIC_HOT_WATER, 0, DeviceModel::CALYPSO_SPLIT);
  return dev;
}

/// The device after it has read one register reply.
IoDevice read_with(DeviceRegister fn, const std::vector<uint8_t> &value) {
  IoDevice dev = calypso_split();
  EXPECT_TRUE(store_register_reply(dev, fn, value));
  return dev;
}

}  // namespace

// === The model row ===

TEST(CalypsoSplit, ItsModelIsDeclaredByNameUnderTheWaterHeaterKindAndTheCalypsoWithoutAModelIsUnchanged) {
  const DeviceTypeInfo *row = find_device_model_info(DeviceType::DOMESTIC_HOT_WATER, 0, DeviceModel::CALYPSO_SPLIT);
  ASSERT_NE(row, nullptr);
  EXPECT_STREQ(row->name, "calypso_split");
  EXPECT_FALSE(has_feature(device_features(DeviceType::DOMESTIC_HOT_WATER, 0, DeviceModel::NONE),
                           DeviceFeature::HOT_WATER_SPLIT_REGISTERS));
  EXPECT_TRUE(has_feature(device_features(DeviceType::DOMESTIC_HOT_WATER, 0, DeviceModel::NONE),
                          DeviceFeature::HOT_WATER_REPORTS_HEAT_PUMP));
}

TEST(CalypsoSplit, ItHasTheCalypsosMapModeBoostAndAwayAndNoHeatPumpFlagAndNoTarget) {
  const IoDevice dev = calypso_split();
  for (const DeviceFeature kept : {DeviceFeature::WATER_HEATER, DeviceFeature::HOT_WATER_REGISTERS_CALYPSO,
                                   DeviceFeature::HOT_WATER_OPERATING_MODE_WORD, DeviceFeature::HOT_WATER_BOOST_FP16,
                                   DeviceFeature::HOT_WATER_AWAY_FP16, DeviceFeature::HOT_WATER_SPLIT_REGISTERS,
                                   DeviceFeature::HOT_WATER_NO_TARGET})
    EXPECT_TRUE(has_feature(dev.features, kept)) << static_cast<int>(kept);
  EXPECT_FALSE(has_feature(dev.features, DeviceFeature::HOT_WATER_REPORTS_HEAT_PUMP));
  EXPECT_EQ(device_reading_row(dev, DeviceReading::HOT_WATER_TARGET), nullptr) << "no scale is known for it";
  const DeviceReadingRow *boost = device_reading_row(dev, DeviceReading::HOT_WATER_BOOST);
  ASSERT_NE(boost, nullptr);
  EXPECT_STREQ(boost->name, "hot_water_boost") << "the Calypso's FP16 boost, not the Explorer V4's inverted one";
  const DeviceReadingRow *away = device_reading_row(dev, DeviceReading::HOT_WATER_AWAY);
  ASSERT_NE(away, nullptr);
  EXPECT_STREQ(away->name, "hot_water_away");
}

TEST(CalypsoSplit, OnlyTheCalypsoAndTheExplorerCarryTheHeatPumpFlag) {
  const IoDevice split = calypso_split();
  EXPECT_FALSE(device_can_have_reading(split, *find_device_reading(DeviceReading::HOT_WATER_HEAT_PUMP)));
  EXPECT_TRUE(device_can_have_reading(split, *find_device_reading(DeviceReading::HOT_WATER_HEATING)))
      << "it reports whether it heats";
  for (const DeviceModel model : {DeviceModel::NONE, DeviceModel::EXPLORER_V4}) {
    IoDevice dev;
    test::set_kind(dev, DeviceType::DOMESTIC_HOT_WATER, 0, model);
    EXPECT_TRUE(device_can_have_reading(dev, *find_device_reading(DeviceReading::HOT_WATER_HEAT_PUMP)))
        << static_cast<int>(model);
    EXPECT_FALSE(device_can_have_reading(dev, *find_device_reading(DeviceReading::HOT_WATER_TOP_TEMPERATURE)))
        << "the Split's readings are its own";
  }
}

TEST(CalypsoSplit, TheSplitCapabilitiesAreDroppedWhenTheKindIsBoundToAnotherPlatform) {
  IoDevice dev;
  dev.entity_class = DeviceCapabilityClass::SWITCH;
  test::set_kind(dev, DeviceType::DOMESTIC_HOT_WATER, 0, DeviceModel::CALYPSO_SPLIT);
  EXPECT_FALSE(has_feature(dev.features, DeviceFeature::HOT_WATER_SPLIT_REGISTERS));
  EXPECT_FALSE(has_feature(dev.features, DeviceFeature::HOT_WATER_NO_TARGET));
  EXPECT_TRUE(test::polled_registers(dev, ReadingPoll::EVERY_POLL).empty());
}

TEST(CalypsoSplit, ItsPollReadsTheCalypsosRegistersThenItsThreeOwn) {
  const IoDevice dev = calypso_split();
  EXPECT_EQ(test::polled_registers(dev, ReadingPoll::EVERY_POLL),
            (std::vector<DeviceRegister>{DeviceRegister::DHW_WATER_TEMPERATURE, DeviceRegister::DHW_MODE,
                                         DeviceRegister::DHW_HEATING, DeviceRegister::DHW_BOOST_DURATION,
                                         DeviceRegister::DHW_AWAY_DURATION, DeviceRegister::DHW_ENERGY,
                                         DeviceRegister::DHW_TOP_TEMPERATURE, DeviceRegister::DHW_AIR_TEMPERATURE,
                                         DeviceRegister::DHW_OPERATING_HOURS}))
      << "the hours are two readings of one register: one read";
}

// === The three extra registers ===

TEST(CalypsoSplit, TheTopOfTheTankAndTheInletAirAreSignedTenthsInTheFirstTwoBytes) {
  // The reporter's reads with the installer menu's values at the same moment: 49.3 and 11.0.
  EXPECT_FLOAT_EQ(
      test::number_read(read_with(DeviceRegister::DHW_TOP_TEMPERATURE, {0x01, 0xED, 0x00, 0xAF, 0x02, 0x67}),
                        DeviceReading::HOT_WATER_TOP_TEMPERATURE),
      49.3F);
  EXPECT_FLOAT_EQ(
      test::number_read(read_with(DeviceRegister::DHW_AIR_TEMPERATURE, {0x00, 0x6E, 0xFF, 0xD8, 0x01, 0xB8}),
                        DeviceReading::HOT_WATER_AIR_TEMPERATURE),
      11.0F);
}

TEST(CalypsoSplit, AnInletAirBelowZeroIsNegative) {
  // The menu's lowest value, `FF D8`, read as the first value: -4.0 degrees.
  EXPECT_FLOAT_EQ(
      test::number_read(read_with(DeviceRegister::DHW_AIR_TEMPERATURE, {0xFF, 0xD8, 0x00, 0x6E, 0x01, 0xB8}),
                        DeviceReading::HOT_WATER_AIR_TEMPERATURE),
      -4.0F);
}

TEST(CalypsoSplit, TheOperatingHoursAreTwoBigEndianCountsOfOneRegister) {
  const IoDevice dev = read_with(DeviceRegister::DHW_OPERATING_HOURS, {0x0F, 0x5B, 0x02, 0x35});
  EXPECT_FLOAT_EQ(test::number_read(dev, DeviceReading::HOT_WATER_HEAT_PUMP_HOURS), 3931.0F);
  EXPECT_FLOAT_EQ(test::number_read(dev, DeviceReading::HOT_WATER_ELECTRIC_BACKUP_HOURS), 565.0F);
  // The heat pump count rose to 3932 after an hour of running; the element's stayed.
  const IoDevice later = read_with(DeviceRegister::DHW_OPERATING_HOURS, {0x0F, 0x5C, 0x02, 0x35});
  EXPECT_FLOAT_EQ(test::number_read(later, DeviceReading::HOT_WATER_HEAT_PUMP_HOURS), 3932.0F);
  EXPECT_FLOAT_EQ(test::number_read(later, DeviceReading::HOT_WATER_ELECTRIC_BACKUP_HOURS), 565.0F);
}

TEST(CalypsoSplit, ACutOffHoursReplyHoldsOnlyTheCountItFullyHas) {
  const IoDevice dev = read_with(DeviceRegister::DHW_OPERATING_HOURS, {0x0F, 0x5B, 0x02});
  EXPECT_FLOAT_EQ(test::number_read(dev, DeviceReading::HOT_WATER_HEAT_PUMP_HOURS), 3931.0F);
  EXPECT_TRUE(std::isnan(test::number_read(dev, DeviceReading::HOT_WATER_ELECTRIC_BACKUP_HOURS)))
      << "a cut-off reply says nothing of its last bytes";
}

TEST(CalypsoSplit, AReplyTooShortForATemperatureHoldsNoValue) {
  IoDevice dev = calypso_split();
  EXPECT_FALSE(store_register_reply(dev, DeviceRegister::DHW_TOP_TEMPERATURE, std::vector<uint8_t>{0x01}));
  EXPECT_TRUE(std::isnan(test::number_read(dev, DeviceReading::HOT_WATER_TOP_TEMPERATURE)));
}

// === The heating register ===

TEST(CalypsoSplit, ItsHeatingRegisterTellsHeatsFromIdleAndTheElementFromTheHeatPumpAlone) {
  // The bytes the heat pump reading is a slice of are 00 in every state, so a Calypso Connecte's row would read "off"
  // while the heat pump runs; the model has no such row, so no entity shows it.
  const struct {
    std::vector<uint8_t> value;
    int heating;
    int element;
    const char *state;
  } states[] = {
      {{0x00, 0xFF, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00}, 0, 0, "idle"},
      {{0x01, 0xFF, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00}, 1, 0, "heat pump alone (about 700 W)"},
      {{0x01, 0xFF, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00}, 1, 1, "boost (about 2650 W)"},
  };
  for (const auto &state : states) {
    const IoDevice dev = read_with(DeviceRegister::DHW_HEATING, state.value);
    EXPECT_EQ(reading_wire(dev, DeviceReading::HOT_WATER_HEATING), state.heating) << state.state;
    EXPECT_EQ(reading_wire(dev, DeviceReading::HOT_WATER_ELECTRIC_BACKUP), state.element) << state.state;
  }
}

// === No target ===

TEST(CalypsoSplit, ItTakesNoTargetWhateverItsModeAndAway) {
  IoDevice dev = calypso_split();
  EXPECT_EQ(water_heater_takes_target(std::nullopt, dev), WaterHeaterTargetRefusal::NO_TARGET);
  test::store_reading(dev, DeviceRegister::DHW_MODE, static_cast<float>(DhwMode::MANUAL_ECO_ON));
  EXPECT_EQ(water_heater_takes_target(false, dev), WaterHeaterTargetRefusal::NO_TARGET)
      << "not even in a manual mode, where the Calypso takes one";
  EXPECT_EQ(water_heater_takes_target(true, dev), WaterHeaterTargetRefusal::NO_TARGET);
  EXPECT_EQ(water_heater_takes_target(std::nullopt, test::water_heater_record()), WaterHeaterTargetRefusal::NONE)
      << "the Calypso without a model takes one";
}

TEST(CalypsoSplit, ItsStatusMainParameterOffAnyKnownScaleStoresNoTarget) {
  IoDevice dev = calypso_split();
  const uint8_t main_parameter[] = {0xCA, 0xE6};
  EXPECT_FALSE(store_status_main_parameter(dev, DeviceReading::HOT_WATER_TARGET, main_parameter, 0).value);
  EXPECT_FALSE(reading_value(dev, DeviceReading::HOT_WATER_TARGET).has_value());
}
