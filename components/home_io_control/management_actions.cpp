/// @file management_actions.cpp
/// @brief Hub-level management actions such as device rename, identify, and force-open.
/// @ingroup hioc_hub
///
/// This file owns advanced management operations that are not part of the normal entity surface, the table that
/// lists them and run(), the one function that starts them. It names no API type: NativeApiLink offers the table to
/// Home Assistant, and adding an action is one row in build_table_().

#include "management_actions.h"

#include "device_heater_clock.h"

#include "decisions_identity.h"
#include "decisions_oneway.h"
#include "entity_helpers.h"
#include "hub_event_fields.h"
#include "log_helpers.h"
#include "oneway_controller.h"
#include "pairing_engine.h"
#include "proto_commands.h"
#include "proto_device_kinds.h"
#include "device_readings.h"
#include "device_types.h"
#include "device_heating.h"
#include "device_heating_profiles.h"
#include "roll_call.h"

#include "esphome/core/hal.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cerrno>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <utility>
#include <vector>

namespace esphome {
namespace home_io_control {

namespace {

/// Highest `position` an action takes: Home Assistant's fully open.
constexpr uint8_t ACTION_POSITION_MAX = 100;
/// Until when the retired `heating_control` function names work (ADR 0109).
constexpr const char *HEATING_DEPRECATION_END = "June 2027";
constexpr size_t UNEXPECTED_RESPONSE_MESSAGE_BUFFER_SIZE = 64;
constexpr size_t HEATING_RANGE_MESSAGE_BUFFER_SIZE = 64;

}  // namespace

// --- Helper free functions (file-local) ---

/// @brief Lowercase + ASCII-trim a native-API string argument.
static std::string normalize_lower_argument(const std::string &value) {
  std::string normalized = trim_ascii_whitespace(value);
  std::transform(normalized.begin(), normalized.end(), normalized.begin(),
                 [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
  return normalized;
}

/// @brief Parse a temperature argument: a plain number in degrees Celsius.
/// @return false for text that is not a finite number.
static bool parse_heating_number(const std::string &text, float &value_out) {
  errno = 0;
  // NOLINTNEXTLINE(misc-const-correctness): strtoul()/strtof() take a `char **` end pointer.
  char *end = nullptr;
  const float parsed = std::strtof(text.c_str(), &end);
  if (text.empty() || end != text.c_str() + text.size() || errno == ERANGE || !std::isfinite(parsed))
    return false;
  value_out = parsed;
  return true;
}

/// @brief The message for a value the register's rule refuses, built from the function's label and rule.
static std::string heating_refusal_message(DeviceRegister fn, ValueCodec codec) {
  const std::string label = heating_action_value_label(fn);
  if (codec == ValueCodec::BINARY)
    return label + " must be 'on' or 'off'";
  if (codec == ValueCodec::BOUNDED_BYTE) {
    // A byte with a range of its own is whole minutes (a towel dryer's duration); without one it is the mode.
    const std::optional<ValueRange> minutes = heating_write_range(fn);
    if (!minutes)
      return label + " must be one of " + heating_writable_mode_names();
    std::array<char, HEATING_RANGE_MESSAGE_BUFFER_SIZE> buffer{};
    std::snprintf(buffer.data(), buffer.size(), " must be a whole number of minutes from %.0f to %.0f",
                  static_cast<double>(minutes->min), static_cast<double>(minutes->max));
    return label + buffer.data();
  }
  const std::optional<ValueRange> range = heating_write_range(fn);
  if (!range)
    return label + " is not accepted";
  std::array<char, HEATING_RANGE_MESSAGE_BUFFER_SIZE> buffer{};
  std::snprintf(buffer.data(), buffer.size(), " must be between %.1f and %.1f", static_cast<double>(range->min),
                static_cast<double>(range->max));
  return label + buffer.data();
}

/// @brief Parse the value argument of a `heating_control` function and judge it by the register's rule.
///
/// Every action argument is a string, so this
/// turns the value text into the float encode_heating_payload() expects, by the register's codec: a number of
/// degrees for the tenths registers, `on` / `off` for a flag, a number of minutes for a bounded byte with a range of
/// its own (a towel dryer's duration), and a mode word for the mode register (the only enumerated byte the action
/// offers). A function that takes no value (a read) ignores the text. The register's
/// rule (heating_write_accepts()) decides what is refused, so no bound or list lives here. On a malformed or refused
/// value it fills `error` with a caller-facing message and returns false rather than coercing. Kept next to the
/// action because the climate entity receives typed enums from Home Assistant and needs no string parsing.
/// @param fn The function the action runs.
/// @param value The value argument.
/// @param value_out The value on success (0 for a function without one).
/// @param error Caller-facing message on failure.
/// @return true on an accepted value.
static bool parse_heating_value(DeviceRegister fn, const std::string &value, float &value_out, std::string &error) {
  value_out = 0.0F;
  if (!device_register_is_writable(fn))
    return true;  // a read takes no value

  const ValueCodec codec = device_register_codec(fn);
  const std::string text = trim_ascii_whitespace(value);
  bool parsed = false;
  switch (codec) {
    case ValueCodec::TENTHS_U16:
    case ValueCodec::TENTHS_U16_OR_ZERO:
      if (!parse_heating_number(text, value_out)) {
        error = std::string(heating_action_value_label(fn)) + " must be a number in degrees Celsius";
        return false;
      }
      parsed = true;
      break;
    case ValueCodec::BINARY: {
      const std::string word = normalize_lower_argument(text);
      parsed = word == "on" || word == "off";
      value_out = word == "on" ? 1.0F : 0.0F;
      break;
    }
    case ValueCodec::BOUNDED_BYTE:
      if (heating_write_range(fn)) {
        // A duration in whole minutes: the row's range judges it below.
        if (!parse_heating_number(text, value_out)) {
          error = std::string(heating_action_value_label(fn)) + " must be a number of minutes";
          return false;
        }
        parsed = true;
      } else if (const std::optional<HeatingMode> mode = heating_mode_from_name(normalize_lower_argument(text))) {
        value_out = static_cast<float>(*mode);
        parsed = true;
      }
      break;
    default:
      break;  // no other codec is a function of the action
  }
  // The maximum a device reported for a duration is judged when the write is sent.
  if (parsed && heating_write_accepts(fn, value_out))
    return true;
  error = heating_refusal_message(fn, codec);
  return false;
}

/// @brief Parse the (`function`, `value`) argument pair of the `heating_control` action.
/// @param function Function name argument, looked up among the functions the action offers.
/// @param value Value argument.
/// @param fn_out Parsed function once the name is known, also when the value is then refused.
/// @param replaced_name_out The retired name `function` used, nullptr for a current name.
/// @param value_out Parsed value on success.
/// @param error Caller-facing message on failure.
/// @return true on a fully valid pair.
static bool parse_heating_arguments(const std::string &function, const std::string &value, DeviceRegister &fn_out,
                                    const char *&replaced_name_out, float &value_out, std::string &error) {
  const std::optional<HeatingActionFunction> offered = heating_action_function(normalize_lower_argument(function));
  if (!offered) {
    error = "unknown heating function '" + trim_ascii_whitespace(function) + "'";
    return false;
  }
  fn_out = offered->fn;
  replaced_name_out = offered->replaced_name;
  return parse_heating_value(offered->fn, value, value_out, error);
}

/// @brief The sentence that says a retired `heating_control` function name was used.
/// @details Stage one of ADR 0109: the old name still works, the log and the result event name the new one.
/// @param replaced_name The retired name the call used.
/// @param fn The function it ran; its current name is heating_action_function_name(fn).
/// @return The sentence, without a trailing full stop, for the log and the end of the result message.
static std::string heating_deprecation_notice(const char *replaced_name, DeviceRegister fn) {
  return std::string("heating_control function '") + replaced_name + "' is deprecated and stops working after " +
         HEATING_DEPRECATION_END + "; use '" + heating_action_function_name(fn) + "'";
}

// --- ManagementActions ---

ManagementActions::ManagementActions(const uint8_t *node_id, const uint8_t *system_key, const TuningConfig *tuning,
                                     ExchangeEngine &engine, DeviceRegistry &registry, const bool *initialized,
                                     HubEvents &events, ManagementActionsHub hub)
    : node_id_(node_id),
      system_key_(system_key),
      tuning_(tuning),
      engine_(engine),
      registry_(registry),
      initialized_(initialized),
      events_(events),
      hub_(std::move(hub)),
      probes_(node_id, engine, registry, initialized, this->make_probes_hub_()) {
  this->build_table_();
  this->hub_.add_cover_operation_report_callback(
      [this](const CoverOperationReport &report) { this->complete_queued_(report); });
}

DiagnosticProbesHub ManagementActions::make_probes_hub_() {
  DiagnosticProbesHub probes = this->hub_.probes;
  // The `read_object` probe's exchange runs through the hub's exchange path, so the action's own radio work must not
  // count while it runs (call_hub_()); the other probes exchange through the engine and stay raw.
  probes.exchange = [this](const std::string &device_id, const IoFrame &request, IoFrame &response) {
    return this->call_hub_([&] { return this->hub_.probes.exchange(device_id, request, response); });
  };
  return probes;
}

void ManagementActions::build_table_() {
  // One row per user-visible action: name, argument names (every argument is a string; oneway_set_position parses
  // its "position" itself rather than widening a shipped surface), whether it exists only with
  // `diagnostic_probes: true`, and the call that unpacks the arguments. Adding an action is one row here.
  this->table_ = {
      {MANAGEMENT_ACTION_RENAME_DEVICE,
       {"device_id", "new_name"},
       false,
       [this](const ManagementArgs &a) { return this->rename_device(a[0], a[1]); }},
      {MANAGEMENT_ACTION_IDENTIFY_DEVICE,
       {"device_id"},
       false,
       [this](const ManagementArgs &a) { return this->identify_device(a[0], IDENTIFY_WINK_DEVICE_DEFAULT); }},
      {MANAGEMENT_ACTION_IDENTIFY_DEVICE_FOR,
       {"device_id", "seconds"},
       false,
       [this](const ManagementArgs &a) { return this->identify_device_for(a[0], a[1]); }},
      {MANAGEMENT_ACTION_FORCE_OPEN_DEVICE,
       {"device_id"},
       false,
       [this](const ManagementArgs &a) { return this->force_open_device(a[0]); }},
      {MANAGEMENT_ACTION_SCAN_PAIRED_DEVICES,
       {},
       false,
       [this](const ManagementArgs &) { return this->scan_paired_devices(); }},
      {MANAGEMENT_ACTION_ONEWAY_SET_POSITION,
       {"controller_id", "position"},
       false,
       [this](const ManagementArgs &a) { return this->oneway_set_position(a[0], a[1]); }},
      {MANAGEMENT_ACTION_ONEWAY_SET_TILT,
       {"controller_id", "tilt"},
       false,
       [this](const ManagementArgs &a) { return this->oneway_set_tilt(a[0], a[1]); }},
      {MANAGEMENT_ACTION_ONEWAY_SET_POSITION_AND_TILT,
       {"controller_id", "position", "tilt"},
       false,
       [this](const ManagementArgs &a) { return this->oneway_set_position_and_tilt(a[0], a[1], a[2]); }},
      {MANAGEMENT_ACTION_ONEWAY_REMOVE_CONTROLLER,
       {"controller_id"},
       false,
       [this](const ManagementArgs &a) { return this->oneway_remove_controller(a[0]); }},
      {MANAGEMENT_ACTION_ONEWAY_SET_SEQUENCE,
       {"controller_id", "sequence", "allow_lower"},
       false,
       [this](const ManagementArgs &a) { return this->oneway_set_sequence(a[0], a[1], a[2]); }},
      {MANAGEMENT_ACTION_HEATING_CONTROL,
       {"device_id", "function", "value"},
       false,  // a real user feature, gated by documentation not by diagnostic_probes:
       [this](const ManagementArgs &a) { return this->heating_control(a[0], a[1], a[2]); }},
      {MANAGEMENT_ACTION_PAIR_DEVICE,
       {"device_id"},
       false,  // a real user feature, gated by documentation not by diagnostic_probes:
       [this](const ManagementArgs &a) { return this->pair_device(a[0]); }},
      {MANAGEMENT_ACTION_PULL_KEY,
       {"controller_id"},
       false,  // a real user feature, gated by documentation not by diagnostic_probes:
       [this](const ManagementArgs &a) { return this->pull_key(a[0]); }},
      {MANAGEMENT_ACTION_SET_POSITION_AUTOMATIC,
       {"device_id", "position"},
       false,  // a real user feature: the move an automation sends, which a locked cover refuses
       [this](const ManagementArgs &a) { return this->set_position_automatic(a[0], a[1]); }},
      {MANAGEMENT_ACTION_SET_FAVORITE_POSITION,
       {"device_id", "position"},
       false,  // a real user feature, gated by documentation not by diagnostic_probes:
       [this](const ManagementArgs &a) { return this->set_favorite_position(a[0], a[1]); }},
      {MANAGEMENT_ACTION_CLEAR_FAVORITE_POSITION,
       {"device_id"},
       false,  // a real user feature, gated by documentation not by diagnostic_probes:
       [this](const ManagementArgs &a) { return this->clear_favorite_position(a[0]); }},
      {MANAGEMENT_ACTION_OPEN_IN_RAIN_DEVICE,
       {"device_id"},
       false,
       [this](const ManagementArgs &a) { return this->open_in_rain_device(a[0]); }},
      {MANAGEMENT_ACTION_SET_AWAY_FROM_UNTIL,
       {"device_id", "from", "until"},
       false,  // a real user feature, gated by documentation not by diagnostic_probes:
       [this](const ManagementArgs &a) { return this->set_away_from_until(a[0], a[1], a[2]); }},
      {MANAGEMENT_ACTION_PROBE_DEVICE,
       {"device_id", "probe", "index"},
       true,
       [this](const ManagementArgs &a) { return this->probe_device(a[0], a[1], a[2]); }},
      {MANAGEMENT_ACTION_PROBE_SWEEP,
       {"device_id", "probe", "first_index", "last_index"},
       true,
       [this](const ManagementArgs &a) { return this->probe_sweep(a[0], a[1], a[2], a[3]); }},
  };
}

bool ManagementActions::probes_enabled() const { return this->hub_.probes.probes_enabled(); }

ManagementActionResult ManagementActions::run(const std::string &name, const ManagementArgs &args) {
  ManagementActionResult result = this->dispatch_(name, args);
  // A queued action's result is final only when its operation has reported (complete_queued_()).
  if (result.awaiting_ticket == 0)
    this->publish_result_(result);
  return result;
}

ManagementActionResult ManagementActions::dispatch_(const std::string &name, const ManagementArgs &args) {
  const auto row = std::ranges::find_if(this->table_, [&name](const ManagementActionRow &r) { return name == r.name; });
  if (row == this->table_.end()) {
    ManagementActionResult result = make_management_result(name, "");
    result.message = "unknown management action";
    return result;
  }
  // A caller that offers actions to users checks the argument count itself; a result here means a caller that did
  // not (a test, a later link), and the operation must never index past the arguments it was given.
  const std::string device_id = args.empty() ? std::string() : args.front();
  if (args.size() != row->arg_names.size()) {
    ManagementActionResult result = make_management_result(name, device_id);
    result.message = "action " + name + " takes " + std::to_string(row->arg_names.size()) + " arguments, got " +
                     std::to_string(args.size());
    return result;
  }
  // One radio exchange at a time (ADR 0013): see run() for how an action can be started from inside one. Checked for
  // every action, so all of them answer the same way, also those that only queue. An action's own operation counts as
  // running here for its whole run, also inside call_hub_().
  if (this->operation_running_ || this->hub_.radio_work_running()) {
    ManagementActionResult result = make_management_result(name, device_id);
    result.message = RADIO_BUSY_MESSAGE;
    return result;
  }
  this->operation_running_ = true;
  ManagementActionResult result = row->call(args);
  this->operation_running_ = false;
  return result;
}

IoDevice *ManagementActions::resolve_device_(const char *action, const std::string &device_id,
                                             ManagementActionResult &result) {
  return resolve_management_device(action, device_id, *initialized_, registry_, result);
}

bool ManagementActions::send_authenticated_request_(const IoFrame &request, IoFrame &response, const char *action_verb,
                                                    ManagementActionResult &result) {
  const ExchangeOutcome outcome = engine_.send_and_receive(request, response, FREQ_CH2);
  if (outcome == ExchangeOutcome::SUCCESS_WITH_RESPONSE)
    return true;
  engine_.log_debug(result.device_id.c_str());
  // A management action's whole point is the payload it reads back (a name, an info block), so an
  // unconfirmed acceptance still cannot satisfy the caller — but it is a materially different
  // situation from silence, and saying so saves the user chasing a link problem that isn't one.
  result.message = outcome == ExchangeOutcome::SUCCESS_UNCONFIRMED
                       ? std::string("device accepted the ") + action_verb + " request but sent no response"
                       : std::string("no valid response to ") + action_verb + " request";
  return false;
}

void ManagementActions::publish_result_(const ManagementActionResult &result) {
  if (result.log_report) {
    result.log_report(detail::make_log_line_sink(detail::TAG, !result.success, management_result_log_prefix(result)));
  } else {
    detail::log_multiline_result(detail::TAG, !result.success, management_result_log_prefix(result),
                                 result.log_message.empty() ? result.message : result.log_message);
  }

  if (this->events_.wanted(HubEventKind::ACTION_RESULT))
    this->events_.emit(HubEventKind::ACTION_RESULT, detail::build_action_result_data(result));
}

// === Queued actions ===

namespace {

/// The rain override's duration in minutes, for the text of a result.
constexpr uint16_t RAIN_OVERRIDE_MINUTES = RAIN_OVERRIDE_DURATION_S / 60;

/// What an open in rain says when the window took it (CoverOperationOutcome::TAKEN) or received it without ever closing
/// the exchange (UNCONFIRMED): which way it went.
/// @param way Which way the open went; not RainOpeningWay::NONE.
/// @param confirmed True when the window closed the exchange with a reply, false when it never did.
std::string rain_opening_text(RainOpeningWay way, bool confirmed) {
  if (way == RainOpeningWay::NORMAL_OPEN) {
    return confirmed ? "the window took the normal open"
                     : "the window received the normal open but never closed the exchange, so no rain override was "
                       "sent; see the cover state";
  }
  const std::string reason = way == RainOpeningWay::OVERRIDE_AGAIN
                                 ? "the hub's rain override was still running"
                                 : "the window kept to its rain limit on the normal open";
  const std::string position = std::to_string(RAIN_OVERRIDE_OPEN_POSITION_PERCENT) + " %";
  const std::string duration = std::to_string(RAIN_OVERRIDE_MINUTES) + " minutes";
  if (confirmed)
    return reason + ", so the rain override opened it to " + position + " for " + duration;
  return reason + ", so the rain override was sent for " + duration + "; the window received the move to " + position +
         " but never closed the exchange; see the cover state";
}

/// What the end of a queued command says, without the way of an open in rain.
std::string plain_outcome_text(const CoverOperationReport &report) {
  switch (report.outcome) {
    case CoverOperationOutcome::TAKEN:
      return "the device took the command";
    case CoverOperationOutcome::UNCONFIRMED:
      return "the device received the command but never closed the exchange; see the cover state";
    case CoverOperationOutcome::LIMITED:
      return "the device kept to its limit and did not do what the command asked (" +
             command_result_text(report.result_code) + ")";
    case CoverOperationOutcome::REFUSED:
      return report.result_code == 0
                 ? std::string("the device refused the command")
                 : "the device refused the command (" + command_result_text(report.result_code) + ")";
    case CoverOperationOutcome::NO_ANSWER:
      return "no answer from the device";
    case CoverOperationOutcome::NOT_SENT:
      return "not sent; the device is unknown, not ready or cannot take the command";
    case CoverOperationOutcome::DROPPED:
      return "not run; the command left the queue before it was sent";
  }
  return {};
}

/// What a queued command's end says, to follow the action's subject in the final message.
std::string queued_outcome_text(const CoverOperationReport &report) {
  const bool taken = report.outcome == CoverOperationOutcome::TAKEN;
  if ((taken || report.outcome == CoverOperationOutcome::UNCONFIRMED) && report.way != RainOpeningWay::NONE)
    return rain_opening_text(report.way, taken);
  std::string text = plain_outcome_text(report);
  // A failed normal open ends the open in rain; any other way failed on one of the override's two commands.
  if (report.way != RainOpeningWay::NONE)
    text += report.way == RainOpeningWay::NORMAL_OPEN ? "; no rain override was sent" : "; the rain override was sent";
  return text;
}

}  // namespace

ManagementActionResult ManagementActions::awaiting_(ManagementActionResult result, uint32_t ticket,
                                                    const std::string &subject) {
  result.message = subject + " queued; the result follows when the device has answered";
  result.awaiting_ticket = ticket;
  this->awaited_.push_back({result, subject});
  return result;
}

void ManagementActions::complete_queued_(const CoverOperationReport &report) {
  const auto awaited = std::ranges::find_if(
      this->awaited_, [&report](const AwaitedResult &a) { return a.result.awaiting_ticket == report.ticket; });
  if (awaited == this->awaited_.end())
    return;
  ManagementActionResult result = std::move(awaited->result);
  const std::string subject = std::move(awaited->subject);
  this->awaited_.erase(awaited);

  result.awaiting_ticket = 0;
  // The device took the command when it closed the exchange (verified) or, for an executed command, when it received
  // it and went quiet (the same view as CommandAnswer::accepted()).
  result.success =
      report.outcome == CoverOperationOutcome::TAKEN || report.outcome == CoverOperationOutcome::UNCONFIRMED;
  result.verified = report.outcome == CoverOperationOutcome::TAKEN;
  // Only a refusal and a reply that kept to a limit carry a code (CoverOperationReport::result_code); neither is a
  // success.
  if (report.result_code != 0) {
    result.has_result_code = true;
    result.result_code = report.result_code;
  }
  result.message = subject + ": " + queued_outcome_text(report);
  this->publish_result_(result);
}

ManagementActionResult ManagementActions::rename_device(const std::string &device_id, const std::string &new_name) {
  ManagementActionResult result;
  auto *dev = resolve_device_(MANAGEMENT_ACTION_RENAME_DEVICE, device_id, result);
  if (dev == nullptr)
    return result;

  uint8_t payload[DEVICE_NAME_WRITE_PAYLOAD_SIZE];
  std::string normalized_name;
  const DeviceNameValidationError name_error = encode_device_name_payload(new_name, payload, normalized_name);
  result.requested_name = normalized_name.empty() ? trim_ascii_whitespace(new_name) : normalized_name;
  if (name_error != DeviceNameValidationError::NONE) {
    result.message = device_name_validation_error_description(name_error);
    return result;
  }

  IoFrame request;
  if (!create_set_name(request, node_id_, dev->node_id, dev->low_power, payload)) {
    result.message = "failed to build rename request";
    return result;
  }

  IoFrame response;
  if (!send_authenticated_request_(request, response, "rename", result))
    return result;

  if (response.cmd == CMD_ERROR_RESP) {
    if (apply_error_response(response, result)) {
      result.message = command_result_text(result.result_code);
    }
    return result;
  }

  if (response.cmd != CMD_SET_NAME_RESP) {
    std::array<char, UNEXPECTED_RESPONSE_MESSAGE_BUFFER_SIZE> buffer{};
    std::snprintf(buffer.data(), buffer.size(), "unexpected rename response 0x%02X", response.cmd);
    result.message = buffer.data();
    return result;
  }

  result.success = true;
  result.message = "rename acknowledged by device";

  if (!this->call_hub_([&] { return hub_.read_device_name(result.device_id); })) {
    result.message = "rename acknowledged but verification readback failed";
    return result;
  }

  auto *updated_device = registry_.get(result.device_id);
  if (updated_device != nullptr)
    result.applied_name = updated_device->name;

  if (result.applied_name == normalized_name) {
    result.verified = true;
    result.message = "rename verified by device readback";
    return result;
  }

  result.message = "rename acknowledged but readback did not match the requested name";
  return result;
}

ManagementActionResult ManagementActions::identify_device_for(const std::string &device_id,
                                                              const std::string &seconds) {
  uint8_t wink_time = 0;
  if (!parse_identify_seconds(seconds, wink_time)) {
    ManagementActionResult result = make_management_result(MANAGEMENT_ACTION_IDENTIFY_DEVICE_FOR, device_id);
    result.message = "seconds must be a whole number between 0 and 253 (0 stops a running identify)";
    return result;
  }
  return run_identify_(MANAGEMENT_ACTION_IDENTIFY_DEVICE_FOR, device_id, wink_time);
}

ManagementActionResult ManagementActions::identify_device(const std::string &device_id, uint8_t wink_time) {
  return run_identify_(MANAGEMENT_ACTION_IDENTIFY_DEVICE, device_id, wink_time);
}

ManagementActionResult ManagementActions::run_identify_(const char *action, const std::string &device_id,
                                                        uint8_t wink_time) {
  ManagementActionResult result;
  // Deliberately no device-type gating beyond "registered on this hub" — see the doxygen note on
  // the declaration for why.
  auto *dev = resolve_device_(action, device_id, result);
  if (dev == nullptr)
    return result;

  IoFrame request;
  if (!create_identify(request, node_id_, dev->node_id, dev->low_power, wink_time)) {
    result.message = "failed to build identify request";
    return result;
  }

  IoFrame response;
  if (!send_authenticated_request_(request, response, "identify", result))
    return result;

  if (response.cmd == CMD_ERROR_RESP) {
    // Deliberate deviation from rename's error handling: a device may answer CMD_IDENTIFY with
    // CMD_ERROR_RESP and still have performed the jog, so this counts as success, not failure.
    result.success = true;
    if (apply_error_response(response, result)) {
      result.message = "identify triggered (device reported " + std::string(command_result_name(result.result_code)) +
                       ": " + command_result_description(result.result_code) + ")";
    } else {
      result.message = "identify triggered (device returned an empty error response)";
    }
    return result;
  }

  // Any other endpoint-matched reply counts as acknowledgment; unlike rename there is no specific
  // response command to check against, and no readback exists to set `verified`.
  result.success = true;
  result.message = wink_time == IDENTIFY_WINK_STOP ? "identify stopped" : "identify acknowledged by device";
  return result;
}

ManagementActionResult ManagementActions::set_position_automatic(const std::string &device_id,
                                                                 const std::string &position) {
  ManagementActionResult result;
  auto *dev = resolve_device_(MANAGEMENT_ACTION_SET_POSITION_AUTOMATIC, device_id, result);
  if (dev == nullptr)
    return result;
  // Rejected loudly, never defaulted: a position that silently became 0 would close the cover.
  uint8_t percent_open = 0;
  if (!parse_whole_number_argument(position, ACTION_POSITION_MAX, percent_open)) {
    result.message = "position must be a whole number between 0 (closed) and 100 (open)";
    return result;
  }
  // Home Assistant's convention, as cover.set_cover_position takes it: 100 is open. The device's own scale and
  // its inversion are the cover entity's conversion.
  const uint8_t io_position = detail::io_from_fraction(
      static_cast<float>(percent_open) / static_cast<float>(ACTION_POSITION_MAX), dev->inverted);
  const uint32_t ticket = hub_.queue_set_device_position_automatic(result.device_id, io_position);
  if (ticket == 0) {
    result.message = "device does not accept cover commands";
    return result;
  }
  return this->awaiting_(std::move(result), ticket, "automatic position");
}

ManagementActionResult ManagementActions::set_favorite_position(const std::string &device_id,
                                                                const std::string &position) {
  ManagementActionResult result;
  auto *dev = resolve_device_(MANAGEMENT_ACTION_SET_FAVORITE_POSITION, device_id, result);
  if (dev == nullptr)
    return result;

  uint8_t percent_open = 0;
  if (!parse_whole_number_argument(position, ACTION_POSITION_MAX, percent_open)) {
    result.message = "position must be a whole number between 0 (closed) and 100 (open)";
    return result;
  }
  const uint8_t io_position = detail::io_from_fraction(
      static_cast<float>(percent_open) / static_cast<float>(ACTION_POSITION_MAX), dev->inverted);

  const uint32_t ticket = hub_.queue_set_favorite_position(result.device_id, io_position);
  if (ticket == 0) {
    result.message = "device is not a cover with a favorite position";
    return result;
  }
  return this->awaiting_(std::move(result), ticket, "favorite position write");
}

ManagementActionResult ManagementActions::clear_favorite_position(const std::string &device_id) {
  ManagementActionResult result;
  if (resolve_device_(MANAGEMENT_ACTION_CLEAR_FAVORITE_POSITION, device_id, result) == nullptr)
    return result;

  const uint32_t ticket = hub_.queue_clear_favorite_position(result.device_id);
  if (ticket == 0) {
    result.message = "device is not a cover with a favorite position";
    return result;
  }
  return this->awaiting_(std::move(result), ticket, "favorite position clear");
}

ManagementActionResult ManagementActions::force_open_device(const std::string &device_id) {
  ManagementActionResult result;
  auto *dev = resolve_device_(MANAGEMENT_ACTION_FORCE_OPEN_DEVICE, device_id, result);
  if (dev == nullptr)
    return result;

  // A window with a rain sensor answers this open with result code 9 in rain; the action that opens it in any weather
  // is open_in_rain_device (ADR 0165).
  if (has_feature(dev->features, device_feature::RAIN_OVERRIDE)) {
    result.message = std::string("a window with a rain sensor does not take a force open in rain; use ") +
                     MANAGEMENT_ACTION_OPEN_IN_RAIN_DEVICE + " to open it in any weather; nothing was sent";
    return result;
  }
  // Delegate to the hub's normal cover-command dispatch path (capability gating, poll tracking,
  // settle handling, backoff already live there) instead of talking to the radio directly.
  const uint32_t ticket = hub_.queue_device_command(result.device_id, CoverCommand::FORCE_OPEN);
  if (ticket == 0) {
    result.message = "device does not accept cover commands";
    return result;
  }
  return this->awaiting_(std::move(result), ticket, "force open");
}

ManagementActionResult ManagementActions::open_in_rain_device(const std::string &device_id) {
  ManagementActionResult result;
  auto *dev = resolve_device_(MANAGEMENT_ACTION_OPEN_IN_RAIN_DEVICE, device_id, result);
  if (dev == nullptr)
    return result;

  if (!has_feature(dev->features, device_feature::RAIN_OVERRIDE)) {
    result.message = "device is not a window with a rain sensor that takes the rain override (a VELUX window with "
                     "one needs io_device_type: window_opener and io_subtype: 1); nothing was sent";
    return result;
  }
  const uint32_t ticket = hub_.queue_device_command(result.device_id, CoverCommand::RAIN_OVERRIDE_OPEN);
  if (ticket == 0) {
    result.message = "device does not accept cover commands";
    return result;
  }
  return this->awaiting_(std::move(result), ticket, "open in rain");
}

ManagementActionResult ManagementActions::set_away_from_until(const std::string &device_id, const std::string &from,
                                                              const std::string &until) {
  ManagementActionResult result;
  auto *dev = resolve_device_(MANAGEMENT_ACTION_SET_AWAY_FROM_UNTIL, device_id, result);
  if (dev == nullptr)
    return result;
  static constexpr const char *SHAPE = "YYYY-MM-DD HH:MM or YYYY-MM-DD HH:MM:SS, in local time";
  std::optional<HeaterClock> start;
  if (!from.empty()) {
    start = parse_heater_clock(from);
    if (!start) {
      result.message = std::string("from must be empty (now) or a date and time, ") + SHAPE + "; nothing was sent";
      return result;
    }
  }
  const std::optional<HeaterClock> end = parse_heater_clock(until);
  if (!end) {
    result.message = std::string("until must be a date and time, ") + SHAPE + "; nothing was sent";
    return result;
  }
  std::string why;
  const HeaterWriteStepResult sent =
      this->call_hub_([&] { return hub_.set_water_heater_away(result.device_id, start, *end, &why); });
  if (sent != HeaterWriteStepResult::ACCEPTED) {
    result.message = why.empty() ? std::string("absence not programmed; the log says why") : why;
    return result;
  }
  result.success = true;
  // verified stays false: the heater acknowledged the frames; the entity shows the flag it reads back.
  result.message = std::string("absence ") + (start ? "from " + format_heater_clock(*start) + " " : "from now ") +
                   "until " + format_heater_clock(*end) + " acknowledged by device";
  return result;
}

ManagementActionResult ManagementActions::heating_control(const std::string &device_id, const std::string &function,
                                                          const std::string &value) {
  ManagementActionResult result;
  auto *dev = resolve_device_(MANAGEMENT_ACTION_HEATING_CONTROL, device_id, result);
  if (dev == nullptr)
    return result;

  DeviceRegister fn{};
  const char *replaced_name = nullptr;
  float encoded_value = 0.0F;
  std::string parse_error;
  const bool parsed = parse_heating_arguments(function, value, fn, replaced_name, encoded_value, parse_error);
  if (parsed) {
    run_heating_function_(*dev, fn, encoded_value, result);
  } else {
    result.message = parse_error;
  }

  if (replaced_name != nullptr) {
    const std::string notice = heating_deprecation_notice(replaced_name, fn);
    ESP_LOGW(detail::TAG, "%s", notice.c_str());
    result.message += (result.message.empty() ? "" : "; ") + notice;
  }
  return result;
}

void ManagementActions::run_heating_function_(const IoDevice &dev, DeviceRegister fn, float encoded_value,
                                              ManagementActionResult &result) {
  // Capability gate via the predicate only — no inline device-type or vendor list.
  if (!device_supports_climate_control(dev.type, dev.subtype)) {
    result.message = "device is not a climate device";
    return;
  }
  if (!device_uses_heating_registers(dev.type, dev.subtype)) {
    result.message = "device is commanded with heating levels, not private registers";
    return;
  }

  // The override exists only on a heater whose profile names its programme registers.
  // A register the profile names as a programme register (the override, the temperature in force) exists only there.
  if (is_programme_register_of_any_profile(fn)) {
    const HeatingProfile *profile = find_heating_profile(dev);
    if (profile == nullptr || !is_programme_register(*profile, fn)) {
      result.message = std::string("device has no programme, so ") + device_register_name(fn) + " does not apply";
      return;
    }
  }

  // A register that is a reading of a capability (a towel dryer's durations, a radiator's window and presence
  // settings) exists only on a device kind with that capability. The same rule keeps the reading's YAML key off other
  // kinds, so the action cannot write a register the entity would not.
  if (!device_can_have_register(dev, fn)) {
    result.message = std::string("this kind of device has no ") + device_register_name(fn);
    return;
  }

  // Snapshot any pre-existing CMD_ERROR_RESP code so a stale one (e.g. an old wind lockout from a
  // different command) is not misattributed to this send.
  const uint8_t prior_result_code = dev.last_result_code;
  const uint32_t prior_result_at_ms = dev.last_result_at_ms;

  // A register with a decoded value (the window sensor) is read through the entity's read path, so
  // the action shows exactly what the climate card would; every other function is one send. Both
  // paths share the hub's exchange helper, and a CMD_ERROR_RESP is recorded on the device record by it.
  float read_value = 0.0F;
  const bool read_with_value = device_register_action_shows_value(fn);
  // A write tells a command that was refused (nothing sent, and the controller has logged why) from one that went
  // out and was not answered; a read has only the second.
  HeaterWriteStepResult sent = HeaterWriteStepResult::ACCEPTED;
  if (read_with_value) {
    const bool answered = this->call_hub_(
        [&] { return hub_.read_heating_register(result.device_id, fn, &read_value, EXCHANGE_RETRY_COUNT); });
    sent = answered ? HeaterWriteStepResult::ACCEPTED : HeaterWriteStepResult::NOT_ACKNOWLEDGED;
  } else {
    sent = this->call_hub_([&] { return hub_.write_heating_register(result.device_id, fn, encoded_value); });
  }
  if (sent == HeaterWriteStepResult::NOT_SENT) {
    result.message = std::string("heating ") + device_register_name(fn) + " command not sent; the log says why";
    return;
  }
  if (sent == HeaterWriteStepResult::NOT_ACKNOWLEDGED) {
    result.message = std::string("device did not acknowledge the ") + device_register_name(fn) + " command";
    if (const auto *updated = registry_.get(result.device_id);
        updated != nullptr && updated->last_result_code != 0 &&
        (updated->last_result_code != prior_result_code || updated->last_result_at_ms != prior_result_at_ms)) {
      result.has_result_code = true;
      result.result_code = updated->last_result_code;
      result.message = command_result_text(result.result_code);
    }
    return;
  }

  result.success = true;
  // verified stays false: an acknowledged write is the device saying it took the frame, not the
  // device showing the new value; the climate entity reads the register back for that.
  if (read_with_value) {
    result.message =
        std::string("heating ") + device_register_name(fn) + ": window " + (read_value != 0.0F ? "open" : "closed");
  } else {
    result.message = std::string("heating ") + device_register_name(fn) + " acknowledged by device";
  }
}

ManagementActionResult ManagementActions::oneway_set_(const char *action, const std::string &controller_id,
                                                      const std::string *position, const std::string *tilt) const {
  // device_id carries the controller-identity handle: 1W addresses a class, so there is no device
  // to name, and the identity is what the caller actually chose.
  ManagementActionResult result = make_management_result(action, controller_id);

  const OneWayControllerIdentity *identity = hub_.oneway_identities().get(controller_id);
  if (identity == nullptr) {
    result.message = "no oneway_controllers identity with that id";
    return result;
  }
  if (tilt != nullptr && !oneway_identity_tilts(*identity)) {
    result.message = "this identity's device kind takes no one-way tilt";
    return result;
  }

  // Parse each value string here and reject loudly on anything unparseable. Do NOT relax this to
  // atoi()/strtoul()-with-default: a value that silently became 0 would send a fully-open position (or closed
  // slats) to every actuator bound to this 1W identity.
  uint8_t position_value = 0;
  if (position != nullptr && !parse_whole_number_argument(*position, ONEWAY_POSITION_FULLY_CLOSED, position_value)) {
    result.message = "position must be a whole number between 0 and 100";
    return result;
  }
  uint8_t tilt_value = 0;
  if (tilt != nullptr && !parse_whole_number_argument(*tilt, ONEWAY_POSITION_FULLY_CLOSED, tilt_value)) {
    result.message = "tilt must be a whole number between 0 and 100";
    return result;
  }

  if (position != nullptr) {
    // A position with a tilt is the one combined frame; a position alone is the plain position frame.
    hub_.send_oneway_position(controller_id, position_value,
                              tilt != nullptr ? std::optional<uint8_t>{tilt_value} : std::nullopt);
  } else {
    hub_.send_oneway_tilt(controller_id, tilt_value);
  }
  result.success = true;
  // Deliberately "queued", not "sent" or "applied": 1W reports nothing back, and neither should
  // this. See the "Last 1W Command" sensor for what was actually transmitted.
  if (position != nullptr && tilt != nullptr) {
    result.message = "1W position and tilt command queued";
  } else {
    result.message = tilt != nullptr ? "1W tilt command queued" : "1W position command queued";
  }
  return result;
}

ManagementActionResult ManagementActions::oneway_set_position(const std::string &controller_id,
                                                              const std::string &position) const {
  return this->oneway_set_(MANAGEMENT_ACTION_ONEWAY_SET_POSITION, controller_id, &position, /*tilt=*/nullptr);
}

ManagementActionResult ManagementActions::oneway_set_tilt(const std::string &controller_id,
                                                          const std::string &tilt) const {
  return this->oneway_set_(MANAGEMENT_ACTION_ONEWAY_SET_TILT, controller_id, /*position=*/nullptr, &tilt);
}

ManagementActionResult ManagementActions::oneway_set_position_and_tilt(const std::string &controller_id,
                                                                       const std::string &position,
                                                                       const std::string &tilt) const {
  return this->oneway_set_(MANAGEMENT_ACTION_ONEWAY_SET_POSITION_AND_TILT, controller_id, &position, &tilt);
}

ManagementActionResult ManagementActions::oneway_remove_controller(const std::string &controller_id) const {
  // device_id carries the controller-identity handle, same convention as oneway_set_position().
  ManagementActionResult result = make_management_result(MANAGEMENT_ACTION_ONEWAY_REMOVE_CONTROLLER, controller_id);

  if (hub_.oneway_identities().get(controller_id) == nullptr) {
    result.message = "no oneway_controllers identity with that id";
    return result;
  }

  hub_.send_oneway_unenroll(controller_id);
  result.success = true;
  // "Queued", not "removed": 1W has no reply, so nothing here can ever confirm a device actually
  // forgot this identity — same framing as every other 1W action result.
  result.message = "1W remove-controller (0x39) queued";
  return result;
}

ManagementActionResult ManagementActions::oneway_set_sequence(const std::string &controller_id,
                                                              const std::string &sequence,
                                                              const std::string &allow_lower) const {
  // device_id carries the controller-identity handle, same convention as oneway_set_position().
  ManagementActionResult result = make_management_result(MANAGEMENT_ACTION_ONEWAY_SET_SEQUENCE, controller_id);

  const OneWayControllerIdentity *identity = hub_.oneway_identities().get(controller_id);
  uint16_t current = 0;
  if (identity == nullptr || !hub_.peek_oneway_sequence(controller_id, current)) {
    result.message = "no oneway_controllers identity with that id";
    return result;
  }

  // Reject anything unparseable: a value that silently became 0 would put the counter far behind a
  // device that is in step, and every later command would be ignored.
  uint16_t requested = 0;
  if (!parse_whole_number_argument(sequence, ONEWAY_SEQUENCE_MAX, requested)) {
    result.message = "sequence must be a whole number between 0 and 65535";
    return result;
  }

  // Case-insensitive: Home Assistant turns an unquoted YAML `true` into the string "True". An empty
  // allow_lower counts as "false".
  const std::string flag = normalize_lower_argument(allow_lower);
  if (!flag.empty() && flag != "true" && flag != "false") {
    result.message = R"(allow_lower must be "true" or "false")";
    return result;
  }

  const decisions::SequenceSetDecision decision =
      decisions::decide_sequence_set(current, requested, flag == "true", identity->initial_sequence);
  if (!decision.accepted) {
    result.message = "sequence " + std::to_string(requested) + " is not above the current " + std::to_string(current) +
                     R"(; a device in step would ignore it. Set allow_lower to "true" to move backwards)";
    return result;
  }

  // seed() persists before it returns, so success is never reported for a value a reboot would lose.
  if (!hub_.seed_oneway_sequence(controller_id, requested)) {
    result.message = "could not persist the new sequence";
    return result;
  }

  result.success = true;
  // Nothing is transmitted: 1W has no reply, so the user's next button press is the probe.
  result.message = "next sequence changed from " + std::to_string(current) + " to " + std::to_string(requested) + "; " +
                   std::to_string(decision.commands_before_wrap) +
                   " commands left before the counter wraps (a wrapped identity is lost on a Somfy receiver)";
  if (!decision.kept_at_boot) {
    // The boot rule (ADR 0114) would silently undo a deliberate step back at the next reboot.
    result.message += "; initial_sequence " + std::to_string(identity->initial_sequence) +
                      " replaces it at the next boot unless you lower initial_sequence in the YAML";
  }
  return result;
}

ManagementActionResult ManagementActions::pair_device(const std::string &device_id) {
  ManagementActionResult result;
  if (resolve_device_(MANAGEMENT_ACTION_PAIR_DEVICE, device_id, result) == nullptr)
    return result;

  const DeclaredPairingResult pairing = hub_.pair_declared_device(result.device_id);
  result.success = pairing.confirmed;
  if (!pairing.attempted()) {
    result.message = pairing.refusal;
    return result;
  }
  result.message = pairing.confirmed ? "device confirmed the key"
                                     : "no key confirm: was the device's pairing window open? The log has the step it "
                                       "stopped at";
  return result;
}

ManagementActionResult ManagementActions::pull_key(const std::string &controller_id) {
  ManagementActionResult result;
  uint8_t controller[NODE_ID_SIZE]{};
  if (!parse_management_node_id(MANAGEMENT_ACTION_PULL_KEY, controller_id, "controller", *initialized_, result,
                                controller)) {
    return result;
  }

  const PullKeyResult pulled = hub_.pull_key_from(controller);
  if (!pulled.attempted()) {
    result.message = pulled.refusal;
    return result;
  }
  result.has_result_code = pulled.has_refusal_code;
  result.result_code = pulled.refusal_code;
  switch (pulled.outcome) {
    case PullKeyOutcome::PROVEN:
      result.success = true;
      result.verified = true;  // proven by the controller's own 0x3D, or by devices answering under the key
      result.message = std::string(pulled.searched ? "key received and proven by the devices that answered under it"
                                                   : "key received and proven by the controller") +
                       " (key check value " + pulled.check_value + "); it is printed in the device log, not here. ";
      result.log_message = pulled.log_report;
      break;
    case PullKeyOutcome::OWN_KEY:
      result.success = true;
      result.message = "the controller already shares this hub's key. ";
      break;
    case PullKeyOutcome::REFUSED:
      result.message = "the controller refused the key request. ";
      break;
    case PullKeyOutcome::UNPROVEN:
      result.message = "the controller sent a key nobody proved, so it was not used and is not printed. ";
      break;
    case PullKeyOutcome::SILENT:
      result.message = "the controller sent no key. ";
      break;
  }
  result.message += pulled.advice;
  return result;
}

/// @brief Collect the keys to sweep: the hub key, then each per-device key that differs from it and
/// from every key already collected. A per-device key equal to the hub key changes nothing, so it
/// never earns a sweep of its own.
static ScanKeys collect_scan_keys(const uint8_t *hub_key, DeviceRegistry &registry) {
  ScanKeys keys(1);
  memcpy(keys[0].data(), hub_key, AES_KEY_SIZE);
  for (auto &entry : registry) {
    const IoDevice &dev = entry.second;
    if (!dev.has_system_key)
      continue;
    const bool known = std::ranges::any_of(
        keys, [&dev](const auto &key) { return memcmp(key.data(), dev.system_key, AES_KEY_SIZE) == 0; });
    if (known)
      continue;
    keys.emplace_back();
    memcpy(keys.back().data(), dev.system_key, AES_KEY_SIZE);
  }
  return keys;
}

/// @brief How many registered devices exchange with `key`: those with it as their own key, or, for the
/// hub key, those with no key of their own (or one equal to the hub's).
static size_t count_devices_using_key(DeviceRegistry &registry, const uint8_t *hub_key, const uint8_t *key) {
  const bool is_hub_key = memcmp(key, hub_key, AES_KEY_SIZE) == 0;
  size_t count = 0;
  for (auto &entry : registry) {
    const IoDevice &dev = entry.second;
    const uint8_t *device_key = dev.has_system_key ? dev.system_key : hub_key;
    if (memcmp(device_key, key, AES_KEY_SIZE) == 0 && (is_hub_key || dev.has_system_key))
      count++;
  }
  return count;
}

ManagementActionResult ManagementActions::scan_paired_devices() {
  ManagementActionResult result = make_management_result(MANAGEMENT_ACTION_SCAN_PAIRED_DEVICES, "");

  if (!*initialized_) {
    result.message = "hub is not initialized";
    return result;
  }

  // One full sweep (run_roll_call_sweep(): every enabled pass on every channel) per distinct key:
  // the hub key first, then each different per-device key. A device answers only a roll-call built
  // with the key it holds, so a device that keeps its own key is invisible to the hub-key sweep.
  // Attempt numbers are global and 1-based across the sweeps actually run, matching the "n/N" log
  // line and the per-reply `attempt=` field.
  const ScanPowerClasses selection = tuning_->scan_power_classes;
  const ScanKeys keys = collect_scan_keys(system_key_, registry_);
  const uint8_t total_attempts = count_enabled_passes(selection) * SCAN_CHANNEL_COUNT * keys.size();
  ScanState state{};
  uint8_t attempt = 0;
  for (size_t slot = 0; slot < keys.size(); slot++) {
    const size_t using_key = count_devices_using_key(registry_, system_key_, keys[slot].data());
    ESP_LOGI(detail::TAG, "Roll-call with key check value %s (%u registered device%s)",
             detail::format_key_check_value(keys[slot].data()).c_str(), static_cast<unsigned>(using_key),
             using_key == 1 ? "" : "s");
    if (run_roll_call_sweep(engine_, node_id_, keys[slot].data(), static_cast<uint8_t>(slot), *tuning_, state, attempt,
                            total_attempts) == RollCallAttemptResult::BUILD_FAILED) {
      result.message = "failed to build roll-call request";
      return result;
    }
  }

  // Each unknown device that gets a block is asked for its product number and its name, within a time budget for the
  // whole scan (ADR 0167). Every answer is in by now, so the questions never compete with the roll-call for the radio.
  IdentityStep identity_step(engine_, node_id_, decisions::IDENTITY_SCAN_BUDGET_MS);
  identify_unknown_responders(state, registry_, identity_step, [&keys](uint8_t slot) { return keys[slot].data(); });

  result.success = true;
  // Two renderings of one report. The event message goes to Home Assistant, whose recorder stores it, so it holds the
  // short block of each device and must not carry a device key. The device log gets the full block of each device,
  // with the key bannered, written line by line when the result is published: no string holds a report of up to
  // SCAN_MAX_REPLIES blocks.
  result.message = build_scan_report(state, registry_, selection, keys, /*reveal_keys=*/false);
  // With the hub key alone there is no key to reveal.
  const bool reveal_keys = keys.size() > 1;
  result.log_report = [state, keys, selection, reveal_keys, registry = &registry_](const LineSink &sink) {
    emit_scan_report(state, *registry, selection, keys, reveal_keys, YamlDetail::FULL, sink);
  };
  return result;
}

ManagementActionResult ManagementActions::probe_device(const std::string &device_id, const std::string &probe,
                                                       const std::string &index) {
  return probes_.probe_device(device_id, probe, index);
}

ManagementActionResult ManagementActions::probe_sweep(const std::string &device_id, const std::string &probe,
                                                      const std::string &first_index, const std::string &last_index) {
  return probes_.probe_sweep(device_id, probe, first_index, last_index);
}

}  // namespace home_io_control
}  // namespace esphome
