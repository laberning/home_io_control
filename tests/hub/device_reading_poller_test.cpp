/// @file device_reading_poller_test.cpp
/// @brief DeviceReadingPoller without a hub: a value stored and announced, an unchanged value, a miss counted and a
/// stale value dropped, a refusal with COMMAND_UNKNOWN ending the poll, a read deferred while the device moves and a
/// changed limit queueing a status read (DeviceReadingPollerFixture).
/// @ingroup hioc_hub
///
/// The rain reading stands for every reading read by one frame: it is the one whose change can move the device. What
/// crosses the hub's own bookkeeping (the exchange, the loop that finds the due readings, the transfer reader) is
/// tested through the hub in hub_rain_poll_test.cpp, hub_event_poll_test.cpp and hub_device_reading_test.cpp.

#include "device_reading_poller.h"
#include "proto_commands.h"
#include "proto_constants.h"
#include "proto_device_readings.h"

#include "device_reading_poller_fixture.h"
#include "esphome/core/hal.h"
#include "esphome/core/helpers.h"

#include <gtest/gtest.h>

#include <optional>

using namespace esphome::home_io_control;
using namespace device_reading_poller_test;

namespace {

constexpr uint32_t RAIN_INTERVAL_MS = 15 * 60 * 1000;
constexpr uint16_t DRY_LIMIT_RAW = 0x0000;  ///< The minimum limit of a device that is not held by rain.
constexpr uint16_t WET_LIMIT_RAW = 0xBA00;  ///< The minimum limit a window reports under rain.

constexpr std::optional<float> DRY = 0.0F;
constexpr std::optional<float> RAIN = 1.0F;

/// A cover opted into the rain reading, with a count of the announcements to its entities.
class DeviceReadingPollerTest : public ::testing::Test {
 protected:
  void SetUp() override {
    fixture.add_cover();
    fixture.poller.set_poll_interval(fixture.DEVICE_ID, DeviceReading::RAIN, RAIN_INTERVAL_MS);
    fixture.registry.subscribe([this](const std::string &, const IoDevice &) { announcements++; });
  }

  IoDevice &device() { return *fixture.registry.get(fixture.DEVICE_ID); }
  std::optional<float> rain() { return reading_value(device(), DeviceReading::RAIN); }
  bool read_rain() { return fixture.poller.read(fixture.DEVICE_ID, DeviceReading::RAIN); }
  std::string rain_key() const { return DeviceReadingPoller::reading_key(fixture.DEVICE_ID, DeviceReading::RAIN); }

  /// A device answer of another shape than the limitation reply: a miss at once.
  void answer_with_another_shape() {
    IoFrame reply{};
    init_frame(reply, true, false, true, false);
    set_dst(reply, fixture.node_id);
    set_src(reply, fixture.DEVICE_NODE_ID);
    set_cmd(reply, CMD_PRIVATE_RESP, nullptr, 0);
    fixture.answer_with(RequestResult::REPLY, reply);
  }

  DeviceReadingPollerFixture fixture;
  int announcements{0};
};

}  // namespace

// === A value ===

TEST_F(DeviceReadingPollerTest, AnAnsweredReadingIsStoredAndAnnounced) {
  fixture.answer_with_limitation(DRY_LIMIT_RAW);

  EXPECT_TRUE(read_rain());

  EXPECT_EQ(rain(), DRY);
  EXPECT_EQ(announcements, 1);
  ASSERT_EQ(fixture.exchanges.size(), 1u);
  EXPECT_EQ(fixture.exchanges[0].device_id, fixture.DEVICE_ID);
  EXPECT_EQ(fixture.exchanges[0].request.cmd, CMD_LIMITATION_STATUS_REQ) << "the request is the limitation read";
  EXPECT_EQ(fixture.exchanges[0].max_tries, PERIODIC_POLL_MAX_TRIES);
}

TEST_F(DeviceReadingPollerTest, AnUnchangedValueStaysAndReadsNoStatus) {
  fixture.answer_with_limitation(DRY_LIMIT_RAW);
  fixture.answer_with_limitation(DRY_LIMIT_RAW);

  EXPECT_TRUE(read_rain());
  EXPECT_TRUE(read_rain());

  EXPECT_EQ(rain(), DRY);
  EXPECT_TRUE(fixture.status_requests.empty());
  EXPECT_EQ(announcements, 2) << "every outcome is announced: the link health moved too";
}

TEST_F(DeviceReadingPollerTest, AChangedLimitQueuesAStatusRead) {
  fixture.answer_with_limitation(DRY_LIMIT_RAW);
  fixture.answer_with_limitation(WET_LIMIT_RAW);

  EXPECT_TRUE(read_rain());
  EXPECT_TRUE(fixture.status_requests.empty()) << "the first value is no change";
  EXPECT_TRUE(read_rain());

  EXPECT_EQ(rain(), RAIN);
  ASSERT_EQ(fixture.status_requests.size(), 1u) << "a window that rain closes may have moved without a word";
  EXPECT_EQ(fixture.status_requests[0], fixture.DEVICE_ID);
}

// === A miss ===

TEST_F(DeviceReadingPollerTest, AMissIsCountedAndTheStaleValueIsDroppedAtTheThird) {
  fixture.answer_with_limitation(DRY_LIMIT_RAW);
  ASSERT_TRUE(read_rain());

  for (uint8_t miss = 1; miss < PERIODIC_POLL_FAILURES_BEFORE_UNKNOWN; ++miss) {
    answer_with_another_shape();
    EXPECT_FALSE(read_rain());
    EXPECT_EQ(fixture.policy.get_failures(rain_key()), miss);
    EXPECT_EQ(rain(), DRY) << "the last value stays while the miss count is below the limit";
  }

  answer_with_another_shape();
  EXPECT_FALSE(read_rain());

  EXPECT_EQ(rain(), std::nullopt) << "a reading that has gone stale is no longer shown";
}

TEST_F(DeviceReadingPollerTest, AnAnsweredReadingClearsTheMissCount) {
  answer_with_another_shape();
  EXPECT_FALSE(read_rain());
  ASSERT_EQ(fixture.policy.get_failures(rain_key()), 1u);

  fixture.answer_with_limitation(DRY_LIMIT_RAW);
  EXPECT_TRUE(read_rain());

  EXPECT_EQ(fixture.policy.get_failures(rain_key()), 0u);
}

// === A refusal ===

TEST_F(DeviceReadingPollerTest, ARefusalWithCommandUnknownEndsThePollAndDropsTheValue) {
  fixture.answer_with_limitation(DRY_LIMIT_RAW);
  ASSERT_TRUE(read_rain());
  fixture.answer_with_error(RESULT_COMMAND_UNKNOWN);

  EXPECT_FALSE(read_rain());

  EXPECT_TRUE(reading_absent(device(), DeviceReading::RAIN));
  EXPECT_EQ(rain(), std::nullopt) << "the value held before is dropped with the reading";
  EXPECT_EQ(fixture.policy.get_interval(rain_key()), 0u) << "off the schedule until the next boot";

  const size_t sent = fixture.exchanges.size();
  EXPECT_FALSE(read_rain());
  EXPECT_EQ(fixture.exchanges.size(), sent) << "the reading is not asked for again";
}

TEST_F(DeviceReadingPollerTest, AnotherErrorReplyIsOnlyAMissedPoll) {
  fixture.answer_with_error(RESULT_PARAMETER_LIMITATION_ADJUSTMENT);

  EXPECT_FALSE(read_rain());

  EXPECT_FALSE(reading_absent(device(), DeviceReading::RAIN));
  EXPECT_EQ(fixture.policy.get_failures(rain_key()), 1u);
  EXPECT_EQ(fixture.policy.get_interval(rain_key()), RAIN_INTERVAL_MS) << "the poll goes on";
}

// === A moving device ===

TEST_F(DeviceReadingPollerTest, AMovingDeviceIsNotAskedAndTheNextPollMovesForward) {
  esphome::test_clock::ManualClock clock;
  esphome::test_random::set(UINT32_MAX);
  // The first poll lands at the far end of the jitter, so the deferral has to move it forward.
  fixture.poller.set_poll_interval(fixture.DEVICE_ID, DeviceReading::RAIN, RAIN_INTERVAL_MS);
  device().is_stopped = false;
  const uint32_t now = esphome::millis();

  EXPECT_FALSE(read_rain());

  EXPECT_TRUE(fixture.exchanges.empty()) << "nothing is sent to a moving device";
  EXPECT_EQ(fixture.policy.get_next_poll(rain_key()), now + PERIODIC_POLL_MOVING_RETRY_MS);
  EXPECT_EQ(fixture.policy.get_failures(rain_key()), 0u) << "waiting for a manoeuvre is not a miss";
}

// === Scheduling ===

TEST_F(DeviceReadingPollerTest, AReadingWithAnIntervalHasAScheduleEntryAndZeroRemovesItsSchedule) {
  EXPECT_TRUE(fixture.poller.has_poll(fixture.DEVICE_ID, DeviceReading::RAIN));
  const DeviceReadingPoll *poll = fixture.poller.find_poll(rain_key());
  ASSERT_NE(poll, nullptr);
  EXPECT_EQ(poll->device_id, fixture.DEVICE_ID);
  EXPECT_EQ(poll->reading, DeviceReading::RAIN);

  fixture.poller.set_poll_interval(fixture.DEVICE_ID, DeviceReading::RAIN, 0);

  EXPECT_EQ(fixture.policy.get_interval(rain_key()), 0u);
}

TEST_F(DeviceReadingPollerTest, AReadingOfAnUnknownDeviceIsNotScheduled) {
  fixture.poller.set_poll_interval("NOPE00", DeviceReading::RAIN, RAIN_INTERVAL_MS);

  EXPECT_FALSE(fixture.poller.has_poll("NOPE00", DeviceReading::RAIN));
}

// === A heater's read-back ===

namespace {

/// A data-object reading a roller shutter can have (it carries LEVELS), so only the schedule decides a read-back.
constexpr DeviceReadingRow DATA_OBJECT_READINGS[] = {
    {.name = "energy_total",
     .source = DataObjectSource{.recipe = 0,
                                .offset = 0x0010,
                                .first = 2,
                                .length = 3,
                                .codec = ValueCodec::MARKED_U16_BE,
                                .max_value = 0},
     .reading = DeviceReading::ENERGY_TOTAL,
     .poll = ReadingPoll::WHEN_ASKED,
     .feature = DeviceFeature::LEVELS},
};

}  // namespace

TEST(DeviceReadingPollerReadBack, AReadingWithoutAScheduleIsNotReadBackAndOneWithAScheduleIs) {
  const ScopedReadingTable tables{DATA_OBJECT_READINGS};  // declared before the fixture, so it outlives it
  DeviceReadingPollerFixture fixture;
  fixture.add_cover();

  EXPECT_FALSE(fixture.poller.read_data_object(fixture.DEVICE_ID, DeviceReading::ENERGY_TOTAL, false))
      << "no entity shows the reading";
  EXPECT_TRUE(fixture.transfer_reads.empty());

  fixture.poller.set_poll_interval(fixture.DEVICE_ID, DeviceReading::ENERGY_TOTAL, DEVICE_READING_MIN_INTERVAL_MS);
  EXPECT_TRUE(fixture.poller.read_data_object(fixture.DEVICE_ID, DeviceReading::ENERGY_TOTAL, false));

  ASSERT_EQ(fixture.transfer_reads.size(), 1u);
  EXPECT_EQ(fixture.transfer_reads[0].device_id, fixture.DEVICE_ID);
  EXPECT_EQ(fixture.transfer_reads[0].offset, 0x0010);
}
