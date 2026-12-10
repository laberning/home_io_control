/// @file hub_radio_state_test.cpp
/// @brief The hub acts on a radio driver's state change from its loop: one report per change, one pass after the
/// first, and never from inside the driver's own call.

#include "hub_core.h"
#include "proto_commands.h"
#include "proto_frame.h"

#include "log_capture.h"
#include "management_test_fixture.h"
#include "stubs/radio_test_common.h"

#include <gtest/gtest.h>

using namespace esphome::home_io_control;
using namespace management_test;

namespace {

class StateHub : public TestableManagementComponent {
 public:
  using IOHomeControlComponent::radio_state_dirty_;
  using IOHomeControlComponent::send_and_receive_;
};

/// A hub with a device "ABC123" whose radio is attached the way setup() does, and a counter on the state callback.
struct Rig {
  StateHub hub;
  MockRadio radio;
  size_t callbacks{0};
  size_t device_updates{0};
  Rig() {
    setup_component(hub, radio);
    radio.set_state_listener(&hub);  // as setup() does
    hub.radio_state_dirty_ = true;
    hub.add_radio_state_callback([this] { callbacks++; });
    hub.register_device_callback([this](const std::string &, const IoDevice &) { device_updates++; });
  }
  ~Rig() { hub.radio_ = nullptr; }
};

}  // namespace

TEST(HubRadioState, TheFirstPassReportsTheStartStateOnceAndLaterPassesDoNot) {
  Rig rig;
  EXPECT_EQ(rig.callbacks, 0u) << "nothing before the loop runs";

  rig.hub.loop();
  rig.hub.loop();
  rig.hub.loop();

  EXPECT_EQ(rig.callbacks, 1u);
}

TEST(HubRadioState, AFailedRadioIsReportedOnceFromTheLoopAndEveryDeviceIsRepublished) {
  Rig rig;
  rig.hub.loop();
  size_t const updates_before = rig.device_updates;
  ASSERT_FALSE(rig.hub.status_has_warning());

  rig.radio.latch("BUSY stuck high");
  EXPECT_FALSE(rig.hub.status_has_warning()) << "the driver's call only notes the change";
  EXPECT_EQ(rig.device_updates, updates_before);
  rig.hub.loop();
  rig.hub.loop();

  EXPECT_TRUE(rig.hub.radio_stopped_responding());
  EXPECT_EQ(rig.hub.status_warning_count_, 1u);
  EXPECT_EQ(rig.device_updates, updates_before + 1) << "the one device, once";
  EXPECT_EQ(rig.callbacks, 2u) << "the start state and the failure";
}

TEST(HubRadioState, ARecoveredRadioClearsTheReportOnTheNextPass) {
  Rig rig;
  rig.radio.latch("loader without firmware");
  rig.hub.loop();
  ASSERT_TRUE(rig.hub.radio_stopped_responding());

  rig.radio.unlatch();
  rig.hub.loop();

  EXPECT_FALSE(rig.hub.radio_stopped_responding());
  EXPECT_FALSE(rig.hub.status_has_warning());
}

TEST(HubRadioState, AChangeOfTheFirmwareReachesTheCallbacksWithoutAFailure) {
  Rig rig;
  rig.hub.loop();
  RadioFirmwareInfo info;
  info.updatable = true;
  std::snprintf(info.version, sizeof(info.version), "2.0");

  rig.radio.set_firmware_info(info);
  rig.hub.loop();

  EXPECT_EQ(rig.callbacks, 2u);
  EXPECT_FALSE(rig.hub.radio_stopped_responding());
}

TEST(HubRadioState, AChangeRaisedInsideAnExchangeIsActedOnAfterItInTheLoop) {
  Rig rig;
  rig.hub.loop();
  size_t const callbacks_before = rig.callbacks;
  size_t const updates_before = rig.device_updates;
  size_t callbacks_inside = 0;
  size_t updates_inside = 0;
  bool warning_inside = false;
  rig.radio.set_on_send([&] {
    rig.radio.latch("BUSY timeout during the send");
    callbacks_inside = rig.callbacks;
    updates_inside = rig.device_updates;
    warning_inside = rig.hub.status_has_warning();
  });
  IoFrame request{};
  const IoDevice *dev = rig.hub.registry_.get("ABC123");
  create_get_status(request, rig.hub.node_id_, dev->node_id, false);
  IoFrame response{};

  (void) rig.hub.send_and_receive_(request, response, FREQ_CH2);

  EXPECT_EQ(callbacks_inside, callbacks_before) << "no callback ran inside the driver's call";
  EXPECT_EQ(updates_inside, updates_before) << "nothing was published inside the exchange";
  EXPECT_FALSE(warning_inside);
  EXPECT_EQ(rig.callbacks, callbacks_before) << "nor did the exchange's end run them";
  EXPECT_FALSE(rig.hub.status_has_warning());

  rig.hub.loop();

  EXPECT_EQ(rig.callbacks, callbacks_before + 1);
  EXPECT_TRUE(rig.hub.status_has_warning());
  EXPECT_EQ(rig.device_updates, updates_before + 1);
}
