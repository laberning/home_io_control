/// @file radio_work_not_nested_test.cpp
/// @brief Every kind of device entity, set from inside a running radio exchange, sends no frame inside it (ADR 0141).
///
/// An ESPHome automation can run in the middle of an exchange (a `logger:` trigger on a line the exchange writes, a
/// state an exchange publishes). What it sets must not open a second exchange inside the first. The test sets each
/// entity through a real hub from the MockRadio's send hook, inside an exchange of the hub and inside a hub action's
/// exchange, and counts the frames that went out inside the hook. A second test makes sure every entity platform is
/// in the loop or named with the reason it cannot start radio work.

#include "platform_climate.h"
#include "platform_climate_controls.h"
#include "platform_cover.h"
#include "platform_cover_controls.h"
#include "platform_fan.h"
#include "platform_light.h"
#include "platform_lock.h"
#include "platform_oneway_entities.h"
#include "platform_switch.h"
#include "platform_water_heater.h"

#include "exchange_fixture.h"
#include "management_test_fixture.h"
#include "hub_rig.h"

#include <gtest/gtest.h>

#include <cstring>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>

using namespace esphome::home_io_control;
using namespace management_test;

namespace {

/// Entities whose protected control hooks the test calls.
struct TestableCover : IOHomeCover {
  using IOHomeCover::control;
};
struct TestableLock : IOHomeLock {
  using IOHomeLock::control;
};
struct TestableSwitch : IOHomeSwitch {
  using IOHomeSwitch::write_state;
};
struct TestableSettingSwitch : IOHomeHeaterSettingSwitch {
  using IOHomeHeaterSettingSwitch::write_state;
};
struct TestableSettingNumber : IOHomeHeaterSettingNumber {
  using IOHomeHeaterSettingNumber::control;
};
struct TestableSettingSelect : IOHomeHeaterSettingSelect {
  using IOHomeHeaterSettingSelect::control;
};
struct TestableBoostSwitch : IOHomeDhwBoostSwitch {
  using IOHomeDhwBoostSwitch::write_state;
};
struct TestableOneWayCover : IOHomeOneWayCover {
  using IOHomeOneWayCover::control;
};

/// One kind of device entity: how to build it on a hub and the call that sets it.
struct EntityKind {
  const char *name;
  const char *platform;  ///< The header of the entity's platform (EveryEntityPlatformIsInTheLoopOrNamedWithItsReason).
  /// Builds the entity on `hub` for the device `id` and returns the call that sets it.
  std::function<std::function<void()>(test::TestableHub &hub, const std::string &id)> build;
  /// True when the entity hands its command to the hub's queue, which must hold it afterwards.
  bool queues;
};

template<typename E> std::shared_ptr<E> bind(test::TestableHub &hub, const std::string &id, DeviceType type) {
  auto entity = std::make_shared<E>();
  entity->set_parent(&hub);
  entity->set_device_id(id);
  entity->set_device_type(type);
  entity->setup();
  return entity;
}

/// A companion of a heater: bound to a heater that exists already.
template<typename E> std::shared_ptr<E> bind_companion(test::TestableHub &hub, const std::string &id) {
  auto entity = std::make_shared<E>();
  entity->set_parent(&hub);
  entity->set_device_id(id);
  return entity;
}

const std::vector<EntityKind> &entity_kinds() {
  static const std::vector<EntityKind> kinds = {
      {"cover", "platform_cover.h",
       [](test::TestableHub &hub, const std::string &id) {
         auto cover = bind<TestableCover>(hub, id, DeviceType::ROLLER_SHUTTER);
         return [cover] {
           esphome::cover::CoverCall call(cover.get());
           call.set_position(0.25F);
           cover->control(call);
         };
       },
       true},
      {"light", "platform_light.h",
       [](test::TestableHub &hub, const std::string &id) {
         auto light = bind<IOHomeLight>(hub, id, DeviceType::LIGHT);
         auto state = std::make_shared<esphome::light::LightState>();
         light->setup_state(state.get());
         light->write_state(state.get());  // the restore write at boot, swallowed
         return [light, state] {
           state->set_current_on(true);
           light->write_state(state.get());
         };
       },
       true},
      {"switch", "platform_switch.h",
       [](test::TestableHub &hub, const std::string &id) {
         auto sw = bind<TestableSwitch>(hub, id, DeviceType::ON_OFF_SWITCH);
         return [sw] { sw->write_state(true); };
       },
       true},
      {"lock", "platform_lock.h",
       [](test::TestableHub &hub, const std::string &id) {
         auto lock = bind<TestableLock>(hub, id, DeviceType::LOCK);
         return [lock] {
           esphome::lock::LockCall call(lock.get());
           call.set_state(esphome::lock::LOCK_STATE_LOCKED);
           lock->control(call);
         };
       },
       true},
      {"fan", "platform_fan.h",
       [](test::TestableHub &hub, const std::string &id) {
         auto fan = bind<IOHomeFan>(hub, id, DeviceType::EXTERIOR_HEATING);
         return [fan] {
           auto call = fan->make_call();
           call.set_speed(50);
           call.perform();
         };
       },
       true},
      {"climate", "platform_climate.h",
       [](test::TestableHub &hub, const std::string &id) {
         auto climate = std::make_shared<IOHomeClimate>();
         climate->set_parent(&hub);
         climate->set_device_id(id);
         climate->set_device_type(DeviceType::ELECTRICAL_HEATER);
         climate->set_subtype(1);
         climate->setup();
         return [climate] {
           auto call = climate->make_call();
           call.set_mode(esphome::climate::CLIMATE_MODE_HEAT);
           call.set_target_temperature(21.0F);
           call.perform();
         };
       },
       true},
      {"water heater", "platform_water_heater.h",
       [](test::TestableHub &hub, const std::string &id) {
         auto heater = bind<IOHomeWaterHeater>(hub, id, DeviceType::DOMESTIC_HOT_WATER);
         return [heater] {
           auto call = heater->make_call();
           call.set_mode(esphome::water_heater::WATER_HEATER_MODE_PERFORMANCE);
           call.set_away(true);
           call.set_target_temperature(50.0F);
           call.perform();
         };
       },
       true},
      {"heater setting switch", "platform_climate_controls.h",
       [](test::TestableHub &hub, const std::string &id) {
         auto heater = bind<IOHomeClimate>(hub, id, DeviceType::ELECTRICAL_HEATER);
         auto sw = bind_companion<TestableSettingSwitch>(hub, id);
         sw->set_reading(DeviceReading::OPEN_WINDOW_DETECTION);
         return [heater, sw] { sw->write_state(true); };
       },
       true},
      {"heater setting number", "platform_climate_controls.h",
       [](test::TestableHub &hub, const std::string &id) {
         auto heater = bind<IOHomeClimate>(hub, id, DeviceType::ELECTRICAL_HEATER);
         auto number = bind_companion<TestableSettingNumber>(hub, id);
         number->set_reading(DeviceReading::WEATHER_MAX_TEMPERATURE);
         return [heater, number] { number->control(14.0F); };
       },
       true},
      {"heater setting select", "platform_climate_controls.h",
       [](test::TestableHub &hub, const std::string &id) {
         auto heater = bind<IOHomeClimate>(hub, id, DeviceType::ELECTRICAL_HEATER);
         auto select = bind_companion<TestableSettingSelect>(hub, id);
         select->set_reading(DeviceReading::WEATHER_CONDITION);
         return [heater, select] { select->control("cloud"); };
       },
       true},
      {"heater night light", "platform_climate_controls.h",
       [](test::TestableHub &hub, const std::string &id) {
         auto heater = bind<IOHomeClimate>(hub, id, DeviceType::ELECTRICAL_HEATER);
         auto light = bind_companion<IOHomeHeaterNightLight>(hub, id);
         auto state = std::make_shared<esphome::light::LightState>();
         light->setup_state(state.get());
         light->setup();
         light->write_state(state.get());  // the restore write at boot, swallowed
         return [heater, light, state] {
           state->remote_values.set(true);
           state->set_current_on(true);
           state->set_current_brightness(0.5F);
           light->write_state(state.get());
         };
       },
       true},
      {"water heater boost switch", "platform_water_heater.h",
       [](test::TestableHub &hub, const std::string &id) {
         auto heater = bind<IOHomeWaterHeater>(hub, id, DeviceType::DOMESTIC_HOT_WATER);
         auto sw = bind_companion<TestableBoostSwitch>(hub, id);
         return [heater, sw] { sw->write_state(true); };
       },
       true},
      {"cover command button", "platform_cover_controls.h",
       [](test::TestableHub &hub, const std::string &id) {
         auto cover = bind<TestableCover>(hub, id, DeviceType::ROLLER_SHUTTER);
         auto button = bind_companion<IOHomeCoverCommandButton>(hub, id);
         button->set_command(CoverCommand::FAVORITE);
         return [cover, button] { button->press(); };
       },
       true},
      {"one-way cover", "platform_oneway_entities.h",
       [](test::TestableHub &hub, const std::string &) {
         OneWayControllerIdentity identity{};
         identity.id = "remote";
         const uint8_t node[NODE_ID_SIZE] = {0xA0, 0x00, 0x02};
         std::memcpy(identity.node_id, node, NODE_ID_SIZE);
         std::memset(identity.system_key, 0x11, AES_KEY_SIZE);
         identity.io_device_type = DeviceType::ROLLER_SHUTTER;
         identity.power_class = OneWayPowerClass::ALWAYS_ALIVE;
         hub.add_oneway_controller(identity);
         auto cover = std::make_shared<TestableOneWayCover>();
         cover->set_parent(&hub);
         cover->set_controller_id("remote");
         cover->setup();
         return [cover] {
           esphome::cover::CoverCall call(cover.get());
           call.set_position(esphome::cover::COVER_CLOSED);
           cover->control(call);
         };
       },
       true},
  };
  return kinds;
}

/// The entity platforms that are not in entity_kinds(), each with why nothing it does can start radio work inside an
/// exchange.
const std::map<std::string, const char *> &platforms_without_a_kind() {
  static const std::map<std::string, const char *> platforms = {
      {"platform_entity_base.h", "the bases of the entities, no platform"},
      {"platform_companion_sensors.h", "shows readings; the name sensor queues its read"},
      {"platform_device_readings.h", "shows readings"},
      {"platform_device_sensor.h", "shows a reading"},
      {"platform_hub_controls.h", "hub controls: they start hub actions, refused while radio work runs, or queue"},
      {"platform_lr1121_controls.h", "the radio's own firmware update, ignored while radio work runs"},
      {"platform_coprocessor_update_controls.h",
       "the co-processor update: the button is ignored while radio work runs, the sensor reads text"},
  };
  return platforms;
}

/// Where the outer radio work runs that the entity is set inside.
enum class Inside : uint8_t { HUB_EXCHANGE, HUB_ACTION };

}  // namespace

class RadioWorkNotNested : public ::testing::TestWithParam<Inside> {};

TEST_P(RadioWorkNotNested, EveryKindOfDeviceEntitySetFromInsideAnExchangeSendsNoFrameInside) {
  for (const EntityKind &kind : entity_kinds()) {
    SCOPED_TRACE(kind.name);
    test::TestableHub hub;
    MockRadio radio;
    setup_component(hub, radio);
    make_climate_device(hub);  // "ABC123": the device the outer radio work talks to
    const std::function<void()> set_entity = kind.build(hub, "A00001");
    const size_t queued_before = hub.op_queue_.size();

    bool set = false;
    size_t sent_inside = 0;
    radio.set_on_send([&] {
      if (set)
        return;
      set = true;
      const size_t before = radio.get_tx_configs().size();
      set_entity();
      sent_inside = radio.get_tx_configs().size() - before;
    });
    if (GetParam() == Inside::HUB_EXCHANGE) {
      IoFrame request{};
      create_get_status(request, hub.node_id_, hub.registry_.get("ABC123")->node_id, false);
      IoFrame response{};
      hub.send_and_receive_(request, response, FREQ_CH2);
    } else {
      hub.management_actions_.run("identify_device", {"ABC123"});
    }

    ASSERT_TRUE(set) << "the outer radio work sent a frame";
    EXPECT_EQ(sent_inside, 0u) << "a frame went out inside the outer exchange";
    if (kind.queues) {
      EXPECT_GT(hub.op_queue_.size(), queued_before) << "the command waits in the queue and is not lost";
    }
    EXPECT_FALSE(hub.radio_work_running()) << "the hub is idle again afterwards";
  }
}

// A new entity platform fails here until it is either one more kind in the loop above or named, with its reason, as
// one that cannot start radio work.
TEST(RadioWorkNotNestedCoverage, EveryEntityPlatformIsInTheLoopOrNamedWithItsReason) {
  std::set<std::string> in_loop;
  for (const EntityKind &kind : entity_kinds())
    in_loop.insert(kind.platform);
  size_t platforms = 0;
  for (const auto &entry : std::filesystem::directory_iterator("components/home_io_control")) {
    const std::string file = entry.path().filename().string();
    if (!file.starts_with("platform_") || !file.ends_with(".h"))
      continue;
    ++platforms;
    EXPECT_TRUE(in_loop.contains(file) || platforms_without_a_kind().contains(file))
        << file << " is a new entity platform: add its entities to entity_kinds() or name it in "
        << "platforms_without_a_kind() with the reason it cannot start radio work";
  }
  EXPECT_EQ(platforms, in_loop.size() + platforms_without_a_kind().size()) << "a listed platform no longer exists";
}

INSTANTIATE_TEST_SUITE_P(Inside, RadioWorkNotNested, ::testing::Values(Inside::HUB_EXCHANGE, Inside::HUB_ACTION));
