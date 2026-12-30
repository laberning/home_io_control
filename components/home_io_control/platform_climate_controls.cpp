/// @file platform_climate_controls.cpp
/// @brief Generated per-heater auxiliary entities: the heater setting switches (open-window detection, occupancy
/// detection), the heater setting numbers (a towel dryer's boost and drying durations and its weather display's
/// forecast temperatures), the heater setting select (the weather display's icon) and the night light.
/// @ingroup hioc_platforms

#include "platform_climate_controls.h"

#include "entity_helpers.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"
#include "device_readings.h"
#include "device_heating_profiles.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <optional>
#include <variant>

namespace esphome {
namespace home_io_control {

static const char *const TAG_SETTING = "home_io_control.heater_setting";
static const char *const TAG_NIGHT_LIGHT = "home_io_control.night_light";

/// Percentage for a light switched on at a brightness that rounds to 0 %: the lowest level that is still
/// on (register value 30).
static constexpr uint8_t NIGHT_LIGHT_MIN_ON_PERCENT = 1;

void IOHomeHeaterSettingSwitch::setup() {
  // Shown from a reply; a switch with no reading yet keeps its unknown state. ESPHome cannot take a switch back to
  // unknown, so no requested value is shown on one that has no reading.
  this->setting_.bind(this->device_port_, this->device_id_,
                      {.confirmed = [this](const IoDevice &dev) -> std::optional<bool> {
                         const std::optional<float> value = this->reading_value_(dev);
                         return value ? std::optional<bool>(*value != 0.0F) : std::nullopt;
                       },
                       .answers = [this](const IoDevice &dev) { return reading_answers(dev, this->reading_); },
                       .publish = [this](const bool &state) { this->publish_state(state); },
                       .publish_no_value = {}});
  this->register_companion_binding_([this](const IoDevice &dev) { this->setting_.take_update(dev); });
  this->writes_.follow(this->heating_port_,
                       [this](const HeaterWriteReport &report) { this->on_write_report_(report); });
}

void IOHomeHeaterSettingSwitch::write_state(bool state) {
  if (this->heating_port_ == nullptr)
    return;
  const float value = state ? 1.0F : 0.0F;
  const DeviceReadingRow *row = find_device_reading(this->reading_.reading);
  if (row != nullptr && row->write) {
    // The row's write side (ADR 0110) reads the value back itself.
    this->setting_.queue(this->writes_, *this->heating_port_,
                         {this->device_id_, {{.target = this->reading_, .value = value}}}, state);
    return;
  }
  const std::optional<DeviceRegister> setting = reading_register(this->reading_.reading);
  if (!setting)
    return;
  // The hub reads the register back after an acknowledged write; the read-back updates the device's readings, and the
  // companion binding above publishes it.
  this->setting_.queue(this->writes_, *this->heating_port_,
                       {this->device_id_, {{.target = *setting, .value = value, .read_back = true}}}, state);
}

void IOHomeHeaterSettingSwitch::on_write_report_(const HeaterWriteReport &report) {
  this->setting_.take_report(report);
  if (report.kind != HeaterWriteReportKind::STEP || report.result != HeaterWriteStepResult::NOT_ACKNOWLEDGED)
    return;
  ESP_LOGW(TAG_SETTING, "Device %s: %s %s was not acknowledged", this->device_id_.c_str(),
           this->reading_name_().c_str(), report.step.value != 0.0F ? "on" : "off");
}

void IOHomeHeaterSettingSwitch::dump_config() {
  ESP_LOGCONFIG(TAG_SETTING, "IO-Homecontrol Heater Setting:");
  ESP_LOGCONFIG(TAG_SETTING, "  Device ID: %s", this->device_id_.c_str());
  ESP_LOGCONFIG(TAG_SETTING, "  Reading: %s", this->reading_name_().c_str());
}

void IOHomeHeaterSettingNumber::setup() {
  // Shown from a reply; a number with no reading yet keeps its unknown state, which NaN gives back.
  this->setting_.bind(this->device_port_, this->device_id_,
                      {.confirmed = [this](const IoDevice &dev) { return this->reading_value_(dev); },
                       .answers = [this](const IoDevice &dev) { return reading_answers(dev, this->reading_); },
                       .publish = [this](const float &value) { this->publish_state(value); },
                       .publish_no_value = [this]() { this->publish_state(NAN); }});
  this->register_companion_binding_([this](const IoDevice &dev) { this->setting_.take_update(dev); });
  this->writes_.follow(this->heating_port_,
                       [this](const HeaterWriteReport &report) { this->on_write_report_(report); });
}

void IOHomeHeaterSettingNumber::control(float value) {
  if (this->heating_port_ == nullptr)
    return;
  // The reading's write row judges the value and the hub reads the register back after an acknowledged write; the
  // read-back updates the device's readings, and the companion binding above publishes it.
  this->setting_.queue(this->writes_, *this->heating_port_,
                       {this->device_id_, {{.target = this->reading_, .value = value}}}, value);
}

namespace {

/// @return @p value on the number's step: a length between two steps is one its row refuses to write.
float on_step(float value, float step) { return step > 0.0F ? std::round(value / step) * step : value; }

}  // namespace

void IOHomeRunLengthNumber::setup() {
  this->writes_.follow(this->heating_port_,
                       [this](const HeaterWriteReport &report) { this->on_write_report_(report); });
  this->pref_ = global_preferences->make_preference<float>(this->preference_key_());
  float restored = NAN;
  // A value outside the number's range (a range narrowed by an update) is dropped like a missing one, so the hub never
  // holds a length the number could not have been set to.
  if (!this->pref_.load(&restored) || !std::isfinite(restored))
    return;
  restored = on_step(restored, this->traits.get_step());
  if (restored < this->traits.get_min_value() || restored > this->traits.get_max_value())
    return;
  this->saved_ = restored;
  this->publish_state(restored);
  if (this->heating_port_ != nullptr)
    this->heating_port_->set_run_length(this->device_id_, this->reading_, restored);
}

void IOHomeRunLengthNumber::control(float value) {
  value = on_step(value, this->traits.get_step());
  this->publish_state(value);
  // Only a change is saved: ESPHome batches the flash writes, and a repeated value has nothing to keep.
  if (value != this->saved_) {
    this->saved_ = value;
    this->pref_.save(&value);
  }
  if (this->heating_port_ == nullptr)
    return;
  this->heating_port_->set_run_length(this->device_id_, this->reading_, value);
  // A running run is set from here; a run that is not on takes the value when the hub starts the next one.
  const IoDevice *dev = this->device_port_ != nullptr ? this->device_port_->get_device(this->device_id_) : nullptr;
  if (dev != nullptr && timed_run_is_on(*dev, this->reading_.reading))
    this->writes_.queue(*this->heating_port_, {this->device_id_, {{.target = this->reading_, .value = value}}});
}

uint32_t IOHomeRunLengthNumber::preference_key_() const {
  // The stored value is persisted state: changing the text changes the key and loses every user's setting.
  return fnv1_hash(("home_io_control.run_length." + this->device_id_ + "." + this->reading_name_()).c_str());
}

void IOHomeRunLengthNumber::dump_config() {
  ESP_LOGCONFIG(TAG_SETTING, "IO-Homecontrol Run Length Number:");
  ESP_LOGCONFIG(TAG_SETTING, "  Device ID: %s", this->device_id_.c_str());
  ESP_LOGCONFIG(TAG_SETTING, "  Reading: %s", this->reading_name_().c_str());
}

void IOHomeHeaterSettingNumber::on_write_report_(const HeaterWriteReport &report) {
  this->setting_.take_report(report);
  if (report.kind != HeaterWriteReportKind::STEP || report.result != HeaterWriteStepResult::NOT_ACKNOWLEDGED)
    return;
  // %g: a fraction shows as asked (-2.5) and a whole value without decimals.
  ESP_LOGW(TAG_SETTING, "Device %s: %s %g was not written", this->device_id_.c_str(), this->reading_name_().c_str(),
           static_cast<double>(report.step.value));
}

void IOHomeHeaterSettingNumber::dump_config() {
  ESP_LOGCONFIG(TAG_SETTING, "IO-Homecontrol Heater Setting Number:");
  ESP_LOGCONFIG(TAG_SETTING, "  Device ID: %s", this->device_id_.c_str());
  ESP_LOGCONFIG(TAG_SETTING, "  Reading: %s", this->reading_name_().c_str());
}

void IOHomeHeaterSettingSelect::setup() {
  // As for the switch: ESPHome cannot take a select back to unknown, so no requested value is shown on one that has no
  // reading.
  this->setting_.bind(this->device_port_, this->device_id_,
                      {.confirmed = [this](const IoDevice &dev) { return this->shown_name_(dev); },
                       .answers = [this](const IoDevice &dev) { return reading_answers(dev, this->reading_); },
                       .publish = [this](const std::string &name) { this->publish_state(name); },
                       .publish_no_value = {}});
  this->register_companion_binding_([this](const IoDevice &dev) { this->setting_.take_update(dev); });
  this->writes_.follow(this->heating_port_,
                       [this](const HeaterWriteReport &report) { this->on_write_report_(report); });
}

std::optional<std::string> IOHomeHeaterSettingSelect::shown_name_(const IoDevice &dev) {
  // Shown only from a reply, as the name the row gives the code the heater holds; a select with no reading yet keeps
  // its unknown state, and a code the row does not name leaves the state as it was and is logged once.
  const DeviceReadingRow *row = find_device_reading(this->reading_.reading);
  const std::optional<float> value = this->reading_value_(dev);
  if (row == nullptr || row->value_name == nullptr || !value || !value_is_bounded_integer(*value, UINT8_MAX))
    return std::nullopt;
  const auto code = static_cast<uint8_t>(*value);
  if (const char *name = row->value_name(code); name != nullptr) {
    this->unnamed_code_.reset();
    return std::string(name);
  }
  if (this->unnamed_code_ != code) {
    this->unnamed_code_ = code;
    ESP_LOGW(TAG_SETTING, "Device %s: %s holds %u, which is none of the options: the select does not show it",
             this->device_id_.c_str(), this->reading_name_().c_str(), static_cast<unsigned>(code));
  }
  return std::nullopt;
}

void IOHomeHeaterSettingSelect::control(const std::string &value) {
  if (this->heating_port_ == nullptr)
    return;
  const DeviceReadingRow *row = find_device_reading(this->reading_.reading);
  const std::optional<uint8_t> code =
      row != nullptr && row->value_for_name != nullptr ? row->value_for_name(value) : std::nullopt;
  if (!code) {
    ESP_LOGW(TAG_SETTING, "Device %s: %s has no option '%s'", this->device_id_.c_str(), this->reading_name_().c_str(),
             value.c_str());
    return;
  }
  // The reading's write row judges the code and the hub reads the register back after an acknowledged write; the
  // read-back updates the device's readings, and the companion binding above publishes it.
  this->setting_.queue(this->writes_, *this->heating_port_,
                       {this->device_id_, {{.target = this->reading_, .value = static_cast<float>(*code)}}}, value);
}

void IOHomeHeaterSettingSelect::on_write_report_(const HeaterWriteReport &report) {
  this->setting_.take_report(report);
  if (report.kind != HeaterWriteReportKind::STEP || report.result != HeaterWriteStepResult::NOT_ACKNOWLEDGED)
    return;
  const DeviceReadingRow *row = find_device_reading(this->reading_.reading);
  const char *name =
      row != nullptr && row->value_name != nullptr && value_is_bounded_integer(report.step.value, UINT8_MAX)
          ? row->value_name(static_cast<uint8_t>(report.step.value))
          : nullptr;
  ESP_LOGW(TAG_SETTING, "Device %s: %s %s was not written", this->device_id_.c_str(), this->reading_name_().c_str(),
           name != nullptr ? name : "value");
}

void IOHomeHeaterSettingSelect::dump_config() {
  ESP_LOGCONFIG(TAG_SETTING, "IO-Homecontrol Heater Setting Select:");
  ESP_LOGCONFIG(TAG_SETTING, "  Device ID: %s", this->device_id_.c_str());
  ESP_LOGCONFIG(TAG_SETTING, "  Reading: %s", this->reading_name_().c_str());
}

void IOHomeHeaterNightLight::setup() {
  this->register_companion_binding_([this](const IoDevice &dev) { this->on_device_update_(dev); });
  this->writes_.follow(this->heating_port_,
                       [this](const HeaterWriteReport &report) { this->on_write_report_(report); });
}

light::LightTraits IOHomeHeaterNightLight::get_traits() {
  auto traits = light::LightTraits();
  traits.set_supported_color_modes({light::ColorMode::BRIGHTNESS});
  return traits;
}

void IOHomeHeaterNightLight::on_device_update_(const IoDevice &dev) {
  // Shown only from a reply: a light with no reading yet keeps its unknown state.
  const std::optional<float> light = reading_value(dev, DeviceReading::NIGHT_LIGHT);
  if (this->state_ == nullptr || this->writing_ || !light)
    return;
  const bool on = *light != 0.0F;
  // A brightness of 0 (or none read yet) says nothing about the level the light comes on at: keep the
  // one shown.
  const std::optional<float> percent = reading_value(dev, DeviceReading::NIGHT_LIGHT_BRIGHTNESS);
  const float brightness = percent && *percent > 0.0F ? *percent / static_cast<float>(HEATING_NIGHT_LIGHT_PERCENT_MAX)
                                                      : this->state_->remote_values.get_brightness();
  this->gate_.publish(this->state_, on, brightness);
}

void IOHomeHeaterNightLight::on_write_report_(const HeaterWriteReport &report) {
  if (report.kind == HeaterWriteReportKind::STEP) {
    const auto *fn = std::get_if<DeviceRegister>(&report.step.target);
    const IoDevice *dev = this->device_port_ != nullptr ? this->device_port_->get_device(this->device_id_) : nullptr;
    // Acknowledged or not, the brightness went out, and its read-back comes after this report: the heater's level is
    // unknown until the reading is answered again.
    if (dev != nullptr && fn != nullptr && *fn == DeviceRegister::NIGHT_LIGHT_BRIGHTNESS &&
        report.result != HeaterWriteStepResult::NOT_SENT)
      this->answers_at_brightness_write_ = reading_answers(*dev, DeviceReading::NIGHT_LIGHT_BRIGHTNESS);
    if (report.result == HeaterWriteStepResult::NOT_ACKNOWLEDGED) {
      ESP_LOGW(TAG_NIGHT_LIGHT, "Device %s: %s %.0f%s was not acknowledged", this->device_id_.c_str(),
               fn != nullptr ? device_register_name(*fn) : "write", static_cast<double>(report.step.value),
               fn != nullptr && *fn == DeviceRegister::NIGHT_LIGHT_BRIGHTNESS ? "%" : "");
    }
    return;
  }
  if (report.kind == HeaterWriteReportKind::STEP_OVER)
    return;
  // A request is over, run or not. The light shows what the heater holds, once, when every request of its own is: a
  // write the heater did not acknowledge is not read back, so that is the heater's last reading again.
  this->writing_ = this->writes_.waiting();
  if (this->writing_)
    return;
  this->brightness_on_its_way_ = false;
  if (this->device_port_ == nullptr)
    return;
  if (const IoDevice *dev = this->device_port_->get_device(this->device_id_); dev != nullptr)
    this->on_device_update_(*dev);
}

void IOHomeHeaterNightLight::write_state(light::LightState *state) {
  if (!this->gate_.should_send(state))
    return;
  if (this->heating_port_ == nullptr || this->device_port_ == nullptr)
    return;

  const bool on = state->current_values.is_on();
  HeaterWriteRequest request{this->device_id_, {}};
  if (on) {
    // The raw brightness, not current_values_as_brightness(): that one applies gamma_correct, meant for a
    // PWM output, and would send a different percentage than the one the user picked.
    const uint8_t percent = std::clamp<uint8_t>(detail::round_percent(state->current_values.get_brightness()),
                                                NIGHT_LIGHT_MIN_ON_PERCENT, HEATING_NIGHT_LIGHT_PERCENT_MAX);
    const IoDevice *dev = this->device_port_->get_device(this->device_id_);
    // Compared as the percentage Home Assistant shows, not as the register value: the panel's own levels
    // (100, 1000) fall between two whole percentages, and switching on at the brightness shown must not
    // move the heater off its level.
    const std::optional<float> held =
        dev != nullptr ? reading_value(*dev, DeviceReading::NIGHT_LIGHT_BRIGHTNESS) : std::nullopt;
    const bool holds_percent =
        held && *held > 0.0F &&
        detail::round_percent(*held / static_cast<float>(HEATING_NIGHT_LIGHT_PERCENT_MAX)) == percent;
    // While a brightness of the light's own is on its way, or went out and was not read back yet, the reading may not
    // be what the heater holds: going back to it is written too, as the exact level the heater reported.
    const bool not_read_back =
        dev != nullptr && this->answers_at_brightness_write_ &&
        *this->answers_at_brightness_write_ == reading_answers(*dev, DeviceReading::NIGHT_LIGHT_BRIGHTNESS);
    if (!holds_percent || this->brightness_on_its_way_ || not_read_back) {
      request.steps.push_back({.target = DeviceRegister::NIGHT_LIGHT_BRIGHTNESS,
                               .value = holds_percent ? *held : static_cast<float>(percent),
                               .read_back = true});
      this->brightness_on_its_way_ = true;
    }
  }
  // On/off is queued even when the brightness write fails: switching the light is what the user asked.
  request.steps.push_back({.target = DeviceRegister::NIGHT_LIGHT, .value = on ? 1.0F : 0.0F, .read_back = true});

  // The hub writes the steps and reads each acknowledged one back; what the heater then holds is shown once, from the
  // report that ends the request, not one reading at a time.
  this->writing_ = true;
  this->writes_.queue(*this->heating_port_, request);
  this->writing_ = this->writes_.waiting();
}

void IOHomeHeaterNightLight::dump_config() {
  ESP_LOGCONFIG(TAG_NIGHT_LIGHT, "IO-Homecontrol Heater Night Light:");
  ESP_LOGCONFIG(TAG_NIGHT_LIGHT, "  Device ID: %s", this->device_id_.c_str());
}

}  // namespace home_io_control
}  // namespace esphome
