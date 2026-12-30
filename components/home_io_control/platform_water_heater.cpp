/// @file platform_water_heater.cpp
/// @brief Water heater entity for a domestic hot water heater, and its opt-in companion sensors.
/// @ingroup hioc_platforms

#include "platform_water_heater.h"

#include "entity_helpers.h"
#include "proto_device_kinds.h"
#include "device_types.h"
#include "status_poll_policy.h"

#include "esphome/core/log.h"

#include <cinttypes>
#include <cmath>
#include <cstring>
#include <utility>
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

/// @brief UI target step of a heater whose target takes any value: every target step of the Atlantic Calypso is reached
/// from a whole degree (issues #198 and #341). The main parameter resolves far finer. A heater that takes only steps
/// says its own (HubHeatingPort::water_heater_target_step()).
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
  this->confirmed_ = {.mode = this->mode_, .target_c = this->target_temperature_, .away = this->is_away()};
  this->register_device_binding_(this, DeviceCapabilityClass::WATER_HEATER,
                                 [this](const IoDevice &dev) { this->on_device_update_(dev); });
  this->writes_.follow(this->heating_port_,
                       [this](const HeaterWriteReport &report) { this->on_write_report_(report); });

  this->enable_asked_readings_();

  if (this->sync_clock_ && this->heating_port_ != nullptr)
    this->heating_port_->enable_clock_sync(this->device_id_);
  if (this->show_clock_difference_ && this->heating_port_ != nullptr)
    this->heating_port_->enable_clock_difference(this->device_id_);
}

water_heater::WaterHeaterTraits IOHomeWaterHeater::traits() {
  water_heater::WaterHeaterTraits traits;
  // Both temperatures are filled only from a polled reply: until the first poll lands the card shows them
  // empty, which is the honest state.
  traits.add_feature_flags(water_heater::WATER_HEATER_SUPPORTS_CURRENT_TEMPERATURE |
                           water_heater::WATER_HEATER_SUPPORTS_OPERATION_MODE |
                           water_heater::WATER_HEATER_SUPPORTS_AWAY_MODE);
  traits.add_feature_flags(water_heater::WATER_HEATER_SUPPORTS_TARGET_TEMPERATURE);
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
  // The steps go in the order mode, away, target. What the heater takes of the target is the controller's to judge
  // when the step comes up (HeaterWriteCondition::WATER_HEATER_TAKES_TARGET), so this builds the request and returns.
  HeaterWriteRequest request{this->device_id_, {}};

  if (call.get_mode().has_value()) {
    DhwMode mode = DhwMode::AUTO;
    if (!dhw_mode_for(*call.get_mode(), [this](DhwMode m) { return this->mode_name_(m); }, mode)) {
      // ESPHome drops a mode the traits do not list before control(); this guards a direct caller.
      ESP_LOGW(TAG, "Device %s: mode %" PRIu32 " is not one this heater offers", this->device_id_.c_str(),
               static_cast<uint32_t>(*call.get_mode()));
    } else {
      request.steps.push_back({.target = DeviceReading::HOT_WATER_MODE, .value = static_cast<float>(mode)});
    }
  }

  // The heater reports away from FP16 in the read-back.
  if (call.get_away().has_value())
    request.steps.push_back({.target = DeviceReading::HOT_WATER_AWAY, .value = *call.get_away() ? 1.0F : 0.0F});

  const float target = call.get_target_temperature();
  if (!std::isnan(target)) {
    request.steps.push_back({.target = DeviceReading::HOT_WATER_TARGET,
                             .value = target,
                             .condition = HeaterWriteCondition::WATER_HEATER_TAKES_TARGET});
  }

  if (request.steps.empty())
    return;
  // The card shows what was asked at once, a field at a time (ADR 0179).
  const bool optimistic = detail::shows_requested_values(this->device_port_, this->device_id_);
  if (optimistic) {
    const auto asked_mode = call.get_mode();
    const auto asked_away = call.get_away();
    for (const HeaterWriteStep &step : request.steps) {
      const auto reading = std::get<ReadingRef>(step.target);
      if (reading == DeviceReading::HOT_WATER_MODE && asked_mode.has_value()) {
        this->wanted_mode_.request(*asked_mode, step);
      } else if (reading == DeviceReading::HOT_WATER_AWAY && asked_away.has_value()) {
        this->wanted_away_.request(*asked_away, step);
      } else if (reading == DeviceReading::HOT_WATER_TARGET) {
        this->wanted_target_.request(target, step);
      }
    }
  }
  const uint32_t ticket = this->writes_.queue(*this->heating_port_, request);
  if (optimistic) {
    this->wanted_mode_.queued(ticket);
    this->wanted_away_.queued(ticket);
    this->wanted_target_.queued(ticket);
    this->publish_if_changed_();
  }
}

void IOHomeWaterHeater::on_write_report_(const HeaterWriteReport &report) {
  // A field whose step was not accepted, or whose request never ran, shows the confirmed value again, at once.
  if (this->take_report_(report))
    this->publish_if_changed_();
  switch (report.kind) {
    case HeaterWriteReportKind::STEP:
      return;
    case HeaterWriteReportKind::STEP_OVER:
      // A command is confirmed by its acceptance only while nothing has been read; once the heater has been read, its
      // read-back (on_device_update_()) decides. Judged when the step is over, as its own read-back is then folded in.
      // The target is not sent where the heater takes none, so a target that was not sent is never taken. What was
      // asked is what the report says it wrote.
      if (report.result != HeaterWriteStepResult::ACCEPTED || this->observed_)
        return;
      if (const auto *reading = std::get_if<ReadingRef>(&report.step.target)) {
        if (*reading == DeviceReading::HOT_WATER_MODE) {
          if (const auto mode = water_heater_mode_named(this->mode_name_(static_cast<DhwMode>(report.step.value)))) {
            this->confirmed_.mode = *mode;
            this->showed_command_ = true;
          }
        } else if (*reading == DeviceReading::HOT_WATER_TARGET) {
          this->confirmed_.target_c = report.step.value;
          this->showed_command_ = true;
        }
        // With requested values DONE publishes nothing: a value that a read-back without one has ended publishes here.
        if (this->apply_shown_() && detail::shows_requested_values(this->device_port_, this->device_id_))
          this->publish_state();
      }
      return;
    case HeaterWriteReportKind::DONE:
      // One publish for everything the request showed; a requested value was published when it was asked.
      if (this->showed_command_ && !detail::shows_requested_values(this->device_port_, this->device_id_))
        this->publish_state();
      this->showed_command_ = false;
      return;
    case HeaterWriteReportKind::DROPPED:
      // A dropped request never ran and showed nothing of its own. It can be reported while another request of this
      // entity runs (an automation on a state that one published queued a newer one), so it leaves that one's state
      // to that one's end.
      return;
  }
}

bool IOHomeWaterHeater::take_report_(const HeaterWriteReport &report) {
  const IoDevice *dev = this->device_port_ != nullptr ? this->device_port_->get_device(this->device_id_) : nullptr;
  // A device that is gone answers nothing; its steps are reported as not sent and take the values back.
  const auto answers = [dev](DeviceReading reading) -> uint32_t {
    return dev != nullptr ? reading_answers(*dev, reading) : 0;
  };
  bool taken_back = this->wanted_mode_.take_report(report, answers(DeviceReading::HOT_WATER_MODE));
  taken_back |= this->wanted_away_.take_report(report, answers(DeviceReading::HOT_WATER_AWAY));
  taken_back |= this->wanted_target_.take_report(report, answers(DeviceReading::HOT_WATER_TARGET));
  return taken_back;
}

bool IOHomeWaterHeater::apply_shown_() {
  bool changed = false;
  const water_heater::WaterHeaterMode mode = this->wanted_mode_.value().value_or(this->confirmed_.mode);
  if (mode != this->mode_) {
    this->set_mode_(mode);
    changed = true;
  }
  const float target_c = this->wanted_target_.value().value_or(this->confirmed_.target_c);
  if (detail::reading_changed(this->target_temperature_, target_c)) {
    this->set_target_temperature_(target_c);
    changed = true;
  }
  const bool away = this->wanted_away_.value().value_or(this->confirmed_.away);
  if (away != this->is_away()) {
    this->set_state_flag_(water_heater::WATER_HEATER_STATE_AWAY, away);
    changed = true;
  }
  return changed;
}

void IOHomeWaterHeater::publish_if_changed_() {
  if (this->apply_shown_())
    this->publish_state();
}

const char *IOHomeWaterHeater::mode_name_(DhwMode mode) const {
  return this->heating_port_ != nullptr ? this->heating_port_->water_heater_mode_name(this->device_id_, mode) : nullptr;
}

bool IOHomeWaterHeater::sync_from_readings_(const IoDevice &dev) {
  // The card shows the one probe the YAML names and nothing while it has no value, never the other probe (ADR 0163).
  const float water_c = reading_value(dev, this->current_temperature_reading_).value_or(NAN);
  const float target_c = reading_value(dev, DeviceReading::HOT_WATER_TARGET).value_or(NAN);
  const int mode_wire = reading_wire(dev, DeviceReading::HOT_WATER_MODE);
  const int away = reading_wire(dev, DeviceReading::HOT_WATER_AWAY);
  // A dated absence is held from its writing but shown only while it is in force (ADR 0161).
  const bool away_in_force = water_heater_away_in_force(dev);
  bool changed = false;
  if (detail::reading_changed(this->current_temperature_, water_c)) {
    this->set_current_temperature(water_c);
    changed = true;
  }
  // A target that is not a temperature (an alias the heater has not been seen sending) shows as unknown. A target
  // read from a status reply's main parameter does too while away (the main parameter is 0 then, which would read as
  // 20 degrees but is no target), and in automatic mode (the heater chooses its own and its display shows none),
  // unless the row names the fixed target the heater's automatic mode heats to. A target read from a register is the
  // temperature the heater heats to in every mode (an electric storage heater's 42 C in automatic mode, 7 C in
  // absence), so it is always shown. A target set in automatic mode or away is never sent.
  const DeviceReadingRow *target_row = device_reading_row(dev, DeviceReading::HOT_WATER_TARGET);
  const bool heats_to = target_row != nullptr && std::holds_alternative<RegisterSource>(target_row->source);
  const auto *status_target =
      target_row != nullptr ? std::get_if<StatusMainParameterSource>(&target_row->source) : nullptr;
  const bool automatic = mode_wire == static_cast<int>(DhwMode::AUTO);
  float target = target_c;
  if (!heats_to && away_in_force) {
    target = NAN;
  } else if (!heats_to && automatic) {
    target = status_target != nullptr ? status_target->automatic_target.value_or(NAN) : NAN;
  }
  this->confirmed_.target_c = target;
  // The mode is named by the heater's own mode row; a value it does not name is left as shown.
  const DeviceReadingRow *mode_row = device_reading_row(dev, DeviceReading::HOT_WATER_MODE);
  if (mode_wire >= 0 && mode_row != nullptr && mode_row->value_name != nullptr) {
    const auto mode = water_heater_mode_named(mode_row->value_name(static_cast<uint8_t>(mode_wire)));
    if (mode)
      this->confirmed_.mode = *mode;
  }
  if (away >= 0)
    this->confirmed_.away = away_in_force;
  this->observed_ = this->observed_ || !std::isnan(water_c) || !std::isnan(target_c) || mode_wire >= 0;
  return changed;
}

void IOHomeWaterHeater::on_device_update_(const IoDevice &dev) {
  this->wanted_mode_.take_reading(reading_answers(dev, DeviceReading::HOT_WATER_MODE));
  this->wanted_away_.take_reading(reading_answers(dev, DeviceReading::HOT_WATER_AWAY));
  this->wanted_target_.take_reading(reading_answers(dev, DeviceReading::HOT_WATER_TARGET));
  bool changed = this->sync_from_readings_(dev);
  changed |= this->apply_shown_();
  if (changed)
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
  if (this->sync_clock_)
    ESP_LOGCONFIG(TAG, "  Clock: set from the hub's time source (when it is off; hourly if it cannot be read)");
  if (this->show_clock_difference_)
    ESP_LOGCONFIG(TAG, "  Clock: read hourly to show its difference to the hub's time source");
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

void IOHomeDhwAbsenceDateSensor::setup() {
  this->register_companion_binding_([this](const IoDevice &dev) {
    const int away = reading_wire(dev, DeviceReading::HOT_WATER_AWAY);
    if (away < 0)
      return;  // the flag has not been read: no state
    // Empty while no dated absence is held, and while its dates have not been read yet.
    std::string shown;
    if (away > 0 && dev.dhw_absence)
      shown = format_heater_clock(this->end_ ? dev.dhw_absence->end : dev.dhw_absence->start);
    if (!this->has_state() || this->state != shown)
      this->publish_state(shown);
  });
}

void IOHomeDhwAbsenceDateSensor::dump_config() {
  ESP_LOGCONFIG(TAG, "IO-Homecontrol Water Heater Absence %s:", this->end_ ? "End" : "Start");
  ESP_LOGCONFIG(TAG, "  Device ID: %s", this->device_id_.c_str());
}

void IOHomeDhwModelNameSensor::setup() {
  if (this->heating_port_ != nullptr)
    this->heating_port_->enable_model_name(this->device_id_);
  this->register_companion_binding_([this](const IoDevice &dev) {
    if (!dev.model_checked)
      return;  // not read yet: no state
    if (!this->has_state() || this->state != dev.reported_model_name)
      this->publish_state(dev.reported_model_name);
  });
}

void IOHomeDhwModelNameSensor::dump_config() {
  ESP_LOGCONFIG(TAG, "IO-Homecontrol Water Heater Model Name:");
  ESP_LOGCONFIG(TAG, "  Device ID: %s", this->device_id_.c_str());
}

void IOHomeDhwClockDifferenceSensor::setup() {
  this->register_companion_binding_([this](const IoDevice &dev) {
    // NaN is "no value": the clock is no date or the hub has no time, which must not leave the last difference shown.
    const float value = dev.clock_difference_s ? static_cast<float>(*dev.clock_difference_s) : NAN;
    const bool unchanged = this->published_ ? (value == this->shown_ || (std::isnan(value) && std::isnan(this->shown_)))
                                            : std::isnan(value);
    if (unchanged)
      return;
    this->published_ = true;
    this->shown_ = value;
    this->publish_state(value);
  });
}

void IOHomeDhwClockDifferenceSensor::dump_config() {
  ESP_LOGCONFIG(TAG, "IO-Homecontrol Water Heater Clock Difference:");
  ESP_LOGCONFIG(TAG, "  Device ID: %s", this->device_id_.c_str());
}

#ifdef USE_TEXT
void IOHomeHeatingSlotsText::setup() {
  // No state before the heater has answered; once it has, an answer that is no slots shows no text, never the old one.
  this->setting_.bind(this->device_port_, this->device_id_,
                      {.confirmed = [this](const IoDevice &dev) -> std::optional<std::string> {
                         if (dev.heating_slots)
                           return format_heating_slots(*dev.heating_slots);
                         return this->shown_ ? std::optional<std::string>(std::string()) : std::nullopt;
                       },
                       .answers = [](const IoDevice &dev) -> uint32_t { return dev.heating_slots_reads; },
                       .publish =
                           [this](const std::string &text) {
                             if (this->shown_ != text) {
                               this->shown_ = text;
                               this->publish_state(text);
                             }
                           },
                       .publish_no_value = {}});
  this->register_companion_binding_([this](const IoDevice &dev) { this->setting_.take_update(dev); });
  this->writes_.follow(this->heating_port_,
                       [this](const HeaterWriteReport &report) { this->on_write_report_(report); });
  // The hub reads register 0x000B only for a heater whose entity asks, so a heater without the key costs no frame.
  if (this->heating_port_ != nullptr)
    this->heating_port_->enable_heating_slots(this->device_id_);
}

void IOHomeHeatingSlotsText::show_held_text_() {
  if (this->shown_)
    this->publish_state(*this->shown_);
}

void IOHomeHeatingSlotsText::control(const std::string &value) {
  if (this->heating_port_ == nullptr || this->device_port_ == nullptr)
    return;
  const IoDevice *dev = this->device_port_->get_device(this->device_id_);
  if (dev == nullptr || !dev->heating_slots) {
    ESP_LOGW(TAG, "Device %s: heating slots '%s' not written: the heater has not answered its slots yet",
             this->device_id_.c_str(), value.c_str());
    this->show_held_text_();
    return;
  }
  const HeatingSlotLimits limits = heating_slot_limits(dev->features, dev->product_slots_total_min_h);
  const HeatingSlotsParse parsed = parse_heating_slots(value, *dev->heating_slots, limits);
  if (!parsed.slots) {
    ESP_LOGW(TAG, "Device %s: heating slots '%s' not written: %s", this->device_id_.c_str(), value.c_str(),
             heating_slots_refusal_text(parsed.refusal, limits).c_str());
    this->show_held_text_();
    return;
  }
  // While a write of this entity waits or runs, the held slots are about to change: the held text then is a request to
  // keep them, and replaces a write that still waits.
  // The same holds while the text shows a requested value that no read has replaced yet.
  if (!this->writes_.waiting() && !this->setting_.requested() && *parsed.slots == *dev->heating_slots) {
    ESP_LOGD(TAG, "Device %s: the heater already holds the heating slots '%s'", this->device_id_.c_str(),
             value.c_str());
    this->show_held_text_();
    return;
  }
  this->setting_.queue(this->writes_, *this->heating_port_,
                       {this->device_id_, {{.target = *parsed.slots, .read_back = true}}},
                       format_heating_slots(*parsed.slots));
}

void IOHomeHeatingSlotsText::on_write_report_(const HeaterWriteReport &report) {
  this->setting_.take_report(report);
  if (report.kind != HeaterWriteReportKind::STEP || report.result != HeaterWriteStepResult::NOT_ACKNOWLEDGED)
    return;
  const auto *slots = std::get_if<HeatingSlots>(&report.step.target);
  ESP_LOGW(TAG, "Device %s: heating slots %s were not acknowledged", this->device_id_.c_str(),
           slots != nullptr ? format_heating_slots(*slots).c_str() : "write");
}

void IOHomeHeatingSlotsText::dump_config() {
  ESP_LOGCONFIG(TAG, "IO-Homecontrol Water Heater Heating Slots:");
  ESP_LOGCONFIG(TAG, "  Device ID: %s", this->device_id_.c_str());
  ESP_LOGCONFIG(TAG, "  Status: writing is confirmed on a Calypso Split V2 only");
}
#endif  // USE_TEXT

void IOHomeDhwBoostSwitch::setup() {
  // No restore: the state comes only from the heater, and a reboot must not start or end a boost.
  // Shown from the heater's FP16 report; a switch with no reading yet keeps its unknown state, and since ESPHome cannot
  // take a switch back to it, no requested value is shown on one that has no reading.
  this->setting_.bind(
      this->device_port_, this->device_id_,
      {.confirmed = [](const IoDevice &dev) -> std::optional<bool> {
         const int boost = reading_wire(dev, DeviceReading::HOT_WATER_BOOST);
         return boost >= 0 ? std::optional<bool>(boost != 0) : std::nullopt;
       },
       .answers = [](const IoDevice &dev) { return reading_answers(dev, DeviceReading::HOT_WATER_BOOST); },
       .publish = [this](const bool &state) { this->publish_state(state); },
       .publish_no_value = {}});
  this->register_companion_binding_([this](const IoDevice &dev) { this->setting_.take_update(dev); });
  this->writes_.follow(this->heating_port_,
                       [this](const HeaterWriteReport &report) { this->on_write_report_(report); });
}

void IOHomeDhwBoostSwitch::write_state(bool state) {
  if (this->heating_port_ == nullptr)
    return;
  // The status read inside the hub's write of the boost reading stores the boost reading, and the binding above
  // publishes it.
  this->setting_.queue(this->writes_, *this->heating_port_,
                       {this->device_id_, {{.target = DeviceReading::HOT_WATER_BOOST, .value = state ? 1.0F : 0.0F}}},
                       state);
}

void IOHomeDhwBoostSwitch::on_write_report_(const HeaterWriteReport &report) {
  this->setting_.take_report(report);
  if (report.kind != HeaterWriteReportKind::STEP || report.result != HeaterWriteStepResult::NOT_ACKNOWLEDGED)
    return;
  ESP_LOGW(TAG, "Device %s: boost %s was not acknowledged", this->device_id_.c_str(),
           report.step.value != 0.0F ? "on" : "off");
}

void IOHomeDhwBoostSwitch::dump_config() {
  ESP_LOGCONFIG(TAG, "IO-Homecontrol Water Heater Boost:");
  ESP_LOGCONFIG(TAG, "  Device ID: %s", this->device_id_.c_str());
  ESP_LOGCONFIG(
      TAG, "  Status: confirmed on hardware (a boost started here writes duration 1; the state is the heater's FP16)");
}

}  // namespace home_io_control
}  // namespace esphome
