/// @file hub_remote_stop_test.cpp
/// @brief Tests for the one rule of every STOP a device receives (ADR 0145): the remaining-time hold ends, the moving
/// evidence stays and the next status poll is the post-STOP settle read. Covers a STOP of another two-way controller
/// (to a registered device and from a linked controller to its devices) and the hub's own accepted STOP; the one-way
/// remote's STOP is in oneway_rx_test.cpp.

#include "hub_core.h"
#include "hub_internal.h"
#include "proto_commands.h"
#include "proto_constants.h"
#include "proto_frame.h"

#include "hub_operations_fixture.h"
#include "test_helpers.h"
#include "stubs/radio_test_common.h"

using namespace esphome::home_io_control;
using namespace hub_operations_test;

namespace {

/// The hub with the entry point an overheard frame takes.
class StopTestComponent : public TestableComponent {
 public:
  using IOHomeControlComponent::process_received_packet_;
  using IOHomeControlComponent::note_stop_reached_;
};

constexpr uint32_t START_MS = 50000;
constexpr uint32_t COUNT_MS = 60000;  ///< How long a reported remaining time holds the device believed moving.
const uint8_t OTHER_CONTROLLER[NODE_ID_SIZE] = {0x43, 0x44, 0xE3};
const uint8_t UNKNOWN_TARGET[NODE_ID_SIZE] = {0x05, 0x4E, 0x17};  ///< An address the hub has not registered.

/// A two-way EXECUTE with the given main parameter, as another controller sends it.
IoFrame make_execute(const uint8_t src[NODE_ID_SIZE], const uint8_t dst[NODE_ID_SIZE], uint8_t main0) {
  IoFrame f{};
  init_frame(f, /*is_2w=*/true, /*start=*/true, /*end=*/false, /*low_power=*/false);
  set_src(f, src);
  set_dst(f, dst);
  uint8_t data[EXECUTE_MAIN_BYTE_OFFSET + 1] = {};
  data[EXECUTE_MAIN_BYTE_OFFSET] = main0;
  set_cmd(f, CMD_EXECUTE, data, sizeof(data));
  return f;
}

void hear(StopTestComponent &comp, const IoFrame &frame) { comp.process_received_packet_(test::make_rx_packet(frame)); }

uint16_t preamble_of_tx(const MockRadio &radio, size_t index) {
  EXPECT_LT(index, radio.get_tx_configs().size()) << "expected a transmit #" << index;
  return index < radio.get_tx_configs().size() ? radio.get_tx_configs()[index].preamble_len : 0;
}

/// A cover "ABC123" that was last reported moving with a remaining time: evidence and count set.
IoDevice &travelling_cover(StopTestComponent &comp, MockRadio &radio, bool low_power = true) {
  setup_low_power_cover(comp, radio, low_power);
  IoDevice *dev = comp.get_device("ABC123");
  EXPECT_NE(dev, nullptr);
  note_moving_evidence(*dev, esphome::millis());
  note_moving_until(*dev, esphome::millis() + COUNT_MS);
  return *dev;
}

/// Run the device's next status poll against a silent radio; returns the index of its first transmit.
size_t poll_silently(StopTestComponent &comp, MockRadio &radio) {
  esphome::test_clock::advance_ms(STOP_SETTLE_POLL_CAP_MS);
  const size_t before = radio.get_tx_configs().size();
  comp.request_device_status_("ABC123");
  return before;
}

}  // namespace

TEST(HubRemoteStop, AHeardStopEndsTheHoldKeepsTheEvidenceAndMakesTheNextPollShortThenWakeUp) {
  esphome::test_clock::ManualClock clock(START_MS);
  StopTestComponent comp;
  MockRadio radio;
  IoDevice &dev = travelling_cover(comp, radio);
  const uint32_t stamp = dev.last_moving_evidence_ms;
  const uint8_t target[NODE_ID_SIZE] = {0xAB, 0xC1, 0x23};

  hear(comp, make_execute(OTHER_CONTROLLER, target, POS_STOP));

  EXPECT_EQ(dev.moving_until_ms, 0u) << "the STOP voids the count";
  EXPECT_EQ(dev.last_moving_evidence_ms, stamp) << "a motor may still wind down: the evidence stays";
  const size_t before = poll_silently(comp, radio);
  ASSERT_EQ(radio.get_tx_configs().size() - before, static_cast<size_t>(LOW_POWER_SETTLING_ATTEMPTS));
  EXPECT_EQ(preamble_of_tx(radio, before), mock_preamble_bytes(comp.tuning_.start_preamble_ms));
  EXPECT_EQ(preamble_of_tx(radio, before + 1), MOCK_WAKE_PREAMBLE);
  EXPECT_EQ(preamble_of_tx(radio, before + 2), MOCK_WAKE_PREAMBLE);
  EXPECT_EQ(dev.last_moving_evidence_ms, 0u) << "the silent short try spent the evidence: the count no longer holds it";
}

TEST(HubRemoteStop, WithoutAHeardStopTheCountHoldsAndTheNextPollIsOneShortTry) {
  esphome::test_clock::ManualClock clock(START_MS);
  StopTestComponent comp;
  MockRadio radio;
  IoDevice &dev = travelling_cover(comp, radio);
  const uint8_t target[NODE_ID_SIZE] = {0xAB, 0xC1, 0x23};

  hear(comp, make_execute(OTHER_CONTROLLER, target, 0xC8));  // another controller's CLOSE, not a STOP

  EXPECT_NE(dev.moving_until_ms, 0u);
  EXPECT_FALSE(comp.poll_policy_.take_stop_settle("ABC123")) << "no STOP heard: no settle mark";
  const size_t before = poll_silently(comp, radio);
  ASSERT_EQ(radio.get_tx_configs().size() - before, 1u) << "scheduler-owned poll as before: a single try";
  EXPECT_EQ(preamble_of_tx(radio, before), mock_preamble_bytes(comp.tuning_.start_preamble_ms));
  EXPECT_NE(dev.last_moving_evidence_ms, 0u) << "a silent try inside the count is a missed frame, not rest";
}

TEST(HubRemoteStop, AHeardStopForADeviceBelievedAtRestLeadsWithTheWakeUpPreamble) {
  esphome::test_clock::ManualClock clock(START_MS);
  StopTestComponent comp;
  MockRadio radio;
  setup_low_power_cover(comp, radio, /*low_power=*/true);
  IoDevice *dev = comp.get_device("ABC123");
  ASSERT_NE(dev, nullptr);
  ASSERT_EQ(dev->last_moving_evidence_ms, 0u);
  dev->last_status = esphome::millis();  // it reported itself at rest just now, so its state is not unknown
  const uint8_t target[NODE_ID_SIZE] = {0xAB, 0xC1, 0x23};

  hear(comp, make_execute(OTHER_CONTROLLER, target, POS_STOP));

  const size_t before = poll_silently(comp, radio);
  ASSERT_GE(radio.get_tx_configs().size() - before, 1u);
  for (size_t i = before; i < radio.get_tx_configs().size(); ++i)
    EXPECT_EQ(preamble_of_tx(radio, i), MOCK_WAKE_PREAMBLE) << "try " << (i - before);
}

TEST(HubRemoteStop, AHeardStopToADeviceThatIsNotLowPowerChangesNoPreamble) {
  esphome::test_clock::ManualClock clock(START_MS);
  StopTestComponent comp;
  MockRadio radio;
  IoDevice &dev = travelling_cover(comp, radio, /*low_power=*/false);
  const uint8_t target[NODE_ID_SIZE] = {0xAB, 0xC1, 0x23};

  hear(comp, make_execute(OTHER_CONTROLLER, target, POS_STOP));

  EXPECT_EQ(dev.moving_until_ms, 0u);
  const size_t before = poll_silently(comp, radio);
  ASSERT_GE(radio.get_tx_configs().size() - before, 1u);
  for (size_t i = before; i < radio.get_tx_configs().size(); ++i)
    EXPECT_EQ(preamble_of_tx(radio, i), mock_preamble_bytes(comp.tuning_.start_preamble_ms)) << "try " << (i - before);
}

TEST(HubRemoteStop, ALinkedControllersStopReachesEveryDeviceItDrives) {
  esphome::test_clock::ManualClock clock(START_MS);
  StopTestComponent comp;
  MockRadio radio;
  IoDevice &dev = travelling_cover(comp, radio);
  comp.add_linked_remote(node_id_to_string(OTHER_CONTROLLER), "ABC123");
  const uint32_t stamp = dev.last_moving_evidence_ms;

  hear(comp, make_execute(OTHER_CONTROLLER, UNKNOWN_TARGET, POS_STOP));

  EXPECT_EQ(dev.moving_until_ms, 0u);
  EXPECT_EQ(dev.last_moving_evidence_ms, stamp);
  EXPECT_TRUE(comp.poll_policy_.take_stop_settle("ABC123"));
}

TEST(HubRemoteStop, ALinkedControllersMoveLeavesTheCountAlone) {
  esphome::test_clock::ManualClock clock(START_MS);
  StopTestComponent comp;
  MockRadio radio;
  IoDevice &dev = travelling_cover(comp, radio);
  comp.add_linked_remote(node_id_to_string(OTHER_CONTROLLER), "ABC123");

  hear(comp, make_execute(OTHER_CONTROLLER, UNKNOWN_TARGET, 0xC8));

  EXPECT_NE(dev.moving_until_ms, 0u);
  EXPECT_FALSE(comp.poll_policy_.take_stop_settle("ABC123"));
}

TEST(HubRemoteStop, TheSettleMarkSurvivesTheTrackingStartOfTheSameFrame) {
  // The overheard frame arms a tracked poll (begin_tracking() drops a settle mark); the mark is set after.
  esphome::test_clock::ManualClock clock(START_MS);
  StopTestComponent comp;
  MockRadio radio;
  travelling_cover(comp, radio);
  ASSERT_FALSE(comp.poll_policy_.is_tracking_active("ABC123", esphome::millis()));
  const uint8_t target[NODE_ID_SIZE] = {0xAB, 0xC1, 0x23};

  hear(comp, make_execute(OTHER_CONTROLLER, target, POS_STOP));

  EXPECT_TRUE(comp.poll_policy_.is_tracking_active("ABC123", esphome::millis()));
  EXPECT_TRUE(comp.poll_policy_.take_stop_settle("ABC123"));
}

TEST(HubRemoteStop, ARunningTrackingWindowIsNotRestartedByTheStop) {
  esphome::test_clock::ManualClock clock(START_MS);
  StopTestComponent comp;
  MockRadio radio;
  travelling_cover(comp, radio);
  comp.begin_status_poll_tracking_("ABC123", 0);
  const uint32_t deadline = comp.poll_policy_.get_poll_deadline("ABC123");
  esphome::test_clock::advance_ms(5000);

  comp.note_stop_reached_("ABC123");

  EXPECT_EQ(comp.poll_policy_.get_poll_deadline("ABC123"), deadline);
  EXPECT_TRUE(comp.poll_policy_.take_stop_settle("ABC123"));
}

TEST(HubRemoteStop, AnAcceptedOwnStopEndsTheHoldAndKeepsTheEvidence) {
  esphome::test_clock::ManualClock clock(START_MS);
  StopTestComponent comp;
  MockRadio radio;
  IoDevice &dev = travelling_cover(comp, radio);
  const uint32_t stamp = dev.last_moving_evidence_ms;
  radio.queue_rx(test::make_rx_packet(build_challenge_request(dev.node_id, comp.node_id_)));

  ASSERT_TRUE(comp.execute_device_command_("ABC123", CoverCommand::STOP).accepted());

  EXPECT_EQ(dev.moving_until_ms, 0u);
  EXPECT_EQ(dev.last_moving_evidence_ms, stamp);
  EXPECT_TRUE(comp.poll_policy_.take_stop_settle("ABC123"));
}

TEST(HubRemoteStop, AFailedOwnStopKeepsTheCount) {
  esphome::test_clock::ManualClock clock(START_MS);
  StopTestComponent comp;
  MockRadio radio;
  IoDevice &dev = travelling_cover(comp, radio);

  ASSERT_FALSE(comp.execute_device_command_("ABC123", CoverCommand::STOP).accepted());

  EXPECT_NE(dev.moving_until_ms, 0u) << "the device was never told to stop";
}
