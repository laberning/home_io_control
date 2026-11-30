/// @file native_api_link_test.cpp
/// @brief NativeApiLink with the native API defined: the actions Home Assistant is offered and the events it receives.
///
/// Every row of the action table is started through the stub API server and through ManagementActions::run(); the two
/// must give the same result. Each event kind reaches the stub server with the fields a listener receives, and
/// nothing is sent while no client is connected. The build without the API is covered by tests/noapi/.

#include "esphome/components/api/custom_api_device.h"
#include "hub_event_fields.h"
#include "native_api_link.h"

#include "log_capture.h"
#include "management_test_fixture.h"
#include "recording_event_listener.h"

#include <gtest/gtest.h>

#include <string>
#include <vector>

using namespace esphome::home_io_control;
using namespace management_test;

namespace {

/// Arguments that make every action fail without touching the radio on an uninitialised hub: an ID no registry
/// holds for the device actions, a handle no `oneway_controllers:` identity has for the 1W ones.
ManagementArgs refused_arguments(const ManagementActionRow &row) {
  ManagementArgs args(row.arg_names.size(), "1");
  if (!args.empty())
    args[0] = std::string(row.name).starts_with("oneway_") ? "nope" : "123456";
  return args;
}

/// Start the service the API server holds at `index` the way Home Assistant does.
bool execute_through_api(esphome::api::APIServer &api_server, size_t index, const ManagementArgs &args) {
  auto *service = api_server.user_services_.at(index);
  esphome::api::ExecuteServiceRequest request;
  request.key = service->encode_list_service_response().key;
  request.args.init(args.size());
  for (const auto &arg : args)
    request.args.emplace_back().string_ = esphome::StringRef(arg.c_str());
  return service->execute_service(request);
}

}  // namespace

TEST(NativeApiLink, IsAvailableInABuildWithTheApi) { EXPECT_TRUE(NativeApiLink::available()); }

TEST(NativeApiLink, EveryActionStartedThroughTheApiGivesTheResultRunGives) {
  esphome::api::APIServer api_server;
  esphome::api::ScopedGlobalApiServer scoped_api_server(api_server);
  api_server.reset();

  TestableManagementComponent component;  // not initialised: every operation refuses before any radio work
  component.set_diagnostic_probes_enabled(true);
  test::RecordingEventListener listener;
  component.hub_events_.add_listener(listener);
  component.register_management_actions_();

  const auto &rows = component.management_actions_.actions();
  ASSERT_EQ(api_server.user_services_.size(), rows.size()) << "every row, probes included, is offered";

  for (size_t i = 0; i < rows.size(); i++) {
    SCOPED_TRACE(rows[i].name);
    api_server.events_.clear();
    listener.received.clear();
    const ManagementArgs args = refused_arguments(rows[i]);

    const ManagementActionResult via_run = component.management_actions_.run(rows[i].name, args);
    ASSERT_TRUE(execute_through_api(api_server, i, args));

    ASSERT_EQ(api_server.events_.size(), 2u) << "one result event per start";
    EXPECT_EQ(api_server.events_[0].data, api_server.events_[1].data) << "the API start gives the result run() gives";
    EXPECT_EQ(api_server.events_[0].data, detail::build_action_result_data(via_run));
    EXPECT_EQ(api_server.events_[0].data.at("action"), rows[i].name);
    EXPECT_EQ(api_server.events_[0].data.at("success"), "false");
    ASSERT_EQ(listener.received.size(), 2u);
    EXPECT_EQ(listener.received[0].fields, listener.received[1].fields);
  }
}

TEST(NativeApiLink, ARequestWithTheWrongNumberOfArgumentsStartsNothing) {
  esphome::api::APIServer api_server;
  esphome::api::ScopedGlobalApiServer scoped_api_server(api_server);
  api_server.reset();

  TestableManagementComponent component;
  component.register_management_actions_();

  EXPECT_FALSE(execute_through_api(api_server, 0, {"only-one-of-two"}));
  EXPECT_TRUE(api_server.events_.empty());
}

TEST(NativeApiLink, TheProbeActionsAreOfferedOnlyWithDiagnosticProbes) {
  esphome::api::APIServer api_server;
  esphome::api::ScopedGlobalApiServer scoped_api_server(api_server);
  api_server.reset();

  TestableManagementComponent component;
  component.register_management_actions_();

  size_t without_probes = 0;
  for (const auto &row : component.management_actions_.actions())
    without_probes += row.probe_only ? 0 : 1;
  EXPECT_EQ(api_server.user_services_.size(), without_probes);
  EXPECT_EQ(without_probes, 11u);
}

TEST(NativeApiLink, ARemotePressAndAResultReachTheApiWithTheFieldsAListenerGets) {
  esphome::api::APIServer api_server;
  esphome::api::ScopedGlobalApiServer scoped_api_server(api_server);
  api_server.reset();

  HubEvents events;
  TestableManagementComponent component;
  NativeApiLink link(component.management_actions_, events);
  test::RecordingEventListener listener;
  events.add_listener(listener);

  const HubEventFields press{{"remote_id", "ABC123"}, {"intent", "CLOSE"}};
  const HubEventFields result{{"action", "rename_device"}, {"success", "true"}};
  events.emit(HubEventKind::SENDER_EVENT, press);
  events.emit(HubEventKind::ACTION_RESULT, result);

  ASSERT_EQ(api_server.events_.size(), 2u);
  EXPECT_EQ(api_server.events_[0].event_type, "esphome.home_io_control_sender_event");
  EXPECT_EQ(api_server.events_[0].data, press);
  EXPECT_EQ(api_server.events_[1].event_type, "esphome.home_io_control_action_result");
  EXPECT_EQ(api_server.events_[1].data, result);
  ASSERT_EQ(listener.received.size(), 2u);
  EXPECT_EQ(listener.received[0].fields, press);
  EXPECT_EQ(listener.received[1].fields, result);
}

TEST(NativeApiLink, NothingIsSentWhileNoClientIsConnectedButTheResultIsStillLogged) {
  esphome::api::APIServer api_server;
  esphome::api::ScopedGlobalApiServer scoped_api_server(api_server);
  api_server.reset();
  api_server.set_connected(false);

  TestableManagementComponent component;
  EXPECT_FALSE(component.hub_events_.wanted(HubEventKind::ACTION_RESULT));
  EXPECT_FALSE(component.hub_events_.wanted(HubEventKind::SENDER_EVENT));

  test::LogCapture log;
  component.management_actions_.run("rename_device", {"123456", "Patio"});

  EXPECT_TRUE(api_server.events_.empty());
  EXPECT_EQ(log.count('W'), 1u) << "the failed result is logged without a client";
}

TEST(NativeApiLink, NothingIsSentWithoutAnApiServer) {
  TestableManagementComponent component;  // no ScopedGlobalApiServer: global_api_server is null

  EXPECT_FALSE(component.hub_events_.wanted(HubEventKind::ACTION_RESULT));
  EXPECT_NO_THROW(component.management_actions_.run("rename_device", {"123456", "Patio"}));
}
