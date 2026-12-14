#pragma once

/// @file management_actions.h
/// @brief Hub-level management operations, the one table that lists them and the one function that starts them.
/// @ingroup hioc_hub
///
/// ManagementActions owns the family of advanced, non-entity hub actions (device rename, identify, force-open, ...).
/// They are listed once, in a table that names no API type: each row has the action's name, its argument names,
/// whether Home Assistant is offered it only with `diagnostic_probes: true`, and a call that takes the arguments as
/// strings and returns the ManagementActionResult. run() is the only way an action starts: it finds the row, checks the
/// argument count and calls it and publishes the result once, to the log and through HubEvents. No operation publishes
/// its own result. The opt-in diagnostic probes live in DiagnosticProbes (diagnostic_probes.h), which ManagementActions
/// owns and routes the two probe rows to.
///
/// Whatever offers the actions to a user calls run(): NativeApiLink registers each row with Home Assistant, and the
/// automation actions of automation.h start a row by name. A probe action started without `diagnostic_probes: true`
/// is refused by the probe operation itself (DiagnosticProbes), so every caller gets the same failed result. The
/// operations are public so tests can call one directly and get its result without publishing it.
///
/// The operations reach the hub only through the calls it hands the constructor (ManagementActionsHub): no hub
/// pointer, no hub header, so the hub's own exchange methods need not be public.

#include "cover_operation_report.h"
#include "device_registry.h"
#include "diagnostic_probes.h"
#include "exchange_engine.h"
#include "heater_write_request.h"
#include "hub_events.h"
#include "management_helpers.h"
#include "proto_constants.h"
#include "device_heating.h"

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace esphome {
namespace home_io_control {

// Forward declarations — the full definitions are included only where ManagementActionsHub's calls are used
// (management_actions.cpp, hub_core.h). Keeping their headers out of this one keeps the generated documentation's
// included-by graphs under their node limit (proto_device_kinds.h's is at it).
struct TuningConfig;
struct DeclaredPairingResult;
struct PullKeyResult;
struct HeaterClock;
class OneWayControllerRegistry;
enum class CoverCommand : uint8_t;

// === Action names ===

inline constexpr const char *MANAGEMENT_ACTION_RENAME_DEVICE = "rename_device";
inline constexpr const char *MANAGEMENT_ACTION_IDENTIFY_DEVICE = "identify_device";
inline constexpr const char *MANAGEMENT_ACTION_IDENTIFY_DEVICE_FOR = "identify_device_for";
inline constexpr const char *MANAGEMENT_ACTION_FORCE_OPEN_DEVICE = "force_open_device";
inline constexpr const char *MANAGEMENT_ACTION_OPEN_IN_RAIN_DEVICE = "open_in_rain_device";
inline constexpr const char *MANAGEMENT_ACTION_SCAN_PAIRED_DEVICES = "scan_paired_devices";
inline constexpr const char *MANAGEMENT_ACTION_ONEWAY_SET_POSITION = "oneway_set_position";
inline constexpr const char *MANAGEMENT_ACTION_ONEWAY_SET_TILT = "oneway_set_tilt";
inline constexpr const char *MANAGEMENT_ACTION_ONEWAY_SET_POSITION_AND_TILT = "oneway_set_position_and_tilt";
inline constexpr const char *MANAGEMENT_ACTION_ONEWAY_REMOVE_CONTROLLER = "oneway_remove_controller";
inline constexpr const char *MANAGEMENT_ACTION_ONEWAY_SET_SEQUENCE = "oneway_set_sequence";
inline constexpr const char *MANAGEMENT_ACTION_HEATING_CONTROL = "heating_control";
inline constexpr const char *MANAGEMENT_ACTION_PAIR_DEVICE = "pair_device";
inline constexpr const char *MANAGEMENT_ACTION_PULL_KEY = "pull_key";
inline constexpr const char *MANAGEMENT_ACTION_SET_POSITION_AUTOMATIC = "set_position_automatic";
inline constexpr const char *MANAGEMENT_ACTION_SET_FAVORITE_POSITION = "set_favorite_position";
inline constexpr const char *MANAGEMENT_ACTION_CLEAR_FAVORITE_POSITION = "clear_favorite_position";
inline constexpr const char *MANAGEMENT_ACTION_SET_AWAY_FROM_UNTIL = "set_away_from_until";

/// The arguments of an action as received, in the order of its row's `arg_names`.
using ManagementArgs = std::vector<std::string>;

/// @brief One row of the action table: everything a caller needs to offer and start one action.
/// @ingroup hioc_hub
struct ManagementActionRow {
  const char *name;                     ///< Action name, e.g. "rename_device".
  std::vector<const char *> arg_names;  ///< One name per string argument, in order.
  /// Offered to Home Assistant only with `diagnostic_probes: true`; the operation refuses without it.
  bool probe_only;
  std::function<ManagementActionResult(const ManagementArgs &)> call;  ///< Runs the operation; never publishes.
};

/// @brief The calls the hub hands to ManagementActions: everything an operation needs from it.
///
/// The hub builds one (IOHomeControlComponent::make_management_actions_hub_()); the lambdas capture only the hub, so
/// they may be built before the hub's members exist and are called only after construction. The calls that run an
/// exchange (the name read-back, the heater register write and read, pairing a declared device, pulling a key, the
/// recorded exchange of the `read_object` probe) are not public methods of the hub: this struct is how an action
/// runs one and gets its result for the action's own result event. ManagementActions runs the ones that go through
/// the hub's exchange path inside call_hub_(), so the action's own radio work is not refused as nested. The queued
/// commands and the one-way sends only queue.
/// @ingroup hioc_hub
struct ManagementActionsHub {
  /// True while radio work runs (the hub's busy state, or an action's own); every action is refused then.
  std::function<bool()> radio_work_running;
  /// The calls of the diagnostic probes (diagnostic_probes.h); `exchange` is run inside call_hub_().
  DiagnosticProbesHub probes;
  /// Read the stored name of a device and keep it in the registry (the rename's read-back). True if answered.
  std::function<bool(const std::string &device_id)> read_device_name;
  /// Write one heater register through the heater controller (HeaterController::send_heating_command()).
  std::function<HeaterWriteStepResult(const std::string &device_id, DeviceRegister fn, float value)>
      write_heating_register;
  /// Read one heater register through the heater controller (HeaterController::read_heating_register()).
  std::function<bool(const std::string &device_id, DeviceRegister fn, float *value_out, uint8_t max_tries)>
      read_heating_register;
  /// Program a dated absence of a water heater through the heater controller (HeaterController::set_dhw_away());
  /// a null start is the hub's time; `why` gets the reason of a result that is not ACCEPTED.
  std::function<HeaterWriteStepResult(const std::string &device_id, const std::optional<HeaterClock> &from,
                                      const HeaterClock &until, std::string *why)>
      set_water_heater_away;
  /// Pair a device the YAML declares, with no discovery (the hub holds busy and stamps the attempt).
  std::function<DeclaredPairingResult(const std::string &device_id)> pair_declared_device;
  /// Pull the key from a controller (NODE_ID_SIZE bytes), with no discovery.
  std::function<PullKeyResult(const uint8_t *controller)> pull_key_from;
  /// Queue a position move at automation priority. Returns the operation's ticket, 0 when it was not queued.
  std::function<uint32_t(const std::string &device_id, uint8_t position)> queue_set_device_position_automatic;
  /// Queue a favorite-position write. Returns the operation's ticket, 0 when it was not queued.
  std::function<uint32_t(const std::string &device_id, uint8_t position)> queue_set_favorite_position;
  /// Queue the clearing of a favorite position. Returns the operation's ticket, 0 when it was not queued.
  std::function<uint32_t(const std::string &device_id)> queue_clear_favorite_position;
  /// Queue a named cover command. Returns the operation's ticket, 0 when it was not queued.
  std::function<uint32_t(const std::string &device_id, CoverCommand cmd)> queue_device_command;
  /// Subscribe to the reports of the queued cover operations above; called once, in the ManagementActions constructor.
  std::function<void(CoverOperationReportFn callback)> add_cover_operation_report_callback;
  /// The configured 1W controller identities.
  std::function<const OneWayControllerRegistry &()> oneway_identities;
  /// Queue a 1W position send as a controller identity, with a tilt for the same frame or none (the hub guards the
  /// identity's kind again).
  std::function<void(const std::string &controller_id, uint8_t position, std::optional<uint8_t> tilt)>
      send_oneway_position;
  /// Queue a 1W absolute tilt send as a controller identity (the hub guards the identity's kind again).
  std::function<void(const std::string &controller_id, uint8_t tilt)> send_oneway_tilt;
  /// Queue a 1W remove-controller send as a controller identity.
  std::function<void(const std::string &controller_id)> send_oneway_unenroll;
  /// The next sequence of a controller identity's counter, without consuming it. False for an unknown identity.
  std::function<bool(const std::string &controller_id, uint16_t &out)> peek_oneway_sequence;
  /// Set the next sequence of a controller identity's counter and persist it. False if it could not be persisted.
  std::function<bool(const std::string &controller_id, uint16_t value)> seed_oneway_sequence;
};

/// Encapsulates hub-level management operations behind one table and one entry point (run()).
///
/// ManagementActions is constructed once by IOHomeControlComponent. It stores pointers
/// and references into hub members and the hub's calls (ManagementActionsHub); it is non-copyable for the same reason
/// as ExchangeEngine.
/// @ingroup hioc_hub
class ManagementActions {
 public:
  /// Construct with all required collaborators.
  ///
  /// @param node_id      Controller 3-byte node ID, owned by the hub.
  /// @param system_key   Controller 16-byte AES system key, owned by the hub. Only
  ///                     scan_paired_devices() uses this — it builds a self-authenticating
  ///                     CMD_DISCOVER_SPE_REQ itself, unlike rename/identify/force-open, which
  ///                     authenticate through ExchangeEngine's challenge-response.
  /// @param tuning       Runtime tuning config, owned by the hub. Only scan_paired_devices()
  ///                     uses this — it reuses `pairing_discovery_wait_ms` as the listen window
  ///                     for each of its own per-channel attempts, and reads `scan_power_classes`
  ///                     to decide which passes to run.
  /// @param engine       Shared exchange engine for radio transactions.
  /// @param registry     Device registry for device lookups.
  /// @param initialized  Pointer to the hub's initialized flag.
  /// @param events       The hub's event exit; every result is emitted through it (see run()).
  /// @param hub          The calls into the hub the operations use (ManagementActionsHub).
  ManagementActions(const uint8_t *node_id, const uint8_t *system_key, const TuningConfig *tuning,
                    ExchangeEngine &engine, DeviceRegistry &registry, const bool *initialized, HubEvents &events,
                    ManagementActionsHub hub);

  /// Non-copyable — stores references and pointers into hub member addresses.
  ManagementActions(const ManagementActions &) = delete;
  ManagementActions &operator=(const ManagementActions &) = delete;

  /// The action table, in registration order. A row's `call` runs its operation without publishing; use run() to
  /// start an action. The probe rows are listed always; their operation refuses without probes enabled, and a link
  /// that registers actions with a remote system registers them only then (ManagementActionRow::probe_only).
  [[nodiscard]] const std::vector<ManagementActionRow> &actions() const { return this->table_; }

  /// @brief Whether `diagnostic_probes: true` is configured, which the two probe rows (ManagementActionRow::probe_only)
  /// need.
  [[nodiscard]] bool probes_enabled() const;

  /// @brief Whether an operation started by run() is running and talks to the radio itself.
  /// @details False between operations and while an operation is inside a call into the hub's own exchange path
  ///          (call_hub_()), which marks the hub busy for each exchange it runs. The hub counts it in
  ///          IOHomeControlComponent::radio_work_running().
  [[nodiscard]] bool operation_owns_radio() const { return this->operation_running_ && !this->in_hub_call_; }

  /// @brief Start an action by name: the one way in for every caller.
  ///
  /// Looks the row up, checks the argument count, calls the operation and publishes the result once (log line, then
  /// HubEvents). An unknown name and a wrong argument count give a failed result that is published like any other,
  /// and so does a probe action without `diagnostic_probes: true`, which the probe operation refuses before any
  /// radio work; nothing is sent to a radio.
  ///
  /// An action that only queues its command for the device (force open, open in rain, the automatic position and the
  /// favorite position writes) publishes at once when nothing was queued, and otherwise publishes once, later: when
  /// the queued operation has finished and the device has answered, with what it said (ADR 0155). The result run()
  /// returns for such a call is the one known at the call (ManagementActionResult::awaiting_ticket is not 0); it is
  /// not published. Nothing survives a reboot, so a result still awaited then is not published after it.
  ///
  /// While the hub is inside a radio exchange (its own busy flag, or another action's operation still running) every
  /// action is refused with RADIO_BUSY_MESSAGE. The native API never starts one then, but an ESPHome automation can run
  /// synchronously inside an exchange (a `logger:` `on_message:` trigger, an entity state published by an operation),
  /// and an action it starts would open a second exchange inside the first (ADR 0013). The operation is over before
  /// the result is published, so an action started from `on_action_result:` runs normally.
  /// @param name Action name (a row of actions()).
  /// @param args The arguments as strings, one per `arg_names` entry.
  /// @return The published result, or for a queued action the result known at the call.
  ManagementActionResult run(const std::string &name, const ManagementArgs &args);

  /// Rename a registered device and verify the result by reading the name back.
  /// @param device_id Target device ID (hex string, case-insensitive).
  /// @param new_name  Requested UTF-8 device name.
  /// @return Structured result describing success, verification, and any error.
  ManagementActionResult rename_device(const std::string &device_id, const std::string &new_name);

  /// @brief Trigger a registered device's physical identify (jog/flash) for a bounded time.
  ///
  /// Deliberately performs no device-type gating beyond "is it registered on this hub" — identify
  /// exists precisely to let a user work out what an unknown registry entry physically is, so
  /// restricting it to specific device types would defeat the purpose. A CMD_ERROR_RESP reply is
  /// treated as a successful trigger (not a failure): per the protocol, devices may answer an
  /// identify request that way and still perform the jog.
  /// @param device_id Target device ID (hex string, case-insensitive).
  /// @param wink_time Wink time sent in the request: IDENTIFY_WINK_DEVICE_DEFAULT for the device's own
  ///        time, seconds up to IDENTIFY_WINK_MAX_SECONDS, or IDENTIFY_WINK_STOP. Not validated here;
  ///        identify_device_for() validates user input.
  /// @return Structured result describing success and any validation failure. `verified` is
  ///         always false — there is no readback that confirms a physical jog happened.
  ManagementActionResult identify_device(const std::string &device_id, uint8_t wink_time);

  /// @brief Identify a registered device for `seconds`, or stop a running identify with 0.
  /// @param device_id Target device ID (hex string, case-insensitive).
  /// @param seconds Whole seconds 1 to IDENTIFY_WINK_MAX_SECONDS, or 0 to stop. Anything else is refused
  ///        before a frame is built.
  /// @return Same result as identify_device(); a refused `seconds` gives `success == false` and a message
  ///         naming the range.
  ManagementActionResult identify_device_for(const std::string &device_id, const std::string &seconds);

  /// @brief Queue a position move at automation priority (level 7).
  ///
  /// The move an automation sends: a motor that something has locked at a higher priority (a wired A/M switch on M,
  /// for example) refuses it with PRIORITY_LOCKED (the result carries that code), the Active Issue sensor shows that,
  /// and an `Automation Locked` sensor turns on. The cover entity's own moves keep the normal priority. The result is
  /// published when the move has been sent and answered (see run()).
  /// @param device_id Target cover's node ID.
  /// @param position Percent open as Home Assistant counts it, "0" (closed) to "100" (open).
  /// @return The result known at the call: failed when nothing was queued, else awaiting the device's answer.
  ManagementActionResult set_position_automatic(const std::string &device_id, const std::string &position);

  /// @brief Queue a write of a cover's favorite position.
  ///
  /// A cover recalls that position from a function button, such as the My button on a Somfy
  /// remote. The result is published when the write has been sent and answered (see run()).
  /// @param device_id Target device ID (hex string, case-insensitive).
  /// @param position Percent open as Home Assistant counts it, "0" (closed) to "100" (open).
  /// @return The result known at the call: failed when nothing was queued, else awaiting the device's answer.
  ManagementActionResult set_favorite_position(const std::string &device_id, const std::string &position);

  /// @brief Queue the clearing of a cover's favorite position, so that its function button no longer moves it.
  ///
  /// The write carries STORED_POSITION_CLEARED in place of a position. The result is published when the write has been
  /// sent and answered (see run()).
  /// \todo Experimental: confirmed on a Somfy Sunea io awning only; no other motor is known to take the value.
  /// @param device_id Target device ID (hex string, case-insensitive).
  /// @return The result known at the call: failed when nothing was queued, else awaiting the device's answer.
  ManagementActionResult clear_favorite_position(const std::string &device_id);

  /// @brief Move a registered cover device to fully open at elevated priority.
  ///
  /// Safety-sensitive: this deliberately requires an explicit `device_id` (a hub-level action,
  /// not a permanent per-device button) because it can override legitimate environmental
  /// protection. Queues the command onto the hub's normal cover-command dispatch path
  /// (IOHomeControlComponent::queue_device_command()), which already owns capability gating,
  /// poll tracking, and backoff — this method does not talk to the radio directly. The result is published when the
  /// command has been sent and the device has answered (see run()): `success` says the device took it, a refusal
  /// carries the device's result code. A device that took it may still be held back by its own protection; the actual
  /// movement arrives later via the device's normal cover-state/polling pipeline.
  /// @note The elevated-priority mechanism (see EXECUTE_ACEI_FORCE_OPEN in proto_commands.cpp) is
  ///       confirmed on real hardware to move an unlocked device to fully open. It does not lift
  ///       the rain protection of a VELUX INTEGRA CVP 060090 window (result code 9, issue #272), so a device with
  ///       device_feature::RAIN_OVERRIDE is refused here and nothing is queued: open_in_rain_device() is its action
  ///       (ADR 0165). Whether it gets past a wind lock is unconfirmed.
  /// @param device_id Target device ID (hex string, case-insensitive).
  /// @return The result known at the call: failed when nothing was queued, else awaiting the device's answer.
  ManagementActionResult force_open_device(const std::string &device_id);

  /// @brief Open a window with a rain sensor in any weather (ADR 0165, ADR 0154).
  ///
  /// Safety-sensitive: in rain it lifts the window's rain protection. It queues CoverCommand::RAIN_OVERRIDE_OPEN onto
  /// the hub's normal cover-command dispatch (IOHomeControlComponent::queue_device_command()). The hub sends the normal
  /// open first; a window that takes it opens fully and nothing more is sent. A window that answers it with result code
  /// 9 (it kept to its rain limit) gets the two commands of a VELUX KLR 200 remote after the user confirmed its rain
  /// warning: the override for RAIN_OVERRIDE_DURATION_S seconds, then the move to RAIN_OVERRIDE_OPEN_POSITION_PERCENT,
  /// with the remote's own values and no argument for either. Any other refusal, no answer or an exchange the window
  /// never closed ends the action with no override sent. Only a device with device_feature::RAIN_OVERRIDE takes it;
  /// any other device is refused here and nothing is queued. The result is published when the command has ended and
  /// says which way it went (see run()). A VELUX INTEGRA CVP 060090 took both override commands from the hub and
  /// closed again by itself after the time (corpus `velux_window_exchange_rain_override_by_hub`, issue #272). The
  /// normal open as its first step has not been confirmed on a window.
  /// @param device_id Target device ID (hex string, case-insensitive).
  /// @return The result known at the call: failed when nothing was queued, else awaiting the device's answer.
  ManagementActionResult open_in_rain_device(const std::string &device_id);

  /// @brief Program an absence of an electric storage water heater between two dates (ADR 0161).
  ///
  /// Ends an absence that runs, then writes the start and the end to the heater's date registers and its away flag
  /// (HeaterController::set_dhw_away()). The heater keeps the dates and heats again at the end on its own, whatever
  /// happens to the hub or Home Assistant after the action. Home Assistant's away mode ends it earlier, as any
  /// absence. Only a water heater whose absence is a register takes it (io_model: electric_water_heater).
  /// @param device_id Target device ID (hex string, case-insensitive).
  /// @param from The start, `YYYY-MM-DD HH:MM` or `YYYY-MM-DD HH:MM:SS` (a `T` may stand for the space), in the local
  ///        time of the house; empty: the hub's time now, which needs a time source (`time_id:`).
  /// @param until The end, in the same shape; must be after the start, and after the hub's time when the hub has one.
  /// @return Success when the writes were acknowledged and the heater holds an absence; the reason otherwise.
  ManagementActionResult set_away_from_until(const std::string &device_id, const std::string &from,
                                             const std::string &until);

  /// @brief Queue a 1W position for a controller identity.
  ///
  /// An action rather than an entity per percentage (ADR 0006). `position` arrives as a string
  /// because every argument on this action surface is a string; it is parsed and range-checked
  /// here, and a bad value is reported rather than coerced — a malformed position that silently
  /// became 0 would send a fully-open command to a whole device class.
  ///
  /// The published result says only that the command was *queued*. 1W has no reply, so nothing
  /// downstream can ever upgrade that to "the device moved"; the per-identity "Last 1W Command"
  /// sensor reports what was transmitted.
  /// @param controller_id Controller-identity handle from `oneway_controllers:`.
  /// @param position Target position 0-100 as a decimal string.
  /// @return Structured result; `device_id` carries the controller-identity handle.
  [[nodiscard]] ManagementActionResult oneway_set_position(const std::string &controller_id,
                                                           const std::string &position) const;

  /// @brief Queue a 1W absolute slat tilt for a controller identity.
  ///
  /// The sibling of oneway_set_position(): the same lookup, the same strict whole-number parse (a value that silently
  /// became 0 would close the slats of every blind that enrolled the identity) and the same "queued" result. It
  /// refuses an unknown identity, an identity whose kind lacks device_feature::ONEWAY_TILT (functional parameter 3 is
  /// not the slat orientation of every kind) and a malformed value, each with its own message. The tilt is the angle
  /// as the user means it (0 closed, 100 open) and is never mirrored for an inverted identity.
  /// @param controller_id Controller-identity handle from `oneway_controllers:`.
  /// @param tilt Target tilt 0-100 as a decimal string.
  /// @return Structured result; `device_id` carries the controller-identity handle.
  [[nodiscard]] ManagementActionResult oneway_set_tilt(const std::string &controller_id, const std::string &tilt) const;

  /// @brief Queue a 1W position and an absolute slat tilt as one frame for a controller identity.
  ///
  /// The blind travels to the position and then sets its slats; sent apart, the tilt would stop the move and the
  /// travel would turn the slats. The checks and the "queued" result are those of oneway_set_tilt() and
  /// oneway_set_position(): an unknown identity, a kind without device_feature::ONEWAY_TILT, a malformed position and
  /// a malformed tilt are each refused with their own message. The position is mirrored on the wire for an inverted
  /// identity, the tilt never is.
  /// @param controller_id Controller-identity handle from `oneway_controllers:`.
  /// @param position Target position 0-100 as a decimal string.
  /// @param tilt Target tilt 0-100 as a decimal string.
  /// @return Structured result; `device_id` carries the controller-identity handle.
  [[nodiscard]] ManagementActionResult oneway_set_position_and_tilt(const std::string &controller_id,
                                                                    const std::string &position,
                                                                    const std::string &tilt) const;

  /// @brief Queue a standalone 1W un-enrollment (remove-controller, CMD
  /// 0x39) for a controller identity.
  ///
  /// The direct caller of `0x39` in this codebase (ADR 0006 — a rare rollback path gets an
  /// action, not a permanent entity) — the "Enroll" button also fires this same frame, but only
  /// as the documented prelude immediately before its own `0x30`, never on its own. Same "queued,
  /// not confirmed" framing as oneway_set_position() — 1W has no reply, so nothing here can
  /// ever say a device actually forgot this identity.
  ///
  /// @warning **Works only inside the receiver's programming window.** Confirmed on a Somfy Izymo
  /// dimmer only: put the receiver in its programming mode (PROG window), then call this action;
  /// the Izymo blinks and stops obeying this identity. With no window open the frame changes
  /// nothing, and the hub keeps controlling the Izymo. Other receivers are untested.
  /// @param controller_id Controller-identity handle from `oneway_controllers:`.
  /// @return Structured result; `device_id` carries the controller-identity handle.
  [[nodiscard]] ManagementActionResult oneway_remove_controller(const std::string &controller_id) const;

  /// @brief Set the sequence a controller identity's next command carries.
  ///
  /// Recovers an identity whose counter fell behind the number its device remembers (a replaced
  /// board, an erased flash) without a reflash. Sends nothing: the next button press is the probe.
  /// A value not above the current one is refused unless `allow_lower` is "true", because a
  /// device in step ignores a lower number. The result names the old and the new number and the
  /// commands left before the counter wraps (ADR 0120).
  /// @param controller_id Controller-identity handle from `oneway_controllers:`.
  /// @param sequence New next sequence, 0-65535 as a decimal string.
  /// @param allow_lower "true" to accept a value that is not above the current one; "false" or empty otherwise
  ///        (any letter case, since Home Assistant sends an unquoted YAML boolean as "True").
  /// @return Structured result; `device_id` carries the controller-identity handle.
  [[nodiscard]] ManagementActionResult oneway_set_sequence(const std::string &controller_id,
                                                           const std::string &sequence,
                                                           const std::string &allow_lower) const;

  /// @brief Pair one device the YAML declares, with no discovery.
  /// See PairingEngine::pair_declared_device().
  /// @param device_id Target device ID.
  /// @return Result of the key exchange.
  ManagementActionResult pair_device(const std::string &device_id);

  /// @brief Pull the system key from a controller and prove it (the `pull_key` action, ADR 0130).
  ///
  /// The part of Discover & Pair after discovery, addressed to the controller the user names: see
  /// PairingEngine::pull_key_from(). Refused before anything is sent for an uninitialised hub, an ID that is not
  /// six hex digits and the hub's own ID; a refused action reports no pairing attempt. `success` and `verified`
  /// are true for a proven key (a key shared as the hub's own is `success` only). The event and the result carry the
  /// key check value and the advice, never the key: a proven key is printed in the device log, once, through
  /// `log_message`.
  /// @param controller_id Node ID of the controller, 6 hex digits (case-insensitive).
  /// @return Structured result; `message` says what happened and what to do next, without key material.
  ManagementActionResult pull_key(const std::string &controller_id);

  /// @brief Broadcast a roll-call and report every device that answers.
  ///
  /// Not a discovery mechanism for new devices: only devices that already hold this hub's
  /// system key answer a CMD_DISCOVER_SPE_REQ (the 0x2A payload is self-authenticating — 6
  /// random bytes plus a 6-byte HMAC over the command byte, computed with `system_key_`), so a
  /// device that has never paired with this hub stays silent. See
  /// `tests/corpus/captures/discovery/somfy_awning_discovery_spe_paired_rollcall.yaml` for a captured
  /// exchange. Never writes DeviceRegistry — every responder is only looked up, never
  /// registered; an unknown responder usually means a device paired earlier whose YAML config
  /// was never saved, not an intruder. `result.device_id` stays empty (there is no single
  /// target) and `verified` stays false (nothing here is read back). `success` is true whenever
  /// the broadcast went out, including with zero replies — "nothing answered" is a valid
  /// result, not a failure. `result.message` carries the full multi-line report: a header line
  /// (devices detected, how many known vs. unknown), then a `Known:` section followed by an
  /// `Unknown:` section (either omitted if empty) — known responders get a summary line each,
  /// unknown responders additionally get a lead-in sentence and a ready-to-paste YAML block.
  /// Devices are grouped by known/unknown rather than left in arrival order, since the two
  /// groups need different follow-up and interleaving them made an unknown responder easy to
  /// miss between known ones. At most `SCAN_MAX_REPLIES` distinct responders are reported; if
  /// more answer, the report says so explicitly rather than quietly listing a subset.
  ///
  /// Sweeps two passes, low-power first, then always-alive — six attempts total (three channels
  /// per pass): CH2/CH1/CH3 with `CTRL1 = LOW_POWER | ACK` and the wake-up preamble (the header a real
  /// VELUX KLR 300 uses for its own roll-call, whose low-power shutters answered it), then
  /// CH2/CH1/CH3 with `CTRL1 = 0x00` and the tunable `start_preamble_ms`. Low-power first so a sleeper that answers
  /// late is still collected by the later always-alive windows; in the opposite order a late
  /// low-power reply would fall off the end of the scan. The low-power pass listens on all three
  /// channels including the one it transmitted on (real VELUX low-power replies have been
  /// observed landing there); the always-alive pass listens only on the two it did not transmit
  /// on (a Somfy always-alive reply lands on the request channel about 1 in 149 times). The
  /// `scan_power_classes` tuning select (default `both`) narrows this to one pass, for bisecting
  /// an installation in the field or restoring the shorter single-pass scan on an install with no
  /// solar/battery devices. Each attempt gets its own full `pairing_discovery_wait_ms` listen
  /// window, merging distinct responders across all six attempts — a paired device only hears the
  /// broadcast if it happens to be awake on the channel the hub transmits on at that instant, and
  /// real hardware testing found that single-channel duty-cycling paired devices are not reliably
  /// caught by a one-shot broadcast. A responder that answers more than one attempt still appears
  /// exactly once. Each attempt is a single transmit followed by its own window, never
  /// back-to-back transmits, so it does not reintroduce the different failure mode a
  /// multi-channel-burst transmit caused elsewhere: firing several long-preamble transmits
  /// back-to-back with no listening in between blew through the tight per-try response wait
  /// windows and broke exchanges in both directions (see
  /// `KeyExtractionResponder::send_reply_()`'s implementation comment).
  ///
  /// This still blocks the caller for the full six-window duration (roughly
  /// `6 × pairing_discovery_wait_ms` plus three wake-up transmits of 427 to 533 ms depending on the
  /// radio's `RadioDriver::tx_air_time_us()`, ~13.3 to 13.6 s at the 2000 ms default) and therefore trips ESPHome's
  /// "operation took a long time" warning on *every* invocation. That warning uses a per-component ratchet
  /// (`Component::should_warn_of_blocking()`): it starts at 50 ms and, each time it fires, raises
  /// its own threshold to the observed duration plus a margin — but the threshold is stored in
  /// centiseconds in a `uint8_t`, so it saturates at **2550 ms**. Anything that blocks longer than
  /// that can never ratchet out of warning range; doubling the scan adds no new warning class,
  /// since the single-pass scan was already permanently past the cap.
  ///
  /// Accepting that is a deliberate tradeoff (confirmed on real hardware 2026-08-10). A shorter
  /// fixed window — 500 ms per attempt, ~2.4 s for a three-attempt sweep (a single-pass total
  /// under the 2550 ms cap) — was tried: it would have gone quiet after one warning, but it also
  /// caused real, correctly-decoded replies from registered devices to arrive after the window
  /// had already closed, where the passive path drops them (`hub_receive.cpp`'s `unhandled_cmd`
  /// catch-all). Losing devices from the report is worse than a recurring log line, so the long
  /// window won. Getting both would require restructuring this action to run across multiple
  /// scheduled `loop()` ticks so no single blocking unit approaches 2550 ms — not done here.
  ///
  /// Started through run(), which refuses it while the hub is inside another radio exchange (RADIO_BUSY_MESSAGE).
  /// @return Structured result whose `message` is the full report.
  ManagementActionResult scan_paired_devices();

  /// @brief Send a single diagnostic probe frame to a paired device; delegates to
  /// DiagnosticProbes::probe_device(), which documents the probe names, the gating and the result.
  /// @param device_id Target device ID (hex string, case-insensitive).
  /// @param probe Probe name.
  /// @param index Probe index, a decimal or `0x`-prefixed hex string.
  /// @return Structured result carrying the raw reply.
  ManagementActionResult probe_device(const std::string &device_id, const std::string &probe, const std::string &index);

  /// @brief Walk a bounded index range, one probe per index; delegates to DiagnosticProbes::probe_sweep().
  /// @param device_id Target device ID (hex string, case-insensitive).
  /// @param probe Probe name.
  /// @param first_index First index (inclusive).
  /// @param last_index Last index (inclusive).
  /// @return Structured result with one line per index.
  ManagementActionResult probe_sweep(const std::string &device_id, const std::string &probe,
                                     const std::string &first_index, const std::string &last_index);

  /// @brief Send one 2W heating/climate function (CMD_WRITE_PRIVATE 0x20) to a registered climate
  /// device.
  ///
  /// A real user feature, but an untested one — the register protocol has never been exercised
  /// against real Atlantic/Thermor/Sauter hardware (see docs/configuration/climate.md's experimental
  /// banner). It is NOT diagnostic-gated; the guard is documentation, not `diagnostic_probes:`.
  ///
  /// `function` is one of `set_comfort_setpoint` / `set_operating_mode` / `set_presence` /
  /// `set_open_window_detection` / `set_derogated_setpoint` / `set_boost_duration` / `set_drying_duration` (writes)
  /// or `read_paired_devices` /
  /// `read_setpoint_block` / `read_window_open` (reads): "set_" or "read_" + the register's name (see
  /// heating_action_function_name()). `value` is parsed per function: a float in degrees Celsius (7.0-28.0) for
  /// the setpoints, `auto|manual|prog|off` for `set_operating_mode`, `on|off` for `set_presence`,
  /// and `set_open_window_detection`, whole minutes for the two durations (sent with the
  /// maximum the device last reported, so refused until it has reported one), ignored for the reads. A malformed value
  /// is reported, never coerced.
  ///
  /// The retired names `power_on`, `set_temperature`, `set_mode`, `set_derogation`, `midnight_sync` and
  /// `window_open` still work until June 2027 (ADR 0109); a call that uses one logs a warning and ends its
  /// result message with the same sentence.
  ///
  /// Delegates to HeaterController::send_heating_command() (and, for `read_window_open`,
  /// HeaterController::read_heating_register()) so the entity and the action share one transmit path. `verified` is
  /// always false: an acknowledged write is not the device showing the new value. `read_window_open`
  /// reports the heater's window sensor in the result message; `read_paired_devices` and
  /// `read_setpoint_block` log their ACK payload at DEBUG.
  /// @param device_id Target device ID (hex string, case-insensitive).
  /// @param function Heating function name (see above).
  /// @param value Function-specific value string (see above).
  /// @return Structured result describing success and any validation/exchange failure.
  ManagementActionResult heating_control(const std::string &device_id, const std::string &function,
                                         const std::string &value);

  /// The message of the result of an action started while a radio exchange is already running (run()).
  static constexpr const char *RADIO_BUSY_MESSAGE =
      "a radio exchange was already in progress; try again once it finishes";

 private:
  /// Find the row for `name`, check the argument count and run it; the body of run() without the
  /// publishing.
  ManagementActionResult dispatch_(const std::string &name, const ManagementArgs &args);

  /// Publish a result: one log line per line of its text for the log (`log_report`, else `log_message`, else `message`;
  /// see log_helpers.h), then the ACTION_RESULT event through HubEvents when a listener wants it. Called only by run()
  /// and complete_queued_().
  void publish_result_(const ManagementActionResult &result);

  /// @brief The result of an action that queued its command: remember it until the operation reports (ADR 0155).
  /// @param result The result so far: the action and device set, the outcome not known yet.
  /// @param ticket The ticket of the queued operation (never 0).
  /// @param subject What the action does, for the message of the final result ("force open").
  /// @return @p result with its message saying the command is queued and ManagementActionResult::awaiting_ticket set;
  ///         run() does not publish it.
  ManagementActionResult awaiting_(ManagementActionResult result, uint32_t ticket, const std::string &subject);

  /// @brief Finish the result of a queued action from its operation's report and publish it, once.
  ///
  /// The one place that turns a CoverOperationReport into success, verified, result code and message. A report whose
  /// ticket no action awaits (an entity's command) is ignored.
  /// @param report How the queued operation ended.
  void complete_queued_(const CoverOperationReport &report);

  /// The result of a queued action that waits for its operation's report.
  struct AwaitedResult {
    ManagementActionResult result;  ///< The result so far (ManagementActionResult::awaiting_ticket is its key).
    std::string subject;            ///< What the action does; starts the final message.
  };
  std::vector<AwaitedResult> awaited_;  ///< Queued actions whose operation has not reported yet, oldest first.

  /// Fill table_: one row per action, in the order the actions are offered.
  void build_table_();

  /// The shared body of oneway_set_position(), oneway_set_tilt() and oneway_set_position_and_tilt(): look the
  /// identity up, gate a tilt on the kind's capability, parse each given value strictly and queue it through the hub's
  /// call. At least one of `position` and `tilt` is given; a value that is absent is not parsed.
  /// @param action Action name, for the result.
  /// @param controller_id Controller-identity handle.
  /// @param position The position, a whole number 0-100 as a string, or nullptr.
  /// @param tilt The tilt, a whole number 0-100 as a string (gated on oneway_identity_tilts()), or nullptr.
  [[nodiscard]] ManagementActionResult oneway_set_(const char *action, const std::string &controller_id,
                                                   const std::string *position, const std::string *tilt) const;

  /// Shared body of identify_device() and identify_device_for(); `action` names the caller in the result.
  ManagementActionResult run_identify_(const char *action, const std::string &device_id, uint8_t wink_time);

  /// @brief Run one parsed `heating_control` function on a device and fill `result` with the outcome.
  ///
  /// The capability and programme gates, then one send (or the decoded read for the window sensor).
  /// @param dev The resolved target device.
  /// @param fn The function to run.
  /// @param encoded_value The value the function writes (0 for a read).
  /// @param result Carries the device ID in; success and message out.
  void run_heating_function_(const IoDevice &dev, DeviceRegister fn, float encoded_value,
                             ManagementActionResult &result);

  /// @brief Shared preamble for every management action: validate the hub and device ID,
  /// then resolve the target device (see resolve_management_device()).
  ///
  /// Initializes `result` with the action name and normalized device ID, then checks (in
  /// order) that the hub is initialized, that `device_id` is a well-formed 6-hex-digit ID,
  /// and that it names a device registered on this hub. On any failure, sets `result.message`
  /// to a stable, caller-facing string and returns nullptr; callers should return `result`
  /// immediately in that case.
  /// @param action Action name to record on `result` (e.g. MANAGEMENT_ACTION_RENAME_DEVICE).
  /// @param device_id Requested device ID (hex string, case-insensitive, as received from HA).
  /// @param result Populated with the action name and normalized device ID, plus an error
  ///               message on failure.
  /// @return Pointer to the resolved device, or nullptr if any validation step failed.
  IoDevice *resolve_device_(const char *action, const std::string &device_id, ManagementActionResult &result);

  /// @brief Send an authenticated request and report a stock timeout failure on no response.
  ///
  /// Shared by every action that talks to the device directly (rename, identify): both send
  /// their built request via ExchangeEngine::send_and_receive() and, on failure, log the same
  /// exchange debug snapshot and report the same "no valid response to <action_verb> request"
  /// message shape. Actions that don't talk to the radio directly (force-open, which queues
  /// through the hub's cover-command dispatch path instead) have no use for this helper.
  /// @param request Frame to send.
  /// @param response Populated with the device's reply on success.
  /// @param action_verb Bare verb used only in the failure message, e.g. "rename" or "identify".
  /// @param result Result to update with `message` on failure; `result.device_id` must already be
  ///               set (via resolve_device_()) since it is used for the debug log.
  /// @return true if a response was received; false on timeout (result.message set, debug
  ///         snapshot logged).
  bool send_authenticated_request_(const IoFrame &request, IoFrame &response, const char *action_verb,
                                   ManagementActionResult &result);

  const uint8_t *node_id_;
  const uint8_t *system_key_;
  const TuningConfig *tuning_;
  ExchangeEngine &engine_;
  DeviceRegistry &registry_;
  const bool *initialized_;
  HubEvents &events_;
  ManagementActionsHub hub_;  ///< The calls into the hub.
  /// The probes' calls: the hub's, with the `read_object` exchange run inside call_hub_().
  DiagnosticProbesHub make_probes_hub_();
  std::vector<ManagementActionRow> table_;  ///< The action table (actions()).
  /// Run @p call, a call into the hub's own exchange path (a heater read or write, a name read, a recorded exchange).
  /// The hub marks itself busy for every exchange there and refuses one that starts inside it, so while the call runs
  /// the operation does not count as radio work itself: otherwise its own exchange would be refused as nested.
  /// A second action asked for during the call is still refused (dispatch_() asks operation_running_).
  /// @param call The call into the hub.
  /// @return What @p call returns.
  template<typename F> auto call_hub_(F &&call) {
    const bool was_in_call = this->in_hub_call_;
    this->in_hub_call_ = true;
    auto result = call();
    this->in_hub_call_ = was_in_call;
    return result;
  }

  bool in_hub_call_{false};        ///< An operation is inside call_hub_().
  bool operation_running_{false};  ///< An operation started by run() has not returned yet (it may be mid-exchange).
  DiagnosticProbes probes_;        ///< The opt-in probes; the registration table routes the two probe actions here.
};

}  // namespace home_io_control
}  // namespace esphome
