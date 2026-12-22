#pragma once

/// @file identity_step.h
/// @brief The identity step: ask a device which product it is and what it is called (ADR 0167).
/// @ingroup hioc_hub
///
/// Pairing and a scan print a YAML block for a device they have just met. The step asks the device for its product
/// number (CMD_GET_INFO1) and its stored name (CMD_GET_NAME) so the block can name the model and the device. It only
/// suggests: nothing it learns changes an entity, a capability or a frame, and it never fails its caller. A device that
/// does not answer, answers empty or answers a number without a row in the product table gives the block of a device
/// that was not asked.
///
/// The step runs inside the busy state of the pairing or the scan that calls it, on the ExchangeEngine, and is never
/// nested in other radio work (ADR 0141).
///
/// The check of a declared device after boot is part of the same decision and has two halves that share this step's
/// table (device_products.h) and its evidence rule. The kinds boot_check_asks_product_number() names are asked their
/// number once per boot through the operation queue (check_model_by_number()). The heaters keep the check in their poll
/// (HeaterController::check_heater_model()), whose frames and timing are unchanged; it reads the same register with
/// the same rule (heating_reply_carries_value()) and takes its model from the same row.

#include "device_products.h"
#include "exchange_engine.h"
#include "proto_device_kinds.h"

#include <cstdint>
#include <optional>
#include <string>

namespace esphome {
namespace home_io_control {

/// @brief What the identity step learned about one device.
struct DeviceIdentity {
  RecognisedModel model;  ///< What the product number or the register evidence led to; not recognised when nothing did.
  std::string name;       ///< The device's stored name (UTF-8, untrusted); empty when none was read.
};

/// @brief The device the identity step is to ask.
struct IdentityTarget {
  const uint8_t *node_id;       ///< The device's node ID (NODE_ID_SIZE bytes).
  DeviceType type;              ///< Its type; ignored when `metadata_complete` is false.
  uint8_t subtype;              ///< Its subtype; ignored when `metadata_complete` is false.
  bool metadata_complete;       ///< Whether the discovery answer carried the type and subtype.
  bool low_power;               ///< Whether the device reports low power: its requests carry the long wake-up preamble.
  const uint8_t *key{nullptr};  ///< The key the device answers its challenge under, or nullptr for the one the
                                ///< registry or the hub holds for it.
};

/// @brief Runs the identity step for the devices of one pairing or scan.
class IdentityStep {
 public:
  /// @param engine Exchange engine every request goes through.
  /// @param node_id The hub's own node ID (NODE_ID_SIZE bytes); outlives the step.
  /// @param budget_ms Time the step may spend on all its devices together, counted from construction; 0 for none (a
  ///        pairing asks one device).
  IdentityStep(ExchangeEngine &engine, const uint8_t *node_id, uint32_t budget_ms = 0);

  /// Non-copyable: it holds a reference to the engine and its start time.
  IdentityStep(const IdentityStep &) = delete;
  IdentityStep &operator=(const IdentityStep &) = delete;

  /// @brief Ask one device.
  /// @details Asks for the name first, then, when the kind has models or a row of the product table
  ///          (product_number_asked()), for the product number, and when that leads to no model and the kind has a
  ///          REGISTER_PRESENT row, for that register. A step with a budget (a scan) stops at a device that does not
  ///          answer the name; a step without one (a pairing, one device) asks every question. Each request has
  ///          decisions::IDENTITY_MAX_TRIES tries. Returns an empty identity once the budget is used up.
  /// @param target The device.
  /// @return What was learned; every part may be empty.
  [[nodiscard]] DeviceIdentity identify(const IdentityTarget &target);

  /// @brief What a product number request learned: check_model_by_number() returns it, and identify() takes its model.
  struct ModelCheck {
    bool answered{false};   ///< The device answered for good: a number, an empty one, or "command unknown".
    RecognisedModel model;  ///< What its number leads to.
    uint8_t heating_slots_total_min_h{0};  ///< The least total of heating slots the matched row names, in hours; 0
                                           ///< when no row matched or the row names none.
  };

  /// @brief Ask a declared device for its product number and nothing else: the check after boot.
  /// @details Does nothing for a kind the boot check does not ask (boot_check_asks_product_number()), so no other kind
  ///          sends an extra frame. A number without a row is logged with the request to report it; an empty one and
  ///          one whose row leads to the plain product are not.
  /// @param target The device; its key is the one the engine holds for it.
  /// @return Whether it answered and the model; nothing asked gives an unanswered, empty check.
  [[nodiscard]] ModelCheck check_model_by_number(const IdentityTarget &target);

 private:
  /// @brief Send `request` to the target and take the reply.
  /// @return true when the device answered, whatever the frame: the caller checks its command.
  bool ask_(const IdentityTarget &target, const IoFrame &request, IoFrame &reply);
  /// @brief What a device's product number leads to; logs a number the table does not know.
  /// @param target The device.
  /// @return Whether the answer was final, and what the matching row leads to (not recognised when no row matches).
  ModelCheck ask_product_number_(const IdentityTarget &target);
  /// @brief The model of a REGISTER_PRESENT row when the device answers its register with a value, else not
  ///        recognised.
  RecognisedModel ask_register_(const IdentityTarget &target, const ProductRow &row);

  ExchangeEngine &engine_;
  const uint8_t *node_id_;
  uint32_t budget_ms_;
  bool stop_when_silent_;  ///< A device silent on its name is asked nothing more (a step with a budget).
  uint32_t started_ms_;
  bool budget_logged_{false};
};

}  // namespace home_io_control
}  // namespace esphome
