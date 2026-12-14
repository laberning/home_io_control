/// @file device_yaml_snippet.cpp
/// @brief Platform names and the ready-to-paste YAML snippet for a device.
/// @ingroup hioc_devices

#include "device_yaml_snippet.h"

#include <algorithm>
#include <string_view>
#include <vector>

#include "device_features.h"
#include "device_optional_keys.h"
#include "proto_device_kinds.h"
#include "device_model.h"
#include "device_types.h"

namespace esphome {
namespace home_io_control {

const char *device_platform_name(DeviceType type, uint8_t subtype) {
  if (!device_has_platform(type, subtype))
    return nullptr;
  // A kind that only has readings is declared by a `sensor:` entry: its capabilities gate readings of that platform.
  if (device_features(type, subtype, DeviceModel::NONE).intersects(SENSOR_PLATFORM_FEATURES))
    return "sensor";
  switch (find_device_type_info(type, subtype, DeviceModel::NONE)->capability) {
    case DeviceCapabilityClass::COVER:
      return "cover";
    case DeviceCapabilityClass::LIGHT:
      return "light";
    case DeviceCapabilityClass::SWITCH:
      return "switch";
    case DeviceCapabilityClass::LOCK:
      return "lock";
    case DeviceCapabilityClass::CLIMATE:
      return "climate";
    case DeviceCapabilityClass::HEATER_LEVEL:
      return "fan";
    case DeviceCapabilityClass::WATER_HEATER:
      return "water_heater";
    // No platform drives these classes; listed so -Wswitch flags a new class that needs a decision.
    case DeviceCapabilityClass::UNKNOWN:
    case DeviceCapabilityClass::SENSOR:
    case DeviceCapabilityClass::BEACON:
      return nullptr;
  }
  return nullptr;
}

std::string format_device_type_for_yaml(DeviceType type) {
  const char *name = yaml_device_type_name(type);
  if (name != nullptr)
    return std::string("\"") + name + "\"";
  return format_device_type_hex(type);
}

// === Which options a kind is offered ===

bool optional_key_allowed(const OptionalKeyRow &row, DeviceFeatures features) {
  return (row.needs_any.empty() || features.intersects(row.needs_any)) && !features.intersects(row.forbids);
}

bool optional_key_offered(const OptionalKeyRow &row, DeviceFeatures features, bool low_power) {
  if (!optional_key_allowed(row, features) || row.offered_never)
    return false;
  if (row.offered_with_low_power_only && !low_power)
    return false;
  return row.offered_needs_any.empty() || features.intersects(row.offered_needs_any);
}

namespace {

/// Indent of the lines of an entry's keys under `- platform:`.
constexpr const char *KEY_INDENT = "    ";
/// Indent and comment sign of a line the user switches on by removing the sign.
constexpr const char *COMMENT_INDENT = "    # ";

/// Is `row` one of the keys of `platform` that a kind with `features` is offered?
bool offered_on(const OptionalKeyRow &row, std::string_view platform, DeviceFeatures features, bool low_power) {
  return row.platform == platform && optional_key_offered(row, features, low_power);
}

/// Hands one line out, with `prefix` in front of it.
void emit_line(const LineSink &sink, const char *prefix, const std::string &text) { sink(prefix + text); }

/// The lines that open an entry of `platform`: the platform, `platform: home_io_control`, the name and the address.
void emit_entry_head(const LineSink &sink, const std::string &platform_line, const std::string &device_id) {
  sink(platform_line);
  sink("  - platform: home_io_control");
  sink("    name: \"My Device\"");
  sink("    io_device_id: \"" + device_id + "\"");
}

/// The block of a device that withheld its type: the platform is left open and `io_device_type` is explained.
void emit_unknown_kind_lines(const DeviceYamlSource &source, const LineSink &sink) {
  emit_entry_head(sink, "  <cover|light|switch|lock>:", source.device_id);
  sink("    # io_device_type: left unset — this device didn't report its type during");
  sink("    #   discovery, so the controller learns it automatically from the next status");
  sink("    #   reply. Add it explicitly once you see it logged, to skip re-learning on");
  sink("    #   every future boot.");
}

/// The variants of a kind: the one with no `io_model` first, then each model. The wire carries no model, so the block
/// cannot tell which variant a device is.
struct KindVariants {
  std::vector<const char *> models;      ///< The `io_model` names; variant `i + 1` is `models[i]`.
  std::vector<DeviceFeatures> features;  ///< The capabilities of each variant, the model-less one first.

  KindVariants(DeviceType type, uint8_t subtype) : features{device_features(type, subtype, DeviceModel::NONE)} {
    for (const DeviceModel model : device_models_of(type, subtype)) {
      models.push_back(find_device_model_info(type, subtype, model)->name);
      features.push_back(device_features(type, subtype, model));
    }
  }

  /// The set of every variant, in the form option_variants() returns.
  [[nodiscard]] uint32_t all() const { return (1U << features.size()) - 1U; }

  /// The variants that are offered `row` as a comment, one bit each. Empty for a row the block holds as an active line.
  [[nodiscard]] uint32_t option_variants(const OptionalKeyRow &row, std::string_view platform, bool low_power) const {
    if (row.active && offered_on(row, platform, features.front(), low_power))
      return 0;
    uint32_t variants = 0;
    for (size_t variant = 0; variant < features.size(); variant++) {
      if (offered_on(row, platform, features[variant], low_power))
        variants |= 1U << variant;
    }
    return variants;
  }

  /// The heading of the options that only `variants` have: "Only with no io_model, io_model: a or io_model: b".
  [[nodiscard]] std::string heading(uint32_t variants) const {
    std::string text = "Only with ";
    bool first = true;
    for (size_t variant = 0; variant < features.size(); variant++) {
      if ((variants & (1U << variant)) == 0)
        continue;
      const bool last = (variants >> variant) == 1U;
      if (!first)
        text += last ? " or " : ", ";
      text += variant == 0 ? std::string("no io_model") : std::string("io_model: ") + models[variant - 1];
      first = false;
    }
    return text;
  }
};

/// The comment lines that follow the active lines of FULL: the models, the options every variant has, then one group
/// for each set of variants that share options the others lack. Each option is written once.
void emit_option_comments(const DeviceYamlSource &source, std::string_view platform, const LineSink &sink) {
  const KindVariants kind(source.type, source.subtype);
  if (!kind.models.empty()) {
    emit_line(sink, COMMENT_INDENT, "The hub cannot tell the model. Uncomment one of these if it is yours:");
    for (const char *model : kind.models)
      emit_line(sink, COMMENT_INDENT, std::string("io_model: ") + model);
  }

  std::vector<uint32_t> groups{kind.all()};  // in the order they are written
  for (const OptionalKeyRow &row : OPTIONAL_KEY_ROWS) {
    const uint32_t variants = kind.option_variants(row, platform, source.low_power);
    if (variants != 0 && std::find(groups.begin(), groups.end(), variants) == groups.end())
      groups.push_back(variants);
  }
  for (const uint32_t group : groups) {
    if (group != kind.all())
      emit_line(sink, COMMENT_INDENT, kind.heading(group));
    for (const OptionalKeyRow &row : OPTIONAL_KEY_ROWS) {
      if (kind.option_variants(row, platform, source.low_power) == group)
        emit_line(sink, COMMENT_INDENT, row.line);
    }
  }
}

}  // namespace

bool emit_device_yaml(const DeviceYamlSource &source, YamlDetail detail, const LineSink &sink) {
  // A device that self-reported POWER_SAVE_LOW_POWER needs `low_power: true` so directed commands wake it with the
  // long preamble: written in both shapes, since a low-power device that also withheld its type is exactly the case a
  // user most needs told.
  const std::string low_power_line = source.low_power ? "low_power: true" : "";
  const std::string system_key_line =
      source.system_key_hex.empty() ? "" : "system_key: \"" + source.system_key_hex + "\"";

  if (!source.metadata_complete) {
    emit_unknown_kind_lines(source, sink);
    if (!low_power_line.empty())
      emit_line(sink, KEY_INDENT, low_power_line);
    if (!system_key_line.empty())
      emit_line(sink, KEY_INDENT, system_key_line);
    return true;
  }

  const char *platform = device_platform_name(source.type, source.subtype);
  if (platform == nullptr)
    return false;

  emit_entry_head(sink, std::string("  ") + platform + ":", source.device_id);
  emit_line(sink, KEY_INDENT, "io_device_type: " + format_device_type_for_yaml(source.type));
  emit_line(sink, KEY_INDENT, "io_subtype: " + std::to_string(source.subtype));
  if (detail == YamlDetail::FULL && device_is_experimental(source.type, source.subtype)) {
    emit_line(sink, COMMENT_INDENT,
              "This kind is experimental, no capture or report has confirmed it on a real device yet.");
  }
  if (!low_power_line.empty())
    emit_line(sink, KEY_INDENT, low_power_line);

  // The active lines state what the hub knows about the device, so the owner sees them in the block to paste. They are
  // read for a device declared with no model, the way the hub learned the kind from the wire.
  const DeviceFeatures plain = device_features(source.type, source.subtype, DeviceModel::NONE);
  for (const OptionalKeyRow &row : OPTIONAL_KEY_ROWS) {
    if (row.active && offered_on(row, platform, plain, source.low_power))
      emit_line(sink, KEY_INDENT, row.line);
  }
  if (!system_key_line.empty())
    emit_line(sink, KEY_INDENT, system_key_line);

  if (detail == YamlDetail::FULL)
    emit_option_comments(source, platform, sink);
  return true;
}

std::string build_device_yaml_snippet(DeviceType type, uint8_t subtype, const std::string &device_id,
                                      bool metadata_complete, bool low_power, const std::string &system_key_hex) {
  std::string snippet;
  const DeviceYamlSource source{type, subtype, device_id, metadata_complete, low_power, system_key_hex};
  emit_device_yaml(source, YamlDetail::SHORT, [&snippet](const std::string &line) { snippet += line + "\n"; });
  return snippet;
}

}  // namespace home_io_control
}  // namespace esphome
