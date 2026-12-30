/// @file platform_climate_test.cpp
/// @brief Tests for the experimental IO-Homecontrol climate platform (CMD_WRITE_PRIVATE 0x20).

#include "platform_climate.h"
#include "reading_store.h"
#include "hub_port_doubles.h"
#include "log_capture.h"
#include "test_helpers.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <cinttypes>
#include <cmath>
#include <deque>
#include <functional>
#include <map>
#include <string>
#include <vector>

using namespace esphome::home_io_control;
using namespace esphome::climate;

namespace {

/// The heater's hub: the device port holds the device, the heating port records the requests the entity queues. The
/// test plays the hub's side with accept(), reject() and finish(): the reports the heater controller makes and the
/// edits of the heater's record its reads make, each edit followed by one notification as a stored read is. The double
/// holds no rule of the heater controller: what the controller reads and sends is tested at the controller.
class MockHubClimate : public test::DevicePortDouble, public test::HeatingPortDouble {
 public:
  MockHubClimate() { this->confirmed_states_only = true; }

  /// A change of the heater's stored record, as a decoded reply makes it.
  using RecordEdit = std::function<void(IoDevice &)>;

  /// Store @p edits in the heater's record, in order, a notification after each, as the reads of the controller do.
  void store(const std::vector<RecordEdit> &edits) {
    for (const RecordEdit &edit : edits) {
      IoDevice *dev = this->registry_.get("ABC123");
      if (dev == nullptr)
        return;
      edit(*dev);
      this->registry_.notify("ABC123");
    }
  }

  /// The plan the controller makes for a step of a queued request, on what the record holds now and with the heater
  /// having said what it runs (plan_heating_write(), which has its own tests).
  /// @param ticket The request, 1-based.
  /// @param step The step of the request.
  [[nodiscard]] HeatingWritePlan plan_of(uint32_t ticket, size_t step) {
    const IoDevice *dev = this->registry_.get("ABC123");
    const HeatingProfile *profile = dev != nullptr ? find_heating_profile(*dev) : nullptr;
    const auto &request = std::get<HeatingWriteRequest>(this->heater_writes.at(ticket - 1).steps.at(step).target);
    return profile != nullptr
               ? plan_heating_write(*profile, request, heating_device_facts(dev, true, this->period_registers))
               : HeatingWritePlan{};
  }

  /// The registers the heater answered for its period: an eco period of a radiator with a comfort setpoint of 19.0.
  ProgrammeRegisterReads period_registers = {.override_c = 0.0F, .in_force_c = 17.5F, .comfort_c = 19.0F};

  /// The heater accepted the write of a step: its STEP report, then the edits the read-back makes, then its
  /// STEP_OVER report.
  /// @param plan The plan the controller made for the step.
  /// @param read_back The edits of the record the read-back stores.
  void accept(uint32_t ticket, size_t step, const HeatingWritePlan &plan,
              const std::vector<RecordEdit> &read_back = {}) {
    // The controller plans with the record's profile and reports it with the plan.
    const IoDevice *dev = this->registry_.get("ABC123");
    HeaterWriteReport report{.ticket = ticket,
                             .kind = HeaterWriteReportKind::STEP,
                             .step = this->heater_writes.at(ticket - 1).steps.at(step),
                             .result = HeaterWriteStepResult::ACCEPTED,
                             .plan = plan,
                             .profile = dev != nullptr ? find_heating_profile(*dev) : nullptr};
    this->report_heater_write(report);
    this->store(read_back);
    report.kind = HeaterWriteReportKind::STEP_OVER;
    this->report_heater_write(report);
  }

  /// A step that was not accepted or not sent: its STEP report, then its STEP_OVER report.
  void reject(uint32_t ticket, size_t step, HeaterWriteStepResult result = HeaterWriteStepResult::NOT_ACKNOWLEDGED,
              const HeatingWritePlan &plan = {}) {
    this->report_heater_step(ticket, step, result, plan);
    this->report_heater_step_over(ticket, step, result, plan);
  }

  /// The hub ends the request.
  void finish(uint32_t ticket) { this->report_heater_write({.ticket = ticket, .kind = HeaterWriteReportKind::DONE}); }

  /// The heater accepts every step of a request, each with the plan the controller makes and a read-back that stores
  /// nothing, and the request ends.
  void run_accepted(uint32_t ticket) {
    for (size_t step = 0; step < this->heater_writes.at(ticket - 1).steps.size(); ++step)
      this->accept(ticket, step, this->plan_of(ticket, step));
    this->finish(ticket);
  }

  /// The HeatingWriteRequest of one step of a queued request.
  [[nodiscard]] const HeatingWriteRequest &request_of(uint32_t ticket, size_t step) const {
    return std::get<HeatingWriteRequest>(this->heater_writes.at(ticket - 1).steps.at(step).target);
  }
};

// === Record edits (what the heater's record holds after a read) ===

MockHubClimate::RecordEdit stores(DeviceRegister fn, float value) {
  return [fn, value](IoDevice &dev) { test::store_reading(dev, fn, value); };
}

/// The heater answered the read of its temperature in force: REPORTED with `value_c`, or ABSENT / UNKNOWN.
MockHubClimate::RecordEdit in_force_is(InForceSupport support, float value_c = NAN) {
  return [support, value_c](IoDevice &dev) {
    test::set_in_force_support(dev, support);
    if (support == InForceSupport::REPORTED && !std::isnan(value_c))
      test::store_reading(dev, test::in_force_row_of(dev)->reading, value_c);
  };
}

IOHomeClimate make_bound_climate(MockHubClimate &hub, DeviceType type = DeviceType::ELECTRICAL_HEATER,
                                 uint8_t subtype = 1) {
  IOHomeClimate entity;
  entity.set_parent(&hub);
  entity.set_device_id("ABC123");
  entity.set_device_type(type);
  entity.set_subtype(subtype);
  return entity;
}

void perform_mode(IOHomeClimate &entity, ClimateMode mode) {
  auto call = entity.make_call();
  call.set_mode(mode);
  call.perform();
}

/// The hub runs the latest queued request and the heater accepts every step of it.
void accept_latest(MockHubClimate &hub) { hub.run_accepted(static_cast<uint32_t>(hub.heater_writes.size())); }

}  // namespace

TEST(PlatformClimate, TraitsAdvertiseRangeModesAndPresets) {
  MockHubClimate hub;
  IOHomeClimate entity = make_bound_climate(hub);
  const ClimateTraits traits = entity.traits();

  EXPECT_FLOAT_EQ(traits.get_visual_min_temperature(), 7.0F);
  EXPECT_FLOAT_EQ(traits.get_visual_max_temperature(), 28.0F);
  EXPECT_FLOAT_EQ(traits.get_visual_target_temperature_step(), 0.5F);
  EXPECT_TRUE(traits.get_supports_current_temperature());
  EXPECT_TRUE(traits.get_supports_action());

  EXPECT_TRUE(traits.supports_mode(CLIMATE_MODE_OFF));
  EXPECT_TRUE(traits.supports_mode(CLIMATE_MODE_HEAT));
  EXPECT_TRUE(traits.supports_mode(CLIMATE_MODE_AUTO));
  EXPECT_FALSE(traits.supports_mode(CLIMATE_MODE_COOL));
}

TEST(PlatformClimate, SetupRegistersTheProgramAndAutoCustomPresets) {
  MockHubClimate hub;
  IOHomeClimate entity = make_bound_climate(hub);
  entity.setup();

  EXPECT_EQ(entity.get_supported_custom_presets(), (std::vector<std::string>{"Program", "Auto"}));
  EXPECT_FALSE(entity.is_failed());
}

TEST(PlatformClimate, NonClimateDeviceBindingIsRejectedInSetup) {
  MockHubClimate hub;
  IOHomeClimate entity = make_bound_climate(hub, DeviceType::ROLLER_SHUTTER);
  entity.setup();
  EXPECT_TRUE(entity.is_failed()) << "a known non-climate io_device_type must fail the entity";
}

TEST(PlatformClimate, ClimateTypeWithoutAPlatformIsRejectedInSetup) {
  MockHubClimate hub;
  // The Atlantic heat pump and exterior heating have no heating profile (the latter is a fan).
  IOHomeClimate atlantic = make_bound_climate(hub, DeviceType::HEAT_PUMP, 1);
  atlantic.setup();
  EXPECT_TRUE(atlantic.is_failed()) << "the Atlantic heat pump has no heating profile";

  IOHomeClimate exterior = make_bound_climate(hub, DeviceType::EXTERIOR_HEATING, 0);
  exterior.setup();
  EXPECT_TRUE(exterior.is_failed());

  IOHomeClimate thermostat = make_bound_climate(hub, DeviceType::HEATING_TEMPERATURE_INTERFACE, 0);
  thermostat.setup();
  EXPECT_FALSE(thermostat.is_failed());
  IOHomeClimate pump = make_bound_climate(hub, DeviceType::HEAT_PUMP, 0);
  pump.setup();
  EXPECT_FALSE(pump.is_failed());

  IOHomeClimate plain_heater = make_bound_climate(hub, DeviceType::ELECTRICAL_HEATER, 0);
  plain_heater.setup();
  EXPECT_FALSE(plain_heater.is_failed()) << "the plain electrical heater is driven with heating levels";
}

TEST(PlatformClimate, SystemKeyOptionReachesTheRegisteredDevice) {
  MockHubClimate hub;
  IOHomeClimate entity = make_bound_climate(hub);
  entity.set_system_key("00112233445566778899AABBCCDDEEFF");
  entity.setup();

  const IoDevice *dev = hub.get_device("ABC123");
  ASSERT_NE(dev, nullptr);
  ASSERT_TRUE(dev->has_system_key);
  const uint8_t expected[AES_KEY_SIZE] = {0x00, 0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77,
                                          0x88, 0x99, 0xAA, 0xBB, 0xCC, 0xDD, 0xEE, 0xFF};
  EXPECT_EQ(0, memcmp(dev->system_key, expected, AES_KEY_SIZE));
}

TEST(PlatformClimate, WithoutASystemKeyOptionTheDeviceUsesTheHubKey) {
  MockHubClimate hub;
  IOHomeClimate entity = make_bound_climate(hub);
  entity.setup();

  const IoDevice *dev = hub.get_device("ABC123");
  ASSERT_NE(dev, nullptr);
  EXPECT_FALSE(dev->has_system_key);
}

TEST(PlatformClimate, UnknownDeviceTypeIsToleratedInSetup) {
  MockHubClimate hub;
  IOHomeClimate entity = make_bound_climate(hub, DeviceType::UNKNOWN);
  entity.setup();
  EXPECT_FALSE(entity.is_failed()) << "an unknown type is left for discovery to resolve";
}

// ========================================================================================
// State comes from the heater's replies
// ========================================================================================

namespace {

/// Publish `edit` applied to the device's stored record, as the hub does after a decoded reply.
void deliver_readings(MockHubClimate &hub, const std::function<void(IoDevice &)> &edit) {
  IoDevice dev = *hub.get_device("ABC123");
  edit(dev);
  hub.trigger_device_update("ABC123", dev, /*cache_device=*/true);
}

/// Publish `edit` applied to readings that carry the heater's answer to the read of its temperature in force,
/// as the hub does after the poll that read it: the heater is marked InForceSupport::REPORTED.
void deliver_programme_readings(MockHubClimate &hub, const std::function<void(IoDevice &)> &edit) {
  IoDevice dev = *hub.get_device("ABC123");
  edit(dev);
  test::set_in_force_support(dev, InForceSupport::REPORTED);
  hub.trigger_device_update("ABC123", dev, /*cache_device=*/true);
}

}  // namespace

TEST(PlatformClimate, PollReadingsDriveTheCard) {
  MockHubClimate hub;
  IOHomeClimate entity = make_bound_climate(hub);
  entity.setup();

  deliver_readings(hub, [](IoDevice &r) {
    test::store_reading(r, DeviceReading::ROOM_TEMPERATURE, 20.75F);
    test::store_reading(r, DeviceReading::SETPOINT, 19.5F);
    test::store_reading(r, DeviceReading::MODE, static_cast<int16_t>(HeatingMode::MANUAL));
    test::store_reading(r, DeviceReading::REGULATOR_STATE, static_cast<int16_t>(HeatingRegulatorState::HEATING));
    test::store_reading(r, DeviceReading::MAX_SETPOINT, 26.0F);
  });

  EXPECT_FLOAT_EQ(entity.current_temperature, 20.75F);
  EXPECT_FLOAT_EQ(entity.target_temperature, 19.5F);
  EXPECT_EQ(entity.mode, CLIMATE_MODE_HEAT);
  EXPECT_EQ(entity.action, CLIMATE_ACTION_HEATING);
  EXPECT_FLOAT_EQ(entity.traits().get_visual_max_temperature(), 26.0F) << "the heater's own maximum";
  EXPECT_EQ(entity.publish_count_, 1);

  // The same readings again change nothing and publish nothing.
  deliver_readings(hub, [](IoDevice &) {});
  EXPECT_EQ(entity.publish_count_, 1);
}

TEST(PlatformClimate, MaximumSetpointIsNeverPastWhatCanBeEncoded) {
  MockHubClimate hub;
  IOHomeClimate entity = make_bound_climate(hub);
  entity.setup();
  deliver_readings(hub, [](IoDevice &r) { test::store_reading(r, DeviceReading::MAX_SETPOINT, 30.0F); });
  EXPECT_FLOAT_EQ(entity.traits().get_visual_max_temperature(), HEATING_TEMP_MAX_C);
}

TEST(PlatformClimate, ObservedModesMapToHvacModesAndTheAutomaticPresets) {
  MockHubClimate hub;
  IOHomeClimate entity = make_bound_climate(hub);
  entity.setup();

  deliver_readings(
      hub, [](IoDevice &r) { test::store_reading(r, DeviceReading::MODE, static_cast<int16_t>(HeatingMode::AUTO)); });
  EXPECT_EQ(entity.mode, CLIMATE_MODE_AUTO);
  EXPECT_TRUE(entity.has_custom_preset());
  EXPECT_EQ(entity.get_custom_preset(), "Auto");

  deliver_readings(
      hub, [](IoDevice &r) { test::store_reading(r, DeviceReading::MODE, static_cast<int16_t>(HeatingMode::PROG)); });
  EXPECT_EQ(entity.mode, CLIMATE_MODE_AUTO);
  EXPECT_TRUE(entity.has_custom_preset());
  EXPECT_EQ(entity.get_custom_preset(), "Program");

  deliver_readings(
      hub, [](IoDevice &r) { test::store_reading(r, DeviceReading::MODE, static_cast<int16_t>(HeatingMode::MANUAL)); });
  EXPECT_EQ(entity.mode, CLIMATE_MODE_HEAT);
  EXPECT_FALSE(entity.has_custom_preset()) << "leaving program mode drops the Program preset";

  deliver_readings(hub, [](IoDevice &r) {
    test::store_reading(r, DeviceReading::MODE, static_cast<int16_t>(HeatingMode::EXTERNAL_SETPOINT));
  });
  EXPECT_EQ(entity.mode, CLIMATE_MODE_HEAT) << "an external setpoint is shown as heat";

  deliver_readings(
      hub, [](IoDevice &r) { test::store_reading(r, DeviceReading::MODE, static_cast<int16_t>(HeatingMode::OFF)); });
  EXPECT_EQ(entity.mode, CLIMATE_MODE_OFF);

  const int published = entity.publish_count_;
  deliver_readings(hub, [](IoDevice &r) { test::store_reading(r, DeviceReading::MODE, 9); });
  EXPECT_EQ(entity.mode, CLIMATE_MODE_OFF) << "an unknown mode value leaves the mode alone";
  EXPECT_EQ(entity.publish_count_, published);
}

TEST(PlatformClimate, ActionFollowsTheRegulatorAndAnOffHeaterIsNotIdle) {
  MockHubClimate hub;
  IOHomeClimate entity = make_bound_climate(hub);
  entity.setup();

  deliver_readings(hub, [](IoDevice &r) {
    test::store_reading(r, DeviceReading::MODE, static_cast<int16_t>(HeatingMode::MANUAL));
    test::store_reading(r, DeviceReading::REGULATOR_STATE, static_cast<int16_t>(HeatingRegulatorState::HEATING));
  });
  EXPECT_EQ(entity.action, CLIMATE_ACTION_HEATING);

  deliver_readings(hub, [](IoDevice &r) {
    test::store_reading(r, DeviceReading::REGULATOR_STATE, static_cast<int16_t>(HeatingRegulatorState::STANDBY));
  });
  EXPECT_EQ(entity.action, CLIMATE_ACTION_IDLE);

  deliver_readings(hub, [](IoDevice &r) {
    test::store_reading(r, DeviceReading::REGULATOR_STATE, static_cast<int16_t>(HeatingRegulatorState::NONE));
  });
  EXPECT_EQ(entity.action, CLIMATE_ACTION_IDLE);

  deliver_readings(
      hub, [](IoDevice &r) { test::store_reading(r, DeviceReading::MODE, static_cast<int16_t>(HeatingMode::OFF)); });
  EXPECT_EQ(entity.action, CLIMATE_ACTION_OFF);
}

TEST(PlatformClimate, ASensorFaultShowsNoCurrentTemperature) {
  MockHubClimate hub;
  IOHomeClimate entity = make_bound_climate(hub);
  entity.setup();

  deliver_readings(hub, [](IoDevice &r) { test::store_reading(r, DeviceReading::ROOM_TEMPERATURE, 18.0F); });
  ASSERT_FLOAT_EQ(entity.current_temperature, 18.0F);
  deliver_readings(
      hub, [](IoDevice &r) { test::store_reading(r, DeviceReading::ROOM_TEMPERATURE, NAN); });  // raw -1 decodes as NaN
  EXPECT_TRUE(std::isnan(entity.current_temperature));
}

TEST(PlatformClimate, UpdatesForOtherDevicesAreIgnored) {
  MockHubClimate hub;
  IOHomeClimate entity = make_bound_climate(hub);
  entity.setup();

  DeviceConfig config{};
  hub.add_device("DEF456", config);
  IoDevice other = *hub.get_device("DEF456");
  test::store_reading(other, DeviceReading::ROOM_TEMPERATURE, 25.0F);
  hub.trigger_device_update("DEF456", other, /*cache_device=*/true);

  EXPECT_TRUE(std::isnan(entity.current_temperature));
  EXPECT_EQ(entity.publish_count_, 0);
}

TEST(PlatformClimate, ReadBackReplacesTheAutoPresetWithProgram) {
  MockHubClimate hub;
  IOHomeClimate entity = make_bound_climate(hub);
  entity.setup();
  deliver_readings(
      hub, [](IoDevice &r) { test::store_reading(r, DeviceReading::MODE, static_cast<int16_t>(HeatingMode::AUTO)); });
  ASSERT_EQ(entity.get_custom_preset(), "Auto");

  deliver_readings(
      hub, [](IoDevice &r) { test::store_reading(r, DeviceReading::MODE, static_cast<int16_t>(HeatingMode::PROG)); });
  EXPECT_EQ(entity.mode, CLIMATE_MODE_AUTO);
  EXPECT_EQ(entity.get_custom_preset(), "Program");
}

TEST(PlatformClimate, ObservedProgramThenHeatDropsThePresetOnTheReadBack) {
  MockHubClimate hub;
  IOHomeClimate entity = make_bound_climate(hub);
  entity.setup();
  deliver_readings(
      hub, [](IoDevice &r) { test::store_reading(r, DeviceReading::MODE, static_cast<int16_t>(HeatingMode::PROG)); });

  perform_mode(entity, CLIMATE_MODE_HEAT);
  accept_latest(hub);
  EXPECT_EQ(entity.mode, CLIMATE_MODE_AUTO) << "the card waits for the read-back";
  EXPECT_EQ(entity.get_custom_preset(), "Program");

  deliver_readings(
      hub, [](IoDevice &r) { test::store_reading(r, DeviceReading::MODE, static_cast<int16_t>(HeatingMode::MANUAL)); });
  EXPECT_EQ(entity.mode, CLIMATE_MODE_HEAT);
  EXPECT_FALSE(entity.has_custom_preset());
}

TEST(PlatformClimate, SetupPollsTheHeaterLikeTheOtherPlatforms) {
  MockHubClimate hub;
  IOHomeClimate entity = make_bound_climate(hub);
  entity.set_status_poll_interval(120000);
  entity.setup();
  EXPECT_EQ(hub.status_poll_interval("ABC123"), 120000u);
}

// ========================================================================================
// Traits come from the heating profile
// ========================================================================================

namespace {

std::vector<ClimateMode> supported_modes(const ClimateTraits &traits) {
  std::vector<ClimateMode> modes;
  for (const ClimateMode mode : {CLIMATE_MODE_OFF, CLIMATE_MODE_HEAT_COOL, CLIMATE_MODE_COOL, CLIMATE_MODE_HEAT,
                                 CLIMATE_MODE_FAN_ONLY, CLIMATE_MODE_DRY, CLIMATE_MODE_AUTO}) {
    if (traits.supports_mode(mode))
      modes.push_back(mode);
  }
  return modes;
}

std::vector<ClimatePreset> supported_presets(const ClimateTraits &traits) {
  std::vector<ClimatePreset> presets;
  for (const ClimatePreset preset :
       {CLIMATE_PRESET_NONE, CLIMATE_PRESET_HOME, CLIMATE_PRESET_AWAY, CLIMATE_PRESET_BOOST, CLIMATE_PRESET_COMFORT,
        CLIMATE_PRESET_ECO, CLIMATE_PRESET_SLEEP, CLIMATE_PRESET_ACTIVITY}) {
    if (traits.supports_preset(preset))
      presets.push_back(preset);
  }
  return presets;
}

IOHomeClimate make_level_climate(MockHubClimate &hub) {
  return make_bound_climate(hub, DeviceType::ELECTRICAL_HEATER, 0);
}

}  // namespace

TEST(PlatformClimate, SetpointHeaterTraitsAreExactlyTheProfile) {
  MockHubClimate hub;
  IOHomeClimate entity = make_bound_climate(hub);
  entity.setup();
  const ClimateTraits traits = entity.traits();

  EXPECT_EQ(supported_modes(traits),
            (std::vector<ClimateMode>{CLIMATE_MODE_OFF, CLIMATE_MODE_HEAT, CLIMATE_MODE_AUTO}));
  EXPECT_TRUE(supported_presets(traits).empty());
  EXPECT_EQ(entity.get_supported_custom_presets(), (std::vector<std::string>{"Program", "Auto"}));
  EXPECT_TRUE(traits.get_supports_current_temperature());
  EXPECT_TRUE(traits.get_supports_action());
}

TEST(PlatformClimate, LevelHeaterTraitsAreExactlyTheProfile) {
  MockHubClimate hub;
  IOHomeClimate entity = make_level_climate(hub);
  entity.setup();
  ASSERT_FALSE(entity.is_failed());
  const ClimateTraits traits = entity.traits();

  EXPECT_EQ(supported_modes(traits), (std::vector<ClimateMode>{CLIMATE_MODE_OFF, CLIMATE_MODE_HEAT}));
  EXPECT_EQ(supported_presets(traits), (std::vector<ClimatePreset>{CLIMATE_PRESET_AWAY, CLIMATE_PRESET_BOOST,
                                                                   CLIMATE_PRESET_COMFORT, CLIMATE_PRESET_ECO}));
  EXPECT_EQ(entity.get_supported_custom_presets(), (std::vector<std::string>{"Comfort -1", "Comfort -2"}));
  EXPECT_FALSE(traits.get_supports_current_temperature()) << "a level heater reports no temperature";
  EXPECT_FALSE(traits.get_supports_action());
}

// ========================================================================================
// Heating-level control path
// ========================================================================================

TEST(PlatformClimate, PilotWireInterfaceOffersTheSixOrdersAndNoBoost) {
  MockHubClimate hub;
  IOHomeClimate entity = make_level_climate(hub);
  entity.set_device_model(DeviceModel::PILOT_WIRE_INTERFACE);
  entity.setup();
  ASSERT_FALSE(entity.is_failed());
  const ClimateTraits traits = entity.traits();

  EXPECT_EQ(supported_modes(traits), (std::vector<ClimateMode>{CLIMATE_MODE_OFF, CLIMATE_MODE_HEAT}));
  EXPECT_EQ(supported_presets(traits),
            (std::vector<ClimatePreset>{CLIMATE_PRESET_AWAY, CLIMATE_PRESET_COMFORT, CLIMATE_PRESET_ECO}));
  EXPECT_EQ(entity.get_supported_custom_presets(), (std::vector<std::string>{"Comfort -1", "Comfort -2"}));
  EXPECT_EQ(hub.get_device("ABC123")->model, DeviceModel::PILOT_WIRE_INTERFACE);
}

// The interface is sent no status read (issue #228), so the boot log shows no poll interval for it.
TEST(PlatformClimate, PilotWireInterfaceDumpShowsNoPollInterval) {
  MockHubClimate hub;
  IOHomeClimate entity = make_level_climate(hub);
  entity.set_device_model(DeviceModel::PILOT_WIRE_INTERFACE);
  entity.setup();
  const auto poll_lines = [&entity]() {
    test::LogCapture log;
    entity.dump_config();
    std::vector<std::string> formats;
    for (const auto &line : log.lines()) {
      if (line.format.find("Status Poll Interval") != std::string::npos)
        formats.push_back(line.format);
    }
    return formats;
  };

  EXPECT_EQ(poll_lines(),
            (std::vector<std::string>{"  Status Poll Interval: none (the device is sent no status read)"}));

  MockHubClimate plain_hub;
  IOHomeClimate plain = make_level_climate(plain_hub);
  plain.setup();
  test::LogCapture log;
  plain.dump_config();
  EXPECT_TRUE(std::ranges::any_of(log.lines(), [](const auto &line) {
    return line.format == "  Status Poll Interval: %" PRIu32 " ms";
  })) << "a plain level heater is polled";
}

TEST(PlatformClimate, ACommandedLevelPresetShowsAsTheReadBackWould) {
  // Before the first read, a preset stands in the way its level is read back: mode heat plus the preset.
  MockHubClimate hub;
  IOHomeClimate entity = make_level_climate(hub);
  entity.setup();

  auto call = entity.make_call();
  call.set_preset(std::string("Comfort -1"));
  call.perform();
  accept_latest(hub);
  EXPECT_EQ(entity.mode, CLIMATE_MODE_HEAT);
  EXPECT_EQ(entity.get_custom_preset(), "Comfort -1");
  EXPECT_EQ(entity.publish_count_, 1);
}

TEST(PlatformClimate, ObservedLevelsDriveModeAndPreset) {
  MockHubClimate hub;
  IOHomeClimate entity = make_level_climate(hub);
  entity.setup();

  deliver_readings(hub, [](IoDevice &r) { test::store_reading(r, DeviceReading::HEATING_LEVEL, heating_level::ECO); });
  EXPECT_EQ(entity.mode, CLIMATE_MODE_HEAT);
  ASSERT_TRUE(entity.preset.has_value());
  EXPECT_EQ(*entity.preset, CLIMATE_PRESET_ECO);

  deliver_readings(
      hub, [](IoDevice &r) { test::store_reading(r, DeviceReading::HEATING_LEVEL, heating_level::COMFORT_MINUS_1); });
  EXPECT_EQ(entity.get_custom_preset(), "Comfort -1");
  EXPECT_FALSE(entity.preset.has_value()) << "a custom preset replaces the standard one";

  deliver_readings(hub,
                   [](IoDevice &r) { test::store_reading(r, DeviceReading::HEATING_LEVEL, heating_level::BOOST); });
  EXPECT_FALSE(entity.has_custom_preset());
  EXPECT_EQ(*entity.preset, CLIMATE_PRESET_BOOST);

  deliver_readings(hub, [](IoDevice &r) { test::store_reading(r, DeviceReading::HEATING_LEVEL, heating_level::OFF); });
  EXPECT_EQ(entity.mode, CLIMATE_MODE_OFF);
  EXPECT_FALSE(entity.preset.has_value());
  EXPECT_FALSE(entity.has_custom_preset());

  const int published = entity.publish_count_;
  deliver_readings(
      hub, [](IoDevice &r) { test::store_reading(r, DeviceReading::HEATING_LEVEL, 0x20); });  // a level nobody defined
  EXPECT_EQ(entity.mode, CLIMATE_MODE_OFF);
  EXPECT_EQ(entity.publish_count_, published);
}

TEST(PlatformClimate, ALevelHeaterNeverShowsAnActionOrTemperature) {
  MockHubClimate hub;
  IOHomeClimate entity = make_level_climate(hub);
  entity.setup();
  deliver_readings(hub, [](IoDevice &r) {
    test::store_reading(r, DeviceReading::HEATING_LEVEL, heating_level::COMFORT);
    test::store_reading(r, DeviceReading::ROOM_TEMPERATURE,
                        20.0F);  // not part of this profile; must not leak onto the card
    test::store_reading(r, DeviceReading::REGULATOR_STATE, 2);
  });
  EXPECT_TRUE(std::isnan(entity.current_temperature));
  EXPECT_EQ(entity.action, CLIMATE_ACTION_OFF);
}

// ========================================================================================
// Temperature in the main parameter (heating temperature interface, heat pump)
// ========================================================================================

namespace {

IOHomeClimate make_thermostat(MockHubClimate &hub) {
  return make_bound_climate(hub, DeviceType::HEATING_TEMPERATURE_INTERFACE, 0);
}
IOHomeClimate make_pump(MockHubClimate &hub) { return make_bound_climate(hub, DeviceType::HEAT_PUMP, 0); }

}  // namespace

TEST(PlatformClimate, ThermostatTraitsAreExactlyTheProfile) {
  MockHubClimate hub;
  IOHomeClimate entity = make_thermostat(hub);
  entity.setup();
  const ClimateTraits traits = entity.traits();
  EXPECT_EQ(supported_modes(traits),
            (std::vector<ClimateMode>{CLIMATE_MODE_OFF, CLIMATE_MODE_HEAT, CLIMATE_MODE_AUTO}));
  EXPECT_EQ(supported_presets(traits), (std::vector<ClimatePreset>{CLIMATE_PRESET_COMFORT, CLIMATE_PRESET_ECO}));
  EXPECT_EQ(entity.get_supported_custom_presets(), (std::vector<std::string>{"Secured"}));
  EXPECT_TRUE(traits.get_supports_current_temperature()) << "the status reply's current field is the room temperature";
  EXPECT_FALSE(traits.get_supports_action());
  EXPECT_FLOAT_EQ(traits.get_visual_min_temperature(), 5.0F)
      << "the default encoding range holds the whole visual range";
  EXPECT_FLOAT_EQ(traits.get_visual_max_temperature(), 30.0F);
}

TEST(PlatformClimate, ATemperatureHeaterShowsTheRoomTemperatureItsStatusReported) {
  for (const DeviceType type : {DeviceType::HEATING_TEMPERATURE_INTERFACE, DeviceType::HEAT_PUMP}) {
    MockHubClimate hub;
    IOHomeClimate entity = make_bound_climate(hub, type, 0);
    entity.setup();
    EXPECT_TRUE(entity.traits().get_supports_current_temperature());

    deliver_readings(hub, [](IoDevice &r) {
      test::store_reading(r, DeviceReading::STATUS_SETPOINT, 21.0F);
      test::store_reading(r, DeviceReading::STATUS_ROOM_TEMPERATURE, 17.5F);
    });
    EXPECT_FLOAT_EQ(entity.target_temperature, 21.0F);
    EXPECT_FLOAT_EQ(entity.current_temperature, 17.5F);

    deliver_readings(hub, [](IoDevice &r) { clear_reading(r, DeviceReading::STATUS_ROOM_TEMPERATURE); });
    EXPECT_TRUE(std::isnan(entity.current_temperature)) << "a lost room temperature shows none";
    EXPECT_FLOAT_EQ(entity.target_temperature, 21.0F) << "and leaves the target alone";
  }
}

TEST(PlatformClimateRequest, HeatOnAThermostatSendsTheReportedTargetNeverTheRoomTemperature) {
  MockHubClimate hub;
  IOHomeClimate entity = make_thermostat(hub);
  entity.setup();
  deliver_readings(hub, [](IoDevice &r) {
    test::store_reading(r, DeviceReading::STATUS_SETPOINT, 20.5F);
    test::store_reading(r, DeviceReading::STATUS_ROOM_TEMPERATURE, 16.0F);
  });

  perform_mode(entity, CLIMATE_MODE_HEAT);

  ASSERT_EQ(hub.heater_writes.size(), 1u);
  EXPECT_FLOAT_EQ(hub.request_of(1, 0).shown_target_c, 20.5F);
}

TEST(PlatformClimateRequest, HeatOnAThermostatThatReportedOnlyItsRoomTemperatureHasNoTargetToSend) {
  MockHubClimate hub;
  IOHomeClimate entity = make_thermostat(hub);
  entity.setup();
  deliver_readings(hub, [](IoDevice &r) { test::store_reading(r, DeviceReading::STATUS_ROOM_TEMPERATURE, 16.0F); });
  EXPECT_FLOAT_EQ(entity.current_temperature, 16.0F);
  EXPECT_TRUE(std::isnan(entity.target_temperature));
  EXPECT_EQ(entity.mode, CLIMATE_MODE_OFF);

  perform_mode(entity, CLIMATE_MODE_HEAT);

  ASSERT_EQ(hub.heater_writes.size(), 1u);
  const HeatingWriteRequest request = hub.request_of(1, 0);
  EXPECT_TRUE(std::isnan(request.shown_target_c));
  const IoDevice *dev = hub.get_device("ABC123");
  ASSERT_NE(dev, nullptr);
  const HeatingProfile *profile = find_heating_profile(*dev);
  ASSERT_NE(profile, nullptr);
  EXPECT_EQ(plan_heating_write(*profile, request, heating_device_facts(dev, false)).kind, HeatingPlanKind::NONE)
      << "the plan does not fall back to the room temperature";
}

TEST(PlatformClimate, ThermostatCardNarrowsToANarrowerYamlEncodingRange) {
  MockHubClimate hub;
  IOHomeClimate entity = make_thermostat(hub);
  entity.set_temperature_range(10.0F, 25.0F);
  entity.setup();
  const ClimateTraits traits = entity.traits();
  EXPECT_FLOAT_EQ(traits.get_visual_min_temperature(), 10.0F);
  EXPECT_FLOAT_EQ(traits.get_visual_max_temperature(), 25.0F);
}

TEST(PlatformClimate, HeatPumpTraitsAreExactlyTheProfile) {
  MockHubClimate hub;
  IOHomeClimate entity = make_pump(hub);
  entity.setup();
  const ClimateTraits traits = entity.traits();
  EXPECT_EQ(supported_modes(traits), (std::vector<ClimateMode>{CLIMATE_MODE_OFF, CLIMATE_MODE_HEAT}))
      << "heat and off; no cooling";
  EXPECT_EQ(supported_presets(traits), (std::vector<ClimatePreset>{CLIMATE_PRESET_COMFORT, CLIMATE_PRESET_ECO}));
  EXPECT_EQ(entity.get_supported_custom_presets(), (std::vector<std::string>{"Setback", "Halted"}));
  EXPECT_FLOAT_EQ(traits.get_visual_min_temperature(), 5.0F);
  EXPECT_FLOAT_EQ(traits.get_visual_max_temperature(), 30.0F);
}

TEST(PlatformClimate, DeclaredReadingEntitiesAskTheHubToReadTheirReadings) {
  MockHubClimate asked;
  IOHomeClimate with_entities = make_thermostat(asked);
  with_entities.add_device_reading(DeviceReading::CENTRAL_HEATING_MODE);
  with_entities.add_device_reading(DeviceReading::OCCUPANCY_DETECTION);
  with_entities.setup();
  EXPECT_EQ(asked.device_readings,
            (std::vector<std::pair<std::string, DeviceReading>>{{"ABC123", DeviceReading::CENTRAL_HEATING_MODE},
                                                                {"ABC123", DeviceReading::OCCUPANCY_DETECTION}}));

  MockHubClimate not_asked;
  IOHomeClimate without_entities = make_thermostat(not_asked);
  without_entities.setup();
  EXPECT_TRUE(not_asked.device_readings.empty()) << "no entity, no extra read";
}

TEST(PlatformClimate, AnEntityThatAsksForItsClockAsksTheHubOnceAtSetupAndSendsNothing) {
  MockHubClimate asked;
  IOHomeClimate with_clock = make_thermostat(asked);
  with_clock.set_sync_clock(true);
  with_clock.setup();
  EXPECT_EQ(asked.clock_syncs, (std::vector<std::string>{"ABC123"}));
  EXPECT_TRUE(asked.heater_writes.empty()) << "asking is not a write: the port's call sends nothing";

  MockHubClimate not_asked;
  IOHomeClimate without_clock = make_thermostat(not_asked);
  without_clock.setup();
  EXPECT_TRUE(not_asked.clock_syncs.empty()) << "no sync_clock, no ask";

  MockHubClimate declined;
  IOHomeClimate declined_clock = make_thermostat(declined);
  declined_clock.set_sync_clock(false);
  declined_clock.setup();
  EXPECT_TRUE(declined.clock_syncs.empty());
}

TEST(PlatformClimate, ObservedAliasAndTemperatureDrivePresetAndTargetNotTheCommandedMode) {
  MockHubClimate hub;
  IOHomeClimate entity = make_thermostat(hub);
  entity.setup();
  perform_mode(entity, CLIMATE_MODE_AUTO);
  accept_latest(hub);

  deliver_readings(
      hub, [](IoDevice &r) { test::store_reading(r, DeviceReading::HEATING_LEVEL, heating_alias::THERMOSTAT_ECO); });
  ASSERT_TRUE(entity.preset.has_value());
  EXPECT_EQ(*entity.preset, CLIMATE_PRESET_ECO);
  EXPECT_EQ(entity.mode, CLIMATE_MODE_AUTO) << "the mode is the last command: nothing reads it back";

  deliver_readings(hub,
                   [](IoDevice &r) { test::store_reading(r, DeviceReading::HEATING_LEVEL, heating_alias::SECURED); });
  EXPECT_EQ(entity.get_custom_preset(), "Secured");

  deliver_readings(hub, [](IoDevice &r) {
    clear_reading(r, DeviceReading::HEATING_LEVEL);
    test::store_reading(r, DeviceReading::STATUS_SETPOINT, 21.5F);
  });
  EXPECT_FLOAT_EQ(entity.target_temperature, 21.5F);
  EXPECT_FALSE(entity.preset.has_value()) << "a plain temperature is on no alias preset";
  EXPECT_FALSE(entity.has_custom_preset());
  EXPECT_EQ(entity.mode, CLIMATE_MODE_AUTO);
}

TEST(PlatformClimate, WithoutACommandedModeADeviceThatReportsIsShownAsHeating) {
  MockHubClimate hub;
  IOHomeClimate entity = make_pump(hub);
  entity.setup();
  EXPECT_EQ(entity.mode, CLIMATE_MODE_OFF);
  deliver_readings(
      hub, [](IoDevice &r) { test::store_reading(r, DeviceReading::HEATING_LEVEL, heating_alias::HEAT_PUMP_ECO); });
  EXPECT_EQ(entity.mode, CLIMATE_MODE_HEAT);
  EXPECT_EQ(*entity.preset, CLIMATE_PRESET_ECO);

  perform_mode(entity, CLIMATE_MODE_OFF);
  accept_latest(hub);
  deliver_readings(hub,
                   [](IoDevice &r) { test::store_reading(r, DeviceReading::HEATING_LEVEL, heating_alias::COMFORT); });
  EXPECT_EQ(entity.mode, CLIMATE_MODE_OFF) << "a commanded mode is not overwritten by a reading that cannot tell";
}

// ========================================================================================
// Towel dryer (52/1, io_model: towel_dryer): its own mode register and a separate preset register
// ========================================================================================

namespace {

IOHomeClimate make_towel_climate(MockHubClimate &hub) {
  IOHomeClimate entity = make_bound_climate(hub);
  entity.set_device_model(DeviceModel::TOWEL_DRYER);
  return entity;
}

void perform_preset(IOHomeClimate &entity, ClimatePreset preset) {
  auto call = entity.make_call();
  call.set_preset(preset);
  call.perform();
}

void perform_custom_preset(IOHomeClimate &entity, const char *name) {
  auto call = entity.make_call();
  call.set_preset(std::string(name));
  call.perform();
}

}  // namespace

TEST(PlatformClimate, TowelDryerTraitsAreExactlyItsProfileWithNoRadiatorPresets) {
  MockHubClimate hub;
  IOHomeClimate entity = make_towel_climate(hub);
  entity.setup();
  ASSERT_FALSE(entity.is_failed());
  const ClimateTraits traits = entity.traits();

  EXPECT_EQ(supported_modes(traits),
            (std::vector<ClimateMode>{CLIMATE_MODE_OFF, CLIMATE_MODE_HEAT, CLIMATE_MODE_AUTO}));
  EXPECT_EQ(supported_presets(traits), (std::vector<ClimatePreset>{CLIMATE_PRESET_NONE, CLIMATE_PRESET_BOOST}))
      << "every preset sends a command: comfort and eco are the heating_level sensor's, not the card's";
  EXPECT_EQ(entity.get_supported_custom_presets(), (std::vector<std::string>{"Drying"}))
      << "no Program / Auto: PROG is the dryer's auto mode";
  EXPECT_TRUE(traits.get_supports_current_temperature());
  EXPECT_TRUE(traits.get_supports_action());
  EXPECT_EQ(hub.get_device("ABC123")->model, DeviceModel::TOWEL_DRYER) << "the model reaches the device record";
}

TEST(PlatformClimate, TowelDryerModeComesFromItsModeRegisterNotTheRadiators) {
  MockHubClimate hub;
  IOHomeClimate entity = make_towel_climate(hub);
  entity.setup();

  deliver_readings(hub, [](IoDevice &r) {
    test::store_reading(r, DeviceReading::MODE,
                        static_cast<int16_t>(HeatingMode::OFF));  // register 0x0100 is not the dryer's mode
    test::store_reading(r, DeviceReading::TOWEL_MODE, static_cast<int16_t>(TowelDryerMode::MANUAL));
  });
  EXPECT_EQ(entity.mode, CLIMATE_MODE_HEAT);

  deliver_readings(hub, [](IoDevice &r) {
    test::store_reading(r, DeviceReading::TOWEL_MODE, static_cast<int16_t>(TowelDryerMode::PROG));
  });
  EXPECT_EQ(entity.mode, CLIMATE_MODE_AUTO);
  EXPECT_FALSE(entity.has_custom_preset()) << "PROG is auto, with no Program preset";

  deliver_readings(hub, [](IoDevice &r) {
    test::store_reading(r, DeviceReading::TOWEL_MODE, static_cast<int16_t>(TowelDryerMode::OFF));
  });
  EXPECT_EQ(entity.mode, CLIMATE_MODE_OFF);

  deliver_readings(hub, [](IoDevice &r) {
    test::store_reading(r, DeviceReading::TOWEL_MODE, static_cast<int16_t>(TowelDryerMode::AUTO));
  });
  EXPECT_EQ(entity.mode, CLIMATE_MODE_OFF) << "value 1 has never been seen and maps to nothing";
}

TEST(PlatformClimate, TowelDryerBoostAndDryingAreShownFromTheTemporaryStateAndSurviveEveryPoll) {
  MockHubClimate hub;
  IOHomeClimate entity = make_towel_climate(hub);
  entity.setup();

  deliver_readings(hub, [](IoDevice &r) {
    test::store_reading(r, DeviceReading::TOWEL_MODE, static_cast<int16_t>(TowelDryerMode::MANUAL));
    test::store_reading(r, DeviceReading::TEMPORARY_STATE, static_cast<int16_t>(HeatingTemporaryState::BOOST));
  });
  EXPECT_EQ(entity.mode, CLIMATE_MODE_HEAT);
  ASSERT_TRUE(entity.preset.has_value());
  EXPECT_EQ(*entity.preset, CLIMATE_PRESET_BOOST);

  // The next poll reads the same mode: a mode entry without a preset must not wipe the boost.
  const int published = entity.publish_count_;
  deliver_readings(hub, [](IoDevice &) {});
  ASSERT_TRUE(entity.preset.has_value());
  EXPECT_EQ(*entity.preset, CLIMATE_PRESET_BOOST);
  EXPECT_EQ(entity.publish_count_, published) << "nothing changed, nothing published";

  deliver_readings(hub, [](IoDevice &r) {
    test::store_reading(r, DeviceReading::TEMPORARY_STATE, static_cast<int16_t>(HeatingTemporaryState::DRYING));
  });
  EXPECT_TRUE(entity.has_custom_preset());
  EXPECT_EQ(entity.get_custom_preset(), "Drying");
  EXPECT_EQ(entity.mode, CLIMATE_MODE_HEAT) << "drying does not change the base mode";

  deliver_readings(hub, [](IoDevice &r) {
    test::store_reading(r, DeviceReading::TEMPORARY_STATE, static_cast<int16_t>(HeatingTemporaryState::NONE));
  });
  EXPECT_FALSE(entity.has_custom_preset());
  ASSERT_TRUE(entity.preset.has_value());
  EXPECT_EQ(*entity.preset, CLIMATE_PRESET_NONE);
}

TEST(PlatformClimate, TowelDryerShowsTheTemperatureInForceAndNoPresetForThePeriodWhileItsProgrammeRuns) {
  MockHubClimate hub;
  IOHomeClimate entity = make_towel_climate(hub);
  entity.setup();

  deliver_readings(hub, [](IoDevice &r) {
    test::store_programme_readings(r, TowelDryerMode::PROG, HeatingTemporaryState::NONE, 20.0F, heating_level::COMFORT);
  });
  EXPECT_EQ(entity.mode, CLIMATE_MODE_AUTO);
  ASSERT_TRUE(entity.preset.has_value());
  EXPECT_EQ(*entity.preset, CLIMATE_PRESET_NONE) << "comfort is a level, shown by the sensor";
  EXPECT_FLOAT_EQ(entity.target_temperature, 20.0F);

  deliver_readings(hub, [](IoDevice &r) {
    test::store_reading(r, DeviceReading::TOWEL_TEMPERATURE_IN_FORCE, 16.5F);
    test::store_reading(r, DeviceReading::HEATING_LEVEL, heating_level::ECO);
  });
  EXPECT_EQ(*entity.preset, CLIMATE_PRESET_NONE);
  EXPECT_FLOAT_EQ(entity.target_temperature, 16.5F) << "the temperature the dryer heats to now";

  // A frost or holiday value: the temperature, and no preset.
  deliver_readings(hub, [](IoDevice &r) { test::store_reading(r, DeviceReading::TOWEL_TEMPERATURE_IN_FORCE, 7.0F); });
  EXPECT_EQ(*entity.preset, CLIMATE_PRESET_NONE);
  EXPECT_FLOAT_EQ(entity.target_temperature, 7.0F);
}

TEST(PlatformClimate, TowelDryerTargetFollowsComfortEcoBoostComfortWithoutAFlickerOrAStaleValue) {
  MockHubClimate hub;
  IOHomeClimate entity = make_towel_climate(hub);
  entity.setup();
  const auto in_period = [&](float in_force) {
    deliver_readings(hub, [in_force](IoDevice &r) {
      test::store_programme_readings(r, TowelDryerMode::PROG, HeatingTemporaryState::NONE, in_force,
                                     heating_level::COMFORT);
    });
  };

  in_period(20.0F);
  EXPECT_FLOAT_EQ(entity.target_temperature, 20.0F);
  in_period(16.5F);
  EXPECT_FLOAT_EQ(entity.target_temperature, 16.5F);

  // Boost on top: the card shows boost and the comfort setpoint again, as without a programme period.
  deliver_readings(hub, [](IoDevice &r) {
    test::store_reading(r, DeviceReading::TEMPORARY_STATE, static_cast<int16_t>(HeatingTemporaryState::BOOST));
    clear_reading(r,
                  DeviceReading::TOWEL_TEMPERATURE_IN_FORCE);  // what the hub does the moment the programme stops
  });
  ASSERT_TRUE(entity.preset.has_value());
  EXPECT_EQ(*entity.preset, CLIMATE_PRESET_BOOST);
  EXPECT_FLOAT_EQ(entity.target_temperature, 20.0F);

  // Back in the programme, before 0x0137 is read again: today's target, no value of the old period.
  deliver_readings(hub, [](IoDevice &r) {
    test::store_reading(r, DeviceReading::TEMPORARY_STATE, static_cast<int16_t>(HeatingTemporaryState::NONE));
  });
  EXPECT_EQ(*entity.preset, CLIMATE_PRESET_NONE);
  EXPECT_FLOAT_EQ(entity.target_temperature, 20.0F);

  const int published = entity.publish_count_;
  in_period(20.0F);
  EXPECT_EQ(entity.publish_count_, published) << "the same card as before: nothing to publish";
}

TEST(PlatformClimate, TowelDryerOutsideTheProgrammeNeverShowsTheTemperatureInForce) {
  MockHubClimate hub;
  IOHomeClimate entity = make_towel_climate(hub);
  entity.setup();
  // 0x0137 reads 1 in boost and 2 in drying; a stale reading must not reach the card even if one slips in.
  for (const auto state : {HeatingTemporaryState::BOOST, HeatingTemporaryState::DRYING}) {
    deliver_readings(hub, [state](IoDevice &r) {
      test::store_programme_readings(r, TowelDryerMode::PROG, state, 0.1F, heating_level::COMFORT);
    });
    EXPECT_FLOAT_EQ(entity.target_temperature, 20.0F);
  }
  deliver_readings(hub, [](IoDevice &r) {
    test::store_programme_readings(r, TowelDryerMode::MANUAL, HeatingTemporaryState::NONE, 16.5F,
                                   heating_level::COMFORT);
  });
  EXPECT_EQ(entity.mode, CLIMATE_MODE_HEAT);
  EXPECT_FLOAT_EQ(entity.target_temperature, 20.0F) << "MANUEL holds the comfort setpoint";
  ASSERT_TRUE(entity.preset.has_value());
  EXPECT_EQ(*entity.preset, CLIMATE_PRESET_NONE);
}

namespace {

constexpr int16_t RADIATOR_HEAT = static_cast<int16_t>(HeatingMode::MANUAL);
constexpr int16_t RADIATOR_PROGRAMME = static_cast<int16_t>(HeatingMode::PROG);
constexpr int16_t DRYER_HEAT = static_cast<int16_t>(TowelDryerMode::MANUAL);
constexpr int16_t DRYER_PROGRAMME = static_cast<int16_t>(TowelDryerMode::PROG);
constexpr int16_t NO_TIMED_RUN = static_cast<int16_t>(HeatingTemporaryState::NONE);
constexpr int16_t TIMED_BOOST = static_cast<int16_t>(HeatingTemporaryState::BOOST);

/// The read-back of an override that the heater took: the override register and the temperature in force it brings.
MockHubClimate::RecordEdit override_taken(float value_c) {
  return [value_c](IoDevice &dev) {
    test::store_reading(dev, DeviceRegister::DEROGATED_SETPOINT, value_c);
    test::store_reading(dev, test::in_force_row_of(dev)->reading, value_c);
  };
}

void perform_target(IOHomeClimate &entity, float target_c) {
  auto call = entity.make_call();
  call.set_target_temperature(target_c);
  call.perform();
}

/// A radiator the hub last saw in heat (comfort 19.0 C) that has reported a temperature in force before.
void deliver_radiator_in_heat(MockHubClimate &hub) {
  deliver_programme_readings(hub, [](IoDevice &r) {
    test::store_reading(r, DeviceReading::MODE, RADIATOR_HEAT);
    test::store_reading(r, DeviceReading::SETPOINT, 19.0F);
  });
}

}  // namespace

TEST(PlatformClimate, TowelDryerModeCommandKeepsTheCommandedBoost) {
  MockHubClimate hub;
  IOHomeClimate entity = make_towel_climate(hub);
  entity.setup();

  perform_preset(entity, CLIMATE_PRESET_BOOST);
  accept_latest(hub);
  perform_mode(entity, CLIMATE_MODE_HEAT);
  accept_latest(hub);
  EXPECT_EQ(entity.mode, CLIMATE_MODE_HEAT);
  ASSERT_TRUE(entity.preset.has_value());
  EXPECT_EQ(*entity.preset, CLIMATE_PRESET_BOOST) << "the boost lives in its own register";
}

TEST(PlatformClimate, TowelDryerActionFollowsTheWorkingRateNotTheRegulator) {
  MockHubClimate hub;
  IOHomeClimate entity = make_towel_climate(hub);
  entity.setup();

  // Boost as two Adelis units report it: regulator 0, working rate 100 %.
  deliver_readings(hub, [](IoDevice &r) {
    test::store_reading(r, DeviceReading::TOWEL_MODE, static_cast<int16_t>(TowelDryerMode::MANUAL));
    test::store_reading(r, DeviceReading::REGULATOR_STATE, static_cast<int16_t>(HeatingRegulatorState::NONE));
    test::store_reading(r, DeviceReading::WORKING_RATE, 100);
  });
  EXPECT_EQ(entity.action, CLIMATE_ACTION_HEATING);

  deliver_readings(hub, [](IoDevice &r) { test::store_reading(r, DeviceReading::WORKING_RATE, 13); });
  EXPECT_EQ(entity.action, CLIMATE_ACTION_HEATING) << "any working rate above 0 heats";

  deliver_readings(hub, [](IoDevice &r) {
    test::store_reading(r, DeviceReading::WORKING_RATE, 0);
    test::store_reading(r, DeviceReading::REGULATOR_STATE, static_cast<int16_t>(HeatingRegulatorState::HEATING));
  });
  EXPECT_EQ(entity.action, CLIMATE_ACTION_IDLE) << "the regulator is not the dryer's action source";

  deliver_readings(hub, [](IoDevice &r) {
    test::store_reading(r, DeviceReading::TOWEL_MODE, static_cast<int16_t>(TowelDryerMode::OFF));
  });
  EXPECT_EQ(entity.action, CLIMATE_ACTION_OFF);
}

// ========================================================================================
// A call becomes one queued request; the card follows the hub's reports (ADR 0143)
// ========================================================================================

namespace {

/// The request of one call has these steps, in this order: the kinds of the HeatingWriteRequests it carries.
std::vector<HeatingWriteKind> step_kinds(const MockHubClimate &hub, uint32_t ticket) {
  std::vector<HeatingWriteKind> kinds;
  for (size_t i = 0; i < hub.heater_writes.at(ticket - 1).steps.size(); ++i)
    kinds.push_back(hub.request_of(ticket, i).kind);
  return kinds;
}

/// The values the card published, from @p first on.
std::vector<float> published_since(const IOHomeClimate &entity, size_t first) {
  return std::vector<float>(entity.published_targets_.begin() + static_cast<std::ptrdiff_t>(first),
                            entity.published_targets_.end());
}

}  // namespace

TEST(PlatformClimateRequest, ACallQueuesOneRequestAndTheEntityRunsNoRadioWorkOrChangesTheCard) {
  MockHubClimate hub;
  IOHomeClimate entity = make_bound_climate(hub);
  entity.setup();

  auto call = entity.make_call();
  call.set_mode(CLIMATE_MODE_HEAT);
  call.set_target_temperature(21.0F);
  call.perform();

  ASSERT_EQ(hub.heater_writes.size(), 1u) << "one call is one request";
  EXPECT_EQ(hub.heater_writes[0].device_id, "ABC123");
  EXPECT_EQ(entity.mode, CLIMATE_MODE_OFF) << "a commanded value shows only once the heater accepted it";
  EXPECT_TRUE(std::isnan(entity.target_temperature));
  EXPECT_EQ(entity.publish_count_, 0);
}

TEST(PlatformClimateRequest, EveryHvacModeBecomesAModeStepAndAModeNoProfileOffersQueuesNothing) {
  MockHubClimate hub;
  IOHomeClimate entity = make_bound_climate(hub);
  entity.setup();

  for (const auto &[mode, hvac] :
       {std::pair{CLIMATE_MODE_HEAT, HeatingHvacMode::HEAT}, std::pair{CLIMATE_MODE_AUTO, HeatingHvacMode::AUTO},
        std::pair{CLIMATE_MODE_OFF, HeatingHvacMode::OFF}}) {
    perform_mode(entity, mode);
    ASSERT_FALSE(hub.heater_writes.empty());
    const uint32_t ticket = static_cast<uint32_t>(hub.heater_writes.size());
    EXPECT_EQ(step_kinds(hub, ticket), std::vector<HeatingWriteKind>{HeatingWriteKind::MODE});
    EXPECT_EQ(hub.request_of(ticket, 0).hvac, hvac);
  }
  const size_t queued = hub.heater_writes.size();

  perform_mode(entity, CLIMATE_MODE_COOL);  // no profile mode

  EXPECT_EQ(hub.heater_writes.size(), queued);
}

TEST(PlatformClimateRequest, AModeStepCarriesTheTargetTheCardShowsAtTheMomentOfTheCall) {
  MockHubClimate hub;
  IOHomeClimate entity = make_thermostat(hub);
  entity.setup();
  deliver_readings(hub, [](IoDevice &r) { test::store_reading(r, DeviceReading::STATUS_SETPOINT, 20.5F); });

  perform_mode(entity, CLIMATE_MODE_HEAT);

  ASSERT_EQ(hub.heater_writes.size(), 1u);
  EXPECT_FLOAT_EQ(hub.request_of(1, 0).shown_target_c, 20.5F) << "a mode that sends the target sends the shown one";
}

TEST(PlatformClimateRequest, EveryStandardPresetBecomesAPresetStepWithItsId) {
  MockHubClimate hub;
  IOHomeClimate entity = make_level_climate(hub);
  entity.setup();

  const std::pair<ClimatePreset, HeatingPresetId> presets[] = {{CLIMATE_PRESET_AWAY, HeatingPresetId::AWAY},
                                                               {CLIMATE_PRESET_ECO, HeatingPresetId::ECO},
                                                               {CLIMATE_PRESET_COMFORT, HeatingPresetId::COMFORT},
                                                               {CLIMATE_PRESET_BOOST, HeatingPresetId::BOOST}};
  for (const auto &[preset, id] : presets) {
    perform_preset(entity, preset);
    const uint32_t ticket = static_cast<uint32_t>(hub.heater_writes.size());
    EXPECT_EQ(step_kinds(hub, ticket), std::vector<HeatingWriteKind>{HeatingWriteKind::PRESET});
    EXPECT_EQ(hub.request_of(ticket, 0).preset, id);
  }
  EXPECT_EQ(hub.heater_writes.size(), 4u);
}

TEST(PlatformClimateRequest, ACustomPresetStepCarriesTheProfilesOwnNameWhichOutlivesTheCall) {
  MockHubClimate hub;
  IOHomeClimate entity = make_level_climate(hub);
  entity.setup();
  {
    const std::string text = "Comfort -1";  // the call's text goes out of scope with this block
    auto call = entity.make_call();
    call.set_preset(text);
    call.perform();
  }

  ASSERT_EQ(hub.heater_writes.size(), 1u);
  const HeatingWriteRequest &request = hub.request_of(1, 0);
  EXPECT_EQ(request.preset, HeatingPresetId::CUSTOM);
  const HeatingProfile *profile = find_heating_profile(DeviceType::ELECTRICAL_HEATER, 0, DeviceModel::NONE);
  ASSERT_NE(profile, nullptr);
  const bool is_profiles_entry = std::ranges::any_of(
      profile->presets, [&](const HeatingPresetEntry &entry) { return entry.custom_name == request.custom_name; });
  EXPECT_TRUE(is_profiles_entry) << "the pointer is the profile's, not the call's";
  EXPECT_STREQ(request.custom_name, "Comfort -1");
}

TEST(PlatformClimateRequest, ACustomPresetTheProfileDoesNotOfferQueuesNothing) {
  MockHubClimate hub;
  IOHomeClimate entity = make_level_climate(hub);
  entity.setup();

  perform_custom_preset(entity, "Secured");  // shown by the level sensor, never selectable on a plain heater
  perform_custom_preset(entity, "Drying");   // a towel dryer's

  EXPECT_TRUE(hub.heater_writes.empty());
  EXPECT_FALSE(entity.has_custom_preset());
}

TEST(PlatformClimateRequest, ATargetBecomesATargetStepEvenOnAHeaterWithNoSetpoint) {
  MockHubClimate hub;
  IOHomeClimate entity = make_level_climate(hub);
  entity.setup();

  perform_target(entity, 21.0F);

  // The heater controller judges what a target can become, and logs why not; the entity only asks.
  ASSERT_EQ(hub.heater_writes.size(), 1u);
  EXPECT_EQ(step_kinds(hub, 1), std::vector<HeatingWriteKind>{HeatingWriteKind::TARGET});
  EXPECT_FLOAT_EQ(hub.request_of(1, 0).target_c, 21.0F);
}

TEST(PlatformClimateRequest, ACallWithAllFourFieldsQueuesTheStepsInTheOrderModeCustomPresetPresetTarget) {
  MockHubClimate hub;
  IOHomeClimate entity = make_bound_climate(hub);
  entity.setup();
  deliver_radiator_in_heat(hub);

  auto call = entity.make_call();
  call.set_target_temperature(21.0F);  // set first on purpose: the order is the entity's, not the call's
  call.set_preset(CLIMATE_PRESET_ECO);
  call.set_preset(std::string("Auto"));
  call.set_mode(CLIMATE_MODE_HEAT);
  call.perform();

  ASSERT_EQ(hub.heater_writes.size(), 1u);
  EXPECT_EQ(step_kinds(hub, 1), (std::vector<HeatingWriteKind>{HeatingWriteKind::MODE, HeatingWriteKind::PRESET,
                                                               HeatingWriteKind::PRESET, HeatingWriteKind::TARGET}));
  EXPECT_EQ(hub.request_of(1, 1).preset, HeatingPresetId::CUSTOM) << "the custom preset comes before the preset";
  EXPECT_EQ(hub.request_of(1, 2).preset, HeatingPresetId::ECO);
  EXPECT_FLOAT_EQ(hub.request_of(1, 0).shown_target_c, 19.0F);
}

TEST(PlatformClimateRequest, ACallWithNothingToWriteQueuesNothing) {
  MockHubClimate hub;
  IOHomeClimate entity = make_bound_climate(hub);
  entity.setup();

  entity.make_call().perform();

  EXPECT_TRUE(hub.heater_writes.empty());
}

TEST(PlatformClimateRequest, ATypeNotKnownYetQueuesNothing) {
  MockHubClimate hub;
  IOHomeClimate entity = make_bound_climate(hub, DeviceType::UNKNOWN, 0);
  entity.setup();

  perform_mode(entity, CLIMATE_MODE_HEAT);

  EXPECT_TRUE(hub.heater_writes.empty());
  EXPECT_EQ(supported_modes(entity.traits()), std::vector<ClimateMode>{CLIMATE_MODE_OFF})
      << "the one mode every heater has";
}

TEST(PlatformClimateRequest, TheYamlRangeReachesTheDeviceRecordTheHeaterControllerPlansFrom) {
  MockHubClimate hub;
  IOHomeClimate entity = make_thermostat(hub);
  entity.set_temperature_range(10.0F, 25.0F);
  entity.setup();

  EXPECT_EQ(hub.temperature_ranges, (std::vector<std::pair<float, float>>{{10.0F, 25.0F}}));

  MockHubClimate other;
  IOHomeClimate without = make_thermostat(other);
  without.setup();
  EXPECT_TRUE(other.temperature_ranges.empty()) << "no YAML range: the record keeps the default";
}

TEST(PlatformClimateRequest, TheTwoStepsOfTwoCallsAreTwoRequestsAndTheEntityNeverQueuesFromAReport) {
  MockHubClimate hub;
  IOHomeClimate entity = make_bound_climate(hub);
  entity.setup();

  perform_mode(entity, CLIMATE_MODE_HEAT);
  perform_target(entity, 20.0F);
  ASSERT_EQ(hub.heater_writes.size(), 2u);
  hub.run_accepted(1);
  hub.run_accepted(2);

  EXPECT_EQ(hub.heater_writes.size(), 2u) << "the reports of both requests queued nothing";
}

TEST(PlatformClimateReports, AnAcceptedModeShowsOnceTheHeaterAcceptedItAndPublishesOncePerCall) {
  MockHubClimate hub;
  IOHomeClimate entity = make_bound_climate(hub);
  entity.setup();

  for (const auto mode : {CLIMATE_MODE_HEAT, CLIMATE_MODE_AUTO, CLIMATE_MODE_OFF}) {
    perform_mode(entity, mode);
    accept_latest(hub);
    EXPECT_EQ(entity.mode, mode);
  }

  EXPECT_EQ(entity.publish_count_, 3);
}

TEST(PlatformClimateReports, AWriteTheHeaterDidNotAcceptShowsAndPublishesNothing) {
  for (const HeaterWriteStepResult result :
       {HeaterWriteStepResult::NOT_ACKNOWLEDGED, HeaterWriteStepResult::NOT_SENT}) {
    MockHubClimate hub;
    IOHomeClimate entity = make_bound_climate(hub);
    entity.setup();
    auto call = entity.make_call();
    call.set_mode(CLIMATE_MODE_HEAT);
    call.set_target_temperature(21.0F);
    call.set_preset(std::string("Auto"));
    call.perform();
    ASSERT_EQ(hub.heater_writes[0].steps.size(), 3u);

    for (size_t step = 0; step < 3; ++step)
      hub.reject(1, step, result);
    hub.finish(1);

    EXPECT_EQ(entity.mode, CLIMATE_MODE_OFF) << "state must not advance past a write that was not made";
    EXPECT_TRUE(std::isnan(entity.target_temperature));
    EXPECT_FALSE(entity.has_custom_preset());
    EXPECT_EQ(entity.publish_count_, 0);
  }
}

TEST(PlatformClimateReports, BeforeAnyReadAnAcceptedTargetShowsAndAnAcceptedPresetPublishesWithTheCommand) {
  MockHubClimate hub;
  IOHomeClimate entity = make_bound_climate(hub);
  entity.setup();

  auto call = entity.make_call();
  call.set_preset(std::string("Auto"));
  call.set_target_temperature(21.0F);
  call.perform();
  hub.run_accepted(1);

  // Nothing has been read yet, so the commands stand in: auto, the Auto preset, the target.
  EXPECT_EQ(entity.mode, CLIMATE_MODE_AUTO);
  EXPECT_EQ(entity.get_custom_preset(), "Auto");
  EXPECT_FLOAT_EQ(entity.target_temperature, 21.0F);
  EXPECT_EQ(entity.publish_count_, 1) << "one publish for the whole call";
}

TEST(PlatformClimateReports, ARequestDroppedWhileAnotherRunsLeavesThatOnesPublishToItsEnd) {
  MockHubClimate hub;
  IOHomeClimate entity = make_bound_climate(hub);
  entity.setup();

  auto call = entity.make_call();
  call.set_preset(std::string("Auto"));
  call.set_target_temperature(21.0F);
  call.perform();                 // request 1
  perform_target(entity, 22.0F);  // request 2
  hub.accept(1, 0, hub.plan_of(1, 0));
  // An automation on a state request 1 published queues request 3, which replaces request 2 in the hub's queue.
  perform_target(entity, 23.0F);
  hub.report_heater_write({.ticket = 2, .kind = HeaterWriteReportKind::DROPPED});

  EXPECT_EQ(entity.publish_count_, 0) << "the dropped request showed nothing; request 1 is not over";
  hub.accept(1, 1, hub.plan_of(1, 1));
  hub.finish(1);
  EXPECT_EQ(entity.publish_count_, 1) << "one publish for the whole of request 1, at its end";
  EXPECT_FLOAT_EQ(entity.target_temperature, 21.0F);
}

TEST(PlatformClimateReports, AnAcceptedTargetOnACardWithAReadingShowsTheValueTheHeaterReadsBack) {
  MockHubClimate hub;
  IOHomeClimate entity = make_bound_climate(hub);
  entity.setup();
  deliver_radiator_in_heat(hub);
  const int published = entity.publish_count_;

  perform_target(entity, 20.5F);
  EXPECT_FLOAT_EQ(entity.target_temperature, 19.0F) << "the command is not shown";
  hub.accept(1, 0, hub.plan_of(1, 0), {stores(DeviceRegister::COMFORT_SETPOINT, 19.0F)});  // the heater held it at 19
  hub.finish(1);

  EXPECT_FLOAT_EQ(entity.target_temperature, 19.0F) << "what the heater reports, not what was commanded";
  EXPECT_EQ(entity.publish_count_, published) << "the read-back changed nothing the card shows";

  perform_target(entity, 22.0F);
  hub.accept(2, 0, hub.plan_of(2, 0), {stores(DeviceRegister::COMFORT_SETPOINT, 22.0F)});
  hub.finish(2);
  EXPECT_FLOAT_EQ(entity.target_temperature, 22.0F);
  EXPECT_EQ(entity.publish_count_, published + 1) << "one publish: the read-back's, not a second for the command";
}

TEST(PlatformClimateReports, AnAcceptedModeIsShownAsTheHeaterReadsItBack) {
  MockHubClimate hub;
  IOHomeClimate entity = make_bound_climate(hub);
  entity.setup();

  perform_mode(entity, CLIMATE_MODE_HEAT);
  hub.accept(1, 0, hub.plan_of(1, 0), {stores(DeviceRegister::OPERATING_MODE, static_cast<float>(HeatingMode::AUTO))});
  hub.finish(1);

  EXPECT_EQ(entity.mode, CLIMATE_MODE_AUTO) << "the heater says auto";
  EXPECT_EQ(entity.publish_count_, 1);
}

TEST(PlatformClimateReports, AfterTheFirstReadAWriteWhoseReadBackGotNoAnswerShowsNothingNew) {
  MockHubClimate hub;
  IOHomeClimate entity = make_bound_climate(hub);
  entity.setup();
  deliver_readings(hub, [](IoDevice &r) {
    test::store_reading(r, DeviceReading::MODE, static_cast<int16_t>(HeatingMode::MANUAL));
    test::store_reading(r, DeviceReading::SETPOINT, 19.5F);
  });
  const int published = entity.publish_count_;

  perform_target(entity, 22.0F);
  accept_latest(hub);  // both acknowledged, neither read-back stores anything
  perform_mode(entity, CLIMATE_MODE_AUTO);
  accept_latest(hub);

  EXPECT_EQ(entity.mode, CLIMATE_MODE_HEAT) << "no prediction: the entity keeps the last observed mode";
  EXPECT_FLOAT_EQ(entity.target_temperature, 19.5F);
  EXPECT_EQ(entity.publish_count_, published);
}

TEST(PlatformClimateReports, AfterTheFirstReadAnAutomaticModePresetWaitsForTheReadBack) {
  MockHubClimate hub;
  IOHomeClimate entity = make_bound_climate(hub);
  entity.setup();
  deliver_readings(
      hub, [](IoDevice &r) { test::store_reading(r, DeviceReading::MODE, static_cast<int16_t>(HeatingMode::PROG)); });
  const int published = entity.publish_count_;

  perform_custom_preset(entity, "Auto");
  accept_latest(hub);

  EXPECT_EQ(entity.get_custom_preset(), "Program") << "a read has succeeded: the card waits for the read-back";
  EXPECT_EQ(entity.publish_count_, published);
}

TEST(PlatformClimateReports, AnOverrideTheHeaterTookShowsTheNewTargetOnceAfterItsReadBack) {
  MockHubClimate hub;
  IOHomeClimate entity = make_bound_climate(hub);
  entity.setup();
  deliver_programme_readings(hub, [](IoDevice &r) {
    test::store_reading(r, DeviceReading::MODE, RADIATOR_PROGRAMME);
    test::store_reading(r, DeviceReading::SETPOINT, 19.0F);
    test::store_reading(r, DeviceReading::TEMPERATURE_IN_FORCE, 17.5F);
  });
  const size_t published = entity.published_targets_.size();

  perform_target(entity, 21.0F);
  hub.accept(1, 0, hub.plan_of(1, 0), {override_taken(21.0F)});
  hub.finish(1);

  EXPECT_FLOAT_EQ(entity.target_temperature, 21.0F);
  EXPECT_EQ(published_since(entity, published), std::vector<float>{21.0F});
}

TEST(PlatformClimateReports, AHeaterThatNowRunsItsProgrammeShowsTheReadsStateThenTheOverrideWithNoPassingTarget) {
  MockHubClimate hub;
  IOHomeClimate entity = make_bound_climate(hub);
  entity.setup();
  deliver_radiator_in_heat(hub);  // the card shows heat
  ASSERT_EQ(entity.mode, CLIMATE_MODE_HEAT);
  ASSERT_FLOAT_EQ(entity.target_temperature, 19.0F);
  const int published = entity.publish_count_;

  perform_target(entity, 21.0F);
  // The heater's panel switched it to its programme: the controller's read of what it runs stores that, then plans.
  hub.store({stores(DeviceRegister::OPERATING_MODE, RADIATOR_PROGRAMME)});
  const HeatingWritePlan plan = hub.plan_of(1, 0);
  EXPECT_EQ(plan.register_fn, DeviceRegister::DEROGATED_SETPOINT) << "the comfort setpoint is not written";
  hub.accept(1, 0, plan, {override_taken(21.0F)});
  hub.finish(1);

  EXPECT_EQ(entity.mode, CLIMATE_MODE_AUTO) << "the card shows what the read found";
  EXPECT_FLOAT_EQ(entity.target_temperature, 21.0F);
  EXPECT_EQ(entity.publish_count_, published + 2) << "the read's state and the override's read-back";
  EXPECT_EQ(published_since(entity, entity.published_targets_.size() - 2), (std::vector<float>{19.0F, 21.0F}))
      << "no passing target: the comfort setpoint the card showed, then the override";
}

TEST(PlatformClimateReports, ACommandIsShownWithTheProfileItWasPlannedWithWhenTheRecordsKindDiffers) {
  // The entity is declared as a radiator; the record now holds a heating-level heater (a pairing replaced its kind).
  // The plan indexes the level heater's presets, which the radiator's two presets do not reach.
  MockHubClimate hub;
  IOHomeClimate entity = make_bound_climate(hub);
  entity.setup();
  hub.store({[](IoDevice &dev) { test::set_kind(dev, DeviceType::ELECTRICAL_HEATER, 0); }});

  perform_preset(entity, CLIMATE_PRESET_BOOST);
  const HeatingWritePlan plan = hub.plan_of(1, 0);
  ASSERT_EQ(plan.kind, HeatingPlanKind::LEVEL);
  ASSERT_GE(static_cast<size_t>(plan.preset_index),
            find_heating_profile(DeviceType::ELECTRICAL_HEATER, 1, DeviceModel::NONE)->presets.size());
  hub.accept(1, 0, plan);
  hub.finish(1);

  EXPECT_EQ(entity.mode, CLIMATE_MODE_HEAT) << "the level heater's boost heats";
  EXPECT_FALSE(entity.preset.has_value()) << "a preset the entity's own profile does not have is not shown";
}

TEST(PlatformClimateReports, AnOverrideTheHeaterDidNotTakeShowsTheHeatersOwnTargetAtOnce) {
  MockHubClimate hub;
  IOHomeClimate entity = make_towel_climate(hub);
  entity.setup();
  deliver_programme_readings(hub, [](IoDevice &r) {
    test::store_programme_readings(r, TowelDryerMode::PROG, HeatingTemporaryState::NONE, 16.5F, heating_level::ECO);
  });
  ASSERT_FLOAT_EQ(entity.target_temperature, 16.5F);
  const int published = entity.publish_count_;

  perform_target(entity, 21.0F);
  // The heater acknowledged and reads back none: the read-back of 0 leaves the temperature in force alone
  // (HeaterController AnOverrideReadBackOfZeroLeavesTheTemperatureInForceAlone).
  HeatingWritePlan override_plan;
  override_plan.kind = HeatingPlanKind::REGISTER;
  override_plan.register_fn = DeviceRegister::DEROGATED_SETPOINT;
  override_plan.register_value = 21.0F;
  override_plan.temporary_override = true;
  override_plan.read_back = true;
  hub.accept(1, 0, override_plan, {stores(DeviceRegister::DEROGATED_SETPOINT, 0.0F)});

  EXPECT_GT(entity.publish_count_, published) << "Home Assistant is told, so its card drops the typed value";
  EXPECT_FLOAT_EQ(entity.published_targets_.back(), 16.5F) << "the heater's own target";
  EXPECT_FLOAT_EQ(entity.target_temperature, 16.5F);
  const int after_over = entity.publish_count_;
  hub.finish(1);
  EXPECT_EQ(entity.publish_count_, after_over) << "the request is over, and nothing else advanced";
}

TEST(PlatformClimateReports, AModeAndATargetInOneCallShowTheModesReadBackThenTheOverrideAndPublishTheCardOnEachChange) {
  MockHubClimate hub;
  IOHomeClimate entity = make_bound_climate(hub);
  entity.setup();
  deliver_radiator_in_heat(hub);
  const size_t published = entity.published_targets_.size();

  auto call = entity.make_call();
  call.set_mode(CLIMATE_MODE_AUTO);
  call.set_target_temperature(21.0F);
  call.perform();
  ASSERT_EQ(hub.heater_writes[0].steps.size(), 2u);
  // The mode's read-back, then the read of the temperature in force; then the controller reads what the heater runs
  // and plans the override, whose read-back brings the new value in force
  // (HeaterController AModeAndATargetInOneCallReadTheTemperatureInForceOnceAndTheModeAgainBeforeTheTarget).
  hub.accept(
      1, 0, hub.plan_of(1, 0),
      {stores(DeviceRegister::OPERATING_MODE, RADIATOR_PROGRAMME), in_force_is(InForceSupport::REPORTED, 17.5F)});
  hub.accept(1, 1, hub.plan_of(1, 1), {override_taken(21.0F)});
  hub.finish(1);

  EXPECT_FLOAT_EQ(entity.target_temperature, 21.0F);
  EXPECT_EQ(published_since(entity, published), (std::vector<float>{19.0F, 17.5F, 21.0F}))
      << "the mode's read-back, the temperature in force, then the override's read-back";
}

TEST(PlatformClimateReports, AStepThatWasNotSentLeavesTheCardAndTheOtherStepsOfTheCallAlone) {
  MockHubClimate hub;
  IOHomeClimate entity = make_bound_climate(hub);
  entity.setup();

  auto call = entity.make_call();
  call.set_mode(CLIMATE_MODE_AUTO);
  call.set_target_temperature(21.0F);
  call.perform();
  // A silent heater: the target is planned as no write, which the controller logged; the mode was written.
  hub.accept(1, 0, hub.plan_of(1, 0));
  hub.reject(1, 1, HeaterWriteStepResult::NOT_SENT);
  hub.finish(1);

  EXPECT_EQ(entity.mode, CLIMATE_MODE_AUTO);
  EXPECT_TRUE(std::isnan(entity.target_temperature)) << "the target that was not written is not shown";
}

TEST(PlatformClimateReports, ARequestAnotherReplacedInTheQueueShowsAndPublishesNothing) {
  MockHubClimate hub;
  IOHomeClimate entity = make_bound_climate(hub);
  entity.setup();

  perform_mode(entity, CLIMATE_MODE_HEAT);
  hub.report_heater_write({.ticket = 1, .kind = HeaterWriteReportKind::DROPPED});

  EXPECT_EQ(entity.mode, CLIMATE_MODE_OFF);
  EXPECT_EQ(entity.publish_count_, 0);
}

TEST(PlatformClimateReports, AReportOfAnotherEntitysRequestChangesNothing) {
  MockHubClimate hub;
  IOHomeClimate entity = make_bound_climate(hub);
  entity.setup();
  perform_mode(entity, CLIMATE_MODE_HEAT);

  hub.report_heater_write({.ticket = 99, .kind = HeaterWriteReportKind::STEP, .step = hub.heater_writes[0].steps[0]});
  hub.report_heater_write({.ticket = 99, .kind = HeaterWriteReportKind::DONE});

  EXPECT_EQ(entity.mode, CLIMATE_MODE_OFF);
  EXPECT_EQ(entity.publish_count_, 0);
}

TEST(PlatformClimateReports, ALevelPresetShowsAsTheReadBackWouldAndAFailedLevelWriteShowsNothing) {
  MockHubClimate hub;
  IOHomeClimate entity = make_level_climate(hub);
  entity.setup();

  perform_mode(entity, CLIMATE_MODE_HEAT);
  hub.reject(1, 0);
  hub.finish(1);
  EXPECT_EQ(entity.mode, CLIMATE_MODE_OFF) << "a level the heater did not take is not shown";
  EXPECT_EQ(entity.publish_count_, 0);

  perform_mode(entity, CLIMATE_MODE_HEAT);
  accept_latest(hub);
  EXPECT_EQ(entity.mode, CLIMATE_MODE_HEAT) << "the commanded mode stands in until a level has been read";
  EXPECT_EQ(entity.publish_count_, 1);
}

TEST(PlatformClimateReports, AnAcceptedTemperatureWriteShowsTheCommandedTargetPresetAndModeUntilAReading) {
  MockHubClimate hub;
  IOHomeClimate entity = make_thermostat(hub);
  entity.setup();

  perform_target(entity, 20.0F);
  accept_latest(hub);
  EXPECT_FLOAT_EQ(entity.target_temperature, 20.0F) << "the commanded value stands in until a reading";

  perform_custom_preset(entity, "Secured");
  accept_latest(hub);
  EXPECT_EQ(entity.get_custom_preset(), "Secured");

  perform_mode(entity, CLIMATE_MODE_OFF);
  accept_latest(hub);
  EXPECT_EQ(entity.mode, CLIMATE_MODE_OFF);

  perform_mode(entity, CLIMATE_MODE_HEAT);  // the card shows a target now, so heat is planned
  accept_latest(hub);
  EXPECT_EQ(entity.mode, CLIMATE_MODE_HEAT);
}

TEST(PlatformClimateReports, ATowelDryerBoostAndDryingShowAsPresetsAndLeaveTheMode) {
  MockHubClimate hub;
  IOHomeClimate entity = make_towel_climate(hub);
  entity.setup();
  const ClimateMode before = entity.mode;

  perform_preset(entity, CLIMATE_PRESET_BOOST);
  accept_latest(hub);
  ASSERT_TRUE(entity.preset.has_value());
  EXPECT_EQ(*entity.preset, CLIMATE_PRESET_BOOST) << "shown until a read lands";
  EXPECT_EQ(entity.mode, before) << "boost's value 1 is not a mode value";

  perform_custom_preset(entity, "Drying");
  accept_latest(hub);
  EXPECT_EQ(entity.get_custom_preset(), "Drying");
  EXPECT_NE(entity.mode, CLIMATE_MODE_AUTO) << "drying's value 2 is not PROG";
}
