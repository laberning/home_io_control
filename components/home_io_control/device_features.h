#pragma once

/// @file device_features.h
/// @brief Capabilities of a device kind: what a (node type, subtype) can do.
/// @ingroup hioc_devices
///
/// A capability is a name (DeviceFeature); a device kind's capabilities are a DeviceFeatures set of
/// those names (ADR 0098). The sets are carried by the rows of the node-type table
/// (device_types.h) and resolved onto each device record, so the hub, the platforms and the
/// Python codegen ask one place whether a device has a feature instead of branching on a device type.
/// A capability says *whether* a device can do something; how it is commanded stays in the command
/// builders and the profile tables.
///
/// Capabilities that are alternatives for one concern (which target range a water heater has) form a
/// FeatureGroup: a base capability and the members, exactly one of which every kind with the base carries (ADR 0110).
///
/// This leaf header includes only the standard headers `<cstddef>`, `<cstdint>`, `<limits>` and `<span>`: IoDevice
/// (device_model.h) carries a DeviceFeatures set, and so does every row of the table in device_types.h.

#include <cstddef>
#include <cstdint>
#include <limits>
#include <span>

namespace esphome {
namespace home_io_control {

/// @brief One capability of a device kind.
/// @details Adding a capability is one more enumerator before COUNT, one mirror entry in
/// device_tables.py (`FEATURES`) and the rows that have it; nobody chooses a bit position.
/// device_features_sync_test.cpp checks that the Python mirror names the same capabilities row by row.
/// The experimental status of a kind is not a capability: it is the row flag
/// device_type_flags::EXPERIMENTAL.
enum class DeviceFeature : uint8_t {
  /// EXECUTE carries no functional parameter at all (VELUX KLF 200 API specification, Appendix 2:
  /// "main parameter only"). Read by main_parameter_only_variant() and the table invariants; the frame
  /// shape itself is EXTENDED_POSITION_FRAME's job.
  MAIN_PARAMETER_ONLY,
  /// Intermediate main-parameter values: a percent position, a brightness or a heat level.
  LEVELS,
  /// Slat angle (functional parameter 3) through the extended status and the tilt EXECUTE.
  TILT,
  /// Named position 0xD800, the favourite ("my") position. Absent where a device has refused the alias
  /// (garage openers, issue #163).
  FAVORITE,
  /// Named position 0xD803, the window opener's secured ventilation position (VELUX KLF 200 API
  /// specification, section 14.2).
  VENT,
  /// Named position 0xD809, sent by the Partial Position button: a garage opener runs its stored
  /// partial position (issue #163).
  PARTIAL,
  /// Named position 0xD807, sent by the Pedestrian Position button.
  /// Reported working on a Somfy Elixo Smart io gate opener (issue #244).
  PEDESTRIAN,
  /// The kind may take the 8-byte position and force-open EXECUTE with functional parameter 1 set, which
  /// is sent only when a travel speed (`silent` or `fast`) is chosen; otherwise, and for a kind without
  /// the capability, they use the 6-byte main-parameter form. On covers functional parameter 1 is the travel
  /// speed (VELUX KLF 200 API specification, Appendix 2), so the `travel_speed:` and `silent:` keys need
  /// this capability; that proxy holds only for covers, which are the only kinds with those keys.
  EXTENDED_POSITION_FRAME,
  /// Heater window sensor and open-window-detection switch.
  WINDOW_COMPANIONS,
  /// Direction inverted by default (horizontal awnings: IO 0 is closed).
  INVERTED,
  /// Read and commanded as a domestic hot water heater: family-0x00 registers (device_heating.h) for its
  /// readings and mode, the status main parameter for its target temperature (device_dhw.h). Gates the water heater
  /// poll, its register reads and writes, and the `water_heater:` platform.
  WATER_HEATER,
  /// A night light built into a heater with private registers: on/off in register 0x0144, brightness in
  /// 0x0142 (device_heating.h). Gates the heater's `night_light:` light entity.
  NIGHT_LIGHT,
  /// The temperature range the device encodes its temperature over is not fixed, so the YAML
  /// `min_temperature:` / `max_temperature:` apply. A device with a fixed range (a heat pump) lacks it.
  /// Set exactly on the kinds whose heating profile takes a temperature without `fixed_range`
  /// (heating_profiles_test.cpp).
  TEMPERATURE_RANGE,
  /// A mixed towel dryer (warmed by the house's water loop, with an electric element as well) reports in
  /// register 0x0153 whether its central-heating mode is on (1) or the element is in use (0)
  /// (device_heating.h). Gates the climate entry's `central_heating_mode:` binary sensor; the mode is read only,
  /// because that unit refuses a write of it in both directions.
  /// \todo Experimental: read on one Atlantic Adelis mixed unit (issue #243), confirm on a second one.
  CENTRAL_HEATING_MODE,
  /// A heater that detects whether someone is in the room and lowers its temperature while the room is
  /// empty: register 0x0101 switches the detection on (1) or off (0) and register 0x0110 reports whether it
  /// sees someone (device_heating.h). Gates the climate entry's `occupancy_detection:` switch and
  /// `occupancy:` binary sensor.
  /// \todo Experimental except on the Sauter Hekla (issue #222): an EMOTION 3 H reports presence in 0x0110
  ///       (issue #228), 0x0101 is untried there; confirm on an AGILIA IO that it answers both registers.
  OCCUPANCY,
  /// A towel dryer whose presence sensor reports in register 0x013F whether it sees someone in the room
  /// (device_heating.h, DeviceRegister::ROOM_OCCUPANCY). Gates the same `occupancy:` binary sensor as OCCUPANCY on a
  /// radiator, bound to this register; the dryer has no `occupancy_detection:` switch.
  /// \todo Experimental: a read of `01` by the hub while someone is in the room has not been reported yet (issue
  ///       #263); a dryer without the sensor shows no state, since it answers empty or with the previous reply.
  ROOM_OCCUPANCY,
  /// A towel dryer whose room sensors report the light level, the relative humidity and the temperature of the room in
  /// register 0x0140 (device_heating.h, DeviceRegister::ROOM_SENSORS). Gates the climate entry's `light_level:`,
  /// `humidity:` and `room_temperature:` sensors, opt-in on every towel dryer.
  /// \todo Experimental: the layout of the three values is read from a Thermor Symphonik's reports (issue #263) and
  ///       not yet checked against a hygrometer and a thermometer; a dryer without the sensors answers a fixed
  ///       pattern (a Thermor Allure 3 G, issue #285) or empty, and shows no state.
  ROOM_SENSORS,
  /// A towel dryer with a weather display: registers 0x0149, 0x0150 and 0x0151 hold the icon and the forecast minimum
  /// and maximum it shows (device_heating.h, DeviceRegister::WEATHER_CONDITION, WEATHER_MIN_TEMPERATURE and
  /// WEATHER_MAX_TEMPERATURE). Gates the climate entry's `weather_condition:`, `weather_min_temperature:` and
  /// `weather_max_temperature:` entities, opt-in on every towel dryer.
  /// Confirmed on the Thermor Allure 3 G (issue #285), written by the hub with the vendor bridge off.
  /// \todo Experimental on every other dryer: which have the display is
  ///       unknown; a dryer without the registers shows no state, since it answers empty or with the previous reply.
  WEATHER_DISPLAY,
  /// A register heater with a wall clock in register 0x010F (device_heater_clock.h) that its weekly programme runs on.
  /// Gates the climate entry's `sync_clock:` key, with which the hub keeps that clock in step with the hub's time
  /// source (ADR 0144). The capability says which kinds may ask for it; whether one heater holds the register is
  /// decided by the read.
  /// Confirmed on a Thermor Allure 3 G: the hub set a clock that was an hour off and it held (issue #285).
  /// \todo Experimental on every other heater: the register is read on Atlantic Adelis towel dryers (issues #202 and
  ///       #285) and a Sauter Hekla (issue #222), but no write by the hub is confirmed on them, and whether the plain
  ///       radiators hold the register is unknown.
  HEATER_CLOCK,
  /// A heater that counts the energy it has used, in whole kilowatt-hours, in register 0x0116
  /// (device_heating.h). Gates the climate entry's `energy:` sensor.
  /// \todo Experimental except on the Sauter Tahual (PR #238), Hekla (issue #222) and Alutu (issue #262): compare
  ///       with the display on an EMOTION 3 H, an Adelis and a Symphonik, which answer the register.
  ENERGY_METER,
  /// A towel dryer whose boost and drying runs the hub can show: the minutes left of the running run
  /// (registers 0x013A and 0x013C) and the duration of the current or last run (0x013B and 0x013D,
  /// device_heating.h). Gates the climate entry's `remaining_time:`, `boost_duration:` and `drying_duration:` sensors.
  /// Read on Atlantic Adelis units (issue #202), a Sauter Alutu (issue #262) and, the durations, a Thermor Symphonik
  /// (issue #263).
  /// \todo Check that a dryer without the registers answers them empty.
  RUN_TIMERS,
  /// A heater whose status reply reports the heating level it applies now (comfort, eco, frost protection, ...):
  /// a plain heater, which is commanded with levels, and a towel dryer, whose programme the hub follows through the
  /// level. Set exactly on the kinds whose heating profile reports a level (device_types_table_test.cpp). Gates the
  /// climate entry's `heating_level:` text sensor; the hub reads no level from a radiator or a heater with a light,
  /// and a pilot-wire interface's status carries none, so the key is rejected there.
  /// \todo Experimental on a towel dryer: its status read is captured on one unit in comfort, eco and boost. That the
  ///       level is eco during a drying run in an eco period and stays as it was during a temporary override is
  ///       reported for that unit (issue #202); confirm on a second one.
  REPORTS_HEATING_LEVEL,
  /// A device kind that answers no status read: a device that keeps its values in data objects and has no state to
  /// poll for. The hub never arms or queues a status poll for it (the request after boot, a refresh, a poll
  /// after another controller's traffic); only its readings are read, on their own schedule.
  NO_STATUS_READ,
  /// An Atlantic heat pump that keeps its heating, hot-water, total and cooling energy counters, in whole
  /// kilowatt-hours, in entries of its data object (TRANSFER_RECIPE_ATLANTIC_HEAT_PUMP, offsets 0x0023, 0x0025, 0x0021
  /// and 0x02D8). Gates the `sensor:` entry's `heating_energy:`, `hot_water_energy:`, `total_energy:` and
  /// `cooling_energy:` keys.
  /// Total and cooling: on one installation (issue #244) 0x0021 read 3769 and 0x02D8 read 95, which is what the total
  /// leaves after heating (2539) and hot water (1135); over more than a week of heating the total grew and stayed that
  /// sum. On another one 0x02D8 read 329 where the TaHoma app shows roughly 300 kWh of cooling for 2024, and 0x0021
  /// answered without a value.
  /// \todo Heating and hot water: read on one Atlantic Alfea Duo Extensa A.I. (issue #244, corpus
  ///       `atlantic_alfea_probe_read_object_heating_energy_sx1276`); confirm on a second model.
  /// \todo Nobody has watched 0x02D8 rise yet; confirm on a heat pump while it cools.
  HEAT_PUMP_ENERGY,
  /// An Atlantic heat pump that keeps the outdoor temperature its sensor measures, in tenths of a degree, in an entry
  /// of its data object (TRANSFER_RECIPE_ATLANTIC_HEAT_PUMP, offset 0x019B). Gates the `sensor:` entry's
  /// `outdoor_temperature:` key.
  /// \todo Experimental: read on one Atlantic Alfea Duo Extensa A.I. (issue #244) between 11.4 and 14.7 degrees;
  ///       a value below zero has not been seen yet.
  HEAT_PUMP_OUTDOOR_TEMPERATURE,
  /// An Atlantic heat pump that keeps its saved hot-water Comfort and Eco targets as whole degrees in entries of its
  /// data object (TRANSFER_RECIPE_ATLANTIC_HEAT_PUMP, offsets 0x0101 and 0x0102). Gates the `sensor:` entry's
  /// `hot_water_comfort_target:` and `hot_water_eco_target:` keys on the heat pump (the boiler's same keys are gated
  /// by BOILER_TEMPERATURES). They are presets the hub only reads, distinct from the active hot-water target at
  /// 0x0104.
  /// \todo Experimental: read on one Atlantic Alfea Duo Extensa A.I. (issue #244), `80 37` (55 degrees) at 0x0101
  ///       and `80 28` (40 degrees) at 0x0102; confirm on a second installation.
  HEAT_PUMP_HOT_WATER_PRESETS,
  /// An Atlantic appliance (heat pump or boiler) that keeps each zone's temperature and heating target and its
  /// hot-water target in entries of its data object, read through the appliance's own recipe
  /// (TRANSFER_RECIPE_ATLANTIC_HEAT_PUMP, TRANSFER_RECIPE_ATLANTIC_BOILER; offsets 0x018A, 0x00F1 and 0x0104). Gates
  /// the `sensor:` entry's `temperature:` and `heating_target:` keys of a zone and its `hot_water_target:`
  /// key. How many zones a kind has is DeviceTypeInfo::max_zone (ADR 0176); a heat pump with two zones answered reads
  /// of both (issue #244).
  /// Read on one Atlantic Alfea Duo Extensa A.I. (issue #244): `80 00 CA` at 0x018A right after the first zone's
  /// thermostat wrote 20.2 degrees, `80 00 C8` at 0x00F1 for its 20.0 degree target and `80 33` at 0x0104 for the 51
  /// degree hot-water setpoint; and on one Atlantic Naia boiler (issue #281).
  ATLANTIC_TEMPERATURES,
  /// An Atlantic appliance (heat pump or boiler) that keeps each zone's saved comfort and eco targets in entries of its
  /// data object that the hub may write (TRANSFER_WRITE_ATLANTIC_COMFORT_TARGET,
  /// TRANSFER_WRITE_ATLANTIC_ECO_TARGET; offsets 0x0089 and 0x009A, the next offset for zone 2). Gates the `sensor:`
  /// entry's `comfort_target:` and `eco_target:` keys of a zone and the numbers that write them (`*_setting:`).
  /// Set from the hub in both zones of one Atlantic Alfea Extensa Duo A.I., whose screen showed the new values (issue
  /// #244), and in the one zone of an Atlantic Naia boiler (issue #281).
  ATLANTIC_HEATING_PRESETS,
  /// An Atlantic boiler that keeps its modes, its override and its hot-water targets in entries of its data object
  /// (TRANSFER_RECIPE_ATLANTIC_BOILER). Gates the `sensor:` entry's `hot_water_comfort_target:` and
  /// `hot_water_eco_target:` keys, the numbers that write them (`*_setting:`) and the boiler's modes, switches and
  /// error code; the readings the boiler shares with the heat pump are gated by ATLANTIC_TEMPERATURES and
  /// ATLANTIC_HEATING_PRESETS.
  /// \todo Read on one Atlantic Naia gas boiler (issue #281, corpus `atlantic_naia_probe_read_object_readings_sx1276`
  ///       and `atlantic_naia_probe_read_object_targets_and_mode_sx1276`); confirm on a second model.
  BOILER_TEMPERATURES,
  /// An Atlantic boiler that keeps its total, heating and hot-water gas consumption counters, in whole kilowatt-hours,
  /// in entries of its data object (TRANSFER_RECIPE_ATLANTIC_BOILER_ENERGY, offsets 0x0022, 0x0024 and 0x0026). Gates
  /// the `sensor:` entry's `gas_total_energy:`, `gas_heating_energy:` and `gas_hot_water_energy:` keys.
  /// \todo Read on one Atlantic Naia gas boiler (issue #281, corpus
  ///       `atlantic_naia_probe_read_object_gas_energy_sx1276`); confirm on a second model.
  BOILER_ENERGY,
  /// A water heater whose target temperature is the main parameter of its status reply over 20 to 62 degrees
  /// (the Atlantic Calypso Connecté, issue #198). A member of the group HOT_WATER_TARGET: the row of the
  /// reading DeviceReading::HOT_WATER_TARGET that it selects holds the range (device_readings.cpp).
  HOT_WATER_TARGET_20_62,
  /// A water heater whose boost is the boost field of the operating-mode word, functional parameter 16 (the Atlantic
  /// Calypso Connecté, issue #198): an EXECUTE sets the word, FP15 says whether the heater supports it, a duration
  /// register is written first. A member of the group HOT_WATER_BOOST: the row of DeviceReading::HOT_WATER_BOOST that
  /// it selects holds how boost is read and written (device_readings.cpp).
  HOT_WATER_BOOST_FP16,
  /// A water heater whose away mode is the away field of the operating-mode word, functional parameter 16 (the
  /// Atlantic Calypso Connecté, issue #198). A member of the group HOT_WATER_AWAY, the counterpart of
  /// HOT_WATER_BOOST_FP16.
  HOT_WATER_AWAY_FP16,
  /// A water heater that keeps its water temperature, operating mode, heating state, boost and away durations, energy
  /// counter and brand letter in the family-0x00 registers of the Atlantic Calypso Connecté (issue #198). A member of
  /// the group HOT_WATER_REGISTER_MAP: the rows of those readings (device_readings.cpp) are gated by it, so a
  /// model with other registers has rows of its own and its poll reads none of these.
  HOT_WATER_REGISTERS_CALYPSO,
  /// A water heater that switches boost or away through the operating-mode word, functional parameter 16, and reports
  /// in functional parameter 15 which of them it supports (the Atlantic Calypso Connecté, issue #198). Not a member of
  /// a group: it gates the row of DeviceReading::HOT_WATER_CAPABILITIES, which the write guards of the FP16 boost and
  /// away rows read, so a model whose boost or away row differs from the Calypso's still reads FP15.
  HOT_WATER_OPERATING_MODE_WORD,
  /// A water heater whose target temperature is the main parameter of its status reply over 20 to 70 degrees, in whole
  /// degrees (the Atlantic Explorer V4, pull request #246). A member of the group HOT_WATER_TARGET.
  HOT_WATER_TARGET_20_70,
  /// A water heater whose boost is written as on the Calypso (HOT_WATER_BOOST_FP16) but whose FP16 boost field reads 2
  /// during a boost: 4A00 then, 4900 at rest (the Atlantic Explorer V4, pull request #246). A member of the group
  /// HOT_WATER_BOOST.
  HOT_WATER_BOOST_FP16_INVERTED,
  /// A water heater whose away mode is written as on the Calypso (HOT_WATER_AWAY_FP16) but read from the main
  /// parameter of its status reply, which is 0000 while away; its FP16 stays 4900 (the Atlantic Explorer V4, pull
  /// request #246). A member of the group HOT_WATER_AWAY.
  HOT_WATER_AWAY_MAIN_PARAMETER,
  /// A water heater that keeps its water temperature, operating mode and energy counter in the Calypso's registers but
  /// the rest of its state in registers of its own: the temperature it heats to, its shower counts, its heating power,
  /// and boost and absence as flags (the Sauter Guelma connecte, an electric storage heater, issue #247). Its
  /// status reply carries nothing (main parameter 0, FP15 and FP16 FFFF), so none of its rows reads one. A member of
  /// the group HOT_WATER_REGISTER_MAP.
  HOT_WATER_REGISTERS_GUELMA,
  /// A water heater whose target is a shower count written to a register in manual mode only, 2, 3 or 4 for 50, 60
  /// and 70 degrees, and read from the register of the temperature it heats to (the Sauter Guelma connecte). A member
  /// of the group HOT_WATER_TARGET.
  HOT_WATER_TARGET_SHOWER_STEPS,
  /// A water heater whose boost is a flag register, written and read directly (the Sauter Guelma connecte). A member
  /// of the group HOT_WATER_BOOST.
  HOT_WATER_BOOST_FLAG,
  /// A water heater whose away mode is a flag register, written and read directly (the Sauter Guelma connecte). A
  /// member of the group HOT_WATER_AWAY.
  HOT_WATER_AWAY_FLAG,
  /// A water heater that reports in the bytes 3 and 4 of its heating register (0x21) whether its heat pump runs, and
  /// in byte 0 whether it heats at all, as the Atlantic Calypso Connecté and Explorer V4 do (issue #198). Gates the
  /// row of the bytes 3 and 4. HOT_WATER_HEAT_PUMP_FIRST_BYTE is the other layout of the register; a heater with the
  /// Calypso's registers has one of the two.
  HOT_WATER_REPORTS_HEAT_PUMP,
  /// A water heater that reports the operating hours of its heat pump and electric element and the temperature of the
  /// air the heat pump draws in, in registers 0x03 and 0x1A (the Atlantic Calypso Connecté, issue #198; a wall-mounted
  /// Calypso, issue #313; the Calypso Split V2, issues #308 and #313). Gates the `heat_pump_hours:`,
  /// `electric_backup_hours:` and `air_temperature:` keys.
  /// \todo The Explorer V4 is not known to answer them; nobody has read them there.
  HOT_WATER_HOURS_AND_AIR,
  /// A water heater that keeps the water temperature at the top of its tank in register 0x18 (the Atlantic Calypso
  /// Split V2, issue #308; the Connecté answers it empty). Gates the `top_temperature:` key.
  HOT_WATER_TOP_PROBE,
  /// A water heater that reports the temperature at its evaporator in register 0x1B, a probe whose value falls
  /// while the heat pump runs (the Atlantic Calypso Connecté, issue #198; a wall-mounted Calypso, issue #313; the
  /// Split V2 answers it empty). Gates the `evaporator_temperature:` key.
  HOT_WATER_EVAPORATOR_PROBE,
  /// A water heater whose target is the main parameter of its status reply, one of a few fixed values that fit no
  /// scale: 50, 52 and 55 degrees, read and written as the value of the step (the Atlantic Calypso Split V2, issue
  /// #308). A target between two steps is rounded to the nearest. A member of the group HOT_WATER_TARGET.
  /// Read and written on one 200 L unit (issue #308); the display of a second unit names the same steps (issue #313).
  /// \todo Another tank size may have other steps.
  HOT_WATER_TARGET_STATUS_STEPS,
  /// A window with an integrated rain sensor that the hub may ask to allow an opening in rain, as its remote does
  /// after the user confirmed a warning: an EXECUTE with functional parameter 9 set to 900, then a move to 50 %
  /// (create_execute_rain_override()). Gates the `open_in_rain_device` action, which sends a normal open first and
  /// these two commands only when the window answers it with result code 9 (ADR 0154, ADR 0165), and makes
  /// `force_open_device` refuse the window. No other command of the kind changes. An INTEGRA CVP 060090 window took the
  /// override from the hub and closed again by itself after the time (corpus
  /// `velux_window_exchange_rain_override_by_hub`, issue #272).
  /// The same window took the normal open in dry weather and refused it with code 9 in rain (issue #272).
  RAIN_OVERRIDE,
  /// The kind may be sent a one-way tilt frame: the command "current" with an absolute slat orientation in functional
  /// parameter 3 (`oneway_set_tilt`, the one-way cover's tilt slider; ADR 0159). Separate from TILT, which says the
  /// two-way status and EXECUTE carry the slat angle: functional parameter 3 is the slat orientation of an exterior
  /// venetian blind but the travel speed of an interior one (VELUX KLF 200 API v3.18, Appendix 2, Table 276), so a
  /// kind gets the capability only once its parameter is known to be the slats. Read through
  /// oneway_identity_tilts() only.
  /// The frame shape is that of a Situo Variation remote's wheel steps. One owner confirmed on three exterior
  /// venetian blinds that 100 opens the slats and that a wheel step toward more light is positive (pull request #306).
  ONEWAY_TILT,
  /// A water heater whose wall clock is register 0x000F, in the eight bytes of a heater clock
  /// (encode_clock_register_write()), which a vendor bridge writes when it starts and which reads back empty: it can
  /// be written, never read (a Thermor Malicio declared as `io_model: electric_water_heater`, ADR 0162). Its dated
  /// absence (ADR 0161) runs on that clock. Gates the water heater's `sync_clock:` key; the hub writes the clock blind
  /// (check_heater_clock()).
  /// \todo Experimental: the bridge's write was heard and the hub's taken on one Thermor Malicio; not seen on a
  ///       Sauter Guelma, the model's first unit.
  HOT_WATER_CLOCK,
  /// A water heater whose wall clock is register 0x000F and answers a read, in the eight bytes of a heater clock with
  /// a weekday byte of 0xFF where a radiator gives the weekday (an Atlantic Calypso Connecté, issue #198, and a
  /// Calypso Split V2, issue #308). The clock is read before it is set (ADR 0164): the water heater's `sync_clock:`
  /// sets it by the rule of ADR 0144, `clock_difference:` shows how far it is off. One Calypso Split V2 took the
  /// hub's write (issue #308); nothing has read the register on an Explorer V4 (which has the capability).
  /// \todo Experimental: the write is untested on a Calypso Connecté and an Explorer V4.
  HOT_WATER_READABLE_CLOCK,
  /// A heat-pump water heater with two daily heating slots (register 0x000B, eight bytes) and an operating range
  /// (register 0x000A, one byte) that says whether the heat pump and the element follow them (ADR 0168): an Atlantic
  /// Calypso Connecté (issue #198), a Calypso Split V2 (issue #308) and an Explorer V4 (issue #311). Gates the water
  /// heater's `heating_slots:` text and `operating_range:` select; neither register is read unless a key asks for it.
  /// Both registers were read on the two Calypso kinds and written on the Split V2 and on a wall-mounted Calypso V2
  /// (a Thermor Aeromax VM100, issue #309); nothing has read them on an Explorer V4.
  /// \todo Experimental: both writes are untested on a Calypso Connecté and an Explorer V4, and no heater has kept the
  ///       operating range code 0.
  HOT_WATER_HEATING_PROGRAM,
  /// A solar-powered cover motor that answers the requests for its sun sensor and its battery percentage, an RS100
  /// Solar io (corpus `somfy_rs100_probe_subscribe_event_daylight_sx1262`,
  /// `somfy_rs100_probe_subscribe_event_battery_sx1262`).
  /// It decides only what a suggested YAML offers: the `sun_level_poll_interval` and `battery_level_poll_interval` keys
  /// of an awning stay valid without it, since the readings do not depend on the kind.
  SUN_AND_BATTERY_LEVEL,
  /// A water heater whose heating register (0x21) sets byte 0 while its heat pump runs and byte 2 while its electric
  /// element runs, and never sets the bytes 3 and 4 (the Atlantic Calypso Split V2, issue #308): the element heated
  /// alone with byte 0 clear. Whether its heat pump runs is then byte 0, and whether it heats is byte 0 or byte 2.
  /// \todo Experimental: the element-alone state rests on one reporter's sensor states, not on a captured reply.
  HOT_WATER_HEAT_PUMP_FIRST_BYTE,
  /// A water heater with heating slots (HOT_WATER_HEATING_PROGRAM) whose first slot runs at most 12 hours, as the
  /// manual of the Atlantic Calypso Split says (issue #308); the others take the general limits. Read through
  /// heating_slot_limits() only.
  HOT_WATER_FIRST_SLOT_TO_12_HOURS,
  /// A unit whose data transport other controllers use so often that a user's command waits for it (ADR 0178): a
  /// ducted air conditioner with a thermostat in every room, an Atlantic heat pump, whose two thermostats each write
  /// every 93 s (issue #244), or an Atlantic boiler, whose room thermostat writes the zone temperature every 105 s. A
  /// write waits in the operation queue for TRANSFER_COMMAND_QUIET_MS without a foreign transfer frame, is tried again
  /// when the unit answers busy, and is given up when the unit is still busy after TRANSFER_COMMAND_WAIT_MS. Scheduled
  /// reads keep TRANSFER_FOREIGN_QUIET_MS.
  /// \todo Experimental on the ducted air conditioner and the heat pump: the wait is untested there, and the times rest
  ///       on one reporter's measurements (issue #339).
  COMMANDS_WAIT_FOR_TRANSPORT,
  COUNT,  ///< Not a capability: the number of capabilities, for the storage check of DeviceFeatures.
};

/// @brief The capabilities under their short names (`device_feature::NIGHT_LIGHT`).
namespace device_feature {
using enum DeviceFeature;
}  // namespace device_feature

/// @brief A set of DeviceFeature capabilities.
/// @details A value type over a fixed-width mask; the mask is an implementation detail. A single
/// DeviceFeature converts implicitly to a one-element set, and `|` builds larger sets, so a row reads
/// `WINDOW_COMPANIONS | NIGHT_LIGHT`.
class DeviceFeatures {
 public:
  /// The empty set.
  constexpr DeviceFeatures() = default;
  /// A set of exactly one capability.
  constexpr DeviceFeatures(DeviceFeature feature) : mask_(mask_of(feature)) {}

  /// @brief True when every capability of `other` is in this set.
  /// @param other One capability, or a set that must be contained entirely.
  [[nodiscard]] constexpr bool contains(DeviceFeatures other) const { return (mask_ & other.mask_) == other.mask_; }
  /// @brief True when the sets have at least one capability in common.
  [[nodiscard]] constexpr bool intersects(DeviceFeatures other) const { return (mask_ & other.mask_) != 0; }
  /// @brief True when the set holds no capability.
  [[nodiscard]] constexpr bool empty() const { return mask_ == 0; }
  /// @brief This set without the capabilities of `other`.
  [[nodiscard]] constexpr DeviceFeatures without(DeviceFeatures other) const {
    return DeviceFeatures{mask_ & ~other.mask_};
  }

  /// Union.
  [[nodiscard]] friend constexpr DeviceFeatures operator|(DeviceFeatures lhs, DeviceFeatures rhs) {
    return DeviceFeatures{lhs.mask_ | rhs.mask_};
  }
  constexpr DeviceFeatures &operator|=(DeviceFeatures rhs) {
    mask_ |= rhs.mask_;
    return *this;
  }
  /// Set equality.
  [[nodiscard]] friend constexpr bool operator==(DeviceFeatures lhs, DeviceFeatures rhs) = default;

 private:
  using Mask = uint64_t;
  explicit constexpr DeviceFeatures(Mask mask) : mask_(mask) {}
  static constexpr Mask mask_of(DeviceFeature feature) { return Mask{1} << static_cast<unsigned>(feature); }

  Mask mask_ = 0;

  static_assert(static_cast<unsigned>(DeviceFeature::COUNT) <= std::numeric_limits<Mask>::digits,
                "every DeviceFeature must fit the storage of DeviceFeatures; widen Mask");
};

/// @brief The set of two capabilities.
constexpr DeviceFeatures operator|(DeviceFeature lhs, DeviceFeature rhs) {
  return DeviceFeatures{lhs} | DeviceFeatures{rhs};
}

/// @brief A set of capabilities that are alternatives for one concern of a kind that has the base capability (ADR
/// 0110).
/// @details Every kind with `base`, a model row included, carries exactly one of `members`. The members are the only
///          capabilities that may gate the rows of a reading that has several rows, so the rows a device's
///          capabilities select number exactly one (device_reading_row()). A new alternative is one more enumerator,
///          one more member here and the rows that carry it.
struct FeatureGroup {
  const char *name;                        ///< Name for logs and failure messages.
  DeviceFeature base;                      ///< The capability a kind needs for the concern to apply to it.
  std::span<const DeviceFeature> members;  ///< The alternatives, mutually exclusive.
};

/// @brief The members of the group HOT_WATER_TARGET: which target a water heater has: its range, or its fixed steps.
inline constexpr DeviceFeature HOT_WATER_TARGET_MEMBERS[] = {
    DeviceFeature::HOT_WATER_TARGET_20_62, DeviceFeature::HOT_WATER_TARGET_20_70,
    DeviceFeature::HOT_WATER_TARGET_SHOWER_STEPS, DeviceFeature::HOT_WATER_TARGET_STATUS_STEPS};

/// @brief The members of the group HOT_WATER_BOOST: how a water heater's boost is read and written.
inline constexpr DeviceFeature HOT_WATER_BOOST_MEMBERS[] = {DeviceFeature::HOT_WATER_BOOST_FP16,
                                                            DeviceFeature::HOT_WATER_BOOST_FP16_INVERTED,
                                                            DeviceFeature::HOT_WATER_BOOST_FLAG};

/// @brief The members of the group HOT_WATER_AWAY: how a water heater's away mode is read and written.
inline constexpr DeviceFeature HOT_WATER_AWAY_MEMBERS[] = {DeviceFeature::HOT_WATER_AWAY_FP16,
                                                           DeviceFeature::HOT_WATER_AWAY_MAIN_PARAMETER,
                                                           DeviceFeature::HOT_WATER_AWAY_FLAG};

/// @brief The members of the group HOT_WATER_REGISTER_MAP: which registers a water heater keeps its readings in.
inline constexpr DeviceFeature HOT_WATER_REGISTER_MAP_MEMBERS[] = {DeviceFeature::HOT_WATER_REGISTERS_CALYPSO,
                                                                   DeviceFeature::HOT_WATER_REGISTERS_GUELMA};

/// @brief The water heater capabilities that are in no group: each needs the base WATER_HEATER and means nothing
///        without it (a water heater kind bound to another platform keeps none of them).
inline constexpr DeviceFeature WATER_HEATER_OWN_FEATURES[] = {
    DeviceFeature::HOT_WATER_OPERATING_MODE_WORD,  DeviceFeature::HOT_WATER_REPORTS_HEAT_PUMP,
    DeviceFeature::HOT_WATER_HOURS_AND_AIR,        DeviceFeature::HOT_WATER_TOP_PROBE,
    DeviceFeature::HOT_WATER_EVAPORATOR_PROBE,     DeviceFeature::HOT_WATER_CLOCK,
    DeviceFeature::HOT_WATER_READABLE_CLOCK,       DeviceFeature::HOT_WATER_HEATING_PROGRAM,
    DeviceFeature::HOT_WATER_HEAT_PUMP_FIRST_BYTE, DeviceFeature::HOT_WATER_FIRST_SLOT_TO_12_HOURS};

/// @brief Every capability group.
inline constexpr FeatureGroup FEATURE_GROUPS[] = {
    {.name = "HOT_WATER_TARGET", .base = DeviceFeature::WATER_HEATER, .members = HOT_WATER_TARGET_MEMBERS},
    {.name = "HOT_WATER_BOOST", .base = DeviceFeature::WATER_HEATER, .members = HOT_WATER_BOOST_MEMBERS},
    {.name = "HOT_WATER_AWAY", .base = DeviceFeature::WATER_HEATER, .members = HOT_WATER_AWAY_MEMBERS},
    {.name = "HOT_WATER_REGISTER_MAP", .base = DeviceFeature::WATER_HEATER, .members = HOT_WATER_REGISTER_MAP_MEMBERS},
};

/// @brief How many members of a group a capability set holds.
/// @param set A capability set.
/// @param group The group.
/// @return The number of the group's members in `set`: 1 for a well-formed kind with the group's base, 0 for a kind
///         without the base.
[[nodiscard]] constexpr size_t group_member_count(DeviceFeatures set, const FeatureGroup &group) {
  size_t count = 0;
  for (const DeviceFeature member : group.members)
    count += set.contains(member) ? 1U : 0U;
  return count;
}

/// @brief True when `set` holds every capability of `feature`.
/// @param set A capability set.
/// @param feature One capability, or a set that must be entirely contained.
constexpr bool has_feature(DeviceFeatures set, DeviceFeatures feature) { return set.contains(feature); }

}  // namespace home_io_control
}  // namespace esphome
