/// @file hub_automation_lock_read_test.cpp
/// @brief Tests for the priority-level read of a cover with `automation_lock: true` (ADR 0156): who is asked, the
///        schedule (once after boot, then hourly while the sensor is on), what each answer does to the sensor and to
///        the schedule, and that the read leaves the device's last result alone.
///
/// The `0x1A` answers are the two a pair of Somfy motors locked by their A/M switch gave to level 7; the `FE 05`
/// answers are the ones the corpus holds for devices with no lock.

#include "hub_core.h"
#include "proto_commands.h"

#include "corpus_test_helpers.h"
#include "log_capture.h"
#include "test_helpers.h"
#include "stubs/radio_test_common.h"

#include <cstring>

using namespace esphome::home_io_control;

namespace {

constexpr const char *DEVICE_ID = "ABC123";
constexpr uint8_t DEVICE_NODE_ID[3] = {0xAB, 0xC1, 0x23};
constexpr uint32_t START_MS = 1000;                      ///< Where the manual clock starts.
constexpr uint32_t FIRST_READ_MS = START_MS + 15000;     ///< The boot read at random 0.
constexpr uint32_t SHORTEST_HOUR_MS = 3600000 / 10 * 9;  ///< One hour less 10 %, the delay at random 0.
constexpr uint32_t LONGEST_HOUR_MS = 3600000 / 10 * 11;  ///< One hour plus 10 %, the delay at random UINT32_MAX.

class TestableLockReadComponent : public IOHomeControlComponent {
 public:
  using IOHomeControlComponent::automation_lock_read_policy_;
  using IOHomeControlComponent::automation_lock_reads_ended_;
  using IOHomeControlComponent::busy_;
  using IOHomeControlComponent::initialized_;
  using IOHomeControlComponent::node_id_;
  using IOHomeControlComponent::op_queue_;
  using IOHomeControlComponent::process_pending_operation_;
  using IOHomeControlComponent::queue_automation_lock_read_;
  using IOHomeControlComponent::radio_;
  using IOHomeControlComponent::read_priority_lock_;
  using IOHomeControlComponent::set_automation_lock_;
  using IOHomeControlComponent::set_device_position_automatic_;
  using IOHomeControlComponent::system_key_;
};

/// One hub with a roller shutter "ABC123" that declares `automation_lock: true`, a mock radio and a manual clock.
class LockReadHub : public ::testing::Test {
 protected:
  void SetUp() override {
    comp.node_id_[0] = 0xC0;
    comp.node_id_[1] = 0xFF;
    comp.node_id_[2] = 0xEE;
    static const uint8_t key[] = {0xD1, 0x74, 0x34, 0x93, 0xFA, 0x94, 0x38, 0x45,
                                  0xAC, 0x43, 0x50, 0xEE, 0xFF, 0x34, 0x29, 0x34};
    std::memcpy(comp.system_key_, key, AES_KEY_SIZE);
    comp.initialized_ = true;
    comp.radio_ = &radio;
    esphome::test_random::set(0);
    add_cover(DEVICE_ID, /*opted_in=*/true, /*low_power=*/false);
  }

  void add_cover(const std::string &id, bool opted_in, bool low_power) {
    DeviceConfig cfg;
    cfg.type = DeviceType::ROLLER_SHUTTER;
    cfg.low_power = low_power;
    cfg.automation_lock_read = opted_in;
    comp.add_device(id, cfg);
    ASSERT_NE(comp.get_device(id), nullptr);
  }

  IoDevice &device() { return *comp.get_device(DEVICE_ID); }
  PeriodicPollPolicy &schedule() { return comp.automation_lock_read_policy_; }

  /// Queue a frame from the cover: the answer to the next request.
  void queue_answer(uint8_t cmd, const std::vector<uint8_t> &payload) {
    radio.queue_rx(test::make_rx_packet(test::make_device_reply(comp.node_id_, cmd, payload, DEVICE_NODE_ID)));
  }
  void queue_locked_answer() { queue_answer(CMD_PRIORITY_LEVEL_RESP, {0x05, 0xFF, 0x01}); }
  void queue_error(uint8_t code) { queue_answer(CMD_ERROR_RESP, {code}); }

  /// The read as the queue runs it, with an answer queued first (or none, for a silent cover).
  void read() { comp.read_priority_lock_(DEVICE_ID); }

  /// Move the manual clock to @p time_ms when it is still ahead.
  static void advance_to(uint32_t time_ms) {
    const auto wait = static_cast<int32_t>(time_ms - esphome::millis());
    if (wait > 0)
      esphome::test_clock::advance_ms(static_cast<uint32_t>(wait));
  }

  /// Wait for the cover's next read, have loop() queue it and run it, the way the main loop does.
  void run_due_read() {
    advance_to(schedule().get_next_poll(DEVICE_ID));
    comp.loop();
    ASSERT_EQ(comp.op_queue_.size(), 1u);
    ASSERT_EQ(comp.op_queue_.front().type, PendingOperationType::REQUEST_PRIORITY_LOCK);
    comp.process_pending_operation_();
  }

  /// A read the cover leaves unanswered, and the retry after it, unanswered too: one counted miss.
  void miss_read_and_retry() {
    run_due_read();
    ASSERT_TRUE(schedule().retry_armed(DEVICE_ID));
    run_due_read();
  }

  /// Run the boot read with an answer queued.
  void boot_read_answered_with(uint8_t cmd, const std::vector<uint8_t> &payload) {
    queue_answer(cmd, payload);
    run_due_read();
  }

  static size_t warnings(const test::LogCapture &log) { return log.count('W'); }

  /// Warnings about the lock read itself; a silent cover also draws the exchange's own warning, which is not counted.
  static size_t lock_read_warnings(const test::LogCapture &log) {
    return static_cast<size_t>(std::ranges::count_if(log.lines(), [](const auto &line) {
      return line.level == 'W' && line.text.find("lock read") != std::string::npos;
    }));
  }

  static bool logged(const test::LogCapture &log, const std::string &fragment) {
    return std::ranges::any_of(log.lines(),
                               [&fragment](const auto &line) { return line.text.find(fragment) != std::string::npos; });
  }

  esphome::test_clock::ManualClock clock{START_MS};  ///< Declared before the hub: the opt-in reads the clock.
  TestableLockReadComponent comp;
  MockRadio radio;
};

}  // namespace

// ============================================================================
// Who is asked
// ============================================================================

TEST_F(LockReadHub, OnlyACoverThatDeclaresTheOptionIsEverAsked) {
  add_cover("ABC124", /*opted_in=*/false, /*low_power=*/false);

  esphome::test_clock::advance_ms(3 * 3600000);
  comp.loop();
  ASSERT_EQ(comp.op_queue_.size(), 1u);
  EXPECT_EQ(comp.op_queue_.front().device_id, DEVICE_ID) << "the cover without the option is not on the schedule";

  comp.read_priority_lock_("ABC124");  // even a read asked for by hand is refused for it
  EXPECT_TRUE(radio.get_sent_data().empty());
}

TEST_F(LockReadHub, TheBootReadComesAtThePollsFirstDelayAndNotBefore) {
  esphome::test_clock::advance_ms(FIRST_READ_MS - START_MS - 1);
  comp.loop();
  EXPECT_TRUE(comp.op_queue_.empty());

  esphome::test_clock::advance_ms(1);
  comp.loop();
  ASSERT_EQ(comp.op_queue_.size(), 1u);
  EXPECT_EQ(comp.op_queue_.front().type, PendingOperationType::REQUEST_PRIORITY_LOCK);
  EXPECT_EQ(comp.op_queue_.front().device_id, DEVICE_ID);
}

TEST_F(LockReadHub, TheReadAsksForLevelSevenAndWakesALowPowerCover) {
  queue_locked_answer();
  read();
  ASSERT_FALSE(radio.get_sent_data().empty());
  const std::vector<uint8_t> always_alive = radio.get_sent_data().front();
  EXPECT_EQ(always_alive[8], CMD_PRIORITY_LEVEL_REQ);
  EXPECT_EQ(always_alive[9], ACEI_LEVEL_AUTO_DEFAULT) << "level 7, the level automatic moves use";
  EXPECT_EQ(always_alive[1] & CTRL1_LOW_POWER, 0);

  radio.clear();
  add_cover("ABC124", /*opted_in=*/true, /*low_power=*/true);
  comp.read_priority_lock_("ABC124");
  ASSERT_FALSE(radio.get_sent_data().empty());
  EXPECT_NE(radio.get_sent_data().front()[1] & CTRL1_LOW_POWER, 0) << "a low-power cover is woken for the read";
}

TEST_F(LockReadHub, AMovingCoverIsLeftAloneAndAskedAgainSoonWithoutCountingAMiss) {
  device().is_stopped = false;
  advance_to(schedule().get_next_poll(DEVICE_ID));
  comp.loop();
  ASSERT_EQ(comp.op_queue_.size(), 1u);
  const uint32_t now = esphome::millis();

  comp.process_pending_operation_();

  EXPECT_TRUE(radio.get_sent_data().empty());
  EXPECT_EQ(schedule().get_next_poll(DEVICE_ID), now + PERIODIC_POLL_MOVING_RETRY_MS) << "not a whole hour";
  EXPECT_EQ(schedule().get_failures(DEVICE_ID), 0u);
  EXPECT_FALSE(schedule().retry_armed(DEVICE_ID));
  EXPECT_EQ(device().automation_lock, AutomationLock::UNKNOWN);
}

// ============================================================================
// What an answer does to the sensor and the schedule
// ============================================================================

TEST_F(LockReadHub, ALockAnswerTurnsTheSensorOnAndKeepsTheHourlyRead) {
  for (const std::vector<uint8_t> &data : {std::vector<uint8_t>{0x05, 0xFF, 0x01}, std::vector<uint8_t>{0x05, 0xFF}}) {
    SCOPED_TRACE(data.size());
    device().automation_lock = AutomationLock::UNKNOWN;
    boot_read_answered_with(CMD_PRIORITY_LEVEL_RESP, data);
    EXPECT_EQ(device().automation_lock, AutomationLock::LOCKED);
    EXPECT_EQ(schedule().get_interval(DEVICE_ID), AUTOMATION_LOCK_READ_INTERVAL_MS);
    EXPECT_NE(device().last_seen_ms, 0u) << "the cover transmitted: link health is stamped";
  }
}

TEST_F(LockReadHub, TheAnswerOfARealLockedMotorTurnsTheSensorOn) {
  const uint8_t bytes[] = {0x8B, 0x00, 0x90, 0xDF, 0xDD, 0x7A, 0x38, 0xD1, 0x1A, 0x05, 0xFF, 0x01};
  IoFrame answer = corpus_test::frame_of(bytes);
  set_src(answer, DEVICE_NODE_ID);
  set_dst(answer, comp.node_id_);
  radio.queue_rx(test::make_rx_packet(answer));

  run_due_read();

  EXPECT_EQ(device().automation_lock, AutomationLock::LOCKED);
}

TEST_F(LockReadHub, AFreeAnswerTurnsTheSensorOffAndTakesTheCoverOffTheSchedule) {
  boot_read_answered_with(CMD_ERROR_RESP, {RESULT_CODE_0_STATE_DONE});

  EXPECT_EQ(device().automation_lock, AutomationLock::FREE);
  EXPECT_EQ(schedule().get_interval(DEVICE_ID), 0u) << "an unlocked cover is not asked again";
  esphome::test_clock::advance_ms(3 * 3600000);
  comp.loop();
  EXPECT_TRUE(comp.op_queue_.empty());
}

TEST_F(LockReadHub, AFreeAnswerToACoverThatWasFreeAlreadyStillEndsTheSchedule) {
  device().automation_lock = AutomationLock::FREE;  // an automatic move was taken before the boot read ran

  boot_read_answered_with(CMD_ERROR_RESP, {RESULT_CODE_0_STATE_DONE});

  EXPECT_EQ(schedule().get_interval(DEVICE_ID), 0u);
}

TEST_F(LockReadHub, TheHourlyReadFollowsTheLockWithJitterAndEndsWhenTheLockDoes) {
  esphome::test_random::set(0);
  boot_read_answered_with(CMD_PRIORITY_LEVEL_RESP, {0x05, 0xFF, 0x01});
  EXPECT_GE(schedule().get_next_poll(DEVICE_ID), esphome::millis() + SHORTEST_HOUR_MS - 1000);
  EXPECT_LE(schedule().get_next_poll(DEVICE_ID), esphome::millis() + SHORTEST_HOUR_MS + 1000);

  esphome::test_random::set(UINT32_MAX);
  queue_locked_answer();
  run_due_read();
  EXPECT_GE(schedule().get_next_poll(DEVICE_ID), esphome::millis() + LONGEST_HOUR_MS - 1000)
      << "the next hour is jittered again, up to ten percent longer";
  EXPECT_LE(schedule().get_next_poll(DEVICE_ID), esphome::millis() + LONGEST_HOUR_MS + 1000);

  queue_error(RESULT_CODE_0_STATE_DONE);  // the switch went back to A
  run_due_read();
  EXPECT_EQ(device().automation_lock, AutomationLock::FREE);
  EXPECT_EQ(schedule().get_interval(DEVICE_ID), 0u);
}

TEST_F(LockReadHub, WhileLockedTheChainNeverEndsOnMisses) {
  boot_read_answered_with(CMD_PRIORITY_LEVEL_RESP, {0x05, 0xFF, 0x01});

  for (int i = 0; i < 2 * PERIODIC_POLL_FAILURES_BEFORE_UNKNOWN; ++i)
    miss_read_and_retry();

  EXPECT_EQ(device().automation_lock, AutomationLock::LOCKED) << "a miss keeps the state";
  EXPECT_EQ(schedule().get_interval(DEVICE_ID), AUTOMATION_LOCK_READ_INTERVAL_MS);
  EXPECT_FALSE(comp.automation_lock_reads_ended_.contains(DEVICE_ID));
}

TEST_F(LockReadHub, AnAutomaticMoveTheMotorTakesEndsTheHourlyRead) {
  boot_read_answered_with(CMD_PRIORITY_LEVEL_RESP, {0x05, 0xFF, 0x01});
  ASSERT_EQ(schedule().get_interval(DEVICE_ID), AUTOMATION_LOCK_READ_INTERVAL_MS);
  // The status a resting Somfy motor answered an automation-level command with on A (corpus
  // somfy_smoove_am_exchange_priority_lock_sx1262).
  queue_answer(CMD_PRIVATE_RESP, {0x05, 0x80, 0xD2, 0x00, 0xF7, 0xFF, 0x00, 0x00, 0x90, 0xDF, 0xDD, 0x01, 0x00, 0x00});

  EXPECT_TRUE(comp.set_device_position_automatic_(DEVICE_ID, 0).accepted());

  EXPECT_EQ(device().automation_lock, AutomationLock::FREE);
  EXPECT_EQ(schedule().get_interval(DEVICE_ID), 0u) << "the motor took a level-7 move: no lock to watch";
}

TEST_F(LockReadHub, ALockThatTurnsOnOrOffByOtherMeansStartsAndEndsTheHourlyRead) {
  comp.set_automation_lock_(DEVICE_ID, AutomationLock::FREE);  // a taken automatic move, or a heard flip to A
  EXPECT_EQ(schedule().get_interval(DEVICE_ID), 0u);

  const uint32_t before = esphome::millis();
  comp.set_automation_lock_(DEVICE_ID, AutomationLock::LOCKED);  // a heard flip to M
  EXPECT_EQ(schedule().get_interval(DEVICE_ID), AUTOMATION_LOCK_READ_INTERVAL_MS);
  EXPECT_GE(schedule().get_next_poll(DEVICE_ID), before + SHORTEST_HOUR_MS);
  EXPECT_LE(schedule().get_next_poll(DEVICE_ID), before + LONGEST_HOUR_MS);

  comp.set_automation_lock_(DEVICE_ID, AutomationLock::FREE);
  EXPECT_EQ(schedule().get_interval(DEVICE_ID), 0u);
}

TEST_F(LockReadHub, ARefusedAutomaticMoveStartsTheHourlyReadAndTheReadKeepsItsRecordedRefusal) {
  comp.set_automation_lock_(DEVICE_ID, AutomationLock::FREE);
  queue_error(RESULT_PRIORITY_LOCKED);
  EXPECT_FALSE(comp.set_device_position_automatic_(DEVICE_ID, 0).accepted());
  ASSERT_EQ(device().automation_lock, AutomationLock::LOCKED);
  ASSERT_EQ(schedule().get_interval(DEVICE_ID), AUTOMATION_LOCK_READ_INTERVAL_MS);
  ASSERT_EQ(device().last_result_code, RESULT_PRIORITY_LOCKED);
  const uint32_t recorded_at = device().last_result_at_ms;

  queue_locked_answer();
  run_due_read();

  EXPECT_EQ(device().automation_lock, AutomationLock::LOCKED);
  EXPECT_EQ(device().last_result_code, RESULT_PRIORITY_LOCKED) << "the refusal stays on Active Issue";
  EXPECT_EQ(device().last_result_at_ms, recorded_at);
}

// ============================================================================
// Answers that end the reads, keep the state or are not heard
// ============================================================================

TEST_F(LockReadHub, ANotSupportedAnswerEndsTheReadsWithOneWarningAndKeepsTheState) {
  for (const uint8_t code : {RESULT_COMMAND_UNKNOWN, RESULT_PRIORITY_SERVICE_NOT_SUPPORTED}) {
    SCOPED_TRACE(static_cast<int>(code));
    comp.automation_lock_reads_ended_.clear();
    schedule().set_interval(DEVICE_ID, AUTOMATION_LOCK_READ_INTERVAL_MS, esphome::millis(), 0);
    device().automation_lock = AutomationLock::LOCKED;
    const test::LogCapture log(/*with_text=*/true);

    queue_error(code);
    run_due_read();

    EXPECT_EQ(warnings(log), 1u) << "one line, naming the cover";
    EXPECT_TRUE(logged(log, "does not answer the lock read"));
    EXPECT_EQ(device().automation_lock, AutomationLock::LOCKED);
    EXPECT_EQ(schedule().get_interval(DEVICE_ID), 0u);
    EXPECT_TRUE(comp.automation_lock_reads_ended_.contains(DEVICE_ID));
    EXPECT_EQ(device().last_result_code, 0) << "no fault is recorded";
  }
}

TEST_F(LockReadHub, AfterTheReadsEndNothingTurnsThemBackOnUntilTheNextBoot) {
  queue_error(RESULT_COMMAND_UNKNOWN);
  run_due_read();
  ASSERT_TRUE(comp.automation_lock_reads_ended_.contains(DEVICE_ID));
  radio.clear();

  comp.set_automation_lock_(DEVICE_ID, AutomationLock::LOCKED);
  esphome::test_clock::advance_ms(3 * 3600000);
  comp.loop();
  comp.read_priority_lock_(DEVICE_ID);

  EXPECT_EQ(schedule().get_interval(DEVICE_ID), 0u);
  EXPECT_TRUE(comp.op_queue_.empty());
  EXPECT_TRUE(radio.get_sent_data().empty());
}

TEST_F(LockReadHub, EveryOtherErrorAnswerKeepsTheStateAsksNoMoreSoonAndRecordsNothing) {
  for (const uint8_t code :
       {RESULT_PRIORITY_LEVEL_LOCKED, RESULT_PRIORITY_LOCKED, RESULT_UNKNOWN_STATUS_REPLY, RESULT_BLOCKED}) {
    SCOPED_TRACE(static_cast<int>(code));
    device().automation_lock = AutomationLock::LOCKED;
    schedule().set_interval(DEVICE_ID, AUTOMATION_LOCK_READ_INTERVAL_MS, esphome::millis(), 0);
    device().last_result_code = RESULT_PRIORITY_LOCKED;  // an earlier refusal, shown by Active Issue
    const uint32_t recorded_at = device().last_result_at_ms = 5;
    const test::LogCapture log;

    queue_error(code);
    run_due_read();

    EXPECT_EQ(device().automation_lock, AutomationLock::LOCKED);
    EXPECT_FALSE(schedule().retry_armed(DEVICE_ID)) << "no retry";
    EXPECT_EQ(schedule().get_interval(DEVICE_ID), AUTOMATION_LOCK_READ_INTERVAL_MS);
    EXPECT_EQ(device().last_result_code, RESULT_PRIORITY_LOCKED);
    EXPECT_EQ(device().last_result_at_ms, recorded_at);
    EXPECT_EQ(warnings(log), 0u);
    EXPECT_NE(device().last_seen_ms, 0u) << "an error answer is a frame from the cover";
  }
}

TEST_F(LockReadHub, AFreeAnswerLeavesTheLastResultAndTheWarningsAlone) {
  device().last_result_code = RESULT_PRIORITY_LOCKED;
  device().last_result_at_ms = 5;
  const test::LogCapture log;

  boot_read_answered_with(CMD_ERROR_RESP, {RESULT_CODE_0_STATE_DONE});

  EXPECT_EQ(device().last_result_code, RESULT_PRIORITY_LOCKED);
  EXPECT_EQ(device().last_result_at_ms, 5u);
  EXPECT_EQ(warnings(log), 0u);
}

TEST_F(LockReadHub, AnAnswerOfAnotherCommandSaysNothingAboutTheLock) {
  boot_read_answered_with(CMD_PRIVATE_RESP, {0x05, 0xFF, 0x01});

  EXPECT_EQ(device().automation_lock, AutomationLock::UNKNOWN);
  EXPECT_FALSE(schedule().retry_armed(DEVICE_ID));
  EXPECT_EQ(schedule().get_interval(DEVICE_ID), 0u) << "a cover whose sensor is not on is not asked hourly";
}

TEST_F(LockReadHub, AnErrorAnswerToTheBootReadIsNotAskedHourlyButALaterLockStartsTheHourlyRead) {
  boot_read_answered_with(CMD_ERROR_RESP, {RESULT_BLOCKED});
  ASSERT_EQ(device().automation_lock, AutomationLock::UNKNOWN);
  EXPECT_EQ(schedule().get_interval(DEVICE_ID), 0u);
  esphome::test_clock::advance_ms(3 * 3600000);
  comp.loop();
  EXPECT_TRUE(comp.op_queue_.empty()) << "no read while the sensor has no state";

  comp.set_automation_lock_(DEVICE_ID, AutomationLock::LOCKED);  // a refused automatic move or a heard flip to M

  EXPECT_EQ(schedule().get_interval(DEVICE_ID), AUTOMATION_LOCK_READ_INTERVAL_MS);
  EXPECT_FALSE(comp.automation_lock_reads_ended_.contains(DEVICE_ID));
}

TEST_F(LockReadHub, SilenceKeepsTheStateAndIsAskedAgainAfterAMinute) {
  device().automation_lock = AutomationLock::LOCKED;
  const test::LogCapture log(/*with_text=*/true);

  run_due_read();
  const uint32_t missed_at = esphome::millis();

  EXPECT_EQ(device().automation_lock, AutomationLock::LOCKED);
  EXPECT_TRUE(schedule().retry_armed(DEVICE_ID));
  EXPECT_EQ(schedule().get_failures(DEVICE_ID), 0u) << "the retry has not been asked yet";
  EXPECT_LE(schedule().get_next_poll(DEVICE_ID), missed_at + PERIODIC_POLL_MISS_RETRY_MS) << "a minute, not an hour";
  EXPECT_EQ(lock_read_warnings(log), 0u);
}

TEST_F(LockReadHub, ACoverThatNeverAnswersIsGivenUpAfterThreeUnansweredReads) {
  for (int i = 0; i < PERIODIC_POLL_FAILURES_BEFORE_UNKNOWN - 1; ++i) {
    miss_read_and_retry();
    EXPECT_FALSE(comp.automation_lock_reads_ended_.contains(DEVICE_ID)) << "miss " << i + 1;
  }
  const test::LogCapture log(/*with_text=*/true);

  miss_read_and_retry();

  EXPECT_TRUE(comp.automation_lock_reads_ended_.contains(DEVICE_ID));
  EXPECT_EQ(schedule().get_interval(DEVICE_ID), 0u);
  EXPECT_EQ(lock_read_warnings(log), 0u) << "quiet";
  EXPECT_EQ(device().automation_lock, AutomationLock::UNKNOWN);
}

TEST_F(LockReadHub, ACoverThatOnlyHeardRefusalsLockedIsGivenUpToo) {
  comp.set_automation_lock_(DEVICE_ID, AutomationLock::LOCKED);  // a heard flip started the hourly read

  for (int i = 0; i < PERIODIC_POLL_FAILURES_BEFORE_UNKNOWN; ++i)
    miss_read_and_retry();

  EXPECT_TRUE(comp.automation_lock_reads_ended_.contains(DEVICE_ID)) << "no answer ever came in this boot";
  EXPECT_EQ(device().automation_lock, AutomationLock::LOCKED);
}

TEST_F(LockReadHub, AnyAnswerEarlierMeansTheCoverIsNotSilent) {
  queue_error(RESULT_BLOCKED);  // an answer that says nothing about the lock still proves the cover hears us
  run_due_read();
  comp.set_automation_lock_(DEVICE_ID, AutomationLock::LOCKED);

  for (int i = 0; i < PERIODIC_POLL_FAILURES_BEFORE_UNKNOWN + 1; ++i)
    miss_read_and_retry();

  EXPECT_FALSE(comp.automation_lock_reads_ended_.contains(DEVICE_ID));
}

// ============================================================================
// A read that said free and a move that is refused anyway
// ============================================================================

TEST_F(LockReadHub, ARefusedMoveRightAfterAFreeReadEndsTheReadsOnceAndTheRefusalRulesAgain) {
  boot_read_answered_with(CMD_ERROR_RESP, {RESULT_CODE_0_STATE_DONE});
  ASSERT_EQ(device().automation_lock, AutomationLock::FREE);
  test::LogCapture log(/*with_text=*/true);

  queue_error(RESULT_PRIORITY_LOCKED);
  EXPECT_FALSE(comp.set_device_position_automatic_(DEVICE_ID, 0).accepted());

  EXPECT_TRUE(logged(log, "lock read said free"));
  EXPECT_TRUE(comp.automation_lock_reads_ended_.contains(DEVICE_ID));
  EXPECT_EQ(schedule().get_interval(DEVICE_ID), 0u) << "no hourly read follows";
  EXPECT_EQ(device().automation_lock, AutomationLock::LOCKED) << "the refusal rules as before";

  log.clear();
  queue_error(RESULT_PRIORITY_LOCKED);
  EXPECT_FALSE(comp.set_device_position_automatic_(DEVICE_ID, 0).accepted());
  EXPECT_FALSE(logged(log, "lock read said free")) << "said once";
}

TEST_F(LockReadHub, ARefusedMoveAfterAFlipOrATakenMoveIsNoContradiction) {
  boot_read_answered_with(CMD_ERROR_RESP, {RESULT_CODE_0_STATE_DONE});
  comp.set_automation_lock_(DEVICE_ID, AutomationLock::LOCKED);  // a flip to M heard after the read
  comp.set_automation_lock_(DEVICE_ID, AutomationLock::FREE);
  const test::LogCapture log(/*with_text=*/true);

  queue_error(RESULT_PRIORITY_LOCKED);
  EXPECT_FALSE(comp.set_device_position_automatic_(DEVICE_ID, 0).accepted());

  EXPECT_FALSE(logged(log, "lock read said free"));
  EXPECT_FALSE(comp.automation_lock_reads_ended_.contains(DEVICE_ID));
  EXPECT_EQ(schedule().get_interval(DEVICE_ID), AUTOMATION_LOCK_READ_INTERVAL_MS);
}

TEST_F(LockReadHub, ARefusedMoveWithNoReadBeforeItIsNoContradiction) {
  const test::LogCapture log(/*with_text=*/true);

  queue_error(RESULT_PRIORITY_LOCKED);
  EXPECT_FALSE(comp.set_device_position_automatic_(DEVICE_ID, 0).accepted());

  EXPECT_FALSE(logged(log, "lock read said free"));
  EXPECT_EQ(device().automation_lock, AutomationLock::LOCKED);
  EXPECT_FALSE(comp.automation_lock_reads_ended_.contains(DEVICE_ID));
}

// ============================================================================
// Queue and pairing
// ============================================================================

TEST_F(LockReadHub, ADueReadIsQueuedOnceAndPairingFlushesItWithoutLosingTheSchedule) {
  advance_to(FIRST_READ_MS);
  comp.loop();
  comp.queue_automation_lock_read_(DEVICE_ID);
  ASSERT_EQ(comp.op_queue_.size(), 1u) << "a read already waiting is not queued twice";

  comp.queue_discover_and_pair();

  ASSERT_EQ(comp.op_queue_.size(), 1u);
  EXPECT_EQ(comp.op_queue_.front().type, PendingOperationType::DISCOVER_AND_PAIR);
  EXPECT_EQ(schedule().get_interval(DEVICE_ID), AUTOMATION_LOCK_READ_INTERVAL_MS) << "the next read is still due";
  EXPECT_GT(schedule().get_next_poll(DEVICE_ID), esphome::millis()) << "popped for this interval, not lost";
}
