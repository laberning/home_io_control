/// @file reading_poller.cpp
/// @brief The scheduled readings of a device and the schedule entries they run on.
/// @ingroup hioc_hub
///
/// See reading_poller.h.

#include "reading_poller.h"

#include "decisions_status.h"
#include "decisions_transport.h"
#include "entity_helpers.h"
#include "log_helpers.h"
#include "proto_codecs.h"
#include "proto_commands.h"
#include "proto_device_kinds.h"
#include "device_model.h"
#include "device_readings.h"
#include "proto_frame.h"

#include "esphome/core/hal.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"

#include <algorithm>
#include <cinttypes>
#include <cmath>
#include <cstdio>

namespace esphome {
namespace home_io_control {

namespace {

/// Count one periodic poll that brought no reading. A poll the device left unanswered is asked
/// again after PERIODIC_POLL_MISS_RETRY_MS first and counts only if the retry is unanswered too;
/// any other miss (an error reply, an answer of another shape) counts at once.
/// @param key The poll policy's key of the poll; @p device_id is only for the log line.
/// @return True while the last reading is no longer usable.
bool count_poll_miss(PeriodicPollPolicy &policy, const std::string &key, const std::string &device_id, bool unanswered,
                     const char *label) {
  if (!unanswered)
    return policy.on_poll_failed(key);
  const bool unusable = policy.on_poll_unanswered(key, millis());
  if (policy.retry_armed(key)) {
    ESP_LOGD(detail::TAG, "Device %s: %s poll unanswered, asking again in %" PRIu32 " s", device_id.c_str(), label,
             PERIODIC_POLL_MISS_RETRY_MS / 1000);
  }
  return unusable;
}

/// @brief Do two readings hold the same value? Two NaNs do: a device that answered it has none, twice.
bool same_reading_value(const std::optional<float> &a, const std::optional<float> &b) {
  if (a && b && std::isnan(*a) && std::isnan(*b))
    return true;
  return a == b;
}

// === How a reading answered by one frame is asked for ===

/// @brief How a reading answered by one frame (an event, a limitation) is asked for and decoded.
///
/// One entry per source kind; read_frame_() and apply_periodic_() hold the rules every scheduled
/// reading shares (wait while the device moves, stamp link health, count misses), and an entry holds only what the
/// kind differs in. A value is a number, `std::nullopt` standing for "no usable reading".
struct FrameReadingKind {
  const char *capture_tag;  ///< Tag of the captured reply frame in the component capture log.
  /// Build the request for @p dev and the reading @p row.
  bool (*build)(IoFrame &request, const uint8_t *own, const IoDevice &dev, const DeviceReadingRow &row);
  /// Build the second request of the poll when the first answer calls for one; nullptr for a kind that asks once.
  /// @return false when the first answer settles the reading and nothing more is sent.
  bool (*build_follow_up)(IoFrame &request, const uint8_t *own, const IoDevice &dev, const IoFrame &response);
  /// Tag of the captured answer to the follow-up request in the component capture log.
  const char *follow_up_capture_tag;
  /// Decode an answered poll; @p detail_text receives text for the state-change log line. @p follow_up is the answer to
  /// the follow-up request, null when none was sent or none came; @p dev is the record the reading belongs to, which a
  /// decoder may update with what the answer says besides the value (the rain reading keeps the limit, and forgets the
  /// hub's rain override once it is over).
  std::optional<float> (*decode)(const std::string &device_id, IoDevice &dev, const IoFrame &response,
                                 const IoFrame *follow_up, const DeviceReadingRow &row, std::string &detail_text);
  /// Whether an answer of another shape than the decoder reads is warned about once (else it is a quiet miss; the
  /// decoder logs it).
  bool warn_undecoded;
  /// Warn that the device answered the request with an error.
  void (*warn_refused)(const std::string &device_id, const DeviceReadingRow &row);
};

/// The sun and battery readings: a subscription to the event, whose answer carries the event's current value (ADR
/// 0064). Every poll sends it again; the device stores it each time, which the RS100 Solar io has accepted repeatedly
/// (issue #156).
const FrameReadingKind EVENT_READING_KIND = {
    .capture_tag = "event_reading_rx",
    .build =
        [](IoFrame &request, const uint8_t *own, const IoDevice &dev, const DeviceReadingRow &row) {
          return create_subscribe_event(request, own, dev.node_id, std::get<EventSource>(row.source).event,
                                        dev.low_power);
        },
    .build_follow_up = nullptr,
    .follow_up_capture_tag = nullptr,
    .decode = [](const std::string &, IoDevice &, const IoFrame &response, const IoFrame *, const DeviceReadingRow &row,
                 std::string &) { return decode_event_reading(std::get<EventSource>(row.source), response); },
    .warn_undecoded = true,
    .warn_refused =
        [](const std::string &device_id, const DeviceReadingRow &row) {
          ESP_LOGW(detail::TAG, "Device %s refuses the %s subscription; its %s stays unknown", device_id.c_str(),
                   row.name, row.name);
        },
};

/// The rain reading: a read of the device's minimum limitation, whose reply says whether the limit is rain-sized. A
/// limit in between (a remote's rain override reads 50 %) is followed by a read of the window's entry, whose originator
/// says who set it (decisions::rain_from_limitation_answers()).
const FrameReadingKind LIMITATION_READING_KIND = {
    .capture_tag = "limitation_rx",
    .build =
        [](IoFrame &request, const uint8_t *own, const IoDevice &dev, const DeviceReadingRow &row) {
          return create_limitation_status_read(request, own, dev.node_id, std::get<LimitationSource>(row.source).type,
                                               dev.low_power);
        },
    .build_follow_up =
        [](IoFrame &request, const uint8_t *own, const IoDevice &dev, const IoFrame &response) {
          LimitationStatus status;
          if (response.cmd != CMD_LIMITATION_STATUS_RESP || !decode_limitation_status(response, status) ||
              !decisions::rain_poll_needs_entry_read(status, decisions::own_rain_override_shows_rain(dev, millis())))
            return false;
          return create_limitation_entry_read(request, own, dev.node_id, LIMITATION_ENTRY_SELECTOR_HEARD_00,
                                              dev.low_power);
        },
    .follow_up_capture_tag = "limitation_entry_rx",
    .decode = [](const std::string &device_id, IoDevice &dev, const IoFrame &response, const IoFrame *follow_up,
                 const DeviceReadingRow &, std::string &detail_text) -> std::optional<float> {
      LimitationStatus status;
      if (response.cmd != CMD_LIMITATION_STATUS_RESP || !decode_limitation_status(response, status)) {
        ESP_LOGD(detail::TAG, "Device %s: unexpected reply 0x%02X to the limitation read", device_id.c_str(),
                 response.cmd);
        return std::nullopt;
      }
      ESP_LOGD(detail::TAG, "Device %s: %s", device_id.c_str(), detail::describe_limitation_reply(response).c_str());
      detail_text = " (minimum limit " + detail::format_limitation_value(status.value_raw) + ")";
      const uint8_t code = result_code_of(status.status_byte);
      if (code != 0) {
        ESP_LOGD(detail::TAG, "Device %s: limitation read answered with result code %u %s; no rain value",
                 device_id.c_str(), code, result_code_name(code));
      }
      std::optional<LimitationEntry> entry;
      if (follow_up != nullptr) {
        LimitationEntry decoded;
        if (follow_up->cmd == CMD_LIMITATION_STATUS_RESP && decode_limitation_entry(*follow_up, decoded)) {
          entry = decoded;
          ESP_LOGD(detail::TAG, "Device %s: %s", device_id.c_str(),
                   detail::describe_limitation_reply(*follow_up).c_str());
        } else {
          ESP_LOGD(detail::TAG, "Device %s: unexpected reply 0x%02X to the limitation entry read", device_id.c_str(),
                   follow_up->cmd);
        }
      }
      const std::optional<float> previous_value = reading_value(dev, DeviceReading::RAIN);
      const std::optional<bool> previous =
          previous_value.has_value() ? std::optional<bool>(*previous_value != 0.0F) : std::nullopt;
      const uint32_t now = millis();
      const bool own_override = decisions::own_rain_override_shows_rain(dev, now);
      // An override that is over is forgotten, so the millis() counter wrapping can never bring it back.
      if (!decisions::own_rain_override_running(dev, now))
        dev.own_rain_override_started_ms.reset();
      const std::optional<bool> rain = decisions::rain_from_limitation_answers(status, entry, previous, own_override);
      if (!rain.has_value())
        return std::nullopt;
      dev.minimum_limit_raw = status.value_raw;
      return *rain ? 1.0F : 0.0F;
    },
    .warn_undecoded = false,
    .warn_refused =
        [](const std::string &device_id, const DeviceReadingRow &) {
          ESP_LOGW(detail::TAG, "Device %s answers the limitation read with an error; its rain stays unknown",
                   device_id.c_str());
        },
};

/// The kind of a reading that one frame answers.
/// @return Its entry, or nullptr for a reading with another source.
const FrameReadingKind *frame_reading_kind(const DeviceReadingRow &row) {
  if (std::holds_alternative<EventSource>(row.source))
    return &EVENT_READING_KIND;
  if (std::holds_alternative<LimitationSource>(row.source))
    return &LIMITATION_READING_KIND;
  return nullptr;
}

/// Room for a reading's value printed with %g.
constexpr size_t READING_TEXT_SIZE = 24;

/// A reading's value as the state-change log line prints it: the number as stored, or "unknown".
std::string format_reading_value(const std::optional<float> &value) {
  char text[READING_TEXT_SIZE];
  snprintf(text, sizeof(text), "%g", static_cast<double>(value.value_or(NAN)));
  return value.has_value() ? std::string(text) : std::string("unknown");
}

}  // namespace

bool DeviceReadingPoller::read_frame_(const std::string &device_id, const DeviceReadingRow &row) {
  const FrameReadingKind *kind = frame_reading_kind(row);
  IoDevice *dev = this->registry_.get(device_id);
  if (kind == nullptr || dev == nullptr)
    return false;
  PeriodicPollPolicy &policy = this->policy_;
  const std::string key = reading_key(device_id, row.reading);

  // Events and limitations are values of the whole unit: zone 1.
  IoFrame request;
  if (!kind->build(request, this->node_id_, *dev, row))
    return false;

  // retry_after_fail_ms = 0 keeps the status-poll backoff ladder out of the way; a miss is counted
  // by this poll's own schedule instead.
  IoFrame response;
  const RequestResult result = this->hub_.exchange(device_id, request, response, PERIODIC_POLL_MAX_TRIES);

  // A reply consumed inside the blocking exchange never reaches the normal receive path.
  dev = this->registry_.get(device_id);
  if (dev == nullptr)
    return false;
  std::optional<float> value;
  std::string detail_text;
  bool limit_changed = false;
  if (result == RequestResult::REPLY) {
    // The device transmitted, whatever it said: stamp link health the way the status path does.
    detail::update_link_health(*dev, *this->radio_);
    uint8_t raw[FRAME_MAX_SIZE] = {0};
    const uint8_t raw_len = serialize(response, raw, sizeof(raw));
    detail::log_component_capture(*this->radio_, kind->capture_tag, raw, raw_len, &response);
    // A second question only when the first answer asks for it (a limit that rain alone does not explain). Its
    // silence or error costs the poll nothing: the first answer is then judged alone.
    IoFrame follow_up_response;
    bool follow_up_answered = false;
    IoFrame follow_up_request;
    if (kind->build_follow_up != nullptr && kind->build_follow_up(follow_up_request, this->node_id_, *dev, response)) {
      follow_up_answered = this->hub_.exchange(device_id, follow_up_request, follow_up_response,
                                               PERIODIC_POLL_MAX_TRIES) == RequestResult::REPLY;
      dev = this->registry_.get(device_id);
      if (dev == nullptr)
        return false;
      if (follow_up_answered) {
        detail::update_link_health(*dev, *this->radio_);
        uint8_t follow_up_raw[FRAME_MAX_SIZE] = {0};
        const uint8_t follow_up_len = serialize(follow_up_response, follow_up_raw, sizeof(follow_up_raw));
        detail::log_component_capture(*this->radio_, kind->follow_up_capture_tag, follow_up_raw, follow_up_len,
                                      &follow_up_response);
      }
    }
    const std::optional<uint16_t> limit_before = dev->minimum_limit_raw;
    value =
        kind->decode(device_id, *dev, response, follow_up_answered ? &follow_up_response : nullptr, row, detail_text);
    limit_changed = decisions::limit_change_reads_status(limit_before, dev->minimum_limit_raw);
    if (!value.has_value() && kind->warn_undecoded && policy.first_error_reply(key)) {
      char hex[FRAME_LOG_HEX_BUFFER_SIZE];
      bytes_to_hex(response.data, response.data_len, hex, sizeof(hex));
      ESP_LOGW(detail::TAG,
               "Device %s answers the %s poll with cmd=0x%02X payload=%s, a shape not decoded; its %s "
               "stays unknown",
               device_id.c_str(), row.name, response.cmd, hex, row.name);
    }
  } else if (result == RequestResult::ERROR_REPLY) {
    if (decisions::reading_refusal_ends_poll(response)) {
      this->stop_refused_(device_id, row, detail::reading_poll_interval_key(row));
      return false;
    }
    if (policy.first_error_reply(key))
      kind->warn_refused(device_id, row);
  }

  this->apply_periodic_(device_id, row.reading, value, detail_text,
                        result == RequestResult::FAILED || result == RequestResult::ACCEPTED_NO_PAYLOAD, limit_changed);
  return value.has_value();
}

void DeviceReadingPoller::stop_refused_(const std::string &device_id, const DeviceReadingRow &row,
                                        const std::string &yaml_key) {
  IoDevice *dev = this->registry_.get(device_id);
  if (dev == nullptr)
    return;
  ESP_LOGW(detail::TAG,
           "Device %s answers the %s request with COMMAND_UNKNOWN; not asking again until restart. Remove %s from "
           "this cover.",
           device_id.c_str(), row.name, yaml_key.c_str());
  mark_reading_absent(*dev, row.reading);  // drops a value held before; read() skips it from now on
  this->policy_.stop(reading_key(device_id, row.reading));
  this->registry_.notify(device_id);
}

void DeviceReadingPoller::apply_periodic_(const std::string &device_id, ReadingRef reading,
                                          const std::optional<float> &value, const std::string &detail_text,
                                          bool unanswered, bool limit_changed) {
  IoDevice *dev = this->registry_.get(device_id);
  const DeviceReadingRow *row = find_device_reading(reading.reading);
  if (dev == nullptr || row == nullptr)
    return;
  PeriodicPollPolicy &policy = this->policy_;
  const std::string key = reading_key(device_id, reading);
  const std::string label = reading_label(*row, reading.zone);
  const std::optional<float> before = reading_value(*dev, reading);
  std::optional<float> now = before;
  if (value.has_value()) {
    policy.on_poll_succeeded(key);
    now = value;
  } else if (count_poll_miss(policy, key, device_id, unanswered, label.c_str()) && row->stale == ReadingStale::DROP) {
    now.reset();  // the last reading is too old to keep showing
  }
  if (!same_reading_value(now, before)) {
    ESP_LOGI(detail::TAG, "Device %s: %s %s -> %s%s", device_id.c_str(), label.c_str(),
             format_reading_value(before).c_str(), format_reading_value(now).c_str(), detail_text.c_str());
    if (now.has_value()) {
      store_reading(*dev, reading, *now);
      // A named reading's value the hub does not offer (a boiler zone in a mode the select shows as "other") is logged
      // raw, so a report says which one it was.
      if (row->value_name != nullptr &&
          (!value_is_bounded_integer(*now, UINT8_MAX) || !named_value_is_writable(*row, static_cast<uint8_t>(*now)))) {
        ESP_LOGW(detail::TAG, "Device %s: %s reads %s, a value the hub does not write", device_id.c_str(),
                 label.c_str(), format_reading_value(now).c_str());
      }
    } else {
      clear_reading(*dev, reading);
    }
  } else if (value.has_value()) {
    // Stored all the same: an entity that waits for this reading counts it (DeviceReadingValues::answers()).
    store_reading(*dev, reading, *value);
    if (reading_logs_unchanged(*row)) {
      ESP_LOGD(detail::TAG, "Device %s: %s %s (unchanged)", device_id.c_str(), label.c_str(),
               format_reading_value(value).c_str());
    }
  }
  // A limitation that changed may have moved the device without a word to the hub: a window that rain closes, or one
  // that closes when a rain override ends, through which the rain reading itself stays on.
  if (limit_changed || decisions::reading_change_reads_status(reading_change_may_move_device(*row), before, now)) {
    ESP_LOGD(detail::TAG, "Device %s: %s %s -> %s%s: reading its status", device_id.c_str(), label.c_str(),
             format_reading_value(before).c_str(), format_reading_value(now).c_str(), detail_text.c_str());
    this->hub_.queue_status_request(device_id);
  }
  // Notify on every outcome: link health moved too, so the link sensors need the update.
  this->registry_.notify(device_id);
}

// A data-object reading is not one exchange: the transfer reader walks the object's open, blocks and close between
// loop passes, so the poll only starts the read and the answer arrives through apply_answer() or
// apply_table_answer_(). An event or limitation reading is one exchange, and its answer is applied at once.
bool DeviceReadingPoller::read(const std::string &device_id, ReadingRef reading) {
  return this->read_(device_id, reading, /*use_table=*/true);
}

const DeviceReadingRow *DeviceReadingPoller::row_to_read_now_(const std::string &device_id, ReadingRef reading) {
  const IoDevice *dev = this->registry_.get(device_id);
  const DeviceReadingRow *row = find_device_reading(reading.reading);
  if (dev == nullptr || row == nullptr || !reading_is_scheduled(*row) || !*this->initialized_ ||
      !reading_row_serves_zone(*row, reading.zone) || reading_absent(*dev, reading) ||
      !device_can_have_reading(*dev, *row))
    return nullptr;
  // A moving device is left alone (the same caution the diagnostic probe applies), like every periodic poll; asking
  // again soon is cheaper than a whole interval. Not a failure and not a reading.
  if (!effective_is_stopped(*dev)) {
    ESP_LOGD(detail::TAG, "Device %s: %s read deferred, device is moving", device_id.c_str(),
             reading_label(*row, reading.zone).c_str());
    this->policy_.defer(reading_key(device_id, reading), PERIODIC_POLL_MOVING_RETRY_MS, millis());
    return nullptr;
  }
  return row;
}

bool DeviceReadingPoller::read_(const std::string &device_id, ReadingRef reading, bool use_table) {
  const DeviceReadingRow *row = this->row_to_read_now_(device_id, reading);
  if (row == nullptr)
    return false;
  const IoDevice *dev = this->registry_.get(device_id);
  const auto *source = std::get_if<DataObjectSource>(&row->source);
  if (source == nullptr)
    return this->read_frame_(device_id, *row);
  if (use_table && source->table.has_value())
    return this->read_table_(device_id, reading, *row, *source->table, *dev);
  return this->read_entry_(device_id, reading, *row, *dev);
}

// One read in flight for each device and reading: while the last one is queued or running (it may wait long for
// another controller to go quiet), a due reading is skipped for this interval, not queued again (ADR 0108). The note
// of a single entry and that of a table are apart: a read-back runs beside a table read (ADR 0177).
bool DeviceReadingPoller::read_entry_(const std::string &device_id, ReadingRef reading, const DeviceReadingRow &row,
                                      const IoDevice &dev) {
  const auto &source = std::get<DataObjectSource>(row.source);
  const auto poll = std::ranges::find(this->polls_, reading_key(device_id, reading), &DeviceReadingPoll::key);
  if (poll != this->polls_.end()) {
    if (poll->single_in_flight) {
      ESP_LOGD(detail::TAG, "Device %s: %s read skipped, the last read is still in flight", device_id.c_str(),
               reading_label(row, reading.zone).c_str());
      return false;
    }
    // Before read(): the reader may end the read inside the call, and that answer clears the note.
    poll->single_in_flight = true;
  }
  this->hub_.queue_transfer_read(
      device_id, data_object_recipe(source, dev), data_object_offset(source, reading.zone),
      [this, device_id, reading](TransferOutcome outcome, const std::vector<uint8_t> &data) {
        this->apply_answer(device_id, reading, outcome, data);
      },
      TRANSFER_FOREIGN_QUIET_MS);
  return true;
}

bool DeviceReadingPoller::read_table_(const std::string &device_id, ReadingRef reading, const DeviceReadingRow &row,
                                      const DataObjectTable &table, const IoDevice &dev) {
  const auto &source = std::get<DataObjectSource>(row.source);
  const std::string key = reading_key(device_id, reading);
  if (const DeviceReadingPoll *own = this->find_poll(key); own != nullptr && own->table_in_flight) {
    ESP_LOGD(detail::TAG, "Device %s: %s read skipped, the last read is still in flight", device_id.c_str(),
             reading_label(row, reading.zone).c_str());
    return false;
  }
  std::vector<uint8_t> zones{reading.zone};
  for (DeviceReadingPoll &poll : this->polls_) {
    if (poll.device_id != device_id || poll.reading.reading != reading.reading)
      continue;
    if (poll.key != key) {
      // A zone without an interval is off the schedule: it was never opted in, or the device does not have it.
      if (poll.table_in_flight || this->policy_.get_interval(poll.key) == 0)
        continue;
      zones.push_back(poll.reading.zone);
    }
    // Before read(): the reader may end the read inside the call, and that answer clears the notes.
    poll.table_in_flight = true;
  }
  this->hub_.queue_transfer_read(
      device_id, data_object_recipe(source, dev), table.offset,
      [this, device_id, id = reading.reading, zones](TransferOutcome outcome, const std::vector<uint8_t> &data) {
        this->apply_table_answer_(device_id, id, zones, outcome, data);
      },
      TRANSFER_FOREIGN_QUIET_MS);
  return true;
}

void DeviceReadingPoller::apply_answer(const std::string &device_id, ReadingRef reading, TransferOutcome outcome,
                                       const std::vector<uint8_t> &data) {
  const std::string key = reading_key(device_id, reading);
  // Every outcome ends the read, including the ones the reader reports inside read(), and the device may be gone.
  if (const auto poll = std::ranges::find(this->polls_, key, &DeviceReadingPoll::key); poll != this->polls_.end())
    poll->single_in_flight = false;
  this->take_answer_(device_id, reading, outcome, data);
}

void DeviceReadingPoller::take_answer_(const std::string &device_id, ReadingRef reading, TransferOutcome outcome,
                                       const std::vector<uint8_t> &data) {
  const std::string key = reading_key(device_id, reading);
  const DeviceReadingRow *row = find_device_reading(reading.reading);
  const auto *source = row != nullptr ? std::get_if<DataObjectSource>(&row->source) : nullptr;
  if (this->registry_.get(device_id) == nullptr || source == nullptr)
    return;
  if (outcome == TransferOutcome::READ && this->read_back_twice_keys_.erase(key) > 0) {
    char hex[FRAME_LOG_HEX_BUFFER_SIZE];
    bytes_to_hex(data.data(), static_cast<uint8_t>(data.size()), hex, sizeof(hex));
    ESP_LOGD(detail::TAG, "Device %s: %s answered %s after a write, reading it again", device_id.c_str(),
             reading_label(*row, reading.zone).c_str(), hex);
    if (this->read_(device_id, reading, /*use_table=*/false))
      return;
  }
  this->end_read_(device_id, reading, outcome,
                  outcome == TransferOutcome::READ ? decode_data_object_reading(*source, data) : std::nullopt);
}

void DeviceReadingPoller::apply_table_answer_(const std::string &device_id, DeviceReading reading,
                                              const std::vector<uint8_t> &zones, TransferOutcome outcome,
                                              const std::vector<uint8_t> &data) {
  const DeviceReadingRow *row = find_device_reading(reading);
  const auto *source = row != nullptr ? std::get_if<DataObjectSource>(&row->source) : nullptr;
  for (const uint8_t zone : zones) {
    const ReadingRef ref{reading, zone};
    const auto poll = std::ranges::find(this->polls_, reading_key(device_id, ref), &DeviceReadingPoll::key);
    if (poll != this->polls_.end())
      poll->table_in_flight = false;
    if (source == nullptr)
      continue;
    this->end_read_(device_id, ref, outcome,
                    outcome == TransferOutcome::READ ? decode_data_object_table(*source, zone, data) : std::nullopt);
  }
}

void DeviceReadingPoller::end_read_(const std::string &device_id, ReadingRef reading, TransferOutcome outcome,
                                    const std::optional<float> &value) {
  IoDevice *dev = this->registry_.get(device_id);
  const DeviceReadingRow *row = find_device_reading(reading.reading);
  // A read of the table and one of the single entry can run side by side. Once one of them found the reading absent,
  // it is off the schedule, and a value from the other would stay on show without ever being read again.
  if (dev == nullptr || row == nullptr || reading_absent(*dev, reading))
    return;
  const std::string key = reading_key(device_id, reading);
  switch (outcome) {
    case TransferOutcome::READ:
      // A device that answers with its no-value pattern has answered, but a reading it does not carry; the last
      // value stays and the poll counts as a miss.
      this->apply_periodic_(device_id, reading, value, "", false);
      break;
    case TransferOutcome::NO_SUCH_OBJECT:
    case TransferOutcome::REFUSED:
      // The device says it does not have the object (an error reply or status 3), or the hub cannot ask for it: asking
      // again would only hold the device for another controller. Absent until the next boot.
      ESP_LOGW(detail::TAG, "Device %s: no %s to read (%s); it is not read again until the next boot",
               device_id.c_str(), reading_label(*row, reading.zone).c_str(), transfer_outcome_name(outcome));
      mark_reading_absent(*dev, reading);
      this->policy_.stop(key);
      this->registry_.notify(device_id);
      break;
    case TransferOutcome::NO_ANSWER:
      // Silence: asked once more soon before it counts, like the other periodic polls.
      this->apply_periodic_(device_id, reading, std::nullopt, "", true);
      break;
    case TransferOutcome::EMPTY:
    case TransferOutcome::DECLINED:
      // An empty open or a declined one (busy, another transfer open; not status 3) is a missed read, not proof
      // the object is missing: the last value stays and the next interval reads again.
    case TransferOutcome::NO_DATA:
    case TransferOutcome::MALFORMED:
    case TransferOutcome::TOO_LONG:
    case TransferOutcome::INCOMPLETE:
      // The device answered, but not with this reading's bytes; a retry soon would not change it.
      this->apply_periodic_(device_id, reading, std::nullopt, "", false);
      break;
    case TransferOutcome::ABANDONED:
      // Another controller needed the device: not the device's failure, so nothing is counted; try again soon.
      this->policy_.defer(key, PERIODIC_POLL_MISS_RETRY_MS, millis());
      break;
  }
}

// === The schedule ===

DeviceReadingPoller::DeviceReadingPoller(const uint8_t *node_id, const bool *initialized, RadioDriver *const *radio,
                                         DeviceRegistry &registry, PeriodicPollPolicy &policy,
                                         DeviceReadingPollerHub hub)
    : node_id_(node_id),
      initialized_(initialized),
      radio_(radio),
      registry_(registry),
      policy_(policy),
      hub_(std::move(hub)) {}

std::string DeviceReadingPoller::reading_key(const std::string &device_id, ReadingRef reading) {
  std::string key = device_id + "/" + std::to_string(static_cast<unsigned>(reading.reading));
  if (reading.zone > 1)
    key += "/" + std::to_string(static_cast<unsigned>(reading.zone));
  return key;
}

const DeviceReadingPoll *DeviceReadingPoller::find_poll(const std::string &key) const {
  const auto poll = std::ranges::find(this->polls_, key, &DeviceReadingPoll::key);
  return poll != this->polls_.end() ? &*poll : nullptr;
}

bool DeviceReadingPoller::has_poll(const std::string &device_id, ReadingRef reading) const {
  return this->find_poll(reading_key(device_id, reading)) != nullptr;
}

void DeviceReadingPoller::set_poll_interval(const std::string &device_id, ReadingRef reading, uint32_t interval_ms) {
  const IoDevice *dev = this->registry_.get(device_id);
  const DeviceReadingRow *row = find_device_reading(reading.reading);
  if (dev == nullptr || row == nullptr || !reading_is_scheduled(*row))
    return;
  const bool data_object = std::holds_alternative<DataObjectSource>(row->source);
  if (!device_can_have_reading(*dev, *row)) {
    ESP_LOGW(detail::TAG, "Device %s lacks the capability of the %s reading, which is not read", device_id.c_str(),
             row->name);
    return;
  }
  if (!reading_row_serves_zone(*row, reading.zone)) {
    ESP_LOGW(detail::TAG, "Device %s: %s is not read: the hub does not know its entry", device_id.c_str(),
             reading_label(*row, reading.zone).c_str());
    return;
  }
  const std::string key = reading_key(device_id, reading);
  const bool known =
      std::ranges::any_of(this->polls_, [&key](const DeviceReadingPoll &poll) { return poll.key == key; });
  if (!known && interval_ms != 0)
    this->polls_.push_back({key, device_id, reading});
  // A data-object read holds the device for seconds: its first read waits for the boot burst to pass, then follows the
  // interval (never below the minimum). A one-frame read starts at the random delay every scheduled poll starts at.
  const uint32_t interval =
      data_object && interval_ms != 0 ? std::max(interval_ms, DEVICE_READING_MIN_INTERVAL_MS) : interval_ms;
  this->policy_.set_interval(key, interval, millis(), random_uint32());
  if (data_object)
    this->policy_.set_first_poll(key, DEVICE_READING_FIRST_READ_DELAY_MS, millis());
}

void DeviceReadingPoller::take_zones_along(const std::string &key) {
  const DeviceReadingPoll *due = this->find_poll(key);
  if (due == nullptr)
    return;
  const DeviceReadingRow *row = find_device_reading(due->reading.reading);
  const auto *source = row != nullptr ? std::get_if<DataObjectSource>(&row->source) : nullptr;
  if (source == nullptr || !source->table.has_value())
    return;
  for (const DeviceReadingPoll &poll : this->polls_) {
    if (poll.key != key && poll.device_id == due->device_id && poll.reading.reading == due->reading.reading)
      this->policy_.pop_along(poll.key, key, millis(), random_uint32());
  }
}

bool DeviceReadingPoller::read_data_object(const std::string &device_id, ReadingRef reading, bool twice) {
  // A reading that the device has no schedule for has no entity to show it, so a read of it would only hold the
  // device's transport.
  if (!this->has_poll(device_id, reading))
    return false;
  if (twice)
    this->read_back_twice_keys_.insert(reading_key(device_id, reading));
  const IoDevice *dev = this->registry_.get(device_id);
  if (dev == nullptr || !decisions::commands_wait(dev->features))
    return this->read_(device_id, reading, /*use_table=*/false);
  const DeviceReadingRow *row = device_reading_row(*dev, reading.reading);
  if (row == nullptr)
    return false;
  const auto *write = row->write ? std::get_if<TransferEntryWrite>(&row->write->target) : nullptr;
  // A first answer that is discarded costs one of the reads.
  const uint8_t wanted = std::max<uint8_t>(write != nullptr ? write->entry.read_back_tries : 1, twice ? 2 : 1);
  return this->read_back_quickly_(device_id, reading, std::min(wanted, TRANSFER_READ_BACK_MAX_TRIES));
}

// === The read-back of a command that waits (ADR 0178) ===

bool DeviceReadingPoller::read_back_quickly_(const std::string &device_id, ReadingRef reading, uint8_t reads) {
  const auto poll = std::ranges::find(this->polls_, reading_key(device_id, reading), &DeviceReadingPoll::key);
  if (poll == this->polls_.end())
    return false;
  // A queued read-back runs after this write too, so it serves it, with the tries starting over.
  const bool queued = poll->read_back_left > 0;
  // Before the read is queued: the reader may end it inside the call, and that answer counts the tries.
  poll->read_back_left = reads;
  if (queued || this->queue_read_back_(device_id, reading))
    return true;
  poll->read_back_left = 0;
  return false;
}

bool DeviceReadingPoller::queue_read_back_(const std::string &device_id, ReadingRef reading) {
  const DeviceReadingRow *row = this->row_to_read_now_(device_id, reading);
  const auto *source = row != nullptr ? std::get_if<DataObjectSource>(&row->source) : nullptr;
  if (source == nullptr)
    return false;
  const IoDevice *dev = this->registry_.get(device_id);
  this->hub_.queue_transfer_read(
      device_id, data_object_recipe(*source, *dev), data_object_offset(*source, reading.zone),
      [this, device_id, reading](TransferOutcome outcome, const std::vector<uint8_t> &data) {
        this->apply_read_back_(device_id, reading, outcome, data);
      },
      decisions::transport_quiet_ms(dev->features));
  return true;
}

void DeviceReadingPoller::apply_read_back_(const std::string &device_id, ReadingRef reading, TransferOutcome outcome,
                                           const std::vector<uint8_t> &data) {
  const std::string key = reading_key(device_id, reading);
  const auto poll = std::ranges::find(this->polls_, key, &DeviceReadingPoll::key);
  if (poll == this->polls_.end())
    return;
  const DeviceReadingRow *row = find_device_reading(reading.reading);
  const auto *source = row != nullptr ? std::get_if<DataObjectSource>(&row->source) : nullptr;
  if (this->registry_.get(device_id) != nullptr && source != nullptr && poll->read_back_left > 1) {
    const bool discarded = outcome == TransferOutcome::READ && this->read_back_twice_keys_.erase(key) > 0;
    const bool usable =
        !discarded && outcome == TransferOutcome::READ && decode_data_object_reading(*source, data).has_value();
    // Asking again cannot help for an object the device does not have, or one the hub may not ask for.
    if (!usable && outcome != TransferOutcome::NO_SUCH_OBJECT && outcome != TransferOutcome::REFUSED) {
      poll->read_back_left--;
      // Refused when a read beside this one found the reading absent (ADR 0177): this answer is then the last.
      if (this->queue_read_back_(device_id, reading))
        return;
    }
  }
  poll->read_back_left = 0;
  // Nothing is left to discard once the reads are used up: the last answer counts.
  this->read_back_twice_keys_.erase(key);
  // Not apply_answer(): the note of a scheduled read that is queued beside this one stays.
  this->take_answer_(device_id, reading, outcome, data);
}

}  // namespace home_io_control
}  // namespace esphome
