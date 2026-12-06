/// @file device_weather_write_test.cpp
/// @brief Tests for a towel dryer's weather display as three writable readings (ADR 0110): the forecast minimum and
/// maximum are whole degrees in a signed byte, the condition is a named code, and a value is planned by the register's
/// own rule, never rounded or clamped.
///
/// The three registers are written and read back on one Thermor Allure 3 G (issue #285); the frames the writes become
/// are pinned against the vendor bridge's own in proto_heating_test.cpp and the corpus.

#include "proto_device_readings.h"
#include "proto_heating.h"

#include "reading_store.h"
#include "test_helpers.h"

#include <gtest/gtest.h>

#include <cmath>
#include <optional>
#include <string>
#include <vector>

using namespace esphome::home_io_control;

namespace {

/// A towel dryer with nothing read yet.
IoDevice towel_dryer() {
  IoDevice dev;
  test::set_kind(dev, DeviceType::ELECTRICAL_HEATER, 1, DeviceModel::TOWEL_DRYER);
  return dev;
}

const DeviceReadingRow &row_of(DeviceReading reading) {
  const DeviceReadingRow *row = find_device_reading(reading);
  EXPECT_NE(row, nullptr);
  return *row;
}

constexpr DeviceReading TEMPERATURES[] = {DeviceReading::WEATHER_MIN_TEMPERATURE,
                                          DeviceReading::WEATHER_MAX_TEMPERATURE};

}  // namespace

// === The rows ===

TEST(WeatherReadings, EachReadingIsOneRegisterOfTheWeatherDisplayCapabilityReadWhenAsked) {
  const struct {
    DeviceReading reading;
    DeviceRegister fn;
  } rows[] = {{DeviceReading::WEATHER_CONDITION, DeviceRegister::WEATHER_CONDITION},
              {DeviceReading::WEATHER_MIN_TEMPERATURE, DeviceRegister::WEATHER_MIN_TEMPERATURE},
              {DeviceReading::WEATHER_MAX_TEMPERATURE, DeviceRegister::WEATHER_MAX_TEMPERATURE}};
  for (const auto &expected : rows) {
    const DeviceReadingRow &row = row_of(expected.reading);
    EXPECT_EQ(row.feature, std::optional(DeviceFeature::WEATHER_DISPLAY)) << row.name;
    EXPECT_EQ(row.poll, ReadingPoll::WHEN_ASKED) << row.name;
    EXPECT_EQ(reading_register(expected.reading), expected.fn) << row.name;
    ASSERT_TRUE(row.write.has_value()) << row.name;
    const auto *target = std::get_if<RegisterWrite>(&row.write->target);
    ASSERT_NE(target, nullptr) << row.name;
    EXPECT_EQ(target->fn, expected.fn) << row.name;
    EXPECT_FALSE(target->limit.has_value()) << row.name << ": one byte, no limit to send back";
    EXPECT_FALSE(row.write->guard.has_value()) << row.name << ": each register is written on its own";
  }
  EXPECT_EQ(reading_value_kind(row_of(DeviceReading::WEATHER_CONDITION)), ReadingValueKind::NAMED);
  for (const DeviceReading reading : TEMPERATURES)
    EXPECT_EQ(reading_value_kind(row_of(reading)), ReadingValueKind::NUMBER);
}

TEST(WeatherReadings, OnlyTheWeatherDisplayCapabilityHasThemAndOnlyTheTowelDryerOffersIt) {
  const IoDevice dryer = towel_dryer();
  IoDevice radiator;
  test::set_kind(radiator, DeviceType::ELECTRICAL_HEATER, 1, DeviceModel::NONE);
  for (const DeviceReading reading : {DeviceReading::WEATHER_CONDITION, DeviceReading::WEATHER_MIN_TEMPERATURE,
                                      DeviceReading::WEATHER_MAX_TEMPERATURE}) {
    EXPECT_TRUE(device_can_have_reading(dryer, row_of(reading))) << row_of(reading).name;
    EXPECT_FALSE(device_can_have_reading(radiator, row_of(reading))) << row_of(reading).name;
  }
}

TEST(WeatherReadings, AForecastOfMinusOneDegreeIsAValueAndIsNotTheWireHelpersNoValue) {
  IoDevice dev = towel_dryer();

  EXPECT_TRUE(store_register_reply(dev, DeviceRegister::WEATHER_MIN_TEMPERATURE, std::vector<uint8_t>{0xFF}));

  ASSERT_TRUE(reading_value(dev, DeviceReading::WEATHER_MIN_TEMPERATURE).has_value());
  EXPECT_FLOAT_EQ(*reading_value(dev, DeviceReading::WEATHER_MIN_TEMPERATURE), -1.0F);
  EXPECT_TRUE(reading_reported(dev, DeviceReading::WEATHER_MIN_TEMPERATURE));
}

TEST(WeatherReadings, ABytePerRegisterDecodesToItsOwnReading) {
  IoDevice dev = towel_dryer();
  EXPECT_TRUE(store_register_reply(dev, DeviceRegister::WEATHER_MIN_TEMPERATURE, std::vector<uint8_t>{0xFD}));
  EXPECT_TRUE(store_register_reply(dev, DeviceRegister::WEATHER_MAX_TEMPERATURE, std::vector<uint8_t>{0x0E}));
  EXPECT_TRUE(store_register_reply(dev, DeviceRegister::WEATHER_CONDITION, std::vector<uint8_t>{0x06}));

  EXPECT_FLOAT_EQ(*reading_value(dev, DeviceReading::WEATHER_MIN_TEMPERATURE), -3.0F);
  EXPECT_FLOAT_EQ(*reading_value(dev, DeviceReading::WEATHER_MAX_TEMPERATURE), 14.0F);
  EXPECT_FLOAT_EQ(*reading_value(dev, DeviceReading::WEATHER_CONDITION), 6.0F);
}

TEST(WeatherReadings, ACodeAboveTwentyIsHeldAsReadAndHasNoName) {
  IoDevice dev = towel_dryer();
  EXPECT_TRUE(store_register_reply(dev, DeviceRegister::WEATHER_CONDITION, std::vector<uint8_t>{0x04}));

  EXPECT_TRUE(store_register_reply(dev, DeviceRegister::WEATHER_CONDITION, std::vector<uint8_t>{0x15}))
      << "the reply carries a value, so the register stays read";

  EXPECT_FLOAT_EQ(*reading_value(dev, DeviceReading::WEATHER_CONDITION), 21.0F);
  EXPECT_EQ(row_of(DeviceReading::WEATHER_CONDITION).value_name(21), nullptr) << "no icon to show";
}

// === The write plans ===

TEST(WeatherWritePlan, ATemperatureIsPlannedAsARegisterWriteOfTheWholeDegrees) {
  const IoDevice dev = towel_dryer();

  const ValueWritePlan minimum = plan_value_write(dev, row_of(DeviceReading::WEATHER_MIN_TEMPERATURE), -3.0F);
  ASSERT_EQ(minimum.refusal, ValueWriteRefusal::NONE);
  EXPECT_FALSE(minimum.is_execute());
  EXPECT_EQ(minimum.register_fn, DeviceRegister::WEATHER_MIN_TEMPERATURE);
  EXPECT_FLOAT_EQ(minimum.register_value, -3.0F);

  const ValueWritePlan maximum = plan_value_write(dev, row_of(DeviceReading::WEATHER_MAX_TEMPERATURE), 14.0F);
  ASSERT_EQ(maximum.refusal, ValueWriteRefusal::NONE);
  EXPECT_EQ(maximum.register_fn, DeviceRegister::WEATHER_MAX_TEMPERATURE);
  EXPECT_FLOAT_EQ(maximum.register_value, 14.0F);
}

TEST(WeatherWritePlan, AFractionOrAValueOutsideTheByteIsRefusedBeforeAnythingIsSent) {
  const IoDevice dev = towel_dryer();
  for (const DeviceReading reading : TEMPERATURES) {
    for (const float refused : {0.5F, -2.5F, 128.0F, -129.0F, 300.0F, NAN, INFINITY})
      EXPECT_EQ(plan_value_write(dev, row_of(reading), refused).refusal, ValueWriteRefusal::REGISTER_RULE)
          << row_of(reading).name << " " << refused;
    for (const float accepted : {-128.0F, -1.0F, 0.0F, 127.0F})
      EXPECT_EQ(plan_value_write(dev, row_of(reading), accepted).refusal, ValueWriteRefusal::NONE)
          << row_of(reading).name << " " << accepted;
  }
}

TEST(WeatherWritePlan, TheMaximumMayBeBelowTheMinimumTheDisplayShowsItAsSent) {
  IoDevice dev = towel_dryer();
  test::store_reading(dev, DeviceReading::WEATHER_MIN_TEMPERATURE, 10);

  EXPECT_EQ(plan_value_write(dev, row_of(DeviceReading::WEATHER_MAX_TEMPERATURE), 5.0F).refusal,
            ValueWriteRefusal::NONE);
}

TEST(WeatherWritePlan, ACodeIsPlannedWhenItHasAnIconAndRefusedWhenItHasNoneOrIsAboveTwenty) {
  const IoDevice dev = towel_dryer();
  const DeviceReadingRow &condition = row_of(DeviceReading::WEATHER_CONDITION);

  for (int code = 0; code <= 20; code++) {
    const ValueWritePlan plan = plan_value_write(dev, condition, static_cast<float>(code));
    ASSERT_EQ(plan.refusal, ValueWriteRefusal::NONE) << code;
    EXPECT_EQ(plan.register_fn, DeviceRegister::WEATHER_CONDITION) << code;
    EXPECT_FLOAT_EQ(plan.register_value, static_cast<float>(code)) << code;
  }
  EXPECT_EQ(plan_value_write(dev, condition, 21.0F).refusal, ValueWriteRefusal::REGISTER_RULE);
  EXPECT_EQ(plan_value_write(dev, condition, 255.0F).refusal, ValueWriteRefusal::REGISTER_RULE);
  EXPECT_EQ(plan_value_write(dev, condition, 6.5F).refusal, ValueWriteRefusal::REGISTER_RULE);
  EXPECT_EQ(plan_value_write(dev, condition, -1.0F).refusal, ValueWriteRefusal::REGISTER_RULE);
  EXPECT_EQ(plan_value_write(dev, condition, NAN).refusal, ValueWriteRefusal::REGISTER_RULE);
}

TEST(WeatherWritePlan, ACodeTheRowDoesNotNameIsRefusedAsUnnamed) {
  // The row names every code of the register today; a row that did not would refuse such a code after the register's
  // rule has taken it. Pinned on a copy of the row whose names stop below 10.
  DeviceReadingRow narrowed = row_of(DeviceReading::WEATHER_CONDITION);
  narrowed.value_name = [](uint8_t code) -> const char * { return code < 10 ? "named" : nullptr; };
  narrowed.value_for_name = nullptr;  // the test's own name is one the real row cannot write back
  const IoDevice dev = towel_dryer();

  EXPECT_EQ(plan_value_write(dev, narrowed, 9.0F).refusal, ValueWriteRefusal::NONE);
  EXPECT_EQ(plan_value_write(dev, narrowed, 10.0F).refusal, ValueWriteRefusal::UNNAMED);
}

TEST(WeatherWritePlan, EveryIconNameSendsTheCodeOfItsOwnPairAndTheRowKnowsThemAll) {
  const DeviceReadingRow &condition = row_of(DeviceReading::WEATHER_CONDITION);
  ASSERT_NE(condition.value_for_name, nullptr);
  const IoDevice dev = towel_dryer();
  for (const WeatherIcon &icon : weather_icons()) {
    const std::optional<uint8_t> code = condition.value_for_name(icon.name);
    ASSERT_TRUE(code.has_value()) << icon.name;
    EXPECT_GE(*code, icon.first_code) << icon.name;
    EXPECT_LE(*code, icon.last_code) << icon.name;
    EXPECT_STREQ(condition.value_name(*code), icon.name);
    EXPECT_EQ(plan_value_write(dev, condition, static_cast<float>(*code)).refusal, ValueWriteRefusal::NONE)
        << icon.name;
  }
  EXPECT_FALSE(condition.value_for_name("rain").has_value());
}

TEST(WeatherWritePlan, TheRowsOfTheTemperaturesOfferTheSpanOfTheByteToTheEntity) {
  for (const DeviceReading reading : TEMPERATURES) {
    const std::optional<ValueRange> range = value_write_range(row_of(reading));
    ASSERT_TRUE(range.has_value()) << row_of(reading).name;
    EXPECT_FLOAT_EQ(range->min, -128.0F);
    EXPECT_FLOAT_EQ(range->max, 127.0F);
  }
}

TEST(WeatherWritePlan, ADryerWithoutTheCapabilityIsStillPlannedByTheRowButTheControllerRefusesIt) {
  // plan_value_write() judges the value; the capability is judged one level up (HeaterController::write_value() asks
  // device_can_have_reading()), which heater_weather_write_test.cpp covers.
  IoDevice radiator;
  test::set_kind(radiator, DeviceType::ELECTRICAL_HEATER, 1, DeviceModel::NONE);
  EXPECT_FALSE(device_can_have_reading(radiator, row_of(DeviceReading::WEATHER_MIN_TEMPERATURE)));
}
