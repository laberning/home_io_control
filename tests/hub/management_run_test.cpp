/// @file management_run_test.cpp
/// @brief ManagementActions::run(): the one way in for every action, and the one place a result is published.

#include "hub_events.h"
#include "management_actions.h"

#include "log_capture.h"
#include "management_test_fixture.h"
#include "recording_event_listener.h"

#include <gtest/gtest.h>

#include <set>
#include <string>

using namespace esphome::home_io_control;
using namespace management_test;

TEST(ManagementRun, TheTableListsEveryActionOnceWithItsArguments) {
  TestableManagementComponent component;
  const auto &rows = component.management_actions_.actions();

  std::set<std::string> names;
  for (const auto &row : rows)
    names.insert(row.name);
  EXPECT_EQ(names.size(), rows.size()) << "action names are unique";
  EXPECT_EQ(rows.size(), 13u);

  const auto row_of = [&rows](const char *name) -> const ManagementActionRow & {
    for (const auto &row : rows) {
      if (std::string(row.name) == name)
        return row;
    }
    ADD_FAILURE() << "no row " << name;
    return rows.front();
  };
  const auto arg_names_of = [&row_of](const char *name) {
    const ManagementActionRow &row = row_of(name);
    return std::vector<std::string>(row.arg_names.begin(), row.arg_names.end());
  };
  EXPECT_EQ(arg_names_of("rename_device"), (std::vector<std::string>{"device_id", "new_name"}));
  EXPECT_TRUE(arg_names_of("scan_paired_devices").empty());
  EXPECT_EQ(arg_names_of("oneway_set_sequence"),
            (std::vector<std::string>{"controller_id", "sequence", "allow_lower"}));
  EXPECT_EQ(arg_names_of("probe_sweep"), (std::vector<std::string>{"device_id", "probe", "first_index", "last_index"}));
  for (const auto &row : rows)
    EXPECT_EQ(row.probe_only, std::string(row.name).starts_with("probe_")) << row.name;
}

TEST(ManagementRun, RunReturnsTheResultOfTheOperationAndPublishesItOnce) {
  TestableManagementComponent component;
  MockRadio radio;
  setup_component(component, radio);
  test::RecordingEventListener listener;
  component.hub_events_.add_listener(listener);

  const ManagementActionResult direct = component.management_actions_.rename_device("123456", "Patio");
  EXPECT_TRUE(listener.received.empty()) << "an operation called directly publishes nothing";

  const ManagementActionResult via_run = component.management_actions_.run("rename_device", {"123456", "Patio"});

  EXPECT_EQ(via_run.message, direct.message);
  EXPECT_EQ(via_run.action, "rename_device");
  EXPECT_EQ(via_run.requested_name, direct.requested_name);
  ASSERT_EQ(listener.received.size(), 1u);
  EXPECT_EQ(listener.received.front().kind, HubEventKind::ACTION_RESULT);
  EXPECT_EQ(listener.received.front().fields.at("message"), "device is not registered on this hub");
}

TEST(ManagementRun, EveryRowRunsAndPublishesExactlyOneResult) {
  TestableManagementComponent component;  // not initialised: every operation refuses before any radio work
  component.set_diagnostic_probes_enabled(true);
  test::RecordingEventListener listener;
  component.hub_events_.add_listener(listener);

  for (const auto &row : component.management_actions_.actions()) {
    SCOPED_TRACE(row.name);
    listener.received.clear();
    ManagementArgs args(row.arg_names.size(), "1");
    if (!args.empty())
      args[0] = std::string(row.name).starts_with("oneway_") ? "nope" : "123456";

    const ManagementActionResult result = component.management_actions_.run(row.name, args);

    EXPECT_EQ(result.action, row.name);
    EXPECT_FALSE(result.success);
    ASSERT_EQ(listener.received.size(), 1u);
    EXPECT_EQ(listener.received.front().fields.at("action"), row.name);
  }
}

TEST(ManagementRun, AnUnknownNameIsAFailedResultThatIsPublished) {
  TestableManagementComponent component;
  test::RecordingEventListener listener;
  component.hub_events_.add_listener(listener);

  const ManagementActionResult result = component.management_actions_.run("no_such_action", {"x"});

  EXPECT_FALSE(result.success);
  EXPECT_EQ(result.action, "no_such_action");
  EXPECT_EQ(result.message, "unknown management action");
  ASSERT_EQ(listener.received.size(), 1u);
  EXPECT_EQ(listener.received.front().fields.at("success"), "false");
}

TEST(ManagementRun, AWrongArgumentCountIsRefusedBeforeTheOperationRuns) {
  TestableManagementComponent component;
  MockRadio radio;
  setup_component(component, radio);

  const ManagementActionResult too_few = component.management_actions_.run("rename_device", {"ABC123"});
  const ManagementActionResult too_many = component.management_actions_.run("identify_device", {"ABC123", "3"});
  const ManagementActionResult none = component.management_actions_.run("scan_paired_devices", {"extra"});

  EXPECT_FALSE(too_few.success);
  EXPECT_EQ(too_few.message, "action rename_device takes 2 arguments, got 1");
  EXPECT_EQ(too_few.device_id, "ABC123");
  EXPECT_FALSE(too_many.success);
  EXPECT_EQ(too_many.message, "action identify_device takes 1 arguments, got 2");
  EXPECT_FALSE(none.success);
  EXPECT_TRUE(radio.get_sent_data().empty()) << "a refused call sends nothing";
}

TEST(ManagementRun, AProbeActionWithoutDiagnosticProbesIsRefusedBeforeAnyRadioWork) {
  TestableManagementComponent component;
  MockRadio radio;
  setup_component(component, radio);
  test::RecordingEventListener listener;
  component.hub_events_.add_listener(listener);

  const ManagementActionResult result =
      component.management_actions_.run("probe_device", {"ABC123", "private_fn", "0x06"});

  EXPECT_FALSE(result.success);
  EXPECT_EQ(result.message, "diagnostic probes are not enabled; set diagnostic_probes: true in YAML");
  EXPECT_TRUE(radio.get_sent_data().empty());
  EXPECT_EQ(listener.received.size(), 1u);
}

TEST(ManagementRun, ABusyRadioRefusesTheRollCallWithAFailedPublishedResult) {
  TestableManagementComponent component;
  MockRadio radio;
  setup_component(component, radio);
  test::RecordingEventListener listener;
  component.hub_events_.add_listener(listener);
  component.busy_ = true;

  const ManagementActionResult result = component.management_actions_.run("scan_paired_devices", {});

  EXPECT_FALSE(result.success);
  EXPECT_EQ(result.message, ManagementActions::RADIO_BUSY_MESSAGE);
  EXPECT_TRUE(radio.get_tx_configs().empty());
  ASSERT_EQ(listener.received.size(), 1u);
}

TEST(ManagementRun, EveryResultIsLoggedOnceWhetherOrNotAListenerWantsIt) {
  TestableManagementComponent component;
  test::LogCapture log;

  component.management_actions_.run("rename_device", {"123456", "Patio"});

  EXPECT_EQ(log.count('W'), 1u);
}
