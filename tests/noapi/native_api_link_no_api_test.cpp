/// @file native_api_link_no_api_test.cpp
/// @brief NativeApiLink and the hub in a build without the native API (a configuration without `api:`).
///
/// Built into its own binary (`make unit-test-noapi`) with USE_API and its companions undefined, as the component's
/// code generation leaves them when `api:` is not configured: the whole component, hub and management operations
/// included, compiles and links without the API, the link is empty, and an action's result is still logged and
/// reaches any other listener.

#include "hub_core.h"
#include "native_api_link.h"

#include "log_capture.h"
#include "management_test_fixture.h"
#include "recording_event_listener.h"

#include <gtest/gtest.h>

#include <algorithm>

using namespace esphome::home_io_control;
using namespace management_test;

#ifdef USE_API
#error "tests/noapi/ must be built without USE_API (make unit-test-noapi)"
#endif

namespace {

/// Reaches the hub's remote-press exit directly, so the test needs no 1W frame.
class SenderEventComponent : public TestableManagementComponent {
 public:
  using IOHomeControlComponent::maybe_fire_sender_event_;
};

}  // namespace

TEST(NativeApiLinkWithoutApi, IsNotAvailable) { EXPECT_FALSE(NativeApiLink::available()); }

TEST(NativeApiLinkWithoutApi, LogsOnceAtStartThatTheActionsAndEventsAreNotAvailable) {
  TestableManagementComponent component;
  test::LogCapture log;

  component.register_management_actions_();

  ASSERT_EQ(log.lines().size(), 1u);
  EXPECT_EQ(log.lines().front().level, 'I');
  EXPECT_NE(log.lines().front().format.find("not available"), std::string::npos);
}

TEST(NativeApiLinkWithoutApi, WantsNoEventAndSendsNone) {
  TestableManagementComponent component;

  EXPECT_FALSE(component.hub_events_.wanted(HubEventKind::ACTION_RESULT));
  EXPECT_FALSE(component.hub_events_.wanted(HubEventKind::SENDER_EVENT));
}

TEST(NativeApiLinkWithoutApi, AnActionStartedThroughRunIsLoggedAndReachesAnotherListener) {
  TestableManagementComponent component;
  MockRadio radio;
  setup_component(component, radio);
  test::RecordingEventListener listener;
  component.hub_events_.add_listener(listener);
  test::LogCapture log;

  const ManagementActionResult result = component.management_actions_.run("rename_device", {"123456", "Patio"});

  EXPECT_FALSE(result.success);
  EXPECT_EQ(log.count('W'), 1u) << "the result is logged without the API";
  ASSERT_EQ(listener.received.size(), 1u);
  EXPECT_EQ(listener.received.front().fields.at("message"), "device is not registered on this hub");
}

TEST(NativeApiLinkWithoutApi, ARemotePressSaysTheBuildHasNoApiRatherThanThatItIsNotConnected) {
  SenderEventComponent component;
  OneWayFrameInfo info;
  info.has_intent = true;
  test::LogCapture log;

  component.maybe_fire_sender_event_(info, false, "AABBCC");

  const auto has_line = [&log](const char *format) {
    return std::ranges::any_of(log.lines(), [format](const test::LogCapture::Line &line) {
      return line.level == 'D' && line.format == format;
    });
  };
  EXPECT_TRUE(has_line("1W sender %s has intent but this build has no api:, skipping %s"));
  EXPECT_FALSE(has_line("1W sender %s has intent but the API is not connected, skipping %s"));
}
