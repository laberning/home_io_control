#pragma once

/// @file device_yaml_snippet.h
/// @brief The ESPHome YAML a user pastes after a device is paired or discovered.
/// @ingroup hioc_devices
///
/// Knowledge of the Home Assistant integration's configuration: which ESPHome platform drives a
/// device kind and which keys its entry carries. The protocol layer knows nothing of it; this file reads
/// the node-type table through device_types.h.

#include "device_features.h"
#include "device_optional_keys.h"
#include "device_products.h"
#include "proto_device_kinds.h"

#include <cstdint>
#include <functional>
#include <string>

namespace esphome {
namespace home_io_control {

/// @brief Name of the ESPHome platform that drives this (type, subtype).
/// @param type Node type.
/// @param subtype Subtype.
/// @return "cover", "light", "switch", "lock", "climate", "fan", "water_heater" or "sensor" (a kind that only has
///         readings), or nullptr when no platform drives it yet.
const char *device_platform_name(DeviceType type, uint8_t subtype);

/// @brief Build the YAML value for a device's `io_device_type` key.
///
/// The one rule for how a type is written in a config: the name the Python schema accepts when the
/// type has one, otherwise the raw hex value. The pairing snippet, the one-way adoption report and
/// the boot-time hint all use it.
/// @param type Device type.
/// @return A quoted symbolic name (e.g. `"horizontal_awning"`) when one exists, otherwise the
///         raw hex form (e.g. `0x1A`, `0x3FF`) for a type with no YAML alias.
std::string format_device_type_for_yaml(DeviceType type);

/// @brief May a kind with `features` use the key of `row`? The condition validation reads (optional_keys.py).
/// @param row A row of OPTIONAL_KEY_ROWS.
/// @param features The capabilities of the kind (device_features()).
/// @return true when the kind has one of the capabilities the key needs (or the key needs none) and none it forbids.
bool optional_key_allowed(const OptionalKeyRow &row, DeviceFeatures features);

/// @brief Does a suggested YAML show the key of `row` for a kind with `features`?
/// @details Never wider than optional_key_allowed(): a row only narrows where its key is shown.
/// @param row A row of OPTIONAL_KEY_ROWS.
/// @param features The capabilities of the kind (device_features()).
/// @param low_power Whether the device reports low power.
/// @return true when the key is allowed and the row's own narrowing holds.
bool optional_key_offered(const OptionalKeyRow &row, DeviceFeatures features, bool low_power);

/// @brief Receives the lines of a YAML block one at a time, without the line break.
///
/// A block is handed out line by line so that no caller holds the whole text: the log writes each line as its own
/// call (ESPHome cuts a log call at 512 bytes) and a report that holds many blocks never builds one long string.
using LineSink = std::function<void(const std::string &line)>;

/// @brief How much of a device's block is written.
enum class YamlDetail : uint8_t {
  SHORT,  ///< The lines that state what the hub knows about the device, as active lines: what a Home Assistant event
          ///< carries.
  FULL,   ///< The short block and, as comment lines, every option the kind offers (optional_keys.py): what the log
          ///< carries.
};

/// @brief What the block of a device is built from.
struct DeviceYamlSource {
  DeviceType type{DeviceType::UNKNOWN};  ///< Decoded device type; ignored when `metadata_complete` is false.
  uint8_t subtype{0};                    ///< Decoded device subtype; ignored when `metadata_complete` is false.
  std::string device_id;                 ///< Hex device ID string (e.g. "38B4A1").
  bool metadata_complete{false};         ///< Whether the discovery response included type and subtype.
  bool low_power{false};  ///< Whether the device self-reported a low-power / duty-cycled class: `low_power: true` is
                          ///< written in both shapes, and `battery: true` for a cover.
  std::string system_key_hex;  ///< The device's own system key as 32 hex characters, or empty when it uses the hub's.
                               ///< Key material: a caller that passes one prints the block only inside a DO-NOT-SHARE
                               ///< block, never in an event.
  // NOLINTBEGIN(readability-redundant-member-init): the explicit initializer keeps -Wmissing-field-initializers quiet
  // for the callers that list the fields before it in a brace list.
  RecognisedModel model{};  ///< What the identity step recognised (ADR 0167). A model is an active `io_model:` line,
                            ///< the plain product has none, and either has its own options only, written once. Not
                            ///< recognised: the block lists the models of the kind. A model the (type, subtype) does
                            ///< not offer counts as not recognised (recognition_offered_by_kind()).
  std::string name{};  ///< The device's stored name, as UTF-8 and untrusted text; empty for none. The block writes it
                       ///< as the `name:` and escapes it (yaml_double_quoted()); "My Device" stands in when it is empty
                       ///< or holds only spaces and `$`.
  // NOLINTEND(readability-redundant-member-init)
};

/// @brief Write `text` as the value of a double-quoted YAML scalar, with its quotes.
/// @details The text comes from a device and is not trusted. A quote and a backslash get a backslash, a control
///          character and a character outside ASCII are written as an escape (`\xNN`, `\uNNNN`, `\UNNNNNNNN`), so the
///          result is one line of printable ASCII. A `$`, and a `%` after a `<`, are left out: ESPHome has no
///          escape for them and evaluates `${...}` and `<% ... %>` anywhere in the loaded YAML. Bytes that are not
///          valid UTF-8 become U+FFFD.
/// @param text UTF-8 text.
/// @return The quoted scalar.
std::string yaml_double_quoted(const std::string &text);

/// @brief Write the ready-to-paste YAML block describing a device, line by line.
///
/// With `metadata_complete == false` the type and subtype are unknown, so the block uses a `<cover|light|switch|lock>`
/// platform placeholder and a commented-out `io_device_type` explanation, at either detail. Otherwise it names the
/// concrete ESPHome platform of the kind (device_platform_name()) and carries `io_device_type` and `io_subtype`, then
/// the active lines: `invert_position: true` for a kind inverted by default, `dimmable: true` for a light subtype with
/// intermediate levels, `low_power: true`, `battery: true` for a low-power cover and `system_key:`. Which options
/// the kind has, and which of them are active lines, is the table of optional keys (device_optional_keys.h).
///
/// With a recognised `model` the block reads the active lines and the options from that model's capabilities: the
/// options are the model's own, written once with no heading and no list of models. A model carries an active
/// `io_model:` line; the plain product has none and, at FULL, a note that it takes none. Without a recognition the
/// block is the one of the kind with no model.
///
/// At `YamlDetail::FULL` the block continues with the options of the kind as comment lines, each valid YAML once its
/// `# ` is removed (a heading or a note is a sentence that starts with a capital). Each option is written once. A kind
/// with models lists them as `# io_model: ...` lines (the hub did not recognise the device), except a model that only
/// adds readings every device of the kind may try (the RS100 Solar), then the options every variant has, then a group
/// for each set of variants that share options the others lack, under a heading that names the set; "no `io_model`" is
/// a variant too. A kind no capture has confirmed gets a line that says so.
///
/// The keys written must be keys of the platform schemas; the table behind them is checked against the schemas by the
/// codegen tests, and `make yaml-emitter-sync` (scripts/check-yaml-emitters.py) checks the lines written here.
/// @param source What the block is for.
/// @param detail How much of it to write.
/// @param sink Receives the lines in order.
/// @return false when `metadata_complete` is true and no ESPHome platform drives the (type, subtype) (nothing is
///         written); true otherwise.
bool emit_device_yaml(const DeviceYamlSource &source, YamlDetail detail, const LineSink &sink);

/// @brief The short block of a device as one string, every line ended by a newline.
///
/// The text of `emit_device_yaml()` at `YamlDetail::SHORT`: the block a Home Assistant event carries and the form the
/// tests read.
/// @param type Decoded device type.
/// @param subtype Decoded device subtype; only used when `metadata_complete` is true.
/// @param device_id Hex device ID string (e.g. "38B4A1").
/// @param metadata_complete Whether the discovery response included type/subtype metadata.
/// @param low_power Whether the device self-reported a low-power / duty-cycled class.
/// @param system_key_hex The device's own system key as 32 hex characters, or empty when it uses the hub's. Key
///        material: a caller that passes one must print the snippet only inside a DO-NOT-SHARE block.
/// @return Multi-line YAML snippet, or an empty string when `metadata_complete` is true but the (type, subtype) maps
///         to no ESPHome platform.
std::string build_device_yaml_snippet(DeviceType type, uint8_t subtype, const std::string &device_id,
                                      bool metadata_complete, bool low_power,
                                      const std::string &system_key_hex = std::string());

}  // namespace home_io_control
}  // namespace esphome
