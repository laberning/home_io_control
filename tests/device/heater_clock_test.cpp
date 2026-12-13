/// @file heater_clock_test.cpp
/// @brief A register heater's clock (device_heater_clock.h): the write payload a vendor bridge sent, refusals of a
/// field out of range, the weekday from Monday = 0, decoding the eight value bytes and the distance of two clocks.

#include "device_heater_clock.h"

#include <gtest/gtest.h>

#include <cstdint>
#include <vector>

using namespace esphome::home_io_control;

namespace {

using Bytes = std::vector<uint8_t>;

HeaterClock clock_of(uint16_t year, uint8_t month, uint8_t day, uint8_t hour = 0, uint8_t minute = 0,
                     uint8_t second = 0) {
  return {.year = year, .month = month, .day = day, .hour = hour, .minute = minute, .second = second};
}

Bytes encoded(const HeaterClock &clock) {
  uint8_t payload[HEATER_CLOCK_PAYLOAD_SIZE] = {};
  const size_t length = encode_heater_clock_write(clock, payload);
  return Bytes(payload, payload + length);
}

}  // namespace

// === Encoding ===

TEST(HeaterClockEncode, TheBridgesWriteOfSunday2026_11_29At09_10_01IsReproducedByteForByte) {
  // The payload of the write a vendor bridge sent when a Thermor Allure 3 G started (issue #285).
  EXPECT_EQ(encoded(clock_of(2026, 11, 29, 9, 10, 1)),
            (Bytes{0x0C, 0x61, 0x01, 0x0F, 0x01, 0x0A, 0x09, 0x1D, 0x06, 0x0B, 0xEA, 0x07}));
}

TEST(HeaterClockEncode, TheWeekdayByteIsWorkedOutFromTheDateNeverTaken) {
  EXPECT_EQ(encoded(clock_of(2026, 11, 16, 0, 0, 0))[8], 0) << "Monday";
  EXPECT_EQ(encoded(clock_of(2026, 11, 4, 18, 17, 58))[8], 2) << "Wednesday";
}

TEST(HeaterClockEncode, AFieldOutOfRangeEncodesNothing) {
  const HeaterClock good = clock_of(2026, 11, 29, 9, 10, 1);
  uint8_t payload[HEATER_CLOCK_PAYLOAD_SIZE];
  for (const HeaterClock &bad : {
           clock_of(2026, 11, 29, 9, 10, 60),  // second 60
           clock_of(2026, 11, 29, 9, 60, 0),   // minute 60
           clock_of(2026, 11, 29, 24, 0, 0),   // hour 24
           clock_of(2026, 11, 0, 9),           // day 0
           clock_of(2026, 11, 31, 9),          // November has 30 days
           clock_of(2026, 2, 29, 9),           // 2026 is no leap year
           clock_of(2026, 0, 1, 9),            // month 0
           clock_of(2026, 13, 1, 9),           // month 13
           clock_of(1999, 12, 31, 9),          // before the plausible range
           clock_of(2100, 1, 1, 9),            // after it
       }) {
    EXPECT_EQ(encode_heater_clock_write(bad, payload), 0u);
    EXPECT_FALSE(heater_clock_is_valid(bad));
  }
  EXPECT_TRUE(heater_clock_is_valid(good));
}

TEST(HeaterClockEncode, TheLeapDayOfALeapYearIsADate) {
  EXPECT_TRUE(heater_clock_is_valid(clock_of(2028, 2, 29)));
  EXPECT_FALSE(heater_clock_is_valid(clock_of(2028, 2, 30)));
  EXPECT_EQ(encoded(clock_of(2028, 2, 29, 12)).size(), HEATER_CLOCK_PAYLOAD_SIZE);
}

// === Weekday ===

TEST(HeaterClockWeekday, CountsFromMondayAtZero) {
  EXPECT_EQ(heater_clock_weekday(clock_of(2026, 11, 16)), 0) << "Monday";
  EXPECT_EQ(heater_clock_weekday(clock_of(2026, 11, 17)), 1) << "Tuesday";
  EXPECT_EQ(heater_clock_weekday(clock_of(2026, 11, 29)), 6) << "Sunday";
  EXPECT_EQ(heater_clock_weekday(clock_of(2028, 2, 29)), 1) << "Tuesday, a leap day";
}

TEST(HeaterClockWeekday, TheDatesOfTheCapturedClocksGiveTheCapturedWeekdayBytes) {
  EXPECT_EQ(heater_clock_weekday(clock_of(2026, 11, 4)), 2) << "Wednesday";
  EXPECT_EQ(heater_clock_weekday(clock_of(2026, 11, 6)), 4) << "Friday";
}

// === Decoding ===

TEST(HeaterClockDecode, TheEightBytesSpellTheClock) {
  const auto decoded = decode_heater_clock(Bytes{0x1C, 0x2A, 0x11, 0x04, 0x02, 0x0B, 0xEA, 0x07});
  ASSERT_TRUE(decoded.has_value());
  EXPECT_EQ(decoded->clock.second, 0x1C);
  EXPECT_EQ(decoded->clock.minute, 0x2A);
  EXPECT_EQ(decoded->clock.hour, 0x11);
  EXPECT_EQ(decoded->clock.day, 4);
  EXPECT_EQ(decoded->weekday_byte, 2);
  EXPECT_EQ(decoded->clock.month, 11);
  EXPECT_EQ(decoded->clock.year, 2026);
  EXPECT_TRUE(decoded->fields_valid);
}

TEST(HeaterClockDecode, ANeverSetClockDecodesWithFieldsThatAreNoDateAndTime) {
  const auto decoded = decode_heater_clock(Bytes{0x00, 0x00, 0x00, 0x00, 0xFF, 0x00, 0x00, 0x00});
  ASSERT_TRUE(decoded.has_value());
  EXPECT_FALSE(decoded->fields_valid);
}

TEST(HeaterClockDecode, AnAnswerThatIsNotEightBytesDecodesToNothing) {
  EXPECT_FALSE(decode_heater_clock(Bytes{}).has_value());
  EXPECT_FALSE(decode_heater_clock(Bytes{0x1C, 0x2A, 0x11, 0x04, 0x02, 0x0B, 0xEA}).has_value());
  EXPECT_FALSE(decode_heater_clock(Bytes{0x1C, 0x2A, 0x11, 0x04, 0x02, 0x0B, 0xEA, 0x07, 0x00}).has_value());
}

TEST(HeaterClockDecode, WhatTheWriteEncodesIsWhatTheReadDecodes) {
  const HeaterClock clock = clock_of(2027, 12, 31, 23, 59, 58);
  const Bytes payload = encoded(clock);
  const auto decoded = decode_heater_clock(std::span<const uint8_t>(payload).subspan(PRIVATE_REGISTER_HEADER_SIZE));
  ASSERT_TRUE(decoded.has_value());
  EXPECT_EQ(heater_clock_seconds_apart(decoded->clock, clock), 0u);
  EXPECT_EQ(decoded->weekday_byte, heater_clock_weekday(clock));
}

// === Distance ===

TEST(HeaterClockDistance, IsTheSameInBothDirectionsAndZeroForTheSameClock) {
  const HeaterClock a = clock_of(2026, 11, 29, 9, 10, 1);
  const HeaterClock b = clock_of(2026, 11, 29, 9, 11, 31);
  EXPECT_EQ(heater_clock_seconds_apart(a, b), 90u);
  EXPECT_EQ(heater_clock_seconds_apart(b, a), 90u);
  EXPECT_EQ(heater_clock_seconds_apart(a, a), 0u);
}

TEST(HeaterClockDistance, IsRightAcrossMidnight) {
  EXPECT_EQ(heater_clock_seconds_apart(clock_of(2026, 11, 29, 23, 59, 50), clock_of(2026, 11, 30, 0, 0, 10)), 20u);
}

TEST(HeaterClockDistance, IsRightAcrossAMonthEnd) {
  EXPECT_EQ(heater_clock_seconds_apart(clock_of(2026, 11, 30, 23, 59, 59), clock_of(2026, 12, 1, 0, 0, 1)), 2u);
  EXPECT_EQ(heater_clock_seconds_apart(clock_of(2028, 2, 29, 23, 59, 59), clock_of(2028, 3, 1, 0, 0, 0)), 1u)
      << "across a leap day";
}

TEST(HeaterClockDistance, IsRightAcrossAYearEnd) {
  EXPECT_EQ(heater_clock_seconds_apart(clock_of(2026, 12, 31, 23, 59, 30), clock_of(2027, 1, 1, 0, 0, 30)), 60u);
}

TEST(HeaterClockDistance, AClockThatIsNotValidIsNoDistance) {
  EXPECT_EQ(heater_clock_seconds_apart(clock_of(2026, 13, 1), clock_of(2026, 11, 1)), 0u);
}

TEST(HeaterClockFormat, WritesTheFieldsAsADateAndATime) {
  EXPECT_EQ(format_heater_clock(clock_of(2026, 11, 29, 9, 10, 1)), "2026-11-29 09:10:01");
}

// === A date register of an electric water heater (ADR 0161) ===

namespace {

Bytes encoded_register(uint8_t register_low, const HeaterClock &clock) {
  uint8_t payload[HEATER_CLOCK_PAYLOAD_SIZE] = {};
  const size_t length = encode_clock_register_write(0x00, register_low, clock, payload);
  return Bytes(payload, payload + length);
}

}  // namespace

TEST(HeaterClockEncode, TheBridgesAbsenceDatesToAThermorMalicioAreReproducedByteForByte) {
  // The two writes a vendor bridge sent to a Thermor Malicio when an absence was set from the vendor's cloud on
  // Saturday 2026-12-12 at 15:32:52, with the end a year later (a Sunday): registers 0x0062 and 0x0063.
  EXPECT_EQ(encoded_register(0x62, clock_of(2026, 12, 12, 15, 32, 52)),
            (Bytes{0x0C, 0x61, 0x00, 0x62, 0x34, 0x20, 0x0F, 0x0C, 0x05, 0x0C, 0xEA, 0x07}));
  EXPECT_EQ(encoded_register(0x63, clock_of(2027, 12, 12, 15, 32, 52)),
            (Bytes{0x0C, 0x61, 0x00, 0x63, 0x34, 0x20, 0x0F, 0x0C, 0x06, 0x0C, 0xEB, 0x07}));
}

TEST(HeaterClockEncode, TheClockWriteIsTheDateRegisterWriteOfRegister0x010F) {
  const HeaterClock clock = clock_of(2026, 11, 29, 9, 10, 1);
  uint8_t payload[HEATER_CLOCK_PAYLOAD_SIZE] = {};
  ASSERT_EQ(encode_clock_register_write(0x01, 0x0F, clock, payload), HEATER_CLOCK_PAYLOAD_SIZE);
  EXPECT_EQ(Bytes(payload, payload + HEATER_CLOCK_PAYLOAD_SIZE), encoded(clock));
}

TEST(HeaterClockEncode, ADateRegisterWriteOfAFieldOutOfRangeEncodesNothing) {
  EXPECT_TRUE(encoded_register(0x63, clock_of(2026, 2, 29, 12, 0, 0)).empty()) << "2026 is no leap year";
}

// === Order ===

TEST(HeaterClockBefore, IsStrictAndRightAcrossAYearEnd) {
  EXPECT_TRUE(heater_clock_before(clock_of(2026, 12, 31, 23, 59, 59), clock_of(2027, 1, 1, 0, 0, 0)));
  EXPECT_FALSE(heater_clock_before(clock_of(2027, 1, 1, 0, 0, 0), clock_of(2026, 12, 31, 23, 59, 59)));
  EXPECT_FALSE(heater_clock_before(clock_of(2026, 12, 12, 15, 0, 0), clock_of(2026, 12, 12, 15, 0, 0)));
}

TEST(HeaterClockBefore, AClockThatIsNotValidIsNeverBefore) {
  EXPECT_FALSE(heater_clock_before(clock_of(2026, 13, 1), clock_of(2027, 1, 1)));
  EXPECT_FALSE(heater_clock_before(clock_of(2026, 1, 1), clock_of(2026, 13, 1)));
}

// === Parsing ===

TEST(HeaterClockParse, ReadsADateAndATimeToTheMinuteOrToTheSecond) {
  const auto minute = parse_heater_clock("2026-12-13 05:30");
  ASSERT_TRUE(minute.has_value());
  EXPECT_EQ(format_heater_clock(*minute), "2026-12-13 05:30:00");
  const auto second = parse_heater_clock("2026-12-13T05:30:15");
  ASSERT_TRUE(second.has_value());
  EXPECT_EQ(format_heater_clock(*second), "2026-12-13 05:30:15");
}

TEST(HeaterClockParse, RefusesEveryOtherShapeAndAnyDateThatIsNone) {
  for (const char *text : {"", "2026-12-13", "2026-12-13 5:30", "2026-12-13 05:30:1", "2026/12/13 05:30",
                           "2026-12-13 05:30Z", "2026-12-13 05:30:00+01:00", "2026-12-13 05h30", "2026-02-29 05:30",
                           "2026-12-13 24:00", "2026-12-32 05:30", "1999-12-13 05:30", "2026-12-13 05:3a"})
    EXPECT_FALSE(parse_heater_clock(text).has_value()) << text;
}
