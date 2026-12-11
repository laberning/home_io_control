/// @file automation_lock_tracker_test.cpp
/// @brief AutomationLockTracker without a hub: a locked and a free answer, an unsupported answer ending the reads, an
/// unanswered read retried and then ended, a refused automatic move after a read that said free, and the schedule
/// following the lock state (AutomationLockTrackerFixture).
/// @ingroup hioc_hub
///
/// What crosses the hub's own bookkeeping (the exchange, the queue entry of a due read, the due-poll loop, the heard
/// A/M switch) is tested through the hub in hub_automation_lock_read_test.cpp.

#include "automation_lock_tracker.h"
#include "decisions_automation_lock.h"
#include "proto_commands.h"
#include "proto_constants.h"
#include "proto_device_model.h"

#include "automation_lock_tracker_fixture.h"
#include "log_capture.h"
#include "esphome/core/hal.h"
#include "esphome/core/helpers.h"

#include <gtest/gtest.h>

using namespace esphome::home_io_control;
using namespace automation_lock_tracker_test;

namespace {

/// A cover that declares `automation_lock: true`, on its boot schedule, with a count of the announcements to its
/// entities.
class AutomationLockTrackerTest : public ::testing::Test {
 protected:
  void SetUp() override {
    esphome::test_random::set(0);
    fixture.add_cover();
    fixture.tracker.begin_reads(fixture.DEVICE_ID);
    fixture.registry.subscribe([this](const std::string &, const IoDevice &) { announcements++; });
  }

  IoDevice &device() { return *fixture.registry.get(fixture.DEVICE_ID); }
  uint32_t schedule_interval() const { return fixture.policy.get_interval(fixture.DEVICE_ID); }
  bool reads_ended() const { return fixture.tracker.reads_ended(fixture.DEVICE_ID); }

  /// An automatic move the cover took (its reply says it takes level-7 moves).
  static CommandAnswer taken() { return {CommandAnswer::Kind::TAKEN, 0}; }
  /// An automatic move the cover refused because its priority is locked.
  static CommandAnswer refused_for_priority() { return {CommandAnswer::Kind::REFUSED, RESULT_PRIORITY_LOCKED}; }

  esphome::test_clock::ManualClock clock;
  AutomationLockTrackerFixture fixture;
  int announcements{0};
};

// === The boot schedule ===

TEST_F(AutomationLockTrackerTest, TheBootReadIsPutOnTheScheduleOnce) {
  EXPECT_EQ(schedule_interval(), AUTOMATION_LOCK_READ_INTERVAL_MS);
  const uint32_t first_read = fixture.policy.get_next_poll(fixture.DEVICE_ID);
  esphome::test_clock::advance_ms(1000);

  fixture.tracker.begin_reads(fixture.DEVICE_ID);

  EXPECT_EQ(fixture.policy.get_next_poll(fixture.DEVICE_ID), first_read) << "a cover on the schedule is left alone";
}

TEST_F(AutomationLockTrackerTest, ACoverThatDoesNotDeclareTheLockIsNeitherScheduledNorAsked) {
  DeviceConfig plain;
  plain.type = DeviceType::ROLLER_SHUTTER;
  fixture.registry.add("DEF456", plain);

  fixture.tracker.begin_reads("DEF456");
  fixture.tracker.read("DEF456");
  fixture.tracker.set_lock("DEF456", AutomationLock::LOCKED);

  EXPECT_EQ(fixture.policy.get_interval("DEF456"), 0u);
  EXPECT_TRUE(fixture.exchanges.empty());
  EXPECT_EQ(fixture.registry.get("DEF456")->automation_lock, AutomationLock::LOCKED) << "the state still follows";
}

// === Locked and free answers ===

TEST_F(AutomationLockTrackerTest, ALockedAnswerSetsTheLockAndKeepsTheHourlyRead) {
  fixture.answer_locked();

  fixture.run_due_read();

  ASSERT_EQ(fixture.exchanges.size(), 1u);
  EXPECT_EQ(fixture.exchanges[0].request.cmd, CMD_PRIORITY_LEVEL_REQ);
  EXPECT_EQ(fixture.exchanges[0].max_tries, PERIODIC_POLL_MAX_TRIES);
  EXPECT_EQ(device().automation_lock, AutomationLock::LOCKED);
  EXPECT_EQ(schedule_interval(), AUTOMATION_LOCK_READ_INTERVAL_MS);
  EXPECT_GT(fixture.policy.get_next_poll(fixture.DEVICE_ID), esphome::millis()) << "the next read is an hour away";
  EXPECT_GE(announcements, 1);
  EXPECT_FALSE(reads_ended());
}

TEST_F(AutomationLockTrackerTest, AFreeAnswerSetsTheLockFreeAndTakesTheCoverOffTheSchedule) {
  device().automation_lock = AutomationLock::LOCKED;
  fixture.answer_free();

  fixture.run_due_read();

  EXPECT_EQ(device().automation_lock, AutomationLock::FREE);
  EXPECT_EQ(schedule_interval(), 0u) << "an unlocked cover is asked once per boot";
  EXPECT_FALSE(reads_ended());
}

TEST_F(AutomationLockTrackerTest, AnAnswerOfAnotherShapeKeepsTheLockAndTakesAnUnlockedCoverOffTheSchedule) {
  fixture.answer_with_error(RESULT_PRIORITY_LOCKED);

  fixture.run_due_read();

  EXPECT_EQ(device().automation_lock, AutomationLock::UNKNOWN);
  EXPECT_EQ(schedule_interval(), 0u);
  EXPECT_EQ(device().last_result_code, 0) << "an error answer to the read is no fault";
}

TEST_F(AutomationLockTrackerTest, AMovingCoverIsNotAskedAndIsAskedAgainSoon) {
  device().is_stopped = false;

  fixture.run_due_read();
  const uint32_t now = esphome::millis();

  EXPECT_TRUE(fixture.exchanges.empty());
  EXPECT_EQ(fixture.policy.get_next_poll(fixture.DEVICE_ID), now + PERIODIC_POLL_MOVING_RETRY_MS);
  EXPECT_EQ(fixture.policy.get_failures(fixture.DEVICE_ID), 0u) << "not an unanswered read";
}

TEST_F(AutomationLockTrackerTest, NothingIsAskedBeforeTheHubIsSetUp) {
  fixture.initialized = false;

  fixture.tracker.read(fixture.DEVICE_ID);

  EXPECT_TRUE(fixture.exchanges.empty());
}

// === Answers that end the reads ===

class UnsupportedAnswer : public AutomationLockTrackerTest, public ::testing::WithParamInterface<uint8_t> {};

TEST_P(UnsupportedAnswer, EndsTheReadsWithOneWarningAndKeepsTheLock) {
  device().automation_lock = AutomationLock::LOCKED;
  fixture.policy.restart_interval(fixture.DEVICE_ID, esphome::millis(), 0);
  const test::LogCapture log;
  fixture.answer_with_error(GetParam());

  fixture.run_due_read();

  EXPECT_EQ(log.count('W'), 1u);
  EXPECT_TRUE(reads_ended());
  EXPECT_EQ(schedule_interval(), 0u);
  EXPECT_EQ(device().automation_lock, AutomationLock::LOCKED);
}

INSTANTIATE_TEST_SUITE_P(Codes, UnsupportedAnswer,
                         ::testing::Values(RESULT_COMMAND_UNKNOWN, RESULT_PRIORITY_SERVICE_NOT_SUPPORTED));

TEST_F(AutomationLockTrackerTest, AfterTheReadsEndNothingPutsThemBackOnUntilTheNextBoot) {
  fixture.answer_with_error(RESULT_COMMAND_UNKNOWN);
  fixture.run_due_read();
  ASSERT_TRUE(reads_ended());
  fixture.exchanges.clear();

  fixture.tracker.set_lock(fixture.DEVICE_ID, AutomationLock::LOCKED);
  fixture.tracker.begin_reads(fixture.DEVICE_ID);
  fixture.tracker.read(fixture.DEVICE_ID);

  EXPECT_EQ(schedule_interval(), 0u);
  EXPECT_TRUE(fixture.exchanges.empty());
}

TEST_F(AutomationLockTrackerTest, AnUnansweredReadIsAskedAgainAfterAMinuteAndCountsOnlyWhenTheRetryIsSilentToo) {
  device().automation_lock = AutomationLock::LOCKED;
  fixture.policy.restart_interval(fixture.DEVICE_ID, esphome::millis(), 0);

  fixture.run_due_read();
  const uint32_t missed_at = esphome::millis();

  EXPECT_TRUE(fixture.policy.retry_armed(fixture.DEVICE_ID));
  EXPECT_EQ(fixture.policy.get_failures(fixture.DEVICE_ID), 0u);
  EXPECT_LE(fixture.policy.get_next_poll(fixture.DEVICE_ID), missed_at + PERIODIC_POLL_MISS_RETRY_MS);
  EXPECT_EQ(device().automation_lock, AutomationLock::LOCKED);

  fixture.run_due_read();

  EXPECT_EQ(fixture.policy.get_failures(fixture.DEVICE_ID), 1u);
}

TEST_F(AutomationLockTrackerTest, ACoverThatNeverAnswersIsGivenUpAfterThreeCountedMisses) {
  for (int miss = 1; miss <= PERIODIC_POLL_FAILURES_BEFORE_UNKNOWN; ++miss) {
    EXPECT_FALSE(reads_ended()) << "before miss " << miss;
    fixture.run_due_read();  // asked, silent
    fixture.run_due_read();  // the retry, silent too: one counted miss
  }

  EXPECT_TRUE(reads_ended());
  EXPECT_EQ(schedule_interval(), 0u);
}

TEST_F(AutomationLockTrackerTest, ACoverThatAnsweredOnceIsNotGivenUpWhenItGoesSilent) {
  device().automation_lock = AutomationLock::LOCKED;
  fixture.answer_locked();
  fixture.run_due_read();
  ASSERT_FALSE(reads_ended());

  for (int miss = 0; miss < PERIODIC_POLL_FAILURES_BEFORE_UNKNOWN + 1; ++miss) {
    fixture.run_due_read();
    fixture.run_due_read();
  }

  EXPECT_FALSE(reads_ended());
  EXPECT_EQ(schedule_interval(), AUTOMATION_LOCK_READ_INTERVAL_MS) << "a locked cover stays on the hourly read";
}

// === A move at automation priority ===

TEST_F(AutomationLockTrackerTest, ARefusedMoveAfterAReadThatSaidFreeEndsTheReadsWithOneWarning) {
  fixture.answer_free();
  fixture.run_due_read();
  ASSERT_EQ(device().automation_lock, AutomationLock::FREE);
  const test::LogCapture log;

  fixture.tracker.automatic_move_answered(fixture.DEVICE_ID, refused_for_priority());

  EXPECT_EQ(log.count('W'), 1u);
  EXPECT_TRUE(reads_ended());
  EXPECT_EQ(device().automation_lock, AutomationLock::LOCKED) << "the refusal still sets the sensor";
}

TEST_F(AutomationLockTrackerTest, ARefusedMoveWithoutAReadThatSaidFreeLeavesTheReadsOn) {
  device().automation_lock = AutomationLock::FREE;

  fixture.tracker.automatic_move_answered(fixture.DEVICE_ID, refused_for_priority());

  EXPECT_FALSE(reads_ended());
  EXPECT_EQ(device().automation_lock, AutomationLock::LOCKED);
  EXPECT_EQ(schedule_interval(), AUTOMATION_LOCK_READ_INTERVAL_MS) << "the hourly read starts with the lock";
}

TEST_F(AutomationLockTrackerTest, ATakenMoveAfterAReadThatSaidFreeForgetsTheReadSoALaterRefusalDoesNotEndTheReads) {
  fixture.answer_free();
  fixture.run_due_read();
  fixture.tracker.automatic_move_answered(fixture.DEVICE_ID, taken());

  fixture.tracker.automatic_move_answered(fixture.DEVICE_ID, refused_for_priority());

  EXPECT_FALSE(reads_ended());
  EXPECT_EQ(device().automation_lock, AutomationLock::LOCKED);
}

TEST_F(AutomationLockTrackerTest, ATakenMoveFreesTheLock) {
  device().automation_lock = AutomationLock::LOCKED;

  fixture.tracker.automatic_move_answered(fixture.DEVICE_ID, taken());

  EXPECT_EQ(device().automation_lock, AutomationLock::FREE);
}

TEST_F(AutomationLockTrackerTest, AnAnswerForAnUnknownDeviceChangesNothing) {
  fixture.tracker.automatic_move_answered("NOPE00", taken());
  fixture.tracker.set_lock("NOPE00", AutomationLock::LOCKED);

  EXPECT_EQ(announcements, 0);
}

// === The schedule follows the lock ===

TEST_F(AutomationLockTrackerTest, ALockThatTurnsOnStartsTheHourlyReadAndOneThatTurnsOffRemovesIt) {
  fixture.tracker.set_lock(fixture.DEVICE_ID, AutomationLock::FREE);
  EXPECT_EQ(schedule_interval(), 0u) << "a free cover is not asked hourly";

  fixture.tracker.set_lock(fixture.DEVICE_ID, AutomationLock::LOCKED);
  EXPECT_EQ(schedule_interval(), AUTOMATION_LOCK_READ_INTERVAL_MS);
  const uint32_t hour_from_now = esphome::millis() + AUTOMATION_LOCK_READ_INTERVAL_MS / 10 * 9;
  EXPECT_GE(fixture.policy.get_next_poll(fixture.DEVICE_ID), hour_from_now) << "one jittered hour, not the boot delay";

  fixture.tracker.set_lock(fixture.DEVICE_ID, AutomationLock::FREE);
  EXPECT_EQ(schedule_interval(), 0u);
}

TEST_F(AutomationLockTrackerTest, TheLockIsAnnouncedOnlyWhenItChanges) {
  fixture.tracker.set_lock(fixture.DEVICE_ID, AutomationLock::LOCKED);
  const int after_change = announcements;
  EXPECT_GE(after_change, 1);

  fixture.tracker.set_lock(fixture.DEVICE_ID, AutomationLock::LOCKED);

  EXPECT_EQ(announcements, after_change);
}

}  // namespace
