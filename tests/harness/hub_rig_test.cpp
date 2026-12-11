/// @file
/// @brief Test of the shared hub rig: a hub started by test::start_hub() works on its MockRadio.

#include <gtest/gtest.h>

#include "hub_rig.h"
#include "stubs/radio_test_common.h"
#include "test_helpers.h"

using namespace esphome::home_io_control;

namespace {

constexpr uint8_t NODE_ID[NODE_ID_SIZE] = {0xC0, 0xFF, 0xEE};
constexpr uint8_t KEY[AES_KEY_SIZE] = {0x00, 0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77,
                                       0x88, 0x99, 0xAA, 0xBB, 0xCC, 0xDD, 0xEE, 0xFF};

}  // namespace

TEST(HubRig, AStartedHubSendsAStatusReadThroughTheMockRadio) {
  test::TestableHub hub;
  MockRadio radio;
  test::start_hub(hub, radio, NODE_ID, KEY);
  hub.add_device("ABC123");
  test::set_kind(*hub.get_device("ABC123"), DeviceType::ROLLER_SHUTTER);

  EXPECT_FALSE(hub.request_device_status_("ABC123")) << "no device answers on the MockRadio";

  EXPECT_FALSE(radio.get_sent_data().empty()) << "the read reached the radio the rig attached";
}

TEST(HubRig, StartingTheHubSetsItsIdentityAndMakesItTheRadiosStateListener) {
  test::TestableHub hub;
  MockRadio radio;
  test::start_hub(hub, radio, NODE_ID, KEY);

  EXPECT_TRUE(hub.initialized_);
  EXPECT_EQ(hub.radio_, &radio);
  EXPECT_TRUE(hub.radio_state_dirty_) << "the first loop() pass reports the state the radio starts in";
  EXPECT_EQ(0, std::memcmp(hub.node_id_, NODE_ID, NODE_ID_SIZE));
  EXPECT_EQ(0, std::memcmp(hub.system_key_, KEY, AES_KEY_SIZE));
}
