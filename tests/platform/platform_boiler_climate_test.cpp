/// @file platform_boiler_climate_test.cpp
/// @brief The climate entity of an Atlantic boiler's zone (IOHomeBoilerClimate): what it shows of the boiler's
/// readings and the request a call queues.

#include "platform_climate.h"
#include "hub_port_doubles.h"
#include "reading_store.h"

#include <gtest/gtest.h>

#include <cmath>
#include <variant>

using namespace esphome::home_io_control;
using namespace esphome::climate;

namespace {

class MockHubBoiler : public test::DevicePortDouble, public test::HeatingPortDouble {};

/// Declare "ABC123" as an Atlantic boiler, as its sensor entry does, and bind and set up `entity`.
void bind(IOHomeBoilerClimate &entity, MockHubBoiler &hub) {
  hub.add_device("ABC123", DeviceConfig{.type = DeviceType::HEAT_PUMP, .subtype = 2});
  entity.set_parent(&hub);
  entity.set_device_id("ABC123");
  entity.setup();
}

/// Store the boiler's zone readings, as its scheduled reads do, and notify.
void read_zone(MockHubBoiler &hub, int mode, float target) {
  IoDevice dev = *hub.get_device("ABC123");
  test::store_reading(dev, DeviceReading::ATLANTIC_ZONE_TEMPERATURE, 19.3F);
  test::store_reading(dev, DeviceReading::ATLANTIC_HEATING_TARGET, target);
  test::store_wire(dev, DeviceReading::BOILER_HEATING_MODE, mode);
  hub.trigger_device_update("ABC123", dev, /*cache_device=*/true);
}

/// The reading and the value of each step of a queued request.
std::vector<std::pair<ReadingRef, float>> steps_of(const HeaterWriteRequest &request) {
  std::vector<std::pair<ReadingRef, float>> steps;
  for (const HeaterWriteStep &step : request.steps)
    steps.emplace_back(std::get<ReadingRef>(step.target), step.value);
  return steps;
}

}  // namespace

TEST(PlatformBoilerClimate, TheCardShowsTheZoneTheTargetInForceAndTheMode) {
  MockHubBoiler hub;
  IOHomeBoilerClimate entity;
  bind(entity, hub);
  read_zone(hub, static_cast<int>(BoilerHeatingMode::INTERNAL_SCHEDULING), 17.0F);
  EXPECT_EQ(entity.mode, CLIMATE_MODE_AUTO);
  EXPECT_FLOAT_EQ(entity.current_temperature, 19.3F);
  EXPECT_FLOAT_EQ(entity.target_temperature, 17.0F);
  read_zone(hub, static_cast<int>(BoilerHeatingMode::ECO), 17.0F);
  EXPECT_EQ(entity.mode, CLIMATE_MODE_HEAT);
  read_zone(hub, static_cast<int>(BoilerHeatingMode::STOP), NAN);
  EXPECT_EQ(entity.mode, CLIMATE_MODE_OFF);
  EXPECT_TRUE(std::isnan(entity.target_temperature));
  read_zone(hub, 9, NAN);
  EXPECT_EQ(entity.mode, CLIMATE_MODE_OFF) << "a value outside the boiler's modes leaves the mode as shown";
}

TEST(PlatformBoilerClimate, AModeTheHubDoesNotWriteStillHasAPlaceOnTheCard) {
  MockHubBoiler hub;
  IOHomeBoilerClimate entity;
  bind(entity, hub);
  for (const auto &[mode, shown] : {std::pair{BoilerHeatingMode::MANUAL, CLIMATE_MODE_HEAT},
                                    std::pair{BoilerHeatingMode::EXTERNAL_SCHEDULING, CLIMATE_MODE_AUTO},
                                    std::pair{BoilerHeatingMode::ABSENCE, CLIMATE_MODE_OFF},
                                    std::pair{BoilerHeatingMode::AUTO, CLIMATE_MODE_AUTO}}) {
    read_zone(hub, static_cast<int>(mode), 17.0F);
    EXPECT_EQ(entity.mode, shown) << "boiler mode " << static_cast<int>(mode);
  }
}

TEST(PlatformBoilerClimate, TheOverridesStartIsSentOnlyAfterItsTargetWasTaken) {
  MockHubBoiler hub;
  IOHomeBoilerClimate entity;
  bind(entity, hub);
  auto call = entity.make_call();
  call.set_target_temperature(19.5F);
  call.perform();
  ASSERT_EQ(hub.heater_writes.size(), 1u);
  const auto &steps = hub.heater_writes[0].steps;
  ASSERT_EQ(steps.size(), 2u);
  EXPECT_EQ(steps[0].condition, HeaterWriteCondition::ALWAYS);
  EXPECT_EQ(std::get<ReadingRef>(steps[1].target), DeviceReading::BOILER_OVERRIDE);
  EXPECT_EQ(steps[1].condition, HeaterWriteCondition::PREVIOUS_STEP_ACCEPTED);
}

TEST(PlatformBoilerClimate, TheTraitsAreOffHeatAutoAndTheBoilersTargetRange) {
  MockHubBoiler hub;
  IOHomeBoilerClimate entity;
  bind(entity, hub);
  const ClimateTraits traits = entity.get_traits();
  EXPECT_TRUE(traits.supports_mode(CLIMATE_MODE_OFF));
  EXPECT_TRUE(traits.supports_mode(CLIMATE_MODE_HEAT));
  EXPECT_TRUE(traits.supports_mode(CLIMATE_MODE_AUTO));
  EXPECT_FALSE(traits.supports_mode(CLIMATE_MODE_COOL));
  EXPECT_FALSE(traits.supports_preset(CLIMATE_PRESET_ECO));
  EXPECT_FLOAT_EQ(traits.get_visual_min_temperature(), 5.0F);
  EXPECT_FLOAT_EQ(traits.get_visual_max_temperature(), 35.0F);
}

TEST(PlatformBoilerClimate, AModeAndATargetAreOneRequestAndATargetIsAnOverride) {
  MockHubBoiler hub;
  IOHomeBoilerClimate entity;
  bind(entity, hub);
  auto call = entity.make_call();
  call.set_mode(CLIMATE_MODE_AUTO);
  call.set_target_temperature(19.5F);
  call.perform();
  ASSERT_EQ(hub.heater_writes.size(), 1u);
  EXPECT_EQ(hub.heater_writes[0].device_id, "ABC123");
  EXPECT_EQ(steps_of(hub.heater_writes[0]),
            (std::vector<std::pair<ReadingRef, float>>{{DeviceReading::BOILER_HEATING_MODE, 3.0F},
                                                       {DeviceReading::BOILER_OVERRIDE_TARGET, 19.5F},
                                                       {DeviceReading::BOILER_OVERRIDE, 1.0F}}));
  for (const auto &[mode, written] : {std::pair{CLIMATE_MODE_OFF, 7.0F}, std::pair{CLIMATE_MODE_HEAT, 1.0F}}) {
    auto call_mode = entity.make_call();
    call_mode.set_mode(mode);
    call_mode.perform();
    EXPECT_EQ(steps_of(hub.heater_writes.back()),
              (std::vector<std::pair<ReadingRef, float>>{{DeviceReading::BOILER_HEATING_MODE, written}}));
  }
}

// A card of zone 2: it shows that zone's readings and writes to it.
TEST(PlatformBoilerClimate, ACardOfAFurtherZoneShowsAndWritesThatZone) {
  MockHubBoiler hub;
  IOHomeBoilerClimate entity;
  entity.set_zone(2);
  bind(entity, hub);
  IoDevice dev = *hub.get_device("ABC123");
  store_reading(dev, {DeviceReading::ATLANTIC_ZONE_TEMPERATURE, 1}, 19.3F);
  store_reading(dev, {DeviceReading::ATLANTIC_ZONE_TEMPERATURE, 2}, 17.5F);
  store_reading(dev, {DeviceReading::BOILER_HEATING_MODE, 2}, static_cast<float>(BoilerHeatingMode::ECO));
  hub.trigger_device_update("ABC123", dev, /*cache_device=*/true);
  EXPECT_FLOAT_EQ(entity.current_temperature, 17.5F);
  EXPECT_EQ(entity.mode, CLIMATE_MODE_HEAT);

  auto call = entity.make_call();
  call.set_mode(CLIMATE_MODE_AUTO);
  call.perform();
  ASSERT_EQ(hub.heater_writes.size(), 1u);
  EXPECT_EQ(std::get<ReadingRef>(hub.heater_writes[0].steps[0].target),
            ReadingRef(DeviceReading::BOILER_HEATING_MODE, 2));

  auto target = entity.make_call();
  target.set_target_temperature(21.0F);
  target.perform();
  ASSERT_EQ(hub.heater_writes.size(), 2u);
  EXPECT_EQ(steps_of(hub.heater_writes[1]),
            (std::vector<std::pair<ReadingRef, float>>{{{DeviceReading::BOILER_OVERRIDE_TARGET, 2}, 21.0F},
                                                       {{DeviceReading::BOILER_OVERRIDE, 2}, 1.0F}}));
}
