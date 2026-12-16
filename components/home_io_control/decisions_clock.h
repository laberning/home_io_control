#pragma once

/// @file decisions_clock.h
/// @brief Pure rules for keeping a register heater's clock in step with the hub's time (ADR 0144).
/// @ingroup hioc_hub
///
/// The heater controller reads register 0x010F, asks classify_heater_clock() whether the heater's clock needs setting,
/// clock_check_due() whether it is time to look again and clock_set_allowed() whether one more write is allowed; it
/// keeps the state and runs the exchanges. The limits below are the hub's own choices, not protocol values: the
/// Atlantic Adelis units in the corpus held their offset to a second over ten days, so nothing needs a tighter rhythm,
/// and a minute is far below what a weekly programme can show.
///
/// Inline and stateless, testable without radio hardware or timing.

#include "device_heater_clock.h"

#include <cstdint>
#include <optional>

namespace esphome {
namespace home_io_control {
namespace decisions {

// == Limits ==

/// A clock this close to the hub's time, with the right weekday, is left alone (seconds).
constexpr uint32_t HEATER_CLOCK_TOLERANCE_S = 60;

/// A read-back this close to the hub's time counts as a write that held (seconds). Where the clock is set to a whole
/// minute (ReadableClockKind::set_to_whole_minute) the rounding, at most 30 seconds, comes on top; the sum stays below
/// HEATER_CLOCK_TOLERANCE_S, so a clock whose write held is in step and not set again at the next check.
constexpr uint32_t HEATER_CLOCK_CONFIRM_TOLERANCE_S = 10;

/// How long a clock that was found in step, or was set and confirmed, is left before it is read again (ms). A change
/// between summer and winter time is found at the next check.
constexpr uint32_t HEATER_CLOCK_CHECK_INTERVAL_MS = 3600U * 1000U;

/// How many checks in a row may end in a write that held before the hub stops setting that heater's clock (ADR 0144).
/// Ordinary operation needs at most two in a row: a clock that was never set, set at the first check after a boot, and
/// a change between summer and winter time within the following hour. Three leaves room for every ordinary case and
/// still ends a clock that something else keeps moving.
constexpr uint8_t HEATER_CLOCK_MAX_SETS_IN_A_ROW = 3;

// == Judging a clock ==

/// What a heater's clock needs.
enum class HeaterClockVerdict : uint8_t {
  IN_STEP,    ///< Within the tolerance of the hub's time and with its own weekday: leave it.
  TO_BE_SET,  ///< Further off, a weekday that does not belong to its date, or fields that are no date and time.
};

/// Judge a heater's clock against the hub's time.
/// @details A clock that was never set is expected to read fields out of range, which is to be set like any other
///          clock that is off. The weekday is compared with the weekday of the heater's own date, so two clocks a few
///          seconds apart on either side of midnight are in step. A kind that may leave the weekday unreported
///          (ReadableClockKind::weekday_may_be_unreported, a Calypso's FF) is judged by date and time alone while it
///          does; any other weekday that does not belong to the date still means the clock is to be set (ADR 0164).
/// @param heater The heater's clock as read.
/// @param hub The hub's local time now; must be valid.
/// @param tolerance_s The distance within which the clock is in step, in seconds.
/// @param weekday_may_be_unreported The kind may answer HEATER_CLOCK_WEEKDAY_UNREPORTED as its weekday.
/// @return IN_STEP or TO_BE_SET.
inline HeaterClockVerdict classify_heater_clock(const DecodedHeaterClock &heater, const HeaterClock &hub,
                                                uint32_t tolerance_s, bool weekday_may_be_unreported = false) {
  const bool weekday_unreported = weekday_may_be_unreported && heater.weekday_byte == HEATER_CLOCK_WEEKDAY_UNREPORTED;
  if (!heater.fields_valid || (!weekday_unreported && heater.weekday_byte != heater_clock_weekday(heater.clock)))
    return HeaterClockVerdict::TO_BE_SET;
  return heater_clock_seconds_apart(heater.clock, hub) <= tolerance_s ? HeaterClockVerdict::IN_STEP
                                                                      : HeaterClockVerdict::TO_BE_SET;
}

/// How far a heater's clock is from the hub's time, for the sensor that shows it (ADR 0164).
/// @param heater The heater's clock as read.
/// @param hub The hub's local time now.
/// @return The heater's clock minus the hub's time in seconds, negative when the heater is behind; nullopt when the
///         heater's fields are no date and time or the hub's time is not valid. The weekday byte plays no part.
inline std::optional<int64_t> heater_clock_difference_s(const DecodedHeaterClock &heater, const HeaterClock &hub) {
  if (!heater.fields_valid)
    return std::nullopt;
  return heater_clock_signed_seconds(heater.clock, hub);
}

// == Timing ==

/// Is the next look at a heater's clock due? Safe across the 32-bit wrap of the millisecond counter.
/// @param now_ms The hub's millisecond counter now.
/// @param due_ms The counter value at which the next check is due.
/// @return true when `now_ms` has reached `due_ms` (a due time up to about 24 days ago still counts as reached).
inline bool clock_check_due(uint32_t now_ms, uint32_t due_ms) { return static_cast<int32_t>(now_ms - due_ms) >= 0; }

// == Giving up on a clock that does not stay ==

/// May a clock that is off be set once more?
/// @details A heater that takes every write and is off again at the next check (it reverts, or another controller on
///          another time keeps setting it) would otherwise be written once an hour for as long as the hub runs.
/// @param sets_in_a_row How many checks directly before this one each ended in a write that held; a check that found
///        the clock in step starts the count again.
/// @return true while fewer than HEATER_CLOCK_MAX_SETS_IN_A_ROW sets came in a row.
inline bool clock_set_allowed(uint8_t sets_in_a_row) { return sets_in_a_row < HEATER_CLOCK_MAX_SETS_IN_A_ROW; }

// == A clock that is written without a read ==

/// How many writes in a row may miss before the hub waits HEATER_CLOCK_CHECK_INTERVAL_MS between two tries (ADR 0162).
constexpr uint8_t HEATER_CLOCK_MAX_QUICK_RETRIES = 3;

/// Is a missed write of a clock that cannot be read sent again at the next poll?
/// @details A lost frame or two is made up for at once; a heater that never takes the write is written to no more
///          often than one that does.
/// @param misses_in_a_row How many writes directly before now were not taken, the last one included.
/// @return true while the next poll tries again; false when the next try waits for the interval.
inline bool clock_write_retries_at_next_poll(uint8_t misses_in_a_row) {
  return misses_in_a_row < HEATER_CLOCK_MAX_QUICK_RETRIES;
}

// == The dates of an electric water heater's absence (ADR 0161) ==

/// A clock at the start of its hour: minute and second 0.
/// @param clock The clock.
/// @return The same date and hour.
inline HeaterClock start_of_hour(HeaterClock clock) {
  clock.minute = 0;
  clock.second = 0;
  return clock;
}

/// The date of an absence, from what its register answered and what the hub knew of it.
/// @details A Thermor Malicio keeps the minutes it was given but answers the register with minute 0 (14:25 written,
///          14:00 read; corpus `thermor_malicio_exchange_dated_absence_answers`). So an answer on the full hour that
///          the known date lies in does not contradict that date, and the known one, with its minutes, stays.
/// @param read The date as read.
/// @param known The date the hub wrote or kept, if any.
/// @return The known date when the answer agrees with it to the hour, the answer otherwise.
inline HeaterClock absence_date_from_answer(const HeaterClock &read, const std::optional<HeaterClock> &known) {
  return known && read.minute == 0 && start_of_hour(read) == start_of_hour(*known) ? *known : read;
}

/// Is the end of an absence over, whatever its minutes are?
/// @details Judged to the hour, because the minutes may be missing from the heater's answer.
/// @param end The end, as read or as known.
/// @param now The hub's local time; must be valid.
/// @return true when the end is in an hour before this one.
inline bool absence_end_is_past(const HeaterClock &end, const HeaterClock &now) {
  return heater_clock_before(end, start_of_hour(now));
}

/// Can an absence between these dates be running now?
/// @details The away flag reads 1 both for a dated absence that runs and for one with no end, and the date registers
///          may hold the dates of an earlier absence. Dates that do not cover the hub's time belong to an earlier one.
/// @param window The dates, as read.
/// @param now The hub's local time; must be valid.
/// @return true when the start is not after now and the end is not past (absence_end_is_past()).
inline bool absence_dates_cover(const DhwAbsenceWindow &window, const HeaterClock &now) {
  return !heater_clock_before(now, window.start) && !absence_end_is_past(window.end, now);
}

/// While the away flag reads 1: do these dates belong to an earlier absence than the one that runs?
/// @details The heater starts and ends an absence on its own clock, so the start of dates the hub already knew is not
///          judged; only an end that is past says that another absence runs. Dates new to the hub have to cover its
///          time.
/// @param window The dates.
/// @param known Whether the hub already knew these dates.
/// @param now The hub's local time; nullopt without a time source, when known dates count as the present ones and new
///        ones do not.
/// @return true when the dates are not to be shown.
inline bool absence_dates_are_of_an_earlier_one(const DhwAbsenceWindow &window, bool known,
                                                const std::optional<HeaterClock> &now) {
  if (!now)
    return !known;
  return known ? absence_end_is_past(window.end, *now) : !absence_dates_cover(window, *now);
}

}  // namespace decisions
}  // namespace home_io_control
}  // namespace esphome
