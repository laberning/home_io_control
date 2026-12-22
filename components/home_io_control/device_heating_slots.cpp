/// @file device_heating_slots.cpp
/// @brief A heat-pump water heater's heating slots: decoding, encoding, the text form and the limits of a write.
/// @ingroup hioc_devices

#include "device_heating_slots.h"

#include <algorithm>
#include <cctype>
#include <cstdio>

namespace esphome {
namespace home_io_control {

namespace {

constexpr uint8_t HOURS_PER_DAY = 24;
constexpr uint8_t MINUTES_PER_HOUR = static_cast<uint8_t>(HEATING_SLOT_MINUTES_PER_HOUR);
constexpr uint8_t DECIMAL_BASE = 10;
/// Room for `HH:MM-HH:MM` with every byte printed at its widest, which the compiler assumes.
constexpr size_t SLOT_TEXT_BUFFER_SIZE = 16;
constexpr uint16_t MINUTES_PER_DAY = static_cast<uint16_t>(HOURS_PER_DAY) * MINUTES_PER_HOUR;

// Positions of the times in the eight value bytes: the first slot's start and end, then the second's.
constexpr size_t BYTE_FIRST_START_HOUR = 0;
constexpr size_t BYTE_FIRST_START_MINUTE = 1;
constexpr size_t BYTE_FIRST_END_HOUR = 2;
constexpr size_t BYTE_FIRST_END_MINUTE = 3;
constexpr size_t BYTE_SECOND_START_HOUR = 4;
constexpr size_t BYTE_SECOND_START_MINUTE = 5;
constexpr size_t BYTE_SECOND_END_HOUR = 6;
constexpr size_t BYTE_SECOND_END_MINUTE = 7;

/// The text of a slot that is off.
constexpr std::string_view OFF_TEXT = "off";

bool is_time_of_day(const HeatingSlotTime &time) { return time.hour < HOURS_PER_DAY && time.minute < MINUTES_PER_HOUR; }

bool slot_is_time_of_day(const HeatingSlot &slot) { return is_time_of_day(slot.start) && is_time_of_day(slot.end); }

bool is_step(const HeatingSlotTime &time) { return time.minute % HEATING_SLOT_STEP_MINUTES == 0; }

/// Whether the slot's start lies inside the other slot, on the 24-hour circle.
bool starts_inside(const HeatingSlot &slot, const HeatingSlot &other) {
  const auto distance = static_cast<uint16_t>(
      (slot.start.minutes_of_day() + MINUTES_PER_DAY - other.start.minutes_of_day()) % MINUTES_PER_DAY);
  return distance < other.length_minutes();
}

/// Whether two slots share a minute. Two slots that run do exactly when either start lies inside the other; a slot that
/// is off runs at no time, wherever its kept start lies.
bool slots_overlap(const HeatingSlot &a, const HeatingSlot &b) {
  return !a.is_off() && !b.is_off() && (starts_inside(a, b) || starts_inside(b, a));
}

/// The longest first slot of a heater with DeviceFeature::HOT_WATER_FIRST_SLOT_TO_12_HOURS.
constexpr uint8_t SHORTER_FIRST_SLOT_MAX_HOURS = 12;

/// Whether a length lies within two limits, both included.
bool within_hours(uint16_t minutes, uint8_t min_h, uint8_t max_h) {
  return minutes >= min_h * HEATING_SLOT_MINUTES_PER_HOUR && minutes <= max_h * HEATING_SLOT_MINUTES_PER_HOUR;
}

// === Parsing ===

/// Splits off the text before the first occurrence of a separator.
std::string_view take_until(std::string_view &text, char separator) {
  const size_t at = text.find(separator);
  const std::string_view head = text.substr(0, at);
  text = at == std::string_view::npos ? std::string_view{} : text.substr(at + 1);
  return head;
}

std::string_view trimmed(std::string_view text) {
  constexpr std::string_view spaces = " \t";
  const size_t first = text.find_first_not_of(spaces);
  if (first == std::string_view::npos)
    return {};
  return text.substr(first, text.find_last_not_of(spaces) - first + 1);
}

bool equals_ignoring_case(std::string_view text, std::string_view lower_case) {
  if (text.size() != lower_case.size())
    return false;
  for (size_t i = 0; i < text.size(); i++) {
    if (std::tolower(static_cast<unsigned char>(text[i])) != lower_case[i])
      return false;
  }
  return true;
}

bool all_digits(std::string_view text) {
  if (text.empty())
    return false;
  return std::ranges::all_of(text, [](char c) { return c >= '0' && c <= '9'; });
}

/// One number of at most two digits.
uint8_t two_digit_number(std::string_view digits) {
  uint8_t value = 0;
  for (const char c : digits)
    value = static_cast<uint8_t>((value * DECIMAL_BASE) + (c - '0'));
  return value;
}

/// What the text of one time came to: a time, text that is no time at all, or digits that are no time of day.
struct TimeParse {
  HeatingSlotTime time;
  HeatingSlotsRefusal refusal{HeatingSlotsRefusal::NONE};
};

/// `H:MM` or `HH:MM`.
TimeParse parse_time(std::string_view text) {
  std::string_view rest = trimmed(text);
  const std::string_view hour = take_until(rest, ':');
  const std::string_view minute = rest;
  // A minute is always two digits; an hour one or two. A second colon, a sign or a letter is no time at all.
  if (!all_digits(hour) || hour.size() > 2 || !all_digits(minute) || minute.size() != 2)
    return {.time = {}, .refusal = HeatingSlotsRefusal::SHAPE};
  const HeatingSlotTime time{.hour = two_digit_number(hour), .minute = two_digit_number(minute)};
  if (!is_time_of_day(time))
    return {.time = {}, .refusal = HeatingSlotsRefusal::NOT_A_TIME};
  return {.time = time, .refusal = HeatingSlotsRefusal::NONE};
}

/// What the text of one slot came to.
struct SlotParse {
  HeatingSlot slot;
  HeatingSlotsRefusal refusal{HeatingSlotsRefusal::NONE};
};

/// `HH:MM-HH:MM`, or `off`, which keeps the start the heater holds (@p held_start).
SlotParse parse_slot(std::string_view text, const HeatingSlotTime &held_start) {
  const std::string_view slot_text = trimmed(text);
  if (equals_ignoring_case(slot_text, OFF_TEXT))
    return {.slot = {.start = held_start, .end = held_start}, .refusal = HeatingSlotsRefusal::NONE};
  std::string_view rest = slot_text;
  const std::string_view start_text = take_until(rest, '-');
  const TimeParse start = parse_time(start_text);
  const TimeParse end = parse_time(rest);
  if (start.refusal != HeatingSlotsRefusal::NONE)
    return {.slot = {}, .refusal = start.refusal};
  if (end.refusal != HeatingSlotsRefusal::NONE)
    return {.slot = {}, .refusal = end.refusal};
  return {.slot = {.start = start.time, .end = end.time}, .refusal = HeatingSlotsRefusal::NONE};
}

}  // namespace

uint16_t HeatingSlot::length_minutes() const {
  return static_cast<uint16_t>((this->end.minutes_of_day() + MINUTES_PER_DAY - this->start.minutes_of_day()) %
                               MINUTES_PER_DAY);
}

HeatingSlotLimits heating_slot_limits(DeviceFeatures features, uint8_t product_total_min_h) {
  HeatingSlotLimits limits;
  limits.total_min_h = std::max(limits.total_min_h, product_total_min_h);
  if (has_feature(features, DeviceFeature::HOT_WATER_FIRST_SLOT_TO_12_HOURS))
    limits.first_max_h = SHORTER_FIRST_SLOT_MAX_HOURS;
  return limits;
}

std::string heating_slots_refusal_text(HeatingSlotsRefusal refusal, const HeatingSlotLimits &limits) {
  switch (refusal) {
    case HeatingSlotsRefusal::NONE:
      return "";
    case HeatingSlotsRefusal::SHAPE:
      return "the text is not HH:MM-HH:MM, HH:MM-HH:MM (the second slot may be off or left out)";
    case HeatingSlotsRefusal::NOT_A_TIME:
      return "a time has an hour above 23 or a minute above 59";
    case HeatingSlotsRefusal::NOT_A_STEP:
      return "a time is not on a full or half hour";
    case HeatingSlotsRefusal::FIRST_LENGTH:
      return "the first slot must run " + std::to_string(limits.first_min_h) + " to " +
             std::to_string(limits.first_max_h) + " hours";
    case HeatingSlotsRefusal::OVERLAP:
      return "the two slots overlap";
    case HeatingSlotsRefusal::TOTAL_LENGTH:
      return "both slots together must run " + std::to_string(limits.total_min_h) + " to " +
             std::to_string(limits.total_max_h) + " hours";
    case HeatingSlotsRefusal::SECOND_LENGTH:
      return "the second slot must be off or run at least " + std::to_string(limits.second_min_h) + " hours";
  }
  return "";
}

std::optional<HeatingSlots> decode_heating_slots(std::span<const uint8_t> value) {
  if (value.size() != HEATING_SLOTS_VALUE_SIZE)
    return std::nullopt;
  const HeatingSlots slots{
      .first = {.start = {.hour = value[BYTE_FIRST_START_HOUR], .minute = value[BYTE_FIRST_START_MINUTE]},
                .end = {.hour = value[BYTE_FIRST_END_HOUR], .minute = value[BYTE_FIRST_END_MINUTE]}},
      .second = {.start = {.hour = value[BYTE_SECOND_START_HOUR], .minute = value[BYTE_SECOND_START_MINUTE]},
                 .end = {.hour = value[BYTE_SECOND_END_HOUR], .minute = value[BYTE_SECOND_END_MINUTE]}}};
  if (!slot_is_time_of_day(slots.first) || !slot_is_time_of_day(slots.second))
    return std::nullopt;
  return slots;
}

size_t encode_heating_slots_write(const HeatingSlots &slots, uint8_t out[HEATING_SLOTS_PAYLOAD_SIZE]) {
  if (!slot_is_time_of_day(slots.first) || !slot_is_time_of_day(slots.second))
    return 0;
  write_private_register_header(PRIVATE_REGISTER_DIRECTION_SET, DHW_REGISTER_HIGH_BYTE, DHW_HEATING_SLOTS_REGISTER,
                                out);
  uint8_t *value = out + PRIVATE_REGISTER_HEADER_SIZE;
  value[BYTE_FIRST_START_HOUR] = slots.first.start.hour;
  value[BYTE_FIRST_START_MINUTE] = slots.first.start.minute;
  value[BYTE_FIRST_END_HOUR] = slots.first.end.hour;
  value[BYTE_FIRST_END_MINUTE] = slots.first.end.minute;
  value[BYTE_SECOND_START_HOUR] = slots.second.start.hour;
  value[BYTE_SECOND_START_MINUTE] = slots.second.start.minute;
  value[BYTE_SECOND_END_HOUR] = slots.second.end.hour;
  value[BYTE_SECOND_END_MINUTE] = slots.second.end.minute;
  return HEATING_SLOTS_PAYLOAD_SIZE;
}

std::string format_heating_slots(const HeatingSlots &slots) {
  const auto format_slot = [](const HeatingSlot &slot) {
    if (slot.is_off())
      return std::string(OFF_TEXT);
    char text[SLOT_TEXT_BUFFER_SIZE];
    snprintf(text, sizeof(text), "%02u:%02u-%02u:%02u", static_cast<unsigned>(slot.start.hour),
             static_cast<unsigned>(slot.start.minute), static_cast<unsigned>(slot.end.hour),
             static_cast<unsigned>(slot.end.minute));
    return std::string(text);
  };
  return format_slot(slots.first) + ", " + format_slot(slots.second);
}

HeatingSlotsRefusal heating_slots_write_refusal(const HeatingSlots &slots, const HeatingSlotLimits &limits) {
  if (!slot_is_time_of_day(slots.first) || !slot_is_time_of_day(slots.second))
    return HeatingSlotsRefusal::NOT_A_TIME;
  for (const HeatingSlot &slot : {slots.first, slots.second}) {
    if (!is_step(slot.start) || !is_step(slot.end))
      return HeatingSlotsRefusal::NOT_A_STEP;
  }
  const uint16_t first = slots.first.length_minutes();
  if (!within_hours(first, limits.first_min_h, limits.first_max_h))
    return HeatingSlotsRefusal::FIRST_LENGTH;
  if (slots_overlap(slots.first, slots.second))
    return HeatingSlotsRefusal::OVERLAP;
  const auto total = static_cast<uint16_t>(first + slots.second.length_minutes());
  if (!within_hours(total, limits.total_min_h, limits.total_max_h))
    return HeatingSlotsRefusal::TOTAL_LENGTH;
  if (!slots.second.is_off() && slots.second.length_minutes() < limits.second_min_h * HEATING_SLOT_MINUTES_PER_HOUR)
    return HeatingSlotsRefusal::SECOND_LENGTH;
  return HeatingSlotsRefusal::NONE;
}

HeatingSlotsParse parse_heating_slots(std::string_view text, const HeatingSlots &held,
                                      const HeatingSlotLimits &limits) {
  std::string_view rest = text;
  const std::string_view first_text = take_until(rest, ',');
  const std::string_view second_text = trimmed(rest);
  const bool has_comma = first_text.size() != text.size();
  // A third slot is no text of this form, and nor is a comma with nothing after it: an automation whose second part
  // came out empty must not switch the second slot off.
  if (second_text.find(',') != std::string_view::npos || (has_comma && second_text.empty()))
    return {};
  const SlotParse first = parse_slot(first_text, held.first.start);
  if (first.refusal != HeatingSlotsRefusal::NONE)
    return {.slots = std::nullopt, .refusal = first.refusal};
  // The second slot may be left out, which is the same as off.
  const SlotParse second = parse_slot(has_comma ? second_text : OFF_TEXT, held.second.start);
  if (second.refusal != HeatingSlotsRefusal::NONE)
    return {.slots = std::nullopt, .refusal = second.refusal};
  const HeatingSlots slots{.first = first.slot, .second = second.slot};
  const HeatingSlotsRefusal refusal = heating_slots_write_refusal(slots, limits);
  if (refusal != HeatingSlotsRefusal::NONE)
    return {.slots = std::nullopt, .refusal = refusal};
  return {.slots = slots, .refusal = HeatingSlotsRefusal::NONE};
}

}  // namespace home_io_control
}  // namespace esphome
