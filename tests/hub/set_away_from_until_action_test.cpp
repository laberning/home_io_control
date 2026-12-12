/// @file set_away_from_until_action_test.cpp
/// @brief The `set_away_from_until` action (ADR 0161): the text it takes for the start and the end, the devices it
/// refuses and the messages it answers with, none of which sends a frame. The frames of an accepted absence are pinned
/// by heater_controller_guelma_test.cpp.

#include "hub_core.h"

#include "management_test_fixture.h"
#include "test_helpers.h"
#include "stubs/radio_test_common.h"

#include <string>

using namespace esphome::home_io_control;
using namespace management_test;

namespace {

/// What one run of the action answered, and how many frames it sent.
struct ActionRun {
  ManagementActionResult result;
  size_t frames_sent{0};
};

ActionRun run_action(const std::string &from, const std::string &until, DeviceType type, uint8_t subtype = 0,
                     DeviceModel model = DeviceModel::NONE) {
  TestableManagementComponent component;
  MockRadio radio;
  setup_component(component, radio);
  IoDevice *dev = component.get_device("ABC123");
  EXPECT_NE(dev, nullptr);
  test::set_kind(*dev, type, subtype, model);
  ActionRun run;
  run.result = component.management_actions_.set_away_from_until("ABC123", from, until);
  run.frames_sent = radio.get_sent_data().size();
  return run;
}

ActionRun run_on_heater(const std::string &from, const std::string &until) {
  return run_action(from, until, DeviceType::DOMESTIC_HOT_WATER, 0, DeviceModel::ELECTRIC_WATER_HEATER);
}

}  // namespace

TEST(SetAwayFromUntilAction, AnEndThatIsNoDateAndTimeIsRefusedWithTheShapeItTakes) {
  for (const char *until : {"", "tomorrow", "2026-12-13", "13/12/2026 05:30", "2026-02-30 05:30"}) {
    const ActionRun run = run_on_heater("", until);
    EXPECT_FALSE(run.result.success) << until;
    EXPECT_NE(run.result.message.find("until must be"), std::string::npos) << run.result.message;
    EXPECT_NE(run.result.message.find("YYYY-MM-DD HH:MM"), std::string::npos) << run.result.message;
    EXPECT_EQ(run.frames_sent, 0u) << until;
  }
}

TEST(SetAwayFromUntilAction, AStartThatIsNeitherEmptyNorADateAndTimeIsRefused) {
  for (const char *from : {"now", " ", "2026-12-13", "2026-12-13 25:00"}) {
    const ActionRun run = run_on_heater(from, "2027-12-12 15:32");
    EXPECT_FALSE(run.result.success) << from;
    EXPECT_NE(run.result.message.find("from must be empty"), std::string::npos) << run.result.message;
    EXPECT_EQ(run.frames_sent, 0u) << from;
  }
}

TEST(SetAwayFromUntilAction, ADeviceWhoseAbsenceIsNoRegisterIsRefusedWithoutAFrame) {
  const ActionRun calypso = run_action("", "2027-12-12 15:32", DeviceType::DOMESTIC_HOT_WATER);
  EXPECT_FALSE(calypso.result.success);
  EXPECT_NE(calypso.result.message.find("electric_water_heater"), std::string::npos) << calypso.result.message;
  EXPECT_EQ(calypso.frames_sent, 0u);

  const ActionRun shutter = run_action("", "2027-12-12 15:32", DeviceType::ROLLER_SHUTTER);
  EXPECT_FALSE(shutter.result.success);
  EXPECT_EQ(shutter.frames_sent, 0u);
}

TEST(SetAwayFromUntilAction, AnAbsenceFromNowOnAHubWithoutTimeSaysWhatIsMissing) {
  const ActionRun run = run_on_heater("", "2027-12-12 15:32");
  EXPECT_FALSE(run.result.success);
  EXPECT_NE(run.result.message.find("time_id"), std::string::npos) << run.result.message;
  EXPECT_EQ(run.frames_sent, 0u);
}

TEST(SetAwayFromUntilAction, AnEndBeforeTheStartIsRefusedWithoutAFrame) {
  const ActionRun run = run_on_heater("2027-12-12 15:32", "2027-12-12 15:00");
  EXPECT_FALSE(run.result.success);
  EXPECT_NE(run.result.message.find("not after the start"), std::string::npos) << run.result.message;
  EXPECT_EQ(run.frames_sent, 0u);
}

TEST(SetAwayFromUntilAction, AnUnknownDeviceIsRefused) {
  TestableManagementComponent component;
  MockRadio radio;
  setup_component(component, radio);
  const ManagementActionResult result =
      component.management_actions_.set_away_from_until("FFFFFF", "", "2027-12-12 15:32");
  EXPECT_FALSE(result.success);
  EXPECT_TRUE(radio.get_sent_data().empty());
}
