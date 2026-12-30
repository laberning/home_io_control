/// @file platform_climate_controls_test.cpp
/// @brief Tests for the generated per-heater companions: the window sensor, the open-window detection
/// switch, the heating-level sensor and the central-heating-mode sensor.

#include "platform_climate_controls.h"
#include "reading_store.h"
#include "platform_device_readings.h"

#include "hub_port_doubles.h"
#include "log_capture.h"
#include "test_helpers.h"

#include <gtest/gtest.h>

#include <cmath>
#include <map>
#include <optional>
#include <variant>
#include <vector>

using namespace esphome::home_io_control;

namespace {

/// Serves a heater: the device port holds it, the heating port records the write requests the entities queue. A test
/// plays the hub's side with run_latest_write(): what the heater holds after a read-back of a register is scripted with
/// heater_holds() and stored on the record with one notification, as a decoded reply is (HeaterController
/// ReadHeatingRegisterNotifiesTheEntities); the order of the reads is HeaterController::run_write()'s, and is tested
/// there and in the frame-sequence suite (heater_write_sequences_test.cpp).
class ClimateControlsHub : public test::DevicePortDouble, public test::HeatingPortDouble {
 public:
  ClimateControlsHub() { this->confirmed_states_only = true; }

  /// One register write asked for by a queued request.
  struct Write {
    DeviceRegister fn;
    float value;
  };

  /// Every register write the queued requests ask for, in order.
  [[nodiscard]] std::vector<Write> writes() const {
    std::vector<Write> writes;
    for (const HeaterWriteRequest &request : this->heater_writes) {
      for (const HeaterWriteStep &step : request.steps)
        writes.push_back({std::get<DeviceRegister>(step.target), step.value});
    }
    return writes;
  }

  /// The heater keeps `value` in `fn` once a queued write of it is read back (and holds it already for the poll).
  void heater_holds(DeviceRegister fn, float value) { this->held_after_read_[fn] = value; }

  /// Play the hub running the latest queued request, as HeaterController::run_write() does: a STEP report for each
  /// step, then the read-back of every accepted register step marked for it (the one written last first), each stored
  /// on the record with one notification, then DONE. A register the test did not say the heater holds is read back
  /// unanswered.
  /// @param results How each step ended; every step is accepted when empty.
  void run_latest_write(std::vector<HeaterWriteStepResult> results = {}) {
    const HeaterWriteRequest &request = this->heater_writes.back();
    results.resize(request.steps.size(), HeaterWriteStepResult::ACCEPTED);
    const uint32_t ticket = static_cast<uint32_t>(this->heater_writes.size());
    for (size_t step = 0; step < request.steps.size(); ++step) {
      this->report_heater_step(ticket, step, results[step]);
    }
    for (size_t step = request.steps.size(); step-- > 0;) {
      const auto *fn = std::get_if<DeviceRegister>(&request.steps[step].target);
      if (fn == nullptr || !request.steps[step].read_back || results[step] != HeaterWriteStepResult::ACCEPTED)
        continue;
      const auto held = this->held_after_read_.find(*fn);
      if (held == this->held_after_read_.end())
        continue;
      if (IoDevice *dev = this->registry_.get(request.device_id); dev != nullptr) {
        test::store_reading(*dev, *fn, held->second);
        this->registry_.notify(request.device_id);
      }
    }
    this->report_heater_write({.ticket = ticket, .kind = HeaterWriteReportKind::DONE});
  }

  void add_heater() {
    DeviceConfig config{};
    config.type = DeviceType::ELECTRICAL_HEATER;
    config.subtype = 1;
    this->add_device("ABC123", config);
  }

  void deliver(const std::function<void(IoDevice &)> &edit) {
    IoDevice dev = *this->get_device("ABC123");
    edit(dev);
    this->trigger_device_update("ABC123", dev, /*cache_device=*/true);
  }

 private:
  std::map<DeviceRegister, float> held_after_read_;
};

class TestableDetectionSwitch : public IOHomeHeaterSettingSwitch {
 public:
  explicit TestableDetectionSwitch(DeviceReading reading = DeviceReading::OPEN_WINDOW_DETECTION) {
    this->set_reading(reading);
  }
  void trigger_write(bool state) { this->write_state(state); }
};

/// A number that writes a reading of the dryer (the weather display's).
class TestableDurationNumber : public IOHomeHeaterSettingNumber {
 public:
  explicit TestableDurationNumber(DeviceReading reading = DeviceReading::WEATHER_MAX_TEMPERATURE) {
    this->set_reading(reading);
  }
  void trigger_write(float minutes) { this->control(minutes); }
};

/// The number of a climate entry's `boost_duration_setting:` or `drying_duration_setting:` key.
class TestableRunLengthNumber : public IOHomeRunLengthNumber {
 public:
  explicit TestableRunLengthNumber(DeviceReading reading = DeviceReading::BOOST_DURATION) {
    this->set_reading(reading);
  }
  void trigger_write(float minutes) { this->control(minutes); }
  [[nodiscard]] uint32_t key() const { return this->preference_key_(); }
};

/// The select of a climate entry's `weather_condition:` key.
class WeatherConditionSelect : public IOHomeHeaterSettingSelect {
 public:
  WeatherConditionSelect() { this->set_reading(DeviceReading::WEATHER_CONDITION); }
  void trigger_write(const std::string &option) { this->control(option); }
};

/// The select of a sensor entry's `heating_mode:` key (an Atlantic boiler).
class BoilerHeatingModeSelect : public IOHomeHeaterSettingSelect {
 public:
  BoilerHeatingModeSelect() { this->set_reading(DeviceReading::BOILER_HEATING_MODE); }
  void trigger_write(const std::string &option) { this->control(option); }
};

/// A numeric reading sensor on `reading`.
class NumberSensor : public IOHomeDeviceReadingSensor {
 public:
  explicit NumberSensor(DeviceReading reading) { this->set_reading(reading); }
};

/// The sensor of a climate entry's `remaining_time:` key.
class RemainingTimeSensor : public IOHomeDeviceReadingSensor {
 public:
  RemainingTimeSensor() { this->set_reading(DeviceReading::REMAINING_TIME); }
};

/// A binary reading sensor on `reading`.
class RegisterSensor : public IOHomeDeviceReadingBinarySensor {
 public:
  explicit RegisterSensor(DeviceReading reading) { this->set_reading(reading); }
};

/// The text sensor of a climate entry's `heating_level:` key.
class LevelSensor : public IOHomeDeviceReadingTextSensor {
 public:
  LevelSensor() { this->set_reading(DeviceReading::HEATING_LEVEL); }
};

}  // namespace

TEST(PlatformHeatingLevelSensor, HasNoStateUntilTheHeaterHasReportedALevel) {
  ClimateControlsHub hub;
  hub.add_heater();
  LevelSensor sensor;
  sensor.set_parent(&hub);
  sensor.set_device_id("ABC123");
  sensor.setup();
  EXPECT_TRUE(sensor.state.empty());

  hub.deliver([](IoDevice &r) { test::store_reading(r, DeviceReading::ROOM_TEMPERATURE, 20.0F); });
  EXPECT_TRUE(sensor.state.empty()) << "a reading of something else is no level";
}

TEST(PlatformHeatingLevelSensor, NamesEveryLevelTheHeaterReports) {
  ClimateControlsHub hub;
  hub.add_heater();
  LevelSensor sensor;
  sensor.set_parent(&hub);
  sensor.set_device_id("ABC123");
  sensor.setup();

  const struct {
    uint8_t level;
    const char *name;
  } expected[] = {
      {heating_level::OFF, "off"},
      {heating_level::FROST_PROTECTION, "frost protection"},
      {heating_level::ECO, "eco"},
      {heating_level::COMFORT_MINUS_2, "comfort -2"},
      {heating_level::COMFORT_MINUS_1, "comfort -1"},
      {heating_level::COMFORT, "comfort"},
      {heating_level::BOOST, "boost"},
      {heating_level::SECURED, "secured"},
  };
  for (const auto &entry : expected) {
    hub.deliver([&entry](IoDevice &r) { test::store_reading(r, DeviceReading::HEATING_LEVEL, entry.level); });
    EXPECT_EQ(sensor.state, entry.name);
  }
}

TEST(PlatformHeatingLevelSensor, AValueThatIsNoLevelKeepsTheLastLevelShown) {
  ClimateControlsHub hub;
  hub.add_heater();
  LevelSensor sensor;
  sensor.set_parent(&hub);
  sensor.set_device_id("ABC123");
  sensor.setup();

  hub.deliver([](IoDevice &r) { test::store_reading(r, DeviceReading::HEATING_LEVEL, heating_level::ECO); });
  hub.deliver(
      [](IoDevice &r) { test::store_reading(r, DeviceReading::HEATING_LEVEL, 0x40); });  // not a level of the table

  EXPECT_EQ(sensor.state, "eco");
}

TEST(PlatformHeatingLevelSensor, PublishesWhatIsAlreadyKnownAtSetup) {
  ClimateControlsHub hub;
  hub.add_heater();
  hub.deliver([](IoDevice &r) { test::store_reading(r, DeviceReading::HEATING_LEVEL, heating_level::BOOST); });
  LevelSensor sensor;
  sensor.set_parent(&hub);
  sensor.set_device_id("ABC123");
  sensor.setup();

  EXPECT_EQ(sensor.state, "boost");
}

TEST(PlatformWindowSensor, HasNoStateUntilTheSensorHasBeenRead) {
  ClimateControlsHub hub;
  hub.add_heater();
  RegisterSensor sensor(DeviceReading::WINDOW_OPEN);
  sensor.set_parent(&hub);
  sensor.set_device_id("ABC123");
  sensor.setup();

  EXPECT_FALSE(sensor.has_state()) << "closed must mean the heater said so";
}

TEST(PlatformWindowSensor, FollowsTheHeatersReadings) {
  ClimateControlsHub hub;
  hub.add_heater();
  RegisterSensor sensor(DeviceReading::WINDOW_OPEN);
  sensor.set_parent(&hub);
  sensor.set_device_id("ABC123");
  sensor.setup();

  hub.deliver([](IoDevice &r) { test::store_reading(r, DeviceReading::WINDOW_OPEN, 1); });
  ASSERT_TRUE(sensor.has_state());
  EXPECT_TRUE(sensor.state);

  hub.deliver([](IoDevice &r) { test::store_reading(r, DeviceReading::WINDOW_OPEN, 0); });
  EXPECT_TRUE(sensor.has_state());
  EXPECT_FALSE(sensor.state);
}

TEST(PlatformWindowSensor, PublishesWhatIsAlreadyKnownAtSetup) {
  ClimateControlsHub hub;
  hub.add_heater();
  hub.deliver([](IoDevice &r) { test::store_reading(r, DeviceReading::WINDOW_OPEN, 1); });
  RegisterSensor sensor(DeviceReading::WINDOW_OPEN);
  sensor.set_parent(&hub);
  sensor.set_device_id("ABC123");
  sensor.setup();
  ASSERT_TRUE(sensor.has_state());
  EXPECT_TRUE(sensor.state);
}

TEST(PlatformCentralHeatingModeSensor, HasNoStateUntilTheDryerHasAnswered) {
  ClimateControlsHub hub;
  hub.add_heater();
  RegisterSensor sensor(DeviceReading::CENTRAL_HEATING_MODE);
  sensor.set_parent(&hub);
  sensor.set_device_id("ABC123");
  sensor.setup();
  EXPECT_FALSE(sensor.has_state()) << "electric mode must mean the dryer said so";
}

TEST(PlatformCentralHeatingModeSensor, IsOnInCentralHeatingAndOffInElectricMode) {
  ClimateControlsHub hub;
  hub.add_heater();
  RegisterSensor sensor(DeviceReading::CENTRAL_HEATING_MODE);
  sensor.set_parent(&hub);
  sensor.set_device_id("ABC123");
  sensor.setup();

  hub.deliver([](IoDevice &r) { test::store_reading(r, DeviceReading::CENTRAL_HEATING_MODE, 1); });
  ASSERT_TRUE(sensor.has_state());
  EXPECT_TRUE(sensor.state);

  hub.deliver([](IoDevice &r) { test::store_reading(r, DeviceReading::CENTRAL_HEATING_MODE, 0); });
  EXPECT_TRUE(sensor.has_state());
  EXPECT_FALSE(sensor.state);
}

TEST(PlatformCentralHeatingModeSensor, LosesItsStateWhenTheReadingIsDropped) {
  ClimateControlsHub hub;
  hub.add_heater();
  RegisterSensor sensor(DeviceReading::CENTRAL_HEATING_MODE);
  sensor.set_parent(&hub);
  sensor.set_device_id("ABC123");
  sensor.setup();
  hub.deliver([](IoDevice &r) { test::store_reading(r, DeviceReading::CENTRAL_HEATING_MODE, 1); });
  ASSERT_TRUE(sensor.has_state());

  hub.deliver([](IoDevice &r) { test::clear_reading(r, DeviceRegister::CENTRAL_HEATING_MODE); });
  EXPECT_FALSE(sensor.has_state()) << "a dryer that stops answering a value shows no state";
}

TEST(PlatformHeaterSettingSwitch, QueuesTheWriteOfItsRegisterWithAReadBackAndShowsItOnceTheHeaterHasReportedIt) {
  ClimateControlsHub hub;
  hub.add_heater();
  hub.heater_holds(DeviceRegister::OPEN_WINDOW_DETECTION, 1.0F);
  TestableDetectionSwitch sw;
  sw.set_parent(&hub);
  sw.set_device_id("ABC123");
  sw.setup();

  sw.trigger_write(true);

  ASSERT_EQ(hub.heater_writes.size(), 1u);
  EXPECT_EQ(hub.heater_writes[0].device_id, "ABC123");
  ASSERT_EQ(hub.heater_writes[0].steps.size(), 1u);
  EXPECT_EQ(std::get<DeviceRegister>(hub.heater_writes[0].steps[0].target), DeviceRegister::OPEN_WINDOW_DETECTION);
  EXPECT_FLOAT_EQ(hub.heater_writes[0].steps[0].value, 1.0F);
  EXPECT_TRUE(hub.heater_writes[0].steps[0].read_back);
  EXPECT_FALSE(sw.get_state()) << "nothing is shown before the heater has accepted the write";

  hub.run_latest_write();
  EXPECT_TRUE(sw.get_state()) << "shown from the read-back";
}

TEST(PlatformHeaterSettingSwitch, ASettingWhoseRowSaysHowItIsWrittenIsWrittenThroughItsReading) {
  ClimateControlsHub hub;
  hub.add_heater();
  TestableDetectionSwitch sw(DeviceReading::BOILER_HOT_WATER);
  sw.set_parent(&hub);
  sw.set_device_id("ABC123");
  sw.setup();

  sw.trigger_write(false);

  ASSERT_EQ(hub.heater_writes.size(), 1u);
  ASSERT_EQ(hub.heater_writes[0].steps.size(), 1u);
  EXPECT_EQ(std::get<ReadingRef>(hub.heater_writes[0].steps[0].target), DeviceReading::BOILER_HOT_WATER);
  EXPECT_FLOAT_EQ(hub.heater_writes[0].steps[0].value, 0.0F);
}

TEST(PlatformHeaterSettingSwitch, ShowsWhatTheHeaterReportsNotWhatWasCommanded) {
  ClimateControlsHub hub;
  hub.add_heater();
  hub.heater_holds(DeviceRegister::OPEN_WINDOW_DETECTION, 0.0F);  // the heater kept it off
  TestableDetectionSwitch sw;
  sw.set_parent(&hub);
  sw.set_device_id("ABC123");
  sw.setup();

  sw.trigger_write(true);
  hub.run_latest_write();
  EXPECT_FALSE(sw.get_state());
}

TEST(PlatformHeaterSettingSwitch, AnUnacknowledgedWriteIsLoggedAndNotShown) {
  ClimateControlsHub hub;
  hub.add_heater();
  hub.heater_holds(DeviceRegister::OPEN_WINDOW_DETECTION, 1.0F);
  TestableDetectionSwitch sw;
  sw.set_parent(&hub);
  sw.set_device_id("ABC123");
  sw.setup();
  test::LogCapture log;

  sw.trigger_write(true);
  hub.run_latest_write({HeaterWriteStepResult::NOT_ACKNOWLEDGED});

  EXPECT_EQ(log.count('W'), 1u) << "the line that says the write was not acknowledged";
  EXPECT_FALSE(sw.get_state());
}

TEST(PlatformHeaterSettingSwitch, TheReportsOfAnotherRequestAreNotItsOwn) {
  ClimateControlsHub hub;
  hub.add_heater();
  TestableDetectionSwitch sw;
  sw.set_parent(&hub);
  sw.set_device_id("ABC123");
  sw.setup();
  test::LogCapture log;

  hub.report_heater_write({.ticket = 99,
                           .kind = HeaterWriteReportKind::STEP,
                           .step = {.target = DeviceReading::OPEN_WINDOW_DETECTION},
                           .result = HeaterWriteStepResult::NOT_ACKNOWLEDGED});
  sw.trigger_write(true);
  hub.report_heater_write({.ticket = 99,
                           .kind = HeaterWriteReportKind::STEP,
                           .step = {.target = DeviceReading::OPEN_WINDOW_DETECTION},
                           .result = HeaterWriteStepResult::NOT_ACKNOWLEDGED});

  EXPECT_EQ(log.count('W'), 0u);
}

TEST(PlatformHeaterSettingSwitch, FollowsTheBootPollReading) {
  ClimateControlsHub hub;
  hub.add_heater();
  TestableDetectionSwitch sw;
  sw.set_parent(&hub);
  sw.set_device_id("ABC123");
  sw.setup();

  hub.deliver([](IoDevice &r) { test::store_reading(r, DeviceReading::OPEN_WINDOW_DETECTION, 1); });
  EXPECT_TRUE(sw.get_state());
}

// --- Night light (heater_with_light) ---

namespace {

/// A night light wired to the hub, with its boot-time restore write already swallowed.
struct NightLightRig {
  ClimateControlsHub hub;
  esphome::light::LightState state;
  IOHomeHeaterNightLight light;

  NightLightRig() {
    this->hub.add_heater();
    this->light.set_parent(&this->hub);
    this->light.set_device_id("ABC123");
    this->light.setup_state(&this->state);
    this->light.setup();
    this->light.write_state(&this->state);  // LightState's restore_mode at boot
  }

  /// Deliver readings, then run the write_state() that LightState makes when the light published a new
  /// state (a call it performed; the stub's perform() applies the values at once).
  void deliver(int16_t on, float percent) {
    const bool was_on = this->state.current_values.is_on();
    const float was_brightness = this->state.current_values.get_brightness();
    this->hub.deliver([on, percent](IoDevice &r) {
      test::store_reading(r, DeviceReading::NIGHT_LIGHT, on);
      test::store_reading(r, DeviceReading::NIGHT_LIGHT_BRIGHTNESS, percent);
    });
    if (this->state.current_values.is_on() != was_on || this->state.current_values.get_brightness() != was_brightness)
      this->light.write_state(&this->state);
  }

  /// What the user asks for from Home Assistant.
  void request(bool on, float brightness) {
    this->state.remote_values.set(on);
    this->state.set_current_on(on);
    this->state.set_current_brightness(brightness);
    this->light.write_state(&this->state);
  }
};

}  // namespace

TEST(PlatformHeaterNightLight, OffersBrightness) {
  IOHomeHeaterNightLight light;
  EXPECT_EQ(light.get_traits().get_color_mode(), esphome::light::ColorMode::BRIGHTNESS);
}

TEST(PlatformHeaterNightLight, TheBootRestoreAndPublishedReadingsAreNeverWritten) {
  NightLightRig rig;
  EXPECT_TRUE(rig.hub.heater_writes.empty()) << "a reboot must not switch the heater's light";

  rig.deliver(1, 66.0F);
  EXPECT_TRUE(rig.state.current_values.is_on());
  EXPECT_FLOAT_EQ(rig.state.current_values.get_brightness(), 0.66F);
  rig.deliver(0, 66.0F);
  EXPECT_FALSE(rig.state.current_values.is_on());
  EXPECT_TRUE(rig.hub.heater_writes.empty()) << "what the heater reports is not echoed back";
}

TEST(PlatformHeaterNightLight, NothingIsShownUntilTheLightHasBeenRead) {
  NightLightRig rig;
  rig.state.set_current_brightness(0.7F);
  rig.hub.deliver([](IoDevice &r) { test::store_reading(r, DeviceReading::NIGHT_LIGHT_BRIGHTNESS, 100.0F); });
  EXPECT_FALSE(rig.state.current_values.is_on());
  EXPECT_FLOAT_EQ(rig.state.current_values.get_brightness(), 0.7F) << "no on/off reading: nothing published";
}

/// The registers and values a request writes, in order.
std::vector<std::pair<DeviceRegister, float>> steps_of(const HeaterWriteRequest &request) {
  std::vector<std::pair<DeviceRegister, float>> steps;
  for (const HeaterWriteStep &step : request.steps)
    steps.emplace_back(std::get<DeviceRegister>(step.target), step.value);
  return steps;
}

TEST(PlatformHeaterNightLight, SwitchingOnAtANewBrightnessQueuesBrightnessThenOnWithBothReadBacks) {
  NightLightRig rig;
  rig.deliver(0, 100.0F);
  rig.hub.heater_holds(DeviceRegister::NIGHT_LIGHT, 1.0F);
  rig.hub.heater_holds(DeviceRegister::NIGHT_LIGHT_BRIGHTNESS, 66.0F);

  rig.request(true, 0.66F);

  ASSERT_EQ(rig.hub.heater_writes.size(), 1u) << "one request holds both writes";
  EXPECT_EQ(rig.hub.heater_writes[0].device_id, "ABC123");
  EXPECT_EQ(steps_of(rig.hub.heater_writes[0]),
            (std::vector<std::pair<DeviceRegister, float>>{{DeviceRegister::NIGHT_LIGHT_BRIGHTNESS, 66.0F},
                                                           {DeviceRegister::NIGHT_LIGHT, 1.0F}}));
  for (const HeaterWriteStep &step : rig.hub.heater_writes[0].steps)
    EXPECT_TRUE(step.read_back);

  rig.hub.run_latest_write();
  EXPECT_TRUE(rig.state.current_values.is_on());
  EXPECT_FLOAT_EQ(rig.state.current_values.get_brightness(), 0.66F);
}

TEST(PlatformHeaterNightLight, AWriteIsPublishedOnceWhenItsRequestIsOver) {
  // Counts what reaches the LightState while the request runs: the first read-back alone (on, with the old
  // 100 %) must not be shown before the brightness read-back, and nothing of the heater's readings before the end.
  NightLightRig rig;
  rig.deliver(0, 100.0F);
  rig.hub.heater_holds(DeviceRegister::NIGHT_LIGHT, 1.0F);
  rig.hub.heater_holds(DeviceRegister::NIGHT_LIGHT_BRIGHTNESS, 66.0F);
  std::vector<float> shown;
  rig.hub.register_device_callback([&rig, &shown](const std::string &, const IoDevice &) {
    shown.push_back(rig.state.current_values.get_brightness());
  });

  rig.request(true, 0.66F);
  EXPECT_FLOAT_EQ(rig.state.current_values.get_brightness(), 0.66F) << "the value asked for stays until the end";
  rig.hub.run_latest_write();

  for (const float brightness : shown)
    EXPECT_FLOAT_EQ(brightness, 0.66F) << "no stale brightness while the request runs";
  EXPECT_FLOAT_EQ(rig.state.current_values.get_brightness(), 0.66F);
  rig.request(false, 0.66F);
  EXPECT_EQ(steps_of(rig.hub.heater_writes.back()),
            (std::vector<std::pair<DeviceRegister, float>>{{DeviceRegister::NIGHT_LIGHT, 0.0F}}))
      << "the next request is not swallowed";
}

TEST(PlatformHeaterNightLight, TheHeatersReadingIsNotShownBetweenTheQueuedStepsButOnceAtTheEnd) {
  NightLightRig rig;
  rig.deliver(0, 100.0F);
  rig.hub.heater_holds(DeviceRegister::NIGHT_LIGHT, 1.0F);
  rig.hub.heater_holds(DeviceRegister::NIGHT_LIGHT_BRIGHTNESS, 66.0F);
  rig.request(true, 0.66F);

  // A poll's reading arrives while the request waits in the queue: the asked value stays.
  rig.hub.deliver([](IoDevice &r) {
    test::store_reading(r, DeviceReading::NIGHT_LIGHT, 0);
    test::store_reading(r, DeviceReading::NIGHT_LIGHT_BRIGHTNESS, 100.0F);
  });
  EXPECT_TRUE(rig.state.current_values.is_on()) << "no stale reading between the call and the request's run";
  EXPECT_FLOAT_EQ(rig.state.current_values.get_brightness(), 0.66F);

  rig.hub.run_latest_write();
  EXPECT_TRUE(rig.state.current_values.is_on());
  EXPECT_FLOAT_EQ(rig.state.current_values.get_brightness(), 0.66F);
}

TEST(PlatformHeaterNightLight, ARequestThatCouldNotRunEndsTheWaitAndShowsTheHeatersReading) {
  // The hub reports a request for a device it does not know, or while it is not set up, as not sent, and a request a
  // newer one replaced as dropped; the light does not stay waiting for readings that are not coming.
  for (const bool not_sent : {true, false}) {
    NightLightRig rig;
    rig.deliver(0, 100.0F);
    rig.request(true, 0.66F);
    ASSERT_TRUE(rig.state.current_values.is_on());
    const uint32_t ticket = static_cast<uint32_t>(rig.hub.heater_writes.size());

    if (not_sent) {
      rig.hub.run_latest_write({HeaterWriteStepResult::NOT_SENT, HeaterWriteStepResult::NOT_SENT});
    } else {
      rig.hub.report_heater_write({.ticket = ticket, .kind = HeaterWriteReportKind::DROPPED});
    }

    EXPECT_FALSE(rig.state.current_values.is_on())
        << "the heater's last reading shows again (not sent: " << not_sent << ")";
    EXPECT_FLOAT_EQ(rig.state.current_values.get_brightness(), 1.0F);
    rig.hub.deliver([](IoDevice &r) { test::store_reading(r, DeviceReading::NIGHT_LIGHT, 1); });
    EXPECT_TRUE(rig.state.current_values.is_on()) << "readings are shown again afterwards";
  }
}

TEST(PlatformHeaterNightLight, ANewerRequestThatReplacesTheWaitingOneKeepsTheLightWaitingForItsOwnEnd) {
  NightLightRig rig;
  rig.deliver(0, 100.0F);
  rig.hub.heater_holds(DeviceRegister::NIGHT_LIGHT, 1.0F);
  rig.hub.heater_holds(DeviceRegister::NIGHT_LIGHT_BRIGHTNESS, 70.0F);
  rig.request(true, 0.5F);
  const uint32_t first = static_cast<uint32_t>(rig.hub.heater_writes.size());
  rig.request(true, 0.7F);  // the hub would answer this by reporting the first as dropped, while queueing the second
  rig.hub.report_heater_write({.ticket = first, .kind = HeaterWriteReportKind::DROPPED});

  EXPECT_FLOAT_EQ(rig.state.current_values.get_brightness(), 0.7F) << "the replaced request's end shows nothing";
  rig.hub.deliver([](IoDevice &r) { test::store_reading(r, DeviceReading::NIGHT_LIGHT_BRIGHTNESS, 100.0F); });
  EXPECT_FLOAT_EQ(rig.state.current_values.get_brightness(), 0.7F) << "still waiting for the newer request";

  rig.hub.run_latest_write();
  EXPECT_FLOAT_EQ(rig.state.current_values.get_brightness(), 0.7F);
}

TEST(PlatformHeaterNightLight, TheLightKeepsWaitingUntilEveryRequestOfItsOwnIsOver) {
  NightLightRig rig;
  rig.deliver(0, 100.0F);
  rig.request(true, 0.66F);   // request 1: brightness, then on
  rig.request(false, 0.66F);  // request 2: off; it writes no brightness, so it does not replace the first
  ASSERT_EQ(rig.hub.heater_writes.size(), 2u);

  rig.hub.finish_heater_write({HeaterWriteStepResult::ACCEPTED, HeaterWriteStepResult::ACCEPTED}, 1);
  rig.hub.deliver([](IoDevice &r) { test::store_reading(r, DeviceReading::NIGHT_LIGHT, 1); });
  EXPECT_FALSE(rig.state.current_values.is_on()) << "the second request is still alive: the asked value stays";

  rig.hub.run_latest_write();
  EXPECT_TRUE(rig.state.current_values.is_on()) << "every request is over: the heater's reading shows";
}

TEST(PlatformHeaterNightLight, AStepTheHeaterDidNotAcknowledgeIsLoggedWithItsRegisterAndValue) {
  NightLightRig rig;
  rig.deliver(0, 100.0F);
  test::LogCapture log;
  rig.request(true, 0.66F);

  rig.hub.run_latest_write({HeaterWriteStepResult::NOT_ACKNOWLEDGED, HeaterWriteStepResult::ACCEPTED});

  EXPECT_EQ(log.count('W'), 1u);
}

TEST(PlatformHeaterNightLight, OnAtTheBrightnessTheHeaterHoldsWritesOnlyOnOff) {
  NightLightRig rig;
  rig.deliver(0, 100.0F);
  rig.hub.heater_holds(DeviceRegister::NIGHT_LIGHT, 1.0F);

  rig.request(true, 1.0F);

  ASSERT_EQ(rig.hub.heater_writes.size(), 1u);
  EXPECT_EQ(steps_of(rig.hub.heater_writes[0]),
            (std::vector<std::pair<DeviceRegister, float>>{{DeviceRegister::NIGHT_LIGHT, 1.0F}}))
      << "on/off never depends on the brightness write";
}

TEST(PlatformHeaterNightLight, BackToTheHeldBrightnessWhileANewOneIsOnItsWayWritesItAgain) {
  // 3.3 % is a panel level that Home Assistant shows as 3 %: the heater gets its own level back, not the rounded one.
  for (const float held : {100.0F, 3.3F}) {
    NightLightRig rig;
    rig.deliver(1, held);
    const float shown = rig.state.current_values.get_brightness();
    rig.request(true, 0.5F);
    rig.request(true, shown);

    ASSERT_EQ(rig.hub.heater_writes.size(), 2u) << held << " %";
    EXPECT_EQ(steps_of(rig.hub.heater_writes[1]),
              (std::vector<std::pair<DeviceRegister, float>>{{DeviceRegister::NIGHT_LIGHT_BRIGHTNESS, held},
                                                             {DeviceRegister::NIGHT_LIGHT, 1.0F}}))
        << held << " %";
  }
}

TEST(PlatformHeaterNightLight, ABrightnessOnItsWayCountsUntilTheLastRequestIsOver) {
  NightLightRig rig;
  rig.deliver(1, 100.0F);
  rig.request(true, 0.5F);
  rig.request(false, 0.5F);
  rig.request(true, 1.0F);
  ASSERT_EQ(rig.hub.heater_writes.size(), 3u);
  EXPECT_EQ(steps_of(rig.hub.heater_writes[2]).size(), 2u) << "the first request still changes the brightness";
}

TEST(PlatformHeaterNightLight, OffAndOnAgainWhileTheSwitchWaitsWritesNoBrightness) {
  NightLightRig rig;
  rig.deliver(1, 3.3F);
  const float shown = rig.state.current_values.get_brightness();
  rig.request(false, shown);
  rig.request(true, shown);
  ASSERT_EQ(rig.hub.heater_writes.size(), 2u);
  EXPECT_EQ(steps_of(rig.hub.heater_writes[1]),
            (std::vector<std::pair<DeviceRegister, float>>{{DeviceRegister::NIGHT_LIGHT, 1.0F}}))
      << "no brightness is on its way, so the heater keeps the level it holds";
}

TEST(PlatformHeaterNightLight, OnceTheBrightnessIsWrittenAndReadOnlyTheSwitchIsWrittenAgain) {
  NightLightRig rig;
  rig.deliver(1, 100.0F);
  rig.hub.heater_holds(DeviceRegister::NIGHT_LIGHT, 1.0F);
  rig.hub.heater_holds(DeviceRegister::NIGHT_LIGHT_BRIGHTNESS, 50.0F);
  rig.request(true, 0.5F);
  rig.hub.run_latest_write();
  rig.request(true, 0.5F);
  ASSERT_EQ(rig.hub.heater_writes.size(), 2u);
  EXPECT_EQ(steps_of(rig.hub.heater_writes[1]).size(), 1u);
}

TEST(PlatformHeaterNightLight, AReplacedSwitchCommandDoesNotEndABrightnessThatStillWaits) {
  NightLightRig rig;
  rig.deliver(1, 100.0F);
  rig.request(true, 0.5F);
  rig.request(false, 0.5F);
  rig.request(false, 0.5F);  // the hub would answer this by reporting the second as dropped, while queueing the third
  rig.hub.report_heater_write({.ticket = 2, .kind = HeaterWriteReportKind::DROPPED});
  rig.request(true, 1.0F);
  ASSERT_EQ(rig.hub.heater_writes.size(), 4u);
  EXPECT_EQ(steps_of(rig.hub.heater_writes[3]).size(), 2u) << "the first request still changes the brightness";
}

TEST(PlatformHeaterNightLight, ABrightnessThatNeverRanIsNoLongerOnItsWay) {
  for (const bool not_sent : {true, false}) {
    NightLightRig rig;
    rig.deliver(1, 100.0F);
    rig.request(true, 0.5F);
    if (not_sent) {
      rig.hub.run_latest_write({HeaterWriteStepResult::NOT_SENT, HeaterWriteStepResult::NOT_SENT});
    } else {
      rig.hub.report_heater_write({.ticket = 1, .kind = HeaterWriteReportKind::DROPPED});
    }
    rig.light.write_state(&rig.state);  // the write LightState makes for the reading shown again, not sent
    rig.request(true, 1.0F);
    ASSERT_EQ(rig.hub.heater_writes.size(), 2u) << "not sent: " << not_sent;
    EXPECT_EQ(steps_of(rig.hub.heater_writes[1]).size(), 1u) << "not sent: " << not_sent;
  }
}

TEST(PlatformHeaterNightLight, AfterABrightnessThatWasNotReadBackTheBrightnessIsWrittenUntilItIsRead) {
  // Acknowledged with no answer to the read-back, or not even acknowledged: the heater may hold the new brightness.
  for (const HeaterWriteStepResult result :
       {HeaterWriteStepResult::ACCEPTED, HeaterWriteStepResult::NOT_ACKNOWLEDGED}) {
    NightLightRig rig;
    rig.deliver(1, 100.0F);
    rig.request(true, 0.5F);
    rig.hub.finish_heater_write({result, HeaterWriteStepResult::ACCEPTED});
    rig.light.write_state(&rig.state);  // the LightState writes the 100 % shown again; never sent

    rig.request(true, 1.0F);
    ASSERT_EQ(rig.hub.heater_writes.size(), 2u);
    EXPECT_EQ(steps_of(rig.hub.heater_writes[1]),
              (std::vector<std::pair<DeviceRegister, float>>{{DeviceRegister::NIGHT_LIGHT_BRIGHTNESS, 100.0F},
                                                             {DeviceRegister::NIGHT_LIGHT, 1.0F}}));
    rig.hub.finish_heater_write({result, HeaterWriteStepResult::ACCEPTED});

    // A poll reads the brightness, the same value as before: the reading counts again.
    rig.deliver(1, 100.0F);
    rig.request(true, 1.0F);
    ASSERT_EQ(rig.hub.heater_writes.size(), 3u);
    EXPECT_EQ(steps_of(rig.hub.heater_writes[2]).size(), 1u);
  }
}

TEST(PlatformHeaterNightLight, AReadingOfTheSwitchAloneDoesNotSettleTheBrightness) {
  NightLightRig rig;
  rig.deliver(1, 100.0F);
  rig.request(true, 0.5F);
  rig.hub.finish_heater_write({HeaterWriteStepResult::ACCEPTED, HeaterWriteStepResult::ACCEPTED});
  rig.light.write_state(&rig.state);  // the LightState writes the 100 % shown again; never sent
  rig.hub.deliver([](IoDevice &r) { test::store_reading(r, DeviceReading::NIGHT_LIGHT, 1); });
  rig.request(true, 1.0F);
  ASSERT_EQ(rig.hub.heater_writes.size(), 2u);
  EXPECT_EQ(steps_of(rig.hub.heater_writes[1]).size(), 2u);
}

TEST(PlatformHeaterNightLight, ABrightnessReadBeforeTheWriteWentOutDoesNotSettleIt) {
  NightLightRig rig;
  rig.deliver(1, 100.0F);
  rig.request(true, 0.5F);
  rig.deliver(1, 100.0F);  // a poll that ran while the write waited
  rig.hub.finish_heater_write({HeaterWriteStepResult::ACCEPTED, HeaterWriteStepResult::ACCEPTED});
  rig.light.write_state(&rig.state);  // the LightState writes the 100 % shown again; never sent
  rig.request(true, 1.0F);
  ASSERT_EQ(rig.hub.heater_writes.size(), 2u);
  EXPECT_EQ(steps_of(rig.hub.heater_writes[1]).size(), 2u);
}

TEST(PlatformHeaterNightLight, OnWithoutAKnownBrightnessWritesTheBrightness) {
  // A brightness never delivered and one that reads 0 hold no percentage, even the full one: the brightness asked for
  // is written.
  for (const bool delivered : {false, true}) {
    NightLightRig rig;
    if (delivered)
      rig.deliver(0, 0.0F);
    rig.request(true, 1.0F);
    ASSERT_EQ(rig.hub.writes().size(), 2u) << "delivered " << delivered;
    EXPECT_EQ(rig.hub.writes()[0].fn, DeviceRegister::NIGHT_LIGHT_BRIGHTNESS) << "delivered " << delivered;
    EXPECT_FLOAT_EQ(rig.hub.writes()[0].value, 100.0F) << "delivered " << delivered;
  }
}

TEST(PlatformHeaterNightLight, OffWritesOnlyOnOff) {
  NightLightRig rig;
  rig.deliver(1, 100.0F);
  rig.hub.heater_holds(DeviceRegister::NIGHT_LIGHT, 0.0F);

  rig.request(false, 0.3F);

  ASSERT_EQ(rig.hub.writes().size(), 1u);
  EXPECT_EQ(rig.hub.writes()[0].fn, DeviceRegister::NIGHT_LIGHT);
  EXPECT_FLOAT_EQ(rig.hub.writes()[0].value, 0.0F);
  EXPECT_FALSE(rig.state.current_values.is_on());
}

TEST(PlatformHeaterNightLight, ABrightnessThatRoundsToZeroIsSentAsOnePercent) {
  NightLightRig rig;
  rig.deliver(0, 100.0F);
  rig.request(true, 0.004F);
  ASSERT_FALSE(rig.hub.writes().empty());
  EXPECT_EQ(rig.hub.writes()[0].fn, DeviceRegister::NIGHT_LIGHT_BRIGHTNESS);
  EXPECT_FLOAT_EQ(rig.hub.writes()[0].value, 1.0F);
}

TEST(PlatformHeaterNightLight, TheHeklasFourPanelLevelsShowAsTheVendorAppShowsThem) {
  NightLightRig rig;
  const struct {
    float percent;
    float fraction;
  } levels[] = {{3.3F, 0.033F}, {33.0F, 0.33F}, {66.0F, 0.66F}, {100.0F, 1.0F}};
  for (const auto &level : levels) {
    rig.deliver(1, level.percent);
    EXPECT_NEAR(rig.state.current_values.get_brightness(), level.fraction, 1e-6F) << level.percent << " %";
  }
  EXPECT_TRUE(rig.hub.writes().empty());
}

TEST(PlatformHeaterNightLight, OnAtAPanelLevelBetweenTwoPercentagesKeepsTheLevel) {
  // The panel's register value 100 shows as 3.3 %, which Home Assistant hands back as 3 % (register value 91):
  // switching on at the brightness shown must not move the heater off its own level.
  for (const float level : {3.3F, 33.0F, 70.25F}) {
    NightLightRig rig;
    rig.deliver(0, level);
    rig.hub.heater_holds(DeviceRegister::NIGHT_LIGHT, 1.0F);
    rig.request(true, rig.state.current_values.get_brightness());
    ASSERT_EQ(rig.hub.writes().size(), 1u) << level << " %";
    EXPECT_EQ(rig.hub.writes()[0].fn, DeviceRegister::NIGHT_LIGHT) << level << " %";
  }
}

TEST(PlatformHeaterNightLight, HomeAssistantPercentagesAreWrittenOnTheVendorAppsScale) {
  const struct {
    float fraction;
    float percent;
  } requests[] = {{0.2F, 20.0F}, {0.33F, 33.0F}, {0.7F, 70.0F}, {0.01F, 1.0F}};
  for (const auto &request : requests) {
    NightLightRig rig;
    rig.deliver(0, 100.0F);
    rig.request(true, request.fraction);
    ASSERT_FALSE(rig.hub.writes().empty());
    EXPECT_EQ(rig.hub.writes()[0].fn, DeviceRegister::NIGHT_LIGHT_BRIGHTNESS);
    EXPECT_FLOAT_EQ(rig.hub.writes()[0].value, request.percent);
  }
}

TEST(PlatformHeaterNightLight, ARefusedBrightnessWriteStillSwitchesTheLightAndShowsTheBrightnessTheHeaterHolds) {
  NightLightRig rig;
  rig.deliver(0, 100.0F);
  rig.hub.heater_holds(DeviceRegister::NIGHT_LIGHT, 1.0F);
  rig.hub.heater_holds(DeviceRegister::NIGHT_LIGHT_BRIGHTNESS,
                       50.0F);  // never read back: the write was not acknowledged

  rig.request(true, 0.5F);
  ASSERT_EQ(rig.hub.writes().size(), 2u) << "the on/off write is queued whatever the brightness write comes to";
  EXPECT_EQ(rig.hub.writes()[1].fn, DeviceRegister::NIGHT_LIGHT);
  rig.hub.run_latest_write({HeaterWriteStepResult::NOT_ACKNOWLEDGED, HeaterWriteStepResult::ACCEPTED});

  EXPECT_TRUE(rig.state.current_values.is_on());
  EXPECT_FLOAT_EQ(rig.state.current_values.get_brightness(), 1.0F) << "the brightness the heater still holds";
}

TEST(PlatformHeaterNightLight, AnUnacknowledgedSwitchShowsTheHeatersLastReading) {
  NightLightRig rig;
  rig.deliver(0, 100.0F);
  rig.hub.heater_holds(DeviceRegister::NIGHT_LIGHT, 1.0F);  // not read: the write was not acknowledged

  rig.request(true, 1.0F);
  ASSERT_EQ(rig.hub.writes().size(), 1u);
  rig.hub.run_latest_write({HeaterWriteStepResult::NOT_ACKNOWLEDGED});

  EXPECT_FALSE(rig.state.current_values.is_on()) << "never shows a command the heater did not confirm";
}

// --- Occupancy detection switch and occupancy sensor (Sauter Hekla, issue #222) ---

TEST(PlatformHeaterSettingSwitch, OccupancyDetectionQueuesRegister0x0101WithAReadBack) {
  ClimateControlsHub hub;
  hub.add_heater();
  hub.heater_holds(DeviceRegister::OCCUPANCY_DETECTION, 1.0F);
  TestableDetectionSwitch sw(DeviceReading::OCCUPANCY_DETECTION);
  sw.set_parent(&hub);
  sw.set_device_id("ABC123");
  sw.setup();
  EXPECT_FALSE(sw.get_state()) << "no restored guess: nothing shows until a reply";

  sw.trigger_write(true);

  ASSERT_EQ(hub.writes().size(), 1u);
  EXPECT_EQ(hub.writes()[0].fn, DeviceRegister::OCCUPANCY_DETECTION);
  EXPECT_FLOAT_EQ(hub.writes()[0].value, 1.0F);
  EXPECT_TRUE(hub.heater_writes[0].steps[0].read_back);
  hub.run_latest_write();
  EXPECT_TRUE(sw.get_state());
}

TEST(PlatformHeaterSettingSwitch, OccupancyDetectionIgnoresTheOpenWindowReading) {
  ClimateControlsHub hub;
  hub.add_heater();
  TestableDetectionSwitch sw(DeviceReading::OCCUPANCY_DETECTION);
  sw.set_parent(&hub);
  sw.set_device_id("ABC123");
  sw.setup();

  hub.deliver([](IoDevice &r) { test::store_reading(r, DeviceReading::OPEN_WINDOW_DETECTION, 1); });
  EXPECT_FALSE(sw.get_state()) << "each switch follows its own register";

  hub.deliver([](IoDevice &r) { test::store_reading(r, DeviceReading::OCCUPANCY_DETECTION, 1); });
  EXPECT_TRUE(sw.get_state());
  hub.deliver([](IoDevice &r) { test::store_reading(r, DeviceReading::OCCUPANCY_DETECTION, 0); });
  EXPECT_FALSE(sw.get_state());
  hub.deliver([](IoDevice &r) { test::store_reading(r, DeviceReading::OCCUPANCY_DETECTION, 1); });
  EXPECT_TRUE(sw.get_state()) << "a change made from the vendor app shows at the next poll";
}

TEST(PlatformHeaterSettingSwitch, ARefusedOccupancyDetectionWriteIsNotShown) {
  ClimateControlsHub hub;
  hub.add_heater();
  hub.heater_holds(DeviceRegister::OCCUPANCY_DETECTION, 1.0F);
  TestableDetectionSwitch sw(DeviceReading::OCCUPANCY_DETECTION);
  sw.set_parent(&hub);
  sw.set_device_id("ABC123");
  sw.setup();

  sw.trigger_write(true);
  hub.run_latest_write({HeaterWriteStepResult::NOT_ACKNOWLEDGED});
  EXPECT_FALSE(sw.get_state());
}

TEST(PlatformOccupancySensor, HasNoStateUntilTheHeaterHasReportedPresence) {
  ClimateControlsHub hub;
  hub.add_heater();
  RegisterSensor sensor(DeviceReading::OCCUPANCY);
  sensor.set_parent(&hub);
  sensor.set_device_id("ABC123");
  sensor.setup();
  EXPECT_FALSE(sensor.has_state()) << "nobody there must mean the heater said so";

  hub.deliver([](IoDevice &r) { test::store_reading(r, DeviceReading::OCCUPANCY_DETECTION, 1); });
  EXPECT_FALSE(sensor.has_state()) << "the detection setting is not the presence";
}

TEST(PlatformOccupancySensor, ShowsPresenceAsTheHeaterReportsIt) {
  ClimateControlsHub hub;
  hub.add_heater();
  RegisterSensor sensor(DeviceReading::OCCUPANCY);
  sensor.set_parent(&hub);
  sensor.set_device_id("ABC123");
  sensor.setup();

  hub.deliver([](IoDevice &r) { test::store_reading(r, DeviceReading::OCCUPANCY, 1); });
  ASSERT_TRUE(sensor.has_state());
  EXPECT_TRUE(sensor.state);
  hub.deliver([](IoDevice &r) { test::store_reading(r, DeviceReading::OCCUPANCY, 0); });
  EXPECT_TRUE(sensor.has_state());
  EXPECT_FALSE(sensor.state);
}

TEST(PlatformOccupancySensor, LosesItsStateWhenTheHeaterAnswersWithoutAValue) {
  ClimateControlsHub hub;
  hub.add_heater();
  RegisterSensor sensor(DeviceReading::OCCUPANCY);
  sensor.set_parent(&hub);
  sensor.set_device_id("ABC123");
  sensor.setup();
  hub.deliver([](IoDevice &r) { test::store_reading(r, DeviceReading::OCCUPANCY, 1); });
  ASSERT_TRUE(sensor.has_state());

  hub.deliver([](IoDevice &r) { test::clear_reading(r, DeviceRegister::PRESENCE); });
  EXPECT_FALSE(sensor.has_state());
}

// --- A towel dryer's presence sensor: the same binary sensor, bound to the reading of register 0x013F ---

TEST(PlatformRoomOccupancySensor, HasNoStateUntilTheDryerHasReportedItAndNeverShowsTheRadiatorsPresence) {
  ClimateControlsHub hub;
  hub.add_heater();
  RegisterSensor sensor(DeviceReading::ROOM_OCCUPANCY);
  sensor.set_parent(&hub);
  sensor.set_device_id("ABC123");
  sensor.setup();
  EXPECT_FALSE(sensor.has_state());

  hub.deliver([](IoDevice &r) { test::store_reading(r, DeviceReading::OCCUPANCY, 1); });
  EXPECT_FALSE(sensor.has_state()) << "register 0x0110 is another reading";
}

TEST(PlatformRoomOccupancySensor, ShowsOnAndOffAsTheDryerReportsThemAndLosesTheStateWithoutAValue) {
  ClimateControlsHub hub;
  hub.add_heater();
  RegisterSensor sensor(DeviceReading::ROOM_OCCUPANCY);
  sensor.set_parent(&hub);
  sensor.set_device_id("ABC123");
  sensor.setup();

  hub.deliver([](IoDevice &r) { test::store_reading(r, DeviceReading::ROOM_OCCUPANCY, 0); });
  ASSERT_TRUE(sensor.has_state());
  EXPECT_FALSE(sensor.state) << "an empty room";
  hub.deliver([](IoDevice &r) { test::store_reading(r, DeviceReading::ROOM_OCCUPANCY, 1); });
  EXPECT_TRUE(sensor.state) << "someone in the room";
  hub.deliver([](IoDevice &r) { test::clear_reading(r, DeviceRegister::ROOM_OCCUPANCY); });
  EXPECT_FALSE(sensor.has_state());
}

// --- Energy sensor: the numeric register sensor (register 0x0116, whole kWh) ---

TEST(PlatformEnergySensor, HasNoStateUntilTheHeaterHasReportedATotal) {
  ClimateControlsHub hub;
  hub.add_heater();
  NumberSensor sensor(DeviceReading::ENERGY_TOTAL);
  sensor.set_parent(&hub);
  sensor.set_device_id("ABC123");
  sensor.setup();
  EXPECT_TRUE(std::isnan(sensor.state)) << "a total of 0 must mean the heater said so";

  hub.deliver([](IoDevice &r) { test::store_reading(r, DeviceReading::ROOM_TEMPERATURE, 20.0F); });
  EXPECT_TRUE(std::isnan(sensor.state)) << "a reading of something else is no total";
}

TEST(PlatformEnergySensor, ShowsTheTotalAsTheHeaterReportsItAndFollowsEveryPoll) {
  ClimateControlsHub hub;
  hub.add_heater();
  NumberSensor sensor(DeviceReading::ENERGY_TOTAL);
  sensor.set_parent(&hub);
  sensor.set_device_id("ABC123");
  sensor.setup();

  hub.deliver([](IoDevice &r) { test::store_reading(r, DeviceRegister::ENERGY_TOTAL, 3422.0F); });
  EXPECT_FLOAT_EQ(sensor.state, 3422.0F);
  hub.deliver([](IoDevice &r) { test::store_reading(r, DeviceRegister::ENERGY_TOTAL, 3423.0F); });
  EXPECT_FLOAT_EQ(sensor.state, 3423.0F);
  hub.deliver([](IoDevice &r) { test::store_reading(r, DeviceRegister::ENERGY_TOTAL, 65535.0F); });
  EXPECT_FLOAT_EQ(sensor.state, 65535.0F) << "a total past 32767 is not wrapped";
}

TEST(PlatformEnergySensor, ATotalOfZeroIsShownAsZero) {
  ClimateControlsHub hub;
  hub.add_heater();
  NumberSensor sensor(DeviceReading::ENERGY_TOTAL);
  sensor.set_parent(&hub);
  sensor.set_device_id("ABC123");
  sensor.setup();

  hub.deliver([](IoDevice &r) { test::store_reading(r, DeviceRegister::ENERGY_TOTAL, 0.0F); });
  EXPECT_FLOAT_EQ(sensor.state, 0.0F) << "a new heater";
}

TEST(PlatformEnergySensor, LosesItsStateWhenTheHeaterAnswersWithoutAValue) {
  ClimateControlsHub hub;
  hub.add_heater();
  NumberSensor sensor(DeviceReading::ENERGY_TOTAL);
  sensor.set_parent(&hub);
  sensor.set_device_id("ABC123");
  sensor.setup();
  hub.deliver([](IoDevice &r) { test::store_reading(r, DeviceRegister::ENERGY_TOTAL, 3422.0F); });
  ASSERT_FLOAT_EQ(sensor.state, 3422.0F);

  hub.deliver([](IoDevice &r) { test::clear_reading(r, DeviceRegister::ENERGY_TOTAL); });
  EXPECT_TRUE(std::isnan(sensor.state));
}

// --- Run timers: the duration sensors and the remaining-time sensor (towel dryer, minutes) ---

TEST(PlatformRunTimerSensors, ADurationSensorShowsItsRegisterInMinutesAndHasNoStateBeforeThat) {
  ClimateControlsHub hub;
  hub.add_heater();
  NumberSensor boost(DeviceReading::BOOST_DURATION);
  NumberSensor drying(DeviceReading::DRYING_DURATION);
  for (NumberSensor *sensor : {&boost, &drying}) {
    sensor->set_parent(&hub);
    sensor->set_device_id("ABC123");
    sensor->setup();
    EXPECT_TRUE(std::isnan(sensor->state));
  }

  hub.deliver([](IoDevice &r) { test::store_reading(r, DeviceRegister::BOOST_DURATION, 60.0F); });
  EXPECT_FLOAT_EQ(boost.state, 60.0F);
  EXPECT_TRUE(std::isnan(drying.state)) << "each sensor shows its own register";
  hub.deliver([](IoDevice &r) { test::store_reading(r, DeviceRegister::DRYING_DURATION, 30.0F); });
  EXPECT_FLOAT_EQ(drying.state, 30.0F);

  hub.deliver([](IoDevice &r) { test::clear_reading(r, DeviceRegister::BOOST_DURATION); });
  EXPECT_TRUE(std::isnan(boost.state)) << "a heater that answers without a value leaves no state";
}

TEST(PlatformRunTimerSensors, TheRemainingTimeFollowsTheRunThatIsActive) {
  ClimateControlsHub hub;
  hub.add_heater();
  RemainingTimeSensor sensor;
  sensor.set_parent(&hub);
  sensor.set_device_id("ABC123");
  sensor.setup();
  EXPECT_TRUE(std::isnan(sensor.state)) << "state not read yet";

  hub.deliver([](IoDevice &r) {
    test::store_reading(r, DeviceRegister::TEMPORARY_STATE, static_cast<float>(HeatingTemporaryState::BOOST));
    test::store_reading(r, DeviceRegister::BOOST_REMAINING, 55.0F);
  });
  EXPECT_FLOAT_EQ(sensor.state, 55.0F);

  hub.deliver([](IoDevice &r) {
    test::store_reading(r, DeviceRegister::TEMPORARY_STATE, static_cast<float>(HeatingTemporaryState::DRYING));
    test::store_reading(r, DeviceRegister::DRYING_REMAINING, 28.0F);
  });
  EXPECT_FLOAT_EQ(sensor.state, 28.0F);

  hub.deliver([](IoDevice &r) {
    test::store_reading(r, DeviceRegister::TEMPORARY_STATE, static_cast<float>(HeatingTemporaryState::NONE));
  });
  EXPECT_FLOAT_EQ(sensor.state, 0.0F) << "no run: 0 minutes left";
}

TEST(PlatformRunTimerSensors, TheRemainingTimeHasNoStateWhileTheActiveRunsRegisterIsUnread) {
  ClimateControlsHub hub;
  hub.add_heater();
  RemainingTimeSensor sensor;
  sensor.set_parent(&hub);
  sensor.set_device_id("ABC123");
  sensor.setup();

  hub.deliver([](IoDevice &r) {
    test::store_reading(r, DeviceRegister::TEMPORARY_STATE, static_cast<float>(HeatingTemporaryState::BOOST));
  });
  EXPECT_TRUE(std::isnan(sensor.state)) << "a boost with no reading is not 0 minutes";
}

// --- The generic reading entities publish only what changed ---

TEST(PlatformDeviceReadingSensor, PublishesAChangedValueOnceAndNotARepeatedOne) {
  ClimateControlsHub hub;
  hub.add_heater();
  NumberSensor sensor(DeviceReading::ENERGY_TOTAL);
  sensor.set_parent(&hub);
  sensor.set_device_id("ABC123");
  sensor.setup();
  const int after_setup = sensor.publish_count;

  hub.deliver([](IoDevice &r) { test::store_reading(r, DeviceRegister::ENERGY_TOTAL, 3422.0F); });
  EXPECT_EQ(sensor.publish_count, after_setup + 1);
  hub.deliver([](IoDevice &r) { test::store_reading(r, DeviceRegister::ENERGY_TOTAL, 3422.0F); });
  hub.deliver([](IoDevice &r) {
    test::store_reading(r, DeviceReading::ROOM_TEMPERATURE, 21.0F);
  });  // another reading of the same device
  EXPECT_EQ(sensor.publish_count, after_setup + 1) << "an update that leaves the value alone publishes nothing";

  hub.deliver([](IoDevice &r) { test::store_reading(r, DeviceRegister::ENERGY_TOTAL, 3423.0F); });
  EXPECT_EQ(sensor.publish_count, after_setup + 2);
  EXPECT_FLOAT_EQ(sensor.state, 3423.0F);
}

TEST(PlatformDeviceReadingSensor, TwoUpdatesWithoutAValueLeaveOneNoStatePublish) {
  ClimateControlsHub hub;
  hub.add_heater();
  NumberSensor sensor(DeviceReading::ENERGY_TOTAL);
  sensor.set_parent(&hub);
  sensor.set_device_id("ABC123");
  sensor.setup();
  const int after_setup = sensor.publish_count;

  hub.deliver([](IoDevice &r) { test::store_reading(r, DeviceReading::ROOM_TEMPERATURE, 20.0F); });
  hub.deliver([](IoDevice &r) { test::store_reading(r, DeviceReading::ROOM_TEMPERATURE, 21.0F); });
  EXPECT_EQ(sensor.publish_count, after_setup);
  EXPECT_TRUE(std::isnan(sensor.state));
}

TEST(PlatformDeviceReadingBinarySensor, PublishesOnlyAChangedState) {
  ClimateControlsHub hub;
  hub.add_heater();
  RegisterSensor sensor(DeviceReading::OCCUPANCY);
  sensor.set_parent(&hub);
  sensor.set_device_id("ABC123");
  sensor.setup();
  const int after_setup = sensor.publish_count;

  hub.deliver([](IoDevice &r) { test::store_reading(r, DeviceReading::OCCUPANCY, 1); });
  hub.deliver([](IoDevice &r) { test::store_reading(r, DeviceReading::OCCUPANCY, 1); });
  EXPECT_EQ(sensor.publish_count, after_setup + 1);
  hub.deliver([](IoDevice &r) { test::store_reading(r, DeviceReading::OCCUPANCY, 0); });
  EXPECT_EQ(sensor.publish_count, after_setup + 2);
  EXPECT_FALSE(sensor.state);

  hub.deliver([](IoDevice &r) { test::clear_reading(r, DeviceRegister::PRESENCE); });
  EXPECT_FALSE(sensor.has_state());
  hub.deliver([](IoDevice &r) { test::clear_reading(r, DeviceRegister::PRESENCE); });
  EXPECT_EQ(sensor.publish_count, after_setup + 2) << "losing the state publishes nothing";
}

TEST(PlatformHeaterNightLight, AValueAfterAPublishedReadingAndBeforeTheLightsLoopIsWritten) {
  NightLightRig rig;
  rig.state.set_test_output(&rig.light);
  rig.hub.deliver([](IoDevice &r) {
    test::store_reading(r, DeviceReading::NIGHT_LIGHT, 1);
    test::store_reading(r, DeviceReading::NIGHT_LIGHT_BRIGHTNESS, 66.0F);
  });  // shown on at 66 %, its write waits
  ASSERT_TRUE(rig.state.current_values.is_on());

  auto call = rig.state.make_call();
  call.set_state(false);
  call.perform();
  rig.state.loop();

  ASSERT_EQ(rig.hub.writes().size(), 1u) << "the user's off is not taken for the echo of the reading";
  EXPECT_EQ(rig.hub.writes()[0].fn, DeviceRegister::NIGHT_LIGHT);
  EXPECT_FLOAT_EQ(rig.hub.writes()[0].value, 0.0F);
}

TEST(PlatformHeaterNightLight, AReadingPublishedTwiceIsNeverWritten) {
  NightLightRig rig;
  rig.state.set_test_output(&rig.light);
  const auto reading = [](IoDevice &r) {
    test::store_reading(r, DeviceReading::NIGHT_LIGHT, 1);
    test::store_reading(r, DeviceReading::NIGHT_LIGHT_BRIGHTNESS, 66.0F);
  };

  rig.hub.deliver(reading);
  rig.hub.deliver(reading);
  rig.state.loop();
  rig.state.loop();

  EXPECT_TRUE(rig.hub.writes().empty());
}

TEST(PlatformHeaterNightLight, AReadingThatArrivesWhileAValueWaitsIsDroppedAndTheNextOneIsShown) {
  NightLightRig rig;
  rig.state.set_test_output(&rig.light);
  rig.hub.heater_holds(DeviceRegister::NIGHT_LIGHT, 1.0F);
  rig.hub.heater_holds(DeviceRegister::NIGHT_LIGHT_BRIGHTNESS, 66.0F);
  rig.deliver(1, 66.0F);

  auto call = rig.state.make_call();  // a value waits for the light's loop,
  call.set_state(true);
  call.set_brightness(0.9F);
  call.perform();
  rig.hub.deliver([](IoDevice &r) {  // a reading arrives before it
    test::store_reading(r, DeviceReading::NIGHT_LIGHT, 1);
    test::store_reading(r, DeviceReading::NIGHT_LIGHT_BRIGHTNESS, 50.0F);
  });
  EXPECT_FLOAT_EQ(rig.state.current_values.get_brightness(), 0.9F) << "the reading did not replace the value";
  rig.state.loop();
  EXPECT_FALSE(rig.hub.writes().empty()) << "the value is written to the heater";
  rig.hub.run_latest_write();  // the hub has run the request: the light shows readings again

  rig.hub.deliver([](IoDevice &r) {  // the next reading
    test::store_reading(r, DeviceReading::NIGHT_LIGHT, 1);
    test::store_reading(r, DeviceReading::NIGHT_LIGHT_BRIGHTNESS, 50.0F);
  });
  EXPECT_FLOAT_EQ(rig.state.current_values.get_brightness(), 0.5F) << "the heater's level is shown again";
}

TEST(PlatformHeaterNightLight, ATransitionWritesOnlyItsEndAndTheNextReadingIsShownAfterIt) {
  NightLightRig rig;
  rig.state.set_test_output(&rig.light);
  rig.hub.heater_holds(DeviceRegister::NIGHT_LIGHT, 1.0F);
  rig.hub.heater_holds(DeviceRegister::NIGHT_LIGHT_BRIGHTNESS, 66.0F);

  rig.state.test_transformer_active_ = true;
  rig.request(true, 0.2F);
  rig.request(true, 0.4F);
  EXPECT_TRUE(rig.hub.writes().empty()) << "a step of a transition is not written";
  rig.hub.deliver([](IoDevice &r) {
    test::store_reading(r, DeviceReading::NIGHT_LIGHT, 0);
    test::store_reading(r, DeviceReading::NIGHT_LIGHT_BRIGHTNESS, 100.0F);
  });
  EXPECT_TRUE(rig.state.current_values.is_on()) << "no reading is shown during the transition";

  rig.state.test_transformer_active_ = false;
  rig.request(true, 0.66F);
  EXPECT_FALSE(rig.hub.writes().empty());
  EXPECT_FLOAT_EQ(rig.state.current_values.get_brightness(), 0.66F) << "the heater's level is shown after the end";
}

// === The number that writes a reading of the dryer and shows what the dryer answered ===

TEST(PlatformHeaterSettingNumber, HasNoStateUntilTheDryerHasReportedTheValue) {
  ClimateControlsHub hub;
  hub.add_heater();
  TestableDurationNumber number;
  number.set_parent(&hub);
  number.set_device_id("ABC123");
  number.setup();

  EXPECT_FALSE(number.has_state()) << "no restored guess: nothing shows until a reply";

  hub.deliver([](IoDevice &r) { test::store_reading(r, DeviceReading::WEATHER_MAX_TEMPERATURE, 30); });
  ASSERT_TRUE(number.has_state());
  EXPECT_FLOAT_EQ(number.state, 30.0F);
}

TEST(PlatformHeaterSettingNumber, ShowsOnlyItsOwnReadingAndFollowsAChangeFromThePanel) {
  ClimateControlsHub hub;
  hub.add_heater();
  TestableDurationNumber number(DeviceReading::WEATHER_MIN_TEMPERATURE);
  number.set_parent(&hub);
  number.set_device_id("ABC123");
  number.setup();

  hub.deliver([](IoDevice &r) { test::store_reading(r, DeviceReading::WEATHER_MAX_TEMPERATURE, 15); });
  EXPECT_FALSE(number.has_state()) << "the maximum is not the minimum";

  hub.deliver([](IoDevice &r) { test::store_reading(r, DeviceReading::WEATHER_MIN_TEMPERATURE, 60); });
  EXPECT_FLOAT_EQ(number.state, 60.0F);
  hub.deliver([](IoDevice &r) { test::store_reading(r, DeviceReading::WEATHER_MIN_TEMPERATURE, 90); });
  EXPECT_FLOAT_EQ(number.state, 90.0F) << "a change made on the panel shows at the next poll";
}

TEST(PlatformHeaterSettingNumber, PublishesWhatIsAlreadyKnownAtSetup) {
  ClimateControlsHub hub;
  hub.add_heater();
  hub.deliver([](IoDevice &r) { test::store_reading(r, DeviceReading::WEATHER_MAX_TEMPERATURE, 45); });
  TestableDurationNumber number;
  number.set_parent(&hub);
  number.set_device_id("ABC123");
  number.setup();

  ASSERT_TRUE(number.has_state());
  EXPECT_FLOAT_EQ(number.state, 45.0F);
}

TEST(PlatformHeaterSettingNumber, QueuesTheWriteOfItsReadingAndShowsTheValueTheDryerReadsBack) {
  ClimateControlsHub hub;
  hub.add_heater();
  hub.deliver([](IoDevice &r) { test::store_reading(r, DeviceReading::WEATHER_MAX_TEMPERATURE, 60); });
  TestableDurationNumber number;
  number.set_parent(&hub);
  number.set_device_id("ABC123");
  number.setup();

  number.trigger_write(20.0F);

  ASSERT_EQ(hub.heater_writes.size(), 1u);
  EXPECT_EQ(hub.heater_writes[0].device_id, "ABC123");
  ASSERT_EQ(hub.heater_writes[0].steps.size(), 1u);
  EXPECT_EQ(std::get<ReadingRef>(hub.heater_writes[0].steps[0].target), DeviceReading::WEATHER_MAX_TEMPERATURE)
      << "the reading's write row says how it is written (the hub reads the register back itself)";
  EXPECT_FLOAT_EQ(hub.heater_writes[0].steps[0].value, 20.0F);
  EXPECT_FLOAT_EQ(number.state, 60.0F) << "the old value shows until the dryer has accepted the write and read it back";

  hub.report_heater_step(1, 0);
  EXPECT_FLOAT_EQ(number.state, 60.0F) << "an accepted write is not a confirmed value";
  hub.deliver([](IoDevice &r) { test::store_reading(r, DeviceReading::WEATHER_MAX_TEMPERATURE, 20); });
  EXPECT_FLOAT_EQ(number.state, 20.0F) << "shown from the read-back";
}

TEST(PlatformHeaterSettingNumber, ARefusedWriteKeepsTheOldValueAndIsLogged) {
  ClimateControlsHub hub;
  hub.add_heater();
  hub.deliver([](IoDevice &r) { test::store_reading(r, DeviceReading::WEATHER_MAX_TEMPERATURE, 60); });
  TestableDurationNumber number;
  number.set_parent(&hub);
  number.set_device_id("ABC123");
  number.setup();
  test::LogCapture log;

  number.trigger_write(20.0F);
  hub.report_heater_step(1, 0, HeaterWriteStepResult::NOT_ACKNOWLEDGED);
  hub.report_heater_write({.ticket = 1, .kind = HeaterWriteReportKind::DONE});

  EXPECT_EQ(log.count('W'), 1u) << "the line that says the write was not written";
  EXPECT_FLOAT_EQ(number.state, 60.0F);
}

TEST(PlatformHeaterSettingNumber, TheReportsOfAnotherRequestAreNotItsOwn) {
  ClimateControlsHub hub;
  hub.add_heater();
  TestableDurationNumber number;
  number.set_parent(&hub);
  number.set_device_id("ABC123");
  number.setup();
  test::LogCapture log;

  hub.report_heater_write({.ticket = 99,
                           .kind = HeaterWriteReportKind::STEP,
                           .step = {.target = DeviceReading::WEATHER_MAX_TEMPERATURE},
                           .result = HeaterWriteStepResult::NOT_ACKNOWLEDGED});

  EXPECT_EQ(log.count('W'), 0u);
}

TEST(PlatformHeaterSettingNumber, WithoutAHeatingPortNothingIsQueuedAndNothingBreaks) {
  test::DevicePortDouble device_only;
  TestableDurationNumber number;
  number.set_parent(&device_only);
  number.set_device_id("ABC123");
  number.setup();

  number.trigger_write(20.0F);

  EXPECT_FALSE(number.has_state());
}

// === The number that keeps a towel dryer's run length (ADR 0153) ===

namespace {

/// A hub serving a towel dryer, on a board whose preferences hold nothing.
class RunLengthHub : public ClimateControlsHub {
 public:
  RunLengthHub() {
    esphome::test_preferences::wipe();
    this->add_heater();
    test::set_kind(*this->registry_.get("ABC123"), DeviceType::ELECTRICAL_HEATER, 1, DeviceModel::TOWEL_DRYER);
  }
  /// The dryer reports that @p state is on.
  void run_on(HeatingTemporaryState state) {
    this->deliver(
        [state](IoDevice &r) { test::store_reading(r, DeviceReading::TEMPORARY_STATE, static_cast<int16_t>(state)); });
  }
};

void bind(TestableRunLengthNumber &number, RunLengthHub &hub) {
  number.set_parent(&hub);
  number.set_device_id("ABC123");
  number.setup();
}

/// The value a number saved, as a boot would load it.
std::optional<float> saved_value(const TestableRunLengthNumber &number) {
  float value = NAN;
  return esphome::global_preferences->make_preference<float>(number.key()).load(&value) ? std::optional<float>(value)
                                                                                        : std::nullopt;
}

}  // namespace

TEST(PlatformRunLengthNumber, HasNoStateUntilTheUserSetsOneAndIgnoresTheDryersOwnRegister) {
  RunLengthHub hub;
  hub.deliver([](IoDevice &r) { test::store_reading(r, DeviceReading::BOOST_DURATION, 60); });
  TestableRunLengthNumber number;
  bind(number, hub);

  EXPECT_FALSE(number.has_state()) << "the register holds the last run's length, never the user's setting";
  hub.deliver([](IoDevice &r) { test::store_reading(r, DeviceReading::BOOST_DURATION, 45); });
  EXPECT_FALSE(number.has_state());
  EXPECT_TRUE(hub.run_lengths.empty()) << "nothing to hand to the hub yet";
}

TEST(PlatformRunLengthNumber, ASavedValueIsPublishedAndHandedToTheHubAtSetup) {
  RunLengthHub hub;
  TestableRunLengthNumber number;
  number.set_device_id("ABC123");
  const float saved = 25.0F;
  esphome::global_preferences->make_preference<float>(number.key()).save(&saved);  // an earlier boot saved it

  bind(number, hub);

  ASSERT_TRUE(number.has_state());
  EXPECT_FLOAT_EQ(number.state, 25.0F);
  ASSERT_EQ(hub.run_lengths.size(), 1u);
  EXPECT_EQ(hub.run_lengths[0].device_id, "ABC123");
  EXPECT_EQ(hub.run_lengths[0].reading, DeviceReading::BOOST_DURATION);
  EXPECT_FLOAT_EQ(hub.run_lengths[0].minutes, 25.0F);
  EXPECT_TRUE(hub.heater_writes.empty()) << "restoring writes nothing to the dryer";
}

TEST(PlatformRunLengthNumber, ASavedValueThatIsNotANumberIsIgnored) {
  RunLengthHub hub;
  TestableRunLengthNumber number;
  number.set_device_id("ABC123");
  const float garbage = NAN;
  esphome::global_preferences->make_preference<float>(number.key()).save(&garbage);
  bind(number, hub);

  EXPECT_FALSE(number.has_state());
  EXPECT_TRUE(hub.run_lengths.empty());
}

TEST(PlatformRunLengthNumber, ALengthBetweenTwoStepsIsKeptOnTheNearestStep) {
  // A number call checks only the range, and the run-length row refuses a length off its step, so every later start
  // would go without its length.
  RunLengthHub hub;
  TestableRunLengthNumber number;
  number.set_device_id("ABC123");
  number.traits.set_step(1.0F);
  const float saved = 25.6F;
  esphome::global_preferences->make_preference<float>(number.key()).save(&saved);
  bind(number, hub);
  EXPECT_FLOAT_EQ(number.state, 26.0F);

  number.trigger_write(20.4F);
  EXPECT_FLOAT_EQ(number.state, 20.0F);
  EXPECT_FLOAT_EQ(hub.run_lengths.back().minutes, 20.0F);
  EXPECT_EQ(saved_value(number), std::optional<float>(20.0F));
}

TEST(PlatformRunLengthNumber, ASavedValueOutsideTheNumbersRangeIsIgnored) {
  RunLengthHub hub;
  TestableRunLengthNumber number;
  number.set_device_id("ABC123");
  number.traits.set_min_value(1.0F);  // the range the generated code gives the boost number
  number.traits.set_max_value(60.0F);
  const float above = 90.0F;
  esphome::global_preferences->make_preference<float>(number.key()).save(&above);
  bind(number, hub);

  EXPECT_FALSE(number.has_state()) << "a length the number could not have been set to is not restored";
  EXPECT_TRUE(hub.run_lengths.empty());
}

TEST(PlatformRunLengthNumber, EachDeviceAndEachRunHasItsOwnPreferenceKey) {
  RunLengthHub hub;
  TestableRunLengthNumber boost;
  TestableRunLengthNumber drying(DeviceReading::DRYING_DURATION);
  TestableRunLengthNumber other_device;
  other_device.set_device_id("DEF456");
  boost.set_device_id("ABC123");
  drying.set_device_id("ABC123");

  EXPECT_NE(boost.key(), drying.key());
  EXPECT_NE(boost.key(), other_device.key());
  EXPECT_EQ(boost.key(), esphome::fnv1_hash("home_io_control.run_length.ABC123.boost_duration"))
      << "persisted state: a changed derivation loses every user's setting";
}

TEST(PlatformRunLengthNumber, SettingItPublishesKeepsItAndHandsItToTheHubWithoutWritingTheDryer) {
  RunLengthHub hub;
  TestableRunLengthNumber number;
  bind(number, hub);

  number.trigger_write(30.0F);

  ASSERT_TRUE(number.has_state());
  EXPECT_FLOAT_EQ(number.state, 30.0F) << "shown at once: it is the hub's own value, not the dryer's";
  EXPECT_EQ(saved_value(number), std::optional<float>(30.0F));
  ASSERT_EQ(hub.run_lengths.size(), 1u);
  EXPECT_FLOAT_EQ(hub.run_lengths[0].minutes, 30.0F);
  EXPECT_TRUE(hub.heater_writes.empty()) << "no run is on: the value waits for the next start";
}

TEST(PlatformRunLengthNumber, AValueIsSavedOnlyWhenItChanges) {
  RunLengthHub hub;
  TestableRunLengthNumber number;
  bind(number, hub);
  number.trigger_write(30.0F);
  esphome::test_preferences::staged().clear();  // what a flash write would have taken

  number.trigger_write(30.0F);
  EXPECT_TRUE(esphome::test_preferences::staged().empty()) << "the same value again saves nothing";

  number.trigger_write(40.0F);
  EXPECT_EQ(saved_value(number), std::optional<float>(40.0F));
}

TEST(PlatformRunLengthNumber, SettingItWhileItsRunIsOnAlsoQueuesTheWriteOfTheTimeLeft) {
  RunLengthHub hub;
  TestableRunLengthNumber number;
  bind(number, hub);
  hub.run_on(HeatingTemporaryState::BOOST);

  number.trigger_write(30.0F);

  ASSERT_EQ(hub.heater_writes.size(), 1u);
  EXPECT_EQ(hub.heater_writes[0].device_id, "ABC123");
  ASSERT_EQ(hub.heater_writes[0].steps.size(), 1u);
  EXPECT_EQ(std::get<ReadingRef>(hub.heater_writes[0].steps[0].target), DeviceReading::BOOST_DURATION)
      << "the reading's write row says it goes to the time-left register";
  EXPECT_FLOAT_EQ(hub.heater_writes[0].steps[0].value, 30.0F);
  EXPECT_FLOAT_EQ(number.state, 30.0F);
  ASSERT_EQ(hub.run_lengths.size(), 1u) << "and the next run takes it too";
}

TEST(PlatformRunLengthNumber, SettingItWhileTheOtherRunIsOnQueuesNothing) {
  RunLengthHub hub;
  TestableRunLengthNumber boost;
  TestableRunLengthNumber drying(DeviceReading::DRYING_DURATION);
  bind(boost, hub);
  bind(drying, hub);

  hub.run_on(HeatingTemporaryState::DRYING);
  boost.trigger_write(30.0F);
  EXPECT_TRUE(hub.heater_writes.empty());

  drying.trigger_write(90.0F);
  ASSERT_EQ(hub.heater_writes.size(), 1u);
  EXPECT_EQ(std::get<ReadingRef>(hub.heater_writes[0].steps[0].target), DeviceReading::DRYING_DURATION);
}

TEST(PlatformRunLengthNumber, SettingItWhileNoRunIsOnOrTheDryerIsUnreadQueuesNothing) {
  RunLengthHub hub;
  TestableRunLengthNumber number;
  bind(number, hub);

  number.trigger_write(30.0F);  // nothing read
  hub.run_on(HeatingTemporaryState::NONE);
  number.trigger_write(31.0F);

  EXPECT_TRUE(hub.heater_writes.empty());
}

TEST(PlatformRunLengthNumber, ARunLengthWriteTheDryerDoesNotAcknowledgeIsLoggedAndTheValueStaysSet) {
  RunLengthHub hub;
  TestableRunLengthNumber number;
  bind(number, hub);
  hub.run_on(HeatingTemporaryState::BOOST);
  test::LogCapture log;

  number.trigger_write(30.0F);
  hub.report_heater_step(1, 0, HeaterWriteStepResult::NOT_ACKNOWLEDGED);

  EXPECT_EQ(log.count('W'), 1u);
  EXPECT_FLOAT_EQ(number.state, 30.0F) << "the user's setting does not depend on the running run";
}

TEST(PlatformRunLengthNumber, WithoutAHeatingPortTheValueIsStillShownAndSaved) {
  esphome::test_preferences::wipe();
  test::DevicePortDouble device_only;
  TestableRunLengthNumber number;
  number.set_parent(&device_only);
  number.set_device_id("ABC123");
  number.setup();

  number.trigger_write(30.0F);

  EXPECT_FLOAT_EQ(number.state, 30.0F);
  EXPECT_EQ(saved_value(number), std::optional<float>(30.0F));
}

// === The numbers that write a towel dryer's weather display ===

TEST(PlatformHeaterSettingNumber, AForecastOfMinusOneDegreeIsShownAsMinusOneAndANegativeReadBackReplacesTheValue) {
  ClimateControlsHub hub;
  hub.add_heater();
  TestableDurationNumber number(DeviceReading::WEATHER_MIN_TEMPERATURE);
  number.set_parent(&hub);
  number.set_device_id("ABC123");
  number.setup();
  EXPECT_FALSE(number.has_state()) << "nothing is shown before the first read";

  hub.deliver([](IoDevice &r) { test::store_reading(r, DeviceReading::WEATHER_MIN_TEMPERATURE, -1); });
  ASSERT_TRUE(number.has_state()) << "-1 is a value, not the wire helpers' no value";
  EXPECT_FLOAT_EQ(number.state, -1.0F);

  number.trigger_write(-3.0F);
  ASSERT_EQ(hub.heater_writes.size(), 1u);
  EXPECT_EQ(std::get<ReadingRef>(hub.heater_writes[0].steps[0].target), DeviceReading::WEATHER_MIN_TEMPERATURE);
  EXPECT_FLOAT_EQ(hub.heater_writes[0].steps[0].value, -3.0F) << "the row turns it into the byte FD";
  EXPECT_FLOAT_EQ(number.state, -1.0F) << "the old value shows until the dryer has read it back";
  hub.report_heater_step(1, 0);
  hub.deliver([](IoDevice &r) { test::store_reading(r, DeviceReading::WEATHER_MIN_TEMPERATURE, -3); });
  EXPECT_FLOAT_EQ(number.state, -3.0F);
}

TEST(PlatformHeaterSettingNumber, TheWeatherNumbersShowOnlyTheirOwnRegisterAndFollowTheBridge) {
  ClimateControlsHub hub;
  hub.add_heater();
  TestableDurationNumber maximum(DeviceReading::WEATHER_MAX_TEMPERATURE);
  maximum.set_parent(&hub);
  maximum.set_device_id("ABC123");
  maximum.setup();

  hub.deliver([](IoDevice &r) { test::store_reading(r, DeviceReading::WEATHER_MIN_TEMPERATURE, -3); });
  EXPECT_FALSE(maximum.has_state()) << "the minimum is not the maximum";

  hub.deliver([](IoDevice &r) { test::store_reading(r, DeviceReading::WEATHER_MAX_TEMPERATURE, 14); });
  EXPECT_FLOAT_EQ(maximum.state, 14.0F);
  hub.deliver([](IoDevice &r) { test::store_reading(r, DeviceReading::WEATHER_MAX_TEMPERATURE, 5); });
  EXPECT_FLOAT_EQ(maximum.state, 5.0F) << "a value the vendor's bridge wrote shows at the next poll";
}

TEST(PlatformHeaterSettingNumber, ARefusedWeatherWriteKeepsTheOldValueAndLogsTheNegativeValue) {
  ClimateControlsHub hub;
  hub.add_heater();
  hub.deliver([](IoDevice &r) { test::store_reading(r, DeviceReading::WEATHER_MIN_TEMPERATURE, 2); });
  TestableDurationNumber number(DeviceReading::WEATHER_MIN_TEMPERATURE);
  number.set_parent(&hub);
  number.set_device_id("ABC123");
  number.setup();
  test::LogCapture log(true);

  number.trigger_write(-3.0F);
  hub.report_heater_step(1, 0, HeaterWriteStepResult::NOT_ACKNOWLEDGED);

  ASSERT_EQ(log.count('W'), 1u);
  EXPECT_NE(log.lines().back().text.find("-3"), std::string::npos) << "the line says which value was not written";
  EXPECT_FLOAT_EQ(number.state, 2.0F);
}

TEST(PlatformHeaterSettingNumber, AWriteWithAFractionThatWasNotWrittenIsLoggedWithItsFraction) {
  ClimateControlsHub hub;
  hub.add_heater();
  TestableDurationNumber number(DeviceReading::WEATHER_MIN_TEMPERATURE);
  number.set_parent(&hub);
  number.set_device_id("ABC123");
  number.setup();
  test::LogCapture log(true);

  number.trigger_write(-2.5F);
  hub.report_heater_step(1, 0, HeaterWriteStepResult::NOT_ACKNOWLEDGED);

  ASSERT_EQ(log.count('W'), 1u);
  EXPECT_NE(log.lines().back().text.find("-2.5 was not written"), std::string::npos)
      << "the value as asked, not rounded to a whole number it never was: " << log.lines().back().text;
}

// === The select that writes a towel dryer's weather icon ===

TEST(PlatformHeaterSettingSelect, HasNoStateUntilTheDryerHasReportedACode) {
  ClimateControlsHub hub;
  hub.add_heater();
  WeatherConditionSelect select;
  select.set_parent(&hub);
  select.set_device_id("ABC123");
  select.setup();

  EXPECT_TRUE(select.get_state().empty()) << "no restored guess: nothing shows until a reply";

  hub.deliver([](IoDevice &r) { test::store_reading(r, DeviceReading::WEATHER_CONDITION, 6); });
  EXPECT_EQ(select.get_state(), "cloud");
}

TEST(PlatformHeaterSettingSelect, EitherCodeOfAPairShowsTheNameOfTheIconAndCodeZeroShowsNone) {
  ClimateControlsHub hub;
  hub.add_heater();
  WeatherConditionSelect select;
  select.set_parent(&hub);
  select.set_device_id("ABC123");
  select.setup();

  for (const auto &[code, name] : std::vector<std::pair<int, const char *>>{{0, "none"},
                                                                            {1, "sun"},
                                                                            {2, "sun"},
                                                                            {3, "sun_cloud"},
                                                                            {4, "sun_cloud"},
                                                                            {13, "sun_cloud_rain"},
                                                                            {14, "sun_cloud_rain"},
                                                                            {19, "frost"},
                                                                            {20, "frost"}}) {
    hub.deliver([code = code](IoDevice &r) { test::store_reading(r, DeviceReading::WEATHER_CONDITION, code); });
    EXPECT_EQ(select.get_state(), name) << code;
  }
}

TEST(PlatformHeaterSettingSelect, ACodeThatHasNoNameLeavesTheStateAsItWas) {
  ClimateControlsHub hub;
  hub.add_heater();
  WeatherConditionSelect select;
  select.set_parent(&hub);
  select.set_device_id("ABC123");
  select.setup();
  hub.deliver([](IoDevice &r) { test::store_reading(r, DeviceReading::WEATHER_CONDITION, 4); });

  hub.deliver([](IoDevice &r) { test::store_reading(r, DeviceReading::WEATHER_CONDITION, 21); });

  EXPECT_EQ(select.get_state(), "sun_cloud");
}

TEST(PlatformHeaterSettingSelect, ABoilerModeTheHubHasNoOptionForShowsOtherAndChoosingOtherSendsNothing) {
  ClimateControlsHub hub;
  hub.add_heater();
  BoilerHeatingModeSelect select;
  select.set_parent(&hub);
  select.set_device_id("ABC123");
  select.setup();
  hub.deliver([](IoDevice &r) { test::store_reading(r, DeviceReading::BOILER_HEATING_MODE, 2); });
  EXPECT_EQ(select.get_state(), "eco");

  for (const int mode : {0, 4, 5, 6}) {
    hub.deliver([mode](IoDevice &r) { test::store_reading(r, DeviceReading::BOILER_HEATING_MODE, mode); });
    EXPECT_EQ(select.get_state(), "other") << mode;
  }
  test::LogCapture log;
  select.trigger_write("other");
  EXPECT_TRUE(hub.heater_writes.empty());
  EXPECT_EQ(log.count('W'), 1u) << "one log line";
  select.trigger_write("stop");
  EXPECT_EQ(hub.heater_writes.size(), 1u) << "the named modes are written";
}

TEST(PlatformHeaterSettingSelect, PublishesWhatIsAlreadyKnownAtSetup) {
  ClimateControlsHub hub;
  hub.add_heater();
  hub.deliver([](IoDevice &r) { test::store_reading(r, DeviceReading::WEATHER_CONDITION, 11); });
  WeatherConditionSelect select;
  select.set_parent(&hub);
  select.set_device_id("ABC123");
  select.setup();

  EXPECT_EQ(select.get_state(), "cloud_rain");
}

TEST(PlatformHeaterSettingSelect, ShowsOnlyItsOwnReading) {
  ClimateControlsHub hub;
  hub.add_heater();
  WeatherConditionSelect select;
  select.set_parent(&hub);
  select.set_device_id("ABC123");
  select.setup();

  hub.deliver([](IoDevice &r) { test::store_reading(r, DeviceReading::WEATHER_MAX_TEMPERATURE, 14); });

  EXPECT_TRUE(select.get_state().empty());
}

TEST(PlatformHeaterSettingSelect, QueuesTheValueOfTheOptionAndShowsTheNameTheDryerReadsBack) {
  ClimateControlsHub hub;
  hub.add_heater();
  hub.deliver([](IoDevice &r) { test::store_reading(r, DeviceReading::WEATHER_CONDITION, 1); });
  WeatherConditionSelect select;
  select.set_parent(&hub);
  select.set_device_id("ABC123");
  select.setup();

  select.trigger_write("cloud");

  ASSERT_EQ(hub.heater_writes.size(), 1u);
  EXPECT_EQ(hub.heater_writes[0].device_id, "ABC123");
  ASSERT_EQ(hub.heater_writes[0].steps.size(), 1u);
  EXPECT_EQ(std::get<ReadingRef>(hub.heater_writes[0].steps[0].target), DeviceReading::WEATHER_CONDITION);
  EXPECT_FLOAT_EQ(hub.heater_writes[0].steps[0].value, 6.0F) << "the code the bridge sends for a cloud";
  EXPECT_EQ(select.get_state(), "sun") << "the old icon shows until the dryer has read the new one back";

  hub.report_heater_step(1, 0);
  EXPECT_EQ(select.get_state(), "sun") << "an accepted write is not a confirmed icon";
  hub.deliver([](IoDevice &r) { test::store_reading(r, DeviceReading::WEATHER_CONDITION, 6); });
  EXPECT_EQ(select.get_state(), "cloud");
}

TEST(PlatformHeaterSettingSelect, EveryOptionQueuesTheCodeOfItsPairAndTheNamedValueShowsBack) {
  for (const WeatherIcon &icon : weather_icons()) {
    ClimateControlsHub hub;
    hub.add_heater();
    WeatherConditionSelect select;
    select.set_parent(&hub);
    select.set_device_id("ABC123");
    select.setup();

    select.trigger_write(icon.name);

    ASSERT_EQ(hub.heater_writes.size(), 1u) << icon.name;
    EXPECT_FLOAT_EQ(hub.heater_writes[0].steps[0].value, static_cast<float>(icon.written_code)) << icon.name;
    hub.deliver([&icon](IoDevice &r) { test::store_reading(r, DeviceReading::WEATHER_CONDITION, icon.written_code); });
    EXPECT_EQ(select.get_state(), icon.name);
  }
}

TEST(PlatformHeaterSettingSelect, AnOptionTheRowDoesNotKnowQueuesNothingAndIsLogged) {
  ClimateControlsHub hub;
  hub.add_heater();
  WeatherConditionSelect select;
  select.set_parent(&hub);
  select.set_device_id("ABC123");
  select.setup();
  test::LogCapture log;

  select.trigger_write("hail");

  EXPECT_TRUE(hub.heater_writes.empty());
  EXPECT_EQ(log.count('W'), 1u);
}

TEST(PlatformHeaterSettingSelect, ARefusedWriteKeepsTheOldIconAndIsLogged) {
  ClimateControlsHub hub;
  hub.add_heater();
  hub.deliver([](IoDevice &r) { test::store_reading(r, DeviceReading::WEATHER_CONDITION, 1); });
  WeatherConditionSelect select;
  select.set_parent(&hub);
  select.set_device_id("ABC123");
  select.setup();
  test::LogCapture log;

  select.trigger_write("cloud");
  hub.report_heater_step(1, 0, HeaterWriteStepResult::NOT_ACKNOWLEDGED);
  hub.report_heater_write({.ticket = 1, .kind = HeaterWriteReportKind::DONE});

  EXPECT_EQ(log.count('W'), 1u) << "the line that says the icon was not written";
  EXPECT_EQ(select.get_state(), "sun");
}

TEST(PlatformHeaterSettingSelect, TheReportsOfAnotherRequestAreNotItsOwn) {
  ClimateControlsHub hub;
  hub.add_heater();
  WeatherConditionSelect select;
  select.set_parent(&hub);
  select.set_device_id("ABC123");
  select.setup();
  test::LogCapture log;

  hub.report_heater_write({.ticket = 99,
                           .kind = HeaterWriteReportKind::STEP,
                           .step = {.target = DeviceReading::WEATHER_CONDITION},
                           .result = HeaterWriteStepResult::NOT_ACKNOWLEDGED});

  EXPECT_EQ(log.count('W'), 0u);
}

TEST(PlatformHeaterSettingSelect, ACodeWithoutAnOptionIsNotShownAndIsLoggedOnce) {
  ClimateControlsHub hub;
  hub.add_heater();
  WeatherConditionSelect select;
  select.set_parent(&hub);
  select.set_device_id("ABC123");
  select.setup();
  test::LogCapture log;

  hub.deliver([](IoDevice &r) { test::store_reading(r, DeviceReading::WEATHER_CONDITION, 21); });
  hub.deliver([](IoDevice &r) { test::store_reading(r, DeviceReading::WEATHER_CONDITION, 21); });

  EXPECT_TRUE(select.get_state().empty());
  EXPECT_EQ(log.count('W'), 1u);
}

TEST(PlatformHeaterSettingSelect, WithoutAHeatingPortNothingIsQueuedAndNothingBreaks) {
  test::DevicePortDouble device_only;
  WeatherConditionSelect select;
  select.set_parent(&device_only);
  select.set_device_id("ABC123");
  select.setup();

  select.trigger_write("cloud");

  EXPECT_TRUE(select.get_state().empty());
}
