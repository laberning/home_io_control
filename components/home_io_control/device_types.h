#pragma once

/// @file device_types.h
/// @brief The IO node-type and subtype table: names, entity class, platform and behaviour flags.
/// @ingroup hioc_devices
///
/// One row per (node type, subtype) the project knows by name. Every per-type fact that is not a
/// bare number — the lowercase identifier, the YAML selectability, the capability class, whether a
/// platform can drive the device yet, and the capabilities — is read from that table, so there is
/// exactly one place to add a type or a subtype. A lookup falls back from (type, subtype) to
/// (type, 0) to "not in the table".
///
/// Subtype names agree across manufacturers, so rows are keyed on (type, subtype). A row names a wire
/// type, not a product: products that share a (type, subtype) are told apart by data the wire does not
/// carry, which is why the names stay generic. Where two such products need different handling, the
/// (type, subtype) row has model rows below it (DeviceModel, YAML `io_model:`): a model row states its
/// own whole capability set, exactly like a subtype row, and keeps the class and platform of the row
/// above it. A model is declared, never learned, so a lookup takes it as an explicit argument and
/// DeviceModel::NONE is the (type, subtype) row itself (ADR 0067).

#include "proto_constants.h"
#include "device_features.h"
#include "proto_device_kinds.h"
#include "proto_main_parameters.h"

#include <cstdint>
#include <string>
#include <vector>

namespace esphome {
namespace home_io_control {

/// @brief Subtype value that marks a device taking the main parameter only, on any node type.
/// The subtype is defined that way in the public VELUX KLF 200 API specification (Appendix 2).
static constexpr uint8_t SUBTYPE_MAIN_PARAMETER_ONLY = 58;

/// @brief Subtype of the electrical heater (node type 52) with an adjustable setpoint, the one driven
/// over the private register protocol (device_heating.h).
static constexpr uint8_t SUBTYPE_HEATER_WITH_SETPOINT = 1;

/// @brief Bit flags carried by a DeviceTypeInfo row: identity facts. Capabilities are DeviceFeatures.
namespace device_type_flags {
/// Type rows only: the type's identifier is accepted by the YAML `io_device_type` key
/// (device_tables.py `DEVICE_TYPE_OPTIONS` lists exactly these).
static constexpr uint8_t YAML_SELECTABLE = 1U << 0U;
/// An ESPHome platform can drive this (type, subtype): the platform of the row's capability class, or the `sensor:`
/// platform for a kind that only has readings (device_platform_name()). Rows without it are reported as "not
/// supported yet" and get no ready-to-paste YAML.
static constexpr uint8_t HAS_PLATFORM = 1U << 1U;
/// Subtype rows only: `name` already is the complete description ("window lock") and is printed
/// alone, instead of being appended to the type's name ("roller shutter, with projection").
static constexpr uint8_t STANDALONE_NAME = 1U << 2U;
/// Subtype rows only: no capture or report has confirmed this kind on a real device, so what the
/// row says is inferred. Discovery and pairing log it as experimental, the codegen warns when a
/// config declares it (device_tables.py `EXPERIMENTAL_KINDS` is Python's copy of this flag), and
/// the node-type table in the published docs marks it. A type row (subtype 0) is never experimental.
static constexpr uint8_t EXPERIMENTAL = 1U << 3U;
/// Type rows only: a device that answers discovery as this type hands out its own system key and
/// refuses a pushed one, so key transfer pulls (device_hands_out_key()). Every subtype of the type
/// shares it.
static constexpr uint8_t HANDS_OUT_KEY = 1U << 4U;
}  // namespace device_type_flags

/// @brief One row of the node-type / subtype table.
// The rows are positional, so max_zone stays last: only the rows of a kind with zones write it. The padding this
// leaves costs a few bytes of flash for each row.
// NOLINTNEXTLINE(clang-analyzer-optin.performance.Padding)
struct DeviceTypeInfo {
  DeviceType type;                   ///< Node type.
  uint8_t subtype;                   ///< Subtype; 0 is the type's own row.
  DeviceModel model;                 ///< NONE for a type or subtype row; the model of a model row.
  const char *name;                  ///< Type row: lowercase identifier ("roller_shutter"). Subtype row:
                                     ///< a description that follows the type name ("with projection").
                                     ///< Model row: its YAML `io_model:` spelling ("towel_dryer").
  DeviceCapabilityClass capability;  ///< Entity family the device maps to.
  uint8_t flags;                     ///< device_type_flags bits.
  DeviceFeatures features;           ///< device_feature set: the row's whole set, never merged with the type row's.
  /// Highest zone a unit of this kind has, as read on hardware; 0 for a kind without zones (ADR 0176).
  uint8_t max_zone{0};
};

/// @brief Look up the table row for a (type, subtype, model).
/// @param type Node type.
/// @param subtype Subtype; a subtype with no row of its own falls back to the type's row (subtype 0).
/// @param model Declared model; a model the (type, subtype) has no row for falls back to the
///        (type, subtype) row. DeviceModel::NONE for a device declared without one.
/// @return The matching row, or nullptr when the type is not in the table.
const DeviceTypeInfo *find_device_type_info(DeviceType type, uint8_t subtype, DeviceModel model);

/// @brief Look up the table row with exactly this (type, subtype), without falling back.
/// @param type Node type.
/// @param subtype Subtype.
/// @return The (type, subtype) row itself (never a model row), or nullptr when there is none.
const DeviceTypeInfo *find_exact_device_type_info(DeviceType type, uint8_t subtype);

/// @brief Look up the model row with exactly this (type, subtype, model), without falling back.
/// @param type Node type.
/// @param subtype Subtype.
/// @param model Model; DeviceModel::NONE has no model row.
/// @return The model row, or nullptr when the (type, subtype) does not offer this model.
const DeviceTypeInfo *find_device_model_info(DeviceType type, uint8_t subtype, DeviceModel model);

/// @brief How many zones a kind may have (DeviceTypeInfo::max_zone of the row find_device_type_info() gives).
/// @param type Node type.
/// @param subtype Subtype.
/// @param model Declared or recognised model.
/// @return The highest zone, or 0 for a kind without zones and for a type the table does not have.
uint8_t device_max_zone(DeviceType type, uint8_t subtype, DeviceModel model);

/// @brief Does this exact (type, subtype) have model rows below it?
/// @details True where products that share the wire type need telling apart; the hub then checks a
///          device's declared model against what the device answers (a WARN-only hint).
/// @param type Node type.
/// @param subtype Subtype.
/// @return true when at least one model row names this (type, subtype).
bool device_offers_models(DeviceType type, uint8_t subtype);

/// @brief The models below an exact (type, subtype), in table order.
/// @param type Node type.
/// @param subtype Subtype.
/// @return The DeviceModel of every model row of this (type, subtype); empty when it has none.
std::vector<DeviceModel> device_models_of(DeviceType type, uint8_t subtype);

/// @brief Can an ESPHome platform drive this (type, subtype) today?
/// @param type Node type.
/// @param subtype Subtype.
/// @return true when the resolved row carries device_type_flags::HAS_PLATFORM.
bool device_has_platform(DeviceType type, uint8_t subtype);

/// @brief Is this (type, subtype) a kind no capture or report has confirmed on a real device?
/// @param type Node type.
/// @param subtype Subtype.
/// @return true when the exact row carries device_type_flags::EXPERIMENTAL; a subtype with no row of
///         its own is not experimental, because it behaves like its (confirmed) type.
bool device_is_experimental(DeviceType type, uint8_t subtype);

/// @brief Does a device that answers discovery as this node type hand out its own key?
/// @details Reads the type's own row (subtype 0), so every subtype of the type answers alike. Pairing
///          then pulls the key instead of pushing one.
/// @param type Node type the device answered discovery with.
/// @return true when the type row carries device_type_flags::HANDS_OUT_KEY.
bool device_hands_out_key(DeviceType type);

/// @brief Capability class of a (type, subtype), the entity family of the resolved row.
/// @details A subtype row can differ from its type's row (for example a heater with an adjustable
///          setpoint), so every read passes the subtype.
/// @param type Node type.
/// @param subtype Subtype.
/// @return The resolved row's class, or DeviceCapabilityClass::UNKNOWN when the type is not in the table.
DeviceCapabilityClass device_capability_class(DeviceType type, uint8_t subtype);

/// @brief Capabilities of a (type, subtype, model).
/// @details The model row; else the exact (type, subtype) row; else, for subtype
///          SUBTYPE_MAIN_PARAMETER_ONLY, main_parameter_only_variant() of the type's row (of no features
///          when the type has no row); else the type's own row; else no features. Callers resolve a
///          device's capabilities once, onto the device record, and read them from there; this lookup serves
///          the resolver and checks that run before a device exists.
/// @param type Node type.
/// @param subtype Subtype.
/// @param model Declared model (IoDevice::model); DeviceModel::NONE where no model is declared, such
///        as discovery and the ready-to-paste YAML, which only know the wire type.
/// @return The feature set.
DeviceFeatures device_features(DeviceType type, uint8_t subtype, DeviceModel model);

/// @brief Features of a device kind that has no table row, or that is not declared at all.
/// @details An undeclared device keeps the permissive behaviour its entity gives it until the type is
///          learned and a row takes over: a cover accepts a slider, favourite and vent and may take the
///          speed block of the 8-byte position frame; a light, switch or lock has no capability and
///          sends the 6-byte frame; an exterior-heating fan takes levels in that frame. No class has tilt.
/// @param entity_class Capability class of the entity that registered the device.
/// @return The feature set, or no features for a class with no EXECUTE position path.
DeviceFeatures undeclared_kind_features(DeviceCapabilityClass entity_class);

/// @brief Human-readable description of a (type, subtype) for logs and reports.
/// @param type Node type.
/// @param subtype Subtype.
/// @return "<type name>, <subtype name>" (for example "electrical heater, with adjustable setpoint"),
///         "<type name>, subtype N" when the subtype has no name, the bare type name for subtype 0,
///         and "unknown type 0xNN" when the type is not in the table.
std::string format_device_kind(DeviceType type, uint8_t subtype);

/// @brief Wire values of a (type, subtype), for logs that must stay readable without the table.
/// @param type Node type.
/// @param subtype Subtype.
/// @return "0xTT/S", for example "0x34/1".
std::string format_device_ids(DeviceType type, uint8_t subtype);

/// @brief The features of a subtype-58 variant of a kind.
/// @details VELUX KLF 200 API specification Appendix 2 defines subtype 58 as "main parameter only" for
///          a few node types; this component applies the same rule to every type and, from issue #163,
///          also reads it as "no intermediate values". The variant clears LEVELS, TILT, ONEWAY_TILT and
///          EXTENDED_POSITION_FRAME (each needs a functional parameter or an intermediate value) and sets
///          MAIN_PARAMETER_ONLY. Named positions are main-parameter values of the family's actuator
///          profile (KLF 200 section 14.2) and are kept. Used by the 58 rows and by the lookup fallback.
/// @param type_features The features of the kind the variant derives from.
/// @return The variant's features.
constexpr DeviceFeatures main_parameter_only_variant(DeviceFeatures type_features) {
  using namespace device_feature;
  return type_features.without(LEVELS | TILT | ONEWAY_TILT | EXTENDED_POSITION_FRAME) | MAIN_PARAMETER_ONLY;
}

// === Named positions ===

/// @brief One named position: its capability and the command that sends it.
/// @details Named positions are main-parameter values defined per actuator profile (VELUX KLF 200 API
///          specification, section 14.2). NAMED_POSITIONS is the only place a command and its capability are
///          paired; the value check, the command names and the Python mirror all derive from it. The value itself
///          is command_main_parameter()'s (proto_main_parameters.h), which the frame builders read without the
///          capability; named_position_main_parameter() returns it for a row.
struct NamedPosition {
  DeviceFeatures feature;  ///< The capability a device needs to accept it.
  CoverCommand command;    ///< The command that sends it.
  const char *name;        ///< cover_command_name() of the command ("FAVORITE", "VENT", "PEDESTRIAN", "PARTIAL").
};

/// @brief The named positions.
/// @details PARTIAL (0xD809) runs a garage opener's stored partial position (issue #163). PEDESTRIAN
///          is experimental: its value rests on no public source. A motor without the position
///          refuses either (PARAMETER_UNKNOWN) and nothing moves.
///          \todo Confirm 0xD807 on a real gate opener.
///          Adding one is a capability (with its evidence), a row here, a CoverCommand value, the rows that
///          have it in the type table, and a companion button in the Python codegen.
inline constexpr NamedPosition NAMED_POSITIONS[] = {
    {device_feature::FAVORITE, CoverCommand::FAVORITE, "FAVORITE"},
    {device_feature::VENT, CoverCommand::VENT, "VENT"},
    {device_feature::PEDESTRIAN, CoverCommand::PEDESTRIAN, "PEDESTRIAN"},
    {device_feature::PARTIAL, CoverCommand::PARTIAL, "PARTIAL"},
};

/// @brief The main-parameter value a named position sends as the EXECUTE main parameter.
/// @param named A NAMED_POSITIONS row.
/// @return The value command_main_parameter() gives the row's command; every row's command has one.
constexpr uint16_t named_position_main_parameter(const NamedPosition &named) {
  uint16_t main_parameter = MAIN_PARAMETER_INVALID;
  command_main_parameter(named.command, main_parameter);
  return main_parameter;
}

/// @brief The named position a command sends.
/// @param command Cover command.
/// @return The NAMED_POSITIONS entry, or nullptr for a command that is not a named position.
inline const NamedPosition *find_named_position(CoverCommand command) {
  for (const NamedPosition &named : NAMED_POSITIONS) {
    if (named.command == command)
      return &named;
  }
  return nullptr;
}

/// @brief True when a device with these features accepts this main-parameter value in an EXECUTE.
/// @details Open (0x0000), closed (0xC800) and stop (0xD200) always; 0x0001-0xC7FF only with LEVELS;
///          a named position only with its capability; anything else never.
/// @param features The device's resolved features.
/// @param main_parameter The main parameter an EXECUTE would carry.
constexpr bool device_accepts_main_parameter(DeviceFeatures features, uint16_t main_parameter) {
  if (main_parameter == MAIN_PARAMETER_OPEN || main_parameter == MAIN_PARAMETER_CLOSED ||
      main_parameter == MAIN_PARAMETER_STOP)
    return true;
  if (main_parameter < MAIN_PARAMETER_CLOSED)
    return has_feature(features, device_feature::LEVELS);
  for (const NamedPosition &named : NAMED_POSITIONS) {
    if (named_position_main_parameter(named) == main_parameter)
      return has_feature(features, named.feature);
  }
  return false;
}

}  // namespace home_io_control
}  // namespace esphome
