/// @file heater_write_refusals_test.cpp
/// @brief What the log says when a heater entity's write is refused before anything is sent, and when it goes out
/// unanswered, through the real hub (ADR 0141).
///
/// A value the hub refuses is reported as not sent, and the controller has logged why: that one line is all the log
/// says, so the entity stays quiet. A write that went out and was not acknowledged is reported as such, and the
/// entity says so. The frames and the shown states of these writes are held by heater_write_sequences_test.cpp; this
/// suite counts warnings.

#include "platform_climate.h"
#include "platform_climate_controls.h"
#include "platform_water_heater.h"

#include "log_capture.h"
#include "management_test_fixture.h"
#include "reading_store.h"
#include "water_heater_values.h"

#include <gtest/gtest.h>

#include <cstdio>
#include <memory>
#include <string>

using namespace esphome::home_io_control;
using namespace management_test;

namespace {

struct RefusalHub : TestableManagementComponent {
  using IOHomeControlComponent::process_pending_operation_;

  /// Run the hub's queued work, as its loop does, until nothing is queued and no radio work runs.
  void let_finish() {
    for (int pass = 0; pass < 64 && (!this->op_queue_.empty() || this->radio_work_running()); ++pass)
      this->process_pending_operation_();
  }
};

struct TestableNumber : IOHomeHeaterSettingNumber {
  explicit TestableNumber(DeviceReading reading) { this->set_reading(reading); }
  using IOHomeHeaterSettingNumber::control;
};
struct TestableSelect : IOHomeHeaterSettingSelect {
  TestableSelect() { this->set_reading(DeviceReading::WEATHER_CONDITION); }
  using IOHomeHeaterSettingSelect::control;
};
struct TestableSettingSwitch : IOHomeHeaterSettingSwitch {
  explicit TestableSettingSwitch(DeviceReading reading) { this->set_reading(reading); }
  using IOHomeHeaterSettingSwitch::write_state;
};
struct TestableBoost : IOHomeDhwBoostSwitch {
  using IOHomeDhwBoostSwitch::write_state;
};

/// One real hub with a heater or water heater entity on it, so a refusal and a missed acknowledgement are the
/// controller's own.
class Rig {
 public:
  Rig() { setup_component(this->hub, this->radio); }

  /// A towel dryer or radiator (the entity's companions belong to a climate entity of the same device).
  void bind_heater(DeviceModel model) {
    this->heater = std::make_shared<IOHomeClimate>();
    this->heater->set_parent(&this->hub);
    this->heater->set_device_id("ABC123");
    this->heater->set_device_type(DeviceType::ELECTRICAL_HEATER);
    this->heater->set_subtype(1);
    this->heater->setup();
    test::set_kind(*this->hub.registry_.get("ABC123"), DeviceType::ELECTRICAL_HEATER, 1, model);
  }

  void bind_water_heater() {
    this->water_heater = std::make_shared<IOHomeWaterHeater>();
    this->water_heater->set_parent(&this->hub);
    this->water_heater->set_device_id("ABC123");
    this->water_heater->set_device_type(DeviceType::DOMESTIC_HOT_WATER);
    this->water_heater->setup();
    test::set_kind(*this->hub.registry_.get("ABC123"), DeviceType::DOMESTIC_HOT_WATER);
    this->boost = std::make_shared<TestableBoost>();
    this->boost->set_parent(&this->hub);
    this->boost->set_device_id("ABC123");
    this->boost->setup();
  }

  template<typename Entity> void bind(Entity &entity) {
    entity.set_parent(&this->hub);
    entity.set_device_id("ABC123");
    entity.setup();
  }

  RefusalHub hub;
  MockRadio radio;
  std::shared_ptr<IOHomeClimate> heater;
  std::shared_ptr<IOHomeWaterHeater> water_heater;
  std::shared_ptr<TestableBoost> boost;
};

/// The lines an entity logged under its own tag, from a capture made with text.
size_t entity_lines(const test::LogCapture &log, const char *tag) {
  size_t count = 0;
  for (const auto &line : log.lines()) {
    if (line.level == 'W' && line.tag == tag)
      count++;
  }
  return count;
}

/// The one warning of a capture: its text.
std::string only_warning(const test::LogCapture &log) {
  std::string text;
  for (const auto &line : log.lines()) {
    if (line.level == 'W')
      text = line.text;
  }
  return text;
}

constexpr const char *SETTING_TAG = "home_io_control.heater_setting";

}  // namespace

// === Refused: one line, the controller's ===

TEST(HeaterWriteRefusals, ANumberValueTheRowRefusesGivesOneWarningWithItsReasonAndSendsNothing) {
  Rig rig;
  rig.bind_heater(DeviceModel::TOWEL_DRYER);
  TestableNumber number(DeviceReading::BOOST_DURATION);  // the dryer has reported no maximum yet
  rig.bind(number);
  const test::LogCapture log(true);

  number.control(20.0F);
  rig.hub.let_finish();

  EXPECT_EQ(log.count('W'), 1u);
  EXPECT_EQ(entity_lines(log, SETTING_TAG), 0u) << "the entity adds nothing for a write that was not sent";
  EXPECT_NE(only_warning(log).find("has not reported its limit"), std::string::npos) << only_warning(log);
  EXPECT_TRUE(rig.radio.get_sent_data().empty());
}

TEST(HeaterWriteRefusals, ANumberValueTheRowRefusesShowsItsValueInTheControllersLine) {
  for (const float value : {-2.5F, 128.0F}) {
    Rig rig;
    rig.bind_heater(DeviceModel::TOWEL_DRYER);
    TestableNumber number(DeviceReading::WEATHER_MIN_TEMPERATURE);
    rig.bind(number);
    const test::LogCapture log(true);

    number.control(value);
    rig.hub.let_finish();

    EXPECT_EQ(log.count('W'), 1u) << value;
    EXPECT_EQ(entity_lines(log, SETTING_TAG), 0u) << value;
    char shown[16];
    std::snprintf(shown, sizeof(shown), "%.1f", static_cast<double>(value));
    EXPECT_NE(only_warning(log).find(shown), std::string::npos) << only_warning(log);
    EXPECT_TRUE(rig.radio.get_sent_data().empty()) << value;
  }
}

TEST(HeaterWriteRefusals, ASelectOnAHeaterWithoutTheRowGivesOneWarningAndSendsNothing) {
  Rig rig;
  rig.bind_heater(DeviceModel::NONE);  // a radiator has no weather display
  TestableSelect select;
  rig.bind(select);
  const test::LogCapture log(true);

  select.control("cloud");
  rig.hub.let_finish();

  EXPECT_EQ(log.count('W'), 1u);
  EXPECT_EQ(entity_lines(log, SETTING_TAG), 0u);
  EXPECT_NE(only_warning(log).find("no way to write"), std::string::npos) << only_warning(log);
  EXPECT_TRUE(rig.radio.get_sent_data().empty());
}

TEST(HeaterWriteRefusals, TheBoostSwitchOfAWaterHeaterWithoutBoostGivesOneWarningAndSendsNothing) {
  Rig rig;
  rig.bind_water_heater();
  test::seed_water_heater(*rig.hub.registry_.get("ABC123"), {.capabilities = DHW_CAPABILITY_AWAY});
  const test::LogCapture log(true);

  rig.boost->write_state(true);
  rig.hub.let_finish();

  EXPECT_EQ(log.count('W'), 1u);
  EXPECT_NE(only_warning(log).find("does not allow it"), std::string::npos) << only_warning(log);
  EXPECT_TRUE(rig.radio.get_sent_data().empty());
}

TEST(HeaterWriteRefusals, ASettingSwitchWriteWhileTheHubIsNotSetUpGivesTheControllersOneWarning) {
  Rig rig;
  rig.bind_heater(DeviceModel::NONE);
  TestableSettingSwitch setting(DeviceReading::OPEN_WINDOW_DETECTION);
  rig.bind(setting);
  rig.hub.initialized_ = false;
  const test::LogCapture log(true);

  setting.write_state(true);
  rig.hub.let_finish();

  EXPECT_EQ(log.count('W'), 1u);
  EXPECT_EQ(entity_lines(log, SETTING_TAG), 0u) << "the entity adds nothing for a write that was not sent";
  EXPECT_NE(only_warning(log).find("not set up"), std::string::npos) << only_warning(log);
  EXPECT_TRUE(rig.radio.get_sent_data().empty());
}

TEST(HeaterWriteRefusals, ASettingSwitchOnADeviceThatDoesNotTakeTheRegisterGivesOneWarningAndSendsNothing) {
  Rig rig;
  rig.bind_heater(DeviceModel::NONE);
  TestableSettingSwitch setting(DeviceReading::OPEN_WINDOW_DETECTION);
  rig.bind(setting);
  // A water heater's record does not take a radiator's register; the capability gate refuses the write.
  test::set_kind(*rig.hub.registry_.get("ABC123"), DeviceType::DOMESTIC_HOT_WATER);
  const test::LogCapture log(true);

  setting.write_state(true);
  rig.hub.let_finish();

  EXPECT_EQ(log.count('W'), 1u);
  EXPECT_EQ(entity_lines(log, SETTING_TAG), 0u) << "the entity adds nothing for a write that was not sent";
  EXPECT_TRUE(rig.radio.get_sent_data().empty());
}

// === Sent and not acknowledged: the entity says so ===

TEST(HeaterWriteRefusals, ANumberWriteThatWentOutUnansweredStillGetsTheEntitysWarning) {
  Rig rig;
  rig.bind_heater(DeviceModel::TOWEL_DRYER);
  test::store_reading(*rig.hub.registry_.get("ABC123"), DeviceReading::BOOST_DURATION, 60);
  test::store_reading(*rig.hub.registry_.get("ABC123"), DeviceReading::BOOST_DURATION_LIMIT, 60);
  TestableNumber number(DeviceReading::BOOST_DURATION);
  rig.bind(number);
  const test::LogCapture log(true);

  number.control(20.0F);
  rig.hub.let_finish();

  EXPECT_FALSE(rig.radio.get_sent_data().empty()) << "the write went out";
  EXPECT_EQ(entity_lines(log, SETTING_TAG), 1u);
}

TEST(HeaterWriteRefusals, ASettingSwitchWriteThatWentOutUnansweredStillGetsTheEntitysWarning) {
  Rig rig;
  rig.bind_heater(DeviceModel::NONE);
  TestableSettingSwitch setting(DeviceReading::OPEN_WINDOW_DETECTION);
  rig.bind(setting);
  const test::LogCapture log(true);

  setting.write_state(true);
  rig.hub.let_finish();

  EXPECT_FALSE(rig.radio.get_sent_data().empty()) << "the write went out";
  EXPECT_EQ(entity_lines(log, SETTING_TAG), 1u);
}
