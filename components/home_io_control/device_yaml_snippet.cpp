/// @file device_yaml_snippet.cpp
/// @brief Platform names and the ready-to-paste YAML snippet for a device.
/// @ingroup hioc_devices

#include "device_yaml_snippet.h"

#include <algorithm>
#include <cinttypes>
#include <cstdio>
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

// NOLINTBEGIN(cppcoreguidelines-avoid-magic-numbers,readability-magic-numbers) -- the bit layout of UTF-8 and the
// ranges of Unicode, which a name would not make clearer.

/// Value of a UTF-8 lead byte's payload bits and the number of continuation bytes it announces, or false for a byte
/// that cannot lead a character.
bool utf8_lead(uint8_t byte, uint32_t &bits, uint8_t &continuation) {
  if (byte < 0x80) {
    bits = byte, continuation = 0;
  } else if ((byte & 0xE0) == 0xC0) {
    bits = byte & 0x1F, continuation = 1;
  } else if ((byte & 0xF0) == 0xE0) {
    bits = byte & 0x0F, continuation = 2;
  } else if ((byte & 0xF8) == 0xF0) {
    bits = byte & 0x07, continuation = 3;
  } else {
    return false;
  }
  return true;
}

/// Reads the character at `text[pos]`: its code point, or U+FFFD for a byte sequence that is not valid UTF-8 (a
/// continuation byte without a lead, a cut sequence, an overlong form, a surrogate or a value above U+10FFFF). Advances
/// `pos` past what it consumed.
uint32_t next_code_point(const std::string &text, size_t &pos) {
  constexpr uint32_t replacement = 0xFFFD;
  constexpr uint32_t min_by_length[] = {0, 0x80, 0x800, 0x10000};
  uint32_t code = 0;
  uint8_t continuation = 0;
  if (!utf8_lead(static_cast<uint8_t>(text[pos]), code, continuation)) {
    pos++;
    return replacement;
  }
  pos++;
  for (uint8_t i = 0; i < continuation; i++, pos++) {
    if (pos >= text.size() || (static_cast<uint8_t>(text[pos]) & 0xC0) != 0x80)
      return replacement;
    code = (code << 6) | (static_cast<uint8_t>(text[pos]) & 0x3F);
  }
  const bool valid = code >= min_by_length[continuation] && code <= 0x10FFFF && (code < 0xD800 || code > 0xDFFF);
  return valid ? code : replacement;
}

/// `code` as the escape the YAML double-quoted style reads back: \xNN, \uNNNN or \UNNNNNNNN.
std::string yaml_escape(uint32_t code) {
  char buffer[sizeof("\\UXXXXXXXX")];
  if (code <= 0xFF) {
    snprintf(buffer, sizeof(buffer), "\\x%02" PRIX32, code);
  } else if (code <= 0xFFFF) {
    snprintf(buffer, sizeof(buffer), "\\u%04" PRIX32, code);
  } else {
    snprintf(buffer, sizeof(buffer), "\\U%08" PRIX32, code);
  }
  return buffer;
}

// NOLINTEND(cppcoreguidelines-avoid-magic-numbers,readability-magic-numbers)

/// Hands one line out, with `prefix` in front of it.
void emit_line(const LineSink &sink, const char *prefix, const std::string &text) { sink(prefix + text); }

/// The lines that open an entry of `platform`: the platform, `platform: home_io_control`, the name ("My Device" when
/// the device gave none) and the address.
void emit_entry_head(const LineSink &sink, const std::string &platform_line, const std::string &name,
                     const std::string &device_id) {
  sink(platform_line);
  sink("  - platform: home_io_control");
  // A name of nothing but spaces and dollar signs is no name: it shows as an empty entity name.
  const bool blank = name.find_first_not_of(" $\t\r\n") == std::string::npos;
  sink("    name: " + (blank ? std::string("\"My Device\"") : yaml_double_quoted(name)));
  sink("    io_device_id: \"" + device_id + "\"");
}

/// The block of a device that withheld its type: the platform is left open and `io_device_type` is explained.
void emit_unknown_kind_lines(const DeviceYamlSource &source, const LineSink &sink) {
  emit_entry_head(sink, "  <cover|light|switch|lock>:", source.name, source.device_id);
  sink("    # io_device_type: left unset — this device didn't report its type during");
  sink("    #   discovery, so the controller learns it automatically from the next status");
  sink("    #   reply. Add it explicitly once you see it logged, to skip re-learning on");
  sink("    #   every future boot.");
}

/// Capabilities that only decide what the block of a recognised model offers: no key needs them, so declaring the model
/// unlocks nothing.
constexpr DeviceFeatures SUGGESTION_ONLY_FEATURES = device_feature::SUN_AND_BATTERY_LEVEL;

/// The variants of a kind: the one with no `io_model` first, then each model the owner has to choose. A recognised
/// device (the plain product included) has the variant of its model alone; without a recognition the block cannot tell
/// which variant a device is. A model that differs only by SUGGESTION_ONLY_FEATURES is no choice to make, so an
/// unrecognised device is not offered it.
struct KindVariants {
  std::vector<const char *> models;      ///< The `io_model` names; variant `i + 1` is `models[i]`.
  std::vector<DeviceFeatures> features;  ///< The capabilities of each variant, the model-less one first.

  KindVariants(DeviceType type, uint8_t subtype, RecognisedModel recognised)
      : features{device_features(type, subtype, recognised.value_or(DeviceModel::NONE))} {
    if (recognised.has_value())
      return;
    const DeviceFeatures plain = features.front();
    for (const DeviceModel model : device_models_of(type, subtype)) {
      const DeviceFeatures of_model = device_features(type, subtype, model);
      if (of_model.without(SUGGESTION_ONLY_FEATURES) == plain)
        continue;
      models.push_back(find_device_model_info(type, subtype, model)->name);
      features.push_back(of_model);
    }
  }

  /// The set of every variant, in the form option_variants() returns.
  [[nodiscard]] uint32_t all() const { return (1U << features.size()) - 1U; }

  /// The variants that are offered `row` as a comment, one bit each. Empty for a row the block holds as an active line.
  /// A key of a zone is written inside `zones:` (emit_zone_comments()), not here.
  [[nodiscard]] uint32_t option_variants(const OptionalKeyRow &row, std::string_view platform, bool low_power) const {
    if (row.zoned)
      return 0;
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

/// The line of a zone's option. Zone 1's is the row's own; a further zone's entity is named after its zone, "Zone 2
/// heating target" for "Heating target" and "Zone 2 temperature" for "Zone temperature".
std::string zone_option_line(const OptionalKeyRow &row, uint8_t zone) {
  std::string line = row.line;
  if (zone == 1)
    return line;
  static constexpr std::string_view NAME_START = "name: \"";
  static constexpr std::string_view ZONE_WORD = "Zone ";
  const size_t found = line.find(NAME_START);
  if (found == std::string::npos)
    return line;
  const size_t name = found + NAME_START.size();
  if (line.compare(name, ZONE_WORD.size(), ZONE_WORD) == 0) {
    line.erase(name, ZONE_WORD.size());
  } else if (line[name] >= 'A' && line[name] <= 'Z') {
    line[name] = static_cast<char>(line[name] - 'A' + 'a');
  }
  return line.insert(name, std::string(ZONE_WORD) + std::to_string(zone) + " ");
}

/// The `zones:` list of a kind with zones, as comments: each zone with the options known for it. Removing the comment
/// sign leaves valid YAML. A kind with zones has no io_model variant, so no heading applies.
void emit_zone_comments(const DeviceYamlSource &source, DeviceModel model, std::string_view platform,
                        const LineSink &sink) {
  const uint8_t max_zone = device_max_zone(source.type, source.subtype, model);
  const DeviceFeatures features = device_features(source.type, source.subtype, model);
  bool list_opened = false;
  for (uint8_t zone = 1; zone <= max_zone; zone++) {
    bool zone_opened = false;
    for (const OptionalKeyRow &row : OPTIONAL_KEY_ROWS) {
      if (!row.zoned || (zone > 1 && !row.further_zones) || !offered_on(row, platform, features, source.low_power))
        continue;
      if (!list_opened)
        emit_line(sink, COMMENT_INDENT, "zones:");
      if (!zone_opened)
        emit_line(sink, COMMENT_INDENT, "  - zone: " + std::to_string(zone));
      list_opened = zone_opened = true;
      emit_line(sink, COMMENT_INDENT, "    " + zone_option_line(row, zone));
    }
  }
}

/// The comment lines that follow the active lines of FULL: the models, the options every variant has, then one group
/// for each set of variants that share options the others lack. Each option is written once.
void emit_option_comments(const DeviceYamlSource &source, RecognisedModel recognised, std::string_view platform,
                          const LineSink &sink) {
  const KindVariants kind(source.type, source.subtype, recognised);
  if (recognised == DeviceModel::NONE && device_offers_models(source.type, source.subtype)) {
    emit_line(sink, COMMENT_INDENT, "The hub recognised this product. It takes no io_model.");
  } else if (!kind.models.empty()) {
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
  emit_zone_comments(source, recognised.value_or(DeviceModel::NONE), platform, sink);
}

}  // namespace

std::string yaml_double_quoted(const std::string &text) {
  std::string quoted = "\"";
  for (size_t pos = 0; pos < text.size();) {
    const uint32_t code = next_code_point(text, pos);
    // NOLINTNEXTLINE(cppcoreguidelines-avoid-magic-numbers,readability-magic-numbers) -- printable ASCII is 0x20..0x7E
    const bool printable = code >= 0x20 && code < 0x7F;
    // ESPHome has no escape for these: it evaluates `$name`, `${...}` and `<% ... %>` anywhere in the loaded YAML, so a
    // name from a device carries no `$`, and no `%` that would open a template block.
    if (code == '$' || (code == '%' && quoted.back() == '<'))
      continue;
    if (code == '"' || code == '\\') {
      quoted += std::string("\\") + static_cast<char>(code);
    } else if (printable) {
      quoted += static_cast<char>(code);
    } else {
      quoted += yaml_escape(code);
    }
  }
  return quoted + "\"";
}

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

  emit_entry_head(sink, std::string("  ") + platform + ":", source.name, source.device_id);
  emit_line(sink, KEY_INDENT, "io_device_type: " + format_device_type_for_yaml(source.type));
  emit_line(sink, KEY_INDENT, "io_subtype: " + std::to_string(source.subtype));
  const RecognisedModel recognised = recognition_offered_by_kind(source.type, source.subtype, source.model);
  const DeviceModel model = recognised.value_or(DeviceModel::NONE);
  if (model != DeviceModel::NONE) {
    emit_line(sink, KEY_INDENT,
              std::string("io_model: ") + find_device_model_info(source.type, source.subtype, model)->name);
  }
  if (detail == YamlDetail::FULL && device_is_experimental(source.type, source.subtype)) {
    emit_line(sink, COMMENT_INDENT,
              "This kind is experimental, no capture or report has confirmed it on a real device yet.");
  }
  if (!low_power_line.empty())
    emit_line(sink, KEY_INDENT, low_power_line);

  // The active lines state what the hub knows about the device, so the owner sees them in the block to paste. They are
  // read for the recognised model, or for a device declared with no model, the way the hub learned the kind from the
  // wire.
  const DeviceFeatures plain = device_features(source.type, source.subtype, model);
  for (const OptionalKeyRow &row : OPTIONAL_KEY_ROWS) {
    if (row.active && offered_on(row, platform, plain, source.low_power))
      emit_line(sink, KEY_INDENT, row.line);
  }
  if (!system_key_line.empty())
    emit_line(sink, KEY_INDENT, system_key_line);

  if (detail == YamlDetail::FULL)
    emit_option_comments(source, recognised, platform, sink);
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
