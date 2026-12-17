/// @file device_heating.cpp
/// @brief The register table of the private register protocol (CMD_WRITE_PRIVATE 0x20), and the pure codec for its
/// requests and values.
/// @ingroup hioc_devices

#include "device_heating.h"

#include "proto_constants.h"
#include "device_dhw.h"
#include "proto_private_registers.h"
#include "proto_sizes.h"
#include "proto_value_codecs.h"

#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>

namespace esphome {
namespace home_io_control {

namespace {

/// Payload length of a read ({prefix, direction, reg-high, reg-low}).
constexpr size_t PAYLOAD_LEN_HEADER = PRIVATE_REGISTER_HEADER_SIZE;
/// Room for the value bytes of a write after the header: one byte, or a 16-bit value.
constexpr size_t PAYLOAD_LEN_VALUE_MAX = PRIVATE_REGISTER_PAYLOAD_MAX_SIZE - PRIVATE_REGISTER_HEADER_SIZE;

/// Highest regulator-state value the register defines (HeatingRegulatorState::HEATING).
constexpr uint8_t REGULATOR_STATE_MAX = static_cast<uint8_t>(HeatingRegulatorState::HEATING);
/// Highest towel-dryer mode value the register defines (TowelDryerMode::MANUAL).
constexpr uint8_t TOWEL_MODE_MAX = static_cast<uint8_t>(TowelDryerMode::MANUAL);
/// Highest mode value a reply carries (HeatingMode::OFF); the "external setpoint" mode below it is readable.
constexpr uint8_t HEATING_MODE_MAX = static_cast<uint8_t>(HeatingMode::OFF);
/// Highest temporary-state value (HeatingTemporaryState::DRYING).
constexpr uint8_t TEMPORARY_STATE_MAX = static_cast<uint8_t>(HeatingTemporaryState::DRYING);
/// Highest working rate: a percentage.
constexpr uint8_t WORKING_RATE_MAX = 100;
/// Highest water heater mode value the register defines (DhwMode::MANUAL_ECO_OFF).
constexpr uint8_t DHW_MODE_MAX = static_cast<uint8_t>(DhwMode::MANUAL_ECO_OFF);

/// @brief The mode register refuses the modes heating_mode_is_writable() rejects.
/// @details Only a whole mode number is judged here; a non-integral, out-of-range or non-finite value is the
///          codec's to refuse.
bool refuses_unwritable_mode(float value) {
  return value_is_bounded_integer(value, UINT8_MAX) &&
         !heating_mode_is_writable(static_cast<HeatingMode>(static_cast<uint8_t>(value)));
}

/// @brief The weather condition register refuses a code that shows no icon (above HEATING_WEATHER_CONDITION_MAX).
/// @details The register is read as any byte, so a code another controller left there is a value and the register
///          stays read; only the codes of the icon table are ever written.
bool refuses_code_without_icon(float value) { return value > HEATING_WEATHER_CONDITION_MAX; }

/// @brief The operating range register refuses a code that is no range (above DHW_OPERATING_RANGE_MAX).
/// @details Read as any byte, so a code the hub does not know is a value that is logged, and the register stays read.
bool refuses_unknown_operating_range(float value) { return value > DHW_OPERATING_RANGE_MAX; }

/// @brief The answer of a towel dryer that has no room sensors (a Thermor Allure 3 G, issue #285): a light level of 0,
///        a humidity of 100.0 % and a temperature of 0, which no room gives together.
/// @details The presence byte is not part of the rule: ROOM_OCCUPANCY is the source of presence.
bool is_answer_without_room_sensors(std::span<const uint8_t> value_bytes) {
  if (value_bytes.size() != HEATING_ROOM_SENSORS_SIZE)
    return false;
  const auto word = [&value_bytes](uint8_t index) {
    return static_cast<uint16_t>(value_bytes[index] | (value_bytes[index + 1] << BITS_PER_BYTE));
  };
  return word(HEATING_ROOM_SENSORS_LIGHT_INDEX) == 0 &&
         word(HEATING_ROOM_SENSORS_HUMIDITY_INDEX) == HEATING_ROOM_SENSORS_ABSENT_HUMIDITY_RAW &&
         word(HEATING_ROOM_SENSORS_TEMPERATURE_INDEX) == 0;
}

constexpr DeviceRegisterRow DEVICE_REGISTERS[] = {
    {.name = "paired_devices",
     .fn = DeviceRegister::PAIRED_DEVICES,
     .register_low = 0x2C,
     .access = HeatingAccess::READ_ONLY,
     .codec = ValueCodec::NONE,
     .action_value_label = ""},
    {.name = "comfort_setpoint",
     .fn = DeviceRegister::COMFORT_SETPOINT,
     .register_low = 0x03,
     .access = HeatingAccess::READ_WRITE,
     .codec = ValueCodec::TENTHS_U16,
     .write_range = ValueRange{HEATING_TEMP_MIN_C, HEATING_TEMP_MAX_C},
     .action_value_label = "temperature"},
    {.name = "operating_mode",
     .fn = DeviceRegister::OPERATING_MODE,
     .register_low = 0x00,
     .access = HeatingAccess::READ_WRITE,
     .codec = ValueCodec::BOUNDED_BYTE,
     .max_value = HEATING_MODE_MAX,
     .refuses = refuses_unwritable_mode,
     .action_value_label = "mode"},
    // 0x0110 is written by a controller to say someone is there; a Sauter Hekla and a Thermor EMOTION
    // 3 H report detected presence in it.
    {.name = "presence",
     .fn = DeviceRegister::PRESENCE,
     .register_low = 0x10,
     .access = HeatingAccess::READ_WRITE,
     .codec = ValueCodec::BINARY,
     .action_value_label = "presence"},
    {.name = "open_window_detection",
     .fn = DeviceRegister::OPEN_WINDOW_DETECTION,
     .register_low = 0x06,
     .access = HeatingAccess::READ_WRITE,
     .codec = ValueCodec::BINARY,
     .action_value_label = "open-window detection"},
    {.name = "setpoint_block",
     .fn = DeviceRegister::SETPOINT_BLOCK,
     .register_low = 0x30,
     .access = HeatingAccess::READ_ONLY,
     .codec = ValueCodec::NONE,
     .action_value_label = ""},
    {"room_temperature", DeviceRegister::ROOM_TEMPERATURE, 0x15, HeatingAccess::READ_ONLY, ValueCodec::HUNDREDTHS_S16},
    {"regulator_state", DeviceRegister::REGULATOR_STATE, 0x17, HeatingAccess::READ_ONLY, ValueCodec::BOUNDED_BYTE,
     REGULATOR_STATE_MAX},
    {"max_setpoint", DeviceRegister::MAX_SETPOINT, 0x02, HeatingAccess::READ_ONLY, ValueCodec::TENTHS_U16},
    {.name = "window_open",
     .fn = DeviceRegister::WINDOW_OPEN,
     .register_low = 0x0E,
     .access = HeatingAccess::READ_ONLY,
     .codec = ValueCodec::BINARY,
     .action_shows_value = true,
     .action_value_label = ""},
    // Towel-dryer registers: read on two Atlantic Adelis units (corpus atlantic_adelis_probe_*); writing
    // 0x0136 (mode) and 0x013E (boost, drying) is confirmed against the display (issue #202).
    {"towel_mode", DeviceRegister::TOWEL_MODE, 0x36, HeatingAccess::READ_WRITE, ValueCodec::BOUNDED_BYTE,
     TOWEL_MODE_MAX},
    {"temporary_state", DeviceRegister::TEMPORARY_STATE, 0x3E, HeatingAccess::READ_WRITE, ValueCodec::BOUNDED_BYTE,
     TEMPORARY_STATE_MAX},
    {"working_rate", DeviceRegister::WORKING_RATE, 0x26, HeatingAccess::READ_ONLY, ValueCodec::BOUNDED_BYTE,
     WORKING_RATE_MAX},
    // Read on a towel dryer in a programme period (issue #202): the temperature in force in 0x0137 and the
    // eco setback in 0x0104.
    {"towel_temperature_in_force", DeviceRegister::TOWEL_TEMPERATURE_IN_FORCE, 0x37, HeatingAccess::READ_ONLY,
     ValueCodec::TENTHS_U16},
    {"eco_setback", DeviceRegister::ECO_SETBACK, 0x04, HeatingAccess::READ_ONLY, ValueCodec::TENTHS_U16},
    // Read during a panel override on a towel dryer (issue #202): 16.5 degrees, 0 otherwise.
    {.name = "derogated_setpoint",
     .fn = DeviceRegister::DEROGATED_SETPOINT,
     .register_low = 0x1D,
     .access = HeatingAccess::READ_WRITE,
     .codec = ValueCodec::TENTHS_U16_OR_ZERO,
     .write_range = ValueRange{HEATING_TEMP_MIN_C, HEATING_TEMP_MAX_C},
     .action_value_label = "temperature"},
    // Not read on any radiator yet; the same temperature as 0x0137 on a towel dryer, which read it in both.
    {"temperature_in_force", DeviceRegister::TEMPERATURE_IN_FORCE, 0x2A, HeatingAccess::READ_ONLY,
     ValueCodec::TENTHS_U16},
    // Night light registers: read on a Sauter Hekla with the light on and off (issue #222).
    {"night_light", DeviceRegister::NIGHT_LIGHT, 0x44, HeatingAccess::READ_WRITE, ValueCodec::BINARY},
    // Written and read as a percentage: the row's scale maps it to the 0-10000 the register holds.
    {.name = "night_light_brightness",
     .fn = DeviceRegister::NIGHT_LIGHT_BRIGHTNESS,
     .register_low = 0x42,
     .access = HeatingAccess::READ_WRITE,
     .codec = ValueCodec::SCALED_U16,
     .max_value = HEATING_NIGHT_LIGHT_BRIGHTNESS_MAX,
     .scale = HEATING_NIGHT_LIGHT_SCALE},
    // Read on a mixed towel dryer (issue #243): 1 while its central-heating mode is on, 0 in electric mode. Read-only:
    // the dryer refused a write of it in both directions, acknowledging the mode it kept, so the mode is set on its
    // panel.
    {.name = "central_heating_mode",
     .fn = DeviceRegister::CENTRAL_HEATING_MODE,
     .register_low = 0x53,
     .access = HeatingAccess::READ_ONLY,
     .codec = ValueCodec::BINARY},
    // Read and written on a Sauter Hekla (issue #222): 1 with its occupancy detection on, 0 with it off.
    {"occupancy_detection", DeviceRegister::OCCUPANCY_DETECTION, 0x01, HeatingAccess::READ_WRITE, ValueCodec::BINARY},
    // Read on two Sauter Tahual radiators, equal to their displays (PR #238), on three Sauter Heklas (issue
    // #222), a Sauter Alutu, equal to its display (issue #262), two EMOTION 3 H and two Adelis.
    {"energy_total", DeviceRegister::ENERGY_TOTAL, 0x16, HeatingAccess::READ_ONLY, ValueCodec::U16_BE},
    // Read on Atlantic Adelis towel dryers during a boost and a drying run, and with the durations changed on the
    // panel (issue #202): the minutes left of each run, and the duration of the current or last run with the
    // panel's maximum. Experimental (issue #202): the duration is written to the register that counts a run down, as
    // one byte of minutes, because a write to the last-run duration register below is acknowledged and not kept.
    // The action keeps the names `set_boost_duration` and `set_drying_duration`.
    {.name = "boost_remaining",
     .fn = DeviceRegister::BOOST_REMAINING,
     .register_low = 0x3A,
     .access = HeatingAccess::READ_WRITE,
     .codec = ValueCodec::BOUNDED_BYTE,
     .max_value = VALUE_BYTE_MAX,
     .write_range = ValueRange{HEATING_RUN_DURATION_MIN_MIN, HEATING_BOOST_DURATION_MAX_MIN},
     .action_value_label = "duration",
     .action_name = "boost_duration"},
    // The duration of the current or last run: read only (a dryer acknowledges a write here and keeps its old value).
    {"boost_duration", DeviceRegister::BOOST_DURATION, 0x3B, HeatingAccess::READ_ONLY, ValueCodec::FIRST_BYTE_OF_PAIR},
    {.name = "drying_remaining",
     .fn = DeviceRegister::DRYING_REMAINING,
     .register_low = 0x3C,
     .access = HeatingAccess::READ_WRITE,
     .codec = ValueCodec::BOUNDED_BYTE,
     .max_value = VALUE_BYTE_MAX,
     .write_range = ValueRange{HEATING_RUN_DURATION_MIN_MIN, HEATING_DRYING_DURATION_MAX_MIN},
     .action_value_label = "duration",
     .action_name = "drying_duration"},
    {"drying_duration", DeviceRegister::DRYING_DURATION, 0x3D, HeatingAccess::READ_ONLY,
     ValueCodec::FIRST_BYTE_OF_PAIR},
    // A towel dryer's presence sensor (issue #263): two bytes, the state then a byte that has only read 0.
    {"room_occupancy", DeviceRegister::ROOM_OCCUPANCY, 0x3F, HeatingAccess::READ_ONLY, ValueCodec::FLAG_FIRST_OF_PAIR},
    // A towel dryer's room sensors (issues #263 and #285): light, humidity and temperature in seven bytes. Typed by the
    // readings that are slices of it (device_readings.h), not as one value.
    {.name = "room_sensors",
     .fn = DeviceRegister::ROOM_SENSORS,
     .register_low = 0x40,
     .access = HeatingAccess::READ_ONLY,
     .codec = ValueCodec::NONE,
     .no_value_reply = is_answer_without_room_sensors},
    // A towel dryer's weather display (issue #285): the icon code, then the forecast minimum and maximum as signed
    // bytes in whole degrees. Written one at a time, each acknowledged and read back as written.
    {.name = "weather_condition",
     .fn = DeviceRegister::WEATHER_CONDITION,
     .register_low = 0x49,
     .access = HeatingAccess::READ_WRITE,
     .codec = ValueCodec::BOUNDED_BYTE,
     .max_value = VALUE_BYTE_MAX,
     .refuses = refuses_code_without_icon},
    {.name = "weather_min_temperature",
     .fn = DeviceRegister::WEATHER_MIN_TEMPERATURE,
     .register_low = 0x50,
     .access = HeatingAccess::READ_WRITE,
     .codec = ValueCodec::SIGNED_BYTE,
     .write_range = ValueRange{HEATING_WEATHER_TEMPERATURE_MIN_C, HEATING_WEATHER_TEMPERATURE_MAX_C}},
    {.name = "weather_max_temperature",
     .fn = DeviceRegister::WEATHER_MAX_TEMPERATURE,
     .register_low = 0x51,
     .access = HeatingAccess::READ_WRITE,
     .codec = ValueCodec::SIGNED_BYTE,
     .write_range = ValueRange{HEATING_WEATHER_TEMPERATURE_MIN_C, HEATING_WEATHER_TEMPERATURE_MAX_C}},
    // A water heater's registers, family 0x00, read on one Atlantic Calypso Connecte (issue #198). Their names are the
    // log labels of the reads. The mode write and the duration writes are confirmed by the owner of that heater.
    {.name = "dhw_water_temperature",
     .fn = DeviceRegister::DHW_WATER_TEMPERATURE,
     .register_low = 0x17,
     .access = HeatingAccess::READ_ONLY,
     .codec = ValueCodec::TENTHS_S16_BE,
     .register_high = DHW_REGISTER_HIGH_BYTE},
    {.name = "dhw_mode",
     .fn = DeviceRegister::DHW_MODE,
     .register_low = 0x06,
     .access = HeatingAccess::READ_WRITE,
     .codec = ValueCodec::BOUNDED_BYTE,
     .max_value = DHW_MODE_MAX,
     .register_high = DHW_REGISTER_HIGH_BYTE},
    // Typed by the readings that are slices of it (device_readings.h), not as one value.
    {.name = "dhw_heating",
     .fn = DeviceRegister::DHW_HEATING,
     .register_low = 0x21,
     .access = HeatingAccess::READ_ONLY,
     .codec = ValueCodec::NONE,
     .register_high = DHW_REGISTER_HIGH_BYTE},
    {.name = "dhw_boost_duration",
     .fn = DeviceRegister::DHW_BOOST_DURATION,
     .register_low = 0x00,
     .access = HeatingAccess::READ_WRITE,
     .codec = ValueCodec::BOUNDED_BYTE,
     .max_value = VALUE_BYTE_MAX,
     .register_high = DHW_REGISTER_HIGH_BYTE},
    {.name = "dhw_away_duration",
     .fn = DeviceRegister::DHW_AWAY_DURATION,
     .register_low = 0x05,
     .access = HeatingAccess::READ_WRITE,
     .codec = ValueCodec::BOUNDED_BYTE,
     .max_value = VALUE_BYTE_MAX,
     .register_high = DHW_REGISTER_HIGH_BYTE},
    {.name = "dhw_energy",
     .fn = DeviceRegister::DHW_ENERGY,
     .register_low = 0x04,
     .access = HeatingAccess::READ_ONLY,
     .codec = ValueCodec::THOUSANDTHS_U32_BE,
     .register_high = DHW_REGISTER_HIGH_BYTE},
    {.name = "dhw_brand",
     .fn = DeviceRegister::DHW_BRAND,
     .register_low = 0x07,
     .access = HeatingAccess::READ_ONLY,
     .codec = ValueCodec::BOUNDED_BYTE,
     .max_value = VALUE_BYTE_MAX,
     .register_high = DHW_REGISTER_HIGH_BYTE},
    // A Sauter Guelma connecte, an electric storage water heater, read and written on one heater (corpus
    // `sauter_guelma_exchange_register_read` and `_register_write`). It shares the water temperature, mode and energy
    // registers above, and keeps the rest in these.
    {.name = "dhw_heating_power",
     .fn = DeviceRegister::DHW_HEATING_POWER,
     .register_low = 0x32,
     .access = HeatingAccess::READ_ONLY,
     .codec = ValueCodec::U16_BE,
     .register_high = DHW_REGISTER_HIGH_BYTE},
    {.name = "dhw_showers_available",
     .fn = DeviceRegister::DHW_SHOWERS_AVAILABLE,
     .register_low = 0x46,
     .access = HeatingAccess::READ_ONLY,
     .codec = ValueCodec::BOUNDED_BYTE,
     .max_value = VALUE_BYTE_MAX,
     .register_high = DHW_REGISTER_HIGH_BYTE},
    {.name = "dhw_manual_showers",
     .fn = DeviceRegister::DHW_MANUAL_SHOWERS,
     .register_low = 0x48,
     .access = HeatingAccess::READ_WRITE,
     .codec = ValueCodec::SCALED_BYTE,
     .max_value = DHW_MANUAL_SHOWERS_MAX,
     .register_high = DHW_REGISTER_HIGH_BYTE,
     .scale = DHW_MANUAL_SHOWER_KNOTS},
    {.name = "dhw_active_target",
     .fn = DeviceRegister::DHW_ACTIVE_TARGET,
     .register_low = 0x49,
     .access = HeatingAccess::READ_ONLY,
     .codec = ValueCodec::TENTHS_S16_BE,
     .register_high = DHW_REGISTER_HIGH_BYTE},
    {.name = "dhw_target_showers",
     .fn = DeviceRegister::DHW_TARGET_SHOWERS,
     .register_low = 0x4A,
     .access = HeatingAccess::READ_ONLY,
     .codec = ValueCodec::BOUNDED_BYTE,
     .max_value = VALUE_BYTE_MAX,
     .register_high = DHW_REGISTER_HIGH_BYTE},
    {.name = "dhw_boost_flag",
     .fn = DeviceRegister::DHW_BOOST_FLAG,
     .register_low = 0x52,
     .access = HeatingAccess::READ_WRITE,
     .codec = ValueCodec::BINARY,
     .register_high = DHW_REGISTER_HIGH_BYTE},
    // 0 and 1 as the boost flag; 2 programs an absence between two dates and reads back until it starts
    // (DHW_AWAY_FLAG_DATED, ADR 0161).
    {.name = "dhw_away_flag",
     .fn = DeviceRegister::DHW_AWAY_FLAG,
     .register_low = 0x53,
     .access = HeatingAccess::READ_WRITE,
     .codec = ValueCodec::BOUNDED_BYTE,
     .max_value = DHW_AWAY_FLAG_DATED,
     .register_high = DHW_REGISTER_HIGH_BYTE},
    // An Atlantic Calypso Split V2's three extra registers (issue #308, corpus
    // `atlantic_calypso_exchange_split_v2_register_read`): two temperatures that share the water temperature's
    // encoding, and the operating hours of the heat pump and the element as two 16-bit counts.
    {.name = "dhw_top_temperature",
     .fn = DeviceRegister::DHW_TOP_TEMPERATURE,
     .register_low = 0x18,
     .access = HeatingAccess::READ_ONLY,
     .codec = ValueCodec::TENTHS_S16_BE,
     .register_high = DHW_REGISTER_HIGH_BYTE},
    {.name = "dhw_air_temperature",
     .fn = DeviceRegister::DHW_AIR_TEMPERATURE,
     .register_low = 0x1A,
     .access = HeatingAccess::READ_ONLY,
     .codec = ValueCodec::TENTHS_S16_BE,
     .register_high = DHW_REGISTER_HIGH_BYTE},
    {.name = "dhw_evaporator_temperature",
     .fn = DeviceRegister::DHW_EVAPORATOR_TEMPERATURE,
     .register_low = 0x1B,
     .access = HeatingAccess::READ_ONLY,
     .codec = ValueCodec::TENTHS_S16_BE,
     .register_high = DHW_REGISTER_HIGH_BYTE},
    // Typed by the readings that are slices of it (device_readings.h), not as one value.
    {.name = "dhw_operating_hours",
     .fn = DeviceRegister::DHW_OPERATING_HOURS,
     .register_low = 0x03,
     .access = HeatingAccess::READ_ONLY,
     .codec = ValueCodec::NONE,
     .register_high = DHW_REGISTER_HIGH_BYTE},
    {.name = "dhw_shower_range",
     .fn = DeviceRegister::DHW_SHOWER_RANGE,
     .register_low = 0x42,
     .access = HeatingAccess::READ_ONLY,
     .codec = ValueCodec::NONE,
     .register_high = DHW_REGISTER_HIGH_BYTE},
    // The operating range of a heat-pump water heater, read in three of its five codes (issue #198; ADR 0168).
    {.name = "dhw_operating_range",
     .fn = DeviceRegister::DHW_OPERATING_RANGE,
     .register_low = 0x0A,
     .access = HeatingAccess::READ_WRITE,
     .codec = ValueCodec::BOUNDED_BYTE,
     .max_value = VALUE_BYTE_MAX,
     .register_high = DHW_REGISTER_HIGH_BYTE,
     .refuses = refuses_unknown_operating_range},
    {.name = "dhw_hot_water_volume",
     .fn = DeviceRegister::DHW_HOT_WATER_VOLUME,
     .register_low = 0x01,
     .access = HeatingAccess::READ_ONLY,
     .codec = ValueCodec::U16_BE,
     .register_high = DHW_REGISTER_HIGH_BYTE},
    // Typed by the reading that is a slice of it (device_readings.h), not as one value.
    {.name = "dhw_fault",
     .fn = DeviceRegister::DHW_FAULT,
     .register_low = 0x02,
     .access = HeatingAccess::READ_ONLY,
     .codec = ValueCodec::NONE,
     .register_high = DHW_REGISTER_HIGH_BYTE},
    {.name = "dhw_second_temperature",
     .fn = DeviceRegister::DHW_SECOND_TEMPERATURE,
     .register_low = 0x45,
     .access = HeatingAccess::READ_ONLY,
     .codec = ValueCodec::TENTHS_S16_BE,
     .register_high = DHW_REGISTER_HIGH_BYTE},
    {.name = "dhw_anti_legionella",
     .fn = DeviceRegister::DHW_ANTI_LEGIONELLA,
     .register_low = 0x0C,
     .access = HeatingAccess::READ_ONLY,
     .codec = ValueCodec::BOUNDED_BYTE,
     .max_value = VALUE_BYTE_MAX,
     .register_high = DHW_REGISTER_HIGH_BYTE},
    {.name = "dhw_tank_size",
     .fn = DeviceRegister::DHW_TANK_SIZE,
     .register_low = 0x08,
     .access = HeatingAccess::READ_ONLY,
     .codec = ValueCodec::U16_BE,
     .register_high = DHW_REGISTER_HIGH_BYTE},
};

/// The icons of a towel dryer's weather display (issue #285), in the order of their codes: a pair of codes shows one
/// icon, and a write sends the code the vendor bridge was seen sending (1, 4, 6 and 13) or else the first of the pair.
constexpr WeatherIcon WEATHER_ICONS[] = {
    {.name = "none", .first_code = 0, .last_code = 0, .written_code = 0},
    {.name = "sun", .first_code = 1, .last_code = 2, .written_code = 1},
    {.name = "sun_cloud", .first_code = 3, .last_code = 4, .written_code = 4},
    {.name = "cloud", .first_code = 5, .last_code = 6, .written_code = 6},
    {.name = "sun_cloud_snow", .first_code = 7, .last_code = 8, .written_code = 7},
    {.name = "sun_cloud_lightning", .first_code = 9, .last_code = 10, .written_code = 9},
    {.name = "cloud_rain", .first_code = 11, .last_code = 12, .written_code = 11},
    {.name = "sun_cloud_rain", .first_code = 13, .last_code = 14, .written_code = 13},
    {.name = "cloud_storm", .first_code = 15, .last_code = 16, .written_code = 15},
    {.name = "cloud_snow", .first_code = 17, .last_code = 18, .written_code = 17},
    {.name = "frost", .first_code = 19, .last_code = 20, .written_code = 19},
};

/// Whether the icons cover every code from 0 to HEATING_WEATHER_CONDITION_MAX exactly once, in order, and each icon
/// writes a code of its own pair.
constexpr bool weather_icons_tile_the_codes() {
  uint8_t next = 0;
  for (const WeatherIcon &icon : WEATHER_ICONS) {
    if (icon.first_code != next || icon.last_code < icon.first_code || icon.written_code < icon.first_code ||
        icon.written_code > icon.last_code)
      return false;
    next = static_cast<uint8_t>(icon.last_code + 1);
  }
  return next == HEATING_WEATHER_CONDITION_MAX + 1;
}
static_assert(weather_icons_tile_the_codes(),
              "the weather icons must cover the codes 0-20 once each, and each writes a code of its own pair");

/// @brief A function name the `heating_control` action still accepts for a function it now offers under another.
struct DeprecatedHeatingFunction {
  const char *old_name;  ///< The retired function name.
  DeviceRegister fn;     ///< The function it runs; its current name is heating_action_function_name(fn).
};

/// The retired function names of the `heating_control` action, kept for the first stage of ADR 0109: each still
/// works and every call that uses one is reported as deprecated.
constexpr DeprecatedHeatingFunction DEPRECATED_HEATING_FUNCTIONS[] = {
    {"power_on", DeviceRegister::PAIRED_DEVICES},      {"set_temperature", DeviceRegister::COMFORT_SETPOINT},
    {"set_mode", DeviceRegister::OPERATING_MODE},      {"set_derogation", DeviceRegister::DEROGATED_SETPOINT},
    {"midnight_sync", DeviceRegister::SETPOINT_BLOCK}, {"window_open", DeviceRegister::WINDOW_OPEN},
};

/// The rows every lookup walks: DEVICE_REGISTERS, or the rows of a ScopedRegisterTable.
// The seam of ScopedRegisterTable: a test gives a device registers production does not have; production never
// changes it.
// NOLINTNEXTLINE(cppcoreguidelines-avoid-non-const-global-variables): the seam named above
std::span<const DeviceRegisterRow> active_registers = DEVICE_REGISTERS;

/// @brief Look up the descriptor for a function.
/// @param fn Function to resolve.
/// @return Pointer into the constexpr table, or nullptr for an out-of-range value.
const DeviceRegisterRow *descriptor_for(DeviceRegister fn) {
  for (const auto &d : active_registers) {
    if (d.fn == fn)
      return &d;
  }
  return nullptr;
}

/// @brief Write the 4-byte request header for a row.
void write_header(const DeviceRegisterRow &d, uint8_t direction, uint8_t *out) {
  write_private_register_header(direction, d.register_high, d.register_low, out);
}

/// @brief The value form of a row: its codec and the rule a write must meet.
ValueForm form_of(const DeviceRegisterRow &d) {
  return {.codec = d.codec, .max_value = d.max_value, .write_range = d.write_range, .scale = d.scale};
}

}  // namespace

std::span<const WeatherIcon> weather_icons() { return WEATHER_ICONS; }

const char *weather_condition_name(uint8_t code) {
  for (const WeatherIcon &icon : WEATHER_ICONS) {
    if (code >= icon.first_code && code <= icon.last_code)
      return icon.name;
  }
  return nullptr;
}

std::optional<uint8_t> weather_condition_code(std::string_view name) {
  for (const WeatherIcon &icon : WEATHER_ICONS) {
    if (name == icon.name)
      return icon.written_code;
  }
  return std::nullopt;
}

ScopedRegisterTable::ScopedRegisterTable(std::span<const DeviceRegisterRow> rows) : previous_(active_registers) {
  active_registers = rows;
}

ScopedRegisterTable::~ScopedRegisterTable() { active_registers = previous_; }

std::optional<ValueForm> device_register_form(DeviceRegister fn) {
  const DeviceRegisterRow *d = descriptor_for(fn);
  return d != nullptr ? std::optional<ValueForm>{form_of(*d)} : std::nullopt;
}

const char *device_register_name(DeviceRegister fn) {
  const DeviceRegisterRow *d = descriptor_for(fn);
  return d != nullptr ? d->name : "unknown";
}

bool device_register_is_writable(DeviceRegister fn) {
  const DeviceRegisterRow *d = descriptor_for(fn);
  return d != nullptr && d->access != HeatingAccess::READ_ONLY;
}

bool device_register_is_readable(DeviceRegister fn) {
  const DeviceRegisterRow *d = descriptor_for(fn);
  return d != nullptr;
}

bool device_register_action_shows_value(DeviceRegister fn) {
  const DeviceRegisterRow *d = descriptor_for(fn);
  return d != nullptr && d->action_shows_value;
}

ValueCodec device_register_codec(DeviceRegister fn) {
  const DeviceRegisterRow *d = descriptor_for(fn);
  return d != nullptr ? d->codec : ValueCodec::NONE;
}

bool device_register_bytes(DeviceRegister fn, uint8_t &register_high, uint8_t &register_low) {
  const DeviceRegisterRow *d = descriptor_for(fn);
  if (d == nullptr)
    return false;
  register_high = d->register_high;
  register_low = d->register_low;
  return true;
}

uint8_t device_register_family(DeviceRegister fn) {
  const DeviceRegisterRow *d = descriptor_for(fn);
  return d != nullptr ? d->register_high : HEATING_REGISTER_HIGH_BYTE;
}

size_t encode_heating_read(DeviceRegister fn, uint8_t out[PRIVATE_REGISTER_PAYLOAD_MAX_SIZE]) {
  const DeviceRegisterRow *d = descriptor_for(fn);
  if (d == nullptr)
    return 0;
  write_header(*d, PRIVATE_REGISTER_DIRECTION_GET, out);
  return PAYLOAD_LEN_HEADER;
}

size_t encode_heating_write(DeviceRegister fn, float value, uint8_t out[PRIVATE_REGISTER_PAYLOAD_MAX_SIZE]) {
  const DeviceRegisterRow *d = descriptor_for(fn);
  // A read-only register is never written, whatever the caller asks: the heater's window sensor and
  // its measurements are not settings.
  if (d == nullptr || d->access == HeatingAccess::READ_ONLY)
    return 0;
  if (d->refuses != nullptr && d->refuses(value))
    return 0;

  // The codec judges the value and lays out its bytes; a refused value emits nothing, never a wrapped byte.
  const size_t value_len =
      encode_value(form_of(*d), value, std::span<uint8_t>(out + PRIVATE_REGISTER_HEADER_SIZE, PAYLOAD_LEN_VALUE_MAX));
  if (value_len == 0)
    return 0;
  write_header(*d, PRIVATE_REGISTER_DIRECTION_SET, out);
  return PRIVATE_REGISTER_HEADER_SIZE + value_len;
}

const char *heating_mode_name(HeatingMode mode) {
  switch (mode) {
    case HeatingMode::AUTO:
      return "auto";
    case HeatingMode::MANUAL:
      return "manual";
    case HeatingMode::PROG:
      return "prog";
    case HeatingMode::EXTERNAL_SETPOINT:
      return "external";
    case HeatingMode::OFF:
      return "off";
  }
  return "unknown";
}

std::optional<HeatingMode> heating_mode_from_name(std::string_view name) {
  for (uint8_t value = 0; value <= HEATING_MODE_MAX; value++) {
    const auto mode = static_cast<HeatingMode>(value);
    if (name == heating_mode_name(mode))
      return mode;
  }
  return std::nullopt;
}

std::string heating_writable_mode_names() {
  std::string names;
  for (uint8_t value = 0; value <= HEATING_MODE_MAX; value++) {
    const auto mode = static_cast<HeatingMode>(value);
    if (!heating_mode_is_writable(mode))
      continue;
    names += names.empty() ? "" : ", ";
    names += heating_mode_name(mode);
  }
  return names;
}

std::string heating_action_function_name(DeviceRegister fn) {
  const DeviceRegisterRow *d = descriptor_for(fn);
  if (d == nullptr || d->action_value_label == nullptr)
    return "";
  return std::string(d->access == HeatingAccess::READ_ONLY ? "read_" : "set_") +
         (d->action_name != nullptr ? d->action_name : d->name);
}

std::optional<HeatingActionFunction> heating_action_function(std::string_view name) {
  for (const auto &d : active_registers) {
    if (d.action_value_label != nullptr && name == heating_action_function_name(d.fn))
      return HeatingActionFunction{.fn = d.fn};
  }
  for (const auto &alias : DEPRECATED_HEATING_FUNCTIONS) {
    if (name == alias.old_name)
      return HeatingActionFunction{.fn = alias.fn, .replaced_name = alias.old_name};
  }
  return std::nullopt;
}

const char *heating_action_value_label(DeviceRegister fn) {
  const DeviceRegisterRow *d = descriptor_for(fn);
  return d != nullptr ? d->action_value_label : nullptr;
}

bool heating_write_accepts(DeviceRegister fn, float value) {
  uint8_t scratch[PRIVATE_REGISTER_PAYLOAD_MAX_SIZE] = {0};
  return encode_heating_write(fn, value, scratch) != 0;
}

std::optional<ValueRange> heating_write_range(DeviceRegister fn) {
  const DeviceRegisterRow *d = descriptor_for(fn);
  return d != nullptr && d->access != HeatingAccess::READ_ONLY ? d->write_range : std::nullopt;
}

size_t encode_heating_payload(DeviceRegister fn, float value, uint8_t out[PRIVATE_REGISTER_PAYLOAD_MAX_SIZE],
                              int scale_shift) {
  const DeviceRegisterRow *d = descriptor_for(fn);
  if (d == nullptr)
    return 0;
  if (d->access == HeatingAccess::READ_ONLY)
    return encode_heating_read(fn, out);
  const size_t length = encode_heating_write(fn, value, out);
  if (length == 0 || d->codec != ValueCodec::SCALED_BYTE)
    return length;
  const int shifted = static_cast<int>(out[PRIVATE_REGISTER_VALUE_OFFSET]) + scale_shift;
  if (!std::in_range<uint8_t>(shifted))
    return 0;
  out[PRIVATE_REGISTER_VALUE_OFFSET] = static_cast<uint8_t>(shifted);
  return length;
}

std::optional<std::span<const uint8_t>> register_reply_value(const IoFrame &reply, DeviceRegister fn) {
  const DeviceRegisterRow *d = descriptor_for(fn);
  if (d == nullptr || !private_reply_echoes_register(reply, d->register_high, d->register_low) ||
      reply.data_len < PRIVATE_REGISTER_VALUE_OFFSET)
    return std::nullopt;
  return std::span<const uint8_t>(reply.data + PRIVATE_REGISTER_VALUE_OFFSET,
                                  reply.data_len - PRIVATE_REGISTER_VALUE_OFFSET);
}

std::optional<float> decode_register_value(DeviceRegister fn, std::span<const uint8_t> value_bytes) {
  const DeviceRegisterRow *d = descriptor_for(fn);
  return d != nullptr ? decode_value(form_of(*d), value_bytes) : std::nullopt;
}

bool register_reply_is_no_value(DeviceRegister fn, std::span<const uint8_t> value_bytes) {
  const DeviceRegisterRow *d = descriptor_for(fn);
  return d != nullptr && d->no_value_reply != nullptr && d->no_value_reply(value_bytes);
}

bool decode_heating_reply(const IoFrame &reply, DeviceRegister fn, float &value) {
  const std::optional<std::span<const uint8_t>> bytes = register_reply_value(reply, fn);
  const std::optional<float> decoded = bytes ? decode_register_value(fn, *bytes) : std::nullopt;
  if (!decoded)
    return false;
  value = *decoded;
  return true;
}

bool heating_reply_carries_value(const IoFrame &reply, DeviceRegister fn) {
  const DeviceRegisterRow *d = descriptor_for(fn);
  const std::optional<std::span<const uint8_t>> bytes = register_reply_value(reply, fn);
  if (d == nullptr || d->codec == ValueCodec::NONE || !bytes)
    return false;
  return bytes->size() >= value_codec_length(d->codec);
}

}  // namespace home_io_control
}  // namespace esphome
