#pragma once

/// @file device_readings.h
/// @brief The named readings a device can show, the capability each needs and where each value comes from.
/// @ingroup hioc_devices
///
/// A reading is what the hub keeps of one value of a device: a heater's room temperature, its energy counter, the
/// minutes left of a towel dryer's run, the heating level its status reply reports, a water heater's water
/// temperature, a cover's rain state, sun level and battery. One table (DEVICE_READINGS in the
/// .cpp) lists every reading by name with its source and, for a reading an entity of the YAML can ask for, the
/// capability a device needs (DeviceFeature, ADR 0098). The source says how the value is obtained, so the kinds stay
/// apart and a new kind leaves the rows of the others alone:
///  - RegisterSource: one private register of a heater or a water heater, decoded with a ValueCodec
///    (proto_value_codecs.h), or one slice of it with a codec of its own; optionally only while another register
///    holds a value;
///  - StatusMainParameterSource: the main parameter of a status reply, as a heating level, a temperature (over the
///    device's range, a range of the row's own, or one of a few fixed values) or a flag that is on for one given value;
///  - StatusFunctionalParameterSource: one of the functional parameters FP9-FP16 of a status reply, as the whole word
///    or one two-bit field of it that equals a given value;
///  - DerivedSource: a value worked out from other readings (the minutes left of whichever run is active), with the
///    registers it needs polled;
///  - DataObjectSource: a slice of a device's data object, read on a schedule through a transfer recipe
///    (transfer_reader.h) and decoded with a ValueCodec, optionally only while the value lies in a valid range;
///  - EventSource: the data of a device event, the answer to an event subscription sent on a schedule (ADR 0064), a
///    slice of it decoded with a ValueForm;
///  - LimitationSource: the answer to a limitation read sent on a schedule (a window's rain protection);
///  - StatusBatterySource: the coarse battery level in byte 1 of a status reply.
///
/// A reading that is read on a schedule (data object, event, limitation) also says what its value becomes when the
/// reads keep missing (ReadingStale).
///
/// A row can also say how its value is written (DeviceReadingRow::write, ValueWrite): a register write, judged by
/// the register's own rule, a main-parameter EXECUTE over the row's range, or an EXECUTE that sets a functional
/// parameter to a fixed word, or the write of an entry of a data object (TransferEntryWrite, ADR 0152), with an
/// optional guard on another reading, a write sent ahead and a rounding policy for a target that takes only steps (ADR
/// 0110). The write side shares the read side's form, so a range or a scale exists once; an entry of a data object
/// carries a form of its own, because the device reads it with a marker byte and takes it without. Several rows may
/// play the same part of one reading (a water heater's target, whose range differs by model); the device's capabilities
/// select exactly one of them (device_reading_row()), and every such row is gated by a member of one capability group
/// (FeatureGroup).
///
/// Every value but a derived one is kept in the device record, by reading (DeviceReadingValues), since a read takes
/// seconds and answers later than the poll that asked, and a status reply answers without being asked for. What the
/// hub polls and what is shown stay separate: the registers the poll reads are derived from the rows
/// (reading_polled_registers(), device_poll_reads()), and every consumer (the climate card, the window sensor, the
/// reading entities) reads through reading_value(), wherever the source keeps the value. The YAML key and the Home
/// Assistant metadata of a reading (its entity, unit, device class, and the name of a companion entity made for it)
/// are not here: the codegen mirror (device_tables.py `DEVICE_READINGS`) carries them, checked against this table by
/// name, capability, source kind, registers and value kind (tests/sync/device_features_sync_test.cpp). What stays in
/// C++ is what the entity needs at run time: the names of a named value (`value_name`).
///
/// Outside the table, with the reason: the model-name register (text, logged once), the registers the hub only logs
/// (PAIRED_DEVICES, SETPOINT_BLOCK), the raw probes (`register_00`, `register_01`, `read_object`; raw by design), and a
/// cover's position, tilt and remaining time (fields of the status frame the cover entity shows, not readings of a
/// register).

#include "proto_constants.h"
#include "device_features.h"
#include "device_model.h"
#include "proto_frame.h"
#include "device_heating.h"
#include "device_transfer_tables.h"
#include "proto_value_codecs.h"

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace esphome {
namespace home_io_control {

/// @brief One named reading. Adding one is an enumerator before COUNT, its row in the table and its entry in the
/// codegen mirror.
enum class DeviceReading : uint8_t {
  CENTRAL_HEATING_MODE,     ///< 1 while a mixed towel dryer runs on central heating (its element stays off); read
                            ///< only, set on the dryer's panel.
  OCCUPANCY_DETECTION,      ///< The heater's occupancy detection setting; a writable setting.
  OCCUPANCY,                ///< Someone detected in the room.
  ROOM_OCCUPANCY,           ///< A towel dryer's presence sensor sees someone in the room.
  ROOM_HUMIDITY,            ///< The relative humidity a towel dryer's room sensor measures, percent.
  ROOM_SENSOR_TEMPERATURE,  ///< The temperature a towel dryer's room sensor measures, degrees; not the heater's own
                            ///< ROOM_TEMPERATURE.
  ROOM_LIGHT_LEVEL,         ///< The light level a towel dryer's room sensor measures, on the dryer's own scale.
  OPEN_WINDOW_DETECTION,    ///< The heater's open-window detection setting; a writable setting.
  ENERGY_TOTAL,             ///< The energy the heater has counted, whole kWh.
  BOOST_DURATION,           ///< The boost duration set on a towel dryer, minutes.
  DRYING_DURATION,          ///< The duration of the last drying run a towel dryer started, minutes.
  BOOST_DURATION_LIMIT,     ///< The maximum a towel dryer reports with its boost duration, minutes; a write above it is
                            ///< refused.
  DRYING_DURATION_LIMIT,    ///< The maximum a towel dryer reports with its drying duration, minutes; a write above it
                            ///< is refused.
  BOOST_REMAINING,          ///< Minutes left of a running boost; read only while a boost runs.
  DRYING_REMAINING,         ///< Minutes left of a running drying run; read only while it runs.
  REMAINING_TIME,           ///< Minutes left of whichever run is active, 0 with none (derived).
  ROOM_TEMPERATURE,         ///< The room temperature the heater measures, degrees; NaN on a sensor fault.
  SETPOINT,                 ///< The comfort setpoint the heater holds, degrees.
  MAX_SETPOINT,             ///< The highest setpoint the heater accepts, degrees.
  MODE,                     ///< The heater's operating mode (HeatingMode).
  REGULATOR_STATE,          ///< The regulator's state (HeatingRegulatorState).
  WINDOW_OPEN,              ///< The heater's window sensor, 1 open and 0 closed.
  TOWEL_MODE,               ///< A towel dryer's mode (TowelDryerMode).
  TEMPORARY_STATE,          ///< A towel dryer's temporary state, the timed run it is in (HeatingTemporaryState).
  WORKING_RATE,             ///< The share of the time the element heats, 0-100 %.
  TOWEL_TEMPERATURE_IN_FORCE,  ///< The temperature a towel dryer holds right now, degrees.
  TEMPERATURE_IN_FORCE,        ///< The temperature a radiator holds right now, degrees.
  DEROGATED_SETPOINT,          ///< A heater's temporary override of its programme, degrees; 0 while none is active.
  NIGHT_LIGHT,                 ///< A heater's night light, 1 on and 0 off.
  NIGHT_LIGHT_BRIGHTNESS,      ///< The night light's brightness register as a percentage, 0-100.
  HEATING_LEVEL,               ///< The heating level, or setpoint alias, a heater's status reply reports (low byte).
  STATUS_SETPOINT,             ///< The setpoint a status reply reports, degrees, rounded to tenths: a temperature
                               ///< heater's setpoint (the target field of the reply).
  STATUS_ROOM_TEMPERATURE,     ///< The room temperature a temperature heater's status reply reports (the current field
                               ///< of the reply), degrees, rounded to tenths, on the scale of STATUS_SETPOINT.
                               ///< \todo Untested: no thermostat or heat pump has reported it on hardware.
  HOT_WATER_TEMPERATURE,       ///< A water heater's water temperature, degrees.
  HOT_WATER_MODE,              ///< A water heater's operating mode (DhwMode).
  HOT_WATER_TARGET,            ///< A water heater's target temperature, degrees, from the main parameter of its status
                               ///< reply; the row the device's capabilities select holds its range.
  HOT_WATER_HEATING,           ///< The water heater heats at all (heat pump, element or both), worked out from the
                               ///< bytes of its heating register in the layout its capabilities name.
  HOT_WATER_ELECTRIC_BACKUP,   ///< The water heater's electric element runs.
  HOT_WATER_HEAT_PUMP,         ///< The water heater's heat pump runs, worked out like HOT_WATER_HEATING.
  HOT_WATER_HEATING_FIRST_BYTE,  ///< Byte 0 of a water heater's heating register: whether it heats at all, or with
                                 ///< DeviceFeature::HOT_WATER_HEAT_PUMP_FIRST_BYTE whether its heat pump runs. Read
                                 ///< for HOT_WATER_HEATING and HOT_WATER_HEAT_PUMP, never shown.
  HOT_WATER_HEAT_PUMP_BYTES,     ///< Bytes 3 and 4 of a water heater's heating register, set while its heat pump runs
                                 ///< (DeviceFeature::HOT_WATER_REPORTS_HEAT_PUMP). Read for HOT_WATER_HEAT_PUMP, never
                                 ///< shown.
  HOT_WATER_BOOST_DURATION,      ///< A water heater's boost duration register. Logged, never a state.
  HOT_WATER_AWAY_DURATION,       ///< A water heater's away duration register, days. Logged, never a state.
  HOT_WATER_ENERGY,              ///< The energy a water heater has consumed since installation, kWh.
  HOT_WATER_BRAND,               ///< The brand letter of a water heater. Logged once.
  HOT_WATER_CAPABILITIES,        ///< The operating-mode capabilities a water heater reports (FP15 word).
  HOT_WATER_BOOST,               ///< A water heater's boost is on, as its operating-mode word (FP16) reports it.
  HOT_WATER_AWAY,                ///< A water heater's away mode is on, as its operating-mode word (FP16) reports it.
  RAIN,                        ///< A window's rain protection, 1 while its minimum limit is rain-sized and 0 below it.
  SUN_LEVEL,                   ///< The sun on a solar cover's panel, lux (an estimate, SUN_VALUE_LUX_PER_STEP).
  BATTERY_LEVEL,               ///< A battery-powered cover's charge level, percent, from its event.
  BATTERY_STATE,               ///< A cover's coarse battery level from its status reply (BatteryState).
  BATTERY_LOW,                 ///< 1 while a cover reports a low battery and 0 while it reports another level.
  HEAT_PUMP_HEATING_ENERGY,    ///< The energy an Atlantic heat pump has counted for heating, whole kWh.
  HEAT_PUMP_HOT_WATER_ENERGY,  ///< The energy an Atlantic heat pump has counted for hot water, whole kWh.
  HEAT_PUMP_TOTAL_ENERGY,      ///< The energy an Atlantic heat pump has counted in total, whole kWh.
  HEAT_PUMP_COOLING_ENERGY,    ///< The energy an Atlantic heat pump has counted for cooling, whole kWh.
  HEAT_PUMP_OUTDOOR_TEMPERATURE,  ///< The outdoor temperature an Atlantic heat pump measures, degrees.
  HOT_WATER_HEATING_POWER,        ///< The power an electric storage water heater draws now, watts.
  HOT_WATER_SHOWERS_AVAILABLE,    ///< The showers of hot water an electric storage water heater holds now.
  HOT_WATER_SHOWERS_TARGET,       ///< The showers an electric storage water heater heats for.
  HOT_WATER_SHOWERS_LOWEST,       ///< The lowest count an electric storage water heater takes in manual mode.
  HOT_WATER_SHOWERS_HIGHEST,      ///< The highest count an electric storage water heater takes in manual mode.
  /// The icon code of a towel dryer's weather display, 0-20 where it names an icon (a higher code is held as read
  /// and has no name); a named, writable setting.
  WEATHER_CONDITION,
  /// The forecast minimum of a towel dryer's weather display, whole degrees; a writable setting.
  WEATHER_MIN_TEMPERATURE,
  /// The forecast maximum of a towel dryer's weather display, whole degrees; a writable setting.
  WEATHER_MAX_TEMPERATURE,
  ATLANTIC_ZONE_TEMPERATURE,  ///< The temperature a zone of an Atlantic heat pump or boiler reports, degrees.
  ATLANTIC_HEATING_TARGET,    ///< The temperature a zone of an Atlantic heat pump or boiler heats to now, degrees.
  ATLANTIC_COMFORT_TARGET,    ///< The comfort temperature a zone of an Atlantic heat pump or boiler is set to, degrees.
  ATLANTIC_ECO_TARGET,        ///< The eco temperature a zone of an Atlantic heat pump or boiler is set to, degrees.
  ATLANTIC_HOT_WATER_TARGET,  ///< The temperature an Atlantic heat pump or boiler heats hot water to, whole degrees.
  BOILER_HEATING_MODE,        ///< The heating mode an Atlantic boiler's zone is set to (BoilerHeatingMode); a named,
                              ///< writable setting.
  BOILER_HOT_WATER_COMFORT_TARGET,  ///< The comfort temperature an Atlantic boiler heats hot water to, whole degrees; a
                                    ///< writable setting.
  BOILER_HOT_WATER_ECO_TARGET,      ///< The eco temperature an Atlantic boiler heats hot water to, whole degrees; a
                                    ///< writable setting.
  BOILER_TOTAL_ENERGY,              ///< The total gas energy an Atlantic boiler has counted, whole kWh.
  BOILER_HEATING_ENERGY,            ///< The gas energy an Atlantic boiler has counted for heating, whole kWh.
  BOILER_HOT_WATER_ENERGY,          ///< The gas energy an Atlantic boiler has counted for hot water, whole kWh.
  BOILER_HEATING_PERIOD,            ///< The period that an Atlantic boiler's zone heats in now (BoilerHeatingPeriod).
                                    ///< A named reading.
  BOILER_ERROR_CODE,                ///< The error code an Atlantic boiler reports, 0 while it reports none.
  BOILER_HOT_WATER_MODE,            ///< The hot-water mode that an Atlantic boiler is set to (BoilerHotWaterMode). A
                                    ///< named, writable setting.
  BOILER_HOT_WATER,                 ///< 1 while an Atlantic boiler's hot water is on, 0 while it is off. A writable
                                    ///< setting.
  BOILER_HOT_WATER_BOOST,           ///< 1 while an Atlantic boiler's hot-water boost is on. A writable setting.
  BOILER_HEATING,                   ///< 1 while an Atlantic boiler's zone heats, 0 while its heating is off. A writable
                                    ///< setting.
  HEAT_PUMP_HOT_WATER_COMFORT_TARGET,  ///< The saved Comfort target for an Atlantic heat pump's hot water, degrees.
  HEAT_PUMP_HOT_WATER_ECO_TARGET,      ///< The saved Eco target for an Atlantic heat pump's hot water, degrees.
  HOT_WATER_TOP_TEMPERATURE,  ///< The water temperature at the top of an Atlantic Calypso Split V2's tank, degrees.
  HOT_WATER_AIR_TEMPERATURE,  ///< The inlet air temperature of an Atlantic Calypso's heat pump, degrees.
  HOT_WATER_HEAT_PUMP_HOURS,  ///< The hours an Atlantic Calypso's heat pump has run, whole hours.
  HOT_WATER_ELECTRIC_BACKUP_HOURS,   ///< The hours an Atlantic Calypso's electric element has run, whole hours.
  HOT_WATER_EVAPORATOR_TEMPERATURE,  ///< The temperature at the evaporator of an Atlantic Calypso heat pump, degrees.
  BOILER_OVERRIDE_TARGET,            ///< The temperature that an Atlantic boiler's zone heats to during an override,
                                     ///< degrees. A writable setting.
  BOILER_OVERRIDE,                   ///< 1 while an override runs in an Atlantic boiler's zone. A writable setting.
  BOILER_ZONE_COUNT,                 ///< The number of zones an Atlantic boiler reports.
  HOT_WATER_VOLUME,                  ///< The hot water a Thermor Malicio holds, as litres at 40 C.
  HOT_WATER_FAULT_CODE,              ///< The fault code a Thermor Malicio reports, 255 while it reports none.
  HOT_WATER_SECOND_TEMPERATURE,      ///< The water temperature of a Thermor Malicio's other tank, degrees.
  HOT_WATER_ANTI_LEGIONELLA,         ///< The anti-legionella setting of a water heater as it reports it: the cycles a
                                     ///< month on an Atlantic heat-pump water heater, 1 on a Thermor Malicio.
  HOT_WATER_TANK_SIZE,               ///< The size of an Atlantic heat-pump water heater's tank, litres.
  HOT_WATER_OPERATING_RANGE,         ///< The range a heat-pump water heater heats in (DhwOperatingRange): around the
                                     ///< clock, with the off-peak signal or in its heating slots. A named, writable
                                     ///< setting (ADR 0168).
  BOILER_OVERRIDE_TIME_LEFT,  ///< The minutes left of an override of an Atlantic boiler's zone, 0 while none runs.
  BOILER_OVERRIDE_DURATION,   ///< The hours that an override of an Atlantic boiler lasts, a setting the hub keeps
                              ///< and writes before each start.
  COUNT,                      ///< Number of readings; not a reading.
};

/// @brief One value the hub keeps of a device: a reading and, for a reading that belongs to a zone, which zone of the
/// unit (ADR 0176).
/// @details Zone 1 is the default and stands for a reading of the whole unit too, so a DeviceReading converts to the
///          zone-1 address and code that knows no zones names the reading alone. A schedule entry, a read in flight, a
///          read-back, a write step, an absent mark and a run length belong to one address.
struct ReadingRef {
  DeviceReading reading{DeviceReading::COUNT};  ///< The reading.
  uint8_t zone{1};                              ///< The zone, from 1.

  ReadingRef() = default;
  /// @param reading_of The reading.
  /// @param zone_of The zone, from 1.
  // NOLINTNEXTLINE(google-explicit-constructor,hicpp-explicit-conversions): a reading is its zone-1 address
  constexpr ReadingRef(DeviceReading reading_of, uint8_t zone_of = 1) : reading(reading_of), zone(zone_of) {}

  bool operator==(const ReadingRef &) const = default;
};

/// @brief Whether a reading is one value of the whole unit or one of each of its zones (ADR 0176).
enum class ReadingScope : uint8_t {
  UNIT,  ///< One value for the unit.
  ZONE,  ///< One value for each zone.
};

/// @brief The heating modes an Atlantic boiler's zone reports (ADR 0152).
/// @details The hub names and writes comfort, eco, internal scheduling and stop. The other values are named in the
///          boiler owner's table of the entry in issue #281; no write of them has been captured, so the hub only reads
///          them: the select shows a zone in one of them as BOILER_HEATING_MODE_OTHER and the hub logs the value.
enum class BoilerHeatingMode : uint8_t {
  MANUAL = 0,               ///< Manual. Read only.
  COMFORT = 1,              ///< Heats to the comfort target.
  ECO = 2,                  ///< Heats to the eco target.
  INTERNAL_SCHEDULING = 3,  ///< Follows the boiler's own weekly programme.
  EXTERNAL_SCHEDULING = 4,  ///< External scheduling. Read only.
  AUTO = 5,                 ///< Auto. Read only.
  ABSENCE = 6,              ///< Absence. Read only.
  STOP = 7,                 ///< Heating is stopped.
};

/// @brief The periods that an Atlantic boiler's zone reports heating in. Any other value reads as
///        BOILER_HEATING_MODE_OTHER.
enum class BoilerHeatingPeriod : uint8_t {
  STOP = 0,        ///< Heating is stopped.
  COMFORT = 1,     ///< The zone heats to the comfort target.
  ECO = 2,         ///< The zone heats to the eco target.
  DEROGATION = 7,  ///< The zone heats to a temporary target, set on the room thermostat or in the vendor app.
                   ///< \todo Not yet read from the hub: the value rests on the boiler owner's report in issue #281.
};

/// @brief The hot-water modes of an Atlantic boiler that the hub names and writes.
/// @details The boiler's hot-water mode byte has further values, named in the boiler owner's table of the entry in
///          issue #281 (manual 0, peak and off-peak times 2, external scheduling 4, peak and off-peak scheduling 5).
///          The hub does not write them, and they show as BOILER_HEATING_MODE_OTHER.
enum class BoilerHotWaterMode : uint8_t {
  COMFORT = 1,              ///< Heats hot water to the hot-water comfort target.
  INTERNAL_SCHEDULING = 3,  ///< Follows the boiler's own weekly programme.
  STOP = 6,                 ///< Hot water is not heated.
  ECO = 7,                  ///< Heats hot water to the hot-water eco target.
};

/// The name that every other mode or period value of a boiler shows as. A select lists it as an option, but the hub
/// never writes it: choosing it sends nothing.
inline constexpr const char *BOILER_HEATING_MODE_OTHER = "other";

static_assert(static_cast<size_t>(DeviceReading::COUNT) <= DeviceReadingValues::SLOTS,
              "every reading needs a slot in DeviceReadingValues; raise SLOTS");

/// @brief A reading another register must show for a register read to run.
struct HeatingReadCondition {
  DeviceRegister fn;  ///< The register whose stored reading decides; an integer register.
  uint8_t value;      ///< The value `fn` must hold.
};

/// @brief A slice of a register's value, with a codec of its own: the register holds several facts in different bytes.
struct RegisterPart {
  uint8_t first;          ///< Index of the first byte of the slice in the value bytes.
  uint8_t length;         ///< Number of bytes of the slice; the reading has no value when the reply is shorter.
  ValueCodec codec;       ///< How the slice maps onto a number.
  uint16_t max_value{0};  ///< Highest value of a bounded codec (decode_value()); ignored by the other codecs.
};

/// @brief A reading that is one register of a heater or a water heater, or a part of it.
/// @details Several readings may name the same register, each with its own part: one read of the register stores
///          them all (store_register_reply()). A reading without a part is the register's value, decoded with the
///          register's codec.
struct RegisterSource {
  DeviceRegister fn;  ///< The register; its codec is the register table's.
  std::optional<HeatingReadCondition> only_while =
      std::nullopt;  ///< When set, the register is read only while this holds (the minutes left of a run, only
                     ///< while that run is on).
  std::optional<RegisterPart> part =
      std::nullopt;  ///< When set, the reading is this slice of the value, not the register's own value.
};

/// @brief How a status reply's main parameter becomes a reading.
enum class StatusValueForm : uint8_t {
  LEVEL,        ///< The low byte, when the high byte is the prefix of the heater's profile (a heating level or an
                ///< alias): HeatingProfile::mp_prefix.
  TEMPERATURE,  ///< A temperature encoded over the device's range (IoDevice::temperature_range_min_c and `_max_c`).
  EQUALS,       ///< A flag: 1 when the main parameter is StatusMainParameterSource::equals, 0 for any other value.
};

/// @brief A reading that is the main parameter of a status reply of a heater commanded with an EXECUTE.
/// @details Not read by a poll of its own: the status read answers it, and the hub's status decoder
///          (apply_heating_main_parameter(), apply_register_heater_status_reply(), apply_dhw_status_reply()) stores it.
///          The two bytes are decoded with ValueCodec::U16_BE and `form` says what they mean. A device that answers no
///          status read (DeviceFeature::NO_STATUS_READ) never gets one. The reply holds the parameter twice, as a
///          target and as a current value; the status decoder picks the field, the row only says how its bytes read.
struct StatusMainParameterSource {
  StatusValueForm form;  ///< What the main parameter means for this reading.
  /// StatusValueForm::TEMPERATURE: the range the temperature is encoded over, a product fact of the row. Without it
  /// the device's range applies (device_temperature_range(): the YAML range or a profile's fixed one). The write side
  /// of the row (MainParameterWrite) encodes over the same range.
  std::optional<ValueRange> range = std::nullopt;
  uint16_t equals{0};  ///< StatusValueForm::EQUALS: the main parameter that reads as 1.
  /// StatusValueForm::TEMPERATURE: the only main parameters that are a target, each as `raw`, with its temperature as
  /// `natural` (a heater that has a few fixed targets and fits no scale). A main parameter that is none of them is no
  /// value, and the write side (MainParameterWrite) sends the `raw` of the step it rounds to. Empty: the temperature
  /// is encoded over the range.
  // The initializer keeps -Wmissing-field-initializers quiet for every row that names none.
  std::span<const ValueScaleKnot> knots{};  // NOLINT(readability-redundant-member-init)
  /// StatusValueForm::TEMPERATURE on a water heater: the fixed target its automatic mode heats to, which the main
  /// parameter does not carry then (it repeats the last manual step, or holds another value). Shown as the target in
  /// automatic mode outside an absence; never written. Without it a water heater shows no target in automatic mode.
  std::optional<float> automatic_target = std::nullopt;
};

/// @brief How a functional parameter of a status reply becomes a reading.
enum class StatusParameterForm : uint8_t {
  WORD,          ///< The whole 16-bit value.
  FIELD_EQUALS,  ///< A two-bit field of the value, shifted by StatusFunctionalParameterSource::shift: 1 when the field
                 ///< equals StatusFunctionalParameterSource::equals, 0 for any other value.
};

/// @brief A reading that is one of the functional parameters FP9-FP16 of a status reply.
/// @details Not read by a poll of its own: the status read that asked for the parameter answers it, and the status
///          decoder (store_status_parameter_readings()) stores it.
struct StatusFunctionalParameterSource {
  uint8_t fp;                ///< The functional parameter, 9-16.
  StatusParameterForm form;  ///< What the value means for this reading.
  uint8_t shift{0};          ///< FIELD_EQUALS: lowest bit of the field.
  uint8_t equals{0};         ///< FIELD_EQUALS: the value of the field (0-3) that reads as 1.
};

/// @brief A reading worked out from other readings of the same device.
struct DerivedSource {
  std::optional<float> (*value)(const IoDevice &);  ///< The value now, or nullopt while it cannot be told.
  std::span<const DeviceRegister> polls;            ///< The registers the poll must read for `value` to know.
  ValueCodec codec{ValueCodec::NONE};               ///< What kind of number `value` gives: BINARY for a flag, which
                                                    ///< a binary sensor shows; NONE for any other number.
};

/// @brief The recipe a data-object read uses instead of the row's own on a device with a capability.
/// @details One entry of an appliance family's data object can be read from two kinds whose recipes differ only in the
///          offsets they allow; the row then names one recipe and the capability that selects the other.
struct RecipeOverride {
  DeviceFeature feature;  ///< The capability a device has that is read through `recipe`.
  uint8_t recipe;         ///< Row of the transfer recipe table.
};

/// @brief The table that holds one reading of all zones of a unit, beside the single entry of each zone (ADR 0177).
/// @details The bytes ahead of zone 1 belong to every zone: an Atlantic table has one value marker there, where the
///          single entry of a zone has its own (`80 00 BE 00 D5` is 19.0 and 21.3 degrees, issue #244). Those bytes
///          followed by the zone's own are what the single entry holds, so slice, codec, range and no-value answer of
///          the row apply to both.
struct DataObjectTable {
  uint16_t offset;     ///< Offset the object is opened at for the table; one the recipe allows.
  uint8_t first;       ///< Index of the first byte of zone 1; the bytes ahead of it are shared by all zones.
  uint8_t zone_bytes;  ///< Bytes from one zone to the next.
};

/// @brief A reading that is a slice of a data object of the device, read on a schedule.
/// @details The read is one TransferReader read of `recipe` (see data_object_recipe()) at `offset` (a row of the
///          recipe table the reader holds, and an offset that recipe allows); the value is `codec` applied to the
///          bytes `first` to `first + length - 1` of what came back. The hub keeps it in IoDevice::reading_values.
struct DataObjectSource {
  uint8_t recipe;      ///< Row of the transfer recipe table (TRANSFER_RECIPES in production).
  uint16_t offset;     ///< Offset the object is opened at; one the recipe allows.
  uint8_t first;       ///< Index of the first byte of the slice in the data read.
  uint8_t length;      ///< Number of bytes of the slice; at least what the codec reads.
  ValueCodec codec;    ///< How the slice maps onto a number.
  uint16_t max_value;  ///< Highest value of a bounded codec (decode_value()); 0 for the others.
  /// How far apart the entries of two zones are: zone n is read at `offset + (n - 1) * zone_distance`. 0 where the
  /// entries of further zones are not known, which refuses them.
  uint16_t zone_distance{0};
  /// The values the reading may take. A decoded value outside it is no usable value, a miss (ADR 0152). Without it
  /// every decoded value counts.
  std::optional<ValueRange> range = std::nullopt;
  /// The value the device answers when it has none (a stopped boiler's heating target of 0.0). It decodes as NaN, like
  /// a sensor fault (decode_value()): the device did answer, so the reading shows no state at once.
  std::optional<float> none_value = std::nullopt;
  /// The recipe of a device that has the override's capability, in place of `recipe`.
  std::optional<RecipeOverride> recipe_override = std::nullopt;
  /// The table a scheduled read takes the values of all zones from (ADR 0177). `offset`, the single entry, is still
  /// what a read-back after a write reads.
  std::optional<DataObjectTable> table = std::nullopt;
};

/// @brief The recipe a device reads a data-object reading through.
/// @param source The reading's source.
/// @param dev The device; its capabilities decide whether the source's override applies.
/// @return The override's recipe when `dev` has its capability, else `source.recipe`.
[[nodiscard]] uint8_t data_object_recipe(const DataObjectSource &source, const IoDevice &dev);

/// @brief A reading that is the data of a device event, the answer to an event subscription.
/// @details The hub sends the subscription again on every scheduled read (ADR 0064) and the device answers with the
///          event's current value in a CMD_STATUS_UPDATE, which is the reading and nothing else: it never reaches the
///          position decode. The answer is accepted only when it is that event, carries exactly `data_length` data
///          bytes and, where the row names one, starts with `type_byte`; any other shape is not decoded
///          (decode_event_reading()).
struct EventSource {
  uint16_t event;                    ///< The event the hub subscribes to and the answer carries (EVENT_LOCAL_SENSOR).
  uint8_t data_length;               ///< Exact number of event data bytes of the captured answer.
  std::optional<uint8_t> type_byte;  ///< The first event data byte, when the answer must carry a given one (the
                                     ///< sensor type of EVENT_LOCAL_SENSOR).
  uint8_t value_offset;              ///< Index in the event data of the first byte of the value.
  ValueForm form;                    ///< How the bytes from `value_offset` map onto a number.
  uint16_t factor{1};                ///< The decoded number is multiplied by this: natural units per step.
};

/// @brief A reading that is the answer to a limitation read (CMD_LIMITATION_STATUS_REQ), sent on a schedule.
/// @details The reply is accepted only inside the exchange that asked and never reaches the status decode, so the
///          read cannot move a device's position or target. The row's value is the rain flag the reply's value gives
///          (decisions::rain_from_limitation_reply()); a reply with a non-zero result code or a value that is not a
///          position is no value (ADR 0125).
struct LimitationSource {
  LimitationType type;  ///< Which limit the hub asks for.
};

/// @brief A reading that is the coarse battery level in byte 1 of a status reply (decode_battery_state()).
/// @details Not read by a poll of its own: a status reply that answers the hub's own request or an authenticated
///          status update of the device stores it, never an execute acknowledgement (its layout follows the request)
///          or an overheard frame (ADR 0022). A reply that shows no battery marks the reading absent.
struct StatusBatterySource {};

/// @brief Where a reading's value comes from. Rows of an existing kind are plain additions; a new kind is a further
/// alternative here with its branches wherever the table is walked by kind.
using ReadingSource = std::variant<RegisterSource, DerivedSource, DataObjectSource, StatusMainParameterSource,
                                   StatusFunctionalParameterSource, EventSource, LimitationSource, StatusBatterySource>;

/// @brief What becomes of a scheduled reading's value when its reads keep missing.
enum class ReadingStale : uint8_t {
  KEEP,  ///< The last value stays shown: a counter only grows, so an old value is still the best one.
  DROP,  ///< The value is dropped after PERIODIC_POLL_FAILURES_BEFORE_UNKNOWN misses in a row: a state that
         ///< changes (rain, sun, charge) is no longer known, and a shown "dry" must mean a reply said so.
};

/// @brief When a device's poll reads a reading by itself.
/// @details Which devices read it is decided by the row's capability or, for a row without one, by the heating
///          profile (heating_profile_reads()); this is the cadence on a device that does. Within one policy the
///          order of the rows is the order of the reads (device_poll_reads()). A reading read on a schedule of its own
///          (a data object, an event, a limitation) is never consulted by the heater poll.
enum class ReadingPoll : uint8_t {
  EVERY_POLL,           ///< Every poll; the first read that fails ends the poll and fails it.
  EVERY_POLL_MAY_MISS,  ///< Every poll, after the readings of EVERY_POLL; a miss keeps the earlier value and costs a
                        ///< read, not the poll (a setting the heater's own controller changes, a part a model may
                        ///< lack).
  ONCE_AFTER_BOOT,      ///< Until it holds a value; a property that changes rarely.
  WHEN_ASKED,           ///< Where an entity of the YAML declares the reading, until the heater answers it empty; a
                        ///< register that is read only while another holds a value is skipped, and its earlier
                        ///< value dropped, while it does not.
  NOT_POLLED,           ///< No heater poll reads it for its own sake: a status reply carries it, another reading it
                        ///< is derived from does, or the programme rule and a write's read-back read it.
};

/// @brief What a reading's number is, which decides the entity that shows it.
enum class ReadingValueKind : uint8_t {
  FLAG,    ///< 0 or 1: a binary sensor shows it, a switch shows and writes it.
  NAMED,   ///< A whole number with a name for each value the row knows (DeviceReadingRow::value_name): a text sensor.
  NUMBER,  ///< Any other number: a sensor.
};

/// @brief Which temperature of the climate card a reading serves, for a profile that shows it.
enum class CardUse : uint8_t {
  NONE,                 ///< No fixed role: the profile names the register (mode, preset, action, programme).
  CURRENT_TEMPERATURE,  ///< The card's current temperature (HeatingFeatures::current_temperature).
  TARGET_TEMPERATURE,   ///< The card's target and its bounds (HeatingFeatures::target_temperature).
};

/// @brief The two readings that say which register values a device has for the steps of a register's scale.
/// @details For a register that counts steps (ValueCodec::SCALED_BYTE) when devices of one kind count the same steps
///          from different numbers: the row's scale names the steps, and the range the device reports says which of its
///          own values the first step is (register_scale_shift()).
struct ReportedScaleRange {
  DeviceReading lowest;   ///< The device's register value for the first step of the scale.
  DeviceReading highest;  ///< The device's register value for the last step of the scale.
};

/// @brief A write target that sets a private register; the register's row judges and encodes the value (ADR 0105).
struct RegisterWrite {
  DeviceRegister fn;  ///< The register written.
  /// The reading that bounds the value: the maximum the device last reported (a slice of the register that shows the
  /// setting). A value above it is refused, and so is every value while the device has reported none; the bound is
  /// never sent.
  std::optional<DeviceReading> limit = std::nullopt;
  /// The range the device reports for the register's scale, when it may differ from the row's. No value is written
  /// while the device has reported none, nor when it reports another number of steps than the scale has, since the
  /// meaning of its steps is unknown then.
  std::optional<ReportedScaleRange> scale_range = std::nullopt;
};

/// @brief A write target that sends the value as the main parameter of an EXECUTE.
/// @details The value is encoded over the range of the row's read side (StatusMainParameterSource::range), the same
///          range that decodes the status reply, and a value outside it is refused, never clamped. A read side with
///          StatusMainParameterSource::knots sends the knot's `raw` of the step the value rounds to instead.
struct MainParameterWrite {};

/// @brief A write target that sets one functional parameter of an EXECUTE to a fixed word and keeps the main parameter.
/// @details The value is a flag: 1 sends `on_word`, 0 sends `off_word`, any other value is refused. The word is the
///          whole parameter, so an off word may end more than the one flag (a water heater's operating-mode word
///          ends boost and away alike, ADR 0081). Only functional parameter 16 has a frame builder
///          (create_execute_heating_with_fp16()); the controller refuses any other.
struct FunctionalParameterWrite {
  uint8_t fp;         ///< The functional parameter, 9-16.
  uint16_t on_word;   ///< The parameter's value for a flag of 1.
  uint16_t off_word;  ///< The parameter's value for a flag of 0.
};

/// @brief A write target that writes one entry of the device's data object through the data transport (ADR 0152).
/// @details The value is encoded by the entry's form, not by the row's read side: the device reads the entry with a
///          marker byte before the value and takes a write without it. A value outside the entry's range is refused,
///          never clamped. The entry must equal a row of TRANSFER_WRITE_ENTRIES, or nothing is built from it.
struct TransferEntryWrite {
  TransferWriteEntry entry;  ///< The entry of zone 1 (or of the unit), its length and its form and range.
  /// How far apart the entries of two zones are (DataObjectSource::zone_distance); 0 where not known, which refuses
  /// a write of a further zone.
  uint16_t zone_distance{0};
};

/// @brief Where a written value goes. A further kind is a further alternative with its branch in plan_value_write().
using ValueWriteTarget = std::variant<RegisterWrite, MainParameterWrite, FunctionalParameterWrite, TransferEntryWrite>;

/// @brief How a guard reads the reading it names.
enum class WriteGuardTest : uint8_t {
  EQUALS,   ///< The reading, as a whole number, equals the guard's value.
  HAS_BIT,  ///< The reading, as a whole number, has every bit of the guard's value set.
};

/// @brief A condition on a reading of the same device for a write to be sent (ADR 0110).
/// @details A guard whose reading has been read and fails refuses the write; a guard whose reading has not been read
///          yet lets the write try, so a device that never reports the reading is not locked out.
struct WriteGuard {
  DeviceReading reading;  ///< The reading judged; a whole number (reading_wire()).
  WriteGuardTest test;    ///< How the reading is judged.
  uint16_t value;         ///< The number it must equal, or the bits it must have set.
};

/// @brief A register write sent ahead of the target, with a fixed value (a boost's duration).
struct FixedRegisterWrite {
  DeviceRegister fn;  ///< The register written; its row judges the value (ADR 0105).
  float value;        ///< The value, in the register's natural units.
};

/// @brief What a value between the steps of a stepped target becomes.
enum class RoundingPolicy : uint8_t {
  EXACT,    ///< Nothing: the value is refused without sending. The default.
  NEAREST,  ///< The nearest step; halfway between two steps, the higher one.
  DOWN,     ///< The step below.
  UP,       ///< The step above.
};

/// @brief A write side's rounding policy and, for a main-parameter target, its step.
/// @details The steps of a register target are the knots of its scale (a SCALED_BYTE register counts steps); the steps
///          of a main-parameter target are the knots of its read side when it has them
///          (StatusMainParameterSource::knots), else `step` apart from the lowest value of the range. With no steps the
///          value is any the target takes and the policy has nothing to decide. A value outside the first and last step
///          is refused whatever the policy: rounding never clamps.
struct ValueRounding {
  RoundingPolicy policy{RoundingPolicy::EXACT};  ///< What a value between two steps becomes.
  std::optional<float> step = std::nullopt;      ///< MainParameterWrite: the distance between two steps, degrees.
};

/// @brief How a reading's value is written (ADR 0110): where it goes and what must hold for it to be sent.
/// @details The value is encoded by the form of the row's read side or of the register, never by a copy of it. After a
///          write the hub reads the row's read side again, then the read side of each reading the write names in
///          @ref changes, each the way that reading's own row says (ADR 0142): the write side carries no read-back
///          of its own.
struct ValueWrite {
  ValueWriteTarget target;                         ///< Where the value goes.
  std::optional<WriteGuard> guard = std::nullopt;  ///< When the write may be sent; none: always.
  /// Sent first. For a FunctionalParameterWrite only when the flag is switched on: the word that switches it off ends
  /// what the before-write set up.
  std::optional<FixedRegisterWrite> before = std::nullopt;
  /// The value is written only while the device holds a valid value that it answered since the last restart (ADR 0168),
  /// one with a name for a named reading: the hub never replaces a setting it has not seen or does not know.
  /// HeaterController::write_value() judges it.
  bool after_read{false};
  ValueRounding rounding{};  ///< What a value between the steps of the target becomes.
  /// The other readings of the same device this write changes, read after the row's own read side once the write is
  /// accepted (a water heater's mode decides its target: it chooses its own in automatic mode and holds its manual one
  /// otherwise). Each is a reading with a read side on the device; a reading the device's capabilities give no row, or
  /// that has no source the hub can read on request, is skipped. Empty: the write changes nothing else.
  // The initializer keeps -Wmissing-field-initializers quiet for every row that names nothing.
  std::span<const DeviceReading> changes{};  // NOLINT(readability-redundant-member-init)
  /// The reading of the length of the run that a value other than 0 starts (a boiler's override). The length the user
  /// set for it (IoDevice::run_lengths) is written first, and the run starts only once it is. None: the write starts no
  /// run.
  std::optional<DeviceReading> run_length = std::nullopt;
};

/// @brief One row of the reading table.
struct DeviceReadingRow {
  const char *name;       ///< Lower-case name for logs; its upper-case form is the key of the codegen mirror.
  ReadingSource source;   ///< Where the value comes from.
  DeviceReading reading;  ///< The reading.
  ReadingPoll poll;       ///< When the hub reads it by itself.
  std::optional<DeviceFeature> feature =
      std::nullopt;  ///< The capability a device kind needs to have the reading; none for a reading the heater's
                     ///< climate card keeps by its profile (heating_profile_reads()), which no key of the YAML
                     ///< declares. A status reading's capability says the device reports it (a heating level).
  const char *(*value_name)(uint8_t value) =
      nullptr;  ///< The name of each value a NAMED reading takes (nullptr for a value that has none); unset for the
                ///< other kinds. The entity that shows the reading publishes the name, never the number.
  /// The inverse of `value_name` for a named reading an entity writes by name: the value a name writes (a name that
  /// several values share writes one of them), or nullopt for a name the reading does not have. Unset for a named
  /// reading that is only read and for every reading that is not named. The select that writes the reading offers
  /// exactly the names this function knows.
  std::optional<uint8_t> (*value_for_name)(std::string_view name) = nullptr;
  CardUse card{CardUse::NONE};  ///< The role the climate card gives the reading; read by heating_profile_reads().
  ReadingStale stale{ReadingStale::KEEP};  ///< What a scheduled reading's value becomes after repeated misses; the
                                           ///< other kinds never consult it.
  ReadingScope scope{ReadingScope::UNIT};  ///< Whether each zone of a unit has a value of its own.
  std::optional<ValueWrite> write = std::nullopt;  ///< How the value is written; none for a reading the hub only reads.
};

/// @brief What kind of number a reading is.
/// @details A row with a value-name function is NAMED; otherwise a flag codec (the register's, the data object's or
///          the event's, or a derived reading's own) makes it a FLAG, as does the answer to a limitation read (the
///          rain flag), and anything else is a NUMBER. The generated code and the entity that shows the reading
///          follow it (the codegen mirror's `entity`, checked in tests/sync/device_features_sync_test.cpp).
/// @param row The reading's row.
/// @return The kind.
[[nodiscard]] ReadingValueKind reading_value_kind(const DeviceReadingRow &row);

/// @brief Whether a scheduled poll that brings the value it already had is worth a debug line.
/// @details A flag (rain) is polled often and rarely changes, so repeating it would only fill the log; a number or a
///          named value says something even when it is the same.
/// @param row The reading's row.
/// @return False for a flag reading, true otherwise.
[[nodiscard]] bool reading_logs_unchanged(const DeviceReadingRow &row);

/// @brief Whether a change of this reading can mean the device moved by itself.
/// @details True for a reading read from the device's limitation (rain protection today, a wind or other lock
///          later): a limit that rises or falls can drive the device to a new position without any command from
///          the hub.
/// @param row The reading's row.
/// @return True for a limitation source.
[[nodiscard]] bool reading_change_may_move_device(const DeviceReadingRow &row);

/// @brief Look up the row of a reading.
/// @param reading The reading.
/// @return The row, or nullptr for COUNT or a value outside the enumeration.
const DeviceReadingRow *find_device_reading(DeviceReading reading);

/// @brief Look up the row of a reading in a table of the caller's (the hub's reading table, which a test replaces).
/// @param reading The reading.
/// @param table The rows to look in.
/// @return The row, or nullptr when the table has none for the reading.
const DeviceReadingRow *find_device_reading(DeviceReading reading, std::span<const DeviceReadingRow> table);

/// @brief Every reading, in table order, for code that checks the whole table.
std::span<const DeviceReadingRow> device_readings();

/// @brief How many rows of a reading a device's capabilities select.
/// @details A reading with one row has that row (its capability, if any, says whether a device may have the reading,
///          device_can_have_reading()). A reading with several rows plays one part for devices that differ by model
///          (a water heater's target range): a row applies when the device has its capability. Exactly one must, which
///          the capability groups guarantee for every kind of the type table.
/// @param dev The device record (its resolved features).
/// @param reading The reading.
/// @param table The rows to look in.
/// @return The number of selected rows; 0 when the table has no row of the reading or no row applies.
[[nodiscard]] size_t device_reading_row_matches(const IoDevice &dev, DeviceReading reading,
                                                std::span<const DeviceReadingRow> table);

/// @brief The row of a reading that a device's capabilities select, from a table of the caller's.
/// @param dev The device record (its resolved features).
/// @param reading The reading.
/// @param table The rows to look in.
/// @return The row, or nullptr when no row or more than one applies (device_reading_row_matches() is not 1).
[[nodiscard]] const DeviceReadingRow *device_reading_row(const IoDevice &dev, DeviceReading reading,
                                                         std::span<const DeviceReadingRow> table);

/// @brief The row of a reading that a device's capabilities select.
/// @param dev The device record (its resolved features).
/// @param reading The reading.
/// @return The row, or nullptr when no row or more than one applies.
[[nodiscard]] const DeviceReadingRow *device_reading_row(const IoDevice &dev, DeviceReading reading);

/// @brief Whether a write of one of the device's rows starts a run whose length is @p reading (ValueWrite::run_length).
/// @param dev The device record.
/// @param reading The reading and its zone.
/// @return true when a row the device can have names it.
[[nodiscard]] bool reading_is_run_length_of_write(const IoDevice &dev, ReadingRef reading);

/// @brief The length the user set for a kind of timed run.
/// @param dev The device record.
/// @param reading The reading the length is written to (RunLengthSetting).
/// @return The length, or nullopt while none was set.
[[nodiscard]] inline std::optional<float> run_length_setting(const IoDevice &dev, ReadingRef reading) {
  for (const RunLengthSetting &setting : dev.run_lengths) {
    if (setting.slot == static_cast<size_t>(reading.reading) && setting.zone == reading.zone)
      return setting.length;
  }
  return std::nullopt;
}

/// @brief Keep the length the user set for a kind of timed run, replacing an earlier one.
/// @param[in,out] dev The device record.
/// @param reading The reading the length is written to (RunLengthSetting).
/// @param length The length, in the unit of that reading.
inline void set_run_length_setting(IoDevice &dev, ReadingRef reading, float length) {
  for (RunLengthSetting &setting : dev.run_lengths) {
    if (setting.slot == static_cast<size_t>(reading.reading) && setting.zone == reading.zone) {
      setting.length = length;
      return;
    }
  }
  dev.run_lengths.push_back({.slot = static_cast<size_t>(reading.reading), .zone = reading.zone, .length = length});
}

/// @brief The current value of a reading for a device, wherever its source keeps it.
/// @details A derived reading is worked out from other readings; every other kind is the value the device record
///          keeps (IoDevice::reading_values). Binary readings are 0 and 1. A value that is NaN is a value (a sensor
///          the device reports as faulty).
/// @param dev The device record.
/// @param reading The reading.
/// @return The value, or nullopt while it has not been read, was dropped or cannot be told.
std::optional<float> reading_value(const IoDevice &dev, ReadingRef reading);

/// @brief reading_value() over a table of the caller's, so a test can give a row that production does not have.
/// @param dev The device record.
/// @param reading The reading.
/// @param table The rows to look the reading up in.
/// @return The value, or nullopt while it has not been read, was dropped or cannot be told.
std::optional<float> reading_value(const IoDevice &dev, ReadingRef reading, std::span<const DeviceReadingRow> table);

/// @brief The slot of a reading in a device's DeviceReadingValues.
/// @param reading The reading.
/// @return The reading's number in the table's enumeration.
[[nodiscard]] constexpr size_t reading_slot(DeviceReading reading) { return static_cast<size_t>(reading); }

/// @brief The value a data-object read carries for a reading.
/// @param source The reading's slice and codec.
/// @param data The bytes the transfer read returned.
/// @return The decoded value, NaN for the source's `none_value`, or nullopt when the slice lies beyond the data, the
///         bytes are the codec's no-value pattern or the value is outside the source's range.
std::optional<float> decode_data_object_reading(const DataObjectSource &source, std::span<const uint8_t> data);

/// @brief The value a read of the source's table carries for one zone.
/// @param source A source with a table.
/// @param zone The zone, from 1.
/// @param data The bytes the transfer read of the table returned.
/// @return As decode_data_object_reading(), for the zone's bytes; nullopt also for a source without a table.
std::optional<float> decode_data_object_table(const DataObjectSource &source, uint8_t zone,
                                              std::span<const uint8_t> data);

/// @brief How many bytes of the source's table a read needs for the value of a zone.
/// @param source The reading's source.
/// @param zone The zone, from 1.
/// @return The bytes up to the end of the zone's value; the recipe's `max_bytes` must reach the last zone's. 0 for a
///         source without a table.
[[nodiscard]] size_t data_object_table_length(const DataObjectSource &source, uint8_t zone);

/// @brief The value an event report gives for an event reading.
/// @details The frame must be a well-formed CMD_STATUS_UPDATE (decode_status_update_event()) carrying the source's
///          event with exactly its data length and, when the source names one, its type byte. The value is the
///          source's form applied from its offset, multiplied by its factor.
/// @param source The reading's event and layout.
/// @param frame The device's answer to the event subscription.
/// @return The value in natural units, or nullopt for any other event, shape or a value the form refuses (a level
///         above its bound).
std::optional<float> decode_event_reading(const EventSource &source, const IoFrame &frame);

/// @brief The coarse battery level the device record holds (DeviceReading::BATTERY_STATE).
/// @param dev The device record.
/// @return The level, or BatteryState::NOT_REPORTED while no status reply showed one.
[[nodiscard]] BatteryState battery_state_of(const IoDevice &dev);

/// @brief The value a status reply's main parameter gives for a status reading.
/// @details The two bytes are decoded with ValueCodec::U16_BE, then the reading's StatusValueForm says what they mean:
///          a level is the low byte when the high byte is `level_prefix`, a temperature is the main parameter decoded
///          over the range and rounded to tenths of a degree (a step of the scale is under a thousandth of a degree,
///          so 20 C would read 19.9998 unrounded) and clamped into the range, so a range end that is no whole tenth
///          stays a setpoint the range accepts, and a flag is 1 when the main parameter is the row's `equals` and 0
///          otherwise. A temperature of a row with StatusMainParameterSource::knots is the knot whose `raw` is the main
///          parameter, and no value for any other.
/// @param row A row with a StatusMainParameterSource (the row device_reading_row() selects for the device).
/// @param main_parameter The two bytes of the main parameter as the status reply carries them.
/// @param level_prefix High byte of a level or alias (HeatingProfile::mp_prefix, HEATING_LEVEL_MP_PREFIX).
/// @param range_min_c Lower end of the device's temperature encoding range (device_temperature_range()); a row with a
///        range of its own (StatusMainParameterSource::range) uses that one.
/// @param range_max_c Upper end of it.
/// @return The value (a level's low byte, degrees Celsius, or a flag), or nullopt when `row` is not a status row,
///         the bytes are too few or the main parameter is not the kind of value the reading is.
std::optional<float> decode_status_reading(const DeviceReadingRow &row, std::span<const uint8_t> main_parameter,
                                           uint8_t level_prefix, float range_min_c, float range_max_c);

/// @brief decode_status_reading() for the first row of a reading, for a reading that has one row.
/// @param reading A reading with a StatusMainParameterSource row.
/// @param main_parameter The two bytes of the main parameter.
/// @param level_prefix High byte of a level or alias.
/// @param range_min_c Lower end of the device's temperature encoding range.
/// @param range_max_c Upper end of it.
/// @return The value, or nullopt as for the row overload and when the reading has no row.
std::optional<float> decode_status_reading(DeviceReading reading, std::span<const uint8_t> main_parameter,
                                           uint8_t level_prefix, float range_min_c, float range_max_c);

/// @brief The value a functional parameter's word gives for a status parameter reading.
/// @details The whole word for StatusParameterForm::WORD; for FIELD_EQUALS 1 when the two-bit field at the source's
///          shift equals the source's `equals` and 0 for any other value, so a heater that reports "boost" as field 1
///          and one that reports it as field 2 differ by a row's number, not by code.
/// @param source The reading's functional parameter and form.
/// @param word The 16-bit value of the functional parameter.
/// @return The reading's value.
[[nodiscard]] float decode_status_parameter(const StatusFunctionalParameterSource &source, uint16_t word);

/// @brief Store the readings that are functional parameters of a status reply.
/// @details Each reading with a StatusFunctionalParameterSource whose parameter the reply carries
///          (decode_status_functional_parameter()) is stored, through the row the device's capabilities select
///          (device_reading_row()): a row of another model never stores into the device. A reading whose parameter
///          the reply does not carry keeps what it held.
/// @param dev The device record.
/// @param reply A CMD_PRIVATE_RESP from the device.
/// @return The number of readings stored.
size_t store_status_parameter_readings(IoDevice &dev, const IoFrame &reply);

/// @brief What store_status_main_parameter() did.
struct StatusStore {
  std::optional<float> value;  ///< The value now stored; nullopt when the main parameter is none of this reading.
  bool changed{false};         ///< The stored value differs from what the reading held before.
};

/// @brief Decode a status reply's main parameter for a status reading and store it.
/// @details The row is the one the device's capabilities select (device_reading_row()), the range its own or the
///          device's (device_temperature_range()). A main parameter that is none of this reading stores nothing and
///          leaves the reading as it was: the caller decides whether that clears it.
/// @param dev The device record.
/// @param reading A reading with a StatusMainParameterSource.
/// @param main_parameter The two bytes of the main parameter.
/// @param level_prefix High byte of a level or alias (decode_status_reading()).
/// @return The value stored and whether it changed.
StatusStore store_status_main_parameter(IoDevice &dev, DeviceReading reading, std::span<const uint8_t> main_parameter,
                                        uint8_t level_prefix);

/// @brief The registers the hub's poll reads so a reading has a value.
/// @param row The reading's row.
/// @return The register of a register reading, the registers a derived reading names, none for a kind with no
///         register (a data-object, event or limitation reading is read on its own schedule, a status reading
///         answers the status read).
///         The span points into static storage (the table).
std::span<const DeviceRegister> reading_polled_registers(const DeviceReadingRow &row);

/// @brief The register a reading is, when its source is a register.
/// @param reading The reading.
/// @return The register (what a writable setting writes; for a reading that is one part of a register, that register),
///         or nullopt for a reading of another source kind or COUNT.
std::optional<DeviceRegister> reading_register(DeviceReading reading);

/// @brief The reading that bounds the value written to a register, when the register has one.
/// @param fn A register.
/// @return The `limit` of the RegisterWrite of the row that writes `fn` (ADR 0110), or nullopt for a register whose
///         values only its own row judges.
std::optional<DeviceReading> register_limit_reading(DeviceRegister fn);

/// @brief The maximum a device last reported for a register whose writes are bounded by one.
/// @param dev The device record.
/// @param fn A register.
/// @return The limit byte, or nullopt when the register has none (register_limit_reading()) or the device has not
///         reported it (never read, cleared, or absent).
std::optional<uint8_t> register_reported_limit(const IoDevice &dev, DeviceRegister fn);

/// @brief How far a device's own values of a register sit from the scale of the register's row.
/// @param dev The device record.
/// @param fn A register.
/// @return The number to add to an encoded step (encode_heating_payload()): 0 for a register whose write names no
///         RegisterWrite::scale_range; nullopt while the device has not reported its range, or when the range has
///         another number of steps than the scale.
std::optional<int> register_scale_shift(const IoDevice &dev, DeviceRegister fn);

/// @brief Look up the reading that is a register, for its read condition and its stored value.
/// @param fn A register.
/// @return The first row in table order whose source is that register (the register's own value, or its first part),
///         or nullptr when no reading is.
const DeviceReadingRow *find_register_reading(DeviceRegister fn);

/// @brief Is a reading read on a schedule of its own: a data object, an event or a limitation?
/// @param row The reading's row.
/// @return true for those three source kinds; the others are read by the heater poll or answered by a status reply.
[[nodiscard]] bool reading_is_scheduled(const DeviceReadingRow &row);

/// @brief Is a reading answered by a status reply: its main parameter, a functional parameter or the battery byte?
/// @param row The reading's row.
/// @return true for those three source kinds: a status read reads the reading, again after a write.
[[nodiscard]] bool reading_is_from_status_reply(const DeviceReadingRow &row);

/// @brief Can a device have a reading: does it have the capability the row names, if it names one?
/// @details Unlike device_has_reading_capability(), a row with no capability passes: a cover's readings are asked for
///          by YAML keys and need no capability of the kind.
/// @param dev The device record (its resolved features).
/// @param row The reading's row.
/// @return false only when the row names a capability the device lacks.
[[nodiscard]] bool device_can_have_reading(const IoDevice &dev, const DeviceReadingRow &row);

/// @brief Can a device hold a register: does a reading that is the register apply to it?
/// @details A register several rows name for kinds that differ by model (a water heater's mode register) is held by a
///          device one of those rows applies to, not only the first row's.
/// @param dev The device record (its resolved features).
/// @param fn A register.
/// @return true when no reading is the register, or when device_can_have_reading() holds for one that is.
[[nodiscard]] bool device_can_have_register(const IoDevice &dev, DeviceRegister fn);

/// @brief Does a device have the capability an entity needs to ask for a reading?
/// @param dev The device record (its resolved features).
/// @param row The reading's row.
/// @return true when the row names a capability and the device has it; false for a reading no entity asks for.
[[nodiscard]] bool device_has_reading_capability(const IoDevice &dev, const DeviceReadingRow &row);

/// @brief The value of a reading as a whole number: a mode, a state, a flag, a percentage, a level.
/// @param dev The device record.
/// @param reading The reading.
/// @return The value, or -1 when it has none (see reading_value()) or it is NaN.
int reading_wire(const IoDevice &dev, ReadingRef reading);

/// @brief The value a device holds for a register, whatever reading it is.
/// @param dev The device record.
/// @param fn The register.
/// @return The value, or nullopt when no reading is the register or it has no value (never read, cleared, absent).
std::optional<float> register_value(const IoDevice &dev, DeviceRegister fn);

/// @brief The value of a register read as a whole number: a mode, a state, a flag, a percentage.
/// @param dev The device record.
/// @param fn The register.
/// @return The value, or -1 when it has none (see register_value()).
int register_wire(const IoDevice &dev, DeviceRegister fn);

/// @brief register_wire() for a register a profile may not name.
/// @param dev The device record.
/// @param fn The register, or none.
/// @return The value, or -1 when it has none or there is no register.
int register_wire(const IoDevice &dev, std::optional<DeviceRegister> fn);

// === The write side ===

/// @brief Why a value is not written.
enum class ValueWriteRefusal : uint8_t {
  NONE,           ///< The value is written.
  NO_WRITE_SIDE,  ///< The row says no way to write its value.
  OUT_OF_RANGE,   ///< A finite value outside the range the target takes; never clamped, whatever the rounding policy.
  UNENCODABLE,    ///< A value that is not a number or a flag, or a row whose read side gives no range to encode over.
  REGISTER_RULE,  ///< The register's own rule refuses the value (heating_write_accepts()).
  OFF_STEP,       ///< A value between the steps of a stepped target under RoundingPolicy::EXACT.
  LIMIT_UNKNOWN,  ///< The register's writes depend on a maximum or a range the device reports, and it has not reported
                  ///< one, or a range whose steps the hub does not know (register_scale_shift()).
  GUARD,          ///< The guard's reading has been read and fails the guard.
  UNNAMED,        ///< A named reading's value that the row's value names do not name (a mode the heater lacks).
};

/// @brief Does the maximum a device reported allow a value to be written to a register?
/// @param dev The device record.
/// @param fn A register.
/// @param value The value to write.
/// @return NONE for a register without a bound or a value inside it, LIMIT_UNKNOWN while the device has reported no
///         maximum or no usable range of the register's scale, REGISTER_RULE for a value above it. The register's own
///         row judges the rest (heating_write_accepts()).
ValueWriteRefusal register_limit_refusal(const IoDevice &dev, DeviceRegister fn, float value);

/// @brief What writing a value to a reading is: nothing, a register write, or an EXECUTE.
struct ValueWritePlan {
  ValueWriteRefusal refusal{ValueWriteRefusal::NO_WRITE_SIDE};  ///< NONE when the value is to be sent.
  std::optional<DeviceRegister> register_fn;                    ///< Set for a register write: the register.
  float register_value{0.0F};                                   ///< The value the register's row encodes, rounded.
  uint16_t main_parameter{0};                        ///< Set for a main-parameter EXECUTE: the encoded value.
  std::optional<uint8_t> functional_parameter;       ///< Set for a functional-parameter EXECUTE: which one.
  uint16_t functional_word{0};                       ///< Set for it: the word the parameter takes.
  std::optional<FixedRegisterWrite> before;          ///< Sent first, when the write has one.
  std::optional<TransferWriteEntry> transfer_entry;  ///< Set for a data-object write: the entry.
  float transfer_value{0.0F};                        ///< Set for it: the value the entry's form takes.

  /// @return true when the plan sends an EXECUTE (no register, no data-object entry, no refusal).
  [[nodiscard]] bool is_execute() const {
    return this->refusal == ValueWriteRefusal::NONE && !this->register_fn && !this->transfer_entry;
  }
};

/// @brief Plan the write of a value through a row's write side, without sending anything.
/// @details In this order: the guard (a reading that has been read and fails it refuses; one not read yet lets the
///          write try), the rounding of a stepped target, then the target. A register write is judged by the register's
///          rule (heating_write_accepts(), ADR 0105); a main-parameter EXECUTE is encoded over the range of the row's
///          read side and a value outside it is refused (ADR 0110); a functional-parameter EXECUTE takes a flag. The
///          before-write is part of the plan when the write has one.
/// @param dev The device the value is written to; its readings decide the guard.
/// @param row The row of the reading, as device_reading_row() selected it.
/// @param value The value in the reading's natural units (degrees, a mode number, a flag).
/// @param zone The zone written. The guard follows it, and a data-object write goes to the entry of that zone; a zone
///        the row does not serve has no write side.
/// @return The plan; refusal is NONE when the value is to be sent.
[[nodiscard]] ValueWritePlan plan_value_write(const IoDevice &dev, const DeviceReadingRow &row, float value,
                                              uint8_t zone = 1);

/// @brief Whether a named reading's value is one the hub writes: its row names it and, when the row names the values it
///        writes (`value_for_name`), writes the name back to the same value.
/// @details A boiler's mode the hub only reads ("other") has a name and is not writable.
/// @param row A row with `value_name`; a row without one writes no named value.
/// @param value The value to judge.
[[nodiscard]] bool named_value_is_writable(const DeviceReadingRow &row, uint8_t value);

/// @brief Whether a water heater's absence is in force now, as the heater reports it.
/// @details The away reading 1 is an absence that runs, with or without an end. 2 (DHW_AWAY_FLAG_DATED) is a dated one
///          that is programmed; the heater starts it on its own clock and then reads 1. The target is read before the
///          flag in a poll, so a 2 next to a target of DHW_ABSENCE_TARGET_C counts as running too (ADR 0161). A heater
///          not read yet is not away.
/// @param dev The water heater, with the readings stored so far.
/// @return true while the heater is away.
[[nodiscard]] bool water_heater_away_in_force(const IoDevice &dev);

/// @brief Why a water heater takes no target now.
enum class WaterHeaterTargetRefusal : uint8_t {
  NONE,            ///< The heater takes a target.
  AWAY,            ///< Away: the heater holds no target then.
  AUTOMATIC_MODE,  ///< The heater's automatic mode: it chooses its own target.
};

/// @brief Whether a water heater takes a target now.
/// @details A target is not sent while away, nor while the heater holds its automatic mode, where it chooses its own.
///          Away is the request's own (@p request_away) when it has one, else the heater's away reading; the mode is
///          the heater's mode reading, so a request that changes the mode is judged after the heater's answer to it has
///          been stored. A heater that has not been read yet takes a target.
/// @param request_away Whether the request starts (true) or ends (false) away; nullopt when it says nothing about it.
/// @param dev The water heater, with the readings stored so far.
/// @return NONE when the target is sent, else the reason it is not.
[[nodiscard]] WaterHeaterTargetRefusal water_heater_takes_target(std::optional<bool> request_away, const IoDevice &dev);

/// @brief The values a row's write side takes, as its card shows them.
/// @param row The row of the reading.
/// @return The range of a main-parameter target (the read side's), the first to the last knot of a register target
///         that has a scale, the write range of any other register target, the range of a data-object entry's form;
///         nullopt when the row has no write side or its target has no range.
[[nodiscard]] std::optional<ValueRange> value_write_range(const DeviceReadingRow &row);

/// @brief The distance between two steps of a row's write side, for a card that offers only steps.
/// @param row The row of the reading.
/// @return The row's step for a main-parameter target; for a target with knots, the distance of its knots when they
///         are all the same distance apart; nullopt when the target takes any value or its steps are uneven.
[[nodiscard]] std::optional<float> value_write_step(const DeviceReadingRow &row);

/// @brief The values a stepped target accepts, lowest first.
/// @param row The row of the reading.
/// @return The knots of a register target with a scale or of a main-parameter target with knots, or the grid of a
///         main-parameter step from the low end of the range to its last step; empty for a target that takes any value
///         or a row without a write side.
[[nodiscard]] std::vector<float> value_write_steps(const DeviceReadingRow &row);

// === Zones ===

/// @brief Whether a row's reading is known for a zone.
/// @param row The reading's row.
/// @param zone The zone, from 1.
/// @return true for zone 1, and for a further zone when the reading belongs to a zone and the distance between the
///         entries of two zones is known.
[[nodiscard]] bool reading_row_serves_zone(const DeviceReadingRow &row, uint8_t zone);

/// @brief The address of a reading for work in a zone: the guard, the run length and the changed readings of a write
/// follow the zone of the write when their reading belongs to a zone.
/// @param reading The reading.
/// @param zone The zone of the work.
/// @return The reading in @p zone when its row's scope is ReadingScope::ZONE, else its zone-1 address.
[[nodiscard]] ReadingRef reading_in_zone(DeviceReading reading, uint8_t zone);

/// @brief A reading's name for logs.
/// @param row The reading's row.
/// @param zone The zone.
/// @return The row's name, followed by the zone for a zone above 1.
[[nodiscard]] std::string reading_label(const DeviceReadingRow &row, uint8_t zone);

/// @brief The offset a data-object reading of a zone is read at. The offset must still be one the read recipe allows.
/// @param source The reading's source.
/// @param zone The zone, from 1.
/// @return The offset of the zone's entry.
[[nodiscard]] uint16_t data_object_offset(const DataObjectSource &source, uint8_t zone);

// === Replacing the table in a test ===

/// @brief Replaces the reading table for as long as it lives, so a test can give a device rows production does not
/// have.
/// @details Every lookup of the table (device_readings(), device_reading_row(), the stores of register and status
///          replies, device_poll_reads()) follows. The table is process-wide: one object at a time, on the test's
///          thread. Production code never creates one.
class ScopedReadingTable {
 public:
  /// @param rows The rows that replace the production table; they must outlive this object.
  explicit ScopedReadingTable(std::span<const DeviceReadingRow> rows);
  ~ScopedReadingTable();
  ScopedReadingTable(const ScopedReadingTable &) = delete;
  ScopedReadingTable &operator=(const ScopedReadingTable &) = delete;

 private:
  std::span<const DeviceReadingRow> previous_;  ///< The table to restore.
};

// === The store door ===

/// @brief Keep a value in a reading of a device; the reading is no longer absent and counts as reported.
/// @param dev The device record.
/// @param reading The reading and its zone.
/// @param value The value (NaN is a value: a sensor the device reports as faulty).
void store_reading(IoDevice &dev, ReadingRef reading, float value);

/// @brief How often the device answered a reading (DeviceReadingValues::answers()): it differs between two calls when
/// the reading was taken in between, also with the same value or with none.
[[nodiscard]] uint8_t reading_answers(const IoDevice &dev, ReadingRef reading);

/// @brief Forget the value of a reading; it reads as never read again. Absent, asked and reported stay.
/// @param dev The device record.
/// @param reading The reading and its zone.
void clear_reading(IoDevice &dev, ReadingRef reading);

/// @brief Record that the device answered a reading without a value: clear_reading(), counted in reading_answers().
/// @param dev The device record.
/// @param reading The reading and its zone.
void store_no_value(IoDevice &dev, ReadingRef reading);

/// @brief Record that the device answered a reading with something that is no value of it, where the value held before
/// stays: counted in reading_answers(), nothing else.
/// @param dev The device record.
/// @param reading The reading and its zone.
void count_reading_answer(IoDevice &dev, ReadingRef reading);

/// @brief Record that the device does not have a reading; a value held before is dropped.
/// @param dev The device record.
/// @param reading The reading and its zone.
void mark_reading_absent(IoDevice &dev, ReadingRef reading);

/// @param dev The device record.
/// @param reading The reading and its zone.
/// @return true once the device was found not to have the reading (until a value is stored).
[[nodiscard]] bool reading_absent(const IoDevice &dev, ReadingRef reading);

/// @param dev The device record.
/// @param reading The reading and its zone.
/// @return true once a value was stored for the reading in this boot, also when it was cleared since.
[[nodiscard]] bool reading_reported(const IoDevice &dev, ReadingRef reading);

/// @brief Declare that an entity wants a reading.
/// @param dev The device record.
/// @param reading The reading and its zone.
void ask_reading(IoDevice &dev, ReadingRef reading);

/// @param dev The device record.
/// @param reading The reading and its zone.
/// @return true while an entity wants the reading.
[[nodiscard]] bool reading_asked(const IoDevice &dev, ReadingRef reading);

/// @brief Keep what a device answered for a register, in every reading that is the register or a part of it.
/// @details Each reading decodes the value bytes by its part's codec, or by the register's codec without a part, and
///          keeps the result. A reading whose bytes the reply does not carry (a cut-off value, a byte the codec
///          refuses) keeps what it held. A reply that the register's row calls no value as a whole
///          (register_reply_is_no_value(), a towel dryer without room sensors) is kept by no reading.
/// @param dev The device record.
/// @param fn The register.
/// @param value_bytes The value bytes of the reply (register_reply_value()).
/// @return true when at least one reading now holds a value from this reply; false when none did, which is how a
///         register the device does not hold, or a value no reading takes, shows.
bool store_register_reply(IoDevice &dev, DeviceRegister fn, std::span<const uint8_t> value_bytes);

/// @brief Forget the value of every reading that is a register or a part of it; they read as never read again.
/// @param dev The device record.
/// @param fn The register.
/// @return true when a reading is the register.
bool clear_register_reading(IoDevice &dev, DeviceRegister fn);

/// @brief Declare that an entity wants a register read at every poll (every reading of it).
/// @param dev The device record.
/// @param fn The register.
void ask_register_reading(IoDevice &dev, DeviceRegister fn);

/// @brief Does the poll read a register for its entity: declared, and not found absent?
/// @param dev The device record.
/// @param fn The register.
/// @return true when an entity asked for the reading that is the register and the heater has not answered it empty.
bool register_reading_wanted(const IoDevice &dev, DeviceRegister fn);

/// @brief Record that the heater answered a read of a register without a value: the poll stops reading it until the
/// next boot or until another read (an action, a write's read-back) answers it with a value, and its value is dropped.
/// @param dev The device record.
/// @param fn The register.
void mark_register_reading_absent(IoDevice &dev, DeviceRegister fn);

/// @brief Is a register due for a read, given what the poll has stored so far?
/// @details A register with no condition, or no reading at all, is always due. One with a condition is due while
///          the condition's register holds the value; an unread condition register holds none.
/// @param fn The register.
/// @param dev The device record (the condition's register is read earlier in the poll).
/// @return true when the poll should read the register.
bool heating_register_due(DeviceRegister fn, const IoDevice &dev);

/// @brief Forget the readings that are read only while a register holds a value, after a write of that register.
/// @details A written temporary state starts or ends a timed run, so the minutes left read for an earlier run are not
///          the new run's; the next poll reads them again. A poll that reads the register changes nothing here: it
///          reads the conditional registers right after, and clears them itself while the condition does not hold.
/// @param written The register that was written.
/// @param dev The device record.
/// @return true when a reading held a value and was cleared.
bool clear_readings_read_only_while(DeviceRegister written, IoDevice &dev);

}  // namespace home_io_control
}  // namespace esphome
