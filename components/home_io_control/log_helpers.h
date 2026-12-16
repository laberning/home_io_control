#pragma once

/// @file log_helpers.h
/// @brief Hub-layer log tag and log/format helpers shared by the hub and its collaborators.
/// @ingroup hioc_hub
///
/// Carries no dependency on the hub itself, so a collaborator that only needs to log can include
/// this header instead of the hub's private helpers (make include-graph enforces that split).

#include "device_yaml_snippet.h"
#include "log_frame.h"
#include "proto_crypto.h"
#include "proto_frame.h"
#include "proto_rssi.h"
#include "proto_sizes.h"
#include "radio_interface.h"

#include "esphome/core/application.h"
#include "esphome/core/hal.h"
#include "esphome/core/log.h"

#include <array>
#include <cinttypes>
#include <cstdint>
#include <cstdio>
#include <string>
#include <utility>

namespace esphome {
namespace home_io_control {
namespace detail {

// ============================================================================
// Shared constants
// ============================================================================

inline constexpr const char *TAG = "home_io_control";  ///< Shared log tag for hub-level messages.
/// Log tag of the "received a frame we did not act on" lines (log_frame_issue()), separate from TAG so a
/// user can filter them in `logger: logs:` without hiding every hub warning.
inline constexpr const char *FRAME_TAG = "home_io_control.frame";

// ============================================================================
// Formatting helpers
// ============================================================================

/// @brief "YES" or "NO" for a `%s` log argument.
///
/// The component's own spelling of ESPHome's `YESNO()`: that macro goes through `LOG_STR_ARG()`, a
/// `reinterpret_cast` (for flash-resident strings on the ESP8266) that clang-tidy reports at every use. On the
/// ESP32 the two words are ordinary string literals.
constexpr const char *yes_no(bool value) { return value ? "YES" : "NO"; }

/// Buffer size for format_name_and_hex(): longest command name plus "(0xXX)" and a margin.
inline constexpr size_t NAME_AND_HEX_BUFFER_SIZE = 40;

/// @brief Format a name/value pair as "name(0xXX)", e.g. "execute(0x00)".
inline std::string format_name_and_hex(const char *name, uint8_t value) {
  std::array<char, NAME_AND_HEX_BUFFER_SIZE> buffer{};
  std::snprintf(buffer.data(), buffer.size(), "%s(0x%02X)", name, value);
  return std::string(buffer.data());
}

/// @brief Format an RSSI for a log line or report: "-48" in dBm ("-48dBm" with a unit), or "n/a" for
/// RSSI_UNKNOWN_DBM.
///
/// An unknown level is one the radio could not take from the frame itself (see
/// RadioCaptureInfo::rssi_or_unknown()); printing the raw sentinel would show a meaningless number.
/// @param rssi_dbm The level in dBm, or RSSI_UNKNOWN_DBM.
/// @param unit Appended to a known level only ("dBm" in a report a user reads), so "n/a" never carries a unit.
inline std::string format_rssi_dbm(int16_t rssi_dbm, const char *unit = "") {
  return rssi_dbm == RSSI_UNKNOWN_DBM ? std::string("n/a") : std::to_string(rssi_dbm) + unit;
}

// ============================================================================
// Key-material display formatting
// ============================================================================

/// @brief Format a 16-byte key as an uppercase, unseparated hex string for display.
///
/// The one deliberate place system-key bytes are formatted for display, shared by both
/// key-recovery features so neither forks its own copy: 2W "Recover System Key"
/// (build_key_extraction_report(), key_extraction_responder.cpp) and 1W controller-key adoption
/// (build_oneway_adoption_report(), oneway_key_adoption.cpp). See redaction.h for the masking rules this
/// intentionally does not apply to — both callers are the deliberate exception, not a loosening
/// of it.
/// @param key Pointer to AES_KEY_SIZE key bytes.
/// @return Uppercase hex string, e.g. "0102030405060708090A0B0C0D0E0F10".
inline std::string format_key_hex(const uint8_t key[AES_KEY_SIZE]) {
  std::string out;
  out.reserve(AES_KEY_SIZE * 2);
  char byte_buf[3];
  for (uint8_t i = 0; i < AES_KEY_SIZE; i++) {
    snprintf(byte_buf, sizeof(byte_buf), "%02X", key[i]);
    out += byte_buf;
  }
  return out;
}

/// A key check value: the first three bytes of the key's AES encryption of a zero block. It names a
/// key without revealing it, so it is safe in any log line and in a report that is not bannered.
/// @param key Pointer to AES_KEY_SIZE key bytes.
/// @return Six uppercase hex digits, or "------" if the check value could not be computed.
inline std::string format_key_check_value(const uint8_t key[AES_KEY_SIZE]) {
  uint8_t kcv[crypto::KEY_CHECK_VALUE_SIZE];
  if (!crypto::key_check_value(key, kcv))
    return "------";
  char buf[(2 * crypto::KEY_CHECK_VALUE_SIZE) + 1];
  snprintf(buf, sizeof(buf), "%02X%02X%02X", kcv[0], kcv[1], kcv[2]);
  return std::string(buf);
}

// ============================================================================
// Logging helpers
// ============================================================================

/// @brief Log a frame at the "io_capture" tag with structured fields.
/// Used for protocol‑level debugging (phases: component, tx, rx, parse_ok/parse_fail).
/// @param radio Radio driver instance (provides chip name and capture).
/// @param stage String label for the current phase.
/// @param buf Raw bytes being logged.
/// @param len Length of buf.
/// @param frame Optional parsed IoFrame for decoded fields (cmd, src, dst).
inline void log_component_capture(const RadioDriver *radio, const char *stage, const uint8_t *buf, uint8_t len,
                                  const IoFrame *frame = nullptr) {
  const RadioCaptureInfo &capture = radio->get_last_capture();
  char payload_hex[FRAME_LOG_HEX_BUFFER_SIZE];
  // Masks the 0x32 key-transfer payload exactly like log_frame() (log_frame.h) — this path is
  // separate from log_frame() and runs on every received frame, including a passively overheard
  // pairing exchange between two other devices, so it must carry the same redaction guarantee.
  render_frame_hex_redacted(buf, len, payload_hex, sizeof(payload_hex));
  if (frame != nullptr) {
    ESP_LOGD("io_capture",
             "chip=%s phase=component stage=%s freq=%" PRIu32 " ts=%" PRIu32
             " len=%u cmd=0x%02X src=%02X%02X%02X dst=%02X%02X%02X payload=%s",
             radio->chip_name(), stage, radio->band().air_hz_of(capture.freq_hz), capture.timestamp_ms, len, frame->cmd,
             frame->src[0], frame->src[1], frame->src[2], frame->dst[0], frame->dst[1], frame->dst[2], payload_hex);
    return;
  }
  ESP_LOGD("io_capture", "chip=%s phase=component stage=%s freq=%" PRIu32 " ts=%" PRIu32 " len=%u payload=%s",
           radio->chip_name(), stage, radio->band().air_hz_of(capture.freq_hz), capture.timestamp_ms, len, payload_hex);
}

/// Pause after each line of a long report. A log line for a connected API client goes into the connection's send
/// buffer, a few kilobytes, and ESPHome drops the line without a trace when the buffer is full. A report written at
/// full speed fills it within some fifty lines; the pause lets the network empty it, so that no line of a block is
/// missing.
static constexpr uint32_t LOG_LINE_PAUSE_MS = 5;

/// @brief A LineSink that writes each line as its own log call, then pauses (LOG_LINE_PAUSE_MS) and feeds the watchdog.
///
/// For a report that can run to hundreds of lines (a scan of 24 devices with the full YAML block of each): the report
/// is written as it is built, so no string holds it, and no single log call comes near the 512 bytes ESPHome cuts at.
/// @param tag Log tag.
/// @param is_warning True to log at WARN, false for INFO.
/// @param prefix Prepended to the first line only (e.g. "Management action X: ").
/// @return The sink; it holds its own copy of `prefix` and knows whether it has written a line.
inline LineSink make_log_line_sink(const char *tag, bool is_warning, std::string prefix = std::string()) {
  return [tag, is_warning, prefix = std::move(prefix), first = true](const std::string &line) mutable {
    const std::string out = first ? prefix + line : line;
    first = false;
    if (is_warning) {
      ESP_LOGW(tag, "%s", out.c_str());
    } else {
      ESP_LOGI(tag, "%s", out.c_str());
    }
    delay(LOG_LINE_PAUSE_MS);
    App.feed_wdt();
  };
}

/// @brief Hand the lines of `text` to `sink`. A line break at the end opens no further line; an empty text is one
/// empty line.
/// @param sink Receives the lines.
/// @param text Text that may contain `\n` line breaks.
inline void emit_lines(const LineSink &sink, const std::string &text) {
  size_t start = 0;
  while (true) {
    const size_t end = text.find('\n', start);
    if (end == std::string::npos) {
      sink(text.substr(start));
      return;
    }
    sink(text.substr(start, end - start));
    if (end + 1 == text.size())
      return;
    start = end + 1;
  }
}

/// @brief Log `prefix` followed by `message`, one line per log call rather than one call for the
/// whole (possibly multi-line) string.
///
/// ESPHome formats each log call into a fixed 512-byte buffer (`ESPHOME_LOGGER_TX_BUFFER_SIZE`,
/// esphome/core/defines.h) and silently truncates anything longer; a multi-line report (a YAML
/// snippet plus explanatory prose) routinely exceeds that and truncates mid-line if logged as a
/// single call — confirmed on real hardware for both call sites this function serves:
/// `scan_paired_devices()`'s report (a multi-device report cut off mid-snippet) and 1W
/// controller-key adoption's report (the recovered `system_key` line itself never made it into
/// the log at all). Splitting by line keeps every individual call's payload small regardless of
/// how long the full message is. Shared rather than duplicated a third time — a second private
/// copy is exactly how the 1W path ended up with the bug this fixes.
/// @param tag        Log tag.
/// @param is_warning True to log at WARN, false for INFO.
/// @param prefix     Prepended to the message's first line only (e.g. "Management action X: ").
/// @param message    Message to log; may contain embedded `\n` line breaks.
inline void log_multiline_result(const char *tag, bool is_warning, const std::string &prefix,
                                 const std::string &message) {
  emit_lines(make_log_line_sink(tag, is_warning, prefix), message);
}

}  // namespace detail
}  // namespace home_io_control
}  // namespace esphome
