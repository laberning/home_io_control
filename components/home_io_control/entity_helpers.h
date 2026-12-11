#pragma once

/// @file entity_helpers.h
/// @brief Conversions, renderers and device bookkeeping shared by the hub, its collaborators and its Home
/// Assistant entities.
/// @ingroup hioc_hub
///
/// Carries no dependency on the hub itself, so an entity can include this header instead of the
/// hub's private helpers (make include-graph enforces that split).

#include "binary_entity_positions.h"
#include "log_helpers.h"
#include "proto_codecs.h"
#include "proto_constants.h"
#include "proto_device_kinds.h"
#include "device_model.h"
#include "device_readings.h"
#include "device_types.h"
#include "proto_frame.h"
#include "proto_sizes.h"

#include "esphome/core/hal.h"

#include <array>
#include <cinttypes>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <optional>
#include <string>

namespace esphome {
namespace home_io_control {
namespace detail {

// ============================================================================
// Shared constants
// ============================================================================

inline constexpr float BINARY_ENTITY_ON_POSITION_THRESHOLD =
    50.0F;  ///< Shared 0-100 cutoff: values below this mean binary "on".

/// @brief Shared inbound-update guard for binary endpoints (light, switch, fan).
///
/// Accepts only a settled (stopped) status with a known position. Covers and locks intentionally use
/// their own richer guards instead of this filter.
/// @param dev Updated device record.
inline bool is_settled_with_position(const IoDevice &dev) {
  return dev.position != UNKNOWN_POSITION && effective_is_stopped(dev);
}

// ============================================================================
// Capability checks shared by the hub's queue entries and the actuator commands
// ============================================================================

/// @brief Is the given position value an on/off binary encoding?
/// @param position Position value to test.
/// @return true if position equals BINARY_ENTITY_ON_POSITION or BINARY_ENTITY_OFF_POSITION.
inline bool is_binary_entity_position(uint8_t position) {
  return position == BINARY_ENTITY_ON_POSITION || position == BINARY_ENTITY_OFF_POSITION;
}

/// @brief Does the device's (type, subtype) row match the expected HA entity class?
/// UNKNOWN devices always match to keep imported/discovered devices working.
/// @param dev IoDevice to check.
/// @param expected Desired capability class (COVER, LIGHT, SWITCH, etc.).
/// @return true if the device's row class matches or the type is UNKNOWN.
inline bool known_device_matches_entity_class(const IoDevice &dev, DeviceCapabilityClass expected) {
  return dev.type == DeviceType::UNKNOWN || device_capability_class(dev.type, dev.subtype) == expected;
}

/// @brief Does the device kind answer a status read at all?
/// @details False for a kind with device_feature::NO_STATUS_READ, a device that has no state to poll: the hub
///          never arms, queues or sends a status poll for it (the request after boot, a refresh, the poll after
///          another controller's traffic, a heater's regular poll), while commands reach it as usual. Two kinds
///          carry it: the Atlantic heat pump, which keeps its values in data objects, and the interface for
///          pilot-wire heaters, whose status carries no heating level. The one place that rule lives.
/// @param dev IoDevice to check.
inline bool device_reads_status(const IoDevice &dev) {
  return !has_feature(dev.features, device_feature::NO_STATUS_READ);
}

/// @brief Does the device support status requests?
/// UNKNOWN devices pass through.
/// @param dev IoDevice to check.
/// @return true if the device's (type, subtype) row is polled (status request or heater poll), or
///         the type is UNKNOWN.
inline bool known_device_supports_status_requests(const IoDevice &dev) {
  // A heater is polled over its register protocol rather than with the 0x03 status request, but it
  // is polled all the same, and so is a water heater (HeaterController::poll()).
  return device_reads_status(dev) &&
         (dev.type == DeviceType::UNKNOWN || device_takes_execute_position(dev.type, dev.subtype) ||
          device_supports_climate_control(dev.type, dev.subtype) ||
          has_feature(dev.features, device_feature::WATER_HEATER));
}

/// @brief Can this device accept an execute (position) command?
/// The device's entity class must have an EXECUTE position path (cover, light, switch, lock, heater
/// level; a device not yet typed passes), and the main parameter the position maps to must be one
/// its features accept: open, close and stop always, a percent only with LEVELS
/// (device_accepts_main_parameter()). A light's LEVELS come from its `dimmable:` key, a switch or
/// lock never has them, so they stay binary.
/// @param dev IoDevice to check.
/// @param position Position value being sent (percent, or POS_STOP).
/// @return true if operation is appropriate for this device.
inline bool known_device_accepts_execute_position(const IoDevice &dev, uint8_t position) {
  if (dev.type != DeviceType::UNKNOWN && !device_takes_execute_position(dev.type, dev.subtype))
    return false;
  return device_accepts_main_parameter(dev.features, position_main_parameter(position));
}

/// @brief Can this device accept a tilt command?
/// @param dev IoDevice to check.
/// @return true only if the device has device_feature::TILT.
inline bool known_device_accepts_execute_tilt(const IoDevice &dev) {
  return has_feature(dev.features, device_feature::TILT);
}

/// @brief A cover whose kind has @p named's main parameter, or any cover when @p named is null, as a command that is
/// not a named position goes to every cover.
/// @param dev IoDevice to check.
/// @param named The named position the command moves to; nullptr for a command that is not one.
/// @return true if the device may be sent the command.
inline bool accepts_named_position(const IoDevice &dev, const NamedPosition *named) {
  return known_device_matches_entity_class(dev, DeviceCapabilityClass::COVER) &&
         (named == nullptr || device_accepts_main_parameter(dev.features, named_position_main_parameter(*named)));
}

/// @brief A cover whose kind has the favorite position.
/// @param dev IoDevice to check.
/// @return true if the device may be sent a favorite-position command or write.
inline bool accepts_a_favorite_position(const IoDevice &dev) {
  const NamedPosition *favorite = find_named_position(CoverCommand::FAVORITE);
  return favorite != nullptr && accepts_named_position(dev, favorite);
}

/// @brief The YAML key of a cover that declares the scheduled poll of a frame-read reading, whose value is the poll
/// interval. The warning that says a poll has stopped names it so the user knows what to remove; the codegen mirror's
/// `opt_in_key` (hub_validators.py `DEVICE_READINGS`) holds the same name, checked in
/// tests/sync/reading_poll_interval_key_sync_test.cpp.
/// @param row A reading whose source is an event or a limitation.
/// @return `<name>_poll_interval` for an event reading, `rain_sensor_poll_interval` for the rain limitation read.
inline std::string reading_poll_interval_key(const DeviceReadingRow &row) {
  if (std::holds_alternative<LimitationSource>(row.source))
    return "rain_sensor_poll_interval";
  return std::string(row.name) + "_poll_interval";
}

// ============================================================================
// Percent conversion helpers
// ============================================================================

/// @brief Convert a 0.0-1.0 HA fraction (position, tilt, or brightness) to a 0-100 IO percent.
///
/// Rounds rather than truncates: HA quantizes call values to 0-255 before they ever reach us, so
/// its "50%" is 128/255=0.50196, not exactly 0.5 — a truncating cast compounds that quantization
/// into a consistent ~1% bias, caught on real hardware in both platform_cover.cpp (position and
/// tilt) and platform_light.cpp (brightness). Callers apply their own invert/complement logic
/// (e.g. `1.0F - fraction`) before calling this; it only owns the rounding.
/// @param fraction Value in [0.0, 1.0].
/// @return Rounded 0-100 percent.
inline uint8_t round_percent(float fraction) { return static_cast<uint8_t>(std::lround(fraction * 100.0F)); }

/// @brief Round an IO percent (0-100) to a whole number, for publishing to HA.
///
/// HA shows `round(position * 100)` but calls a cover closed only at exactly 0.0, so a cover resting
/// at 99.68 % closed would show "0 %" and "open" at once (issue #151). Publishing whole percent
/// keeps the displayed number and the open/closed state in agreement.
/// @param io_percent IO percent in [0.0, 100.0].
/// @return The same percent rounded to the nearest whole number.
inline float whole_percent(float io_percent) { return std::round(io_percent); }

/// @brief Convert a Home Assistant fraction (cover position, light brightness, fan heat) to the device's
/// 0-100 position value.
///
/// The one place the inversion meets the rounding. The standard IO convention is 0 = open / full, 100 =
/// closed / off, so Home Assistant's 1.0 maps to IO 0; a device with the reversed convention (a horizontal
/// awning, say) maps 1.0 to IO 100.
/// @param fraction Value in [0.0, 1.0] where 1.0 is open / full.
/// @param invert True when the device's IO scale runs the other way (0 = closed).
/// @return Rounded 0-100 IO percent.
inline uint8_t io_from_fraction(float fraction, bool invert) {
  return invert ? round_percent(fraction) : round_percent(1.0F - fraction);
}

/// @brief Convert a device's 0-100 position value to a Home Assistant fraction; the inverse of
/// io_from_fraction() apart from the rounding.
///
/// Does not round: a caller that publishes whole percent passes whole_percent(io_percent), one that
/// publishes the device's own resolution passes the raw value.
/// @param io_percent IO percent in [0.0, 100.0].
/// @param invert True when the device's IO scale runs the other way (0 = closed).
/// @return Fraction in [0.0, 1.0] where 1.0 is open / full.
inline float fraction_from_io(float io_percent, bool invert) {
  return invert ? io_percent / 100.0F : 1.0F - (io_percent / 100.0F);
}

/// @brief Whether a freshly read value differs from the one an entity holds.
///
/// NaN means "never read" (or a sensor fault), so two NaNs are the same state, not a change.
/// @param held Value the entity shows now.
/// @param reading Value just read.
inline bool reading_changed(float held, float reading) {
  return !(std::isnan(held) && std::isnan(reading)) && held != reading;
}

// ============================================================================
// Last-command record rendering
// ============================================================================

/// @brief Render a Command Originator byte as "name(0xXX)", e.g. "user_remote(0x01)".
///
/// The one rendering every originator display shares (the "Last Command Source" sensor and the 0x71
/// status-update log line), so a byte with no ORIGINATOR_* case reads "unknown(0x0A)" everywhere
/// rather than being silently dropped or mislabelled.
/// @param originator Command Originator byte (ORIGINATOR_*).
/// @return "name(0xXX)".
inline std::string format_originator(uint8_t originator) {
  return format_name_and_hex(originator_name(originator), originator);
}

/// @brief Render the "Last Commanded By" sensor string.
///
/// Always leads with the raw node ID — that is the diagnostic value, and the only thing a user can
/// match against a remote they own. The qualifier is additive, never a substitute: a device naming
/// its own ID is NOT reliably "the button on the motor" (the one non-shutter this project has data
/// on, a mains gate, names its own ID with an undefined originator), so the cause belongs to the
/// separate originator sensor, not to this one's wording.
/// @param dev Device record to read.
/// @param hub_node_id This hub's own 3-byte node ID.
/// @return e.g. "3B74DC", "C0FFEE (this hub)", "2FE2D2 (this device)"; empty before the first record.
inline std::string describe_last_commander(const IoDevice &dev, const uint8_t *hub_node_id) {
  if (!dev.has_last_command)
    return {};
  std::string out = node_id_to_string(dev.last_commander);
  if (memcmp(dev.last_commander, hub_node_id, NODE_ID_SIZE) == 0) {
    out += " (this hub)";
  } else if (memcmp(dev.last_commander, dev.node_id, NODE_ID_SIZE) == 0) {
    out += " (this device)";
  }
  return out;
}

/// @brief Render the "Last Command Source" sensor string.
///
/// Rendered by format_originator(), so an undecoded byte keeps its raw hex. The decode is
/// field-validated for roller shutters (a clean 0x00/0x01 split, remote vs. motor
/// button); gates, lights and multi-channel units are not validated and are expected to surface
/// undecoded values here — which is the point of keeping the raw hex in the string.
/// @param dev Device record to read.
/// @return e.g. "user_remote(0x01)"; empty before the first record.
inline std::string describe_last_command_source(const IoDevice &dev) {
  if (!dev.has_last_command)
    return {};
  return format_originator(dev.last_command_originator);
}

// ============================================================================
// Limitation read rendering
// ============================================================================

/// Buffer size for the limitation fragments below: the longest is "selector (D8 01)" or "0xFD (unlimited)".
inline constexpr size_t LIMITATION_TEXT_BUFFER_SIZE = 32;

/// @brief Render a limitation parameter id: "MP" for the main parameter, "FP<n>" for 1-16, else hex.
inline std::string format_limitation_param(uint8_t parameter_id) {
  if (parameter_id == LIMITATION_PARAM_MP) {
    return "MP";
  }
  std::array<char, LIMITATION_TEXT_BUFFER_SIZE> buffer{};
  if (parameter_id >= LIMITATION_PARAM_FP_FIRST && parameter_id <= LIMITATION_PARAM_FP_LAST) {
    std::snprintf(buffer.data(), buffer.size(), "FP%u", parameter_id);
  } else {
    std::snprintf(buffer.data(), buffer.size(), "0x%02X", parameter_id);
  }
  return std::string(buffer.data());
}

/// @brief Render the status byte of a limitation reply: the raw byte with its result code and state.
/// @return e.g. "0x05 (code 0, state 5)".
inline std::string format_limitation_status_byte(uint8_t status_byte) {
  std::array<char, LIMITATION_TEXT_BUFFER_SIZE> buffer{};
  std::snprintf(buffer.data(), buffer.size(), "0x%02X (code %u, state %u)", status_byte, error_resp_code(status_byte),
                error_resp_state(status_byte));
  return std::string(buffer.data());
}

/// @brief Render a limitation value: a percentage, or the raw selector when it is not a position.
///
/// Values above STATUS_POS_MAX are position selectors (stop, unknown, ...), never percentages, so
/// they print as `selector (D8 01)`. A percentage always keeps its raw bytes beside it, so a wrong
/// layout assumption stays visible in the log.
/// @param value_raw Big-endian raw value (LimitationStatus::value_raw).
/// @return e.g. "93% (BA 00)", "46.5% (5D 00)" or "selector (D8 01)".
inline std::string format_limitation_value(uint16_t value_raw) {
  std::array<char, LIMITATION_TEXT_BUFFER_SIZE> buffer{};
  const unsigned hi = value_raw >> BITS_PER_BYTE;
  const unsigned lo = value_raw & 0xFFU;
  if (value_raw > STATUS_POS_MAX) {
    std::snprintf(buffer.data(), buffer.size(), "selector (%02X %02X)", hi, lo);
    return std::string(buffer.data());
  }
  const double percent = value_raw * 100.0 / STATUS_POS_MAX;
  const bool whole = (value_raw * 100U) % STATUS_POS_MAX == 0;
  std::snprintf(buffer.data(), buffer.size(), whole ? "%.0f%% (%02X %02X)" : "%.1f%% (%02X %02X)", percent, hi, lo);
  return std::string(buffer.data());
}

/// @brief Render a limitation time code with its raw byte: "0x1D (900 s)", "0xFD (unlimited)", "0xFE (code 254)".
inline std::string format_limitation_time(uint8_t time_raw) {
  std::array<char, LIMITATION_TEXT_BUFFER_SIZE> buffer{};
  if (time_raw == LIMITATION_TIME_UNLIMITED) {
    std::snprintf(buffer.data(), buffer.size(), "0x%02X (unlimited)", time_raw);
  } else if (time_raw > LIMITATION_TIME_MAX_COUNTED) {
    std::snprintf(buffer.data(), buffer.size(), "0x%02X (code %u)", time_raw, time_raw);
  } else {
    std::snprintf(buffer.data(), buffer.size(), "0x%02X (%" PRIu32 " s)", time_raw, limitation_time_seconds(time_raw));
  }
  return std::string(buffer.data());
}

/// @brief Render a decoded limitation reply on one line, raw bytes beside every decoded value.
/// @return e.g. "limitation (assumed layout): status=0x00 (code 0, state 0) value=93% (BA 00)
/// originator=rain_sensor(0x02) time=0x1D (900 s)".
inline std::string format_limitation_status(const LimitationStatus &status) {
  return "limitation (assumed layout): status=" + format_limitation_status_byte(status.status_byte) +
         " value=" + format_limitation_value(status.value_raw) + " originator=" + format_originator(status.originator) +
         " time=" + format_limitation_time(status.time_raw);
}

/// @brief Render the longer limitation answer on one line, raw bytes beside every decoded value.
/// @return e.g. "limitation entry (assumed layout): status=0x00 (code 0, state 0) value=100% (C8 00) unknown=00 00
///         originator=rain_sensor(0x02) time=0x00 (30 s)".
inline std::string format_limitation_entry(const LimitationEntry &entry) {
  const unsigned unknown_hi = entry.unknown_raw >> BITS_PER_BYTE;
  const unsigned unknown_lo = entry.unknown_raw & 0xFFU;
  std::array<char, LIMITATION_TEXT_BUFFER_SIZE> unknown{};
  std::snprintf(unknown.data(), unknown.size(), "%02X %02X", unknown_hi, unknown_lo);
  return "limitation entry (assumed layout): status=" + format_limitation_status_byte(entry.status_byte) +
         " value=" + format_limitation_value(entry.value_raw) + " unknown=" + unknown.data() +
         " originator=" + format_originator(entry.originator) + " time=" + format_limitation_time(entry.time_raw);
}

/// @brief Render a CMD_LIMITATION_STATUS_RESP frame for a log line or probe report.
/// @param frame A parsed CMD_LIMITATION_STATUS_RESP frame.
/// @return format_limitation_status() of the 5-byte decode, format_limitation_entry() of the 7-byte one, or
///         "limitation (assumed layout): unexpected length N" for any other length.
inline std::string describe_limitation_reply(const IoFrame &frame) {
  LimitationStatus status;
  if (decode_limitation_status(frame, status))
    return format_limitation_status(status);
  LimitationEntry entry;
  if (decode_limitation_entry(frame, entry))
    return format_limitation_entry(entry);
  return "limitation (assumed layout): unexpected length " + std::to_string(frame.data_len);
}

/// @brief The scale of a cover entity (100 % = open), named by the cover's inverted-position setting. A distinct type,
/// not a bare bool, so a caller cannot ask for the cover scale by passing a flag that meant something else.
struct CoverScale {
  bool inverted = false;  ///< The cover's `inverted` setting (IoDevice::inverted).
};

/// @brief Render the value of a stored-position answer as a percent: on the cover's scale when `cover` is given
/// (fraction_from_io(), the conversion the favorite position action's input uses, so 49 in reads 49 back), on the IO
/// scale (0 % = open) when it is not.
/// @return e.g. "36.2 %", "no stored value" when the answer holds none, or the raw word for a value above
///         STATUS_POS_MAX (a selector, not a position).
inline std::string format_stored_position_value(const std::optional<uint16_t> &value_raw,
                                                std::optional<CoverScale> cover = std::nullopt) {
  if (!value_raw)
    return "no stored value";
  std::array<char, LIMITATION_TEXT_BUFFER_SIZE> buffer{};
  if (*value_raw > STATUS_POS_MAX) {
    std::snprintf(buffer.data(), buffer.size(), "selector 0x%04X", static_cast<unsigned>(*value_raw));
  } else {
    const auto io_percent = static_cast<float>(*value_raw * 100.0 / STATUS_POS_MAX);
    const float percent = cover ? fraction_from_io(io_percent, cover->inverted) * 100.0F : io_percent;
    std::snprintf(buffer.data(), buffer.size(), "%.1f %%", percent);
  }
  return std::string(buffer.data());
}

/// @brief Render a decoded stored-position answer: result code with its name when not 0, execution state, the
/// stored position, and every functional parameter value the answer holds.
/// @param reply The decoded answer.
/// @param cover The scale of the cover the answer belongs to, when the caller speaks in it
///        (format_stored_position_value()); empty for the raw IO scale, which the text then names at its end, since a
///        reader without the cover has no other way to tell.
/// @return e.g. "result 0, state done, stored position 36.2 % (IO scale, 0 % = open)", "result 0, state done,
///         favorite position cleared" for STORED_POSITION_CLEARED, "result 13 ALIAS_INCOHERENCE,
///         state done, no stored value" or "result 0, state done, no stored value, FP1 = 100.0 % (IO scale, 0 % =
///         open)".
inline std::string format_stored_position_reply(const StoredPositionReply &reply,
                                                std::optional<CoverScale> cover = std::nullopt) {
  std::string text = "result " + std::to_string(reply.result_code);
  if (reply.result_code != 0)
    text += std::string(" ") + result_code_name(reply.result_code);
  text += std::string(", state ") + execution_state_name(reply.state) + ", ";
  bool shows_percent = false;
  const auto render = [&](const std::optional<uint16_t> &value) {
    shows_percent = shows_percent || (value && *value <= STATUS_POS_MAX);
    return format_stored_position_value(value, cover);
  };
  if (reply.favorite_cleared()) {
    text += "favorite position cleared";
  } else {
    text += reply.main_parameter ? "stored position " + render(reply.main_parameter) : render(std::nullopt);
  }
  for (uint8_t fp = 1; fp <= STORED_POSITION_REPLY_FP_COUNT; fp++) {
    if (const auto value = reply.functional_parameter(fp))
      text += ", FP" + std::to_string(fp) + " = " + render(value);
  }
  if (shows_percent && !cover)
    text += " (IO scale, 0 % = open)";
  return text;
}

/// @brief Render a CMD_PRIVATE2_RESP frame for a log line or probe report.
/// @param frame A parsed CMD_PRIVATE2_RESP frame.
/// @return format_stored_position_reply() of the decode, or "stored position answer: unexpected payload" when the
///         frame does not decode.
inline std::string describe_stored_position_reply(const IoFrame &frame) {
  StoredPositionReply reply;
  if (!decode_stored_position_reply(frame, reply))
    return "stored position answer: unexpected payload";
  return format_stored_position_reply(reply);
}

/// @brief Render a CMD_LIMITATION_STATUS_REQ frame for a log line.
/// @param frame A parsed CMD_LIMITATION_STATUS_REQ frame.
/// @return e.g. "limitation request (assumed layout): type=minimum param=MP" or "... entry selector=0x40 param=MP",
///         or "... unexpected payload" when the length or selector is not one of the known shapes.
inline std::string describe_limitation_request(const IoFrame &frame) {
  LimitationType type;
  uint8_t parameter_id = 0;
  uint8_t selector = 0;
  if (decode_limitation_entry_request(frame, selector, parameter_id)) {
    std::array<char, LIMITATION_TEXT_BUFFER_SIZE> buffer{};
    std::snprintf(buffer.data(), buffer.size(), "0x%02X", selector);
    return std::string("limitation request (assumed layout): entry selector=") + buffer.data() +
           " param=" + format_limitation_param(parameter_id);
  }
  if (!decode_limitation_request(frame, type, parameter_id))
    return "limitation request (assumed layout): unexpected payload";
  return std::string("limitation request (assumed layout): type=") +
         (type == LimitationType::MINIMUM ? "minimum" : "maximum") + " param=" + format_limitation_param(parameter_id);
}

// ============================================================================
// Device bookkeeping shared by the hub and the heater controller
// ============================================================================

/// @brief Log a rejected operation with capability mismatch details.
/// @param device_id Device ID string.
/// @param dev IoDevice that rejected the command.
/// @param operation Human‑readable operation name (e.g., "set position").
/// @param expected Expected capability class or profile name.
inline void log_rejected_operation(const std::string &device_id, const IoDevice &dev, const char *operation,
                                   const char *expected) {
  ESP_LOGW(TAG, "Rejecting %s for device %s: type=%s (%u) class=%s profile=%s expected=%s", operation,
           device_id.c_str(), device_type_name(dev.type), static_cast<unsigned>(dev.type),
           device_capability_class_name(dev.type, dev.subtype), device_operation_profile_name(dev.type, dev.subtype),
           expected);
}

/// @brief Update per-device link-health stats from the radio's last capture.
///
/// Called for every frame whose `src` is a registered device, regardless of command type or
/// whether that command's own payload was well-formed — any such frame is real evidence the
/// device is reachable and at this signal strength. The call sites cover every way such a frame
/// arrives: update_device_status_() (inbound status path), exchange_and_record_()'s
/// explicit-refusal branch (a CMD_ERROR_RESP reply to our own request, which returns before
/// reaching the status path), and its failure branch when a 0x3C challenge was seen (the device
/// transmitted, even though the exchange did not complete). Always stamps `last_seen_ms`; only
/// touches the RSSI fields when `radio` is non-null and its last capture is valid (real drivers
/// always populate a valid capture before a frame is handed off, but tests calling this path
/// directly without a radio, or without exercising RX through it, must not crash or fabricate
/// an RSSI), and only when that capture's RSSI is known: an unknown level (ADR 0112) is no
/// sample, so the last value and the EMA keep the previous one.
/// @param dev Device that sent the frame.
/// @param radio Radio driver to read the last capture from; may be nullptr.
inline void update_link_health(IoDevice &dev, RadioDriver *radio) {
  dev.last_seen_ms = millis();
  if (radio == nullptr)
    return;

  const RadioCaptureInfo &capture = radio->get_last_capture();
  if (!capture.valid)
    return;

  // A frame whose own level is unknown is no sample: the last value and the EMA stay as they were.
  if (!capture.rssi_known)
    return;

  dev.last_rssi_dbm = capture.rssi_dbm;
  if (dev.rssi_ema_scaled == RSSI_UNKNOWN_DBM) {
    // First sample: seed the EMA directly instead of blending from 0.
    dev.rssi_ema_scaled = static_cast<int16_t>(capture.rssi_dbm * RSSI_EMA_SCALE);
    return;
  }
  // Integer EMA kept in fixed point: `S += x − round(S/N)` blends each sample at weight 1/N
  // while S stays scaled by N, so sub-dBm contributions accumulate instead of truncating to
  // zero — a whole-dBm EMA would stall as soon as |sample − EMA| < N and never converge.
  dev.rssi_ema_scaled =
      static_cast<int16_t>(dev.rssi_ema_scaled + capture.rssi_dbm - rssi_scaled_to_dbm(dev.rssi_ema_scaled));
}

/// @brief Clear a previously recorded CMD_ERROR_RESP result, if any.
///
/// A stale limitation reason (e.g. a rain lockout from an hour ago) is worse than none once the
/// device has since replied normally, so every successful status/command reply for a device
/// clears it. Called from the CMD_PRIVATE_RESP and CMD_STATUS_UPDATE branches of
/// update_device_status_() — not from CMD_GET_NAME_RESP/CMD_GET_INFO2_RESP, which are metadata
/// lookups unrelated to whether the device's last movement command succeeded. Like
/// record_command_result(), does not notify subscribers itself — both existing call sites clear
/// before their own notify_device_update_() call, which is what actually publishes this change.
/// @param dev Device to clear.
inline void clear_command_result(IoDevice &dev) {
  dev.last_result_code = 0;
  dev.last_result_at_ms = 0;
}

}  // namespace detail
}  // namespace home_io_control
}  // namespace esphome
