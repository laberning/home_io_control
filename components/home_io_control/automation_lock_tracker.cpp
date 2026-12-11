/// @file automation_lock_tracker.cpp
/// @brief The automation lock of a cover: the state, the priority-level read and its schedule.
/// @ingroup hioc_hub
///
/// See automation_lock_tracker.h.

#include "automation_lock_tracker.h"

#include "decisions_automation_lock.h"
#include "entity_helpers.h"
#include "log_helpers.h"
#include "proto_commands.h"
#include "proto_constants.h"
#include "proto_device_model.h"

#include "esphome/core/hal.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"

#include <cinttypes>

namespace esphome {
namespace home_io_control {

AutomationLockTracker::AutomationLockTracker(const uint8_t *node_id, const bool *initialized, RadioDriver *const *radio,
                                             DeviceRegistry &registry, PeriodicPollPolicy &policy,
                                             AutomationLockTrackerHub hub)
    : node_id_(node_id),
      initialized_(initialized),
      radio_(radio),
      registry_(registry),
      policy_(policy),
      hub_(std::move(hub)) {}

// === The lock ===

void AutomationLockTracker::automatic_move_answered(const std::string &device_id, const CommandAnswer &answer) {
  if (const IoDevice *dev = this->registry_.get(device_id); dev != nullptr) {
    // A read that said free is the latest word on the lock until a move is answered: a refusal for priority right
    // after it is a contradiction, and the device is not asked again (ADR 0156).
    const bool refused_for_priority =
        answer.kind == CommandAnswer::Kind::REFUSED && is_priority_lock_result(answer.result_code);
    if (answer.replied() || refused_for_priority) {
      const bool read_said_free = this->read_said_free_.erase(device_id) > 0;
      if (read_said_free && refused_for_priority) {
        ESP_LOGW(detail::TAG,
                 "Device %s refused an automatic move for its priority although its lock read said free; not reading "
                 "its lock again until restart",
                 device_id.c_str());
        this->end_reads_(device_id);
      }
    }
    this->set_lock(device_id, decisions::automation_lock_after(dev->automation_lock, answer));
  }
}

void AutomationLockTracker::set_lock(const std::string &device_id, AutomationLock lock) {
  IoDevice *dev = this->registry_.get(device_id);
  if (dev == nullptr || dev->automation_lock == lock)
    return;
  ESP_LOGI(detail::TAG, "Device %s: automation lock %s", device_id.c_str(),
           lock == AutomationLock::LOCKED ? "on" : "off");
  dev->automation_lock = lock;
  this->read_said_free_.erase(device_id);
  this->follow_schedule_(device_id, lock);
  this->registry_.notify(device_id);
}

// === The read ===

void AutomationLockTracker::read(const std::string &device_id) {
  IoDevice *dev = this->registry_.get(device_id);
  if (dev == nullptr || !dev->automation_lock_read || !*this->initialized_ || this->reads_ended(device_id))
    return;
  // A moving cover is left alone like every periodic poll; asking again soon is cheaper than a whole interval. Not an
  // unanswered read.
  if (!effective_is_stopped(*dev)) {
    ESP_LOGD(detail::TAG, "Device %s: lock read deferred, device is moving", device_id.c_str());
    this->policy_.defer(device_id, PERIODIC_POLL_MOVING_RETRY_MS, millis());
    return;
  }
  IoFrame request;
  if (!create_priority_level_request(request, this->node_id_, dev->node_id, dev->low_power, ACEI_LEVEL_AUTO_DEFAULT))
    return;
  IoFrame response;
  const RequestResult result = this->hub_.exchange(device_id, request, response, PERIODIC_POLL_MAX_TRIES);
  dev = this->registry_.get(device_id);
  if (dev == nullptr)
    return;
  const bool replied = result == RequestResult::REPLY || result == RequestResult::ERROR_REPLY;
  if (replied) {
    // The device transmitted, whatever it said: stamp link health the way the status path does.
    detail::update_link_health(*dev, *this->radio_);
    this->policy_.on_poll_succeeded(device_id);
    this->read_answered_.insert(device_id);
    this->registry_.notify(device_id);
  }
  this->apply_answer_(device_id, decisions::priority_lock_answer(replied ? &response : nullptr));
}

void AutomationLockTracker::apply_answer_(const std::string &device_id, decisions::PriorityLockAnswer answer) {
  const IoDevice *dev = this->registry_.get(device_id);
  if (dev == nullptr)
    return;
  PeriodicPollPolicy &schedule = this->policy_;
  switch (answer) {
    case decisions::PriorityLockAnswer::LOCKED:
    case decisions::PriorityLockAnswer::FREE:
      this->set_lock(device_id, decisions::automation_lock_after(dev->automation_lock, answer));
      if (answer == decisions::PriorityLockAnswer::FREE) {
        // After set_lock(), which forgets the mark on a change of the lock; a lock that was free already changes
        // nothing there.
        this->read_said_free_.insert(device_id);
        schedule.stop(device_id);
      }
      break;
    case decisions::PriorityLockAnswer::UNSUPPORTED:
      ESP_LOGW(detail::TAG,
               "Device %s does not answer the lock read; not asking again until restart. Its Automation Locked sensor "
               "follows refused moves and heard A/M switch flips only",
               device_id.c_str());
      this->end_reads_(device_id);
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
      } else if (!this->read_answered_.contains(device_id) &&
                 schedule.get_failures(device_id) >= PERIODIC_POLL_FAILURES_BEFORE_UNKNOWN) {
        // A cover that never answered is no use to ask hourly; one that did stays on the schedule while it is locked.
        ESP_LOGI(detail::TAG, "Device %s never answered the lock read; not asking again until restart",
                 device_id.c_str());
        this->end_reads_(device_id);
      }
      break;
  }
}

// === The schedule ===

void AutomationLockTracker::begin_reads(const std::string &device_id) {
  const IoDevice *dev = this->registry_.get(device_id);
  if (dev == nullptr || !dev->automation_lock_read || this->reads_ended(device_id) ||
      this->policy_.get_interval(device_id) != 0)
    return;
  this->policy_.set_interval(device_id, AUTOMATION_LOCK_READ_INTERVAL_MS, millis(), random_uint32());
}

void AutomationLockTracker::follow_schedule_(const std::string &device_id, AutomationLock lock) {
  const IoDevice *dev = this->registry_.get(device_id);
  if (dev == nullptr || !dev->automation_lock_read || this->reads_ended(device_id))
    return;
  PeriodicPollPolicy &schedule = this->policy_;
  if (lock == AutomationLock::FREE) {
    schedule.stop(device_id);
  } else if (lock == AutomationLock::LOCKED) {
    // The boot read that is still waiting gives way to the hourly one: the lock is known now.
    if (schedule.get_interval(device_id) == 0)
      schedule.set_interval(device_id, AUTOMATION_LOCK_READ_INTERVAL_MS, millis(), random_uint32());
    schedule.restart_interval(device_id, millis(), random_uint32());
  }
}

void AutomationLockTracker::end_reads_(const std::string &device_id) {
  this->reads_ended_.insert(device_id);
  this->policy_.stop(device_id);
}

}  // namespace home_io_control
}  // namespace esphome
