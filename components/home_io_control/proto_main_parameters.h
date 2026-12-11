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
