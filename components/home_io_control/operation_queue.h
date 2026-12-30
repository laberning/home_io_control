#pragma once

/// @file operation_queue.h
/// @brief Pending-operation queue with per-type coalescing and deduplication.
/// @ingroup hioc_hub
///
/// Owns the PendingOperationType / PendingOperation types and the coalescing
/// rules applied when operations are enqueued. Pure data and logic — no ESPHome
/// dependencies, fully host-testable.

#include "binary_entity_positions.h"
#include "heater_write_request.h"
#include "proto_device_kinds.h"

#include <cstdint>
#include <deque>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace esphome {
namespace home_io_control {

/// @brief Discriminator for entries in the pending-operation deque.
enum class PendingOperationType : uint8_t {
  SET_POSITION,            ///< ActuatorController::set_device_position() call (position 0–100 or special values).
  SET_POSITION_AUTOMATIC,  ///< ActuatorController::set_device_position_automatic() call: a position move at automation
                           ///< priority (level 7).
  SET_TILT,                ///< ActuatorController::set_device_tilt() call (tilt percentage 0–100).
  SET_POSITION_AND_TILT,   ///< Combined ActuatorController::set_device_position_and_tilt() call.
  DEVICE_COMMAND,          ///< Named device command (STOP, FAVORITE, VENT).
  SET_FAVORITE_POSITION,   ///< ActuatorController::set_favorite_position() call: store a position as the device's "My".
  CLEAR_FAVORITE_POSITION,  ///< ActuatorController::clear_favorite_position() call: clear the device's "My".
  SET_LIGHT_STATE,          ///< ActuatorController::set_light_position() call (binary extremes or a dimmed position).
  SET_LOCK_STATE,           ///< ActuatorController::set_lock_state() call (locked/unlocked).
  SET_SWITCH_STATE,         ///< ActuatorController::set_switch_state() call (binary on/off).
  SET_FAN_POSITION,         ///< ActuatorController::set_fan_position() call (heat level of an exterior heater as an IO
                            ///< position).
  ONEWAY_COMMAND,           ///< 1W named command sent as a controller identity.
  ONEWAY_POSITION,          ///< 1W numeric position, with an optional tilt, sent as a controller identity.
  ONEWAY_TILT,              ///< 1W absolute slat tilt sent as a controller identity (PendingOperation::oneway_tilt).
  ONEWAY_ENROLL,            ///< 1W add-controller (0x30) registering an identity.
  ONEWAY_UNENROLL,          ///< 1W remove-controller (0x39) un-registering an identity.
  HEATER_WRITE,             ///< A heater entity's write request (register or reading steps), run by HeaterController.
  REQUEST_STATUS,           ///< request_device_status_() call (poll for current position).
  REQUEST_NAME,             ///< ActuatorController::read_name() call (poll for stored device name).
  REQUEST_DEVICE_READING,   ///< DeviceReadingPoller::read() call (the scheduled read of one named reading: a data
                            ///< object, an event or a limitation).
  REQUEST_PRIORITY_LOCK,    ///< AutomationLockTracker::read() call (the priority-level read that tells whether
                            ///< automations are locked, ADR 0156).
  REQUEST_PRODUCT_CHECK,    ///< The one-off product number check of a declared device (IdentityStep, ADR 0167).
  DISCOVER_AND_PAIR,        ///< discover_and_pair_() call (starts 3-phase pairing flow).
};

/// @brief What a queued heater write keeps while it waits for the data transport of its unit (ADR 0178).
struct HeaterWriteWait {
  HeaterWriteProgress progress{};    ///< The steps that are over.
  std::optional<uint32_t> since_ms;  ///< When the request first had to wait; empty if it never had to.
  std::optional<uint32_t> tried_ms;  ///< When the request was last turned away; empty if it never was.
};

/// @brief A single queued operation to be dispatched from loop().
struct PendingOperation {
  PendingOperationType type;  ///< Operation type (determines which handler to invoke).
  /// Target device ID (hex string, e.g., "123ABC") — **except** for the ONEWAY_* types, where it
  /// carries the controller-identity handle instead. 1W addresses a device class, not a node, so
  /// there is no device ID to put here; the identity is what the operation is bound to. The field
  /// is reused rather than duplicated because every queue entry would otherwise grow a second
  /// string for the benefit of two operation types.
  std::string device_id;
  uint8_t position{0};                       ///< Position/tilt value (0–100) or binary state (ON=0, OFF=100).
  uint8_t tilt{0};                           ///< Tilt value for SET_POSITION_AND_TILT (0–100).
  CoverCommand command{CoverCommand::STOP};  ///< Named command for DEVICE_COMMAND operations.
  ReadingRef reading{DeviceReading::COUNT};  ///< The reading and zone read, for REQUEST_DEVICE_READING.
  /// Ticket of a ONEWAY_COMMAND, ONEWAY_POSITION, ONEWAY_TILT, HEATER_WRITE, DEVICE_COMMAND, SET_POSITION_AUTOMATIC,
  /// SET_FAVORITE_POSITION or CLEAR_FAVORITE_POSITION (never 0), returned to the caller at enqueue and carried by the
  /// operation's reports (OneWayCommandReport, HeaterWriteReport, CoverOperationReport); 0 for every other operation.
  uint32_t ticket{0};
  /// HEATER_WRITE only: the steps to write, in order; the device is in @ref device_id and the ticket in @ref ticket,
  /// which the report of every step carries. Empty for every other operation.
  // The empty initializer keeps -Wmissing-field-initializers quiet at the positional initializers of the other
  // operations; clang-tidy calls it redundant.
  std::vector<HeaterWriteStep> heater_steps{};  // NOLINT(readability-redundant-member-init)
  /// HEATER_WRITE only: who queued it (HeaterWriteRequest::origin), carried back by every report of it.
  HeaterWriteOrigin heater_origin{nullptr};
  /// ONEWAY_TILT: the tilt to send, 0-100 (0 closed, 100 open). ONEWAY_POSITION: the tilt to send in the same frame as
  /// the position, or empty for the plain position frame. Empty for every other operation. Not `position`, which a
  /// one-way tilt does not share the meaning of.
  std::optional<uint8_t> oneway_tilt{};  // NOLINT(readability-redundant-member-init)
  /// HEATER_WRITE only: how far the request has come and how long it has waited for the data transport.
  HeaterWriteWait heater_wait{};  // NOLINT(readability-redundant-member-init)
};

/// @brief Serialized pending-operation queue with coalescing, deduplication, and two-band ordering.
///
/// **Ordering:** DISCOVER_AND_PAIR > control operations > background polls.
/// Control operations (SET_*, DEVICE_COMMAND) are inserted before any queued background polls
/// (REQUEST_STATUS, REQUEST_NAME, REQUEST_DEVICE_READING, REQUEST_PRIORITY_LOCK) so user-visible
/// commands execute with minimum queue latency.
/// DISCOVER_AND_PAIR always front-inserts ahead of all other entries.
///
/// **Stale-poll drop:** enqueueing a control operation for device X drops any queued
/// REQUEST_STATUS for X, since the command reply supersedes it and re-arms tracking. A queued
/// REQUEST_DEVICE_READING is kept: a status reply does not answer it.
///
/// **Heater writes:** a HEATER_WRITE is a control operation, so it runs before waiting polls, and it keeps a waiting
/// REQUEST_STATUS of its device: a heater's poll reads registers the write's read-back does not cover.
///
/// Coalescing rules (both directions):
/// - SET_POSITION arriving while SET_TILT is pending for the same device → SET_POSITION_AND_TILT.
/// - SET_TILT arriving while SET_POSITION is pending for the same device → SET_POSITION_AND_TILT.
///
/// Deduplication rules:
/// - At most one REQUEST_STATUS per device.
/// - At most one REQUEST_NAME per device.
/// - At most one REQUEST_DEVICE_READING per device and reading.
/// - At most one REQUEST_PRIORITY_LOCK per device.
/// - At most one REQUEST_PRODUCT_CHECK per device.
/// - At most one DISCOVER_AND_PAIR (every pending background poll is flushed
///   and the discover entry is pushed to the front to minimize pairing-window latency).
/// - A HEATER_WRITE replaces the device's last waiting HEATER_WRITE when it writes every register, reading and climate
///   field that one writes (the newest value wins, in the older one's place). Any other HEATER_WRITE queues behind the
///   waiting ones, so the writes of one device keep the order they were given in. Operations of other devices and
///   other kinds between them do not matter. A request that has run a step (PendingOperation::heater_wait) is never
///   replaced.
///
/// All coalescing and deduplication log messages are suppressed here — callers are responsible
/// for emitting them because OperationQueue must remain free of ESPHome logging dependencies.
class OperationQueue {
 public:
  // --- Position / tilt (with coalescing) ---

  /// Enqueue SET_POSITION, or coalesce with a pending SET_TILT into SET_POSITION_AND_TILT.
  /// @return true if coalesced (caller should log the merge), false if a new entry was pushed.
  bool enqueue_set_position(const std::string &device_id, uint8_t position);

  /// Enqueue SET_TILT, or coalesce with a pending SET_POSITION into SET_POSITION_AND_TILT.
  /// @return true if coalesced (caller should log the merge), false if a new entry was pushed.
  bool enqueue_set_tilt(const std::string &device_id, uint8_t tilt_percent);

  /// Enqueue SET_POSITION_AND_TILT directly (no coalescing needed).
  void enqueue_set_position_and_tilt(const std::string &device_id, uint8_t position, uint8_t tilt_percent);

  /// @brief Queue a position move at automation priority. Never merged with a tilt move: the merged
  /// frame would go out at the normal priority.
  /// @return The operation's ticket (see enqueue_device_command()).
  uint32_t enqueue_set_position_automatic(const std::string &device_id, uint8_t position);

  // --- Named cover command ---
  /// Enqueue DEVICE_COMMAND. Neither coalesced nor deduplicated.
  /// @return The operation's ticket: never 0 and different from that of the last 2^32 - 2 tickets handed out, so a
  ///         caller that waits for the operation's CoverOperationReport recognises its own. A caller that does not
  ///         wait ignores it.
  uint32_t enqueue_device_command(const std::string &device_id, CoverCommand cmd);

  /// Enqueue SET_FAVORITE_POSITION: store @p position as the device's favorite ("My") position.
  /// Neither coalesced nor deduplicated, like the binary commands below.
  /// @param device_id Target device ID.
  /// @param position Position to store, 0-100 on the IO scale.
  /// @return The operation's ticket (see enqueue_device_command()).
  uint32_t enqueue_set_favorite_position(const std::string &device_id, uint8_t position);

  /// Enqueue CLEAR_FAVORITE_POSITION: clear the device's favorite ("My") position. Neither coalesced nor
  /// deduplicated, like the write above.
  /// @param device_id Target device ID.
  /// @return The operation's ticket (see enqueue_device_command()).
  uint32_t enqueue_clear_favorite_position(const std::string &device_id);

  // --- Binary entity commands (no coalescing) ---
  /// Enqueue SET_LIGHT_STATE with an arbitrary IO position (0-100), for dimmable lights.
  /// enqueue_set_light_state() is a thin binary-position wrapper around this.
  void enqueue_set_light_position(const std::string &device_id, uint8_t position);
  void enqueue_set_light_state(const std::string &device_id, bool on);
  /// Enqueue SET_FAN_POSITION with an IO position (0-100; 0 = full heat, 100 = off).
  void enqueue_set_fan_position(const std::string &device_id, uint8_t position);
  void enqueue_set_lock_state(const std::string &device_id, bool locked);
  void enqueue_set_switch_state(const std::string &device_id, bool on);

  // --- 1W commands (no coalescing, no deduplication) ---

  /// Enqueue a 1W named command for a controller identity.
  ///
  /// Deliberately neither coalesced nor deduplicated, unlike their 2W counterparts. A 2W command
  /// can be superseded because the device reports back what it did; a 1W command cannot be
  /// confirmed at all, so dropping one is dropping a press the user made with nothing to notice
  /// it. Each press also consumes its own sequence, and merging two would leave a gap that looks
  /// like a lost frame to a device tracking the counter.
  /// @param controller_id Controller-identity handle (see PendingOperation::device_id).
  /// @param cmd Named command to send.
  /// @return The operation's ticket: a number that is never 0 and differs from that of the last 2^32 - 2 one-way
  ///         commands and positions queued, so the caller recognises the report of its own command.
  uint32_t enqueue_oneway_command(const std::string &controller_id, CoverCommand cmd);

  /// Enqueue a 1W numeric position for a controller identity.
  /// @param controller_id Controller-identity handle (see PendingOperation::device_id).
  /// @param position Target position 0–100.
  /// @param tilt A tilt 0–100 (0 closed, 100 open) that goes out in the same frame, or none for the plain position.
  /// @return The operation's ticket, as enqueue_oneway_command().
  uint32_t enqueue_oneway_position(const std::string &controller_id, uint8_t position, std::optional<uint8_t> tilt);

  /// Enqueue a 1W absolute tilt for a controller identity. A ticketed control operation like a position: never merged
  /// with another and, like every 1W operation, it keeps a waiting status poll.
  /// @param controller_id Controller-identity handle (see PendingOperation::device_id).
  /// @param tilt Target tilt 0–100 (0 closed, 100 open).
  /// @return The operation's ticket, as enqueue_oneway_command().
  uint32_t enqueue_oneway_tilt(const std::string &controller_id, uint8_t tilt);

  /// Enqueue a 1W enrollment (add-controller) for a controller identity. Same no-coalesce,
  /// no-dedup contract as the other 1W ops, for the same reason.
  /// @param controller_id Controller-identity handle (see PendingOperation::device_id).
  void enqueue_oneway_enroll(const std::string &controller_id);

  /// Enqueue a 1W un-enrollment (remove-controller) for a controller identity.
  /// @param controller_id Controller-identity handle (see PendingOperation::device_id).
  void enqueue_oneway_unenroll(const std::string &controller_id);

  // --- Heater writes (with replacement) ---

  /// What enqueue_heater_write() did.
  struct HeaterWriteQueued {
    uint32_t ticket;           ///< The ticket of the request, never 0; every report of it carries it.
    uint32_t replaced_ticket;  ///< The ticket of the waiting request this one replaced; 0 when none was replaced.
    /// The origin of the replaced request (null when none was replaced), so its dropped report reaches its entity.
    HeaterWriteOrigin replaced_origin;
  };

  /// Enqueue a heater write request. The device's last waiting HEATER_WRITE is replaced by it, in its place in the
  /// queue, when its steps all write a register, a reading or a climate field this request writes too: the newer value
  /// wins and nothing the older one asked is lost. When another waiting write of the device sits after the older one,
  /// or the request leaves a step of it out, the request is queued behind the waiting ones instead: a step is planned
  /// or judged on what the steps before it left, so the writes of a device keep the order they were given in. A queued
  /// request is a control operation, so it runs ahead of the waiting polls and the waiting poll of its device stays.
  /// @param request The device and the steps.
  /// @return The ticket of the request, and the ticket and origin of the request it replaced, so the caller can report
  ///         the replaced one as dropped.
  HeaterWriteQueued enqueue_heater_write(const HeaterWriteRequest &request);

  /// Put a heater write that was popped and has to run again back into the queue: ahead of the later writes of its
  /// device, which keeps their order.
  /// @param op The operation as it was popped, with what it has done since.
  void put_back_heater_write(PendingOperation op);

  // --- Background polls (with deduplication) ---

  /// Enqueue REQUEST_STATUS, suppressing duplicates.
  /// @return true if pushed, false if a duplicate was already pending.
  bool enqueue_request_status(const std::string &device_id);

  /// Enqueue REQUEST_NAME, suppressing duplicates.
  /// @return true if pushed, false if a duplicate was already pending.
  bool enqueue_request_name(const std::string &device_id);

  /// Enqueue REQUEST_PRIORITY_LOCK, suppressing duplicates.
  /// @param device_id Cover whose lock is read.
  /// @return true if pushed, false if a duplicate was already pending.
  bool enqueue_request_priority_lock(const std::string &device_id);

  /// Enqueue REQUEST_PRODUCT_CHECK, suppressing duplicates.
  /// @param device_id Declared device whose product number is asked.
  /// @return true if pushed, false if a duplicate was already pending.
  bool enqueue_request_product_check(const std::string &device_id);

  /// Enqueue REQUEST_DEVICE_READING, suppressing a duplicate of the same reading of the same device.
  /// @param device_id Device whose reading is read.
  /// @param reading The reading and its zone.
  /// @return true if pushed, false if a duplicate was already pending.
  bool enqueue_request_device_reading(const std::string &device_id, ReadingRef reading);

  // --- Pairing (dedup + priority front-push) ---

  /// Enqueue DISCOVER_AND_PAIR with elevated priority.
  /// Flushes every pending background poll (see is_background_op()) and pushes to front.
  /// @return true if pushed, false if a DISCOVER_AND_PAIR was already pending.
  bool enqueue_discover_and_pair();

  // --- Queue access ---
  [[nodiscard]] std::optional<PendingOperation> pop();

  /// @brief Pop the first operation that is not held.
  ///
  /// A background operation or a heater write for which @p held is true stays in the queue, in its place, and the
  /// entries behind it are considered: a status poll of a device in the middle of a data transfer waits, a poll of
  /// another device does not. A held heater write also holds the later writes of its device, which keeps their order.
  /// Every other operation is never held. Used by the dispatcher in loop().
  /// @param held Called with each background operation and each heater write; true to leave it queued.
  /// @param waits_behind Called with each write that stays queued because an earlier one of its device is held.
  /// @return The operation, or nullopt when the queue is empty or every entry is held.
  [[nodiscard]] std::optional<PendingOperation> pop_unless_held(
      const std::function<bool(PendingOperation &)> &held,
      const std::function<void(PendingOperation &)> &waits_behind = nullptr);
  [[nodiscard]] bool empty() const;
  [[nodiscard]] std::size_t size() const;

  // --- Read-only inspection ---
  [[nodiscard]] const PendingOperation &front() const;
  [[nodiscard]] const PendingOperation &back() const;
  [[nodiscard]] const PendingOperation &operator[](std::size_t index) const;
  [[nodiscard]] std::deque<PendingOperation>::const_iterator begin() const;
  [[nodiscard]] std::deque<PendingOperation>::const_iterator end() const;

  /// True for background poll types (REQUEST_STATUS, REQUEST_NAME, REQUEST_PRIORITY_LOCK, REQUEST_PRODUCT_CHECK and the
  /// sensor polls) that yield to control operations. Public because the dispatch gate in loop() defers *only*
  /// background work when a 1W remote is transmitting; a user command must never be held back for it.
  [[nodiscard]] static bool is_background_op(PendingOperationType t);

  /// The ticket handed out after @p last: one more, skipping 0 when the counter wraps, because 0 means "no
  /// ticket" on a report.
  [[nodiscard]] static uint32_t ticket_after(uint32_t last);

 private:
  std::deque<PendingOperation> queue_;
  uint32_t last_ticket_{0};  ///< The latest ticket handed out, by any of the operations that carry one.
  /// Hand out the next ticket (ticket_after() the latest); every ticketed operation shares the counter.
  uint32_t next_ticket_();
  /// Give @p op the next ticket and insert it as a control operation (push_control_()).
  /// @return The ticket.
  uint32_t push_ticketed_control_(PendingOperation op);
  /// Insert a control operation before the first background entry; also drops any queued
  /// REQUEST_STATUS for the same device since the incoming command supersedes it.
  void push_control_(PendingOperation op);
  /// Append a background operation of @p type for @p device_id unless an identical one is already
  /// queued. @return true if pushed, false if a duplicate was already pending.
  bool enqueue_background_unique_(PendingOperationType type, const std::string &device_id);
};

}  // namespace home_io_control
}  // namespace esphome
