#include "decisions_automation_lock.h"

#include "corpus_test_helpers.h"
#include "test_helpers.h"

using namespace esphome::home_io_control;
using namespace test;

// ============================================================================
// Automation lock: what an answer at automation priority and a heard A/M switch say about it.
// ============================================================================
// Pure helpers in decisions_automation_lock.h, tested without radio or timing.

namespace {
constexpr AutomationLock ALL_LOCKS[] = {AutomationLock::UNKNOWN, AutomationLock::FREE, AutomationLock::LOCKED};
using Kind = CommandAnswer::Kind;
}  // namespace

TEST(Decisions, ACommandTakenAtAutomationPriorityFreesTheLock) {
  for (const AutomationLock current : ALL_LOCKS)
    EXPECT_EQ(decisions::automation_lock_after(current, CommandAnswer{Kind::TAKEN}), AutomationLock::FREE);
}

TEST(Decisions, AReplyThatKeptToALimitFreesTheLockLikeATakenCommand) {
  // The device answered at automation priority; what it limited was the parameter, not the priority.
  for (const AutomationLock current : ALL_LOCKS) {
    EXPECT_EQ(
        decisions::automation_lock_after(current, CommandAnswer{Kind::LIMITED, RESULT_PARAMETER_LIMITATION_ADJUSTMENT}),
        AutomationLock::FREE);
  }
}

TEST(Decisions, ARefusalForItsPrioritySetsTheLockInBothForms) {
  for (const AutomationLock current : ALL_LOCKS) {
    for (const uint8_t code : {RESULT_PRIORITY_LOCKED, RESULT_PRIORITY_LEVEL_LOCKED}) {
      EXPECT_EQ(decisions::automation_lock_after(current, CommandAnswer{Kind::REFUSED, code}), AutomationLock::LOCKED);
    }
  }
}

TEST(Decisions, EveryOtherAnswerKeepsTheLock) {
  for (const AutomationLock current : ALL_LOCKS) {
    EXPECT_EQ(decisions::automation_lock_after(current, CommandAnswer{}), current) << "no answer";
    EXPECT_EQ(decisions::automation_lock_after(current, CommandAnswer{Kind::UNCONFIRMED}), current)
        << "challenged, never closed";
    EXPECT_EQ(decisions::automation_lock_after(current, CommandAnswer{Kind::REFUSED, RESULT_COMMAND_UNKNOWN}), current);
    EXPECT_EQ(decisions::automation_lock_after(current, CommandAnswer{Kind::REFUSED}), current) << "no result byte";
    EXPECT_EQ(decisions::automation_lock_after(current, CommandAnswer{Kind::NOT_STARTED}), current)
        << "the hub never asked the device";
  }
}

TEST(Decisions, AHeardSwitchFlipSetsAndFreesTheLock) {
  for (const AutomationLock current : ALL_LOCKS) {
    EXPECT_EQ(decisions::automation_lock_after(current, OneWayModeSwitch::MANUAL), AutomationLock::LOCKED);
    EXPECT_EQ(decisions::automation_lock_after(current, OneWayModeSwitch::AUTO), AutomationLock::FREE);
    EXPECT_EQ(decisions::automation_lock_after(current, OneWayModeSwitch::NONE), current);
    EXPECT_EQ(decisions::automation_lock_after(current, OneWayModeSwitch::UNKNOWN), current);
  }
}

TEST(Decisions, OnlyAnAnsweredOrUnconfirmedCommandCountsAsAccepted) {
  EXPECT_TRUE(CommandAnswer{Kind::TAKEN}.accepted());
  EXPECT_TRUE(CommandAnswer{Kind::LIMITED}.accepted()) << "delivered and answered";
  EXPECT_TRUE(CommandAnswer{Kind::UNCONFIRMED}.accepted());
  EXPECT_FALSE(CommandAnswer{Kind::REFUSED}.accepted());
  EXPECT_FALSE(CommandAnswer{Kind::NOT_STARTED}.accepted());
  EXPECT_FALSE(CommandAnswer{}.accepted());
}

TEST(Decisions, OnlyATakenOrLimitedCommandWasClosedWithAReply) {
  EXPECT_TRUE(CommandAnswer{Kind::TAKEN}.replied());
  EXPECT_TRUE(CommandAnswer{Kind::LIMITED}.replied());
  EXPECT_FALSE(CommandAnswer{Kind::UNCONFIRMED}.replied());
  EXPECT_FALSE(CommandAnswer{Kind::REFUSED}.replied());
  EXPECT_FALSE(CommandAnswer{Kind::NOT_STARTED}.replied());
  EXPECT_FALSE(CommandAnswer{}.replied());
}

// ============================================================================
// A heater step from a command's answer.
// ============================================================================

TEST(Decisions, AHeaterStepEndsAsTheHubsAnswerSaysWhetherAFrameWentOut) {
  EXPECT_EQ(decisions::heater_step_result_of(CommandAnswer{Kind::TAKEN}), HeaterWriteStepResult::ACCEPTED);
  EXPECT_EQ(decisions::heater_step_result_of(CommandAnswer{Kind::UNCONFIRMED}), HeaterWriteStepResult::ACCEPTED);
  EXPECT_EQ(decisions::heater_step_result_of(CommandAnswer{Kind::LIMITED, RESULT_PARAMETER_LIMITATION_ADJUSTMENT}),
            HeaterWriteStepResult::ACCEPTED)
      << "a reply, as every reply is";
  EXPECT_EQ(decisions::heater_step_result_of(CommandAnswer{Kind::NOT_STARTED}), HeaterWriteStepResult::NOT_SENT);
  EXPECT_EQ(decisions::heater_step_result_of(CommandAnswer{}), HeaterWriteStepResult::NOT_ACKNOWLEDGED)
      << "sent and not answered";
  EXPECT_EQ(decisions::heater_step_result_of(CommandAnswer{Kind::REFUSED, RESULT_COMMAND_UNKNOWN}),
            HeaterWriteStepResult::NOT_ACKNOWLEDGED)
      << "the device refused it";
}

// ============================================================================
// The report of a queued cover operation from a command's answer.
// ============================================================================

TEST(Decisions, AQueuedCoverOperationReportsHowItsCommandEnded) {
  const auto outcome_of = [](CommandAnswer answer) { return decisions::cover_operation_report_of(7, answer).outcome; };
  EXPECT_EQ(outcome_of(CommandAnswer{Kind::TAKEN}), CoverOperationOutcome::TAKEN);
  EXPECT_EQ(outcome_of(CommandAnswer{Kind::UNCONFIRMED}), CoverOperationOutcome::UNCONFIRMED);
  EXPECT_EQ(outcome_of(CommandAnswer{Kind::LIMITED, RESULT_PARAMETER_LIMITATION_ADJUSTMENT}),
            CoverOperationOutcome::LIMITED);
  EXPECT_EQ(outcome_of(CommandAnswer{Kind::REFUSED, RESULT_NO_EXECUTION}), CoverOperationOutcome::REFUSED);
  EXPECT_EQ(outcome_of(CommandAnswer{Kind::NOT_STARTED}), CoverOperationOutcome::NOT_SENT);
  EXPECT_EQ(outcome_of(CommandAnswer{}), CoverOperationOutcome::NO_ANSWER) << "sent and not answered";
}

TEST(Decisions, AQueuedCoverOperationReportCarriesItsTicketAndTheResultCodeOfARefusalOrALimit) {
  EXPECT_EQ(decisions::cover_operation_report_of(42, CommandAnswer{Kind::TAKEN}).ticket, 42u);
  const CoverOperationReport refused =
      decisions::cover_operation_report_of(9, CommandAnswer{Kind::REFUSED, RESULT_NO_EXECUTION});
  EXPECT_EQ(refused.ticket, 9u);
  EXPECT_EQ(refused.result_code, RESULT_NO_EXECUTION);
  EXPECT_EQ(decisions::cover_operation_report_of(9, CommandAnswer{Kind::TAKEN, 5}).result_code, 0u)
      << "a code on a taken answer is not reported";
  EXPECT_EQ(
      decisions::cover_operation_report_of(9, CommandAnswer{Kind::LIMITED, RESULT_PARAMETER_LIMITATION_ADJUSTMENT})
          .result_code,
      RESULT_PARAMETER_LIMITATION_ADJUSTMENT);
}

// ============================================================================
// Priority-level read: what the device's answer at level 7 says about its lock.
// ============================================================================

namespace {
using decisions::priority_lock_answer;

/// The 0x1A answers two Somfy motors locked by their A/M switch gave to level 7 (PR #268), as parsed from the wire.
IoFrame locked_answer_of_first_motor() {
  const uint8_t bytes[] = {0x8B, 0x00, 0x90, 0xDF, 0xDD, 0x7A, 0x38, 0xD1, 0x1A, 0x05, 0xFF, 0x01};
  return corpus_test::frame_of(bytes);
}
IoFrame locked_answer_of_second_motor() {
  const uint8_t bytes[] = {0x8B, 0x00, 0x90, 0xDF, 0xDD, 0xDF, 0x14, 0xF3, 0x1A, 0x05, 0xFF, 0x01};
  return corpus_test::frame_of(bytes);
}

/// An error reply carrying @p data.
IoFrame error_reply(const std::vector<uint8_t> &data) {
  return make_device_reply(OWN_ID, CMD_ERROR_RESP, data, DST_ID);
}

/// Every received frame of a probe capture that is an error reply.
std::vector<IoFrame> error_replies_of(const char *capture_id) {
  std::vector<IoFrame> replies;
  const corpus::CorpusCapture *capture = corpus_test::capture_by_id(capture_id);
  EXPECT_NE(capture, nullptr) << capture_id << " is missing from the corpus";
  for (size_t i = 0; capture != nullptr && i < capture->frame_count; i++) {
    if (!capture->frames[i].tx && capture->frames[i].has_cmd && capture->frames[i].cmd == CMD_ERROR_RESP)
      replies.push_back(corpus_test::parse_capture_frame(capture->frames[i]));
  }
  return replies;
}
}  // namespace

TEST(Decisions, ALockAnswerFromARealLockedMotorIsLocked) {
  const IoFrame first = locked_answer_of_first_motor();
  const IoFrame second = locked_answer_of_second_motor();
  EXPECT_EQ(priority_lock_answer(&first), decisions::PriorityLockAnswer::LOCKED);
  EXPECT_EQ(priority_lock_answer(&second), decisions::PriorityLockAnswer::LOCKED);
}

TEST(Decisions, TheAnswersOfDevicesLockedForATimeFollowTheLock) {
  // Each capture asks the levels 7 to 2 during a lock of the levels 4 to 7, then level 7 until the lock has ended:
  // every 0x1A answer reads as locked and every FE 05 as free, whatever the remaining time byte says.
  for (const char *capture_id :
       {"somfy_awning_probe_priority_level_locked_sx1262", "somfy_izymo_dimmer_probe_priority_level_locked_sx1262"}) {
    const corpus::CorpusCapture *capture = corpus_test::capture_by_id(capture_id);
    ASSERT_NE(capture, nullptr) << capture_id << " is missing from the corpus";
    size_t locked = 0;
    size_t free_answers = 0;
    for (size_t i = 0; i < capture->frame_count; i++) {
      if (capture->frames[i].tx || !capture->frames[i].has_cmd)
        continue;
      const IoFrame reply = corpus_test::parse_capture_frame(capture->frames[i]);
      if (capture->frames[i].cmd == CMD_PRIORITY_LEVEL_RESP) {
        EXPECT_EQ(priority_lock_answer(&reply), decisions::PriorityLockAnswer::LOCKED) << capture_id << " frame " << i;
        locked++;
      } else {
        EXPECT_EQ(priority_lock_answer(&reply), decisions::PriorityLockAnswer::FREE) << capture_id << " frame " << i;
        free_answers++;
      }
    }
    EXPECT_EQ(locked, 10U) << capture_id;
    EXPECT_GE(free_answers, 6U) << capture_id;
  }
}

TEST(Decisions, TheErrorAnswersOfUnlockedDevicesAreFree) {
  for (const char *capture :
       {"somfy_awning_probe_priority_level_sx1262", "somfy_izymo_dimmer_probe_priority_level_sx1262"}) {
    const std::vector<IoFrame> replies = error_replies_of(capture);
    EXPECT_FALSE(replies.empty()) << capture;
    for (const IoFrame &reply : replies)
      EXPECT_EQ(priority_lock_answer(&reply), decisions::PriorityLockAnswer::FREE) << capture;
  }
}

TEST(Decisions, NoAnswerIsNone) { EXPECT_EQ(priority_lock_answer(nullptr), decisions::PriorityLockAnswer::NONE); }

TEST(Decisions, ACommandUnknownAndAPriorityServiceNotSupportedAnswerEndTheReads) {
  const IoFrame unknown = error_reply({RESULT_COMMAND_UNKNOWN});
  const IoFrame no_service = error_reply({RESULT_PRIORITY_SERVICE_NOT_SUPPORTED});
  EXPECT_EQ(priority_lock_answer(&unknown), decisions::PriorityLockAnswer::UNSUPPORTED);
  EXPECT_EQ(priority_lock_answer(&no_service), decisions::PriorityLockAnswer::UNSUPPORTED);
}

TEST(Decisions, EveryOtherAnswerSaysNothingAboutTheLock) {
  const IoFrame no_data_answer = make_device_reply(OWN_ID, CMD_PRIORITY_LEVEL_RESP, {}, DST_ID);
  const IoFrame foreign = make_device_reply(OWN_ID, CMD_PRIVATE_RESP, {0x05, 0xFF, 0x01}, DST_ID);
  const IoFrame empty_error = error_reply({});
  const IoFrame longer_free = error_reply({RESULT_CODE_0_STATE_DONE, 0x00});
  for (const IoFrame &frame : {no_data_answer, foreign, empty_error, longer_free})
    EXPECT_EQ(priority_lock_answer(&frame), decisions::PriorityLockAnswer::OTHER);
  for (const uint8_t code : {RESULT_COMMAND_COMPLETED_OK, RESULT_PRIORITY_LEVEL_LOCKED, RESULT_PRIORITY_LOCKED,
                             RESULT_BLOCKED, RESULT_UNKNOWN_STATUS_REPLY}) {
    const IoFrame frame = error_reply({code});
    EXPECT_EQ(priority_lock_answer(&frame), decisions::PriorityLockAnswer::OTHER) << "code " << static_cast<int>(code);
  }
}

TEST(Decisions, TheReadSetsTheLockOnLockedAndFreeAndKeepsItOtherwise) {
  using Answer = decisions::PriorityLockAnswer;
  for (const AutomationLock current : ALL_LOCKS) {
    EXPECT_EQ(decisions::automation_lock_after(current, Answer::LOCKED), AutomationLock::LOCKED);
    EXPECT_EQ(decisions::automation_lock_after(current, Answer::FREE), AutomationLock::FREE);
    for (const Answer kept : {Answer::NONE, Answer::UNSUPPORTED, Answer::OTHER})
      EXPECT_EQ(decisions::automation_lock_after(current, kept), current);
  }
}
