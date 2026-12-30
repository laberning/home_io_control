#pragma once

/// @file platform_climate.h
/// @brief Experimental climate entity for IO-Homecontrol heaters, driven by a heating profile.
/// @ingroup hioc_platforms
///
/// Maps Home Assistant climate semantics (HVAC mode, target temperature, presets) onto the device's
/// heating profile (device_heating_profiles.h). The profile says what the card offers and how each
/// choice reaches the device: as private registers (device_heating.h, written and read back) or as a heating level or a
/// temperature in the standard EXECUTE. The entity runs no radio work (ADR 0143): it maps ESPHome's call to
/// HeatingWriteRequest steps, queues them as one request (HubHeatingPort::queue_heater_write()) and returns. The hub's
/// heater controller reads what the heater runs where a target needs it, plan_heating_write() decides which of the
/// writes the request becomes, and the controller sends it and reads the register back, reporting when the heater
/// accepted the write and when the step is over. This class has no per-device-type branch; the `heating_control` hub
/// action shares the register send path.
///
/// What the heater confirmed is a HeatingCardState that reduce_heating_card() folds from the readings and
/// command_heating_card() from an accepted command. The hub polls the heater (default every 5 minutes); only a
/// decoded reply changes a reading. After an accepted register write the register is read back; after a level write the
/// hub's settle poll reads the level. Until the first read succeeds the card keeps the last accepted mode, setpoint or
/// preset. The entity reads no profile control path.
///
/// Beside it the entity holds what was asked and not yet answered, a field at a time (RequestedValue, ADR 0179): the
/// card shows the mode, preset and target asked for at once, takes a field back when its write is not accepted, and
/// ends it with the first reading that answers it after the acceptance. Nothing else is predicted, and the device
/// record and the plan of a write never see these values, except that a mode which sends a target sends the one the
/// card shows; the OptimisticState overlay of covers (ADR 0030) stays out of heating. With `optimistic_state: false`
/// the card shows the confirmed state only.
///
/// The register path is confirmed on an Atlantic AGILIA IO radiator: setpoint and mode writes, their
/// read-back, and the poll's room temperature and regulator readings
/// ([issue #165](https://github.com/laberning/home_io_control/issues/165), corpus
/// tests/corpus/captures/exchange/atlantic_agilia_exchange_status_read.yaml).
///
/// The heating-level path is confirmed for every level but Boost on a Thermor pilot-wire interface
/// ([issue #228](https://github.com/laberning/home_io_control/issues/228)); the interface does not
/// report the level, so the card shows the last commanded one.
///
/// @todo The Boost level and the temperature EXECUTE path are unconfirmed on hardware; confirm with a
///       capture from a heater that takes a boost, a heating temperature interface or a heat pump.
///
/// @warning The temperature EXECUTE profiles are untested on hardware. See
///          docs/heating.md.

#include "esphome/components/climate/climate.h"
#include "esphome/core/component.h"
#include "heater_write_request.h"
#include "platform_entity_base.h"
#include "device_readings.h"
#include "device_heating.h"
#include "device_heating_profiles.h"

#include <optional>
#include <vector>

namespace esphome {
namespace home_io_control {

/// @brief Climate entity for IO-Homecontrol heating devices.
/// @ingroup hioc_platforms
///
/// The device-binding setters and setup() registration ritual come from DeviceBoundEntity; the
/// profile-to-ESPHome mapping and the publish-from-readings discipline live here.
class IOHomeClimate : public climate::Climate, public Component, public DeviceBoundEntity {
 public:
  /// @brief Register the entity with the shared hub and schedule the first poll of the heater.
  void setup() override;
  /// @brief Dump configuration to the log.
  void dump_config() override;
  /// @brief Get setup priority (DATA).
  /// @return setup_priority::DATA.
  [[nodiscard]] float get_setup_priority() const override { return setup_priority::DATA; }

  /// @brief Traits from the device's heating profile: its HVAC modes and presets, current temperature
  /// and action where the profile has them, and a target range from HEATING_TEMP_MIN_C to the
  /// heater's own maximum setpoint (HEATING_TEMP_MAX_C until it has been read) at a 0.5 C step. A
  /// device whose type is not known yet gets the off mode only.
  climate::ClimateTraits traits() override;

  /// @brief Apply a Home Assistant climate control request.
  ///
  /// Builds one request with a step for each requested mode, custom preset, preset and target, in that order, queues
  /// it and returns; the hub sends the writes when the radio is free (on_write_report_()). After an accepted register
  /// write the register is read back; what the heater answers is what the entity then shows. The asked fields are shown
  /// and published at once; a write the heater did not accept, or that is not made, takes its field back.
  /// @param call The requested attribute changes.
  void control(const climate::ClimateCall &call) override;

  /// @brief Override the temperature encoding range (YAML `min_temperature:` / `max_temperature:`) of a
  /// heater that carries a temperature in its main parameter; applied to the device in setup().
  /// @param min_c Lower end of the range in degrees Celsius.
  /// @param max_c Upper end of the range.
  void set_temperature_range(float min_c, float max_c) {
    this->range_min_c_ = min_c;
    this->range_max_c_ = max_c;
    this->has_range_ = true;
  }

  /// @brief Ask the hub to keep this heater's clock in step with its time source (`sync_clock: true`, ADR 0144);
  /// applied to the device in setup(). Experimental.
  /// @param enabled true to ask.
  void set_sync_clock(bool enabled) { this->sync_clock_ = enabled; }

 protected:
  /// @brief The device's heating profile: from the declared type, else from the type the hub learned.
  /// @return The profile, or nullptr while the type is unknown.
  [[nodiscard]] const HeatingProfile *profile_() const;

  /// @brief Inbound device-update hook: fold the device's readings into the card and publish when
  /// something it shows changed.
  void on_device_update_(const IoDevice &dev);

  /// @brief Show the card (shown_card_()) through ESPHome's fields: mode, preset or custom preset, action and
  /// temperatures.
  /// @details The one place the card (HeatingCardState, computed by reduce_heating_card() and
  ///          command_heating_card()) meets ESPHome's types.
  /// @param profile The device's profile; it names the presets the card's index selects.
  void show_card_(const HeatingProfile &profile);

  /// The requested value of one card field and the readings that answer it, known once the write was accepted.
  template<typename T> struct CardRequest {
    RequestedValue<T> value;
    HeatingAnswerReadings readings{DeviceReading::COUNT, DeviceReading::COUNT};
  };

  /// @brief Hold what one step of a request asks for.
  void request_field_(const HeatingProfile &profile, const HeaterWriteStep &step);
  /// @brief Hand a report to one field's requested value.
  /// @param field The field.
  /// @param confirmed What the confirmed card has in the field, the reported command included.
  /// @param report The report; one that does not concern the field changes nothing.
  /// @return true when the value ended and the field shows another one now.
  template<typename T> bool follow_field_(CardRequest<T> &field, const T &confirmed, const HeaterWriteReport &report);
  /// @brief follow_field_() for every field. @return true when a field shows another value now.
  bool follow_report_(const HeaterWriteReport &report);
  /// @brief End the requested values whose field was read since its acceptance. @return true when one ended.
  bool follow_readings_(const IoDevice &dev);
  /// @return The confirmed card with the requested values in their fields.
  [[nodiscard]] HeatingCardState shown_card_() const;
  /// @brief show_card_() and publish; with requested values only when the card differs from the one published last.
  void publish_card_(const HeatingProfile &profile);

  /// @brief React to a report of the entity's queued request (ADR 0143).
  /// @details STEP: when the heater accepted the write, the card takes the command (command_heating_card()) from the
  ///          request and plan the report carries, before the read-back. STEP_OVER: after the read-back, an override
  ///          the heater did not take shows the heater's own value and publishes at once; any other step notes whether
  ///          the card advanced. DONE: shows the card and publishes once if any step advanced. DROPPED: nothing, as a
  ///          dropped request showed nothing; it may come while another request of this entity runs. Never queues a
  ///          request.
  /// @param report The report.
  void on_write_report_(const HeaterWriteReport &report);

  /// @brief Add the step of the call's HVAC mode, if it has one the profile can map.
  /// @param call The call.
  /// @param request The request being built.
  void add_mode_step_(const climate::ClimateCall &call, HeaterWriteRequest &request) const;
  HeatingCardState card_;                               ///< What the heater confirmed.
  CardRequest<HeatingHvacMode> wanted_mode_;            ///< The mode asked for.
  CardRequest<int8_t> wanted_preset_;                   ///< The preset asked for, as an index into the profile's.
  CardRequest<float> wanted_target_;                    ///< The target asked for.
  std::optional<HeatingCardState> published_;           ///< The card published last.
  bool sync_clock_{false};                              ///< YAML `sync_clock:`.
  bool has_range_{false};                               ///< YAML overrode the temperature encoding range.
  float range_min_c_{HEATING_TEMPERATURE_RANGE_MIN_C};  ///< YAML `min_temperature:`.
  float range_max_c_{HEATING_TEMPERATURE_RANGE_MAX_C};  ///< YAML `max_temperature:`.
  std::vector<const char *> custom_presets_;            ///< Custom preset names of the profile, registered in setup().
  HeaterWriteFollower writes_;                          ///< The entity's queued requests, counted until each is over.
  bool command_shown_{false};  ///< The command of the step in flight was shown by the card (accepted, not yet over).
  bool card_advanced_{false};  ///< A step of the running request advanced the card; published when it is done.
};

/// @brief Climate entity of an Atlantic boiler's zone, the `climate:` key of the boiler's `sensor:` entry (ADR 0172).
/// @ingroup hioc_platforms
///
/// Built on the boiler's reading rows, not on a heating profile: it shows the zone temperature, the target in force and
/// the heating mode as off (stop, absence), heat (comfort, eco, manual) or auto (internal or external scheduling,
/// auto). A mode writes stop, comfort or internal scheduling, and a target starts an override once the override's
/// target was acknowledged. A write queues one request (HubHeatingPort::queue_heater_write()) and returns. The card
/// shows the asked mode and target at once, takes back one that was not written and otherwise shows what the boiler
/// answered (ADR 0179); with `optimistic_state: false` a command shows once its read-back arrives.
class IOHomeBoilerClimate : public climate::Climate, public Component, public DeviceBoundCompanion {
 public:
  /// @brief Name the zone the card shows and writes (generated code; zone 1 unless set).
  /// @param zone The zone, from 1.
  void set_zone(uint8_t zone) { this->zone_ = zone; }

  /// @brief Subscribe to the boiler's updates and publish what is already known.
  void setup() override;
  /// @brief Dump configuration to the log.
  void dump_config() override;
  /// @brief Get setup priority so the parent hub is available first.
  /// @return setup_priority::DATA.
  [[nodiscard]] float get_setup_priority() const override { return setup_priority::DATA; }

  /// @brief Off, heat and auto, the zone temperature, and a target from 5 to 35 C in steps of 0.5.
  climate::ClimateTraits traits() override;

  /// @brief Queue one request with a step for the call's mode, then the override's target and start for its target.
  /// @param call The requested attribute changes.
  void control(const climate::ClimateCall &call) override;

 protected:
  /// @brief Show the boiler's readings, and publish when a shown field changed. Every heating mode the boiler reports
  /// has a card mode; a value outside them leaves the mode as it was.
  void on_device_update_(const IoDevice &dev);

  /// @brief Take back a requested value whose step was not accepted; with `optimistic_state: false`, publish once when
  /// the request is done.
  void on_write_report_(const HeaterWriteReport &report);

  /// @brief Set mode and target to the requested value where one is held, else the confirmed one.
  /// @return true when a field changed.
  bool apply_shown_();

  climate::ClimateMode confirmed_mode_{climate::CLIMATE_MODE_OFF};  ///< The mode the boiler answered.
  float confirmed_target_c_{NAN};                                   ///< The target in force the boiler answered.
  RequestedValue<climate::ClimateMode> wanted_mode_;
  RequestedValue<float> wanted_target_;

  uint8_t zone_{1};             ///< The zone of the boiler the card is for.
  HeaterWriteFollower writes_;  ///< The entity's queued requests and their reports.
};

}  // namespace home_io_control
}  // namespace esphome
