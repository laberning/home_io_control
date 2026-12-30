#include "hub_internal.h"

#include "decisions_exchange.h"
#include "decisions_attempts.h"
#include "decisions_identity.h"
#include "decisions_status.h"
#include "decisions_transport.h"
#include "device_products.h"
#include "identity_step.h"
#include "proto_commands.h"
#include "proto_device_kinds.h"
#include "device_types.h"
#include "device_model.h"

#include <cmath>
#include <algorithm>
#include <cinttypes>
#include <cstdio>

/// @file hub_operations.cpp
/// @brief The queue entries of the outbound operations, their dispatch and the exchange bookkeeping every command
/// shares.
/// @ingroup hioc_hub
///
/// This file owns, on the hub:
/// - the `queue_*` entries with their capability guards,
/// - queued dispatch on the main loop, which hands a command to ActuatorController or HeaterController,
/// - the status request, routed to the controller that owns the device,
/// - the exchange bookkeeping (exchange_and_record_(), exchange_and_update_()),
/// - the automation lock reads.
///
/// The commands themselves are in actuator_controller.cpp and the scheduled readings in reading_poller.cpp (ADR
/// 0157).
///
/// Keeping these methods out of hub_core.cpp makes it easier to reason about the
/// difference between lifecycle/polling logic and the explicit actions initiated
/// by Home Assistant entities.

namespace esphome {
namespace home_io_control {

namespace {

/// @brief The queue-time capability guard for one family of queued operation.
///
/// Every `queue_*` method applies the same early-reject as its execute-time counterpart, for fast
/// user feedback, with a "queued ..." rejection noun. This table is the one place those pairings
/// are recorded, so a deliberate asymmetry is a visible row rather than an accident. The lone
/// `queue_*` method with a guard that is NOT a row here is `queue_device_command`: it returns
/// bool and uses the command name as its rejection noun, so it keeps its guard inline (see there).
/// NOTE the asymmetry `queue_set_device_position` carries a COVER guard that `set_device_position`
/// deliberately does *not* — light/switch/lock all funnel through ActuatorController::set_device_position(), so an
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
RequestResult IOHomeControlComponent::exchange_and_record_(const std::string &device_id, const IoFrame &request,
                                                           IoFrame &response, const RequestOptions &options) {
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

void IOHomeControlComponent::queue_automation_lock_read_(const std::string &device_id) {
  if (this->get_device(device_id) != nullptr)
    this->op_queue_.enqueue_request_priority_lock(device_id);
}

void IOHomeControlComponent::queue_product_check_(const std::string &device_id) {
  const IoDevice *dev = this->registry_.get(device_id);
  if (dev == nullptr || dev->product_checked || dev->product_check_runs >= decisions::IDENTITY_CHECK_MAX_RUNS ||
      !boot_check_asks_product_number(dev->type, dev->subtype))
    return;
  this->op_queue_.enqueue_request_product_check(device_id);
}

void IOHomeControlComponent::run_product_check_(const std::string &device_id) {
  IoDevice *dev = this->registry_.get(device_id);
  if (dev == nullptr || !this->initialized_ || this->radio_ == nullptr || dev->product_checked ||
      dev->product_check_runs >= decisions::IDENTITY_CHECK_MAX_RUNS ||
      !boot_check_asks_product_number(dev->type, dev->subtype))
    return;
  dev->product_check_runs++;
  const IdentityTarget target{dev->node_id, dev->type, dev->subtype, /*metadata_complete=*/true, dev->low_power};
  IdentityStep step(this->exchange_engine_, this->node_id_);
  const IdentityStep::ModelCheck check = this->with_busy_([&] { return step.check_model_by_number(target); });
  dev = this->registry_.get(device_id);
  if (dev == nullptr || !check.answered)
    return;
  dev->product_checked = true;
  dev->product_slots_total_min_h = check.heating_slots_total_min_h;
  const auto name_of = [dev](DeviceModel model) {
    const DeviceTypeInfo *info = find_device_model_info(dev->type, dev->subtype, model);
    return info != nullptr ? info->name : "(none)";
  };
  const DeviceModel suggested = check.model.value_or(DeviceModel::NONE);
  switch (decisions::classify_declared_model(dev->model, check.model)) {
    case decisions::DeclaredModelHint::SUGGEST:
      ESP_LOGI(detail::TAG, "Device %s answered the product number of the model %s: its YAML can say io_model: %s",
               device_id.c_str(), name_of(suggested), name_of(suggested));
      break;
    case decisions::DeclaredModelHint::DIFFERS:
      if (suggested == DeviceModel::NONE) {
        ESP_LOGW(detail::TAG,
                 "Device %s is declared with io_model: %s, but it answered the product number of the plain product: "
                 "its entry should declare no io_model",
                 device_id.c_str(), name_of(dev->model));
        break;
      }
      ESP_LOGW(detail::TAG,
               "Device %s is declared with io_model: %s, but it answered the product number of the model %s: "
               "check io_model: in its entry",
               device_id.c_str(), name_of(dev->model), name_of(suggested));
      break;
    case decisions::DeclaredModelHint::NONE:
      break;
  }
}

bool IOHomeControlComponent::request_device_status_(const std::string &device_id) {
  auto *dev = this->get_device(device_id);
  if (dev == nullptr || !detail::device_reads_status(*dev))
    return false;

  // A heater is polled on its own cadence, which continues even when this poll can not run (the hub
  // is not initialised yet): the controller owns that, the hub only hands the poll over.
  if (HeaterController::polls(*dev))
    return this->heater_controller_.poll(device_id);

  return this->actuators_.read_status(device_id);
}

void IOHomeControlComponent::queue_set_device_position(const std::string &device_id, uint8_t position) {
  if (queue_guard_rejects(this, device_id, QUEUE_GUARD_COVER)) {
    // control() applies the optimistic prediction before calling this method, so a queue-time
    // guard rejection is a command that will not happen and must withdraw it, exactly as
    // ActuatorController::run_execute_operation() does for a dispatch-time failure. No-op when nothing was predicted.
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
  if (!detail::accepts_a_favorite_position(*dev)) {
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
  const DeviceReadingPoll *poll = this->readings_.find_poll(key);
  if (poll == nullptr || this->get_device(poll->device_id) == nullptr)
    return;
  // Before the next due poll is popped: a zone taken along here gets no queued read of its own.
  this->readings_.take_zones_along(key);
  this->op_queue_.enqueue_request_device_reading(poll->device_id, poll->reading);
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

void IOHomeControlComponent::run_heater_write_(PendingOperation &operation) {
  const HeaterWriteRunEnd end = this->heater_controller_.run_write(
      {operation.device_id, operation.heater_steps},
      [this, ticket = operation.ticket, origin = operation.heater_origin](HeaterWriteReport report) {
        report.ticket = ticket;
        report.origin = origin;
        this->report_heater_write_(report);
      },
      &operation.heater_wait.progress);
  if (end != HeaterWriteRunEnd::ASK_AGAIN)
    return;
  const uint32_t now = millis();
  operation.heater_wait.tried_ms = now;
  operation.heater_wait.since_ms = operation.heater_wait.since_ms.value_or(now);
  this->op_queue_.put_back_heater_write(std::move(operation));
}

bool IOHomeControlComponent::heater_write_held_(PendingOperation &operation) {
  const IoDevice *dev = this->get_device(operation.device_id);
  // A device that is gone holds nothing back: the run reports every step as not sent.
  if (dev == nullptr || !decisions::commands_wait(dev->features))
    return false;
  HeaterWriteWait &wait = operation.heater_wait;
  const uint32_t now = millis();
  auto use = decisions::TransportUse::FREE;
  if (this->transfer_reader_.transfer_open_to(operation.device_id)) {
    use = decisions::TransportUse::OWN_READ;
  } else if (this->transfer_reader_.device_in_use(operation.device_id, decisions::transport_quiet_ms(dev->features))) {
    use = decisions::TransportUse::FOREIGN;
  }
  switch (decisions::command_wait(use, wait.tried_ms, wait.since_ms, now)) {
    case decisions::CommandWait::RUN:
      return false;
    case decisions::CommandWait::WAIT:
      if (!wait.since_ms) {
        wait.since_ms = now;
        ESP_LOGD(detail::TAG, "Device %s: a write waits for the data transport", operation.device_id.c_str());
      }
      return true;
    case decisions::CommandWait::GIVE_UP:
      wait.progress.give_up = true;
      return false;
  }
  return false;
}

// === Cover operation reports ===

void IOHomeControlComponent::report_cover_operation_(uint32_t ticket, const CommandAnswer &answer) {
  const CoverOperationReport report = decisions::cover_operation_report_of(ticket, answer);
  for (const auto &callback : this->cover_operation_report_callbacks_)
    callback(report);
}

// === 1W transmit ===

uint32_t IOHomeControlComponent::send_oneway_position(const std::string &controller_id, uint8_t position,
                                                      std::optional<uint8_t> tilt) {
  if (tilt.has_value() && !this->oneway_identity_tilts(controller_id)) {
    ESP_LOGW(detail::TAG, "1W position: identity '%s' is unknown or its kind takes no one-way tilt; nothing queued",
             controller_id.c_str());
    return 0;
  }
  return this->op_queue_.enqueue_oneway_position(controller_id, position, tilt);
}

uint32_t IOHomeControlComponent::send_oneway_tilt(const std::string &controller_id, uint8_t tilt) {
  if (!this->oneway_identity_tilts(controller_id)) {
    ESP_LOGW(detail::TAG, "1W tilt: identity '%s' is unknown or its kind takes no one-way tilt; nothing queued",
             controller_id.c_str());
    return 0;
  }
  return this->op_queue_.enqueue_oneway_tilt(controller_id, tilt);
}

void IOHomeControlComponent::execute_oneway_command_(const std::string &controller_id, CoverCommand cmd,
                                                     uint32_t ticket) {
  this->execute_oneway_([&] { this->oneway_transmitter_.send_command(controller_id, cmd, ticket); });
}

void IOHomeControlComponent::execute_oneway_position_(const std::string &controller_id, uint8_t position,
                                                      std::optional<uint8_t> tilt, uint32_t ticket) {
  this->execute_oneway_([&] { this->oneway_transmitter_.send_position(controller_id, position, ticket, tilt); });
}

void IOHomeControlComponent::execute_oneway_tilt_(const std::string &controller_id, uint8_t tilt, uint32_t ticket) {
  this->execute_oneway_([&] { this->oneway_transmitter_.send_tilt(controller_id, tilt, ticket); });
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
  // status poll sent into it would cut the transfer. It also waits while background work may not use the radio,
  // which defer_background_poll_() only sees when it is at the front, and a held write can be ahead of it. A heater
  // write of a unit whose commands wait is held while the unit is in use (ADR 0178).
  auto opt = this->op_queue_.pop_unless_held(
      [this](PendingOperation &op) {
        if (op.type == PendingOperationType::HEATER_WRITE)
          return this->heater_write_held_(op);
        return this->transfer_reader_.transfer_open_to(op.device_id) || !this->background_radio_allowed_();
      },
      // A write behind a held one of its device waits from now on too.
      [](PendingOperation &op) {
        if (!op.heater_wait.since_ms)
          op.heater_wait.since_ms = millis();
      });
  if (!opt.has_value())
    return;
  PendingOperation &operation = *opt;

  switch (operation.type) {
    case PendingOperationType::SET_POSITION:
      this->actuators_.set_device_position(operation.device_id, operation.position);
      break;
    case PendingOperationType::SET_POSITION_AUTOMATIC:
      this->report_cover_operation_(
          operation.ticket, this->actuators_.set_device_position_automatic(operation.device_id, operation.position));
      break;
    case PendingOperationType::SET_TILT:
      this->actuators_.set_device_tilt(operation.device_id, operation.position);
      break;
    case PendingOperationType::SET_POSITION_AND_TILT:
      this->actuators_.set_device_position_and_tilt(operation.device_id, operation.position, operation.tilt);
      break;
    case PendingOperationType::DEVICE_COMMAND:
      this->report_cover_operation_(operation.ticket,
                                    this->actuators_.execute_device_command(operation.device_id, operation.command));
      break;
    case PendingOperationType::SET_FAVORITE_POSITION:
      this->report_cover_operation_(operation.ticket,
                                    this->actuators_.set_favorite_position(operation.device_id, operation.position));
      break;
    case PendingOperationType::CLEAR_FAVORITE_POSITION:
      this->report_cover_operation_(operation.ticket, this->actuators_.clear_favorite_position(operation.device_id));
      break;
    case PendingOperationType::SET_LIGHT_STATE:
      // operation.position already carries the target IO position (0-100) regardless of whether
      // it was enqueued via queue_set_light_state() (binary extremes) or
      // queue_set_light_position() (dimmable) — see enqueue_set_light_state()'s thin-wrapper doc.
      this->actuators_.set_light_position(operation.device_id, operation.position);
      break;
    case PendingOperationType::SET_FAN_POSITION:
      this->actuators_.set_fan_position(operation.device_id, operation.position);
      break;
    case PendingOperationType::SET_LOCK_STATE:
      this->actuators_.set_lock_state(operation.device_id, operation.position == BINARY_ENTITY_OFF_POSITION);
      break;
    case PendingOperationType::SET_SWITCH_STATE:
      this->actuators_.set_switch_state(operation.device_id, operation.position == BINARY_ENTITY_ON_POSITION);
      break;
    case PendingOperationType::ONEWAY_COMMAND:
      // device_id carries the controller-identity handle for 1W ops — see PendingOperation.
      this->execute_oneway_command_(operation.device_id, operation.command, operation.ticket);
      break;
    case PendingOperationType::ONEWAY_POSITION:
      this->execute_oneway_position_(operation.device_id, operation.position, operation.oneway_tilt, operation.ticket);
      break;
    case PendingOperationType::ONEWAY_TILT:
      // enqueue_oneway_tilt() always sets the value; an empty one is never turned into "closed".
      if (operation.oneway_tilt.has_value())
        this->execute_oneway_tilt_(operation.device_id, *operation.oneway_tilt, operation.ticket);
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
      this->actuators_.read_name(operation.device_id);
      break;
    case PendingOperationType::REQUEST_DEVICE_READING:
      this->readings_.read(operation.device_id, operation.reading);
      break;
    case PendingOperationType::REQUEST_PRIORITY_LOCK:
      this->automation_lock_.read(operation.device_id);
      break;
    case PendingOperationType::REQUEST_PRODUCT_CHECK:
      this->run_product_check_(operation.device_id);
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