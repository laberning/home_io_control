/// @file platform_water_heater.cpp
/// @brief Water heater entity for a domestic hot water heater, and its opt-in companion sensors.
/// @ingroup hioc_platforms

#include "platform_water_heater.h"

#include "entity_helpers.h"
#include "proto_device_kinds.h"
#include "proto_device_types.h"
#include "status_poll_policy.h"

#include "esphome/core/log.h"

#include <cinttypes>
#include <cmath>
#include <cstring>
#include <variant>

namespace esphome {
namespace home_io_control {

static const char *const TAG = "home_io_control.water_heater";

namespace {

/// @brief Heater mode name <-> ESPHome mode. The single place this correspondence is defined (ADR 0090): each mode a
/// heater's mode row names takes the ESPHome mode whose Home Assistant meaning matches what heats and how. Automatic
/// adapts to consumption and uses the element as needed (energy saving: eco), manual ECO on heats with the heat pump
/// only (heat_pump), manual ECO off lets the element assist the heat pump (performance), and the manual mode of an
/// electric storage heater heats with its element alone (electric). The heater's row says which names it has
/// (HubHeatingPort::water_heater_mode_name()), so a heater is offered only its own modes.
struct WaterHeaterModeMapping {
  const char *name;
  water_heater::WaterHeaterMode mode;
};
constexpr WaterHeaterModeMapping WATER_HEATER_MODE_MAP[] = {
    {"auto", water_heater::WATER_HEATER_MODE_ECO},
    {"manual eco on", water_heater::WATER_HEATER_MODE_HEAT_PUMP},
    {"manual eco off", water_heater::WATER_HEATER_MODE_PERFORMANCE},
    {"manual electric", water_heater::WATER_HEATER_MODE_ELECTRIC},
};

/// The modes a mode register can hold, in the order the card lists them.
constexpr DhwMode DHW_MODES[] = {DhwMode::AUTO, DhwMode::MANUAL_ECO_ON, DhwMode::MANUAL_ECO_OFF};

/// @brief UI target step of a heater whose target takes any value: every target the Atlantic Calypso has shown is a
/// whole degree (issue #198). The main parameter resolves far finer. A heater that takes only steps says its own
/// (HubHeatingPort::water_heater_target_step()).
constexpr float WATER_HEATER_TARGET_STEP_C = 1.0F;

}  // namespace

std::optional<water_heater::WaterHeaterMode> water_heater_mode_named(const char *name) {
  if (name == nullptr)
    return std::nullopt;
  for (const auto &mapping : WATER_HEATER_MODE_MAP) {
    if (std::strcmp(mapping.name, name) == 0)
      return mapping.mode;
  }
  return std::nullopt;
}

bool dhw_mode_for(water_heater::WaterHeaterMode mode, const DhwModeNames &names, DhwMode &out) {
  for (const DhwMode dhw : DHW_MODES) {
    if (water_heater_mode_named(names(dhw)) == mode) {
      out = dhw;
      return true;
    }
  }
  return false;
}

// === IOHomeWaterHeater ===

void IOHomeWaterHeater::setup() {
  // A known device that is no water heater is a configuration mistake the codegen already refuses; fail
  // loudly rather than let every command be rejected downstream, and before the binding registers it.
  if (this->reject_undrivable_kind_(
          TAG,
          has_feature(device_features(this->device_type_, this->subtype_, this->model_), device_feature::WATER_HEATER),
          "which is not a water heater (io_device_type: domestic_hot_water)")) {
    this->mark_failed();
    return;
  }

  // The initial poll reads the heater (HubDevicePort::queue_request_device_status()).
  this->register_device_binding_(this, DeviceCapabilityClass::WATER_HEATER,
                                 [this](const IoDevice &dev) { this->on_device_update_(dev); });
}

water_heater::WaterHeaterTraits IOHomeWaterHeater::traits() {
  water_heater::WaterHeaterTraits traits;
  // Both temperatures are filled only from a polled reply: until the first poll lands the card shows them
  // empty, which is the honest state.
  traits.add_feature_flags(
      water_heater::WATER_HEATER_SUPPORTS_CURRENT_TEMPERATURE | water_heater::WATER_HEATER_SUPPORTS_TARGET_TEMPERATURE |
      water_heater::WATER_HEATER_SUPPORTS_OPERATION_MODE | water_heater::WATER_HEATER_SUPPORTS_AWAY_MODE);
  // The range and the step are facts of the heater's model, those of its target row (ADR 0110).
  float step_c = WATER_HEATER_TARGET_STEP_C;
  if (this->heating_port_ != nullptr) {
    const HeatingCardRange range = this->heating_port_->water_heater_target_range(this->device_id_);
    if (!std::isnan(range.min_c) && !std::isnan(range.max_c)) {
      traits.set_min_temperature(range.min_c);
      traits.set_max_temperature(range.max_c);
    }
    step_c = this->heating_port_->water_heater_target_step(this->device_id_).value_or(WATER_HEATER_TARGET_STEP_C);
  }
  traits.set_target_temperature_step(step_c);
  // The modes the heater's mode row names, and no other.
  water_heater::WaterHeaterModeMask modes;
  for (const DhwMode dhw : DHW_MODES) {
    if (const auto mode = water_heater_mode_named(this->mode_name_(dhw)))
      modes.insert(*mode);
  }
  traits.set_supported_modes(modes);
  return traits;
}

void IOHomeWaterHeater::control(const water_heater::WaterHeaterCall &call) {
  if (this->heating_port_ == nullptr)
    return;
  bool changed = false;

  if (call.get_mode().has_value()) {
    DhwMode mode = DhwMode::AUTO;
    if (!dhw_mode_for(*call.get_mode(), [this](DhwMode m) { return this->mode_name_(m); }, mode)) {
      // ESPHome drops a mode the traits do not list before control(); this guards a direct caller.
      ESP_LOGW(TAG, "Device %s: mode %" PRIu32 " is not one this heater offers", this->device_id_.c_str(),
               static_cast<uint32_t>(*call.get_mode()));
    } else if (this->heating_port_->set_water_heater_mode(this->device_id_, mode) && !this->observed_) {
      // The read-back publishes through on_device_update_(); only before any reading the command is shown.
      this->set_mode_(*call.get_mode());
      changed = true;
    }
  }

  // The heater reports away from FP16 in the read-back, which publishes it; the command is never shown.
  if (call.get_away().has_value())
    this->heating_port_->set_water_heater_away(this->device_id_, *call.get_away());

  const float target = call.get_target_temperature();
  // Away is judged on the call's request (a call that starts away sends no target), or else on what the
  // heater reports. The mode is judged on what the heater holds after the mode write above (its read-back
  // has already been folded in), not on the mode the call asked for: a refused mode write leaves the heater
  // where it was.
  const bool away = call.get_away().value_or(this->is_away());
  if (!std::isnan(target) && away) {
    ESP_LOGW(TAG, "Device %s: target ignored while away, the heater holds no target then", this->device_id_.c_str());
  } else if (!std::isnan(target) && this->observed_ && this->holds_automatic_mode_()) {
    ESP_LOGW(TAG, "Device %s: target ignored in automatic mode, the heater chooses its own", this->device_id_.c_str());
  } else if (!std::isnan(target) && this->heating_port_->set_water_heater_target(this->device_id_, target) &&
             !this->observed_) {
    // The settle poll reads the target back from the status reply.
    this->set_target_temperature_(target);
    changed = true;
  }

  if (changed)
    this->publish_state();
}

bool IOHomeWaterHeater::holds_automatic_mode_() const {
  DhwMode heater_mode = DhwMode::MANUAL_ECO_ON;
  return dhw_mode_for(
             this->mode_, [this](DhwMode m) { return this->mode_name_(m); }, heater_mode) &&
         heater_mode == DhwMode::AUTO;
}

const char *IOHomeWaterHeater::mode_name_(DhwMode mode) const {
  return this->heating_port_ != nullptr ? this->heating_port_->water_heater_mode_name(this->device_id_, mode) : nullptr;
}

bool IOHomeWaterHeater::sync_from_readings_(const IoDevice &dev) {
  const float water_c = reading_value(dev, DeviceReading::HOT_WATER_TEMPERATURE).value_or(NAN);
  const float target_c = reading_value(dev, DeviceReading::HOT_WATER_TARGET).value_or(NAN);
  const int mode_wire = reading_wire(dev, DeviceReading::HOT_WATER_MODE);
  const int away = reading_wire(dev, DeviceReading::HOT_WATER_AWAY);
  bool changed = false;
  if (detail::reading_changed(this->current_temperature_, water_c)) {
    this->set_current_temperature(water_c);
    changed = true;
  }
  // A target that is not a temperature (an alias the heater has not been seen sending) shows as unknown. A target
  // read from a status reply's main parameter does too in automatic mode (the heater chooses its own and its display
  // shows none) and while away (the main parameter is 0 then, which would read as 20 degrees but is no target). A
  // target read from a register is the temperature the heater heats to in every mode (an electric storage heater's
  // 42 C in automatic mode, 7 C in absence), so it is always shown; a target set then is still not sent.
  const DeviceReadingRow *target_row = device_reading_row(dev, DeviceReading::HOT_WATER_TARGET);
  const bool heats_to = target_row != nullptr && std::holds_alternative<RegisterSource>(target_row->source);
  const bool automatic = mode_wire == static_cast<int>(DhwMode::AUTO);
  const float target = (!heats_to && (automatic || away == 1)) ? NAN : target_c;
  if (detail::reading_changed(this->target_temperature_, target)) {
    this->set_target_temperature_(target);
    changed = true;
  }
  // The mode is named by the heater's own mode row; a value it does not name is left as shown.
  const DeviceReadingRow *mode_row = device_reading_row(dev, DeviceReading::HOT_WATER_MODE);
  if (mode_wire >= 0 && mode_row != nullptr && mode_row->value_name != nullptr) {
    const auto mode = water_heater_mode_named(mode_row->value_name(static_cast<uint8_t>(mode_wire)));
    if (mode && *mode != this->mode_) {
      this->set_mode_(*mode);
      changed = true;
    }
  }
  if (away >= 0 && (away != 0) != this->is_away()) {
    this->set_state_flag_(water_heater::WATER_HEATER_STATE_AWAY, away != 0);
    changed = true;
  }
  this->observed_ = this->observed_ || !std::isnan(water_c) || !std::isnan(target_c) || mode_wire >= 0;
  return changed;
}

void IOHomeWaterHeater::on_device_update_(const IoDevice &dev) {
  if (this->sync_from_readings_(dev))
    this->publish_state();
}

void IOHomeWaterHeater::dump_config() {
  LOG_WATER_HEATER("", "IO-Homecontrol Water Heater", this);
  ESP_LOGCONFIG(TAG, "  Device ID: %s", this->device_id_.c_str());
  if (this->heating_port_ != nullptr) {
    const HeatingCardRange range = this->heating_port_->water_heater_target_range(this->device_id_);
    ESP_LOGCONFIG(TAG, "  Target temperature range: %.0f-%.0f C", static_cast<double>(range.min_c),
                  static_cast<double>(range.max_c));
  }
  this->log_poll_interval_config_(TAG, heater_poll_interval_ms);
  ESP_LOGCONFIG(TAG, "  Status: readings, target, mode and away mode confirmed on hardware");
}

// === Companions ===

void IOHomeDhwHeatingSourceSensor::setup() {
  this->register_companion_binding_([this](const IoDevice &dev) {
    // Nothing read means no state, never "idle".
    const char *source = dhw_heating_source_name(reading_wire(dev, DeviceReading::HOT_WATER_HEAT_PUMP),
                                                 reading_wire(dev, DeviceReading::HOT_WATER_ELECTRIC_BACKUP));
    if (source == nullptr) {
      return;
    }
    this->publish_state(source);
  });
}

void IOHomeDhwHeatingSourceSensor::dump_config() {
  ESP_LOGCONFIG(TAG, "IO-Homecontrol Water Heater Heating Source:");
  ESP_LOGCONFIG(TAG, "  Device ID: %s", this->device_id_.c_str());
}

void IOHomeDhwBoostSwitch::setup() {
  // No restore: the state comes only from the heater, and a reboot must not start or end a boost.
  this->register_companion_binding_([this](const IoDevice &dev) {
    // Shown only from the heater's FP16 report; a switch with no reading yet keeps its unknown state.
    const int boost = reading_wire(dev, DeviceReading::HOT_WATER_BOOST);
    if (boost >= 0)
      this->publish_state(boost != 0);
  });
  this->writes_.follow(this->heating_port_,
                       [this](const HeaterWriteReport &report) { this->on_write_report_(report); });
}

void IOHomeDhwBoostSwitch::write_state(bool state) {
  if (this->heating_port_ == nullptr)
    return;
  this->requested_on_ = state;
  // The status read inside the hub's write of the boost reading stores the boost reading, and the binding above
  // publishes it.
  this->writes_.queue(*this->heating_port_,
                      {this->device_id_, {{.target = DeviceReading::HOT_WATER_BOOST, .value = state ? 1.0F : 0.0F}}});
}

void IOHomeDhwBoostSwitch::on_write_report_(const HeaterWriteReport &report) {
  if (report.kind != HeaterWriteReportKind::STEP || report.result == HeaterWriteStepResult::ACCEPTED)
    return;
  ESP_LOGW(TAG, "Device %s: boost %s was not acknowledged", this->device_id_.c_str(),
           this->requested_on_ ? "on" : "off");
}

void IOHomeDhwBoostSwitch::dump_config() {
  ESP_LOGCONFIG(TAG, "IO-Homecontrol Water Heater Boost:");
  ESP_LOGCONFIG(TAG, "  Device ID: %s", this->device_id_.c_str());
  ESP_LOGCONFIG(
      TAG, "  Status: confirmed on hardware (a boost started here writes duration 1; the state is the heater's FP16)");
}

}  // namespace home_io_control
}  // namespace esphome
