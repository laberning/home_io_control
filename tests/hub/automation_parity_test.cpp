/// @file automation_parity_test.cpp
/// @brief The automation way and the Home Assistant way give the same results and the same events.
///
/// Every row of the management action table is started through the stub API server (as Home Assistant starts it) and
/// through a ManagementAction (as an automation starts it); the result events must carry the same fields. Every event
/// kind is emitted once and must reach the stub API server and its trigger with the same fields. A new action or event
/// kind is covered by the loops; a new trigger class has to be added to AllTriggers, which a static_assert enforces.

#include "automation.h"

#include "esphome/components/api/custom_api_device.h"
#include "hub_event_fields.h"

#include "management_test_fixture.h"
#include "recording_event_listener.h"
#include "recording_trigger_action.h"

#include <gtest/gtest.h>

#include <cstddef>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

using namespace esphome::home_io_control;
using namespace management_test;

namespace {

/// Start the service the API server holds at `index` the way Home Assistant does.
void start_through_api(esphome::api::APIServer &api_server, size_t index, const ManagementArgs &args) {
  auto *service = api_server.user_services_.at(index);
  esphome::api::ExecuteServiceRequest request;
  request.key = service->encode_list_service_response().key;
  request.args.init(args.size());
  for (const auto &arg : args)
    request.args.emplace_back().string_ = esphome::StringRef(arg.c_str());
  ASSERT_TRUE(service->execute_service(request));
}

/// Start an action the way generated code does: a ManagementAction with one constant per argument.
void start_through_automation(HubControlPort &port, const ManagementActionRow &row, const ManagementArgs &args) {
  ManagementAction<> action(&port, row.name);
  for (const std::string &arg : args)
    action.add_argument(arg);
  action.play_complex();
}

}  // namespace

TEST(AutomationParity, EveryActionStartedAsAnAutomationGivesTheEventTheHomeAssistantActionGives) {
  esphome::api::APIServer api_server;
  esphome::api::ScopedGlobalApiServer scoped_api_server(api_server);
  api_server.reset();

  TestableManagementComponent component;  // not initialised: every operation refuses before any radio work
  component.set_diagnostic_probes_enabled(true);
  component.register_management_actions_();
  test::RecordingEventListener listener;
  component.hub_events_.add_listener(listener);

  const auto &rows = component.management_actions_.actions();
  ASSERT_EQ(api_server.user_services_.size(), rows.size()) << "every row is offered with probes enabled";
  for (size_t i = 0; i < rows.size(); i++) {
    SCOPED_TRACE(rows[i].name);
    api_server.events_.clear();
    listener.received.clear();
    const ManagementArgs args = refused_arguments(rows[i]);

    start_through_api(api_server, i, args);
    start_through_automation(component, rows[i], args);

    ASSERT_EQ(api_server.events_.size(), 2u) << "one result event per start";
    EXPECT_EQ(api_server.events_[0].data, api_server.events_[1].data);
    EXPECT_EQ(api_server.events_[0].data.at("action"), rows[i].name);
    EXPECT_EQ(api_server.events_[0].data.at("success"), "false");
    ASSERT_EQ(listener.received.size(), 2u);
    EXPECT_EQ(listener.received[0].fields, listener.received[1].fields);
  }
}

TEST(AutomationParity, AProbeActionWithoutDiagnosticProbesFailsTheSameWayOnTheOnlyPathThatReachesIt) {
  esphome::api::APIServer api_server;
  esphome::api::ScopedGlobalApiServer scoped_api_server(api_server);
  api_server.reset();

  TestableManagementComponent component;
  MockRadio radio;
  setup_component(component, radio);
  component.register_management_actions_();
  test::RecordingEventListener listener;
  component.hub_events_.add_listener(listener);

  const auto &rows = component.management_actions_.actions();
  size_t offered = 0;
  for (const auto &row : rows)
    offered += row.probe_only ? 0 : 1;
  EXPECT_EQ(api_server.user_services_.size(), offered) << "Home Assistant is not offered the probe actions";

  for (const auto &row : rows) {
    if (!row.probe_only)
      continue;
    SCOPED_TRACE(row.name);
    listener.received.clear();
    ManagementArgs args(row.arg_names.size(), "0x01");
    args[0] = "abc123";
    args[1] = "private_fn";

    start_through_automation(component, row, args);

    ASSERT_EQ(listener.received.size(), 1u);
    const HubEventFields &fields = listener.received.front().fields;
    EXPECT_EQ(fields.at("success"), "false");
    EXPECT_NE(fields.at("message").find("diagnostic_probes: true"), std::string::npos) << fields.at("message");
    EXPECT_EQ(fields.at("device_id"), "ABC123");
    EXPECT_EQ(fields.at("probe"), "private_fn");
    EXPECT_EQ(fields.count("index"), 1u);
  }
  EXPECT_TRUE(radio.get_sent_data().empty());
}

namespace {

/// Every trigger class of the hub, in the order of HUB_TRIGGER_ROWS.
using AllTriggers = std::tuple<ActionResultTrigger, SenderEventTrigger>;
static_assert(std::tuple_size_v<AllTriggers> == HUB_TRIGGER_ROWS.size(),
              "a trigger class is missing from AllTriggers (or an event kind has no trigger)");

/// Emit an event of the row's kind and compare what the stub API server and the trigger of class `T` receive.
template<typename T> void expect_trigger_and_api_receive_the_same(const HubTriggerRow &row) {
  esphome::api::APIServer api_server;
  esphome::api::ScopedGlobalApiServer scoped_api_server(api_server);
  api_server.reset();
  TestableManagementComponent component;
  T trigger(&component);
  test::RecordedTrigger recorded(trigger);

  // Every named variable present, plus one field no trigger names, which only `data` carries.
  HubEventFields fields{{"extra_field", "kept"}};
  for (const char *name : row.variable_fields)
    fields[name] = std::string("value-of-") + name;
  fields[detail::EVENT_FIELD_SUCCESS] = "true";

  component.hub_events_.emit(row.kind, fields);

  ASSERT_EQ(api_server.events_.size(), 1u);
  EXPECT_EQ(api_server.events_[0].event_type, hub_event_name(row.kind));
  EXPECT_EQ(api_server.events_[0].data, fields);
  EXPECT_EQ(recorded.action.data, fields) << "the trigger's data is the map the Home Assistant event carries";
  ASSERT_EQ(recorded.action.variables.size(), row.variable_fields.size());
  for (size_t i = 0; i < row.variable_fields.size(); i++)
    EXPECT_EQ(recorded.action.variables[i], fields.at(row.variable_fields[i])) << row.variable_fields[i];
  for (const HubEventRow &other : HUB_EVENT_ROWS)
    EXPECT_EQ(trigger.wants(other.kind), other.kind == row.kind);
}

template<size_t... I> void run_trigger_parity(std::index_sequence<I...>) {
  (
      [] {
        SCOPED_TRACE(HUB_TRIGGER_ROWS[I].yaml_key);
        expect_trigger_and_api_receive_the_same<std::tuple_element_t<I, AllTriggers>>(HUB_TRIGGER_ROWS[I]);
      }(),
      ...);
}

}  // namespace

TEST(AutomationParity, EveryEventKindReachesTheApiAndItsTriggerWithTheSameFields) {
  run_trigger_parity(std::make_index_sequence<std::tuple_size_v<AllTriggers>>{});
}

TEST(AutomationParity, ATriggerRunsWhileNoClientIsConnectedAndTheApiSendsNothing) {
  esphome::api::APIServer api_server;
  esphome::api::ScopedGlobalApiServer scoped_api_server(api_server);
  api_server.reset();
  api_server.set_connected(false);
  TestableManagementComponent component;
  ActionResultTrigger trigger(&component);
  test::RecordedTrigger recorded(trigger);

  component.management_actions_.run("rename_device", {"123456", "Patio"});

  EXPECT_TRUE(api_server.events_.empty());
  EXPECT_EQ(recorded.action.variables, (std::vector<std::string>{"rename_device", "123456", "false"}));
}
