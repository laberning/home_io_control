#pragma once

/// @file automation_lock_tracker.h
/// @brief Whether a cover's automations are locked: the Automation Locked state, the priority-level read that asks the
/// motor, and the schedule of that read.
/// @ingroup hioc_hub
///
/// AutomationLockTracker is the one place that changes IoDevice::automation_lock. Four things feed it: the answer to a
/// move at automation priority (automatic_move_answered()), a heard A/M switch flip (set_lock()), the answer to its own
/// priority-level read (read(), ADR 0156) and the boot of a cover that declares `automation_lock: true`
/// (begin_reads()). The pure rules (what an answer means for the lock, what a read's answer asks of the schedule) are
/// in decisions_automation_lock.h; this class does the I/O half: it sends the read, keeps the schedule of the reads in
/// step with the lock and remembers, for this boot, which covers ended their reads, answered one, or got a read that
/// said free.
///
/// The hub keeps the queue entry of a due read and the due-poll row; the tracker reaches the exchange bookkeeping
/// through AutomationLockTrackerHub, one injected call, and includes no hub header. The schedule itself is the
/// PeriodicPollPolicy the hub hands in.

#include "decisions_automation_lock.h"
#include "device_registry.h"
#include "hub_exchange.h"
#include "periodic_poll_policy.h"
#include "proto_device_model.h"
#include "proto_frame.h"
#include "radio_interface.h"

#include <cstdint>
#include <functional>
#include <set>
#include <string>
#include <utility>

namespace esphome {
namespace home_io_control {

/// @brief The hub capability an AutomationLockTracker needs, injected by the hub in its initializer list.
struct AutomationLockTrackerHub {
  /// Runs one authenticated request on the command channel with the hub's exchange bookkeeping, but schedules no
  /// status-poll backoff and logs no warning for silence. An error reply is the answer to the request, not a fault: it
  /// is returned as RequestResult::ERROR_REPLY and never becomes the device's last result. @p max_tries is the attempt
  /// cap. Returns how the exchange ended; @p response is valid for REPLY and ERROR_REPLY.
  std::function<RequestResult(const std::string &device_id, const IoFrame &request, IoFrame &response,
                              uint8_t max_tries)>
      exchange;
};

/// @brief Keeps the automation lock of covers: sets it, reads it from the motor and schedules the reads.
///
/// Non-copyable: it holds references into hub members.
/// @ingroup hioc_hub
class AutomationLockTracker {
 public:
  /// @param node_id      Controller 3-byte node ID, owned by the hub.
  /// @param initialized  Pointer to the hub's initialized flag.
  /// @param radio        Pointer to the hub's radio pointer (read per call, so a later assignment is seen); link
  ///                     health stamps.
  /// @param registry     Device registry for device lookups and entity notification.
  /// @param policy       The schedule of the priority-level reads, by device id.
  /// @param hub          The injected hub call.
  AutomationLockTracker(const uint8_t *node_id, const bool *initialized, RadioDriver *const *radio,
                        DeviceRegistry &registry, PeriodicPollPolicy &policy, AutomationLockTrackerHub hub);

  AutomationLockTracker(const AutomationLockTracker &) = delete;
  AutomationLockTracker &operator=(const AutomationLockTracker &) = delete;

  // === The lock ===

  /// Set IoDevice::automation_lock and notify subscribers; nothing happens when it already has that value. A change
  /// also forgets a priority-level read that said free and moves the cover's hourly read (see the schedule rules of
  /// the reads below).
  /// @param device_id Target device ID.
  /// @param lock The new value.
  void set_lock(const std::string &device_id, AutomationLock lock);

  /// Take in how a move at automation priority was answered (ActuatorControllerHub::automatic_move_answered): a refusal
  /// for priority right after a read that said free ends the lock reads of the device (ADR 0156), and the answer sets
  /// IoDevice::automation_lock (decisions::automation_lock_after()).
  /// @param device_id Target device ID.
  /// @param answer How the move ended.
  void automatic_move_answered(const std::string &device_id, const CommandAnswer &answer);

  // === The read ===

  /// The priority-level read (REQUEST_PRIORITY_LOCK): ask the cover for a lock at the level automatic moves use and
  /// set the Automation Locked sensor from the answer (decisions::priority_lock_answer(), ADR 0156). A cover that is
  /// not opted in, whose reads have ended or that is moving is not asked (a moving one is asked again soon, not
  /// counted). An error answer to the request is no fault: it never reaches the device's last result.
  ///
  /// The answer is folded into the sensor and the schedule: LOCKED and FREE set the lock (FREE also takes the cover off
  /// the hourly schedule), UNSUPPORTED ends the reads with one warning, OTHER keeps the lock and the hourly read of a
  /// locked cover and takes any other cover off the schedule until its lock turns on, NONE asks once more after
  /// PERIODIC_POLL_MISS_RETRY_MS and ends the reads after PERIODIC_POLL_FAILURES_BEFORE_UNKNOWN unanswered reads when
  /// no answer ever came in this boot.
  /// @param device_id Cover whose lock is read.
  void read(const std::string &device_id);

  /// Put a cover's lock reads on the schedule for boot: the first one at the polls' random first delay. Nothing
  /// happens for a cover that is not opted in, whose reads have ended or that is on the schedule already.
  /// @param device_id Cover that declares `automation_lock: true`.
  void begin_reads(const std::string &device_id);

  /// Whether a cover's lock reads ended in this boot. read(), begin_reads() and the schedule rules ask it before they
  /// touch a cover; it is public so the end of the reads is observable without reaching into the tracker.
  /// @param device_id Cover to look up.
  /// @return true when the reads ended (not supported, silent, or contradicted by a refused move); nothing puts them
  ///         back until the next boot.
  [[nodiscard]] bool reads_ended(const std::string &device_id) const { return this->reads_ended_.contains(device_id); }

 private:
  /// Fold the end of a priority-level read into the sensor and the schedule; see read().
  /// @param device_id Cover that was asked.
  /// @param answer What the answer said.
  void apply_answer_(const std::string &device_id, decisions::PriorityLockAnswer answer);

  /// Keep the hourly schedule of a cover's lock reads in step with its Automation Locked sensor: a lock that turns on
  /// starts the hourly read (one jittered hour from now), a lock that turns off removes it. Nothing happens for a cover
  /// that is not opted in or whose reads have ended.
  /// @param device_id Cover whose lock changed.
  /// @param lock The new lock.
  void follow_schedule_(const std::string &device_id, AutomationLock lock);

  /// End a cover's lock reads until the next boot: off the schedule, and nothing puts them back.
  /// @param device_id Cover whose reads end.
  void end_reads_(const std::string &device_id);

  const uint8_t *node_id_;        ///< Controller node ID, owned by the hub.
  const bool *initialized_;       ///< The hub's initialized flag.
  RadioDriver *const *radio_;     ///< The hub's radio pointer, for link-health stamps.
  DeviceRegistry &registry_;      ///< Device records and entity notification.
  PeriodicPollPolicy &policy_;    ///< The schedule of the priority-level reads, by device id.
  AutomationLockTrackerHub hub_;  ///< The injected hub call.
  /// Covers whose lock reads ended in this boot (not supported, silent, or contradicted by a refused move).
  std::set<std::string> reads_ended_;
  /// Covers that answered a lock read in this boot, with any frame: a cover that did is no silent one.
  std::set<std::string> read_answered_;
  /// Covers whose latest observation of the lock is a read that said free, until the next automatic move or a change
  /// of the lock: a refusal for priority right after it contradicts the read.
  std::set<std::string> read_said_free_;
};

}  // namespace home_io_control
}  // namespace esphome
