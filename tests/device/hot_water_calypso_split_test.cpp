/// @file hot_water_calypso_split_test.cpp
/// @brief The Atlantic Calypso Split V2 as a model of the domestic hot water heater (issue #308): its capabilities,
/// the readings that are its three extra registers, the heating register without the heat pump bytes, and its target
/// in three fixed steps. The replies are the bytes the reporter's heater answered (corpus
/// `atlantic_calypso_exchange_split_v2_register_read`); the states the logs do not hold are written out here with the
/// values the reporter gave (the target's three main parameters are from the same report).

#include "device_dhw.h"
#include "device_heating_profiles.h"
#include "device_readings.h"
#include "log_capture.h"
#include "payload_frame.h"
#include "proto_commands.h"
#include "device_types.h"
#include "device_heating.h"
#include "reading_store.h"
#include "test_helpers.h"
#include "water_heater_values.h"

#include <gtest/gtest.h>

#include <cmath>
#include <optional>
#include <utility>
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
                           DeviceFeature::HOT_WATER_TOP_PROBE));
  EXPECT_TRUE(has_feature(device_features(DeviceType::DOMESTIC_HOT_WATER, 0, DeviceModel::NONE),
                          DeviceFeature::HOT_WATER_REPORTS_HEAT_PUMP));
}

TEST(CalypsoSplit, ItHasTheCalypsosMapModeBoostAndAwayButNotItsHeatPumpBytesAndItsOwnTargetRow) {
  const IoDevice dev = calypso_split();
  for (const DeviceFeature kept : {DeviceFeature::WATER_HEATER, DeviceFeature::HOT_WATER_REGISTERS_CALYPSO,
                                   DeviceFeature::HOT_WATER_OPERATING_MODE_WORD, DeviceFeature::HOT_WATER_BOOST_FP16,
                                   DeviceFeature::HOT_WATER_AWAY_FP16, DeviceFeature::HOT_WATER_HOURS_AND_AIR,
                                   DeviceFeature::HOT_WATER_TOP_PROBE, DeviceFeature::HOT_WATER_TARGET_STATUS_STEPS})
    EXPECT_TRUE(has_feature(dev.features, kept)) << static_cast<int>(kept);
  EXPECT_FALSE(has_feature(dev.features, DeviceFeature::HOT_WATER_EVAPORATOR_PROBE)) << "it answers 0x1B empty";
  EXPECT_FALSE(has_feature(dev.features, DeviceFeature::HOT_WATER_REPORTS_HEAT_PUMP));
  const DeviceReadingRow *target = device_reading_row(dev, DeviceReading::HOT_WATER_TARGET);
  ASSERT_NE(target, nullptr);
  EXPECT_STREQ(target->name, "hot_water_target_status_steps");
  const DeviceReadingRow *boost = device_reading_row(dev, DeviceReading::HOT_WATER_BOOST);
  ASSERT_NE(boost, nullptr);
  EXPECT_STREQ(boost->name, "hot_water_boost") << "the Calypso's FP16 boost, not the Explorer V4's inverted one";
  const DeviceReadingRow *away = device_reading_row(dev, DeviceReading::HOT_WATER_AWAY);
  ASSERT_NE(away, nullptr);
  EXPECT_STREQ(away->name, "hot_water_away");
}

TEST(CalypsoSplit, EachModelWithTheCalypsosRegistersHasOneLayoutOfTheHeatingRegister) {
  const IoDevice split = calypso_split();
  EXPECT_TRUE(has_feature(split.features, DeviceFeature::HOT_WATER_HEAT_PUMP_FIRST_BYTE));
  EXPECT_FALSE(has_feature(split.features, DeviceFeature::HOT_WATER_REPORTS_HEAT_PUMP));
  EXPECT_TRUE(device_can_have_reading(split, *find_device_reading(DeviceReading::HOT_WATER_HEAT_PUMP)));
  EXPECT_TRUE(device_can_have_reading(split, *find_device_reading(DeviceReading::HOT_WATER_HEATING)));
  // Every water heater kind with the Calypso's registers reads its heating register in exactly one layout, or it
  // would offer heat_pump_running: and never show it.
  for (unsigned subtype = 0; subtype <= UINT8_MAX; subtype++) {
    for (uint8_t model = 0; model <= static_cast<uint8_t>(DeviceModel::RS100_SOLAR); model++) {
      const DeviceFeatures features = device_features(DeviceType::DOMESTIC_HOT_WATER, static_cast<uint8_t>(subtype),
                                                      static_cast<DeviceModel>(model));
      if (!has_feature(features, DeviceFeature::HOT_WATER_REGISTERS_CALYPSO))
        continue;
      EXPECT_NE(has_feature(features, DeviceFeature::HOT_WATER_REPORTS_HEAT_PUMP),
                has_feature(features, DeviceFeature::HOT_WATER_HEAT_PUMP_FIRST_BYTE))
          << "subtype " << subtype << ", model " << static_cast<int>(model);
    }
  }
  for (const DeviceModel model : {DeviceModel::NONE, DeviceModel::EXPLORER_V4}) {
    IoDevice dev;
    test::set_kind(dev, DeviceType::DOMESTIC_HOT_WATER, 0, model);
    EXPECT_TRUE(has_feature(dev.features, DeviceFeature::HOT_WATER_REPORTS_HEAT_PUMP)) << static_cast<int>(model);
    EXPECT_FALSE(device_can_have_reading(dev, *find_device_reading(DeviceReading::HOT_WATER_TOP_TEMPERATURE)))
        << "the top of the tank is the Split's own";
  }
}

TEST(CalypsoSplit, ItHeatsWhileItsHeatPumpOrItsElementRunsAndItsHeatPumpIsTheFirstByte) {
  // The heating register in each state seen on a Split V2 (issue #308): idle, the heat pump alone, a boost, and the
  // element alone, which left byte 0 clear while the element's byte 2 was set (the reporter's entity states).
  struct State {
    const char *name;
    std::vector<uint8_t> value;
    int heating;
    int heat_pump;
    int element;
  };
  const State states[] = {
      {"idle", {0x00, 0xFF, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00}, 0, 0, 0},
      {"heat pump alone", {0x01, 0xFF, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00}, 1, 1, 0},
      {"boost", {0x01, 0xFF, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00}, 1, 1, 1},
      {"element alone", {0x00, 0xFF, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00}, 1, 0, 1},
  };
  for (const State &state : states) {
    const IoDevice dev = read_with(DeviceRegister::DHW_HEATING, state.value);
    EXPECT_EQ(reading_wire(dev, DeviceReading::HOT_WATER_HEATING), state.heating) << state.name;
    EXPECT_EQ(reading_wire(dev, DeviceReading::HOT_WATER_HEAT_PUMP), state.heat_pump) << state.name;
    EXPECT_EQ(reading_wire(dev, DeviceReading::HOT_WATER_ELECTRIC_BACKUP), state.element) << state.name;
    EXPECT_STREQ(dhw_heating_source_name(reading_wire(dev, DeviceReading::HOT_WATER_HEAT_PUMP),
                                         reading_wire(dev, DeviceReading::HOT_WATER_ELECTRIC_BACKUP)),
                 state.heat_pump != 0 ? (state.element != 0 ? "heat pump and electric backup" : "heat pump")
                                      : (state.element != 0 ? "electric backup" : "idle"))
        << state.name;
  }
}

TEST(CalypsoSplit, ItsHeatingStateIsUnknownUntilTheRegisterWasRead) {
  const IoDevice dev = calypso_split();
  EXPECT_EQ(reading_wire(dev, DeviceReading::HOT_WATER_HEATING), -1);
  EXPECT_EQ(reading_wire(dev, DeviceReading::HOT_WATER_HEAT_PUMP), -1);
}

TEST(CalypsoSplit, TheCalypsoConnecteKeepsItsLayoutOfTheHeatingRegister) {
  // The same bytes on the Calypso Connecté: byte 0 is whether it heats, the bytes 3 and 4 its heat pump.
  IoDevice dev = test::water_heater_record();
  ASSERT_TRUE(store_register_reply(dev, DeviceRegister::DHW_HEATING,
                                   std::vector<uint8_t>{0x01, 0xFF, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00}));
  EXPECT_EQ(reading_wire(dev, DeviceReading::HOT_WATER_HEATING), 1);
  EXPECT_EQ(reading_wire(dev, DeviceReading::HOT_WATER_HEAT_PUMP), 0);
}

TEST(CalypsoSplit, TheSplitCapabilitiesAreDroppedWhenTheKindIsBoundToAnotherPlatform) {
  IoDevice dev;
  dev.entity_class = DeviceCapabilityClass::SWITCH;
  test::set_kind(dev, DeviceType::DOMESTIC_HOT_WATER, 0, DeviceModel::CALYPSO_SPLIT);
  EXPECT_FALSE(has_feature(dev.features, DeviceFeature::HOT_WATER_HOURS_AND_AIR));
  EXPECT_FALSE(has_feature(dev.features, DeviceFeature::HOT_WATER_TOP_PROBE));
  EXPECT_FALSE(has_feature(dev.features, DeviceFeature::HOT_WATER_TARGET_STATUS_STEPS));
  EXPECT_TRUE(test::polled_registers(dev, ReadingPoll::EVERY_POLL).empty());
}

TEST(CalypsoSplit, ItsPollReadsTheCalypsosRegistersAndItsThreeOwnOnlyForTheEntitiesThatAskForThem) {
  IoDevice dev = calypso_split();
  EXPECT_EQ(test::polled_registers(dev, ReadingPoll::EVERY_POLL),
            (std::vector<DeviceRegister>{DeviceRegister::DHW_WATER_TEMPERATURE, DeviceRegister::DHW_MODE,
                                         DeviceRegister::DHW_HEATING, DeviceRegister::DHW_BOOST_DURATION,
                                         DeviceRegister::DHW_AWAY_DURATION, DeviceRegister::DHW_ENERGY}));
  EXPECT_TRUE(test::polled_registers(dev, ReadingPoll::WHEN_ASKED).empty()) << "nothing declared, nothing read";
  for (const DeviceReading reading :
       {DeviceReading::HOT_WATER_TOP_TEMPERATURE, DeviceReading::HOT_WATER_AIR_TEMPERATURE,
        DeviceReading::HOT_WATER_HEAT_PUMP_HOURS, DeviceReading::HOT_WATER_ELECTRIC_BACKUP_HOURS,
        DeviceReading::HOT_WATER_EVAPORATOR_TEMPERATURE})
    ask_reading(dev, reading);
  EXPECT_EQ(test::polled_registers(dev, ReadingPoll::WHEN_ASKED),
            (std::vector<DeviceRegister>{DeviceRegister::DHW_TOP_TEMPERATURE, DeviceRegister::DHW_AIR_TEMPERATURE,
                                         DeviceRegister::DHW_OPERATING_HOURS}))
      << "the hours are two readings of one register: one read; the evaporator is no reading of this model";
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

// === The target in three steps ===

namespace {

/// What the device holds as its target after its status reply carried this main parameter.
std::optional<float> target_after_main_parameter(IoDevice &dev, uint8_t high, uint8_t low) {
  const uint8_t main_parameter[] = {high, low};
  store_status_main_parameter(dev, DeviceReading::HOT_WATER_TARGET, main_parameter, 0);
  return reading_value(dev, DeviceReading::HOT_WATER_TARGET);
}

}  // namespace

TEST(CalypsoSplit, ItsThreeMainParametersAreItsThreeTargets) {
  // The display and the status reply read at the same moment (issue #308): 3, 4 and 5 showers.
  const struct {
    uint8_t high;
    uint8_t low;
    float celsius;
  } steps[] = {{0xAD, 0xEA, 50.0F}, {0xB9, 0x82, 52.0F}, {0xC8, 0x00, 55.0F}};
  for (const auto &step : steps) {
    IoDevice dev = calypso_split();
    EXPECT_EQ(target_after_main_parameter(dev, step.high, step.low), step.celsius) << step.celsius;
  }
}

TEST(CalypsoSplit, AMainParameterThatIsNoStepStoresNoTargetAndKeepsWhatTheReadingHeld) {
  for (const auto &word :
       {std::pair<uint8_t, uint8_t>{0xCA, 0xE6}, {0xAD, 0xE9}, {0xB0, 0x00}, {0x00, 0x00}, {0xFF, 0xFF}}) {
    IoDevice dev = calypso_split();
    const uint8_t main_parameter[] = {word.first, word.second};
    EXPECT_FALSE(store_status_main_parameter(dev, DeviceReading::HOT_WATER_TARGET, main_parameter, 0).value)
        << "the automatic mode's CAE6, a value between two steps, and values outside them";
    EXPECT_FALSE(reading_value(dev, DeviceReading::HOT_WATER_TARGET).has_value());
  }
  IoDevice dev = calypso_split();
  EXPECT_EQ(target_after_main_parameter(dev, 0xB9, 0x82), 52.0F);
  const uint8_t unknown[] = {0xCA, 0xE6};
  EXPECT_FALSE(store_status_main_parameter(dev, DeviceReading::HOT_WATER_TARGET, unknown, 0).value);
  EXPECT_EQ(reading_value(dev, DeviceReading::HOT_WATER_TARGET), 52.0F) << "the caller decides whether that clears it";
}

TEST(CalypsoSplit, TheStatusReplyOfTheIssueShowsTheFiftyDegreeSettingAndANonStepClearsItWithOneDebugLine) {
  IoDevice dev = calypso_split();
  // The reply of the heater at its 50 C setting (issue #308): main parameter ADEA, FP15 000C, FP16 4A00.
  test::apply_status_reply(dev, test::make_payload_frame(CMD_PRIVATE_RESP, {0x05, 0x00, 0xAD, 0xEA, 0x00, 0x43, 0x00,
                                                                            0x00, 0x00, 0x0C, 0x4A, 0x00}));
  EXPECT_EQ(reading_value(dev, DeviceReading::HOT_WATER_TARGET), 50.0F);
  EXPECT_EQ(reading_wire(dev, DeviceReading::HOT_WATER_AWAY), 0);

  // In automatic mode the heater answers CAE6, which is no target: the reading goes, with a DEBUG line and nothing
  // louder.
  const test::LogCapture log;
  test::apply_status_reply(dev, test::make_payload_frame(CMD_PRIVATE_RESP, {0x05, 0x00, 0xCA, 0xE6, 0x00, 0x43, 0x00,
                                                                            0x00, 0x00, 0x0C, 0x4A, 0x00}));
  EXPECT_FALSE(reading_value(dev, DeviceReading::HOT_WATER_TARGET).has_value());
  EXPECT_EQ(log.count('D'), 1u);
  EXPECT_EQ(log.count('W'), 0u);
  EXPECT_EQ(log.count('E'), 0u);
}

TEST(CalypsoSplit, ItsCardOffersFiftyToFiftyFiveInTheThreeSteps) {
  const IoDevice dev = calypso_split();
  const DeviceReadingRow *row = device_reading_row(dev, DeviceReading::HOT_WATER_TARGET);
  ASSERT_NE(row, nullptr);
  const HeatingCardRange range = device_temperature_range(dev);
  EXPECT_FLOAT_EQ(range.min_c, 50.0F);
  EXPECT_FLOAT_EQ(range.max_c, 55.0F);
  EXPECT_EQ(value_write_steps(*row), (std::vector<float>{50.0F, 52.0F, 55.0F}));
  EXPECT_FALSE(value_write_step(*row).has_value()) << "the steps are 2 and 3 degrees apart: the card offers no step";
}

TEST(CalypsoSplit, ATargetIsSentAsTheMainParameterOfTheNearestStepAndHalfwayGoesUp) {
  const IoDevice dev = calypso_split();
  const DeviceReadingRow *row = device_reading_row(dev, DeviceReading::HOT_WATER_TARGET);
  ASSERT_NE(row, nullptr);
  const struct {
    float asked;
    uint16_t main_parameter;
  } sent[] = {{50.0F, 0xADEA}, {52.0F, 0xB982}, {55.0F, 0xC800}, {50.9F, 0xADEA},
              {51.0F, 0xB982}, {53.4F, 0xB982}, {53.5F, 0xC800}, {54.9F, 0xC800}};
  for (const auto &case_ : sent) {
    const ValueWritePlan plan = plan_value_write(dev, *row, case_.asked);
    ASSERT_EQ(plan.refusal, ValueWriteRefusal::NONE) << case_.asked;
    EXPECT_TRUE(plan.is_execute()) << case_.asked;
    EXPECT_EQ(plan.main_parameter, case_.main_parameter) << case_.asked;
  }
}

TEST(CalypsoSplit, ATargetOutsideTheStepsIsRefusedWhateverTheRounding) {
  const IoDevice dev = calypso_split();
  const DeviceReadingRow *row = device_reading_row(dev, DeviceReading::HOT_WATER_TARGET);
  ASSERT_NE(row, nullptr);
  for (const float asked : {49.9F, 55.1F, 20.0F, 62.0F})
    EXPECT_EQ(plan_value_write(dev, *row, asked).refusal, ValueWriteRefusal::OUT_OF_RANGE) << asked;
  EXPECT_EQ(plan_value_write(dev, *row, NAN).refusal, ValueWriteRefusal::UNENCODABLE);
}

TEST(CalypsoSplit, ATargetIsTakenInManualModesAndNotInAutomaticModeOrAway) {
  IoDevice dev = calypso_split();
  EXPECT_EQ(water_heater_takes_target(std::nullopt, dev), WaterHeaterTargetRefusal::NONE) << "not read yet";
  test::store_reading(dev, DeviceRegister::DHW_MODE, static_cast<float>(DhwMode::MANUAL_ECO_ON));
  EXPECT_EQ(water_heater_takes_target(false, dev), WaterHeaterTargetRefusal::NONE);
  EXPECT_EQ(water_heater_takes_target(true, dev), WaterHeaterTargetRefusal::AWAY);
  test::store_reading(dev, DeviceRegister::DHW_MODE, static_cast<float>(DhwMode::AUTO));
  EXPECT_EQ(water_heater_takes_target(false, dev), WaterHeaterTargetRefusal::AUTOMATIC_MODE);
}
