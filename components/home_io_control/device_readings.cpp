/// @file device_readings.cpp
/// @brief The named readings a device can show, the capability each needs and where each value comes from.
/// @ingroup hioc_devices

#include "device_readings.h"

#include "proto_codecs.h"
#include "device_dhw.h"
#include "device_heating_profiles.h"
#include "proto_sizes.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <iterator>
#include <optional>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace esphome {
namespace home_io_control {

namespace {

/// Half a tenth of a degree: two temperatures read in tenths are the same within it.
constexpr float VALUE_TENTH_TOLERANCE = 0.05F;

/// One callable from a lambda per source kind, for std::visit: a kind added to ReadingSource without a lambda here
/// fails to compile instead of falling through to "no value".
template<class... Fs> struct Overloaded : Fs... {
  using Fs::operator()...;
};

/// The registers of the two runs of a towel dryer, which the minutes left of "the active run" needs polled.
constexpr DeviceRegister RUN_REMAINING_REGISTERS[] = {DeviceRegister::BOOST_REMAINING,
                                                      DeviceRegister::DRYING_REMAINING};

/// The register a water heater's heating flags are bytes of, which whether it heats and whether its heat pump runs
/// need polled.
constexpr DeviceRegister DHW_HEATING_REGISTERS[] = {DeviceRegister::DHW_HEATING};

/// The second byte of a towel dryer's boost or drying duration register: the maximum the dryer reports with the
/// duration, one byte. A write sends it back after the new duration.
constexpr RegisterPart DURATION_LIMIT_PART{
    .first = 1, .length = 1, .codec = ValueCodec::BOUNDED_BYTE, .max_value = VALUE_BYTE_MAX};

/// The three values of a towel dryer's room sensors, slices of DeviceRegister::ROOM_SENSORS. A 16-bit word has no
/// bound of its own, so the light level reads up to the word's top.
constexpr RegisterPart ROOM_LIGHT_PART{
    .first = HEATING_ROOM_SENSORS_LIGHT_INDEX, .length = 2, .codec = ValueCodec::BOUNDED_U16, .max_value = UINT16_MAX};
constexpr RegisterPart ROOM_HUMIDITY_PART{
    .first = HEATING_ROOM_SENSORS_HUMIDITY_INDEX, .length = 2, .codec = ValueCodec::TENTHS_U16};
constexpr RegisterPart ROOM_TEMPERATURE_PART{
    .first = HEATING_ROOM_SENSORS_TEMPERATURE_INDEX, .length = 2, .codec = ValueCodec::TENTHS_S16_LE};

/// The two operating-hours counts of an Atlantic Calypso, slices of DeviceRegister::DHW_OPERATING_HOURS:
/// whole hours as 16-bit big-endian words, the heat pump's first and the element's second.
constexpr RegisterPart HEAT_PUMP_HOURS_PART{.first = 0, .length = 2, .codec = ValueCodec::U16_BE};
constexpr RegisterPart ELECTRIC_BACKUP_HOURS_PART{.first = 2, .length = 2, .codec = ValueCodec::U16_BE};

/// The code of a Thermor Malicio's fault, the second byte of DeviceRegister::DHW_FAULT: 255 while it reports none.
constexpr RegisterPart FAULT_CODE_PART{.first = 1, .length = 1, .codec = ValueCodec::BOUNDED_BYTE, .max_value = 255};

/// The two ends of an electric storage water heater's manual shower count, slices of DeviceRegister::DHW_SHOWER_RANGE.
constexpr RegisterPart SHOWERS_LOWEST_PART{.first = 0, .length = 2, .codec = ValueCodec::U16_BE};
constexpr RegisterPart SHOWERS_HIGHEST_PART{.first = 2, .length = 2, .codec = ValueCodec::U16_BE};

/// Low byte of a 16-bit main parameter.
constexpr uint16_t STATUS_VALUE_LOW_BYTE_MASK = 0xFF;

/// A two-bit field of a functional parameter (a water heater's FP16 holds 0 keep, 1 on and 2 off in each).
constexpr uint16_t STATUS_FIELD_MASK = 0x3;
/// The field value that reads "on" in a water heater's operating-mode word (ADR 0081).
constexpr uint8_t STATUS_FIELD_ON = 1;

std::optional<float> remaining_time_of_active_run(const IoDevice &dev);
std::optional<float> battery_low_of(const IoDevice &dev);
std::optional<float> dhw_heating_of(const IoDevice &dev);
std::optional<float> dhw_heat_pump_of(const IoDevice &dev);
const char *battery_state_value_name(uint8_t value);
const char *boiler_heating_mode_name(uint8_t value);
std::optional<uint8_t> boiler_heating_mode_code(std::string_view name);
const char *boiler_heating_period_name(uint8_t value);
const char *boiler_hot_water_mode_name(uint8_t value);
std::optional<uint8_t> boiler_hot_water_mode_code(std::string_view name);

/// The readings a boiler's heating-mode write changes: the period it heats in, the target of that period, and the
/// override, which a change to stop and back to comfort ended on one Atlantic Naia.
constexpr DeviceReading BOILER_MODE_WRITE_CHANGES[] = {
    DeviceReading::ATLANTIC_HEATING_TARGET, DeviceReading::BOILER_HEATING_PERIOD, DeviceReading::BOILER_HEATING,
    DeviceReading::BOILER_OVERRIDE, DeviceReading::BOILER_OVERRIDE_TIME_LEFT};

/// The readings a write of a boiler zone's heating on or off changes: off is the mode stop, and on brings the mode
/// back. The override goes with the mode.
constexpr DeviceReading BOILER_HEATING_ON_OFF_WRITE_CHANGES[] = {
    DeviceReading::BOILER_HEATING_MODE, DeviceReading::ATLANTIC_HEATING_TARGET, DeviceReading::BOILER_HEATING_PERIOD,
    DeviceReading::BOILER_OVERRIDE, DeviceReading::BOILER_OVERRIDE_TIME_LEFT};

/// The readings a write of one of a boiler's hot-water targets changes: the target in force follows them.
constexpr DeviceReading BOILER_HOT_WATER_WRITE_CHANGES[] = {DeviceReading::ATLANTIC_HOT_WATER_TARGET};

/// The readings a write of a boiler's hot-water mode changes: the target in force, and hot water goes off in stop.
constexpr DeviceReading BOILER_HOT_WATER_MODE_WRITE_CHANGES[] = {DeviceReading::ATLANTIC_HOT_WATER_TARGET,
                                                                 DeviceReading::BOILER_HOT_WATER};

/// The readings a write of a boiler's hot water on or off changes: off is the mode stop, and on brings the mode back.
constexpr DeviceReading BOILER_HOT_WATER_ON_OFF_WRITE_CHANGES[] = {DeviceReading::ATLANTIC_HOT_WATER_TARGET,
                                                                   DeviceReading::BOILER_HOT_WATER_MODE};

/// The readings a write of a zone's saved comfort or eco target, or of a boiler's override target, changes: the target
/// in force follows the one that applies.
constexpr DeviceReading HEATING_TARGET_WRITE_CHANGES[] = {DeviceReading::ATLANTIC_HEATING_TARGET};

/// The readings a start or end of a boiler's override changes: the target in force and the period.
constexpr DeviceReading BOILER_OVERRIDE_WRITE_CHANGES[] = {DeviceReading::ATLANTIC_HEATING_TARGET,
                                                           DeviceReading::BOILER_HEATING_PERIOD,
                                                           DeviceReading::BOILER_OVERRIDE_TIME_LEFT};

/// The length of a boiler's override that the user set.
std::optional<float> boiler_override_duration(const IoDevice &dev) {
  return run_length_setting(dev, DeviceReading::BOILER_OVERRIDE_DURATION);
}

/// The readings a water heater's mode write changes (ValueWrite::changes): the heater chooses its own target in
/// automatic mode and holds its manual one otherwise, so the target is read right after the mode is written.
constexpr DeviceReading MODE_WRITE_CHANGES[] = {DeviceReading::HOT_WATER_TARGET};

/// The reading table: one row per value the hub keeps of a device, and the one place that says when a device's poll
/// reads it (`poll`, ReadingPoll) and for which devices (`feature`, else the heating profile: heating_profile_reads()).
/// The rows are in read order: within a policy the poll reads them top to bottom, so the order below is the order of
/// the registers on the wire. The first rows are the ones an entity of the YAML asks for (WHEN_ASKED), each with the
/// capability it needs, in the order of the registers' enumeration (DeviceRegister); then the registers every poll
/// reads, the ones that may miss, and the one read once; the last rows are not polled for their own sake. A towel
/// dryer's minutes left of a run are read only while that run is on (HeatingReadCondition), so an idle dryer costs no
/// read for them; the minutes left of whichever run is active are derived from the two registers, which are rows of
/// their own. The room temperature leads the registers every poll reads: it is the value a user looks at, so a poll
/// that dies half-way still delivered it. The water heater's rows (capability WATER_HEATER) follow the heater's of
/// the same policy, in the order its poll reads them; the three readings that are slices of its heating register name
/// the register once in the poll.
constexpr DeviceReadingRow DEVICE_READINGS[] = {
    {.name = "occupancy",
     .source = RegisterSource{.fn = DeviceRegister::PRESENCE},
     .reading = DeviceReading::OCCUPANCY,
     .poll = ReadingPoll::WHEN_ASKED,
     .feature = DeviceFeature::OCCUPANCY},
    {.name = "central_heating_mode",
     .source = RegisterSource{.fn = DeviceRegister::CENTRAL_HEATING_MODE},
     .reading = DeviceReading::CENTRAL_HEATING_MODE,
     .poll = ReadingPoll::WHEN_ASKED,
     .feature = DeviceFeature::CENTRAL_HEATING_MODE},
    {.name = "occupancy_detection",
     .source = RegisterSource{.fn = DeviceRegister::OCCUPANCY_DETECTION},
     .reading = DeviceReading::OCCUPANCY_DETECTION,
     .poll = ReadingPoll::WHEN_ASKED,
     .feature = DeviceFeature::OCCUPANCY},
    {.name = "energy_total",
     .source = RegisterSource{.fn = DeviceRegister::ENERGY_TOTAL},
     .reading = DeviceReading::ENERGY_TOTAL,
     .poll = ReadingPoll::WHEN_ASKED,
     .feature = DeviceFeature::ENERGY_METER},
    {.name = "boost_remaining",
     .source = RegisterSource{.fn = DeviceRegister::BOOST_REMAINING,
                              .only_while = HeatingReadCondition{DeviceRegister::TEMPORARY_STATE,
                                                                 static_cast<uint8_t>(HeatingTemporaryState::BOOST)}},
     .reading = DeviceReading::BOOST_REMAINING,
     .poll = ReadingPoll::WHEN_ASKED,
     .feature = DeviceFeature::RUN_TIMERS},
    // Shown from the register of the current or last run's duration; written to the register that counts the run
    // down (experimental, issue #202), bounded by the maximum the dryer reported with the duration.
    {.name = "boost_duration",
     .source = RegisterSource{.fn = DeviceRegister::BOOST_DURATION},
     .reading = DeviceReading::BOOST_DURATION,
     .poll = ReadingPoll::WHEN_ASKED,
     .feature = DeviceFeature::RUN_TIMERS,
     .write = ValueWrite{.target = RegisterWrite{.fn = DeviceRegister::BOOST_REMAINING,
                                                 .limit = DeviceReading::BOOST_DURATION_LIMIT}}},
    {.name = "boost_duration_limit",
     .source = RegisterSource{.fn = DeviceRegister::BOOST_DURATION, .part = DURATION_LIMIT_PART},
     .reading = DeviceReading::BOOST_DURATION_LIMIT,
     .poll = ReadingPoll::WHEN_ASKED,
     .feature = DeviceFeature::RUN_TIMERS},
    {.name = "drying_remaining",
     .source = RegisterSource{.fn = DeviceRegister::DRYING_REMAINING,
                              .only_while = HeatingReadCondition{DeviceRegister::TEMPORARY_STATE,
                                                                 static_cast<uint8_t>(HeatingTemporaryState::DRYING)}},
     .reading = DeviceReading::DRYING_REMAINING,
     .poll = ReadingPoll::WHEN_ASKED,
     .feature = DeviceFeature::RUN_TIMERS},
    {.name = "drying_duration",
     .source = RegisterSource{.fn = DeviceRegister::DRYING_DURATION},
     .reading = DeviceReading::DRYING_DURATION,
     .poll = ReadingPoll::WHEN_ASKED,
     .feature = DeviceFeature::RUN_TIMERS,
     .write = ValueWrite{.target = RegisterWrite{.fn = DeviceRegister::DRYING_REMAINING,
                                                 .limit = DeviceReading::DRYING_DURATION_LIMIT}}},
    {.name = "drying_duration_limit",
     .source = RegisterSource{.fn = DeviceRegister::DRYING_DURATION, .part = DURATION_LIMIT_PART},
     .reading = DeviceReading::DRYING_DURATION_LIMIT,
     .poll = ReadingPoll::WHEN_ASKED,
     .feature = DeviceFeature::RUN_TIMERS},
    // A towel dryer's presence sensor (the first byte of its register, 0 or 1).
    {.name = "room_occupancy",
     .source = RegisterSource{.fn = DeviceRegister::ROOM_OCCUPANCY},
     .reading = DeviceReading::ROOM_OCCUPANCY,
     .poll = ReadingPoll::WHEN_ASKED,
     .feature = DeviceFeature::ROOM_OCCUPANCY},
    // The extra readings of an Atlantic Calypso heat pump (a water heater's rows, in the order of their registers
    // among the others asked for): read only where an entity of the YAML declares them, as a heater of a kind that
    // has the capability may still lack the register, and nobody pays airtime for a sensor that is not declared. The
    // tank's top (a Split V2, issue #308), the inlet air and the evaporator as temperatures, the heat pump's and the
    // element's operating hours as the two 16-bit counts of one register.
    {.name = "hot_water_top_temperature",
     .source = RegisterSource{.fn = DeviceRegister::DHW_TOP_TEMPERATURE},
     .reading = DeviceReading::HOT_WATER_TOP_TEMPERATURE,
     .poll = ReadingPoll::WHEN_ASKED,
     .feature = DeviceFeature::HOT_WATER_TOP_PROBE},
    {.name = "hot_water_air_temperature",
     .source = RegisterSource{.fn = DeviceRegister::DHW_AIR_TEMPERATURE},
     .reading = DeviceReading::HOT_WATER_AIR_TEMPERATURE,
     .poll = ReadingPoll::WHEN_ASKED,
     .feature = DeviceFeature::HOT_WATER_HOURS_AND_AIR},
    {.name = "hot_water_evaporator_temperature",
     .source = RegisterSource{.fn = DeviceRegister::DHW_EVAPORATOR_TEMPERATURE},
     .reading = DeviceReading::HOT_WATER_EVAPORATOR_TEMPERATURE,
     .poll = ReadingPoll::WHEN_ASKED,
     .feature = DeviceFeature::HOT_WATER_EVAPORATOR_PROBE},
    {.name = "hot_water_heat_pump_hours",
     .source = RegisterSource{.fn = DeviceRegister::DHW_OPERATING_HOURS, .part = HEAT_PUMP_HOURS_PART},
     .reading = DeviceReading::HOT_WATER_HEAT_PUMP_HOURS,
     .poll = ReadingPoll::WHEN_ASKED,
     .feature = DeviceFeature::HOT_WATER_HOURS_AND_AIR},
    {.name = "hot_water_electric_backup_hours",
     .source = RegisterSource{.fn = DeviceRegister::DHW_OPERATING_HOURS, .part = ELECTRIC_BACKUP_HOURS_PART},
     .reading = DeviceReading::HOT_WATER_ELECTRIC_BACKUP_HOURS,
     .poll = ReadingPoll::WHEN_ASKED,
     .feature = DeviceFeature::HOT_WATER_HOURS_AND_AIR},
    // A heat-pump water heater's operating range (issue #198, ADR 0168): written by name, and only after the heater
    // has answered a value, so a heater without the register is never written.
    {.name = "hot_water_operating_range",
     .source = RegisterSource{.fn = DeviceRegister::DHW_OPERATING_RANGE},
     .reading = DeviceReading::HOT_WATER_OPERATING_RANGE,
     .poll = ReadingPoll::WHEN_ASKED,
     .feature = DeviceFeature::HOT_WATER_HEATING_PROGRAM,
     .value_name = dhw_operating_range_name,
     .value_for_name = dhw_operating_range_code,
     .write = ValueWrite{.target = RegisterWrite{.fn = DeviceRegister::DHW_OPERATING_RANGE}, .after_read = true}},
    // A Thermor Malicio's readings (corpus `thermor_malicio_exchange_bridge_register_reads`), named from the states
    // its vendor's cloud showed when its bridge read them; a Sauter Guelma has not been seen to answer them.
    {.name = "hot_water_volume",
     .source = RegisterSource{.fn = DeviceRegister::DHW_HOT_WATER_VOLUME},
     .reading = DeviceReading::HOT_WATER_VOLUME,
     .poll = ReadingPoll::WHEN_ASKED,
     .feature = DeviceFeature::HOT_WATER_REGISTERS_GUELMA},
    {.name = "hot_water_fault_code",
     .source = RegisterSource{.fn = DeviceRegister::DHW_FAULT, .part = FAULT_CODE_PART},
     .reading = DeviceReading::HOT_WATER_FAULT_CODE,
     .poll = ReadingPoll::WHEN_ASKED,
     .feature = DeviceFeature::HOT_WATER_REGISTERS_GUELMA},
    {.name = "hot_water_second_temperature",
     .source = RegisterSource{.fn = DeviceRegister::DHW_SECOND_TEMPERATURE},
     .reading = DeviceReading::HOT_WATER_SECOND_TEMPERATURE,
     .poll = ReadingPoll::WHEN_ASKED,
     .feature = DeviceFeature::HOT_WATER_REGISTERS_GUELMA},
    // The setting is shown as read: 1 on the one heater seen (corpus `thermor_malicio_exchange_bridge_register_reads`).
    {.name = "hot_water_anti_legionella",
     .source = RegisterSource{.fn = DeviceRegister::DHW_ANTI_LEGIONELLA},
     .reading = DeviceReading::HOT_WATER_ANTI_LEGIONELLA,
     .poll = ReadingPoll::WHEN_ASKED,
     .feature = DeviceFeature::HOT_WATER_REGISTERS_GUELMA},
    // A heat-pump water heater keeps the cycles a month in the same register (issues #308 and #313), and its tank size
    // in one of its own.
    {.name = "hot_water_anti_legionella_calypso",
     .source = RegisterSource{.fn = DeviceRegister::DHW_ANTI_LEGIONELLA},
     .reading = DeviceReading::HOT_WATER_ANTI_LEGIONELLA,
     .poll = ReadingPoll::WHEN_ASKED,
     .feature = DeviceFeature::HOT_WATER_REGISTERS_CALYPSO},
    {.name = "hot_water_tank_size",
     .source = RegisterSource{.fn = DeviceRegister::DHW_TANK_SIZE},
     .reading = DeviceReading::HOT_WATER_TANK_SIZE,
     .poll = ReadingPoll::WHEN_ASKED,
     .feature = DeviceFeature::HOT_WATER_REGISTERS_CALYPSO},
    // A towel dryer's room sensors (issues #263 and #285): three slices of one register, so one read feeds them
    // all. A dryer without the sensors answers a pattern that the register refuses as a whole.
    {.name = "room_humidity",
     .source = RegisterSource{.fn = DeviceRegister::ROOM_SENSORS, .part = ROOM_HUMIDITY_PART},
     .reading = DeviceReading::ROOM_HUMIDITY,
     .poll = ReadingPoll::WHEN_ASKED,
     .feature = DeviceFeature::ROOM_SENSORS},
    {.name = "room_sensor_temperature",
     .source = RegisterSource{.fn = DeviceRegister::ROOM_SENSORS, .part = ROOM_TEMPERATURE_PART},
     .reading = DeviceReading::ROOM_SENSOR_TEMPERATURE,
     .poll = ReadingPoll::WHEN_ASKED,
     .feature = DeviceFeature::ROOM_SENSORS},
    {.name = "room_light_level",
     .source = RegisterSource{.fn = DeviceRegister::ROOM_SENSORS, .part = ROOM_LIGHT_PART},
     .reading = DeviceReading::ROOM_LIGHT_LEVEL,
     .poll = ReadingPoll::WHEN_ASKED,
     .feature = DeviceFeature::ROOM_SENSORS},
    // A towel dryer's weather display (issue #285): the icon and the forecast minimum and maximum. Each is written on
    // its own through its row and read back as the dryer holds it; the icon is named, a code of either half of a pair
    // reads as the pair's name.
    {.name = "weather_condition",
     .source = RegisterSource{.fn = DeviceRegister::WEATHER_CONDITION},
     .reading = DeviceReading::WEATHER_CONDITION,
     .poll = ReadingPoll::WHEN_ASKED,
     .feature = DeviceFeature::WEATHER_DISPLAY,
     .value_name = weather_condition_name,
     .value_for_name = weather_condition_code,
     .write = ValueWrite{.target = RegisterWrite{.fn = DeviceRegister::WEATHER_CONDITION}}},
    {.name = "weather_min_temperature",
     .source = RegisterSource{.fn = DeviceRegister::WEATHER_MIN_TEMPERATURE},
     .reading = DeviceReading::WEATHER_MIN_TEMPERATURE,
     .poll = ReadingPoll::WHEN_ASKED,
     .feature = DeviceFeature::WEATHER_DISPLAY,
     .write = ValueWrite{.target = RegisterWrite{.fn = DeviceRegister::WEATHER_MIN_TEMPERATURE}}},
    {.name = "weather_max_temperature",
     .source = RegisterSource{.fn = DeviceRegister::WEATHER_MAX_TEMPERATURE},
     .reading = DeviceReading::WEATHER_MAX_TEMPERATURE,
     .poll = ReadingPoll::WHEN_ASKED,
     .feature = DeviceFeature::WEATHER_DISPLAY,
     .write = ValueWrite{.target = RegisterWrite{.fn = DeviceRegister::WEATHER_MAX_TEMPERATURE}}},
    {.name = "remaining_time",
     .source = DerivedSource{.value = remaining_time_of_active_run, .polls = RUN_REMAINING_REGISTERS},
     .reading = DeviceReading::REMAINING_TIME,
     .poll = ReadingPoll::WHEN_ASKED,
     .feature = DeviceFeature::RUN_TIMERS},
    {.name = "room_temperature",
     .source = RegisterSource{.fn = DeviceRegister::ROOM_TEMPERATURE},
     .reading = DeviceReading::ROOM_TEMPERATURE,
     .poll = ReadingPoll::EVERY_POLL,
     .card = CardUse::CURRENT_TEMPERATURE},
    {.name = "setpoint",
     .source = RegisterSource{.fn = DeviceRegister::COMFORT_SETPOINT},
     .reading = DeviceReading::SETPOINT,
     .poll = ReadingPoll::EVERY_POLL,
     .card = CardUse::TARGET_TEMPERATURE},
    {.name = "mode",
     .source = RegisterSource{.fn = DeviceRegister::OPERATING_MODE},
     .reading = DeviceReading::MODE,
     .poll = ReadingPoll::EVERY_POLL},
    {.name = "regulator_state",
     .source = RegisterSource{.fn = DeviceRegister::REGULATOR_STATE},
     .reading = DeviceReading::REGULATOR_STATE,
     .poll = ReadingPoll::EVERY_POLL},
    {.name = "window_open",
     .source = RegisterSource{.fn = DeviceRegister::WINDOW_OPEN},
     .reading = DeviceReading::WINDOW_OPEN,
     .poll = ReadingPoll::EVERY_POLL,
     .feature = DeviceFeature::WINDOW_COMPANIONS},
    {.name = "towel_mode",
     .source = RegisterSource{.fn = DeviceRegister::TOWEL_MODE},
     .reading = DeviceReading::TOWEL_MODE,
     .poll = ReadingPoll::EVERY_POLL},
    {.name = "temporary_state",
     .source = RegisterSource{.fn = DeviceRegister::TEMPORARY_STATE},
     .reading = DeviceReading::TEMPORARY_STATE,
     .poll = ReadingPoll::EVERY_POLL},
    {.name = "working_rate",
     .source = RegisterSource{.fn = DeviceRegister::WORKING_RATE},
     .reading = DeviceReading::WORKING_RATE,
     .poll = ReadingPoll::EVERY_POLL},
    // The heater's own controller changes the detection setting (a change from the vendor app), and a night light is
    // a part a model may lack: a miss costs a read, not the poll.
    {.name = "open_window_detection",
     .source = RegisterSource{.fn = DeviceRegister::OPEN_WINDOW_DETECTION},
     .reading = DeviceReading::OPEN_WINDOW_DETECTION,
     .poll = ReadingPoll::EVERY_POLL_MAY_MISS,
     .feature = DeviceFeature::WINDOW_COMPANIONS},
    {.name = "night_light",
     .source = RegisterSource{.fn = DeviceRegister::NIGHT_LIGHT},
     .reading = DeviceReading::NIGHT_LIGHT,
     .poll = ReadingPoll::EVERY_POLL_MAY_MISS,
     .feature = DeviceFeature::NIGHT_LIGHT},
    {.name = "night_light_brightness",
     .source = RegisterSource{.fn = DeviceRegister::NIGHT_LIGHT_BRIGHTNESS},
     .reading = DeviceReading::NIGHT_LIGHT_BRIGHTNESS,
     .poll = ReadingPoll::EVERY_POLL_MAY_MISS,
     .feature = DeviceFeature::NIGHT_LIGHT},
    {.name = "max_setpoint",
     .source = RegisterSource{.fn = DeviceRegister::MAX_SETPOINT},
     .reading = DeviceReading::MAX_SETPOINT,
     .poll = ReadingPoll::ONCE_AFTER_BOOT,
     .card = CardUse::TARGET_TEMPERATURE},
    // The temperatures in force are read by the programme rule (only while the programme runs), and the derogated
    // setpoint by a write's read-back.
    {.name = "towel_temperature_in_force",
     .source = RegisterSource{.fn = DeviceRegister::TOWEL_TEMPERATURE_IN_FORCE},
     .reading = DeviceReading::TOWEL_TEMPERATURE_IN_FORCE,
     .poll = ReadingPoll::NOT_POLLED},
    {.name = "temperature_in_force",
     .source = RegisterSource{.fn = DeviceRegister::TEMPERATURE_IN_FORCE},
     .reading = DeviceReading::TEMPERATURE_IN_FORCE,
     .poll = ReadingPoll::NOT_POLLED},
    {.name = "derogated_setpoint",
     .source = RegisterSource{.fn = DeviceRegister::DEROGATED_SETPOINT},
     .reading = DeviceReading::DEROGATED_SETPOINT,
     .poll = ReadingPoll::NOT_POLLED},
    // The status read answers these two.
    {.name = "heating_level",
     .source = StatusMainParameterSource{.form = StatusValueForm::LEVEL},
     .reading = DeviceReading::HEATING_LEVEL,
     .poll = ReadingPoll::NOT_POLLED,
     .feature = DeviceFeature::REPORTS_HEATING_LEVEL,
     .value_name = heating_level_name},
    {.name = "status_setpoint",
     .source = StatusMainParameterSource{.form = StatusValueForm::TEMPERATURE},
     .reading = DeviceReading::STATUS_SETPOINT,
     .poll = ReadingPoll::NOT_POLLED},
    // The same encoding over the same range, read from the other field of the reply: no clamp to a target's limits.
    {.name = "status_room_temperature",
     .source = StatusMainParameterSource{.form = StatusValueForm::TEMPERATURE},
     .reading = DeviceReading::STATUS_ROOM_TEMPERATURE,
     .poll = ReadingPoll::NOT_POLLED},
    // A water heater (issue #198): its registers in the order the poll reads them, then the readings its status read
    // answers. The heating readings are bytes of one register, in one of two layouts. With the heat pump bytes
    // (DeviceFeature::HOT_WATER_REPORTS_HEAT_PUMP), as on the Calypso Connecté, byte 0 is on while the heater heats at
    // all, byte 2 while the element runs (during a boost only) and bytes 3 and 4 while the heat pump runs (always set
    // together). With the heat pump in byte 0 (DeviceFeature::HOT_WATER_HEAT_PUMP_FIRST_BYTE), as on the Calypso
    // Split V2, byte 2 is the element too and the bytes 3 and 4 stay clear (issue #308). Whether the heater heats and
    // whether its heat pump runs are worked out from the bytes in the layout the device has.
    {.name = "hot_water_temperature",
     .source = RegisterSource{.fn = DeviceRegister::DHW_WATER_TEMPERATURE},
     .reading = DeviceReading::HOT_WATER_TEMPERATURE,
     .poll = ReadingPoll::EVERY_POLL,
     .feature = DeviceFeature::HOT_WATER_REGISTERS_CALYPSO},
    {.name = "hot_water_mode",
     .source = RegisterSource{.fn = DeviceRegister::DHW_MODE},
     .reading = DeviceReading::HOT_WATER_MODE,
     .poll = ReadingPoll::EVERY_POLL,
     .feature = DeviceFeature::HOT_WATER_REGISTERS_CALYPSO,
     .value_name = dhw_mode_name,
     .write = ValueWrite{.target = RegisterWrite{DeviceRegister::DHW_MODE}, .changes = MODE_WRITE_CHANGES}},
    // The target is the main parameter of the status reply, over the range of the heater's model: the row a device's
    // capability selects holds it, and the write encodes over the same range. This row is the Atlantic Calypso's.
    {.name = "hot_water_target",
     .source = StatusMainParameterSource{.form = StatusValueForm::TEMPERATURE,
                                         .range = ValueRange{DHW_TARGET_MIN_C, DHW_TARGET_MAX_C}},
     .reading = DeviceReading::HOT_WATER_TARGET,
     .poll = ReadingPoll::NOT_POLLED,
     .feature = DeviceFeature::HOT_WATER_TARGET_20_62,
     .write = ValueWrite{MainParameterWrite{}}},
    // The Atlantic Explorer V4's target: the same main parameter over 20..70 C, in whole degrees, as it answers a
    // target it has to round with result code 10.
    {.name = "hot_water_target_20_70",
     .source = StatusMainParameterSource{.form = StatusValueForm::TEMPERATURE,
                                         .range = ValueRange{DHW_TARGET_MIN_C, DHW_EXPLORER_V4_TARGET_MAX_C}},
     .reading = DeviceReading::HOT_WATER_TARGET,
     .poll = ReadingPoll::NOT_POLLED,
     .feature = DeviceFeature::HOT_WATER_TARGET_20_70,
     .write =
         ValueWrite{.target = MainParameterWrite{},
                    .rounding = ValueRounding{.policy = RoundingPolicy::EXACT, .step = DHW_EXPLORER_V4_TARGET_STEP_C}}},
    // The Atlantic Calypso Split V2's target: the main parameter is one of three values (50, 52 and 55 C) that fit no
    // scale, and the heater pulls a written value to the nearest of them, so a target between two is rounded to the
    // nearest step here too. Any other main parameter is no target. In automatic mode it heats to a fixed 55 C.
    {.name = "hot_water_target_status_steps",
     .source =
         StatusMainParameterSource{.form = StatusValueForm::TEMPERATURE,
                                   .range = ValueRange{DHW_CALYPSO_SPLIT_TARGET_MIN_C, DHW_CALYPSO_SPLIT_TARGET_MAX_C},
                                   .knots = DHW_CALYPSO_SPLIT_TARGET_KNOTS,
                                   .automatic_target = DHW_CALYPSO_SPLIT_AUTOMATIC_TARGET_C},
     .reading = DeviceReading::HOT_WATER_TARGET,
     .poll = ReadingPoll::NOT_POLLED,
     .feature = DeviceFeature::HOT_WATER_TARGET_STATUS_STEPS,
     .write = ValueWrite{.target = MainParameterWrite{}, .rounding = ValueRounding{.policy = RoundingPolicy::NEAREST}}},
    {.name = "hot_water_heating_first_byte",
     .source = RegisterSource{.fn = DeviceRegister::DHW_HEATING,
                              .part = RegisterPart{.first = 0, .length = 1, .codec = ValueCodec::ANY_NONZERO}},
     .reading = DeviceReading::HOT_WATER_HEATING_FIRST_BYTE,
     .poll = ReadingPoll::EVERY_POLL,
     .feature = DeviceFeature::HOT_WATER_REGISTERS_CALYPSO},
    {.name = "hot_water_electric_backup",
     .source = RegisterSource{.fn = DeviceRegister::DHW_HEATING,
                              .part = RegisterPart{.first = 2, .length = 1, .codec = ValueCodec::ANY_NONZERO}},
     .reading = DeviceReading::HOT_WATER_ELECTRIC_BACKUP,
     .poll = ReadingPoll::EVERY_POLL,
     .feature = DeviceFeature::HOT_WATER_REGISTERS_CALYPSO},
    {.name = "hot_water_heat_pump_bytes",
     .source = RegisterSource{.fn = DeviceRegister::DHW_HEATING,
                              .part = RegisterPart{.first = 3, .length = 2, .codec = ValueCodec::ANY_NONZERO}},
     .reading = DeviceReading::HOT_WATER_HEAT_PUMP_BYTES,
     .poll = ReadingPoll::EVERY_POLL,
     .feature = DeviceFeature::HOT_WATER_REPORTS_HEAT_PUMP},
    {.name = "hot_water_heating",
     .source = DerivedSource{.value = dhw_heating_of, .polls = DHW_HEATING_REGISTERS, .codec = ValueCodec::BINARY},
     .reading = DeviceReading::HOT_WATER_HEATING,
     .poll = ReadingPoll::EVERY_POLL,
     .feature = DeviceFeature::HOT_WATER_REGISTERS_CALYPSO},
    {.name = "hot_water_heat_pump",
     .source = DerivedSource{.value = dhw_heat_pump_of, .polls = DHW_HEATING_REGISTERS, .codec = ValueCodec::BINARY},
     .reading = DeviceReading::HOT_WATER_HEAT_PUMP,
     .poll = ReadingPoll::EVERY_POLL,
     .feature = DeviceFeature::HOT_WATER_REGISTERS_CALYPSO},
    {.name = "hot_water_boost_duration",
     .source = RegisterSource{.fn = DeviceRegister::DHW_BOOST_DURATION},
     .reading = DeviceReading::HOT_WATER_BOOST_DURATION,
     .poll = ReadingPoll::EVERY_POLL,
     .feature = DeviceFeature::HOT_WATER_REGISTERS_CALYPSO},
    {.name = "hot_water_away_duration",
     .source = RegisterSource{.fn = DeviceRegister::DHW_AWAY_DURATION},
     .reading = DeviceReading::HOT_WATER_AWAY_DURATION,
     .poll = ReadingPoll::EVERY_POLL,
     .feature = DeviceFeature::HOT_WATER_REGISTERS_CALYPSO},
    {.name = "hot_water_energy",
     .source = RegisterSource{.fn = DeviceRegister::DHW_ENERGY},
     .reading = DeviceReading::HOT_WATER_ENERGY,
     .poll = ReadingPoll::EVERY_POLL,
     .feature = DeviceFeature::HOT_WATER_REGISTERS_CALYPSO},
    {.name = "hot_water_brand",
     .source = RegisterSource{.fn = DeviceRegister::DHW_BRAND},
     .reading = DeviceReading::HOT_WATER_BRAND,
     .poll = ReadingPoll::ONCE_AFTER_BOOT,
     .feature = DeviceFeature::HOT_WATER_REGISTERS_CALYPSO},
    {.name = "hot_water_capabilities",
     .source = StatusFunctionalParameterSource{.fp = DHW_FP_CAPABILITIES, .form = StatusParameterForm::WORD},
     .reading = DeviceReading::HOT_WATER_CAPABILITIES,
     .poll = ReadingPoll::NOT_POLLED,
     .feature = DeviceFeature::HOT_WATER_OPERATING_MODE_WORD},
    // Boost and away are two fields of the operating-mode word, FP16, on the Atlantic Calypso: one EXECUTE sets the
    // whole word (the off word ends both), FP15 says which the heater supports, and the duration register is written
    // first (ADR 0081, ADR 0110). The words and durations are the heater's row data.
    {.name = "hot_water_boost",
     .source = StatusFunctionalParameterSource{.fp = DHW_FP_OPERATING_MODE,
                                               .form = StatusParameterForm::FIELD_EQUALS,
                                               .shift = DHW_FP16_BOOST_SHIFT,
                                               .equals = STATUS_FIELD_ON},
     .reading = DeviceReading::HOT_WATER_BOOST,
     .poll = ReadingPoll::NOT_POLLED,
     .feature = DeviceFeature::HOT_WATER_BOOST_FP16,
     .write = ValueWrite{.target = FunctionalParameterWrite{.fp = DHW_FP_OPERATING_MODE,
                                                            .on_word = DHW_OPERATING_MODE_BOOST_ON,
                                                            .off_word = DHW_OPERATING_MODE_OFF},
                         .guard = WriteGuard{.reading = DeviceReading::HOT_WATER_CAPABILITIES,
                                             .test = WriteGuardTest::HAS_BIT,
                                             .value = DHW_CAPABILITY_BOOST},
                         .before = FixedRegisterWrite{.fn = DeviceRegister::DHW_BOOST_DURATION,
                                                      .value = DHW_BOOST_START_DURATION}}},
    // The Atlantic Explorer V4 takes the Calypso's words, but its boost field reads 2 during a boost (4A00) and 1 at
    // rest (4900).
    {.name = "hot_water_boost_fp16_inverted",
     .source = StatusFunctionalParameterSource{.fp = DHW_FP_OPERATING_MODE,
                                               .form = StatusParameterForm::FIELD_EQUALS,
                                               .shift = DHW_FP16_BOOST_SHIFT,
                                               .equals = DHW_EXPLORER_V4_BOOST_FIELD},
     .reading = DeviceReading::HOT_WATER_BOOST,
     .poll = ReadingPoll::NOT_POLLED,
     .feature = DeviceFeature::HOT_WATER_BOOST_FP16_INVERTED,
     .write = ValueWrite{.target = FunctionalParameterWrite{.fp = DHW_FP_OPERATING_MODE,
                                                            .on_word = DHW_OPERATING_MODE_BOOST_ON,
                                                            .off_word = DHW_OPERATING_MODE_OFF},
                         .guard = WriteGuard{.reading = DeviceReading::HOT_WATER_CAPABILITIES,
                                             .test = WriteGuardTest::HAS_BIT,
                                             .value = DHW_CAPABILITY_BOOST},
                         .before = FixedRegisterWrite{.fn = DeviceRegister::DHW_BOOST_DURATION,
                                                      .value = DHW_BOOST_START_DURATION}}},
    {.name = "hot_water_away",
     .source = StatusFunctionalParameterSource{.fp = DHW_FP_OPERATING_MODE,
                                               .form = StatusParameterForm::FIELD_EQUALS,
                                               .shift = DHW_FP16_AWAY_SHIFT,
                                               .equals = STATUS_FIELD_ON},
     .reading = DeviceReading::HOT_WATER_AWAY,
     .poll = ReadingPoll::NOT_POLLED,
     .feature = DeviceFeature::HOT_WATER_AWAY_FP16,
     .write = ValueWrite{.target = FunctionalParameterWrite{.fp = DHW_FP_OPERATING_MODE,
                                                            .on_word = DHW_OPERATING_MODE_AWAY_ON,
                                                            .off_word = DHW_OPERATING_MODE_OFF},
                         .guard = WriteGuard{.reading = DeviceReading::HOT_WATER_CAPABILITIES,
                                             .test = WriteGuardTest::HAS_BIT,
                                             .value = DHW_CAPABILITY_AWAY},
                         .before = FixedRegisterWrite{.fn = DeviceRegister::DHW_AWAY_DURATION,
                                                      .value = DHW_AWAY_UNTIL_TURNED_OFF}}},
    // The Atlantic Explorer V4 takes the Calypso's words, but keeps FP16 at 4900 while away: its main parameter, 0000
    // then, is the only sign.
    {.name = "hot_water_away_main_parameter",
     .source =
         StatusMainParameterSource{.form = StatusValueForm::EQUALS, .equals = DHW_EXPLORER_V4_AWAY_MAIN_PARAMETER},
     .reading = DeviceReading::HOT_WATER_AWAY,
     .poll = ReadingPoll::NOT_POLLED,
     .feature = DeviceFeature::HOT_WATER_AWAY_MAIN_PARAMETER,
     .write = ValueWrite{.target = FunctionalParameterWrite{.fp = DHW_FP_OPERATING_MODE,
                                                            .on_word = DHW_OPERATING_MODE_AWAY_ON,
                                                            .off_word = DHW_OPERATING_MODE_OFF},
                         .guard = WriteGuard{.reading = DeviceReading::HOT_WATER_CAPABILITIES,
                                             .test = WriteGuardTest::HAS_BIT,
                                             .value = DHW_CAPABILITY_AWAY},
                         .before = FixedRegisterWrite{.fn = DeviceRegister::DHW_AWAY_DURATION,
                                                      .value = DHW_AWAY_UNTIL_TURNED_OFF}}},
    // A Sauter Guelma connecte, an electric storage water heater (issue #247): its status reply carries nothing,
    // so every row is a register and its poll sends no status read (ADR 0110). It shares the Calypso's water
    // temperature, mode and energy registers, under rows of its own. Its mode register holds 0 in automatic mode and 2
    // in manual mode, where only the element heats; it has no mode 1.
    {.name = "hot_water_temperature_guelma",
     .source = RegisterSource{.fn = DeviceRegister::DHW_WATER_TEMPERATURE},
     .reading = DeviceReading::HOT_WATER_TEMPERATURE,
     .poll = ReadingPoll::EVERY_POLL,
     .feature = DeviceFeature::HOT_WATER_REGISTERS_GUELMA},
    {.name = "hot_water_mode_guelma",
     .source = RegisterSource{.fn = DeviceRegister::DHW_MODE},
     .reading = DeviceReading::HOT_WATER_MODE,
     .poll = ReadingPoll::EVERY_POLL,
     .feature = DeviceFeature::HOT_WATER_REGISTERS_GUELMA,
     .value_name = dhw_electric_mode_name,
     .write = ValueWrite{.target = RegisterWrite{DeviceRegister::DHW_MODE}, .changes = MODE_WRITE_CHANGES}},
    // The target is read from the temperature it heats to and written as a shower count, in manual mode only: in
    // automatic mode the heater picks its own, and the count register would change the manual setting behind it. A
    // target between two steps is refused (the default EXACT rounding), never rounded.
    {.name = "hot_water_target_shower_steps",
     .source = RegisterSource{.fn = DeviceRegister::DHW_ACTIVE_TARGET},
     .reading = DeviceReading::HOT_WATER_TARGET,
     .poll = ReadingPoll::EVERY_POLL,
     .feature = DeviceFeature::HOT_WATER_TARGET_SHOWER_STEPS,
     .write =
         ValueWrite{
             .target =
                 RegisterWrite{.fn = DeviceRegister::DHW_MANUAL_SHOWERS,
                               .scale_range = ReportedScaleRange{.lowest = DeviceReading::HOT_WATER_SHOWERS_LOWEST,
                                                                 .highest = DeviceReading::HOT_WATER_SHOWERS_HIGHEST}},
             .guard = WriteGuard{.reading = DeviceReading::HOT_WATER_MODE,
                                 .test = WriteGuardTest::EQUALS,
                                 .value = static_cast<uint16_t>(DhwMode::MANUAL_ECO_OFF)}}},
    // The heater's own range of that count: which of its counts the first of the three temperatures is.
    {.name = "hot_water_showers_lowest",
     .source = RegisterSource{.fn = DeviceRegister::DHW_SHOWER_RANGE, .part = SHOWERS_LOWEST_PART},
     .reading = DeviceReading::HOT_WATER_SHOWERS_LOWEST,
     .poll = ReadingPoll::ONCE_AFTER_BOOT,
     .feature = DeviceFeature::HOT_WATER_TARGET_SHOWER_STEPS},
    {.name = "hot_water_showers_highest",
     .source = RegisterSource{.fn = DeviceRegister::DHW_SHOWER_RANGE, .part = SHOWERS_HIGHEST_PART},
     .reading = DeviceReading::HOT_WATER_SHOWERS_HIGHEST,
     .poll = ReadingPoll::ONCE_AFTER_BOOT,
     .feature = DeviceFeature::HOT_WATER_TARGET_SHOWER_STEPS},
    // Boost and absence are flag registers, written and read directly. The heater refuses a boost in absence: the flag
    // reads 0 back, which the entity shows.
    {.name = "hot_water_boost_flag",
     .source = RegisterSource{.fn = DeviceRegister::DHW_BOOST_FLAG},
     .reading = DeviceReading::HOT_WATER_BOOST,
     .poll = ReadingPoll::EVERY_POLL,
     .feature = DeviceFeature::HOT_WATER_BOOST_FLAG,
     .write = ValueWrite{RegisterWrite{DeviceRegister::DHW_BOOST_FLAG}}},
    {.name = "hot_water_away_flag",
     .source = RegisterSource{.fn = DeviceRegister::DHW_AWAY_FLAG},
     .reading = DeviceReading::HOT_WATER_AWAY,
     .poll = ReadingPoll::EVERY_POLL,
     .feature = DeviceFeature::HOT_WATER_AWAY_FLAG,
     .write = ValueWrite{RegisterWrite{DeviceRegister::DHW_AWAY_FLAG}}},
    {.name = "hot_water_showers_available",
     .source = RegisterSource{.fn = DeviceRegister::DHW_SHOWERS_AVAILABLE},
     .reading = DeviceReading::HOT_WATER_SHOWERS_AVAILABLE,
     .poll = ReadingPoll::EVERY_POLL,
     .feature = DeviceFeature::HOT_WATER_REGISTERS_GUELMA},
    {.name = "hot_water_showers_target",
     .source = RegisterSource{.fn = DeviceRegister::DHW_TARGET_SHOWERS},
     .reading = DeviceReading::HOT_WATER_SHOWERS_TARGET,
     .poll = ReadingPoll::EVERY_POLL,
     .feature = DeviceFeature::HOT_WATER_REGISTERS_GUELMA},
    {.name = "hot_water_heating_power",
     .source = RegisterSource{.fn = DeviceRegister::DHW_HEATING_POWER},
     .reading = DeviceReading::HOT_WATER_HEATING_POWER,
     .poll = ReadingPoll::EVERY_POLL,
     .feature = DeviceFeature::HOT_WATER_REGISTERS_GUELMA},
    {.name = "hot_water_energy_guelma",
     .source = RegisterSource{.fn = DeviceRegister::DHW_ENERGY},
     .reading = DeviceReading::HOT_WATER_ENERGY,
     .poll = ReadingPoll::EVERY_POLL,
     .feature = DeviceFeature::HOT_WATER_REGISTERS_GUELMA},
    // A cover's readings. A YAML key of the cover declares each (the poll interval of the three read on a schedule,
    // `battery:` for the two of the status reply), so none needs a capability of the kind. The three read on a schedule
    // drop their value after repeated misses.
    {.name = "rain",
     .source = LimitationSource{.type = LimitationType::MINIMUM},
     .reading = DeviceReading::RAIN,
     .poll = ReadingPoll::NOT_POLLED,
     .stale = ReadingStale::DROP},
    {.name = "sun_level",
     .source = EventSource{.event = EVENT_LOCAL_SENSOR,
                           .data_length = LOCAL_SENSOR_EVENT_DATA_LEN,
                           .type_byte = LOCAL_SENSOR_TYPE_SUN,
                           .value_offset = LOCAL_SENSOR_VALUE_OFFSET,
                           .form = {.codec = ValueCodec::U16_BE},
                           .factor = SUN_VALUE_LUX_PER_STEP},
     .reading = DeviceReading::SUN_LEVEL,
     .poll = ReadingPoll::NOT_POLLED,
     .stale = ReadingStale::DROP},
    {.name = "battery_level",
     .source = EventSource{.event = EVENT_BATTERY_LEVEL_CHANGE,
                           .data_length = BATTERY_LEVEL_EVENT_DATA_LEN,
                           .type_byte = std::nullopt,
                           .value_offset = 0,
                           .form = {.codec = ValueCodec::BOUNDED_BYTE, .max_value = BATTERY_LEVEL_MAX_PERCENT}},
     .reading = DeviceReading::BATTERY_LEVEL,
     .poll = ReadingPoll::NOT_POLLED,
     .stale = ReadingStale::DROP},
    {.name = "battery_state",
     .source = StatusBatterySource{},
     .reading = DeviceReading::BATTERY_STATE,
     .poll = ReadingPoll::NOT_POLLED,
     .value_name = battery_state_value_name},
    {.name = "battery_low",
     .source = DerivedSource{.value = battery_low_of, .polls = {}, .codec = ValueCodec::BINARY},
     .reading = DeviceReading::BATTERY_LOW,
     .poll = ReadingPoll::NOT_POLLED},
    // An Atlantic heat pump's energy counters (issue #244): one entry of its data object each, a marker byte and a
    // big-endian count of kWh (`80 24 AC` is 9388), `81 FF FF` when the entry has no value. A counter only grows, so
    // it keeps its value through misses.
    {.name = "heat_pump_heating_energy",
     .source = DataObjectSource{.recipe = TRANSFER_RECIPE_ATLANTIC_HEAT_PUMP,
                                .offset = 0x0023,
                                .first = 0,
                                .length = 3,
                                .codec = ValueCodec::MARKED_U16_BE,
                                .max_value = 0},
     .reading = DeviceReading::HEAT_PUMP_HEATING_ENERGY,
     .poll = ReadingPoll::WHEN_ASKED,
     .feature = DeviceFeature::HEAT_PUMP_ENERGY,
     .stale = ReadingStale::KEEP},
    {.name = "heat_pump_hot_water_energy",
     .source = DataObjectSource{.recipe = TRANSFER_RECIPE_ATLANTIC_HEAT_PUMP,
                                .offset = 0x0025,
                                .first = 0,
                                .length = 3,
                                .codec = ValueCodec::MARKED_U16_BE,
                                .max_value = 0},
     .reading = DeviceReading::HEAT_PUMP_HOT_WATER_ENERGY,
     .poll = ReadingPoll::WHEN_ASKED,
     .feature = DeviceFeature::HEAT_PUMP_ENERGY,
     .stale = ReadingStale::KEEP},
    {.name = "heat_pump_total_energy",
     .source = DataObjectSource{.recipe = TRANSFER_RECIPE_ATLANTIC_HEAT_PUMP,
                                .offset = 0x0021,
                                .first = 0,
                                .length = 3,
                                .codec = ValueCodec::MARKED_U16_BE,
                                .max_value = 0},
     .reading = DeviceReading::HEAT_PUMP_TOTAL_ENERGY,
     .poll = ReadingPoll::WHEN_ASKED,
     .feature = DeviceFeature::HEAT_PUMP_ENERGY,
     .stale = ReadingStale::KEEP},
    {.name = "heat_pump_cooling_energy",
     .source = DataObjectSource{.recipe = TRANSFER_RECIPE_ATLANTIC_HEAT_PUMP,
                                .offset = 0x02D8,
                                .first = 0,
                                .length = 3,
                                .codec = ValueCodec::MARKED_U16_BE,
                                .max_value = 0},
     .reading = DeviceReading::HEAT_PUMP_COOLING_ENERGY,
     .poll = ReadingPoll::WHEN_ASKED,
     .feature = DeviceFeature::HEAT_PUMP_ENERGY,
     .stale = ReadingStale::KEEP},
    // The heat pump's outdoor temperature (issue #244): the marker byte, then signed tenths of a degree (`80 00 77` is
    // 11.9). A measurement, so it is dropped after repeated misses rather than shown stale.
    {.name = "heat_pump_outdoor_temperature",
     .source = DataObjectSource{.recipe = TRANSFER_RECIPE_ATLANTIC_HEAT_PUMP,
                                .offset = 0x019B,
                                .first = 0,
                                .length = 3,
                                .codec = ValueCodec::MARKED_TENTHS_S16_BE,
                                .max_value = 0},
     .reading = DeviceReading::HEAT_PUMP_OUTDOOR_TEMPERATURE,
     .poll = ReadingPoll::WHEN_ASKED,
     .feature = DeviceFeature::HEAT_PUMP_OUTDOOR_TEMPERATURE,
     .stale = ReadingStale::DROP},
    // The heat pump's saved hot-water Comfort and Eco presets (second installation in issue #244): a marker and one
    // whole degree (`80 37` is 55). They are not the active target at 0x0104, and the hub only reads them.
    {.name = "heat_pump_hot_water_comfort_target",
     .source = DataObjectSource{.recipe = TRANSFER_RECIPE_ATLANTIC_HEAT_PUMP,
                                .offset = 0x0101,
                                .first = 0,
                                .length = 2,
                                .codec = ValueCodec::MARKED_BYTE,
                                .max_value = 0},
     .reading = DeviceReading::HEAT_PUMP_HOT_WATER_COMFORT_TARGET,
     .poll = ReadingPoll::WHEN_ASKED,
     .feature = DeviceFeature::HEAT_PUMP_HOT_WATER_PRESETS,
     .stale = ReadingStale::KEEP},
    {.name = "heat_pump_hot_water_eco_target",
     .source = DataObjectSource{.recipe = TRANSFER_RECIPE_ATLANTIC_HEAT_PUMP,
                                .offset = 0x0102,
                                .first = 0,
                                .length = 2,
                                .codec = ValueCodec::MARKED_BYTE,
                                .max_value = 0},
     .reading = DeviceReading::HEAT_PUMP_HOT_WATER_ECO_TARGET,
     .poll = ReadingPoll::WHEN_ASKED,
     .feature = DeviceFeature::HEAT_PUMP_HOT_WATER_PRESETS,
     .stale = ReadingStale::KEEP},
    // The temperatures an Atlantic heat pump and an Atlantic boiler share (capability ATLANTIC_TEMPERATURES), one
    // entry of the data object each: the marker byte and then signed tenths of a degree (`80 00 B8` is 18.4), or one
    // whole degree for the hot-water target (`80 41` is 65). On the heat pump 0x00F0 holds the active target of each
    // zone and the room thermostats write the room temperature to 0x018A and 0x018B (issue #244); on the boiler
    // 0x00F0 and 0x0189 are per-zone tables and zone 1 is read at their first entries 0x00F1 and 0x018A (issue #281). A
    // further zone is the next entry (TRANSFER_ZONE_DISTANCE): the second zone of a heat pump with two is 0x00F2 and
    // 0x018B, both matching its screen and the zone thermostats (issue #244);
    // the hot-water target is 0x0104 on both. Each appliance reads through its own recipe (data_object_recipe()). The
    // two the appliance measures or aims at now are dropped after repeated misses; the hot-water target is what it
    // last reported and is kept. Both appliances have answered all three reads (issues #244 and #281).
    {.name = "atlantic_zone_temperature",
     .source = DataObjectSource{.recipe = TRANSFER_RECIPE_ATLANTIC_HEAT_PUMP,
                                .offset = 0x018A,
                                .first = 0,
                                .length = 3,
                                .codec = ValueCodec::MARKED_TENTHS_S16_BE,
                                .max_value = 0,
                                .zone_distance = TRANSFER_ZONE_DISTANCE,
                                .recipe_override = RecipeOverride{.feature = DeviceFeature::BOILER_TEMPERATURES,
                                                                  .recipe = TRANSFER_RECIPE_ATLANTIC_BOILER}},
     .reading = DeviceReading::ATLANTIC_ZONE_TEMPERATURE,
     .poll = ReadingPoll::WHEN_ASKED,
     .feature = DeviceFeature::ATLANTIC_TEMPERATURES,
     .stale = ReadingStale::DROP,
     .scope = ReadingScope::ZONE},
    {.name = "atlantic_heating_target",
     .source = DataObjectSource{.recipe = TRANSFER_RECIPE_ATLANTIC_HEAT_PUMP,
                                .offset = 0x00F1,
                                .first = 0,
                                .length = 3,
                                .codec = ValueCodec::MARKED_TENTHS_S16_BE,
                                .max_value = 0,
                                .zone_distance = TRANSFER_ZONE_DISTANCE,
                                .range = ValueRange{ATLANTIC_HEATING_TARGET_MIN_C, ATLANTIC_HEATING_TARGET_MAX_C},
                                // A boiler reports 0.0 while its heating is stopped: no target, not 0 degrees.
                                .none_value = 0.0F,
                                .recipe_override = RecipeOverride{.feature = DeviceFeature::BOILER_TEMPERATURES,
                                                                  .recipe = TRANSFER_RECIPE_ATLANTIC_BOILER}},
     .reading = DeviceReading::ATLANTIC_HEATING_TARGET,
     .poll = ReadingPoll::WHEN_ASKED,
     .feature = DeviceFeature::ATLANTIC_TEMPERATURES,
     .stale = ReadingStale::DROP,
     .scope = ReadingScope::ZONE},
    // The saved comfort and eco targets of a zone, at the same entries on an Atlantic heat pump and boiler (issues #244
    // and #281). Not every unit and zone has been written, so a target is read before it is written (ADR 0168), and the
    // target in force is read after it. An entry that holds no heating target (0.0) is no value, so it is not written.
    {.name = "atlantic_comfort_target",
     .source = DataObjectSource{.recipe = TRANSFER_RECIPE_ATLANTIC_HEAT_PUMP,
                                .offset = 0x0089,
                                .first = 0,
                                .length = 3,
                                .codec = ValueCodec::MARKED_TENTHS_S16_BE,
                                .max_value = 0,
                                .zone_distance = TRANSFER_ZONE_DISTANCE,
                                .range = ValueRange{ATLANTIC_HEATING_TARGET_MIN_C, ATLANTIC_HEATING_TARGET_MAX_C},
                                .recipe_override = RecipeOverride{.feature = DeviceFeature::BOILER_TEMPERATURES,
                                                                  .recipe = TRANSFER_RECIPE_ATLANTIC_BOILER}},
     .reading = DeviceReading::ATLANTIC_COMFORT_TARGET,
     .poll = ReadingPoll::WHEN_ASKED,
     .feature = DeviceFeature::ATLANTIC_HEATING_PRESETS,
     .stale = ReadingStale::KEEP,
     .scope = ReadingScope::ZONE,
     .write = ValueWrite{.target = TransferEntryWrite{.entry = TRANSFER_WRITE_ATLANTIC_COMFORT_TARGET,
                                                      .zone_distance = TRANSFER_ZONE_DISTANCE},
                         .after_read = true,
                         .changes = HEATING_TARGET_WRITE_CHANGES}},
    {.name = "atlantic_eco_target",
     .source = DataObjectSource{.recipe = TRANSFER_RECIPE_ATLANTIC_HEAT_PUMP,
                                .offset = 0x009A,
                                .first = 0,
                                .length = 3,
                                .codec = ValueCodec::MARKED_TENTHS_S16_BE,
                                .max_value = 0,
                                .zone_distance = TRANSFER_ZONE_DISTANCE,
                                .range = ValueRange{ATLANTIC_HEATING_TARGET_MIN_C, ATLANTIC_HEATING_TARGET_MAX_C},
                                .recipe_override = RecipeOverride{.feature = DeviceFeature::BOILER_TEMPERATURES,
                                                                  .recipe = TRANSFER_RECIPE_ATLANTIC_BOILER}},
     .reading = DeviceReading::ATLANTIC_ECO_TARGET,
     .poll = ReadingPoll::WHEN_ASKED,
     .feature = DeviceFeature::ATLANTIC_HEATING_PRESETS,
     .stale = ReadingStale::KEEP,
     .scope = ReadingScope::ZONE,
     .write = ValueWrite{.target = TransferEntryWrite{.entry = TRANSFER_WRITE_ATLANTIC_ECO_TARGET,
                                                      .zone_distance = TRANSFER_ZONE_DISTANCE},
                         .after_read = true,
                         .changes = HEATING_TARGET_WRITE_CHANGES}},
    {.name = "atlantic_hot_water_target",
     .source = DataObjectSource{.recipe = TRANSFER_RECIPE_ATLANTIC_HEAT_PUMP,
                                .offset = 0x0104,
                                .first = 0,
                                .length = 2,
                                .codec = ValueCodec::MARKED_BYTE,
                                .max_value = 0,
                                // A boiler reports 0 while its hot water is stopped: no target, not 0 degrees.
                                .none_value = 0.0F,
                                .recipe_override = RecipeOverride{.feature = DeviceFeature::BOILER_TEMPERATURES,
                                                                  .recipe = TRANSFER_RECIPE_ATLANTIC_BOILER}},
     .reading = DeviceReading::ATLANTIC_HOT_WATER_TARGET,
     .poll = ReadingPoll::WHEN_ASKED,
     .feature = DeviceFeature::ATLANTIC_TEMPERATURES,
     .stale = ReadingStale::KEEP},
    // The three settings of the boiler that its owner wrote and read back (issue #281), each a row of its own so the
    // entity that writes it shows what the boiler answered: the mode of zone 1 (`80 02` is eco) and the hot-water
    // comfort and eco targets (`80 41` is 65, `80 37` is 55).
    {.name = "boiler_heating_mode",
     .source = DataObjectSource{.recipe = TRANSFER_RECIPE_ATLANTIC_BOILER,
                                .offset = 0x002F,
                                .first = 0,
                                .length = 2,
                                .codec = ValueCodec::MARKED_BYTE,
                                .max_value = 0,
                                .zone_distance = TRANSFER_ZONE_DISTANCE},
     .reading = DeviceReading::BOILER_HEATING_MODE,
     .poll = ReadingPoll::WHEN_ASKED,
     .feature = DeviceFeature::BOILER_TEMPERATURES,
     .value_name = boiler_heating_mode_name,
     .value_for_name = boiler_heating_mode_code,
     .stale = ReadingStale::KEEP,
     .scope = ReadingScope::ZONE,
     .write = ValueWrite{.target = TransferEntryWrite{.entry = TRANSFER_WRITE_BOILER_HEATING_MODE,
                                                      .zone_distance = TRANSFER_ZONE_DISTANCE},
                         .changes = BOILER_MODE_WRITE_CHANGES}},
    {.name = "boiler_hot_water_comfort_target",
     .source = DataObjectSource{.recipe = TRANSFER_RECIPE_ATLANTIC_BOILER,
                                .offset = 0x0101,
                                .first = 0,
                                .length = 2,
                                .codec = ValueCodec::MARKED_BYTE,
                                .max_value = 0},
     .reading = DeviceReading::BOILER_HOT_WATER_COMFORT_TARGET,
     .poll = ReadingPoll::WHEN_ASKED,
     .feature = DeviceFeature::BOILER_TEMPERATURES,
     .stale = ReadingStale::KEEP,
     .write = ValueWrite{.target = TransferEntryWrite{.entry = TRANSFER_WRITE_BOILER_HOT_WATER_COMFORT_TARGET},
                         .changes = BOILER_HOT_WATER_WRITE_CHANGES}},
    {.name = "boiler_hot_water_eco_target",
     .source = DataObjectSource{.recipe = TRANSFER_RECIPE_ATLANTIC_BOILER,
                                .offset = 0x0102,
                                .first = 0,
                                .length = 2,
                                .codec = ValueCodec::MARKED_BYTE,
                                .max_value = 0},
     .reading = DeviceReading::BOILER_HOT_WATER_ECO_TARGET,
     .poll = ReadingPoll::WHEN_ASKED,
     .feature = DeviceFeature::BOILER_TEMPERATURES,
     .stale = ReadingStale::KEEP,
     .write = ValueWrite{.target = TransferEntryWrite{.entry = TRANSFER_WRITE_BOILER_HOT_WATER_ECO_TARGET},
                         .changes = BOILER_HOT_WATER_WRITE_CHANGES}},
    // An Atlantic boiler's gas consumption counters (issue #281): a marker byte and a big-endian count of whole kWh
    // (`80 0C 86` is 3206), `81 FF FF` when the entry is not ready yet.
    {.name = "boiler_total_energy",
     .source = DataObjectSource{.recipe = TRANSFER_RECIPE_ATLANTIC_BOILER_ENERGY,
                                .offset = 0x0022,
                                .first = 0,
                                .length = 3,
                                .codec = ValueCodec::MARKED_U16_BE,
                                .max_value = 0},
     .reading = DeviceReading::BOILER_TOTAL_ENERGY,
     .poll = ReadingPoll::WHEN_ASKED,
     .feature = DeviceFeature::BOILER_ENERGY,
     .stale = ReadingStale::KEEP},
    {.name = "boiler_heating_energy",
     .source = DataObjectSource{.recipe = TRANSFER_RECIPE_ATLANTIC_BOILER_ENERGY,
                                .offset = 0x0024,
                                .first = 0,
                                .length = 3,
                                .codec = ValueCodec::MARKED_U16_BE,
                                .max_value = 0},
     .reading = DeviceReading::BOILER_HEATING_ENERGY,
     .poll = ReadingPoll::WHEN_ASKED,
     .feature = DeviceFeature::BOILER_ENERGY,
     .stale = ReadingStale::KEEP},
    {.name = "boiler_hot_water_energy",
     .source = DataObjectSource{.recipe = TRANSFER_RECIPE_ATLANTIC_BOILER_ENERGY,
                                .offset = 0x0026,
                                .first = 0,
                                .length = 3,
                                .codec = ValueCodec::MARKED_U16_BE,
                                .max_value = 0},
     .reading = DeviceReading::BOILER_HOT_WATER_ENERGY,
     .poll = ReadingPoll::WHEN_ASKED,
     .feature = DeviceFeature::BOILER_ENERGY,
     .stale = ReadingStale::KEEP},
    // The period that zone 1 heats in now, the entry of 0x0062 (`80 02` is eco), and the boiler's error code (`80 00
    // 00` is none), in the corpus as `atlantic_naia_probe_read_object_period_and_error_sx1276`.
    {.name = "boiler_heating_period",
     .source = DataObjectSource{.recipe = TRANSFER_RECIPE_ATLANTIC_BOILER,
                                .offset = 0x0063,
                                .first = 0,
                                .length = 2,
                                .codec = ValueCodec::MARKED_BYTE,
                                .max_value = 0},
     .reading = DeviceReading::BOILER_HEATING_PERIOD,
     .poll = ReadingPoll::WHEN_ASKED,
     .feature = DeviceFeature::BOILER_TEMPERATURES,
     .value_name = boiler_heating_period_name,
     .stale = ReadingStale::KEEP,
     .scope = ReadingScope::ZONE},
    {.name = "boiler_error_code",
     .source = DataObjectSource{.recipe = TRANSFER_RECIPE_ATLANTIC_BOILER,
                                .offset = 0x02DA,
                                .first = 0,
                                .length = 3,
                                .codec = ValueCodec::MARKED_U16_BE,
                                .max_value = 0},
     .reading = DeviceReading::BOILER_ERROR_CODE,
     .poll = ReadingPoll::WHEN_ASKED,
     .feature = DeviceFeature::BOILER_TEMPERATURES,
     .stale = ReadingStale::DROP},
    // The boiler's hot-water settings: its mode (`80 03` is internal scheduling), whether hot water is on (`80 01`) and
    // its boost (`80 00` is off). The corpus holds their reads
    // (`atlantic_naia_probe_read_object_hot_water_settings_sx1276`) and a write of hot water off
    // (`atlantic_naia_exchange_write_hot_water_sx1276`).
    {.name = "boiler_hot_water_mode",
     .source = DataObjectSource{.recipe = TRANSFER_RECIPE_ATLANTIC_BOILER,
                                .offset = 0x005C,
                                .first = 0,
                                .length = 2,
                                .codec = ValueCodec::MARKED_BYTE,
                                .max_value = 0},
     .reading = DeviceReading::BOILER_HOT_WATER_MODE,
     .poll = ReadingPoll::WHEN_ASKED,
     .feature = DeviceFeature::BOILER_TEMPERATURES,
     .value_name = boiler_hot_water_mode_name,
     .value_for_name = boiler_hot_water_mode_code,
     .stale = ReadingStale::KEEP,
     .write = ValueWrite{.target = TransferEntryWrite{.entry = TRANSFER_WRITE_BOILER_HOT_WATER_MODE},
                         .changes = BOILER_HOT_WATER_MODE_WRITE_CHANGES}},
    {.name = "boiler_hot_water",
     .source = DataObjectSource{.recipe = TRANSFER_RECIPE_ATLANTIC_BOILER,
                                .offset = 0x01DD,
                                .first = 0,
                                .length = 2,
                                .codec = ValueCodec::MARKED_BINARY,
                                .max_value = 0},
     .reading = DeviceReading::BOILER_HOT_WATER,
     .poll = ReadingPoll::WHEN_ASKED,
     .feature = DeviceFeature::BOILER_TEMPERATURES,
     .stale = ReadingStale::KEEP,
     .write = ValueWrite{.target = TransferEntryWrite{.entry = TRANSFER_WRITE_BOILER_HOT_WATER},
                         .changes = BOILER_HOT_WATER_ON_OFF_WRITE_CHANGES}},
    {.name = "boiler_hot_water_boost",
     .source = DataObjectSource{.recipe = TRANSFER_RECIPE_ATLANTIC_BOILER,
                                .offset = 0x013D,
                                .first = 0,
                                .length = 2,
                                .codec = ValueCodec::MARKED_BINARY,
                                .max_value = 0},
     .reading = DeviceReading::BOILER_HOT_WATER_BOOST,
     .poll = ReadingPoll::WHEN_ASKED,
     .feature = DeviceFeature::BOILER_TEMPERATURES,
     .stale = ReadingStale::KEEP,
     .write = ValueWrite{.target = TransferEntryWrite{.entry = TRANSFER_WRITE_BOILER_HOT_WATER_BOOST}}},
    // Whether zone 1 heats, the entry of 0x01BB (`80 01` is on). A write of it is in the corpus as
    // `atlantic_naia_exchange_write_heating_sx1276`.
    {.name = "boiler_heating",
     .source = DataObjectSource{.recipe = TRANSFER_RECIPE_ATLANTIC_BOILER,
                                .offset = 0x01BC,
                                .first = 0,
                                .length = 2,
                                .codec = ValueCodec::MARKED_BINARY,
                                .max_value = 0,
                                .zone_distance = TRANSFER_ZONE_DISTANCE},
     .reading = DeviceReading::BOILER_HEATING,
     .poll = ReadingPoll::WHEN_ASKED,
     .feature = DeviceFeature::BOILER_TEMPERATURES,
     .stale = ReadingStale::KEEP,
     .scope = ReadingScope::ZONE,
     .write = ValueWrite{.target = TransferEntryWrite{.entry = TRANSFER_WRITE_BOILER_HEATING,
                                                      .zone_distance = TRANSFER_ZONE_DISTANCE},
                         .changes = BOILER_HEATING_ON_OFF_WRITE_CHANGES}},
    {.name = "boiler_override_target",
     .source = DataObjectSource{.recipe = TRANSFER_RECIPE_ATLANTIC_BOILER,
                                .offset = 0x010A,
                                .first = 0,
                                .length = 3,
                                .codec = ValueCodec::MARKED_TENTHS_S16_BE,
                                .max_value = 0,
                                .zone_distance = TRANSFER_ZONE_DISTANCE},
     .reading = DeviceReading::BOILER_OVERRIDE_TARGET,
     .poll = ReadingPoll::WHEN_ASKED,
     .feature = DeviceFeature::BOILER_TEMPERATURES,
     .stale = ReadingStale::KEEP,
     .scope = ReadingScope::ZONE,
     .write = ValueWrite{.target = TransferEntryWrite{.entry = TRANSFER_WRITE_BOILER_OVERRIDE_TARGET,
                                                      .zone_distance = TRANSFER_ZONE_DISTANCE},
                         .changes = HEATING_TARGET_WRITE_CHANGES}},
    // One bit per zone after the marker, `80 00 01` while zone 1 has an override. The hub writes the whole word, so it
    // writes it only on a boiler that reports one zone.
    {.name = "boiler_override",
     .source = DataObjectSource{.recipe = TRANSFER_RECIPE_ATLANTIC_BOILER,
                                .offset = 0x02DD,
                                .first = 1,
                                .length = 2,
                                .codec = ValueCodec::BINARY_U16_BE,
                                .max_value = 0},
     .reading = DeviceReading::BOILER_OVERRIDE,
     .poll = ReadingPoll::WHEN_ASKED,
     .feature = DeviceFeature::BOILER_TEMPERATURES,
     .stale = ReadingStale::KEEP,
     .scope = ReadingScope::ZONE,
     .write = ValueWrite{.target = TransferEntryWrite{.entry = TRANSFER_WRITE_BOILER_OVERRIDE},
                         .guard = WriteGuard{.reading = DeviceReading::BOILER_ZONE_COUNT,
                                             .test = WriteGuardTest::EQUALS,
                                             .value = 1},
                         .changes = BOILER_OVERRIDE_WRITE_CHANGES,
                         .run_length = DeviceReading::BOILER_OVERRIDE_DURATION}},
    // `80 01` on a boiler with one zone.
    {.name = "boiler_zone_count",
     .source = DataObjectSource{.recipe = TRANSFER_RECIPE_ATLANTIC_BOILER,
                                .offset = 0x0007,
                                .first = 0,
                                .length = 2,
                                .codec = ValueCodec::MARKED_BYTE,
                                .max_value = 0},
     .reading = DeviceReading::BOILER_ZONE_COUNT,
     .poll = ReadingPoll::WHEN_ASKED,
     .feature = DeviceFeature::BOILER_TEMPERATURES,
     .stale = ReadingStale::KEEP},
    {.name = "boiler_override_time_left",
     .source = DataObjectSource{.recipe = TRANSFER_RECIPE_ATLANTIC_BOILER,
                                .offset = 0x012C,
                                .first = 0,
                                .length = 5,
                                .codec = ValueCodec::MARKED_U32_BE,
                                .max_value = 0},
     .reading = DeviceReading::BOILER_OVERRIDE_TIME_LEFT,
     .poll = ReadingPoll::WHEN_ASKED,
     .feature = DeviceFeature::BOILER_TEMPERATURES,
     .stale = ReadingStale::DROP,
     .scope = ReadingScope::ZONE},
    // The boiler takes the length when an override starts and answers a read of it with one byte, so the length is the
    // one the user set, which the hub keeps.
    {.name = "boiler_override_duration",
     .source = DerivedSource{.value = boiler_override_duration, .polls = {}},
     .reading = DeviceReading::BOILER_OVERRIDE_DURATION,
     .poll = ReadingPoll::WHEN_ASKED,
     .feature = DeviceFeature::BOILER_TEMPERATURES,
     .stale = ReadingStale::KEEP,
     .scope = ReadingScope::ZONE,
     .write = ValueWrite{.target = TransferEntryWrite{.entry = TRANSFER_WRITE_BOILER_OVERRIDE_DURATION}}},
};

/// The rows every lookup walks: DEVICE_READINGS, or the rows of a ScopedReadingTable.
// The seam of ScopedReadingTable: a test gives a device rows production does not have, and production never changes it.
// NOLINTNEXTLINE(cppcoreguidelines-avoid-non-const-global-variables): the seam named above
std::span<const DeviceReadingRow> active_table = DEVICE_READINGS;

/// Run `visit` on every row whose source is the register `fn`, whole or a part of it, in table order.
template<class Visit> void for_each_register_reading(DeviceRegister fn, Visit visit) {
  for (const DeviceReadingRow &row : active_table) {
    const auto *source = std::get_if<RegisterSource>(&row.source);
    if (source != nullptr && source->fn == fn)
      visit(row, *source);
  }
}

/// The value a register's reply gives a reading: its slice by the part's codec, or the whole value by the register's.
std::optional<float> decode_register_source(const RegisterSource &source, std::span<const uint8_t> value_bytes) {
  if (!source.part)
    return decode_register_value(source.fn, value_bytes);
  const RegisterPart &part = *source.part;
  // A slice the reply does not hold fully is no value: a cut-off reply says nothing of its last bytes.
  if (static_cast<size_t>(part.first) + part.length > value_bytes.size())
    return std::nullopt;
  return decode_value(part.codec, value_bytes.subspan(part.first, part.length), part.max_value);
}

/// @brief The minutes left of the timed run a towel dryer is in.
/// @details Follows the temporary state (DeviceRegister::TEMPORARY_STATE): the register of the run it shows, as
///          the rows with a condition on that state name it, or 0 with no run active. Boost and drying never run
///          together, since one register holds the state.
std::optional<float> remaining_time_of_active_run(const IoDevice &dev) {
  const int state = register_wire(dev, DeviceRegister::TEMPORARY_STATE);
  if (state < 0)
    return std::nullopt;
  for (const DeviceReadingRow &row : active_table) {
    const auto *source = std::get_if<RegisterSource>(&row.source);
    if (source != nullptr && source->only_while && source->only_while->fn == DeviceRegister::TEMPORARY_STATE &&
        std::cmp_equal(source->only_while->value, state))
      return register_value(dev, source->fn);
  }
  return 0.0F;
}

/// @brief The name of each stored value of the battery state; NOT_REPORTED is never stored (the reading is absent).
const char *battery_state_value_name(uint8_t value) {
  if (value == static_cast<uint8_t>(BatteryState::NOT_REPORTED) ||
      value > static_cast<uint8_t>(BatteryState::FULL_CHARGE))
    return nullptr;
  return battery_state_name(static_cast<BatteryState>(value));
}

/// @brief The name of each mode of a boiler zone the hub offers; any other value reads as BOILER_HEATING_MODE_OTHER.
/// @details Every mode the boiler can report has a name, so the select that shows the mode never keeps a stale option;
///          the writable ones are the four the hub offers (boiler_heating_mode_code()).
const char *boiler_heating_mode_name(uint8_t value) {
  switch (static_cast<BoilerHeatingMode>(value)) {
    case BoilerHeatingMode::COMFORT:
      return "comfort";
    case BoilerHeatingMode::ECO:
      return "eco";
    case BoilerHeatingMode::INTERNAL_SCHEDULING:
      return "scheduling";
    case BoilerHeatingMode::STOP:
      return "stop";
    case BoilerHeatingMode::MANUAL:
    case BoilerHeatingMode::EXTERNAL_SCHEDULING:
    case BoilerHeatingMode::AUTO:
    case BoilerHeatingMode::ABSENCE:
      break;
  }
  return BOILER_HEATING_MODE_OTHER;
}

/// @brief The mode a name writes: the inverse of boiler_heating_mode_name() for the four modes the hub offers;
///        BOILER_HEATING_MODE_OTHER writes nothing.
std::optional<uint8_t> boiler_heating_mode_code(std::string_view name) {
  for (const BoilerHeatingMode mode : {BoilerHeatingMode::COMFORT, BoilerHeatingMode::ECO,
                                       BoilerHeatingMode::INTERNAL_SCHEDULING, BoilerHeatingMode::STOP}) {
    if (name == boiler_heating_mode_name(static_cast<uint8_t>(mode)))
      return static_cast<uint8_t>(mode);
  }
  return std::nullopt;
}

/// @brief The name of each period that a boiler zone reports. Any other value reads as BOILER_HEATING_MODE_OTHER.
const char *boiler_heating_period_name(uint8_t value) {
  switch (static_cast<BoilerHeatingPeriod>(value)) {
    case BoilerHeatingPeriod::STOP:
      return "stop";
    case BoilerHeatingPeriod::COMFORT:
      return "comfort";
    case BoilerHeatingPeriod::ECO:
      return "eco";
    case BoilerHeatingPeriod::DEROGATION:
      return "derogation";
  }
  return BOILER_HEATING_MODE_OTHER;
}

/// @brief The name of each hot-water mode that the hub offers. Any other value reads as BOILER_HEATING_MODE_OTHER.
const char *boiler_hot_water_mode_name(uint8_t value) {
  switch (static_cast<BoilerHotWaterMode>(value)) {
    case BoilerHotWaterMode::COMFORT:
      return "comfort";
    case BoilerHotWaterMode::ECO:
      return "eco";
    case BoilerHotWaterMode::INTERNAL_SCHEDULING:
      return "scheduling";
    case BoilerHotWaterMode::STOP:
      return "stop";
  }
  return BOILER_HEATING_MODE_OTHER;
}

/// @brief The hot-water mode that a name writes: the inverse of boiler_hot_water_mode_name() for the four modes that
///        the hub offers. BOILER_HEATING_MODE_OTHER writes nothing.
std::optional<uint8_t> boiler_hot_water_mode_code(std::string_view name) {
  for (const BoilerHotWaterMode mode : {BoilerHotWaterMode::COMFORT, BoilerHotWaterMode::ECO,
                                        BoilerHotWaterMode::INTERNAL_SCHEDULING, BoilerHotWaterMode::STOP}) {
    if (name == boiler_hot_water_mode_name(static_cast<uint8_t>(mode)))
      return static_cast<uint8_t>(mode);
  }
  return std::nullopt;
}

static_assert(static_cast<uint16_t>(BoilerHotWaterMode::ECO) == BOILER_HOT_WATER_MODE_MAX,
              "the write entry of the hot-water mode takes every value up to the highest mode");

static_assert(static_cast<uint16_t>(BoilerHeatingMode::STOP) == BOILER_HEATING_MODE_MAX,
              "the write entry of the heating mode takes every value up to the highest mode");

/// @brief 1 while a water heater heats at all, 0 while it does not, none until its heating register was read.
/// @details With the heat pump in byte 0 (DeviceFeature::HOT_WATER_HEAT_PUMP_FIRST_BYTE) the heater heats while byte 0
///          or the element's byte 2 is set: a Calypso Split V2 heating with its element alone leaves byte 0 clear
///          (issue #308). Otherwise byte 0 says it.
std::optional<float> dhw_heating_of(const IoDevice &dev) {
  const int first = reading_wire(dev, DeviceReading::HOT_WATER_HEATING_FIRST_BYTE);
  if (!has_feature(dev.features, DeviceFeature::HOT_WATER_HEAT_PUMP_FIRST_BYTE))
    return first < 0 ? std::nullopt : std::optional<float>(first != 0 ? 1.0F : 0.0F);
  const int element = reading_wire(dev, DeviceReading::HOT_WATER_ELECTRIC_BACKUP);
  if (first < 0 || element < 0)
    return std::nullopt;
  return (first != 0 || element != 0) ? 1.0F : 0.0F;
}

/// @brief 1 while a water heater's heat pump runs, 0 while it does not, none until its heating register was read and
///        on a heater that reports neither heat pump layout.
std::optional<float> dhw_heat_pump_of(const IoDevice &dev) {
  DeviceReading source = DeviceReading::HOT_WATER_HEAT_PUMP_BYTES;
  if (has_feature(dev.features, DeviceFeature::HOT_WATER_HEAT_PUMP_FIRST_BYTE)) {
    source = DeviceReading::HOT_WATER_HEATING_FIRST_BYTE;
  } else if (!has_feature(dev.features, DeviceFeature::HOT_WATER_REPORTS_HEAT_PUMP)) {
    return std::nullopt;
  }
  const int value = reading_wire(dev, source);
  return value < 0 ? std::nullopt : std::optional<float>(value != 0 ? 1.0F : 0.0F);
}

/// @brief 1 while the device reports a low battery, 0 while it reports normal or full, none while it reports nothing.
std::optional<float> battery_low_of(const IoDevice &dev) {
  switch (battery_state_of(dev)) {
    case BatteryState::LOW_CHARGE:
      return 1.0F;
    case BatteryState::NORMAL_CHARGE:
    case BatteryState::FULL_CHARGE:
      return 0.0F;
    case BatteryState::NOT_REPORTED:
      break;
  }
  return std::nullopt;
}

}  // namespace

namespace {

/// The codec a reading's value is read with: a register's or its part's, a data object's, a flag's for a field of a
/// status parameter or a main parameter that equals a value. NONE for a value that is worked out and for a level or a
/// temperature in the main parameter, which are numbers.
ValueCodec reading_codec(const DeviceReadingRow &row) {
  return std::visit(Overloaded{
                        [](const RegisterSource &source) {
                          return source.part ? source.part->codec : device_register_codec(source.fn);
                        },
                        [](const DataObjectSource &source) { return source.codec; },
                        [](const DerivedSource &source) { return source.codec; },
                        // A main parameter that equals a value is a flag, a level or a temperature a number.
                        [](const StatusMainParameterSource &source) {
                          return source.form == StatusValueForm::EQUALS ? ValueCodec::BINARY : ValueCodec::NONE;
                        },
                        // A field of a functional parameter is a flag, and the whole word a number.
                        [](const StatusFunctionalParameterSource &source) {
                          return source.form == StatusParameterForm::FIELD_EQUALS ? ValueCodec::BINARY
                                                                                  : ValueCodec::NONE;
                        },
                        [](const EventSource &source) { return source.form.codec; },
                        // A limitation reply is the rain flag.
                        [](const LimitationSource &) { return ValueCodec::BINARY; },
                        [](const StatusBatterySource &) { return ValueCodec::NONE; },
                    },
                    row.source);
}

}  // namespace

bool reading_is_run_length_of_write(const IoDevice &dev, ReadingRef reading) {
  const DeviceReadingRow *length = find_device_reading(reading.reading);
  if (length == nullptr || !reading_row_serves_zone(*length, reading.zone))
    return false;
  return std::ranges::any_of(active_table, [&](const DeviceReadingRow &row) {
    return row.write && row.write->run_length == reading.reading && device_can_have_reading(dev, row);
  });
}

ReadingValueKind reading_value_kind(const DeviceReadingRow &row) {
  if (row.value_name != nullptr)
    return ReadingValueKind::NAMED;
  const ValueCodec codec = reading_codec(row);
  return codec == ValueCodec::BINARY || codec == ValueCodec::ANY_NONZERO || codec == ValueCodec::FLAG_FIRST_OF_PAIR ||
                 codec == ValueCodec::MARKED_BINARY || codec == ValueCodec::BINARY_U16_BE
             ? ReadingValueKind::FLAG
             : ReadingValueKind::NUMBER;
}

bool reading_logs_unchanged(const DeviceReadingRow &row) { return reading_value_kind(row) != ReadingValueKind::FLAG; }

bool reading_change_may_move_device(const DeviceReadingRow &row) {
  return std::holds_alternative<LimitationSource>(row.source);
}

namespace {

/// The store of a zone's values, or null while nothing was kept for a zone above 1.
const DeviceReadingValues *values_of_zone(const IoDevice &dev, uint8_t zone) {
  if (zone <= 1)
    return &dev.reading_values;
  const size_t index = static_cast<size_t>(zone) - 2;
  return index < dev.zone_reading_values.size() ? &dev.zone_reading_values[index] : nullptr;
}

/// The store of a zone's values, created for a zone above 1 that has none yet.
DeviceReadingValues &values_for_zone(IoDevice &dev, uint8_t zone) {
  if (zone <= 1)
    return dev.reading_values;
  const size_t index = static_cast<size_t>(zone) - 2;
  if (index >= dev.zone_reading_values.size())
    dev.zone_reading_values.resize(index + 1);
  return dev.zone_reading_values[index];
}

}  // namespace

const DeviceReadingRow *find_device_reading(DeviceReading reading, std::span<const DeviceReadingRow> table) {
  const auto row = std::ranges::find(table, reading, &DeviceReadingRow::reading);
  return row != table.end() ? &*row : nullptr;
}

const DeviceReadingRow *find_device_reading(DeviceReading reading) {
  return find_device_reading(reading, active_table);
}

std::span<const DeviceReadingRow> device_readings() { return active_table; }

size_t device_reading_row_matches(const IoDevice &dev, DeviceReading reading, std::span<const DeviceReadingRow> table) {
  const auto rows = static_cast<size_t>(std::ranges::count(table, reading, &DeviceReadingRow::reading));
  // A reading with one row has it, whatever the device: the row's capability only says whether a device may have it.
  if (rows <= 1)
    return rows;
  return static_cast<size_t>(std::ranges::count_if(table, [&dev, reading](const DeviceReadingRow &row) {
    return row.reading == reading && device_can_have_reading(dev, row);
  }));
}

const DeviceReadingRow *device_reading_row(const IoDevice &dev, DeviceReading reading,
                                           std::span<const DeviceReadingRow> table) {
  if (device_reading_row_matches(dev, reading, table) != 1)
    return nullptr;
  const auto row = std::ranges::find_if(table, [&dev, reading](const DeviceReadingRow &candidate) {
    return candidate.reading == reading && device_can_have_reading(dev, candidate);
  });
  // A reading with one row whose capability the device lacks has no match above, so the single row is taken here.
  return row != table.end() ? &*row : find_device_reading(reading, table);
}

const DeviceReadingRow *device_reading_row(const IoDevice &dev, DeviceReading reading) {
  return device_reading_row(dev, reading, active_table);
}

std::optional<float> reading_value(const IoDevice &dev, ReadingRef reading, std::span<const DeviceReadingRow> table) {
  const DeviceReadingRow *row = find_device_reading(reading.reading, table);
  if (row == nullptr)
    return std::nullopt;
  // Only a derived reading is worked out; every other kind is the value its source stored.
  const auto stored = [&dev, reading]() -> std::optional<float> {
    const DeviceReadingValues *values = values_of_zone(dev, reading.zone);
    return values != nullptr ? values->value(reading_slot(reading.reading)) : std::nullopt;
  };
  return std::visit(
      Overloaded{
          [&stored](const RegisterSource &) { return stored(); },
          [&stored](const StatusMainParameterSource &) { return stored(); },
          [&stored](const DataObjectSource &) { return stored(); },
          [&stored](const StatusFunctionalParameterSource &) { return stored(); },
          [&stored](const EventSource &) { return stored(); },
          [&stored](const LimitationSource &) { return stored(); },
          [&stored](const StatusBatterySource &) { return stored(); },
          // A derived value is worked out from the values of zone 1 and of the unit.
          [&dev, reading](const DerivedSource &source) { return reading.zone <= 1 ? source.value(dev) : std::nullopt; },
      },
      row->source);
}

std::optional<float> reading_value(const IoDevice &dev, ReadingRef reading) {
  return reading_value(dev, reading, active_table);
}

std::optional<float> decode_data_object_reading(const DataObjectSource &source, std::span<const uint8_t> data) {
  // A slice the data cuts off is no value: a shortened one could decode as a different number.
  if (source.first + source.length > data.size())
    return std::nullopt;
  const std::optional<float> value =
      decode_value(source.codec, data.subspan(source.first, source.length), source.max_value);
  if (value && source.none_value && *value == *source.none_value)
    return NAN;
  if (value && source.range && (!(*value >= source.range->min) || !(*value <= source.range->max)))
    return std::nullopt;
  return value;
}

size_t data_object_table_length(const DataObjectSource &source, uint8_t zone) {
  // Zone 1 ends where its single entry would: the shared bytes and its own are that entry.
  return source.table ? source.first + source.length + (static_cast<size_t>(zone - 1) * source.table->zone_bytes) : 0;
}

std::optional<float> decode_data_object_table(const DataObjectSource &source, uint8_t zone,
                                              std::span<const uint8_t> data) {
  if (!source.table)
    return std::nullopt;
  const size_t shared = source.table->first;
  const size_t begin = shared + (static_cast<size_t>(zone - 1) * source.table->zone_bytes);
  const size_t end = data_object_table_length(source, zone);
  if (begin >= end || end > data.size())
    return std::nullopt;
  std::vector<uint8_t> entry(data.begin(), data.begin() + shared);
  entry.insert(entry.end(), data.begin() + begin, data.begin() + end);
  return decode_data_object_reading(source, entry);
}

std::optional<float> decode_event_reading(const EventSource &source, const IoFrame &frame) {
  StatusUpdateEvent event;
  if (!decode_status_update_event(frame, event) || event.event_id != source.event ||
      event.data_len != source.data_length)
    return std::nullopt;
  const std::span<const uint8_t> data(frame.data + event.data_offset, event.data_len);
  if (source.type_byte && (data.empty() || data.front() != *source.type_byte))
    return std::nullopt;
  if (source.value_offset >= data.size())
    return std::nullopt;
  const std::optional<float> decoded = decode_value(source.form, data.subspan(source.value_offset));
  // The sun level's product (at most 65535 * 100) stays below 2^24, so the float is exact.
  return decoded ? std::optional<float>(*decoded * static_cast<float>(source.factor)) : std::nullopt;
}

BatteryState battery_state_of(const IoDevice &dev) {
  const int value = reading_wire(dev, DeviceReading::BATTERY_STATE);
  return value < 0 ? BatteryState::NOT_REPORTED : static_cast<BatteryState>(value);
}

std::optional<float> decode_status_reading(DeviceReading reading, std::span<const uint8_t> main_parameter,
                                           uint8_t level_prefix, float range_min_c, float range_max_c) {
  const DeviceReadingRow *row = find_device_reading(reading);
  return row != nullptr ? decode_status_reading(*row, main_parameter, level_prefix, range_min_c, range_max_c)
                        : std::nullopt;
}

std::optional<float> decode_status_reading(const DeviceReadingRow &row, std::span<const uint8_t> main_parameter,
                                           uint8_t level_prefix, float range_min_c, float range_max_c) {
  const auto *source = std::get_if<StatusMainParameterSource>(&row.source);
  const std::optional<float> decoded = decode_value(ValueCodec::U16_BE, main_parameter);
  if (source == nullptr || !decoded)
    return std::nullopt;
  // A row with a range of its own is encoded over it, not over the device's.
  if (source->range) {
    range_min_c = source->range->min;
    range_max_c = source->range->max;
  }
  const auto word = static_cast<uint16_t>(*decoded);
  switch (source->form) {
    case StatusValueForm::LEVEL:
      if ((word >> BITS_PER_BYTE) != level_prefix)
        return std::nullopt;
      return static_cast<float>(word & STATUS_VALUE_LOW_BYTE_MASK);
    case StatusValueForm::TEMPERATURE: {
      // A row with fixed targets is one of them or no value.
      if (!source->knots.empty()) {
        const auto knot = std::ranges::find(source->knots, word, &ValueScaleKnot::raw);
        return knot != source->knots.end() ? std::optional<float>(static_cast<float>(knot->natural)) : std::nullopt;
      }
      float celsius = 0.0F;
      if (!decode_temperature_main_parameter(word, range_min_c, range_max_c, celsius))
        return std::nullopt;
      // Rounded to a tenth for display, but never past the end of the range the device encodes over: an end that is
      // no whole tenth would otherwise round outside the range and a write of that setpoint would be refused.
      return std::clamp(std::round(celsius * VALUE_TENTHS_PER_UNIT) / VALUE_TENTHS_PER_UNIT, range_min_c, range_max_c);
    }
    case StatusValueForm::EQUALS:
      return word == source->equals ? 1.0F : 0.0F;
  }
  return std::nullopt;
}

float decode_status_parameter(const StatusFunctionalParameterSource &source, uint16_t word) {
  if (source.form == StatusParameterForm::FIELD_EQUALS)
    return ((word >> source.shift) & STATUS_FIELD_MASK) == source.equals ? 1.0F : 0.0F;
  return static_cast<float>(word);
}

size_t store_status_parameter_readings(IoDevice &dev, const IoFrame &reply) {
  size_t stored = 0;
  for (const DeviceReadingRow &row : active_table) {
    const auto *source = std::get_if<StatusFunctionalParameterSource>(&row.source);
    uint16_t word = 0;
    // Several rows may play one part of a reading: only the one the device selects decodes its value.
    if (source == nullptr || device_reading_row(dev, row.reading) != &row ||
        !decode_status_functional_parameter(reply, source->fp, word))
      continue;
    store_reading(dev, row.reading, decode_status_parameter(*source, word));
    stored++;
  }
  return stored;
}

std::span<const DeviceRegister> reading_polled_registers(const DeviceReadingRow &row) {
  return std::visit(Overloaded{
                        [](const RegisterSource &source) { return std::span<const DeviceRegister>{&source.fn, 1}; },
                        [](const DerivedSource &source) { return source.polls; },
                        [](const DataObjectSource &) { return std::span<const DeviceRegister>{}; },
                        [](const StatusMainParameterSource &) { return std::span<const DeviceRegister>{}; },
                        [](const StatusFunctionalParameterSource &) { return std::span<const DeviceRegister>{}; },
                        [](const EventSource &) { return std::span<const DeviceRegister>{}; },
                        [](const LimitationSource &) { return std::span<const DeviceRegister>{}; },
                        [](const StatusBatterySource &) { return std::span<const DeviceRegister>{}; },
                    },
                    row.source);
}

std::optional<DeviceRegister> reading_register(DeviceReading reading) {
  const DeviceReadingRow *row = find_device_reading(reading);
  if (row == nullptr)
    return std::nullopt;
  if (const auto *source = std::get_if<RegisterSource>(&row->source))
    return source->fn;
  return std::nullopt;
}

std::optional<DeviceReading> register_limit_reading(DeviceRegister fn) {
  for (const DeviceReadingRow &row : active_table) {
    const auto *target = row.write ? std::get_if<RegisterWrite>(&row.write->target) : nullptr;
    if (target != nullptr && target->fn == fn && target->limit)
      return target->limit;
  }
  return std::nullopt;
}

std::optional<uint8_t> register_reported_limit(const IoDevice &dev, DeviceRegister fn) {
  const std::optional<DeviceReading> reading = register_limit_reading(fn);
  const std::optional<float> limit = reading ? reading_value(dev, *reading) : std::nullopt;
  return limit && value_is_bounded_integer(*limit, VALUE_BYTE_MAX)
             ? std::optional<uint8_t>{static_cast<uint8_t>(*limit)}
             : std::nullopt;
}

std::optional<int> register_scale_shift(const IoDevice &dev, DeviceRegister fn) {
  const ReportedScaleRange *range = nullptr;
  for (const DeviceReadingRow &row : active_table) {
    const auto *target = row.write ? std::get_if<RegisterWrite>(&row.write->target) : nullptr;
    if (target != nullptr && target->fn == fn && target->scale_range)
      range = &*target->scale_range;
  }
  if (range == nullptr)
    return 0;
  const std::optional<ValueForm> form = device_register_form(fn);
  const std::optional<float> lowest = reading_value(dev, range->lowest);
  const std::optional<float> highest = reading_value(dev, range->highest);
  if (!form || form->scale.empty() || !lowest || !highest || !value_is_bounded_integer(*lowest, VALUE_BYTE_MAX) ||
      !value_is_bounded_integer(*highest, VALUE_BYTE_MAX))
    return std::nullopt;
  const int first = form->scale.front().raw;
  const int last = form->scale.back().raw;
  const int lowest_value = static_cast<int>(*lowest);
  // The scale says what each of its steps stands for, so only a range of as many steps fits; 0 counts no step.
  if (lowest_value == 0 || static_cast<int>(*highest) - lowest_value != last - first)
    return std::nullopt;
  return lowest_value - first;
}

ValueWriteRefusal register_limit_refusal(const IoDevice &dev, DeviceRegister fn, float value) {
  if (!register_scale_shift(dev, fn))
    return ValueWriteRefusal::LIMIT_UNKNOWN;
  if (!register_limit_reading(fn))
    return ValueWriteRefusal::NONE;
  const std::optional<uint8_t> limit = register_reported_limit(dev, fn);
  if (!limit)
    return ValueWriteRefusal::LIMIT_UNKNOWN;
  return value > static_cast<float>(*limit) ? ValueWriteRefusal::REGISTER_RULE : ValueWriteRefusal::NONE;
}

const DeviceReadingRow *find_register_reading(DeviceRegister fn) {
  for (const DeviceReadingRow &row : active_table) {
    const auto *source = std::get_if<RegisterSource>(&row.source);
    if (source != nullptr && source->fn == fn)
      return &row;
  }
  return nullptr;
}

std::optional<float> register_value(const IoDevice &dev, DeviceRegister fn) {
  const DeviceReadingRow *row = find_register_reading(fn);
  return row != nullptr ? dev.reading_values.value(reading_slot(row->reading)) : std::nullopt;
}

bool reading_is_scheduled(const DeviceReadingRow &row) {
  return std::holds_alternative<DataObjectSource>(row.source) || std::holds_alternative<EventSource>(row.source) ||
         std::holds_alternative<LimitationSource>(row.source);
}

bool reading_is_from_status_reply(const DeviceReadingRow &row) {
  return std::holds_alternative<StatusMainParameterSource>(row.source) ||
         std::holds_alternative<StatusFunctionalParameterSource>(row.source) ||
         std::holds_alternative<StatusBatterySource>(row.source);
}

uint8_t data_object_recipe(const DataObjectSource &source, const IoDevice &dev) {
  return source.recipe_override.has_value() && has_feature(dev.features, source.recipe_override->feature)
             ? source.recipe_override->recipe
             : source.recipe;
}

bool device_can_have_reading(const IoDevice &dev, const DeviceReadingRow &row) {
  return !row.feature.has_value() || has_feature(dev.features, *row.feature);
}

bool device_can_have_register(const IoDevice &dev, DeviceRegister fn) {
  bool named = false;
  bool held = false;
  for_each_register_reading(fn, [&](const DeviceReadingRow &row, const RegisterSource &) {
    named = true;
    held = held || device_can_have_reading(dev, row);
  });
  return !named || held;
}

bool device_has_reading_capability(const IoDevice &dev, const DeviceReadingRow &row) {
  return row.feature.has_value() && has_feature(dev.features, *row.feature);
}

int reading_wire(const IoDevice &dev, ReadingRef reading) {
  const std::optional<float> value = reading_value(dev, reading);
  // A NaN (a faulty sensor) has no whole number, and converting it would be undefined.
  return value && !std::isnan(*value) ? static_cast<int>(*value) : -1;
}

int register_wire(const IoDevice &dev, DeviceRegister fn) {
  const DeviceReadingRow *row = find_register_reading(fn);
  return row != nullptr ? reading_wire(dev, row->reading) : -1;
}

int register_wire(const IoDevice &dev, std::optional<DeviceRegister> fn) { return fn ? register_wire(dev, *fn) : -1; }

uint8_t reading_answers(const IoDevice &dev, ReadingRef reading) {
  const DeviceReadingValues *values = values_of_zone(dev, reading.zone);
  return values != nullptr ? values->answers(reading_slot(reading.reading)) : 0;
}

void store_reading(IoDevice &dev, ReadingRef reading, float value) {
  values_for_zone(dev, reading.zone).store(reading_slot(reading.reading), value);
}

void clear_reading(IoDevice &dev, ReadingRef reading) {
  // A zone nothing was kept for has nothing to forget.
  if (values_of_zone(dev, reading.zone) != nullptr)
    values_for_zone(dev, reading.zone).clear(reading_slot(reading.reading));
}

void store_no_value(IoDevice &dev, ReadingRef reading) {
  values_for_zone(dev, reading.zone).store_no_value(reading_slot(reading.reading));
}

void count_reading_answer(IoDevice &dev, ReadingRef reading) {
  values_for_zone(dev, reading.zone).count_answer(reading_slot(reading.reading));
}

void mark_reading_absent(IoDevice &dev, ReadingRef reading) {
  values_for_zone(dev, reading.zone).mark_absent(reading_slot(reading.reading));
}

bool reading_absent(const IoDevice &dev, ReadingRef reading) {
  const DeviceReadingValues *values = values_of_zone(dev, reading.zone);
  return values != nullptr && values->absent(reading_slot(reading.reading));
}

bool reading_reported(const IoDevice &dev, ReadingRef reading) {
  const DeviceReadingValues *values = values_of_zone(dev, reading.zone);
  return values != nullptr && values->reported(reading_slot(reading.reading));
}

void ask_reading(IoDevice &dev, ReadingRef reading) {
  values_for_zone(dev, reading.zone).ask(reading_slot(reading.reading));
}

bool reading_asked(const IoDevice &dev, ReadingRef reading) {
  const DeviceReadingValues *values = values_of_zone(dev, reading.zone);
  return values != nullptr && values->asked(reading_slot(reading.reading));
}

StatusStore store_status_main_parameter(IoDevice &dev, DeviceReading reading, std::span<const uint8_t> main_parameter,
                                        uint8_t level_prefix) {
  const DeviceReadingRow *row = device_reading_row(dev, reading);
  if (row == nullptr)
    return {};
  const HeatingCardRange range = device_temperature_range(dev);
  const std::optional<float> value =
      decode_status_reading(*row, main_parameter, level_prefix, range.min_c, range.max_c);
  if (!value)
    return {};
  const std::optional<float> before = reading_value(dev, reading);
  store_reading(dev, reading, *value);
  return {value, !before || *before != *value};
}

namespace {

/// Two values are the same step when they differ by less than this: no step of a target is finer than a thousandth of a
/// degree.
constexpr float STEP_MATCH_TOLERANCE = 0.001F;

/// @brief The steps of a stepped target: the knots of a scaled register, or an even grid over a main-parameter range.
struct TargetSteps {
  // NOLINTBEGIN(readability-redundant-member-init): g++'s -Wmissing-field-initializers wants the member initializer
  // before a designated initializer may leave the field out.
  std::span<const ValueScaleKnot> knots{};  ///< The steps of a register target, in natural units.
  // NOLINTEND(readability-redundant-member-init)
  float first{0.0F};    ///< Grid: the lowest step.
  float last{0.0F};     ///< Grid: the highest step.
  float spacing{0.0F};  ///< Grid: the distance between two steps; 0 for a knot list.

  /// @return The lowest step.
  [[nodiscard]] float lowest() const {
    return this->knots.empty() ? this->first : static_cast<float>(this->knots.front().natural);
  }
  /// @return The highest step.
  [[nodiscard]] float highest() const {
    return this->knots.empty() ? this->last : static_cast<float>(this->knots.back().natural);
  }
  /// @return The highest step that does not exceed `value` (`value` lies from the lowest to the highest step).
  [[nodiscard]] float at_or_below(float value) const {
    if (this->knots.empty())
      return this->first + (std::floor(((value - this->first) / this->spacing) + STEP_MATCH_TOLERANCE) * this->spacing);
    auto below = static_cast<float>(this->knots.front().natural);
    for (const ValueScaleKnot &knot : this->knots) {
      if (static_cast<float>(knot.natural) <= value + STEP_MATCH_TOLERANCE)
        below = static_cast<float>(knot.natural);
    }
    return below;
  }
  /// @return The lowest step that is not below `value` (`value` lies from the lowest to the highest step).
  [[nodiscard]] float at_or_above(float value) const {
    const float below = this->at_or_below(value);
    if (std::fabs(below - value) < STEP_MATCH_TOLERANCE)
      return below;
    if (this->knots.empty())
      return below + this->spacing;
    for (const ValueScaleKnot &knot : this->knots) {
      if (static_cast<float>(knot.natural) > below)
        return static_cast<float>(knot.natural);
    }
    return below;
  }
};

/// The steps a write side's target takes, or nullopt when it takes any value.
std::optional<TargetSteps> target_steps(const DeviceReadingRow &row, const ValueWrite &write) {
  if (const auto *target = std::get_if<RegisterWrite>(&write.target)) {
    const std::optional<ValueForm> form = device_register_form(target->fn);
    if (!form || form->codec != ValueCodec::SCALED_BYTE || form->scale.size() < 2)
      return std::nullopt;
    return TargetSteps{.knots = form->scale};
  }
  const auto *source = std::get_if<StatusMainParameterSource>(&row.source);
  if (std::holds_alternative<MainParameterWrite>(write.target) && source != nullptr && source->knots.size() >= 2)
    return TargetSteps{.knots = source->knots};
  if (std::holds_alternative<MainParameterWrite>(write.target) && source != nullptr && source->range &&
      write.rounding.step && *write.rounding.step > 0.0F)
    return TargetSteps{.first = source->range->min, .last = source->range->max, .spacing = *write.rounding.step};
  return std::nullopt;
}

/// What a value becomes under the rounding policy, or the refusal that stops it.
/// @param steps The steps of the target.
/// @param rounding The policy.
/// @param value The value asked for.
/// @param[out] rounded The value to write.
/// @return NONE when `rounded` is to be written, else the reason it is not.
ValueWriteRefusal round_to_step(const TargetSteps &steps, RoundingPolicy policy, float value, float &rounded) {
  if (!std::isfinite(value))
    return ValueWriteRefusal::UNENCODABLE;
  if (value < steps.lowest() - STEP_MATCH_TOLERANCE || value > steps.highest() + STEP_MATCH_TOLERANCE)
    return ValueWriteRefusal::OUT_OF_RANGE;
  const float below = steps.at_or_below(value);
  const float above = steps.at_or_above(value);
  if (std::fabs(below - value) < STEP_MATCH_TOLERANCE) {
    rounded = below;
    return ValueWriteRefusal::NONE;
  }
  switch (policy) {
    case RoundingPolicy::EXACT:
      return ValueWriteRefusal::OFF_STEP;
    case RoundingPolicy::DOWN:
      rounded = below;
      break;
    case RoundingPolicy::UP:
      rounded = above;
      break;
    case RoundingPolicy::NEAREST:
      // Halfway between two steps the higher one, as std::round() takes a half.
      rounded = (value - below) < (above - value) ? below : above;
      break;
  }
  return ValueWriteRefusal::NONE;
}

/// Whether the device's reading lets the guard's write through: a reading that has not been read does.
bool guard_allows(const IoDevice &dev, const WriteGuard &guard, uint8_t zone) {
  const int wire = reading_wire(dev, reading_in_zone(guard.reading, zone));
  if (wire < 0)
    return true;
  switch (guard.test) {
    case WriteGuardTest::EQUALS:
      return std::cmp_equal(wire, guard.value);
    case WriteGuardTest::HAS_BIT:
      return (static_cast<uint16_t>(wire) & guard.value) == guard.value;
  }
  return false;
}

}  // namespace

namespace {

/// The plan of a write of one entry of the device's data object (ADR 0152). The entry's own form judges and encodes
/// the value; the bytes themselves are built by create_transfer_write_block() from the same form, so a value the plan
/// takes is a value the block carries.
ValueWritePlan plan_transfer_entry_write(const TransferWriteEntry &entry, float value) {
  ValueWritePlan plan;
  std::array<uint8_t, TRANSFER_BLOCK_SIZE> bytes{};
  const size_t length = encode_value(entry.form, value, bytes);
  if (length == 0 || length != entry.length) {
    plan.refusal = std::isfinite(value) ? ValueWriteRefusal::OUT_OF_RANGE : ValueWriteRefusal::UNENCODABLE;
    return plan;
  }
  plan.refusal = ValueWriteRefusal::NONE;
  plan.transfer_entry = entry;
  plan.transfer_value = value;
  return plan;
}

/// The plan of a main-parameter EXECUTE: the value encoded over the range its row's read side decodes over, or, for a
/// row with fixed targets, the main parameter of the step the value was rounded to.
ValueWritePlan plan_main_parameter_write(const DeviceReadingRow &row, const ValueWrite &write, float written) {
  ValueWritePlan plan;
  const auto *source = std::get_if<StatusMainParameterSource>(&row.source);
  if (source == nullptr || !source->range) {
    plan.refusal = ValueWriteRefusal::UNENCODABLE;
    return plan;
  }
  if (!source->knots.empty()) {
    const auto knot = std::ranges::find_if(source->knots, [written](const ValueScaleKnot &candidate) {
      return std::fabs(static_cast<float>(candidate.natural) - written) < STEP_MATCH_TOLERANCE;
    });
    if (knot == source->knots.end()) {
      plan.refusal = ValueWriteRefusal::UNENCODABLE;
      return plan;
    }
    plan.refusal = ValueWriteRefusal::NONE;
    plan.main_parameter = knot->raw;
    plan.before = write.before;
    return plan;
  }
  switch (encode_temperature_target({source->range->min, source->range->max}, written, plan.main_parameter)) {
    case HeatingRefusal::NONE:
      plan.refusal = ValueWriteRefusal::NONE;
      plan.before = write.before;
      break;
    case HeatingRefusal::OUT_OF_RANGE:
      plan.refusal = ValueWriteRefusal::OUT_OF_RANGE;
      break;
    default:
      plan.refusal = ValueWriteRefusal::UNENCODABLE;
      break;
  }
  return plan;
}

/// plan_value_write() before the value names are judged.
ValueWritePlan plan_value_write_of_row(const IoDevice &dev, const DeviceReadingRow &row, float value, uint8_t zone) {
  if (!row.write || !reading_row_serves_zone(row, zone))
    return {};
  const ValueWrite &write = *row.write;
  // Only a data-object entry is written per zone, and only where the distance between two zones is known.
  const auto *entry_target = std::get_if<TransferEntryWrite>(&write.target);
  if (zone > 1 && (entry_target == nullptr || entry_target->zone_distance == 0))
    return {};
  ValueWritePlan plan;
  if (write.guard && !guard_allows(dev, *write.guard, zone)) {
    plan.refusal = ValueWriteRefusal::GUARD;
    return plan;
  }
  // A value between the steps of a stepped target is rounded or refused before anything judges it.
  float written = value;
  if (const std::optional<TargetSteps> steps = target_steps(row, write)) {
    const ValueWriteRefusal refusal = round_to_step(*steps, write.rounding.policy, value, written);
    if (refusal != ValueWriteRefusal::NONE) {
      plan.refusal = refusal;
      return plan;
    }
  }
  if (const auto *target = std::get_if<RegisterWrite>(&write.target)) {
    // The register's own row judges and encodes the value (ADR 0105), so a value the register refuses never leaves.
    // A register bounded by a maximum the device reported is refused above it, and while the device has reported none.
    const ValueWriteRefusal bound = register_limit_refusal(dev, target->fn, written);
    if (bound != ValueWriteRefusal::NONE) {
      plan.refusal = bound;
      return plan;
    }
    if (!heating_write_accepts(target->fn, written)) {
      plan.refusal = ValueWriteRefusal::REGISTER_RULE;
      return plan;
    }
    plan.refusal = ValueWriteRefusal::NONE;
    plan.register_fn = target->fn;
    plan.register_value = written;
    plan.before = write.before;
    return plan;
  }
  if (const auto *target = std::get_if<FunctionalParameterWrite>(&write.target)) {
    // A flag: 1 sets the on word, 0 the off word.
    if (written != 0.0F && written != 1.0F) {
      plan.refusal = ValueWriteRefusal::UNENCODABLE;
      return plan;
    }
    plan.refusal = ValueWriteRefusal::NONE;
    plan.functional_parameter = target->fp;
    plan.functional_word = written == 1.0F ? target->on_word : target->off_word;
    // The word that switches the flag off ends what the before-write set up, so it goes with the on word only.
    if (written == 1.0F)
      plan.before = write.before;
    return plan;
  }
  if (entry_target != nullptr) {
    TransferWriteEntry entry = entry_target->entry;
    entry.offset = transfer_zone_offset(entry.offset, zone, entry_target->zone_distance);
    return plan_transfer_entry_write(entry, written);
  }
  return plan_main_parameter_write(row, write, written);
}

}  // namespace

bool named_value_is_writable(const DeviceReadingRow &row, uint8_t value) {
  if (row.value_name == nullptr)
    return false;
  const char *name = row.value_name(value);
  if (name == nullptr)
    return false;
  // A row that names the values it writes (value_for_name) writes only the names it can write: a name it reads but
  // cannot write, such as a boiler mode the hub has no option for, is a state to show, not a value to send. (Two codes
  // may share a name, as a weather icon's pair does, so the name is judged, not the code.)
  return row.value_for_name == nullptr || row.value_for_name(name).has_value();
}

ValueWritePlan plan_value_write(const IoDevice &dev, const DeviceReadingRow &row, float value, uint8_t zone) {
  ValueWritePlan plan = plan_value_write_of_row(dev, row, value, zone);
  // A named reading takes only the values its row names, after every other rule has accepted it: a heater's mode row
  // names the modes that heater has.
  if (plan.refusal == ValueWriteRefusal::NONE && row.value_name != nullptr &&
      (!value_is_bounded_integer(value, UINT8_MAX) || !named_value_is_writable(row, static_cast<uint8_t>(value)))) {
    plan = ValueWritePlan{};
    plan.refusal = ValueWriteRefusal::UNNAMED;
  }
  return plan;
}

bool water_heater_away_in_force(const IoDevice &dev) {
  const int away = reading_wire(dev, DeviceReading::HOT_WATER_AWAY);
  if (std::cmp_not_equal(away, DHW_AWAY_FLAG_DATED))
    return away > 0;
  // A dated absence before its start still heats to its target.
  const std::optional<float> target = reading_value(dev, DeviceReading::HOT_WATER_TARGET);
  return target.has_value() && std::fabs(*target - DHW_ABSENCE_TARGET_C) < VALUE_TENTH_TOLERANCE;
}

WaterHeaterTargetRefusal water_heater_takes_target(std::optional<bool> request_away, const IoDevice &dev) {
  // The request's own away wins over what the heater reported: a request that starts away sends no target, one that
  // ends it does. An absence counts once it is in force (a dated one only between its dates); a heater not read yet
  // is not away.
  const bool away = request_away.value_or(water_heater_away_in_force(dev));
  if (away)
    return WaterHeaterTargetRefusal::AWAY;
  // Judged on the mode the heater holds, not on a mode that was asked for: a refused mode write leaves it where it
  // was. A mode that has been read implies the heater has been read, so a heater not read yet takes a target.
  if (reading_wire(dev, DeviceReading::HOT_WATER_MODE) == static_cast<int>(DhwMode::AUTO))
    return WaterHeaterTargetRefusal::AUTOMATIC_MODE;
  return WaterHeaterTargetRefusal::NONE;
}

std::optional<ValueRange> value_write_range(const DeviceReadingRow &row) {
  if (!row.write)
    return std::nullopt;
  if (const auto *target = std::get_if<RegisterWrite>(&row.write->target)) {
    const std::optional<ValueForm> form = device_register_form(target->fn);
    if (form && form->codec == ValueCodec::SCALED_BYTE && form->scale.size() >= 2) {
      return ValueRange{static_cast<float>(form->scale.front().natural),
                        static_cast<float>(form->scale.back().natural)};
    }
    return heating_write_range(target->fn);
  }
  if (const auto *target = std::get_if<TransferEntryWrite>(&row.write->target))
    return target->entry.form.write_range;
  const auto *source = std::get_if<StatusMainParameterSource>(&row.source);
  if (std::holds_alternative<MainParameterWrite>(row.write->target) && source != nullptr)
    return source->range;
  return std::nullopt;
}

std::optional<float> value_write_step(const DeviceReadingRow &row) {
  if (!row.write)
    return std::nullopt;
  const std::optional<TargetSteps> steps = target_steps(row, *row.write);
  if (!steps)
    return std::nullopt;
  if (steps->knots.empty())
    return steps->spacing;
  // Knots that are not all the same distance apart have no single step to offer.
  const float spacing = static_cast<float>(steps->knots[1].natural) - static_cast<float>(steps->knots[0].natural);
  for (size_t i = 2; i < steps->knots.size(); ++i) {
    const float gap = static_cast<float>(steps->knots[i].natural) - static_cast<float>(steps->knots[i - 1].natural);
    if (std::fabs(gap - spacing) >= STEP_MATCH_TOLERANCE)
      return std::nullopt;
  }
  return spacing;
}

std::vector<float> value_write_steps(const DeviceReadingRow &row) {
  std::vector<float> values;
  if (!row.write)
    return values;
  const std::optional<TargetSteps> steps = target_steps(row, *row.write);
  if (!steps)
    return values;
  if (!steps->knots.empty()) {
    for (const ValueScaleKnot &knot : steps->knots)
      values.push_back(static_cast<float>(knot.natural));
    return values;
  }
  for (size_t i = 0; steps->first + (static_cast<float>(i) * steps->spacing) <= steps->last + STEP_MATCH_TOLERANCE; ++i)
    values.push_back(steps->first + (static_cast<float>(i) * steps->spacing));
  return values;
}

bool reading_row_serves_zone(const DeviceReadingRow &row, uint8_t zone) {
  if (zone <= 1)
    return true;
  if (row.scope != ReadingScope::ZONE)
    return false;
  if (const auto *source = std::get_if<DataObjectSource>(&row.source))
    return source->zone_distance != 0;
  return false;
}

ReadingRef reading_in_zone(DeviceReading reading, uint8_t zone) {
  const DeviceReadingRow *row = find_device_reading(reading);
  return {reading, row != nullptr && row->scope == ReadingScope::ZONE ? zone : static_cast<uint8_t>(1)};
}

std::string reading_label(const DeviceReadingRow &row, uint8_t zone) {
  std::string label = row.name;
  if (zone > 1)
    label += " (zone " + std::to_string(zone) + ")";
  return label;
}

uint16_t data_object_offset(const DataObjectSource &source, uint8_t zone) {
  return transfer_zone_offset(source.offset, zone, source.zone_distance);
}

ScopedReadingTable::ScopedReadingTable(std::span<const DeviceReadingRow> rows) : previous_(active_table) {
  active_table = rows;
}

ScopedReadingTable::~ScopedReadingTable() { active_table = previous_; }

bool store_register_reply(IoDevice &dev, DeviceRegister fn, std::span<const uint8_t> value_bytes) {
  // A device that has the register's name but none of its values answers a pattern, which gives every reading no value.
  if (register_reply_is_no_value(fn, value_bytes))
    return false;
  bool stored = false;
  for_each_register_reading(fn, [&](const DeviceReadingRow &row, const RegisterSource &source) {
    if (const std::optional<float> value = decode_register_source(source, value_bytes)) {
      store_reading(dev, row.reading, *value);
      stored = true;
    }
  });
  return stored;
}

bool clear_register_reading(IoDevice &dev, DeviceRegister fn) {
  bool found = false;
  for_each_register_reading(fn, [&](const DeviceReadingRow &row, const RegisterSource &) {
    clear_reading(dev, row.reading);
    found = true;
  });
  return found;
}

void ask_register_reading(IoDevice &dev, DeviceRegister fn) {
  for_each_register_reading(
      fn, [&](const DeviceReadingRow &row, const RegisterSource &) { ask_reading(dev, row.reading); });
}

bool register_reading_wanted(const IoDevice &dev, DeviceRegister fn) {
  const DeviceReadingRow *row = find_register_reading(fn);
  return row != nullptr && reading_asked(dev, row->reading) && !reading_absent(dev, row->reading);
}

void mark_register_reading_absent(IoDevice &dev, DeviceRegister fn) {
  for_each_register_reading(
      fn, [&](const DeviceReadingRow &row, const RegisterSource &) { mark_reading_absent(dev, row.reading); });
}

bool heating_register_due(DeviceRegister fn, const IoDevice &dev) {
  const DeviceReadingRow *row = find_register_reading(fn);
  const auto *source = row != nullptr ? std::get_if<RegisterSource>(&row->source) : nullptr;
  if (source == nullptr || !source->only_while)
    return true;
  return std::cmp_equal(register_wire(dev, source->only_while->fn), source->only_while->value);
}

bool clear_readings_read_only_while(DeviceRegister written, IoDevice &dev) {
  bool cleared = false;
  for (const DeviceReadingRow &row : active_table) {
    const auto *source = std::get_if<RegisterSource>(&row.source);
    if (source != nullptr && source->only_while && source->only_while->fn == written &&
        reading_value(dev, row.reading)) {
      clear_reading(dev, row.reading);
      cleared = true;
    }
  }
  return cleared;
}

}  // namespace home_io_control
}  // namespace esphome
