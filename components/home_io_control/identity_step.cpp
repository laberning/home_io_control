/// @file identity_step.cpp
/// @brief The identity step: the product number and the stored name of a device.
/// @ingroup hioc_hub

#include "identity_step.h"

#include "decisions_identity.h"
#include "decisions_status.h"
#include "device_heating.h"
#include "device_heating_profiles.h"
#include "device_types.h"
#include "pairing_steps.h"
#include "proto_codecs.h"
#include "proto_commands.h"
#include "proto_constants.h"
#include "proto_private_registers.h"
#include "proto_sizes.h"
#include "esphome/core/hal.h"
#include "esphome/core/log.h"

namespace esphome {
namespace home_io_control {

namespace {
const char *const TAG = "home_io_control";
}  // namespace

IdentityStep::IdentityStep(ExchangeEngine &engine, const uint8_t *node_id, uint32_t budget_ms)
    : engine_(engine),
      node_id_(node_id),
      budget_ms_(budget_ms),
      stop_when_silent_(budget_ms != 0),
      started_ms_(millis()) {}

bool IdentityStep::ask_(const IdentityTarget &target, const IoFrame &request, IoFrame &reply) {
  ExchangeOptions options{decisions::IDENTITY_MAX_TRIES};
  options = options.on_wake_up_channels();
  if (target.key != nullptr)
    options = options.with_key(target.key);
  return engine_.send_and_receive(request, reply, nominal_pairing_freq(engine_), options) ==
         ExchangeOutcome::SUCCESS_WITH_RESPONSE;
}

std::optional<DeviceModel> IdentityStep::ask_product_number_(const IdentityTarget &target, bool &answered) {
  const std::string device_id = node_id_to_string(target.node_id);
  IoFrame request{};
  IoFrame reply{};
  std::string number;
  // "Command unknown" is a final answer too: the device has no product number to give. Any other error can describe a
  // passing state, so it counts as none.
  const bool replied =
      create_get_info1(request, node_id_, target.node_id, target.low_power) && ask_(target, request, reply);
  answered = replied && (decode_get_info1_product_number(reply, number) || decisions::reading_refusal_ends_poll(reply));
  if (!answered) {
    ESP_LOGD(TAG, "Identity: %s did not answer the product number request", device_id.c_str());
    return std::nullopt;
  }
  const std::optional<DeviceModel> model =
      find_product_model(product_rows(), target.type, target.subtype, ProductEvidence::PRODUCT_NUMBER, number);
  if (model == DeviceModel::NONE) {
    ESP_LOGD(TAG, "Identity: %s answered product number \"%s\", the plain product of its kind", device_id.c_str(),
             number.c_str());
  } else if (decisions::identity_number_is_worth_reporting(number, model.has_value())) {
    ESP_LOGI(TAG,
             "Identity: %s (%s) answered product number \"%s\", which this hub does not know. Please report it, with "
             "the product's name, in a GitHub issue so the product can be recognised",
             device_id.c_str(), format_device_kind(target.type, target.subtype).c_str(), number.c_str());
  }
  return model;
}

DeviceModel IdentityStep::ask_register_(const IdentityTarget &target, const ProductRow &row) {
  const std::string device_id = node_id_to_string(target.node_id);
  uint8_t reg_hi = 0;
  uint8_t reg_lo = 0;
  uint8_t payload[PRIVATE_REGISTER_PAYLOAD_MAX_SIZE];
  IoFrame request{};
  IoFrame reply{};
  if (!device_register_bytes(row.reg, reg_hi, reg_lo))
    return DeviceModel::NONE;
  const size_t payload_len = encode_private_register_read(reg_hi, reg_lo, payload);
  if (!create_write_private(request, node_id_, target.node_id, target.low_power, payload, payload_len) ||
      !ask_(target, request, reply) || reply.cmd != CMD_WRITE_PRIVATE_ACK) {
    ESP_LOGD(TAG, "Identity: %s did not answer the register 0x%02X%02X read", device_id.c_str(), reg_hi, reg_lo);
    return DeviceModel::NONE;
  }
  // The rule of HeaterController::check_heater_model(): an answer that carries the register's value bytes (and echoes
  // the register) is the evidence, also one the codec refuses. Its control read exists for a reply that repeats the
  // reply before it; the step has read no register of the device before, so there is no reply to be a copy of.
  return heating_reply_carries_value(reply, row.reg) ? row.model : DeviceModel::NONE;
}

IdentityStep::ModelCheck IdentityStep::check_model_by_number(const IdentityTarget &target) {
  ModelCheck check;
  if (!target.metadata_complete || !has_product_number_row(target.type, target.subtype))
    return check;
  check.model = ask_product_number_(target, check.answered);
  return check;
}

DeviceIdentity IdentityStep::identify(const IdentityTarget &target) {
  DeviceIdentity identity;
  if (!decisions::identity_may_start(millis() - started_ms_, budget_ms_)) {
    if (!budget_logged_) {
      ESP_LOGI(TAG, "Identity: the time for asking devices is used up; the devices left keep their block as it is");
      budget_logged_ = true;
    }
    return identity;
  }

  // The name comes first: a device that answers nothing to it is unlikely to answer the rest, and a scan with many
  // devices cannot spend the tries of three questions on each silent one. A pairing asks one device, so each question
  // is asked whatever the others did.
  IoFrame request{};
  IoFrame reply{};
  const bool name_answered =
      create_get_name(request, node_id_, target.node_id, target.low_power) && ask_(target, request, reply);
  if (name_answered) {
    // Any frame the device addresses to the hub ends the exchange, an error reply and a status report included; only
    // the name response holds a name.
    if (reply.cmd == CMD_GET_NAME_RESP)
      identity.name = decode_device_name_payload(reply.data, reply.data_len);
  } else if (stop_when_silent_) {
    return identity;
  }

  if (!target.metadata_complete)
    return identity;
  std::optional<DeviceModel> number_model;
  if (product_number_asked(target.type, target.subtype)) {
    bool answered = false;
    number_model = ask_product_number_(target, answered);
    identity.model = number_model.value_or(DeviceModel::NONE);
  }
  // A kind with a register as evidence is asked for it when the number matched no row.
  const ProductRow *register_row = find_register_product_row(target.type, target.subtype);
  if (!number_model.has_value() && register_row != nullptr &&
      device_accepts_register_probe(target.type, target.subtype))
    identity.model = ask_register_(target, *register_row);
  if (identity.model != DeviceModel::NONE) {
    ESP_LOGI(TAG, "Identity: %s looks like the model %s; its YAML can say io_model: %s",
             node_id_to_string(target.node_id).c_str(),
             find_device_model_info(target.type, target.subtype, identity.model)->name,
             find_device_model_info(target.type, target.subtype, identity.model)->name);
  }
  return identity;
}

}  // namespace home_io_control
}  // namespace esphome
