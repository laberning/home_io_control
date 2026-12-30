#pragma once

/// @file reading_poller.h
/// @brief The scheduled readings of a device (rain, sun level, battery, the data objects of an appliance) and the
/// schedule entries they run on.
/// @ingroup hioc_hub
///
/// DeviceReadingPoller owns what the hub does when a reading comes due: it reads one reading of the reading table
/// (device_readings.h) by its source, folds the answer into the device record and keeps the schedule entries of
/// the readings (ADR 0157). An event or limitation reading is one exchange whose answer is applied at once; a
/// data-object reading is handed to the transfer reader and its answer arrives later, through apply_answer(). A
/// reading's value is a number, or empty for "no usable reading"; a miss keeps the last value until the poll policy
/// counts the reading unusable.
///
/// The hub keeps the due-poll loop and the queue entry of a due reading; the poller reaches the exchange bookkeeping,
/// the transfer reader and the status read queue through DeviceReadingPollerHub, three injected calls, and includes no
/// hub header. The schedule itself is the PeriodicPollPolicy the hub hands in.

#include "device_registry.h"
#include "hub_exchange.h"
#include "periodic_poll_policy.h"
#include "device_readings.h"
#include "proto_frame.h"
#include "radio_interface.h"
#include "transfer_reader.h"

#include <cstdint>
#include <functional>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace esphome {
namespace home_io_control {

/// @brief The hub capabilities a DeviceReadingPoller needs, injected by the hub in its initializer list.
struct DeviceReadingPollerHub {
  /// Runs one authenticated request on the command channel with the hub's exchange bookkeeping, but schedules no
  /// status-poll backoff and logs no warning for silence: the poller counts a miss on the reading's own schedule.
  /// @p max_tries is the attempt cap. Returns how the exchange ended; @p response is valid for REPLY and ERROR_REPLY.
  std::function<RequestResult(const std::string &device_id, const IoFrame &request, IoFrame &response,
                              uint8_t max_tries)>
      exchange;
  /// Queues a status read of the device (a changed limit may have moved it without a word to the hub).
  std::function<void(const std::string &device_id)> queue_status_request;
  /// Starts a queued transfer read of one data object; @p done runs when the read ends, possibly inside this call.
  std::function<void(const std::string &device_id, size_t recipe_index, uint16_t offset, TransferReadDone done,
                     uint32_t quiet_ms)>
      queue_transfer_read;
};

/// @brief One scheduled reading: the key it has in the reading poll policy and what it names.
struct DeviceReadingPoll {
  std::string key;               ///< DeviceReadingPoller::reading_key() of the device and reading.
  std::string device_id;         ///< The device the reading belongs to.
  ReadingRef reading;            ///< Which reading, of which zone.
  bool single_in_flight{false};  ///< A read of its single entry is queued or running in the transfer reader (ADR 0108).
  bool table_in_flight{false};   ///< A read of its table that serves this zone is queued or running (ADR 0177).
  /// The reads a read-back with its own quiet time may still take, the queued one included; 0 while none is queued
  /// (ADR 0178).
  uint8_t read_back_left{0};
};

/// @brief Reads the scheduled readings of the devices and folds their answers into the device records.
///
/// Non-copyable: it holds references into hub members.
/// @ingroup hioc_hub
class DeviceReadingPoller {
 public:
  /// @param node_id      Controller 3-byte node ID, owned by the hub.
  /// @param initialized  Pointer to the hub's initialized flag.
  /// @param radio        Pointer to the hub's radio pointer (read per call, so a later assignment is seen); link
  ///                     health and the capture log.
  /// @param registry     Device registry for device lookups, readings and entity notification.
  /// @param policy       The schedule of the readings, by reading_key(); a data-object reading and a one-frame
  ///                     reading differ only in the first poll's delay.
  /// @param hub          The injected hub calls.
  DeviceReadingPoller(const uint8_t *node_id, const bool *initialized, RadioDriver *const *radio,
                      DeviceRegistry &registry, PeriodicPollPolicy &policy, DeviceReadingPollerHub hub);

  DeviceReadingPoller(const DeviceReadingPoller &) = delete;
  DeviceReadingPoller &operator=(const DeviceReadingPoller &) = delete;

  // === Reading ===

  /// Read one reading that is a scheduled read: defer while the device moves, then ask for it by its source.
  ///
  /// A data-object reading queues a transfer read of its recipe; the answer arrives later, from the loop, and is
  /// folded in by apply_answer(). An event or limitation reading is one exchange (the event subscription, the
  /// limitation read) whose answer is the reading, accepted only inside it (ADR 0022, ADR 0064), so it never reaches
  /// the position decode and cannot move a device's position or target; a moving device is not asked and the poll is
  /// deferred instead. A reading whose first answer calls for a second question (the rain reading, for a limit that
  /// rain alone does not explain, decisions::rain_poll_needs_entry_read()) sends it in the same call through the same
  /// exchange; a second question that gets no usable answer leaves the first answer to decide.
  /// @param device_id Target device ID.
  /// @param reading A reading with a DataObjectSource, EventSource or LimitationSource, and its zone. A zone the
  ///        reading does not serve (reading_row_serves_zone()) is not read.
  /// A data-object reading whose last read is still queued or running is not queued again (ADR 0108). A reading with
  /// a table (DataObjectSource::table) is read as one read of the table, for this zone and every other scheduled zone
  /// of the reading; each zone gets its own value or miss (ADR 0177).
  /// @return true if a data-object read was queued or an answer of the captured shape arrived and was applied.
  bool read(const std::string &device_id, ReadingRef reading);

  /// Fold the end of a read of a reading's single entry into the device record: a value is stored through the same
  /// rules as every scheduled reading; a failed read, an empty open or an open the device declines with a status other
  /// than "no such object" (busy, another transfer open) counts as a miss and keeps the last value; an error reply to
  /// the open, the status "no such object" (3) or a read the hub itself refuses marks the reading absent until the next
  /// boot (one warning); a read another controller cut off is asked again soon without counting (ADR 0102).
  /// @param device_id Target device ID.
  /// @param reading The reading that was read.
  /// @param outcome How the transfer read ended.
  /// @param data The bytes the read returned.
  void apply_answer(const std::string &device_id, ReadingRef reading, TransferOutcome outcome,
                    const std::vector<uint8_t> &data);

  /// Read a data-object reading on behalf of a heater that has just written it, outside its schedule's turn. The
  /// single entry of the written zone is read, never a table (ADR 0177).
  /// Refused for a reading the device has no schedule entry for: it has no entity to show it, and the read would only
  /// hold the device's transport.
  /// @param device_id Target device ID.
  /// @param reading The data-object reading.
  /// @param twice True when the device is known to answer the first read with the value it held before the write
  ///        (TransferWriteEntry::read_back_twice): the first answer is then not applied and the reading is read once
  ///        more.
  ///
  /// On a unit whose commands wait (device_feature::COMMANDS_WAIT_FOR_TRANSPORT, ADR 0178) the read-back is a read of
  /// its own with the short quiet time, also while a scheduled read of the reading is queued, and is repeated until a
  /// value arrives, as often as the entry of the reading's write side says (TransferWriteEntry::read_back_tries).
  /// @return true if the read was queued, or a queued read-back now serves this write too.
  bool read_data_object(const std::string &device_id, ReadingRef reading, bool twice);

  // === The schedule ===

  /// Take the other scheduled zones of a due reading with a table along: they count as popped from the schedule with
  /// it, retry state included, so they do not come due for a read of their own (ADR 0177). No-op for any other reading.
  /// @param key The reading_key() of the reading that came due.
  void take_zones_along(const std::string &key);

  /// Opt a registered device into the scheduled read of one reading. A data-object reading is first read
  /// DEVICE_READING_FIRST_READ_DELAY_MS after the call, then every interval (raised to
  /// DEVICE_READING_MIN_INTERVAL_MS); an event or limitation reading starts at a random delay of
  /// periodic_poll_first_delay_ms() and repeats every interval as given (the YAML validates its floor).
  /// @param device_id Target device ID.
  /// @param reading A reading with a DataObjectSource, EventSource or LimitationSource; any other is ignored, and so
  ///        is a reading whose capability the device lacks.
  /// @param interval_ms Read interval in milliseconds; zero removes the reading from the schedule.
  void set_poll_interval(const std::string &device_id, ReadingRef reading, uint32_t interval_ms);

  /// The schedule entry of a reading, by the key its schedule uses.
  /// @param key A reading_key().
  /// @return The entry, or nullptr when no reading has that key.
  [[nodiscard]] const DeviceReadingPoll *find_poll(const std::string &key) const;

  /// @return true when the reading has a schedule entry.
  [[nodiscard]] bool has_poll(const std::string &device_id, ReadingRef reading) const;

  /// The key under which the reading schedule holds a device's reading.
  [[nodiscard]] static std::string reading_key(const std::string &device_id, ReadingRef reading);

 private:
  /// The row of a reading that may be read now, or nullptr: the device has the reading, it is on a schedule and was not
  /// found absent, and the device does not move (its next read is then put off).
  const DeviceReadingRow *row_to_read_now_(const std::string &device_id, ReadingRef reading);

  /// read() and read_data_object(). @p use_table is false for a read-back, which reads the written zone's single entry.
  bool read_(const std::string &device_id, ReadingRef reading, bool use_table);

  /// The read-back of a unit whose commands wait: give it @p reads tries and queue one, unless one is queued.
  bool read_back_quickly_(const std::string &device_id, ReadingRef reading, uint8_t reads);

  /// Queue one read of a read-back with the short quiet time.
  /// @return False when the reading may not be read now (row_to_read_now_()): nothing was queued.
  bool queue_read_back_(const std::string &device_id, ReadingRef reading);

  /// What an answered or failed read of a single entry means for the reading; apply_answer() without the note that
  /// a scheduled read is over.
  void take_answer_(const std::string &device_id, ReadingRef reading, TransferOutcome outcome,
                    const std::vector<uint8_t> &data);

  /// The end of one read of a read-back: read again while it brought no usable value and a try is left, otherwise take
  /// the answer as apply_answer() does.
  void apply_read_back_(const std::string &device_id, ReadingRef reading, TransferOutcome outcome,
                        const std::vector<uint8_t> &data);

  /// Queue the read of the single entry of a data-object reading, unless one is in flight.
  bool read_entry_(const std::string &device_id, ReadingRef reading, const DeviceReadingRow &row, const IoDevice &dev);

  /// Queue one read of the table of a data-object reading for @p reading's zone and every other scheduled zone that no
  /// table read is in flight for.
  bool read_table_(const std::string &device_id, ReadingRef reading, const DeviceReadingRow &row,
                   const DataObjectTable &table, const IoDevice &dev);

  /// Give every zone a table read was made for its own slice of the answer, or the ending of the read.
  void apply_table_answer_(const std::string &device_id, DeviceReading reading, const std::vector<uint8_t> &zones,
                           TransferOutcome outcome, const std::vector<uint8_t> &data);

  /// What the end of a read means for one zone of a data-object reading. @p value is what the data holds for it,
  /// empty for any outcome but READ.
  void end_read_(const std::string &device_id, ReadingRef reading, TransferOutcome outcome,
                 const std::optional<float> &value);

  /// The exchange of an event or limitation reading: send the source kind's request, decode the answer, fold the
  /// result into the device record. The device is registered, stopped and has the reading.
  /// @param device_id Target device ID.
  /// @param row The reading's row, whose source is an EventSource or a LimitationSource.
  /// @return true if an answer of the captured shape arrived and was applied.
  bool read_frame_(const std::string &device_id, const DeviceReadingRow &row);

  /// A scheduled event or limitation reading the device refused with "command unknown" (ADR 0146): warn once, mark
  /// the reading absent (which drops the stored value), take it off the schedule until the next boot and tell
  /// subscribers, the way a data object the device does not have ends its poll. Counts no miss.
  /// @param device_id Target device ID.
  /// @param row The refused reading's row.
  /// @param yaml_key The YAML key that declares the reading's poll, named in the warning.
  void stop_refused_(const std::string &device_id, const DeviceReadingRow &row, const std::string &yaml_key);

  /// Fold one scheduled read's outcome into the device record: a value replaces the stored one and clears the miss
  /// count; a miss keeps the last value until PERIODIC_POLL_FAILURES_BEFORE_UNKNOWN, after which a reading with
  /// ReadingStale::DROP loses it. Logs a change at INFO and tells subscribers in every case.
  /// @param device_id Target device ID.
  /// @param reading Which reading.
  /// @param value The decoded value of an answered read, empty for a miss.
  /// @param detail_text Extra text for the state-change log line, empty for a miss.
  /// @param unanswered True when the device sent nothing back at all, so the miss is retried once
  ///        after PERIODIC_POLL_MISS_RETRY_MS before it counts.
  /// @param limit_changed True when the poll found another limit than the one before
  ///        (decisions::limit_change_reads_status()): the device's status is read even if the value stayed the same.
  void apply_periodic_(const std::string &device_id, ReadingRef reading, const std::optional<float> &value,
                       const std::string &detail_text, bool unanswered, bool limit_changed = false);

  const uint8_t *node_id_;                ///< Controller node ID, owned by the hub.
  const bool *initialized_;               ///< The hub's initialized flag.
  RadioDriver *const *radio_;             ///< The hub's radio pointer, for link-health stamps and the capture log.
  DeviceRegistry &registry_;              ///< Device records, readings and entity notification.
  PeriodicPollPolicy &policy_;            ///< The schedule of the readings, by reading_key().
  DeviceReadingPollerHub hub_;            ///< The injected hub calls.
  std::vector<DeviceReadingPoll> polls_;  ///< Every reading with a schedule entry.
  /// Keys of the entries written with TransferWriteEntry::read_back_twice that no read has reached since.
  std::set<std::string> read_back_twice_keys_;
};

}  // namespace home_io_control
}  // namespace esphome
