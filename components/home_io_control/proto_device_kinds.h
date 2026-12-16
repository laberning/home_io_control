#pragma once

/// @file proto_device_kinds.h
/// @brief The device kinds: node types, product models, capability classes and cover commands.
/// @ingroup hioc_protocol
///
/// The vocabulary that names what a device is, with no state and no codec behind it. The rows that
/// give each (type, subtype) its names and capabilities live in device_types.h; the runtime
/// device record is in device_model.h.

#include <cstdint>

namespace esphome {
namespace home_io_control {

// ============================================================================
// Device Types — from the IO-Homecontrol specification
// ============================================================================

/// @brief IO-Homecontrol node types.
/// The numeric values follow the specification's 10-bit node-type field, so the enum is 16 bits
/// wide: a remote controller (1023) and the test type (1008) do not fit in 8 bits. Do not reassign
/// or reorder these. Names, subtype names and capabilities live in the table in device_types.h.
enum class DeviceType : uint16_t {
  UNKNOWN = 0,                         ///< Unknown/unspecified device.
  INTERIOR_VENETIAN_BLIND = 1,         ///< Interior venetian blind.
  ROLLER_SHUTTER = 2,                  ///< Roller shutter.
  VERTICAL_EXTERIOR_AWNING = 3,        ///< Vertical exterior awning.
  WINDOW_OPENER = 4,                   ///< Window opening actuator.
  GARAGE_OPENER = 5,                   ///< Garage door opener.
  LIGHT = 6,                           ///< Light.
  GATE_OPENER = 7,                     ///< Gate opener.
  ROLLING_DOOR_OPENER = 8,             ///< Rolling door opener.
  LOCK = 9,                            ///< Lock.
  VERTICAL_INTERIOR_BLIND = 10,        ///< Vertical interior blind.
  SECURE_CONFIGURATION_DEVICE = 11,    ///< Secure configuration device (a commissioning tool, not an actuator).
  BEACON = 12,                         ///< Beacon (unpaired/announcement). Not YAML-selectable: a
                                       ///< discovery pseudo-type, not a configurable actuator.
  DUAL_ROLLER_SHUTTER = 13,            ///< Dual-section roller shutter.
  HEATING_TEMPERATURE_INTERFACE = 14,  ///< Heating temperature interface.
  ON_OFF_SWITCH = 15,                  ///< Generic on/off switch.
  HORIZONTAL_AWNING = 16,              ///< Horizontal awning (open/close inverted).
  EXTERIOR_VENETIAN_BLIND = 17,        ///< Exterior venetian blind.
  LOUVRE_BLIND = 18,                   ///< Louvre blind.
  CURTAIN_TRACK = 19,                  ///< Curtain track.
  VENTILATION_POINT = 20,              ///< Ventilation point.
  EXTERIOR_HEATING = 21,               ///< Exterior heating.
  HEAT_PUMP = 22,                      ///< Heat pump.
  INTRUSION_ALARM = 23,                ///< Intrusion alarm.
  SWINGING_SHUTTER = 24,               ///< Swinging shutter.
  // 25 and 26 are not defined; the enum is non-contiguous from here on.
  SLIDING_WINDOW = 27,             ///< Sliding window.
  ZONE_CONTROL = 28,               ///< Zone control.
  BIOCLIMATIC_PERGOLA = 29,        ///< Bioclimatic pergola (louvre opening as the position).
  SIREN = 30,                      ///< Siren.
  DOMESTIC_HOT_WATER = 51,         ///< Domestic hot water.
  ELECTRICAL_HEATER = 52,          ///< Electrical heater.
  HEAT_RECOVERY_VENTILATION = 53,  ///< Heat recovery ventilation.
  CENTRAL_HOUSE_CONTROL = 255,     ///< Central house control.
  TEST_AND_EVALUATION = 1008,      ///< Test and evaluation equipment.
  REMOTE_CONTROLLER = 1023,        ///< Remote controller (all ten type bits set, packed bytes `FF C0`). An
                                   ///< Atlantic AGILIA IO radiator answers discovery with this type while in
                                   ///< its display's pairing mode, and then refuses a pushed key with
                                   ///< RESULT_COMMAND_UNKNOWN (tests/corpus/captures/pairing/
                                   ///< atlantic_agilia_pairing_key_transfer_command_unknown.yaml).
};

/// @brief A product model below a (node type, subtype): for products that report the same wire type
/// but need different handling.
/// @details The YAML declares the model (`io_model:`) and it is never learned: the hub only suggests one (ADR 0167).
///          NONE is the (type, subtype) row itself, so every device declared without a model behaves as
///          before. Each other value has a model row in the node-type table (device_types.h) under
///          the one (type, subtype) that offers it; the row's name is the YAML spelling. Values are
///          stable: device_tables.py `DEVICE_MODEL_OPTIONS` mirrors them (device_features_sync_test.cpp).
enum class DeviceModel : uint8_t {
  NONE = 0,               ///< No model: the (type, subtype) row.
  TOWEL_DRYER = 1,        ///< Towel dryer under the electrical heater with an adjustable setpoint (52/1).
  HEATER_WITH_LIGHT = 2,  ///< Heater with a night light under the electrical heater with an adjustable setpoint (52/1).
  PILOT_WIRE_INTERFACE = 3,   ///< Interface for pilot-wire heaters under the plain electrical heater (52/0): no boost.
  EXPLORER_V4 = 4,            ///< Atlantic Explorer V4 under the domestic hot water heater (51/0).
  ELECTRIC_WATER_HEATER = 5,  ///< Electric storage water heater (Sauter Guelma connecte) under 51/0.
  CALYPSO_SPLIT = 6,          ///< Atlantic Calypso Split V2, a heat-pump water heater with an outdoor unit, under 51/0.
  RS100_SOLAR = 7,            ///< Somfy RS100 Solar io, a solar awning motor, under the vertical exterior awning (3/0).
};

/// @brief High‑level capability class derived from DeviceType.
enum class DeviceCapabilityClass : uint8_t {
  UNKNOWN = 0x00,       ///< Unknown capability.
  COVER = 0x01,         ///< Position‑controlled cover (shutter/blind/awning).
  LIGHT = 0x02,         ///< Binary on/off light.
  SWITCH = 0x03,        ///< Binary on/off switch.
  SENSOR = 0x04,        ///< Sensor device.
  BEACON = 0x05,        ///< Beacon.
  CLIMATE = 0x06,       ///< Climate device (heating/cooling).
  LOCK = 0x07,          ///< Lock.
  HEATER_LEVEL = 0x08,  ///< Heater with a heat level in the position field (exterior heating).
  WATER_HEATER = 0x09,  ///< Domestic hot water heater (device_feature::WATER_HEATER).
};

/// @brief True when a raw 10-bit device-type value is a named DeviceType enumerator.
/// @details The enum is not contiguous (25 and 26 are undefined), so a range check is not enough.
///          UNKNOWN (0) is not "known". The switch has no `default`, so a new enumerator without a case
///          is a `-Wswitch` warning, which the host test build's `-Werror` makes an error (the firmware
///          build only warns). tests/device/device_types_table_test.cpp holds the list equal to the rows of
///          the node-type table for every value, in the host suite.
/// @param raw Raw type value as decoded from an address or info frame.
constexpr bool is_known_device_type(uint16_t raw) {
  switch (static_cast<DeviceType>(raw)) {
    case DeviceType::INTERIOR_VENETIAN_BLIND:
    case DeviceType::ROLLER_SHUTTER:
    case DeviceType::VERTICAL_EXTERIOR_AWNING:
    case DeviceType::WINDOW_OPENER:
    case DeviceType::GARAGE_OPENER:
    case DeviceType::LIGHT:
    case DeviceType::GATE_OPENER:
    case DeviceType::ROLLING_DOOR_OPENER:
    case DeviceType::LOCK:
    case DeviceType::VERTICAL_INTERIOR_BLIND:
    case DeviceType::SECURE_CONFIGURATION_DEVICE:
    case DeviceType::BEACON:
    case DeviceType::DUAL_ROLLER_SHUTTER:
    case DeviceType::HEATING_TEMPERATURE_INTERFACE:
    case DeviceType::ON_OFF_SWITCH:
    case DeviceType::HORIZONTAL_AWNING:
    case DeviceType::EXTERIOR_VENETIAN_BLIND:
    case DeviceType::LOUVRE_BLIND:
    case DeviceType::CURTAIN_TRACK:
    case DeviceType::VENTILATION_POINT:
    case DeviceType::EXTERIOR_HEATING:
    case DeviceType::HEAT_PUMP:
    case DeviceType::INTRUSION_ALARM:
    case DeviceType::SWINGING_SHUTTER:
    case DeviceType::SLIDING_WINDOW:
    case DeviceType::ZONE_CONTROL:
    case DeviceType::BIOCLIMATIC_PERGOLA:
    case DeviceType::SIREN:
    case DeviceType::DOMESTIC_HOT_WATER:
    case DeviceType::ELECTRICAL_HEATER:
    case DeviceType::HEAT_RECOVERY_VENTILATION:
    case DeviceType::CENTRAL_HOUSE_CONTROL:
    case DeviceType::TEST_AND_EVALUATION:
    case DeviceType::REMOTE_CONTROLLER:
      return true;
    case DeviceType::UNKNOWN:
      return false;
  }
  return false;  // A value without an enumerator.
}

// ============================================================================
// Cover Commands
// ============================================================================

/// @brief Named device commands for cover-type actuators.
///
/// These represent the discrete non-positional actions a controller can send to
/// a cover device. Each maps to a specific wire encoding in the CMD_EXECUTE payload.
/// Using this enum avoids conflating numeric positions (0–100) with command codes.
enum class CoverCommand : uint8_t {
  STOP = 0,                ///< Stop movement immediately.
  FAVORITE = 1,            ///< Move to stored favorite/"My" position.
  VENT = 2,                ///< Move to ventilation position (window-type devices).
  FORCE_OPEN = 3,          ///< Move to fully open at elevated priority (confirmed on real hardware to
                           ///< move an unlocked device correctly; it does not lift a VELUX window's rain
                           ///< protection, and a wind lock is untested — see EXECUTE_ACEI_FORCE_OPEN in
                           ///< proto_commands.cpp).
  PARTIAL = 4,             ///< Move to the stored partial position (garage openers; issue #163).
  PEDESTRIAN = 5,          ///< Move to the pedestrian position (gate openers); experimental.
                           ///< \todo Confirm on a real gate opener that 0xD807 opens it to a pedestrian position.
  RAIN_OVERRIDE_OPEN = 6,  ///< Open a window with a rain sensor in any weather: a normal open, then, when the window
                           ///< kept to its limit, the two EXECUTEs of its remote's rain override
                           ///< (device_feature::RAIN_OVERRIDE, ADR 0154, ADR 0165).
                           ///< Not a named position, and no 1W encoding.
};

}  // namespace home_io_control
}  // namespace esphome
