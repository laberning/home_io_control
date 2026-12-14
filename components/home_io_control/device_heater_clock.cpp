/// @file device_heater_clock.cpp
/// @brief A register heater's clock: validation, weekday, encoding, decoding and the distance of two clocks.
/// @ingroup hioc_devices

#include "device_heater_clock.h"

#include "device_heating.h"

#include <array>
#include <cstdio>

namespace esphome {
namespace home_io_control {

namespace {

constexpr int64_t SECONDS_PER_MINUTE = 60;
constexpr int64_t SECONDS_PER_HOUR = 3600;
constexpr int64_t SECONDS_PER_DAY = 86400;
constexpr uint8_t HOURS_PER_DAY = 24;
constexpr uint8_t MINUTES_PER_HOUR = 60;
constexpr uint8_t HALF_MINUTE_S = 30;
constexpr uint8_t MONTHS_PER_YEAR = 12;
constexpr uint8_t BYTE_BITS = 8;
constexpr uint8_t BYTE_MASK = 0xFF;

// Day counting, in the March-based civil calendar (a leap day is the last day of its year), over 400-year eras.
constexpr unsigned LEAP_YEAR_STEP = 4;
constexpr unsigned CENTURY = 100;
constexpr unsigned LEAP_CENTURY_STEP = 400;
constexpr int64_t DAYS_PER_ERA = 146097;  // days in 400 Gregorian years
constexpr int64_t DAYS_PER_YEAR = 365;
constexpr int64_t DAYS_FROM_MARCH_BASE_TO_EPOCH = 719468;  // 0000-03-01 to 1970-01-01
constexpr int64_t MARCH = 3;
constexpr int64_t DAYS_IN_FIVE_MONTHS = 153;  // March to July: the pattern of month lengths repeats every five months
constexpr int64_t MONTH_DAY_OFFSET = 2;
constexpr int64_t MONTHS_IN_PATTERN = 5;

/// 1970-01-01 was a Thursday, which is 3 with Monday = 0.
constexpr int64_t EPOCH_WEEKDAY = 3;
constexpr int64_t WEEK_DAYS = 7;

constexpr uint8_t FEBRUARY = 2;
constexpr uint8_t LEAP_FEBRUARY_DAYS = 29;
constexpr std::array<uint8_t, MONTHS_PER_YEAR> DAYS_IN_MONTH = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};

// Positions of the fields in the eight value bytes, in the order the register holds them.
constexpr size_t BYTE_SECOND = 0;
constexpr size_t BYTE_MINUTE = 1;
constexpr size_t BYTE_HOUR = 2;
constexpr size_t BYTE_DAY = 3;
constexpr size_t BYTE_WEEKDAY = 4;
constexpr size_t BYTE_MONTH = 5;
constexpr size_t BYTE_YEAR_LOW = 6;
constexpr size_t BYTE_YEAR_HIGH = 7;

constexpr bool is_leap_year(unsigned year) {
  return (year % LEAP_YEAR_STEP == 0 && year % CENTURY != 0) || year % LEAP_CENTURY_STEP == 0;
}

constexpr uint8_t days_in_month(uint16_t year, uint8_t month) {
  return month == FEBRUARY && is_leap_year(year) ? LEAP_FEBRUARY_DAYS : DAYS_IN_MONTH[month - 1];
}

/// Days from 1970-01-01 to a valid date (the civil-calendar day count of the proleptic Gregorian calendar).
int64_t days_since_epoch(const HeaterClock &clock) {
  const int64_t year = clock.month < MARCH ? clock.year - 1 : clock.year;
  const int64_t era = year / static_cast<int64_t>(LEAP_CENTURY_STEP);  // positive: HEATER_CLOCK_YEAR_MIN
  const int64_t year_of_era = year - (era * LEAP_CENTURY_STEP);
  const int64_t month_from_march = clock.month >= MARCH ? clock.month - MARCH : clock.month + MONTHS_PER_YEAR - MARCH;
  const int64_t day_of_year =
      (((DAYS_IN_FIVE_MONTHS * month_from_march) + MONTH_DAY_OFFSET) / MONTHS_IN_PATTERN) + clock.day - 1;
  const int64_t day_of_era =
      (year_of_era * DAYS_PER_YEAR) + (year_of_era / LEAP_YEAR_STEP) - (year_of_era / CENTURY) + day_of_year;
  return (era * DAYS_PER_ERA) + day_of_era - DAYS_FROM_MARCH_BASE_TO_EPOCH;
}

int64_t seconds_since_epoch(const HeaterClock &clock) {
  return (days_since_epoch(clock) * SECONDS_PER_DAY) + (static_cast<int64_t>(clock.hour) * SECONDS_PER_HOUR) +
         (static_cast<int64_t>(clock.minute) * SECONDS_PER_MINUTE) + clock.second;
}

}  // namespace

bool heater_clock_is_valid(const HeaterClock &clock) {
  if (clock.year < HEATER_CLOCK_YEAR_MIN || clock.year > HEATER_CLOCK_YEAR_MAX || clock.month < 1 ||
      clock.month > MONTHS_PER_YEAR || clock.day < 1)
    return false;
  return clock.day <= days_in_month(clock.year, clock.month) && clock.hour < HOURS_PER_DAY &&
         clock.minute < MINUTES_PER_HOUR && clock.second < SECONDS_PER_MINUTE;
}

uint8_t heater_clock_weekday(const HeaterClock &clock) {
  if (!heater_clock_is_valid(clock))
    return 0;
  const int64_t days = days_since_epoch(clock) + EPOCH_WEEKDAY;
  return static_cast<uint8_t>(((days % WEEK_DAYS) + WEEK_DAYS) % WEEK_DAYS);
}

HeaterClock heater_clock_nearest_minute(const HeaterClock &clock) {
  if (!heater_clock_is_valid(clock))
    return clock;
  HeaterClock nearest = clock;
  nearest.second = 0;
  if (clock.second < HALF_MINUTE_S || ++nearest.minute < MINUTES_PER_HOUR)
    return nearest;
  nearest.minute = 0;
  if (++nearest.hour < HOURS_PER_DAY)
    return nearest;
  nearest.hour = 0;
  if (++nearest.day <= days_in_month(clock.year, clock.month))
    return nearest;
  nearest.day = 1;
  if (++nearest.month <= MONTHS_PER_YEAR)
    return nearest;
  nearest.month = 1;
  nearest.year++;
  return nearest;
}

size_t encode_clock_register_write(uint8_t register_high, uint8_t register_low, const HeaterClock &clock,
                                   uint8_t out[HEATER_CLOCK_PAYLOAD_SIZE]) {
  if (!heater_clock_is_valid(clock))
    return 0;
  write_private_register_header(PRIVATE_REGISTER_DIRECTION_SET, register_high, register_low, out);
  uint8_t *value = out + PRIVATE_REGISTER_HEADER_SIZE;
  value[BYTE_SECOND] = clock.second;
  value[BYTE_MINUTE] = clock.minute;
  value[BYTE_HOUR] = clock.hour;
  value[BYTE_DAY] = clock.day;
  value[BYTE_WEEKDAY] = heater_clock_weekday(clock);
  value[BYTE_MONTH] = clock.month;
  value[BYTE_YEAR_LOW] = static_cast<uint8_t>(clock.year & BYTE_MASK);
  value[BYTE_YEAR_HIGH] = static_cast<uint8_t>(clock.year >> BYTE_BITS);
  return HEATER_CLOCK_PAYLOAD_SIZE;
}

size_t encode_heater_clock_write(const HeaterClock &clock, uint8_t out[HEATER_CLOCK_PAYLOAD_SIZE]) {
  return encode_clock_register_write(HEATING_REGISTER_HIGH_BYTE, HEATER_CLOCK_REGISTER, clock, out);
}

std::optional<DecodedHeaterClock> decode_heater_clock(std::span<const uint8_t> value) {
  if (value.size() != HEATER_CLOCK_VALUE_SIZE)
    return std::nullopt;
  DecodedHeaterClock decoded;
  decoded.clock.second = value[BYTE_SECOND];
  decoded.clock.minute = value[BYTE_MINUTE];
  decoded.clock.hour = value[BYTE_HOUR];
  decoded.clock.day = value[BYTE_DAY];
  decoded.weekday_byte = value[BYTE_WEEKDAY];
  decoded.clock.month = value[BYTE_MONTH];
  decoded.clock.year = static_cast<uint16_t>(value[BYTE_YEAR_LOW] | (value[BYTE_YEAR_HIGH] << BYTE_BITS));
  decoded.fields_valid = heater_clock_is_valid(decoded.clock);
  return decoded;
}

std::optional<ReadableClockKind> readable_clock_kind(DeviceFeatures features) {
  if (has_feature(features, device_feature::HEATER_CLOCK))
    return RADIATOR_CLOCK;
  if (has_feature(features, device_feature::HOT_WATER_READABLE_CLOCK))
    return WATER_HEATER_READABLE_CLOCK;
  return std::nullopt;
}

std::optional<int64_t> heater_clock_signed_seconds(const HeaterClock &a, const HeaterClock &b) {
  if (!heater_clock_is_valid(a) || !heater_clock_is_valid(b))
    return std::nullopt;
  return seconds_since_epoch(a) - seconds_since_epoch(b);
}

uint32_t heater_clock_seconds_apart(const HeaterClock &a, const HeaterClock &b) {
  const std::optional<int64_t> distance = heater_clock_signed_seconds(a, b);
  if (!distance)
    return 0;
  return static_cast<uint32_t>(*distance < 0 ? -*distance : *distance);
}

bool heater_clock_before(const HeaterClock &a, const HeaterClock &b) {
  if (!heater_clock_is_valid(a) || !heater_clock_is_valid(b))
    return false;
  return seconds_since_epoch(a) < seconds_since_epoch(b);
}

std::optional<HeaterClock> parse_heater_clock(std::string_view text) {
  // `YYYY-MM-DD HH:MM` or `YYYY-MM-DD HH:MM:SS`: the positions of the separators and of the fields.
  static constexpr size_t SHORT_LENGTH = 16;
  static constexpr size_t LONG_LENGTH = 19;
  static constexpr size_t YEAR_AT = 0;
  static constexpr size_t YEAR_DIGITS = 4;
  static constexpr size_t MONTH_AT = 5;
  static constexpr size_t DAY_AT = 8;
  static constexpr size_t HOUR_AT = 11;
  static constexpr size_t MINUTE_AT = 14;
  static constexpr size_t SECOND_AT = 17;
  static constexpr size_t FIELD_DIGITS = 2;
  static constexpr unsigned DECIMAL_BASE = 10;
  if (text.size() != SHORT_LENGTH && text.size() != LONG_LENGTH)
    return std::nullopt;
  const bool has_seconds = text.size() == LONG_LENGTH;
  const char date_time_separator = text[HOUR_AT - 1];
  if (text[MONTH_AT - 1] != '-' || text[DAY_AT - 1] != '-' ||
      (date_time_separator != ' ' && date_time_separator != 'T') || text[MINUTE_AT - 1] != ':' ||
      (has_seconds && text[SECOND_AT - 1] != ':'))
    return std::nullopt;
  const auto number = [&](size_t first, size_t digits, unsigned &out) {
    out = 0;
    for (size_t i = first; i < first + digits; i++) {
      if (text[i] < '0' || text[i] > '9')
        return false;
      out = (out * DECIMAL_BASE) + static_cast<unsigned>(text[i] - '0');
    }
    return true;
  };
  unsigned year = 0;
  unsigned month = 0;
  unsigned day = 0;
  unsigned hour = 0;
  unsigned minute = 0;
  unsigned second = 0;
  if (!number(YEAR_AT, YEAR_DIGITS, year) || !number(MONTH_AT, FIELD_DIGITS, month) ||
      !number(DAY_AT, FIELD_DIGITS, day) || !number(HOUR_AT, FIELD_DIGITS, hour) ||
      !number(MINUTE_AT, FIELD_DIGITS, minute) || (has_seconds && !number(SECOND_AT, FIELD_DIGITS, second)))
    return std::nullopt;
  const HeaterClock clock{.year = static_cast<uint16_t>(year),
                          .month = static_cast<uint8_t>(month),
                          .day = static_cast<uint8_t>(day),
                          .hour = static_cast<uint8_t>(hour),
                          .minute = static_cast<uint8_t>(minute),
                          .second = static_cast<uint8_t>(second)};
  if (!heater_clock_is_valid(clock))
    return std::nullopt;
  return clock;
}

std::string format_heater_clock(const HeaterClock &clock) {
  char text[sizeof("65535-255-255 255:255:255")];
  snprintf(text, sizeof(text), "%04u-%02u-%02u %02u:%02u:%02u", static_cast<unsigned>(clock.year),
           static_cast<unsigned>(clock.month), static_cast<unsigned>(clock.day), static_cast<unsigned>(clock.hour),
           static_cast<unsigned>(clock.minute), static_cast<unsigned>(clock.second));
  return text;
}

}  // namespace home_io_control
}  // namespace esphome
