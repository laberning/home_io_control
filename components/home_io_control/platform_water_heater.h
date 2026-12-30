#pragma once

/// @file platform_water_heater.h
/// @brief Water heater entity for a domestic hot water heater, and its opt-in companions.
/// @ingroup hioc_platforms
///
/// Maps a domestic hot water heater (device_feature::WATER_HEATER, device_dhw.h) onto an ESPHome
/// `water_heater`: water temperature, target temperature and operating mode. The heater's mode row names the modes
/// it has (its `value_name`, ADR 0110), and each name maps to an ESPHome mode (ADR 0068, ADR 0090):
///
/// | Name (register 0x0006) | Heat pump heaters | Electric storage heaters | ESPHome mode |
/// |------------------------|-------------------|--------------------------|--------------|
/// | `auto`                 | 0                 | 0                        | ECO          |
/// | `manual eco on`        | 1                 | (none)                   | HEAT_PUMP    |
/// | `manual eco off`       | 2                 | (none)                   | PERFORMANCE  |
/// | `manual electric`      | (none)            | 2                        | ELECTRIC     |
///
/// Each heater mode takes the ESPHome mode whose Home Assistant meaning fits what heats: automatic adapts to
/// consumption and uses the element as needed (energy saving), manual ECO on heats with the heat pump only,
/// manual ECO off lets the element assist, and the manual mode of an electric storage heater heats with its element.
/// The card offers only the modes the heater's row names.
///
/// OFF is not offered: no heater has been seen reporting an off state.
///
/// In automatic mode the heater chooses its own target, and its display shows none, so the entity publishes
/// no target while the heater reports automatic mode, and a target set then is not sent.
///
/// The hub polls the heater (default every 5 minutes) and this entity publishes from its readings (reading_value(),
/// device_readings.h), which only a decoded reply changes. A command is queued, not sent by the entity: the hub sends
/// it when the radio is free and reports each step. The card shows what was asked at once, beside the confirmed values
/// (ADR 0179): a step the heater did not accept takes its field back, and the first reading of the field after the
/// acceptance replaces it. With `optimistic_state: false` the card shows only the readings, and, until one has
/// arrived, what an accepted step wrote.
///
/// Away mode is part of the entity: Home Assistant's away switch starts and ends the heater's holiday mode
/// (ADR 0081). The heater reports it, and boost, in the operating-mode word the poll reads. While away no target is
/// shown (the heater reports a main parameter of 0, which is no target) and a target set then is logged and dropped.
///
/// The companions show readings the same poll already stores and add no radio traffic. Energy, heat pump running and
/// electric backup running are the generic reading entities (platform_device_readings.h) the codegen builds from the
/// reading mirror; the heating-source text sensor combines the two running readings, and the boost switch shows the
/// boost state of the operating-mode word the poll reads and writes it.
///
/// The readings, the target EXECUTE, the mode write, boost and away are confirmed on one Atlantic Calypso
/// Connecte ([issue #198](https://github.com/laberning/home_io_control/issues/198)): its display follows the
/// target and mode writes, and boost and away start and end from Home Assistant.
/// That heater accepts only its own fixed targets (one per shower count), so a value between two steps is not taken.
/// A 250 L Connecte reports 53.5 degrees after a target of 54 (issue #341).
///
/// The mode mapping also holds on two Atlantic Calypso Split V2 units (issues #308 and #313).
///
/// \todo The heat-pump-only setting of the Connecte rests on its manual; confirm that the element never runs in manual
/// ECO on.

#include "esphome/components/switch/switch.h"
#include "esphome/components/water_heater/water_heater.h"
#include "esphome/core/component.h"
#ifdef USE_TEXT
#include "esphome/components/text/text.h"
#endif
#include "platform_companion_sensors.h"
#include "platform_entity_base.h"
#include "device_readings.h"
#include "device_dhw.h"

#include <cmath>
#include <cstddef>
#include <functional>
#include <optional>
#include <string>

namespace esphome {
namespace home_io_control {

/// @brief The names a heater's mode row gives its modes: nullptr for a mode the heater lacks.
using DhwModeNames = std::function<const char *(DhwMode)>;

/// @brief ESPHome water heater mode for the name a heater's mode row gives a mode.
/// @param name The mode's name (dhw_mode_name(), dhw_electric_mode_name()), or nullptr.
/// @return The mapped ESPHome mode (see the file comment); nullopt for nullptr and a name the map lacks.
std::optional<water_heater::WaterHeaterMode> water_heater_mode_named(const char *name);

/// @brief Heater mode for an ESPHome water heater mode, among the modes a heater's row names.
/// @param mode ESPHome mode.
/// @param names The names of the heater's modes.
/// @param[out] out The heater mode; untouched when false is returned.
/// @return false for a mode none of the heater's named modes maps to.
bool dhw_mode_for(water_heater::WaterHeaterMode mode, const DhwModeNames &names, DhwMode &out);

/// @brief Water heater entity for a domestic hot water heater.
/// @ingroup hioc_platforms
///
/// The device-binding setters and setup() registration ritual come from DeviceBoundEntity.
class IOHomeWaterHeater : public water_heater::WaterHeater, public Component, public DeviceBoundEntity {
 public:
  /// @brief Register the entity with the shared hub and schedule the first poll of the heater.
  void setup() override;
  /// @brief Dump configuration to the log.
  void dump_config() override;
  /// @brief Get setup priority (DATA).
  /// @return setup_priority::DATA.
  [[nodiscard]] float get_setup_priority() const override { return setup_priority::DATA; }

  /// @brief A call bound to this entity (the pattern of ESPHome's template water heater).
  /// @return A new call.
  water_heater::WaterHeaterCallInternal make_call() override { return water_heater::WaterHeaterCallInternal(this); }

  /// @brief Ask the hub to set this heater's clock from its time source (`sync_clock: true`, ADR 0162, ADR 0164); the
  /// hub marks the heater in setup(). A heater whose clock can be read is read first and set only when it is off; one
  /// that cannot be read is written each hour.
  /// @param enabled true to keep the clock set.
  void set_sync_clock(bool enabled) { this->sync_clock_ = enabled; }

  /// @brief Ask the hub to read this heater's clock once an hour so the difference to its time source can be shown
  /// (the `clock_difference:` sensor, ADR 0164); the hub marks the heater in setup().
  /// @param enabled true when the YAML declares the sensor.
  void set_show_clock_difference(bool enabled) { this->show_clock_difference_ = enabled; }

  /// @brief Choose the reading the card shows as the current temperature (`current_temperature_probe:`, ADR 0163):
  /// the main probe, DeviceReading::HOT_WATER_TEMPERATURE, unless the YAML names another probe of the heater. The
  /// card shows no temperature while that reading has no value. The generated code also asks the hub to read the
  /// reading (add_device_reading()), as an optional register is read only when asked for.
  /// @param reading A water temperature reading of the heater's kind.
  void set_current_temperature_reading(DeviceReading reading) { this->current_temperature_reading_ = reading; }

  /// @brief Apply a Home Assistant request: queue one request with a step for each field the call sets, in the order
  /// mode, away, target, and return at once (HubHeatingPort::queue_heater_write()). The mode is written to register
  /// 0x0006, away mode goes through the operating-mode word, a target is sent in an EXECUTE. The hub sends the steps
  /// when the radio is free; the target step carries HeaterWriteCondition::WATER_HEATER_TAKES_TARGET, so it is not
  /// sent while away or while the heater holds automatic mode (it chooses its own), judged on the mode read back after
  /// the mode write. The card shows each asked field at once and takes it back if its step is not accepted.
  /// @param call The requested changes, already checked against traits() by ESPHome.
  void control(const water_heater::WaterHeaterCall &call) override;

 protected:
  /// @brief Current and target temperature, the three modes, and the target range of the heater's model with its
  /// step: the step its target row says, else 1 C (HubHeatingPort::water_heater_target_range() and
  /// water_heater_target_step()).
  water_heater::WaterHeaterTraits traits() override;

  /// @brief Inbound device-update hook: fold the device's readings into the entity and publish when a shown field
  /// changed.
  void on_device_update_(const IoDevice &dev);

  /// @brief Fold the readings into the confirmed values, and the current temperature into the entity's field. The
  /// target is unknown (NaN) while the heater reports automatic mode or away; away follows the heater's report.
  /// @param dev What the hub has read from the heater.
  /// @return true when the current temperature changed.
  bool sync_from_readings_(const IoDevice &dev);

  /// @brief The report of a queued request of this entity: takes a requested value back when its step was not accepted
  /// or the request never ran, and takes the mode or target a step wrote as confirmed when the heater accepted it and
  /// nothing has been read.
  void on_write_report_(const HeaterWriteReport &report);

  /// @brief Hand a report to the requested values.
  /// @return true when one of them was taken back.
  bool take_report_(const HeaterWriteReport &report);

  /// @brief Set the entity's mode, target and away to the requested value where one is held, else the confirmed one.
  /// @return true when a field changed.
  bool apply_shown_();

  /// @brief apply_shown_(), and publish when a field changed.
  void publish_if_changed_();

  /// @brief The name the heater's mode row gives a mode (HubHeatingPort::water_heater_mode_name()).
  [[nodiscard]] const char *mode_name_(DhwMode mode) const;

  /// What the card shows where no requested value is held.
  struct Confirmed {
    water_heater::WaterHeaterMode mode{water_heater::WATER_HEATER_MODE_OFF};
    float target_c{NAN};
    bool away{false};
  };
  Confirmed confirmed_;
  RequestedValue<water_heater::WaterHeaterMode> wanted_mode_;
  RequestedValue<float> wanted_target_;
  RequestedValue<bool> wanted_away_;
  bool observed_{false};               ///< True once a reading has been folded in.
  bool sync_clock_{false};             ///< YAML `sync_clock:`.
  bool show_clock_difference_{false};  ///< YAML `clock_difference:` is declared.
  /// The reading shown as the current temperature (YAML `current_temperature_probe:`).
  DeviceReading current_temperature_reading_{DeviceReading::HOT_WATER_TEMPERATURE};

  HeaterWriteFollower writes_;  ///< The entity's queued requests, every one followed to its end.
  bool showed_command_{false};  ///< True when an accepted command was taken as confirmed and not yet published.
};

/// @brief Text sensor of what heats the water: `heat pump`, `electric backup`, `heat pump and electric backup`
/// or `idle`.
/// @ingroup hioc_platforms
///
/// Built from the readings the two running binary sensors show (DeviceReading::HOT_WATER_HEAT_PUMP and
/// HOT_WATER_ELECTRIC_BACKUP; dhw_heating_source_name()). No state until the first poll has read them, so `idle`
/// always means the heater said so.
class IOHomeDhwHeatingSourceSensor : public IOHomeCompanionTextSensor {
 public:
  /// @brief Subscribe to the device's updates and publish what is already known.
  void setup() override;
  /// @brief Dump sensor configuration to the log.
  void dump_config() override;
};

/// @brief Text sensor of the start or the end of the heater's dated absence (ADR 0161).
/// @ingroup hioc_platforms
///
/// Shows the start (register 0x0062) or the end (0x0063) as `YYYY-MM-DD HH:MM:SS` in the heater's local time, from the
/// programming of the absence to its end; an empty state while no dated absence is held. No state until the first poll
/// has read the away flag. The hub reads the dates as a step of the poll and keeps the minutes of an absence it wrote
/// itself (HeaterController::read_dhw_absence_()).
class IOHomeDhwAbsenceDateSensor : public IOHomeCompanionTextSensor {
 public:
  /// @brief Choose which date the sensor shows.
  /// @param end true for the end, false for the start.
  void set_end(bool end) { this->end_ = end; }
  /// @brief Subscribe to the device's updates and publish what is already known.
  void setup() override;
  /// @brief Dump sensor configuration to the log.
  void dump_config() override;

 protected:
  bool end_{false};  ///< Shows the end (true) or the start (false).
};

/// @brief Text sensor of the name an electric water heater reports.
/// @ingroup hioc_platforms
///
/// Shows what the heater answered at register 0x0040 once after the hub started (`MALICIO` on a Thermor Malicio,
/// `GUELMA` on a Sauter Guelma; HeaterController::read_model_name_()); no state until then. The name never changes.
/// \todo Experimental: seen on two heaters.
class IOHomeDhwModelNameSensor : public IOHomeCompanionTextSensor {
 public:
  /// @brief Subscribe to the device's updates and publish what is already known.
  void setup() override;
  /// @brief Dump sensor configuration to the log.
  void dump_config() override;
};

/// @brief Sensor of how far the heater's clock is from the hub's time source, in seconds (ADR 0164).
/// @ingroup hioc_platforms
///
/// The heater's clock minus the hub's time, negative when the heater is behind, from the hourly read of the clock
/// register (HeaterController::check_heater_clock()); it never writes. No state until the first read; unknown (NaN)
/// again while the heater's clock is no date or the hub has no valid time. The water heater entity asks the hub for the
/// reads when this sensor is declared (IOHomeWaterHeater::set_show_clock_difference()).
class IOHomeDhwClockDifferenceSensor : public IOHomeCompanionSensor {
 public:
  /// @brief Subscribe to the device's updates and publish what is already known.
  void setup() override;
  /// @brief Dump sensor configuration to the log.
  void dump_config() override;

 protected:
  bool published_{false};  ///< A value or a "no value" was published once.
  float shown_{NAN};       ///< What was published last.
};

// ESPHome defines USE_TEXT only when the `text` component is loaded, which the codegen asks for only where a
// water heater declares `heating_slots:` (AUTO_LOAD in water_heater.py); the header does not exist otherwise.
#ifdef USE_TEXT
/// @brief Text entity of a heat-pump water heater's two daily heating slots, for example `22:00-10:00, 16:00-18:00`
/// (ADR 0168).
/// @ingroup hioc_platforms
///
/// Shows what the heater holds in register 0x000B (IoDevice::heating_slots), a slot that is off as `off`, and sets
/// both slots in one write. A new text is judged by parse_heating_slots(): the shape, whole and half hours, the
/// heater's limits (heating_slot_limits()) and no overlap. A refused text sends nothing, is logged with its reason and
/// leaves the shown text as the heater's. A valid one queues one request with one
/// HeatingSlots step and a read-back (HubHeatingPort::queue_heater_write()). The entity shows the requested slots at
/// once, takes them back when the write fails and then shows what the read back stores (ADR 0179); with
/// `optimistic_state: false` it shows only the latter. It never shows the typed text itself. It has no state until the
/// heater has answered, shows no text again while the heater's answer is no slots, and writes nothing before then. The
/// slots count only in an operating range that uses them (`operating_range:`) and run on the heater's clock. The entity
/// asks the hub to read the register (HubHeatingPort::enable_heating_slots()), so a heater without the key costs no
/// extra frame.
///
/// \todo Experimental on a Calypso Connecté and an Explorer V4: only a Calypso Split V2 has taken a write (issue #308),
///       and nobody has read the register on an Explorer V4.
class IOHomeHeatingSlotsText : public text::Text, public Component, public DeviceBoundCompanion {
 public:
  /// @brief Subscribe to the device's updates, ask the hub to read the slots and follow the entity's writes.
  void setup() override;
  /// @brief Dump configuration to the log.
  void dump_config() override;
  /// @brief Get setup priority so the parent hub is available first.
  /// @return setup_priority::DATA.
  [[nodiscard]] float get_setup_priority() const override { return setup_priority::DATA; }

  /// @brief Judge a typed text and queue the write of both slots.
  /// @param value The text from Home Assistant or an automation.
  void control(const std::string &value) override;

 protected:
  /// @brief Publish the shown text again, so a frontend that still holds a refused text shows it.
  void show_held_text_();

  /// The report of the queued write: a write that went out and was not acknowledged is logged here; a write that was
  /// not sent (HeaterWriteStepResult::NOT_SENT) was logged by the controller with its reason, so nothing is added.
  void on_write_report_(const HeaterWriteReport &report);

  HeaterWriteFollower writes_;             ///< The entity's queued writes and their reports.
  RequestedSetting<std::string> setting_;  ///< What the text shows (ADR 0179).
  std::optional<std::string> shown_;       ///< The text published last; empty text for "no slots"; nullopt before any.
};
#endif  // USE_TEXT

/// @brief Switch that starts and ends the heater's boost.
/// @ingroup hioc_platforms
///
/// A write queues a request for the boost reading (HubHeatingPort::queue_heater_write()); the hub writes the boost
/// duration and the operating-mode word and reads the status back when the radio is free. The switch shows what the
/// heater reports in that word (ADR 0081) and has no state until the first poll. From then on it shows a command at
/// once and takes it back when the write fails (ADR 0179); with `optimistic_state: false` it shows only the heater's
/// report.
/// Switching on asks for a boost of duration 1, the only value seen. Switching off sends the word that ends
/// both boost and away.
///
/// It never writes at boot: setup() restores nothing, and the codegen sets restore mode DISABLED, so a
/// reboot cannot end a boost that is running.
///
/// Boost on and off are confirmed on an Atlantic Calypso Connecté (issue #198).
class IOHomeDhwBoostSwitch : public switch_::Switch, public Component, public DeviceBoundCompanion {
 public:
  /// @brief Subscribe to the device's updates and publish what is already known.
  void setup() override;
  /// @brief Dump switch configuration to the log.
  void dump_config() override;
  /// @brief Get setup priority so the parent hub is available first.
  /// @return setup_priority::DATA.
  [[nodiscard]] float get_setup_priority() const override { return setup_priority::DATA; }

 protected:
  /// @brief Queue the start or end of the boost; the read-back publishes the state.
  /// @param state True to start a boost.
  void write_state(bool state) override;

  /// The report of the queued write: a write that went out and was not acknowledged is logged here; a write that was
  /// not sent (HeaterWriteStepResult::NOT_SENT) was logged by the controller with its reason, so nothing is added.
  void on_write_report_(const HeaterWriteReport &report);

  HeaterWriteFollower writes_;      ///< The switch's queued writes and their reports.
  RequestedSetting<bool> setting_;  ///< What the switch shows (ADR 0179).
};

}  // namespace home_io_control
}  // namespace esphome
