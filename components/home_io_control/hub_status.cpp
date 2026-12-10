#include "hub_internal.h"

#include "decisions_attempts.h"
#include "decisions_exchange.h"
#include "decisions_oneway.h"
#include "decisions_pairing.h"
#include "decisions_registers.h"
#include "decisions_status.h"
#include "hub_event_fields.h"
#include "proto_commands.h"
#include "proto_device_kinds.h"

#include <algorithm>
#include <cinttypes>
#include <optional>
#include <span>

/// @file hub_status.cpp
/// @brief Inbound status handling and passive receive-side state updates.
/// @ingroup hioc_hub
///
/// This file owns the receive-side state path for the hub:
/// - decode status-bearing frames into normalized device state,
/// - decide when passive traffic should arm one-shot or tracked follow-up polls,
/// - ACK authenticated device-initiated status updates.
///
/// @todo Validate the unsolicited CMD_STATUS_UPDATE path on hardware that actually emits
///       device-initiated updates after pairing, including inbound authentication,
///       three-channel ACK broadcast, and Home Assistant state publication without polling.
///
/// The goal of the split is to keep hub_core.cpp focused on lifecycle,
/// device registry, and scheduling while leaving the protocol-specific receive
/// interpretation in one place.

namespace esphome {
namespace home_io_control {

namespace {

/// Minimum payload length for 0x04 position-bearing replies: bytes 0-5 (stopped flag, target,
/// current) are mandatory; bytes 6-7 (remaining time) are optional and checked separately.
constexpr uint8_t PRIVATE_RESPONSE_MIN_DATA_LEN = 6;
constexpr uint8_t STATUS_UPDATE_MIN_DATA_LEN = 11;       ///< Minimum payload length for a 0x71 position update.
constexpr uint8_t GET_NAME_RESPONSE_MIN_DATA_LEN = 1;    ///< Minimum payload length for 0x51 name-bearing replies.
constexpr uint8_t GET_INFO2_RESPONSE_MIN_DATA_LEN = 12;  ///< Minimum payload length for 0x57 type/subtype metadata.
constexpr uint8_t ERROR_RESPONSE_MIN_DATA_LEN = 1;       ///< Minimum payload length for 0xFE result-bearing replies.
constexpr uint8_t EXTENDED_TILT_RESPONSE_MIN_DATA_LEN =
    15;  ///< Minimum payload length for tilt-capable extended status replies.
constexpr uint8_t STATUS_STOPPED_FLAGS_OFFSET = 0;  ///< Byte holding the execution state (and STATUS_STOPPED).
constexpr uint8_t STATUS_BATTERY_OFFSET = 1;  ///< Byte holding STATUS_BATTERY_MASK, the same in 0x04 and 0x71 payloads.
constexpr uint8_t PRIVATE_RESPONSE_REMAINING_TIME_OFFSET =
    6;  ///< MSB of the 16-bit remaining travel time (seconds) in a status reply (0x04 to a 0x03 poll).
// A 0x04 payload does not describe its own layout — which fields these offsets name depends on
// the request that drew the reply, and only the caller knows that. A reply to a tilt EXECUTE puts
// the tilt selector 0x20 at offset 4 and a 16-bit slat angle at 5..6, straddling the bytes a
// reply to a status poll uses for the current position (4..5). Do not try to recover the
// difference by sniffing the payload: 0x20 is also a perfectly legal current-position MSB (raw
// 0x2000-0x20FF is 16.0%-16.5%), and a tilt ack is 8 bytes like a status reply carrying the remaining time,
// so neither a `data[4] == STATUS_TILT_SELECTOR` test nor a length test can separate them — the
// first would blank real readings from any cover resting near 16%. The request-derived
// `trust_position` parameter on update_device_status_() is the discriminator, and the only
// correct one. See tests/corpus/captures/exchange/tilt_cover_exchange_ack_tilt_block*.yaml.
constexpr uint8_t PRIVATE_RESPONSE_TARGET_OFFSET = 2;   ///< Target-position MSB offset in 0x04 replies.
constexpr uint8_t PRIVATE_RESPONSE_CURRENT_OFFSET = 4;  ///< Current-position MSB offset in 0x04 replies.
constexpr uint8_t STATUS_UPDATE_TARGET_OFFSET = 5;      ///< Target-position MSB offset in 0x71 updates.
constexpr uint8_t STATUS_UPDATE_CURRENT_OFFSET = 7;     ///< Current-position MSB offset in 0x71 updates.
// The 0x71 position fields sit inside the EVENT_STATUS_CHANGE event data (decode_status_update_event()).
static_assert(STATUS_UPDATE_TARGET_OFFSET == STATUS_UPDATE_EVENT_DATA_OFFSET,
              "the target position is the first byte of the status-change event data");
static_assert(STATUS_UPDATE_LAST_COMMAND_OFFSET > STATUS_UPDATE_EVENT_DATA_OFFSET,
              "the last-command record is part of the status-change event data");
constexpr uint8_t GET_INFO2_TYPE_OFFSET = 10;          ///< Packed device type byte in 0x57 replies.
constexpr uint8_t GET_INFO2_TYPE_SUBTYPE_OFFSET = 11;  ///< Packed type low bits plus subtype byte in 0x57 replies.
constexpr uint8_t EXTENDED_TILT_SELECTOR_OFFSET = 12;  ///< Selector byte announcing extended tilt payload.
constexpr uint8_t EXTENDED_TILT_MSB_OFFSET = 13;       ///< Tilt-position MSB within extended replies.
constexpr uint8_t EXTENDED_TILT_LSB_OFFSET = 14;       ///< Tilt-position LSB within extended replies.
constexpr uint8_t PRIVATE_RESPONSE_REMAINING_TIME_MIN_DATA_LEN =
    8;  ///< A status reply shorter than this (a 6-byte VELUX reply) carries no remaining time.
constexpr uint16_t PRIVATE_RESPONSE_REMAINING_TIME_NONE = 0xFFFF;    ///< All bits set: no remaining time provided.
constexpr uint32_t PRIVATE_RESPONSE_REMAINING_TIME_SCALE_MS = 1000;  ///< The remaining time counts in seconds.
constexpr uint32_t PRIVATE_RESPONSE_REMAINING_TIME_BIAS_MS =
    1000;  ///< Observed covers come to rest up to about a second after the count runs out (issue #178).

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

/// @brief Whether a typed 1W frame (an "all awnings" broadcast, say) is meant for another kind of device.
/// @param info Decoded 1W frame info.
/// @param dev  Linked device; an unknown type on either side never mismatches.
/// @return true when both types are known and differ: the device is polled but not moved or stopped by it.
bool frame_type_mismatches(const OneWayFrameInfo &info, const IoDevice &dev) {
  return info.target_type != DeviceType::UNKNOWN && dev.type != DeviceType::UNKNOWN && dev.type != info.target_type;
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

/// @brief Decode the remaining travel time of a status reply.
///
/// A 0x04 answering a status poll carries the device's remaining travel time in seconds at bytes
/// 6-7 (big-endian), after status, functional-parameter indicator, target and current position:
/// the order of the "main info" status answer in the VELUX KLF 200 API.
/// The 0x04 answering a command (EXECUTE) has a request-dependent layout: there those bytes hold
/// something else (`06 00` from a Somfy Izymo, a tilt block's `8D 00`), so they are read only when
/// the reply's position is trusted, i.e. on a status-poll reply.
/// @param frame The private response frame.
/// @param trust_position True for a status-poll reply (see apply_private_response_status()).
/// @return The remaining time in seconds, or nullopt when the reply carries none.
std::optional<uint16_t> decode_remaining_time_s(const IoFrame &frame, bool trust_position) {
  if (!trust_position || frame.data_len < PRIVATE_RESPONSE_REMAINING_TIME_MIN_DATA_LEN)
    return std::nullopt;
  const uint16_t remaining = (frame.data[PRIVATE_RESPONSE_REMAINING_TIME_OFFSET] << 8) |
                             frame.data[PRIVATE_RESPONSE_REMAINING_TIME_OFFSET + 1];
  if (remaining == PRIVATE_RESPONSE_REMAINING_TIME_NONE)
    return std::nullopt;
  return remaining;
}

/// @brief Compute the delay before the next status poll for a private‑response device.
/// @param dev Device record.
/// @param remaining_s Usable remaining travel time in seconds (nullopt when there is none).
/// @param policy Policy used to look up the configured poll interval.
/// @param id Device ID for policy lookup.
/// @return Delay in milliseconds, or 0 if the device is stopped.
uint32_t compute_private_response_delay_ms(const IoDevice &dev, std::optional<uint16_t> remaining_s,
                                           const StatusPollPolicy &policy, const std::string &id) {
  if (effective_is_stopped(dev))
    return 0;
  // The remaining time plus a second is when the device should be at rest; settle_delay_ms()
  // reconciles it with the configured interval and the default (it can only shorten them).
  const uint32_t remaining_delay_ms =
      remaining_s.has_value()
          ? (*remaining_s * PRIVATE_RESPONSE_REMAINING_TIME_SCALE_MS) + PRIVATE_RESPONSE_REMAINING_TIME_BIAS_MS
          : 0;
  // A private response is the shared reply to both polls (0x03) and commands (0x00); it carries no
  // marker for STOP, so the STOP cap is applied by the command path, not here.
  return settle_delay_ms(policy.get_interval(id), remaining_delay_ms, /*cap_for_stop=*/false);
}

/// @brief Compute the delay before the next status poll for a device‑originated status update.
/// @param dev Device record.
/// @param policy Policy used to look up the configured poll interval.
/// @param id Device ID for policy lookup.
/// @return Delay in milliseconds for tracked polling; 0 if stopped.
uint32_t compute_status_update_delay_ms(const IoDevice &dev, const StatusPollPolicy &policy, const std::string &id) {
  if (effective_is_stopped(dev))
    return 0;
  // Device-originated updates carry no remaining time and are never STOP replies.
  return settle_delay_ms(policy.get_interval(id), /*remaining_delay_ms=*/0, /*cap_for_stop=*/false);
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
  // run_execute_operation_() stamps the evidence once the move is accepted, after this runs. On a
  // trusted report a settling device has said "stopped": at rest a VELUX SSL hears only the wake-up
  // preamble, so the confirming poll must lead with it (issue #151).
  track_motion_evidence(dev, !reported_stopped, dev.last_status);

  // A zero remaining time means "about to stop" only in a report that says moving, from a device
  // that has sent a count before: a counting cover reports 0 in its last second of travel (issue
  // #178), while a device that has never sent a count may simply not provide one, and would
  // otherwise be polled every second. A "stopped" report keeps the default delay, which is what a
  // STOPPED off target needs before its confirming poll (decisions::classify_stopped_report()).
  std::optional<uint16_t> remaining_s = decode_remaining_time_s(frame, trust_position);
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
    note_moving_until(
        dev, dev.last_status + (*remaining_s * PRIVATE_RESPONSE_REMAINING_TIME_SCALE_MS) + PREDICTED_END_MARGIN_MS);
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
  uint32_t const delay_ms =
      std::max(compute_private_response_delay_ms(dev, remaining_s, policy, id), frozen_backoff_ms);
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

  policy.set_next_update(id, dev.last_status + compute_status_update_delay_ms(dev, policy, id));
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

void IOHomeControlComponent::act_on_foreign_frame_(const std::string &device_id, ForeignFrameKind kind,
                                                   const std::string &controller, uint8_t cmd) {
  const IoDevice *dev = this->get_device(device_id);
  if (dev == nullptr || !detail::device_reads_status(*dev))
    return;  // a device with no status read is never polled after another controller's traffic
  const uint32_t now = millis();
  const char *what = kind == ForeignFrameKind::DEVICE_CHALLENGE_TO_OTHER ? "challenge" : command_name(cmd);
  switch (this->poll_policy_.on_foreign_frame(device_id, kind, controller, cmd, now, dev->last_status)) {
    case ForeignAction::ARM:
      ESP_LOGD(detail::TAG, "rx remote_activity device=%s controller=%s %s(0x%02X): scheduling status poll",
               device_id.c_str(), controller.c_str(), what, cmd);
      this->begin_status_poll_tracking_(device_id, 0);
      this->schedule_status_poll_(device_id, REMOTE_ACTIVITY_STATUS_POLL_DELAY_MS);
      break;
    case ForeignAction::PUSH_PENDING:
      ESP_LOGD(detail::TAG, "rx remote_activity device=%s controller=%s %s(0x%02X): poll pending, pushed out",
               device_id.c_str(), controller.c_str(), what, cmd);
      this->schedule_status_poll_(device_id, REMOTE_ACTIVITY_STATUS_POLL_DELAY_MS);
      break;
    case ForeignAction::IGNORE:
      ESP_LOGD(detail::TAG, "rx remote_activity device=%s controller=%s %s(0x%02X): %s, no poll", device_id.c_str(),
               controller.c_str(), what, cmd,
               kind == ForeignFrameKind::DEVICE_CHALLENGE_TO_OTHER
                   ? "answers a heard read"
                   : "a read, and the device was read in the last 10 min");
      break;
  }
}

void IOHomeControlComponent::note_foreign_challenge_(const IoFrame &frame) {
  // A registered device challenging another controller: a write whose request frame was missed
  // looks exactly like this, so the policy decides whether it warrants a poll.
  if (frame.cmd != CMD_CHALLENGE_REQ || memcmp(frame.dst, this->node_id_, NODE_ID_SIZE) == 0)
    return;
  const std::string challenger = node_id_to_string(frame.src);
  if (this->get_device(challenger) == nullptr)
    return;
  this->act_on_foreign_frame_(challenger, ForeignFrameKind::DEVICE_CHALLENGE_TO_OTHER, node_id_to_string(frame.dst),
                              frame.cmd);
}

bool IOHomeControlComponent::read_after_pushed_register_write_(const IoFrame &frame) {
  const std::optional<decisions::PushedRegisterWrite> push = decisions::pushed_register_write(frame, this->node_id_);
  if (!push.has_value())
    return false;
  char value_hex[FRAME_LOG_HEX_BUFFER_SIZE];
  bytes_to_hex(push->value.data(), static_cast<uint8_t>(push->value.size()), value_hex, sizeof(value_hex));
  const decisions::PushSourceCandidates candidates = decisions::push_source_candidates(frame.src);
  for (size_t i = 0; i < candidates.count; i++) {
    const std::string device_id = node_id_to_string(candidates.nodes[i].data());
    // A device that is sent no status read falls through as an unhandled frame: there is nothing to read.
    if (const IoDevice *dev = this->get_device(device_id); dev == nullptr || !detail::device_reads_status(*dev))
      continue;
    // Nothing is transmitted and nothing of the frame is stored: the shown state changes with the read's answer only.
    if (i == 0) {
      ESP_LOGD(detail::TAG, "Device %s pushed register 0x%02X%02X = %s: reading it", device_id.c_str(), push->reg_hi,
               push->reg_lo, value_hex);
    } else {
      ESP_LOGD(detail::TAG, "Device %s (via %s) pushed register 0x%02X%02X = %s: reading it", device_id.c_str(),
               node_id_to_string(frame.src).c_str(), push->reg_hi, push->reg_lo, value_hex);
    }
    this->queue_request_device_status(device_id);
    return true;
  }
  return false;
}

bool IOHomeControlComponent::act_on_overheard_request_(const IoFrame &frame) {
  // Another controller's frame to a registered device (e.g. a gateway commanding a shutter we also
  // control). Our own frames are never foreign.
  const std::string dst_id = node_id_to_string(frame.dst);
  if (this->get_device(dst_id) != nullptr && memcmp(frame.src, this->node_id_, NODE_ID_SIZE) != 0) {
    this->act_on_foreign_frame_(dst_id, ForeignFrameKind::REQUEST_TO_DEVICE, node_id_to_string(frame.src), frame.cmd);
    if (decisions::is_stop_request(frame))
      this->note_stop_reached_(dst_id);
    return true;
  }

  // A linked 2W controller whose commands target a device at an address we don't have registered.
  // 1W remotes are handled before this, via the CTRL0_PROTOCOL_1W check.
  const std::string src_id = node_id_to_string(frame.src);
  const std::vector<std::string> *linked = this->registry_.linked_devices(src_id);
  if (linked == nullptr)
    return false;
  // Copied: the helper may call back into code that touches the registry.
  const std::vector<std::string> devices = *linked;
  const bool is_stop = decisions::is_stop_request(frame);
  for (const auto &device_id : devices) {
    this->act_on_foreign_frame_(device_id, ForeignFrameKind::REQUEST_TO_DEVICE, src_id, frame.cmd);
    if (is_stop)
      this->note_stop_reached_(device_id);
  }
  return true;
}

std::vector<std::string> IOHomeControlComponent::resolve_1w_target_devices_(const OneWayFrameInfo &info,
                                                                            const std::string &src_id) const {
  std::vector<std::string> devices;
  if (const std::vector<std::string> *id_linked = this->registry_.linked_devices(src_id)) {
    devices = *id_linked;
  }
  if (info.address_class == AddressClass::BROADCAST_TYPE && info.target_type != DeviceType::UNKNOWN) {
    if (const std::vector<std::string> *class_linked = this->registry_.linked_devices_for_class(info.target_type)) {
      for (const auto &device_id : *class_linked) {
        if (std::find(devices.begin(), devices.end(), device_id) == devices.end())
          devices.push_back(device_id);
      }
    }
  }
  return devices;
}

void IOHomeControlComponent::follow_linked_remote_press_(const OneWayFrameInfo &info, const std::string &src_id) {
  // Id-linked devices plus, for a typed broadcast, class-linked devices — deduplicated so a
  // device linked both ways is only touched once per press.
  const std::vector<std::string> devices = this->resolve_1w_target_devices_(info, src_id);
  // A known report moves nothing: reading the motors after it would only wake them (ADR 0080). Every other frame,
  // including one the hub does not know, is followed as a possible press. The log line names only a report that
  // reaches linked devices, so an unlinked remote's reports stay out of the log beyond the frame line.
  if (decisions::follow_for_linked_remote_frame(info) == decisions::LinkedRemoteFollow::NOTHING) {
    if (!devices.empty())
      ESP_LOGD(detail::TAG, "1W %s: report, linked devices are not read", src_id.c_str());
    return;
  }
  this->follow_press_on_devices_(info, devices);
  this->apply_mode_switch_(info, devices);
}

void IOHomeControlComponent::apply_mode_switch_(const OneWayFrameInfo &info, const std::vector<std::string> &devices) {
  // Whoever flipped the switch locked or freed the motors it is paired to right now, so the linked covers follow at
  // once instead of at the next answer to a command at automation priority.
  for (const auto &device_id : devices) {
    const IoDevice *dev = this->registry_.get(device_id);
    if (dev == nullptr || !detail::known_device_matches_entity_class(*dev, DeviceCapabilityClass::COVER))
      continue;
    this->set_automation_lock_(device_id, decisions::automation_lock_after(dev->automation_lock, info.mode_switch));
  }
}

void IOHomeControlComponent::follow_press_on_devices_(const OneWayFrameInfo &info,
                                                      const std::vector<std::string> &target_devices) {
  const bool is_stop = this->apply_optimistic_linked_state_(info, target_devices);
  this->schedule_device_polls_(target_devices, is_stop ? 0 : this->tuning_.remote_activity_poll_delay_ms);
  // After the polls: scheduling them restarts the tracking window, which drops the settle mark.
  if (is_stop) {
    for (const auto &device_id : target_devices) {
      const IoDevice *dev = this->registry_.get(device_id);
      if (dev != nullptr && !frame_type_mismatches(info, *dev))
        this->note_stop_reached_(device_id);
    }
  }
  // The polls just scheduled make the radio deaf to a press that starts while they run, so a
  // catch-up read of every linked device follows the burst when it is switched on (ADR 0080).
  if (!target_devices.empty() && this->tuning_.remote_activity_catchup_poll_ms != 0)
    this->poll_policy_.on_linked_remote_activity();
}

void IOHomeControlComponent::follow_own_oneway_command_(const OneWayCommandReport &report) {
  if (!decisions::follows_own_oneway_command(report.transmitted, report.wire.has_intent))
    return;
  // The identity's address is the source of its own frames, which is how its drives: are keyed. Only
  // those devices follow: a class-linked remote's devices are not this identity's to move.
  const std::vector<std::string> *driven = this->registry_.linked_devices(node_id_to_string(report.wire.src));
  if (driven != nullptr)
    this->follow_press_on_devices_(report.wire, *driven);
}

bool IOHomeControlComponent::apply_optimistic_linked_state_(const OneWayFrameInfo &info,
                                                            const std::vector<std::string> &device_ids) {
  if (!info.has_intent)
    return false;

  // A 1W tilt-only frame carries MP = 0xD200 alongside an absolute or relative FP3 tilt value.
  // It is not a plain STOP: let follow_press_on_devices_() wait remote_activity_poll_delay_ms
  // rather than polling mid-tilt.
  const bool is_tilt_only = info.main0 == POS_STOP && (info.has_tilt || info.has_relative_tilt);
  const bool is_stop = info.main0 == POS_STOP && !is_tilt_only;
  std::optional<float> target;
  if (!is_stop && !is_tilt_only) {
    // Combined position + tilt encodes 50% as 0x6400 (matching POS_FORCE_OPEN without FP3).
    if (info.has_tilt && info.main0 == POS_FORCE_OPEN && info.main1 == 0x00) {
      target = static_cast<float>(POS_FORCE_OPEN / POSITION_WIRE_SCALE);
    } else {
      target = oneway_intent_to_target(info.main0, info.main1);
    }
  }

  for (const auto &device_id : device_ids) {
    IoDevice *dev = this->registry_.get(device_id);
    if (dev != nullptr && frame_type_mismatches(info, *dev)) {
      continue;  // Type mismatch: still polled by schedule_device_polls_(), just not moved optimistically.
    }
    // Evidence first: the overlay calls below notify entity callbacks, and `dev` is not touched after
    // them. A STOP's own evidence rule is note_stop_reached_(), run by the caller after the polls.
    if (is_stop) {
      this->registry_.apply_optimistic_stop(device_id);
    } else if (target.has_value()) {
      // Unlike our own commands, this movement was really started by a remote the device heard, so
      // it is evidence of travel even where the optimistic overlay is disabled.
      if (dev != nullptr)
        note_moving_evidence(*dev, millis());
      this->registry_.apply_optimistic_target(device_id, *target);
    }
    if (info.has_tilt) {
      this->registry_.apply_optimistic_tilt(device_id, static_cast<float>(info.tilt_percent));
    }
  }
  return is_stop;
}

void IOHomeControlComponent::maybe_fire_sender_event_(const OneWayFrameInfo &info, bool linked,
                                                      const std::string &src_id) {
  if (!info.has_intent)
    return;
  // All overheard 1W traffic is DEBUG-logged regardless (see log_1w_remote_frame()); the HA event
  // additionally requires the sender to be on the `exposed_senders` allowlist, since 1W broadcasts
  // carry no ownership marker and this radio may overhear a neighbor's remote (or sensor) as
  // easily as the user's own. DEBUG-log the reason it did or didn't fire so a live log capture is
  // enough to diagnose a misconfigured allowlist vs. a disconnected API (or a build without one).
  const char *event_name = hub_event_name(HubEventKind::SENDER_EVENT);
  if (!this->hub_events_.wanted(HubEventKind::SENDER_EVENT)) {
    // A build without `api:` has no link to connect, so it says that instead of blaming a connection.
    if (NativeApiLink::available()) {
      ESP_LOGD(detail::TAG, "1W sender %s has intent but the API is not connected, skipping %s", src_id.c_str(),
               event_name);
    } else {
      ESP_LOGD(detail::TAG, "1W sender %s has intent but this build has no api:, skipping %s", src_id.c_str(),
               event_name);
    }
    return;
  }
  if (!this->oneway_receiver_.is_exposed(src_id)) {
    ESP_LOGD(detail::TAG, "1W sender %s has intent but is not in exposed_senders, skipping %s", src_id.c_str(),
             event_name);
    return;
  }
  ESP_LOGD(detail::TAG, "Firing %s for sender %s", event_name, src_id.c_str());
  this->hub_events_.emit(HubEventKind::SENDER_EVENT, detail::build_sender_event_data(info, linked));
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
    // rather than self-describing (see the offset comment at the top of this file), and our own
    // ack is not a report of the *last* command anyway — the settle poll a few seconds later is.
    if (trust_position) {
      const LastCommandRecord record = decode_last_command_record(frame, PRIVATE_RESPONSE_LAST_COMMAND_OFFSET);
      detail::apply_last_command_record(dev, record);
      detail::update_rain_limitation(id, dev, predicted_target, record.valid, millis());
      // Same reason as the record above: only a reply to a status poll is a status report.
      apply_battery_state(id, dev, frame);
      apply_heating_main_parameter(
          id, dev, std::span<const uint8_t>(frame.data + PRIVATE_RESPONSE_CURRENT_OFFSET, STATUS_MAIN_PARAMETER_SIZE));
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

/// @brief Log an overheard limitation request/reply decoded at DEBUG; any other frame is ignored.
static void log_overheard_limitation_read(const IoFrame &frame) {
  if (frame.cmd == CMD_LIMITATION_STATUS_REQ) {
    ESP_LOGD(detail::TAG, "rx %s", detail::describe_limitation_request(frame).c_str());
  } else if (frame.cmd == CMD_LIMITATION_STATUS_RESP) {
    ESP_LOGD(detail::TAG, "rx %s", detail::describe_limitation_reply(frame).c_str());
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

// A 1W remote broadcasts commands to a typed device-class address (e.g., "all awnings"). The frame is
// decoded for logging and the sender event, then follows linked_remotes handling, which may schedule
// a status poll for devices this remote controls. The order of the steps matters and is kept: see the
// comments inline.
void IOHomeControlComponent::handle_oneway_frame_(const IoFrame &frame, uint32_t now, int16_t rssi_dbm) {
  const std::string src_id = node_id_to_string(frame.src);

  // Any 1W frame means a remote is transmitting right now, duplicate or not — note it before the
  // duplicate filter so loop() keeps background polls off the radio for the rest of the burst. A
  // pairing-gesture sighting is remembered the same way, so a repeated gesture frame still refreshes
  // its timestamp (issue #27/#65; OneWayReceiver::note_frame() explains why the discovery
  // telemetry window alone does not catch it).
  this->oneway_receiver_.note_frame(frame, now, rssi_dbm);

  // Decode once and reuse for the duplicate key, logging and (when it carries a command intent) the
  // sender HA event, so a physical remote press (or sensor trigger) can drive automations directly.
  // The decode must happen *before* the duplicate filter: a move and a stop share the CMD_EXECUTE
  // command byte and are told apart only by the decoded intent, which is part of the key.
  const OneWayFrameInfo info = decode_1w_frame(frame);

  // Opt-in, receive-only 1W key adoption (oneway_key_adoption.cpp). Both calls sit after
  // the parse and before the duplicate filter so an add-controller broadcast is seen even when its
  // repeats would collapse into one logical press. Both self-gate on armed, so the disarmed
  // path is unchanged; they observe the frame rather than consuming it, and execution always
  // continues into the normal logging path below. Order matters only in that the class
  // observation must be recorded before an adoption can consume it.
  this->oneway_key_adoption_.record_observed_class(info);
  this->oneway_key_adoption_.try_adopt(frame);

  // 1W remotes repeat each command 4× across channels: one logical press per
  // remote and rolling sequence (or, without one, per remote+command+intent) reaches the steps below.
  if (!this->oneway_receiver_.is_new_press(frame, info, now))
    return;

  const std::vector<std::string> *linked = this->registry_.linked_devices(src_id);
  detail::log_1w_remote_frame(info, linked);
  this->maybe_fire_sender_event_(info, linked != nullptr && !linked->empty(), src_id);
  this->follow_linked_remote_press_(info, src_id);
  this->notify_oneway_press_subscribers_(info, src_id);
}

void IOHomeControlComponent::notify_oneway_press_subscribers_(const OneWayFrameInfo &info, const std::string &src_id) {
  if (!info.has_intent)
    return;
  for (const auto &subscription : this->oneway_press_subscriptions_) {
    if (std::find(subscription.senders.begin(), subscription.senders.end(), src_id) != subscription.senders.end())
      subscription.callback(info);
  }
}

void IOHomeControlComponent::on_overheard_frame(const IoFrame &frame, const RadioRxPacket & /*packet*/,
                                                int16_t rssi_dbm, uint32_t now) {
  // A data-transport frame of another controller that a wait of ours heard: a queued transfer read gives way to it.
  this->transfer_reader_.note_transfer_frame(frame, now);
  this->oneway_receiver_.keep_overheard(frame, now, rssi_dbm);
}

void IOHomeControlComponent::drain_overheard_oneway_frames_() {
  if (!this->oneway_receiver_.has_kept())
    return;
  KeptOneWayFrame kept;
  while (this->oneway_receiver_.pop_kept(kept))
    this->handle_oneway_frame_(kept.frame, kept.heard_ms, kept.rssi_dbm);
}

void IOHomeControlComponent::log_heard_controller_(const IoFrame &frame) {
  const std::string src_id = node_id_to_string(frame.src);
  if (!decisions::names_foreign_controller(frame, this->node_id_, this->registry_.get(src_id) != nullptr))
    return;
  if (!this->heard_sources_.should_log(frame.src, millis()))
    return;
  ESP_LOGI(detail::TAG, "Heard a request from %s: %s(0x%02X) to %s", src_id.c_str(), command_name(frame.cmd), frame.cmd,
           node_id_to_string(frame.dst).c_str());
}

void IOHomeControlComponent::handle_overheard_status_(const IoFrame &frame, uint8_t len) {
  const std::string src_id = node_id_to_string(frame.src);
  IoDevice *dev = this->get_device(src_id);
  if (dev == nullptr) {
    // Not from a device of ours: an ignored frame that stamps nothing; log_frame_issue() warns only when it is
    // addressed to this hub or a registered device.
    detail::log_frame_issue(this, this->node_id_, "rx", "unauthenticated_status_ignored", frame, len);
    return;
  }
  detail::update_link_health(*dev, this->radio_);
  const std::string dst_id = node_id_to_string(frame.dst);
  // A reply addressed to us reaches this point only outside an exchange (a late reply after the exchange gave up), so
  // it has its own wording and stays at DEBUG.
  const bool to_us = memcmp(frame.dst, this->node_id_, NODE_ID_SIZE) == 0;
  const uint32_t now = millis();
  if (!to_us && decisions::names_overheard_status(dev->last_overheard_named_ms, now)) {
    dev->last_overheard_named_ms = now != 0 ? now : 1;  // 0 means "never named"
    ESP_LOGI(
        detail::TAG,
        "Device %s answered another controller (%s): %s(0x%02X) not applied, only this hub's own reads set its state",
        src_id.c_str(), dst_id.c_str(), command_name(frame.cmd), frame.cmd);
    return;
  }
  ESP_LOGD(detail::TAG, "rx %s cmd=%s(0x%02X) src=%s dst=%s len=%u data_len=%u not applied",
           to_us ? "unsolicited_status" : "overheard_status", command_name(frame.cmd), frame.cmd, src_id.c_str(),
           dst_id.c_str(), len, frame.data_len);
}

void IOHomeControlComponent::process_received_packet_(const RadioRxPacket &packet) {
  IoFrame frame;
  if (!parse(packet.data, packet.len, frame)) {
    detail::log_component_capture(this->radio_, "parse_fail", packet.data, packet.len);
    return;
  }

  detail::log_component_capture(this->radio_, "parse_ok", packet.data, packet.len, &frame);

  // A data-transport frame of another controller to or from a device of ours: a queued transfer read gives way.
  this->transfer_reader_.note_transfer_frame(frame, millis());

  // === Key-extraction responder ("Recover System Key") ===
  // Runs before the exchange-internal drop below: a hub-issued 0x3C challenging our own 0x37 is
  // addressed to us and is ours to answer (key_extraction_responder.cpp). Self-gated on armed + our
  // throwaway ID: try_handle_frame() returns false immediately whenever it doesn't apply (disarmed,
  // or any command other than 0x28/0x2C/0x31/0x32/0x36/0x3C), so running it first matters only for
  // frames that both this call and the is_exchange_internal_command() check below would take,
  // i.e. only 0x3C/0x3D (that predicate's entire domain, decisions_exchange.h).
  if (this->key_extraction_.try_handle_frame(frame, packet.freq_hz))
    return;

  // Exchange-internal frames (0x3C challenge request, 0x3D challenge response) belonging to
  // *another* controller's authenticated exchange carry no extractable status data for a passive
  // observer — skip silently. They remain visible in io_capture (stage=parse_ok).
  // A registered device's challenge to another controller may still warrant a poll of our own
  // (note_foreign_challenge_()); its content is never applied.
  if (decisions::is_exchange_internal_command(frame.cmd)) {
    this->note_foreign_challenge_(frame);
    return;
  }

  if ((frame.ctrl0 & CTRL0_PROTOCOL_1W) != 0) {
    this->handle_oneway_frame_(frame, millis(), this->radio_->get_last_capture().rssi_or_unknown());
    return;
  }

  // A request overheard on air: name its sender, so a user can press a button on a controller and read its node ID
  // for the pull_key action (ADR 0130). Each source at most once per HeardSourceLog::INTERVAL_MS.
  this->log_heard_controller_(frame);

  // Limitation reads between other parties (a KLF 200 polling a window) are only rendered, so a
  // passive monitor's log shows what they asked and answered. Nothing is applied -- the sender's
  // key is unproven (ADR 0022) -- and the frame continues into the normal handling below.
  log_overheard_limitation_read(frame);

  if (frame.cmd == CMD_STATUS_UPDATE && memcmp(frame.dst, this->node_id_, NODE_ID_SIZE) == 0) {
    if (this->authenticate_request_(frame, packet.freq_hz)) {
      IoFrame resp;
      if (!create_status_update_resp(resp, this->node_id_, frame.src)) {
        detail::log_frame_issue(this, this->node_id_, "rx", "ack_build_failed", frame, packet.len);
        return;
      }
      // Device-originated updates may arrive while the sender and receiver are not aligned on the
      // same hop channel anymore. Broadcasting the ACK across all three IO-homecontrol channels
      // matched the behavior of real controllers and made updates reliable in practice. The channel
      // the exchange ran on goes first: the device is listening there, and in #163 a motor whose
      // exchange ran on CH3 got its acknowledgement last and re-sent its challenge answer once.
      const uint16_t ack_preamble = this->radio_->response_preamble();
      const auto ack_order = decisions::status_update_ack_channel_order(packet.freq_hz);
      this->transmit_frame_(resp, ack_order[0], ack_preamble);
      this->transmit_frame_(resp, ack_order[1], ack_preamble);
      this->transmit_frame_(resp, ack_order[2], ack_preamble);
      this->update_device_status_(frame);
    } else {
      detail::log_frame_issue(this, this->node_id_, "rx", "auth_failed", frame, packet.len);
    }
    return;
  }

  // A device event report from a registered device is recorded whoever it is addressed to, before
  // anything below can treat it as someone else's traffic (a 0x71 to another controller, a 0x70 for
  // act_on_overheard_request_()). Recording only: nothing is transmitted, no state is touched.
  if (this->record_if_device_event_(frame, /*reached_unhandled_fallback=*/false))
    return;

  if (frame.cmd == CMD_PRIVATE_RESP || frame.cmd == CMD_STATUS_UPDATE) {
    // Passive receive mode can still observe replies/status from other exchanges (another
    // controller sharing a device, or an attacker who knows the device's node ID -- node IDs
    // travel in the clear, see README.md's "Reporting Unsupported Devices"). Nothing here proves
    // the frame's source currently holds the system key, so its content is never applied -- see
    // ADR 0022. Only the sender's link health is stamped (ADR 0131); state stays as it is until this hub's
    // own next authenticated poll corrects it.
    this->handle_overheard_status_(frame, packet.len);
    return;
  }

  // A device telling the hub's own node id that a register changed (ADR 0151): a hint for a read, never applied.
  if (this->read_after_pushed_register_write_(frame))
    return;

  // A frame of another controller to one of our registered devices, or from a linked 2W
  // controller: act_on_overheard_request_() decides whether it warrants a poll of our own.
  if (this->act_on_overheard_request_(frame))
    return;

  detail::log_frame_issue(this, this->node_id_, "rx", "unhandled_cmd", frame, packet.len);

  this->record_if_device_event_(frame, /*reached_unhandled_fallback=*/true);

  // If the command is not in our known set AND the frame was addressed to our hub, it may be a
  // protocol extension we should support — ask the user to report it. Frames merely overheard
  // between other devices (not addressed to us) are still logged above at debug level, but do
  // not warrant a warning: we are not a party to that exchange, so there is nothing to add.
  const bool addressed_to_us = memcmp(frame.dst, this->node_id_, NODE_ID_SIZE) == 0;
  if (addressed_to_us && std::strcmp(command_name(frame.cmd), "UNKNOWN_CMD") == 0) {
    const std::string src_id = node_id_to_string(frame.src);
    ESP_LOGW(detail::TAG,
             "Received unknown command 0x%02X from %s. "
             "If you see this repeatedly, please file a GitHub issue with this command ID, "
             "your device model, and the log context so protocol support can be extended.",
             frame.cmd, src_id.c_str());
  }
}

}  // namespace home_io_control
}  // namespace esphome