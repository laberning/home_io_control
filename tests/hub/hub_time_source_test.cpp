/// @file hub_time_source_test.cpp
/// @brief The hub's time source (IOHomeControlComponent::set_time_source()): a clock object handed to the hub reaches
/// the heater controller as the local date and time, and as no time while the source says it has none (ADR 0144).
///
/// The source is a small fake with the members ESPHome's `time::RealTimeClock` has, so no real time is read and no
/// ESPHome time header is needed.

#include "hub_core.h"
#include "proto_frame.h"
#include "device_heater_clock.h"
#include "proto_private_registers.h"

#include "hub_operations_fixture.h"
#include "stubs/radio_test_common.h"
#include "test_helpers.h"

#include <gtest/gtest.h>

using namespace esphome::home_io_control;
using namespace hub_operations_test;

namespace {

/// The fields of ESPHome's ESPTime the hub reads.
struct FakeLocalTime {
  int year{0};
  int month{0};
  int day_of_month{0};
  int hour{0};
  int minute{0};
  int second{0};
  bool valid{false};
  [[nodiscard]] bool is_valid() const { return valid; }
};

/// The time source: `now()` returns the time it is set to, like `time::RealTimeClock::now()`.
struct FakeTimeSource {
  FakeLocalTime time;
  [[nodiscard]] FakeLocalTime now() const { return time; }
};

/// A radiator that asked for its clock, on a hub with a radio that answers a clock read with 2026-11-29 07:10:01.
IoDevice *make_asking_radiator(TestableComponent &comp, MockRadio &radio) {
  setup_cover_component(comp, radio);
  IoDevice *dev = comp.get_device("ABC123");
  EXPECT_NE(dev, nullptr);
  test::set_kind(*dev, DeviceType::ELECTRICAL_HEATER, 1);
  comp.enable_clock_sync("ABC123");
  return dev;
}

void queue_clock_answers(TestableComponent &comp, MockRadio &radio) {
  radio.queue_rx(test::make_rx_packet(test::make_device_reply(
      comp.node_id_, CMD_WRITE_PRIVATE_ACK, {0x0C, 0x60, 0x01, 0x0F, 0x01, 0x0A, 0x07, 0x1D, 0x06, 0x0B, 0xEA, 0x07},
      test::DEVICE_ABC123_ID)));
  radio.queue_rx(test::make_rx_packet(
      test::make_device_reply(comp.node_id_, CMD_WRITE_PRIVATE_ACK, {0x0C, 0x61, 0x01, 0x0F}, test::DEVICE_ABC123_ID)));
  radio.queue_rx(test::make_rx_packet(test::make_device_reply(
      comp.node_id_, CMD_WRITE_PRIVATE_ACK, {0x0C, 0x60, 0x01, 0x0F, 0x01, 0x0A, 0x09, 0x1D, 0x06, 0x0B, 0xEA, 0x07},
      test::DEVICE_ABC123_ID)));
}

}  // namespace

TEST(HubTimeSource, ATimeHandedToTheHubReachesTheHeaterControllerAsTheLocalFieldsItWrites) {
  TestableComponent comp;
  MockRadio radio;
  make_asking_radiator(comp, radio);
  FakeTimeSource source{
      {.year = 2026, .month = 11, .day_of_month = 29, .hour = 9, .minute = 10, .second = 1, .valid = true}};
  comp.set_time_source(&source);
  queue_clock_answers(comp, radio);

  comp.heater_controller_.check_heater_clock("ABC123", EXCHANGE_RETRY_COUNT);

  // The read, the write and the read-back.
  ASSERT_EQ(radio.get_sent_data().size(), 3u);
  const auto &write = radio.get_sent_data()[1];
  EXPECT_EQ(std::vector<uint8_t>(write.begin() + 9, write.begin() + 9 + HEATER_CLOCK_PAYLOAD_SIZE),
            (std::vector<uint8_t>{0x0C, 0x61, 0x01, 0x0F, 0x01, 0x0A, 0x09, 0x1D, 0x06, 0x0B, 0xEA, 0x07}))
      << "the hub's local time 2026-11-29 09:10:01, Sunday";
}

TEST(HubTimeSource, ATimeSourceThatSaysItsTimeIsNotValidYetIsNoTimeAndNothingIsSent) {
  TestableComponent comp;
  MockRadio radio;
  make_asking_radiator(comp, radio);
  FakeTimeSource source{{.year = 1970, .month = 1, .day_of_month = 1, .valid = false}};
  comp.set_time_source(&source);
  queue_clock_answers(comp, radio);

  comp.heater_controller_.check_heater_clock("ABC123", EXCHANGE_RETRY_COUNT);

  EXPECT_TRUE(radio.get_sent_data().empty());

  // The source asked again at the next check: the time has become valid.
  source.time = {.year = 2026, .month = 11, .day_of_month = 29, .hour = 9, .minute = 10, .second = 1, .valid = true};
  comp.heater_controller_.check_heater_clock("ABC123", EXCHANGE_RETRY_COUNT);
  EXPECT_EQ(radio.get_sent_data().size(), 3u);
}

TEST(HubTimeSource, AHubWithoutATimeSourceSendsNoClockFrameToAHeaterThatAsked) {
  TestableComponent comp;
  MockRadio radio;
  make_asking_radiator(comp, radio);
  queue_clock_answers(comp, radio);

  comp.heater_controller_.check_heater_clock("ABC123", EXCHANGE_RETRY_COUNT);

  EXPECT_TRUE(radio.get_sent_data().empty());
}
