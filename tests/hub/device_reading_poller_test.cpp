/// @file device_reading_poller_test.cpp
/// @brief DeviceReadingPoller without a hub: a value stored and announced, an unchanged value, a miss counted and a
/// stale value dropped, a refusal with COMMAND_UNKNOWN ending the poll, a read deferred while the device moves and a
/// changed limit queueing a status read (DeviceReadingPollerFixture).
/// @ingroup hioc_hub
///
/// The rain reading stands for every reading read by one frame: it is the one whose change can move the device. What
/// crosses the hub's own bookkeeping (the exchange, the loop that finds the due readings, the transfer reader) is
/// tested through the hub in hub_rain_poll_test.cpp, hub_event_poll_test.cpp and hub_device_reading_test.cpp.

#include "reading_poller.h"
#include "proto_commands.h"
#include "proto_constants.h"
#include "device_readings.h"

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
  EXPECT_EQ(reading_answers(device(), DeviceReading::RAIN), 2) << "the same value again is an answer (ADR 0179)";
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
  EXPECT_EQ(reading_answers(device(), DeviceReading::RAIN), 1) << "the device answered once; dropping is the hub's";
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

// === Zones ===

namespace {

/// Register "ABC123" as an Atlantic heat pump, a kind with two zones.
IoDevice *add_heat_pump(DeviceReadingPollerFixture &fixture) {
  DeviceConfig config;
  config.type = DeviceType::HEAT_PUMP;
  config.subtype = 1;
  fixture.registry.add(fixture.DEVICE_ID, config);
  return fixture.registry.get(fixture.DEVICE_ID);
}

constexpr ReadingRef ZONE_1{DeviceReading::ATLANTIC_ZONE_TEMPERATURE};
constexpr ReadingRef ZONE_2{DeviceReading::ATLANTIC_ZONE_TEMPERATURE, 2};

}  // namespace

TEST(DeviceReadingPollerZones, EachZoneHasItsOwnScheduleEntryAndValue) {
  DeviceReadingPollerFixture fixture;
  IoDevice *dev = add_heat_pump(fixture);
  fixture.poller.set_poll_interval(fixture.DEVICE_ID, ZONE_1, DEVICE_READING_MIN_INTERVAL_MS);
  fixture.poller.set_poll_interval(fixture.DEVICE_ID, ZONE_2, DEVICE_READING_MIN_INTERVAL_MS);
  EXPECT_NE(DeviceReadingPoller::reading_key(fixture.DEVICE_ID, ZONE_1),
            DeviceReadingPoller::reading_key(fixture.DEVICE_ID, ZONE_2));

  EXPECT_TRUE(fixture.poller.read(fixture.DEVICE_ID, ZONE_2));
  ASSERT_EQ(fixture.transfer_reads.size(), 1u);
  EXPECT_EQ(fixture.transfer_reads[0].offset, 0x018B);
  fixture.transfer_done(TransferOutcome::READ, std::vector<uint8_t>{0x80, 0x00, 0xD5});
  EXPECT_EQ(reading_value(*dev, ZONE_2), std::optional<float>(21.3F));
  EXPECT_EQ(reading_value(*dev, ZONE_1), std::nullopt) << "the first zone was not read";

  EXPECT_TRUE(fixture.poller.read(fixture.DEVICE_ID, ZONE_1));
  ASSERT_EQ(fixture.transfer_reads.size(), 2u);
  EXPECT_EQ(fixture.transfer_reads[1].offset, 0x018A);
}

TEST(DeviceReadingPollerZones, AReadInFlightAndAReadBackBelongToOneZone) {
  DeviceReadingPollerFixture fixture;
  IoDevice *dev = add_heat_pump(fixture);
  // A unit whose commands wait reads back with a read of its own (hub_command_wait_test.cpp); this is the other path.
  dev->features = dev->features.without(device_feature::COMMANDS_WAIT_FOR_TRANSPORT);
  fixture.poller.set_poll_interval(fixture.DEVICE_ID, ZONE_1, DEVICE_READING_MIN_INTERVAL_MS);
  fixture.poller.set_poll_interval(fixture.DEVICE_ID, ZONE_2, DEVICE_READING_MIN_INTERVAL_MS);

  ASSERT_TRUE(fixture.poller.read(fixture.DEVICE_ID, ZONE_2));
  const TransferReadDone zone_2_done = fixture.transfer_done;
  EXPECT_FALSE(fixture.poller.read(fixture.DEVICE_ID, ZONE_2)) << "still in flight";
  EXPECT_TRUE(fixture.poller.read(fixture.DEVICE_ID, ZONE_1)) << "the other zone's read does not wait for it";
  const TransferReadDone zone_1_done = fixture.transfer_done;

  // The second zone is read back twice after a write: its first answer is discarded, the first zone's is not.
  fixture.poller.read_data_object(fixture.DEVICE_ID, ZONE_2, /*twice=*/true);
  zone_1_done(TransferOutcome::READ, std::vector<uint8_t>{0x80, 0x00, 0xC8});
  EXPECT_EQ(reading_value(*dev, ZONE_1), std::optional<float>(20.0F));
  zone_2_done(TransferOutcome::READ, std::vector<uint8_t>{0x80, 0x00, 0xD5});
  EXPECT_EQ(reading_value(*dev, ZONE_2), std::nullopt);
  ASSERT_EQ(fixture.transfer_reads.size(), 3u) << "the second zone is read once more";
  EXPECT_EQ(fixture.transfer_reads[2].offset, 0x018B);
}

TEST(DeviceReadingPollerZones, AZoneThatIsRefusedLeavesTheOtherOnTheSchedule) {
  DeviceReadingPollerFixture fixture;
  IoDevice *dev = add_heat_pump(fixture);
  fixture.poller.set_poll_interval(fixture.DEVICE_ID, ZONE_1, DEVICE_READING_MIN_INTERVAL_MS);
  fixture.poller.set_poll_interval(fixture.DEVICE_ID, ZONE_2, DEVICE_READING_MIN_INTERVAL_MS);

  ASSERT_TRUE(fixture.poller.read(fixture.DEVICE_ID, ZONE_2));
  fixture.transfer_done(TransferOutcome::NO_SUCH_OBJECT, {});

  EXPECT_TRUE(reading_absent(*dev, ZONE_2));
  EXPECT_FALSE(reading_absent(*dev, ZONE_1));
  EXPECT_FALSE(fixture.poller.read(fixture.DEVICE_ID, ZONE_2));
  EXPECT_TRUE(fixture.poller.read(fixture.DEVICE_ID, ZONE_1));
}

TEST(DeviceReadingPollerZones, AReadingOfTheWholeUnitIsNotScheduledForAFurtherZone) {
  DeviceReadingPollerFixture fixture;
  add_heat_pump(fixture);
  const ReadingRef energy{DeviceReading::HEAT_PUMP_TOTAL_ENERGY, 2};

  fixture.poller.set_poll_interval(fixture.DEVICE_ID, energy, DEVICE_READING_MIN_INTERVAL_MS);

  EXPECT_FALSE(fixture.poller.has_poll(fixture.DEVICE_ID, energy));
  EXPECT_FALSE(fixture.poller.read(fixture.DEVICE_ID, energy));
  EXPECT_TRUE(fixture.transfer_reads.empty());
}

// === A table of all zones (ADR 0177) ===

namespace {

/// The room temperatures of an Atlantic heat pump as a table at 0x0189, beside the single entries at 0x018A and 0x018B.
constexpr DeviceReadingRow TABLE_READINGS[] = {
    {.name = "atlantic_zone_temperature",
     .source = DataObjectSource{.recipe = 0,
                                .offset = 0x018A,
                                .first = 0,
                                .length = 3,
                                .codec = ValueCodec::MARKED_TENTHS_S16_BE,
                                .max_value = 0,
                                .zone_distance = 1,
                                .table = DataObjectTable{.offset = 0x0189, .first = 1, .zone_bytes = 2}},
     .reading = DeviceReading::ATLANTIC_ZONE_TEMPERATURE,
     .poll = ReadingPoll::WHEN_ASKED,
     .scope = ReadingScope::ZONE},
};

/// The table a heat pump with two zones answered (issue #244): 19.0 and 21.3 degrees.
const std::vector<uint8_t> BOTH_ZONES = {0x80, 0x00, 0xBE, 0x00, 0xD5};

/// A heat pump with both zones' room temperature on the schedule.
class DeviceReadingPollerTableTest : public ::testing::Test {
 protected:
  void SetUp() override {
    add_heat_pump(fixture);
    schedule_both_zones();
  }
  void schedule_both_zones() {
    fixture.poller.set_poll_interval(fixture.DEVICE_ID, ZONE_1, DEVICE_READING_MIN_INTERVAL_MS);
    fixture.poller.set_poll_interval(fixture.DEVICE_ID, ZONE_2, DEVICE_READING_MIN_INTERVAL_MS);
  }

  IoDevice &device() { return *fixture.registry.get(fixture.DEVICE_ID); }
  std::optional<float> value(ReadingRef zone) { return reading_value(device(), zone); }
  static std::string key(ReadingRef zone) {
    return DeviceReadingPoller::reading_key(DeviceReadingPollerFixture::DEVICE_ID, zone);
  }
  uint8_t misses(ReadingRef zone) { return fixture.policy.get_failures(key(zone)); }
  /// One scheduled read of the table, asked for by `zone`, ended as given.
  void read_table(ReadingRef zone, TransferOutcome outcome, const std::vector<uint8_t> &data = {}) {
    ASSERT_TRUE(fixture.poller.read(fixture.DEVICE_ID, zone));
    fixture.transfer_done(outcome, data);
  }

  esphome::test_clock::ManualClock clock{200000};
  const ScopedReadingTable tables{TABLE_READINGS};  ///< Declared before the fixture, so it outlives it.
  DeviceReadingPollerFixture fixture;
};

}  // namespace

TEST_F(DeviceReadingPollerTableTest, OneReadOfTheTableGivesEveryZoneItsValue) {
  read_table(ZONE_2, TransferOutcome::READ, BOTH_ZONES);

  ASSERT_EQ(fixture.transfer_reads.size(), 1u);
  EXPECT_EQ(fixture.transfer_reads[0].offset, 0x0189);
  EXPECT_EQ(value(ZONE_1), std::optional<float>(19.0F));
  EXPECT_EQ(value(ZONE_2), std::optional<float>(21.3F));
}

TEST_F(DeviceReadingPollerTableTest, AZoneInAReadOfTheTableIsNotReadAgainUntilItEnded) {
  ASSERT_TRUE(fixture.poller.read(fixture.DEVICE_ID, ZONE_1));
  EXPECT_FALSE(fixture.poller.read(fixture.DEVICE_ID, ZONE_1));
  EXPECT_FALSE(fixture.poller.read(fixture.DEVICE_ID, ZONE_2));
  ASSERT_EQ(fixture.transfer_reads.size(), 1u);

  fixture.transfer_done(TransferOutcome::READ, BOTH_ZONES);
  EXPECT_TRUE(fixture.poller.read(fixture.DEVICE_ID, ZONE_2));
  EXPECT_EQ(fixture.transfer_reads.size(), 2u);
}

TEST_F(DeviceReadingPollerTableTest, AZoneWhoseBytesAreMissingCountsAMissOfItsOwn) {
  read_table(ZONE_1, TransferOutcome::READ, BOTH_ZONES);

  read_table(ZONE_1, TransferOutcome::READ, {0x80, 0x00, 0xC8});

  EXPECT_EQ(value(ZONE_1), std::optional<float>(20.0F));
  EXPECT_EQ(misses(ZONE_1), 0u);
  EXPECT_EQ(value(ZONE_2), std::optional<float>(21.3F)) << "a miss keeps the last value";
  EXPECT_EQ(misses(ZONE_2), 1u);
}

TEST_F(DeviceReadingPollerTableTest, AShortAnswerIsAMissForEveryZone) {
  read_table(ZONE_1, TransferOutcome::INCOMPLETE, {0x80, 0x00, 0xBE});

  EXPECT_EQ(misses(ZONE_1), 1u);
  EXPECT_EQ(misses(ZONE_2), 1u);
  EXPECT_EQ(value(ZONE_1), std::nullopt) << "the part read is not used";
}

TEST_F(DeviceReadingPollerTableTest, ADueZoneTakesTheOthersAlongSoTheyAreNotDueOfTheirOwn) {
  const uint32_t due_at = esphome::millis() + DEVICE_READING_FIRST_READ_DELAY_MS;
  fixture.policy.set_first_poll(key(ZONE_1), DEVICE_READING_FIRST_READ_DELAY_MS, esphome::millis());
  fixture.policy.set_first_poll(key(ZONE_2), DEVICE_READING_MIN_INTERVAL_MS, esphome::millis());
  esphome::test_clock::advance_ms(DEVICE_READING_FIRST_READ_DELAY_MS);
  const std::optional<std::string> due = fixture.policy.pop_due_device(due_at, 0);
  ASSERT_EQ(due, key(ZONE_1));

  fixture.poller.take_zones_along(*due);

  EXPECT_GE(fixture.policy.get_next_poll(key(ZONE_2)) - due_at,
            periodic_poll_jittered_interval_ms(DEVICE_READING_MIN_INTERVAL_MS, 0));
}

TEST_F(DeviceReadingPollerTableTest, SilenceAsksOnceMoreAndThenCountsOneMissForEachZone) {
  esphome::test_clock::advance_ms(UINT32_MAX - 30000 - esphome::millis());  // the retry is due after the millis() wrap
  schedule_both_zones();
  read_table(ZONE_1, TransferOutcome::NO_ANSWER);
  EXPECT_TRUE(fixture.policy.retry_armed(key(ZONE_1)));
  EXPECT_TRUE(fixture.policy.retry_armed(key(ZONE_2)));
  EXPECT_EQ(misses(ZONE_1) + misses(ZONE_2), 0);

  esphome::test_clock::advance_ms(PERIODIC_POLL_MISS_RETRY_MS);
  const std::optional<std::string> due = fixture.policy.pop_due_device(esphome::millis(), 0);
  ASSERT_TRUE(due.has_value());
  fixture.poller.take_zones_along(*due);
  EXPECT_FALSE(fixture.policy.has_due(esphome::millis())) << "one retry for both zones";
  read_table(ZONE_1, TransferOutcome::NO_ANSWER);

  EXPECT_EQ(misses(ZONE_1), 1u);
  EXPECT_EQ(misses(ZONE_2), 1u);
}

// A read-back that only one zone made arms the retry of that zone alone. The zones must be back in step with the next
// read of the table, or a silent device is asked every minute for good, by one zone's retry after the other's.
TEST_F(DeviceReadingPollerTableTest, AnUnansweredReadBackOfOneZoneDoesNotKeepTheZonesRetryingInTurn) {
  read_table(ZONE_1, TransferOutcome::READ, BOTH_ZONES);
  ASSERT_TRUE(fixture.poller.read_data_object(fixture.DEVICE_ID, ZONE_2, /*twice=*/false));
  fixture.transfer_done(TransferOutcome::NO_ANSWER, {});
  ASSERT_TRUE(fixture.policy.retry_armed(key(ZONE_2)));
  fixture.policy.set_first_poll(key(ZONE_1), DEVICE_READING_MIN_INTERVAL_MS, esphome::millis());

  esphome::test_clock::advance_ms(PERIODIC_POLL_MISS_RETRY_MS);
  const std::optional<std::string> due = fixture.policy.pop_due_device(esphome::millis(), 0);
  ASSERT_EQ(due, key(ZONE_2));
  fixture.poller.take_zones_along(*due);
  read_table(ZONE_2, TransferOutcome::NO_ANSWER);

  for (const ReadingRef zone : {ZONE_1, ZONE_2}) {
    EXPECT_FALSE(fixture.policy.retry_armed(key(zone)));
    EXPECT_EQ(misses(zone), 1u);
  }
  EXPECT_FALSE(fixture.policy.has_due(esphome::millis() + PERIODIC_POLL_MISS_RETRY_MS)) << "back to the interval";
}

TEST_F(DeviceReadingPollerTableTest, AnAbandonedReadIsAskedAgainSoonForEveryZoneWithoutAMiss) {
  read_table(ZONE_1, TransferOutcome::ABANDONED);

  for (const ReadingRef zone : {ZONE_1, ZONE_2}) {
    EXPECT_LE(fixture.policy.get_next_poll(key(zone)) - esphome::millis(), PERIODIC_POLL_MISS_RETRY_MS);
    EXPECT_EQ(misses(zone), 0u);
  }
}

TEST_F(DeviceReadingPollerTableTest, ATableTheDeviceDoesNotHaveIsAbsentForEveryZone) {
  read_table(ZONE_1, TransferOutcome::NO_SUCH_OBJECT);

  EXPECT_TRUE(reading_absent(device(), ZONE_1));
  EXPECT_TRUE(reading_absent(device(), ZONE_2));
  EXPECT_FALSE(fixture.poller.read(fixture.DEVICE_ID, ZONE_2));
  EXPECT_EQ(fixture.policy.get_interval(key(ZONE_2)), 0u);
}

TEST_F(DeviceReadingPollerTableTest, AZoneThatIsOffTheScheduleIsLeftOutOfTheRead) {
  fixture.poller.set_poll_interval(fixture.DEVICE_ID, ZONE_2, 0);

  read_table(ZONE_1, TransferOutcome::READ, BOTH_ZONES);

  EXPECT_EQ(value(ZONE_1), std::optional<float>(19.0F));
  EXPECT_EQ(value(ZONE_2), std::nullopt) << "no entity shows it";
}

TEST_F(DeviceReadingPollerTableTest, AReadBackReadsTheWrittenZonesEntryBesideAReadOfTheTable) {
  ASSERT_TRUE(fixture.poller.read(fixture.DEVICE_ID, ZONE_1));
  const TransferReadDone table_done = fixture.transfer_done;

  ASSERT_TRUE(fixture.poller.read_data_object(fixture.DEVICE_ID, ZONE_2, /*twice=*/true));
  ASSERT_EQ(fixture.transfer_reads.size(), 2u);
  EXPECT_EQ(fixture.transfer_reads[1].offset, 0x018B);

  table_done(TransferOutcome::READ, BOTH_ZONES);
  EXPECT_EQ(value(ZONE_2), std::optional<float>(21.3F));
  fixture.transfer_done(TransferOutcome::READ, {0x80, 0x00, 0xC8});  // discarded: the value before the write
  ASSERT_EQ(fixture.transfer_reads.size(), 3u) << "the table's answer did not use up the second read";
  EXPECT_EQ(fixture.transfer_reads[2].offset, 0x018B);
  fixture.transfer_done(TransferOutcome::READ, {0x80, 0x00, 0xC8});

  EXPECT_EQ(value(ZONE_2), std::optional<float>(20.0F));
  EXPECT_EQ(value(ZONE_1), std::optional<float>(19.0F));
}

// Whichever of two reads side by side finds the reading absent has the last word: the reading is off the schedule, so a
// value stored after that would never be read again.
TEST_F(DeviceReadingPollerTableTest, AValueThatArrivesAfterTheReadingWasFoundAbsentIsNotKept) {
  ASSERT_TRUE(fixture.poller.read(fixture.DEVICE_ID, ZONE_1));
  const TransferReadDone table_done = fixture.transfer_done;
  ASSERT_TRUE(fixture.poller.read_data_object(fixture.DEVICE_ID, ZONE_2, /*twice=*/false));
  fixture.transfer_done(TransferOutcome::NO_SUCH_OBJECT, {});
  table_done(TransferOutcome::READ, BOTH_ZONES);
  EXPECT_TRUE(reading_absent(device(), ZONE_2));
  EXPECT_EQ(value(ZONE_2), std::nullopt);
  EXPECT_EQ(value(ZONE_1), std::optional<float>(19.0F));

  ASSERT_TRUE(fixture.poller.read(fixture.DEVICE_ID, ZONE_1));
  const TransferReadDone second_table_done = fixture.transfer_done;
  ASSERT_TRUE(fixture.poller.read_data_object(fixture.DEVICE_ID, ZONE_1, /*twice=*/false));
  second_table_done(TransferOutcome::NO_SUCH_OBJECT, {});
  fixture.transfer_done(TransferOutcome::READ, {0x80, 0x00, 0xC8});
  EXPECT_TRUE(reading_absent(device(), ZONE_1));
  EXPECT_EQ(value(ZONE_1), std::nullopt);
}

// === The read-back of a command that waits (ADR 0178) ===

namespace {

/// An entry whose read-back is tried three times, and one that asks for more than the hub allows.
constexpr TransferWriteEntry TRIED_THREE_TIMES = {
    .object = {0x00, 0x8003}, .offset = 0x0010, .length = 1, .read_back_tries = 3};
constexpr TransferWriteEntry TRIED_NINE_TIMES = {
    .object = {0x00, 0x8003}, .offset = 0x0010, .length = 1, .read_back_tries = 9};

constexpr DeviceReadingRow read_back_row(const TransferWriteEntry &entry) {
  return {.name = "energy_total",
          .source = DataObjectSource{.recipe = 0,
                                     .offset = 0x0010,
                                     .first = 2,
                                     .length = 3,
                                     .codec = ValueCodec::MARKED_U16_BE,
                                     .max_value = 0},
          .reading = DeviceReading::ENERGY_TOTAL,
          .poll = ReadingPoll::WHEN_ASKED,
          .feature = DeviceFeature::LEVELS,
          .write = ValueWrite{.target = TransferEntryWrite{.entry = entry}}};
}

constexpr DeviceReadingRow THREE_TRIES[] = {read_back_row(TRIED_THREE_TIMES)};
constexpr DeviceReadingRow NINE_TRIES[] = {read_back_row(TRIED_NINE_TIMES)};

const std::vector<uint8_t> NO_VALUE = {0x11, 0x22, 0x81, 0xFF, 0xFF};
const std::vector<uint8_t> VALUE_3262 = {0x11, 0x22, 0x80, 0x0C, 0xBE};

/// A cover whose commands wait, with the reading on its schedule.
IoDevice *add_waiting_unit(DeviceReadingPollerFixture &fixture) {
  IoDevice *dev = fixture.add_cover();
  dev->features |= device_feature::COMMANDS_WAIT_FOR_TRANSPORT;
  fixture.poller.set_poll_interval(fixture.DEVICE_ID, DeviceReading::ENERGY_TOTAL, DEVICE_READING_MIN_INTERVAL_MS);
  return dev;
}

}  // namespace

TEST(DeviceReadingPollerQuickReadBack, ItUsesTheShortQuietTimeAndReadsUntilAValueArrives) {
  const ScopedReadingTable tables{THREE_TRIES};
  DeviceReadingPollerFixture fixture;
  IoDevice *dev = add_waiting_unit(fixture);

  ASSERT_TRUE(fixture.poller.read_data_object(fixture.DEVICE_ID, DeviceReading::ENERGY_TOTAL, false));
  ASSERT_EQ(fixture.transfer_reads.size(), 1u);
  EXPECT_EQ(fixture.transfer_reads[0].quiet_ms, TRANSFER_COMMAND_QUIET_MS);

  fixture.transfer_done(TransferOutcome::EMPTY, {});
  fixture.transfer_done(TransferOutcome::READ, VALUE_3262);

  EXPECT_EQ(fixture.transfer_reads.size(), 2u) << "a value ends the read-back";
  EXPECT_EQ(reading_value(*dev, DeviceReading::ENERGY_TOTAL, THREE_TRIES), std::optional<float>(3262.0F));
}

TEST(DeviceReadingPollerQuickReadBack, ItReadsNoOftenerThanTheEntrySaysAndNeverMoreThanFourTimes) {
  struct Case {
    std::span<const DeviceReadingRow> rows;
    size_t reads;
  };
  for (const Case &c : {Case{THREE_TRIES, 3}, Case{NINE_TRIES, TRANSFER_READ_BACK_MAX_TRIES}}) {
    const ScopedReadingTable tables{c.rows};
    DeviceReadingPollerFixture fixture;
    add_waiting_unit(fixture);
    ASSERT_TRUE(fixture.poller.read_data_object(fixture.DEVICE_ID, DeviceReading::ENERGY_TOTAL, false));

    for (size_t answers = 0; answers < 10 && fixture.transfer_reads.size() > answers; answers++)
      fixture.transfer_done(TransferOutcome::READ, NO_VALUE);

    EXPECT_EQ(fixture.transfer_reads.size(), c.reads);
  }
}

TEST(DeviceReadingPollerQuickReadBack, AnObjectTheDeviceDoesNotHaveIsNotAskedAgain) {
  const ScopedReadingTable tables{THREE_TRIES};
  DeviceReadingPollerFixture fixture;
  add_waiting_unit(fixture);
  ASSERT_TRUE(fixture.poller.read_data_object(fixture.DEVICE_ID, DeviceReading::ENERGY_TOTAL, false));

  fixture.transfer_done(TransferOutcome::NO_SUCH_OBJECT, {});

  EXPECT_EQ(fixture.transfer_reads.size(), 1u);
}

TEST(DeviceReadingPollerQuickReadBack, ADiscardedFirstAnswerCountsAsOneOfTheReads) {
  const ScopedReadingTable tables{THREE_TRIES};
  DeviceReadingPollerFixture fixture;
  IoDevice *dev = add_waiting_unit(fixture);
  ASSERT_TRUE(fixture.poller.read_data_object(fixture.DEVICE_ID, DeviceReading::ENERGY_TOTAL, /*twice=*/true));

  fixture.transfer_done(TransferOutcome::READ, VALUE_3262);
  EXPECT_EQ(reading_value(*dev, DeviceReading::ENERGY_TOTAL, THREE_TRIES), std::nullopt);
  ASSERT_EQ(fixture.transfer_reads.size(), 2u);
  fixture.transfer_done(TransferOutcome::READ, VALUE_3262);

  EXPECT_EQ(fixture.transfer_reads.size(), 2u);
  EXPECT_EQ(reading_value(*dev, DeviceReading::ENERGY_TOTAL, THREE_TRIES), std::optional<float>(3262.0F));
}

TEST(DeviceReadingPollerQuickReadBack, AHeatPumpsSavedTargetIsReadBackAgainAfterMisses) {
  for (const ReadingRef target :
       {ReadingRef{DeviceReading::ATLANTIC_COMFORT_TARGET}, ReadingRef{DeviceReading::ATLANTIC_ECO_TARGET, 2}}) {
    DeviceReadingPollerFixture fixture;
    IoDevice *dev = add_heat_pump(fixture);
    fixture.poller.set_poll_interval(fixture.DEVICE_ID, target, DEVICE_READING_MIN_INTERVAL_MS);
    ASSERT_TRUE(fixture.poller.read_data_object(fixture.DEVICE_ID, target, /*twice=*/true));

    fixture.transfer_done(TransferOutcome::READ, {0x40});   // the first answer after a write
    fixture.transfer_done(TransferOutcome::DECLINED, {});   // a thermostat has the transport
    fixture.transfer_done(TransferOutcome::ABANDONED, {});  // and takes it once more
    ASSERT_EQ(fixture.transfer_reads.size(), 4u);
    fixture.transfer_done(TransferOutcome::READ, {0x80, 0x00, 0xD7});

    EXPECT_EQ(fixture.transfer_reads.size(), 4u);
    EXPECT_EQ(reading_value(*dev, target), std::optional<float>(21.5F));
  }
}

TEST(DeviceReadingPollerQuickReadBack, AQueuedScheduledReadDoesNotDelayItAndAQueuedReadBackServesALaterWrite) {
  const ScopedReadingTable tables{THREE_TRIES};
  DeviceReadingPollerFixture fixture;
  add_waiting_unit(fixture);
  ASSERT_TRUE(fixture.poller.read(fixture.DEVICE_ID, DeviceReading::ENERGY_TOTAL));
  ASSERT_EQ(fixture.transfer_reads.size(), 1u);
  EXPECT_EQ(fixture.transfer_reads[0].quiet_ms, TRANSFER_FOREIGN_QUIET_MS) << "a scheduled read keeps the long one";

  EXPECT_TRUE(fixture.poller.read_data_object(fixture.DEVICE_ID, DeviceReading::ENERGY_TOTAL, false));
  EXPECT_TRUE(fixture.poller.read_data_object(fixture.DEVICE_ID, DeviceReading::ENERGY_TOTAL, false));

  EXPECT_EQ(fixture.transfer_reads.size(), 2u);
  fixture.transfer_done(TransferOutcome::READ, VALUE_3262);
  EXPECT_FALSE(fixture.poller.read(fixture.DEVICE_ID, DeviceReading::ENERGY_TOTAL))
      << "the scheduled read is still in flight after the read-back ended";
}

TEST(DeviceReadingPollerQuickReadBack, AReadingFoundAbsentBesideItIsNotAskedForAgain) {
  const ScopedReadingTable tables{THREE_TRIES};
  DeviceReadingPollerFixture fixture;
  IoDevice *dev = add_waiting_unit(fixture);
  ASSERT_TRUE(fixture.poller.read(fixture.DEVICE_ID, DeviceReading::ENERGY_TOTAL));
  const TransferReadDone scheduled_done = fixture.transfer_done;
  ASSERT_TRUE(fixture.poller.read_data_object(fixture.DEVICE_ID, DeviceReading::ENERGY_TOTAL, false));
  const TransferReadDone read_back_done = fixture.transfer_done;

  scheduled_done(TransferOutcome::NO_SUCH_OBJECT, {});
  read_back_done(TransferOutcome::EMPTY, {});

  EXPECT_EQ(fixture.transfer_reads.size(), 2u) << "no further try";
  EXPECT_TRUE(reading_absent(*dev, DeviceReading::ENERGY_TOTAL));
  EXPECT_FALSE(fixture.poller.read_data_object(fixture.DEVICE_ID, DeviceReading::ENERGY_TOTAL, false));
  EXPECT_EQ(fixture.transfer_reads.size(), 2u);
}

TEST(DeviceReadingPollerQuickReadBack, ARefusedReadBackDoesNotBlockTheNextOne) {
  const ScopedReadingTable tables{THREE_TRIES};
  DeviceReadingPollerFixture fixture;
  add_waiting_unit(fixture);
  fixture.initialized = false;
  EXPECT_FALSE(fixture.poller.read_data_object(fixture.DEVICE_ID, DeviceReading::ENERGY_TOTAL, false));

  fixture.initialized = true;
  EXPECT_TRUE(fixture.poller.read_data_object(fixture.DEVICE_ID, DeviceReading::ENERGY_TOTAL, false));
  EXPECT_EQ(fixture.transfer_reads.size(), 1u);
}
