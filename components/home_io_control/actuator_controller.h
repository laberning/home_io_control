#pragma once

/// @file actuator_controller.h
/// @brief Commands to covers, lights, fans, switches and locks, and the status and name reads of those devices.
/// @ingroup hioc_hub
///
/// ActuatorController owns the execute path every one of those commands shares: it sends the EXECUTE, withdraws the
/// entity's prediction when the device does not take it, opens the status poll tracking and arms the read that
/// confirms the command (ADR 0157). On it are built the position, stop and named-position commands, tilt, the
/// favourite position, the rain override, the move at automation priority and the on, off and level commands of
/// lights, fans, switches and locks. A heater's EXECUTE runs through the same two funnels
/// (run_execute_operation(), try_execute_operation()), which the hub hands to HeaterController.
///
/// The hub keeps the queue, the dispatch and the exchange bookkeeping; the controller reaches them through
/// ActuatorControllerHub, a handful of injected calls, and includes no hub header. An entity never calls it: a command
/// starts from the operation queue, whose dispatch calls the methods below.

#include "decisions_attempts.h"
#include "decisions_automation_lock.h"
#include "device_registry.h"
#include "proto_device_kinds.h"
#include "proto_frame.h"
#include "status_poll_policy.h"
#include "tuning_config.h"

#include <cstdint>
#include <functional>
#include <string>

namespace esphome {
namespace home_io_control {

/// @brief Everything one execute-family operation needs beyond its own guard and frame builder.
struct ExecuteRequestSpec {
  const char *action;   ///< Verb/phrase for the "Sending ..." and rejection logs.
  bool settle_as_stop;  ///< Passed through to ActuatorControllerHub::arm_confirmation_poll.
};

/// Guard of an execute operation: true for a device the operation may be sent to.
using ExecuteAcceptsFn = std::function<bool(const IoDevice &)>;
/// Builds an execute operation's request frame for a device; false when the frame cannot be built.
using ExecuteBuildFn = std::function<bool(IoFrame &, const IoDevice &)>;

/// @brief The hub capabilities an ActuatorController needs, injected by the hub in its initializer list.
struct ActuatorControllerHub {
  /// Runs one authenticated request on the command channel with the shared exchange bookkeeping and, on a reply,
  /// feeds it through the hub's status decoder. @p warn_on_no_response logs a warning when nothing answers;
  /// @p retry_after_fail_ms, when not zero, drives the status-poll backoff and failure streaks; @p attempts is the
  /// attempt cap or read kind; @p reply_out, when not null, receives the reply of a command the device closed with one.
  /// Returns how the request ended (CommandAnswer).
  std::function<CommandAnswer(const std::string &device_id, const IoFrame &request, bool warn_on_no_response,
                              uint32_t retry_after_fail_ms, const decisions::AttemptRequest &attempts,
                              IoFrame *reply_out)>
      exchange_and_update;
  /// Opens the bounded follow-up polling window of a device, its first poll @p initial_delay_ms from now.
  std::function<void(const std::string &device_id, uint32_t initial_delay_ms)> begin_status_poll_tracking;
  /// Arms the confirming poll that follows an accepted command, because a command's own reply is never trusted for
  /// position; @p for_stop settles a STOP under its own cap.
  std::function<void(const std::string &device_id, bool for_stop)> arm_confirmation_poll;
  /// Schedules the retry of a failed exchange on the hub's backoff ladder; the hub reads whether the failed exchange
  /// saw a 0x3C challenge.
  std::function<void(const std::string &device_id)> poll_backoff;
  /// Records how a move at automation priority was answered: the device's automation lock and the read that follows it.
  std::function<void(const std::string &device_id, const CommandAnswer &answer)> automatic_move_answered;
};

/// @brief Sends the frames of the commands to covers, lights, fans, switches and locks, and reads their status and
/// name.
///
/// Non-copyable: it holds references into hub members.
/// @ingroup hioc_hub
class ActuatorController {
 public:
  /// @param node_id      Controller 3-byte node ID, owned by the hub.
  /// @param initialized  Pointer to the hub's initialized flag.
  /// @param registry     Device registry for device lookups, predictions and entity notification.
  /// @param poll_policy  The status poll ladder and the tracking window a command or a read runs in.
  /// @param tuning       The hub's tuning values, read per call.
  /// @param hub          The injected hub calls.
  ActuatorController(const uint8_t *node_id, const bool *initialized, DeviceRegistry &registry,
                     StatusPollPolicy &poll_policy, const TuningConfig &tuning, ActuatorControllerHub hub);

  ActuatorController(const ActuatorController &) = delete;
  ActuatorController &operator=(const ActuatorController &) = delete;

  // === The execute path ===

  /// Funnel for the execute-family operations of a movable device: runs try_execute_operation() and, on any
  /// answer that is not accepted() (the command will not reach the device), withdraws the optimistic prediction the
  /// entity applied at control() time via DeviceRegistry::rollback_optimistic(). Wrapping rather
  /// than inlining the rollback keeps every current and future failure exit covered by one call. An accepted STOP
  /// confirms the optimistic stop; any other accepted command stamps the moving evidence.
  /// @param device_id Target device ID.
  /// @param spec Pre-formatted action phrase and the settle-as-stop flag.
  /// @param accepts Capability guard; returns false to reject the operation for this device.
  /// @param rejection_profile Expected-profile label for the rejection log.
  /// @param build Fills the request frame from the resolved device; returns false on failure.
  /// @return How the command ended, as try_execute_operation() answers it.
  CommandAnswer run_execute_operation(const std::string &device_id, const ExecuteRequestSpec &spec,
                                      const ExecuteAcceptsFn &accepts, const char *rejection_profile,
                                      const ExecuteBuildFn &build);

  /// Shared skeleton for the execute-family operations (position, named command, tilt,
  /// position+tilt): device lookup + initialized guard, capability guard, poll-tracking start,
  /// "Sending ..." log, frame build, exchange, failure backoff, and the settle poll. The public
  /// methods supply only their guard predicate, rejection profile label, and frame
  /// builder. A movement goes through run_execute_operation(), which owns the failure rollback; a command
  /// with nothing to roll back (a stored favourite, a water heater's command) calls this directly.
  /// @param device_id Target device ID.
  /// @param spec Pre-formatted action phrase and the settle-as-stop flag.
  /// @param accepts Capability guard; returns false to reject the operation for this device.
  /// @param rejection_profile Expected-profile label for the rejection log.
  /// @param build Fills the request frame from the resolved device; returns false on failure.
  /// @param reply_out If not null, receives the device's reply when the command was taken (see
  ///        ActuatorControllerHub::exchange_and_update).
  /// @return How the command ended: accepted() when the exchange succeeded and the settle poll was armed;
  ///         CommandAnswer::Kind::NOT_STARTED when nothing went out (unknown device or hub not set up, a guard
  ///         rejection or a frame that could not be built, each logged here except the first); otherwise the
  ///         device's answer.
  CommandAnswer try_execute_operation(const std::string &device_id, const ExecuteRequestSpec &spec,
                                      const ExecuteAcceptsFn &accepts, const char *rejection_profile,
                                      const ExecuteBuildFn &build, IoFrame *reply_out = nullptr);

  // === Covers ===

  /// Send a position command to a device.
  /// @param device_id Target device ID.
  /// @param position Desired position, 0–100 (open→closed). Named commands (STOP, FAVORITE,
  ///        VENT) go through execute_device_command()/create_execute_command() instead.
  /// @return true if device acknowledged; false on timeout or radio error, or when the device's
  ///         features do not accept the value (an intermediate position on a device without
  ///         device_feature::LEVELS): nothing is sent and the optimistic target is withdrawn.
  bool set_device_position(const std::string &device_id, uint8_t position);

  /// Execute a named device command (STOP, FAVORITE, VENT, PARTIAL, PEDESTRIAN, FORCE_OPEN, RAIN_OVERRIDE_OPEN) via the
  /// authenticated exchange.
  /// A named position (NAMED_POSITIONS) goes out only to a device whose features include its bit.
  /// @param device_id Target device ID.
  /// @param cmd Named command to execute.
  /// @return How the command ended: accepted() when the device acknowledged it; NOT_STARTED when nothing went out,
  ///         including a named position the device's features lack.
  CommandAnswer execute_device_command(const std::string &device_id, CoverCommand cmd);

  /// Send a position move at automation priority (AUTOMATIC_EXECUTE_ACEI) and hand the motor's answer to
  /// ActuatorControllerHub::automatic_move_answered, which records it in IoDevice::automation_lock
  /// (decisions::automation_lock_after()). A refusal withdraws nothing on the device and
  /// shows on the Active Issue sensor, like any refused command.
  /// @param device_id Target device ID.
  /// @param position Desired position, 0–100 (IO scale: 0 = open).
  /// @return How the command ended: accepted() when it counts as delivered; NOT_STARTED for an unknown device and for
  ///         a position the device's features do not accept (nothing is sent, as in set_device_position()).
  CommandAnswer set_device_position_automatic(const std::string &device_id, uint8_t position);

  /// Store a position as the device's favorite ("My") position, with CMD_SET_STORED_POSITION.
  /// @param device_id Target device ID.
  /// @param position Position to store, 0-100 on the IO scale (0 = fully open, 100 = fully closed).
  /// @return How the write ended: accepted() when the device acknowledged it. NOT_STARTED when it is not a cover with
  ///         a favorite position or the frame could not be built; the other kinds when the exchange failed. The
  ///         position the device acknowledged is logged (INFO; WARN with the result code's name when the code is not
  ///         0); that log does not change the answer.
  CommandAnswer set_favorite_position(const std::string &device_id, uint8_t position);

  /// Clear the device's favorite ("My") position, with the CMD_SET_STORED_POSITION write of
  /// create_clear_stored_position().
  /// @param device_id Target device ID.
  /// @return How the write ended, as set_favorite_position(). The acknowledgement is logged as
  ///         set_favorite_position() logs its own.
  CommandAnswer clear_favorite_position(const std::string &device_id);

  /// Send a tilt command to a tilt‑capable cover.
  /// @param device_id Target device ID.
  /// @param tilt_percent Desired tilt (0–100).
  /// @return true if device acknowledged; false otherwise.
  bool set_device_tilt(const std::string &device_id, uint8_t tilt_percent);

  /// Set both position and tilt of a tilt-capable cover in one atomic command.
  /// @param device_id Target device ID.
  /// @param position Desired position (0–100, open→closed).
  /// @param tilt_percent Desired tilt (0–100).
  /// @return true if device acknowledged; false otherwise.
  bool set_device_position_and_tilt(const std::string &device_id, uint8_t position, uint8_t tilt_percent);

  // === Lights, fans, switches and locks ===

  /// Send an arbitrary IO position (0-100) to a light entity. Internally mapped to the shared
  /// execute path; a binary light sends the two extremes through queue_set_light_state(), a dimmable
  /// one anything in between through queue_set_light_position().
  /// @param device_id Target device ID.
  /// @param position Desired IO position (0-100); this device family's convention maps 0 to full
  ///        brightness and 100 to off, the same 0-100 scale platform_cover.cpp uses.
  /// @return true if device acknowledged.
  bool set_light_position(const std::string &device_id, uint8_t position);

  /// Send a heat level to an exterior heater (a fan entity) as an IO position. Mapped to the shared
  /// execute path, like set_light_position().
  /// @param device_id Target device ID.
  /// @param position Desired IO position (0-100): 0 = full heat, 100 = off (the KLF 200 exterior
  ///        heating mapping, MP = position x 0x200).
  /// @return true if device acknowledged.
  bool set_fan_position(const std::string &device_id, uint8_t position);

  /// Semantic binary helper for switch entities. Internally mapped to the shared execute path.
  /// @param device_id Target device ID.
  /// @param on Desired on/off state.
  /// @return true if device acknowledged.
  bool set_switch_state(const std::string &device_id, bool on);

  /// Semantic lock helper for lock entities. Internally mapped to the shared execute path.
  /// @param device_id Target device ID.
  /// @param locked Desired locked/unlocked state.
  /// @return true if device acknowledged.
  bool set_lock_state(const std::string &device_id, bool locked);

  // === Reads ===

  /// Request the current status of a device that is not a heater (the hub hands a heater's poll to HeaterController).
  /// @param device_id Target device ID.
  /// @return true if the status frame was received and processed.
  bool read_status(const std::string &device_id);

  /// Request the stored device name from a device.
  /// @param device_id Target device ID.
  /// @return true if a name response frame was received and processed.
  bool read_name(const std::string &device_id);

 private:
  /// Open a window in any weather (CoverCommand::RAIN_OVERRIDE_OPEN, ADR 0165): the normal open first, through the path
  /// every normal open takes. A window that takes it, or ends it with anything but a reply that says it kept to its
  /// limit (result code 9, CommandAnswer::Kind::LIMITED), ends the command: nothing more is sent. Only that reply leads
  /// to open_with_rain_override_(). While the hub's own override runs (decisions::own_rain_override_running()) the
  /// normal open is skipped.
  /// @param device_id Target device ID.
  /// @return How the command ended, with CommandAnswer::way naming the normal open, the override or its repeat;
  /// NOT_STARTED if the
  ///         device lacks device_feature::RAIN_OVERRIDE (nothing is sent).
  CommandAnswer open_in_rain_(const std::string &device_id);

  /// The rain override of a window's remote (ADR 0154): the rain-override EXECUTE (create_execute_rain_override()),
  /// then, only when the window closed that exchange with a reply, the move to RAIN_OVERRIDE_OPEN_POSITION_PERCENT.
  /// A refusal, no answer or a challenge it never closed ends the command with the second frame unsent. Both go
  /// through the normal authenticated exchange, one after the other, in the radio work of the command that called this.
  /// Once the window took the first frame the override is remembered (IoDevice::own_rain_override_started_ms).
  /// @param device_id Target device ID.
  /// @return The move's answer when the window took the override; NOT_STARTED if the device lacks
  ///         device_feature::RAIN_OVERRIDE (nothing is sent); the override's own answer when the window refused it or
  ///         did not answer, with a challenge it never closed counted as no answer (no move follows it).
  CommandAnswer open_with_rain_override_(const std::string &device_id);

  /// The execute of set_device_position() with its guard and rejection profile given, so a command that opens a
  /// position through another capability check uses the same frame form and settle handling.
  /// @param device_id Target device ID.
  /// @param position Wire-scale position.
  /// @param accepts Guard that lets the device through.
  /// @param rejection_profile Name of what the guard expects, for the log of a rejection.
  /// @return How the command ended; NOT_STARTED for an unknown device.
  CommandAnswer execute_position_(const std::string &device_id, uint8_t position, const ExecuteAcceptsFn &accepts,
                                  const char *rejection_profile);

  /// The one exchange of set_favorite_position() and clear_favorite_position(): a stored-position write to a cover
  /// that has a favorite position, with the acknowledgement logged.
  /// @param device_id Target device ID.
  /// @param action Phrase for the logs, e.g. "clear favorite position".
  /// @param build_write Fills the write frame from the resolved device; returns false when it cannot be built.
  /// @return How the write ended (CommandAnswer).
  CommandAnswer write_favorite_position_(const std::string &device_id, const char *action,
                                         const ExecuteBuildFn &build_write);

  /// Attempts for a cover's status read: its read kind (a settling read or a look at a busy device,
  /// decisions::scheduled_poll_read_kind()), consuming the poll's STOP and confirming-read marks.
  /// @param device_id Device being polled.
  /// @param scheduler_managed True when StatusPollPolicy is tracking the device (a ladder stands behind the poll).
  /// @param state_unknown True for a catch-up read (StatusPollPolicy::take_state_unknown()).
  [[nodiscard]] decisions::AttemptRequest cover_poll_attempts_(const std::string &device_id, bool scheduler_managed,
                                                               bool state_unknown = false);

  const uint8_t *node_id_;         ///< Controller node ID, owned by the hub.
  const bool *initialized_;        ///< The hub's initialized flag.
  DeviceRegistry &registry_;       ///< Device records, predictions and entity notification.
  StatusPollPolicy &poll_policy_;  ///< The poll ladder and tracking window.
  const TuningConfig &tuning_;     ///< The hub's tuning values.
  ActuatorControllerHub hub_;      ///< The injected hub calls.
};

}  // namespace home_io_control
}  // namespace esphome
