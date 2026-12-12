#pragma once

/// @file device_dhw.h
/// @brief Wire facts of a domestic hot water heater that are not registers: its target scale, its status read and
/// its operating-mode word.
/// @ingroup hioc_devices
///
/// A domestic hot water heater (node type 51, subtype 0) answers the private register reads a heater answers,
/// `0C 60 00 <index>` in a CMD_WRITE_PRIVATE (0x20): its registers are rows of the register table
/// (device_heating.h, DeviceRegister::DHW_*), and what the hub keeps of them are readings
/// (device_readings.h). What is here is what a register cannot carry.
///
/// Its target temperature is the main parameter of a status reply, on the ordinary relative scale (0..0xC800) over a
/// range that is a fact of the heater's model: the range of its target row (DeviceReading::HOT_WATER_TARGET in
/// device_readings.h, selected by a capability of the group HOT_WATER_TARGET, ADR 0110). The Calypso's row is
/// DHW_TARGET_MIN_C..DHW_TARGET_MAX_C. Three replies pin it: 54 C reads `A1E8`, 62 C reads `C800`, and AUTO reads
/// `BE7A` = 60.0 C.
///
/// Every reading comes from one Atlantic Calypso Connecte (200 L) whose owner read each register in several display
/// states (issue #198; corpus tests/corpus/captures/exchange/atlantic_calypso_exchange_register_read.yaml and
/// tests/corpus/captures/probe/atlantic_calypso_probe_status_mp_fp.yaml, pinned by corpus_dhw_test.cpp).
///
/// The mode write (`0C 61 00 06 <mode>`) and the target EXECUTE are confirmed by the owner of that heater: its
/// display follows both (issue #198). No reply to either is in the corpus yet.
///
/// Boost and away travel in the operating-mode word, functional parameter 16, not in a register (ADR 0081): one
/// EXECUTE with the main parameter MAIN_PARAMETER_KEEP and one of three fixed FP16 values. The rows of
/// DeviceReading::HOT_WATER_BOOST and HOT_WATER_AWAY (device_readings.cpp) hold the words, the duration
/// registers and the FP15 bits of the Atlantic Calypso. The heater reports its
/// capabilities (FP15) and the current word (FP16) in the status read DHW_STATUS_FPI1 / DHW_STATUS_FPI2 (corpus
/// tests/corpus/captures/probe/atlantic_calypso_probe_status_fp_high.yaml). The registers
/// DeviceRegister::DHW_BOOST_DURATION and DHW_AWAY_DURATION hold the boost and away durations; a write of a duration
/// alone starts nothing. The three FP16 values start and end a boost and the holiday mode on an Atlantic Calypso
/// Connecté (issue #198).

#include "proto_constants.h"
#include "device_heating.h"

#include <cstdint>
#include <cstddef>
#include <span>
#include <optional>

namespace esphome {
namespace home_io_control {

// === Durations a start writes ===

/// @brief Duration a boost start writes to DeviceRegister::DHW_BOOST_DURATION: the value read during a boost started
/// on the display, the only non-zero value seen.
static constexpr uint8_t DHW_BOOST_START_DURATION = 1;
/// @brief Duration an away start writes to DeviceRegister::DHW_AWAY_DURATION: 255, which the heater itself holds for a
/// holiday with no end date (issue #198), as Home Assistant's away mode (no end date) means.
static constexpr uint8_t DHW_AWAY_UNTIL_TURNED_OFF = 255;

// === Target temperature ===

/// @brief Lower end of the Atlantic Calypso's target scale (the row with DeviceFeature::HOT_WATER_TARGET_20_62):
/// main parameter 0 is 20 C.
static constexpr float DHW_TARGET_MIN_C = 20.0F;
/// @brief Upper end of the Atlantic Calypso's target scale: main parameter 0xC800 is 62 C, the highest target its
/// display offers.
static constexpr float DHW_TARGET_MAX_C = 62.0F;
/// @brief Upper end of the Atlantic Explorer V4's target scale (the row with DeviceFeature::HOT_WATER_TARGET_20_70):
/// main parameter 0xC800 is 70 C. Its lower end is the Calypso's: 7C00 reads 51 C, 8C00 55 C and 9C00 59 C on its
/// display (pull request #246).
static constexpr float DHW_EXPLORER_V4_TARGET_MAX_C = 70.0F;
/// @brief Step of the Atlantic Explorer V4's target: it answers a target between two whole degrees with result code
/// 10 and rounds it, so the hub sends whole degrees only.
static constexpr float DHW_EXPLORER_V4_TARGET_STEP_C = 1.0F;
/// @brief Highest count of a Sauter Guelma's manual shower register (DeviceRegister::DHW_MANUAL_SHOWERS): 4 showers.
/// It reports its range, 2 to 4, in register 0x42 (corpus `sauter_guelma_exchange_register_read`).
static constexpr uint16_t DHW_MANUAL_SHOWERS_MAX = 4;

// === Absence of an electric storage water heater (io_model: electric_water_heater) ===

/// @brief Value of DeviceRegister::DHW_AWAY_FLAG for an absence with no end: what the hub writes for Home Assistant's
/// away mode, and what the heater holds after one (Sauter Guelma, issue #247; Thermor Malicio).
static constexpr uint8_t DHW_AWAY_FLAG_ON = 1;
/// @brief Value of DeviceRegister::DHW_AWAY_FLAG for an absence between the dates of DHW_ABSENCE_START_REGISTER and
/// DHW_ABSENCE_END_REGISTER: the heater keeps it until the end date by itself, then heats again. A vendor bridge wrote
/// it after the two dates, and the heater acknowledged it (Thermor Malicio, 2026-12-12; ADR 0161).
static constexpr uint8_t DHW_AWAY_FLAG_DATED = 2;
/// @brief The temperature an electric storage water heater reports it heats to while an absence is in force (register
/// 0x49): 7.0 on a Sauter Guelma (issue #247) and on a Thermor Malicio, whose dated absence showed 50.0 until its
/// start and 7.0 from its start to its end (ADR 0161).
static constexpr float DHW_ABSENCE_TARGET_C = 7.0F;
/// @brief Low byte of the register (family 0x00) that holds an electric storage water heater's wall clock, in the
/// eight bytes of a heater clock; written by a vendor bridge when it starts, read back empty (ADR 0162).
static constexpr uint8_t DHW_CLOCK_REGISTER = 0x0F;
/// @brief Low byte of the register (family 0x00) that holds the start of a dated absence, in the eight bytes of a
/// heater clock (device_heater_clock.h): second, minute, hour, day, weekday (Monday = 0), month, year (two bytes, low
/// byte first), in the local time of the house.
static constexpr uint8_t DHW_ABSENCE_START_REGISTER = 0x62;
/// @brief Low byte of the register (family 0x00) that holds the end of a dated absence, laid out as
/// DHW_ABSENCE_START_REGISTER.
static constexpr uint8_t DHW_ABSENCE_END_REGISTER = 0x63;
/// @brief Low byte of the register (family 0x00) where an electric storage water heater reports the range of its
/// manual shower count (DeviceRegister::DHW_MANUAL_SHOWERS): two 16-bit numbers, most significant byte first, the
/// lowest count then the highest. A Sauter Guelma answers `00 02 00 04`, a Thermor Malicio `00 01 00 03`.
static constexpr uint8_t DHW_SHOWER_RANGE_REGISTER = 0x42;
/// @brief Byte count of DHW_SHOWER_RANGE_REGISTER's value.
static constexpr size_t DHW_SHOWER_RANGE_SIZE = 4;
/// @brief A Sauter Guelma's manual shower counts and the temperatures its display shows for them: 2, 3 and 4 showers
/// for 50, 60 and 70 C, read back in register 0x49 after each was set. These are its target's only steps. A heater
/// whose range (DHW_SHOWER_RANGE_REGISTER) starts elsewhere has the same three temperatures on its own counts: a
/// Thermor Malicio heats to 50 C for 1 shower and to 60 C for 2. The hub writes the count shifted by the difference
/// (dhw_manual_showers_shift()).
inline constexpr ValueScaleKnot DHW_MANUAL_SHOWER_KNOTS[] = {{50, 2}, {60, 3}, {70, DHW_MANUAL_SHOWERS_MAX}};
static_assert(value_scale_rises(DHW_MANUAL_SHOWER_KNOTS));
/// @brief A heater's manual shower range as register DHW_SHOWER_RANGE_REGISTER reports it.
struct DhwShowerRange {
  uint8_t lowest{0};   ///< Count of the lowest step (50 C).
  uint8_t highest{0};  ///< Count of the highest step (70 C).
  /// @return true when both are the same counts.
  [[nodiscard]] bool operator==(const DhwShowerRange &other) const = default;
};

/// @brief Decode register DHW_SHOWER_RANGE_REGISTER's value.
/// @param value The value bytes (after `0C 60 00 42`).
/// @return The range, or nullopt unless it is four bytes spelling a range with as many counts as
///         DHW_MANUAL_SHOWER_KNOTS has steps (the hub knows the temperatures of no other range).
[[nodiscard]] std::optional<DhwShowerRange> decode_dhw_shower_range(std::span<const uint8_t> value);

/// @brief How far a heater's shower counts sit from DHW_MANUAL_SHOWER_KNOTS': the count the knots give for a
/// temperature, plus this, is the count the heater takes for it (0 on a Sauter Guelma, -1 on a Thermor Malicio).
/// @param range The range the heater reported.
/// @return The shift.
[[nodiscard]] int dhw_manual_showers_shift(const DhwShowerRange &range);

/// @brief An Atlantic Calypso Split V2's target steps (the row with DeviceFeature::HOT_WATER_TARGET_STATUS_STEPS): 3, 4
/// and 5 showers on its display are 50, 52 and 55 C, and the main parameter of its status reply is `ADEA`, `B982` or
/// `C800` for them (issue #308, one 200 L unit). The steps per degree differ (1484 and 1237), so no linear scale fits;
/// the heater pulls a written value to the nearest of the three. Each knot pairs the target with that main parameter.
/// \todo Experimental: read on one 200 L unit; another tank size may have other steps.
inline constexpr ValueScaleKnot DHW_CALYPSO_SPLIT_TARGET_KNOTS[] = {{50, 0xADEA}, {52, 0xB982}, {55, 0xC800}};
static_assert(value_scale_rises(DHW_CALYPSO_SPLIT_TARGET_KNOTS));
/// @brief Lowest target of an Atlantic Calypso Split V2: its first step.
static constexpr float DHW_CALYPSO_SPLIT_TARGET_MIN_C = 50.0F;
/// @brief Highest target of an Atlantic Calypso Split V2: its last step.
static constexpr float DHW_CALYPSO_SPLIT_TARGET_MAX_C = 55.0F;
static_assert(
    static_cast<float>(DHW_CALYPSO_SPLIT_TARGET_KNOTS[0].natural) == DHW_CALYPSO_SPLIT_TARGET_MIN_C &&
        static_cast<float>(DHW_CALYPSO_SPLIT_TARGET_KNOTS[std::size(DHW_CALYPSO_SPLIT_TARGET_KNOTS) - 1].natural) ==
            DHW_CALYPSO_SPLIT_TARGET_MAX_C,
    "the range is the first and the last step");

// === Operating mode (functional parameters 15 and 16) ===

/// @brief FP16 that starts a boost and ends away. Bit 14 is set as the heater reports it.
static constexpr uint16_t DHW_OPERATING_MODE_BOOST_ON = 0x4900;
/// @brief FP16 that ends a boost and ends away: both fields off.
static constexpr uint16_t DHW_OPERATING_MODE_OFF = 0x4A00;
/// @brief FP16 that starts away (holiday) and ends a boost.
static constexpr uint16_t DHW_OPERATING_MODE_AWAY_ON = 0x4600;
/// @brief Status-read FPI1 that asks for no FP1-FP8 (the heater holds none of them).
static constexpr uint8_t DHW_STATUS_FPI1 = 0x00;
/// @brief Functional parameter that carries the operating-mode capabilities (DHW_CAPABILITY_* bits).
static constexpr uint8_t DHW_FP_CAPABILITIES = 15;
/// @brief Functional parameter that carries the operating-mode word (DHW_OPERATING_MODE_*).
static constexpr uint8_t DHW_FP_OPERATING_MODE = 16;
/// @brief Functional parameter 10: no decision uses it; the status read asks for it so the read is exactly the
/// one the heater has been seen answering (FPI2 `43`, issue #198). No reading is that parameter, so its value is
/// skipped.
static constexpr uint8_t DHW_FP_ALSO_ASKED = 10;
/// @brief Status-read FPI2 (`43`): FP10, FP15 and FP16. The capability and operating-mode words come with the
/// main parameter in one exchange; FP10 keeps the read identical to the one the heater answered.
static constexpr uint8_t DHW_STATUS_FPI2 =
    fp_bitmap_bit(DHW_FP_ALSO_ASKED) | fp_bitmap_bit(DHW_FP_CAPABILITIES) | fp_bitmap_bit(DHW_FP_OPERATING_MODE);
/// @brief FP15 bit 2: the heater supports away (absence).
static constexpr uint16_t DHW_CAPABILITY_AWAY = 1U << 2U;
/// @brief FP15 bit 3: the heater supports boost (relaunch).
static constexpr uint16_t DHW_CAPABILITY_BOOST = 1U << 3U;

/// @brief Lowest bit of the boost (relaunch) field of FP16: bits 8-9.
static constexpr uint8_t DHW_FP16_BOOST_SHIFT = 8;
/// @brief Lowest bit of the away (absence) field of FP16: bits 10-11.
static constexpr uint8_t DHW_FP16_AWAY_SHIFT = 10;
/// @brief Boost field of FP16 during a boost on an Atlantic Explorer V4: it reports 4A00 then and 4900 at rest, the
/// Calypso's words the other way round (pull request #246).
static constexpr uint8_t DHW_EXPLORER_V4_BOOST_FIELD = 2;
/// @brief Main parameter an Atlantic Explorer V4 reports while away: its FP16 stays 4900, so this is the only sign
/// (pull request #246).
static constexpr uint16_t DHW_EXPLORER_V4_AWAY_MAIN_PARAMETER = 0x0000;

// === Value shapes ===

/// @brief Operating mode as register DeviceRegister::DHW_MODE holds it.
enum class DhwMode : uint8_t {
  AUTO = 0,            ///< The heater's automatic mode (its own schedule and target).
  MANUAL_ECO_ON = 1,   ///< Manual mode with ECO on (heat pump only).
  MANUAL_ECO_OFF = 2,  ///< Manual mode with ECO off (the electric element may help).
};

/// @brief What heats the water, as a short label, from the two heating readings.
/// @details "heat pump", "electric backup", "heat pump and electric backup" or "idle" (neither runs). Both readings
///          are slices of the same register, so a label needs both.
/// @param heat_pump DeviceReading::HOT_WATER_HEAT_PUMP as a whole number (0, 1 or -1 for not read).
/// @param element DeviceReading::HOT_WATER_ELECTRIC_BACKUP as a whole number (0, 1 or -1 for not read).
/// @return The label, or nullptr while either reading is missing.
const char *dhw_heating_source_name(int heat_pump, int element);

/// @brief The name of a mode value of DeviceRegister::DHW_MODE: "auto", "manual eco on" or "manual eco off".
/// @param value The register's value.
/// @return The name, or nullptr for a value the heater has not been seen reporting.
const char *dhw_mode_name(uint8_t value);

/// @brief The name of a mode of an electric storage water heater's mode register, which has no mode with ECO on.
/// @details "auto" for DhwMode::AUTO and "manual electric" for DhwMode::MANUAL_ECO_OFF, which is what a Sauter Guelma
///          holds in manual mode, where only its element heats. The card offers the modes this names.
/// @param value Raw register byte.
/// @return Null-terminated name; nullptr for DhwMode::MANUAL_ECO_ON and any other value.
const char *dhw_electric_mode_name(uint8_t value);

}  // namespace home_io_control
}  // namespace esphome
