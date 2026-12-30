/// @file platform_water_heater_test.cpp
/// @brief Tests for the water heater entity (platform_water_heater.h), its companion sensors and its boost switch.

#include "platform_device_readings.h"
#include "platform_water_heater.h"
#include "hub_port_doubles.h"
#include "log_capture.h"
#include "water_heater_values.h"

#include <gtest/gtest.h>

#include <cmath>
#include <string>
#include <variant>
#include <vector>

using namespace esphome::home_io_control;
using namespace esphome::water_heater;

namespace {

/// The water heater's hub: the device port holds the device, the heating port records the queued requests and plays
/// their reports.
class MockHubWaterHeater : public test::DevicePortDouble, public test::HeatingPortDouble {
 public:
  MockHubWaterHeater() { this->confirmed_states_only = true; }
};

class TestableBoostSwitch : public IOHomeDhwBoostSwitch {
 public:
  void trigger_write(bool state) { this->write_state(state); }
};

/// Bind `sw` to "ABC123" and set it up.
void bind_boost(TestableBoostSwitch &sw, MockHubWaterHeater &hub) {
  sw.set_parent(&hub);
  sw.set_device_id("ABC123");
  sw.setup();
}

/// Bind `entity` to "ABC123", declared as io_device_type: domestic_hot_water, and set it up. In place: setup()
/// registers a callback on the entity's address.
void bind_water_heater(IOHomeWaterHeater &entity, MockHubWaterHeater &hub) {
  entity.set_parent(&hub);
  entity.set_device_id("ABC123");
  entity.set_device_type(DeviceType::DOMESTIC_HOT_WATER);
  entity.setup();
}

/// Publish readings for "ABC123" as if a poll had just stored them.
void publish(MockHubWaterHeater &hub, const test::WaterHeaterValues &readings) {
  IoDevice dev = *hub.get_device("ABC123");
  test::store_water_heater_values(dev, readings);
  hub.trigger_device_update("ABC123", dev, /*cache_device=*/true);
}

}  // namespace

// === Mode mapping ===

TEST(PlatformWaterHeater, EachModeNameMapsToTheEsphomeModeOfWhatHeats) {
  EXPECT_EQ(water_heater_mode_named("auto"), WATER_HEATER_MODE_ECO);
  EXPECT_EQ(water_heater_mode_named("manual eco on"), WATER_HEATER_MODE_HEAT_PUMP);
  EXPECT_EQ(water_heater_mode_named("manual eco off"), WATER_HEATER_MODE_PERFORMANCE);
  EXPECT_EQ(water_heater_mode_named("manual electric"), WATER_HEATER_MODE_ELECTRIC);
  EXPECT_FALSE(water_heater_mode_named(nullptr).has_value());
  EXPECT_FALSE(water_heater_mode_named("off").has_value());
}

TEST(PlatformWaterHeater, TheThreeModesOfAHeatPumpHeaterMapBothWays) {
  const DhwModeNames names = [](DhwMode m) { return dhw_mode_name(static_cast<uint8_t>(m)); };
  for (const DhwMode mode : {DhwMode::AUTO, DhwMode::MANUAL_ECO_ON, DhwMode::MANUAL_ECO_OFF}) {
    DhwMode back = DhwMode::AUTO;
    ASSERT_TRUE(dhw_mode_for(*water_heater_mode_named(names(mode)), names, back));
    EXPECT_EQ(back, mode);
  }
  DhwMode untouched = DhwMode::MANUAL_ECO_ON;
  for (const WaterHeaterMode mode :
       {WATER_HEATER_MODE_OFF, WATER_HEATER_MODE_ELECTRIC, WATER_HEATER_MODE_HIGH_DEMAND, WATER_HEATER_MODE_GAS}) {
    EXPECT_FALSE(dhw_mode_for(mode, names, untouched)) << static_cast<unsigned>(mode);
  }
  EXPECT_EQ(untouched, DhwMode::MANUAL_ECO_ON);
}

TEST(PlatformWaterHeater, AnElectricStorageHeaterHasEcoAndElectricOnly) {
  const DhwModeNames names = [](DhwMode m) { return dhw_electric_mode_name(static_cast<uint8_t>(m)); };
  DhwMode out = DhwMode::MANUAL_ECO_ON;
  ASSERT_TRUE(dhw_mode_for(WATER_HEATER_MODE_ECO, names, out));
  EXPECT_EQ(out, DhwMode::AUTO);
  ASSERT_TRUE(dhw_mode_for(WATER_HEATER_MODE_ELECTRIC, names, out));
  EXPECT_EQ(out, DhwMode::MANUAL_ECO_OFF);
  EXPECT_FALSE(dhw_mode_for(WATER_HEATER_MODE_HEAT_PUMP, names, out)) << "it has no heat pump";
  EXPECT_FALSE(dhw_mode_for(WATER_HEATER_MODE_PERFORMANCE, names, out));
}

// === Traits and setup ===

TEST(PlatformWaterHeater, TraitsOfferTheReadingsTheThreeModesAndTheHeatersRange) {
  MockHubWaterHeater hub;
  IOHomeWaterHeater entity;
  bind_water_heater(entity, hub);
  const WaterHeaterTraits traits = entity.get_traits();

  EXPECT_TRUE(traits.has_feature_flags(WATER_HEATER_SUPPORTS_CURRENT_TEMPERATURE));
  EXPECT_TRUE(traits.has_feature_flags(WATER_HEATER_SUPPORTS_TARGET_TEMPERATURE));
  EXPECT_TRUE(traits.has_feature_flags(WATER_HEATER_SUPPORTS_OPERATION_MODE));
  EXPECT_TRUE(traits.has_feature_flags(WATER_HEATER_SUPPORTS_AWAY_MODE)) << "away mode is offered";
  EXPECT_FALSE(traits.has_feature_flags(WATER_HEATER_SUPPORTS_ON_OFF)) << "no off state has been seen";
  EXPECT_FLOAT_EQ(traits.get_min_temperature(), 20.0F);
  EXPECT_FLOAT_EQ(traits.get_max_temperature(), 62.0F);
  EXPECT_FLOAT_EQ(traits.get_target_temperature_step(), 1.0F) << "every target the heater shows is a whole degree";
  EXPECT_TRUE(traits.supports_mode(WATER_HEATER_MODE_HEAT_PUMP));
  EXPECT_TRUE(traits.supports_mode(WATER_HEATER_MODE_ECO));
  EXPECT_TRUE(traits.supports_mode(WATER_HEATER_MODE_PERFORMANCE));
  EXPECT_FALSE(traits.supports_mode(WATER_HEATER_MODE_OFF));
}

TEST(PlatformWaterHeater, AnElectricStorageHeatersCardOffersEcoAndElectricOnly) {
  MockHubWaterHeater hub;
  hub.water_heater_mode_names = dhw_electric_mode_name;  // the names of its mode row
  IOHomeWaterHeater entity;
  bind_water_heater(entity, hub);
  const WaterHeaterTraits traits = entity.get_traits();
  EXPECT_TRUE(traits.supports_mode(WATER_HEATER_MODE_ECO));
  EXPECT_TRUE(traits.supports_mode(WATER_HEATER_MODE_ELECTRIC));
  EXPECT_FALSE(traits.supports_mode(WATER_HEATER_MODE_HEAT_PUMP)) << "it has no heat pump";
  EXPECT_FALSE(traits.supports_mode(WATER_HEATER_MODE_PERFORMANCE));
}

TEST(PlatformWaterHeater, AnElectricStorageHeatersManualModeIsShownAndWrittenAsElectric) {
  MockHubWaterHeater hub;
  hub.water_heater_mode_names = dhw_electric_mode_name;
  IOHomeWaterHeater entity;
  entity.set_device_model(DeviceModel::ELECTRIC_WATER_HEATER);
  bind_water_heater(entity, hub);

  test::WaterHeaterValues readings;
  readings.water_c = 39.8F;
  readings.mode = static_cast<int16_t>(DhwMode::MANUAL_ECO_OFF);
  publish(hub, readings);
  EXPECT_EQ(entity.get_mode(), WATER_HEATER_MODE_ELECTRIC);

  auto call = entity.make_call();
  call.set_mode(WATER_HEATER_MODE_ECO);
  call.perform();
  ASSERT_EQ(hub.heater_writes.size(), 1u);
  ASSERT_EQ(hub.heater_writes[0].steps.size(), 1u);
  EXPECT_FLOAT_EQ(hub.heater_writes[0].steps[0].value, static_cast<float>(DhwMode::AUTO));
}

TEST(PlatformWaterHeater, AnElectricStorageHeaterShowsTheTemperatureItHeatsToInEveryMode) {
  MockHubWaterHeater hub;
  hub.water_heater_mode_names = dhw_electric_mode_name;
  IOHomeWaterHeater entity;
  entity.set_device_model(DeviceModel::ELECTRIC_WATER_HEATER);
  bind_water_heater(entity, hub);

  test::WaterHeaterValues readings;
  readings.water_c = 39.8F;
  readings.target_c = 42.0F;
  readings.mode = static_cast<int16_t>(DhwMode::AUTO);
  publish(hub, readings);
  EXPECT_FLOAT_EQ(entity.get_target_temperature(), 42.0F) << "automatic mode: the target the heater chose";

  readings.target_c = 7.0F;
  readings.away = 1;
  publish(hub, readings);
  EXPECT_FLOAT_EQ(entity.get_target_temperature(), 7.0F) << "absence: frost protection";

  readings.away = 0;
  readings.target_c = 60.0F;
  readings.mode = static_cast<int16_t>(DhwMode::MANUAL_ECO_OFF);
  publish(hub, readings);
  EXPECT_FLOAT_EQ(entity.get_target_temperature(), 60.0F);
}

TEST(PlatformWaterHeater, TheCardsRangeFollowsTheRangeOfTheHeatersTargetRow) {
  MockHubWaterHeater hub;
  hub.water_heater_range = {20.0F, 70.0F};  // a model whose target row is wider than the Calypso's
  IOHomeWaterHeater entity;
  bind_water_heater(entity, hub);
  const WaterHeaterTraits traits = entity.get_traits();
  EXPECT_FLOAT_EQ(traits.get_min_temperature(), 20.0F);
  EXPECT_FLOAT_EQ(traits.get_max_temperature(), 70.0F);
}

TEST(PlatformWaterHeater, TheCardsStepIsTheStepOfTheHeatersTargetRowAndAWholeDegreeWhenTheRowHasNone) {
  MockHubWaterHeater hub;
  IOHomeWaterHeater entity;
  bind_water_heater(entity, hub);
  EXPECT_FLOAT_EQ(entity.get_traits().get_target_temperature_step(), 1.0F) << "the Calypso's row has no step";

  hub.water_heater_step = 10.0F;  // a heater that takes 50, 60 and 70 degrees only
  EXPECT_FLOAT_EQ(entity.get_traits().get_target_temperature_step(), 10.0F);
}

TEST(PlatformWaterHeater, SetupRegistersTheDeviceAsAWaterHeater) {
  MockHubWaterHeater hub;
  IOHomeWaterHeater entity;
  bind_water_heater(entity, hub);
  const IoDevice *dev = hub.get_device("ABC123");
  ASSERT_NE(dev, nullptr);
  EXPECT_FALSE(entity.is_failed());
  EXPECT_EQ(dev->entity_class, DeviceCapabilityClass::WATER_HEATER);
  EXPECT_TRUE(has_feature(dev->features, device_feature::WATER_HEATER));
}

TEST(PlatformWaterHeater, DeclaredReadingEntitiesAskTheHubToReadTheirReadings) {
  MockHubWaterHeater asked;
  IOHomeWaterHeater with_entities;
  with_entities.add_device_reading(DeviceReading::HOT_WATER_EVAPORATOR_TEMPERATURE);
  with_entities.add_device_reading(DeviceReading::HOT_WATER_HEAT_PUMP_HOURS);
  bind_water_heater(with_entities, asked);
  EXPECT_EQ(asked.device_readings, (std::vector<std::pair<std::string, DeviceReading>>{
                                       {"ABC123", DeviceReading::HOT_WATER_EVAPORATOR_TEMPERATURE},
                                       {"ABC123", DeviceReading::HOT_WATER_HEAT_PUMP_HOURS}}));

  MockHubWaterHeater not_asked;
  IOHomeWaterHeater without_entities;
  bind_water_heater(without_entities, not_asked);
  EXPECT_TRUE(not_asked.device_readings.empty()) << "no entity, no extra read";
}

TEST(PlatformWaterHeater, SetupFailsAKindThatIsNoWaterHeater) {
  MockHubWaterHeater hub;
  IOHomeWaterHeater entity;
  entity.set_parent(&hub);
  entity.set_device_id("ABC123");
  entity.set_device_type(DeviceType::ROLLER_SHUTTER);
  entity.setup();
  EXPECT_TRUE(entity.is_failed());
  EXPECT_EQ(hub.get_device("ABC123"), nullptr) << "a misconfigured binding never reaches the registry";
}

// === Readings ===

TEST(PlatformWaterHeater, AReadingIsPublishedWithItsMappedMode) {
  MockHubWaterHeater hub;
  IOHomeWaterHeater entity;
  bind_water_heater(entity, hub);
  const int published_before = entity.publish_count_;

  test::WaterHeaterValues readings;
  readings.water_c = 58.1F;
  readings.target_c = 54.0F;
  readings.mode = static_cast<int16_t>(DhwMode::MANUAL_ECO_ON);
  publish(hub, readings);

  EXPECT_FLOAT_EQ(entity.get_current_temperature(), 58.1F);
  EXPECT_FLOAT_EQ(entity.get_target_temperature(), 54.0F);
  EXPECT_EQ(entity.get_mode(), WATER_HEATER_MODE_HEAT_PUMP);
  EXPECT_EQ(entity.publish_count_, published_before + 1);

  publish(hub, readings);
  EXPECT_EQ(entity.publish_count_, published_before + 1) << "the same readings publish nothing";

  readings.target_c = NAN;  // a main parameter that was not a temperature
  publish(hub, readings);
  EXPECT_TRUE(std::isnan(entity.get_target_temperature()));
  EXPECT_EQ(entity.publish_count_, published_before + 2);
}

TEST(PlatformWaterHeater, TheCardShowsTheMainProbeUnlessTheYamlNamesAnother) {
  MockHubWaterHeater hub;
  IOHomeWaterHeater entity;
  bind_water_heater(entity, hub);
  IoDevice dev = *hub.get_device("ABC123");
  test::WaterHeaterValues readings;
  readings.water_c = 14.0F;
  test::store_water_heater_values(dev, readings);
  dev.reading_values.store(reading_slot(DeviceReading::HOT_WATER_TOP_TEMPERATURE), 50.0F);
  hub.trigger_device_update("ABC123", dev, /*cache_device=*/true);
  EXPECT_FLOAT_EQ(entity.get_current_temperature(), 14.0F) << "the main probe is the default";
}

TEST(PlatformWaterHeater, TheCardShowsTheTopProbeWhenTheYamlChoosesIt) {
  MockHubWaterHeater hub;
  IOHomeWaterHeater entity;
  entity.set_current_temperature_reading(DeviceReading::HOT_WATER_TOP_TEMPERATURE);
  bind_water_heater(entity, hub);
  IoDevice dev = *hub.get_device("ABC123");
  test::WaterHeaterValues readings;
  readings.water_c = 14.0F;
  test::store_water_heater_values(dev, readings);
  dev.reading_values.store(reading_slot(DeviceReading::HOT_WATER_TOP_TEMPERATURE), 50.0F);
  hub.trigger_device_update("ABC123", dev, /*cache_device=*/true);
  EXPECT_FLOAT_EQ(entity.get_current_temperature(), 50.0F);
}

TEST(PlatformWaterHeater, TheCardShowsNoTemperatureWhileTheChosenProbeHasNoValueAlthoughTheOtherHasOne) {
  MockHubWaterHeater hub;
  IOHomeWaterHeater entity;
  entity.set_current_temperature_reading(DeviceReading::HOT_WATER_TOP_TEMPERATURE);
  bind_water_heater(entity, hub);

  test::WaterHeaterValues readings;
  readings.water_c = 14.0F;  // the main probe answers; the top probe has not
  readings.target_c = 54.0F;
  publish(hub, readings);
  EXPECT_TRUE(std::isnan(entity.get_current_temperature())) << "never the other probe's value";
  EXPECT_FLOAT_EQ(entity.get_target_temperature(), 54.0F) << "the rest of the card is read as before";
}

TEST(PlatformWaterHeater, AChangeOfTheOtherProbePublishesNothing) {
  MockHubWaterHeater hub;
  IOHomeWaterHeater entity;
  entity.set_current_temperature_reading(DeviceReading::HOT_WATER_TOP_TEMPERATURE);
  bind_water_heater(entity, hub);
  IoDevice dev = *hub.get_device("ABC123");
  test::WaterHeaterValues readings;
  readings.water_c = 14.0F;
  test::store_water_heater_values(dev, readings);
  dev.reading_values.store(reading_slot(DeviceReading::HOT_WATER_TOP_TEMPERATURE), 50.0F);
  hub.trigger_device_update("ABC123", dev, /*cache_device=*/true);
  const int published = entity.publish_count_;

  readings.water_c = 13.0F;
  test::store_water_heater_values(dev, readings);
  hub.trigger_device_update("ABC123", dev, /*cache_device=*/true);
  EXPECT_EQ(entity.publish_count_, published) << "the main probe is not what the card shows";

  dev.reading_values.store(reading_slot(DeviceReading::HOT_WATER_TOP_TEMPERATURE), 49.0F);
  hub.trigger_device_update("ABC123", dev, /*cache_device=*/true);
  EXPECT_EQ(entity.publish_count_, published + 1);
  EXPECT_FLOAT_EQ(entity.get_current_temperature(), 49.0F);
}

TEST(PlatformWaterHeater, AutomaticModeShowsNoTargetAndManualShowsTheReadOne) {
  MockHubWaterHeater hub;
  IOHomeWaterHeater entity;
  bind_water_heater(entity, hub);

  // In AUTO the heater still answers a main parameter (60 C), but it chooses its own target.
  test::WaterHeaterValues readings;
  readings.target_c = 60.0F;
  readings.mode = static_cast<int16_t>(DhwMode::AUTO);
  publish(hub, readings);
  EXPECT_EQ(entity.get_mode(), WATER_HEATER_MODE_ECO);
  EXPECT_TRUE(std::isnan(entity.get_target_temperature()));

  // Manual: the mode write's status read brings the heater's manual target.
  readings.mode = static_cast<int16_t>(DhwMode::MANUAL_ECO_ON);
  readings.target_c = 54.0F;
  publish(hub, readings);
  EXPECT_FLOAT_EQ(entity.get_target_temperature(), 54.0F);

  // Back to AUTO: unknown again, even though the reading still holds a value.
  const int published = entity.publish_count_;
  readings.mode = static_cast<int16_t>(DhwMode::AUTO);
  publish(hub, readings);
  EXPECT_TRUE(std::isnan(entity.get_target_temperature()));
  EXPECT_EQ(entity.publish_count_, published + 1);

  // Manual again with the same reading: the target comes back.
  readings.mode = static_cast<int16_t>(DhwMode::MANUAL_ECO_OFF);
  publish(hub, readings);
  EXPECT_FLOAT_EQ(entity.get_target_temperature(), 54.0F);
}

TEST(PlatformWaterHeater, ACalypsoSplitShowsItsStepInAManualModeItsFixedTargetInAutomaticModeAndNoneAway) {
  // The target is the status main parameter in a manual mode. In automatic mode the heater repeats its last manual
  // step there but heats to a fixed 55 C, and away it shows none (issue #308).
  MockHubWaterHeater hub;
  IOHomeWaterHeater entity;
  entity.set_device_model(DeviceModel::CALYPSO_SPLIT);
  bind_water_heater(entity, hub);

  test::WaterHeaterValues readings;
  readings.target_c = 50.0F;
  readings.mode = static_cast<int16_t>(DhwMode::MANUAL_ECO_ON);
  publish(hub, readings);
  EXPECT_FLOAT_EQ(entity.get_target_temperature(), 50.0F);

  readings.mode = static_cast<int16_t>(DhwMode::AUTO);
  publish(hub, readings);
  EXPECT_FLOAT_EQ(entity.get_target_temperature(), 55.0F) << "automatic mode, the last manual step 50 C repeated";
  readings.target_c = NAN;  // the main parameter CAE6, which is no step
  publish(hub, readings);
  EXPECT_FLOAT_EQ(entity.get_target_temperature(), 55.0F) << "automatic mode after anti-legionella was switched on";
  readings.away = 1;
  publish(hub, readings);
  EXPECT_TRUE(std::isnan(entity.get_target_temperature())) << "away in automatic mode";
  readings.away = 0;

  readings.mode = static_cast<int16_t>(DhwMode::MANUAL_ECO_OFF);
  readings.target_c = 55.0F;
  readings.away = 1;
  publish(hub, readings);
  EXPECT_TRUE(std::isnan(entity.get_target_temperature())) << "away";

  readings.away = 0;
  publish(hub, readings);
  EXPECT_FLOAT_EQ(entity.get_target_temperature(), 55.0F);
}

TEST(PlatformWaterHeater, UpdatesForAnotherDeviceAreIgnored) {
  MockHubWaterHeater hub;
  IOHomeWaterHeater entity;
  bind_water_heater(entity, hub);
  DeviceConfig other;
  other.type = DeviceType::DOMESTIC_HOT_WATER;
  other.entity_class = DeviceCapabilityClass::WATER_HEATER;
  hub.add_device("DEF456", other);
  IoDevice dev = *hub.get_device("DEF456");
  test::seed_water_heater(dev, {.water_c = 40.0F});
  hub.trigger_device_update("DEF456", dev, true);
  EXPECT_TRUE(std::isnan(entity.get_current_temperature()));
}

// === Control: the request the entity builds ===

namespace {

/// The one request the entity queued, after a call.
const HeaterWriteRequest &only_request(const MockHubWaterHeater &hub) {
  EXPECT_EQ(hub.heater_writes.size(), 1u);
  return hub.heater_writes.back();
}

/// The steps of a request as (reading, value) pairs, for a comparison of the whole order.
std::vector<std::pair<ReadingRef, float>> written_readings(const HeaterWriteRequest &request) {
  std::vector<std::pair<ReadingRef, float>> out;
  for (const HeaterWriteStep &step : request.steps)
    out.emplace_back(std::get<ReadingRef>(step.target), step.value);
  return out;
}

}  // namespace

TEST(PlatformWaterHeater, ACallQueuesOneRequestWithAStepForEachFieldInTheOrderModeAwayTarget) {
  MockHubWaterHeater hub;
  IOHomeWaterHeater entity;
  bind_water_heater(entity, hub);

  auto call = entity.make_call();
  call.set_target_temperature(54.0F);  // set first on purpose: the order is the entity's, not the call's
  call.set_away(false);
  call.set_mode(WATER_HEATER_MODE_HEAT_PUMP);
  call.perform();

  const HeaterWriteRequest &request = only_request(hub);
  EXPECT_EQ(request.device_id, "ABC123");
  const std::vector<std::pair<ReadingRef, float>> expected = {
      {DeviceReading::HOT_WATER_MODE, static_cast<float>(DhwMode::MANUAL_ECO_ON)},
      {DeviceReading::HOT_WATER_AWAY, 0.0F},
      {DeviceReading::HOT_WATER_TARGET, 54.0F},
  };
  EXPECT_EQ(written_readings(request), expected);
}

TEST(PlatformWaterHeater, OnlyTheTargetStepCarriesTheConditionThatTheHeaterTakesATarget) {
  MockHubWaterHeater hub;
  IOHomeWaterHeater entity;
  bind_water_heater(entity, hub);

  auto call = entity.make_call();
  call.set_mode(WATER_HEATER_MODE_HEAT_PUMP);
  call.set_away(true);
  call.set_target_temperature(54.0F);
  call.perform();

  const HeaterWriteRequest &request = only_request(hub);
  ASSERT_EQ(request.steps.size(), 3u);
  EXPECT_EQ(request.steps[0].condition, HeaterWriteCondition::ALWAYS);
  EXPECT_EQ(request.steps[1].condition, HeaterWriteCondition::ALWAYS);
  EXPECT_EQ(request.steps[2].condition, HeaterWriteCondition::WATER_HEATER_TAKES_TARGET);
  EXPECT_EQ(request.flag_written(DeviceReading::HOT_WATER_AWAY), std::optional<bool>{true})
      << "the controller judges the target on the away this request asks for";
}

TEST(PlatformWaterHeater, EachHomeAssistantModeWritesTheMatchingHeaterMode) {
  const std::pair<WaterHeaterMode, DhwMode> expected[] = {
      {WATER_HEATER_MODE_ECO, DhwMode::AUTO},
      {WATER_HEATER_MODE_HEAT_PUMP, DhwMode::MANUAL_ECO_ON},
      {WATER_HEATER_MODE_PERFORMANCE, DhwMode::MANUAL_ECO_OFF},
  };
  for (const auto &[ha_mode, heater_mode] : expected) {
    MockHubWaterHeater hub;
    IOHomeWaterHeater entity;
    bind_water_heater(entity, hub);
    auto call = entity.make_call();
    call.set_mode(ha_mode);
    call.perform();
    const HeaterWriteRequest &request = only_request(hub);
    ASSERT_EQ(request.steps.size(), 1u) << static_cast<unsigned>(ha_mode);
    EXPECT_EQ(std::get<ReadingRef>(request.steps[0].target), DeviceReading::HOT_WATER_MODE);
    EXPECT_FLOAT_EQ(request.steps[0].value, static_cast<float>(heater_mode)) << static_cast<unsigned>(ha_mode);
  }
}

TEST(PlatformWaterHeater, AModeTheHeaterDoesNotOfferQueuesNothing) {
  MockHubWaterHeater hub;
  IOHomeWaterHeater entity;
  bind_water_heater(entity, hub);
  auto call = entity.make_call();
  call.set_mode(WATER_HEATER_MODE_OFF);
  call.perform();
  EXPECT_TRUE(hub.heater_writes.empty());

  // A direct control() that skips the traits check is refused by the mapping too.
  WaterHeaterCall direct(&entity);
  direct.set_mode(WATER_HEATER_MODE_GAS);
  entity.control(direct);
  EXPECT_TRUE(hub.heater_writes.empty());
}

TEST(PlatformWaterHeater, AModeTheHeaterDoesNotOfferLeavesTheOtherFieldsOfTheCallQueued) {
  MockHubWaterHeater hub;
  IOHomeWaterHeater entity;
  bind_water_heater(entity, hub);
  WaterHeaterCall direct(&entity);
  direct.set_mode(WATER_HEATER_MODE_GAS);
  direct.set_away(true);
  entity.control(direct);

  const std::vector<std::pair<ReadingRef, float>> expected = {{DeviceReading::HOT_WATER_AWAY, 1.0F}};
  EXPECT_EQ(written_readings(only_request(hub)), expected);
}

TEST(PlatformWaterHeater, ACallThatSetsNothingQueuesNothing) {
  MockHubWaterHeater hub;
  IOHomeWaterHeater entity;
  bind_water_heater(entity, hub);
  auto call = entity.make_call();
  call.perform();
  EXPECT_TRUE(hub.heater_writes.empty());
}

TEST(PlatformWaterHeater, ControlReturnsAtOnceAndShowsNothingUntilTheHeaterAccepted) {
  MockHubWaterHeater hub;
  IOHomeWaterHeater entity;
  bind_water_heater(entity, hub);
  const int published_before = entity.publish_count_;

  auto call = entity.make_call();
  call.set_mode(WATER_HEATER_MODE_HEAT_PUMP);
  call.set_target_temperature(55.0F);
  call.perform();

  EXPECT_EQ(entity.get_mode(), WATER_HEATER_MODE_OFF) << "the entity's initial state, untouched";
  EXPECT_TRUE(std::isnan(entity.get_target_temperature()));
  EXPECT_EQ(entity.publish_count_, published_before);
}

// === Control: what the entity shows for each report ===

TEST(PlatformWaterHeater, BeforeAnyReadingAnAcceptedModeAndTargetShowTheCommandAndPublishOnce) {
  MockHubWaterHeater hub;
  IOHomeWaterHeater entity;
  bind_water_heater(entity, hub);
  const int published_before = entity.publish_count_;

  auto call = entity.make_call();
  call.set_mode(WATER_HEATER_MODE_HEAT_PUMP);
  call.set_target_temperature(55.0F);
  call.perform();
  hub.report_heater_step(1, 0);
  hub.report_heater_step_over(1, 0);
  EXPECT_EQ(entity.get_mode(), WATER_HEATER_MODE_HEAT_PUMP);
  EXPECT_EQ(entity.publish_count_, published_before) << "published once, at the end of the request";
  hub.report_heater_step(1, 1);
  hub.report_heater_step_over(1, 1);
  hub.report_heater_write({.ticket = 1, .kind = HeaterWriteReportKind::DONE});

  EXPECT_FLOAT_EQ(entity.get_target_temperature(), 55.0F);
  EXPECT_EQ(entity.publish_count_, published_before + 1);
}

TEST(PlatformWaterHeater, TwoQuickCommandsAreBothFollowedAndBothShownBeforeTheFirstReading) {
  MockHubWaterHeater hub;
  IOHomeWaterHeater entity;
  bind_water_heater(entity, hub);
  const int published_before = entity.publish_count_;

  auto mode_call = entity.make_call();
  mode_call.set_mode(WATER_HEATER_MODE_HEAT_PUMP);
  mode_call.perform();
  auto target_call = entity.make_call();
  target_call.set_target_temperature(55.0F);
  target_call.perform();
  ASSERT_EQ(hub.heater_writes.size(), 2u) << "the target does not replace the waiting mode: two requests live";

  hub.finish_heater_write({HeaterWriteStepResult::ACCEPTED}, 1);
  EXPECT_EQ(entity.get_mode(), WATER_HEATER_MODE_HEAT_PUMP);
  EXPECT_EQ(entity.publish_count_, published_before + 1) << "published at the end of the first request";
  hub.finish_heater_write({HeaterWriteStepResult::ACCEPTED}, 2);

  EXPECT_FLOAT_EQ(entity.get_target_temperature(), 55.0F) << "the second request is followed too";
  EXPECT_EQ(entity.publish_count_, published_before + 2);
}

TEST(PlatformWaterHeater, ARequestReplacedInTheQueueEndsAndTheOthersAreStillFollowed) {
  MockHubWaterHeater hub;
  IOHomeWaterHeater entity;
  bind_water_heater(entity, hub);

  auto mode_call = entity.make_call();
  mode_call.set_mode(WATER_HEATER_MODE_HEAT_PUMP);
  mode_call.perform();  // request 1
  auto target_call = entity.make_call();
  target_call.set_target_temperature(55.0F);
  target_call.perform();  // request 2
  auto newer_target_call = entity.make_call();
  newer_target_call.set_target_temperature(50.0F);
  newer_target_call.perform();  // request 3: the hub replaces request 2 and reports it dropped
  hub.report_heater_write({.ticket = 2, .kind = HeaterWriteReportKind::DROPPED});
  EXPECT_TRUE(std::isnan(entity.get_target_temperature())) << "the dropped request showed nothing";

  hub.finish_heater_write({HeaterWriteStepResult::ACCEPTED}, 1);
  EXPECT_EQ(entity.get_mode(), WATER_HEATER_MODE_HEAT_PUMP) << "the request that stayed is still followed";
  hub.finish_heater_write({HeaterWriteStepResult::ACCEPTED}, 3);
  EXPECT_FLOAT_EQ(entity.get_target_temperature(), 50.0F) << "shown from the report of the newer request";
}

TEST(PlatformWaterHeater, AfterAReadingAnAcceptedWriteShowsNothingAndTheReadBackDecides) {
  MockHubWaterHeater hub;
  IOHomeWaterHeater entity;
  bind_water_heater(entity, hub);
  test::WaterHeaterValues readings;
  readings.target_c = 60.0F;
  readings.mode = static_cast<int16_t>(DhwMode::AUTO);  // the heater did not take the new mode
  publish(hub, readings);
  const int published_before = entity.publish_count_;

  auto call = entity.make_call();
  call.set_mode(WATER_HEATER_MODE_PERFORMANCE);
  call.set_target_temperature(50.0F);
  call.perform();
  hub.finish_heater_write({HeaterWriteStepResult::ACCEPTED, HeaterWriteStepResult::ACCEPTED});

  EXPECT_EQ(entity.get_mode(), WATER_HEATER_MODE_ECO) << "the read-back wins over the command";
  EXPECT_TRUE(std::isnan(entity.get_target_temperature())) << "automatic mode shows no target";
  EXPECT_EQ(entity.publish_count_, published_before) << "nothing was shown, so nothing is published";
}

TEST(PlatformWaterHeater, AStepTheHeaterDidNotAcceptShowsNothing) {
  MockHubWaterHeater hub;
  IOHomeWaterHeater entity;
  bind_water_heater(entity, hub);
  const int published_before = entity.publish_count_;

  auto call = entity.make_call();
  call.set_mode(WATER_HEATER_MODE_ECO);
  call.set_target_temperature(55.0F);
  call.perform();
  hub.finish_heater_write({HeaterWriteStepResult::NOT_ACKNOWLEDGED, HeaterWriteStepResult::NOT_ACKNOWLEDGED});

  EXPECT_EQ(entity.get_mode(), WATER_HEATER_MODE_OFF);
  EXPECT_TRUE(std::isnan(entity.get_target_temperature()));
  EXPECT_EQ(entity.publish_count_, published_before);
}

TEST(PlatformWaterHeater, ATargetThatWasNotSentIsNotShownAndTheAcceptedModeIs) {
  MockHubWaterHeater hub;
  IOHomeWaterHeater entity;
  bind_water_heater(entity, hub);

  auto call = entity.make_call();
  call.set_mode(WATER_HEATER_MODE_ECO);
  call.set_target_temperature(55.0F);
  call.perform();
  hub.report_heater_step(1, 0);
  hub.report_heater_step_over(1, 0);
  hub.report_heater_step(1, 1, HeaterWriteStepResult::NOT_SENT);
  hub.report_heater_step_over(1, 1, HeaterWriteStepResult::NOT_SENT);
  hub.report_heater_write({.ticket = 1, .kind = HeaterWriteReportKind::DONE});

  EXPECT_EQ(entity.get_mode(), WATER_HEATER_MODE_ECO);
  EXPECT_TRUE(std::isnan(entity.get_target_temperature()));
}

TEST(PlatformWaterHeater, AwayIsNeverShownFromTheCommandAlone) {
  MockHubWaterHeater hub;  // the heater reports nothing back
  IOHomeWaterHeater entity;
  bind_water_heater(entity, hub);
  const int published_before = entity.publish_count_;

  auto call = entity.make_call();
  call.set_away(true);
  call.perform();
  hub.finish_heater_write({HeaterWriteStepResult::ACCEPTED});

  EXPECT_FALSE(entity.is_away());
  EXPECT_EQ(entity.publish_count_, published_before);
}

TEST(PlatformWaterHeater, AwayIsShownFromTheHeatersReportOnceTheWriteIsAccepted) {
  MockHubWaterHeater hub;
  IOHomeWaterHeater entity;
  bind_water_heater(entity, hub);

  auto call = entity.make_call();
  call.set_away(true);
  call.perform();
  EXPECT_FALSE(entity.is_away());

  test::WaterHeaterValues readings;
  readings.away = 1;
  publish(hub, readings);  // the hub's status read stores what the heater reports
  hub.finish_heater_write({HeaterWriteStepResult::ACCEPTED});
  EXPECT_TRUE(entity.is_away()) << "FP16 reported it";
}

TEST(PlatformWaterHeater, ARequestThatWasDroppedShowsNothingAndPublishesNothing) {
  MockHubWaterHeater hub;
  IOHomeWaterHeater entity;
  bind_water_heater(entity, hub);
  const int published_before = entity.publish_count_;

  auto first = entity.make_call();
  first.set_target_temperature(50.0F);
  first.perform();
  auto second = entity.make_call();
  second.set_target_temperature(52.0F);
  second.perform();
  ASSERT_EQ(hub.heater_writes.size(), 2u);
  hub.report_heater_write({.ticket = 1, .kind = HeaterWriteReportKind::DROPPED});
  EXPECT_EQ(entity.publish_count_, published_before);

  hub.finish_heater_write({HeaterWriteStepResult::ACCEPTED});  // the newer request, ticket 2
  EXPECT_FLOAT_EQ(entity.get_target_temperature(), 52.0F) << "only the newest request shows its value";
  EXPECT_EQ(entity.publish_count_, published_before + 1);
}

TEST(PlatformWaterHeater, ARequestDroppedWhileAnotherRunsLeavesThatOnesPublishToItsEnd) {
  MockHubWaterHeater hub;
  IOHomeWaterHeater entity;
  bind_water_heater(entity, hub);
  const int published_before = entity.publish_count_;

  auto mode_call = entity.make_call();
  mode_call.set_mode(WATER_HEATER_MODE_HEAT_PUMP);
  mode_call.perform();  // request 1
  auto target_call = entity.make_call();
  target_call.set_target_temperature(55.0F);
  target_call.perform();  // request 2
  hub.report_heater_step(1, 0);
  // An automation on a state request 1 showed queues request 3, which replaces request 2 in the hub's queue.
  auto newer_target_call = entity.make_call();
  newer_target_call.set_target_temperature(50.0F);
  newer_target_call.perform();
  hub.report_heater_write({.ticket = 2, .kind = HeaterWriteReportKind::DROPPED});

  EXPECT_EQ(entity.publish_count_, published_before) << "the dropped request showed nothing; request 1 is not over";
  hub.report_heater_step_over(1, 0);
  hub.report_heater_write({.ticket = 1, .kind = HeaterWriteReportKind::DONE});
  EXPECT_EQ(entity.publish_count_, published_before + 1) << "one publish for request 1, at its end";
  EXPECT_EQ(entity.get_mode(), WATER_HEATER_MODE_HEAT_PUMP);
}

TEST(PlatformWaterHeater, ARequestThatEndsWithoutAStepReportLeavesTheEntityUnchanged) {
  MockHubWaterHeater hub;
  IOHomeWaterHeater entity;
  bind_water_heater(entity, hub);
  const int published_before = entity.publish_count_;

  auto call = entity.make_call();
  call.set_target_temperature(50.0F);
  call.perform();
  hub.report_heater_write({.ticket = 1, .kind = HeaterWriteReportKind::DROPPED});

  EXPECT_TRUE(std::isnan(entity.get_target_temperature()));
  EXPECT_EQ(entity.publish_count_, published_before);
}

// === Away mode ===

TEST(PlatformWaterHeater, AwayFollowsTheHeatersReportAndPublishesOnlyAChange) {
  MockHubWaterHeater hub;
  IOHomeWaterHeater entity;
  bind_water_heater(entity, hub);
  test::WaterHeaterValues readings;
  readings.away = 1;  // a holiday set on the display
  const int before = entity.publish_count_;
  publish(hub, readings);
  EXPECT_TRUE(entity.is_away());
  EXPECT_EQ(entity.publish_count_, before + 1);

  publish(hub, readings);
  EXPECT_EQ(entity.publish_count_, before + 1) << "the same report publishes nothing";

  readings.away = 0;  // the holiday ended
  publish(hub, readings);
  EXPECT_FALSE(entity.is_away());
  EXPECT_EQ(entity.publish_count_, before + 2);
}

TEST(PlatformWaterHeater, AwayShowsNoTargetAndTheTargetComesBackAfterIt) {
  MockHubWaterHeater hub;
  IOHomeWaterHeater entity;
  bind_water_heater(entity, hub);
  test::WaterHeaterValues readings;
  readings.mode = static_cast<int16_t>(DhwMode::MANUAL_ECO_ON);
  readings.target_c = 54.0F;
  publish(hub, readings);
  ASSERT_FLOAT_EQ(entity.get_target_temperature(), 54.0F);

  // During a holiday the heater reports main parameter 0, which decodes as the bottom of the range (issue #198).
  readings.away = 1;
  readings.target_c = 20.0F;
  publish(hub, readings);
  EXPECT_TRUE(std::isnan(entity.get_target_temperature())) << "20 C while away is no target";

  readings.away = 0;
  readings.target_c = 54.0F;
  publish(hub, readings);
  EXPECT_FLOAT_EQ(entity.get_target_temperature(), 54.0F);
}

// === Companions ===

TEST(PlatformWaterHeater, EnergyIsPublishedInKilowattHoursOnceRead) {
  MockHubWaterHeater hub;
  IOHomeWaterHeater entity;
  bind_water_heater(entity, hub);
  IOHomeDeviceReadingSensor energy;
  energy.set_reading(DeviceReading::HOT_WATER_ENERGY);
  energy.set_parent(&hub);
  energy.set_device_id("ABC123");
  energy.setup();
  EXPECT_TRUE(std::isnan(energy.state)) << "nothing before the first read";

  test::WaterHeaterValues readings;
  readings.energy_kwh = 1831.746F;
  publish(hub, readings);
  EXPECT_FLOAT_EQ(energy.state, 1831.746F);
}

TEST(PlatformWaterHeater, EachBinaryCompanionShowsItsReadingAndNothingBeforeIt) {
  MockHubWaterHeater hub;
  IOHomeWaterHeater entity;
  bind_water_heater(entity, hub);
  IOHomeDeviceReadingBinarySensor heat_pump;
  IOHomeDeviceReadingBinarySensor backup;
  heat_pump.set_reading(DeviceReading::HOT_WATER_HEAT_PUMP);
  backup.set_reading(DeviceReading::HOT_WATER_ELECTRIC_BACKUP);
  for (IOHomeDeviceReadingBinarySensor *sensor : {&heat_pump, &backup}) {
    sensor->set_parent(&hub);
    sensor->set_device_id("ABC123");
    sensor->setup();
    EXPECT_FALSE(sensor->has_state());
  }

  // The reporter's heat-pump-only state: heating, element off.
  test::WaterHeaterValues readings;
  readings.heat_pump = 1;
  readings.element = 0;
  publish(hub, readings);
  EXPECT_TRUE(heat_pump.has_state());
  EXPECT_TRUE(heat_pump.state);
  EXPECT_TRUE(backup.has_state());
  EXPECT_FALSE(backup.state);

  readings.element = 1;
  publish(hub, readings);
  EXPECT_TRUE(backup.state);
}

TEST(PlatformWaterHeater, HeatingSourceNamesWhatHeatsAndShowsNothingBeforeTheReading) {
  MockHubWaterHeater hub;
  IOHomeWaterHeater entity;
  bind_water_heater(entity, hub);
  IOHomeDhwHeatingSourceSensor source;
  source.set_parent(&hub);
  source.set_device_id("ABC123");
  source.setup();
  EXPECT_TRUE(source.state.empty()) << "nothing before the first read";

  test::WaterHeaterValues readings;
  readings.mode = static_cast<int16_t>(DhwMode::AUTO);
  publish(hub, readings);
  EXPECT_TRUE(source.state.empty()) << "a reading of something else is no heating state";

  readings.heat_pump = 1;
  readings.element = 0;
  publish(hub, readings);
  EXPECT_EQ(source.state, "heat pump");
  readings.element = 1;
  publish(hub, readings);
  EXPECT_EQ(source.state, "heat pump and electric backup");
  readings.heat_pump = 0;
  publish(hub, readings);
  EXPECT_EQ(source.state, "electric backup");
  readings.element = 0;
  publish(hub, readings);
  EXPECT_EQ(source.state, "idle");
}

// === The dates of a dated absence (ADR 0161) ===

TEST(PlatformWaterHeater, TheAbsenceDatesShowFromTheProgrammingToTheEndAndAreEmptyOtherwise) {
  MockHubWaterHeater hub;
  IOHomeWaterHeater entity;
  entity.set_device_model(DeviceModel::ELECTRIC_WATER_HEATER);
  bind_water_heater(entity, hub);
  IOHomeDhwAbsenceDateSensor start;
  IOHomeDhwAbsenceDateSensor end;
  end.set_end(true);
  for (IOHomeDhwAbsenceDateSensor *sensor : {&start, &end}) {
    sensor->set_parent(&hub);
    sensor->set_device_id("ABC123");
    sensor->setup();
    EXPECT_FALSE(sensor->has_state()) << "the flag has not been read";
  }

  const auto publish_absence = [&](int16_t flag, const std::optional<DhwAbsenceWindow> &window) {
    IoDevice dev = *hub.get_device("ABC123");
    test::WaterHeaterValues readings;
    readings.away = flag;
    test::store_water_heater_values(dev, readings);
    dev.dhw_absence = window;
    hub.trigger_device_update("ABC123", dev, /*cache_device=*/true);
  };
  const DhwAbsenceWindow window{.start = {.year = 2026, .month = 12, .day = 13, .hour = 14, .minute = 25},
                                .end = {.year = 2026, .month = 12, .day = 13, .hour = 14, .minute = 35}};
  for (const uint8_t flag : {DHW_AWAY_FLAG_DATED, DHW_AWAY_FLAG_ON}) {
    publish_absence(flag, window);
    EXPECT_EQ(start.state, "2026-12-13 14:25:00") << "flag " << static_cast<int>(flag);
    EXPECT_EQ(end.state, "2026-12-13 14:35:00") << "flag " << static_cast<int>(flag);
  }
  publish_absence(DHW_AWAY_FLAG_ON, std::nullopt);
  EXPECT_EQ(end.state, "") << "an absence with no end";
  publish_absence(0, window);
  EXPECT_EQ(start.state, "") << "over";
}

// === Boost switch ===

TEST(PlatformDhwBoostSwitch, SetupWritesNothingAndShowsNothingBeforeTheFirstRead) {
  MockHubWaterHeater hub;
  IOHomeWaterHeater entity;
  bind_water_heater(entity, hub);
  TestableBoostSwitch sw;
  bind_boost(sw, hub);

  EXPECT_TRUE(hub.heater_writes.empty()) << "a reboot must not end a running boost";
  EXPECT_FALSE(sw.get_state());
}

TEST(PlatformDhwBoostSwitch, FollowsTheOperatingModeReading) {
  MockHubWaterHeater hub;
  IOHomeWaterHeater entity;
  bind_water_heater(entity, hub);
  TestableBoostSwitch sw;
  bind_boost(sw, hub);

  test::WaterHeaterValues readings;
  readings.boost = 1;
  publish(hub, readings);
  EXPECT_TRUE(sw.get_state());
  readings.boost = 0;
  publish(hub, readings);
  EXPECT_FALSE(sw.get_state());
  EXPECT_TRUE(hub.heater_writes.empty()) << "showing a reading writes nothing";
}

TEST(PlatformDhwBoostSwitch, AWriteQueuesTheBoostReadingAndTheReadBackIsShown) {
  MockHubWaterHeater hub;
  IOHomeWaterHeater entity;
  bind_water_heater(entity, hub);
  TestableBoostSwitch sw;
  bind_boost(sw, hub);

  sw.trigger_write(true);
  ASSERT_EQ(hub.heater_writes.size(), 1u);
  EXPECT_EQ(hub.heater_writes[0].device_id, "ABC123");
  ASSERT_EQ(hub.heater_writes[0].steps.size(), 1u);
  EXPECT_EQ(std::get<ReadingRef>(hub.heater_writes[0].steps[0].target), DeviceReading::HOT_WATER_BOOST);
  EXPECT_FLOAT_EQ(hub.heater_writes[0].steps[0].value, 1.0F);
  EXPECT_FALSE(sw.get_state()) << "nothing is shown before the heater has accepted the write";

  test::WaterHeaterValues readings;
  readings.boost = 1;
  publish(hub, readings);  // the hub's status read stores what the heater reports
  hub.finish_heater_write({HeaterWriteStepResult::ACCEPTED});
  EXPECT_TRUE(sw.get_state()) << "shown from the read-back";

  sw.trigger_write(false);  // the heater kept its boost
  ASSERT_EQ(hub.heater_writes.size(), 2u);
  EXPECT_FLOAT_EQ(hub.heater_writes[1].steps[0].value, 0.0F);
  hub.finish_heater_write({HeaterWriteStepResult::ACCEPTED});
  EXPECT_TRUE(sw.get_state()) << "the heater's answer wins over the command";
}

TEST(PlatformDhwBoostSwitch, AnUnacknowledgedWriteIsLoggedAndNotShown) {
  MockHubWaterHeater hub;
  IOHomeWaterHeater entity;
  bind_water_heater(entity, hub);
  TestableBoostSwitch sw;
  bind_boost(sw, hub);
  test::LogCapture log;

  sw.trigger_write(true);
  hub.finish_heater_write({HeaterWriteStepResult::NOT_ACKNOWLEDGED});

  EXPECT_EQ(log.count('W'), 1u);
  EXPECT_FALSE(sw.get_state());
}

TEST(PlatformWaterHeater, TheModelNameSensorAsksForTheNameAndShowsItOnceRead) {
  MockHubWaterHeater hub;
  IOHomeWaterHeater entity;
  entity.set_device_model(DeviceModel::ELECTRIC_WATER_HEATER);
  bind_water_heater(entity, hub);
  IOHomeDhwModelNameSensor model;
  model.set_parent(&hub);
  model.set_device_id("ABC123");
  model.setup();
  EXPECT_FALSE(model.has_state()) << "not read yet";
  EXPECT_EQ(hub.model_names, (std::vector<std::string>{"ABC123"}));

  IoDevice dev = *hub.get_device("ABC123");
  dev.model_checked = true;
  dev.reported_model_name = "MALICIO";
  hub.trigger_device_update("ABC123", dev, /*cache_device=*/true);
  EXPECT_EQ(model.state, "MALICIO");
}
