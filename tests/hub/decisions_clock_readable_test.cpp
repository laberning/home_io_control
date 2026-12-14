/// @file decisions_clock_readable_test.cpp
/// @brief The rules for a heat-pump water heater's readable clock (decisions_clock.h, device_heater_clock.h, ADR
/// 0164): the weekday byte 0xFF, a weekday that does not fit the date, a clock that was never set, the signed distance
/// across midnight and a year end, and the difference the sensor shows.

#include "decisions_clock.h"
#include "device_heater_clock.h"

#include <gtest/gtest.h>

#include <cstdint>
#include <optional>

using namespace esphome::home_io_control;
using namespace esphome::home_io_control::decisions;

namespace {

/// Sunday 2026-11-29 09:10:01.
constexpr HeaterClock HUB{.year = 2026, .month = 11, .day = 29, .hour = 9, .minute = 10, .second = 1};
constexpr uint8_t SUNDAY = 6;

DecodedHeaterClock decoded(const HeaterClock &clock, uint8_t weekday) {
  return {.clock = clock, .weekday_byte = weekday, .fields_valid = heater_clock_is_valid(clock)};
}

}  // namespace

// === The weekday byte ===

TEST(DecisionsClockReadable, AWeekdayOfFFIsLeftOutWhereTheKindMayLeaveItOut) {
  EXPECT_EQ(classify_heater_clock(decoded(HUB, HEATER_CLOCK_WEEKDAY_UNREPORTED), HUB, HEATER_CLOCK_TOLERANCE_S,
                                  WATER_HEATER_READABLE_CLOCK.weekday_may_be_unreported),
            HeaterClockVerdict::IN_STEP);
}

TEST(DecisionsClockReadable, AWeekdayOfFFOnARadiatorStillMeansTheClockIsToBeSet) {
  EXPECT_EQ(classify_heater_clock(decoded(HUB, HEATER_CLOCK_WEEKDAY_UNREPORTED), HUB, HEATER_CLOCK_TOLERANCE_S),
            HeaterClockVerdict::TO_BE_SET);
  EXPECT_EQ(classify_heater_clock(decoded(HUB, HEATER_CLOCK_WEEKDAY_UNREPORTED), HUB, HEATER_CLOCK_TOLERANCE_S,
                                  RADIATOR_CLOCK.weekday_may_be_unreported),
            HeaterClockVerdict::TO_BE_SET);
}

TEST(DecisionsClockReadable, AnotherWeekdayThatDoesNotFitTheDateIsWrongOnEveryKind) {
  for (const bool may_be_unreported : {false, true}) {
    EXPECT_EQ(classify_heater_clock(decoded(HUB, 0x02), HUB, HEATER_CLOCK_TOLERANCE_S, may_be_unreported),
              HeaterClockVerdict::TO_BE_SET)
        << may_be_unreported;
    EXPECT_EQ(classify_heater_clock(decoded(HUB, SUNDAY), HUB, HEATER_CLOCK_TOLERANCE_S, may_be_unreported),
              HeaterClockVerdict::IN_STEP)
        << "the real weekday is fine on both";
  }
}

TEST(DecisionsClockReadable, AClockOutOfStepIsToBeSetWhateverItsWeekdayByteSays) {
  const HeaterClock behind{.year = 2026, .month = 11, .day = 29, .hour = 9, .minute = 8, .second = 0};
  EXPECT_EQ(
      classify_heater_clock(decoded(behind, HEATER_CLOCK_WEEKDAY_UNREPORTED), HUB, HEATER_CLOCK_TOLERANCE_S, true),
      HeaterClockVerdict::TO_BE_SET);
}

TEST(DecisionsClockReadable, AClockThatWasNeverSetIsToBeSetEvenWithAnUnreportedWeekday) {
  const HeaterClock never_set{};
  EXPECT_EQ(
      classify_heater_clock(decoded(never_set, HEATER_CLOCK_WEEKDAY_UNREPORTED), HUB, HEATER_CLOCK_TOLERANCE_S, true),
      HeaterClockVerdict::TO_BE_SET);
}

TEST(DecisionsClockReadable, TheTwoKindsNameTheirRegistersAndTheirWeekdayRule) {
  EXPECT_EQ(RADIATOR_CLOCK.register_high, 0x01);
  EXPECT_EQ(RADIATOR_CLOCK.register_low, 0x0F);
  EXPECT_FALSE(RADIATOR_CLOCK.weekday_may_be_unreported);
  EXPECT_EQ(WATER_HEATER_READABLE_CLOCK.register_high, 0x00);
  EXPECT_EQ(WATER_HEATER_READABLE_CLOCK.register_low, 0x0F);
  EXPECT_TRUE(WATER_HEATER_READABLE_CLOCK.weekday_may_be_unreported);
}

// === The signed distance ===

TEST(HeaterClockSignedDistance, IsNegativeWhenTheFirstClockIsBehindAndPositiveWhenItIsAhead) {
  const HeaterClock behind{.year = 2026, .month = 11, .day = 29, .hour = 9, .minute = 0, .second = 1};
  EXPECT_EQ(heater_clock_signed_seconds(behind, HUB), std::optional<int64_t>(-600));
  EXPECT_EQ(heater_clock_signed_seconds(HUB, behind), std::optional<int64_t>(600));
  EXPECT_EQ(heater_clock_signed_seconds(HUB, HUB), std::optional<int64_t>(0));
}

TEST(HeaterClockSignedDistance, IsRightAcrossMidnightAndAYearEnd) {
  const HeaterClock before_midnight{.year = 2026, .month = 12, .day = 31, .hour = 23, .minute = 59, .second = 50};
  const HeaterClock after_midnight{.year = 2027, .month = 1, .day = 1, .hour = 0, .minute = 0, .second = 20};
  EXPECT_EQ(heater_clock_signed_seconds(before_midnight, after_midnight), std::optional<int64_t>(-30));
  EXPECT_EQ(heater_clock_signed_seconds(after_midnight, before_midnight), std::optional<int64_t>(30));
}

TEST(HeaterClockSignedDistance, IsLargeForAClockThatFellBackSeveralYears) {
  const HeaterClock fell_back{.year = 2017, .month = 1, .day = 1, .hour = 0, .minute = 0, .second = 0};
  const std::optional<int64_t> distance = heater_clock_signed_seconds(fell_back, HUB);
  ASSERT_TRUE(distance.has_value());
  EXPECT_LT(*distance, -int64_t{250000000}) << "more than eight years behind";
}

TEST(HeaterClockSignedDistance, IsNothingWhenEitherClockIsNotValidAndTheAbsoluteDistanceStaysZero) {
  const HeaterClock bad{.year = 2026, .month = 13, .day = 1};
  EXPECT_FALSE(heater_clock_signed_seconds(bad, HUB).has_value());
  EXPECT_FALSE(heater_clock_signed_seconds(HUB, bad).has_value());
  EXPECT_EQ(heater_clock_seconds_apart(bad, HUB), 0u);
}

// === The difference the sensor shows ===

TEST(DecisionsClockReadable, TheDifferenceIsTheHeatersClockMinusTheHubsAndLeavesTheWeekdayOut) {
  const HeaterClock behind{.year = 2026, .month = 11, .day = 29, .hour = 7, .minute = 10, .second = 1};
  EXPECT_EQ(heater_clock_difference_s(decoded(behind, HEATER_CLOCK_WEEKDAY_UNREPORTED), HUB),
            std::optional<int64_t>(-7200));
  EXPECT_EQ(heater_clock_difference_s(decoded(behind, 0x03), HUB), std::optional<int64_t>(-7200));
}

TEST(DecisionsClockReadable, ThereIsNoDifferenceForFieldsThatAreNoDate) {
  EXPECT_FALSE(heater_clock_difference_s(decoded(HeaterClock{}, HEATER_CLOCK_WEEKDAY_UNREPORTED), HUB).has_value());
}

TEST(DecisionsClockReadable, TheCapabilitiesSelectTheClockKind) {
  EXPECT_EQ(readable_clock_kind(DeviceFeature::HEATER_CLOCK)->register_high, RADIATOR_CLOCK.register_high);
  EXPECT_EQ(readable_clock_kind(DeviceFeature::HOT_WATER_READABLE_CLOCK)->register_high,
            WATER_HEATER_READABLE_CLOCK.register_high);
  EXPECT_FALSE(readable_clock_kind(DeviceFeature::HOT_WATER_CLOCK).has_value()) << "the blind one cannot be read";
  EXPECT_FALSE(readable_clock_kind(DeviceFeatures{}).has_value());
}

// === The nearest whole minute ===

TEST(HeaterClockNearestMinute, TheFirstHalfOfAMinuteGoesBackAndTheSecondHalfForward) {
  const auto at = [](uint8_t second) {
    return HeaterClock{.year = 2026, .month = 12, .day = 14, .hour = 11, .minute = 22, .second = second};
  };
  const HeaterClock next{.year = 2026, .month = 12, .day = 14, .hour = 11, .minute = 23, .second = 0};
  EXPECT_EQ(heater_clock_nearest_minute(at(0)), at(0));
  EXPECT_EQ(heater_clock_nearest_minute(at(29)), at(0));
  EXPECT_EQ(heater_clock_nearest_minute(at(30)), next);
  EXPECT_EQ(heater_clock_nearest_minute(at(59)), next);
}

TEST(HeaterClockNearestMinute, TheNextMinuteIsRightAcrossAnHourAMonthEndAndAYearEnd) {
  EXPECT_EQ(heater_clock_nearest_minute({.year = 2026, .month = 12, .day = 14, .hour = 11, .minute = 59, .second = 30}),
            (HeaterClock{.year = 2026, .month = 12, .day = 14, .hour = 12}));
  EXPECT_EQ(heater_clock_nearest_minute({.year = 2028, .month = 2, .day = 28, .hour = 23, .minute = 59, .second = 45}),
            (HeaterClock{.year = 2028, .month = 2, .day = 29}))
      << "a leap year";
  EXPECT_EQ(heater_clock_nearest_minute({.year = 2026, .month = 2, .day = 28, .hour = 23, .minute = 59, .second = 45}),
            (HeaterClock{.year = 2026, .month = 3, .day = 1}));
  EXPECT_EQ(heater_clock_nearest_minute({.year = 2026, .month = 12, .day = 31, .hour = 23, .minute = 59, .second = 59}),
            (HeaterClock{.year = 2027, .month = 1, .day = 1}));
}

TEST(HeaterClockNearestMinute, TheLastHalfMinuteOfTheLastYearLeavesTheRangeAndTheEncoderRefusesIt) {
  const HeaterClock nearest = heater_clock_nearest_minute(
      {.year = HEATER_CLOCK_YEAR_MAX, .month = 12, .day = 31, .hour = 23, .minute = 59, .second = 30});
  EXPECT_FALSE(heater_clock_is_valid(nearest));
  uint8_t payload[HEATER_CLOCK_PAYLOAD_SIZE];
  EXPECT_EQ(encode_clock_register_write(0x00, 0x0F, nearest, payload), 0u);
}

TEST(HeaterClockNearestMinute, AClockThatIsNotValidStaysAsItIs) {
  const HeaterClock never_set{};
  EXPECT_EQ(heater_clock_nearest_minute(never_set), never_set);
}
