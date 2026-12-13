/// @file decisions_clock_test.cpp
/// @brief The pure rules that keep a register heater's clock in step (decisions_clock.h): in step or to be set, the
/// check interval across the 32-bit wrap of the millisecond counter; and what the date registers of an absence tell.

#include "decisions_clock.h"

#include <gtest/gtest.h>

#include <cstdint>
#include <optional>
#include <vector>

using namespace esphome::home_io_control;
using decisions::absence_date_from_answer;
using decisions::absence_dates_cover;
using decisions::classify_heater_clock;
using decisions::clock_check_due;
using decisions::HeaterClockVerdict;

namespace {

HeaterClock hub_time() { return {.year = 2026, .month = 11, .day = 29, .hour = 9, .minute = 10, .second = 1}; }

/// The heater's clock for a set of value bytes.
DecodedHeaterClock decode(std::vector<uint8_t> bytes) { return *decode_heater_clock(bytes); }

HeaterClockVerdict verdict(const DecodedHeaterClock &heater, const HeaterClock &hub = hub_time()) {
  return classify_heater_clock(heater, hub, decisions::HEATER_CLOCK_TOLERANCE_S);
}

}  // namespace

// === Judging a clock ===

TEST(DecisionsClock, AClockOnTheHubsTimeWithTheRightWeekdayIsInStep) {
  EXPECT_EQ(verdict(decode({0x01, 0x0A, 0x09, 0x1D, 0x06, 0x0B, 0xEA, 0x07})), HeaterClockVerdict::IN_STEP);
}

TEST(DecisionsClock, AClockWithinAMinuteIsInStepOnEitherSide) {
  EXPECT_EQ(verdict(decode({0x1E, 0x0A, 0x09, 0x1D, 0x06, 0x0B, 0xEA, 0x07})), HeaterClockVerdict::IN_STEP)
      << "09:10:30 is 29 s ahead of 09:10:01";
  EXPECT_EQ(verdict(decode({0x3B, 0x09, 0x09, 0x1D, 0x06, 0x0B, 0xEA, 0x07})), HeaterClockVerdict::IN_STEP)
      << "09:09:59 is 2 s behind";
}

TEST(DecisionsClock, AClockFurtherThanTheToleranceOffIsToBeSet) {
  // 09:08:01 is 120 s behind 09:10:01.
  EXPECT_EQ(verdict(decode({0x01, 0x08, 0x09, 0x1D, 0x06, 0x0B, 0xEA, 0x07})), HeaterClockVerdict::TO_BE_SET);
  // 09:11:02 is 61 s ahead.
  EXPECT_EQ(verdict(decode({0x02, 0x0B, 0x09, 0x1D, 0x06, 0x0B, 0xEA, 0x07})), HeaterClockVerdict::TO_BE_SET);
}

TEST(DecisionsClock, ADistanceOfExactlyTheToleranceIsInStep) {
  EXPECT_EQ(verdict(decode({0x01, 0x09, 0x09, 0x1D, 0x06, 0x0B, 0xEA, 0x07})), HeaterClockVerdict::IN_STEP)
      << "60 s behind";
}

TEST(DecisionsClock, AWeekdayThatDoesNotBelongToTheDateIsToBeSetAlthoughTheTimeIsRight) {
  EXPECT_EQ(verdict(decode({0x01, 0x0A, 0x09, 0x1D, 0x02, 0x0B, 0xEA, 0x07})), HeaterClockVerdict::TO_BE_SET);
}

TEST(DecisionsClock, FieldsThatAreNoDateAndTimeAreToBeSet) {
  EXPECT_EQ(verdict(decode({0x00, 0x00, 0x00, 0x00, 0xFF, 0x00, 0x00, 0x00})), HeaterClockVerdict::TO_BE_SET);
  EXPECT_EQ(verdict(decode({0x3C, 0x0A, 0x09, 0x1D, 0x06, 0x0B, 0xEA, 0x07})), HeaterClockVerdict::TO_BE_SET)
      << "second 60";
}

TEST(DecisionsClock, TheDistanceIsRightAcrossMidnightAMonthEndAndAYearEnd) {
  const HeaterClock after_midnight{.year = 2026, .month = 12, .day = 1, .hour = 0, .minute = 0, .second = 5};
  // 2026-11-30 23:59:50 (Monday = 0: a Monday), 15 s before the hub's time.
  EXPECT_EQ(verdict(decode({0x32, 0x3B, 0x17, 0x1E, 0x00, 0x0B, 0xEA, 0x07}), after_midnight),
            HeaterClockVerdict::IN_STEP);
  const HeaterClock new_year{.year = 2027, .month = 1, .day = 1, .hour = 0, .minute = 0, .second = 20};
  // 2026-12-31 23:59:40 (a Thursday = 3), 40 s before.
  EXPECT_EQ(verdict(decode({0x28, 0x3B, 0x17, 0x1F, 0x03, 0x0C, 0xEA, 0x07}), new_year), HeaterClockVerdict::IN_STEP);
}

TEST(DecisionsClock, TheConfirmationToleranceIsTighterThanTheOneThatLeavesAClockAlone) {
  // 30 s behind: in step for the check, not close enough for a write that has to hold.
  const DecodedHeaterClock thirty_behind = decode({0x01, 0x0A, 0x09, 0x1D, 0x06, 0x0B, 0xEA, 0x07});
  HeaterClock hub = hub_time();
  hub.second = 31;
  EXPECT_EQ(classify_heater_clock(thirty_behind, hub, decisions::HEATER_CLOCK_TOLERANCE_S),
            HeaterClockVerdict::IN_STEP);
  EXPECT_EQ(classify_heater_clock(thirty_behind, hub, decisions::HEATER_CLOCK_CONFIRM_TOLERANCE_S),
            HeaterClockVerdict::TO_BE_SET);
}

// === Timing ===

TEST(DecisionsClock, ACheckIsDueFromItsDueTimeOn) {
  EXPECT_FALSE(clock_check_due(999, 1000));
  EXPECT_TRUE(clock_check_due(1000, 1000));
  EXPECT_TRUE(clock_check_due(1001, 1000));
}

TEST(DecisionsClock, ACheckDueJustBeforeTheWrapIsDueAfterIt) {
  const uint32_t due = 0xFFFFFF00u;
  EXPECT_FALSE(clock_check_due(0xFFFFFE00u, due));
  EXPECT_TRUE(clock_check_due(0xFFFFFF00u, due));
  EXPECT_TRUE(clock_check_due(0x00000010u, due)) << "the counter has wrapped past the due time";
}

TEST(DecisionsClock, ACheckDueJustAfterTheWrapIsNotDueBeforeIt) {
  const uint32_t due = 0x00000100u;
  EXPECT_FALSE(clock_check_due(0xFFFFFF00u, due));
  EXPECT_FALSE(clock_check_due(0x000000FFu, due));
  EXPECT_TRUE(clock_check_due(0x00000100u, due));
}

TEST(DecisionsClock, TheLimitsAreTheDocumentedOnes) {
  EXPECT_EQ(decisions::HEATER_CLOCK_TOLERANCE_S, 60u);
  EXPECT_EQ(decisions::HEATER_CLOCK_CONFIRM_TOLERANCE_S, 10u);
  EXPECT_EQ(decisions::HEATER_CLOCK_CHECK_INTERVAL_MS, 3600000u);
  EXPECT_EQ(decisions::HEATER_CLOCK_MAX_SETS_IN_A_ROW, 3u);
}

// === Giving up on a clock that does not stay ===

TEST(DecisionsClock, AClockMayBeSetUntilItWasSetThreeTimesInARow) {
  EXPECT_TRUE(decisions::clock_set_allowed(0));
  EXPECT_TRUE(decisions::clock_set_allowed(1));
  EXPECT_TRUE(decisions::clock_set_allowed(2));
  EXPECT_FALSE(decisions::clock_set_allowed(3));
  EXPECT_FALSE(decisions::clock_set_allowed(255));
}

// === A clock that is written without a read ===

TEST(DecisionsClock, AMissedBlindWriteIsTriedAtTheNextPollUntilTheThirdMissInARow) {
  EXPECT_TRUE(decisions::clock_write_retries_at_next_poll(1));
  EXPECT_TRUE(decisions::clock_write_retries_at_next_poll(2));
  EXPECT_FALSE(decisions::clock_write_retries_at_next_poll(3));
  EXPECT_FALSE(decisions::clock_write_retries_at_next_poll(255));
}

// --- The dates of a dated absence (ADR 0161) ---

namespace {

constexpr HeaterClock absence_at(uint8_t hour, uint8_t minute) {
  return {.year = 2026, .month = 12, .day = 13, .hour = hour, .minute = minute};
}

}  // namespace

TEST(DecisionsClock, AnAbsenceDateReadOnTheFullHourKeepsTheKnownMinutesOfThatHourOnly) {
  const HeaterClock known = absence_at(14, 25);
  EXPECT_EQ(absence_date_from_answer(absence_at(14, 0), known), known);
  EXPECT_EQ(absence_date_from_answer(absence_at(15, 0), known), absence_at(15, 0)) << "another hour";
  EXPECT_EQ(absence_date_from_answer(absence_at(14, 10), known), absence_at(14, 10)) << "a heater that tells minutes";
  EXPECT_EQ(absence_date_from_answer(absence_at(14, 0), std::nullopt), absence_at(14, 0)) << "nothing known";
  HeaterClock next_day = absence_at(14, 0);
  next_day.day = 14;
  EXPECT_EQ(absence_date_from_answer(next_day, known), next_day) << "another day";
}

TEST(DecisionsClock, AbsenceDatesCoverTheTimeFromTheirStartToTheLastMinuteOfTheEndsHour) {
  const DhwAbsenceWindow window{.start = absence_at(14, 0), .end = absence_at(16, 0)};
  EXPECT_FALSE(absence_dates_cover(window, absence_at(13, 59)));
  EXPECT_TRUE(absence_dates_cover(window, absence_at(14, 0)));
  EXPECT_TRUE(absence_dates_cover(window, absence_at(16, 59)));
  EXPECT_FALSE(absence_dates_cover(window, absence_at(17, 0)));
}
