/// @file actuator_controller.cpp
/// @brief Commands to covers, lights, fans, switches and locks, and the status and name reads of those devices.
/// @ingroup hioc_hub
///
/// See actuator_controller.h.

#include "actuator_controller.h"

#include "decisions_attempts.h"
#include "decisions_status.h"
#include "entity_helpers.h"
#include "proto_commands.h"
#include "proto_constants.h"
#include "proto_device_kinds.h"
#include "device_model.h"
#include "device_readings.h"
#include "device_types.h"
#include "status_poll_policy.h"

#include "esphome/core/hal.h"
#include "esphome/core/log.h"

#include <cstdio>
#include <string>

namespace esphome {
namespace home_io_control {

namespace {

/// Stack-buffer size for a pre-formatted execute action phrase such as
/// "position=100%% tilt=100%%".
constexpr size_t EXECUTE_ACTION_BUF_SIZE = 40;

/// Wire-scale "fully open" position for a FORCE_OPEN. A normal actuator reads fully open as 0;
/// an IoDevice::inverted actuator (a horizontal awning, say) reads it as 100.
constexpr uint8_t FORCE_OPEN_WIRE_POSITION = 0;
constexpr uint8_t FORCE_OPEN_WIRE_POSITION_INVERTED = 100;

/// What the rain-override guard expects, for the log of a rejected device.
constexpr const char *RAIN_OVERRIDE_REQUIRED = "window with rain override";

/// The wire-scale position of a fully open cover: 0, or 100 for an IoDevice::inverted actuator.
uint8_t open_wire_position(const IoDevice &d) {
  return d.inverted ? FORCE_OPEN_WIRE_POSITION_INVERTED : FORCE_OPEN_WIRE_POSITION;
}

/// A cover whose kind may take the rain-override open of its remote (device_feature::RAIN_OVERRIDE).
bool accepts_rain_override(const IoDevice &d) {
  return detail::known_device_matches_entity_class(d, DeviceCapabilityClass::COVER) &&
         has_feature(d.features, device_feature::RAIN_OVERRIDE);
}

/// Does a position or force-open EXECUTE to this device carry the speed block (the 8-byte form)?
/// Only when the kind may take it and a speed was chosen: without a choice the frame is the 6-byte
/// main-parameter form a wall pad sends, which leaves the speed to the motor.
bool sends_speed_block(const IoDevice &d) {
  return has_feature(d.features, device_feature::EXTENDED_POSITION_FRAME) &&
         d.travel_speed != TravelSpeed::MOTOR_DEFAULT;
}

/// @brief Return the human-readable verb for a position-style command.
/// @param dev Device receiving the command.
/// @param position Requested execute position.
/// @return Log-friendly action string such as "open", "turn on", or "lock".
const char *position_command_action(const IoDevice &dev, uint8_t position) {
  if (position == POS_STOP)
    return "stop";

  if (!detail::is_binary_entity_position(position))
    return "set position";

  bool const active_state = position == BINARY_ENTITY_ON_POSITION;
  switch (device_capability_class(dev.type, dev.subtype)) {
    case DeviceCapabilityClass::LIGHT:
    case DeviceCapabilityClass::SWITCH:
    case DeviceCapabilityClass::HEATER_LEVEL:
      return active_state ? "turn on" : "turn off";
    case DeviceCapabilityClass::LOCK:
      return active_state ? "unlock" : "lock";
    case DeviceCapabilityClass::UNKNOWN:
    case DeviceCapabilityClass::COVER:
    case DeviceCapabilityClass::CLIMATE:
    case DeviceCapabilityClass::SENSOR:
    case DeviceCapabilityClass::BEACON:
    default:
      return active_state ? "open" : "close";
  }
}

/// @brief Return the effective profile label for a device's "Sending ... (profile=...)" logs.
/// @param dev Device receiving the command.
/// @return "dimmable_light" for a LIGHT-class device with device_feature::LEVELS (the YAML `dimmable:`
///         choice, which the wire protocol has no signal for); device_operation_profile_name() for
///         every other device.
const char *operation_profile_name(const IoDevice &dev) {
  if (has_feature(dev.features, device_feature::LEVELS) &&
      device_capability_class(dev.type, dev.subtype) == DeviceCapabilityClass::LIGHT)
    return "dimmable_light";
  return device_operation_profile_name(dev.type, dev.subtype);
}

/// @brief Return the accepted entity/profile label for rejected execute-position logs.
/// @param dev Device the command was rejected for.
/// @param position Requested execute position.
/// @return Expected profile label for detail::log_rejected_operation(); names the missing feature
///         when the device only lacks intermediate positions.
const char *position_rejection_profile(const IoDevice &dev, uint8_t position) {
  // A LIGHT-class device only reaches rejection for a genuinely out-of-range value or, without
  // `dimmable:`, an intermediate one — the fix there isn't "needs cover_position", it's "needs a
  // value in 0-100" (or `dimmable: true`).
  DeviceCapabilityClass const capability_class = device_capability_class(dev.type, dev.subtype);
  if (capability_class == DeviceCapabilityClass::LIGHT || capability_class == DeviceCapabilityClass::HEATER_LEVEL)
    return "0-100";
  if (!has_feature(dev.features, device_feature::LEVELS) && position != POS_STOP &&
      !detail::is_binary_entity_position(position))
    return "cover with intermediate positions (LEVELS feature)";
  return detail::is_binary_entity_position(position) ? "cover_position or binary_on_off" : "cover_position";
}

/// Log what a device acknowledged to a favorite position write: INFO for result code 0, WARN with the code's name
/// otherwise. The position is shown on the cover's scale, the one the favorite position action takes. A reply that is
/// no stored-position answer logs nothing.
void log_favorite_position_acknowledgement(const std::string &device_id, const IoFrame &reply,
                                           detail::CoverScale cover) {
  StoredPositionReply decoded;
  if (!decode_stored_position_reply(reply, decoded))
    return;
  const std::string text = detail::format_stored_position_reply(decoded, cover);
  if (decoded.result_code != 0) {
    ESP_LOGW(detail::TAG, "Device %s: favorite position write answered with %s", device_id.c_str(), text.c_str());
    return;
  }
  ESP_LOGI(detail::TAG, "Device %s: favorite position acknowledged, %s", device_id.c_str(), text.c_str());
}

}  // namespace

ActuatorController::ActuatorController(const uint8_t *node_id, const bool *initialized, DeviceRegistry &registry,
                                       StatusPollPolicy &poll_policy, const TuningConfig &tuning,
                                       ActuatorControllerHub hub)
    : node_id_(node_id),
      initialized_(initialized),
      registry_(registry),
      poll_policy_(poll_policy),
      tuning_(tuning),
      hub_(std::move(hub)) {}

// === The execute path and the commands built on it ===

CommandAnswer ActuatorController::run_execute_operation(const std::string &device_id, const ExecuteRequestSpec &spec,
                                                        const ExecuteAcceptsFn &accepts, const char *rejection_profile,
                                                        const ExecuteBuildFn &build) {
  // Every answer that is not accepted() means this command will not happen: one the hub did not send
  // (CommandAnswer::Kind::NOT_STARTED: an unregistered or not-yet-initialized device, a profile guard rejection or a
  // builder failure), or an exchange that ended with no valid response or an explicit
  // CMD_ERROR_RESP. In all of them the prediction the entity applied at
  // control() time must be withdrawn, or the Home Assistant cover animates a movement that is not
  // occurring — indefinitely, since only a frame from the device can settle it.
  const CommandAnswer answer = this->try_execute_operation(device_id, spec, accepts, rejection_profile, build);
  const bool accepted = answer.accepted();
  if (accepted && spec.settle_as_stop) {
    this->registry_.confirm_optimistic_stop(device_id);
    // The moving evidence is left to the STOP's own ack (apply_private_response_status()): a motor
    // that reports "stopped" clears it, one still winding down keeps it, because right after a STOP
    // a VELUX SSL can still be in the travelling state that hears only the short preamble. An ack
    // with no status to decode leaves the evidence as it was; a settle poll that draws nothing spends it.
  } else if (accepted) {
    // An accepted movement command means the receiver is travelling now, whether or not the reply
    // carried a status to decode (ExchangeOutcome::SUCCESS_UNCONFIRMED has none). Stamped here,
    // after the exchange, and not when the optimistic overlay is applied before it: see
    // note_moving_evidence().
    if (IoDevice *dev = this->registry_.get(device_id); dev != nullptr)
      note_moving_evidence(*dev, millis());
  } else {
    this->registry_.rollback_optimistic(device_id, /*failed_stop=*/spec.settle_as_stop);
  }
  return answer;
}

CommandAnswer ActuatorController::try_execute_operation(const std::string &device_id, const ExecuteRequestSpec &spec,
                                                        const ExecuteAcceptsFn &accepts, const char *rejection_profile,
                                                        const ExecuteBuildFn &build, IoFrame *reply_out) {
  auto *dev = this->registry_.get(device_id);
  if (dev == nullptr || !*this->initialized_)
    return {CommandAnswer::Kind::NOT_STARTED};

  // Once a device family is known, use the profile helpers to reject YAML/entity mismatches
  // before they hit the radio path. Unknown types still pass through so discovery and imported
  // devices keep working as before.
  if (!accepts(*dev)) {
    detail::log_rejected_operation(device_id, *dev, spec.action, rejection_profile);
    return {CommandAnswer::Kind::NOT_STARTED};
  }

  // Opened before the exchange, which follows it; kept so that a command that does not go out (a frame that cannot be
  // built) puts back what an earlier command had opened: it changes nothing.
  const StatusPollPolicy::TrackingSnapshot tracking_before = this->poll_policy_.snapshot_tracking(device_id);
  this->hub_.begin_status_poll_tracking(device_id, this->poll_policy_.get_interval(device_id));

  ESP_LOGI(detail::TAG, "Sending %s to device %s (profile=%s)", spec.action, device_id.c_str(),
           operation_profile_name(*dev));

  IoFrame request;
  if (!build(request, *dev)) {
    ESP_LOGW(detail::TAG, "Device %s: %s not sent: the frame could not be built", device_id.c_str(), spec.action);
    this->poll_policy_.restore_tracking(device_id, tracking_before);
    return {CommandAnswer::Kind::NOT_STARTED};
  }
  // A command whose copies have one effect takes the command plan (as many attempts as fit the
  // budget to a mains device); a stored-position or toggle-like command keeps today's three.
  const decisions::AttemptRequest attempts = decisions::is_repeat_safe_command(request)
                                                 ? decisions::AttemptRequest::of_kind(decisions::ReadKind::COMMAND)
                                                 : decisions::AttemptRequest{};
  const CommandAnswer answer = this->hub_.exchange_and_update(device_id, request, true, 0, attempts, reply_out);
  if (!answer.accepted()) {
    this->hub_.poll_backoff(device_id);
    return answer;
  }
  this->hub_.arm_confirmation_poll(device_id, spec.settle_as_stop);
  return answer;
}

bool ActuatorController::set_device_position(const std::string &device_id, uint8_t position) {
  const auto *dev = this->registry_.get(device_id);
  if (dev == nullptr)
    return false;
  // action and rejection profile depend on this device's class and the requested value, so
  // resolve them here where dev is in scope; run_execute_operation() re-checks dev/initialized_.
  return this
      ->execute_position_(
          device_id, position,
          [position](const IoDevice &d) { return detail::known_device_accepts_execute_position(d, position); },
          position_rejection_profile(*dev, position))
      .accepted();
}

CommandAnswer ActuatorController::execute_position_(const std::string &device_id, uint8_t position,
                                                    const ExecuteAcceptsFn &accepts, const char *rejection_profile) {
  const auto *dev = this->registry_.get(device_id);
  if (dev == nullptr)
    return {CommandAnswer::Kind::NOT_STARTED};
  const auto build = [this, position](IoFrame &request, const IoDevice &d) {
    if (!sends_speed_block(d)) {
      return create_execute_main_parameter(request, this->node_id_, d.node_id, d.low_power, position);
    }
    return create_execute_position(request, this->node_id_, d.node_id, d.low_power, position,
                                   d.travel_speed == TravelSpeed::SILENT);
  };
  return this->run_execute_operation(device_id, {position_command_action(*dev, position), position == POS_STOP},
                                     accepts, rejection_profile, build);
}

CommandAnswer ActuatorController::execute_device_command(const std::string &device_id, CoverCommand cmd) {
  if (cmd == CoverCommand::RAIN_OVERRIDE_OPEN)
    return this->open_in_rain_(device_id);
  // A named position (favourite, ventilation) goes out only to a device whose features include its
  // bit; a motor without it would answer PARAMETER_UNKNOWN (issue #163), so the command is refused
  // here, through the same rejection and rollback path as a position.
  const NamedPosition *named = find_named_position(cmd);
  char expected[EXECUTE_ACTION_BUF_SIZE] = "cover entity";
  if (named != nullptr)
    snprintf(expected, sizeof(expected), "cover with %s position", named->name);
  const CommandAnswer answer = this->run_execute_operation(
      device_id, {cover_command_name(cmd), cmd == CoverCommand::STOP},
      [named](const IoDevice &d) { return detail::accepts_named_position(d, named); }, expected,
      [this, cmd](IoFrame &request, const IoDevice &d) {
        // FORCE_OPEN needs the device's own wire-scale "fully open" position (0, or 100 for an
        // IoDevice::inverted device such as a horizontal awning) — create_execute_command() has no
        // device access to resolve that, so it is built separately here where d is in scope. The
        // silent profile is a functional parameter, so only a device with the extended frame gets it.
        if (cmd != CoverCommand::FORCE_OPEN) {
          return create_execute_command(request, this->node_id_, d.node_id, d.low_power, cmd,
                                        d.travel_speed == TravelSpeed::SILENT &&
                                            has_feature(d.features, device_feature::EXTENDED_POSITION_FRAME));
        }
        const uint8_t open_position = open_wire_position(d);
        return sends_speed_block(d)
                   ? create_force_open(request, this->node_id_, d.node_id, d.low_power, open_position)
                   : create_execute_main_parameter(request, this->node_id_, d.node_id, d.low_power, open_position,
                                                   /*force_open_priority=*/true);
      });
  return answer;
}

CommandAnswer ActuatorController::open_in_rain_(const std::string &device_id) {
  IoDevice *dev = this->registry_.get(device_id);
  if (dev == nullptr)
    return {CommandAnswer::Kind::NOT_STARTED};
  // The normal open goes first, through the path every normal open takes. A window that takes it needs nothing more,
  // and one that kept to its rain limit (CommandAnswer::Kind::LIMITED) says in that answer that the override is the
  // way. While the hub's own override runs the window reports no limit and could take a full open in rain, so the
  // normal open is skipped then.
  const bool override_runs = decisions::own_rain_override_running(*dev, millis());
  if (!override_runs) {
    dev->own_rain_override_started_ms.reset();
    CommandAnswer opened =
        this->execute_position_(device_id, open_wire_position(*dev), accepts_rain_override, RAIN_OVERRIDE_REQUIRED);
    if (opened.kind != CommandAnswer::Kind::LIMITED) {
      if (opened.kind != CommandAnswer::Kind::NOT_STARTED)
        opened.way = RainOpeningWay::NORMAL_OPEN;
      return opened;
    }
    ESP_LOGI(detail::TAG, "Device %s: the window kept to its limit on the open (%s); sending the rain override",
             device_id.c_str(), command_result_name(opened.result_code));
  }
  CommandAnswer overridden = this->open_with_rain_override_(device_id);
  if (overridden.kind != CommandAnswer::Kind::NOT_STARTED)
    overridden.way = override_runs ? RainOpeningWay::OVERRIDE_AGAIN : RainOpeningWay::OVERRIDE;
  return overridden;
}

CommandAnswer ActuatorController::open_with_rain_override_(const std::string &device_id) {
  // The first frame allows an opening and moves nothing, so it takes no moving evidence; try_execute_operation()
  // refuses a device without the capability before anything is sent.
  const CommandAnswer allowed = this->try_execute_operation(
      device_id, {"rain override: allow opening", false}, accepts_rain_override, RAIN_OVERRIDE_REQUIRED,
      [this](IoFrame &request, const IoDevice &d) {
        return create_execute_rain_override(request, this->node_id_, d.node_id, d.low_power);
      });
  // Only a reply that closed the exchange without a complaint says the window took the override. A challenge that
  // was never closed may mean the window never heard the answer, and a reply that says the window kept to its limit
  // (CommandAnswer::Kind::LIMITED) says the limit stands; a move sent then would only meet the rain limit.
  if (allowed.kind != CommandAnswer::Kind::TAKEN) {
    if (allowed.kind == CommandAnswer::Kind::LIMITED) {
      ESP_LOGW(detail::TAG, "Device %s: the window kept to its limit on the rain override (%s); not opening",
               device_id.c_str(), command_result_name(allowed.result_code));
    } else if (allowed.kind != CommandAnswer::Kind::NOT_STARTED) {
      ESP_LOGW(detail::TAG, "Device %s: the window did not acknowledge the rain override (result code %u); not opening",
               device_id.c_str(), allowed.result_code);
    }
    // A challenge the window never closed is not an answer to the allowance, and no move follows it: the command
    // ends as unanswered, not as delivered.
    return allowed.kind == CommandAnswer::Kind::UNCONFIRMED ? CommandAnswer{} : allowed;
  }
  // The window reads like dry weather from here on, so the hub remembers its own override
  // (decisions::own_rain_override_running()): the next open in rain must not send a normal open into it, whatever the
  // rain reading shows and also when the move below fails. One that repeats an override keeps what that one showed.
  if (IoDevice *allowed_dev = this->registry_.get(device_id); allowed_dev != nullptr) {
    const uint32_t now = millis();
    allowed_dev->own_rain_override_in_rain = decisions::own_rain_override_shows_rain(*allowed_dev, now);
    allowed_dev->own_rain_override_started_ms = now;
  }
  // The remote's own form: the plain 6-byte position EXECUTE, whatever travel speed the cover is set to.
  const CommandAnswer opened = this->run_execute_operation(
      device_id, {"rain override: open", false}, accepts_rain_override, RAIN_OVERRIDE_REQUIRED,
      [this](IoFrame &request, const IoDevice &d) {
        return create_execute_main_parameter(request, this->node_id_, d.node_id, d.low_power,
                                             RAIN_OVERRIDE_OPEN_POSITION_PERCENT);
      });
  // The rain reading stays on during the override (decisions::own_rain_override_shows_rain()), but only when it showed
  // rain: in dry weather the override changes nothing the sensor should show. A move that ended unconfirmed counts: the
  // window took the allowance, and the status read after the command ends the memory at once if the window stayed
  // closed.
  IoDevice *dev = this->registry_.get(device_id);
  const bool moved = opened.kind == CommandAnswer::Kind::TAKEN || opened.kind == CommandAnswer::Kind::UNCONFIRMED;
  if (moved && dev != nullptr && reading_value(*dev, DeviceReading::RAIN) == std::optional<float>(1.0F)) {
    dev->own_rain_override_in_rain = true;
    // The override lifted the rain limit. Noting that here lets the first poll after the override see the limit come
    // back, and so read the closed window's status, even when no poll ran during the override.
    dev->minimum_limit_raw = decisions::OWN_RAIN_OVERRIDE_MINIMUM_LIMIT_RAW;
  }
  return opened;
}

CommandAnswer ActuatorController::set_device_position_automatic(const std::string &device_id, uint8_t position) {
  const IoDevice *target = this->registry_.get(device_id);
  if (target == nullptr)
    return {CommandAnswer::Kind::NOT_STARTED};
  const CommandAnswer answer = this->run_execute_operation(
      device_id, {"automatic position", false},
      [position](const IoDevice &d) {
        return detail::known_device_matches_entity_class(d, DeviceCapabilityClass::COVER) &&
               detail::known_device_accepts_execute_position(d, position);
      },
      position_rejection_profile(*target, position),
      [this, position](IoFrame &request, const IoDevice &d) {
        return create_execute_position_automatic(request, this->node_id_, d.node_id, d.low_power, position,
                                                 sends_speed_block(d), d.travel_speed == TravelSpeed::SILENT);
      });
  this->hub_.automatic_move_answered(device_id, answer);
  return answer;
}

CommandAnswer ActuatorController::write_favorite_position_(const std::string &device_id, const char *action,
                                                           const ExecuteBuildFn &build_write) {
  // Not run_execute_operation(): its rollback and moving evidence only apply to a movement.
  IoFrame reply;
  const CommandAnswer answer =
      this->try_execute_operation(device_id, {action, false}, detail::accepts_a_favorite_position,
                                  "cover with FAVORITE position", build_write, &reply);
  const IoDevice *dev = this->registry_.get(device_id);
  if (answer.replied() && dev != nullptr)
    log_favorite_position_acknowledgement(device_id, reply, detail::CoverScale{.inverted = dev->inverted});
  return answer;
}

CommandAnswer ActuatorController::set_favorite_position(const std::string &device_id, uint8_t position) {
  char action[EXECUTE_ACTION_BUF_SIZE];
  snprintf(action, sizeof(action), "store favorite position=%u%%", position);
  return this->write_favorite_position_(device_id, action, [this, position](IoFrame &request, const IoDevice &d) {
    return create_set_stored_position(request, this->node_id_, d.node_id, d.low_power, position);
  });
}

CommandAnswer ActuatorController::clear_favorite_position(const std::string &device_id) {
  return this->write_favorite_position_(
      device_id, "clear favorite position", [this](IoFrame &request, const IoDevice &d) {
        return create_clear_stored_position(request, this->node_id_, d.node_id, d.low_power);
      });
}

bool ActuatorController::set_device_tilt(const std::string &device_id, uint8_t tilt_percent) {
  char action[EXECUTE_ACTION_BUF_SIZE];
  snprintf(action, sizeof(action), "tilt=%u%%", tilt_percent);
  const CommandAnswer answer = this->run_execute_operation(
      device_id, {action, false}, [](const IoDevice &d) { return detail::known_device_accepts_execute_tilt(d); },
      "tilt-capable cover",
      [this, tilt_percent](IoFrame &request, const IoDevice &d) {
        return create_execute_tilt(request, this->node_id_, d.node_id, d.low_power, tilt_percent);
      });
  return answer.accepted();
}

bool ActuatorController::set_device_position_and_tilt(const std::string &device_id, uint8_t position,
                                                      uint8_t tilt_percent) {
  char action[EXECUTE_ACTION_BUF_SIZE];
  snprintf(action, sizeof(action), "position=%u%% tilt=%u%%", position, tilt_percent);
  const CommandAnswer answer = this->run_execute_operation(
      device_id, {action, false}, [](const IoDevice &d) { return detail::known_device_accepts_execute_tilt(d); },
      "tilt-capable cover",
      [this, position, tilt_percent](IoFrame &request, const IoDevice &d) {
        return create_execute_position_and_tilt(request, this->node_id_, d.node_id, d.low_power, position,
                                                tilt_percent);
      });
  return answer.accepted();
}

// A cover's status poll is a settling read (several attempts inside the exchange budget) when it
// decides where the cover ended up: after an accepted STOP, confirming a stop off target, in the
// ladder's retry band, or with no ladder behind it (a one-off poll, the opt-in status refresh).
// Every other poll the scheduler owns only looks at a device that is probably still busy: one
// attempt, the backoff ladder is its retry.
decisions::AttemptRequest ActuatorController::cover_poll_attempts_(const std::string &device_id, bool scheduler_managed,
                                                                   bool state_unknown) {
  if (!scheduler_managed) {
    const auto attempts = decisions::AttemptRequest::of_kind(decisions::ReadKind::SETTLING);
    return state_unknown ? attempts.with_state_unknown() : attempts;
  }
  // Asked before take_settling_read(), which consumes the mark.
  const bool predicted_end = this->poll_policy_.is_predicted_end_read(device_id);
  const decisions::AttemptRequest attempts = decisions::AttemptRequest::of_kind(decisions::scheduled_poll_read_kind(
      this->poll_policy_.get_status_poll_failures(device_id), this->poll_policy_.get_auth_poll_failures(device_id),
      this->poll_policy_.take_settling_read(device_id)));
  return predicted_end ? attempts.with_wake_preamble_first() : attempts;
}

bool ActuatorController::set_light_position(const std::string &device_id, uint8_t position) {
  auto *dev = this->registry_.get(device_id);
  if (dev == nullptr || !*this->initialized_)
    return false;

  if (!detail::known_device_matches_entity_class(*dev, DeviceCapabilityClass::LIGHT)) {
    detail::log_rejected_operation(device_id, *dev, "light command", "light entity");
    return false;
  }

  // Light entities reuse the controller's existing execute path — the same position encoding
  // covers use, confirmed on real dimmable hardware (see the somfy_izymo_dimmer_* captures).
  return this->set_device_position(device_id, position);
}

bool ActuatorController::set_fan_position(const std::string &device_id, uint8_t position) {
  auto *dev = this->registry_.get(device_id);
  if (dev == nullptr || !*this->initialized_)
    return false;

  if (!detail::known_device_matches_entity_class(*dev, DeviceCapabilityClass::HEATER_LEVEL)) {
    detail::log_rejected_operation(device_id, *dev, "fan command", "exterior heating (fan entity)");
    return false;
  }

  // An exterior heater takes the same position execute as a dimmable light; the heat level is the
  // IO position (0 = full heat), see platform_fan.cpp.
  return this->set_device_position(device_id, position);
}

bool ActuatorController::set_switch_state(const std::string &device_id, bool on) {
  auto *dev = this->registry_.get(device_id);
  if (dev == nullptr || !*this->initialized_)
    return false;

  if (!detail::known_device_matches_entity_class(*dev, DeviceCapabilityClass::SWITCH)) {
    detail::log_rejected_operation(device_id, *dev, "switch command", "switch entity");
    return false;
  }

  // Switches share the same transport-level representation as binary lights.
  return this->set_device_position(device_id, on ? BINARY_ENTITY_ON_POSITION : BINARY_ENTITY_OFF_POSITION);
}

bool ActuatorController::set_lock_state(const std::string &device_id, bool locked) {
  auto *dev = this->registry_.get(device_id);
  if (dev == nullptr || !*this->initialized_)
    return false;

  if (!detail::known_device_matches_entity_class(*dev, DeviceCapabilityClass::LOCK)) {
    detail::log_rejected_operation(device_id, *dev, "lock command", "lock entity");
    return false;
  }

  // Lock entities currently reuse the protocol's proven binary execute encoding:
  // unlock maps to 0 and lock maps to 100.
  return this->set_device_position(device_id, locked ? BINARY_ENTITY_OFF_POSITION : BINARY_ENTITY_ON_POSITION);
}

// === Reads ===

bool ActuatorController::read_status(const std::string &device_id) {
  auto *dev = this->registry_.get(device_id);
  if (dev == nullptr || !*this->initialized_)
    return false;
  if (!detail::known_device_supports_status_requests(*dev)) {
    detail::log_rejected_operation(device_id, *dev, "status request", "status-capable actuator");
    return false;
  }
  // Consumed by every ordinary status read, so a catch-up mark never outlives the read it was meant
  // for. It shapes only a cover's one-off read: a device the follow-up window tracks keeps the ladder's
  // plan (cover_poll_attempts_()). A heater's poll leaves it, as its try band ignores it; the tracking
  // window that poll opens or clears drops it.
  const bool state_unknown = this->poll_policy_.take_state_unknown(device_id);

  IoFrame request;
  // Tilt-capable covers need the extended 0x03200100 status request so the response includes
  // the reliable 16-byte tilt block. Other devices stay on the shorter generic request.
  bool const request_ok = has_feature(dev->features, device_feature::TILT)
                              ? create_get_status_tilt(request, this->node_id_, dev->node_id, dev->low_power)
                              : create_get_status(request, this->node_id_, dev->node_id, dev->low_power);
  if (!request_ok)
    return false;
  const bool scheduler_managed = this->poll_policy_.is_tracking_active(device_id, millis());
  const uint32_t retry_after_fail_ms = scheduler_managed ? STATUS_RETRY_AFTER_FAIL_MS : 0;
  const decisions::AttemptRequest attempts = this->cover_poll_attempts_(device_id, scheduler_managed, state_unknown);
  const CommandAnswer answer =
      this->hub_.exchange_and_update(device_id, request, false, retry_after_fail_ms, attempts, nullptr);
  const bool answered = answer.accepted();
  // The mark is set only for a catch-up read (ADR 0080), whose miss is retried once (ADR 0095).
  if (state_unknown && answered) {
    this->poll_policy_.on_catchup_read_answered(device_id);
  } else if (state_unknown) {
    this->poll_policy_.on_catchup_read_unanswered(device_id, millis(), this->tuning_.remote_activity_catchup_poll_ms);
  }
  return answered;
}

bool ActuatorController::read_name(const std::string &device_id) {
  auto *dev = this->registry_.get(device_id);
  if (dev == nullptr || !*this->initialized_)
    return false;

  IoFrame request;
  if (!create_get_name(request, this->node_id_, dev->node_id, dev->low_power))
    return false;
  return this->hub_.exchange_and_update(device_id, request, false, 0, EXCHANGE_RETRY_COUNT, nullptr).accepted();
}

}  // namespace home_io_control
}  // namespace esphome
