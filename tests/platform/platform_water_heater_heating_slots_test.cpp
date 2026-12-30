/// @file platform_water_heater_heating_slots_test.cpp
/// @brief The heating slots text entity (platform_water_heater.h, ADR 0168): it asks the hub to read the slots, shows
/// what the heater holds, judges a typed text before queueing it and shows the heater's value, never the typed one.

#include "platform_water_heater.h"
#include "hub_port_doubles.h"

#include <gtest/gtest.h>

#include <string>
#include <variant>

using namespace esphome::home_io_control;

namespace {

/// A hub whose heater shows only what it answers; the requested values have their own suite
/// (platform_requested_state_test.cpp).
class MockHub : public test::DevicePortDouble, public test::HeatingPortDouble {
 public:
  MockHub() { this->confirmed_states_only = true; }
};

constexpr HeatingSlots HELD{.first = {.start = {22, 0}, .end = {10, 0}}, .second = {.start = {16, 0}, .end = {18, 0}}};

void bind(IOHomeHeatingSlotsText &entity, MockHub &hub, DeviceModel model = DeviceModel::NONE) {
  DeviceConfig config;
  config.type = DeviceType::DOMESTIC_HOT_WATER;
  config.model = model;
  config.entity_class = DeviceCapabilityClass::WATER_HEATER;
  hub.add_device("ABC123", config);
  entity.set_parent(&hub);
  entity.set_device_id("ABC123");
  entity.setup();
}

void publish_slots(MockHub &hub, const std::optional<HeatingSlots> &slots, uint8_t product_total_min_h = 0) {
  IoDevice dev = *hub.get_device("ABC123");
  dev.heating_slots = slots;
  dev.product_slots_total_min_h = product_total_min_h;
  hub.trigger_device_update("ABC123", dev, /*cache_device=*/true);
}

}  // namespace

TEST(PlatformWaterHeaterHeatingSlots, TheEntityAsksTheHubToReadTheSlots) {
  MockHub hub;
  IOHomeHeatingSlotsText entity;
  bind(entity, hub);
  EXPECT_EQ(hub.heating_slots_enabled, std::vector<std::string>{"ABC123"});
}

TEST(PlatformWaterHeaterHeatingSlots, ItHasNoStateUntilTheHeaterHasAnswered) {
  MockHub hub;
  IOHomeHeatingSlotsText entity;
  bind(entity, hub);
  publish_slots(hub, std::nullopt);
  EXPECT_FALSE(entity.has_state());
}

TEST(PlatformWaterHeaterHeatingSlots, ItShowsTheHeldSlotsAndNoTextAgainWhenTheyAreCleared) {
  MockHub hub;
  IOHomeHeatingSlotsText entity;
  bind(entity, hub);

  publish_slots(hub, HELD);
  EXPECT_EQ(entity.state, "22:00-10:00, 16:00-18:00");

  publish_slots(hub, std::nullopt);
  EXPECT_EQ(entity.state, "") << "slots that are no slots are not shown as the old ones";
}

TEST(PlatformWaterHeaterHeatingSlots, AValidTextIsQueuedAsOneWriteWithAReadBackAndNothingIsShownYet) {
  MockHub hub;
  IOHomeHeatingSlotsText entity;
  bind(entity, hub);
  publish_slots(hub, HELD);

  entity.control("23:00-11:00, 15:00-17:00");

  ASSERT_EQ(hub.heater_writes.size(), 1U);
  ASSERT_EQ(hub.heater_writes[0].steps.size(), 1U);
  const auto *slots = std::get_if<HeatingSlots>(&hub.heater_writes[0].steps[0].target);
  ASSERT_NE(slots, nullptr);
  EXPECT_EQ(format_heating_slots(*slots), "23:00-11:00, 15:00-17:00");
  EXPECT_TRUE(hub.heater_writes[0].steps[0].read_back);
  EXPECT_EQ(entity.state, "22:00-10:00, 16:00-18:00") << "the typed text is not shown, only what is read back";
}

TEST(PlatformWaterHeaterHeatingSlots, ARefusedTextSendsNothingAndShowsTheHeldOneAgain) {
  MockHub hub;
  IOHomeHeatingSlotsText entity;
  bind(entity, hub);
  publish_slots(hub, HELD);

  entity.control("22:00-23:00, 16:00-18:00");  // the first slot is one hour
  entity.control("not a time");

  EXPECT_TRUE(hub.heater_writes.empty());
  EXPECT_EQ(entity.state, "22:00-10:00, 16:00-18:00");
}

TEST(PlatformWaterHeaterHeatingSlots, ATextIsJudgedByTheLimitsOfTheHeatersModel) {
  MockHub hub;
  IOHomeHeatingSlotsText entity;
  bind(entity, hub, DeviceModel::CALYPSO_SPLIT);
  publish_slots(hub, HELD);

  entity.control("23:00-12:00, off");  // 13 hours; the general limit is 14
  EXPECT_TRUE(hub.heater_writes.empty());
  entity.control("23:00-11:00, off");
  EXPECT_EQ(hub.heater_writes.size(), 1U);
}

TEST(PlatformWaterHeaterHeatingSlots, ARecognisedProductRaisesTheTotalAndAnUnansweredHeaterKeepsTheGeneralLimit) {
  MockHub hub;
  IOHomeHeatingSlotsText entity;
  bind(entity, hub);

  publish_slots(hub, HELD);                    // the heater has not answered its product number
  entity.control("00:00-08:00, 14:00-17:00");  // 11 hours
  EXPECT_EQ(hub.heater_writes.size(), 1U) << "8 hours is the limit before the answer";

  hub.heater_writes.clear();
  publish_slots(hub, HELD, /*product_total_min_h=*/12);
  entity.control("00:00-08:00, 14:00-17:00");
  EXPECT_TRUE(hub.heater_writes.empty()) << "11 hours is under the 12 of the recognised product";
  entity.control("00:00-08:00, 14:00-18:00");
  EXPECT_EQ(hub.heater_writes.size(), 1U);
}

TEST(PlatformWaterHeaterHeatingSlots, TheHeldTextTakesBackAWriteThatStillWaits) {
  MockHub hub;
  IOHomeHeatingSlotsText entity;
  bind(entity, hub);
  publish_slots(hub, HELD);

  entity.control("23:00-11:00, 15:00-17:00");
  entity.control("22:00-10:00, 16:00-18:00");

  ASSERT_EQ(hub.heater_writes.size(), 2U) << "the second request replaces the first in the hub's queue";
  EXPECT_EQ(std::get<HeatingSlots>(hub.heater_writes[1].steps[0].target), HELD);
}

TEST(PlatformWaterHeaterHeatingSlots, NothingIsQueuedBeforeTheHeaterHasAnsweredOrForTheHeldValue) {
  MockHub hub;
  IOHomeHeatingSlotsText entity;
  bind(entity, hub);

  entity.control("23:00-11:00, 15:00-17:00");
  EXPECT_TRUE(hub.heater_writes.empty()) << "no slots are held yet";

  publish_slots(hub, HELD);
  entity.control("22:00-10:00, 16:00-18:00");
  EXPECT_TRUE(hub.heater_writes.empty()) << "the heater already holds them";
}
