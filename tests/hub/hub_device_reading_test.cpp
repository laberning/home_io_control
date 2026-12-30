/// @file hub_device_reading_test.cpp
/// @brief The hub's scheduled data-object readings: the schedule on the periodic-poll machinery, how the end of a
/// transfer read reaches the device's value store, and the capability of a device kind that has no status read.
///
/// The production reading and recipe tables have no data-object row until a device needs one, so each test gives the
/// hub a table of its own (ScopedReadingTable and TransferReader::set_recipes()).

#include "hub_core.h"
#include "proto_commands.h"
#include "proto_constants.h"
#include "proto_timing.h"

#include "esphome/core/application.h"

#include "log_capture.h"
#include "stubs/radio_test_common.h"
#include "test_helpers.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <optional>
#include <vector>

using namespace esphome::home_io_control;
using test::TestableHubComponent;

namespace {

constexpr const char *DEVICE_ID = "ABC123";
constexpr uint32_t HOUR_MS = 3600000;

constexpr TransferOpenStep OBJECT_STEP[] = {{.object = {0x00, 0x8003}}};
constexpr uint16_t OFFSETS[] = {0x0010};
/// Recipe 0: one object, readable at offset 0x10.
constexpr TransferRecipe TEST_RECIPES[] = {{.opens = OBJECT_STEP, .offsets = OFFSETS, .max_bytes = 40}};

/// The counter sits at bytes 2 to 4 of the data read, as a marked word.
constexpr DeviceReadingRow TEST_READINGS[] = {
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

/// The data of an object holding the counter: two bytes ahead of it, then `80 <u16 BE>`.
const std::vector<uint8_t> COUNTER_3262 = {0x11, 0x22, 0x80, 0x0C, 0xBE};
/// The same object with the counter's no-value pattern.
const std::vector<uint8_t> COUNTER_NONE = {0x11, 0x22, 0x81, 0xFF, 0xFF};

/// A hub with a roller shutter "ABC123" (it has the LEVELS capability the test reading names), on the injected
/// tables, with the clock under the test's control.
struct HubRig {
  esphome::test_clock::ManualClock clock{200000};
  ScopedReadingTable tables{TEST_READINGS};  ///< Declared before the hub, so it outlives it.
  TestableHubComponent comp;
  MockRadio radio;
  int notifications{0};

  HubRig() {
    comp.node_id_[0] = 0xC0;
    comp.node_id_[1] = 0xFF;
    comp.node_id_[2] = 0xEE;
    static const uint8_t key[] = {0xD1, 0x74, 0x34, 0x93, 0xFA, 0x94, 0x38, 0x45,
                                  0xAC, 0x43, 0x50, 0xEE, 0xFF, 0x34, 0x29, 0x34};
    std::memcpy(comp.system_key_, key, AES_KEY_SIZE);
    comp.initialized_ = true;
    comp.radio_ = &radio;
    comp.transfer_reader_.set_recipes(TEST_RECIPES);
    esphome::test_random::set(0);
    DeviceConfig cfg;
    cfg.type = DeviceType::ROLLER_SHUTTER;
    comp.add_device(DEVICE_ID, cfg);
    comp.register_device_callback([this](const std::string &, const IoDevice &) { notifications++; });
    esphome::test_scheduler::clear();
  }
  ~HubRig() { esphome::test_scheduler::clear(); }

  IoDevice &device() { return *comp.get_device(DEVICE_ID); }
  std::string key() const { return DeviceReadingPoller::reading_key(DEVICE_ID, DeviceReading::ENERGY_TOTAL); }
  std::optional<float> counter() { return reading_value(device(), DeviceReading::ENERGY_TOTAL, TEST_READINGS); }

  void schedule(uint32_t interval_ms = HOUR_MS) {
    comp.set_device_reading_poll_interval(DEVICE_ID, DeviceReading::ENERGY_TOTAL, interval_ms);
  }
  void answer(TransferOutcome outcome, const std::vector<uint8_t> &data = {}) {
    comp.readings_.apply_answer(DEVICE_ID, DeviceReading::ENERGY_TOTAL, outcome, data);
  }
};

}  // namespace

// === The schedule ===

TEST(HubDeviceReading, TheFirstReadIsQueuedASixtySecondsAfterTheReadingIsScheduled) {
  HubRig rig;
  rig.schedule();

  esphome::test_clock::advance_ms(DEVICE_READING_FIRST_READ_DELAY_MS - 1);
  rig.comp.loop();
  EXPECT_TRUE(rig.comp.op_queue_.empty()) << "not before the minute is up";

  esphome::test_clock::advance_ms(1);
  rig.comp.loop();
  ASSERT_EQ(rig.comp.op_queue_.size(), 1u);
  EXPECT_EQ(rig.comp.op_queue_.front().type, PendingOperationType::REQUEST_DEVICE_READING);
  EXPECT_EQ(rig.comp.op_queue_.front().device_id, DEVICE_ID);
  EXPECT_EQ(rig.comp.op_queue_.front().reading, ReadingRef(DeviceReading::ENERGY_TOTAL));
}

TEST(HubDeviceReading, TheNextReadFollowsTheIntervalWithinTheJitter) {
  HubRig rig;
  rig.schedule();
  esphome::test_clock::advance_ms(DEVICE_READING_FIRST_READ_DELAY_MS);
  const uint32_t popped_at = esphome::millis();
  rig.comp.loop();
  ASSERT_EQ(rig.comp.op_queue_.size(), 1u);

  const uint32_t next = rig.comp.device_reading_poll_policy_.get_next_poll(rig.key());
  EXPECT_GE(next - popped_at, periodic_poll_jittered_interval_ms(HOUR_MS, 0));
  EXPECT_LE(next - popped_at, periodic_poll_jittered_interval_ms(HOUR_MS, UINT32_MAX));
}

TEST(HubDeviceReading, AnIntervalBelowTheMinimumIsRaisedToIt) {
  HubRig rig;
  rig.schedule(60000);
  EXPECT_EQ(rig.comp.device_reading_poll_policy_.get_interval(rig.key()), DEVICE_READING_MIN_INTERVAL_MS);
}

TEST(HubDeviceReading, ZeroTakesTheReadingOutOfTheSchedule) {
  HubRig rig;
  rig.schedule();
  rig.schedule(0);
  EXPECT_EQ(rig.comp.device_reading_poll_policy_.get_interval(rig.key()), 0u);
  esphome::test_clock::advance_ms(2 * HOUR_MS);
  rig.comp.loop();
  EXPECT_TRUE(rig.comp.op_queue_.empty());
}

TEST(HubDeviceReading, ADeviceWithoutTheCapabilityOfTheReadingIsNotScheduled) {
  HubRig rig;
  rig.device().features = DeviceFeatures{};
  rig.schedule();
  EXPECT_EQ(rig.comp.device_reading_poll_policy_.get_interval(rig.key()), 0u);
}

TEST(HubDeviceReading, AnUnknownDeviceOrAReadingWithoutADataObjectSourceIsNotScheduled) {
  HubRig rig;
  rig.comp.set_device_reading_poll_interval("ABC999", DeviceReading::ENERGY_TOTAL, HOUR_MS);
  rig.comp.set_device_reading_poll_interval(DEVICE_ID, DeviceReading::OCCUPANCY, HOUR_MS);
  EXPECT_EQ(rig.comp.device_reading_poll_policy_.get_interval(rig.key()), 0u);
  EXPECT_EQ(rig.comp.device_reading_poll_policy_.get_interval(
                DeviceReadingPoller::reading_key("ABC999", DeviceReading::ENERGY_TOTAL)),
            0u);
  EXPECT_EQ(rig.comp.device_reading_poll_policy_.get_interval(
                DeviceReadingPoller::reading_key(DEVICE_ID, DeviceReading::OCCUPANCY)),
            0u);
}

TEST(HubDeviceReading, TheQueuedReadStartsATransferReadOfItsRecipeAndSilenceArmsTheRetry) {
  HubRig rig;
  rig.schedule();
  esphome::test_clock::advance_ms(DEVICE_READING_FIRST_READ_DELAY_MS);
  rig.comp.loop();
  ASSERT_EQ(rig.comp.op_queue_.size(), 1u);

  rig.comp.process_pending_operation_();
  // The reader starts on its own timer, never inside the call; a device that stays silent ends the read.
  for (size_t i = 0; i < EXCHANGE_MAX_ATTEMPTS; ++i)
    rig.radio.queue_tx_result(false);
  esphome::test_scheduler::run_until(esphome::millis() + 5000);

  EXPECT_GT(rig.radio.get_send_count(), 0) << "an open of the recipe went out";
  EXPECT_TRUE(rig.comp.device_reading_poll_policy_.retry_armed(rig.key()))
      << "silence arms the one quick retry, like the other periodic polls";
  EXPECT_FALSE(rig.counter().has_value());
}

TEST(HubDeviceReading, AMovingDeviceIsNotReadAndAsksAgainSoon) {
  HubRig rig;
  rig.schedule();
  rig.device().is_stopped = false;
  rig.device().execution_state = ExecutionState::EXECUTING;

  EXPECT_FALSE(rig.comp.readings_.read(DEVICE_ID, DeviceReading::ENERGY_TOTAL));

  EXPECT_FALSE(rig.comp.transfer_reader_.transfer_open_to(DEVICE_ID));
  EXPECT_LE(rig.comp.device_reading_poll_policy_.get_next_poll(rig.key()) - esphome::millis(),
            PERIODIC_POLL_MOVING_RETRY_MS);
}

// === One read in flight ===

namespace {

/// Another controller's transfer request to the rig's device, heard now: it holds the device's reads.
void hold_device(HubRig &rig) {
  IoFrame frame{};
  init_frame(frame, true, false, true, false);
  const uint8_t other[NODE_ID_SIZE] = {0x12, 0x34, 0x56};
  set_src(frame, other);
  set_dst(frame, rig.device().node_id);
  ASSERT_TRUE(set_cmd(frame, CMD_TRANSFER_OPEN, nullptr, 0));
  rig.comp.transfer_reader_.note_transfer_frame(frame, esphome::millis());
}

/// Let the reader run on a silent device until it has nothing left to do; the frames sent are the reads that reached
/// it (times the tries of one silent open).
size_t run_reader_on_a_silent_device(HubRig &rig) {
  for (size_t i = 0; i < 8 * EXCHANGE_MAX_ATTEMPTS; ++i)
    rig.radio.queue_tx_result(false);
  esphome::test_scheduler::run_due();  // a timer whose deadline passed while the test moved the clock
  esphome::test_scheduler::run_until(esphome::millis() + TRANSFER_FOREIGN_QUIET_MS + 5000);
  return static_cast<size_t>(rig.radio.get_send_count());
}

/// The frames one read of a held device sends once it goes quiet, on a silent device.
size_t sends_of_one_read() {
  HubRig rig;
  rig.schedule();
  hold_device(rig);
  rig.comp.readings_.read(DEVICE_ID, DeviceReading::ENERGY_TOTAL);
  return run_reader_on_a_silent_device(rig);
}

}  // namespace

TEST(HubDeviceReading, AReadThatWaitsForAQuietDeviceIsNotQueuedAgainWhenTheIntervalFiresAgain) {
  const size_t one_read = sends_of_one_read();
  ASSERT_GT(one_read, 0u);
  HubRig rig;
  rig.schedule();
  hold_device(rig);
  esphome::test_clock::advance_ms(DEVICE_READING_FIRST_READ_DELAY_MS);
  rig.comp.loop();
  ASSERT_EQ(rig.comp.op_queue_.size(), 1u);
  rig.comp.process_pending_operation_();  // the read waits for the device to go quiet
  ASSERT_FALSE(rig.comp.readings_.read(DEVICE_ID, DeviceReading::ENERGY_TOTAL)) << "in flight";

  // The interval fires twice more while it waits.
  for (int i = 0; i < 2; ++i) {
    esphome::test_clock::advance_ms(DEVICE_READING_MIN_INTERVAL_MS * 2);
    hold_device(rig);
    rig.comp.loop();
    while (!rig.comp.op_queue_.empty())
      rig.comp.process_pending_operation_();
  }

  EXPECT_EQ(run_reader_on_a_silent_device(rig), one_read) << "the three intervals reached the reader as one read";
}

TEST(HubDeviceReading, TheNextReadIsQueuedAfterTheFirstEnded) {
  HubRig rig;
  rig.schedule();
  hold_device(rig);
  EXPECT_TRUE(rig.comp.readings_.read(DEVICE_ID, DeviceReading::ENERGY_TOTAL));
  EXPECT_FALSE(rig.comp.readings_.read(DEVICE_ID, DeviceReading::ENERGY_TOTAL)) << "still in flight";

  rig.answer(TransferOutcome::READ, COUNTER_3262);

  EXPECT_TRUE(rig.comp.readings_.read(DEVICE_ID, DeviceReading::ENERGY_TOTAL));
}

TEST(HubDeviceReading, EveryEndingOfAReadClearsItsInFlightNote) {
  for (const TransferOutcome outcome :
       {TransferOutcome::READ, TransferOutcome::NO_ANSWER, TransferOutcome::EMPTY, TransferOutcome::DECLINED,
        TransferOutcome::NO_DATA, TransferOutcome::MALFORMED, TransferOutcome::TOO_LONG, TransferOutcome::INCOMPLETE,
        TransferOutcome::ABANDONED}) {
    SCOPED_TRACE(transfer_outcome_name(outcome));
    HubRig rig;
    rig.schedule();
    hold_device(rig);
    ASSERT_TRUE(rig.comp.readings_.read(DEVICE_ID, DeviceReading::ENERGY_TOTAL));

    rig.answer(outcome, COUNTER_3262);

    EXPECT_TRUE(rig.comp.readings_.read(DEVICE_ID, DeviceReading::ENERGY_TOTAL)) << "asked again";
  }
}

TEST(HubDeviceReading, AReadTheDeviceReportsAbsentOrTheReaderRefusesIsNoLongerInFlight) {
  for (const TransferOutcome outcome : {TransferOutcome::NO_SUCH_OBJECT, TransferOutcome::REFUSED}) {
    SCOPED_TRACE(transfer_outcome_name(outcome));
    HubRig rig;
    rig.schedule();
    hold_device(rig);
    ASSERT_TRUE(rig.comp.readings_.read(DEVICE_ID, DeviceReading::ENERGY_TOTAL));
    rig.answer(outcome);
    ASSERT_FALSE(rig.comp.readings_.read(DEVICE_ID, DeviceReading::ENERGY_TOTAL)) << "absent";

    // A stored value ends absent (DeviceReadingValues::store()); the read that marked it must not be left in flight.
    rig.device().reading_values.store(reading_slot(DeviceReading::ENERGY_TOTAL), 1.0F);
    EXPECT_TRUE(rig.comp.readings_.read(DEVICE_ID, DeviceReading::ENERGY_TOTAL)) << "not in flight";
  }
}

TEST(HubDeviceReading, AReadTheReaderRefusesInsideTheCallIsEndedAtOnce) {
  HubRig rig;
  rig.schedule();
  rig.comp.transfer_reader_.set_recipes({});  // the reading's recipe row is gone, so the reader refuses at once
  EXPECT_TRUE(rig.comp.readings_.read(DEVICE_ID, DeviceReading::ENERGY_TOTAL));
  EXPECT_TRUE(rig.device().reading_values.absent(reading_slot(DeviceReading::ENERGY_TOTAL)))
      << "the refusal was applied inside the call";
}

namespace {

constexpr uint16_t OTHER_OFFSETS[] = {0x0020};
/// Recipe 0 allows offset 0x10, recipe 1 only 0x20.
constexpr TransferRecipe TWO_RECIPES[] = {{.opens = OBJECT_STEP, .offsets = OFFSETS, .max_bytes = 40},
                                          {.opens = OBJECT_STEP, .offsets = OTHER_OFFSETS, .max_bytes = 40}};

/// The counter row read through recipe 1, which refuses its offset, unless the device has `override_feature`, which
/// reads it through recipe 0.
constexpr DeviceReadingRow overridden_counter_row(DeviceFeature override_feature) {
  return {.name = "energy_total",
          .source = DataObjectSource{.recipe = 1,
                                     .offset = 0x0010,
                                     .first = 2,
                                     .length = 3,
                                     .codec = ValueCodec::MARKED_U16_BE,
                                     .max_value = 0,
                                     .recipe_override = RecipeOverride{.feature = override_feature, .recipe = 0}},
          .reading = DeviceReading::ENERGY_TOTAL,
          .poll = ReadingPoll::WHEN_ASKED,
          .feature = DeviceFeature::LEVELS};
}

}  // namespace

TEST(HubDeviceReading, ADeviceWithTheOverridesCapabilityIsReadThroughTheOverridesRecipe) {
  static constexpr DeviceReadingRow ROWS[] = {overridden_counter_row(DeviceFeature::LEVELS)};
  HubRig rig;
  const ScopedReadingTable rows{ROWS};
  rig.comp.transfer_reader_.set_recipes(TWO_RECIPES);
  rig.schedule();
  EXPECT_TRUE(rig.comp.readings_.read(DEVICE_ID, DeviceReading::ENERGY_TOTAL));
  EXPECT_FALSE(rig.device().reading_values.absent(reading_slot(DeviceReading::ENERGY_TOTAL)))
      << "recipe 0 allows the offset, so the reader queued the read";
}

TEST(HubDeviceReading, ADeviceWithoutTheOverridesCapabilityIsReadThroughTheRowsRecipe) {
  static constexpr DeviceReadingRow ROWS[] = {overridden_counter_row(DeviceFeature::BOILER_TEMPERATURES)};
  HubRig rig;
  const ScopedReadingTable rows{ROWS};
  rig.comp.transfer_reader_.set_recipes(TWO_RECIPES);
  rig.schedule();
  EXPECT_TRUE(rig.comp.readings_.read(DEVICE_ID, DeviceReading::ENERGY_TOTAL));
  EXPECT_TRUE(rig.device().reading_values.absent(reading_slot(DeviceReading::ENERGY_TOTAL)))
      << "recipe 1 refuses the offset inside the call";
}

TEST(HubDeviceReading, AReadTheFullQueueAbandonsIsNoLongerInFlight) {
  HubRig rig;
  rig.schedule();
  hold_device(rig);
  // Fill the reader's queue behind a read of the device; each ask is a read the hub does not track as one in flight.
  for (size_t i = 0; i <= TransferReader::QUEUE_MAX + 1; ++i)
    rig.comp.transfer_reader_.read(DEVICE_ID, 0, 0x0010, [](TransferOutcome, const std::vector<uint8_t> &) {});

  EXPECT_TRUE(rig.comp.readings_.read(DEVICE_ID, DeviceReading::ENERGY_TOTAL)) << "the call went through";
  EXPECT_TRUE(rig.comp.readings_.read(DEVICE_ID, DeviceReading::ENERGY_TOTAL))
      << "the reader ended it ABANDONED inside the call, which cleared the note";
}

// === The value store ===

TEST(HubDeviceReading, AReadStoresTheDecodedSliceAndNotifiesTheDevicesSubscribers) {
  HubRig rig;
  rig.schedule();

  rig.answer(TransferOutcome::READ, COUNTER_3262);

  ASSERT_TRUE(rig.counter().has_value());
  EXPECT_FLOAT_EQ(*rig.counter(), 3262.0F);
  EXPECT_GE(rig.notifications, 1);
}

TEST(HubDeviceReading, ANoValueAnswerKeepsTheLastValue) {
  HubRig rig;
  rig.schedule();
  rig.answer(TransferOutcome::READ, COUNTER_3262);

  rig.answer(TransferOutcome::READ, COUNTER_NONE);

  EXPECT_FLOAT_EQ(*rig.counter(), 3262.0F);
}

TEST(HubDeviceReading, EveryFailedReadKeepsTheLastValueEvenPastTheMissLimit) {
  HubRig rig;
  rig.schedule();
  rig.answer(TransferOutcome::READ, COUNTER_3262);

  for (const TransferOutcome failure : {TransferOutcome::NO_DATA, TransferOutcome::MALFORMED, TransferOutcome::TOO_LONG,
                                        TransferOutcome::INCOMPLETE, TransferOutcome::NO_DATA}) {
    rig.answer(failure);
    ASSERT_TRUE(rig.counter().has_value()) << transfer_outcome_name(failure);
  }
  EXPECT_FLOAT_EQ(*rig.counter(), 3262.0F);
  EXPECT_GE(rig.comp.device_reading_poll_policy_.get_failures(rig.key()), PERIODIC_POLL_FAILURES_BEFORE_UNKNOWN);
}

TEST(HubDeviceReading, ASilentDeviceIsAskedOnceMoreBeforeItCountsAMiss) {
  HubRig rig;
  rig.schedule();
  rig.answer(TransferOutcome::NO_ANSWER);
  EXPECT_TRUE(rig.comp.device_reading_poll_policy_.retry_armed(rig.key()));
  EXPECT_EQ(rig.comp.device_reading_poll_policy_.get_failures(rig.key()), 0u) << "the first silence counts nothing";
}

TEST(HubDeviceReading, AnAnsweredReadClearsTheMissCount) {
  HubRig rig;
  rig.schedule();
  rig.answer(TransferOutcome::MALFORMED);
  ASSERT_EQ(rig.comp.device_reading_poll_policy_.get_failures(rig.key()), 1u);

  rig.answer(TransferOutcome::READ, COUNTER_3262);

  EXPECT_EQ(rig.comp.device_reading_poll_policy_.get_failures(rig.key()), 0u);
}

TEST(HubDeviceReading, AnEmptyOrDeclinedOpenIsAMissThatKeepsTheValueAndIsReadAtTheNextInterval) {
  for (const TransferOutcome outcome : {TransferOutcome::EMPTY, TransferOutcome::DECLINED}) {
    SCOPED_TRACE(transfer_outcome_name(outcome));
    HubRig rig;
    rig.schedule();
    rig.answer(TransferOutcome::READ, COUNTER_3262);
    const auto kept = rig.counter();
    ASSERT_TRUE(kept.has_value());

    rig.answer(outcome);

    EXPECT_FALSE(rig.device().reading_values.absent(reading_slot(DeviceReading::ENERGY_TOTAL)));
    EXPECT_EQ(rig.counter(), kept) << "the last value stays";
    EXPECT_GT(rig.comp.device_reading_poll_policy_.get_interval(rig.key()), 0u) << "still on the schedule";
    EXPECT_GE(rig.comp.device_reading_poll_policy_.get_failures(rig.key()), 1u);
    EXPECT_TRUE(rig.comp.readings_.read(DEVICE_ID, DeviceReading::ENERGY_TOTAL)) << "read again";
  }
}

TEST(HubDeviceReading, ANoSuchObjectOrAHubSideRefusalMarksTheReadingAbsentAndItIsNotReadAgain) {
  for (const TransferOutcome outcome : {TransferOutcome::NO_SUCH_OBJECT, TransferOutcome::REFUSED}) {
    SCOPED_TRACE(transfer_outcome_name(outcome));
    HubRig rig;
    rig.schedule();
    rig.answer(TransferOutcome::READ, COUNTER_3262);

    rig.answer(outcome);

    EXPECT_TRUE(rig.device().reading_values.absent(reading_slot(DeviceReading::ENERGY_TOTAL)));
    EXPECT_FALSE(rig.counter().has_value());
    EXPECT_EQ(rig.comp.device_reading_poll_policy_.get_interval(rig.key()), 0u) << "off the schedule";
    EXPECT_FALSE(rig.comp.readings_.read(DEVICE_ID, DeviceReading::ENERGY_TOTAL)) << "and never started";
    esphome::test_clock::advance_ms(2 * HOUR_MS);
    rig.comp.loop();
    EXPECT_TRUE(rig.comp.op_queue_.empty());
  }
}

TEST(HubDeviceReading, ARoutineReadCutOffByAnotherControllerCountsNothingAndIsRetried) {
  HubRig rig;
  rig.schedule();

  rig.answer(TransferOutcome::ABANDONED);

  EXPECT_EQ(rig.comp.device_reading_poll_policy_.get_failures(rig.key()), 0u);
  EXPECT_LE(rig.comp.device_reading_poll_policy_.get_next_poll(rig.key()) - esphome::millis(),
            PERIODIC_POLL_MISS_RETRY_MS);
}

namespace {

/// The read-back of a write to an entry the boiler answers one byte after a write (read_back_twice).
bool read_back_twice(HubRig &rig) {
  return rig.comp.make_heater_controller_hub_().read_data_object(DEVICE_ID, DeviceReading::ENERGY_TOTAL, true);
}

/// True while a read of the rig's reading is queued: a new request is then refused.
bool read_queued(HubRig &rig) { return !rig.comp.readings_.read(DEVICE_ID, DeviceReading::ENERGY_TOTAL); }

}  // namespace

TEST(HubDeviceReading, AWriteReadsBackOnlyAReadingThatTheDeviceHasAScheduleFor) {
  HubRig rig;
  EXPECT_FALSE(read_back_twice(rig)) << "no entity shows the reading";
  rig.schedule();
  EXPECT_TRUE(read_back_twice(rig));
}

TEST(HubDeviceReading, AReadBackReadTwiceIsReadAgainAfterTheOneByte) {
  HubRig rig;
  rig.schedule();
  ASSERT_TRUE(read_back_twice(rig));

  rig.answer(TransferOutcome::READ, {0x40});

  EXPECT_TRUE(read_queued(rig));
  EXPECT_EQ(rig.comp.device_reading_poll_policy_.get_failures(rig.key()), 0u);
  rig.answer(TransferOutcome::READ, COUNTER_3262);
  EXPECT_EQ(rig.counter(), 3262.0F);
}

TEST(HubDeviceReading, AReadBackReadOnceTakesOneByteAsAMiss) {
  HubRig rig;
  rig.schedule();
  ASSERT_TRUE(rig.comp.make_heater_controller_hub_().read_data_object(DEVICE_ID, DeviceReading::ENERGY_TOTAL, false));

  rig.answer(TransferOutcome::READ, {0x40});

  EXPECT_FALSE(read_queued(rig));
  EXPECT_EQ(rig.comp.device_reading_poll_policy_.get_failures(rig.key()), 1u);
}

TEST(HubDeviceReading, AValueAnsweredFirstAfterAWriteIsDiscardedToo) {
  HubRig rig;
  rig.schedule();
  ASSERT_TRUE(read_back_twice(rig));

  rig.answer(TransferOutcome::READ, COUNTER_3262);

  EXPECT_EQ(rig.counter(), std::nullopt);
  EXPECT_TRUE(read_queued(rig));
  rig.answer(TransferOutcome::READ, COUNTER_3262);
  EXPECT_EQ(rig.counter(), 3262.0F);
}

TEST(HubDeviceReading, ASecondWriteWhileTheFirstReadBackIsQueuedKeepsTheNote) {
  HubRig rig;
  rig.schedule();
  ASSERT_TRUE(read_back_twice(rig));
  EXPECT_FALSE(read_back_twice(rig)) << "the first read-back is still queued";

  rig.answer(TransferOutcome::READ, {0x40});

  EXPECT_TRUE(read_queued(rig));
}

TEST(HubDeviceReading, AReadBackThatGetsNoAnswerKeepsTheNoteForTheNextRead) {
  HubRig rig;
  rig.schedule();
  ASSERT_TRUE(read_back_twice(rig));

  rig.answer(TransferOutcome::NO_ANSWER);
  ASSERT_FALSE(read_queued(rig));
  rig.answer(TransferOutcome::READ, {0x40});

  EXPECT_TRUE(read_queued(rig));
}

TEST(HubDeviceReading, ABoilerModeTheHubDoesNotWriteIsLoggedRawOnceWhenItIsRead) {
  // The production rows: an Atlantic boiler (a heat pump of subtype 2) and its zone's heating mode.
  esphome::test_clock::ManualClock clock{200000};
  TestableHubComponent comp;
  MockRadio radio;
  comp.radio_ = &radio;
  comp.initialized_ = true;
  DeviceConfig cfg;
  cfg.type = DeviceType::HEAT_PUMP;
  cfg.subtype = 2;
  comp.add_device(DEVICE_ID, cfg);
  const auto read_mode = [&comp](uint8_t mode) {
    comp.readings_.apply_answer(DEVICE_ID, DeviceReading::BOILER_HEATING_MODE, TransferOutcome::READ, {0x80, mode});
  };
  const auto raw_lines = [](const test::LogCapture &log) {
    return std::ranges::count_if(log.lines(), [](const test::LogCapture::Line &line) {
      return line.level == 'W' && line.text.find("boiler_heating_mode reads 5") != std::string::npos;
    });
  };

  test::LogCapture log(true);
  read_mode(2);  // eco: an option the select writes
  EXPECT_EQ(log.count('W'), 0u);
  read_mode(5);  // auto: shown as "other"
  EXPECT_EQ(raw_lines(log), 1) << "the raw value is logged";
  read_mode(5);
  EXPECT_EQ(raw_lines(log), 1) << "once, not at every read";
  const std::optional<float> stored = reading_value(*comp.get_device(DEVICE_ID), DeviceReading::BOILER_HEATING_MODE);
  ASSERT_TRUE(stored.has_value());
  EXPECT_FLOAT_EQ(*stored, 5.0F) << "the value is kept, so the select shows it as other";
  esphome::test_scheduler::clear();
}

TEST(HubDeviceReading, ABoilerHeatingTargetShowsNoValueAtOnceWhenItsHeatingStops) {
  esphome::test_clock::ManualClock clock{200000};
  TestableHubComponent comp;
  MockRadio radio;
  comp.radio_ = &radio;
  comp.initialized_ = true;
  DeviceConfig cfg;
  cfg.type = DeviceType::HEAT_PUMP;
  cfg.subtype = 2;
  comp.add_device(DEVICE_ID, cfg);
  const auto read_target = [&comp](uint8_t tenths) {
    comp.readings_.apply_answer(DEVICE_ID, DeviceReading::ATLANTIC_HEATING_TARGET, TransferOutcome::READ,
                                {0x80, 0x00, tenths});
  };
  const auto target = [&comp] {
    return reading_value(*comp.get_device(DEVICE_ID), DeviceReading::ATLANTIC_HEATING_TARGET);
  };
  const auto changes = [](const test::LogCapture &log) {
    return std::ranges::count_if(log.lines(), [](const test::LogCapture::Line &line) {
      return line.level == 'I' && line.text.find("atlantic_heating_target") != std::string::npos;
    });
  };

  read_target(0xAA);
  ASSERT_EQ(target(), 17.0F);
  test::LogCapture log(true);
  read_target(0x00);
  read_target(0x00);

  ASSERT_TRUE(target().has_value());
  EXPECT_TRUE(std::isnan(*target())) << "no target at once, not after three misses";
  EXPECT_EQ(comp.device_reading_poll_policy_.get_failures(
                DeviceReadingPoller::reading_key(DEVICE_ID, DeviceReading::ATLANTIC_HEATING_TARGET)),
            0u);
  EXPECT_EQ(changes(log), 1) << "the second answer of none is no change";
  esphome::test_scheduler::clear();
}

// === A device kind with no status read ===

namespace {

/// The hub's tracking of a status poll for the device, as other controllers' traffic arms it.
bool status_poll_armed(HubRig &rig) { return rig.comp.poll_policy_.is_tracking_active(DEVICE_ID, esphome::millis()); }

}  // namespace

TEST(HubNoStatusRead, AnyOtherDeviceHasItsStatusPollArmedByAnotherControllersCommand) {
  HubRig rig;  // the control case: the same traffic does arm a poll for a device that is read
  rig.comp.act_on_foreign_frame_(DEVICE_ID, ForeignFrameKind::REQUEST_TO_DEVICE, "123456", CMD_EXECUTE);
  EXPECT_TRUE(status_poll_armed(rig));
}

TEST(HubNoStatusRead, OverheardTrafficNeverArmsAStatusPollForSuchADevice) {
  HubRig rig;
  rig.device().features |= device_feature::NO_STATUS_READ;

  rig.comp.act_on_foreign_frame_(DEVICE_ID, ForeignFrameKind::REQUEST_TO_DEVICE, "123456", CMD_EXECUTE);
  rig.comp.act_on_foreign_frame_(DEVICE_ID, ForeignFrameKind::DEVICE_CHALLENGE_TO_OTHER, "123456", CMD_CHALLENGE_REQ);

  EXPECT_FALSE(status_poll_armed(rig));
  esphome::test_scheduler::run_until(esphome::millis() + 60000);
  EXPECT_TRUE(rig.comp.op_queue_.empty());
  EXPECT_EQ(rig.radio.get_send_count(), 0);
}

TEST(HubNoStatusRead, AnyOtherDevicesStatusReadIsQueued) {
  HubRig rig;
  rig.comp.queue_request_device_status(DEVICE_ID);
  EXPECT_EQ(rig.comp.op_queue_.size(), 1u);
}

TEST(HubNoStatusRead, NoStatusReadIsQueuedOrSentForSuchADevice) {
  HubRig rig;
  rig.device().features |= device_feature::NO_STATUS_READ;
  rig.comp.queue_request_device_status(DEVICE_ID);
  EXPECT_TRUE(rig.comp.op_queue_.empty());
  EXPECT_FALSE(rig.comp.request_device_status_(DEVICE_ID));
  EXPECT_EQ(rig.radio.get_send_count(), 0);
}

TEST(HubNoStatusRead, StatusTrackingIsNotBegunForSuchADevice) {
  HubRig rig;
  rig.device().features |= device_feature::NO_STATUS_READ;
  rig.comp.begin_status_poll_tracking_(DEVICE_ID, 0);
  EXPECT_FALSE(status_poll_armed(rig));
}

// === A table of all zones, from the schedule to the radio (ADR 0177) ===

namespace {

constexpr uint16_t TABLE_OFFSETS[] = {0x0010, 0x0011, 0x0012};
constexpr TransferRecipe TABLE_RECIPES[] = {{.opens = OBJECT_STEP, .offsets = TABLE_OFFSETS, .max_bytes = 33}};

/// The room temperatures: a table at 0x0010 beside the single entries at 0x0011 and 0x0012.
constexpr DeviceReadingRow ZONE_TABLE_READINGS[] = {
    {.name = "atlantic_zone_temperature",
     .source = DataObjectSource{.recipe = 0,
                                .offset = 0x0011,
                                .first = 0,
                                .length = 3,
                                .codec = ValueCodec::MARKED_TENTHS_S16_BE,
                                .max_value = 0,
                                .zone_distance = 1,
                                .table = DataObjectTable{.offset = 0x0010, .first = 1, .zone_bytes = 2}},
     .reading = DeviceReading::ATLANTIC_ZONE_TEMPERATURE,
     .poll = ReadingPoll::WHEN_ASKED,
     .scope = ReadingScope::ZONE},
};

}  // namespace

TEST(HubDeviceReading, BothZonesComingDueAreServedByOneReadOfTheTable) {
  constexpr ReadingRef zone_1{DeviceReading::ATLANTIC_ZONE_TEMPERATURE};
  constexpr ReadingRef zone_2{DeviceReading::ATLANTIC_ZONE_TEMPERATURE, 2};
  HubRig rig;
  const ScopedReadingTable rows{ZONE_TABLE_READINGS};
  rig.comp.transfer_reader_.set_recipes(TABLE_RECIPES);
  rig.comp.set_device_reading_poll_interval(DEVICE_ID, zone_1, HOUR_MS);
  rig.comp.set_device_reading_poll_interval(DEVICE_ID, zone_2, HOUR_MS);
  esphome::test_clock::advance_ms(DEVICE_READING_FIRST_READ_DELAY_MS);

  // One due poll is popped in each pass; the second zone was taken along with the first, so nothing else is queued.
  rig.comp.loop();
  rig.comp.loop();
  ASSERT_TRUE(rig.comp.op_queue_.empty());

  const auto from_device = [&rig](uint8_t cmd, const std::vector<uint8_t> &payload) {
    IoFrame frame{};
    init_frame(frame, true, false, true, false);
    set_src(frame, rig.device().node_id);
    set_dst(frame, rig.comp.node_id_);
    EXPECT_TRUE(set_cmd(frame, cmd, payload.data(), static_cast<uint8_t>(payload.size())));
    rig.radio.queue_rx(test::make_rx_packet(frame));
  };
  // The open announces the 5 bytes of the public heat pump table (issue #244), one block carries them, then the close.
  from_device(CMD_TRANSFER_OPEN_RESP, {0x07, 0x00, 0x00, 0x05});
  from_device(CMD_UNKNOWN4A_RESP, {0x07, 0x00, 0x01, 0x80, 0x00, 0xBE, 0x00, 0xD5});
  from_device(CMD_UNKNOWN4A_RESP, {0x07, 0x00, 0x00});
  esphome::test_scheduler::run_until(esphome::millis() + 10000);

  EXPECT_EQ(rig.radio.get_send_count(), 3) << "one open, one block, one close";
  EXPECT_EQ(reading_value(rig.device(), zone_1, ZONE_TABLE_READINGS), std::optional<float>(19.0F));
  EXPECT_EQ(reading_value(rig.device(), zone_2, ZONE_TABLE_READINGS), std::optional<float>(21.3F));
  EXPECT_TRUE(rig.comp.op_queue_.empty());
}

TEST(HubDeviceReading, ATableReadTheFullQueueAbandonsIsNoLongerInFlightForAnyZone) {
  constexpr ReadingRef zone_1{DeviceReading::ATLANTIC_ZONE_TEMPERATURE};
  constexpr ReadingRef zone_2{DeviceReading::ATLANTIC_ZONE_TEMPERATURE, 2};
  HubRig rig;
  const ScopedReadingTable rows{ZONE_TABLE_READINGS};
  rig.comp.transfer_reader_.set_recipes(TABLE_RECIPES);
  rig.comp.set_device_reading_poll_interval(DEVICE_ID, zone_1, HOUR_MS);
  rig.comp.set_device_reading_poll_interval(DEVICE_ID, zone_2, HOUR_MS);
  hold_device(rig);
  for (size_t i = 0; i <= TransferReader::QUEUE_MAX + 1; ++i)
    rig.comp.transfer_reader_.read(DEVICE_ID, 0, 0x0010, [](TransferOutcome, const std::vector<uint8_t> &) {});

  ASSERT_TRUE(rig.comp.readings_.read(DEVICE_ID, zone_1)) << "ended ABANDONED inside the call";
  for (const ReadingRef zone : {zone_1, zone_2})
    EXPECT_FALSE(rig.comp.readings_.find_poll(DeviceReadingPoller::reading_key(DEVICE_ID, zone))->table_in_flight);
}
