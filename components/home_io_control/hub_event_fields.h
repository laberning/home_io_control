#pragma once

/// @file hub_event_fields.h
/// @brief The field names of the hub's two events and the pure functions that build their field maps.
/// @ingroup hioc_hub
///
/// An event leaves the hub through HubEvents (hub_events.h) as a kind plus a map of string fields. The names of
/// those fields are constants here, once, and each event's map is built by one function: the action result by
/// build_action_result_data(), the remote press by build_sender_event_data(). Whatever receives the event (the
/// Home Assistant link, a test listener) sees the same map. Nothing here reaches the hub or the radio.

#include "log_helpers.h"
#include "management_helpers.h"
#include "proto_codecs.h"
#include "proto_constants.h"
#include "proto_device_kinds.h"
#include "proto_frame.h"
#include "device_model.h"

#include <map>
#include <string>

namespace esphome {
namespace home_io_control {
namespace detail {

// === Field names of the action-result event ===

inline constexpr const char *EVENT_FIELD_ACTION = "action";                  ///< Action name, e.g. "rename_device".
inline constexpr const char *EVENT_FIELD_DEVICE_ID = "device_id";            ///< Target device or controller ID.
inline constexpr const char *EVENT_FIELD_SUCCESS = "success";                ///< "true" or "false".
inline constexpr const char *EVENT_FIELD_VERIFIED = "verified";              ///< "true" when a readback confirmed it.
inline constexpr const char *EVENT_FIELD_MESSAGE = "message";                ///< Human-readable outcome.
inline constexpr const char *EVENT_FIELD_REQUESTED_NAME = "requested_name";  ///< Rename: the requested name.
inline constexpr const char *EVENT_FIELD_APPLIED_NAME = "applied_name";      ///< Rename: the name read back.
inline constexpr const char *EVENT_FIELD_RESULT_CODE = "result_code";  ///< ManagementActionResult::result_code, hex.
inline constexpr const char *EVENT_FIELD_RESULT_CODE_NAME = "result_code_name";  ///< Name of `result_code`.
inline constexpr const char *EVENT_FIELD_PROBE = "probe";                        ///< Probe name.
inline constexpr const char *EVENT_FIELD_INDEX = "index";                        ///< Probe index as received.
inline constexpr const char *EVENT_FIELD_RESPONSE_CMD = "response_cmd";          ///< A probe reply's command byte, hex.
inline constexpr const char *EVENT_FIELD_RESPONSE_CMD_NAME = "response_cmd_name";  ///< Name of `response_cmd`.
inline constexpr const char *EVENT_FIELD_RESPONSE_HEX = "response_hex";            ///< A probe reply's raw wire hex.

// === Field names of the remote-press event ===

inline constexpr const char *EVENT_FIELD_REMOTE_ID = "remote_id";        ///< Node ID of the sender.
inline constexpr const char *EVENT_FIELD_TARGET_CLASS = "target_class";  ///< Destination address class.
inline constexpr const char *EVENT_FIELD_TARGET_TYPE = "target_type";    ///< Destination device type.
inline constexpr const char *EVENT_FIELD_CMD = "cmd";                    ///< Command name and byte.
inline constexpr const char *EVENT_FIELD_INTENT = "intent";              ///< Decoded intent, e.g. "CLOSE".
inline constexpr const char *EVENT_FIELD_ORIGINATOR = "originator";      ///< Originator of the command, when received.
inline constexpr const char *EVENT_FIELD_ACEI_LEVEL = "acei_level";      ///< Priority level, when received.
inline constexpr const char *EVENT_FIELD_LINKED = "linked";              ///< "true" when linked to a registered device.
inline constexpr const char *EVENT_FIELD_AM_STATE = "am_state";  ///< A/M wall switch flip: auto, manual, unknown.

/// @brief "true" or "false", the way every boolean event field is written.
inline const char *event_bool(bool value) { return value ? "true" : "false"; }

/// @brief Build the field map of an action-result event.
///
/// The five fields every result carries (action, device ID, success, verified, message), plus the optional ones the
/// result filled in: the rename names, a decoded result code, the probe name and index, a probe reply. An optional
/// field that does not apply is left out, so a listener can tell "no value" from an empty one. The message never
/// carries key material (ManagementActionResult::message); the log-only report stays in `log_message` or `log_report`.
/// @param result The action's result.
/// @return Field map ready for HubEvents::emit().
inline std::map<std::string, std::string> build_action_result_data(const ManagementActionResult &result) {
  std::map<std::string, std::string> data{{EVENT_FIELD_ACTION, result.action},
                                          {EVENT_FIELD_DEVICE_ID, result.device_id},
                                          {EVENT_FIELD_SUCCESS, event_bool(result.success)},
                                          {EVENT_FIELD_VERIFIED, event_bool(result.verified)},
                                          {EVENT_FIELD_MESSAGE, result.message}};
  if (!result.requested_name.empty())
    data[EVENT_FIELD_REQUESTED_NAME] = result.requested_name;
  if (!result.applied_name.empty())
    data[EVENT_FIELD_APPLIED_NAME] = result.applied_name;
  if (result.has_result_code) {
    data[EVENT_FIELD_RESULT_CODE] = format_hex_byte(result.result_code);
    data[EVENT_FIELD_RESULT_CODE_NAME] = command_result_name(result.result_code);
  }
  if (!result.probe_name.empty()) {
    data[EVENT_FIELD_PROBE] = result.probe_name;
    // probe_index is empty only until a sweep has parsed its range; both probe_device() and
    // probe_sweep() fill it before the result is published, so an absent key means "no index applies"
    // rather than "the index was blank".
    if (!result.probe_index.empty())
      data[EVENT_FIELD_INDEX] = result.probe_index;
  }
  if (result.has_response_cmd) {
    data[EVENT_FIELD_RESPONSE_CMD] = format_hex_byte(result.response_cmd);
    data[EVENT_FIELD_RESPONSE_CMD_NAME] = command_name(result.response_cmd);
  }
  if (!result.response_hex.empty())
    data[EVENT_FIELD_RESPONSE_HEX] = result.response_hex;
  return data;
}

/// @brief Build the field map of the event for a decoded 1W sender frame.
///
/// Only meaningful when `info.has_intent` is true (the caller gates emission on that); the
/// `intent` field is only populated by decode_1w_frame() in that case.
///
/// An A/M wall switch's flip adds `am_state` (`auto`, `manual` or `unknown`); every other frame
/// leaves the key out, so an automation can tell a flip from an ordinary STOP press by its presence. `originator`
/// and `acei_level` are left out of a press whose frame carries neither (OneWayFrameInfo::has_originator_acei).
/// @param info Already-decoded 1W frame info (see decode_1w_frame()).
/// @param linked True if this sender is linked to at least one registered device.
/// @return Field map ready for HubEvents::emit().
inline std::map<std::string, std::string> build_sender_event_data(const OneWayFrameInfo &info, bool linked) {
  std::map<std::string, std::string> data{
      {EVENT_FIELD_REMOTE_ID, node_id_to_string(info.src)},
      {EVENT_FIELD_TARGET_CLASS, address_class_name(info.address_class)},
      {EVENT_FIELD_TARGET_TYPE, device_type_name(info.target_type)},
      {EVENT_FIELD_CMD, format_name_and_hex(command_name(info.cmd), info.cmd)},
      {EVENT_FIELD_INTENT, info.intent},
      {EVENT_FIELD_LINKED, event_bool(linked)},
  };
  if (info.has_originator_acei) {
    data.emplace(EVENT_FIELD_ORIGINATOR, originator_name(info.originator));
    data.emplace(EVENT_FIELD_ACEI_LEVEL, acei_level_name(info.acei_level));
  }
  if (info.mode_switch != OneWayModeSwitch::NONE)
    data.emplace(EVENT_FIELD_AM_STATE, oneway_mode_switch_name(info.mode_switch));
  return data;
}

}  // namespace detail
}  // namespace home_io_control
}  // namespace esphome
