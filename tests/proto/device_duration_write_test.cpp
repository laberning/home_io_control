/// @file device_duration_write_test.cpp
/// @brief Tests for a towel dryer's boost and drying durations as writable readings (ADR 0110): the limit the dryer
/// reports in the second byte of the register is kept as a reading of its own, the write is planned with it, and a
/// dryer that has reported none, or a value above it, is refused.
///
/// The shape of the write (the new minutes, then the limit the dryer reported) is an assumption taken from the shape of
/// the read; no dryer has been written these registers.

#include "proto_device_readings.h"
#include "proto_heating.h"

#include "reading_store.h"
#include "test_helpers.h"

#include <gtest/gtest.h>

#include <cmath>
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

}  // namespace

TEST(DurationReadings, OneReadOfTheRegisterKeepsTheDurationAndItsLimit) {
  IoDevice dev = towel_dryer();
  const std::vector<uint8_t> reply = {0x1E, 0x78};

  EXPECT_TRUE(store_register_reply(dev, DeviceRegister::DRYING_DURATION, reply));

  EXPECT_EQ(test::wire_read(dev, DeviceReading::DRYING_DURATION), 30);
  EXPECT_EQ(test::wire_read(dev, DeviceReading::DRYING_DURATION_LIMIT), 120);
  EXPECT_EQ(test::wire_read(dev, DeviceReading::BOOST_DURATION_LIMIT), -1) << "the other register is not read";
  EXPECT_EQ(register_reported_limit(dev, DeviceRegister::DRYING_DURATION), std::optional<uint8_t>{120});
}

TEST(DurationReadings, AReplyOfOneByteKeepsNeitherTheDurationNorALimit) {
  IoDevice dev = towel_dryer();

  EXPECT_FALSE(store_register_reply(dev, DeviceRegister::BOOST_DURATION, std::vector<uint8_t>{0x1E}))
      << "a pair of two bytes is the codec's length: a shorter reply carries no value";
  EXPECT_EQ(test::wire_read(dev, DeviceReading::BOOST_DURATION_LIMIT), -1);
  EXPECT_EQ(register_reported_limit(dev, DeviceRegister::BOOST_DURATION), std::nullopt);
}

TEST(DurationReadings, TheLimitIsOnlyTheOneOfTheRegisterThatNamesIt) {
  EXPECT_EQ(register_limit_reading(DeviceRegister::BOOST_DURATION), std::optional(DeviceReading::BOOST_DURATION_LIMIT));
  EXPECT_EQ(register_limit_reading(DeviceRegister::DRYING_DURATION),
            std::optional(DeviceReading::DRYING_DURATION_LIMIT));
  EXPECT_EQ(register_limit_reading(DeviceRegister::COMFORT_SETPOINT), std::nullopt);
  EXPECT_EQ(register_limit_reading(DeviceRegister::DHW_BOOST_DURATION), std::nullopt)
      << "a water heater's duration is one byte";
  IoDevice dev = towel_dryer();
  EXPECT_EQ(register_reported_limit(dev, DeviceRegister::COMFORT_SETPOINT), std::nullopt);
}

TEST(DurationReadings, TheLimitsAreNeverShownAsAnEntityOrPolledOnTheirOwn) {
  for (const DeviceReading limit : {DeviceReading::BOOST_DURATION_LIMIT, DeviceReading::DRYING_DURATION_LIMIT}) {
    const DeviceReadingRow &row = row_of(limit);
    EXPECT_FALSE(row.write.has_value());
    EXPECT_EQ(row.feature, std::optional(DeviceFeature::RUN_TIMERS));
    EXPECT_EQ(row.poll, ReadingPoll::WHEN_ASKED) << "read with the duration's register, when the duration is asked for";
  }
}

TEST(DurationWritePlan, ABoostDurationIsPlannedAsARegisterWriteOfTheWholeMinutes) {
  IoDevice dev = towel_dryer();
  test::store_reading(dev, DeviceReading::BOOST_DURATION_LIMIT, 60);

  const ValueWritePlan plan = plan_value_write(dev, row_of(DeviceReading::BOOST_DURATION), 20.0F);

  ASSERT_EQ(plan.refusal, ValueWriteRefusal::NONE);
  EXPECT_FALSE(plan.is_execute());
  EXPECT_EQ(plan.register_fn, DeviceRegister::BOOST_DURATION);
  EXPECT_FLOAT_EQ(plan.register_value, 20.0F);
}

TEST(DurationWritePlan, ADryerThatHasReportedNoLimitIsRefusedWhateverTheValue) {
  const IoDevice dev = towel_dryer();

  for (const DeviceReading reading : {DeviceReading::BOOST_DURATION, DeviceReading::DRYING_DURATION}) {
    for (const float minutes : {1.0F, 20.0F, 60.0F})
      EXPECT_EQ(plan_value_write(dev, row_of(reading), minutes).refusal, ValueWriteRefusal::LIMIT_UNKNOWN)
          << static_cast<int>(reading) << " " << minutes;
  }
}

TEST(DurationWritePlan, AValueAboveTheReportedLimitOrOutsideTheRowsRangeIsRefused) {
  IoDevice dev = towel_dryer();
  test::store_reading(dev, DeviceReading::BOOST_DURATION_LIMIT, 35);
  test::store_reading(dev, DeviceReading::DRYING_DURATION_LIMIT, 120);

  const DeviceReadingRow &boost = row_of(DeviceReading::BOOST_DURATION);
  EXPECT_EQ(plan_value_write(dev, boost, 35.0F).refusal, ValueWriteRefusal::NONE);
  EXPECT_EQ(plan_value_write(dev, boost, 36.0F).refusal, ValueWriteRefusal::REGISTER_RULE);
  EXPECT_EQ(plan_value_write(dev, boost, 0.0F).refusal, ValueWriteRefusal::REGISTER_RULE) << "no duration";
  EXPECT_EQ(plan_value_write(dev, boost, 20.5F).refusal, ValueWriteRefusal::REGISTER_RULE);
  EXPECT_EQ(plan_value_write(dev, boost, NAN).refusal, ValueWriteRefusal::REGISTER_RULE);

  const DeviceReadingRow &drying = row_of(DeviceReading::DRYING_DURATION);
  EXPECT_EQ(plan_value_write(dev, drying, 120.0F).refusal, ValueWriteRefusal::NONE);
  EXPECT_EQ(plan_value_write(dev, drying, 121.0F).refusal, ValueWriteRefusal::REGISTER_RULE);
}

TEST(DurationWritePlan, ALimitThatHasBeenClearedIsNoLimitAnyMore) {
  IoDevice dev = towel_dryer();
  test::store_reading(dev, DeviceReading::BOOST_DURATION_LIMIT, 60);
  clear_reading(dev, DeviceReading::BOOST_DURATION_LIMIT);

  EXPECT_EQ(plan_value_write(dev, row_of(DeviceReading::BOOST_DURATION), 20.0F).refusal,
            ValueWriteRefusal::LIMIT_UNKNOWN);
}

TEST(DurationWritePlan, TheRowsOfTheDurationsOfferTheRegistersRangeToTheEntity) {
  const std::optional<ValueRange> boost = value_write_range(row_of(DeviceReading::BOOST_DURATION));
  const std::optional<ValueRange> drying = value_write_range(row_of(DeviceReading::DRYING_DURATION));
  ASSERT_TRUE(boost.has_value());
  ASSERT_TRUE(drying.has_value());
  EXPECT_FLOAT_EQ(boost->min, 1.0F);
  EXPECT_FLOAT_EQ(boost->max, 60.0F);
  EXPECT_FLOAT_EQ(drying->min, 1.0F);
  EXPECT_FLOAT_EQ(drying->max, 120.0F);
}
