#pragma once

/// @file device_model.h
/// @brief IO-Homecontrol capability predicates, the kind names, the discovery decode and runtime device state.
/// @ingroup hioc_devices
///
/// The capability predicates, the names of the kinds and of a one-way frame's target (read from the type and
/// named-position tables), the discovery-answer decode into a device record, position/tilt report decoding and
/// the IoDevice runtime struct. The kind enums (DeviceType, DeviceModel, DeviceCapabilityClass, CoverCommand) are in
/// proto_device_kinds.h; the per-(type, subtype) names and flags live in the table in
/// device_types.h.

#include "proto_codecs.h"
#include "proto_constants.h"
#include "device_features.h"
#include "proto_device_kinds.h"
#include "proto_frame.h"
#include "device_heating.h"
#include "device_dhw.h"
#include "device_heater_clock.h"
#include "device_heating_slots.h"
#include "proto_rssi.h"
#include "proto_sizes.h"

#include <bitset>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace esphome {
namespace home_io_control {

/// @brief Convert a DeviceType to a lowercase string identifier.
/// @param type Device type enum.
/// @return Null‑terminated string name (e.g., "roller_shutter"), or "unknown" for a value the
///         table does not name.
const char *device_type_name(DeviceType type);

/// @brief Return the YAML-friendly device-type name for types exposed in the Python schema.
/// @param type Device type enum.
/// @return Null‑terminated string (e.g., "exterior_venetian_blind"), or nullptr if the type
///         has no symbolic YAML alias (user must use a raw numeric value).
const char *yaml_device_type_name(DeviceType type);

/// @brief Get a human‑readable name for the capability class of a (type, subtype) row.
/// @param type Device type.
/// @param subtype Device subtype; a subtype row can differ from its type's row.
/// @return String like "cover", "light", "switch", "unknown".
const char *device_capability_class_name(DeviceType type, uint8_t subtype);

/// @brief Get a human-readable name for a CoverCommand.
/// @param cmd The cover command to name.
/// @return Null-terminated string such as "STOP", "FAVORITE", "VENT", "PARTIAL", "PEDESTRIAN" or "RAIN_OVERRIDE_OPEN".
const char *cover_command_name(CoverCommand cmd);

/// @brief Does this device take position EXECUTEs (a percent, on / off, or stop in the main
/// parameter) and answer status requests (0x03)?
/// @details Read from the capability class of the (type, subtype) row; one rule serves both
///          questions because every kind that takes position EXECUTEs reports its state with a
///          status request.
/// @param type Device type.
/// @param subtype Device subtype.
/// @return true for covers, lights, switches, locks and heat-level heaters.
bool device_takes_execute_position(DeviceType type, uint8_t subtype);

/// @brief Does this device never move, so a status reply must not start the movement settle loop?
/// @details Heaters commanded with an EXECUTE (heating levels or temperatures; climate profile) and exterior heating (a
/// heat level in the
///          position field) have no motion; their status "stopped" flag is not consulted.
/// @param type Device type.
/// @param subtype Device subtype.
/// @return true when the device has no motion.
bool device_has_no_motion(DeviceType type, uint8_t subtype);

/// @brief Can a climate entity drive this device?
///
/// True exactly when a heating profile exists for (type, subtype) (device_heating_profiles.h): the
/// electrical heater with an adjustable setpoint (52/1, private registers) and the plain electrical
/// heater (52/0, heating levels). This only says a climate entity may bind; whether the private
/// register protocol may be sent to the device is device_uses_heating_registers().
/// @param type Device type.
/// @param subtype Device subtype.
/// @return true for devices that have a heating profile.
bool device_supports_climate_control(DeviceType type, uint8_t subtype);

/// @brief Human‑readable operation profile name for a device kind.
/// Used for logging and diagnostics.
/// @param type Device type.
/// @param subtype Device subtype; a cover is "cover_position_tilt" only when its (type, subtype) has a slat
///        angle, and "cover_discrete" when it has no intermediate positions.
/// @return String such as "cover_position", "cover_position_tilt", "cover_discrete", "binary_on_off", "lock", etc.
const char *device_operation_profile_name(DeviceType type, uint8_t subtype);

/// @brief Human-readable device type string for diagnostics, including the raw numeric value.
/// @param type Device type.
/// @return String such as "horizontal_awning (0x10)", or the raw hex form ("0x1A") when the
///         type has no symbolic name. The value is printed in full ("0x3FF").
std::string format_device_type_diagnostic(DeviceType type);

/// @brief A device type as raw hexadecimal.
/// @param type Device type.
/// @return The value in at least two digits, e.g. "0x1A" or "0x3FF".
std::string format_device_type_hex(DeviceType type);

/// @brief The destination label a decoded 1W frame renders as in a log line.
///
/// Shared by the RX path (hub_internal.h's `log_1w_remote_frame()`) and the TX path
/// (`OneWayTransmitter::send_burst()`) so the two cannot drift into naming the same address
/// differently. The all-devices broadcast decodes to the sentinel `DeviceType::UNKNOWN`, whose
/// bare `device_type_name()` would render as `unknown`; this special-cases it to `all` instead.
/// @param info Already-decoded frame info (see decode_1w_frame()).
/// @return `"all"` for the all-devices broadcast, else the target class's name.
const char *oneway_target_label(const OneWayFrameInfo &info);

/// @brief The speed a cover's position moves ask the motor for (ADR 0065).
///
/// The 8-byte execute frame carries a speed profile byte; the 6-byte frame a wall pad sends carries
/// none and leaves the speed to the motor. Like `inverted`, a YAML-declared preference: nothing on
/// the wire reports which one a device is moved with. The enumerator for "the motor's own speed" is
/// not a bare `DEFAULT`, which the Arduino core defines as a macro on some targets.
enum class TravelSpeed : uint8_t {
  MOTOR_DEFAULT = 0,  ///< The 6-byte frame with no profile: the motor's own speed, as its wall pad moves it.
  SILENT = 1,         ///< Profile 0x05, the manufacturer app's silent operation: slower than the motor's own.
  FAST = 2,           ///< Profile 0x06: the 8-byte frame with the fast speed block, sent only when chosen.
};

/// @brief Get the name a travel speed is configured and published under.
/// @param speed The speed to name.
/// @return "default", "silent" or "fast".
const char *travel_speed_name(TravelSpeed speed);

/// @brief Look up a travel speed by the name travel_speed_name() gives it.
/// @param name "default", "silent" or "fast".
/// @param speed Set to the matching speed on success, untouched otherwise.
/// @return true when the name is one of the three.
bool parse_travel_speed(const std::string &name, TravelSpeed &speed);

/// @brief A device's coarse battery level, as it reports it in byte 1 of its status payload.
///
/// Three levels, not a percentage. Only FULL_CHARGE has been seen on real hardware so far (every
/// solar Somfy capture in the corpus, in daylight); LOW_CHARGE and NORMAL_CHARGE are the two values
/// below it and have not been observed. Mains devices report NOT_REPORTED.
/// The names avoid a bare `LOW`, which the Arduino core defines as a macro.
enum class BatteryState : uint8_t {
  NOT_REPORTED = 0,   ///< The device does not report a battery (mains powered), or no status was read yet.
  LOW_CHARGE = 1,     ///< Battery low.
  NORMAL_CHARGE = 2,  ///< Battery neither low nor full.
  FULL_CHARGE = 3,    ///< Battery full.
};

/// @brief Get the name a battery level is published under.
/// @param state The level to name.
/// @return "low", "normal" or "full", or "not_reported" for NOT_REPORTED.
const char *battery_state_name(BatteryState state);

/// @brief Decode the coarse battery level from byte 1 of a status payload (CMD_PRIVATE_RESP to a
/// status poll, or CMD_STATUS_UPDATE).
/// @param status_byte data[1] of the payload.
/// @return The level held in bits 5-6 (STATUS_BATTERY_MASK); the other bits are ignored.
BatteryState decode_battery_state(uint8_t status_byte);

// ============================================================================
// Position Report Decoding
// ============================================================================

/// Target-reached tolerance expressed in raw IO-Homecontrol position units.
/// 100 raw units out of 51200 full-scale is about 0.195%, so this only absorbs
/// tiny target/current mismatches from device rounding or early stopped flags.
static constexpr uint16_t STATUS_POS_TOLERANCE_RAW = 100;

// ============================================================================
// Device State
// ============================================================================

/// @brief Sentinel value meaning "position is not known yet".
/// Matches POS_UNKNOWN (0xD4 = 212 decimal) for easy debugging.
static constexpr float UNKNOWN_POSITION = 212.0F;

/// @brief EMA weight denominator and fixed-point scale for `IoDevice::rssi_ema_scaled`.
/// One constant serves both roles by construction: the update `S += x − round(S/N)` blends each
/// new sample `x` in at weight 1/N while keeping `S = N × EMA`.
static constexpr int16_t RSSI_EMA_SCALE = 8;

/// @brief What the hub predicted ahead of confirmation, kept apart from what the device reported.
///
/// The observed fields on IoDevice (`position`, `target`, `tilt`, `is_stopped`) mean "this is what
/// the device last told us" and are never written by a guess. Anything the hub predicts — to give
/// the Home Assistant UI immediate feedback across the queue-dispatch and exchange gap — lands
/// here instead, so it can be withdrawn when the command that produced it fails
/// (DeviceRegistry::rollback_optimistic()) without risking a real observation.
///
/// Consumers read through effective_target() / effective_tilt() / effective_is_stopped() rather
/// than either set of fields directly.
struct OptimisticState {
  /// Predicted movement. NONE defers to the observed `is_stopped`; a bool could not express
  /// "predict stopped" (apply_optimistic_stop) distinctly from "no prediction".
  enum class Motion : uint8_t {
    NONE = 0,  ///< No movement prediction; the observed `is_stopped` decides.
    MOVING,    ///< Predicted to be travelling (a position command was issued).
    STOPPED,   ///< Predicted to be at rest (a STOP was issued).
  };

  float target{UNKNOWN_POSITION};  ///< Predicted main-position target, or UNKNOWN_POSITION.
  float tilt{UNKNOWN_POSITION};    ///< Predicted slat angle, or UNKNOWN_POSITION.
  Motion motion{Motion::NONE};     ///< Predicted movement state.
  /// True while a pending STOP replaced a `Motion::MOVING` prediction that a failed STOP should
  /// bring back (DeviceRegistry::rollback_optimistic()). A failed STOP means the device keeps
  /// travelling, and a device that reports nothing mid-travel has no observation to fall back on
  /// that still carries the direction. Only set alongside `Motion::STOPPED`.
  bool stop_replaced_movement{false};
  float stop_replaced_target{UNKNOWN_POSITION};  ///< The replaced `target`; meaningful only with the flag.

  /// @return true when nothing is predicted, so a rollback would be a no-op.
  [[nodiscard]] bool empty() const {
    return target == UNKNOWN_POSITION && tilt == UNKNOWN_POSITION && motion == Motion::NONE && !stop_replaced_movement;
  }
  /// Withdraw every prediction.
  void clear() { *this = {}; }
  /// Withdraw the position prediction; call when a decoded position observation supersedes it.
  /// Clears `motion` with `target` because apply_optimistic_target() sets the two together, and
  /// the replaced movement with them: an observation outranks every guess about travel.
  void clear_position() {
    target = UNKNOWN_POSITION;
    motion = Motion::NONE;
    forget_replaced_movement();
  }
  /// Drop the movement a STOP replaced, once nothing can roll the STOP back any more.
  void forget_replaced_movement() {
    stop_replaced_movement = false;
    stop_replaced_target = UNKNOWN_POSITION;
  }
  /// Withdraw the tilt prediction; call when a decoded tilt observation supersedes it.
  void clear_tilt() { tilt = UNKNOWN_POSITION; }
};

/// @brief The last "stopped" report a device sent away from its own target, kept to confirm the next.
///
/// A cover can come to rest a little off its target and say so (a VELUX SSL 119-171 raw short of
/// an end stop, a Somfy pergola 378-479 raw off an intermediate target; corpus
/// velux_ssl_statuspoll_stopped_off_target and somfy_pergola_louver_statuspoll_replies_sx1262).
/// A second report naming the same target and the same current position confirms the device is
/// at rest there (decisions::classify_stopped_report()). Observed values only, never a prediction.
struct StopCandidate {
  float target{UNKNOWN_POSITION};    ///< Target the device reported with the off-target "stopped".
  float position{UNKNOWN_POSITION};  ///< Current position it reported with it.

  /// @brief True when a report is remembered.
  [[nodiscard]] bool armed() const { return target != UNKNOWN_POSITION && position != UNKNOWN_POSITION; }
  /// @brief Forget the remembered report.
  void clear() { *this = {}; }
};

/// @brief The values of a device's readings, and which of them the device has, was asked for or does not have.
/// @details One store per device for every source of a reading (a private register, a status reply, a data object,
///          the answer to an event subscription or a limitation read),
///          indexed by a slot, the number of the reading in the reading table (DeviceReading,
///          device_readings.h; a static_assert there keeps every reading within SLOTS). Runtime only, until the
///          next boot: nothing is persisted. A slot holds a value or not, independently of two flags:
///           - asked: an entity of the YAML wants the reading, so the hub's poll reads it;
///           - absent: the device does not have the reading (it answered the read without a value, or the hub cannot
///             ask for it), so the hub reads it no more.
///           - reported: a value was stored in this boot; it outlives clear() and mark_absent().
///          Every answer of the device is counted per slot (answers()), so a caller can tell whether a reading was
///          taken again after a given moment, also when the device answered the value it already held or none.
///          A value that is stored is no longer absent; a reading found absent holds no value. Every reading read
///          through reading_value() is held here, whichever source filled it.
struct DeviceReadingValues {
  static constexpr size_t SLOTS = 107;  ///< Number of readings the store can hold.

  /// @brief Keep a value; the slot is no longer absent. A NaN is a value too (a sensor the device reports as faulty).
  void store(size_t slot, float value) {
    if (slot >= SLOTS)
      return;
    this->values_[slot] = value;
    this->answers_[slot]++;
    this->held_.set(slot);
    this->reported_.set(slot);
    this->absent_.reset(slot);
  }
  /// @brief Forget the value of a reading: it reads as never read again. Absent, asked and reported stay as they are.
  /// The hub's own doing (a value too old to show), so it is no answer of the device.
  void clear(size_t slot) {
    if (slot < SLOTS)
      this->held_.reset(slot);
  }
  /// @brief The device answered the reading with something that is no value of it, and the value held before stays:
  /// counted as an answer, nothing else.
  void count_answer(size_t slot) {
    if (slot < SLOTS)
      this->answers_[slot]++;
  }
  /// @brief The device answered that the reading has no value now: clear(), counted as an answer.
  void store_no_value(size_t slot) {
    this->count_answer(slot);
    this->clear(slot);
  }
  /// @brief Mark the device as not having this reading; a value held before is dropped. Reported stays as it is.
  void mark_absent(size_t slot) {
    if (slot >= SLOTS)
      return;
    this->answers_[slot]++;
    this->absent_.set(slot);
    this->held_.reset(slot);
  }
  /// @brief Declare that an entity wants this reading read. A reading already found absent stays absent.
  void ask(size_t slot) {
    if (slot < SLOTS)
      this->asked_.set(slot);
  }
  /// @return The value, or nullopt when never read, cleared, absent or out of range.
  [[nodiscard]] std::optional<float> value(size_t slot) const {
    return slot < SLOTS && this->held_.test(slot) ? std::optional<float>{this->values_[slot]} : std::nullopt;
  }
  /// @return true once the device was found not to have this reading.
  [[nodiscard]] bool absent(size_t slot) const { return slot < SLOTS && this->absent_.test(slot); }
  /// @return How often the device answered this reading: with a value, with none (store_no_value(), count_answer()) or
  ///         that it does not have it (mark_absent()). Wraps at 256: only a difference between two calls says
  ///         something.
  [[nodiscard]] uint8_t answers(size_t slot) const { return slot < SLOTS ? this->answers_[slot] : 0; }
  /// @return true once a value was stored in this boot, also when it was cleared or dropped since.
  [[nodiscard]] bool reported(size_t slot) const { return slot < SLOTS && this->reported_.test(slot); }
  /// @return true while an entity wants this reading read.
  [[nodiscard]] bool asked(size_t slot) const { return slot < SLOTS && this->asked_.test(slot); }

 private:
  using Mask = std::bitset<SLOTS>;
  float values_[SLOTS]{};
  uint8_t answers_[SLOTS]{};  ///< Per slot: the count of answers(), wrapping.
  Mask held_;                 ///< Bit per slot: a value is stored.
  Mask absent_;               ///< Bit per slot: the device does not have the reading.
  Mask asked_;                ///< Bit per slot: an entity wants the reading read.
  /// Bit per slot: the device answered with a value in this boot, kept by clear() and mark_absent().
  Mask reported_;
};

/// @brief Whether a cover's motor refuses commands at automation priority, as its last answer to one said.
///
/// A device that something has locked at a higher priority refuses a level-7 command with PRIORITY_LOCKED. A Somfy
/// motor behind a wired Smoove Uno io does while that A/M switch is on M, and takes the command on A; the status in
/// its reply to a command it takes is the same in both. The refusal does not say what holds the lock. UNKNOWN until
/// such a command was answered, a linked A/M switch was heard flipping or the priority-level read was answered
/// (decisions_automation_lock.h).
enum class AutomationLock : uint8_t { UNKNOWN, FREE, LOCKED };

/// @brief The length a user set for one kind of timed run on a heater (a towel dryer's boost or drying run).
/// @details The dryer keeps no readable place for it, so the hub holds it (ADR 0153), by the reading it is written to.
struct RunLengthSetting {
  size_t slot{0};      ///< The slot of the reading the length is written to (DeviceReadingValues).
  uint8_t zone{1};     ///< The zone of that reading, from 1.
  float length{0.0F};  ///< The length as the user set it, in the unit of that reading.
};

/// @brief Runtime state of a paired IO‑Homecontrol device.
struct IoDevice {
  uint8_t node_id[NODE_ID_SIZE]{};       ///< Device's 3‑byte radio address.
  DeviceType type{DeviceType::UNKNOWN};  ///< Device type (shutter, awning, etc.).
  uint8_t subtype{0};                    ///< Device subtype (manufacturer‑specific).
  DeviceModel model{DeviceModel::NONE};  ///< YAML-declared product model below the subtype (`io_model:`); never
                                         ///< on the wire. Resolver input, like `dimmable`.
  char name[DEVICE_NAME_BUFFER_SIZE]{};  ///< Cached UTF-8 device name decoded from Latin-1 wire payloads.
  float position{UNKNOWN_POSITION};      ///< Current position: 0=open, 100=closed, or UNKNOWN_POSITION.
  float tilt{UNKNOWN_POSITION};          ///< Current tilt: 0=closed, 100=open, or UNKNOWN_POSITION.
  float target{UNKNOWN_POSITION};        ///< Target position the device is moving toward.
  bool is_stopped{true};                 ///< True if device is not moving.
  ExecutionState execution_state{ExecutionState::UNDEFINED};  ///< Execution state of the last status report that
                                                              ///< carried one; UNDEFINED until then, and for a
                                                              ///< device that has no motion.
  StopCandidate stop_candidate{};      ///< Last off-target "stopped" report, to confirm the next one.
  bool reports_remaining_time{false};  ///< The device has sent a nonzero remaining time in a status reply, so
                                       ///< its zero means "about to stop" rather than "not provided".
  DeviceFeatures features;             ///< What this device can do, resolved by resolve_device_features(). Every
                                       ///< capability check on a registered device reads this set.
  DeviceCapabilityClass entity_class{
      DeviceCapabilityClass::UNKNOWN};  ///< Class of the entity that declared the
                                        ///< device; UNKNOWN for a device no entity declared (the type's class then
                                        ///< applies). Resolver input.
  std::optional<bool> invert_override = std::nullopt;  ///< YAML `invert_position:` when declared; wins over the kind's
                                                       ///< default. Resolver input.
  bool inverted{false};  ///< True if open/close positions are swapped (e.g., horizontal awning).
                         ///< Resolved: `invert_override`, else device_feature::INVERTED.
  TravelSpeed travel_speed{TravelSpeed::MOTOR_DEFAULT};  ///< Speed profile of position moves. Like `inverted`, a
                                                         ///< YAML-declared preference: nothing on the wire reports it.
  bool optimistic_state{true};     ///< True if a requested value may be shown ahead of the device's answer: a cover's
                                   ///< `target` prediction (ADR 0030), a heater entity's requested value (ADR 0179).
  bool low_power{false};           ///< YAML-declared: this target is a low-power / duty-cycled receiver, so
                                   ///< directed frames set CTRL1_LOW_POWER and use the long wake-up preamble.
                                   ///< A protocol-reported class exists (discovery Multi Information Byte) but
                                   ///< is surfaced through the pairing/scan snippet, never applied at runtime.
  bool dimmable{false};            ///< YAML-declared `dimmable: true` of a LIGHT entity. Resolver input: it
                                   ///< alone decides a light's device_feature::LEVELS (unless the kind is main
                                   ///< parameter only; light subtype 58 is on/off only, VELUX KLF 200 API v3.18,
                                   ///< App. 2).
  uint8_t last_result_code{0};     ///< Last CMD_ERROR_RESP result byte (0 = none recorded). See
                                   ///< command_result_name()/is_limitation_result() in proto_constants.h. Cleared by
                                   ///< the next successful status/command reply for this device. Note: 0 is also the
                                   ///< real RESULT_UNKNOWN_STATUS_REPLY wire value, so that specific explicit reply is
                                   ///< indistinguishable here from "nothing recorded yet" — a known, accepted tradeoff.
  uint32_t last_result_at_ms{0};   ///< millis() timestamp of last_result_code, 0 when none recorded.
  bool speed_block_warned{false};  ///< The hub has logged, in this boot, that this device answered the speed
                                   ///< block with "parameter unknown". Run-time only, never persisted.
  /// What the device's last answer to a command at automation priority or to the priority-level read, or a heard flip
  /// of a linked A/M switch, said about its lock. Run-time only, never persisted.
  AutomationLock automation_lock{AutomationLock::UNKNOWN};
  /// YAML `automation_lock: true` of a cover: the hub asks this device whether automations are locked
  /// (priority-level read at level 7, ADR 0156). Set by the declaring entity and kept by DeviceRegistry::put().
  bool automation_lock_read{false};
  uint32_t reported_result_codes{0};          ///< The result codes other than the speed block's that this device has
                                              ///< answered an EXECUTE with in this boot, one
                                              ///< decisions::result_code_bit() each: the first warns, a repeat logs at
                                              ///< DEBUG. Run-time only, never persisted.
  uint32_t reported_status_read_codes{0};     ///< The non-zero result codes this device has answered a status read
                                              ///< with in this boot, one decisions::result_code_bit() each, kept
                                              ///< apart from reported_result_codes so an EXECUTE's code does not
                                              ///< silence a read's. Run-time only, never persisted.
  uint8_t last_commander[NODE_ID_SIZE]{};     ///< Node ID of the controller that last commanded this device, as
                                              ///< reported verbatim by the device in its own status payload. All
                                              ///< zeroes until a status reply carrying the record has been decoded
                                              ///< (see decode_last_command_record() in proto_codecs.h).
  uint8_t last_command_originator{0};         ///< That command's Command Originator byte (ORIGINATOR_* in
                                              ///< proto_constants.h). Only meaningful when `has_last_command`.
  bool has_last_command{false};               ///< True once a status reply carried a well-formed last-command record.
  bool limited_by_rain{false};                ///< Derived from observed status replies, never from a prediction
                                              ///< (decisions::is_rain_limited(); ADR 0030 keeps predictions apart):
                                              ///< the last move was ordered by the rain sensor, or a position
                                              ///< command was clamped while rain protection was recently active.
                                              ///< Separate from `last_result_code`, which only an explicit
                                              ///< CMD_ERROR_RESP sets.
  uint32_t last_rain_evidence_ms{0};          ///< millis() of the last status reply that named the rain sensor as the
                                              ///< last commander; 0 = never. Memory for the clamp rule, aged out
                                              ///< by RAIN_EVIDENCE_HOLD_MS.
  uint32_t last_status{0};                    ///< millis() timestamp of last received status.
  int16_t last_rssi_dbm{RSSI_UNKNOWN_DBM};    ///< Most recent raw RSSI sample (dBm), or RSSI_UNKNOWN_DBM.
  int16_t rssi_ema_scaled{RSSI_UNKNOWN_DBM};  ///< Smoothed RSSI as fixed point in 1/RSSI_EMA_SCALE dBm — read
                                              ///< through device_rssi_ema_dbm(), updated by
                                              ///< detail::update_link_health() in entity_helpers.h. Fixed point
                                              ///< (rather than whole dBm) keeps sub-dBm EMA contributions from
                                              ///< vanishing to integer truncation, so the average converges on a
                                              ///< stable signal instead of stalling up to RSSI_EMA_SCALE−1 dBm
                                              ///< away. RSSI_UNKNOWN_DBM before the first sample.
  uint32_t last_seen_ms{0};  ///< millis() of the last frame received from this device (any command), 0 = never.
  /// The start and the end of an electric water heater's dated absence, from its writing to its end, as the hub wrote
  /// them or as the heater answered registers 0x0062 and 0x0063 (ADR 0161); empty while no dated absence is held, or
  /// before it has been read. Run-time only, never persisted.
  std::optional<DhwAbsenceWindow> dhw_absence;
  /// The hub itself started the electric water heater's present absence, with no end: the dates the registers still
  /// hold are those of an earlier one. Run-time only, never persisted.
  bool dhw_absence_without_end{false};
  /// How far the heater's clock was from the hub's time when it was last read, in seconds, negative when the heater is
  /// behind (ADR 0164). Set only for a heater whose entity shows it; empty before the first read, and while either
  /// time is unknown. Run-time only, never persisted.
  std::optional<int64_t> clock_difference_s;
  /// The two heating slots the heater answered, for a heater whose entity shows them (ADR 0168). Empty before the first
  /// read, after an answer the hub cannot take (no value, or a time that is no time of day) and for a heater that does
  /// not hold the register; the hub writes slots only while this holds a value. Run-time only, never persisted.
  std::optional<HeatingSlots> heating_slots;
  uint8_t heating_slots_reads{0};  ///< How often heating_slots was read, wrapping (DeviceReadingValues::answers()).
  /// The name the heater reported once after the hub started (HeaterController::read_model_name_()); empty until then
  /// and when it answered none. Run-time only.
  std::string reported_model_name;
  bool model_name_wanted{false};  ///< A text sensor shows it (HeaterController::enable_model_name()).
  uint32_t last_overheard_named_ms{
      0};  ///< millis() of the last INFO line saying this device answered another controller, 0 = never
           ///< (decisions::names_overheard_status()). Runtime only, never persisted.
  uint32_t last_moving_evidence_ms{
      0};  ///< millis() of the last sign this device is travelling (see
           ///< note_moving_evidence(), clear_moving_evidence()), 0 = never. Hub-side belief, not observation.
  uint32_t moving_until_ms{0};         ///< millis() at which the remaining time of the last trusted moving report has
                                       ///< run out (plus PREDICTED_END_MARGIN_MS), 0 = unknown. Written by
                                       ///< note_moving_until(); ended by end_moving_until() when a STOP reaches
                                       ///< the device, and dropped with the moving evidence.
  uint16_t exchange_timeout_count{0};  ///< Cumulative count of outbound exchanges to this device with no valid
                                       ///< response (see detail::record_exchange_timeout() in hub_internal.h).
  uint16_t exchange_attempt_count{0};  ///< Cumulative attempts (`ExchangeEngine::DebugInfo::tries`, 1-based per
                                       ///< exchange) across those timed-out exchanges only — attempts within an
                                       ///< ultimately successful exchange are not counted (deliberate scope limit).
  uint16_t exchange_unconfirmed_count{0};  ///< Cumulative count of exchanges this device authenticated and then never
                                           ///< closed: it answered with a 0x3C challenge, we answered that, and no
                                           ///< final reply arrived. Counted separately from exchange_timeout_count
                                           ///< because the two have different causes and different fixes — silence
                                           ///< from the start means the device never heard us, while silence after a
                                           ///< challenge means the reply was lost on the way back (or our challenge
                                           ///< answer never landed). For a CMD_EXECUTE this outcome is treated as
                                           ///< success and raises no failure count, so without this counter it is
                                           ///< invisible in the diagnostics.
  bool confirms_execute{false};  ///< True once this device has answered a CMD_EXECUTE with a reply that closed the
                                 ///< exchange (a status, or an error). Learned at runtime and never stored: it
                                 ///< separates a device whose missing reply is an anomaly from one that never sends
                                 ///< one (see decisions::retry_after_unconfirmed_accept_is_safe()).
  bool left_execute_unanswered{false};  ///< True once a CMD_EXECUTE to this device was sent again and the re-send
                                        ///< ended accepted without a closing reply too, while the device was not
                                        ///< known to confirm: the sign of a device that never sends one. Until either
                                        ///< flag is set the device is unknown, and an unknown device gets the one
                                        ///< re-send (ADR 0139). RAM only.
  OptimisticState optimistic{};         ///< Hub-side predictions; see OptimisticState. Never observation.
  float temperature_range_min_c{
      HEATING_TEMPERATURE_RANGE_MIN_C};  ///< Lower end of the temperature encoding range of a heater that
                                         ///< carries a temperature in its main parameter (YAML `min_temperature:`).
  float temperature_range_max_c{
      HEATING_TEMPERATURE_RANGE_MAX_C};  ///< Upper end of that range (YAML `max_temperature:`).
  DeviceReadingValues reading_values{};  ///< What the hub has read from the device, by reading (reading_value()): a
                                         ///< heater's or a water heater's registers and status reply, a data object,
                                         ///< a cover's rain, sun level and battery. Kept across DeviceRegistry::put().
  /// The values of zone 2 and up, the zone's store at `zone - 2`; reading_values holds zone 1 and the values of the
  /// whole unit (ADR 0176). Empty on a device with one zone or none, until a further zone is stored or asked for.
  /// Kept across DeviceRegistry::put().
  std::vector<DeviceReadingValues> zone_reading_values;
  std::vector<RunLengthSetting> run_lengths;  ///< The run lengths the user set (set_run_length_setting()). RAM
                                              ///< only here; the entity that shows a length saves it and hands it
                                              ///< back at every boot. Kept across DeviceRegistry::put().
  bool has_system_key{false};            ///< YAML-declared (`system_key:`): this device keeps a key of its own. Every
                                         ///< exchange with it uses `system_key` below instead of the hub's key.
  uint8_t system_key[AES_KEY_SIZE]{};    ///< The device's own key; meaningful only when `has_system_key`. Key material:
                                         ///< never logged outside a bannered report block.
  bool registered_by_pairing{false};     ///< Added by a pairing in this boot, not declared in YAML. The record is
                                         ///< lost at reboot, so reports still print its YAML block, and a later
                                         ///< pairing may replace it (DeviceRegistry::get_declared()).
  uint8_t model_check_attempts{0};       ///< Runs of the hub's one-off model name read (a heater kind with model rows:
                                         ///< also the declared-model hint; a water heater: the name alone) so far; it
                                         ///< stops after it completes or after a bounded number of runs. A device
                                         ///< runs one of the two: HeaterController::poll() picks the register
                                         ///< heater's poll or the water heater's, never both. Runtime only.
  bool model_checked{false};             ///< The model name read completed: all of its reads were answered.
  uint8_t product_check_runs{0};         ///< Runs of the product number check after boot (ADR 0167). Runtime only.
  bool product_checked{false};           ///< The device answered the product number request in this boot.
  uint8_t product_slots_total_min_h{0};  ///< The least total of heating slots the product number it answered names, in
                                         ///< hours (ProductRow::heating_slots_total_min_h); 0 until it answered or when
                                         ///< its row names none. Runtime only.
  /// millis() at which the window took the first command of the hub's own rain override (`open_in_rain_device`), empty
  /// when there was none, whatever the rain reading showed. The rain poll and the next open in rain empty it once
  /// decisions::own_rain_override_running() says it is over.
  /// Run-time only, never persisted.
  std::optional<uint32_t> own_rain_override_started_ms;
  /// The override of own_rain_override_started_ms opened the window while the rain reading was on, so that reading is
  /// held on (decisions::own_rain_override_shows_rain()). Run-time only, never persisted.
  bool own_rain_override_in_rain{false};
  /// The minimum limit as the hub last learned it (0x0000 to 0xC800), empty until the first value: what the last
  /// limitation poll read, or decisions::OWN_RAIN_OVERRIDE_MINIMUM_LIMIT_RAW once the window took the hub's own rain
  /// override in rain. The next poll compares with it. It outlives a rain reading that went unknown, so the first
  /// answer after the gap still shows a change.
  /// Run-time only, never persisted.
  std::optional<uint16_t> minimum_limit_raw;
};

/// @brief Resolve a device's capabilities and inversion from its kind and its YAML overrides.
/// @details The one place a device's features are decided. The base is the (type, subtype, model) row
///          (device_features(), with the declared IoDevice::model); a kind with no row, or an undeclared one, takes
///          undeclared_kind_features() of the declaring entity's class (the type's own class when no
///          entity declared the device), made main-parameter-only at subtype 58 like any other kind.
///          A light's LEVELS then come from the YAML `dimmable:` flag alone, and never on a kind that
///          takes the main parameter only. `inverted` is the YAML override, else the kind's default.
///          Called wherever a record gets or changes its kind: DeviceRegistry::add() and put(), and
///          when a status reply teaches an undeclared device its type.
/// @param dev Device to resolve; reads type, subtype, model, entity_class, dimmable and invert_override and
///        writes features and inverted.
void resolve_device_features(IoDevice &dev);

/// @brief Record that a device is (believed to be) travelling right now.
///
/// With clear_moving_evidence(), one of the two writers of IoDevice::last_moving_evidence_ms.
/// Called wherever the hub learns a receiver is moving *because of something that reached it*: a
/// decoded status that says "not stopped", a movement command the device accepted, or an overheard
/// linked-remote movement command. Deliberately NOT called for the hub's own optimistic prediction:
/// that is applied before the command is even sent, so treating it as proof of movement would make a
/// resting receiver look awake to the very command that starts it. A low-power receiver that is
/// moving ignores the long wake-up preamble, so this stamp steers the exchange engine to the short
/// one first (decisions::wake_belief()).
/// @param dev    Device to stamp.
/// @param now_ms Current millis(). Must be non-zero in practice; 0 would read as "never".
inline void note_moving_evidence(IoDevice &dev, uint32_t now_ms) {
  dev.last_moving_evidence_ms = now_ms;
  dev.moving_until_ms = 0;  // A fresh sign of travel says nothing about when it ends until a count says so.
}

/// @brief Record when the travel the device is reporting should be over, from its own remaining time.
///
/// Call after note_moving_evidence() for the same report: that call forgets an earlier end. While
/// the end has not been reached the receiver is still travelling by its own account, so a silent
/// exchange is not taken as proof that it has come to rest (decisions::moving_until_holds()).
/// @param dev      Device to stamp.
/// @param until_ms millis() at which the reported remaining time, plus a margin, has run out. Non-zero.
inline void note_moving_until(IoDevice &dev, uint32_t until_ms) { dev.moving_until_ms = until_ms; }

/// @brief End the remaining-time hold of a device that was told to stop, keeping its moving evidence.
///
/// A third writer next to note_moving_until() and clear_moving_evidence(). A STOP the device received
/// voids the count that note_moving_until() recorded: the device can be at rest long before the
/// reported remaining time runs out. With the hold gone a silent exchange counts as evidence of rest
/// again (decisions::moving_until_holds()), so it spends the moving evidence instead of being taken
/// as a missed frame of a moving receiver. The evidence itself stays: a motor that is winding down
/// after the STOP may still ignore the wake-up preamble (ADR 0040, ADR 0145).
/// @param dev Device a STOP reached.
inline void end_moving_until(IoDevice &dev) { dev.moving_until_ms = 0; }

/// @brief Forget that a device was travelling: it reported itself stopped (including in the ack to a
/// STOP), or it stayed silent to an exchange sent while it was believed moving.
///
/// The counterpart of note_moving_evidence(). Without it a receiver that has demonstrably stopped
/// would keep reading as "moving" for the rest of LOW_POWER_MAX_TRAVEL_MS, although it goes back to
/// duty-cycling within seconds and then hears only the wake-up preamble.
/// @param dev Device to clear.
inline void clear_moving_evidence(IoDevice &dev) {
  dev.last_moving_evidence_ms = 0;
  dev.moving_until_ms = 0;
}

/// @brief Convert an `rssi_ema_scaled` fixed-point value to whole dBm (round half away from zero).
/// @param scaled Fixed-point EMA value in 1/RSSI_EMA_SCALE dBm units (not the sentinel).
/// @return Rounded dBm value.
inline int16_t rssi_scaled_to_dbm(int16_t scaled) {
  constexpr int16_t half = RSSI_EMA_SCALE / 2;
  return static_cast<int16_t>((scaled + (scaled >= 0 ? half : -half)) / RSSI_EMA_SCALE);
}

/// @brief A device's smoothed RSSI in whole dBm.
/// @param dev Device record to read.
/// @return Rounded EMA in dBm, or RSSI_UNKNOWN_DBM when no sample has been recorded yet.
inline int16_t device_rssi_ema_dbm(const IoDevice &dev) {
  return dev.rssi_ema_scaled == RSSI_UNKNOWN_DBM ? RSSI_UNKNOWN_DBM : rssi_scaled_to_dbm(dev.rssi_ema_scaled);
}

/// @brief The main-position target a consumer should act on: the prediction when one stands,
/// otherwise the device's own last reported target.
/// @param dev Device record to read.
/// @return The predicted target when set, otherwise `dev.target`.
inline float effective_target(const IoDevice &dev) {
  return dev.optimistic.target != UNKNOWN_POSITION ? dev.optimistic.target : dev.target;
}

/// @brief The slat angle a consumer should act on, prediction first.
/// @param dev Device record to read.
/// @return The predicted tilt when set, otherwise `dev.tilt`.
inline float effective_tilt(const IoDevice &dev) {
  return dev.optimistic.tilt != UNKNOWN_POSITION ? dev.optimistic.tilt : dev.tilt;
}

/// @brief Whether a consumer should treat the device as at rest, prediction first.
/// @param dev Device record to read.
/// @return The predicted movement state when one stands, otherwise `dev.is_stopped`.
inline bool effective_is_stopped(const IoDevice &dev) {
  switch (dev.optimistic.motion) {
    case OptimisticState::Motion::MOVING:
      return false;
    case OptimisticState::Motion::STOPPED:
      return true;
    case OptimisticState::Motion::NONE:
    default:
      return dev.is_stopped;
  }
}

/// @brief Decode target/current position values from a status frame.
/// @param target_raw 16‑bit raw target value.
/// @param current_raw 16‑bit raw current value.
/// @param is_stopped True if device reports stopped.
/// @param target Output target position (0–100 or UNKNOWN_POSITION).
/// @param position Output current position (0–100 or UNKNOWN_POSITION).
void decode_position_report(uint16_t target_raw, uint16_t current_raw, bool is_stopped, float &target, float &position);
/// @brief Has the device reached its target within tolerance?
/// @param target Target position (0–100 or UNKNOWN_POSITION).
/// @param position Current position (0–100 or UNKNOWN_POSITION).
/// @return true if positions match within STATUS_POS_TOLERANCE_RAW.
bool has_reached_target_position(float target, float position);
/// @brief Decode tilt angle from raw 16‑bit value.
/// @param tilt_raw Raw tilt value from status frame.
/// @return Tilt percentage (0 = closed, 100 = open) or UNKNOWN_POSITION.
float decode_tilt_report(uint16_t tilt_raw);

// ============================================================================
// Discovery Response Decode
// ============================================================================

/// @brief Extended discovery-response fields (manufacturer, Multi Information Byte, backbone
/// address, timestamp) plus flags recording how much of the payload was actually present.
struct DiscoveryResponseInfo {
  bool metadata_complete{false};     ///< data_len >= DEVICE_METADATA_SIZE (type/subtype present).
  bool has_extended{false};          ///< data_len >= DISCOVERY_RESP_FULL_SIZE (mfr/flags/timestamp present).
  uint8_t manufacturer{0};           ///< Raw manufacturer ID; name via manufacturer_name().
  uint8_t flags{0};                  ///< Multi Information Byte; decode with DISCOVERY_FLAGS_* masks.
  uint8_t backbone[NODE_ID_SIZE]{};  ///< Backbone address as reported by the device.
  uint16_t timestamp{0};             ///< Device timestamp field (advances between replies).
};

/// @brief Decode a discovery-response payload (CMD_DISCOVER_RESP 0x29 or CMD_DISCOVER_SPE_RESP 0x2B —
/// both carry the identical DISCOVERY_RESP_FULL_SIZE layout) into device metadata.
///
/// Pure: no logging, no side effects. Extended fields (manufacturer, flags, timestamp) are
/// returned rather than logged so each caller can present them its own way. Sets
/// `device.node_id`/`type`/`subtype`/`position`/`target`/`is_stopped` and
/// `device_id` exactly as a discovery reply implies: type/subtype come from the
/// packed metadata bytes when present, position/target default to the unknown sentinel, and
/// the device is assumed stopped. Every field read is guarded on `frame.data_len`, so a short
/// or truncated payload degrades gracefully instead of reading past the end.
/// @param frame Parsed discovery-response frame.
/// @param device Output: device record populated from the frame.
/// @param device_id Output: hex device ID string derived from `frame.src`.
/// @return Extended discovery fields (manufacturer/flags/timestamp) and length flags.
DiscoveryResponseInfo decode_discovery_response(const IoFrame &frame, IoDevice &device, std::string &device_id);

}  // namespace home_io_control
}  // namespace esphome
