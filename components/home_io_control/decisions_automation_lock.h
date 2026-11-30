#pragma once

/// @file decisions_automation_lock.h
/// @brief Pure rules for a cover's automation lock: what the answer to a command at automation priority and the flip
/// of an A/M switch say about it.
/// @ingroup hioc_hub
///
/// Inline, stateless helpers, testable without radio hardware or timing.

#include "proto_codecs.h"
#include "proto_constants.h"
#include "proto_device_model.h"

#include <cstdint>

namespace esphome {
namespace home_io_control {

/// @brief How a command (CMD_EXECUTE) to a device ended.
struct CommandAnswer {
  /// @brief The five ends a command can have.
  enum class Kind : uint8_t {
    NONE,         ///< Not sent, or sent and not answered.
    UNCONFIRMED,  ///< The device challenged it and never closed the exchange.
    TAKEN,        ///< The device closed the exchange with a reply.
    REFUSED,      ///< The device refused with CMD_ERROR_RESP.
    NOT_STARTED,  ///< The hub did not start the exchange, because other radio work was running (ADR 0141): nothing
                  ///< was sent, and the end says nothing about the device.
  };
  Kind kind{Kind::NONE};
  uint8_t result_code{0};  ///< The refusal's result byte; 0 for every other kind and for a refusal without one.

  /// @return True when the command counts as delivered: taken, or challenged and never closed.
  [[nodiscard]] bool accepted() const { return this->kind == Kind::TAKEN || this->kind == Kind::UNCONFIRMED; }
};

namespace decisions {

/// @brief The automation lock after a command at automation priority was answered.
///
/// A reply says the device takes such commands, a refusal for its priority says it does not. Everything else keeps
/// the lock: no answer, a refusal for another reason, and an exchange that was challenged but never closed. The
/// device of the last one may never have received the hub's challenge answer, and then it neither moved nor refused.
/// @param current The lock as known so far.
/// @param answer How the command ended.
[[nodiscard]] inline AutomationLock automation_lock_after(AutomationLock current, const CommandAnswer &answer) {
  if (answer.kind == CommandAnswer::Kind::TAKEN)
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

}  // namespace decisions
}  // namespace home_io_control
}  // namespace esphome
