/// @file automation_test.cpp
/// @brief The automation classes of automation.h: the action that starts a management action, and the two triggers that
///        listen on the hub's event exit.
///
/// The classes are driven through ESPHome's Automation chain (the host stub of esphome/core/automation.h), the way
/// generated code wires them. The port is a recording double for the action and the trigger shapes, and a real hub for
/// the allowlist, which sits in front of the event exit.

#include "automation.h"

#include "hub_core.h"
#include "proto_commands.h"

#include "hub_port_doubles.h"
#include "recording_trigger_action.h"
#include "test_helpers.h"
#include "stubs/radio_test_common.h"

#include <gtest/gtest.h>

#include <string>
#include <vector>

using namespace esphome;
using namespace esphome::home_io_control;

// === ManagementAction ===

TEST(ManagementAction, StartsTheNamedActionWithFixedArgumentsInOrder) {
  test::ControlPortDouble port;
  ManagementAction<> action(&port, "rename_device");
  action.add_argument("ABC123");
  action.add_argument(std::string("Patio"));

  action.play_complex();

  ASSERT_EQ(port.management_runs.size(), 1u);
  EXPECT_EQ(port.management_runs[0].first, "rename_device");
  EXPECT_EQ(port.management_runs[0].second, (std::vector<std::string>{"ABC123", "Patio"}));
}

TEST(ManagementAction, ComputesAnArgumentFromTheTriggerArgumentsAtRunTime) {
  test::ControlPortDouble port;
  ManagementAction<std::string> action(&port, "identify_device_for");
  action.add_argument([](const std::string &payload) { return "id-" + payload; });
  action.add_argument("5");

  action.play_complex("42");
  action.play_complex("43");

  ASSERT_EQ(port.management_runs.size(), 2u);
  EXPECT_EQ(port.management_runs[0].second, (std::vector<std::string>{"id-42", "5"}));
  EXPECT_EQ(port.management_runs[1].second, (std::vector<std::string>{"id-43", "5"}));
}

TEST(ManagementAction, AnActionWithoutArgumentsPassesAnEmptyList) {
  test::ControlPortDouble port;
  ManagementAction<> action(&port, "scan_paired_devices");

  action.play_complex();

  ASSERT_EQ(port.management_runs.size(), 1u);
  EXPECT_EQ(port.management_runs[0].first, "scan_paired_devices");
  EXPECT_TRUE(port.management_runs[0].second.empty());
}

// === Triggers ===

TEST(HubTriggers, EveryEventKindHasOneTriggerRowInKindOrder) {
  ASSERT_EQ(HUB_TRIGGER_ROWS.size(), HUB_EVENT_ROWS.size());
  for (size_t i = 0; i < HUB_TRIGGER_ROWS.size(); i++)
    EXPECT_EQ(HUB_TRIGGER_ROWS[i].kind, HUB_EVENT_ROWS[i].kind) << i;
}

TEST(HubTriggers, ATriggerRegistersAsAListenerOnConstruction) {
  test::ControlPortDouble port;
  ActionResultTrigger result_trigger(&port);
  SenderEventTrigger sender_trigger(&port);

  ASSERT_EQ(port.event_listeners.size(), 2u);
  EXPECT_EQ(port.event_listeners[0], &result_trigger);
  EXPECT_EQ(port.event_listeners[1], &sender_trigger);
}

TEST(HubTriggers, ATriggerWantsOnlyItsOwnKindEvenWithoutAnyClient) {
  test::ControlPortDouble port;
  ActionResultTrigger result_trigger(&port);
  SenderEventTrigger sender_trigger(&port);

  EXPECT_TRUE(result_trigger.wants(HubEventKind::ACTION_RESULT));
  EXPECT_FALSE(result_trigger.wants(HubEventKind::SENDER_EVENT));
  EXPECT_TRUE(sender_trigger.wants(HubEventKind::SENDER_EVENT));
  EXPECT_FALSE(sender_trigger.wants(HubEventKind::ACTION_RESULT));
}

TEST(HubTriggers, AnActionResultHandsOverTheDataAndTheNamedVariables) {
  test::ControlPortDouble port;
  ActionResultTrigger trigger(&port);
  test::RecordedTrigger recorded(trigger);
  auto &recorder = recorded.action;
  const HubEventFields fields{{"action", "rename_device"},
                              {"device_id", "ABC123"},
                              {"success", "true"},
                              {"verified", "false"},
                              {"message", "renamed"}};

  trigger.on_event(HubEventKind::ACTION_RESULT, fields);

  EXPECT_EQ(recorder.data, fields) << "data carries every field of the event";
  EXPECT_EQ(recorder.variables, (std::vector<std::string>{"rename_device", "ABC123", "true"}));
}

TEST(HubTriggers, AFailedResultHandsOverASuccessThatIsFalse) {
  test::ControlPortDouble port;
  ActionResultTrigger trigger(&port);
  test::RecordedTrigger recorded(trigger);
  auto &recorder = recorded.action;

  trigger.on_event(HubEventKind::ACTION_RESULT, {{"action", "pull_key"}, {"success", "false"}});

  EXPECT_EQ(recorder.variables, (std::vector<std::string>{"pull_key", "", "false"})) << "a missing field is empty";
}

TEST(HubTriggers, ARemotePressHandsOverTheDataAndTheNamedVariables) {
  test::ControlPortDouble port;
  SenderEventTrigger trigger(&port);
  test::RecordedTrigger recorded(trigger);
  auto &recorder = recorded.action;
  const HubEventFields fields{{"remote_id", "9D6085"}, {"intent", "CLOSE"}, {"linked", "true"}};

  trigger.on_event(HubEventKind::SENDER_EVENT, fields);

  EXPECT_EQ(recorder.data, fields);
  EXPECT_EQ(recorder.variables, (std::vector<std::string>{"9D6085", "CLOSE"}));
}

// === The allowlist stays in front of the event exit ===

namespace {

constexpr const char *EXPOSED_REMOTE = "9D6085";
constexpr uint8_t EXPOSED_REMOTE_ID[3] = {0x9D, 0x60, 0x85};
constexpr uint8_t OTHER_REMOTE_ID[3] = {0x11, 0x22, 0x33};

using TriggerHub = test::RxTestableComponent;

/// A CLOSE press of the remote with this node ID.
IoFrame press_of(const uint8_t remote[3]) {
  IoFrame frame{};
  init_frame(frame, false, true, true, false);  // 1W
  const uint8_t dst[3] = {0x00, 0x01, 0xBF};
  set_src(frame, remote);
  set_dst(frame, dst);
  const uint8_t close[4] = {ORIGINATOR_USER_REMOTE, 0x41, 0xC8, 0x00};
  EXPECT_TRUE(set_cmd(frame, CMD_EXECUTE, close, sizeof(close)));
  return frame;
}

}  // namespace

TEST(HubTriggers, APressOfASenderOutsideExposedSendersNeverReachesTheTrigger) {
  TriggerHub hub;
  MockRadio radio;
  test::setup_rx_test_component(hub, radio);
  hub.add_exposed_sender(EXPOSED_REMOTE);
  SenderEventTrigger trigger(&hub);
  test::RecordedTrigger recorded(trigger);
  auto &recorder = recorded.action;

  hub.process_received_packet_(test::make_rx_packet(press_of(OTHER_REMOTE_ID)));
  EXPECT_TRUE(recorder.variables.empty()) << "a sender that is not exposed must not run on_sender_event";

  hub.process_received_packet_(test::make_rx_packet(press_of(EXPOSED_REMOTE_ID)));
  EXPECT_EQ(recorder.variables, (std::vector<std::string>{EXPOSED_REMOTE, "CLOSE"}));
}
