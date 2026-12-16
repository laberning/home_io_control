#pragma once

/// @file decisions_status.h
/// @brief Pure rules about device status: overheard commands, rain limitation, execution state, stopped reports,
/// status-update acknowledgement order, which overheard sources to name in the log, poll timer ids, the heater
/// model check and the remaining time and settle delay of a status reply.
/// @ingroup hioc_hub
///
/// Inline, stateless helpers, testable without radio hardware or timing.

#include "proto_codecs.h"
#include "proto_commands.h"
#include "proto_constants.h"
#include "proto_device_kinds.h"
#include "device_model.h"
#include "proto_frame.h"
#include "proto_timing.h"
#include "status_poll_policy.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>
#include <string>

namespace esphome {
namespace home_io_control {
namespace decisions {

// == Overheard commands ==

/// Returns true for the commands that write to a device: an execute, a mode activation or a private
/// register write. A heard write changes the device's state, so this hub's view of it is stale; a heard
/// read (any other command) changes nothing on the device. Deliberately a short list of writes rather
/// than a list of reads, so an unknown command counts as a read.
inline bool overheard_command_writes(uint8_t cmd) {
  return cmd == CMD_EXECUTE || cmd == CMD_ACTIVATE_MODE || cmd == CMD_WRITE_PRIVATE;
}

// == Overheard sources ==

/// True for an overheard frame whose sender log_heard_controller_() names as a controller: a two-way request (the
/// first frame of an exchange that continues: START set, END clear) from a node that is neither this hub nor a
/// registered device. A reply, a single-frame exchange or one of our own devices' frames names no controller.
/// @param frame The parsed two-way frame.
/// @param own_node_id This hub's node ID.
/// @param src_registered Whether the frame's source is a registered device.
inline bool names_foreign_controller(const IoFrame &frame, const uint8_t own_node_id[NODE_ID_SIZE],
                                     bool src_registered) {
  return is_start(frame) && !is_end(frame) && !src_registered && std::memcmp(frame.src, own_node_id, NODE_ID_SIZE) != 0;
}

/// Which overheard request sources to name in the log, so a user can read a controller's node ID without the log
/// repeating a busy neighbour on every frame: each of the last SLOTS sources is named at most once per INTERVAL_MS.
/// It serves only requests from unknown controllers. With more than SLOTS sources taking turns, a new one replaces
/// the one named longest ago, so a source can be named again before INTERVAL_MS has passed. A registered device's
/// overheard status frame is not counted here: that rule is kept on its record (names_overheard_status()). Pure:
/// the caller passes the clock, and the interval is measured with unsigned subtraction, so a wrap of the
/// millisecond counter changes nothing.
class HeardSourceLog {
 public:
  /// How long a source stays quiet in the log after it was named (ms).
  static constexpr uint32_t INTERVAL_MS = 600000;
  /// Sources remembered at once; a new one replaces the one named longest ago.
  static constexpr size_t SLOTS = 4;

  /// True when @p node_id should be named now (and records that it was), false while it was named within
  /// INTERVAL_MS.
  bool should_log(const uint8_t node_id[NODE_ID_SIZE], uint32_t now_ms) {
    Slot *target = nullptr;
    for (Slot &slot : this->slots_) {
      if (slot.used && std::memcmp(slot.node_id, node_id, NODE_ID_SIZE) == 0) {
        if (now_ms - slot.logged_ms < INTERVAL_MS)
          return false;
        target = &slot;
        break;
      }
    }
    if (target == nullptr) {
      // A free slot, else the one named longest ago.
      target = &this->slots_[0];
      for (Slot &slot : this->slots_) {
        if (!slot.used) {
          target = &slot;
          break;
        }
        if (now_ms - slot.logged_ms > now_ms - target->logged_ms)
          target = &slot;
      }
    }
    std::memcpy(target->node_id, node_id, NODE_ID_SIZE);
    target->logged_ms = now_ms;
    target->used = true;
    return true;
  }

 private:
  /// One remembered source.
  struct Slot {
    uint8_t node_id[NODE_ID_SIZE]{};  ///< The source's node ID.
    uint32_t logged_ms{0};            ///< When it was last named.
    bool used{false};                 ///< The slot holds a source.
  };
  Slot slots_[SLOTS]{};
};

/// Whether a registered device's overheard status frame (an answer to another controller) is named in the log now:
/// at most once per HeardSourceLog::INTERVAL_MS for each device, however many devices another controller polls. The
/// last time is kept on the device record (IoDevice::last_overheard_named_ms), so it scales with the registry.
/// Unsigned subtraction keeps it correct across a wrap of the millisecond counter.
/// @param last_named_ms millis() of the last INFO line for this device, 0 = never.
/// @param now_ms Current millis().
/// @return True when the frame is named at INFO now (the caller then stamps @p now_ms, as 1 when that is 0), false
///         for DEBUG.
inline bool names_overheard_status(uint32_t last_named_ms, uint32_t now_ms) {
  return last_named_ms == 0 || now_ms - last_named_ms >= HeardSourceLog::INTERVAL_MS;
}

// == Passive RX handling ==

/// The order in which a 0x72 status-update acknowledgement is sent on the three channels: the channel
/// the 0x71 exchange ran on first, then the other two in their usual CH1, CH2, CH3 order. The device
/// is still listening on the channel its exchange used, so the copy that matters is not left to the
/// end of the sequence. A frequency that is not one of the three channels gives the usual order.
///
/// @param receive_freq_hz Frequency the 0x71 frame (and the challenge exchange) arrived on.
/// @return The three channel frequencies in transmit order.
inline std::array<uint32_t, 3> status_update_ack_channel_order(uint32_t receive_freq_hz) {
  std::array<uint32_t, 3> order{FREQ_CH1, FREQ_CH2, FREQ_CH3};
  if (receive_freq_hz != FREQ_CH1 && receive_freq_hz != FREQ_CH2 && receive_freq_hz != FREQ_CH3)
    return order;
  std::array<uint32_t, 3> result{receive_freq_hz, 0, 0};
  size_t next = 1;
  for (const uint32_t freq : order) {
    if (freq != receive_freq_hz)
      result[next++] = freq;
  }
  return result;
}

/// Whether a frame issue (a frame the hub did not act on) is logged at WARN rather than DEBUG. WARN only
/// when the frame is addressed to a registered device or to the hub itself: those are exchanges the hub
/// is part of, so an unhandled or rejected frame is worth a look. A frame from a registered device to a
/// broadcast address or to another controller is traffic the hub merely overheard (a heater's menu
/// beacon, a gateway polling the same device), so it stays at DEBUG however well the source is known.
///
/// @param dst_registered Frame destination is a registered device.
/// @param dst_is_us      Frame destination is the hub's own node ID.
inline bool frame_issue_is_warning(bool dst_registered, bool dst_is_us) { return dst_registered || dst_is_us; }

// == Poll timer ids ==

/// Namespace tag for `remote_poll_timer_id()` below: the node address occupies the low 24 bits,
/// and this is OR-ed in above them. Each numeric-id timer caller has its own tag (see
/// HEATING_POLL_TIMER_ID_TAG), so two timers for the same device never replace one another and an id
/// says which caller it belongs to.
constexpr uint32_t REMOTE_POLL_TIMER_ID_TAG = 0x01000000;

/// Namespace tag for `heating_poll_timer_id()`: the same node-address scheme under its own bit, so
/// a heater's regular-cadence timer and a remote-activity poll timer for the same device never replace
/// one another.
constexpr uint32_t HEATING_POLL_TIMER_ID_TAG = 0x02000000;

/// @brief Numeric `set_timeout()` id for a device's remote-activity poll timer (hub_status.cpp's
/// `schedule_status_poll_()`).
///
/// Keyed by the device's node address rather than a name, because `Component::set_timeout(const
/// char *name, ...)` stores the caller's *pointer*, not a copy of the string (its header documents
/// this: static lifetime required, use the numeric-id overload for a dynamically-built name) — see
/// `schedule_status_poll_()`'s own comment for why a per-device name can't satisfy that here. A
/// node address is unique per device, so this id is collision-free by construction.
///
/// @param node_id 3-byte device node address.
/// @return Numeric timer id, unique per device.
inline uint32_t remote_poll_timer_id(const uint8_t node_id[NODE_ID_SIZE]) {
  return REMOTE_POLL_TIMER_ID_TAG | (static_cast<uint32_t>(node_id[0]) << (2 * BITS_PER_BYTE)) |
         (static_cast<uint32_t>(node_id[1]) << BITS_PER_BYTE) | static_cast<uint32_t>(node_id[2]);
}

/// @brief Numeric `set_timeout()` id for a heater's regular-cadence poll timer
/// (`HeaterController::schedule_poll()`). Same keying as remote_poll_timer_id(), in
/// the HEATING_POLL_TIMER_ID_TAG namespace, so a poll that a linked remote triggers cannot cancel it.
/// @param node_id 3-byte device node address.
/// @return Numeric timer id, unique per device and distinct from remote_poll_timer_id().
inline uint32_t heating_poll_timer_id(const uint8_t node_id[NODE_ID_SIZE]) {
  return HEATING_POLL_TIMER_ID_TAG | (remote_poll_timer_id(node_id) & ~REMOTE_POLL_TIMER_ID_TAG);
}

// === Heater model check ===

/// @brief Runs of the one-off heater model check before the hub gives up on it for this boot. Each run
/// costs at most two register reads, and runs only on a poll the device answered.
constexpr uint8_t HEATER_MODEL_CHECK_MAX_RUNS = 3;

/// @brief What the model check suggests about a heater's declared `io_model:`.
enum class HeaterModelHint : uint8_t {
  NONE,                    ///< The answer fits the declaration: nothing to say.
  LOOKS_LIKE_RADIATOR,     ///< Declared a towel dryer, but the towel-dryer mode register holds no value.
  LOOKS_LIKE_TOWEL_DRYER,  ///< Declared as no towel dryer, but the towel-dryer mode register holds a value.
};

/// @brief Compare a heater's declared model with whether it answered the towel-dryer mode register
/// (0x0136) with a value.
/// @details Two Atlantic Adelis towel dryers answer that register with their mode; an AGILIA radiator
///          and a heater with a night light have not been read there yet, so the hint is worded "looks like" and never
///          changes behaviour. The caller only asks after the device answered the read (with or without a value).
/// @param declared The YAML model.
/// @param towel_mode_has_value True when the register's reply carried a value byte.
/// @return The hint to log, or NONE.
inline HeaterModelHint classify_heater_model_hint(DeviceModel declared, bool towel_mode_has_value) {
  if (declared == DeviceModel::TOWEL_DRYER && !towel_mode_has_value)
    return HeaterModelHint::LOOKS_LIKE_RADIATOR;
  if (declared != DeviceModel::TOWEL_DRYER && towel_mode_has_value)
    return HeaterModelHint::LOOKS_LIKE_TOWEL_DRYER;
  return HeaterModelHint::NONE;
}

/// First and last byte format_heater_model_name() prints as itself: printable ASCII, space to '~'.
constexpr uint8_t MODEL_NAME_PRINTABLE_FIRST = 0x20;
constexpr uint8_t MODEL_NAME_PRINTABLE_LAST = 0x7E;  ///< See MODEL_NAME_PRINTABLE_FIRST.

/// @brief Render a heater's model-name register (0x0119, ASCII) for a log line.
/// @details Stops at the first NUL, turns any other non-printable byte into '?', and trims trailing
///          spaces, so a padded or garbled reply still logs as one readable line.
/// @param bytes The value bytes of the reply.
/// @param len Their number.
/// @return The name; empty when the reply carried none.
inline std::string format_heater_model_name(const uint8_t *bytes, size_t len) {
  std::string name;
  for (size_t i = 0; i < len && bytes[i] != 0; i++) {
    const bool printable = bytes[i] >= MODEL_NAME_PRINTABLE_FIRST && bytes[i] <= MODEL_NAME_PRINTABLE_LAST;
    name.push_back(printable ? static_cast<char>(bytes[i]) : '?');
  }
  while (!name.empty() && name.back() == ' ')
    name.pop_back();
  return name;
}

// === Reading poll refusal ===

/// @brief Whether a device's error reply to a scheduled reading's request ends that poll for good.
///
/// Only result code 1 (RESULT_COMMAND_UNKNOWN) does: the device says it does not offer the command at all, and a VELUX
/// roof window and a VELUX blind answer the sun and battery level requests with it at every interval (issues #57 and
/// #242). Every other error code can describe a passing state (busy, priority locked), so it stays a missed poll
/// (ADR 0146).
/// @param error_reply The device's reply to the reading's request.
/// @return True for a CMD_ERROR_RESP frame whose first data byte is RESULT_COMMAND_UNKNOWN.
inline bool reading_refusal_ends_poll(const IoFrame &error_reply) {
  return error_reply.cmd == CMD_ERROR_RESP && error_reply.data_len > 0 && error_reply.data[0] == RESULT_COMMAND_UNKNOWN;
}

// === Rain limitation ===

/// @brief Which evidence path labelled a device as limited by rain.
enum class RainLimitationRule : uint8_t {
  NONE = 0,         ///< No evidence of a rain limitation.
  RAIN_ORIGINATOR,  ///< The device names the rain sensor as the originator of its last command.
  CLAMPED_COMMAND,  ///< A position command was accepted but the stopped device ended elsewhere, while
                    ///< rain protection was recently active.
};

/// @brief What one decoded status reply said, plus what the hub had predicted.
struct RainLimitationInput {
  bool has_last_command;      ///< The device record holds a well-formed last-command record.
  uint8_t originator;         ///< Its Command Originator (ORIGINATOR_* in proto_constants.h).
  bool rain_evidence_recent;  ///< A rain originator was seen from this device within RAIN_EVIDENCE_HOLD_MS.
  float predicted_target;     ///< Hub's prediction before this reply (UNKNOWN_POSITION when none stood).
  float observed_target;      ///< dev.target after decoding this reply.
  bool stopped;               ///< The device reported itself stopped.
};

/// @brief Decide which rain-limitation evidence, if any, a status reply provides.
///
/// A rain limitation is an *inference from observations*, never a prediction (ADR 0030 keeps
/// predictions apart): windows clamp an `open` to their ventilation position without sending
/// CMD_ERROR_RESP / RESULT_LIMITATION_BY_RAIN, so the only evidence is what the device reports
/// in its ordinary status replies. Rule order matters: the originator rule is the direct
/// evidence and wins; the clamp rule only applies while earlier rain evidence is still fresh.
/// @param in What the reply said and what had been predicted.
/// @return The rule that fired, or RainLimitationRule::NONE.
[[nodiscard]] inline RainLimitationRule rain_limitation_rule(const RainLimitationInput &in) {
  if (in.has_last_command && in.originator == ORIGINATOR_RAIN_SENSOR)
    return RainLimitationRule::RAIN_ORIGINATOR;
  if (in.rain_evidence_recent && in.stopped && in.predicted_target != UNKNOWN_POSITION &&
      in.observed_target != UNKNOWN_POSITION && !has_reached_target_position(in.predicted_target, in.observed_target))
    return RainLimitationRule::CLAMPED_COMMAND;
  return RainLimitationRule::NONE;
}

/// @brief True when rain_limitation_rule() finds evidence of a rain limitation.
[[nodiscard]] inline bool is_rain_limited(const RainLimitationInput &in) {
  return rain_limitation_rule(in) != RainLimitationRule::NONE;
}

/// @brief Name of a rain-limitation rule for log lines.
[[nodiscard]] inline const char *rain_limitation_rule_name(RainLimitationRule rule) {
  switch (rule) {
    case RainLimitationRule::RAIN_ORIGINATOR:
      return "rain_originator";
    case RainLimitationRule::CLAMPED_COMMAND:
      return "clamped_command";
    case RainLimitationRule::NONE:
      break;
  }
  return "none";
}

// === Rain sensor from the minimum limitation ===

/// A window with a wired rain sensor limits its own opening while it rains. Home Assistant's VELUX
/// integration reads that limit and calls it rain from this minimum limit upward (observed values
/// 89, 91, 93 and 100 %).
static constexpr uint8_t RAIN_MINIMUM_LIMIT_PERCENT = 89;
/// Percent value of a fully limited position, the divisor of the raw position coding.
static constexpr uint16_t POSITION_FULL_PERCENT = 100;
/// Raw position units per percent (512).
static constexpr uint16_t POSITION_RAW_PER_PERCENT = STATUS_POS_MAX / POSITION_FULL_PERCENT;
static_assert(POSITION_RAW_PER_PERCENT * POSITION_FULL_PERCENT == STATUS_POS_MAX,
              "the raw rain threshold must be an exact multiple of one percent");
/// RAIN_MINIMUM_LIMIT_PERCENT in the raw position coding (0xB200).
static constexpr uint16_t RAIN_MINIMUM_LIMIT_RAW = POSITION_RAW_PER_PERCENT * RAIN_MINIMUM_LIMIT_PERCENT;

/// @brief Rain from the raw value of a minimum-limitation reply.
/// @param value_raw Big-endian raw value in position coding (LimitationStatus::value_raw).
/// @return nullopt for a value above STATUS_POS_MAX (not a percentage), true (rain) at or above
///         RAIN_MINIMUM_LIMIT_RAW, false (dry) below it.
[[nodiscard]] inline std::optional<bool> rain_from_minimum_limit(uint16_t value_raw) {
  if (value_raw > STATUS_POS_MAX)
    return std::nullopt;
  return value_raw >= RAIN_MINIMUM_LIMIT_RAW;
}

/// @brief Rain from a decoded limitation reply: the one place that knows which reply fields
/// decide. The value counts when the result code in the status byte is 0, whatever the state
/// bits (ADR 0125); originator and remaining time do not count.
/// @param status A decoded CMD_LIMITATION_STATUS_RESP payload.
/// @return nullopt for a non-zero result code (the device gave no value), else rain_from_minimum_limit().
/// \todo Experimental for a device other than VELUX: no capture shows a Somfy device under a rain or
///       wind lock, so a wet reading from one is unconfirmed (a dry one is the measured case).
[[nodiscard]] inline std::optional<bool> rain_from_limitation_reply(const LimitationStatus &status) {
  if (result_code_of(status.status_byte) != 0)
    return std::nullopt;
  return rain_from_minimum_limit(status.value_raw);
}

/// @brief Whether a limitation reply with this minimum limit needs the window's entry read as well.
/// @details The minimum read alone settles a window that reads no limit (dry) and one that reads a rain-sized limit
///          (RAIN_MINIMUM_LIMIT_RAW or more). Only a limit in between has more than one possible cause: a remote's
///          rain override or another lock. Such a poll asks the window's entry (create_limitation_entry_read()), so
///          every other poll sends the frames it always sent. While the hub's own rain override runs, the sensor is on
///          whatever the entry says (rain_from_limitation_answers()), so nothing more is asked then.
/// @param status A decoded minimum-limitation reply.
/// @param own_override_running own_rain_override_shows_rain() of the device.
/// @return True for a reply with result code 0 and a limit above 0 % and below RAIN_MINIMUM_LIMIT_RAW, while the hub's
///         own rain override does not run.
[[nodiscard]] inline bool rain_poll_needs_entry_read(const LimitationStatus &status, bool own_override_running) {
  return !own_override_running && result_code_of(status.status_byte) == 0 && status.value_raw > 0 &&
         status.value_raw < RAIN_MINIMUM_LIMIT_RAW;
}

/// How long after its first command the hub holds the sensor on for a rain override it started itself: the override
/// time the command asked for (RAIN_OVERRIDE_DURATION_S) plus one limitation time step, so a window that counts the
/// time in whole steps has ended its override by then.
static constexpr uint32_t OWN_RAIN_OVERRIDE_HOLD_MS = (RAIN_OVERRIDE_DURATION_S + LIMITATION_TIME_STEP_S) * 1000U;
/// The minimum limit a window reads during a rain override the hub started: none, like dry weather (corpus
/// `velux_window_probe_limitation_entry_hub_override_sx1262`, issue #272).
static constexpr uint16_t OWN_RAIN_OVERRIDE_MINIMUM_LIMIT_RAW = 0x0000;

/// @brief Whether the rain override that the hub started itself still runs.
/// @details After the hub's own override the window reads like dry weather in every limitation read (corpus
///          `velux_window_probe_limitation_entry_hub_override_sx1262`, issue #272), so the hub remembers it
///          (IoDevice::own_rain_override_started_ms), for its own next open in rain (ADR 0165) and for the rain
///          reading (own_rain_override_shows_rain()). It ends at OWN_RAIN_OVERRIDE_HOLD_MS, or when a status read
///          after the start shows the cover closed and stopped: closing the window ends the override at once. The
///          rain poll forgets an override that is over, so a wrapped millis() never brings it back.
/// @param dev The device record.
/// @param now_ms The current millis() value.
/// @return False when the hub started no override, or it has ended.
[[nodiscard]] inline bool own_rain_override_running(const IoDevice &dev, uint32_t now_ms) {
  if (!dev.own_rain_override_started_ms.has_value())
    return false;
  const uint32_t started = *dev.own_rain_override_started_ms;
  if (now_ms - started >= OWN_RAIN_OVERRIDE_HOLD_MS)
    return false;
  const bool status_after_start = static_cast<int32_t>(dev.last_status - started) > 0;
  const bool closed = dev.position != UNKNOWN_POSITION &&
                      (dev.inverted ? dev.position <= 0.0F : dev.position >= static_cast<float>(POSITION_FULL_PERCENT));
  return !(status_after_start && closed && dev.is_stopped);
}

/// @brief Whether the hub's own rain override holds the rain reading on: it runs, and it opened the window while the
/// reading showed rain. One that started in weather the reading called dry changes nothing the sensor should show.
/// @param dev The device record.
/// @param now_ms The current millis() value.
[[nodiscard]] inline bool own_rain_override_shows_rain(const IoDevice &dev, uint32_t now_ms) {
  return dev.own_rain_override_in_rain && own_rain_override_running(dev, now_ms);
}

/// @brief The rain state from the minimum-limitation reply, the window's entry answer and what the hub knows.
/// @details A limit of RAIN_MINIMUM_LIMIT_PERCENT or more is rain, as always (ADR 0050). Below it the value rule
///          reads dry, except where a cause is known:
///          - the hub's own rain override runs (@p own_override_running): rain, because the window then reads dry;
///          - the entry names the rain sensor as originator: rain;
///          - the entry names the user as originator, which is a remote's rain override: the state it had before,
///            because the limit says nothing about the weather then (dry when none was known, the value rule).
///          The entry is read only for a limit that rain_poll_needs_entry_read() accepts; a missing or refused
///          entry leaves the value rule.
///          One VELUX window confirmed the rule in rain, through a remote's override and the hub's own (issue #272).
/// @param status The decoded minimum-limitation reply.
/// @param entry The decoded entry answer, empty when none was asked for or none came.
/// @param previous The rain state before this poll, empty when none was known.
/// @param own_override_running own_rain_override_shows_rain() of the device.
/// @return nullopt for a non-zero result code or a value that is not a percentage, else the rain state.
[[nodiscard]] inline std::optional<bool> rain_from_limitation_answers(const LimitationStatus &status,
                                                                      const std::optional<LimitationEntry> &entry,
                                                                      std::optional<bool> previous,
                                                                      bool own_override_running) {
  const std::optional<bool> by_value = rain_from_limitation_reply(status);
  if (!by_value.has_value() || *by_value)
    return by_value;
  if (own_override_running)
    return true;
  if (!entry.has_value() || result_code_of(entry->status_byte) != 0 ||
      !rain_poll_needs_entry_read(status, own_override_running))
    return by_value;
  if (entry->originator == ORIGINATOR_RAIN_SENSOR)
    return true;
  if (entry->originator == ORIGINATOR_USER_REMOTE)
    return previous.value_or(false);
  return by_value;
}

/// @brief Whether a changed reading is a reason to read the device's status.
/// @details A limitation of the device (rain protection, a lock) can move it by itself, so a change the hub learns
///          of through a poll may have moved the device without a word to the hub; one status read shows where it
///          is. The first value after boot (nothing known before) and a drop to unknown say nothing about a change
///          of the device, so they read nothing. Like a linked remote's press, the reading is a hint: the position
///          always comes from the device's own status.
/// @param may_move_device Whether the reading's row is a limitation (reading_change_may_move_device()).
/// @param before The stored value before the poll.
/// @param now The value after the poll.
/// @return True when both values are known and differ, on a reading that can move the device.
[[nodiscard]] inline bool reading_change_reads_status(bool may_move_device, const std::optional<float> &before,
                                                      const std::optional<float> &now) {
  return may_move_device && before.has_value() && now.has_value() && *before != *now;
}

/// @brief Whether a changed minimum limit is a reason to read the device's status.
/// @details The rain state can stay the same while the limit changes: it stays on through a rain override
///          (rain_from_limitation_answers()), and a window closes by itself when the override ends and its limit comes
///          back. So the limit is compared as well as the reading (reading_change_reads_status()).
///          The first limit after boot says nothing about a change.
/// @param before IoDevice::minimum_limit_raw before the poll.
/// @param now IoDevice::minimum_limit_raw after the poll.
/// @return True when both limits are known and differ.
[[nodiscard]] inline bool limit_change_reads_status(const std::optional<uint16_t> &before,
                                                    const std::optional<uint16_t> &now) {
  return before.has_value() && now.has_value() && *before != *now;
}

// === Execution state ===

/// @brief True when a device in this state is moving or about to: waiting for its turn (2), waiting for
/// power (3) or executing (4).
///
/// A queued cover is part of the move that follows, so it is followed like a running one. 0 (unable to
/// execute), 1 (error during the last move) and 5 (done) are at rest. UNDEFINED is not a state; the
/// caller falls back on the stopped bit (reads_stopped_by_status_byte()).
/// @param state State read from byte 0 of a status reply (execution_state_of()).
[[nodiscard]] inline bool is_executing(ExecutionState state) {
  return state == ExecutionState::WAITING_FOR_EXECUTING || state == ExecutionState::WAITING_FOR_POWER ||
         state == ExecutionState::EXECUTING;
}

/// @brief Does byte 0 of a status reply say the device is at rest?
///
/// The execution state decides (is_executing()). A byte whose bits [2:0] hold 6 or 7 has no state, and
/// its STATUS_STOPPED bit decides as it did before the state was read.
/// @param status_byte Byte 0 of the reply's payload.
[[nodiscard]] inline bool reads_stopped_by_status_byte(uint8_t status_byte) {
  const ExecutionState state = execution_state_of(status_byte);
  if (state == ExecutionState::UNDEFINED)
    return (status_byte & STATUS_STOPPED) != 0;
  return !is_executing(state);
}

/// @brief True when the execution state says the cover waits for its turn or for power (state 2 or 3).
///
/// A waiting cover holds its remaining time by design, so a report in a waiting state is not evidence
/// of a stuck move (ADR 0085): it neither backs the progress reads off nor counts toward the frozen
/// count that applies once the cover runs.
/// @param state The device's recorded execution state.
[[nodiscard]] inline bool is_waiting(ExecutionState state) {
  return state == ExecutionState::WAITING_FOR_EXECUTING || state == ExecutionState::WAITING_FOR_POWER;
}

/// @brief The execution state the hub records and shows for a state read from a status answer.
///
/// A device on a shared power supply may answer every command with "waiting for power" in the
/// acknowledgement, even when nothing else is moving, and report its real state at the first status
/// read. A waiting state in a command acknowledgement therefore counts as moving but is recorded as
/// EXECUTING, so it never shows as a waiting issue; a status reply or report shows its state as read
/// (ADR 0085).
/// @param state State read from byte 0 (execution_state_of()).
/// @param from_command_ack True for the acknowledgement of the hub's own command.
[[nodiscard]] inline ExecutionState shown_execution_state(ExecutionState state, bool from_command_ack) {
  return (from_command_ack && is_waiting(state)) ? ExecutionState::EXECUTING : state;
}

/// @brief True when a count in the remaining time that does not fall should back the progress reads off.
///
/// Only a frozen count while the cover claims to execute (or has no state) is a stuck one; a waiting
/// cover keeps the cadence the count gives (ADR 0085). The follow-up window still ends a cover that
/// never settles.
/// @param state The device's recorded execution state.
[[nodiscard]] inline bool backs_off_frozen_count(ExecutionState state) { return !is_waiting(state); }

// === Result code of an EXECUTE reply ===

/// @brief What the hub does about the result code in the reply to an EXECUTE.
enum class ExecuteResultCodeReport : uint8_t {
  NONE,                 ///< Code 0: the command was taken without complaint.
  SPEED_BLOCK_UNKNOWN,  ///< Code 5 after a frame with the speed block: the device has no speed parameter.
  VALUE_ADJUSTED,       ///< Code 10: the device took the command and adjusted a value of it. Logged at DEBUG.
  OTHER_CODE,           ///< Any other non-zero code, the first time this device answers with it: a warning.
  OTHER_CODE_REPEATED,  ///< A non-zero code this device already answered with in this boot: logged at DEBUG.
};

/// A result code is the five bits above the execution state (error_resp_code()), 0..31, so each code has its own
/// bit in a uint32_t.
static constexpr uint8_t RESULT_CODE_MASK = 0x1F;
static_assert(error_resp_code(UINT8_MAX) == RESULT_CODE_MASK, "every result code needs its own bit in a uint32_t");

/// @brief The bit of a result code in a device's set of codes already reported (IoDevice::reported_result_codes).
/// @param code A result code, 0..31 (result_code_of()).
[[nodiscard]] constexpr uint32_t result_code_bit(uint8_t code) { return uint32_t{1} << (code & RESULT_CODE_MASK); }

/// @brief True when a result code is already in a device's set of reported codes.
/// @param reported_codes The device's codes already reported in this boot, one result_code_bit() each.
/// @param code A result code, 0..31 (result_code_of()).
[[nodiscard]] constexpr bool result_code_reported(uint32_t reported_codes, uint8_t code) {
  return (reported_codes & result_code_bit(code)) != 0;
}

/// @brief Classify the result code of a reply to an EXECUTE.
///
/// The state in the same byte is unaffected: a device that answers `2C` (code 5, state 4) is running the
/// move. Code 5 after the 6-byte form names a parameter the request did not carry, so it is not
/// attributed to the speed block. A device that answers every move with the same code would otherwise
/// warn on every command, so each other code warns the first time a device answers with it in a boot and
/// is logged at DEBUG afterwards, per device and code, as the speed-block case warns once.
///
/// Code 10, "parameter incoherence / adjustment", is no complaint: the device runs the command with a value it
/// changed. The VELUX KLF 200 API specification (v3.18, section 13, below Table 275 "Access Methods") names it as the
/// status of a command that carries a read-only functional parameter with a value other than "Ignore". A VELUX
/// skylight blind answers its own KLR 200 with it on a plain open and then moves (corpus
/// `velux_klr200_exchange_execute_open_2g4`), and an Atlantic Explorer V4 water heater answers with it when it
/// rounds a target (pull request #246). The status read that follows a command shows the
/// value the device kept, so the code is only logged at DEBUG.
/// @param status_byte Byte 0 of the reply's payload.
/// @param request_had_speed_block True when the EXECUTE carried functional parameter 1
///        (execute_carries_speed_block()).
/// @param reported_codes The device's codes already reported in this boot, one result_code_bit() each.
[[nodiscard]] inline ExecuteResultCodeReport classify_execute_result_code(uint8_t status_byte,
                                                                          bool request_had_speed_block,
                                                                          uint32_t reported_codes) {
  const uint8_t code = result_code_of(status_byte);
  if (code == 0)
    return ExecuteResultCodeReport::NONE;
  if (code == error_resp_code(RESULT_PARAMETER_UNKNOWN) && request_had_speed_block)
    return ExecuteResultCodeReport::SPEED_BLOCK_UNKNOWN;
  if (code == error_resp_code(RESULT_PARAMETER_INCOHERENCE_ADJUSTMENT))
    return ExecuteResultCodeReport::VALUE_ADJUSTED;
  if (result_code_reported(reported_codes, code))
    return ExecuteResultCodeReport::OTHER_CODE_REPEATED;
  return ExecuteResultCodeReport::OTHER_CODE;
}

/// @brief The result byte of a reply to an EXECUTE in which the device kept to a limit of its own in place of the
/// command, or 0 for every other reply.
///
/// Code 9, "parameter limitation adjustment", is the one code of a normal reply that makes the command's end a
/// different one: a VELUX INTEGRA CVP 060090 flat roof window under its rain protection answered six opens at raised
/// priority and its own remote's plain open with the reply byte `4D` (code 9, state 5) and stayed closed (issue #272).
/// The device closed the exchange, so this is no refusal, and it did not do what the command asked, so it is no plain
/// success either (CommandAnswer::Kind::LIMITED). Every other code leaves the command taken: code 10 says the device
/// adjusted a value and ran the command, and code 5 after a speed block names a parameter the device lacks while it
/// moves (classify_execute_result_code()).
/// @param status_byte Byte 0 of the reply's payload.
/// @return The code in the form a CMD_ERROR_RESP carries it (RESULT_PARAMETER_LIMITATION_ADJUSTMENT), so a limited
///         reply and a refusal name one table; 0 when the device did not keep to a limit.
[[nodiscard]] inline uint8_t execute_reply_limit_result(uint8_t status_byte) {
  return result_code_of(status_byte) == error_resp_code(RESULT_PARAMETER_LIMITATION_ADJUSTMENT)
             ? RESULT_PARAMETER_LIMITATION_ADJUSTMENT
             : uint8_t{0};
}

// === Result code of a status read's reply ===

/// @brief What the hub does about the result code in the reply to a status read.
enum class StatusReadResultCodeReport : uint8_t {
  NONE,               ///< Code 0: nothing to report.
  PARAMETER_UNKNOWN,  ///< Code 5, the first time this device answers a status read with it: logged at INFO.
  OTHER_CODE,         ///< Any other non-zero code, the first time this device answers a status read with it: a warning.
  REPEATED,           ///< A non-zero code this device already answered a status read with in this boot: DEBUG.
};

/// @brief Classify the result code of a reply to a status read.
///
/// The values the reply carries are applied whatever the code. Code 5 says the device lacks a parameter the read
/// asked for, and every captured answer with it still carries the main parameter: nine VELUX devices polled by
/// their own KLF 200 (corpus `velux_klf200_statuspoll_roundrobin_868_sx1262`), a VELUX SML
/// (`velux_sml_probe_status_mp_fp_waiting_for_power`), an Atlantic Adelis towel dryer
/// (`atlantic_adelis_probe_status_mp_fp`), an Atlantic Calypso water heater
/// (`atlantic_calypso_probe_status_mp_fp`) and a Sauter Guelma (`sauter_guelma_probe_status_fp_high`) all answer
/// the read of functional parameters 1 to 7 with `2D`. The hub chooses that read itself for a register heater, so
/// code 5 is noted once per device and boot at INFO; any other code warns once per device and code, because no
/// capture shows one and the warning brings the capture that decides what it means. A repeat is logged at DEBUG.
///
/// The set of reported codes is the device's own for status reads, separate from the one of its EXECUTE replies,
/// so an EXECUTE's code does not silence a read's.
/// @param status_byte Byte 0 of the reply's payload.
/// @param reported_codes The device's codes already reported for status reads in this boot, one result_code_bit()
///        each.
[[nodiscard]] inline StatusReadResultCodeReport classify_status_read_result_code(uint8_t status_byte,
                                                                                 uint32_t reported_codes) {
  const uint8_t code = result_code_of(status_byte);
  if (code == 0)
    return StatusReadResultCodeReport::NONE;
  if (result_code_reported(reported_codes, code))
    return StatusReadResultCodeReport::REPEATED;
  return code == error_resp_code(RESULT_PARAMETER_UNKNOWN) ? StatusReadResultCodeReport::PARAMETER_UNKNOWN
                                                           : StatusReadResultCodeReport::OTHER_CODE;
}

// === Stopped reports ===

/// @brief What the hub makes of one status report's movement state.
enum class StoppedReport : uint8_t {
  MOVING,                 ///< The device reports itself moving.
  STOPPED,                ///< Stopped on its target (within STATUS_POS_TOLERANCE_RAW), or with no
                          ///< known target or position to compare.
  STOPPED_CONFIRMED,      ///< Stopped off its target, as in the remembered report: at rest there.
  STOPPED_UNCONFIRMABLE,  ///< Stopped off its target and no follow-up poll will run, so the
                          ///< device's own flag stands.
  SETTLING,               ///< Stopped off its target for the first time: treated as moving until
                          ///< the next report confirms it.
};

/// @brief One decoded status report, plus what the hub remembers and whether it will poll again.
struct StoppedReportInput {
  bool reported_stopped{true};       ///< The report says at rest (decisions::reads_stopped_by_status_byte()).
  float target{UNKNOWN_POSITION};    ///< Decoded target, or UNKNOWN_POSITION.
  float position{UNKNOWN_POSITION};  ///< Decoded current position, or UNKNOWN_POSITION.
  StopCandidate candidate{};         ///< The last off-target "stopped" report, if any.
  bool follow_up_possible{false};    ///< A tracked follow-up poll will run (StatusPollPolicy is tracking).
  bool has_motion{true};             ///< False for a device without motion (device_has_no_motion()): a
                                     ///< heater's target and current are a setpoint and a reading, and
                                     ///< their difference is no movement.
};

/// @brief Decide whether a "stopped" report means at rest.
///
/// A cover can come to rest off its target and report STOPPED there (corpus captures named on
/// StopCandidate). The device's flag is trusted once two reports agree on the same target
/// and the same current position; the first such report keeps the device "moving" for one more
/// poll. Comparing the target as well keeps a device safe that answers "stopped" with a newly
/// commanded target before its motor starts: the report before the command had the old target,
/// so it can never confirm. With no follow-up poll to confirm by, the device's flag stands, or the
/// device would read moving with nothing left to correct it.
///
/// Known bound: a device that answers "stopped, new target, old position" on two polls in a row
/// before its motor starts (a start delay longer than one settle poll, about 3 s) is taken as at
/// rest and polling ends. No captured device does this.
/// @param in The report and the hub's memory of the previous one.
/// @return The verdict; stopped_report_at_rest() says whether it means at rest.
[[nodiscard]] inline StoppedReport classify_stopped_report(const StoppedReportInput &in) {
  if (!in.reported_stopped)
    return StoppedReport::MOVING;
  if (!in.has_motion || in.target == UNKNOWN_POSITION || in.position == UNKNOWN_POSITION ||
      has_reached_target_position(in.target, in.position))
    return StoppedReport::STOPPED;
  if (in.candidate.armed() && has_reached_target_position(in.candidate.target, in.target) &&
      has_reached_target_position(in.candidate.position, in.position))
    return StoppedReport::STOPPED_CONFIRMED;
  if (!in.follow_up_possible)
    return StoppedReport::STOPPED_UNCONFIRMABLE;
  return StoppedReport::SETTLING;
}

/// @brief True when a verdict means the device is at rest.
[[nodiscard]] inline bool stopped_report_at_rest(StoppedReport report) {
  return report != StoppedReport::MOVING && report != StoppedReport::SETTLING;
}

/// @brief True when a verdict leaves an off-target report to remember for the next one.
///
/// Kept after a confirmation too, so a later poll that finds the device still resting at the same
/// place confirms at once instead of settling again.
[[nodiscard]] inline bool stopped_report_keeps_candidate(StoppedReport report) {
  return report == StoppedReport::STOPPED_CONFIRMED || report == StoppedReport::STOPPED_UNCONFIRMABLE ||
         report == StoppedReport::SETTLING;
}

// === Status reply layout and settle delay ===

/// MSB of the 16-bit remaining travel time (seconds) in a status reply (0x04 to a 0x03 poll).
constexpr uint8_t PRIVATE_RESPONSE_REMAINING_TIME_OFFSET = 6;
/// A status reply shorter than this (a 6-byte VELUX reply) carries no remaining time.
constexpr uint8_t PRIVATE_RESPONSE_REMAINING_TIME_MIN_DATA_LEN = 8;
constexpr uint16_t PRIVATE_RESPONSE_REMAINING_TIME_NONE = 0xFFFF;    ///< All bits set: no remaining time provided.
constexpr uint32_t PRIVATE_RESPONSE_REMAINING_TIME_SCALE_MS = 1000;  ///< The remaining time counts in seconds.
/// Observed covers come to rest up to about a second after the count runs out (issue #178).
constexpr uint32_t PRIVATE_RESPONSE_REMAINING_TIME_BIAS_MS = 1000;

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
[[nodiscard]] inline std::optional<uint16_t> decode_remaining_time_s(const IoFrame &frame, bool trust_position) {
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
/// @param interval_ms The device's configured poll interval in ms, 0 when it has none
/// (StatusPollPolicy::get_interval()).
/// @return Delay in milliseconds, or 0 if the device is stopped.
[[nodiscard]] inline uint32_t compute_private_response_delay_ms(const IoDevice &dev,
                                                                std::optional<uint16_t> remaining_s,
                                                                uint32_t interval_ms) {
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
  return settle_delay_ms(interval_ms, remaining_delay_ms, /*cap_for_stop=*/false);
}

/// @brief Compute the delay before the next status poll for a device‑originated status update.
/// @param dev Device record.
/// @param interval_ms The device's configured poll interval in ms, 0 when it has none
/// (StatusPollPolicy::get_interval()).
/// @return Delay in milliseconds for tracked polling; 0 if stopped.
[[nodiscard]] inline uint32_t compute_status_update_delay_ms(const IoDevice &dev, uint32_t interval_ms) {
  if (effective_is_stopped(dev))
    return 0;
  // Device-originated updates carry no remaining time and are never STOP replies.
  return settle_delay_ms(interval_ms, /*remaining_delay_ms=*/0, /*cap_for_stop=*/false);
}

}  // namespace decisions
}  // namespace home_io_control
}  // namespace esphome
