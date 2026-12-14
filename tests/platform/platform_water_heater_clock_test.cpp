/// @file platform_water_heater_clock_test.cpp
/// @brief The water heater's clock keys (platform_water_heater.h, ADR 0162, ADR 0164): `sync_clock:` and the
/// `clock_difference:` sensor ask the hub for what they need and show what the hub read.

#include "platform_water_heater.h"
#include "hub_port_doubles.h"

#include <gtest/gtest.h>

#include <cmath>
#include <optional>
#include <string>
#include <vector>

using namespace esphome::home_io_control;

namespace {

/// The water heater's hub: the device port holds the device, the heating port records what the entity asked for.
class MockHubWaterHeater : public test::DevicePortDouble, public test::HeatingPortDouble {};

void bind_water_heater(IOHomeWaterHeater &entity, MockHubWaterHeater &hub) {
  entity.set_parent(&hub);
  entity.set_device_id("ABC123");
  entity.set_device_type(DeviceType::DOMESTIC_HOT_WATER);
  entity.setup();
}

void bind_sensor(IOHomeDhwClockDifferenceSensor &sensor, MockHubWaterHeater &hub) {
  sensor.set_parent(&hub);
  sensor.set_device_id("ABC123");
  sensor.setup();
}

/// Publish a clock difference for "ABC123" as if the hub had just read the heater's clock.
void publish_difference(MockHubWaterHeater &hub, std::optional<int64_t> difference_s) {
  IoDevice dev = *hub.get_device("ABC123");
  dev.clock_difference_s = difference_s;
  hub.trigger_device_update("ABC123", dev, /*cache_device=*/true);
}

}  // namespace

TEST(PlatformWaterHeaterClock, AnEntityThatAsksForNeitherKeyAsksTheHubForNothing) {
  MockHubWaterHeater hub;
  IOHomeWaterHeater entity;
  bind_water_heater(entity, hub);

  EXPECT_TRUE(hub.clock_syncs.empty());
  EXPECT_TRUE(hub.clock_differences.empty());
}

TEST(PlatformWaterHeaterClock, SyncClockAsksTheHubToSetTheClockAndNothingMore) {
  MockHubWaterHeater hub;
  IOHomeWaterHeater entity;
  entity.set_sync_clock(true);
  bind_water_heater(entity, hub);

  EXPECT_EQ(hub.clock_syncs, std::vector<std::string>{"ABC123"});
  EXPECT_TRUE(hub.clock_differences.empty());
}

TEST(PlatformWaterHeaterClock, TheDifferenceSensorsEntityAsksTheHubToReadTheClockAndNeverToSetIt) {
  MockHubWaterHeater hub;
  IOHomeWaterHeater entity;
  entity.set_show_clock_difference(true);
  bind_water_heater(entity, hub);

  EXPECT_EQ(hub.clock_differences, std::vector<std::string>{"ABC123"});
  EXPECT_TRUE(hub.clock_syncs.empty());
}

TEST(PlatformWaterHeaterClock, TheSensorHasNoStateUntilTheHubHasReadTheClock) {
  MockHubWaterHeater hub;
  IOHomeWaterHeater entity;
  bind_water_heater(entity, hub);
  IOHomeDhwClockDifferenceSensor sensor;
  bind_sensor(sensor, hub);

  EXPECT_EQ(sensor.publish_count, 0);
  publish_difference(hub, std::nullopt);
  EXPECT_EQ(sensor.publish_count, 0) << "no value is not published before there was one";
}

TEST(PlatformWaterHeaterClock, TheSensorShowsSecondsNegativeForAHeaterBehindAndOnlyWhenItChanges) {
  MockHubWaterHeater hub;
  IOHomeWaterHeater entity;
  bind_water_heater(entity, hub);
  IOHomeDhwClockDifferenceSensor sensor;
  bind_sensor(sensor, hub);

  publish_difference(hub, -441);
  EXPECT_EQ(sensor.state, -441.0F);
  EXPECT_EQ(sensor.publish_count, 1);
  publish_difference(hub, -441);
  EXPECT_EQ(sensor.publish_count, 1) << "the same difference publishes nothing";
  publish_difference(hub, 12);
  EXPECT_EQ(sensor.state, 12.0F);
  EXPECT_EQ(sensor.publish_count, 2);
}

TEST(PlatformWaterHeaterClock, TheSensorHasNoValueAgainWhenTheHubHasNone) {
  MockHubWaterHeater hub;
  IOHomeWaterHeater entity;
  bind_water_heater(entity, hub);
  IOHomeDhwClockDifferenceSensor sensor;
  bind_sensor(sensor, hub);
  publish_difference(hub, -441);

  publish_difference(hub, std::nullopt);

  EXPECT_TRUE(std::isnan(sensor.state)) << "the last difference does not stay shown";
  EXPECT_EQ(sensor.publish_count, 2);
  publish_difference(hub, std::nullopt);
  EXPECT_EQ(sensor.publish_count, 2);
}
