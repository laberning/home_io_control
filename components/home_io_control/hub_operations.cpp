#include "hub_internal.h"

#include "decisions_exchange.h"
#include "decisions_attempts.h"
#include "decisions_status.h"
#include "proto_commands.h"
#include "proto_device_kinds.h"
#include "proto_device_types.h"

#include <cmath>
#include <algorithm>
#include <cinttypes>
#include <cstdio>

/// @file hub_operations.cpp
/// @brief High-level command execution and queued operation dispatch.
/// @ingroup hioc_hub
///
/// This file owns the outbound user-facing operations on the hub:
/// - cover position and tilt commands,
/// - explicit status requests,
/// - light/switch semantic wrappers,
/// - queued dispatch on the main loop.
///
/// Keeping these methods out of hub_core.cpp makes it easier to reason about the
/// difference between lifecycle/polling logic and the explicit actions initiated
/// by Home Assistant entities.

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

/// A cover whose kind has @p named's main parameter, or any cover when @p named is null, as a command that is
/// not a named position goes to every cover.
bool accepts_named_position(const IoDevice &d, const NamedPosition *named) {
  return detail::known_device_matches_entity_class(d, DeviceCapabilityClass::COVER) &&
         (named == nullptr || device_accepts_main_parameter(d.features, named->main_parameter));
}

/// A cover whose kind may take the rain-override open of its remote (device_feature::RAIN_OVERRIDE).
bool accepts_rain_override(const IoDevice &d) {
  return detail::known_device_matches_entity_class(d, DeviceCapabilityClass::COVER) &&
         has_feature(d.features, device_feature::RAIN_OVERRIDE);
}

/// A cover whose kind has the favorite position.
bool accepts_a_favorite_position(const IoDevice &d) {
  const NamedPosition *favorite = find_named_position(CoverCommand::FAVORITE);
  return favorite != nullptr && accepts_named_position(d, favorite);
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

/// @brief The queue-time capability guard for one family of queued operation.
///
/// Every `queue_*` method applies the same early-reject as its execute-time counterpart, for fast
/// user feedback, with a "queued ..." rejection noun. This table is the one place those pairings
/// are recorded, so a deliberate asymmetry is a visible row rather than an accident. The lone
/// `queue_*` method with a guard that is NOT a row here is `queue_device_command`: it returns
/// bool and uses the command name as its rejection noun, so it keeps its guard inline (see there).
/// NOTE the asymmetry `queue_set_device_position` carries a COVER guard that `set_device_position`
/// deliberately does *not* — light/switch/lock all funnel through `set_device_position_`, so an
/// entity-class guard there would break them; at queue time each entity has its own method.
struct QueueGuard {
  bool (*accepts)(const IoDevice &dev);  ///< false → reject this operation for this device.
  const char *rejection_noun;            ///< e.g. "queued cover command".
  const char *expected;                  ///< e.g. "cover entity".
};

constexpr QueueGuard QUEUE_GUARD_COVER{
    [](const IoDevice &d) { return detail::known_device_matches_entity_class(d, DeviceCapabilityClass::COVER); },
    "queued cover command", "cover entity"};
constexpr QueueGuard QUEUE_GUARD_TILT{[](const IoDevice &d) { return detail::known_device_accepts_execute_tilt(d); },
                                      "queued tilt command", "tilt-capable cover"};
constexpr QueueGuard QUEUE_GUARD_POSITION_AND_TILT{
    [](const IoDevice &d) { return detail::known_device_accepts_execute_tilt(d); }, "queued position+tilt command",
    "tilt-capable cover"};
constexpr QueueGuard QUEUE_GUARD_LIGHT{
    [](const IoDevice &d) { return detail::known_device_matches_entity_class(d, DeviceCapabilityClass::LIGHT); },
    "queued light command", "light entity"};
constexpr QueueGuard QUEUE_GUARD_FAN{
    [](const IoDevice &d) { return detail::known_device_matches_entity_class(d, DeviceCapabilityClass::HEATER_LEVEL); },
    "queued fan command", "exterior heating (fan entity)"};
constexpr QueueGuard QUEUE_GUARD_LOCK{
    [](const IoDevice &d) { return detail::known_device_matches_entity_class(d, DeviceCapabilityClass::LOCK); },
    "queued lock command", "lock entity"};
constexpr QueueGuard QUEUE_GUARD_SWITCH{
    [](const IoDevice &d) { return detail::known_device_matches_entity_class(d, DeviceCapabilityClass::SWITCH); },
    "queued switch command", "switch entity"};
constexpr QueueGuard QUEUE_GUARD_STATUS{
    [](const IoDevice &d) { return detail::known_device_supports_status_requests(d); }, "queued status request",
    "status-capable actuator"};

/// @brief Apply one QueueGuard. Returns true (and logs) when the operation must be rejected.
///
/// Matches the historical guard exactly: an unregistered/unknown device (dev == nullptr) is *not*
/// rejected here — it passes through so discovery and imported devices keep working.
bool queue_guard_rejects(IOHomeControlComponent *hub, const std::string &device_id, const QueueGuard &guard) {
  const IoDevice *dev = hub->get_device(device_id);
  if (dev != nullptr && !guard.accepts(*dev)) {
    detail::log_rejected_operation(device_id, *dev, guard.rejection_noun, guard.expected);
    return true;
  }
  return false;
}

}  // namespace

void IOHomeControlComponent::arm_execute_confirmation_poll_(const std::string &device_id, bool for_stop) {
  uint32_t const existing = this->poll_policy_.get_next_update(device_id);
  uint32_t const delay_ms = settle_delay_ms(this->poll_policy_.get_interval(device_id), 0, for_stop);
  this->begin_status_poll_tracking_(device_id, delay_ms);
  if (existing != 0 && existing < millis() + delay_ms)
    this->poll_policy_.set_next_update(device_id, existing);
  if (for_stop)
    this->note_stop_reached_(device_id);
}

// A device event report (decisions::is_device_event_report(): a 0x70, or a 0x71 carrying a
// subscribed event) from the very device we asked can arrive while we listen for the reply, and
// classify_exchange_first_response() accepts any endpoint-matching frame as that reply. It answers
// none of our requests, so it is recorded and never applied. The device is awake and transmitting,
// so the request is asked once more rather than counted as a timeout (which would start the poll
// backoff for a device that did answer, just with something else). An EXECUTE that is not safe to
// repeat is not sent again: it ends as unanswered, like any lost exchange. The one event report that
// does answer the request is a subscription's answer (decisions::is_subscription_answer()): it is the
// reading the sensor polls ask for, so it is returned as the reply.
ExchangeOutcome IOHomeControlComponent::exchange_past_device_event_(const IoFrame &request, IoFrame &response,
                                                                    const decisions::AttemptRequest &attempts) {
  ExchangeOutcome outcome = this->send_and_receive_(request, response, FREQ_CH2, attempts);
  if (outcome != ExchangeOutcome::SUCCESS_WITH_RESPONSE || !decisions::is_device_event_report(response) ||
      decisions::is_subscription_answer(request, response))
    return outcome;
  this->record_device_event_(response);
  if (request.cmd == CMD_EXECUTE && !decisions::is_repeatable_execute(request))
    return ExchangeOutcome::FAILED;
  outcome = this->send_and_receive_(request, response, FREQ_CH2, attempts);
  if (outcome != ExchangeOutcome::SUCCESS_WITH_RESPONSE || !decisions::is_device_event_report(response) ||
      decisions::is_subscription_answer(request, response))
    return outcome;
  this->record_device_event_(response);
  return ExchangeOutcome::FAILED;
}

// Run an authenticated request on the standard command channel and do the per-outcome bookkeeping
// every caller shares; what the reply means is left to the caller.
IOHomeControlComponent::RequestResult IOHomeControlComponent::exchange_and_record_(const std::string &device_id,
                                                                                   const IoFrame &request,
                                                                                   IoFrame &response,
                                                                                   const RequestOptions &options) {
  const bool warn_on_no_response = options.warn_on_no_response;
  const uint32_t retry_after_fail_ms = options.retry_after_fail_ms;
  const ExchangeOutcome outcome = this->exchange_past_device_event_(request, response, options.attempts);
  // The one place that knows of a refused exchange (send_and_receive_() made it and logged the fault): nothing was
  // sent, so nothing is recorded here, no exchange failure or link health is charged to the device and no backoff is
  // scheduled here. Every caller sees an exchange that got no reply and handles it as one, with its own retry or
  // backoff.
  if (outcome == ExchangeOutcome::REFUSED)
    return RequestResult::FAILED;
  // An unconfirmed acceptance means the device authenticated the request but never closed the
  // exchange. Whether that counts as success depends entirely on what the request was *for*:
  //   - a command (CMD_EXECUTE) is treated as done. The device has it, and most devices that end
  //     this way report the result in their own status update a few seconds later. It is not proof
  //     the command was carried out, though, so the engine has already sent it once more where the
  //     silence may be an anomaly (decisions::retry_after_unconfirmed_accept_is_safe()), and the
  //     confirmation poll corrects the state if the device did not act;
  //   - a status poll or a name read exists to obtain a payload. Getting none means the question
  //     went unanswered, so it stays a failure and takes the auth-shaped poll backoff: a quick
  //     retry the first time, a long one when it repeats (StatusPollPolicy::retry_delay_ms()); a
  //     poll of a moving device skips its first misses at the normal cadence first.
  const bool unconfirmed_counts_as_success = request.cmd == CMD_EXECUTE;

  // Recorded once, here, for every outcome — deliberately above the split below, because the rule
  // is about the outcome and not about how this request chooses to classify it. The two branches
  // disagree on whether an unconfirmed acceptance is a failure; they must not disagree on whether it
  // happened. The unconfirmed count is the only record of the CMD_EXECUTE case, which reports
  // success, and it is what separates "the device never heard us" from "it heard us and the reply
  // was lost" in the branch that does count as a failure.
  if (IoDevice *dev = this->registry_.get(device_id); dev != nullptr)
    detail::record_exchange_outcome(*dev, request.cmd, outcome, this->exchange_engine_.get_debug().execute_resent);

  if (outcome == ExchangeOutcome::FAILED ||
      (outcome == ExchangeOutcome::SUCCESS_UNCONFIRMED && !unconfirmed_counts_as_success)) {
    const auto &dbg = this->exchange_engine_.get_debug();
    if (IoDevice *dev = this->registry_.get(device_id); dev != nullptr) {
      detail::record_exchange_timeout(*dev, dbg.tries);
      // A 0x3C challenge seen during the exchange is itself a frame from this device: the exchange
      // still failed (our challenge-response or the device's final reply was lost), but the device
      // demonstrably transmitted. Stamp link health the same way the explicit-refusal branch does,
      // or a device that challenges every attempt yet never closes the exchange ages exactly like
      // a powered-off one.
      if (dbg.saw_challenge)
        detail::update_link_health(*dev, this->radio_);
      this->notify_device_update_(device_id);
    }
    if (retry_after_fail_ms != 0) {
      // A single-try poll of a device the hub believes is travelling lost one frame: it keeps the
      // normal cadence before the backoff ladder starts (MOVING_POLL_MISSES_SKIPPED). A device that
      // reported STOPPED off its target and awaits the confirming poll is at rest, not travelling,
      // and a poll that already had several tries keeps the ladder.
      const IoDevice *dev = this->registry_.get(device_id);
      const bool device_moving = request.cmd == CMD_PRIVATE && options.attempts.is_progress_look() && dev != nullptr &&
                                 !effective_is_stopped(*dev) && !detail::is_settling(*dev) &&
                                 !device_has_no_motion(dev->type, dev->subtype);
      this->schedule_background_poll_backoff_(device_id, dbg.saw_challenge, device_moving);
    }
    this->log_exchange_debug_(device_id.c_str());
    if (warn_on_no_response) {
      ESP_LOGW(detail::TAG, "Command 0x%02X failed for device %s: no valid response (stage=%s tries=%u)", request.cmd,
               device_id.c_str(), dbg.stage, dbg.tries);
    }
    return outcome == ExchangeOutcome::SUCCESS_UNCONFIRMED ? RequestResult::ACCEPTED_NO_PAYLOAD : RequestResult::FAILED;
  }

  if (outcome == ExchangeOutcome::SUCCESS_UNCONFIRMED) {
    // The device challenged the request, so it received it; whether it also received our challenge
    // answer — and therefore acted — is not observable from here (see the WAIT_FINAL_RESPONSE
    // branch in ExchangeEngine::send_and_receive()). There is no frame to parse, and inventing a
    // position from a request we only know was *challenged* would be worse than leaving the last
    // known state alone — the device's own asynchronous status update supplies the real one, and
    // that path authenticates now. Clear the failure streaks: this was not a failure.
    //
    // Log the snapshot anyway. This branch is the one exchange ending that prints nothing at all
    // otherwise, so a device that routinely stops replying here leaves no trace to diagnose, and
    // its final_rx_* fields (did the radio receive anything during the final wait?) are what
    // separates a lost answer from a lost reply. Its cap_* fields describe the device's challenge,
    // not that wait.
    this->log_exchange_unconfirmed_debug_(device_id.c_str());
    if (retry_after_fail_ms != 0)
      this->poll_policy_.clear_failure_streaks(device_id);
    if (IoDevice *dev = this->registry_.get(device_id); dev != nullptr) {
      detail::update_link_health(*dev, this->radio_);
      this->notify_device_update_(device_id);
    }
    return RequestResult::UNCONFIRMED;
  }

  if (response.cmd == CMD_ERROR_RESP) {
    this->handle_error_response_(device_id, request, response, retry_after_fail_ms, options.error_reply_is_answer);
    return RequestResult::ERROR_REPLY;
  }

  if (retry_after_fail_ms != 0)
    this->poll_policy_.clear_failure_streaks(device_id);
  return RequestResult::REPLY;
}

// Execute an authenticated request and, on a reply, feed it back through the normal inbound status
// parser so all state normalization stays in one place.
CommandAnswer IOHomeControlComponent::exchange_and_update_(const std::string &device_id, const IoFrame &request,
                                                           bool warn_on_no_response, uint32_t retry_after_fail_ms,
                                                           const decisions::AttemptRequest &attempts,
                                                           IoFrame *reply_out) {
  IoFrame response;
  switch (
      this->exchange_and_record_(device_id, request, response, {warn_on_no_response, retry_after_fail_ms, attempts})) {
    case RequestResult::FAILED:
    case RequestResult::ACCEPTED_NO_PAYLOAD:
      return {};
    case RequestResult::ERROR_REPLY:
      return {CommandAnswer::Kind::REFUSED, response.data_len > 0 ? response.data[0] : uint8_t{0}};
    case RequestResult::UNCONFIRMED:
      return {CommandAnswer::Kind::UNCONFIRMED};
    case RequestResult::REPLY:
      break;
  }

  // The immediate reply to our own CMD_EXECUTE (position/tilt/stop/favorite/vent) is not
  // trustworthy for target/current position on at least some devices — see
  // update_device_status_()'s trust_position doc comment. Every other request we send
  // (status poll, get name, ...) keeps trusting its reply as before.
  this->update_device_status_(response, request.cmd != CMD_EXECUTE);
  if (response.data_len > 0) {
    if (IoDevice *dev = this->registry_.get(device_id); dev != nullptr) {
      if (request.cmd == CMD_EXECUTE) {
        detail::log_execute_result_code(*dev, device_id, request, response.data[0]);
      } else if (request.cmd == CMD_PRIVATE && response.cmd == CMD_PRIVATE_RESP) {
        detail::log_status_read_result_code(*dev, device_id, response.data[0]);
      }
    }
  }
  if (reply_out != nullptr)
    *reply_out = response;
  // The state above is applied whatever the code; only the command's end differs for a device that kept to its limit.
  if (request.cmd == CMD_EXECUTE && response.data_len > 0) {
    if (const uint8_t limit_result = decisions::execute_reply_limit_result(response.data[0]); limit_result != 0)
      return {CommandAnswer::Kind::LIMITED, limit_result};
  }
  return {CommandAnswer::Kind::TAKEN};
}

bool IOHomeControlComponent::execute_request_and_update_(const std::string &device_id, const IoFrame &request,
                                                         bool warn_on_no_response, uint32_t retry_after_fail_ms,
                                                         const decisions::AttemptRequest &attempts) {
  return this->exchange_and_update_(device_id, request, warn_on_no_response, retry_after_fail_ms, attempts).accepted();
}

bool IOHomeControlComponent::handle_error_response_(const std::string &device_id, const IoFrame &request,
                                                    const IoFrame &response, uint32_t retry_after_fail_ms,
                                                    bool caller_reads_reply) {
  // A caller that reads the error reply as its answer records nothing of it: the device is no worse for it.
  if (caller_reads_reply)
    return false;
  IoDevice *dev = this->registry_.get(device_id);
  // An explicit refusal is still a reply from the device, but no caller feeds it to
  // update_device_status_(), so stamp link health here to keep update_link_health()'s "every frame
  // from a registered device" contract.
  if (dev != nullptr)
    detail::update_link_health(*dev, this->radio_);
  if (response.data_len == 0) {
    detail::log_frame_issue(this, this->node_id_, "rx", "unsupported_payload", response, frame_length(response));
  } else if (dev != nullptr) {
    detail::record_command_result(*dev, device_id, response.data[0], request.cmd, true);
  } else {
    detail::log_command_result(device_id, response.data[0], request.cmd, true);
  }
  if (dev != nullptr)
    this->notify_device_update_(device_id);
  if (retry_after_fail_ms != 0)
    this->schedule_background_poll_backoff_(device_id, this->exchange_engine_.get_debug().saw_challenge);
  return false;
}

CommandAnswer IOHomeControlComponent::run_execute_operation_(
    const std::string &device_id, const ExecuteRequestSpec &spec, const std::function<bool(const IoDevice &)> &accepts,
    const char *rejection_profile, const std::function<bool(IoFrame &, const IoDevice &)> &build) {
  // Every answer that is not accepted() means this command will not happen: one the hub did not send
  // (CommandAnswer::Kind::NOT_STARTED: an unregistered or not-yet-initialized device, a profile guard rejection or a
  // builder failure), or an exchange that ended with no valid response or an explicit
  // CMD_ERROR_RESP. In all of them the prediction the entity applied at
  // control() time must be withdrawn, or the Home Assistant cover animates a movement that is not
  // occurring — indefinitely, since only a frame from the device can settle it.
  const CommandAnswer answer = this->try_execute_operation_(device_id, spec, accepts, rejection_profile, build);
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

CommandAnswer IOHomeControlComponent::try_execute_operation_(
    const std::string &device_id, const ExecuteRequestSpec &spec, const std::function<bool(const IoDevice &)> &accepts,
    const char *rejection_profile, const std::function<bool(IoFrame &, const IoDevice &)> &build, IoFrame *reply_out) {
  auto *dev = this->get_device(device_id);
  if (dev == nullptr || !this->initialized_)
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
  this->begin_status_poll_tracking_(device_id, this->poll_policy_.get_interval(device_id));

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
  const CommandAnswer answer = this->exchange_and_update_(device_id, request, true, 0, attempts, reply_out);
  if (!answer.accepted()) {
    this->schedule_background_poll_backoff_(device_id, this->exchange_engine_.get_debug().saw_challenge);
    return answer;
  }
  this->arm_execute_confirmation_poll_(device_id, spec.settle_as_stop);
  return answer;
}

bool IOHomeControlComponent::set_device_position_(const std::string &device_id, uint8_t position) {
  const auto *dev = this->get_device(device_id);
  if (dev == nullptr)
    return false;
  // action and rejection profile depend on this device's class and the requested value, so
  // resolve them here where dev is in scope; run_execute_operation_() re-checks dev/initialized_.
  const CommandAnswer answer = this->run_execute_operation_(
      device_id, {position_command_action(*dev, position), position == POS_STOP},
      [position](const IoDevice &d) { return detail::known_device_accepts_execute_position(d, position); },
      position_rejection_profile(*dev, position),
      [this, position](IoFrame &request, const IoDevice &d) {
        if (!sends_speed_block(d))
          return create_execute_main_parameter(request, this->node_id_, d.node_id, d.low_power, position);
        return create_execute_position(request, this->node_id_, d.node_id, d.low_power, position,
                                       d.travel_speed == TravelSpeed::SILENT);
      });
  return answer.accepted();
}

CommandAnswer IOHomeControlComponent::execute_device_command_(const std::string &device_id, CoverCommand cmd) {
  if (cmd == CoverCommand::RAIN_OVERRIDE_OPEN)
    return this->open_in_rain_(device_id);
  // A named position (favourite, ventilation) goes out only to a device whose features include its
  // bit; a motor without it would answer PARAMETER_UNKNOWN (issue #163), so the command is refused
  // here, through the same rejection and rollback path as a position.
  const NamedPosition *named = find_named_position(cmd);
  char expected[EXECUTE_ACTION_BUF_SIZE] = "cover entity";
  if (named != nullptr)
    snprintf(expected, sizeof(expected), "cover with %s position", named->name);
  const CommandAnswer answer = this->run_execute_operation_(
      device_id, {cover_command_name(cmd), cmd == CoverCommand::STOP},
      [named](const IoDevice &d) { return accepts_named_position(d, named); }, expected,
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
        const uint8_t open_position = d.inverted ? FORCE_OPEN_WIRE_POSITION_INVERTED : FORCE_OPEN_WIRE_POSITION;
        return sends_speed_block(d)
                   ? create_force_open(request, this->node_id_, d.node_id, d.low_power, open_position)
                   : create_execute_main_parameter(request, this->node_id_, d.node_id, d.low_power, open_position,
                                                   /*force_open_priority=*/true);
      });
  return answer;
}

CommandAnswer IOHomeControlComponent::open_in_rain_(const std::string &device_id) {
  static constexpr const char *REQUIRED = "window with rain override";
  // The first frame allows an opening and moves nothing, so it takes no moving evidence; try_execute_operation_()
  // refuses a device without the capability before anything is sent.
  const CommandAnswer allowed = this->try_execute_operation_(
      device_id, {"rain override: allow opening", false}, accepts_rain_override, REQUIRED,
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
  // The remote's own form: the plain 6-byte position EXECUTE, whatever travel speed the cover is set to.
  const CommandAnswer opened = this->run_execute_operation_(
      device_id, {"rain override: open", false}, accepts_rain_override, REQUIRED,
      [this](IoFrame &request, const IoDevice &d) {
        return create_execute_main_parameter(request, this->node_id_, d.node_id, d.low_power,
                                             RAIN_OVERRIDE_OPEN_POSITION_PERCENT);
      });
  return opened;
}

CommandAnswer IOHomeControlComponent::set_device_position_automatic_(const std::string &device_id, uint8_t position) {
  const IoDevice *target = this->get_device(device_id);
  if (target == nullptr)
    return {CommandAnswer::Kind::NOT_STARTED};
  const CommandAnswer answer = this->run_execute_operation_(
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
  if (const IoDevice *dev = this->get_device(device_id); dev != nullptr) {
    // A read that said free is the latest word on the lock until a move is answered: a refusal for priority right
    // after it is a contradiction, and the device is not asked again (ADR 0156).
    const bool refused_for_priority =
        answer.kind == CommandAnswer::Kind::REFUSED && is_priority_lock_result(answer.result_code);
    if (answer.replied() || refused_for_priority) {
      const bool read_said_free = this->automation_lock_read_said_free_.erase(device_id) > 0;
      if (read_said_free && refused_for_priority) {
        ESP_LOGW(detail::TAG,
                 "Device %s refused an automatic move for its priority although its lock read said free; not reading "
                 "its lock again until restart",
                 device_id.c_str());
        this->end_automation_lock_reads_(device_id);
      }
    }
    this->set_automation_lock_(device_id, decisions::automation_lock_after(dev->automation_lock, answer));
  }
  return answer;
}

void IOHomeControlComponent::set_automation_lock_(const std::string &device_id, AutomationLock lock) {
  IoDevice *dev = this->registry_.get(device_id);
  if (dev == nullptr || dev->automation_lock == lock)
    return;
  ESP_LOGI(detail::TAG, "Device %s: automation lock %s", device_id.c_str(),
           lock == AutomationLock::LOCKED ? "on" : "off");
  dev->automation_lock = lock;
  this->automation_lock_read_said_free_.erase(device_id);
  this->follow_automation_lock_schedule_(device_id, lock);
  this->notify_device_update_(device_id);
}

void IOHomeControlComponent::queue_automation_lock_read_(const std::string &device_id) {
  if (this->get_device(device_id) != nullptr)
    this->op_queue_.enqueue_request_priority_lock(device_id);
}

void IOHomeControlComponent::read_priority_lock_(const std::string &device_id) {
  IoDevice *dev = this->registry_.get(device_id);
  if (dev == nullptr || !dev->automation_lock_read || !this->initialized_ ||
      this->automation_lock_reads_ended_.contains(device_id))
    return;
  // A moving cover is left alone like every periodic poll; asking again soon is cheaper than a whole interval. Not an
  // unanswered read.
  if (!effective_is_stopped(*dev)) {
    ESP_LOGD(detail::TAG, "Device %s: lock read deferred, device is moving", device_id.c_str());
    this->automation_lock_read_policy_.defer(device_id, PERIODIC_POLL_MOVING_RETRY_MS, millis());
    return;
  }
  IoFrame request;
  if (!create_priority_level_request(request, this->node_id_, dev->node_id, dev->low_power, ACEI_LEVEL_AUTO_DEFAULT))
    return;
  IoFrame response;
  const RequestResult result = this->exchange_and_record_(
      device_id, request, response, {false, 0, PERIODIC_POLL_MAX_TRIES, /*error_reply_is_answer=*/true});
  dev = this->registry_.get(device_id);
  if (dev == nullptr)
    return;
  const bool replied = result == RequestResult::REPLY || result == RequestResult::ERROR_REPLY;
  if (replied) {
    // The device transmitted, whatever it said: stamp link health the way the status path does.
    detail::update_link_health(*dev, this->radio_);
    this->automation_lock_read_policy_.on_poll_succeeded(device_id);
    this->automation_lock_read_answered_.insert(device_id);
    this->notify_device_update_(device_id);
  }
  this->apply_priority_lock_answer_(device_id, decisions::priority_lock_answer(replied ? &response : nullptr));
}

void IOHomeControlComponent::apply_priority_lock_answer_(const std::string &device_id,
                                                         decisions::PriorityLockAnswer answer) {
  const IoDevice *dev = this->get_device(device_id);
  if (dev == nullptr)
    return;
  PeriodicPollPolicy &schedule = this->automation_lock_read_policy_;
  switch (answer) {
    case decisions::PriorityLockAnswer::LOCKED:
    case decisions::PriorityLockAnswer::FREE:
      this->set_automation_lock_(device_id, decisions::automation_lock_after(dev->automation_lock, answer));
      if (answer == decisions::PriorityLockAnswer::FREE) {
        // After set_automation_lock_(), which forgets the mark on a change of the lock; a lock that was free already
        // changes nothing there.
        this->automation_lock_read_said_free_.insert(device_id);
        schedule.stop(device_id);
      }
      break;
    case decisions::PriorityLockAnswer::UNSUPPORTED:
      ESP_LOGW(detail::TAG,
               "Device %s does not answer the lock read; not asking again until restart. Its Automation Locked sensor "
               "follows refused moves and heard A/M switch flips only",
               device_id.c_str());
      this->end_automation_lock_reads_(device_id);
      break;
    case decisions::PriorityLockAnswer::OTHER:
      // An answer that says nothing about the lock: the state stays, and asking again soon would not change it. Only a
      // locked cover stays on the hourly read; any other is asked again when its lock turns on.
      if (dev->automation_lock != AutomationLock::LOCKED)
        schedule.stop(device_id);
      break;
    case decisions::PriorityLockAnswer::NONE:
      schedule.on_poll_unanswered(device_id, millis());
      if (schedule.retry_armed(device_id)) {
        ESP_LOGD(detail::TAG, "Device %s: lock read unanswered, asking again in %" PRIu32 " s", device_id.c_str(),
                 PERIODIC_POLL_MISS_RETRY_MS / 1000);
      } else if (!this->automation_lock_read_answered_.contains(device_id) &&
                 schedule.get_failures(device_id) >= PERIODIC_POLL_FAILURES_BEFORE_UNKNOWN) {
        // A cover that never answered is no use to ask hourly; one that did stays on the schedule while it is locked.
        ESP_LOGI(detail::TAG, "Device %s never answered the lock read; not asking again until restart",
                 device_id.c_str());
        this->end_automation_lock_reads_(device_id);
      }
      break;
  }
}

namespace {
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

CommandAnswer IOHomeControlComponent::write_favorite_position_(
    const std::string &device_id, const char *action,
    const std::function<bool(IoFrame &request, const IoDevice &device)> &build_write) {
  // Not run_execute_operation_(): its rollback and moving evidence only apply to a movement.
  IoFrame reply;
  const CommandAnswer answer = this->try_execute_operation_(device_id, {action, false}, accepts_a_favorite_position,
                                                            "cover with FAVORITE position", build_write, &reply);
  const IoDevice *dev = this->get_device(device_id);
  if (answer.replied() && dev != nullptr)
    log_favorite_position_acknowledgement(device_id, reply, detail::CoverScale{.inverted = dev->inverted});
  return answer;
}

CommandAnswer IOHomeControlComponent::set_favorite_position_(const std::string &device_id, uint8_t position) {
  char action[EXECUTE_ACTION_BUF_SIZE];
  snprintf(action, sizeof(action), "store favorite position=%u%%", position);
  return this->write_favorite_position_(device_id, action, [this, position](IoFrame &request, const IoDevice &d) {
    return create_set_stored_position(request, this->node_id_, d.node_id, d.low_power, position);
  });
}

CommandAnswer IOHomeControlComponent::clear_favorite_position_(const std::string &device_id) {
  return this->write_favorite_position_(
      device_id, "clear favorite position", [this](IoFrame &request, const IoDevice &d) {
        return create_clear_stored_position(request, this->node_id_, d.node_id, d.low_power);
      });
}

bool IOHomeControlComponent::set_device_tilt_(const std::string &device_id, uint8_t tilt_percent) {
  char action[EXECUTE_ACTION_BUF_SIZE];
  snprintf(action, sizeof(action), "tilt=%u%%", tilt_percent);
  const CommandAnswer answer = this->run_execute_operation_(
      device_id, {action, false}, [](const IoDevice &d) { return detail::known_device_accepts_execute_tilt(d); },
      "tilt-capable cover",
      [this, tilt_percent](IoFrame &request, const IoDevice &d) {
        return create_execute_tilt(request, this->node_id_, d.node_id, d.low_power, tilt_percent);
      });
  return answer.accepted();
}

bool IOHomeControlComponent::set_device_position_and_tilt_(const std::string &device_id, uint8_t position,
                                                           uint8_t tilt_percent) {
  char action[EXECUTE_ACTION_BUF_SIZE];
  snprintf(action, sizeof(action), "position=%u%% tilt=%u%%", position, tilt_percent);
  const CommandAnswer answer = this->run_execute_operation_(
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
decisions::AttemptRequest IOHomeControlComponent::cover_poll_attempts_(const std::string &device_id,
                                                                       bool scheduler_managed, bool state_unknown) {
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

bool IOHomeControlComponent::request_device_status_(const std::string &device_id) {
  auto *dev = this->get_device(device_id);
  if (dev == nullptr || !detail::device_reads_status(*dev))
    return false;

  // A heater is polled on its own cadence, which continues even when this poll can not run (the hub
  // is not initialised yet): the controller owns that, the hub only hands the poll over.
  if (HeaterController::polls(*dev))
    return this->heater_controller_.poll(device_id);

  if (!this->initialized_)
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
  const CommandAnswer answer = this->exchange_and_update_(device_id, request, false, retry_after_fail_ms, attempts);
  const bool answered = answer.accepted();
  // The mark is set only for a catch-up read (ADR 0080), whose miss is retried once (ADR 0095).
  if (state_unknown && answered) {
    this->poll_policy_.on_catchup_read_answered(device_id);
  } else if (state_unknown) {
    this->poll_policy_.on_catchup_read_unanswered(device_id, millis(), this->tuning_.remote_activity_catchup_poll_ms);
  }
  return answered;
}

namespace {

/// Count one periodic poll that brought no reading. A poll the device left unanswered is asked
/// again after PERIODIC_POLL_MISS_RETRY_MS first and counts only if the retry is unanswered too;
/// any other miss (an error reply, an answer of another shape) counts at once.
/// @param key The poll policy's key of the poll; @p device_id is only for the log line.
/// @return True while the last reading is no longer usable.
bool count_poll_miss(PeriodicPollPolicy &policy, const std::string &key, const std::string &device_id, bool unanswered,
                     const char *label) {
  if (!unanswered)
    return policy.on_poll_failed(key);
  const bool unusable = policy.on_poll_unanswered(key, millis());
  if (policy.retry_armed(key)) {
    ESP_LOGD(detail::TAG, "Device %s: %s poll unanswered, asking again in %" PRIu32 " s", device_id.c_str(), label,
             PERIODIC_POLL_MISS_RETRY_MS / 1000);
  }
  return unusable;
}

/// @brief Do two readings hold the same value? Two NaNs do: a device that answered it has none, twice.
bool same_reading_value(const std::optional<float> &a, const std::optional<float> &b) {
  if (a && b && std::isnan(*a) && std::isnan(*b))
    return true;
  return a == b;
}

}  // namespace

// === Scheduled readings ===

namespace {

/// @brief How a reading answered by one frame (an event, a limitation) is asked for and decoded.
///
/// One entry per source kind; request_frame_reading_() and apply_periodic_reading_() hold the rules every scheduled
/// reading shares (wait while the device moves, stamp link health, count misses), and an entry holds only what the
/// kind differs in. A value is a number, `std::nullopt` standing for "no usable reading".
struct FrameReadingKind {
  const char *capture_tag;  ///< Tag of the captured reply frame in the component capture log.
  /// Build the request for @p dev and the reading @p row.
  bool (*build)(IoFrame &request, const uint8_t *own, const IoDevice &dev, const DeviceReadingRow &row);
  /// Decode an answered poll; @p detail_text receives text for the state-change log line.
  std::optional<float> (*decode)(const std::string &device_id, const IoFrame &response, const DeviceReadingRow &row,
                                 std::string &detail_text);
  /// Whether an answer of another shape than the decoder reads is warned about once (else it is a quiet miss; the
  /// decoder logs it).
  bool warn_undecoded;
  /// Warn that the device answered the request with an error.
  void (*warn_refused)(const std::string &device_id, const DeviceReadingRow &row);
};

/// The sun and battery readings: a subscription to the event, whose answer carries the event's current value (ADR
/// 0064). Every poll sends it again; the device stores it each time, which the RS100 Solar io has accepted repeatedly
/// (issue #156).
const FrameReadingKind EVENT_READING_KIND = {
    .capture_tag = "event_reading_rx",
    .build =
        [](IoFrame &request, const uint8_t *own, const IoDevice &dev, const DeviceReadingRow &row) {
          return create_subscribe_event(request, own, dev.node_id, std::get<EventSource>(row.source).event,
                                        dev.low_power);
        },
    .decode = [](const std::string &, const IoFrame &response, const DeviceReadingRow &row,
                 std::string &) { return decode_event_reading(std::get<EventSource>(row.source), response); },
    .warn_undecoded = true,
    .warn_refused =
        [](const std::string &device_id, const DeviceReadingRow &row) {
          ESP_LOGW(detail::TAG, "Device %s refuses the %s subscription; its %s stays unknown", device_id.c_str(),
                   row.name, row.name);
        },
};

/// The rain reading: a read of the device's limitation, whose reply says whether the limit is rain-sized.
const FrameReadingKind LIMITATION_READING_KIND = {
    .capture_tag = "limitation_rx",
    .build =
        [](IoFrame &request, const uint8_t *own, const IoDevice &dev, const DeviceReadingRow &row) {
          return create_limitation_status_read(request, own, dev.node_id, std::get<LimitationSource>(row.source).type,
                                               dev.low_power);
        },
    .decode = [](const std::string &device_id, const IoFrame &response, const DeviceReadingRow &,
                 std::string &detail_text) -> std::optional<float> {
      LimitationStatus status;
      if (response.cmd != CMD_LIMITATION_STATUS_RESP || !decode_limitation_status(response, status)) {
        ESP_LOGD(detail::TAG, "Device %s: unexpected reply 0x%02X to the limitation read", device_id.c_str(),
                 response.cmd);
        return std::nullopt;
      }
      ESP_LOGD(detail::TAG, "Device %s: %s", device_id.c_str(), detail::describe_limitation_reply(response).c_str());
      detail_text = " (minimum limit " + detail::format_limitation_value(status.value_raw) + ")";
      const uint8_t code = result_code_of(status.status_byte);
      if (code != 0) {
        ESP_LOGD(detail::TAG, "Device %s: limitation read answered with result code %u %s; no rain value",
                 device_id.c_str(), code, result_code_name(code));
      }
      const std::optional<bool> rain = decisions::rain_from_limitation_reply(status);
      return rain.has_value() ? std::optional<float>(*rain ? 1.0F : 0.0F) : std::nullopt;
    },
    .warn_undecoded = false,
    .warn_refused =
        [](const std::string &device_id, const DeviceReadingRow &) {
          ESP_LOGW(detail::TAG, "Device %s answers the limitation read with an error; its rain stays unknown",
                   device_id.c_str());
        },
};

/// The kind of a reading that one frame answers.
/// @return Its entry, or nullptr for a reading with another source.
const FrameReadingKind *frame_reading_kind(const DeviceReadingRow &row) {
  if (std::holds_alternative<EventSource>(row.source))
    return &EVENT_READING_KIND;
  if (std::holds_alternative<LimitationSource>(row.source))
    return &LIMITATION_READING_KIND;
  return nullptr;
}

/// Room for a reading's value printed with %g.
constexpr size_t READING_TEXT_SIZE = 24;

/// A reading's value as the state-change log line prints it: the number as stored, or "unknown".
std::string format_reading_value(const std::optional<float> &value) {
  char text[READING_TEXT_SIZE];
  snprintf(text, sizeof(text), "%g", static_cast<double>(value.value_or(NAN)));
  return value.has_value() ? std::string(text) : std::string("unknown");
}

}  // namespace

bool IOHomeControlComponent::request_frame_reading_(const std::string &device_id, const DeviceReadingRow &row) {
  const FrameReadingKind *kind = frame_reading_kind(row);
  IoDevice *dev = this->registry_.get(device_id);
  if (kind == nullptr || dev == nullptr)
    return false;
  PeriodicPollPolicy &policy = this->device_reading_poll_policy_;
  const std::string key = device_reading_key(device_id, row.reading);

  IoFrame request;
  if (!kind->build(request, this->node_id_, *dev, row))
    return false;

  // retry_after_fail_ms = 0 keeps the status-poll backoff ladder out of the way; a miss is counted
  // by this poll's own schedule instead.
  IoFrame response;
  const RequestResult result =
      this->exchange_and_record_(device_id, request, response, {false, 0, PERIODIC_POLL_MAX_TRIES});

  // A reply consumed inside the blocking exchange never reaches the normal receive path.
  dev = this->registry_.get(device_id);
  if (dev == nullptr)
    return false;
  std::optional<float> value;
  std::string detail_text;
  if (result == RequestResult::REPLY) {
    // The device transmitted, whatever it said: stamp link health the way the status path does.
    detail::update_link_health(*dev, this->radio_);
    uint8_t raw[FRAME_MAX_SIZE] = {0};
    const uint8_t raw_len = serialize(response, raw, sizeof(raw));
    detail::log_component_capture(this->radio_, kind->capture_tag, raw, raw_len, &response);
    value = kind->decode(device_id, response, row, detail_text);
    if (!value.has_value() && kind->warn_undecoded && policy.first_error_reply(key)) {
      char hex[FRAME_LOG_HEX_BUFFER_SIZE];
      bytes_to_hex(response.data, response.data_len, hex, sizeof(hex));
      ESP_LOGW(detail::TAG,
               "Device %s answers the %s poll with cmd=0x%02X payload=%s, a shape not decoded; its %s "
               "stays unknown",
               device_id.c_str(), row.name, response.cmd, hex, row.name);
    }
  } else if (result == RequestResult::ERROR_REPLY) {
    if (decisions::reading_refusal_ends_poll(response)) {
      this->stop_refused_reading_(device_id, row, detail::reading_poll_interval_key(row));
      return false;
    }
    if (policy.first_error_reply(key))
      kind->warn_refused(device_id, row);
  }

  this->apply_periodic_reading_(device_id, row.reading, value, detail_text,
                                result == RequestResult::FAILED || result == RequestResult::ACCEPTED_NO_PAYLOAD);
  return value.has_value();
}

void IOHomeControlComponent::stop_refused_reading_(const std::string &device_id, const DeviceReadingRow &row,
                                                   const std::string &yaml_key) {
  IoDevice *dev = this->registry_.get(device_id);
  if (dev == nullptr)
    return;
  ESP_LOGW(detail::TAG,
           "Device %s answers the %s request with COMMAND_UNKNOWN; not asking again until restart. Remove %s from "
           "this cover.",
           device_id.c_str(), row.name, yaml_key.c_str());
  mark_reading_absent(*dev, row.reading);  // drops a value held before; request_device_reading_() skips it from now on
  this->device_reading_poll_policy_.stop(device_reading_key(device_id, row.reading));
  this->notify_device_update_(device_id);
}

void IOHomeControlComponent::apply_periodic_reading_(const std::string &device_id, DeviceReading reading,
                                                     const std::optional<float> &value, const std::string &detail_text,
                                                     bool unanswered) {
  IoDevice *dev = this->registry_.get(device_id);
  const DeviceReadingRow *row = find_device_reading(reading);
  if (dev == nullptr || row == nullptr)
    return;
  PeriodicPollPolicy &policy = this->device_reading_poll_policy_;
  const std::string key = device_reading_key(device_id, reading);
  const std::optional<float> before = reading_value(*dev, reading);
  std::optional<float> now = before;
  if (value.has_value()) {
    policy.on_poll_succeeded(key);
    now = value;
  } else if (count_poll_miss(policy, key, device_id, unanswered, row->name) && row->stale == ReadingStale::DROP) {
    now.reset();  // the last reading is too old to keep showing
  }
  if (!same_reading_value(now, before)) {
    ESP_LOGI(detail::TAG, "Device %s: %s %s -> %s%s", device_id.c_str(), row->name,
             format_reading_value(before).c_str(), format_reading_value(now).c_str(), detail_text.c_str());
    if (now.has_value()) {
      store_reading(*dev, reading, *now);
      // A named reading's value the hub does not offer (a boiler zone in a mode the select shows as "other") is logged
      // raw, so a report says which one it was.
      if (row->value_name != nullptr &&
          (!value_is_bounded_integer(*now, UINT8_MAX) || !named_value_is_writable(*row, static_cast<uint8_t>(*now)))) {
        ESP_LOGW(detail::TAG, "Device %s: %s reads %s, a value the hub does not write", device_id.c_str(), row->name,
                 format_reading_value(now).c_str());
      }
    } else {
      clear_reading(*dev, reading);
    }
    // A limitation that changed may have moved the device without a word to the hub (a window that rain closes).
    if (decisions::reading_change_reads_status(reading_change_may_move_device(*row), before, now)) {
      ESP_LOGD(detail::TAG, "Device %s: %s %s -> %s changed the limit: reading its status", device_id.c_str(),
               row->name, format_reading_value(before).c_str(), format_reading_value(now).c_str());
      this->queue_request_device_status(device_id);
    }
  } else if (value.has_value() && reading_logs_unchanged(*row)) {
    ESP_LOGD(detail::TAG, "Device %s: %s %s (unchanged)", device_id.c_str(), row->name,
             format_reading_value(value).c_str());
  }
  // Notify on every outcome: link health moved too, so the link sensors need the update.
  this->notify_device_update_(device_id);
}

// A data-object reading is not one exchange: the transfer reader walks the object's open, blocks and close between
// loop passes, so the poll only starts the read and the answer arrives through apply_device_reading_answer_(). An
// event or limitation reading is one exchange, and its answer is applied at once.
bool IOHomeControlComponent::request_device_reading_(const std::string &device_id, DeviceReading reading) {
  const IoDevice *dev = this->registry_.get(device_id);
  const DeviceReadingRow *row = find_device_reading(reading);
  if (dev == nullptr || row == nullptr || !reading_is_scheduled(*row) || !this->initialized_ ||
      reading_absent(*dev, reading) || !device_can_have_reading(*dev, *row))
    return false;
  // A moving device is left alone (the same caution the diagnostic probe applies), like every periodic poll; asking
  // again soon is cheaper than a whole interval. Not a failure and not a reading.
  if (!effective_is_stopped(*dev)) {
    ESP_LOGD(detail::TAG, "Device %s: %s read deferred, device is moving", device_id.c_str(), row->name);
    this->device_reading_poll_policy_.defer(device_reading_key(device_id, reading), PERIODIC_POLL_MOVING_RETRY_MS,
                                            millis());
    return false;
  }
  const auto *source = std::get_if<DataObjectSource>(&row->source);
  if (source == nullptr)
    return this->request_frame_reading_(device_id, *row);
  // One read in flight for each device and reading: while the last one is queued or running (it may wait long for
  // another controller to go quiet), a due reading is skipped for this interval, not queued again (ADR 0108).
  const auto poll =
      std::ranges::find(this->device_reading_polls_, device_reading_key(device_id, reading), &DeviceReadingPoll::key);
  if (poll != this->device_reading_polls_.end()) {
    if (poll->in_flight) {
      ESP_LOGD(detail::TAG, "Device %s: %s read skipped, the last read is still in flight", device_id.c_str(),
               row->name);
      return false;
    }
    // Before read(): the reader may end the read inside the call, and that answer clears the note.
    poll->in_flight = true;
  }
  this->transfer_reader_.read(device_id, data_object_recipe(*source, *dev), source->offset,
                              [this, device_id, reading](TransferOutcome outcome, const std::vector<uint8_t> &data) {
                                this->apply_device_reading_answer_(device_id, reading, outcome, data);
                              });
  return true;
}

void IOHomeControlComponent::apply_device_reading_answer_(const std::string &device_id, DeviceReading reading,
                                                          TransferOutcome outcome, const std::vector<uint8_t> &data) {
  const std::string key = device_reading_key(device_id, reading);
  // Every outcome ends the read, including the ones the reader reports inside read(), and the device may be gone.
  if (const auto poll = std::ranges::find(this->device_reading_polls_, key, &DeviceReadingPoll::key);
      poll != this->device_reading_polls_.end())
    poll->in_flight = false;
  IoDevice *dev = this->registry_.get(device_id);
  const DeviceReadingRow *row = find_device_reading(reading);
  const auto *source = row != nullptr ? std::get_if<DataObjectSource>(&row->source) : nullptr;
  if (dev == nullptr || source == nullptr)
    return;
  switch (outcome) {
    case TransferOutcome::READ:
      if (this->read_back_twice_keys_.erase(key) > 0) {
        char hex[FRAME_LOG_HEX_BUFFER_SIZE];
        bytes_to_hex(data.data(), static_cast<uint8_t>(data.size()), hex, sizeof(hex));
        ESP_LOGD(detail::TAG, "Device %s: %s answered %s after a write, reading it again", device_id.c_str(), row->name,
                 hex);
        if (this->request_device_reading_(device_id, reading))
          break;
      }
      // A device that answers with its no-value pattern has answered, but a reading it does not carry; the last
      // value stays and the poll counts as a miss.
      this->apply_periodic_reading_(device_id, reading, decode_data_object_reading(*source, data), "", false);
      break;
    case TransferOutcome::NO_SUCH_OBJECT:
    case TransferOutcome::REFUSED:
      // The device says it does not have the object (an error reply or status 3), or the hub cannot ask for it: asking
      // again would only hold the device for another controller. Absent until the next boot.
      ESP_LOGW(detail::TAG, "Device %s: no %s to read (%s); it is not read again until the next boot",
               device_id.c_str(), row->name, transfer_outcome_name(outcome));
      mark_reading_absent(*dev, reading);
      this->device_reading_poll_policy_.stop(key);
      this->notify_device_update_(device_id);
      break;
    case TransferOutcome::NO_ANSWER:
      // Silence: asked once more soon before it counts, like the other periodic polls.
      this->apply_periodic_reading_(device_id, reading, std::nullopt, "", true);
      break;
    case TransferOutcome::EMPTY:
    case TransferOutcome::DECLINED:
      // An empty open or a declined one (busy, another transfer open; not status 3) is a missed read, not proof
      // the object is missing: the last value stays and the next interval reads again.
    case TransferOutcome::NO_DATA:
    case TransferOutcome::MALFORMED:
    case TransferOutcome::TOO_LONG:
    case TransferOutcome::INCOMPLETE:
      // The device answered, but not with this reading's bytes; a retry soon would not change it.
      this->apply_periodic_reading_(device_id, reading, std::nullopt, "", false);
      break;
    case TransferOutcome::ABANDONED:
      // Another controller needed the device: not the device's failure, so nothing is counted; try again soon.
      this->device_reading_poll_policy_.defer(key, PERIODIC_POLL_MISS_RETRY_MS, millis());
      break;
  }
}

bool IOHomeControlComponent::request_device_name_(const std::string &device_id) {
  auto *dev = this->get_device(device_id);
  if (dev == nullptr || !this->initialized_)
    return false;

  IoFrame request;
  if (!create_get_name(request, this->node_id_, dev->node_id, dev->low_power))
    return false;
  return this->execute_request_and_update_(device_id, request, false, 0);
}

bool IOHomeControlComponent::set_light_position_(const std::string &device_id, uint8_t position) {
  auto *dev = this->get_device(device_id);
  if (dev == nullptr || !this->initialized_)
    return false;

  if (!detail::known_device_matches_entity_class(*dev, DeviceCapabilityClass::LIGHT)) {
    detail::log_rejected_operation(device_id, *dev, "light command", "light entity");
    return false;
  }

  // Light entities reuse the controller's existing execute path — the same position encoding
  // covers use, confirmed on real dimmable hardware (see the somfy_izymo_dimmer_* captures).
  return this->set_device_position_(device_id, position);
}

bool IOHomeControlComponent::set_fan_position_(const std::string &device_id, uint8_t position) {
  auto *dev = this->get_device(device_id);
  if (dev == nullptr || !this->initialized_)
    return false;

  if (!detail::known_device_matches_entity_class(*dev, DeviceCapabilityClass::HEATER_LEVEL)) {
    detail::log_rejected_operation(device_id, *dev, "fan command", "exterior heating (fan entity)");
    return false;
  }

  // An exterior heater takes the same position execute as a dimmable light; the heat level is the
  // IO position (0 = full heat), see platform_fan.cpp.
  return this->set_device_position_(device_id, position);
}

bool IOHomeControlComponent::set_switch_state_(const std::string &device_id, bool on) {
  auto *dev = this->get_device(device_id);
  if (dev == nullptr || !this->initialized_)
    return false;

  if (!detail::known_device_matches_entity_class(*dev, DeviceCapabilityClass::SWITCH)) {
    detail::log_rejected_operation(device_id, *dev, "switch command", "switch entity");
    return false;
  }

  // Switches share the same transport-level representation as binary lights.
  return this->set_device_position_(device_id, on ? BINARY_ENTITY_ON_POSITION : BINARY_ENTITY_OFF_POSITION);
}

bool IOHomeControlComponent::set_lock_state_(const std::string &device_id, bool locked) {
  auto *dev = this->get_device(device_id);
  if (dev == nullptr || !this->initialized_)
    return false;

  if (!detail::known_device_matches_entity_class(*dev, DeviceCapabilityClass::LOCK)) {
    detail::log_rejected_operation(device_id, *dev, "lock command", "lock entity");
    return false;
  }

  // Lock entities currently reuse the protocol's proven binary execute encoding:
  // unlock maps to 0 and lock maps to 100.
  return this->set_device_position_(device_id, locked ? BINARY_ENTITY_OFF_POSITION : BINARY_ENTITY_ON_POSITION);
}

void IOHomeControlComponent::queue_set_device_position(const std::string &device_id, uint8_t position) {
  if (queue_guard_rejects(this, device_id, QUEUE_GUARD_COVER)) {
    // control() applies the optimistic prediction before calling this method, so a queue-time
    // guard rejection is a command that will not happen and must withdraw it, exactly as
    // run_execute_operation_() does for a dispatch-time failure. No-op when nothing was predicted.
    this->registry_.rollback_optimistic(device_id);
    return;
  }

  // Pre-scan for a pending SET_TILT so we can log its value if coalescing happens.
  uint8_t pending_tilt = 0;
  for (const auto &op : this->op_queue_) {
    if (op.type == PendingOperationType::SET_TILT && op.device_id == device_id) {
      pending_tilt = op.position;  // SET_TILT stores tilt in op.position
      break;
    }
  }
  if (this->op_queue_.enqueue_set_position(device_id, position)) {
    ESP_LOGI(detail::TAG,
             "Coalesced SET_POSITION (pos=%u) + pending SET_TILT (tilt=%u) → SET_POSITION_AND_TILT for "
             "device %s",
             position, pending_tilt, device_id.c_str());
  }
}

uint32_t IOHomeControlComponent::queue_device_command(const std::string &device_id, CoverCommand cmd) {
  const IoDevice *dev = this->get_device(device_id);
  // Every false return below is a command that will not happen; control() (STOP →
  // apply_optimistic_stop) already predicted, so withdraw it — see queue_set_device_position().
  const bool is_stop = cmd == CoverCommand::STOP;
  if (!this->initialized_ || dev == nullptr) {
    this->registry_.rollback_optimistic(device_id, /*failed_stop=*/is_stop);
    return 0;
  }
  // Same COVER guard as QUEUE_GUARD_COVER, kept inline here: this method returns bool and its
  // rejection noun is the specific command name rather than a fixed "queued cover command".
  if (!detail::known_device_matches_entity_class(*dev, DeviceCapabilityClass::COVER)) {
    detail::log_rejected_operation(device_id, *dev, cover_command_name(cmd), "cover entity");
    this->registry_.rollback_optimistic(device_id, /*failed_stop=*/is_stop);
    return 0;
  }
  return this->op_queue_.enqueue_device_command(device_id, cmd);
}

uint32_t IOHomeControlComponent::queue_set_device_position_automatic(const std::string &device_id, uint8_t position) {
  const IoDevice *dev = this->get_device(device_id);
  if (!this->initialized_ || dev == nullptr || queue_guard_rejects(this, device_id, QUEUE_GUARD_COVER))
    return 0;
  return this->op_queue_.enqueue_set_position_automatic(device_id, position);
}

bool IOHomeControlComponent::queue_favorite_write_accepted_(const std::string &device_id, const char *action) {
  const IoDevice *dev = this->get_device(device_id);
  if (!this->initialized_ || dev == nullptr)
    return false;
  if (!accepts_a_favorite_position(*dev)) {
    detail::log_rejected_operation(device_id, *dev, action, "cover with FAVORITE position");
    return false;
  }
  return true;
}

uint32_t IOHomeControlComponent::queue_set_favorite_position(const std::string &device_id, uint8_t position) {
  if (!this->queue_favorite_write_accepted_(device_id, "store favorite position"))
    return 0;
  return this->op_queue_.enqueue_set_favorite_position(device_id, position);
}

uint32_t IOHomeControlComponent::queue_clear_favorite_position(const std::string &device_id) {
  if (!this->queue_favorite_write_accepted_(device_id, "clear favorite position"))
    return 0;
  return this->op_queue_.enqueue_clear_favorite_position(device_id);
}

void IOHomeControlComponent::queue_set_device_tilt(const std::string &device_id, uint8_t tilt_percent) {
  if (queue_guard_rejects(this, device_id, QUEUE_GUARD_TILT)) {
    // Withdraw the entity's optimistic prediction — see queue_set_device_position().
    this->registry_.rollback_optimistic(device_id);
    return;
  }

  // Pre-scan for a pending SET_POSITION so we can log its value if coalescing happens.
  uint8_t pending_pos = 0;
  for (const auto &op : this->op_queue_) {
    if (op.type == PendingOperationType::SET_POSITION && op.device_id == device_id) {
      pending_pos = op.position;
      break;
    }
  }
  if (this->op_queue_.enqueue_set_tilt(device_id, tilt_percent)) {
    ESP_LOGI(detail::TAG,
             "Coalesced pending SET_POSITION (pos=%u) + SET_TILT (tilt=%u) → "
             "SET_POSITION_AND_TILT for device %s",
             pending_pos, tilt_percent, device_id.c_str());
  }
}

void IOHomeControlComponent::queue_set_device_position_and_tilt(const std::string &device_id, uint8_t position,
                                                                uint8_t tilt_percent) {
  if (queue_guard_rejects(this, device_id, QUEUE_GUARD_POSITION_AND_TILT)) {
    // Withdraw the entity's optimistic prediction — see queue_set_device_position().
    this->registry_.rollback_optimistic(device_id);
    return;
  }
  this->op_queue_.enqueue_set_position_and_tilt(device_id, position, tilt_percent);
}

void IOHomeControlComponent::queue_request_device_status(const std::string &device_id) {
  // Nothing to read, and no rejection to report: such a device is asked for its readings only.
  if (const IoDevice *dev = this->get_device(device_id); dev != nullptr && !detail::device_reads_status(*dev))
    return;
  if (queue_guard_rejects(this, device_id, QUEUE_GUARD_STATUS))
    return;
  // Keep at most one pending status poll per device. Without this, an overdue next_update can add
  // the same poll on every main-loop iteration until the first queued request is finally processed.
  this->op_queue_.enqueue_request_status(device_id);
}

void IOHomeControlComponent::queue_request_device_reading(const std::string &key) {
  const auto poll = std::ranges::find(this->device_reading_polls_, key, &DeviceReadingPoll::key);
  if (poll == this->device_reading_polls_.end() || this->get_device(poll->device_id) == nullptr)
    return;
  this->op_queue_.enqueue_request_device_reading(poll->device_id, static_cast<uint8_t>(poll->reading));
}

void IOHomeControlComponent::queue_request_device_name(const std::string &device_id) {
  const IoDevice *dev = this->get_device(device_id);
  if (dev == nullptr || !detail::device_reads_name_after_boot(*dev))
    return;
  this->op_queue_.enqueue_request_name(device_id);
}

/// Queue a discovery-and-pair request with elevated priority.
///
/// Flushes any pending status/name poll operations (which would consume time
/// during the device's limited pairing window) and pushes discovery to the
/// front of the queue. Duplicate requests are suppressed.
void IOHomeControlComponent::queue_discover_and_pair() {
  if (this->last_pairing_end_ms_ != 0 && millis() - this->last_pairing_end_ms_ < PAIRING_STALE_PRESS_MS) {
    ESP_LOGW(detail::TAG, "Discover & Pair pressed while the previous attempt was running: ignored. Put the device "
                          "back into pairing mode and press again.");
    return;
  }
  this->op_queue_.enqueue_discover_and_pair();
}

std::string IOHomeControlComponent::describe_last_commander(const IoDevice &dev) const {
  return detail::describe_last_commander(dev, this->node_id_);
}

void IOHomeControlComponent::trigger_scan_paired_devices() {
  this->management_actions_.run(MANAGEMENT_ACTION_SCAN_PAIRED_DEVICES, {});
}

void IOHomeControlComponent::run_management_action(const std::string &name, const std::vector<std::string> &args) {
  this->management_actions_.run(name, args);
}

void IOHomeControlComponent::queue_set_light_position(const std::string &device_id, uint8_t position) {
  if (queue_guard_rejects(this, device_id, QUEUE_GUARD_LIGHT))
    return;
  this->op_queue_.enqueue_set_light_position(device_id, position);
}

void IOHomeControlComponent::queue_set_fan_position(const std::string &device_id, uint8_t position) {
  if (queue_guard_rejects(this, device_id, QUEUE_GUARD_FAN))
    return;
  this->op_queue_.enqueue_set_fan_position(device_id, position);
}

void IOHomeControlComponent::queue_set_light_state(const std::string &device_id, bool on) {
  this->queue_set_light_position(device_id, on ? BINARY_ENTITY_ON_POSITION : BINARY_ENTITY_OFF_POSITION);
}

void IOHomeControlComponent::queue_set_lock_state(const std::string &device_id, bool locked) {
  if (queue_guard_rejects(this, device_id, QUEUE_GUARD_LOCK))
    return;
  this->op_queue_.enqueue_set_lock_state(device_id, locked);
}

void IOHomeControlComponent::queue_set_switch_state(const std::string &device_id, bool on) {
  if (queue_guard_rejects(this, device_id, QUEUE_GUARD_SWITCH))
    return;
  this->op_queue_.enqueue_set_switch_state(device_id, on);
}

// === Heater writes ===

uint32_t IOHomeControlComponent::queue_heater_write(const HeaterWriteRequest &request) {
  const OperationQueue::HeaterWriteQueued queued = this->op_queue_.enqueue_heater_write(request);
  if (queued.replaced_ticket != 0) {
    ESP_LOGD(detail::TAG, "Heater write for device %s replaces a waiting one", request.device_id.c_str());
    this->report_heater_write_(
        {.ticket = queued.replaced_ticket, .origin = queued.replaced_origin, .kind = HeaterWriteReportKind::DROPPED});
  }
  return queued.ticket;
}

void IOHomeControlComponent::report_heater_write_(const HeaterWriteReport &report) {
  for (const auto &callback : this->heater_write_report_callbacks_)
    callback(report);
}

void IOHomeControlComponent::run_heater_write_(const PendingOperation &operation) {
  this->heater_controller_.run_write(
      {operation.device_id, operation.heater_steps},
      [this, ticket = operation.ticket, origin = operation.heater_origin](HeaterWriteReport report) {
        report.ticket = ticket;
        report.origin = origin;
        this->report_heater_write_(report);
      });
}

// === Cover operation reports ===

void IOHomeControlComponent::report_cover_operation_(uint32_t ticket, const CommandAnswer &answer) {
  const CoverOperationReport report = decisions::cover_operation_report_of(ticket, answer);
  for (const auto &callback : this->cover_operation_report_callbacks_)
    callback(report);
}

// === 1W transmit ===

void IOHomeControlComponent::execute_oneway_command_(const std::string &controller_id, CoverCommand cmd,
                                                     uint32_t ticket) {
  this->execute_oneway_([&] { this->oneway_transmitter_.send_command(controller_id, cmd, ticket); });
}

void IOHomeControlComponent::execute_oneway_position_(const std::string &controller_id, uint8_t position,
                                                      uint32_t ticket) {
  this->execute_oneway_([&] { this->oneway_transmitter_.send_position(controller_id, position, ticket); });
}

void IOHomeControlComponent::execute_oneway_enroll_(const std::string &controller_id) {
  this->execute_oneway_([&] { this->oneway_transmitter_.send_enrollment(controller_id); });
}

void IOHomeControlComponent::execute_oneway_unenroll_(const std::string &controller_id) {
  this->execute_oneway_([&] { this->oneway_transmitter_.send_unenrollment(controller_id); });
}

void IOHomeControlComponent::process_pending_operation_() {
  if (this->busy_ || this->op_queue_.empty())
    return;

  // Pop before dispatch so any handler that re-queues follow-up work sees the queue in its
  // post-consumption state and cannot accidentally execute the same operation twice.
  // A background operation for a device in the middle of a data transfer waits until the transfer is closed: a
  // status poll sent into it would cut the transfer.
  auto opt = this->op_queue_.pop_unless_held(
      [this](const PendingOperation &op) { return this->transfer_reader_.transfer_open_to(op.device_id); });
  if (!opt.has_value())
    return;
  const PendingOperation &operation = *opt;

  switch (operation.type) {
    case PendingOperationType::SET_POSITION:
      this->set_device_position_(operation.device_id, operation.position);
      break;
    case PendingOperationType::SET_POSITION_AUTOMATIC:
      this->report_cover_operation_(operation.ticket,
                                    this->set_device_position_automatic_(operation.device_id, operation.position));
      break;
    case PendingOperationType::SET_TILT:
      this->set_device_tilt_(operation.device_id, operation.position);
      break;
    case PendingOperationType::SET_POSITION_AND_TILT:
      this->set_device_position_and_tilt_(operation.device_id, operation.position, operation.tilt);
      break;
    case PendingOperationType::DEVICE_COMMAND:
      this->report_cover_operation_(operation.ticket,
                                    this->execute_device_command_(operation.device_id, operation.command));
      break;
    case PendingOperationType::SET_FAVORITE_POSITION:
      this->report_cover_operation_(operation.ticket,
                                    this->set_favorite_position_(operation.device_id, operation.position));
      break;
    case PendingOperationType::CLEAR_FAVORITE_POSITION:
      this->report_cover_operation_(operation.ticket, this->clear_favorite_position_(operation.device_id));
      break;
    case PendingOperationType::SET_LIGHT_STATE:
      // operation.position already carries the target IO position (0-100) regardless of whether
      // it was enqueued via queue_set_light_state() (binary extremes) or
      // queue_set_light_position() (dimmable) — see enqueue_set_light_state()'s thin-wrapper doc.
      this->set_light_position_(operation.device_id, operation.position);
      break;
    case PendingOperationType::SET_FAN_POSITION:
      this->set_fan_position_(operation.device_id, operation.position);
      break;
    case PendingOperationType::SET_LOCK_STATE:
      this->set_lock_state_(operation.device_id, operation.position == BINARY_ENTITY_OFF_POSITION);
      break;
    case PendingOperationType::SET_SWITCH_STATE:
      this->set_switch_state_(operation.device_id, operation.position == BINARY_ENTITY_ON_POSITION);
      break;
    case PendingOperationType::ONEWAY_COMMAND:
      // device_id carries the controller-identity handle for 1W ops — see PendingOperation.
      this->execute_oneway_command_(operation.device_id, operation.command, operation.ticket);
      break;
    case PendingOperationType::ONEWAY_POSITION:
      this->execute_oneway_position_(operation.device_id, operation.position, operation.ticket);
      break;
    case PendingOperationType::ONEWAY_ENROLL:
      this->execute_oneway_enroll_(operation.device_id);
      break;
    case PendingOperationType::ONEWAY_UNENROLL:
      this->execute_oneway_unenroll_(operation.device_id);
      break;
    case PendingOperationType::HEATER_WRITE:
      this->run_heater_write_(operation);
      break;
    case PendingOperationType::REQUEST_STATUS:
      this->request_device_status_(operation.device_id);
      break;
    case PendingOperationType::REQUEST_NAME:
      this->request_device_name_(operation.device_id);
      break;
    case PendingOperationType::REQUEST_DEVICE_READING:
      this->request_device_reading_(operation.device_id, static_cast<DeviceReading>(operation.reading));
      break;
    case PendingOperationType::REQUEST_PRIORITY_LOCK:
      this->read_priority_lock_(operation.device_id);
      break;
    case PendingOperationType::DISCOVER_AND_PAIR:
      this->discover_and_pair_();
      break;
  }
  // Every operation blocks on the radio, so a press that started during it was not heard. While a
  // burst of linked-remote activity is open, this moves its catch-up read out (ADR 0080).
  this->poll_policy_.on_exchange_ended(millis(), this->tuning_.remote_activity_catchup_poll_ms);
}

}  // namespace home_io_control
}  // namespace esphome