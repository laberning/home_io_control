/// @file platform_climate.cpp
/// @brief Experimental climate entity for IO-Homecontrol heaters, driven by a heating profile.
/// @ingroup hioc_platforms

#include "platform_climate.h"

#include "entity_helpers.h"
#include "proto_device_kinds.h"
#include "device_types.h"
#include "status_poll_policy.h"

#include "esphome/core/log.h"

#include <algorithm>
#include <iterator>
#include <cinttypes>
#include <cmath>
#include <optional>
#include <string>
#include <variant>

namespace esphome {
namespace home_io_control {

static const char *const TAG = "home_io_control.climate";

namespace {

/// @brief Profile HVAC mode <-> ESPHome climate mode. The single place this correspondence is defined.
struct ClimateModeMapping {
  HeatingHvacMode hvac;
  climate::ClimateMode climate_mode;
};
constexpr ClimateModeMapping CLIMATE_MODE_MAP[] = {
    {HeatingHvacMode::OFF, climate::CLIMATE_MODE_OFF},
    {HeatingHvacMode::HEAT, climate::CLIMATE_MODE_HEAT},
    {HeatingHvacMode::AUTO, climate::CLIMATE_MODE_AUTO},
};

/// @brief Profile standard preset <-> ESPHome preset. Custom presets are named by the profile.
struct ClimatePresetMapping {
  HeatingPresetId id;
  climate::ClimatePreset preset;
};
constexpr ClimatePresetMapping CLIMATE_PRESET_MAP[] = {
    {HeatingPresetId::NONE, climate::CLIMATE_PRESET_NONE},       {HeatingPresetId::AWAY, climate::CLIMATE_PRESET_AWAY},
    {HeatingPresetId::COMFORT, climate::CLIMATE_PRESET_COMFORT}, {HeatingPresetId::ECO, climate::CLIMATE_PRESET_ECO},
    {HeatingPresetId::BOOST, climate::CLIMATE_PRESET_BOOST},
};

/// @brief UI target-temperature step. The wire carries 0.1 C (encode_heating_write() encodes a
/// 16-bit tenths-of-a-degree setpoint); 0.5 C is a UI-only choice for a sane thermostat card.
constexpr float CLIMATE_TARGET_TEMP_STEP_C = 0.5F;

climate::ClimateMode to_climate_mode(HeatingHvacMode hvac) {
  for (const auto &mapping : CLIMATE_MODE_MAP) {
    if (mapping.hvac == hvac)
      return mapping.climate_mode;
  }
  return climate::CLIMATE_MODE_OFF;
}

climate::ClimateAction to_climate_action(HeatingAction action) {
  switch (action) {
    case HeatingAction::HEATING:
      return climate::CLIMATE_ACTION_HEATING;
    case HeatingAction::IDLE:
      return climate::CLIMATE_ACTION_IDLE;
    case HeatingAction::OFF:
      break;
  }
  return climate::CLIMATE_ACTION_OFF;
}

/// @return The ESPHome preset of a standard profile preset; CLIMATE_PRESET_NONE for a custom one.
climate::ClimatePreset to_climate_preset(HeatingPresetId id) {
  for (const auto &mapping : CLIMATE_PRESET_MAP) {
    if (mapping.id == id)
      return mapping.preset;
  }
  return climate::CLIMATE_PRESET_NONE;
}

/// @param[out] hvac The profile mode of an ESPHome mode.
/// @return false for a mode no profile offers (cool, dry, fan only, heat/cool).
bool to_hvac_mode(climate::ClimateMode mode, HeatingHvacMode &hvac) {
  for (const auto &mapping : CLIMATE_MODE_MAP) {
    if (mapping.climate_mode == mode) {
      hvac = mapping.hvac;
      return true;
    }
  }
  return false;
}

/// @param[out] id The profile preset of an ESPHome standard preset.
/// @return false for a preset no profile offers.
bool to_preset_id(climate::ClimatePreset preset, HeatingPresetId &id) {
  for (const auto &mapping : CLIMATE_PRESET_MAP) {
    if (mapping.preset == preset) {
      id = mapping.id;
      return true;
    }
  }
  return false;
}

/// @brief Add the step of the call's custom preset, if the profile offers one of that name.
/// @details The step carries the profile's own entry: its name lives as long as the firmware, the call's text does not.
///          A name the profile does not offer is no request.
void add_custom_preset_step(const HeatingProfile &profile, const climate::ClimateCall &call,
                            HeaterWriteRequest &request) {
  if (!call.has_custom_preset())
    return;
  const std::string custom = std::string(call.get_custom_preset());
  for (const HeatingPresetEntry &entry : profile.presets) {
    if (entry.id == HeatingPresetId::CUSTOM && entry.custom_name != nullptr && custom == entry.custom_name) {
      request.steps.push_back(
          {.target = HeatingWriteRequest{
               .kind = HeatingWriteKind::PRESET, .preset = HeatingPresetId::CUSTOM, .custom_name = entry.custom_name}});
      return;
    }
  }
}

/// @brief Add the step of the call's standard preset; "none" selects the profile's NONE entry where it has one.
void add_preset_step(const climate::ClimateCall &call, HeaterWriteRequest &request) {
  const auto &preset_opt = call.get_preset();
  if (!preset_opt.has_value())
    return;
  HeatingPresetId id{};
  if (!to_preset_id(*preset_opt, id))
    return;
  request.steps.push_back({.target = HeatingWriteRequest{.kind = HeatingWriteKind::PRESET, .preset = id}});
}

/// @brief Add the step of the call's target temperature, if it has one.
void add_target_step(const climate::ClimateCall &call, HeaterWriteRequest &request) {
  const auto &target_opt = call.get_target_temperature();
  if (!target_opt.has_value())
    return;
  request.steps.push_back({.target = HeatingWriteRequest{.kind = HeatingWriteKind::TARGET, .target_c = *target_opt}});
}

/// @return How often the readings were answered, added up: it differs once one of them was taken again.
uint32_t answers_of(const IoDevice &dev, const HeatingAnswerReadings &readings) {
  uint32_t answers = 0;
  for (const DeviceReading reading : readings) {
    if (reading != DeviceReading::COUNT)
      answers += reading_answers(dev, reading);
  }
  return answers;
}

}  // namespace

template<typename T>
bool IOHomeClimate::follow_field_(CardRequest<T> &field, const T &confirmed, const HeaterWriteReport &report) {
  if (!field.value.concerns(report))
    return false;
  const IoDevice *dev = this->device_port_ != nullptr ? this->device_port_->get_device(this->device_id_) : nullptr;
  const bool accepted = report.kind == HeaterWriteReportKind::STEP && report.result == HeaterWriteStepResult::ACCEPTED;
  const auto *request = std::get_if<HeatingWriteRequest>(&report.step.target);
  if (accepted && request != nullptr && report.profile != nullptr && dev != nullptr)
    field.readings = heating_answer_readings(*report.profile, *dev, *request, report.plan);
  const bool taken_back = field.value.take_report(report, dev != nullptr ? answers_of(*dev, field.readings) : 0);
  if (!accepted)
    return taken_back;
  // Two accepted values have nothing to wait for: one the confirmed card holds already (a heater nothing was read from
  // yet: the card took the command), which would otherwise outlive a later command that changes this field too, and one
  // that no reading ever answers.
  const std::optional<T> &requested = field.value.value();
  const bool confirmed_already = requested && detail::same_shown(confirmed, *requested);
  if (!confirmed_already &&
      std::ranges::any_of(field.readings, [](DeviceReading r) { return r != DeviceReading::COUNT; }))
    return false;
  field.value.end();
  return !confirmed_already;
}

bool IOHomeClimate::follow_report_(const HeaterWriteReport &report) {
  bool ended = this->follow_field_(this->wanted_mode_, this->card_.mode, report);
  ended |= this->follow_field_(this->wanted_preset_, this->card_.preset_index, report);
  ended |= this->follow_field_(this->wanted_target_, this->card_.target_c, report);
  return ended;
}

bool IOHomeClimate::follow_readings_(const IoDevice &dev) {
  bool ended = this->wanted_mode_.value.take_reading(answers_of(dev, this->wanted_mode_.readings));
  ended |= this->wanted_preset_.value.take_reading(answers_of(dev, this->wanted_preset_.readings));
  ended |= this->wanted_target_.value.take_reading(answers_of(dev, this->wanted_target_.readings));
  return ended;
}

HeatingCardState IOHomeClimate::shown_card_() const {
  HeatingCardState card = this->card_;
  card.mode = this->wanted_mode_.value.value().value_or(card.mode);
  card.preset_index = this->wanted_preset_.value.value().value_or(card.preset_index);
  card.target_c = this->wanted_target_.value.value().value_or(card.target_c);
  return card;
}

void IOHomeClimate::publish_card_(const HeatingProfile &profile) {
  this->show_card_(profile);
  const HeatingCardState shown = this->shown_card_();
  // Without requested values every call publishes: each caller has its own reason to (ADR 0179).
  if (!detail::shows_requested_values(this->device_port_, this->device_id_) || !this->published_ ||
      !shown.shows_same_as(*this->published_)) {
    // Kept first: an automation on the published state may command the card again from inside the call.
    this->published_ = shown;
    this->publish_state();
  }
}

const HeatingProfile *IOHomeClimate::profile_() const {
  if (this->device_type_ != DeviceType::UNKNOWN)
    return find_heating_profile(this->device_type_, this->subtype_, this->model_);
  // Declared without a type: use the one the hub has learned from the device since.
  const IoDevice *dev = this->device_port_ != nullptr ? this->device_port_->get_device(this->device_id_) : nullptr;
  return dev != nullptr ? find_heating_profile(*dev) : nullptr;
}

void IOHomeClimate::setup() {
  // Device gating, the single predicate. A known device this entity cannot drive (a non-climate
  // type, or a heater kind without a profile) is a configuration mistake, so fail it loudly rather
  // than let every command be rejected downstream. An UNKNOWN type is left to pass through: discovery
  // may still resolve it to a climate type, exactly as the other platforms tolerate unknown bindings.
  // This runs BEFORE register_device_binding_() so a misconfigured binding never injects a device
  // into the hub registry and never leaves a live callback on a failed entity.
  if (this->reject_undrivable_kind_(TAG, device_supports_climate_control(this->device_type_, this->subtype_),
                                    "which has no heating profile, so this climate entity cannot drive it")) {
    this->mark_failed();
    return;
  }

  // The initial poll reads the heater (HubDevicePort::queue_request_device_status()), so the card
  // shows measured values from the first minute instead of nothing.
  this->register_device_binding_(this, DeviceCapabilityClass::CLIMATE,
                                 [this](const IoDevice &dev) { this->on_device_update_(dev); });
  this->writes_.follow(this->heating_port_,
                       [this](const HeaterWriteReport &report) { this->on_write_report_(report); });

  if (this->has_range_)
    this->heating_port_->set_device_temperature_range(this->device_id_, this->range_min_c_, this->range_max_c_);

  this->enable_asked_readings_();

  if (this->sync_clock_)
    this->heating_port_->enable_clock_sync(this->device_id_);

  // Custom presets are registered on the entity and referenced by the traits; IO's program mode,
  // the comfort offsets and the secured level have no standard preset.
  if (const HeatingProfile *profile = this->profile_(); profile != nullptr) {
    this->card_ = initial_heating_card(*profile, this->range_min_c_, this->range_max_c_);
    for (const HeatingPresetEntry &entry : profile->presets) {
      if (entry.id == HeatingPresetId::CUSTOM)
        this->custom_presets_.push_back(entry.custom_name);
    }
    this->set_supported_custom_presets(this->custom_presets_);
  }
}

climate::ClimateTraits IOHomeClimate::traits() {
  climate::ClimateTraits traits;
  const HeatingProfile *profile = this->profile_();
  if (profile == nullptr) {
    // Type not known yet: the one mode every heater has.
    traits.add_supported_mode(climate::CLIMATE_MODE_OFF);
    return traits;
  }

  // Both are filled only from a polled reply (reduce_heating_card()): a card that advertises them
  // shows an empty value until the first poll lands, which is the honest state.
  if (profile->features.current_temperature)
    traits.add_feature_flags(climate::CLIMATE_SUPPORTS_CURRENT_TEMPERATURE);
  if (profile->features.action)
    traits.add_feature_flags(climate::CLIMATE_SUPPORTS_ACTION);
  for (const HeatingModeEntry &entry : profile->modes)
    traits.add_supported_mode(to_climate_mode(entry.hvac));
  for (const HeatingPresetEntry &entry : profile->presets) {
    if (entry.id != HeatingPresetId::CUSTOM)
      traits.add_supported_preset(to_climate_preset(entry.id));
  }
  // The profile's lowest target up to the heater's own maximum setpoint once read, never past what the
  // setpoint register accepts.
  if (profile->features.target_temperature) {
    traits.set_visual_min_temperature(heating_card_range(*profile, this->range_min_c_, this->range_max_c_).min_c);
    traits.set_visual_max_temperature(this->card_.max_target_c);
    traits.set_visual_target_temperature_step(CLIMATE_TARGET_TEMP_STEP_C);
  }
  return traits;
}

void IOHomeClimate::control(const climate::ClimateCall &call) {
  const HeatingProfile *profile = this->profile_();
  if (profile == nullptr) {
    ESP_LOGW(TAG, "Device %s: type not known yet, ignoring the request", this->device_id_.c_str());
    return;
  }
  if (this->heating_port_ == nullptr)
    return;
  // One step for each field of the call, in the order mode, custom preset, preset, target. Each step is independent: a
  // write the heater does not accept leaves that field's state in place and does not block the others. What each
  // becomes on the air is the controller's to plan, from what the heater then says it runs (ADR 0143).
  HeaterWriteRequest request{this->device_id_, {}};
  this->add_mode_step_(call, request);
  add_custom_preset_step(*profile, call, request);
  add_preset_step(call, request);
  add_target_step(call, request);
  if (request.steps.empty())
    return;
  // The card shows each asked field at once (ADR 0179). Taken after the steps
  // were built, so a mode and a target of one call go out as they always have.
  const bool optimistic = detail::shows_requested_values(this->device_port_, this->device_id_);
  if (optimistic) {
    for (const HeaterWriteStep &step : request.steps)
      this->request_field_(*profile, step);
  }
  const uint32_t ticket = this->writes_.queue(*this->heating_port_, request);
  if (optimistic) {
    this->wanted_mode_.value.queued(ticket);
    this->wanted_preset_.value.queued(ticket);
    this->wanted_target_.value.queued(ticket);
    this->publish_card_(*profile);
  }
}

void IOHomeClimate::request_field_(const HeatingProfile &profile, const HeaterWriteStep &step) {
  const auto &request = std::get<HeatingWriteRequest>(step.target);
  switch (request.kind) {
    case HeatingWriteKind::MODE:
      this->wanted_mode_.value.request(request.hvac, step);
      return;
    case HeatingWriteKind::PRESET:
      // A preset the profile does not offer is not sent, so it is not shown either.
      if (const int8_t index = heating_preset_index(profile, request); index >= 0)
        this->wanted_preset_.value.request(index, step);
      return;
    case HeatingWriteKind::TARGET:
      this->wanted_target_.value.request(request.target_c, step);
      return;
  }
}

void IOHomeClimate::add_mode_step_(const climate::ClimateCall &call, HeaterWriteRequest &request) const {
  const auto &mode_opt = call.get_mode();
  if (!mode_opt.has_value())
    return;
  HeatingHvacMode hvac{};
  if (!to_hvac_mode(*mode_opt, hvac))
    return;
  // A mode that sends the target (HEATING_MP_FROM_TARGET) sends the one the card shows now, a requested one included:
  // with the confirmed one, a mode chosen right after a new target would undo it (ADR 0179).
  request.steps.push_back(
      {.target = HeatingWriteRequest{
           .kind = HeatingWriteKind::MODE, .hvac = hvac, .shown_target_c = this->shown_card_().target_c}});
}

void IOHomeClimate::on_write_report_(const HeaterWriteReport &report) {
  const HeatingProfile *profile = this->profile_();
  const auto *request = std::get_if<HeatingWriteRequest>(&report.step.target);
  if (profile == nullptr)
    return;
  switch (report.kind) {
    case HeaterWriteReportKind::STEP:
      // The heater accepted the write, and its read-back has not been made: the card takes the command now, so the
      // read-back that notifies next is folded into a card that has it.
      // The command is applied with the profile the plan was made with (the device record's), whose presets the plan's
      // index points into; show_card_() maps the card to the entity's own profile with a bounds check.
      if (request != nullptr && report.result == HeaterWriteStepResult::ACCEPTED && report.profile != nullptr) {
        const HeatingCardCommand command = command_heating_card(*report.profile, *request, report.plan, this->card_);
        this->card_ = command.card;
        this->command_shown_ = command.shown;
      }
      // A field whose step was not accepted shows the confirmed value again, at once.
      if (this->follow_report_(report))
        this->publish_card_(*profile);
      return;
    case HeaterWriteReportKind::STEP_OVER: {
      if (request == nullptr || report.result != HeaterWriteStepResult::ACCEPTED)
        return;
      // An override the read-back did not confirm (refused, or the read-back got no reply) leaves the card as the
      // heater's own reading made it, which a read-back publishes only when it changes the card. Home Assistant still
      // shows the value that was typed, so publish the heater's.
      if (report.plan.temporary_override && !heating_override_taken(request->target_c, this->card_.target_c)) {
        this->publish_card_(*profile);
        this->command_shown_ = false;
        return;
      }
      // A mode or target written to a register is read back, and a read-back that made the card observed publishes
      // itself. A preset publishes with the command, as it always has.
      const bool read_back_publishes = report.plan.read_back && request->kind != HeatingWriteKind::PRESET;
      const bool advanced = read_back_publishes ? this->command_shown_ && !this->card_.observed : this->command_shown_;
      this->card_advanced_ = this->card_advanced_ || advanced;
      this->command_shown_ = false;
      return;
    }
    case HeaterWriteReportKind::DONE:
      // One publish for everything the request showed.
      if (this->card_advanced_) {
        this->publish_card_(*profile);
      } else {
        this->show_card_(*profile);
      }
      this->card_advanced_ = false;
      return;
    case HeaterWriteReportKind::DROPPED:
      // A dropped request never ran and showed nothing of its own. It can be reported while another request of this
      // entity runs (an automation on a state that one published queued a newer one), so it leaves that one's state
      // to that one's end. A requested value of this request that none has replaced goes.
      if (this->follow_report_(report))
        this->publish_card_(*profile);
      return;
  }
}

void IOHomeClimate::show_card_(const HeatingProfile &profile) {
  const HeatingCardState card = this->shown_card_();
  this->mode = to_climate_mode(card.mode);
  this->current_temperature = card.current_c;
  this->target_temperature = card.target_c;
  this->action = to_climate_action(card.action);
  // The readings and the commands are folded with the device record's profile and shown with the entity's; should a
  // misdeclared type or a pairing make the two differ, an index from one must never read past the other's list.
  const bool known_index = card.preset_index >= 0 && static_cast<size_t>(card.preset_index) < profile.presets.size();
  const HeatingPresetEntry *shown = known_index ? &profile.presets[card.preset_index] : nullptr;
  if (shown != nullptr && shown->id == HeatingPresetId::CUSTOM) {
    if (!this->has_custom_preset() || this->get_custom_preset() != shown->custom_name)
      this->set_custom_preset_(shown->custom_name);
    return;
  }
  this->clear_custom_preset_();
  if (shown != nullptr) {
    this->preset = to_climate_preset(shown->id);
  } else {
    this->preset.reset();
  }
}

void IOHomeClimate::on_device_update_(const IoDevice &dev) {
  const HeatingProfile *profile = find_heating_profile(dev);
  if (profile == nullptr)
    return;
  const HeatingCardState next = reduce_heating_card(*profile, dev, this->card_);
  const bool changed = !next.shows_same_as(this->card_);
  this->card_ = next;
  const bool ended = this->follow_readings_(dev);
  if (changed || ended) {
    this->publish_card_(*profile);
  } else {
    this->show_card_(*profile);
  }
}

void IOHomeClimate::dump_config() {
  LOG_CLIMATE("", "IO-Homecontrol Climate", this);
  ESP_LOGCONFIG(TAG, "  Device ID: %s", this->device_id_.c_str());
  const HeatingProfile *profile = this->profile_();
  ESP_LOGCONFIG(TAG, "  Target temperature range: %.1f-%.1f C (maximum from the heater once read)",
                profile != nullptr ? heating_card_range(*profile, this->range_min_c_, this->range_max_c_).min_c
                                   : this->range_min_c_,
                this->card_.max_target_c);
  this->log_poll_interval_config_(TAG, heater_poll_interval_ms);
  if (const DeviceTypeInfo *model = find_device_model_info(this->device_type_, this->subtype_, this->model_))
    ESP_LOGCONFIG(TAG, "  Model: %s", model->name);
  // The register profiles have run on hardware all the way: an Atlantic AGILIA IO radiator (issue #165) and an
  // Atlantic Adelis towel dryer (issue #202). The heating-level profile has run on a Thermor pilot-wire
  // interface (issue #228): every level but Boost, which the interface ignores.
  const char *status = "experimental, untested on hardware";
  switch (heating_hardware_status(this->profile_())) {
    case HeatingHardwareStatus::WRITES_EXPERIMENTAL:
      status = "readings and setpoint confirmed on hardware; mode and preset writes experimental";
      break;
    case HeatingHardwareStatus::LEVELS_CONFIRMED:
      status = "levels confirmed on hardware except Boost; no level read-back";
      break;
    case HeatingHardwareStatus::CONFIRMED:
      status = "confirmed on hardware (setpoint, mode, presets, read-back)";
      break;
    case HeatingHardwareStatus::UNVALIDATED:
      break;
  }
  ESP_LOGCONFIG(TAG, "  Status: %s", status);
}

// === IOHomeBoilerClimate ===

namespace {

/// @brief A boiler's heating mode, the card mode it shows as, and whether choosing that card mode writes it.
struct BoilerModeCard {
  BoilerHeatingMode mode;
  HeatingHvacMode hvac;
  bool writes;  ///< The mode the card writes for @ref hvac; exactly one row per card mode.
};
/// Every mode the boiler reports has a row, so the card never keeps a stale mode, also after a restart. The read-only
/// modes show as heat (manual), auto (external scheduling, auto) and off (absence). \todo The read-only rows rest on
/// the boiler owner's table in issue #281; a zone in one of them has not been shown on the card yet.
constexpr BoilerModeCard BOILER_MODE_CARDS[] = {
    {BoilerHeatingMode::STOP, HeatingHvacMode::OFF, true},
    {BoilerHeatingMode::COMFORT, HeatingHvacMode::HEAT, true},
    {BoilerHeatingMode::ECO, HeatingHvacMode::HEAT, false},
    {BoilerHeatingMode::INTERNAL_SCHEDULING, HeatingHvacMode::AUTO, true},
    {BoilerHeatingMode::MANUAL, HeatingHvacMode::HEAT, false},
    {BoilerHeatingMode::EXTERNAL_SCHEDULING, HeatingHvacMode::AUTO, false},
    {BoilerHeatingMode::AUTO, HeatingHvacMode::AUTO, false},
    {BoilerHeatingMode::ABSENCE, HeatingHvacMode::OFF, false},
};

}  // namespace

void IOHomeBoilerClimate::setup() {
  this->confirmed_mode_ = this->mode;
  this->confirmed_target_c_ = this->target_temperature;
  this->register_companion_binding_([this](const IoDevice &dev) { this->on_device_update_(dev); });
  this->writes_.follow(this->heating_port_,
                       [this](const HeaterWriteReport &report) { this->on_write_report_(report); });
}

void IOHomeBoilerClimate::on_write_report_(const HeaterWriteReport &report) {
  const IoDevice *dev = this->device_port_ != nullptr ? this->device_port_->get_device(this->device_id_) : nullptr;
  // A device that is gone answers nothing; its steps are reported as not sent and take the values back.
  const auto answers = [this, dev](DeviceReading reading) -> uint32_t {
    return dev != nullptr ? reading_answers(*dev, {reading, this->zone_}) : 0;
  };
  bool taken_back = this->wanted_mode_.take_report(report, answers(DeviceReading::BOILER_HEATING_MODE));
  taken_back |= this->wanted_target_.take_report(report, answers(DeviceReading::ATLANTIC_HEATING_TARGET));
  if (taken_back && this->apply_shown_())
    this->publish_state();
  // Without requested values Home Assistant shows what was asked until the entity publishes, so it publishes once when
  // the request is done; the boiler's answer follows with the read-backs.
  if (report.kind == HeaterWriteReportKind::DONE && (dev == nullptr || !dev->optimistic_state))
    this->publish_state();
}

bool IOHomeBoilerClimate::apply_shown_() {
  bool changed = false;
  const climate::ClimateMode shown_mode = this->wanted_mode_.value().value_or(this->confirmed_mode_);
  if (shown_mode != this->mode) {
    this->mode = shown_mode;
    changed = true;
  }
  const float shown_target_c = this->wanted_target_.value().value_or(this->confirmed_target_c_);
  if (detail::reading_changed(this->target_temperature, shown_target_c)) {
    this->target_temperature = shown_target_c;
    changed = true;
  }
  return changed;
}

climate::ClimateTraits IOHomeBoilerClimate::traits() {
  climate::ClimateTraits traits;
  traits.add_feature_flags(climate::CLIMATE_SUPPORTS_CURRENT_TEMPERATURE);
  for (const HeatingHvacMode mode : {HeatingHvacMode::OFF, HeatingHvacMode::HEAT, HeatingHvacMode::AUTO})
    traits.add_supported_mode(to_climate_mode(mode));
  traits.set_visual_min_temperature(ATLANTIC_HEATING_TARGET_MIN_C);
  traits.set_visual_max_temperature(ATLANTIC_HEATING_TARGET_MAX_C);
  traits.set_visual_target_temperature_step(CLIMATE_TARGET_TEMP_STEP_C);
  return traits;
}

void IOHomeBoilerClimate::control(const climate::ClimateCall &call) {
  if (this->heating_port_ == nullptr)
    return;
  HeaterWriteRequest request{this->device_id_, {}};
  HeatingHvacMode hvac{};
  if (call.get_mode().has_value() && to_hvac_mode(*call.get_mode(), hvac)) {
    const auto *entry =
        std::ranges::find_if(BOILER_MODE_CARDS, [hvac](const BoilerModeCard &e) { return e.writes && e.hvac == hvac; });
    if (entry != std::end(BOILER_MODE_CARDS)) {
      request.steps.push_back({.target = ReadingRef{DeviceReading::BOILER_HEATING_MODE, this->zone_},
                               .value = static_cast<float>(entry->mode)});
    }
  }
  if (call.get_target_temperature().has_value()) {
    request.steps.push_back({.target = ReadingRef{DeviceReading::BOILER_OVERRIDE_TARGET, this->zone_},
                             .value = *call.get_target_temperature()});
    // The start only after the target was taken: an override to a target that was lost runs the boiler's old one.
    request.steps.push_back({.target = ReadingRef{DeviceReading::BOILER_OVERRIDE, this->zone_},
                             .value = 1.0F,
                             .condition = HeaterWriteCondition::PREVIOUS_STEP_ACCEPTED});
  }
  if (request.steps.empty())
    return;
  // The card shows the asked mode and target at once (ADR 0179). The target takes effect with the override's start, so
  // that step, the request's last, decides it.
  const bool optimistic = detail::shows_requested_values(this->device_port_, this->device_id_);
  if (optimistic) {
    const auto asked_mode = call.get_mode();
    for (const HeaterWriteStep &step : request.steps) {
      if (asked_mode.has_value() &&
          std::get<ReadingRef>(step.target) == ReadingRef{DeviceReading::BOILER_HEATING_MODE, this->zone_})
        this->wanted_mode_.request(*asked_mode, step);
    }
    if (call.get_target_temperature().has_value())
      this->wanted_target_.request(*call.get_target_temperature(), request.steps.back());
  }
  const uint32_t ticket = this->writes_.queue(*this->heating_port_, request);
  if (optimistic) {
    this->wanted_mode_.queued(ticket);
    this->wanted_target_.queued(ticket);
    if (this->apply_shown_())
      this->publish_state();
  }
}

void IOHomeBoilerClimate::on_device_update_(const IoDevice &dev) {
  this->wanted_mode_.take_reading(reading_answers(dev, {DeviceReading::BOILER_HEATING_MODE, this->zone_}));
  this->wanted_target_.take_reading(reading_answers(dev, {DeviceReading::ATLANTIC_HEATING_TARGET, this->zone_}));
  bool changed = false;
  const int mode = reading_wire(dev, {DeviceReading::BOILER_HEATING_MODE, this->zone_});
  const auto *entry = std::ranges::find_if(
      BOILER_MODE_CARDS, [mode](const BoilerModeCard &e) { return static_cast<int>(e.mode) == mode; });
  if (entry != std::end(BOILER_MODE_CARDS))
    this->confirmed_mode_ = to_climate_mode(entry->hvac);
  const float current = reading_value(dev, {DeviceReading::ATLANTIC_ZONE_TEMPERATURE, this->zone_}).value_or(NAN);
  if (detail::reading_changed(this->current_temperature, current)) {
    this->current_temperature = current;
    changed = true;
  }
  this->confirmed_target_c_ = reading_value(dev, {DeviceReading::ATLANTIC_HEATING_TARGET, this->zone_}).value_or(NAN);
  changed |= this->apply_shown_();
  if (changed)
    this->publish_state();
}

void IOHomeBoilerClimate::dump_config() {
  LOG_CLIMATE("", "IO-Homecontrol Boiler Climate", this);
  ESP_LOGCONFIG(TAG, "  Device ID: %s", this->device_id_.c_str());
}

}  // namespace home_io_control
}  // namespace esphome
