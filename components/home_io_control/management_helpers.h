#pragma once

/// @file management_helpers.h
/// @brief Result type and argument/result helpers shared by ManagementActions and DiagnosticProbes.
/// @ingroup hioc_hub
///
/// Both classes take native-API string arguments, resolve a device from them and report through
/// ManagementActionResult. The pieces they have in common live here, once: the result record,
/// device-ID normalisation, the byte-hex formatter, the CMD_ERROR_RESP decoder and the device
/// resolution preamble. Nothing here reaches the hub.

#include "device_registry.h"
#include "device_yaml_snippet.h"
#include "proto_codecs.h"
#include "proto_commands.h"
#include "proto_constants.h"
#include "proto_frame.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <string>

namespace esphome {
namespace home_io_control {

/// Result of a hub-level management action such as rename.
///
/// Returned by ManagementActions::rename_device() and DiagnosticProbes::probe_device(), and re-exported from the hub
/// as IOHomeControlComponent::ManagementActionResult via a public type alias.
struct ManagementActionResult {
  bool success{false};                ///< Whether the requested management action succeeded.
  bool verified{false};               ///< Whether a follow-up readback confirmed the applied state.
  bool has_result_code{false};        ///< True when result_code holds a result byte.
  uint8_t result_code{0};             ///< The device's CMD_ERROR_RESP result byte, or the result code of a reply in
                                      ///< which the device kept to a limit of its own, in the same form.
  std::string action;                 ///< Action name, e.g. "rename_device".
  std::string device_id;              ///< Target IO-Homecontrol device ID.
  std::string target_noun{"device"};  ///< What `device_id` names in the log line ("device", or "controller" for
                                      ///< pull_key); set by parse_management_node_id().
  std::string message;                ///< Human-readable outcome summary. Published as the action-result event, which
                                      ///< Home Assistant records: it never carries key material.
  std::string log_message;            ///< When non-empty, the device log shows this instead of `message`. For a
                                      ///< short report that may print a device key (pull_key()); the key stays in
                                      ///< the log and out of the event.
  std::string requested_name;         ///< Requested normalized UTF-8 name for rename actions.
  std::string applied_name;           ///< Verified cached UTF-8 name after a readback, when available.
  std::string probe_name;             ///< Probe name for probe_device()/probe_sweep(), e.g. "private_fn".
  std::string probe_index;            ///< Requested index argument, as received (before parsing).
  bool has_response_cmd{false};       ///< True when response_cmd contains a probe reply's command byte.
  uint8_t response_cmd{0};            ///< Probe reply's command byte (distinct from a CMD_ERROR_RESP
                                      ///< result_code above, which is a different byte with a
                                      ///< different meaning).
  std::string response_hex;           ///< Probe reply's full raw wire hex, for pasting into
                                      ///< scripts/corpus/ingest.py.
  std::string decoded;                ///< Rendering of the probe reply for the replies this codebase can
                                      ///< decode (currently a limitation reply, labelled "assumed layout");
                                      ///< empty otherwise. Reported beside the raw hex, never instead of it.
  uint32_t awaiting_ticket{0};        ///< Non-zero for the result of an action that queued its work: the ticket of the
                                      ///< queued operation. The result is not final then and run() does not publish it;
                                      ///< the operation's report completes and publishes it (ADR 0155).
  bool terminal_refusal{false};       ///< True when probe_device() failed for a reason that will
                                      ///< recur identically for every remaining index in a sweep
                                      ///< (diagnostic probes not enabled, device moving) — set only by
                                      ///< probe_device(), read only by probe_sweep() to decide
                                      ///< whether to stop early. A structured flag rather than
                                      ///< probe_sweep() pattern-matching `message` text, which would
                                      ///< silently break if that text were ever reworded.
  /// When set, the device log shows the lines this writes instead of `message` and `log_message`. For a report too long
  /// to hold as a string (scan_paired_devices(): the full YAML block of up to SCAN_MAX_REPLIES devices); `message` then
  /// holds the short form that the event carries.
  std::function<void(const LineSink &)> log_report;
};

// === Shared helpers ===

/// Size of the scratch buffer format_hex_byte() prints into: two digits plus the terminator, with headroom.
inline constexpr size_t RESULT_CODE_BUFFER_SIZE = 5;

/// @brief Trim and uppercase a device-ID argument as received from the native API.
inline std::string normalize_device_id_argument(const std::string &device_id) {
  std::string normalized = trim_ascii_whitespace(device_id);
  std::transform(normalized.begin(), normalized.end(), normalized.begin(),
                 [](unsigned char ch) { return static_cast<char>(std::toupper(ch)); });
  return normalized;
}

/// @brief Parse a native-API string argument as a whole number from 0 to `max_value`.
///
/// Every native-API argument is a string. This accepts only decimal digits (surrounding whitespace
/// ignored) and refuses everything else (empty, signs, decimals, text, values above `max_value`)
/// rather than coercing it: an atoi()-style default would turn a typo into a real command.
/// @param text Argument text.
/// @tparam T Unsigned integer type of the result (`uint8_t`, `uint16_t`).
/// @param max_value Largest accepted value.
/// @param value_out Parsed value on success; untouched on refusal.
/// @return true when `text` is a whole number in range.
template<typename T> inline bool parse_whole_number_argument(const std::string &text, T max_value, T &value_out) {
  const std::string trimmed = trim_ascii_whitespace(text);
  if (trimmed.empty() || trimmed.find_first_not_of("0123456789") != std::string::npos)
    return false;
  // An overlong digit string saturates strtoul at ULONG_MAX, which the range check refuses.
  // NOLINTNEXTLINE(google-runtime-int): strtoul() returns unsigned long.
  const unsigned long parsed = std::strtoul(trimmed.c_str(), nullptr, 10);
  if (parsed > max_value)
    return false;
  value_out = static_cast<T>(parsed);
  return true;
}

/// @brief Parse the `seconds` argument of `identify_device_for` into an identify wink time.
///
/// Accepts IDENTIFY_WINK_STOP (0, stops a running identify) to IDENTIFY_WINK_MAX_SECONDS (253) and
/// refuses 254 and above: a value that silently became 255 would start an identify that never ends.
/// @param seconds Argument text; surrounding whitespace is ignored.
/// @param wink_time_out Parsed wink time on success; untouched on refusal.
/// @return true when `seconds` is a whole number in range.
inline bool parse_identify_seconds(const std::string &seconds, uint8_t &wink_time_out) {
  return parse_whole_number_argument(seconds, IDENTIFY_WINK_MAX_SECONDS, wink_time_out);
}

/// @brief Format a byte as two uppercase hex digits, no prefix. Named neutrally rather than
/// after any one caller: used for CMD_ERROR_RESP result codes, probe reply/index command bytes,
/// and sweep index values alike -- none of those is a "result code" except the first.
inline std::string format_hex_byte(uint8_t value) {
  std::array<char, RESULT_CODE_BUFFER_SIZE> buffer{};
  std::snprintf(buffer.data(), buffer.size(), "%02X", value);
  return std::string(buffer.data());
}

/// @brief A result that carries only the action name and the target device ID.
inline ManagementActionResult make_management_result(const std::string &action, const std::string &device_id) {
  ManagementActionResult result;
  result.action = action;
  result.device_id = device_id;
  return result;
}

/// @brief A result byte as the text of an action's message: its name and what it means.
/// @param result A result byte in the form a CMD_ERROR_RESP carries it.
/// @return `NAME: description`.
inline std::string command_result_text(uint8_t result) {
  return std::string(command_result_name(result)) + ": " + command_result_description(result);
}

/// @brief Decode a CMD_ERROR_RESP frame's result code into `result`.
///
/// Populates has_result_code/result_code but deliberately leaves `result.message` untouched:
/// rename and identify_device report different wording for the same decoded code, so message
/// composition stays with each caller. On an empty error response, sets a stock message itself
/// (there is no code to report) and returns false; callers should treat that the same way as a
/// decoded code, just without result-code-specific wording.
/// @param response Frame whose cmd is CMD_ERROR_RESP.
/// @param result Result to populate.
/// @return true if a result code was decoded, false if the response carried no data.
inline bool apply_error_response(const IoFrame &response, ManagementActionResult &result) {
  if (response.data_len == 0) {
    result.message = "device returned an empty error response";
    return false;
  }
  result.has_result_code = true;
  result.result_code = response.data[0];
  return true;
}

/// @brief Shared start of every action that takes a node ID: normalise it, then refuse an uninitialised hub and an ID
/// that is not six hexadecimal digits.
///
/// Replaces `result` with the action name and the normalised ID; on a refusal sets `result.message` to a stable
/// string and returns false (callers return `result` at once, so nothing is sent).
/// @param action Action name to record on `result`.
/// @param node_id Requested node ID (hex string, case-insensitive, as received from HA).
/// @param noun What the ID names ("device", "controller"), for the refusal text and the result's log line
///             (ManagementActionResult::target_noun).
/// @param initialized The hub's initialized flag.
/// @param result Populated with the action name and normalised ID, plus the refusal message.
/// @param[out] parsed The ID's NODE_ID_SIZE bytes when this returns true.
/// @return true when the hub is initialised and the ID parsed.
inline bool parse_management_node_id(const char *action, const std::string &node_id, const char *noun, bool initialized,
                                     ManagementActionResult &result, uint8_t parsed[NODE_ID_SIZE]) {
  const std::string normalized_id = normalize_device_id_argument(node_id);
  result = make_management_result(action, normalized_id);
  result.target_noun = noun;
  if (!initialized) {
    result.message = "hub is not initialized";
    return false;
  }
  if (!hex_to_bytes(normalized_id, parsed, NODE_ID_SIZE)) {
    result.message = std::string(noun) + " ID must be exactly 6 hexadecimal characters";
    return false;
  }
  return true;
}

/// @brief The start of the log line every management action's result is published with.
///
/// "Management action <action> for <noun> <id>: " on success, "... failed: " otherwise. The noun comes from
/// ManagementActionResult::target_noun, so pull_key names a controller and every other action a device. An action
/// with no single target (empty `device_id`, e.g. scan_paired_devices) leaves the "for ..." clause out rather than
/// printing "for device :".
/// @param result The action's result.
/// @return The prefix, ending in ": ".
inline std::string management_result_log_prefix(const ManagementActionResult &result) {
  std::string prefix = "Management action " + result.action;
  if (!result.device_id.empty())
    prefix += " for " + result.target_noun + " " + result.device_id;
  prefix += result.success ? ": " : " failed: ";
  return prefix;
}

/// @brief Shared preamble for every device-addressed action: validate the hub and device ID,
/// then resolve the target device.
///
/// Replaces `result` with the action name and normalized device ID, then checks (in order) that
/// the hub is initialized, that `device_id` is a well-formed 6-hex-digit ID, and that it names a
/// device registered on this hub. On any failure, sets `result.message` to a stable,
/// caller-facing string and returns nullptr; callers should return `result` immediately.
/// @param action Action name to record on `result`.
/// @param device_id Requested device ID (hex string, case-insensitive, as received from HA).
/// @param initialized The hub's initialized flag.
/// @param registry Device registry to look the device up in.
/// @param result Populated with the action name and normalized device ID, plus an error message
///               on failure.
/// @return Pointer to the resolved device, or nullptr if any validation step failed.
inline IoDevice *resolve_management_device(const char *action, const std::string &device_id, bool initialized,
                                           DeviceRegistry &registry, ManagementActionResult &result) {
  uint8_t parsed_device_id[NODE_ID_SIZE]{};
  if (!parse_management_node_id(action, device_id, "device", initialized, result, parsed_device_id))
    return nullptr;

  auto *dev = registry.get(result.device_id);
  if (dev == nullptr) {
    result.message = "device is not registered on this hub";
    return nullptr;
  }

  return dev;
}

}  // namespace home_io_control
}  // namespace esphome
