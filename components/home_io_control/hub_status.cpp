#include "hub_internal.h"

#include "decisions_exchange.h"
#include "decisions_status.h"
#include "hub_status_layout.h"
#include "proto_commands.h"
#include "proto_device_kinds.h"
#include "device_model.h"

#include <algorithm>
#include <cinttypes>
#include <optional>
#include <span>

/// @file hub_status.cpp
/// @brief Status application: decoding a status-bearing frame into device state and tracking the polls that follow it.
/// @ingroup hioc_hub
///
/// This file owns how a decoded status reaches the device record:
/// - decode status-bearing frames into normalized device state,
/// - decide when a status arms one-shot or tracked follow-up polls and when tracking ends,
/// - apply authenticated, device-initiated status updates.
///
/// The routing of a received packet and other controllers' frames is in hub_receive.cpp; following a one-way remote
/// is in hub_oneway_follow.cpp.
///
/// @todo Validate the unsolicited CMD_STATUS_UPDATE path on hardware that actually emits
///       device-initiated updates after pairing, including inbound authentication,
///       three-channel ACK broadcast, and Home Assistant state publication without polling.

namespace esphome {
namespace home_io_control {

namespace {

/// @brief Turn a decoded report's STOPPED flag into the hub's movement state.
///
/// Runs on every trusted report (a reply to a status poll, a device-originated status update).
/// `dev.is_stopped` holds the report's own flag on entry and the verdict on return; see
/// decisions::classify_stopped_report() for the rule. A cover that comes to rest off its target
/// reads moving for one more poll, then stopped, instead of moving for good.
/// @param id Device ID, for the log line.
/// @param dev Device record, with this report's target and position already decoded.
/// @param follow_up_possible A tracked follow-up poll will run.
/// @return The verdict, so the caller can mark the confirming poll.
decisions::StoppedReport settle_stopped_report(const std::string &id, IoDevice &dev, bool follow_up_possible) {
  decisions::StoppedReportInput in;
  in.reported_stopped = dev.is_stopped;
  in.target = dev.target;
  in.position = dev.position;
  in.candidate = dev.stop_candidate;
  in.follow_up_possible = follow_up_possible;
  in.has_motion = !device_has_no_motion(dev.type, dev.subtype);
  const decisions::StoppedReport verdict = decisions::classify_stopped_report(in);
  if (verdict == decisions::StoppedReport::SETTLING) {
    ESP_LOGD(detail::TAG, "Device %s: reports stopped at %.2f%%, target %.2f%%: confirming with one more poll",
             id.c_str(), static_cast<double>(dev.position), static_cast<double>(dev.target));
  } else if (verdict == decisions::StoppedReport::STOPPED_CONFIRMED && follow_up_possible) {
    // Only inside a tracked poll chain, where it ends the settle: an untracked poll of a device
    // resting at the same place confirms on every report and would log each time.
    ESP_LOGD(detail::TAG, "Device %s: stopped at %.2f%% again, target %.2f%%: at rest off target", id.c_str(),
             static_cast<double>(dev.position), static_cast<double>(dev.target));
  } else if (verdict == decisions::StoppedReport::STOPPED_UNCONFIRMABLE) {
    ESP_LOGD(detail::TAG,
             "Device %s: reports stopped at %.2f%%, target %.2f%%, no poll to confirm by: taken as at rest", id.c_str(),
             static_cast<double>(dev.position), static_cast<double>(dev.target));
  }
  if (decisions::stopped_report_keeps_candidate(verdict)) {
    dev.stop_candidate.target = dev.target;
    dev.stop_candidate.position = dev.position;
  } else {
    dev.stop_candidate.clear();
  }
  dev.is_stopped = decisions::stopped_report_at_rest(verdict);
  return verdict;
}

/// @brief Decode the shared target/current position fields used by private response and status‑update frames.
/// Different frame types use different byte offsets, but the normalization policy is identical once offsets known.
/// @param dev Device record to update.
/// @param frame IoFrame containing a status‑bearing command.
/// @param target_offset Byte offset of target MSB within frame.data.
/// @param current_offset Byte offset of current MSB within frame.data.
/// @param allow_tilt_from_extended_response If true and frame is extended, decode tilt from the extended tilt bytes.
/// @param id Device ID, for the settle log line.
/// @param policy Poll policy: a tracked device has a follow-up poll (see settle_stopped_report()), and
/// the poll confirming a stop off target is marked on it as a settling read.
void decode_status_fields(IoDevice &dev, const IoFrame &frame, uint8_t target_offset, uint8_t current_offset,
                          bool allow_tilt_from_extended_response, const std::string &id, StatusPollPolicy &policy) {
  uint16_t const tgt = (frame.data[target_offset] << 8) | frame.data[target_offset + 1];
  uint16_t const cur = (frame.data[current_offset] << 8) | frame.data[current_offset + 1];
  decode_position_report(tgt, cur, dev.is_stopped, dev.target, dev.position);
  // After a first stop off target the next poll decides whether the cover really rests there: worth
  // several attempts. Any other verdict drops a mark an earlier report left, so a cover that moves
  // again before that poll is looked at with a progress read.
  policy.set_confirm_stopped(id, settle_stopped_report(id, dev, policy.is_tracking_active(id, dev.last_status)) ==
                                     decisions::StoppedReport::SETTLING);
  // A decoded position is the observation this prediction existed to stand in for.
  dev.optimistic.clear_position();

  if (allow_tilt_from_extended_response && has_feature(dev.features, device_feature::TILT) &&
      frame.data_len >= EXTENDED_TILT_RESPONSE_MIN_DATA_LEN &&
      frame.data[EXTENDED_TILT_SELECTOR_OFFSET] == STATUS_TILT_SELECTOR) {
    uint16_t const tilt_raw = (frame.data[EXTENDED_TILT_MSB_OFFSET] << 8) | frame.data[EXTENDED_TILT_LSB_OFFSET];
    dev.tilt = decode_tilt_report(tilt_raw);
    dev.optimistic.clear_tilt();
  }
}

/// @brief Keep the wake belief's moving evidence in step with a status the device just reported.
/// @param dev Device the status came from.
/// @param moving True when the status says the device is travelling.
/// @param now_ms When the status was received.
void track_motion_evidence(IoDevice &dev, bool moving, uint32_t now_ms) {
  if (moving) {
    note_moving_evidence(dev, now_ms);
  } else {
    clear_moving_evidence(dev);
  }
}

/// @brief Read a status reply's byte 0: record the device's execution state and say whether it is at rest.
///
/// The execution state decides (decisions::reads_stopped_by_status_byte()): waiting for its turn,
/// waiting for power and executing are moving; unable to execute, error and done are at rest. A
/// heater has no motion, so a heating-level heater and an exterior heater are always at rest whatever
/// their byte says (device_has_no_motion()): the movement settle loop (follow-up polls while
/// "moving") must never run for them, and what that byte holds on a heater is unconfirmed; they keep
/// no execution state. A byte with no defined state (bits [2:0] hold 6 or 7) falls back on
/// STATUS_STOPPED and is logged. A change of state is logged with the raw byte. A waiting state in the
/// acknowledgement of the hub's own command reads as moving but is recorded as executing
/// (decisions::shown_execution_state()).
/// Only the state is read here. The result code above it is read by the caller that knows the request
/// (detail::log_status_read_result_code(), detail::log_execute_result_code()).
/// @param id Device ID for the log lines.
/// @param dev Device the reply came from; its `execution_state` is updated.
/// @param flags The reply's byte 0.
/// @param from_command_ack True when the reply is the acknowledgement of the hub's own command.
/// @return true when the device is at rest.
bool read_status_byte(const std::string &id, IoDevice &dev, uint8_t flags, bool from_command_ack = false) {
  if (device_has_no_motion(dev.type, dev.subtype))
    return true;
  const ExecutionState read_state = execution_state_of(flags);
  const ExecutionState state = decisions::shown_execution_state(read_state, from_command_ack);
  if (state == ExecutionState::UNDEFINED) {
    ESP_LOGW(detail::TAG, "Device %s: status byte 0x%02X has no defined execution state: read by its stopped bit",
             id.c_str(), flags);
  } else if (state != dev.execution_state) {
    ESP_LOGD(detail::TAG, "Device %s: execution state %s (status byte 0x%02X)", id.c_str(), execution_state_name(state),
             flags);
  }
  dev.execution_state = state;
  return decisions::reads_stopped_by_status_byte(flags);
}

/// @brief Decide whether a report that reads as moving schedules a follow-up poll.
///
/// A moving report opens the follow-up window when none is open, for device kinds that report
/// motion through status; a report that finds the window expired closes it and schedules nothing.
/// @param id Device ID for policy lookup and the log line.
/// @param dev Device record whose last_status stamps the report.
/// @param policy Poll policy owning the window.
/// @return True when the caller schedules the next poll.
bool follow_moving_report(const std::string &id, const IoDevice &dev, StatusPollPolicy &policy) {
  const MovingReportAction action =
      policy.on_moving_report(id, dev.last_status, detail::known_device_reports_motion_through_status(dev));
  if (action == MovingReportAction::OPEN)
    ESP_LOGD(detail::TAG, "Device %s: reports moving with no poll planned: following it", id.c_str());
  return action == MovingReportAction::FOLLOW || action == MovingReportAction::OPEN;
}

/// @brief Apply a private-response frame to the device record.
/// @param id Device ID for policy lookup.
/// @param dev Device record to update.
/// @param frame Private-response frame.
/// @param policy Poll policy for scheduling follow-up polls.
/// @param trust_position False to skip decoding target/current from `frame` — the immediate
/// reply to our own just-sent CMD_EXECUTE has been observed (real hardware, see
/// tests/corpus/captures/exchange/somfy_awning_exchange_ack_reports_stale_target_*.yaml) echoing
/// pre-command target/current values rather than the freshly-commanded target. `is_stopped` is
/// still applied either way; the optimistic target already set by the caller (or the follow-up
/// status poll a few seconds later) remains the source of truth for target/current in that case.
void apply_private_response_status(const std::string &id, IoDevice &dev, const IoFrame &frame, StatusPollPolicy &policy,
                                   bool trust_position = true) {
  const bool reported_stopped =
      read_status_byte(id, dev, frame.data[STATUS_STOPPED_FLAGS_OFFSET], /*from_command_ack=*/!trust_position);
  dev.is_stopped = reported_stopped;
  dev.last_status = millis();
  if (trust_position) {
    decode_status_fields(dev, frame, PRIVATE_RESPONSE_TARGET_OFFSET, PRIVATE_RESPONSE_CURRENT_OFFSET, true, id, policy);
  } else if (!detail::stop_candidate_matches_observation(dev)) {
    // An ack's own position bytes are not decoded, so it is held against the last trusted report.
    // When that report is a stop the hub already accepted off target, the gap is not movement. The
    // candidate stays: the first poll after the command compares targets, so a report from before
    // a command to a new target can never confirm one after it.
    detail::normalize_stopped_state(dev);
  }
  // The wake belief follows the device's own flag, not the hub's verdict. On the execute-ack path
  // (trust_position == false) dev.target/position are stale, so the normalized is_stopped can read
  // "moving" for a device that just reported stopped. It matters for the ack to a STOP: a VELUX SSL
  // still reports "moving" while it winds down, and in that state it ignores the wake-up preamble,
  // so the settle poll after the STOP must lead short. A move's ack is overridden anyway:
  // ActuatorController::run_execute_operation() stamps the evidence once the move is accepted, after this runs. On a
  // trusted report a settling device has said "stopped": at rest a VELUX SSL hears only the wake-up
  // preamble, so the confirming poll must lead with it (issue #151).
  track_motion_evidence(dev, !reported_stopped, dev.last_status);

  // A zero remaining time means "about to stop" only in a report that says moving, from a device
  // that has sent a count before: a counting cover reports 0 in its last second of travel (issue
  // #178), while a device that has never sent a count may simply not provide one, and would
  // otherwise be polled every second. A "stopped" report keeps the default delay, which is what a
  // STOPPED off target needs before its confirming poll (decisions::classify_stopped_report()).
  std::optional<uint16_t> remaining_s = decisions::decode_remaining_time_s(frame, trust_position);
  if (remaining_s.has_value() && *remaining_s != 0)
    dev.reports_remaining_time = true;
  if (remaining_s.has_value() && *remaining_s == 0 && !dev.reports_remaining_time)
    remaining_s.reset();
  // A report that says stopped schedules from the default delay, never from a remaining time: it is
  // either at rest or the first stop off target, whose confirming poll keeps the delay the verdict
  // assumes (decisions::classify_stopped_report(), "known bound"), whatever count the reply carries.
  if (reported_stopped)
    remaining_s.reset();
  // A moving receiver that counts is moving until its count has run out: a silent exchange before
  // then does not spend the wake belief's evidence (ADR 0077).
  if (trust_position && remaining_s.has_value()) {
    note_moving_until(dev, dev.last_status + (*remaining_s * decisions::PRIVATE_RESPONSE_REMAINING_TIME_SCALE_MS) +
                               PREDICTED_END_MARGIN_MS);
  }

  if (effective_is_stopped(dev)) {
    policy.clear(id);
    return;
  }
  if (!follow_moving_report(id, dev, policy))
    return;
  // A moving device that counts down is read once more, with the settling plan, at the end of its
  // count (a count of 0 included); the progress read below keeps its own cadence until then.
  if (trust_position)
    policy.on_trusted_report(id, remaining_s, dev.last_status, decisions::is_waiting(dev.execution_state));

  // A count that stopped falling backs the progress reads off (StatusPollPolicy::frozen_count_delay_ms()),
  // except while the cover waits: it holds its count by design (ADR 0085). A cadence that is longer
  // already stays.
  const uint32_t frozen_backoff_ms =
      decisions::backs_off_frozen_count(dev.execution_state) ? policy.frozen_count_delay_ms(id) : 0;
  uint32_t const delay_ms = std::max(
      decisions::compute_private_response_delay_ms(dev, remaining_s, policy.get_interval(id)), frozen_backoff_ms);
  ESP_LOGD(detail::TAG,
           "Device %s: next status poll in %" PRIu32 " ms (remaining time=%s, configured interval=%" PRIu32 " ms)",
           id.c_str(), delay_ms, remaining_s.has_value() ? std::to_string(*remaining_s).append("s").c_str() : "none",
           policy.get_interval(id));
  uint32_t const new_deadline = dev.last_status + delay_ms;
  uint32_t const existing_deadline = policy.get_next_update(id);
  // Don't push the deadline forward — only move it earlier. This prevents repeated command
  // responses (e.g. multiple rapid STOP presses) from compounding the wait time.
  policy.set_next_update(
      id, (existing_deadline != 0 && existing_deadline < new_deadline) ? existing_deadline : new_deadline);
}

/// @brief Apply a device-originated status-update frame to the device record.
/// @param id Device ID for policy lookup.
/// @param dev Device record to update.
/// @param frame Status-update frame.
/// @param policy Poll policy for scheduling follow-up polls.
void apply_unsolicited_status_update(const std::string &id, IoDevice &dev, const IoFrame &frame,
                                     StatusPollPolicy &policy) {
  const bool reported_stopped = read_status_byte(id, dev, frame.data[STATUS_STOPPED_FLAGS_OFFSET]);
  dev.is_stopped = reported_stopped;
  dev.last_status = millis();
  decode_status_fields(dev, frame, STATUS_UPDATE_TARGET_OFFSET, STATUS_UPDATE_CURRENT_OFFSET, false, id, policy);
  // The device's own flag, as on the poll path (apply_private_response_status()).
  track_motion_evidence(dev, !reported_stopped, dev.last_status);

  if (effective_is_stopped(dev)) {
    policy.clear(id);
    return;
  }
  if (!follow_moving_report(id, dev, policy))
    return;

  policy.set_next_update(id, dev.last_status + decisions::compute_status_update_delay_ms(dev, policy.get_interval(id)));
}

/// @brief Record the coarse battery level a status payload carries, logging a change.
/// @details A level is stored as the battery_state reading. A status that shows none marks the reading absent, which a
///          later level lifts; the first one that does so for a device that declares battery entities is logged, so a
///          mains device with `battery: true` explains itself.
/// @param id Device ID for the log line.
/// @param dev Device record to update.
/// @param frame A status poll reply or a device-originated status update (both put it at data[1]).
void apply_battery_state(const std::string &id, IoDevice &dev, const IoFrame &frame) {
  const BatteryState reported = decode_battery_state(frame.data[STATUS_BATTERY_OFFSET]);
  const BatteryState before = battery_state_of(dev);
  if (reported == BatteryState::NOT_REPORTED) {
    const bool first_none = !reading_absent(dev, DeviceReading::BATTERY_STATE);
    mark_reading_absent(dev, DeviceReading::BATTERY_STATE);
    if (before != BatteryState::NOT_REPORTED) {
      ESP_LOGI(detail::TAG, "Device %s: battery %s -> %s", id.c_str(), battery_state_name(before),
               battery_state_name(reported));
    }
    if (first_none && reading_asked(dev, DeviceReading::BATTERY_STATE))
      ESP_LOGI(detail::TAG, "Device %s reports no battery state; it is probably mains powered", id.c_str());
    return;
  }
  if (reported == before)
    return;
  // A battery level changes rarely, so a change is worth an INFO line; mains devices stay absent and never log it.
  ESP_LOGI(detail::TAG, "Device %s: battery %s -> %s", id.c_str(), battery_state_name(before),
           battery_state_name(reported));
  store_reading(dev, DeviceReading::BATTERY_STATE, static_cast<float>(reported));
}

/// @brief Apply INFO2 metadata to the device record when YAML has not already declared it.
/// @param dev Device record to update.
/// @param frame INFO2 response frame.
void apply_info2_response(IoDevice &dev, const IoFrame &frame) {
  if (dev.type != DeviceType::UNKNOWN)
    return;

  dev.type = decode_packed_device_type(frame.data[GET_INFO2_TYPE_OFFSET], frame.data[GET_INFO2_TYPE_SUBTYPE_OFFSET]);
  dev.subtype = decode_packed_device_subtype(frame.data[GET_INFO2_TYPE_SUBTYPE_OFFSET]);
  resolve_device_features(dev);
}

/// @brief Apply a name response frame to the device record.
/// @param dev Device record to update.
/// @param frame Name response frame.
void apply_name_response(IoDevice &dev, const IoFrame &frame) {
  std::string const name = decode_device_name_payload(frame.data, frame.data_len);
  memset(dev.name, 0, sizeof(dev.name));
  if (!name.empty())
    memcpy(dev.name, name.c_str(), name.length());
}

}  // namespace

void IOHomeControlComponent::begin_status_poll_tracking_(const std::string &device_id, uint32_t initial_delay_ms) {
  const IoDevice *dev = this->get_device(device_id);
  if (dev == nullptr || !detail::device_reads_status(*dev))
    return;
  this->poll_policy_.begin_tracking(device_id, initial_delay_ms, millis());
}

void IOHomeControlComponent::settle_ended_status_tracking_() {
  while (const auto ended = this->poll_policy_.pop_ended_device()) {
    IoDevice *dev = this->registry_.get(*ended);
    if (dev == nullptr)
      continue;
    if (detail::is_settling(*dev)) {
      // The device's own last word was "stopped"; nothing is left to confirm it.
      ESP_LOGD(detail::TAG, "Device %s: no poll left to confirm its stop at %.2f%%, target %.2f%%: taken as at rest",
               ended->c_str(), static_cast<double>(dev->position), static_cast<double>(dev->target));
    } else if (!effective_is_stopped(*dev) && detail::known_device_reports_motion_through_status(*dev)) {
      // The device was last seen (or commanded) moving and has not reported a stop: no report came,
      // or the last one still read moving after the window ran out. With no poll left the cover would
      // show movement for good. Position and target stay as last reported.
      if (dev->position == UNKNOWN_POSITION) {
        ESP_LOGI(detail::TAG, "Device %s: no stop reported since its move; shown at rest at an unknown position",
                 ended->c_str());
      } else {
        ESP_LOGI(detail::TAG, "Device %s: no stop reported since its move; shown at rest at %.0f%%", ended->c_str(),
                 static_cast<double>(dev->position));
      }
      dev->optimistic.clear_position();
      // A resting device needs the wake-up preamble again, so the next request must not assume the
      // device is still awake from the movement.
      clear_moving_evidence(*dev);
      // Its last word (waiting, running) is no longer news: an Active Issue it raised is withdrawn.
      dev->execution_state = ExecutionState::UNDEFINED;
    } else {
      continue;
    }
    dev->is_stopped = true;
    detail::log_status_update(*ended, *dev);
    this->notify_device_update_(*ended);
  }
}

void IOHomeControlComponent::schedule_status_poll_(const std::string &device_id, uint32_t delay_ms) {
  // Keyed by the device's node address (decisions::remote_poll_timer_id()), not by a per-device
  // name string: Component::set_timeout(const char*, ...) stores the caller's pointer rather than
  // copying it, so a name built from `device_id` here would dangle the moment this function
  // returned. The numeric id is still per-device, so repeated remote traffic resets the pending
  // poll instead of stacking multiple delayed callbacks for the same actuator.
  uint8_t node_id[NODE_ID_SIZE];
  if (!hex_to_bytes(device_id, node_id, NODE_ID_SIZE))
    return;  // malformed device_id: every caller passes one already validated by the registry
  this->set_timeout(decisions::remote_poll_timer_id(node_id), delay_ms, [this, device_id]() {
    this->poll_policy_.on_remote_poll_ran(device_id);
    this->queue_request_device_status(device_id);
  });
}

void IOHomeControlComponent::note_stop_reached_(const std::string &device_id) {
  IoDevice *dev = this->registry_.get(device_id);
  if (dev == nullptr || !detail::device_reads_status(*dev))
    return;
  end_moving_until(*dev);
  if (!this->poll_policy_.is_tracking_active(device_id, millis()))
    this->begin_status_poll_tracking_(device_id, 0);
  // After any tracking start: begin_tracking() drops the mark.
  this->poll_policy_.mark_stop_settle(device_id);
}

void IOHomeControlComponent::schedule_device_polls_(const std::vector<std::string> &device_ids, uint32_t delay_ms) {
  for (const auto &device_id : device_ids) {
    this->begin_status_poll_tracking_(device_id, 0);
    this->schedule_status_poll_(device_id, delay_ms);
  }
}

void IOHomeControlComponent::apply_status_update_(const std::string &id, IoDevice &dev, const IoFrame &frame) {
  // A 0x71 carrying another event than EVENT_STATUS_CHANGE is a subscribed report (EVENT_LOCAL_SENSOR,
  // tests/corpus/captures/probe/somfy_rs100_probe_subscribe_event_sx1262.yaml), not a position
  // update: its event data does not hold the fields decoded below.
  if (decisions::is_device_event_report(frame)) {
    this->record_device_event_(frame);
    return;
  }
  if (frame.data_len < STATUS_UPDATE_MIN_DATA_LEN) {
    detail::log_frame_issue(this, this->node_id_, "rx", "unsupported_payload", frame, frame_length(frame));
    return;
  }
  // A water heater has not been seen sending a status update, and its fields are a cover's: none of
  // them is applied to it. Logged so a capture of the first one is not lost.
  if (has_feature(dev.features, device_feature::WATER_HEATER)) {
    detail::log_frame_issue(this, this->node_id_, "rx", "unsupported_payload", frame, frame_length(frame));
    return;
  }

  // Status-update frames come from the device itself rather than from a direct controller poll.
  // They use different offsets for the target/current fields and do not carry reliable tilt data.
  const float predicted_target = dev.optimistic.target;
  apply_unsolicited_status_update(id, dev, frame, this->poll_policy_);
  this->note_status_reported_(id);
  const LastCommandRecord record = decode_last_command_record(frame, STATUS_UPDATE_LAST_COMMAND_OFFSET);
  detail::apply_last_command_record(dev, record);
  detail::update_rain_limitation(id, dev, predicted_target, record.valid, millis());
  apply_battery_state(id, dev, frame);
  detail::clear_command_result(dev);

  // What caused the device to move (wind sensor, timer, a remote). Empty when the payload is
  // too short to carry the byte — a 11-14 byte 0x71 is still applied for its position fields,
  // it just has no originator to report. This reads the same data[14] byte the last-command
  // record above just decoded, but through a separate, older, unguarded accessor kept for its
  // own pinned test (StatusUpdateOriginatorIsAtOffset14AndDecodePathUndisturbed) — it can render
  // a byte here that the "Last Command Source" sensor leaves empty, on the one payload shape
  // that differs between them: an all-zero commander (which apply_last_command_record() above
  // treats as "no record", see decode_last_command_record()'s doc comment) paired with a
  // populated originator byte. No capture has shown that combination in practice.
  const std::string originator = detail::describe_status_update_originator(frame);
  if (!originator.empty())
    ESP_LOGD(detail::TAG, "Device %s: status update originator=%s", id.c_str(), originator.c_str());

  detail::log_status_update(id, dev, " (status update)");
  this->notify_device_update_(id);
}

// Both main-parameter fields of a heater's status reply lie inside the minimum payload update_device_status_() checks.
static_assert(PRIVATE_RESPONSE_TARGET_OFFSET + STATUS_MAIN_PARAMETER_SIZE <= PRIVATE_RESPONSE_MIN_DATA_LEN &&
                  PRIVATE_RESPONSE_CURRENT_OFFSET + STATUS_MAIN_PARAMETER_SIZE <= PRIVATE_RESPONSE_MIN_DATA_LEN,
              "a status reply of the minimum length holds the target and the current field");

namespace {

/// Apply a CMD_PRIVATE_RESP from a heater that has no cover fields: a water heater (its target) or a register
/// heater (the heating level of its status read).
/// @return true when the device is such a heater and the reply was applied; false for any other device.
bool apply_heater_private_response(const std::string &id, IoDevice &dev, const IoFrame &frame, bool trust_position) {
  if (has_feature(dev.features, device_feature::WATER_HEATER)) {
    apply_dhw_status_reply(id, dev, frame, trust_position);
    return true;
  }
  const HeatingProfile *profile = find_heating_profile(dev);
  if (profile == nullptr || profile->path != HeatingControlPath::PRIVATE_REGISTERS)
    return false;
  apply_register_heater_status_reply(id, dev, frame, trust_position);
  return true;
}

}  // namespace

void IOHomeControlComponent::update_device_status_(const IoFrame &frame, bool trust_position) {
  const std::string id = node_id_to_string(frame.src);
  IoDevice *device_ptr = this->registry_.get(id);
  if (device_ptr == nullptr) {
    detail::log_frame_issue(this, this->node_id_, "rx", "unregistered_device", frame, frame_length(frame));
    return;
  }
  IoDevice &dev = *device_ptr;
  detail::update_link_health(dev, this->radio_);

  if (frame.cmd == CMD_PRIVATE_RESP) {
    if (frame.data_len < PRIVATE_RESPONSE_MIN_DATA_LEN) {
      detail::log_frame_issue(this, this->node_id_, "rx", "unsupported_payload", frame, frame_length(frame));
      return;
    }

    // A water heater's and a register heater's reply carry a target or a level and nothing a cover has; they
    // never enter the cover path.
    if (apply_heater_private_response(id, dev, frame, trust_position)) {
      detail::clear_command_result(dev);
      this->notify_device_update_(id);
      return;
    }

    // CMD_PRIVATE_RESP (0x04) serves as the reply to both status polls (0x03) and execute
    // commands (0x00). The position fields are shared across both response types, but the
    // immediate reply to our own execute command is not necessarily trustworthy for them (see
    // apply_private_response_status()'s trust_position parameter).
    // Decoding a position clears the optimistic prediction, so capture it first: a clamped
    // command is the disagreement between that prediction and what the device then reports.
    const float predicted_target = dev.optimistic.target;
    apply_private_response_status(id, dev, frame, this->poll_policy_, trust_position);
    // The device names, in its own status payload, the controller that last commanded it. Skipped
    // on an execute ack (trust_position == false): that reply's payload layout is request-derived
    // rather than self-describing (see the offset comment in hub_status_layout.h), and our own
    // ack is not a report of the *last* command anyway — the settle poll a few seconds later is.
    if (trust_position) {
      const LastCommandRecord record = decode_last_command_record(frame, PRIVATE_RESPONSE_LAST_COMMAND_OFFSET);
      detail::apply_last_command_record(dev, record);
      detail::update_rain_limitation(id, dev, predicted_target, record.valid, millis());
      // Same reason as the record above: only a reply to a status poll is a status report.
      apply_battery_state(id, dev, frame);
      // Both fields lie inside the minimum payload checked above.
      apply_heating_main_parameter(
          id, dev, std::span<const uint8_t>(frame.data + PRIVATE_RESPONSE_TARGET_OFFSET, STATUS_MAIN_PARAMETER_SIZE),
          std::span<const uint8_t>(frame.data + PRIVATE_RESPONSE_CURRENT_OFFSET, STATUS_MAIN_PARAMETER_SIZE));
      this->note_status_reported_(id);
    }
    detail::clear_command_result(dev);
    detail::log_status_update(id, dev);
    this->notify_device_update_(id);
    return;
  }

  if (frame.cmd == CMD_STATUS_UPDATE) {
    this->apply_status_update_(id, dev, frame);
    return;
  }

  if (frame.cmd == CMD_GET_NAME_RESP) {
    if (frame.data_len < GET_NAME_RESPONSE_MIN_DATA_LEN) {
      detail::log_frame_issue(this, this->node_id_, "rx", "unsupported_payload", frame, frame_length(frame));
      return;
    }

    apply_name_response(dev, frame);
    ESP_LOGI(detail::TAG, "Device %s: name=%s", id.c_str(), dev.name[0] == '\0' ? "" : dev.name);
    this->notify_device_update_(id);
    return;
  }

  if (frame.cmd == CMD_GET_INFO2_RESP) {
    if (frame.data_len < GET_INFO2_RESPONSE_MIN_DATA_LEN) {
      detail::log_frame_issue(this, this->node_id_, "rx", "unsupported_payload", frame, frame_length(frame));
      return;
    }

    // INFO2 is metadata, not movement state. Only learn type from radio if still UNKNOWN;
    // YAML-declared type takes priority.
    const bool type_was_unknown = dev.type == DeviceType::UNKNOWN;
    apply_info2_response(dev, frame);
    ESP_LOGI(detail::TAG, "Device %s: type=%s (%u) class=%s profile=%s subtype=%u", id.c_str(),
             device_type_name(dev.type), static_cast<unsigned>(dev.type),
             device_capability_class_name(dev.type, dev.subtype), device_operation_profile_name(dev.type, dev.subtype),
             dev.subtype);
    if (type_was_unknown && dev.type != DeviceType::UNKNOWN) {
      ESP_LOGI(detail::TAG,
               "Device %s: type learned at runtime, not declared in YAML — add `%s` to skip "
               "re-learning it on every future boot",
               id.c_str(), detail::describe_learned_device_type(dev.type).c_str());
    }
    return;
  }

  if (frame.cmd == CMD_ERROR_RESP) {
    if (frame.data_len < ERROR_RESPONSE_MIN_DATA_LEN) {
      detail::log_frame_issue(this, this->node_id_, "rx", "unsupported_payload", frame, frame_length(frame));
      return;
    }

    detail::record_command_result(dev, id, frame.data[0]);
    this->notify_device_update_(id);
    return;
  }
}

bool IOHomeControlComponent::record_if_device_event_(const IoFrame &frame, bool reached_unhandled_fallback) {
  if (!decisions::should_record_device_event(frame, this->get_device(node_id_to_string(frame.src)) != nullptr,
                                             reached_unhandled_fallback, this->diagnostic_probes_enabled_))
    return false;
  this->record_device_event_(frame);
  return true;
}

bool IOHomeControlComponent::record_probe_reply_event(const IoFrame &reply) {
  return this->record_if_device_event_(reply, /*reached_unhandled_fallback=*/false);
}

}  // namespace home_io_control
}  // namespace esphome
