#pragma once

/// @file device_heating_profiles.h
/// @brief Heating profiles: what a climate card offers for each kind of heater, and how.
/// @ingroup hioc_devices
///
/// A profile is one row per (node type, subtype, model) that a `climate:` entity can drive. It names the
/// control path (the private register protocol of device_heating.h, or the standard EXECUTE with a
/// heating level as the main parameter), the HVAC modes and presets the card shows, how each maps to
/// a wire value in both directions and which registers the card reads (heating_profile_reads()).
/// The platform asks the profile and never branches on a device type.
///
/// The enums here are protocol-side: they carry no ESPHome type. The platform maps HeatingHvacMode
/// and HeatingPresetId onto ESPHome's climate modes and presets.
///
/// \todo Heating-level control of the plain electrical heater (node type 52, subtype 0) is confirmed for
///       Away, Eco, Comfort, Comfort -1, Comfort -2 and Off on one Thermor pilot-wire interface (issue #228),
///       which ignores Boost and reports no level in its status. The Boost level and the level read-back are
///       unconfirmed on hardware; confirm them with a heater that takes a boost or reports its level.
/// \todo Every 52/1 seen is an Atlantic heater. A non-Atlantic 52/1 would need the heating-level
///       path instead; the profile keys on (type, subtype, model), and the model is the YAML's.

#include "proto_constants.h"
#include "proto_device_kinds.h"
#include "device_model.h"
#include "device_readings.h"
#include "device_heating.h"
#include "proto_main_parameters.h"
#include "proto_sizes.h"

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>

namespace esphome {
namespace home_io_control {

/// @brief How a heater is commanded and read.
enum class HeatingControlPath : uint8_t {
  PRIVATE_REGISTERS,    ///< CMD_WRITE_PRIVATE register reads and writes (device_heating.h).
  HEATING_LEVEL,        ///< Standard EXECUTE with a heating level as the main parameter; read with 0x03.
  TEMPERATURE_EXECUTE,  ///< Standard EXECUTE with a temperature or an alias as the main parameter; read with 0x03.
};

/// @brief HVAC modes a profile can offer.
enum class HeatingHvacMode : uint8_t {
  OFF,   ///< Heater off.
  HEAT,  ///< Heating on.
  AUTO,  ///< The device decides.
};

/// @brief Presets a profile can offer. CUSTOM entries carry their own name.
enum class HeatingPresetId : uint8_t {
  NONE,     ///< No preset: selecting it ends the one that runs (a towel dryer's boost or drying).
  AWAY,     ///< Nobody is in the room (the frost-protection level on a level heater).
  COMFORT,  ///< Comfort level.
  ECO,      ///< Economy level.
  BOOST,    ///< Boost level.
  CUSTOM,   ///< Named by HeatingPresetEntry::custom_name.
};

/// @brief Heating levels (low byte of the main parameter, prefix HEATING_LEVEL_MP_PREFIX).
namespace heating_level {
static constexpr uint8_t OFF = 0x00;               ///< Off.
static constexpr uint8_t FROST_PROTECTION = 0x01;  ///< Frost protection.
static constexpr uint8_t ECO = 0x02;               ///< Economy.
static constexpr uint8_t COMFORT_MINUS_2 = 0x03;   ///< Comfort, two degrees lower.
static constexpr uint8_t COMFORT_MINUS_1 = 0x04;   ///< Comfort, one degree lower.
static constexpr uint8_t COMFORT = 0x05;           ///< Comfort.
static constexpr uint8_t BOOST = 0x07;             ///< Boost.
static constexpr uint8_t SECURED = 0x3F;           ///< Secured; reported by the device, never commanded.
}  // namespace heating_level

/// @brief Setpoint aliases (low byte of the main parameter, prefix HEATING_ALIAS_MP_PREFIX).
namespace heating_alias {
static constexpr uint8_t COMFORT = 0x0F;            ///< The device's comfort setpoint.
static constexpr uint8_t THERMOSTAT_ECO = 0x0E;     ///< Heating temperature interface: the economy setpoint.
static constexpr uint8_t SECURED = 0x0A;            ///< Heating temperature interface: the secured setpoint.
static constexpr uint8_t HEAT_PUMP_SETBACK = 0x0E;  ///< Heat pump: the setback setpoint.
static constexpr uint8_t HEAT_PUMP_ECO = 0x12;      ///< Heat pump: the economy setpoint.
static constexpr uint8_t HEAT_PUMP_HALTED = 0x13;   ///< Heat pump: halted.
}  // namespace heating_alias

/// @brief Main parameter of a heat pump's off command: MAIN_PARAMETER_KEEP, which the command pairs with the
/// off value of a functional parameter.
static constexpr uint16_t HEATING_OFF_MP = MAIN_PARAMETER_KEEP;

/// @brief Sentinel for HeatingModeEntry::main_parameter: send the entity's target temperature, encoded
/// over the device's range, as the main parameter.
static constexpr uint16_t HEATING_MP_FROM_TARGET = 0xFFFF;

/// @brief Values of functional parameter 9 on the heating temperature interface: the active mode.
/// @details The heating / cooling bits (`4`, `8`) belong to a separate operating-mode command (main
///          parameter `0xD400` with FP9 `4`, `8` or `0xC`); they are never combined into these values and
///          this component sends no operating-mode command.
namespace heating_mode_flags {
static constexpr uint8_t OFF = 0x00;     ///< Off.
static constexpr uint8_t AUTO = 0x01;    ///< The device follows its own schedule.
static constexpr uint8_t MANUAL = 0x02;  ///< The device follows the commanded setpoint.
}  // namespace heating_mode_flags

/// @brief Values of functional parameter 16 on the heat pump: the on/off state.
/// @details FP16 is the last functional parameter (the last bit of the second bitmap). FP15 reports the
///          device's capabilities (`1` heating, `2` cooling, `4` away, `8` pool, `0x10` hot water) and
///          FP16's other bits report its state; both are read-only here: no command selects cooling,
///          and this component does not read FP15.
namespace heating_fp16 {
static constexpr uint16_t ON = 0x4000;   ///< On: sent with a setpoint alias to select it.
static constexpr uint16_t OFF = 0x8000;  ///< Off: sent with HEATING_OFF_MP.
}  // namespace heating_fp16

/// @brief Which functional parameter, if any, accompanies a TEMPERATURE_EXECUTE command.
enum class HeatingFpKind : uint8_t {
  NONE,  ///< A main-parameter-only command.
  FP9,   ///< Functional parameter 9, one byte.
  FP16,  ///< Functional parameter 16, two bytes.
};

/// @brief A functional parameter and its value.
struct HeatingFp {
  HeatingFpKind kind{HeatingFpKind::NONE};  ///< Which parameter; NONE sends none.
  uint16_t value{0};                        ///< Its value (one byte for FP9, two for FP16).
};

/// @brief One HVAC mode the card offers and the wire value that selects it.
struct HeatingModeEntry {
  HeatingHvacMode hvac;        ///< Mode shown on the card.
  uint8_t wire;                ///< PRIVATE_REGISTERS: mode register value. HEATING_LEVEL: level low byte.
                               ///< TEMPERATURE_EXECUTE: unused.
  uint16_t main_parameter{0};  ///< TEMPERATURE_EXECUTE: the main parameter the mode sends, or
                               ///< HEATING_MP_FROM_TARGET.
  HeatingFp fp{};              ///< TEMPERATURE_EXECUTE: the functional parameter the mode sends.
};

/// @brief One preset the card offers.
/// @details Every preset sends a command when selected: there is no way to list one the device only reports.
///          What a heater applies right now is not a preset but the level (DeviceReading::HEATING_LEVEL).
struct HeatingPresetEntry {
  const char *custom_name;  ///< Name of a CUSTOM preset; nullptr otherwise.
  HeatingPresetId id;       ///< Standard preset, or CUSTOM.
  uint8_t wire;             ///< Value written: register value, or the low byte of a level or alias.
  HeatingFp fp{};           ///< TEMPERATURE_EXECUTE: the functional parameter sent with the alias.
  /// A preset that starts a timed run: the reading of the run's length register (a towel dryer's boost and drying
  /// durations). The length the user set for it (IoDevice::run_lengths) is written to the run's time-left register
  /// right after a request starts the preset (ADR 0153); no value for a preset that starts no timed run.
  std::optional<DeviceReading>
      run_length{};  // NOLINT(readability-redundant-member-init): g++ -Wmissing-field-initializers wants it
};

/// @brief What a device-reported wire value shows on the card.
struct HeatingObservedState {
  uint8_t wire;          ///< Mode register value, or level low byte, as the device reports it.
  HeatingHvacMode hvac;  ///< HVAC mode shown.
  int8_t preset;         ///< Index into the profile's presets shown with it, or -1 for none.
};

/// @brief Where a register heater's "heating" / "idle" comes from.
enum class HeatingActionSource : uint8_t {
  REGULATOR,     ///< The regulator register (DeviceRegister::REGULATOR_STATE): heating at state 2.
  WORKING_RATE,  ///< The working rate (DeviceRegister::WORKING_RATE): heating above 0 %. A towel dryer's
                 ///< regulator reads 0 during boost and drying, while the element runs at 100 %.
};

/// @brief Companion entities and traits a profile has.
struct HeatingProfileFeatures {
  bool target_temperature;   ///< The card has a setpoint.
  bool current_temperature;  ///< The card shows a measured temperature.
  bool action;               ///< The card shows heating / idle.
  bool mode_observed;        ///< A device reading decides the card's mode; false when the mode is the
                             ///< last command (nothing reads it back).
};

/// @brief Where a heater's programme period (comfort or eco) comes from, for a heater that takes the temporary
///        override in an eco period only.
enum class PeriodSource : uint8_t {
  NONE,          ///< The period is not known: the profile has no eco-only override.
  STATUS_LEVEL,  ///< The heating level of a status read made for the request (towel dryer, ADR 0094).
  REGISTERS,     ///< The override, the temperature in force and the comfort setpoint, read for the request
                 ///< (period_from_registers(), radiator family, ADR 0092).
};

/// @brief How a heater's own weekly programme shows that it runs, and the temperature it heats to.
/// @details The programme runs while the heater's mode shows as `auto`: the mode register reads a value the profile's
///          observed table maps to HVAC auto (PROG on a towel dryer, PROG and AUTO on a radiator) and, where
///          the profile keeps timed runs in a register of its own, that register reads `idle_preset_state`
///          (no boost or drying on top). Then `in_force_fn` holds the temperature the heater heats to; outside
///          the programme it is not a temperature (it reads 1 in boost and 2 in drying on a towel dryer).
///          A target set while the programme runs is a temporary override: it goes to `derogation_fn`, and
///          the comfort setpoint and the programme stay as they are.
struct HeatingProgrammePeriod {
  DeviceRegister in_force_fn;    ///< Register of the temperature in force.
  DeviceRegister derogation_fn;  ///< Register of the temporary override of the programme: a target set while
                                 ///< the programme runs is written here and holds until the programme's next
                                 ///< change; 0 ends it.
  /// The heater answers the status read with its heating level, which every poll then makes after the
  /// registers (DeviceReading::HEATING_LEVEL, the `heating_level:` sensor). False for a heater kind no unit of
  /// which has answered that read yet (the radiator family): its poll sends no status read, and its
  /// `heating_level:` sensor stays without a state.
  bool reports_level{false};
  /// The heater takes the override only in an eco period; in a comfort period it acknowledges the write and
  /// ignores it, as its own panel changes the comfort temperature there (ADR 0094). A target while the
  /// programme runs is then planned from the period the hub works out for the request (HeatingDeviceFacts::period):
  /// the override in an eco period, the comfort setpoint in a comfort period. Needs a `period_source`
  /// (checked at build time).
  bool override_in_eco_only{false};
  /// Where the period of an eco-only override comes from; NONE for a profile without one. STATUS_LEVEL needs
  /// `reports_level` (checked at build time).
  PeriodSource period_source{PeriodSource::NONE};
  /// Value of HeatingProfile::preset_fn with no timed run on top; read only by a profile that has
  /// `preset_observed`.
  uint8_t idle_preset_state{0};
};

/// @brief One heater kind.
/// @details A row is written with designated initializers, in declaration order. `type` through `features`
///          and `modes` have no default, so a row that leaves one out does not compile; every other field has
///          one and is left out where unused. Each list is a span over a `constexpr` array, which carries its
///          own length.
struct HeatingProfile {
  // --- Required: every row states these ---
  DeviceType type;                  ///< Node type.
  uint8_t subtype;                  ///< Subtype (0 = the type's own row).
  DeviceModel model;                ///< Model (NONE = the (type, subtype) row's own profile).
  HeatingControlPath path;          ///< How the heater is commanded and read.
  HeatingProfileFeatures features;  ///< What the card and its companions offer.
  // The byte-sized optional fields sit here, in the padding before the first span, so the row packs.
  uint8_t mp_prefix{0};             ///< High byte of a level or alias main parameter (0 for registers).
  bool fixed_range{false};          ///< TEMPERATURE_EXECUTE: the temperature range is fixed, so the YAML
                                    ///< `min_temperature:` / `max_temperature:` do not apply.
  bool experimental_writes{false};  ///< PRIVATE_REGISTERS: the mode and preset writes are unconfirmed on a device.
  /// HEATING_LEVEL: the main parameter of the heater's status reply carries the level it applies, which the card
  /// and the `heating_level:` sensor show (DeviceReading::HEATING_LEVEL). False for a heater whose status carries
  /// none: its status main parameter is not taken as a level, and the card shows what was last sent.
  bool status_reports_level{false};
  std::span<const HeatingModeEntry> modes;  ///< HVAC modes offered, with the value each writes.

  // --- Optional: a default stands for "unused". ---
  HeatingFp setpoint_fp{};   ///< TEMPERATURE_EXECUTE: the functional parameter sent with a setpoint.
  float visual_min_c{0.0F};  ///< Lowest target temperature the card offers (0 without a setpoint).
  float visual_max_c{0.0F};  ///< Highest target temperature the card offers (0 without a setpoint).
  /// PRIVATE_REGISTERS: how the heater's own programme shows that it runs, the temperature it heats to and
  /// the register a target set meanwhile is written to; nullptr for a heater without one.
  const HeatingProgrammePeriod *programme_period{nullptr};
  // NOLINTBEGIN(readability-redundant-member-init): a span's or optional's own default is empty, but g++'s
  // -Wmissing-field-initializers still wants the member initializer before a row may leave it out.
  std::span<const HeatingPresetEntry> presets{};     ///< Presets offered.
  std::span<const HeatingObservedState> observed{};  ///< Device-reported value -> card state.
  /// Device-reported value of `preset_fn` -> preset; empty when the mode register names the preset too
  /// (`observed`). With it, `observed` sets only the mode and this table alone sets the preset, since
  /// mode and preset live in separate registers.
  std::span<const HeatingObservedState> preset_observed{};
  /// PRIVATE_REGISTERS: the register the HVAC modes write and the card's mode is read from. Named by every
  /// private-register profile and by no other: a profile on another path reaches its device through the standard
  /// EXECUTE and has no register to name.
  std::optional<DeviceRegister> mode_fn{};
  /// PRIVATE_REGISTERS: the register the presets write, and with `preset_observed` the one the card's preset is
  /// read from. Named by exactly the profiles that name `mode_fn`; on a profile whose mode register also names the
  /// preset it is the same register.
  std::optional<DeviceRegister> preset_fn{};
  // NOLINTEND(readability-redundant-member-init)
  HeatingActionSource action_source{HeatingActionSource::REGULATOR};  ///< Where `features.action` reads from.
};

/// @brief Look up the heating profile for a (type, subtype, model).
/// @param type Node type.
/// @param subtype Subtype; one with no profile of its own falls back to the type's profile (subtype 0),
///        the same rule as find_device_type_info().
/// @param model Declared model. A model with a profile of its own gets it; any other falls back to the
///        (type, subtype) profile. No default: a caller that forgot the model would silently drive a
///        towel dryer as a radiator.
/// @return The profile, or nullptr when no climate entity drives this device.
const HeatingProfile *find_heating_profile(DeviceType type, uint8_t subtype, DeviceModel model);

/// @brief Every heating profile, in table order, for code that checks the whole table.
/// @return The whole table. A lookup for one device goes through find_heating_profile().
std::span<const HeatingProfile> heating_profiles();

/// @brief Look up the heating profile of a device record: its type, subtype and declared model.
/// @param dev The device.
/// @return The profile, or nullptr when no climate entity drives this device.
const HeatingProfile *find_heating_profile(const IoDevice &dev);

/// @brief Does a climate entity drive this device over the private register protocol?
/// @details The gate for every CMD_WRITE_PRIVATE frame the hub sends: a heater that takes the standard
///          EXECUTE must never be sent a register write. The control path is a fact of the
///          (type, subtype): a model's profile keeps the path of the profile above it (checked by
///          heating_profiles_test.cpp), so this and the other path predicates take no model.
/// @param type Node type.
/// @param subtype Subtype.
/// @return true when the profile's control path is HeatingControlPath::PRIVATE_REGISTERS.
bool device_uses_heating_registers(DeviceType type, uint8_t subtype);

/// @brief May the diagnostic register-read probes (`register_00`, `register_01`) be sent to this device?
/// @details A read of a register is the request climate support already sends to register-protocol
///          heaters, so those are allowed, and so is a water heater (device_feature::WATER_HEATER), whose
///          readings are family-0x00 registers. Every other kind -- covers, lights, switches, locks, the
///          standard-EXECUTE heaters -- is refused. This gates the probe and the register reads only; a
///          heater's register writes stay behind device_uses_heating_registers(), a water heater's
///          behind its WATER_HEATER capability.
/// @param type Node type.
/// @param subtype Subtype.
/// @return true for a register-protocol heater or a water heater.
bool device_accepts_register_probe(DeviceType type, uint8_t subtype);

/// @brief Does a climate entity drive this device with heating levels?
/// @param type Node type.
/// @param subtype Subtype.
/// @return true when the profile's control path is HeatingControlPath::HEATING_LEVEL.
bool device_uses_heating_levels(DeviceType type, uint8_t subtype);

/// @brief Does a climate entity drive this device with a temperature or an alias in the main parameter?
/// @param type Node type.
/// @param subtype Subtype.
/// @return true when the profile's control path is HeatingControlPath::TEMPERATURE_EXECUTE.
bool device_uses_heating_temperature(DeviceType type, uint8_t subtype);

/// @brief Name of a heating level, as the `heating_level:` sensor shows it.
/// @param level Level low byte (heating_level::*).
/// @return `off`, `frost protection`, `eco`, `comfort -2`, `comfort -1`, `comfort`, `boost` or `secured`;
///         nullptr for a value that is not a level.
const char *heating_level_name(uint8_t level);

/// @brief Find what a device-reported wire value shows on the card.
/// @param profile The device's profile.
/// @param wire Mode register value or level low byte.
/// @return The matching entry, or nullptr when the value is not one the profile maps.
const HeatingObservedState *find_observed_state(const HeatingProfile &profile, uint8_t wire);

/// @brief Find what a device-reported value of the preset register (`preset_fn`) shows on the card.
/// @param profile The device's profile.
/// @param wire Value of the profile's preset register.
/// @return The matching entry, or nullptr when the profile has no preset table or does not map the value.
const HeatingObservedState *find_observed_preset(const HeatingProfile &profile, uint8_t wire);

/// @brief The preset whose timed run a run-length reading sets.
/// @param profile The device's profile.
/// @param run_length A reading named by a preset's HeatingPresetEntry::run_length.
/// @return The preset, or nullptr when no preset of the profile names the reading.
[[nodiscard]] const HeatingPresetEntry *find_run_length_preset(const HeatingProfile &profile, DeviceReading run_length);

/// @brief Does the heater report the timed run that a run-length reading sets as on right now?
/// @details The one judgement of "that run is on", made on what the hub has read: the profile's preset register holds
///          the value of the preset that names the reading (find_run_length_preset()). An unread register, a profile
///          without such a preset and a device without a profile are not a run.
/// @param dev The device record.
/// @param run_length A reading named by a preset's HeatingPresetEntry::run_length.
/// @return true while the stored preset register shows the run.
[[nodiscard]] bool timed_run_is_on(const IoDevice &dev, DeviceReading run_length);

/// @brief Does the heater's own programme run right now, with no timed run on top of it?
/// @details True when the profile has a programme period, its mode register reads a value the profile's
///          observed table shows as HVAC auto and, on a profile with a preset register of its own, that
///          register reads the idle value. An unread register is not the programme. A mode value the observed
///          table does not know is not the programme either.
/// @param profile The device's profile.
/// @param dev The device record, which holds what the hub has read from the heater.
/// @return false for a profile without a programme period.
bool programme_period_active(const HeatingProfile &profile, const IoDevice &dev);

/// @brief What a register heater with a programme has shown about its temperature in force in this boot.
/// @details The hub reads that register while the programme runs (HeatingProgrammePeriod::in_force_fn). A heater that
///          has answered it with a value has the programme's registers, so from then on a target set while the
///          programme runs is a temporary override, even while a missed read leaves the value unknown. The state is
///          the store's: absent and reported marks of the in-force reading (DeviceReadingValues).
enum class InForceSupport : uint8_t {
  UNKNOWN,   ///< Not answered yet in this boot (no read, or no reply): a target while the programme runs first reads
             ///< the register and writes nothing if the heater stays silent.
  REPORTED,  ///< Answered with a value at least once: a target while the programme runs is an override. Kept until
             ///< the next boot, also when a later answer carries no value.
  ABSENT,    ///< The first answer came without a value: the heater has no such register. The hub stops reading it
             ///< until the next boot, and a target writes the comfort setpoint.
};

/// @brief What the device's record says about the temperature in force of a profile's programme.
/// @param profile The device's profile.
/// @param dev The device record.
/// @return UNKNOWN for a profile without a programme period.
[[nodiscard]] InForceSupport in_force_support(const HeatingProfile &profile, const IoDevice &dev);

/// @brief Is a register one of the profile's programme registers (the temperature in force, the override)?
/// @param profile The device's profile.
/// @param fn The register.
/// @return false for a profile without a programme period.
[[nodiscard]] bool is_programme_register(const HeatingProfile &profile, DeviceRegister fn);

/// @brief Is a register a programme register of some heater kind?
/// @details For a gate that refuses such a register on a heater whose profile has no programme.
/// @param fn The register.
/// @return true when any profile names the register as its temperature in force or its override.
[[nodiscard]] bool is_programme_register_of_any_profile(DeviceRegister fn);

/// @brief The timed-run register a target must read besides the mode, if any.
/// @details A profile that keeps boost and drying in a register of its own (a non-empty preset table) runs the
///          programme only with none on top, so once the mode shows the programme that register decides
///          whether it runs. In any other mode the programme does not run, whatever that register holds.
/// @param profile The device's profile.
/// @param dev The device record (the mode as it was just read).
/// @return The register, or std::nullopt when the mode does not show the programme or the profile has no
///         timed-run register.
std::optional<DeviceRegister> timed_run_register(const HeatingProfile &profile, const IoDevice &dev);

/// @brief The temperature a heater heats to while its own programme runs.
/// @param profile The device's profile.
/// @param dev The device record.
/// @return The temperature in force, or NaN when the programme does not run (or the profile has none) or
///         the register has not been read.
float programme_temperature_in_force(const HeatingProfile &profile, const IoDevice &dev);

/// @brief Drop the temperature in force from the device's readings when the programme does not run.
/// @details Keeps a value from an earlier run of the programme from being shown when the heater returns to it.
/// @param profile The device's profile.
/// @param[in,out] dev The device record.
void clear_inactive_programme_reading(const HeatingProfile &profile, IoDevice &dev);

/// @brief The temperature in force a read of a register brings along, when the register is the programme's override.
/// @details A read-back of the override shows the temperature the heater holds from now on, so the card shows the new
///          target at once instead of after the next poll of the temperature in force. An override of 0 (none active)
///          says nothing about it.
/// @param profile The device's profile.
/// @param fn The register that was read.
/// @param value What it held.
/// @return The temperature in force, or std::nullopt when `fn` is not the override register of a profile with a
///         programme, or the override is not a temperature.
std::optional<float> in_force_from_override_read(const HeatingProfile &profile, DeviceRegister fn, float value);

/// @brief The reading that holds the setpoint a profile's card shows as its target.
/// @param profile The device's profile.
/// @return DeviceReading::STATUS_SETPOINT for a heater commanded with a temperature in an EXECUTE, whose status
///         reply reports its setpoint; DeviceReading::SETPOINT, the comfort-setpoint register, for the others.
DeviceReading heating_setpoint_reading(const HeatingProfile &profile);

/// @brief The reading that holds the room temperature a profile's card shows as its current temperature.
/// @details A heater commanded with a temperature in an EXECUTE reports it in the current field of its status reply
///          (ADR 0169); a register heater reads it from its room-temperature register.
/// @param profile The device's profile.
/// @return DeviceReading::STATUS_ROOM_TEMPERATURE for a heater commanded with a temperature in an EXECUTE;
///         DeviceReading::ROOM_TEMPERATURE for the others.
/// \todo Untested: the thermostat and the heat pump that report it have not run on hardware.
DeviceReading heating_room_temperature_reading(const HeatingProfile &profile);

// === The registers a heater poll reads ===

/// @brief Does the card of this profile read the register of a reading?
/// @details Derived from the profile's own fields, so the poll and the card follow one fact: the room temperature
///          with `features.current_temperature`; the setpoint and its maximum with `features.target_temperature`;
///          the register of `mode_fn`; the register of `preset_fn` where the profile observes presets
///          (`preset_observed`); the register `action_source` names, with `features.action`; and the registers of
///          the programme period (the temperature in force and the override). A reading that is not one register of
///          a heater, and any reading of a profile that does not use private registers, is not read.
/// @param profile The device's profile.
/// @param reading The reading.
/// @return true when the profile's card reads the reading's register.
bool heating_profile_reads(const HeatingProfile &profile, DeviceReading reading);

/// @brief A short list of registers, in the order they are read.
/// @details Fixed capacity (one slot for every reading, since each row names at most one register), so a poll builds
///          its lists without allocating.
struct HeaterPollList {
  static constexpr size_t CAPACITY = static_cast<size_t>(DeviceReading::COUNT);  ///< Slots; at most one per row.

  /// @return The registers, in read order.
  [[nodiscard]] std::span<const DeviceRegister> registers() const { return {registers_.data(), size_}; }
  [[nodiscard]] const DeviceRegister *begin() const { return registers_.data(); }        ///< Range-for.
  [[nodiscard]] const DeviceRegister *end() const { return registers_.data() + size_; }  ///< Range-for.
  [[nodiscard]] size_t size() const { return size_; }                                    ///< Count.
  [[nodiscard]] bool empty() const { return size_ == 0; }                                ///< No register.

  /// @brief Append a register; one past the capacity is dropped (the capacity covers every row).
  void push_back(DeviceRegister fn) {
    if (size_ < CAPACITY)
      registers_[size_++] = fn;
  }

 private:
  std::array<DeviceRegister, CAPACITY> registers_{};
  size_t size_{0};
};

/// @brief The registers a device's poll reads under one policy, in read order.
/// @details Walks the reading table in table order, which is the order of the reads, and keeps a register row of the
///          policy that applies to the device: by its capability where it has one, otherwise where the device's heating
///          profile reads it (heating_profile_reads()); a device without a heating profile (a water heater) is
///          selected by capability alone. A register several rows are slices of is listed once, at its first row. A
///          WHEN_ASKED row also needs an entity that asked for it, and not to have been answered empty; a
///          ONCE_AFTER_BOOT row only until it holds a value. Which policy is read when is the caller's:
///          HeaterController runs the phases in the order its poll describes. A profile that does not use private
///          registers has no register poll, and ReadingPoll::NOT_POLLED selects nothing.
/// @param dev The device record (its kind, capabilities, what entities asked for, what it holds).
/// @param policy The policy to select.
/// @return The registers, possibly none.
HeaterPollList device_poll_reads(const IoDevice &dev, ReadingPoll policy);

/// @brief Does one of the readings a device has take its value from a status reply?
/// @details True when a row the device's capabilities select (device_reading_row()) has a status source: the main
///          parameter, a functional parameter or the battery byte. A device whose rows all read from registers has
///          no use for a status read, and its poll sends none (a water heater whose target, boost and away are
///          registers). Whether a device kind answers a status read at all is another question
///          (DeviceFeature::NO_STATUS_READ).
/// @param dev The device record (its capabilities).
/// @return true when the device's poll must send a status read to have its readings.
[[nodiscard]] bool device_has_status_reading(const IoDevice &dev);

/// @brief May a register of the table be read from or written to this device?
/// @details The one gate for every register frame the hub sends to a device: a register of the water heater's family
///          goes only to a water heater (device_feature::WATER_HEATER), a register of the heater's family only to a
///          heater a climate entity drives over the private registers (device_uses_heating_registers()). A device of
///          another kind is never sent a register frame.
/// @param dev The device record.
/// @param fn The register.
/// @return true when the device takes the register's family.
bool device_takes_register(const IoDevice &dev, DeviceRegister fn);

/// @brief Who takes a register, for a message that says why a frame was not sent.
/// @param fn The register.
/// @return "water heater" for a register of the water heater's family, "heater with private registers" otherwise.
const char *device_register_owner(DeviceRegister fn);

// === Heater writes: what a request turns into ===

/// @brief What a climate request asks for.
enum class HeatingWriteKind : uint8_t {
  MODE,    ///< Select an HVAC mode.
  PRESET,  ///< Select a preset, standard or custom.
  TARGET,  ///< Set the target temperature.
};

/// @brief One climate request, in profile terms: no ESPHome type.
struct HeatingWriteRequest {
  HeatingWriteKind kind{HeatingWriteKind::MODE};  ///< What the request asks for.
  HeatingHvacMode hvac{HeatingHvacMode::OFF};     ///< MODE: the mode.
  HeatingPresetId preset{HeatingPresetId::NONE};  ///< PRESET: the standard preset, or CUSTOM.
  const char *custom_name{nullptr};               ///< PRESET with CUSTOM: the preset's name.
  float target_c{NAN};                            ///< TARGET: the requested temperature.
  float shown_target_c{NAN};                      ///< MODE: the target the card shows now (NaN when none), for a
                                                  ///< mode that sends the target (HEATING_MP_FROM_TARGET).
};

/// @brief The period of its programme a heater says it is in, from the heating level of its status read.
enum class HeatingPeriod : uint8_t {
  UNKNOWN,  ///< Not read, no reply, or a level that is neither comfort nor eco.
  COMFORT,  ///< The level is comfort.
  ECO,      ///< The level is eco.
};

/// @brief The registers a request read to work out a radiator's period (PeriodSource::REGISTERS), each read for
///        that request; a register that was not read or gave no value stays empty.
struct ProgrammeRegisterReads {
  // NOLINTBEGIN(readability-redundant-member-init): an optional's own default is empty, but g++'s
  // -Wmissing-field-initializers still wants the member initializer before a caller may leave a field out.
  std::optional<float> override_c{};  ///< The temporary override (0x011D), 0 while none runs.
  std::optional<float> in_force_c{};  ///< The temperature in force (0x012A).
  std::optional<float> comfort_c{};   ///< The comfort setpoint (0x0103).
  // NOLINTEND(readability-redundant-member-init)
};

/// @brief The period of a radiator's programme from the registers read for a request.
/// @details A radiator reports no heating level, but its registers show the period: it holds a temporary override
///          only in an eco period, and in a comfort period (and in AUTO) the temperature in force equals the comfort
///          setpoint, while in an eco period it is lower (issues #228 and #222). So: ECO when the override reads
///          non-zero; otherwise COMFORT when the temperature in force equals the comfort setpoint, ECO when it is
///          below it; UNKNOWN when it is above it or a value is missing. Values compare in the registers' own
///          tenths of a degree, not as floats.
/// @param reads The registers read for the request.
/// @return COMFORT, ECO or UNKNOWN.
HeatingPeriod period_from_registers(const ProgrammeRegisterReads &reads);

/// @brief What the hub knows about the device a request goes to.
struct HeatingDeviceFacts {
  bool has_record{false};                              ///< The hub has a record of the device.
  float range_min_c{HEATING_TEMPERATURE_RANGE_MIN_C};  ///< Lower end of the YAML temperature range.
  float range_max_c{HEATING_TEMPERATURE_RANGE_MAX_C};  ///< Upper end of the YAML temperature range.
  float reported_setpoint_c{NAN};                      ///< The setpoint the device last reported (NaN until read).
  bool programme_runs{false};                          ///< The programme runs (programme_period_active()) on a
                                                       ///< heater that has reported its temperature in force in
                                                       ///< this boot (InForceSupport::REPORTED): a
                                                       ///< target is then a temporary override.
  bool in_force_unresolved{false};                     ///< The programme runs on a heater that has not yet answered
                                                       ///< the read of its temperature in force in this boot
                                                       ///< (InForceSupport::UNKNOWN): whether a target
                                                       ///< is an override or a comfort write is not known yet.
  /// The heater answered the read of the registers that say whether the programme runs (the mode, and the
  /// timed run where it matters), made for this request. Only a target on a profile with a programme period
  /// looks at it: without it the heater did not say what it runs.
  bool programme_state_answered{false};
  /// The period worked out from the reads made for this request (HeatingProgrammePeriod::period_source: the
  /// status level or the registers). Only a target on a profile whose override applies in an eco period only
  /// (HeatingProgrammePeriod::override_in_eco_only) looks at it, while the programme runs; UNKNOWN for every
  /// other heater.
  HeatingPeriod period{HeatingPeriod::UNKNOWN};
};

/// @brief Why a request becomes no write.
enum class HeatingRefusal : uint8_t {
  NONE,                        ///< The request becomes a write.
  NO_MATCH,                    ///< The profile offers no such mode or preset.
  NO_SETPOINT,                 ///< The profile has no adjustable setpoint.
  NO_TARGET,                   ///< The mode sends the target temperature and none is known or encodable.
  UNENCODABLE,                 ///< The target temperature cannot be encoded over the device's range (no device
                               ///< record, a temperature that is not a number, an empty range).
  OUT_OF_RANGE,                ///< The target temperature, or the target a mode sends, lies outside the device's
                               ///< encoding range: nothing is written, never an end of the range instead.
  PROGRAMME_STATE_UNANSWERED,  ///< A target on a heater with a programme whose mode (or timed run) read got no
                               ///< reply or no value (HeatingDeviceFacts::programme_state_answered): nothing is
                               ///< written, because neither register is known to be right.
  IN_FORCE_UNKNOWN,            ///< A target while the programme runs, before the heater has answered the read of its
                               ///< temperature in force in this boot (HeatingDeviceFacts::in_force_unresolved): the
                               ///< read made for the request got no reply, so nothing is written.
  PERIOD_UNKNOWN,              ///< A target while the programme runs on a heater that takes the override in an eco
                               ///< period only (HeatingProgrammePeriod::override_in_eco_only), and the status read
                               ///< made for the request gave no comfort or eco level (HeatingDeviceFacts::period):
                               ///< nothing is written, because the override or the comfort write would be a guess.
};

/// @brief How a planned write reaches the device.
enum class HeatingPlanKind : uint8_t {
  NONE,         ///< No write: see HeatingWritePlan::refusal.
  REGISTER,     ///< A private register write.
  LEVEL,        ///< A heating-level EXECUTE.
  TEMPERATURE,  ///< An EXECUTE with a temperature or an alias as the main parameter.
};

/// @brief The write a request turns into, with everything needed to send it and to read it back.
struct HeatingWritePlan {
  HeatingPlanKind kind{HeatingPlanKind::NONE};   ///< How to send it.
  HeatingRefusal refusal{HeatingRefusal::NONE};  ///< Why there is no write (kind NONE).
  std::optional<DeviceRegister> register_fn;     ///< REGISTER: the register; no other plan holds one.
  float register_value{0.0F};                    ///< REGISTER: the value, as encode_heating_payload() takes it.
  uint8_t level{0};                              ///< LEVEL: the level low byte.
  uint16_t main_parameter{0};                    ///< TEMPERATURE: the main parameter.
  HeatingFp fp{};                                ///< TEMPERATURE: the functional parameter that accompanies it.
  bool temporary_override{false};  ///< REGISTER: the write is a temporary override of the programme; a read-back
                                   ///< that differs from it is a refusal (heating_override_taken()).
  bool read_back{false};           ///< Read `register_fn` back after an accepted write.
  int8_t preset_index{-1};         ///< PRESET: index into the profile's presets of the matched entry; -1 otherwise.

  /// @return Whether the request became a write.
  [[nodiscard]] bool is_write() const { return this->kind != HeatingPlanKind::NONE; }
};

/// @brief The preset a PRESET request asks for.
/// @param profile The device's profile.
/// @param request The request.
/// @return The index into the profile's presets, or -1 when the profile offers none such.
int8_t heating_preset_index(const HeatingProfile &profile, const HeatingWriteRequest &request);

/// @brief Does a request ask the heater what it runs before it is planned?
/// @details A target on a profile with a programme period does: where it goes (the override register or the
///          comfort setpoint) depends on whether the programme runs now, and only the heater knows. Nothing
///          else reads first: a mode or preset is written as asked, a profile without a programme period has
///          one rule for every target.
/// @param profile The device's profile.
/// @param request What the card asks for.
/// @return true for a TARGET on a profile with a programme period.
bool heating_request_reads_programme_state(const HeatingProfile &profile, const HeatingWriteRequest &request);

/// @brief Collect what the hub knows about a device, for plan_heating_write().
/// @param dev The device record, or nullptr when the hub has none.
/// @param programme_state_answered Whether the read of the programme-state registers made for this request was
///        answered (HeatingDeviceFacts::programme_state_answered); false when no read was made. When it was, the
///        device's stored heating level is the one that read just refreshed and gives the period of a
///        PeriodSource::STATUS_LEVEL profile.
/// @param registers The registers read for this request, which give the period of a PeriodSource::REGISTERS profile;
///        empty when none were read.
/// @return The facts; `has_record` false for nullptr.
HeatingDeviceFacts heating_device_facts(const IoDevice *dev, bool programme_state_answered,
                                        const ProgrammeRegisterReads &registers = {});

/// @brief Decide what one climate request writes to a heater.
/// @details The single place that turns a mode, preset or target into a register write, a heating level or a
///          temperature EXECUTE: which of the three the profile's control path calls for, with which value
///          (including the main parameter of a level, an alias or an encoded temperature, and the target a
///          mode sends), and whether the register is read back afterwards. The temperature is encoded over
///          the fixed range of a profile that has one, else over the device's YAML range.
///
///          A target on a profile with a programme period is planned from what the heater just said it runs
///          (heating_request_reads_programme_state()): the facts come from a read made for this request, and
///          without an answer (HeatingDeviceFacts::programme_state_answered) the target is refused with
///          HeatingRefusal::PROGRAMME_STATE_UNANSWERED. The mode the card shows is not an input.
///
///          A target set while the programme runs (HeatingDeviceFacts::programme_runs: the heater's mode shows
///          `auto`, no timed run is on top, and it has reported a temperature in force in this boot) is a temporary
///          override: it is planned as a write of HeatingProgrammePeriod::derogation_fn with a read-back of that
///          register (HeatingWritePlan::temporary_override), and the comfort setpoint is not touched (ADR 0092). On a
///          heater that takes the override in an eco period only
///          (HeatingProgrammePeriod::override_in_eco_only, ADR 0094; the towel dryer and the radiator family) that
///          holds in an eco period; in a comfort period
///          the target is the comfort setpoint, as on the heater's panel, and a period that is not known
///          (HeatingDeviceFacts::period) is refused with HeatingRefusal::PERIOD_UNKNOWN.
///          In any other mode, and on a heater that answered the read of its temperature in force without a
///          value (InForceSupport::ABSENT), it writes the comfort setpoint. While the programme runs and
///          the heater has not answered the read of its temperature in force yet
///          (HeatingDeviceFacts::in_force_unresolved) the target is refused with HeatingRefusal::IN_FORCE_UNKNOWN:
///          neither write is right before the heater has answered, so a silent heater gets no write.
///          A towel dryer takes the override in an eco period and refuses it in a comfort period (issue #202),
///          which is why it writes the comfort setpoint there.
///          \todo A Thermor EMOTION 3 H radiator takes the override in an eco period and refuses it in a comfort
///                period too (issue #228), and has no rule of its own yet. Not tried on an AGILIA; a Sauter Hekla
///                refused it in AUTO (issue #222).
/// @param profile The device's profile.
/// @param request What the card asks for.
/// @param facts What the hub knows about the device.
/// @return The plan; `kind` NONE with a `refusal` when the request is no write.
HeatingWritePlan plan_heating_write(const HeatingProfile &profile, const HeatingWriteRequest &request,
                                    const HeatingDeviceFacts &facts);

/// @brief Did the heater take a temporary override? Compares the read-back of the override register with
///        the request, in the register's resolution of a tenth of a degree.
/// @param requested_c The temperature written.
/// @param read_back_c The temperature the register holds afterwards (NaN when the read-back failed).
/// @return true when the register holds what was asked.
bool heating_override_taken(float requested_c, float read_back_c);

// === The climate card: what it shows ===

/// @brief The heating / idle state a card shows.
enum class HeatingAction : uint8_t {
  OFF,      ///< The heater is off.
  HEATING,  ///< The element is heating.
  IDLE,     ///< On, and the element is not heating.
};

/// @brief What a climate card shows, in profile terms: no ESPHome type.
/// @details Folded from the heater's readings (reduce_heating_card()) and from the last command
///          (command_heating_card()). The two bookkeeping flags decide how the two meet: until a reading has
///          arrived the card shows what was commanded, afterwards what the heater reports and, where nothing
///          reads the mode back, the mode last commanded.
struct HeatingCardState {
  HeatingHvacMode mode{HeatingHvacMode::OFF};  ///< The HVAC mode shown.
  int8_t preset_index{-1};                     ///< Index into the profile's presets shown, or -1 for none.
  float target_c{NAN};                         ///< The target temperature shown; NaN when none is known.
  float current_c{NAN};                        ///< The measured temperature; NaN until read or on a sensor fault.
  float max_target_c{HEATING_TEMP_MAX_C};      ///< Upper end of the target range the card offers.
  HeatingAction action{HeatingAction::OFF};    ///< Heating, idle or off.
  bool observed{false};                        ///< A reading has been folded in: readings, not commands, decide
                                               ///< (reduce_heating_card() names the one that does not count).
  bool mode_commanded{false};                  ///< A mode was commanded, by a mode command or by a frame that
                                               ///< switches the device on (matters where nothing reads the mode).

  /// @brief Do the two cards show the same thing?
  /// @details Compares what a card displays (mode, preset, temperatures, range, action), not the two
  ///          bookkeeping flags, so a flag flipping alone is no change to publish. Two NaN temperatures are
  ///          the same state, not a change.
  /// @param other The card to compare with.
  [[nodiscard]] bool shows_same_as(const HeatingCardState &other) const;
};

/// @brief What a command leaves on the card.
struct HeatingCardCommand {
  HeatingCardState card;  ///< The card after the command.
  bool shown{false};      ///< The card takes something from the command: no reading has been folded in yet, or it
                          ///< commands a mode that nothing reads back. False when the heater's own report decides.
};

/// @brief The target range a card offers.
struct HeatingCardRange {
  float min_c;  ///< Lowest target.
  float max_c;  ///< Highest target.
};

/// @brief The target range the card of a device offers.
/// @details The card never offers a target the device cannot take. A heater whose target travels in the main
///          parameter offers the part of the profile's visual range (`visual_min_c` to `visual_max_c`) that lies
///          inside its encoding range: the YAML `min_temperature:` / `max_temperature:`, or the fixed range of a
///          profile that has one. The default encoding range holds the whole visual range, so such a card offers the
///          visual range unchanged; a narrower YAML range narrows it, and one that misses the visual range entirely
///          leaves the card the encoding range itself. Every other profile offers its visual range: the register
///          profiles' is the write range of the setpoint register.
/// @param profile The device's profile.
/// @param yaml_min_c Lower end of the YAML temperature range.
/// @param yaml_max_c Upper end of the YAML temperature range.
HeatingCardRange heating_card_range(const HeatingProfile &profile, float yaml_min_c, float yaml_max_c);

/// @brief The range a device encodes its temperature main parameter over.
/// @details The one answer every encode and decode of a status temperature asks: a water heater's target range (the
///          range of the row of DeviceReading::HOT_WATER_TARGET its capabilities select), the fixed range of a heater
///          profile that has one, otherwise the range the YAML declared for the device
///          (IoDevice::temperature_range_min_c and `_max_c`).
/// @param dev The device record.
/// @return The range.
HeatingCardRange device_temperature_range(const IoDevice &dev);

/// @brief Encode a target temperature as a main parameter over a range, judging it as every temperature heater does.
/// @param range The encoding range (device_temperature_range()).
/// @param celsius The target.
/// @param[out] main_parameter The encoded value; untouched unless NONE is returned.
/// @return NONE when encoded; OUT_OF_RANGE for a finite target outside a valid range, nothing being written, never
///         an end of the range instead; UNENCODABLE for a target that is not a number or an empty range.
HeatingRefusal encode_temperature_target(HeatingCardRange range, float celsius, uint16_t &main_parameter);

/// @brief The card of a heater nothing has been read from yet.
/// @details Its target range reaches up to the card range's upper end (heating_card_range()) where the profile has
///          a setpoint.
/// @param profile The device's profile.
/// @param yaml_min_c Lower end of the YAML temperature range.
/// @param yaml_max_c Upper end of the YAML temperature range.
HeatingCardState initial_heating_card(const HeatingProfile &profile, float yaml_min_c = HEATING_TEMPERATURE_RANGE_MIN_C,
                                      float yaml_max_c = HEATING_TEMPERATURE_RANGE_MAX_C);

/// @brief Fold a heater's readings into the card.
/// @details The mode or level, the preset kept in a register of its own, the temperatures (while the
///          programme runs, the temperature in force replaces the comfort setpoint), the action and the heater's own
///          maximum setpoint, never past the profile's upper end. A value the profile does not map leaves the card as
///          it was. Where nothing reads the mode, a device that reports a setpoint or an alias is evidently on, so the
///          card shows heat until a mode is commanded. Sets `observed` once any reading was present, except that the
///          room temperature alone of a heater commanded with a temperature in an EXECUTE is shown and counts for
///          neither: its status may report no target with it (ADR 0169).
/// @param profile The device's profile.
/// @param dev The device record, which holds what the hub has read from the heater.
/// @param prior The card before the readings.
/// @return The card after them.
HeatingCardState reduce_heating_card(const HeatingProfile &profile, const IoDevice &dev, const HeatingCardState &prior);

/// @brief Does the frame of a planned write switch the device on?
/// @details True for a temperature write whose functional parameter makes the device follow it: the thermostat's
///          manual mode (FP9) and the heat pump's on (FP16). A plain temperature or an alias sent alone switches
///          nothing. Where nothing reads the mode back, this is what an accepted write tells about the mode.
/// @param plan The planned write.
/// @return Whether the device heats once the write was accepted.
bool heating_plan_switches_on(const HeatingWritePlan &plan);

/// @brief What the card shows after a command the heater accepted.
/// @details The one place the commanded and the observed state meet. Once a reading has been folded in, the
///          card follows the read-back and the command changes nothing (a mode on a profile that never reads
///          its mode back is the exception: the command stands, and so does the heat of a target or preset
///          whose frame switches the device on, heating_plan_switches_on()). Before that the card takes the
///          command: a mode, which on the register and level paths supersedes the preset; a preset, shown as
///          the read-back would show it (through the profile's observed tables) or, where nothing is read back,
///          as the preset itself; a target, which on a temperature heater ends an alias preset. A mode command
///          and a frame that switches the device on set `mode_commanded`; a target or preset is never shown
///          on a card with a reading.
/// @param profile The device's profile.
/// @param request The request that was sent.
/// @param plan The plan it became; its `preset_index` names the preset a preset request matched.
/// @param prior The card before the command.
/// @return The card after it and whether the command is shown.
HeatingCardCommand command_heating_card(const HeatingProfile &profile, const HeatingWriteRequest &request,
                                        const HeatingWritePlan &plan, const HeatingCardState &prior);

/// The readings that answer one field of the card; COUNT where there is none.
using HeatingAnswerReadings = std::array<DeviceReading, 2>;

/// @brief The readings that say what the heater made of an accepted climate write (ADR 0179): a new answer of one of
/// them decides what the card shows in the field the request asked for.
/// @details On a register heater the reading of the register the plan writes. A target is the exception while the
///          programme runs, because the card then shows the temperature in force: that reading answers a comfort
///          setpoint, and it or the override register answers an override. A level heater answers with its level, where
///          its status reports one. A heater commanded with a temperature answers a target or a preset with the target
///          field of its status.
/// @param profile The device's profile.
/// @param dev The device record at the acceptance.
/// @param request The accepted request.
/// @param plan The plan it became.
/// @return The readings; COUNT in both places when no reading ever answers the field.
HeatingAnswerReadings heating_answer_readings(const HeatingProfile &profile, const IoDevice &dev,
                                              const HeatingWriteRequest &request, const HeatingWritePlan &plan);

/// @brief How far a profile's heater has been confirmed on hardware.
enum class HeatingHardwareStatus : uint8_t {
  UNVALIDATED,          ///< Not run on hardware: the temperature EXECUTE paths, or no profile.
  LEVELS_CONFIRMED,     ///< Heating levels: every level but Boost confirmed; no level read-back.
  WRITES_EXPERIMENTAL,  ///< Readings and setpoint confirmed; the mode and preset writes are not.
  CONFIRMED,            ///< Setpoint, mode, presets and read-back confirmed.
};

/// @brief How far a heater's profile has been confirmed on hardware.
/// @param profile The device's profile, or nullptr while the type is unknown.
/// @return UNVALIDATED for nullptr and for the temperature EXECUTE profiles, LEVELS_CONFIRMED for the heating-level
///         profile, otherwise CONFIRMED or WRITES_EXPERIMENTAL for a register profile.
HeatingHardwareStatus heating_hardware_status(const HeatingProfile *profile);

}  // namespace home_io_control
}  // namespace esphome
