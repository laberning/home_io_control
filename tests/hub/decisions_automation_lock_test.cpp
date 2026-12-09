#include "decisions_automation_lock.h"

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
