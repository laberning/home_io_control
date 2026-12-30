/// @file platform_requested_state_test.cpp
/// @brief What a heater entity shows between a command and the device's answer (`optimistic_state:`, ADR 0179):
/// RequestedValue on its own, then each entity that holds requested values. The recorded frame and state sequences of
/// the same entities, with the option on and off, are heater_write_sequences_test.cpp.

#include "platform_climate.h"
#include "platform_climate_controls.h"
#include "platform_water_heater.h"
#include "device_dhw.h"
#include "device_heating.h"
#include "hub_port_doubles.h"
#include "reading_store.h"

#include <gtest/gtest.h>

#include <cmath>
#include <functional>
#include <string>
#include <variant>

using namespace esphome::home_io_control;
using esphome::climate::CLIMATE_MODE_AUTO;
using esphome::climate::CLIMATE_MODE_HEAT;
using esphome::climate::CLIMATE_MODE_OFF;
using esphome::water_heater::WATER_HEATER_MODE_ECO;
using esphome::water_heater::WATER_HEATER_MODE_HEAT_PUMP;
using esphome::water_heater::WATER_HEATER_MODE_OFF;

namespace {

constexpr auto ACCEPTED = HeaterWriteStepResult::ACCEPTED;
constexpr auto NOT_ACKNOWLEDGED = HeaterWriteStepResult::NOT_ACKNOWLEDGED;
constexpr auto NOT_SENT = HeaterWriteStepResult::NOT_SENT;

/// A hub whose devices are declared with @p optimistic as their `optimistic_state:`.
class Hub : public test::DevicePortDouble, public test::HeatingPortDouble {
 public:
  explicit Hub(bool optimistic = true) { this->confirmed_states_only = !optimistic; }

  /// Remove the device while a request waits.
  void remove_device() {
    this->registry_.get("ABC123")->registered_by_pairing = true;  // the only kind of record the hub removes
    ASSERT_TRUE(this->registry_.remove_registered_by_pairing("ABC123"));
  }

  /// Store readings on the device's record and notify, as a decoded reply does.
  void read(const std::function<void(IoDevice &)> &edit) {
    edit(*this->registry_.get("ABC123"));
    this->registry_.notify("ABC123");
  }

  /// The end of one step of a queued request: its STEP report and its STEP_OVER report.
  /// @param plan What the controller planned for a climate step.
  void end_step(uint32_t ticket, size_t step, HeaterWriteStepResult result, const HeatingWritePlan &plan = {}) {
    for (const HeaterWriteReportKind kind : {HeaterWriteReportKind::STEP, HeaterWriteReportKind::STEP_OVER}) {
      const IoDevice *dev = this->registry_.get("ABC123");
      this->report_heater_write({.ticket = ticket,
                                 .kind = kind,
                                 .step = this->heater_writes.at(ticket - 1).steps.at(step),
                                 .result = result,
                                 .plan = plan,
                                 .profile = find_heating_profile(*dev)});
    }
  }
  void done(uint32_t ticket) { this->report_heater_write({.ticket = ticket, .kind = HeaterWriteReportKind::DONE}); }
  void dropped(uint32_t ticket) {
    this->report_heater_write({.ticket = ticket, .kind = HeaterWriteReportKind::DROPPED});
  }

  /// The plan of a climate step, as the controller makes it on the record now.
  [[nodiscard]] HeatingWritePlan plan(uint32_t ticket, size_t step) {
    const IoDevice *dev = this->registry_.get("ABC123");
    const auto &request = std::get<HeatingWriteRequest>(this->heater_writes.at(ticket - 1).steps.at(step).target);
    return plan_heating_write(*find_heating_profile(*dev), request, heating_device_facts(dev, true, {}));
  }
};

std::function<void(IoDevice &)> reading(DeviceReading which, float value) {
  return [which, value](IoDevice &dev) { test::store_reading(dev, which, value); };
}

template<typename Entity> void bind_companion(Entity &entity, Hub &hub) {
  entity.set_parent(&hub);
  entity.set_device_id("ABC123");
  entity.setup();
}

void add_radiator(Hub &hub) {
  hub.add_device("ABC123", DeviceConfig{.type = DeviceType::ELECTRICAL_HEATER, .subtype = 1});
}

void bind_climate(IOHomeClimate &climate, Hub &hub, bool optimistic = true) {
  climate.set_parent(&hub);
  climate.set_device_id("ABC123");
  climate.set_device_type(DeviceType::ELECTRICAL_HEATER);
  climate.set_subtype(1);
  climate.set_optimistic_state(optimistic);
  climate.setup();
}

/// A radiator that said which mode it runs, with a setpoint of 19.
void read_radiator(Hub &hub, HeatingMode mode = HeatingMode::AUTO) {
  hub.read(reading(DeviceReading::MODE, static_cast<float>(mode)));
  hub.read(reading(DeviceReading::SETPOINT, 19.0F));
}

void heat_to(IOHomeClimate &climate, float target_c) {
  auto call = climate.make_call();
  call.set_mode(CLIMATE_MODE_HEAT);
  call.set_target_temperature(target_c);
  call.perform();
}

void set_target(IOHomeClimate &climate, float target_c) {
  auto call = climate.make_call();
  call.set_target_temperature(target_c);
  call.perform();
}

}  // namespace

// === RequestedValue ===

namespace {

const HeaterWriteStep MODE_STEP{.target = DeviceReading::HOT_WATER_MODE, .value = 1.0F};
const HeaterWriteStep TARGET_STEP{.target = DeviceReading::HOT_WATER_TARGET, .value = 54.0F};

HeaterWriteReport step_report(uint32_t ticket, const HeaterWriteStep &step, HeaterWriteStepResult result) {
  return {.ticket = ticket, .kind = HeaterWriteReportKind::STEP, .step = step, .result = result};
}

RequestedValue<int> queued_value(int value, uint32_t ticket) {
  RequestedValue<int> requested;
  requested.request(value, MODE_STEP);
  requested.queued(ticket);
  return requested;
}

}  // namespace

TEST(RequestedValue, OnlyAReadingTakenAfterTheAcceptanceEndsIt) {
  RequestedValue<int> requested = queued_value(7, 1);
  EXPECT_FALSE(requested.take_reading(3)) << "a reading before the acceptance";
  EXPECT_FALSE(requested.take_report(step_report(1, MODE_STEP, ACCEPTED), 3));
  EXPECT_FALSE(requested.take_reading(3)) << "another field was read";
  EXPECT_EQ(requested.value(), 7);
  EXPECT_TRUE(requested.take_reading(4));
  EXPECT_FALSE(requested.value());
}

TEST(RequestedValue, AStepNotAcceptedOrARequestThatNeverRanTakesItBack) {
  for (const HeaterWriteStepResult result : {NOT_ACKNOWLEDGED, NOT_SENT}) {
    RequestedValue<int> requested = queued_value(7, 1);
    EXPECT_TRUE(requested.take_report(step_report(1, MODE_STEP, result), 0));
    EXPECT_FALSE(requested.value());
  }
  RequestedValue<int> dropped = queued_value(7, 1);
  EXPECT_TRUE(dropped.take_report({.ticket = 1, .kind = HeaterWriteReportKind::DROPPED}, 0));
}

TEST(RequestedValue, AnotherStepOrAnOlderRequestChangesNothing) {
  RequestedValue<int> requested = queued_value(7, 1);
  EXPECT_FALSE(requested.take_report(step_report(1, TARGET_STEP, NOT_SENT), 0)) << "another field of the request";
  requested.request(8, MODE_STEP);
  // The queue reports the request it replaces from inside the call that queues the newer one.
  EXPECT_FALSE(requested.take_report({.ticket = 1, .kind = HeaterWriteReportKind::DROPPED}, 0));
  requested.queued(2);
  EXPECT_FALSE(requested.take_report(step_report(1, MODE_STEP, NOT_ACKNOWLEDGED), 0))
      << "the older request ran to its end";
  EXPECT_EQ(requested.value(), 8);
}

// === Climate ===

TEST(RequestedClimate, TheAskedFieldsShowAtOnceInOnePublishAndTheRecordKeepsWhatWasRead) {
  Hub hub;
  add_radiator(hub);
  IOHomeClimate climate;
  bind_climate(climate, hub);
  read_radiator(hub);
  const int published = climate.publish_count_;

  heat_to(climate, 21.0F);

  EXPECT_EQ(climate.mode, CLIMATE_MODE_HEAT);
  EXPECT_FLOAT_EQ(climate.target_temperature, 21.0F);
  EXPECT_EQ(climate.publish_count_, published + 1);
  EXPECT_EQ(reading_value(*hub.get_device("ABC123"), DeviceReading::SETPOINT), 19.0F);
}

TEST(RequestedClimate, AFieldThatWasNotWrittenGoesBackAlone) {
  Hub hub;
  add_radiator(hub);
  IOHomeClimate climate;
  bind_climate(climate, hub);
  read_radiator(hub);
  heat_to(climate, 21.0F);
  const int published = climate.publish_count_;

  hub.end_step(1, 0, ACCEPTED, hub.plan(1, 0));
  hub.end_step(1, 1, NOT_ACKNOWLEDGED, hub.plan(1, 1));
  hub.done(1);

  EXPECT_EQ(climate.mode, CLIMATE_MODE_HEAT);
  EXPECT_FLOAT_EQ(climate.target_temperature, 19.0F);
  EXPECT_EQ(climate.publish_count_, published + 1);
}

TEST(RequestedClimate, AModeCarriesTheTargetTheCardShows) {
  Hub hub;
  add_radiator(hub);
  IOHomeClimate climate;
  bind_climate(climate, hub);
  read_radiator(hub);
  const auto carried = [&hub](size_t request) {
    return std::get<HeatingWriteRequest>(hub.heater_writes.at(request).steps.at(0).target).shown_target_c;
  };

  set_target(climate, 24.0F);
  heat_to(climate, 21.0F);
  EXPECT_FLOAT_EQ(carried(1), 24.0F) << "the target asked for before this call";
  hub.dropped(1);
  hub.end_step(2, 0, ACCEPTED, hub.plan(2, 0));
  hub.end_step(2, 1, NOT_SENT, hub.plan(2, 1));
  heat_to(climate, 22.0F);
  EXPECT_FLOAT_EQ(carried(2), 19.0F) << "a target that was taken back is not sent";
}

TEST(RequestedClimate, AComfortTargetInTheProgrammeStaysUntilTheTemperatureInForceIsRead) {
  Hub hub;
  add_radiator(hub);
  IOHomeClimate climate;
  bind_climate(climate, hub);
  read_radiator(hub, HeatingMode::PROG);
  hub.read(reading(DeviceReading::TEMPERATURE_IN_FORCE, 19.0F));
  set_target(climate, 21.0F);
  const HeatingWritePlan comfort{.kind = HeatingPlanKind::REGISTER,
                                 .register_fn = DeviceRegister::COMFORT_SETPOINT,
                                 .register_value = 21.0F,
                                 .read_back = true};
  hub.end_step(1, 0, ACCEPTED, comfort);

  hub.read(reading(DeviceReading::SETPOINT, 21.0F));
  EXPECT_FLOAT_EQ(climate.target_temperature, 21.0F) << "the temperature in force is still the one from before";
  hub.read(reading(DeviceReading::TEMPERATURE_IN_FORCE, 20.5F));
  EXPECT_FLOAT_EQ(climate.target_temperature, 20.5F);
}

TEST(RequestedClimate, AnOverrideEndsWhenTheHeaterLeavesItsProgramme) {
  Hub hub;
  add_radiator(hub);
  IOHomeClimate climate;
  bind_climate(climate, hub);
  read_radiator(hub, HeatingMode::PROG);
  hub.read(reading(DeviceReading::TEMPERATURE_IN_FORCE, 17.5F));
  set_target(climate, 21.0F);
  const HeatingWritePlan override_plan{.kind = HeatingPlanKind::REGISTER,
                                       .register_fn = DeviceRegister::DEROGATED_SETPOINT,
                                       .register_value = 21.0F,
                                       .temporary_override = true,
                                       .read_back = true};
  hub.end_step(1, 0, ACCEPTED, override_plan);  // the read-back got no reply
  EXPECT_FLOAT_EQ(climate.target_temperature, 21.0F);

  hub.read([](IoDevice &dev) {
    test::store_reading(dev, DeviceReading::MODE, static_cast<float>(HeatingMode::MANUAL));
    clear_inactive_programme_reading(*find_heating_profile(dev), dev);
  });

  EXPECT_FLOAT_EQ(climate.target_temperature, 19.0F);
}

TEST(RequestedClimate, APresetOfATemperatureHeaterEndsWithTheAliasItsStatusReports) {
  Hub hub;
  hub.add_device("ABC123", DeviceConfig{.type = DeviceType::HEATING_TEMPERATURE_INTERFACE});
  IOHomeClimate climate;
  bind_companion(climate, hub);
  hub.read(reading(DeviceReading::STATUS_SETPOINT, 19.0F));
  auto call = climate.make_call();
  call.set_preset(esphome::climate::CLIMATE_PRESET_ECO);
  call.perform();
  hub.end_step(1, 0, ACCEPTED, hub.plan(1, 0));
  EXPECT_EQ(climate.preset, esphome::climate::CLIMATE_PRESET_ECO);

  hub.read(reading(DeviceReading::HEATING_LEVEL, heating_alias::COMFORT));

  EXPECT_EQ(climate.preset, esphome::climate::CLIMATE_PRESET_COMFORT);
}

TEST(RequestedClimate, ALaterCommandIsNotHiddenByAnAcceptedOneThatWasNeverRead) {
  Hub hub;  // a thermostat that answers no status
  hub.add_device("ABC123", DeviceConfig{.type = DeviceType::HEATING_TEMPERATURE_INTERFACE});
  IOHomeClimate climate;
  bind_companion(climate, hub);
  auto call = climate.make_call();
  call.set_preset(esphome::climate::CLIMATE_PRESET_ECO);
  call.perform();
  hub.end_step(1, 0, ACCEPTED, hub.plan(1, 0));
  hub.done(1);
  EXPECT_EQ(climate.preset, esphome::climate::CLIMATE_PRESET_ECO);

  set_target(climate, 21.0F);
  hub.end_step(2, 0, ACCEPTED, hub.plan(2, 0));
  hub.done(2);

  EXPECT_FLOAT_EQ(climate.target_temperature, 21.0F);
  EXPECT_FALSE(climate.preset.has_value()) << "a temperature ends the preset";
}

TEST(RequestedClimate, ACommandFromInsideAPublishIsTheOnePublishedLast) {
  Hub hub;
  add_radiator(hub);
  IOHomeClimate climate;
  bind_climate(climate, hub);
  read_radiator(hub);
  bool commanded = false;
  climate.on_publish_ = [&] {
    if (!commanded) {
      commanded = true;
      set_target(climate, 23.0F);
    }
  };
  set_target(climate, 21.0F);  // its publish sets off the command to 23
  EXPECT_FLOAT_EQ(climate.published_targets_.back(), 23.0F);

  set_target(climate, 21.0F);

  EXPECT_FLOAT_EQ(climate.published_targets_.back(), 21.0F) << "21 is not what was published last";
}

TEST(RequestedClimate, TheFirstReadingOfTheFieldAfterTheAcceptanceReplacesIt) {
  Hub hub;
  add_radiator(hub);
  IOHomeClimate climate;
  bind_climate(climate, hub);
  read_radiator(hub, HeatingMode::MANUAL);  // a target is written to the setpoint register
  set_target(climate, 21.0F);

  hub.read(reading(DeviceReading::SETPOINT, 19.0F));
  EXPECT_FLOAT_EQ(climate.target_temperature, 21.0F) << "a read before the acceptance";
  hub.end_step(1, 0, ACCEPTED, hub.plan(1, 0));
  hub.read(reading(DeviceReading::ROOM_TEMPERATURE, 18.0F));
  EXPECT_FLOAT_EQ(climate.target_temperature, 21.0F) << "another field was read";
  EXPECT_FLOAT_EQ(climate.current_temperature, 18.0F);
  const int published = climate.publish_count_;

  hub.read(reading(DeviceReading::SETPOINT, 20.0F));
  EXPECT_FLOAT_EQ(climate.target_temperature, 20.0F);
  EXPECT_EQ(climate.publish_count_, published + 1);
}

TEST(RequestedClimate, AReadingEqualToTheOneBeforeStillEndsTheRequestedValue) {
  Hub hub;
  add_radiator(hub);
  IOHomeClimate climate;
  bind_climate(climate, hub);
  read_radiator(hub, HeatingMode::MANUAL);  // a target is written to the setpoint register
  set_target(climate, 21.0F);
  hub.end_step(1, 0, ACCEPTED, hub.plan(1, 0));
  EXPECT_FLOAT_EQ(climate.target_temperature, 21.0F);

  hub.read(reading(DeviceReading::SETPOINT, 19.0F));

  EXPECT_FLOAT_EQ(climate.target_temperature, 19.0F) << "the heater kept its value";
}

TEST(RequestedClimate, ANewerCommandWinsOverADroppedAndOverARunningOlderOne) {
  Hub hub;
  add_radiator(hub);
  IOHomeClimate climate;
  bind_climate(climate, hub);
  read_radiator(hub);

  set_target(climate, 21.0F);
  set_target(climate, 22.0F);
  hub.dropped(1);
  EXPECT_FLOAT_EQ(climate.target_temperature, 22.0F);

  set_target(climate, 23.0F);
  const int published = climate.publish_count_;
  hub.end_step(2, 0, NOT_ACKNOWLEDGED);
  hub.done(2);

  EXPECT_FLOAT_EQ(climate.target_temperature, 23.0F);
  EXPECT_EQ(climate.publish_count_, published);
}

TEST(RequestedClimate, AHeaterNothingWasReadFromShowsNoTargetAgain) {
  Hub hub;
  add_radiator(hub);
  IOHomeClimate climate;
  bind_climate(climate, hub);
  set_target(climate, 21.0F);
  EXPECT_FLOAT_EQ(climate.target_temperature, 21.0F);

  hub.end_step(1, 0, NOT_SENT);

  EXPECT_TRUE(std::isnan(climate.target_temperature));
}

TEST(RequestedClimate, AskingForWhatTheCardShowsPublishesNothing) {
  Hub hub;
  add_radiator(hub);
  IOHomeClimate climate;
  bind_climate(climate, hub);
  read_radiator(hub);
  set_target(climate, 21.0F);
  const int published = climate.publish_count_;

  set_target(climate, 21.0F);

  EXPECT_EQ(climate.publish_count_, published);
}

TEST(RequestedClimate, WithTheOptionOffNothingShowsBeforeTheHeaterAccepted) {
  Hub hub;  // the entity's own declaration carries the option to the device record
  IOHomeClimate climate;
  bind_climate(climate, hub, false);
  read_radiator(hub);
  const int published = climate.publish_count_;

  heat_to(climate, 21.0F);

  EXPECT_EQ(climate.mode, CLIMATE_MODE_AUTO);
  EXPECT_FLOAT_EQ(climate.target_temperature, 19.0F);
  EXPECT_EQ(climate.publish_count_, published);
}

// === Water heater ===

namespace {

void add_water_heater(Hub &hub) { hub.add_device("ABC123", DeviceConfig{.type = DeviceType::DOMESTIC_HOT_WATER}); }

void bind_water_heater(IOHomeWaterHeater &entity, Hub &hub) {
  entity.set_parent(&hub);
  entity.set_device_id("ABC123");
  entity.set_device_type(DeviceType::DOMESTIC_HOT_WATER);
  entity.setup();
}

}  // namespace

TEST(RequestedWaterHeater, ModeAwayAndTargetShowAtOnceAndEachGoesBackAlone) {
  Hub hub;
  add_water_heater(hub);
  IOHomeWaterHeater entity;
  bind_water_heater(entity, hub);
  const int published = entity.publish_count_;

  auto call = entity.make_call();
  call.set_mode(WATER_HEATER_MODE_ECO);
  call.set_away(true);
  call.set_target_temperature(54.0F);
  call.perform();

  EXPECT_EQ(entity.get_mode(), WATER_HEATER_MODE_ECO);
  EXPECT_TRUE(entity.is_away());
  EXPECT_FLOAT_EQ(entity.get_target_temperature(), 54.0F);
  EXPECT_EQ(entity.publish_count_, published + 1);

  ASSERT_EQ(hub.heater_writes[0].steps.size(), 3U);
  hub.end_step(1, 0, ACCEPTED);
  hub.end_step(1, 1, ACCEPTED);
  hub.end_step(1, 2, NOT_SENT);  // the heater takes no target while away
  hub.done(1);

  EXPECT_EQ(entity.get_mode(), WATER_HEATER_MODE_ECO);
  EXPECT_TRUE(entity.is_away());
  EXPECT_TRUE(std::isnan(entity.get_target_temperature()));
  EXPECT_EQ(entity.publish_count_, published + 2);
}

TEST(RequestedWaterHeater, AReadingOfTheModeAfterItsAcceptanceReplacesItAndAwayStaysUntilItsOwn) {
  Hub hub;
  add_water_heater(hub);
  IOHomeWaterHeater entity;
  bind_water_heater(entity, hub);
  auto call = entity.make_call();
  call.set_mode(WATER_HEATER_MODE_ECO);
  call.set_away(true);
  call.perform();
  hub.end_step(1, 0, ACCEPTED);
  hub.end_step(1, 1, ACCEPTED);

  hub.read(reading(DeviceReading::HOT_WATER_MODE, static_cast<float>(DhwMode::MANUAL_ECO_OFF)));

  EXPECT_NE(entity.get_mode(), WATER_HEATER_MODE_ECO);
  EXPECT_TRUE(entity.is_away()) << "the operating-mode word has not been read";
}

TEST(RequestedWaterHeater, AStatusWithoutATargetEndsTheRequestedOne) {
  Hub hub;
  add_water_heater(hub);
  IOHomeWaterHeater entity;
  bind_water_heater(entity, hub);
  auto call = entity.make_call();
  call.set_target_temperature(54.0F);
  call.perform();
  hub.end_step(1, 0, ACCEPTED);
  EXPECT_FLOAT_EQ(entity.get_target_temperature(), 54.0F);

  hub.read([](IoDevice &dev) { store_no_value(dev, DeviceReading::HOT_WATER_TARGET); });

  EXPECT_TRUE(std::isnan(entity.get_target_temperature()));
}

TEST(RequestedWaterHeater, ACommandTakenAsConfirmedAfterAnAnswerWithoutAValueIsPublished) {
  Hub hub;
  add_water_heater(hub);
  IOHomeWaterHeater entity;
  bind_water_heater(entity, hub);
  auto call = entity.make_call();
  call.set_target_temperature(54.0F);
  call.perform();
  const HeaterWriteStep step = hub.heater_writes.at(0).steps.at(0);
  hub.report_heater_write({.ticket = 1, .kind = HeaterWriteReportKind::STEP, .step = step, .result = ACCEPTED});
  hub.read([](IoDevice &dev) { store_no_value(dev, DeviceReading::HOT_WATER_TARGET); });
  const int published = entity.publish_count_;

  hub.report_heater_write({.ticket = 1, .kind = HeaterWriteReportKind::STEP_OVER, .step = step, .result = ACCEPTED});
  hub.done(1);

  EXPECT_FLOAT_EQ(entity.get_target_temperature(), 54.0F) << "nothing was read yet, so the accepted command counts";
  EXPECT_EQ(entity.publish_count_, published + 1) << "what the entity holds is what Home Assistant was told";
}

TEST(RequestedWaterHeater, ADeviceRemovedWhileTheRequestWaitsTakesTheValueBack) {
  Hub hub;
  add_water_heater(hub);
  IOHomeWaterHeater entity;
  bind_water_heater(entity, hub);
  auto call = entity.make_call();
  call.set_target_temperature(54.0F);
  call.perform();
  hub.remove_device();
  hub.report_heater_step(1, 0, NOT_SENT);
  EXPECT_TRUE(std::isnan(entity.get_target_temperature()));
}

// === Boiler ===

namespace {

constexpr DeviceReading BOILER_MODE = DeviceReading::BOILER_HEATING_MODE;

void bind_boiler(IOHomeBoilerClimate &entity, Hub &hub) {
  hub.add_device("ABC123", DeviceConfig{.type = DeviceType::HEAT_PUMP, .subtype = 2});
  bind_companion(entity, hub);
  hub.read([](IoDevice &dev) {
    test::store_reading(dev, DeviceReading::ATLANTIC_HEATING_TARGET, 17.0F);
    test::store_wire(dev, BOILER_MODE, static_cast<int>(BoilerHeatingMode::INTERNAL_SCHEDULING));
  });
}

}  // namespace

TEST(RequestedBoilerClimate, AnOverrideAnotherControllerRefusesTakesBackTheTargetAndKeepsTheWrittenMode) {
  Hub hub;
  IOHomeBoilerClimate entity;
  bind_boiler(entity, hub);
  const int published = entity.publish_count_;

  auto call = entity.make_call();
  call.set_mode(CLIMATE_MODE_HEAT);
  call.set_target_temperature(21.0F);
  call.perform();
  EXPECT_EQ(entity.mode, CLIMATE_MODE_HEAT);
  EXPECT_FLOAT_EQ(entity.target_temperature, 21.0F);
  EXPECT_EQ(entity.publish_count_, published + 1);

  ASSERT_EQ(hub.heater_writes[0].steps.size(), 3U);
  hub.end_step(1, 0, ACCEPTED);
  hub.end_step(1, 1, ACCEPTED);
  hub.end_step(1, 2, NOT_SENT);  // the override's start
  hub.done(1);

  EXPECT_EQ(entity.mode, CLIMATE_MODE_HEAT);
  EXPECT_FLOAT_EQ(entity.target_temperature, 17.0F);
  EXPECT_EQ(entity.publish_count_, published + 2);
}

TEST(RequestedBoilerClimate, TheTargetInForceReadAfterTheOverridesStartReplacesTheRequestedOne) {
  Hub hub;
  IOHomeBoilerClimate entity;
  bind_boiler(entity, hub);
  auto call = entity.make_call();
  call.set_target_temperature(21.0F);
  call.perform();
  hub.end_step(1, 0, ACCEPTED);
  hub.read(reading(DeviceReading::ATLANTIC_HEATING_TARGET, 17.0F));
  EXPECT_FLOAT_EQ(entity.target_temperature, 21.0F) << "read before the override's start was accepted";
  hub.end_step(1, 1, ACCEPTED);
  const int published = entity.publish_count_;
  hub.done(1);
  EXPECT_EQ(entity.publish_count_, published);

  hub.read(reading(DeviceReading::ATLANTIC_HEATING_TARGET, 20.0F));
  EXPECT_FLOAT_EQ(entity.target_temperature, 20.0F);
  EXPECT_EQ(entity.publish_count_, published + 1);
}

TEST(RequestedBoilerClimate, ADeviceRemovedWhileTheRequestWaitsTakesTheModeBack) {
  Hub hub;
  IOHomeBoilerClimate entity;
  bind_boiler(entity, hub);
  auto call = entity.make_call();
  call.set_mode(CLIMATE_MODE_OFF);
  call.perform();
  hub.remove_device();
  hub.report_heater_step(1, 0, NOT_SENT);
  EXPECT_EQ(entity.mode, CLIMATE_MODE_AUTO);
}

TEST(RequestedBoilerClimate, AModeGoesBackWhenItWasNotWritten) {
  Hub hub;
  IOHomeBoilerClimate entity;
  bind_boiler(entity, hub);
  auto call = entity.make_call();
  call.set_mode(CLIMATE_MODE_OFF);
  call.perform();
  EXPECT_EQ(entity.mode, CLIMATE_MODE_OFF);

  hub.end_step(1, 0, NOT_ACKNOWLEDGED);

  EXPECT_EQ(entity.mode, CLIMATE_MODE_AUTO);
}

// === Settings, boost and heating slots ===

namespace {

class Switch : public IOHomeHeaterSettingSwitch {
 public:
  Switch() { this->set_reading(DeviceReading::OPEN_WINDOW_DETECTION); }
  void trigger_write(bool state) { this->write_state(state); }
};

class Number : public IOHomeHeaterSettingNumber {
 public:
  Number() { this->set_reading(DeviceReading::WEATHER_MAX_TEMPERATURE); }
  void trigger_write(float value) { this->control(value); }
};

class ZoneTwoNumber : public IOHomeHeaterSettingNumber {
 public:
  ZoneTwoNumber() { this->set_reading({DeviceReading::ATLANTIC_COMFORT_TARGET, 2}); }
  void trigger_write(float value) { this->control(value); }
};

class Select : public IOHomeHeaterSettingSelect {
 public:
  Select() { this->set_reading(DeviceReading::WEATHER_CONDITION); }
  void trigger_write(const std::string &option) { this->control(option); }
};

class Boost : public IOHomeDhwBoostSwitch {
 public:
  void trigger_write(bool state) { this->write_state(state); }
};

}  // namespace

TEST(RequestedSetting, ASwitchShowsTheRequestAtOnceAndTakesItBack) {
  Hub hub;
  add_radiator(hub);
  Switch sw;
  bind_companion(sw, hub);
  hub.read(reading(DeviceReading::OPEN_WINDOW_DETECTION, 0.0F));

  sw.trigger_write(true);
  EXPECT_TRUE(sw.get_state());
  hub.read(reading(DeviceReading::ROOM_TEMPERATURE, 18.0F));
  EXPECT_TRUE(sw.get_state()) << "another field was read";
  hub.end_step(1, 0, NOT_ACKNOWLEDGED);
  EXPECT_FALSE(sw.get_state());
}

TEST(RequestedSetting, ADeviceRemovedWhileTheRequestWaitsTakesTheValueBack) {
  Hub hub;
  add_radiator(hub);
  Switch sw;
  bind_companion(sw, hub);
  hub.read(reading(DeviceReading::OPEN_WINDOW_DETECTION, 0.0F));
  sw.trigger_write(true);
  hub.remove_device();
  hub.report_heater_step(1, 0, NOT_SENT);
  EXPECT_FALSE(sw.get_state());
}

TEST(RequestedSetting, ASwitchNothingWasReadFromShowsNoRequestItCouldNotTakeBack) {
  Hub hub;
  add_radiator(hub);
  Switch sw;
  bind_companion(sw, hub);
  sw.trigger_write(true);
  EXPECT_FALSE(sw.get_state());
}

TEST(RequestedSetting, ANumberNothingWasReadFromShowsNoValueAgain) {
  Hub hub;
  add_radiator(hub);
  Number number;
  bind_companion(number, hub);

  number.trigger_write(14.0F);
  EXPECT_FLOAT_EQ(number.state, 14.0F);
  hub.end_step(1, 0, NOT_SENT);

  EXPECT_TRUE(std::isnan(number.state));
}

TEST(RequestedSetting, AHeatPumpZonesComfortTargetGoesBackWhenTheUnitRefusesIt) {
  Hub hub;
  hub.add_device("ABC123", DeviceConfig{.type = DeviceType::HEAT_PUMP, .subtype = 1});
  ZoneTwoNumber number;
  bind_companion(number, hub);
  const ReadingRef target{DeviceReading::ATLANTIC_COMFORT_TARGET, 2};
  hub.read([target](IoDevice &dev) { esphome::home_io_control::store_reading(dev, target, 19.0F); });

  number.trigger_write(21.0F);
  EXPECT_FLOAT_EQ(number.state, 21.0F);
  hub.end_step(1, 0, NOT_ACKNOWLEDGED);

  EXPECT_FLOAT_EQ(number.state, 19.0F);
}

TEST(RequestedSetting, ASelectShowsTheRequestUntilTheFirstReadingAfterTheAcceptance) {
  Hub hub;
  add_radiator(hub);
  Select select;
  bind_companion(select, hub);
  hub.read(reading(DeviceReading::WEATHER_CONDITION, 0.0F));
  const std::string held = select.get_state();

  select.trigger_write("cloud");
  EXPECT_EQ(select.get_state(), "cloud");
  hub.end_step(1, 0, ACCEPTED);
  EXPECT_EQ(select.get_state(), "cloud");
  hub.read(reading(DeviceReading::WEATHER_CONDITION, 0.0F));
  EXPECT_EQ(select.get_state(), held);
}

TEST(RequestedSetting, ABoostSwitchShowsTheRequestAndTakesItBack) {
  Hub hub;
  add_water_heater(hub);
  Boost boost;
  bind_companion(boost, hub);
  hub.read(reading(DeviceReading::HOT_WATER_BOOST, 0.0F));

  boost.trigger_write(true);
  EXPECT_TRUE(boost.get_state());
  hub.end_step(1, 0, NOT_ACKNOWLEDGED);
  EXPECT_FALSE(boost.get_state());
}

TEST(RequestedSetting, HeatingSlotsShowTheRequestAndTakeItBack) {
  Hub hub;
  add_water_heater(hub);
  IOHomeHeatingSlotsText slots;
  bind_companion(slots, hub);
  constexpr HeatingSlots HELD{.first = {.start = {22, 0}, .end = {10, 0}},
                              .second = {.start = {16, 0}, .end = {18, 0}}};
  const auto read_slots = [&] {
    hub.read([&](IoDevice &dev) {
      dev.heating_slots = HELD;
      dev.heating_slots_reads++;
    });
  };
  read_slots();

  slots.control("23:00-11:00, 15:00-17:00");
  EXPECT_EQ(slots.state, "23:00-11:00, 15:00-17:00");
  hub.end_step(1, 0, NOT_ACKNOWLEDGED);
  EXPECT_EQ(slots.state, "22:00-10:00, 16:00-18:00");

  slots.control("23:00-11:00, 15:00-17:00");
  hub.end_step(2, 0, ACCEPTED);
  read_slots();
  EXPECT_EQ(slots.state, "22:00-10:00, 16:00-18:00") << "the heater kept its slots";
}

TEST(RequestedSetting, WithTheOptionOffASettingShowsOnlyWhatWasRead) {
  Hub hub(false);
  add_radiator(hub);
  Number number;
  bind_companion(number, hub);
  hub.read(reading(DeviceReading::WEATHER_MAX_TEMPERATURE, 8.0F));

  number.trigger_write(14.0F);

  EXPECT_FLOAT_EQ(number.state, 8.0F);
}
