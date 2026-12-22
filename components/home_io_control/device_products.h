#pragma once

/// @file device_products.h
/// @brief The product table: which model a device is, from what it answers (ADR 0167).
/// @ingroup hioc_devices
///
/// Devices that share a (type, subtype) are told apart by what they answer when asked: a product number, a model name
/// or whether a register holds a value. A row of the table names the evidence, the pattern it must show and the model
/// it leads to. A row leads to a model and to nothing else; the capabilities of a model come from the type table. The
/// table only suggests: the YAML declares the model, and no entity, capability or frame follows from a row.

#include "device_heating.h"
#include "proto_device_kinds.h"

#include <cstdint>
#include <optional>
#include <span>
#include <string_view>

namespace esphome {
namespace home_io_control {

/// @brief What a row of the product table is matched against.
enum class ProductEvidence : uint8_t {
  PRODUCT_NUMBER,    ///< The product number of the answer to CMD_GET_INFO1 (decode_get_info1_product_number()).
  MODEL_NAME,        ///< The model name register of a heater (HEATING_REGISTER_MODEL_NAME).
  REGISTER_PRESENT,  ///< A register that the device answers with a value (`reg`); other devices of the kind do not.
};

/// @brief One row of the product table.
struct ProductRow {
  DeviceType type;  ///< Node type of the devices the row is for.
  uint8_t subtype;  ///< Subtype of the devices the row is for.
  ProductEvidence evidence;
  std::string_view pattern;  ///< The text a PRODUCT_NUMBER or MODEL_NAME row matches; empty for REGISTER_PRESENT.
  uint8_t match_length{0};   ///< How many leading characters of `pattern` decide; 0 means the whole pattern, which
                             ///< then has to equal the text.
  DeviceRegister reg{DeviceRegister::MAX_SETPOINT};  ///< The register of a REGISTER_PRESENT row; unused otherwise.
  DeviceModel model;   ///< The model the row leads to; DeviceModel::NONE when the row says the device is the plain
                       ///< (type, subtype) product, which a number of its own can say while the siblings have models.
  const char *source;  ///< The corpus capture or public report the row rests on. A row without one is a bug.
  uint8_t heating_slots_total_min_h{0};  ///< The least total of a water heater's two heating slots, in hours, that this
                                         ///< product takes; 0 leaves the general limit (heating_slot_limits()). The
                                         ///< hub applies it once the device has answered this row's number.
};

/// @brief What the hub recognised a device as: the one vocabulary of the identity step, the YAML block and the
///        declared-model check.
/// @details std::nullopt: nothing recognised (no row matched, the device was not asked or did not answer). A value:
///          the device is a recognised product, and DeviceModel::NONE says it is the plain (type, subtype) product
///          that takes no `io_model:`, which a product among models can be. A recognised product is not a device that
///          was not asked: its block lists no models.
using RecognisedModel = std::optional<DeviceModel>;

/// @brief What a block may say of a recognition: nothing for a model the (type, subtype) does not offer.
/// @param type Node type of the device.
/// @param subtype Subtype of the device.
/// @param recognised What the hub recognised.
/// @return `recognised`, or std::nullopt when it names a model of another kind (a stale recognition never writes a
///         line that validation refuses); the plain product (NONE) belongs to every kind.
RecognisedModel recognition_offered_by_kind(DeviceType type, uint8_t subtype, RecognisedModel recognised);

/// @brief The rows of the product table.
/// @return Every row, in no particular order.
std::span<const ProductRow> product_rows();

/// @brief The row a text answer matches.
/// @param rows The table to read (product_rows() outside tests).
/// @param type Node type of the device.
/// @param subtype Subtype of the device.
/// @param evidence PRODUCT_NUMBER or MODEL_NAME.
/// @param text What the device answered; may be empty.
/// @return The first row of this (type, subtype) and evidence that `text` matches; nullptr when none does and for
///         empty text. A match needs at least the row's decisive characters in `text`.
const ProductRow *find_product_row(std::span<const ProductRow> rows, DeviceType type, uint8_t subtype,
                                   ProductEvidence evidence, std::string_view text);

/// @brief The model a text answer leads to.
/// @param rows The table to read (product_rows() outside tests).
/// @param type Node type of the device.
/// @param subtype Subtype of the device.
/// @param evidence PRODUCT_NUMBER or MODEL_NAME.
/// @param text What the device answered; may be empty.
/// @return The recognition of the first row of this (type, subtype) and evidence that `text` matches (NONE when
///         that row leads to the plain product); not recognised when no row matches and for empty text. A match needs
///         at least the row's decisive characters in `text`.
RecognisedModel find_product_model(std::span<const ProductRow> rows, DeviceType type, uint8_t subtype,
                                   ProductEvidence evidence, std::string_view text);

/// @brief The model a device is when it answers the register `reg` with a value.
/// @param type Node type of the device.
/// @param subtype Subtype of the device.
/// @param reg The register.
/// @return The model of the REGISTER_PRESENT row of this (type, subtype) and register, or DeviceModel::NONE.
DeviceModel find_product_model_by_register(DeviceType type, uint8_t subtype, DeviceRegister reg);

/// @brief The register whose value tells a device of this kind from its siblings.
/// @param type Node type of the device.
/// @param subtype Subtype of the device.
/// @return The REGISTER_PRESENT row of this (type, subtype), or nullptr when the kind has none.
const ProductRow *find_register_product_row(DeviceType type, uint8_t subtype);

/// @brief Does the table hold a PRODUCT_NUMBER row for this kind?
/// @details The identity step of a pairing or a scan asks every kind with a row or models (product_number_asked()); the
///          check after boot asks fewer kinds (boot_check_asks_product_number()).
/// @param type Node type of the device.
/// @param subtype Subtype of the device.
/// @return true when a product number can lead a device of this kind to a model.
bool has_product_number_row(DeviceType type, uint8_t subtype);

/// @brief Does the check after boot ask a declared device of this kind for its product number?
/// @details The kinds with a PRODUCT_NUMBER row, except a kind that has its own check in the heater poll (one with a
///          REGISTER_PRESENT row, HeaterController::check_heater_model()): its number row serves pairing and scans, and
///          the boot check sends it no extra frame.
/// @param type Node type of the device.
/// @param subtype Subtype of the device.
/// @return true when the boot check asks.
bool boot_check_asks_product_number(DeviceType type, uint8_t subtype);

/// @brief Is a device of this kind asked for its product number?
/// @details The kinds that have models (a number may tell them apart) and the kinds with a PRODUCT_NUMBER row: asking
///          another kind would cost tries and answer nothing.
/// @param type Node type of the device.
/// @param subtype Subtype of the device.
/// @return true when the identity step asks.
bool product_number_asked(DeviceType type, uint8_t subtype);

}  // namespace home_io_control
}  // namespace esphome
