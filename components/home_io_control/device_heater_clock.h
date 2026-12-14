#pragma once

/// @file device_heater_clock.h
/// @brief A register heater's clock: register 0x010F, its eight value bytes, the weekday and the distance of two
/// clocks.
/// @ingroup hioc_devices
///
/// An Atlantic-group heater keeps a wall clock that its weekly programme runs on. Register 0x010F holds it as eight
/// binary bytes (second, minute, hour, day of the month, weekday, month, year low byte, year high byte), in the local
/// time of the house, and the weekday counts from Monday = 0. The clock is seven fields, not one number, so it is not a
/// row of the register table (device_heating.h); this module owns its layout, the write payload and the arithmetic on
/// two clocks. It is pure: no device record, no radio and no time source. The hub's own wall clock is a HeaterClock
/// that the time source hands over; the decisions about when to read or set it are in decisions_clock.h (ADR 0144).
///
/// A water heater holds its clock in register 0x000F of family 0x00, in the same eight bytes. An Atlantic Calypso
/// answers a read of it with a weekday byte of 0xFF where a radiator gives the weekday, and a Calypso Split V2 starts
/// the minute of a write at second 0 (ReadableClockKind, ADR 0164).
///
/// Evidence: the eight bytes of the register read on two Atlantic Adelis towel dryers (corpus captures
/// `atlantic_adelis_probe_register_01_sweep` and `atlantic_adelis_probe_register_01_sweep_drying`) and a Sauter Hekla
/// (issue #222); a vendor bridge's write of the register when a Thermor Allure 3 G started (issue #285); the clock
/// answers of an Atlantic Calypso Connecté (issue #198, corpus capture
/// `tests/corpus/captures/exchange/atlantic_calypso_exchange_clock_read.yaml`).

#include "device_dhw.h"
#include "device_features.h"
#include "device_heating.h"
#include "proto_private_registers.h"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace esphome {
namespace home_io_control {

/// @brief Low byte of the clock register (0x010F); the high byte is the heater family's HEATING_REGISTER_HIGH_BYTE.
constexpr uint8_t HEATER_CLOCK_REGISTER = 0x0F;

/// @brief Number of value bytes the register holds: second, minute, hour, day, weekday, month, year (two bytes).
constexpr size_t HEATER_CLOCK_VALUE_SIZE = 8;

/// @brief Length of a clock write payload: the four-byte request header and the eight value bytes.
constexpr size_t HEATER_CLOCK_PAYLOAD_SIZE = PRIVATE_REGISTER_HEADER_SIZE + HEATER_CLOCK_VALUE_SIZE;

/// @brief The first and last year the hub treats as a plausible clock. The hub's own limits, not the heater's: they
/// keep a never-set clock (which may read year 0, or the year of a factory date) from being compared as if it were
/// real.
constexpr uint16_t HEATER_CLOCK_YEAR_MIN = 2000;
constexpr uint16_t HEATER_CLOCK_YEAR_MAX = 2099;

/// @brief The weekday byte a clock answers when it does not report the weekday.
constexpr uint8_t HEATER_CLOCK_WEEKDAY_UNREPORTED = 0xFF;

/// @brief A date and time to the second, as one clock shows it. No time zone and no epoch: the fields are what a
/// person reads off the display.
struct HeaterClock {
  uint16_t year{0};   ///< Four-digit year.
  uint8_t month{0};   ///< 1 (January) to 12.
  uint8_t day{0};     ///< Day of the month, 1 to 31.
  uint8_t hour{0};    ///< 0 to 23.
  uint8_t minute{0};  ///< 0 to 59.
  uint8_t second{0};  ///< 0 to 59.
  /// @return true when every field is the same.
  [[nodiscard]] bool operator==(const HeaterClock &other) const = default;
};

/// @brief Which readable clock register a kind of heater has, and what its weekday byte may be (ADR 0164).
/// @details The rule that reads, judges, sets and reads back a clock is the same for every kind (ADR 0144); what
///          differs between kinds is this data.
struct ReadableClockKind {
  uint8_t register_high;  ///< The register's family (high byte).
  uint8_t register_low;   ///< The register (low byte).
  /// The heater may answer the weekday byte as HEATER_CLOCK_WEEKDAY_UNREPORTED. The clock is then judged by its date
  /// and time alone; any other weekday that does not belong to the date still marks a wrong clock.
  bool weekday_may_be_unreported;
  /// The clock is set to the nearest whole minute (heater_clock_nearest_minute()). For a heater that takes the minute
  /// of a write and starts it at second 0: the hub's own second would leave such a clock up to a minute behind.
  bool set_to_whole_minute;
};

/// @brief The clock of a register heater (a radiator, a towel dryer): register 0x010F, a weekday in every answer.
inline constexpr ReadableClockKind RADIATOR_CLOCK{.register_high = HEATING_REGISTER_HIGH_BYTE,
                                                  .register_low = HEATER_CLOCK_REGISTER,
                                                  .weekday_may_be_unreported = false,
                                                  .set_to_whole_minute = false};

/// @brief The clock of a heat-pump water heater that answers a read: register 0x000F, weekday 0xFF in the answers seen.
inline constexpr ReadableClockKind WATER_HEATER_READABLE_CLOCK{.register_high = DHW_REGISTER_HIGH_BYTE,
                                                               .register_low = DHW_CLOCK_REGISTER,
                                                               .weekday_may_be_unreported = true,
                                                               .set_to_whole_minute = true};

/// @brief The readable clock a kind of device has, from its capabilities.
/// @param features The device's capabilities.
/// @return RADIATOR_CLOCK for device_feature::HEATER_CLOCK, WATER_HEATER_READABLE_CLOCK for
///         device_feature::HOT_WATER_READABLE_CLOCK; nullopt for a device whose clock cannot be read (an electric water
///         heater's, device_feature::HOT_WATER_CLOCK) or that has none.
[[nodiscard]] std::optional<ReadableClockKind> readable_clock_kind(DeviceFeatures features);

/// @brief The start and the end of an electric water heater's dated absence, as it holds them (ADR 0161).
struct DhwAbsenceWindow {
  HeaterClock start;  ///< Register 0x0062.
  HeaterClock end;    ///< Register 0x0063.
  /// @return true when both are the same dates.
  [[nodiscard]] bool operator==(const DhwAbsenceWindow &other) const = default;
};

/// @brief What the eight value bytes of register 0x010F spell.
struct DecodedHeaterClock {
  HeaterClock clock;         ///< The date and time fields as read, whether or not they are a real date and time.
  uint8_t weekday_byte{0};   ///< The weekday byte as read (Monday = 0 on a clock that was set).
  bool fields_valid{false};  ///< The fields are a real date and time (heater_clock_is_valid()).
};

/// @brief Is this a real date and time: year in the hub's plausible range, month 1 to 12, a day the month has, hour,
/// minute and second in range.
/// @param clock The fields.
/// @return true when every field is in range.
[[nodiscard]] bool heater_clock_is_valid(const HeaterClock &clock);

/// @brief The weekday of a date, counted from Monday = 0 (Sunday = 6), the way the register counts it.
/// @details Worked out from the date alone, so it does not depend on how a time source numbers its days. Proleptic
///          Gregorian calendar.
/// @param clock A valid clock; the time of day is ignored.
/// @return 0 (Monday) to 6 (Sunday); 0 for a clock that is not valid.
[[nodiscard]] uint8_t heater_clock_weekday(const HeaterClock &clock);

/// @brief Encode the write of a register that holds a date and time in the clock's eight bytes: `0C 61 <high> <low>`
/// and the eight value bytes.
/// @details Besides the clock, an electric water heater keeps the start and the end of its absence in this layout
///          (registers 0x0062 and 0x0063, device_dhw.h). The weekday byte is worked out from the date. Refuses a clock
///          that is not valid.
/// @param register_high The register's family (high byte).
/// @param register_low The register (low byte).
/// @param clock The date and time to write.
/// @param out Output buffer of HEATER_CLOCK_PAYLOAD_SIZE bytes.
/// @return HEATER_CLOCK_PAYLOAD_SIZE, or 0 (nothing written) when a field is out of range.
size_t encode_clock_register_write(uint8_t register_high, uint8_t register_low, const HeaterClock &clock,
                                   uint8_t out[HEATER_CLOCK_PAYLOAD_SIZE]);

/// @brief Encode the write of the clock: `0C 61 01 0F` and the eight value bytes.
/// @details The weekday byte is worked out from the date (heater_clock_weekday()), so a payload never carries a weekday
///          that disagrees with its date. Refuses a clock that is not valid.
/// @param clock The date and time to set.
/// @param out Output buffer of HEATER_CLOCK_PAYLOAD_SIZE bytes.
/// @return HEATER_CLOCK_PAYLOAD_SIZE, or 0 (nothing written) when a field is out of range.
size_t encode_heater_clock_write(const HeaterClock &clock, uint8_t out[HEATER_CLOCK_PAYLOAD_SIZE]);

/// @brief Decode the value bytes of a read of a clock register.
/// @param value The value bytes of the reply, after the four-byte echo (a water heater's clock register has the same
///        layout).
/// @return The fields and the weekday byte; nullopt when there are not exactly HEATER_CLOCK_VALUE_SIZE bytes.
[[nodiscard]] std::optional<DecodedHeaterClock> decode_heater_clock(std::span<const uint8_t> value);

/// @brief How far apart two clocks are, in seconds, by the arithmetic of their fields alone (no time zone, no epoch).
/// @details Right across midnight, a month end and a year end. Both clocks must be valid.
/// @param a One clock.
/// @param b The other clock.
/// @return The absolute distance in seconds; 0 when either clock is not valid.
[[nodiscard]] uint32_t heater_clock_seconds_apart(const HeaterClock &a, const HeaterClock &b);

/// @brief The signed distance from one clock to another, in seconds, by the arithmetic of their fields alone.
/// @details Positive when @p a is later than @p b, negative when it is earlier. Right across midnight, a month end and
///          a year end; heater_clock_seconds_apart() is its absolute value.
/// @param a The clock to measure.
/// @param b The clock to measure from.
/// @return a minus b in seconds; nullopt when either clock is not valid.
[[nodiscard]] std::optional<int64_t> heater_clock_signed_seconds(const HeaterClock &a, const HeaterClock &b);

/// @brief The whole minute a clock is nearest to: second 0 of this minute, or of the next one from second 30 on.
/// @details Right across an hour, midnight, a month end and a year end.
/// @param clock The clock.
/// @return The date and time at second 0, at most 30 seconds from @p clock; a clock that is not valid unchanged. The
///         last half minute of HEATER_CLOCK_YEAR_MAX gives the first of the next year, which is not valid and is
///         refused by the encoder.
[[nodiscard]] HeaterClock heater_clock_nearest_minute(const HeaterClock &clock);

/// @brief Is one clock earlier than another, by their fields alone (no time zone, no epoch).
/// @param a One clock; must be valid.
/// @param b The other; must be valid.
/// @return true when @p a is strictly earlier than @p b; false when either is not valid.
[[nodiscard]] bool heater_clock_before(const HeaterClock &a, const HeaterClock &b);

/// @brief Read a date and time typed by a person: `YYYY-MM-DD HH:MM` or `YYYY-MM-DD HH:MM:SS`, with a space or a `T`
/// between the date and the time.
/// @details The text is the local time of the house, as the heater keeps it; nothing else (a time zone, a fraction of a
///          second) is accepted.
/// @param text The text.
/// @return The clock; nullopt when the text has another shape or is not a valid date and time.
[[nodiscard]] std::optional<HeaterClock> parse_heater_clock(std::string_view text);

/// @brief A clock as text for a log line, `2026-11-29 09:10:01`.
/// @param clock The fields; a field out of range is printed as it is.
/// @return The text.
[[nodiscard]] std::string format_heater_clock(const HeaterClock &clock);

}  // namespace home_io_control
}  // namespace esphome
