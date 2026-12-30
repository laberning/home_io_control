/// @file operation_queue.cpp
/// @brief OperationQueue implementation.
/// @ingroup hioc_hub

#include "operation_queue.h"

#include <algorithm>

namespace esphome {
namespace home_io_control {

bool OperationQueue::is_background_op(PendingOperationType t) {
  return t == PendingOperationType::REQUEST_STATUS || t == PendingOperationType::REQUEST_NAME ||
         t == PendingOperationType::REQUEST_DEVICE_READING || t == PendingOperationType::REQUEST_PRIORITY_LOCK ||
         t == PendingOperationType::REQUEST_PRODUCT_CHECK;
}

void OperationQueue::push_control_(PendingOperation op) {
  // The stale-poll drop assumes `device_id` names a device whose reply will supersede the poll.
  // For the ONEWAY_* types it names a controller identity instead, and a 1W command produces no
  // reply to supersede anything — so a handle that happened to match a device ID would silently
  // cancel that device's status poll. Exclude them rather than rely on the two namespaces never
  // colliding. A heater write names a device, but its read-back covers only the registers it wrote, while the
  // heater's poll reads others: the waiting poll stays.
  const bool supersedes_status_poll =
      op.type != PendingOperationType::ONEWAY_COMMAND && op.type != PendingOperationType::ONEWAY_POSITION &&
      op.type != PendingOperationType::ONEWAY_TILT && op.type != PendingOperationType::ONEWAY_ENROLL &&
      op.type != PendingOperationType::ONEWAY_UNENROLL && op.type != PendingOperationType::HEATER_WRITE;
  if (supersedes_status_poll) {
    queue_.erase(std::remove_if(queue_.begin(), queue_.end(),
                                [&op](const PendingOperation &existing) {
                                  return existing.type == PendingOperationType::REQUEST_STATUS &&
                                         existing.device_id == op.device_id;
                                }),
                 queue_.end());
  }
  auto it =
      std::find_if(queue_.begin(), queue_.end(), [](const PendingOperation &o) { return is_background_op(o.type); });
  queue_.insert(it, std::move(op));
}

bool OperationQueue::enqueue_set_position(const std::string &device_id, uint8_t position) {
  for (auto &op : queue_) {
    if (op.type == PendingOperationType::SET_TILT && op.device_id == device_id) {
      // SET_TILT stores tilt in op.position (the only field available on standalone tilt ops).
      uint8_t const pending_tilt = op.position;
      op.type = PendingOperationType::SET_POSITION_AND_TILT;
      op.position = position;
      op.tilt = pending_tilt;
      return true;
    }
  }
  push_control_({PendingOperationType::SET_POSITION, device_id, position});
  return false;
}

bool OperationQueue::enqueue_set_tilt(const std::string &device_id, uint8_t tilt_percent) {
  for (auto &op : queue_) {
    if (op.type == PendingOperationType::SET_POSITION && op.device_id == device_id) {
      op.type = PendingOperationType::SET_POSITION_AND_TILT;
      op.tilt = tilt_percent;
      // op.position already holds the correct position from the original SET_POSITION enqueue.
      return true;
    }
  }
  push_control_({PendingOperationType::SET_TILT, device_id, tilt_percent});
  return false;
}

void OperationQueue::enqueue_set_position_and_tilt(const std::string &device_id, uint8_t position,
                                                   uint8_t tilt_percent) {
  push_control_({PendingOperationType::SET_POSITION_AND_TILT, device_id, position, tilt_percent});
}

uint32_t OperationQueue::push_ticketed_control_(PendingOperation op) {
  op.ticket = this->next_ticket_();
  const uint32_t ticket = op.ticket;
  push_control_(std::move(op));
  return ticket;
}

uint32_t OperationQueue::enqueue_set_position_automatic(const std::string &device_id, uint8_t position) {
  return this->push_ticketed_control_({PendingOperationType::SET_POSITION_AUTOMATIC, device_id, position});
}

uint32_t OperationQueue::enqueue_device_command(const std::string &device_id, CoverCommand cmd) {
  PendingOperation op{};
  op.type = PendingOperationType::DEVICE_COMMAND;
  op.device_id = device_id;
  op.command = cmd;
  return this->push_ticketed_control_(std::move(op));
}

uint32_t OperationQueue::ticket_after(uint32_t last) {
  const uint32_t next = last + 1U;
  return next == 0U ? 1U : next;
}

uint32_t OperationQueue::next_ticket_() {
  this->last_ticket_ = ticket_after(this->last_ticket_);
  return this->last_ticket_;
}

uint32_t OperationQueue::enqueue_oneway_command(const std::string &controller_id, CoverCommand cmd) {
  PendingOperation op{};
  op.type = PendingOperationType::ONEWAY_COMMAND;
  op.device_id = controller_id;
  op.command = cmd;
  return this->push_ticketed_control_(std::move(op));
}

uint32_t OperationQueue::enqueue_oneway_position(const std::string &controller_id, uint8_t position,
                                                 std::optional<uint8_t> tilt) {
  PendingOperation op{PendingOperationType::ONEWAY_POSITION, controller_id, position};
  op.oneway_tilt = tilt;
  return this->push_ticketed_control_(std::move(op));
}

uint32_t OperationQueue::enqueue_oneway_tilt(const std::string &controller_id, uint8_t tilt) {
  PendingOperation op{};
  op.type = PendingOperationType::ONEWAY_TILT;
  op.device_id = controller_id;
  op.oneway_tilt = tilt;
  return this->push_ticketed_control_(std::move(op));
}

void OperationQueue::enqueue_oneway_enroll(const std::string &controller_id) {
  push_control_({PendingOperationType::ONEWAY_ENROLL, controller_id, 0});
}

void OperationQueue::enqueue_oneway_unenroll(const std::string &controller_id) {
  push_control_({PendingOperationType::ONEWAY_UNENROLL, controller_id, 0});
}

uint32_t OperationQueue::enqueue_set_favorite_position(const std::string &device_id, uint8_t position) {
  return this->push_ticketed_control_({PendingOperationType::SET_FAVORITE_POSITION, device_id, position});
}

uint32_t OperationQueue::enqueue_clear_favorite_position(const std::string &device_id) {
  return this->push_ticketed_control_({PendingOperationType::CLEAR_FAVORITE_POSITION, device_id, 0});
}

void OperationQueue::enqueue_set_light_position(const std::string &device_id, uint8_t position) {
  push_control_({PendingOperationType::SET_LIGHT_STATE, device_id, position});
}

void OperationQueue::enqueue_set_fan_position(const std::string &device_id, uint8_t position) {
  push_control_({PendingOperationType::SET_FAN_POSITION, device_id, position});
}

void OperationQueue::enqueue_set_light_state(const std::string &device_id, bool on) {
  this->enqueue_set_light_position(device_id, on ? BINARY_ENTITY_ON_POSITION : BINARY_ENTITY_OFF_POSITION);
}

void OperationQueue::enqueue_set_lock_state(const std::string &device_id, bool locked) {
  push_control_({PendingOperationType::SET_LOCK_STATE, device_id,
                 locked ? BINARY_ENTITY_OFF_POSITION : BINARY_ENTITY_ON_POSITION});
}

void OperationQueue::enqueue_set_switch_state(const std::string &device_id, bool on) {
  push_control_(
      {PendingOperationType::SET_SWITCH_STATE, device_id, on ? BINARY_ENTITY_ON_POSITION : BINARY_ENTITY_OFF_POSITION});
}

namespace {

/// Whether every step of @p older writes a register, a reading or a climate field that @p newer writes too.
bool writes_everything_of(const std::vector<HeaterWriteStep> &newer, const std::vector<HeaterWriteStep> &older) {
  return std::ranges::all_of(older, [&newer](const HeaterWriteStep &step) {
    return std::ranges::any_of(newer, [&step](const HeaterWriteStep &other) { return other.same_target(step); });
  });
}

}  // namespace

OperationQueue::HeaterWriteQueued OperationQueue::enqueue_heater_write(const HeaterWriteRequest &request) {
  const uint32_t ticket = this->next_ticket_();
  // Only the device's last waiting write can be replaced: with another write of the device queued after it, the newer
  // request in its place would run before that one and change what it meets.
  const auto last_of_device = std::find_if(queue_.rbegin(), queue_.rend(), [&request](const PendingOperation &waiting) {
    return waiting.type == PendingOperationType::HEATER_WRITE && waiting.device_id == request.device_id;
  });
  if (last_of_device != queue_.rend() && last_of_device->heater_wait.progress.results.empty() &&
      writes_everything_of(request.steps, last_of_device->heater_steps)) {
    const HeaterWriteQueued queued{ticket, last_of_device->ticket, last_of_device->heater_origin};
    last_of_device->heater_steps = request.steps;
    last_of_device->heater_origin = request.origin;
    last_of_device->ticket = ticket;
    last_of_device->heater_wait = {};  // a new command: its wait starts again
    return queued;
  }
  PendingOperation op{};
  op.type = PendingOperationType::HEATER_WRITE;
  op.device_id = request.device_id;
  op.ticket = ticket;
  op.heater_steps = request.steps;
  op.heater_origin = request.origin;
  push_control_(std::move(op));
  return {ticket, 0, nullptr};
}

void OperationQueue::put_back_heater_write(PendingOperation op) {
  const auto later = std::find_if(queue_.begin(), queue_.end(), [&op](const PendingOperation &waiting) {
    return waiting.type == PendingOperationType::HEATER_WRITE && waiting.device_id == op.device_id;
  });
  if (later != queue_.end()) {
    queue_.insert(later, std::move(op));
    return;
  }
  push_control_(std::move(op));
}

bool OperationQueue::enqueue_background_unique_(PendingOperationType type, const std::string &device_id) {
  for (const auto &op : queue_) {
    if (op.type == type && op.device_id == device_id)
      return false;
  }
  queue_.push_back({type, device_id, 0});
  return true;
}

bool OperationQueue::enqueue_request_status(const std::string &device_id) {
  return enqueue_background_unique_(PendingOperationType::REQUEST_STATUS, device_id);
}

bool OperationQueue::enqueue_request_name(const std::string &device_id) {
  return enqueue_background_unique_(PendingOperationType::REQUEST_NAME, device_id);
}

bool OperationQueue::enqueue_request_priority_lock(const std::string &device_id) {
  return enqueue_background_unique_(PendingOperationType::REQUEST_PRIORITY_LOCK, device_id);
}

bool OperationQueue::enqueue_request_product_check(const std::string &device_id) {
  return enqueue_background_unique_(PendingOperationType::REQUEST_PRODUCT_CHECK, device_id);
}

bool OperationQueue::enqueue_request_device_reading(const std::string &device_id, ReadingRef reading) {
  for (const auto &op : queue_) {
    if (op.type == PendingOperationType::REQUEST_DEVICE_READING && op.device_id == device_id && op.reading == reading)
      return false;
  }
  PendingOperation op{PendingOperationType::REQUEST_DEVICE_READING, device_id, 0};
  op.reading = reading;
  queue_.push_back(std::move(op));
  return true;
}

bool OperationQueue::enqueue_discover_and_pair() {
  for (const auto &op : queue_) {
    if (op.type == PendingOperationType::DISCOVER_AND_PAIR)
      return false;
  }
  queue_.erase(std::remove_if(queue_.begin(), queue_.end(),
                              [](const PendingOperation &op) { return is_background_op(op.type); }),
               queue_.end());
  queue_.push_front({PendingOperationType::DISCOVER_AND_PAIR, {}, 0});
  return true;
}

std::optional<PendingOperation> OperationQueue::pop() {
  if (queue_.empty())
    return std::nullopt;
  PendingOperation op = std::move(queue_.front());
  queue_.pop_front();
  return op;
}

std::optional<PendingOperation> OperationQueue::pop_unless_held(
    const std::function<bool(PendingOperation &)> &held, const std::function<void(PendingOperation &)> &waits_behind) {
  std::vector<std::string> held_writers;  // the devices with a held write; their later writes stay behind it
  for (auto next = queue_.begin(); next != queue_.end(); ++next) {
    const bool is_write = next->type == PendingOperationType::HEATER_WRITE;
    if (is_write && std::ranges::find(held_writers, next->device_id) != held_writers.end()) {
      if (waits_behind)
        waits_behind(*next);
      continue;
    }
    if ((is_write || is_background_op(next->type)) && held(*next)) {
      if (is_write)
        held_writers.push_back(next->device_id);
      continue;
    }
    PendingOperation op = std::move(*next);
    queue_.erase(next);
    return op;
  }
  return std::nullopt;
}

bool OperationQueue::empty() const { return queue_.empty(); }

std::size_t OperationQueue::size() const { return queue_.size(); }

const PendingOperation &OperationQueue::front() const { return queue_.front(); }

const PendingOperation &OperationQueue::back() const { return queue_.back(); }

const PendingOperation &OperationQueue::operator[](std::size_t index) const { return queue_[index]; }

std::deque<PendingOperation>::const_iterator OperationQueue::begin() const { return queue_.cbegin(); }

std::deque<PendingOperation>::const_iterator OperationQueue::end() const { return queue_.cend(); }

}  // namespace home_io_control
}  // namespace esphome
