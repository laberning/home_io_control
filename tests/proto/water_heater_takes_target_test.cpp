/// @file water_heater_takes_target_test.cpp
/// @brief Tests for water_heater_takes_target(): whether a water heater takes a target now, from the request's away and
/// the heater's readings, with no radio.

#include "proto_device_readings.h"
#include "proto_dhw.h"

#include "reading_store.h"
#include "test_helpers.h"
#include "water_heater_values.h"

#include <gtest/gtest.h>

#include <optional>

using namespace esphome::home_io_control;

namespace {

/// A water heater whose readings are the ones given; a field left out is a reading the heater has not given.
IoDevice heater_holding(const test::WaterHeaterValues &readings) {
  IoDevice dev;
  test::set_kind(dev, DeviceType::DOMESTIC_HOT_WATER);
  test::seed_water_heater(dev, readings);
  return dev;
}

constexpr int AUTO_MODE = static_cast<int>(DhwMode::AUTO);
constexpr int MANUAL_MODE = static_cast<int>(DhwMode::MANUAL_ECO_ON);

}  // namespace

TEST(WaterHeaterTakesTarget, AHeaterNotReadYetTakesATarget) {
  const IoDevice dev = heater_holding({});
  EXPECT_EQ(water_heater_takes_target(std::nullopt, dev), WaterHeaterTargetRefusal::NONE);
}

TEST(WaterHeaterTakesTarget, AHeaterInAManualModeTakesATarget) {
  const IoDevice dev = heater_holding({.mode = MANUAL_MODE, .away = 0});
  EXPECT_EQ(water_heater_takes_target(std::nullopt, dev), WaterHeaterTargetRefusal::NONE);
}

TEST(WaterHeaterTakesTarget, AHeaterInAutomaticModeTakesNone) {
  const IoDevice dev = heater_holding({.mode = AUTO_MODE, .away = 0});
  EXPECT_EQ(water_heater_takes_target(std::nullopt, dev), WaterHeaterTargetRefusal::AUTOMATIC_MODE);
}

TEST(WaterHeaterTakesTarget, AHeaterThatReportsAwayTakesNone) {
  const IoDevice dev = heater_holding({.mode = MANUAL_MODE, .away = 1});
  EXPECT_EQ(water_heater_takes_target(std::nullopt, dev), WaterHeaterTargetRefusal::AWAY);
}

TEST(WaterHeaterTakesTarget, AwayIsTheReasonWhenTheHeaterIsAlsoInAutomaticMode) {
  const IoDevice dev = heater_holding({.mode = AUTO_MODE, .away = 1});
  EXPECT_EQ(water_heater_takes_target(std::nullopt, dev), WaterHeaterTargetRefusal::AWAY);
}

TEST(WaterHeaterTakesTarget, ARequestThatStartsAwayDecidesOverAHeaterThatIsNotAway) {
  const IoDevice dev = heater_holding({.mode = MANUAL_MODE, .away = 0});
  EXPECT_EQ(water_heater_takes_target(true, dev), WaterHeaterTargetRefusal::AWAY);
}

TEST(WaterHeaterTakesTarget, ARequestThatEndsAwayDecidesOverAHeaterThatReportsAway) {
  const IoDevice dev = heater_holding({.mode = MANUAL_MODE, .away = 1});
  EXPECT_EQ(water_heater_takes_target(false, dev), WaterHeaterTargetRefusal::NONE);
}

TEST(WaterHeaterTakesTarget, ARequestThatEndsAwayStillFindsTheAutomaticMode) {
  const IoDevice dev = heater_holding({.mode = AUTO_MODE, .away = 1});
  EXPECT_EQ(water_heater_takes_target(false, dev), WaterHeaterTargetRefusal::AUTOMATIC_MODE);
}

TEST(WaterHeaterTakesTarget, AHeaterThatIsReadButSentNoModeTakesATarget) {
  const IoDevice dev = heater_holding({.water_c = 41.0F});
  EXPECT_EQ(water_heater_takes_target(std::nullopt, dev), WaterHeaterTargetRefusal::NONE);
}

TEST(WaterHeaterTakesTarget, AModeValueTheHeatersRowDoesNotNameIsNoAutomaticMode) {
  // Judged on the value the heater holds, not on a name: only the automatic mode's value refuses a target, also where
  // the heater's mode row names no mode for the value it reports.
  const IoDevice dev = heater_holding({.mode = 5, .away = 0});
  EXPECT_EQ(water_heater_takes_target(std::nullopt, dev), WaterHeaterTargetRefusal::NONE);
}
