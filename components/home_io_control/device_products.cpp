/// @file device_products.cpp
/// @brief The product table and its lookups.
/// @ingroup hioc_devices

#include "device_products.h"

#include "device_types.h"

#include <algorithm>
#include <array>

namespace esphome {
namespace home_io_control {

namespace {

/// The rows. A product gets a row only where a capture or a public report shows what it answers.
constexpr std::array<ProductRow, 5> PRODUCT_ROWS{{
    // One capture shows one whole number, `5163341E02`; the row matches its first seven characters. The length of the
    // match is unconfirmed, and a wrong match costs one wrong comment line in a suggested YAML, because the YAML
    // decides.
    {.type = DeviceType::VERTICAL_EXTERIOR_AWNING,
     .subtype = 0,
     .evidence = ProductEvidence::PRODUCT_NUMBER,
     .pattern = "5163341E02",
     .match_length = 7,
     .model = DeviceModel::RS100_SOLAR,
     .source = "corpus somfy_rs100_probe_get_info1_sx1262"},
    // An Atlantic Adelis towel dryer answers its mode register with a value; the AGILIA radiator of the same type has
    // not been read there (ADR 0067).
    {.type = DeviceType::ELECTRICAL_HEATER,
     .subtype = 1,
     .evidence = ProductEvidence::REGISTER_PRESENT,
     .pattern = {},
     .reg = DeviceRegister::TOWEL_MODE,
     .model = DeviceModel::TOWEL_DRYER,
     .source = "corpus atlantic_adelis_probe_mode_reads"},
    // A Thermor Riviera 2 towel dryer answers this number (issue #334). The kind has no other number row, so the row
    // serves pairing and scan; the boot check leaves the kind to its register evidence
    // (boot_check_asks_product_number()).
    {.type = DeviceType::ELECTRICAL_HEATER,
     .subtype = 1,
     .evidence = ProductEvidence::PRODUCT_NUMBER,
     .pattern = "E725008",
     .model = DeviceModel::TOWEL_DRYER,
     .source = "issue #334"},
    // The two Atlantic Calypso V2 heat-pump water heaters of one report share the 51/0 and tell themselves apart by
    // their reference. The whole number matches: other tank sizes of the Split may carry other references, and those
    // stay unknown until someone reports them. The wall-mounted one leads to the plain row, so a Calypso is
    // recognised as such and a Split declared on its number is told so.
    {.type = DeviceType::DOMESTIC_HOT_WATER,
     .subtype = 0,
     .evidence = ProductEvidence::PRODUCT_NUMBER,
     .pattern = "E722803",
     .model = DeviceModel::NONE,
     .source = "issue #313, issue #309",
     // The heater refuses a write of fewer than 12 hours in total and its display asks for 12 (issues #309 and #313).
     .heating_slots_total_min_h = 12},
    {.type = DeviceType::DOMESTIC_HOT_WATER,
     .subtype = 0,
     .evidence = ProductEvidence::PRODUCT_NUMBER,
     .pattern = "F722801",
     .model = DeviceModel::CALYPSO_SPLIT,
     .source = "issue #313"},
}};

}  // namespace

std::span<const ProductRow> product_rows() { return PRODUCT_ROWS; }

RecognisedModel recognition_offered_by_kind(DeviceType type, uint8_t subtype, RecognisedModel recognised) {
  if (recognised.has_value() && *recognised != DeviceModel::NONE &&
      find_device_model_info(type, subtype, *recognised) == nullptr)
    return std::nullopt;
  return recognised;
}

const ProductRow *find_product_row(std::span<const ProductRow> rows, DeviceType type, uint8_t subtype,
                                   ProductEvidence evidence, std::string_view text) {
  if (text.empty())
    return nullptr;
  for (const ProductRow &row : rows) {
    if (row.type != type || row.subtype != subtype || row.evidence != evidence)
      continue;
    const bool whole = row.match_length == 0;
    const std::string_view decisive = whole ? row.pattern : row.pattern.substr(0, row.match_length);
    const bool matches = whole ? text == decisive : text.starts_with(decisive);
    if (matches)
      return &row;
  }
  return nullptr;
}

RecognisedModel find_product_model(std::span<const ProductRow> rows, DeviceType type, uint8_t subtype,
                                   ProductEvidence evidence, std::string_view text) {
  const ProductRow *row = find_product_row(rows, type, subtype, evidence, text);
  return row != nullptr ? RecognisedModel(row->model) : std::nullopt;
}

DeviceModel find_product_model_by_register(DeviceType type, uint8_t subtype, DeviceRegister reg) {
  for (const ProductRow &row : PRODUCT_ROWS) {
    if (row.type == type && row.subtype == subtype && row.evidence == ProductEvidence::REGISTER_PRESENT &&
        row.reg == reg)
      return row.model;
  }
  return DeviceModel::NONE;
}

const ProductRow *find_register_product_row(DeviceType type, uint8_t subtype) {
  for (const ProductRow &row : PRODUCT_ROWS) {
    if (row.type == type && row.subtype == subtype && row.evidence == ProductEvidence::REGISTER_PRESENT)
      return &row;
  }
  return nullptr;
}

bool has_product_number_row(DeviceType type, uint8_t subtype) {
  return std::ranges::any_of(PRODUCT_ROWS, [&](const ProductRow &row) {
    return row.type == type && row.subtype == subtype && row.evidence == ProductEvidence::PRODUCT_NUMBER;
  });
}

bool boot_check_asks_product_number(DeviceType type, uint8_t subtype) {
  return has_product_number_row(type, subtype) && find_register_product_row(type, subtype) == nullptr;
}

bool product_number_asked(DeviceType type, uint8_t subtype) {
  return device_offers_models(type, subtype) || has_product_number_row(type, subtype);
}

}  // namespace home_io_control
}  // namespace esphome
