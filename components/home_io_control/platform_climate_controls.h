#pragma once

/// @file platform_climate_controls.h
/// @brief Generated per-heater auxiliary entities: the heater setting switches (open-window detection, occupancy
/// detection), the heater setting numbers (a towel dryer's boost and drying durations and its weather display's
/// forecast temperatures), the heater setting select (the weather display's icon) and the night light.
/// @ingroup hioc_platforms
///
/// All are device-bound companions (DeviceBoundCompanion) that climate.py generates alongside a `climate:` entity: the
/// open-window detection switch when the device kind has WINDOW_COMPANIONS (made from its reading row, with the window
/// sensor), the occupancy-detection switch when the YAML asks for it on a kind with OCCUPANCY, the duration numbers
/// when the YAML asks for them on a kind with RUN_TIMERS, the weather display's numbers and select when the YAML asks
/// for them on a kind with WEATHER_DISPLAY, and the night light when the YAML asks for it on a kind with
/// NIGHT_LIGHT. sensor.py builds the same setting switch, select and number for an Atlantic boiler's settings. Every
/// other entity that shows a heater reading (the window sensor,
/// the heating level, central-heating mode, occupancy, energy total, run timers) is a generic entity of
/// platform_device_readings.h. They show readings the hub's poll already stores in IoDevice::reading_values and add no
/// radio traffic of their own, except their writes and the read-backs that confirm them.
///
/// @todo Experimental: the meaning of register 0x0106 (open-window detection) is unconfirmed on hardware. An AGILIA IO
///       radiator answers the read (detection 1,
///       tests/corpus/captures/exchange/atlantic_agilia_exchange_status_read.yaml), but no report has switched
///       detection off yet ([issue #165](https://github.com/laberning/home_io_control/issues/165)).

#include "esphome/components/light/light_output.h"
#include "esphome/components/number/number.h"
#include "esphome/components/select/select.h"
#include "esphome/components/switch/switch.h"
#include "esphome/core/component.h"
#include "esphome/core/preferences.h"
#include "platform_device_readings.h"
#include "platform_entity_base.h"
#include "platform_light.h"
#include "device_model.h"

#include <string>

namespace esphome {
namespace home_io_control {

/// @brief Switch for one on/off setting of a heater or an Atlantic boiler.
/// @ingroup hioc_platforms
///
/// Used for the open-window detection (register 0x0106, created automatically on a heater with window
/// companions) and the opt-in `occupancy_detection:` key (register 0x0101). It shows a reading
/// (set_reading(), DeviceReading::OPEN_WINDOW_DETECTION or OCCUPANCY_DETECTION) and writes the
/// register that reading is (reading_register()), or a reading whose row says how it is written (ADR 0110, an Atlantic
/// boiler's switch keys) through that row. A write queues a request
/// (HubHeatingPort::queue_heater_write()) and returns at once; the hub sends it when the radio is free and reads the
/// value back. The switch has no state until the first read (the boot poll). From then on it shows a command at once,
/// takes it back when the write fails and shows what the heater answered once the value is read back (ADR 0179); with
/// `optimistic_state: false` it shows only what the heater answered. A change made from the vendor app or on the heater
/// shows at the next poll, or soon after the hub hears the vendor's controller write it. The generated switches restore
/// nothing and the open-window one is disabled by default, in the config entity category.
class IOHomeHeaterSettingSwitch : public switch_::Switch, public Component, public DeviceReadingCompanion {
 public:
  /// @brief Subscribe to the device's updates and publish what is already known.
  void setup() override;

  /// @brief Dump switch configuration to the log.
  void dump_config() override;

  /// @brief Get setup priority so the parent hub is available first.
  /// @return setup_priority::DATA.
  [[nodiscard]] float get_setup_priority() const override { return setup_priority::DATA; }

 protected:
  /// @brief Queue the write of the setting, read back afterwards.
  /// @param state True to switch the setting on.
  void write_state(bool state) override;

  /// The report of the queued write: a write that went out and was not acknowledged is logged here; a write that was
  /// not sent (HeaterWriteStepResult::NOT_SENT) was logged by the controller with its reason, so nothing is added.
  void on_write_report_(const HeaterWriteReport &report);

  HeaterWriteFollower writes_;      ///< The switch's queued writes and their reports.
  RequestedSetting<bool> setting_;  ///< What the switch shows (ADR 0179).
};

/// @brief Number for one writable numeric setting of a heater: the forecast temperature of a towel dryer's weather
/// display (the run lengths are IOHomeRunLengthNumber).
/// @ingroup hioc_platforms
///
/// The opt-in `weather_min_temperature:` and `weather_max_temperature:` keys of a towel dryer's climate entry. It shows
/// a reading (set_reading(), DeviceReading::WEATHER_MIN_TEMPERATURE or WEATHER_MAX_TEMPERATURE) and writes it through
/// the reading's
/// write row (ADR 0110): a write queues a request for the reading (HubHeatingPort::queue_heater_write()) and returns at
/// once; the hub sends it when the radio is free and reads the register back. The number shows a new value at once and
/// takes it back when the write fails or is not sent (a refused write, or one for a dryer that has reported no limit
/// yet; with no value read yet it shows none again); what the dryer answers then replaces it (ADR 0179). With
/// `optimistic_state: false` it shows only what the dryer answered, so it has no state until the first read. It follows
/// a change made on the panel at the next poll. The step is 1 and the range the register's row names: whole degrees
/// from -128 to 127 (a negative temperature, -1 included, shows and writes as the number it is).
///
/// \todo Experimental: the weather display's registers are confirmed on a Thermor Allure 3 G (issue #285); other
///       dryers are unconfirmed.
class IOHomeHeaterSettingNumber : public number::Number, public Component, public DeviceReadingCompanion {
 public:
  /// @brief Subscribe to the device's updates and publish what is already known.
  void setup() override;

  /// @brief Dump number configuration to the log.
  void dump_config() override;

  /// @brief Get setup priority so the parent hub is available first.
  /// @return setup_priority::DATA.
  [[nodiscard]] float get_setup_priority() const override { return setup_priority::DATA; }

 protected:
  /// @brief Queue the write of the value; the hub reads the register back afterwards.
  /// @param value The new duration in minutes.
  void control(float value) override;

  /// The report of the queued write: a write that went out and was not acknowledged is logged here; a write that was
  /// not sent (HeaterWriteStepResult::NOT_SENT) was logged by the controller with its reason, so nothing is added.
  void on_write_report_(const HeaterWriteReport &report);

  HeaterWriteFollower writes_;       ///< The number's queued writes and their reports.
  RequestedSetting<float> setting_;  ///< What the number shows (ADR 0179); unused by the run length number.
};

/// @brief Number for the length of a timed run, a setting the hub keeps (ADR 0153, ADR 0173).
/// @ingroup hioc_platforms
///
/// The opt-in `boost_duration_setting:` and `drying_duration_setting:` keys of a towel dryer's climate entry and the
/// `override_duration:` key of an Atlantic boiler's sensor entry. Neither device has a readable place for the length a
/// run started over the radio should last, so the number is the hub's own: it shows the length the user set, on the
/// number's step, has no state until one is set, and keeps the value across reboots and firmware updates through
/// ESPHome's preferences (saved when it changes, restored and published at setup, unless it is not a number or lies
/// outside the number's range; the key is a hash of the device ID and the reading's name). It shows nothing of the
/// dryer's own duration register, which the `boost_duration:` and `drying_duration:` sensors show.
///
/// The value goes to the hub (HubHeatingPort::set_run_length()), which writes it to the dryer's time-left register
/// right after a climate request starts that run, or to the boiler's override length right before an override starts.
/// Setting the number while the dryer reports a run of the number's kind on (timed_run_is_on()) also queues that write
/// for the running run, with the maximum the dryer reported bounding it; otherwise the value is only kept for the next
/// run. A run started on the panel or the room thermostat is never written.
///
/// Confirmed on one Atlantic ADELIS 2 M: a boost and a drying run started from the hub took the set 20 and 45 minutes
/// as their time left, and the dryer's panel showed them (issue #202).
/// \todo Experimental on every other towel dryer.
class IOHomeRunLengthNumber : public IOHomeHeaterSettingNumber {
 public:
  /// @brief Restore the saved value, publish it and hand it to the hub; follow the number's own write reports.
  void setup() override;

  /// @brief Dump number configuration to the log.
  void dump_config() override;

 protected:
  /// @brief Keep the value: publish it, save it when it changed, hand it to the hub and, while the run is on, queue
  /// the write of the running run's time left.
  /// @param value The length in minutes.
  void control(float value) override;

  /// @return The preference key of the saved value: stable across builds and YAML edits, one per device and reading.
  [[nodiscard]] uint32_t preference_key_() const;

  ESPPreferenceObject pref_;  ///< The saved value.
  float saved_{NAN};          ///< The value last saved or restored; NaN while none is.
};

/// @brief Select for one writable named setting of a heater: the icon of a towel dryer's weather display, a mode of an
/// Atlantic boiler or the operating range of a heat-pump water heater (`operating_range:`, ADR 0168).
/// @ingroup hioc_platforms
///
/// The opt-in `weather_condition:` key of a towel dryer's climate entry. It shows a named reading (set_reading(),
/// DeviceReading::WEATHER_CONDITION) and writes it by name: control() asks the reading's row for the value the option
/// writes (DeviceReadingRow::value_for_name) and queues one request with one reading step
/// (HubHeatingPort::queue_heater_write()), which the hub sends when the radio is free and reads back. The select shows
/// the chosen option at once and takes it back when the write fails (ADR 0179), and what the dryer answered, as the
/// name the row gives the code it holds (DeviceReadingRow::value_name): it has no state until the first read, either
/// code of an icon's pair shows the icon's name, a code the row does not name leaves the state as it was and is logged
/// once, and a write the dryer does not acknowledge is logged and leaves the old state. With `optimistic_state: false`
/// it shows only what the dryer answered. A change made by the vendor's bridge shows at the next poll.
///
/// Confirmed on a Thermor Allure 3 G, written and read back with the vendor bridge off (issue #285).
/// \todo Experimental on every other dryer. Which other dryers have the
///       display, what the second code of a pair shows and what the option `none` does beyond hiding the icon are
///       unconfirmed.
class IOHomeHeaterSettingSelect : public select::Select, public Component, public DeviceReadingCompanion {
 public:
  /// @brief Subscribe to the device's updates and publish what is already known.
  void setup() override;

  /// @brief Dump select configuration to the log.
  void dump_config() override;

  /// @brief Get setup priority so the parent hub is available first.
  /// @return setup_priority::DATA.
  [[nodiscard]] float get_setup_priority() const override { return setup_priority::DATA; }

 protected:
  /// @brief Queue the write of the option's value; the hub reads the register back afterwards.
  /// @param value An option of the select (a name the reading's row knows).
  void control(const std::string &value) override;

  /// The report of the queued write: a write that went out and was not acknowledged is logged here; a write that was
  /// not sent (HeaterWriteStepResult::NOT_SENT) was logged by the controller with its reason, so nothing is added.
  void on_write_report_(const HeaterWriteReport &report);

  /// @return The option the heater's value shows as; nullopt before a reading and for a code without an option.
  [[nodiscard]] std::optional<std::string> shown_name_(const IoDevice &dev);

  HeaterWriteFollower writes_;             ///< The select's queued writes and their reports.
  RequestedSetting<std::string> setting_;  ///< What the select shows (ADR 0179).
  std::optional<uint8_t> unnamed_code_;  ///< The code without an option that was logged last; empty after a named one.
};

/// @brief Dimmable light for a heater's night light (`night_light:` on a heater with io_model
/// `heater_with_light`).
/// @ingroup hioc_platforms
///
/// On/off is register 0x0144 and the brightness register 0x0142, which runs 0-10000. The light writes and shows
/// a percentage: the brightness register's row maps it to the register value on the scale of the heater's vendor
/// app (HEATING_NIGHT_LIGHT_SCALE: 33 % = 1000, 66 % = 2000, 100 % = 10000, linear in between), so a reading holds
/// percent. A Sauter Hekla's panel sets 100, 1000, 2000 and 10000, its four
/// levels (issue #222), which show as 3 %, 33 %, 66 % and 100 %. A light switched on at the percentage the
/// heater already shows writes no brightness, so the heater keeps its own level. The light shows what the heater
/// reports: no state until the first poll has read 0x0144, every acknowledged write is read back, and a write the
/// heater does not acknowledge leaves the light showing the heater's last reading.
///
/// Switching on queues the brightness only when it differs from what the heater holds or while a brightness this light
/// queued is still on its way or was not read back yet (going back to the level the heater reported then writes exactly
/// that level), then the on/off register (one request, HubHeatingPort::queue_heater_write()); so on/off at an unchanged
/// brightness never depends on the brightness write. The light shows nothing of the request until the hub has written
/// it and read both registers back (it shows the heater's readings once, then), and shows the heater's last reading
/// again if the request does not run or the heater does not acknowledge it.
///
/// Switching with 0x0144 and dimming with 0x0142 are confirmed on a Sauter Hekla (issue #222).
class IOHomeHeaterNightLight : public light::LightOutput, public Component, public DeviceBoundCompanion {
 public:
  /// @brief Subscribe to the device's updates and publish what is already known.
  void setup() override;

  /// @brief Dump light configuration to the log.
  void dump_config() override;

  /// @brief Get setup priority so the parent hub is available first.
  /// @return setup_priority::DATA.
  [[nodiscard]] float get_setup_priority() const override { return setup_priority::DATA; }

  /// @brief Brightness is the light's only colour mode.
  /// @return Traits with ColorMode::BRIGHTNESS.
  light::LightTraits get_traits() override;

  /// @brief Store the LightState and swallow the write its restore_mode makes at boot.
  ///
  /// LightState::setup() applies its restore_mode through a real write_state() right after this call;
  /// on a radio-controlled light that would switch the heater's light at every reboot. The poll is the
  /// source of truth, so the gate swallows that one write.
  /// @param state The LightState this output belongs to.
  void setup_state(light::LightState *state) override {
    this->state_ = state;
    this->gate_.swallow_boot_write();
  }

  /// @brief Queue the requested state for the heater, written and read back by the hub (see
  /// LightWriteGate::should_send()).
  /// @param state The LightState holding the requested values.
  void write_state(light::LightState *state) override;

 protected:
  /// @brief Publish the heater's light state, without echoing it back as a write.
  /// @param dev The device record.
  void on_device_update_(const IoDevice &dev);

  /// @brief The report of a queued write: log a step the heater did not acknowledge, and show the heater's readings
  /// once every request of the light is over.
  /// @param report A report of one of the light's requests.
  void on_write_report_(const HeaterWriteReport &report);

  light::LightState *state_{nullptr};
  /// Publishes the heater's light and decides which writes go to the heater (echo, boot restore, transition).
  LightWriteGate gate_;
  /// True from the queueing of a request until the last report of the last request of the light: the device updates in
  /// between are not published (a half-updated reading would flash a stale brightness, and the requests are not the
  /// heater's state yet), but the heater's readings once at the end.
  bool writing_{false};
  /// True from the queueing of a brightness until the last request of the light is over: the brightness read last is
  /// then not what the heater will hold.
  bool brightness_on_its_way_{false};
  /// How often the brightness had been answered (reading_answers()) when this light's last brightness went out: while
  /// the count is still the same, the read-back got no answer and the heater's level is unknown.
  std::optional<uint8_t> answers_at_brightness_write_;
  HeaterWriteFollower writes_;  ///< The light's queued requests, every one followed to its end.
};

}  // namespace home_io_control
}  // namespace esphome
