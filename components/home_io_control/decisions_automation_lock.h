#pragma once

/// @file decisions_automation_lock.h
/// @brief How a command to a device ended (CommandAnswer), and the pure rules that read it: a cover's automation lock
/// after a command at automation priority, the flip of an A/M switch or the answer to the priority-level read, a heater
/// write step's result and the report of a queued cover operation.
/// @ingroup hioc_hub
///
/// Inline, stateless helpers, testable without radio hardware or timing.

#include "cover_operation_report.h"
#include "heater_write_request.h"
#include "proto_codecs.h"
#include "proto_constants.h"
#include "device_model.h"
#include "proto_frame.h"

#include <cstdint>

namespace esphome {
namespace home_io_control {

/// @brief How a command (CMD_EXECUTE) to a device ended.
struct CommandAnswer {
  /// @brief The six ends a command can have.
  enum class Kind : uint8_t {
    NONE,         ///< Sent and not answered.
    UNCONFIRMED,  ///< The device challenged it and never closed the exchange.
    TAKEN,        ///< The device closed the exchange with a reply.
    LIMITED,      ///< The device closed the exchange with a reply that says it kept to a limit of its own
                  ///< (decisions::execute_reply_limit_result()): delivered and answered like TAKEN, but the device
                  ///< did not do what the command asked.
    REFUSED,      ///< The device refused with CMD_ERROR_RESP.
    NOT_STARTED,  ///< The hub did not send the command: the device is unknown or the hub is not set up, the
                  ///< operation's guard rejected the device, or the frame could not be built. Nothing went
                  ///< out, and the end says nothing about the device.
  };
  Kind kind{Kind::NONE};
  uint8_t result_code{0};  ///< REFUSED: the refusal's result byte (0 for a refusal without one). LIMITED: the
                           ///< reply's result code in the form a refusal carries it
                           ///< (RESULT_PARAMETER_LIMITATION_ADJUSTMENT), so both name one table. 0 otherwise.
  RainOpeningWay way{RainOpeningWay::NONE};  ///< An open in rain: which way it went. NONE for every other command.

  /// @return True when the device closed the exchange with a reply: taken, or kept to its limit.
  [[nodiscard]] bool replied() const { return this->kind == Kind::TAKEN || this->kind == Kind::LIMITED; }

  /// @return True when the command counts as delivered: answered with a reply (taken or kept to a limit), or
  ///         challenged and never closed.
  [[nodiscard]] bool accepted() const { return this->replied() || this->kind == Kind::UNCONFIRMED; }
};

namespace decisions {

/// @brief The automation lock after a command at automation priority was answered.
///
/// A reply says the device takes such commands, also one that says the device kept to a limit of its own (the
/// priority was accepted); a refusal for its priority says it does not. Everything else keeps
/// the lock: no answer, a refusal for another reason, and an exchange that was challenged but never closed. The
/// device of the last one may never have received the hub's challenge answer, and then it neither moved nor refused.
/// @param current The lock as known so far.
/// @param answer How the command ended.
[[nodiscard]] inline AutomationLock automation_lock_after(AutomationLock current, const CommandAnswer &answer) {
  if (answer.replied())
    return AutomationLock::FREE;
  if (answer.kind == CommandAnswer::Kind::REFUSED && is_priority_lock_result(answer.result_code))
    return AutomationLock::LOCKED;
  return current;
}

/// @brief The automation lock after a linked A/M switch was heard: M locks the covers it is paired to, A frees them.
/// A frame that is no A/M report, or one with a state not seen before, keeps the lock.
/// @param current The lock as known so far.
/// @param flip The switch state the frame carries.
[[nodiscard]] inline AutomationLock automation_lock_after(AutomationLock current, OneWayModeSwitch flip) {
  switch (flip) {
    case OneWayModeSwitch::MANUAL:
      return AutomationLock::LOCKED;
    case OneWayModeSwitch::AUTO:
      return AutomationLock::FREE;
    case OneWayModeSwitch::NONE:
    case OneWayModeSwitch::UNKNOWN:
      break;
  }
  return current;
}

/// @brief What a device's answer to the priority-level read says about its automation lock (ADR 0156).
enum class PriorityLockAnswer : uint8_t {
  NONE,         ///< No answer.
  LOCKED,       ///< A CMD_PRIORITY_LEVEL_RESP with data: the device holds a lock at the level asked.
  FREE,         ///< `FE 05`: the device holds no lock at that level.
  UNSUPPORTED,  ///< `FE 08` or `FE 40`: the device does not offer the request at all.
  OTHER,        ///< Any other answer: it says nothing about the lock.
};

/// @brief Classify a device's answer to the priority-level read (CMD_PRIORITY_LEVEL_REQ at automation priority).
///
/// A CMD_PRIORITY_LEVEL_RESP with at least one data byte says the device holds a lock at the level asked; no data byte
/// is read (what holds the lock and for how long is not decoded). `FE 05` (RESULT_CODE_0_STATE_DONE, with no more
/// data) is what motors with no lock answer. `FE 08` (RESULT_COMMAND_UNKNOWN) and `FE 40`
/// (RESULT_PRIORITY_SERVICE_NOT_SUPPORTED) say the device has no such request. Every other frame, including a
/// priority-level answer without data and an error answer such as `FE 06` or `FE 38`, says nothing about the lock.
/// @param reply The device's reply, or null when none arrived.
[[nodiscard]] inline PriorityLockAnswer priority_lock_answer(const IoFrame *reply) {
  if (reply == nullptr)
    return PriorityLockAnswer::NONE;
  if (reply->cmd == CMD_PRIORITY_LEVEL_RESP)
    return reply->data_len >= 1 ? PriorityLockAnswer::LOCKED : PriorityLockAnswer::OTHER;
  if (reply->cmd != CMD_ERROR_RESP || reply->data_len == 0)
    return PriorityLockAnswer::OTHER;
  switch (reply->data[0]) {
    case RESULT_CODE_0_STATE_DONE:
      return reply->data_len == 1 ? PriorityLockAnswer::FREE : PriorityLockAnswer::OTHER;
    case RESULT_COMMAND_UNKNOWN:
    case RESULT_PRIORITY_SERVICE_NOT_SUPPORTED:
      return PriorityLockAnswer::UNSUPPORTED;
    default:
      return PriorityLockAnswer::OTHER;
  }
}

/// @brief The automation lock after the priority-level read was answered: LOCKED and FREE set it, every other answer
/// keeps it.
/// @param current The lock as known so far.
/// @param answer What the answer said.
[[nodiscard]] inline AutomationLock automation_lock_after(AutomationLock current, PriorityLockAnswer answer) {
  switch (answer) {
    case PriorityLockAnswer::LOCKED:
      return AutomationLock::LOCKED;
    case PriorityLockAnswer::FREE:
      return AutomationLock::FREE;
    case PriorityLockAnswer::NONE:
    case PriorityLockAnswer::UNSUPPORTED:
    case PriorityLockAnswer::OTHER:
      break;
  }
  return current;
}

/// @brief How a heater write step that went through the hub's execute operation ended, from the command's answer.
/// @param answer How the hub's execute operation ended.
/// @return ACCEPTED for an accepted answer; NOT_SENT when the hub sent nothing (CommandAnswer::Kind::NOT_STARTED);
///         NOT_ACKNOWLEDGED for every other end (no answer, a refusal by the device). A reply that says the device
///         kept to a limit is accepted, as every reply is.
[[nodiscard]] inline HeaterWriteStepResult heater_step_result_of(const CommandAnswer &answer) {
  if (answer.accepted())
    return HeaterWriteStepResult::ACCEPTED;
  return answer.kind == CommandAnswer::Kind::NOT_STARTED ? HeaterWriteStepResult::NOT_SENT
                                                         : HeaterWriteStepResult::NOT_ACKNOWLEDGED;
}

/// @brief The report of a queued cover operation from the answer the hub's execute operation got.
/// @param ticket The ticket of the operation.
/// @param answer How the command ended.
/// @return The report: NO_ANSWER for a command that was sent and not answered (CommandAnswer::Kind::NONE), NOT_SENT
///         when the hub sent nothing (CommandAnswer::Kind::NOT_STARTED), the other kinds under their own name; the
///         result code for a refusal and for a reply that kept to a limit; the way of an open in rain as it is.
[[nodiscard]] inline CoverOperationReport cover_operation_report_of(uint32_t ticket, const CommandAnswer &answer) {
  CoverOperationReport report{.ticket = ticket, .way = answer.way};
  switch (answer.kind) {
    case CommandAnswer::Kind::TAKEN:
      report.outcome = CoverOperationOutcome::TAKEN;
      break;
    case CommandAnswer::Kind::UNCONFIRMED:
      report.outcome = CoverOperationOutcome::UNCONFIRMED;
      break;
    case CommandAnswer::Kind::LIMITED:
      report.outcome = CoverOperationOutcome::LIMITED;
      report.result_code = answer.result_code;
      break;
    case CommandAnswer::Kind::REFUSED:
      report.outcome = CoverOperationOutcome::REFUSED;
      report.result_code = answer.result_code;
      break;
    case CommandAnswer::Kind::NOT_STARTED:
      report.outcome = CoverOperationOutcome::NOT_SENT;
      break;
    case CommandAnswer::Kind::NONE:
      report.outcome = CoverOperationOutcome::NO_ANSWER;
      break;
  }
  return report;
}

}  // namespace decisions
}  // namespace home_io_control
}  // namespace esphome
