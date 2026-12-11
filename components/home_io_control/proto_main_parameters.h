#pragma once

/// @file proto_main_parameters.h
/// @brief The main-parameter values an EXECUTE carries: open, closed, stop, a percent, a named position, a heating
/// level, a setpoint alias.
/// @ingroup hioc_protocol
///
/// Wire values only (ADR 0158). Which device accepts which value is device knowledge and lives with the type table
/// (device_types.h); the command builders and the 1W transmitter read their bytes here.

#include "proto_constants.h"
#include "proto_device_kinds.h"
#include "proto_sizes.h"

#include <cstdint>
#include <optional>

namespace esphome {
namespace home_io_control {

// === Main-parameter values ===

/// @brief Combine the two bytes of a main parameter as the EXECUTE payload carries them.
/// @param high First (high) byte.
/// @param low Second (low) byte, the modifier of a named position.
constexpr uint16_t main_parameter_of(uint8_t high, uint8_t low = 0) {
  return static_cast<uint16_t>((static_cast<uint16_t>(high) << BITS_PER_BYTE) | low);
}

/// Main parameter that opens (or switches off) a device: percent 0.
static constexpr uint16_t MAIN_PARAMETER_OPEN = 0x0000;
/// Main parameter that closes (or switches on) a device: 100 percent, the top of the position scale.
static constexpr uint16_t MAIN_PARAMETER_CLOSED = STATUS_POS_MAX;
/// Main parameter that stops a movement.
static constexpr uint16_t MAIN_PARAMETER_STOP = main_parameter_of(POS_STOP);
/// What position_main_parameter() returns for a value that is no position; no device accepts it.
static constexpr uint16_t MAIN_PARAMETER_INVALID = 0xFFFF;

/// Main parameters of the named positions (VELUX KLF 200 API specification, section 14.2): the favorite position
/// and the three modifiers of it. Which device accepts which is the type table's business (NAMED_POSITIONS in
/// device_types.h); the frame builders need only the values.
/// @{
static constexpr uint16_t MAIN_PARAMETER_FAVORITE = main_parameter_of(POS_FAVORITE);
static constexpr uint16_t MAIN_PARAMETER_VENT = main_parameter_of(POS_FAVORITE, POS_VENT_MODIFIER);
static constexpr uint16_t MAIN_PARAMETER_PEDESTRIAN = main_parameter_of(POS_FAVORITE, POS_PEDESTRIAN_MODIFIER);
static constexpr uint16_t MAIN_PARAMETER_PARTIAL = main_parameter_of(POS_FAVORITE, POS_PARTIAL_MODIFIER);
/// @}

// === Access methods of a 16-bit parameter ===

/// How a 16-bit parameter value of a main or functional parameter is read: the access methods of the VELUX KLF 200
/// API specification v3.18, Appendix 1, Table 275. Which parameter of which device takes which method is device
/// knowledge. "Current" is MAIN_PARAMETER_STOP and "Ignore" is MAIN_PARAMETER_KEEP; the wire value is the same.
/// @{
/// Largest value of the Relative method: 0x0000 to 0xC800 is 100 percent down to 0 percent (the position scale).
static constexpr uint16_t ACCESS_RELATIVE_MAX = STATUS_POS_MAX;
/// Smallest value of the Percent+- method: -100.0 percent.
static constexpr uint16_t ACCESS_PERCENT_MIN = 0xC900;
/// Value of the Percent+- method that means 0 percent (a change of nothing).
static constexpr uint16_t ACCESS_PERCENT_ZERO = 0xCCE8;
/// Largest value of the Percent+- method: +100.0 percent.
static constexpr uint16_t ACCESS_PERCENT_MAX = 0xD0D0;
/// Units of the Percent+- method per percent: one unit is 0.1 percent.
static constexpr int16_t ACCESS_PERCENT_UNITS_PER_PERCENT = 10;
/// @}

/// @brief A Percent+- value as tenths of a percent.
/// @param value 16-bit parameter value.
/// @return -1000 to +1000 (0.1 percent steps, as on the wire: 0xC900 is -1000) for 0xC900 to 0xD0D0; empty for
///         every other value, the Current and Ignore values included.
constexpr std::optional<int16_t> percent_step_tenths(uint16_t value) {
  if (value < ACCESS_PERCENT_MIN || value > ACCESS_PERCENT_MAX)
    return std::nullopt;
  return static_cast<int16_t>(static_cast<int32_t>(value) - ACCESS_PERCENT_ZERO);
}

/// @brief A Relative value as a percent on the user scale, 100 = fully open, 0 = fully closed.
/// @details The one decode of a tilt (slat orientation) value: a status reply's tilt and an EXECUTE's absolute tilt
///          both read through it. The Relative method counts from the open end (0x0000) to the closed end (0xC800).
/// @param value 16-bit parameter value.
/// @return 0.0 to 100.0 for 0x0000 to 0xC800; empty for every other value.
constexpr std::optional<float> tilt_percent_of(uint16_t value) {
  if (value > ACCESS_RELATIVE_MAX)
    return std::nullopt;
  return 100.0F - (static_cast<float>(value) * 100.0F / static_cast<float>(ACCESS_RELATIVE_MAX));
}

/// @brief The Relative value that sets a tilt: the inverse of tilt_percent_of().
/// @details The one tilt encoder: the two-way tilt builders and the one-way tilt frame write the value it returns
///          (100 = open = 0x0000, 0 = closed = 0xC800). The polarity copies the two-way builder's.
/// \todo Experimental for one-way blinds: no hardware has confirmed that 100 opens the slats of an exterior venetian
///       blind that is sent this value in a one-way frame.
/// @param percent Tilt on the user scale, 0 to 100; a larger value is treated as 100.
/// @return The 16-bit value, 0x0000 to ACCESS_RELATIVE_MAX.
constexpr uint16_t tilt_parameter(uint8_t percent) {
  const unsigned closed_share = percent >= POSITION_PERCENT_MAX ? 0U : POSITION_PERCENT_MAX - percent;
  return static_cast<uint16_t>(closed_share * ACCESS_RELATIVE_MAX / POSITION_PERCENT_MAX);
}

/// @brief A Percent+- value as a change of a tilt, in tenths of a percent on the scale of tilt_percent_of().
/// @details A Percent+- value adds percentage points to the Relative value, which counts toward the closed end, so
///          a change toward open is a value below ACCESS_PERCENT_ZERO: 0xCCA2 (-7.0 on the wire) is +70 here. The one
///          place this sign flip is written; the intent text and the tilt intent of a one-way frame both read it.
/// \todo The direction rests on the open end of the Relative scale (as tilt_percent_of() reads a status reply) and
///       on the labels of the reporter's capture (pull request #306); confirm on the blind that a wheel turn which
///       opens the slats reads as a positive change.
/// @param value 16-bit parameter value.
/// @return -1000 to +1000, positive toward open; empty outside 0xC900 to 0xD0D0.
constexpr std::optional<int16_t> tilt_step_tenths_of(uint16_t value) {
  const std::optional<int16_t> wire = percent_step_tenths(value);
  if (!wire.has_value())
    return std::nullopt;
  return static_cast<int16_t>(-*wire);
}

/// @brief Whether a main parameter is "current": the command that keeps the position, which a stop and a tilt frame
/// send.
/// @details The one rule for both bytes: the intent text of a tilt (format_1w_tilt_intent()) and the decision whether a
///          frame only carries a tilt (decisions::oneway_main_only_carries_tilt()) both ask it.
/// @param main0 First main byte.
/// @param main1 Second main byte.
/// @return true for MAIN_PARAMETER_STOP.
constexpr bool main_parameter_is_current(uint8_t main0, uint8_t main1) {
  return main_parameter_of(main0, main1) == MAIN_PARAMETER_STOP;
}

/// @brief The main parameter a named command sends.
/// @details STOP and the named positions are the commands that are main-parameter values; FORCE_OPEN is built from a
///          position, not from a named value. The frame builders for 2W and 1W both read their bytes here, so a value
///          is written down once; NAMED_POSITIONS (device_types.h) pairs each named command with the capability a
///          device needs and reads its value from here.
/// @param command Cover command.
/// @param main_parameter Receives the value on success.
/// @return true for STOP and for every named position; false for any other command.
constexpr bool command_main_parameter(CoverCommand command, uint16_t &main_parameter) {
  switch (command) {
    case CoverCommand::STOP:
      main_parameter = MAIN_PARAMETER_STOP;
      return true;
    case CoverCommand::FAVORITE:
      main_parameter = MAIN_PARAMETER_FAVORITE;
      return true;
    case CoverCommand::VENT:
      main_parameter = MAIN_PARAMETER_VENT;
      return true;
    case CoverCommand::PEDESTRIAN:
      main_parameter = MAIN_PARAMETER_PEDESTRIAN;
      return true;
    case CoverCommand::PARTIAL:
      main_parameter = MAIN_PARAMETER_PARTIAL;
      return true;
    default:
      return false;
  }
}

/// @brief The main parameter ActuatorController::set_device_position() sends for a percent position or the POS_STOP
/// sentinel.
/// @details The position guard converts with this and never compares a percent against wire values.
/// @param position Percent 0-100 (IO scale), or POS_STOP.
/// @return POS_STOP gives MAIN_PARAMETER_STOP; 0-100 gives the percent on the doubled wire scale;
///         anything else gives MAIN_PARAMETER_INVALID, which no device accepts.
constexpr uint16_t position_main_parameter(uint8_t position) {
  if (position == POS_STOP)
    return MAIN_PARAMETER_STOP;
  if (position > POSITION_PERCENT_MAX)
    return MAIN_PARAMETER_INVALID;
  return main_parameter_of(static_cast<uint8_t>(POSITION_WIRE_SCALE * position));
}

/// @brief Main-parameter prefix byte of a heating level: the level occupies the low byte.
static constexpr uint8_t HEATING_LEVEL_MP_PREFIX = 0xFC;

/// @brief Main parameter of a heating level, as it travels in an EXECUTE and in a status reply.
/// @param level Level low byte (heating_level::*).
/// @return HEATING_LEVEL_MP_PREFIX in the high byte, `level` in the low byte.
constexpr uint16_t heating_level_main_parameter(uint8_t level) {
  return static_cast<uint16_t>((HEATING_LEVEL_MP_PREFIX << BITS_PER_BYTE) | level);
}

/// @brief Main-parameter prefix byte of a setpoint alias: the alias occupies the low byte.
static constexpr uint8_t HEATING_ALIAS_MP_PREFIX = 0xD8;

/// @brief Main parameter of a prefixed value (a level or an alias).
/// @param prefix High byte (HEATING_LEVEL_MP_PREFIX or HEATING_ALIAS_MP_PREFIX).
/// @param low Low byte.
/// @return The 16-bit main parameter.
constexpr uint16_t heating_prefixed_main_parameter(uint8_t prefix, uint8_t low) {
  return static_cast<uint16_t>((prefix << BITS_PER_BYTE) | low);
}

}  // namespace home_io_control
}  // namespace esphome
