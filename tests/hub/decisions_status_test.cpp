#include "decisions_status.h"

#include "test_helpers.h"

using namespace esphome::home_io_control;
using namespace test;

// ============================================================================
// Status rules: execution state, rain limitation, stopped reports, overheard commands, heater model check and EXECUTE
// result codes.
// ============================================================================
// Pure helpers in decisions_status.h, tested without radio or timing.

// ========================================================================================
// Execution state (byte 0 of a status reply)
// ========================================================================================

TEST(Decisions, WaitingForItsTurnWaitingForPowerAndExecutingAreMoving) {
  EXPECT_TRUE(decisions::is_executing(ExecutionState::WAITING_FOR_EXECUTING));
  EXPECT_TRUE(decisions::is_executing(ExecutionState::WAITING_FOR_POWER));
  EXPECT_TRUE(decisions::is_executing(ExecutionState::EXECUTING));
  EXPECT_FALSE(decisions::is_executing(ExecutionState::NON_EXECUTING));
  EXPECT_FALSE(decisions::is_executing(ExecutionState::EXECUTION_ERROR));
  EXPECT_FALSE(decisions::is_executing(ExecutionState::DONE));
  EXPECT_FALSE(decisions::is_executing(ExecutionState::UNDEFINED));
}

TEST(Decisions, StatusByteReadsAsStoppedByItsStateForEveryOfTheEightValues) {
  // Result code 0 and result code 5 (as an SML answers) over each state.
  for (const uint8_t code_bits : {0x00, 0x28}) {
    EXPECT_TRUE(decisions::reads_stopped_by_status_byte(code_bits | 0)) << "state 0: unable to execute, at rest";
    EXPECT_TRUE(decisions::reads_stopped_by_status_byte(code_bits | 1)) << "state 1: error, at rest";
    EXPECT_FALSE(decisions::reads_stopped_by_status_byte(code_bits | 2)) << "state 2: waiting for its turn";
    EXPECT_FALSE(decisions::reads_stopped_by_status_byte(code_bits | 3)) << "state 3: waiting for power";
    EXPECT_FALSE(decisions::reads_stopped_by_status_byte(code_bits | 4)) << "state 4: executing";
    EXPECT_TRUE(decisions::reads_stopped_by_status_byte(code_bits | 5)) << "state 5: done";
    EXPECT_FALSE(decisions::reads_stopped_by_status_byte(code_bits | 6)) << "state 6: undefined, bit 0 clear";
    EXPECT_TRUE(decisions::reads_stopped_by_status_byte(code_bits | 7)) << "state 7: undefined, bit 0 set";
  }
}

TEST(Decisions, StateThreeDisagreesWithTheStoppedBitItReplaced) {
  // Why the state is read: waiting for power has bit 0 set, which read as at rest.
  EXPECT_NE(decisions::reads_stopped_by_status_byte(0x03), (0x03 & STATUS_STOPPED) != 0);
  EXPECT_NE(decisions::reads_stopped_by_status_byte(0x00), (0x00 & STATUS_STOPPED) != 0)
      << "and state 0 has it clear, which read as moving";
  EXPECT_EQ(decisions::reads_stopped_by_status_byte(0x04), (0x04 & STATUS_STOPPED) != 0) << "4 and 5 agree";
  EXPECT_EQ(decisions::reads_stopped_by_status_byte(0x05), (0x05 & STATUS_STOPPED) != 0);
}

// ========================================================================================
// Rain limitation (derived from observed status)
// ========================================================================================

namespace {
decisions::RainLimitationInput rain_input() {
  return {/*has_last_command=*/true,
          /*originator=*/ORIGINATOR_USER_REMOTE,
          /*rain_evidence_recent=*/false,
          /*predicted_target=*/0.0F,
          /*observed_target=*/93.0F,
          /*stopped=*/true};
}
}  // namespace

TEST(Decisions, RainLimitedByRainOriginatorWhetherMovingOrStopped) {
  auto in = rain_input();
  in.originator = ORIGINATOR_RAIN_SENSOR;
  in.stopped = false;
  EXPECT_EQ(decisions::rain_limitation_rule(in), decisions::RainLimitationRule::RAIN_ORIGINATOR);
  in.stopped = true;
  EXPECT_TRUE(decisions::is_rain_limited(in));
}

TEST(Decisions, RainOriginatorNeedsAWellFormedRecord) {
  auto in = rain_input();
  in.originator = ORIGINATOR_RAIN_SENSOR;
  in.has_last_command = false;
  EXPECT_FALSE(decisions::is_rain_limited(in));
}

TEST(Decisions, RainClampedCommandWithFreshEvidenceIsLimited) {
  auto in = rain_input();
  in.rain_evidence_recent = true;
  EXPECT_EQ(decisions::rain_limitation_rule(in), decisions::RainLimitationRule::CLAMPED_COMMAND);
}

TEST(Decisions, RainClampNotLabelledWithoutRecentEvidence) {
  auto in = rain_input();
  in.rain_evidence_recent = false;
  EXPECT_FALSE(decisions::is_rain_limited(in));
}

TEST(Decisions, RainClampNotLabelledWhileMoving) {
  auto in = rain_input();
  in.rain_evidence_recent = true;
  in.stopped = false;
  EXPECT_FALSE(decisions::is_rain_limited(in));
}

TEST(Decisions, RainClampNeedsBothTargetsKnown) {
  auto in = rain_input();
  in.rain_evidence_recent = true;
  in.predicted_target = UNKNOWN_POSITION;
  EXPECT_FALSE(decisions::is_rain_limited(in));
  in = rain_input();
  in.rain_evidence_recent = true;
  in.observed_target = UNKNOWN_POSITION;
  EXPECT_FALSE(decisions::is_rain_limited(in));
}

TEST(Decisions, RainClampWithinToleranceIsNotAClamp) {
  auto in = rain_input();
  in.rain_evidence_recent = true;
  in.observed_target = in.predicted_target;  // reached exactly what was asked
  EXPECT_FALSE(decisions::is_rain_limited(in));
}

TEST(Decisions, RainLimitationOtherOriginatorsAreNotRain) {
  auto in = rain_input();
  for (uint8_t originator : {ORIGINATOR_USER_REMOTE, ORIGINATOR_WIND_SENSOR}) {
    in.originator = originator;
    EXPECT_FALSE(decisions::is_rain_limited(in)) << "originator " << static_cast<int>(originator);
  }
}

TEST(Decisions, RainLimitationRuleNames) {
  EXPECT_STREQ(decisions::rain_limitation_rule_name(decisions::RainLimitationRule::NONE), "none");
  EXPECT_STREQ(decisions::rain_limitation_rule_name(decisions::RainLimitationRule::RAIN_ORIGINATOR), "rain_originator");
  EXPECT_STREQ(decisions::rain_limitation_rule_name(decisions::RainLimitationRule::CLAMPED_COMMAND), "clamped_command");
}

// ========================================================================================
// Rain state from the minimum limitation
// ========================================================================================

TEST(Decisions, RainThresholdIsEightyNinePercentInRawUnits) {
  EXPECT_EQ(decisions::RAIN_MINIMUM_LIMIT_RAW, 0xB200);
  EXPECT_EQ(decisions::RAIN_MINIMUM_LIMIT_RAW * 100 / STATUS_POS_MAX, decisions::RAIN_MINIMUM_LIMIT_PERCENT);
}

TEST(Decisions, RainFromMinimumLimitValue) {
  struct Case {
    uint16_t value_raw;
    std::optional<bool> expected;
  };
  const Case cases[] = {
      {0x0000, false},         // dry reply heard from a real window
      {0xB1FF, false},         // one raw unit below the threshold
      {0xB200, true},          // 89 %, the boundary
      {0xBA00, true},          // 91 %
      {0xC800, true},          // 100 %
      {0xC801, std::nullopt},  // not a percentage
      {0xD400, std::nullopt},  // "unknown position" selector
      {0xF7FF, std::nullopt},
  };
  for (const auto &c : cases) {
    EXPECT_EQ(decisions::rain_from_minimum_limit(c.value_raw), c.expected) << "value 0x" << std::hex << c.value_raw;
  }
}

TEST(Decisions, OnlyAPartialLimitNeedsTheEntryRead) {
  struct Case {
    uint16_t value_raw;
    uint8_t status_byte;
    bool expected;
  };
  const Case cases[] = {
      {0x0000, 0x00, false},  // dry
      {0x0001, 0x00, true},   // any limit above 0 %
      {0x6400, 0x00, true},   // the remote's override, 50 %
      {0xB1FF, 0x00, true},   // one raw unit below the rain threshold
      {0xB200, 0x00, false},  // 89 %: rain by value
      {0xC800, 0x00, false},  // fully limited
      {0x6400, 0x48, false},  // a non-zero result code gave no value
  };
  for (const auto &c : cases) {
    LimitationStatus status;
    status.value_raw = c.value_raw;
    status.status_byte = c.status_byte;
    EXPECT_EQ(decisions::rain_poll_needs_entry_read(status, false), c.expected)
        << "value 0x" << std::hex << c.value_raw;
    EXPECT_FALSE(decisions::rain_poll_needs_entry_read(status, true))
        << "the hub's own override decides alone, value 0x" << std::hex << c.value_raw;
  }
}

TEST(Decisions, RainFromLimitationAnswersTable) {
  struct Case {
    const char *name;
    uint16_t value_raw;
    std::optional<uint8_t> entry_originator;  // empty: no entry answer
    std::optional<bool> previous;
    bool own_override_running;
    std::optional<bool> expected;
  };
  const std::optional<bool> unknown = std::nullopt;
  const Case cases[] = {
      {"89_percent_is_rain_without_an_entry", 0xB200, std::nullopt, false, false, true},
      {"rain_by_value_wins_over_a_user_entry", 0xB200, ORIGINATOR_USER_REMOTE, false, false, true},
      {"dry_without_an_entry", 0x0000, std::nullopt, true, false, false},
      {"own_override_running_is_rain", 0x0000, std::nullopt, unknown, true, true},
      {"own_override_running_is_rain_for_a_partial_limit", 0x6400, ORIGINATOR_USER_REMOTE, false, true, true},
      {"partial_with_rain_originator_is_rain", 0x6400, ORIGINATOR_RAIN_SENSOR, false, false, true},
      {"partial_with_user_originator_keeps_rain", 0x6400, ORIGINATOR_USER_REMOTE, true, false, true},
      {"partial_with_user_originator_keeps_dry", 0x6400, ORIGINATOR_USER_REMOTE, false, false, false},
      {"partial_with_user_originator_and_no_past_reads_dry", 0x6400, ORIGINATOR_USER_REMOTE, unknown, false, false},
      {"partial_with_another_originator_is_the_value_rule", 0x6400, 0x03, true, false, false},
      {"partial_without_an_entry_is_the_value_rule", 0x6400, std::nullopt, true, false, false},
      {"a_user_entry_for_a_limit_of_zero_changes_nothing", 0x0000, ORIGINATOR_USER_REMOTE, true, false, false},
      {"a_rain_entry_for_a_limit_of_zero_changes_nothing", 0x0000, ORIGINATOR_RAIN_SENSOR, false, false, false},
      {"not_a_percentage", 0xD400, ORIGINATOR_RAIN_SENSOR, true, true, std::nullopt},
  };
  for (const auto &c : cases) {
    LimitationStatus status;
    status.value_raw = c.value_raw;
    std::optional<LimitationEntry> entry;
    if (c.entry_originator.has_value()) {
      entry = LimitationEntry{};
      entry->value_raw = c.value_raw;
      entry->originator = *c.entry_originator;
    }
    EXPECT_EQ(decisions::rain_from_limitation_answers(status, entry, c.previous, c.own_override_running), c.expected)
        << c.name;
  }
}

TEST(Decisions, RainFromLimitationAnswersIgnoresAnEntryThatCarriesAResultCode) {
  LimitationStatus status;
  status.value_raw = 0x6400;
  LimitationEntry entry;
  entry.originator = ORIGINATOR_RAIN_SENSOR;
  entry.status_byte = 0x48;
  EXPECT_EQ(decisions::rain_from_limitation_answers(status, entry, false, false), false);

  status.status_byte = 0x48;  // the minimum read itself gave no value
  entry.status_byte = 0x00;
  EXPECT_EQ(decisions::rain_from_limitation_answers(status, entry, true, true), std::nullopt);
}

TEST(Decisions, OwnRainOverrideRunsUntilItsTimePlusOneStepOrUntilTheCoverIsClosedAndStopped) {
  IoDevice dev;
  EXPECT_FALSE(decisions::own_rain_override_running(dev, 1000)) << "the hub started none";

  dev.own_rain_override_started_ms = 1000;
  dev.last_status = 1000;
  dev.position = 50.0F;
  EXPECT_TRUE(decisions::own_rain_override_running(dev, 1000));
  EXPECT_TRUE(decisions::own_rain_override_running(dev, 1000 + decisions::OWN_RAIN_OVERRIDE_HOLD_MS - 1));
  EXPECT_FALSE(decisions::own_rain_override_running(dev, 1000 + decisions::OWN_RAIN_OVERRIDE_HOLD_MS));
  EXPECT_EQ(decisions::OWN_RAIN_OVERRIDE_HOLD_MS, (RAIN_OVERRIDE_DURATION_S + LIMITATION_TIME_STEP_S) * 1000U);
}

TEST(Decisions, OwnRainOverrideSurvivesTheMillisecondCounterWrapping) {
  IoDevice dev;
  dev.own_rain_override_started_ms = 0xFFFFFF00U;
  dev.last_status = 0xFFFFFF00U;
  EXPECT_TRUE(decisions::own_rain_override_running(dev, 0x00001000U));
  EXPECT_FALSE(decisions::own_rain_override_running(dev, 0xFFFFFF00U + decisions::OWN_RAIN_OVERRIDE_HOLD_MS));
}

TEST(Decisions, OwnRainOverrideEndsOnlyWhenAStatusAfterItsStartShowsTheCoverClosedAndStopped) {
  IoDevice dev;
  dev.own_rain_override_started_ms = 5000;
  dev.position = 100.0F;
  dev.is_stopped = true;
  dev.last_status = 4000;
  EXPECT_TRUE(decisions::own_rain_override_running(dev, 6000)) << "the closed status is older than the override";

  dev.last_status = 5000;
  EXPECT_TRUE(decisions::own_rain_override_running(dev, 6000)) << "a status of the very millisecond is not later";

  dev.last_status = 6000;
  EXPECT_FALSE(decisions::own_rain_override_running(dev, 6000));

  dev.is_stopped = false;
  EXPECT_TRUE(decisions::own_rain_override_running(dev, 6000)) << "closed but still moving";

  dev.is_stopped = true;
  dev.position = 50.0F;
  EXPECT_TRUE(decisions::own_rain_override_running(dev, 6000)) << "stopped at 50 %";

  dev.position = UNKNOWN_POSITION;
  EXPECT_TRUE(decisions::own_rain_override_running(dev, 6000));
}

TEST(Decisions, OwnRainOverrideReadsAnInvertedCoverClosedAtZero) {
  IoDevice dev;
  dev.inverted = true;
  dev.own_rain_override_started_ms = 5000;
  dev.last_status = 6000;
  dev.is_stopped = true;
  dev.position = 100.0F;
  EXPECT_TRUE(decisions::own_rain_override_running(dev, 6000));
  dev.position = 0.0F;
  EXPECT_FALSE(decisions::own_rain_override_running(dev, 6000));
}

TEST(Decisions, RainFromLimitationReplyUsesTheValueWhenTheResultCodeIsZero) {
  LimitationStatus status;
  status.value_raw = 0xBA00;
  status.originator = 0x02;
  status.time_raw = 0x1D;
  EXPECT_EQ(decisions::rain_from_limitation_reply(status), true);

  status.originator = 0x00;  // originator and remaining time do not change the decision
  status.time_raw = 0x00;
  EXPECT_EQ(decisions::rain_from_limitation_reply(status), true);

  status.value_raw = 0x0000;
  EXPECT_EQ(decisions::rain_from_limitation_reply(status), false);

  status.status_byte = 0x05;  // the awning's byte: code 0, state 5; the state bits do not matter
  EXPECT_EQ(decisions::rain_from_limitation_reply(status), false);
  status.value_raw = 0xBA00;
  EXPECT_EQ(decisions::rain_from_limitation_reply(status), true);

  status.status_byte = 0x2D;  // result code 5: the device gave no value
  EXPECT_EQ(decisions::rain_from_limitation_reply(status), std::nullopt);
  status.value_raw = 0x0000;
  EXPECT_EQ(decisions::rain_from_limitation_reply(status), std::nullopt) << "2D 00 00 00 00 gives no value either";
  status.status_byte = 0x28;  // a non-zero code with state 0 is no value either
  status.value_raw = 0x0000;
  EXPECT_EQ(decisions::rain_from_limitation_reply(status), std::nullopt);
}

// ========================================================================================
// Stopped reports (issue #151)
// ========================================================================================

namespace {

/// A report at 30 % with target 0 %, far enough off to need confirming.
decisions::StoppedReportInput off_target_report(StopCandidate candidate, bool follow_up_possible = true) {
  return {true, 0.0f, 30.0f, candidate, follow_up_possible};
}

StopCandidate candidate_at(float target, float position) {
  StopCandidate c;
  c.target = target;
  c.position = position;
  return c;
}

}  // namespace

TEST(Decisions, StoppedReportMovingFlagIsMovingWhateverThePositions) {
  EXPECT_EQ(decisions::classify_stopped_report({false, 0.0f, 0.0f, candidate_at(0.0f, 0.0f), true}),
            decisions::StoppedReport::MOVING);
}

TEST(Decisions, StoppedReportOnTargetIsStopped) {
  EXPECT_EQ(decisions::classify_stopped_report({true, 50.0f, 50.1f, {}, true}), decisions::StoppedReport::STOPPED)
      << "within STATUS_POS_TOLERANCE_RAW counts as on target";
}

TEST(Decisions, StoppedReportWithoutPositionsToCompareIsStopped) {
  EXPECT_EQ(decisions::classify_stopped_report({true, UNKNOWN_POSITION, 30.0f, {}, true}),
            decisions::StoppedReport::STOPPED);
  EXPECT_EQ(decisions::classify_stopped_report({true, 30.0f, UNKNOWN_POSITION, {}, true}),
            decisions::StoppedReport::STOPPED);
}

TEST(Decisions, FirstOffTargetStoppedReportSettles) {
  EXPECT_EQ(decisions::classify_stopped_report(off_target_report({})), decisions::StoppedReport::SETTLING);
}

TEST(Decisions, RepeatedOffTargetStoppedReportIsConfirmed) {
  EXPECT_EQ(decisions::classify_stopped_report(off_target_report(candidate_at(0.0f, 30.0f))),
            decisions::StoppedReport::STOPPED_CONFIRMED);
}

TEST(Decisions, OffTargetStoppedReportAtAnotherPositionDoesNotConfirm) {
  EXPECT_EQ(decisions::classify_stopped_report(off_target_report(candidate_at(0.0f, 40.0f))),
            decisions::StoppedReport::SETTLING)
      << "a device that moved between the two reports was not at rest";
}

TEST(Decisions, OffTargetStoppedReportWithANewTargetDoesNotConfirm) {
  // At rest off target at 30 % (target 100 %), then commanded to 0 %: a motor that has not started
  // yet answers "stopped, target 0 %, current 30 %". The old report must not confirm it.
  EXPECT_EQ(decisions::classify_stopped_report(off_target_report(candidate_at(100.0f, 30.0f))),
            decisions::StoppedReport::SETTLING);
}

TEST(Decisions, OffTargetStoppedReportWithNoFollowUpPollIsTakenAsAtRest) {
  EXPECT_EQ(decisions::classify_stopped_report(off_target_report({}, /*follow_up_possible=*/false)),
            decisions::StoppedReport::STOPPED_UNCONFIRMABLE);
}

TEST(Decisions, StoppedReportVerdictsMapToRestAndCandidate) {
  using decisions::StoppedReport;
  EXPECT_FALSE(decisions::stopped_report_at_rest(StoppedReport::MOVING));
  EXPECT_FALSE(decisions::stopped_report_at_rest(StoppedReport::SETTLING));
  EXPECT_TRUE(decisions::stopped_report_at_rest(StoppedReport::STOPPED));
  EXPECT_TRUE(decisions::stopped_report_at_rest(StoppedReport::STOPPED_CONFIRMED));
  EXPECT_TRUE(decisions::stopped_report_at_rest(StoppedReport::STOPPED_UNCONFIRMABLE));

  EXPECT_FALSE(decisions::stopped_report_keeps_candidate(StoppedReport::MOVING));
  EXPECT_FALSE(decisions::stopped_report_keeps_candidate(StoppedReport::STOPPED));
  EXPECT_TRUE(decisions::stopped_report_keeps_candidate(StoppedReport::SETTLING));
  EXPECT_TRUE(decisions::stopped_report_keeps_candidate(StoppedReport::STOPPED_CONFIRMED))
      << "kept so a later poll at the same place confirms at once";
  EXPECT_TRUE(decisions::stopped_report_keeps_candidate(StoppedReport::STOPPED_UNCONFIRMABLE));
}

TEST(Decisions, StoppedReportOfADeviceWithoutMotionIsStopped) {
  decisions::StoppedReportInput in = off_target_report({});
  in.has_motion = false;
  EXPECT_EQ(decisions::classify_stopped_report(in), decisions::StoppedReport::STOPPED)
      << "a heater's setpoint/reading gap is no movement";
}

TEST(Decisions, OverheardCommandWritesOnlyForTheWriteCommands) {
  for (int cmd = 0; cmd <= 0xFF; ++cmd) {
    const bool expected = cmd == CMD_EXECUTE || cmd == CMD_ACTIVATE_MODE || cmd == CMD_WRITE_PRIVATE;
    EXPECT_EQ(decisions::overheard_command_writes(static_cast<uint8_t>(cmd)), expected) << "cmd " << cmd;
  }
}

TEST(Decisions, FrameIssueIsAWarningOnlyWhenAddressedToADeviceOrToUs) {
  // dst is the hub: a real problem whoever the source is.
  EXPECT_TRUE(decisions::frame_issue_is_warning(false, true));
  // dst is a registered device.
  EXPECT_TRUE(decisions::frame_issue_is_warning(true, false));
  // dst is neither (a broadcast such as 00003F, or another controller), even from a registered
  // source: overheard traffic, DEBUG.
  EXPECT_FALSE(decisions::frame_issue_is_warning(false, false));
}

TEST(Decisions, StatusUpdateAckChannelOrderPutsTheReceiveChannelFirst) {
  using Order = std::array<uint32_t, 3>;
  EXPECT_EQ(decisions::status_update_ack_channel_order(FREQ_CH3), (Order{FREQ_CH3, FREQ_CH1, FREQ_CH2}));
  EXPECT_EQ(decisions::status_update_ack_channel_order(FREQ_CH2), (Order{FREQ_CH2, FREQ_CH1, FREQ_CH3}));
  EXPECT_EQ(decisions::status_update_ack_channel_order(FREQ_CH1), (Order{FREQ_CH1, FREQ_CH2, FREQ_CH3}));
  EXPECT_EQ(decisions::status_update_ack_channel_order(0), (Order{FREQ_CH1, FREQ_CH2, FREQ_CH3}));
}

// === Heater model check ===

TEST(Decisions, HeaterModelHintFlagsOnlyADeclarationTheTowelModeRegisterContradicts) {
  using decisions::HeaterModelHint;
  EXPECT_EQ(decisions::classify_heater_model_hint(DeviceModel::TOWEL_DRYER, false),
            HeaterModelHint::LOOKS_LIKE_RADIATOR);
  EXPECT_EQ(decisions::classify_heater_model_hint(DeviceModel::NONE, true), HeaterModelHint::LOOKS_LIKE_TOWEL_DRYER);
  EXPECT_EQ(decisions::classify_heater_model_hint(DeviceModel::TOWEL_DRYER, true), HeaterModelHint::NONE);
  EXPECT_EQ(decisions::classify_heater_model_hint(DeviceModel::NONE, false), HeaterModelHint::NONE);
  // A heater with a night light is a radiator as far as the towel-dryer register goes.
  EXPECT_EQ(decisions::classify_heater_model_hint(DeviceModel::HEATER_WITH_LIGHT, true),
            HeaterModelHint::LOOKS_LIKE_TOWEL_DRYER);
  EXPECT_EQ(decisions::classify_heater_model_hint(DeviceModel::HEATER_WITH_LIGHT, false), HeaterModelHint::NONE);
}

TEST(Decisions, HeaterModelNameIsOneReadableLine) {
  const uint8_t adelis[] = {'A', 'D', 'E', 'L', 'I', 'S', ' ', '2', ' ', 'D', 'I', 'G', 'I', 'T'};
  EXPECT_EQ(decisions::format_heater_model_name(adelis, sizeof(adelis)), "ADELIS 2 DIGIT");
  const uint8_t padded[] = {'A', 'B', ' ', ' ', 0x00, 'Z'};
  EXPECT_EQ(decisions::format_heater_model_name(padded, sizeof(padded)), "AB") << "stops at NUL, trims spaces";
  const uint8_t garbled[] = {'A', 0x01, 0xC3, 'B'};
  EXPECT_EQ(decisions::format_heater_model_name(garbled, sizeof(garbled)), "A??B");
  EXPECT_EQ(decisions::format_heater_model_name(adelis, 0), "");
}

// ========================================================================================
// Result code of an EXECUTE reply
// ========================================================================================

TEST(Decisions, AnExecuteReplyWithCodeZeroIsNotReported) {
  for (const uint8_t byte : {0x04, 0x05}) {
    EXPECT_EQ(decisions::classify_execute_result_code(byte, true, 0), decisions::ExecuteResultCodeReport::NONE);
    EXPECT_EQ(decisions::classify_execute_result_code(byte, false, 0), decisions::ExecuteResultCodeReport::NONE);
  }
}

TEST(Decisions, CodeFiveAfterTheSpeedBlockSaysTheDeviceHasNoSpeedSetting) {
  EXPECT_EQ(decisions::classify_execute_result_code(0x2C, true, 0),
            decisions::ExecuteResultCodeReport::SPEED_BLOCK_UNKNOWN);
  EXPECT_EQ(decisions::classify_execute_result_code(0x2D, true, 0),
            decisions::ExecuteResultCodeReport::SPEED_BLOCK_UNKNOWN);
}

TEST(Decisions, CodeFiveAfterTheShortFrameIsNotBlamedOnTheSpeedBlock) {
  EXPECT_EQ(decisions::classify_execute_result_code(0x2C, false, 0), decisions::ExecuteResultCodeReport::OTHER_CODE);
}

TEST(Decisions, OnlyCodeNineSaysTheDeviceKeptToItsLimit) {
  // 0x4D: the reply of a VELUX window under its rain protection (issue #272); 0x4C the same code while executing.
  EXPECT_EQ(decisions::execute_reply_limit_result(0x4D), RESULT_PARAMETER_LIMITATION_ADJUSTMENT);
  EXPECT_EQ(decisions::execute_reply_limit_result(0x4C), RESULT_PARAMETER_LIMITATION_ADJUSTMENT);
  for (uint8_t state = 0; state < 8; state++) {
    for (uint8_t code = 0; code < 32; code++) {
      if (code == 9)
        continue;
      EXPECT_EQ(decisions::execute_reply_limit_result(static_cast<uint8_t>((code << 3) | state)), 0)
          << "code " << int(code) << " state " << int(state);
    }
  }
  EXPECT_EQ(decisions::execute_reply_limit_result(0x55), 0) << "code 10: adjusted a value and ran the command";
  EXPECT_EQ(decisions::execute_reply_limit_result(0x2C), 0) << "code 5: the speed block's answer, the device moves";
}

TEST(Decisions, AnotherCodeWarnsTheFirstTimeAndIsRepeatedAfterwards) {
  // 0x4C: code 9 over state 4, the same code on every move.
  const uint32_t code_nine = decisions::result_code_bit(9);
  EXPECT_EQ(decisions::classify_execute_result_code(0x4C, false, 0), decisions::ExecuteResultCodeReport::OTHER_CODE);
  EXPECT_EQ(decisions::classify_execute_result_code(0x4C, false, code_nine),
            decisions::ExecuteResultCodeReport::OTHER_CODE_REPEATED);
  EXPECT_EQ(decisions::classify_execute_result_code(0x38, false, code_nine),
            decisions::ExecuteResultCodeReport::OTHER_CODE)
      << "code 7 is not code 9";
}

// ========================================================================================
// Result code of a status read's reply
// ========================================================================================

TEST(Decisions, AStatusReadReplyWithCodeZeroIsNotReported) {
  // 0x03, 0x04, 0x05: the states of the corpus answers to the plain read; 0x00: non-executing.
  for (const uint8_t byte : {0x03, 0x04, 0x05, 0x00}) {
    EXPECT_EQ(decisions::classify_status_read_result_code(byte, 0), decisions::StatusReadResultCodeReport::NONE)
        << byte;
  }
}

TEST(Decisions, CodeFiveInAStatusReadReplyIsNotedTheFirstTimeAndRepeatedAfterwards) {
  // 0x2D, 0x2C, 0x2B: code 5 over state 5, 4 and 3, the answers to the FP1-FP7 read.
  for (const uint8_t byte : {0x2D, 0x2C, 0x2B}) {
    EXPECT_EQ(decisions::classify_status_read_result_code(byte, 0),
              decisions::StatusReadResultCodeReport::PARAMETER_UNKNOWN)
        << static_cast<int>(byte);
    EXPECT_EQ(decisions::classify_status_read_result_code(byte, decisions::result_code_bit(5)),
              decisions::StatusReadResultCodeReport::REPEATED)
        << static_cast<int>(byte);
  }
}

TEST(Decisions, AnotherCodeInAStatusReadReplyWarnsTheFirstTimeAndIsRepeatedAfterwards) {
  const uint32_t code_nine = decisions::result_code_bit(9);
  EXPECT_EQ(decisions::classify_status_read_result_code(0x4D, 0), decisions::StatusReadResultCodeReport::OTHER_CODE);
  EXPECT_EQ(decisions::classify_status_read_result_code(0x4D, code_nine),
            decisions::StatusReadResultCodeReport::REPEATED);
}

TEST(Decisions, OneReportedCodeDoesNotSilenceAnotherInAStatusReadReply) {
  EXPECT_EQ(decisions::classify_status_read_result_code(0x4D, decisions::result_code_bit(5)),
            decisions::StatusReadResultCodeReport::OTHER_CODE);
  EXPECT_EQ(decisions::classify_status_read_result_code(0x2D, decisions::result_code_bit(9)),
            decisions::StatusReadResultCodeReport::PARAMETER_UNKNOWN);
}

TEST(Decisions, CodeTenIsAnAdjustedValueNotAComplaint) {
  // 0x54: code 10 over state 4, what a VELUX skylight blind answers its own remote's open with
  // (corpus velux_klr200_exchange_execute_open_2g4); 0x55: the same code over state 5.
  for (const uint8_t byte : {0x54, 0x55, 0x50}) {
    EXPECT_EQ(decisions::classify_execute_result_code(byte, false, 0),
              decisions::ExecuteResultCodeReport::VALUE_ADJUSTED)
        << static_cast<unsigned>(byte);
    EXPECT_EQ(decisions::classify_execute_result_code(byte, true, 0),
              decisions::ExecuteResultCodeReport::VALUE_ADJUSTED)
        << "with the speed block too: " << static_cast<unsigned>(byte);
    EXPECT_EQ(decisions::classify_execute_result_code(byte, false, decisions::result_code_bit(10)),
              decisions::ExecuteResultCodeReport::VALUE_ADJUSTED)
        << "it never becomes a repeated complaint: " << static_cast<unsigned>(byte);
  }
}

TEST(Decisions, TheSpeedBlockCaseKeepsItsOwnOnceFlag) {
  EXPECT_EQ(decisions::classify_execute_result_code(0x2C, true, decisions::result_code_bit(5)),
            decisions::ExecuteResultCodeReport::SPEED_BLOCK_UNKNOWN);
}

TEST(Decisions, EachResultCodeHasItsOwnBit) {
  for (uint8_t code = 0; code < 32; code++) {
    for (uint8_t other = 0; other < 32; other++)
      EXPECT_EQ(decisions::result_code_bit(code) == decisions::result_code_bit(other), code == other);
  }
}

TEST(Decisions, EveryOtherNonZeroCodeIsReported) {
  for (const uint8_t byte : {0x48, 0x58, 0x08, 0xFC}) {
    EXPECT_EQ(decisions::classify_execute_result_code(byte, true, 0), decisions::ExecuteResultCodeReport::OTHER_CODE)
        << static_cast<unsigned>(byte);
  }
}

// === ADR 0085: a waiting state in a command acknowledgement, and the frozen-count back-off ===

TEST(DecisionsStatus, ShownExecutionStateHidesAWaitingStateOnlyInACommandAck) {
  using decisions::shown_execution_state;
  EXPECT_EQ(shown_execution_state(ExecutionState::WAITING_FOR_POWER, true), ExecutionState::EXECUTING);
  EXPECT_EQ(shown_execution_state(ExecutionState::WAITING_FOR_EXECUTING, true), ExecutionState::EXECUTING);
  EXPECT_EQ(shown_execution_state(ExecutionState::WAITING_FOR_POWER, false), ExecutionState::WAITING_FOR_POWER);
  EXPECT_EQ(shown_execution_state(ExecutionState::WAITING_FOR_EXECUTING, false), ExecutionState::WAITING_FOR_EXECUTING);
  for (ExecutionState other : {ExecutionState::NON_EXECUTING, ExecutionState::EXECUTION_ERROR,
                               ExecutionState::EXECUTING, ExecutionState::DONE, ExecutionState::UNDEFINED}) {
    EXPECT_EQ(shown_execution_state(other, true), other);
    EXPECT_EQ(shown_execution_state(other, false), other);
  }
}

TEST(DecisionsStatus, OnlyStates2And3AreWaiting) {
  using decisions::is_waiting;
  EXPECT_TRUE(is_waiting(ExecutionState::WAITING_FOR_EXECUTING));
  EXPECT_TRUE(is_waiting(ExecutionState::WAITING_FOR_POWER));
  for (ExecutionState other : {ExecutionState::NON_EXECUTING, ExecutionState::EXECUTION_ERROR,
                               ExecutionState::EXECUTING, ExecutionState::DONE, ExecutionState::UNDEFINED})
    EXPECT_FALSE(is_waiting(other));
}

TEST(DecisionsStatus, AFrozenCountBacksOffExceptWhileTheCoverWaits) {
  using decisions::backs_off_frozen_count;
  EXPECT_FALSE(backs_off_frozen_count(ExecutionState::WAITING_FOR_EXECUTING));
  EXPECT_FALSE(backs_off_frozen_count(ExecutionState::WAITING_FOR_POWER));
  EXPECT_TRUE(backs_off_frozen_count(ExecutionState::EXECUTING));
  EXPECT_TRUE(backs_off_frozen_count(ExecutionState::UNDEFINED));
}

// === Overheard sources: each one named at most once per interval ===

TEST(DecisionsHeardSourceLog, EachSourceIsNamedOncePerIntervalAndANewOneReplacesTheOldest) {
  decisions::HeardSourceLog log;
  const uint8_t ids[5][3] = {{1, 0, 0}, {2, 0, 0}, {3, 0, 0}, {4, 0, 0}, {5, 0, 0}};
  EXPECT_TRUE(log.should_log(ids[0], 1000)) << "first sight";
  EXPECT_FALSE(log.should_log(ids[0], 2000)) << "the same source again within the interval";
  EXPECT_TRUE(log.should_log(ids[1], 2000)) << "another source is named at once";
  EXPECT_FALSE(log.should_log(ids[0], 3000)) << "two alternating sources do not defeat the limit";
  EXPECT_FALSE(log.should_log(ids[0], 1000 + decisions::HeardSourceLog::INTERVAL_MS - 1));
  EXPECT_TRUE(log.should_log(ids[0], 1000 + decisions::HeardSourceLog::INTERVAL_MS)) << "after the interval";
  for (int i = 1; i < 4; i++)
    EXPECT_TRUE(log.should_log(ids[i + 1], 1000 + decisions::HeardSourceLog::INTERVAL_MS + i));
  // Five sources, four slots: the one named longest ago (ids[1], at 2000) made room for ids[4].
  EXPECT_TRUE(log.should_log(ids[1], 1000 + decisions::HeardSourceLog::INTERVAL_MS + 10));
  EXPECT_FALSE(log.should_log(ids[4], 1000 + decisions::HeardSourceLog::INTERVAL_MS + 11));
}

TEST(DecisionsHeardSourceLog, ADeviceIsNamedWhenNeverNamedAndOncePerIntervalAfterwards) {
  using decisions::names_overheard_status;
  constexpr uint32_t INTERVAL = decisions::HeardSourceLog::INTERVAL_MS;
  EXPECT_TRUE(names_overheard_status(0, 5000)) << "0 = never named";
  EXPECT_TRUE(names_overheard_status(0, 0));
  EXPECT_FALSE(names_overheard_status(5000, 5000));
  EXPECT_FALSE(names_overheard_status(5000, 5000 + INTERVAL - 1));
  EXPECT_TRUE(names_overheard_status(5000, 5000 + INTERVAL));
}

TEST(DecisionsHeardSourceLog, ADevicesIntervalSurvivesAWrapOfTheMillisecondCounter) {
  using decisions::names_overheard_status;
  constexpr uint32_t INTERVAL = decisions::HeardSourceLog::INTERVAL_MS;
  const uint32_t before_wrap = UINT32_MAX - 1000;
  EXPECT_FALSE(names_overheard_status(before_wrap, before_wrap + INTERVAL - 1)) << "across the wrap";
  EXPECT_TRUE(names_overheard_status(before_wrap, before_wrap + INTERVAL));
}

TEST(DecisionsHeardSourceLog, TheIntervalSurvivesAWrapOfTheMillisecondCounter) {
  decisions::HeardSourceLog log;
  const uint8_t id[3] = {9, 9, 9};
  const uint32_t before_wrap = 0xFFFFFF00u;
  EXPECT_TRUE(log.should_log(id, before_wrap));
  EXPECT_FALSE(log.should_log(id, before_wrap + 1000)) << "1 s later, counter wrapped to a small value";
  EXPECT_FALSE(log.should_log(id, before_wrap + decisions::HeardSourceLog::INTERVAL_MS - 1));
  EXPECT_TRUE(log.should_log(id, before_wrap + decisions::HeardSourceLog::INTERVAL_MS));
}

TEST(DecisionsHeardSourceLog, OnlyARequestFromAForeignNodeNamesAController) {
  const uint8_t own[3] = {0xC0, 0xFF, 0xEE};
  const uint8_t foreign[3] = {0x43, 0x44, 0xE3};
  const uint8_t device[3] = {0x05, 0x4E, 0x17};
  auto frame = [&](const uint8_t src[3], bool start, bool end) {
    IoFrame f{};
    init_frame(f, /*is_2w=*/true, start, end, /*low_power=*/false);
    set_src(f, src);
    set_dst(f, device);
    return f;
  };
  EXPECT_TRUE(decisions::names_foreign_controller(frame(foreign, true, false), own, false)) << "a foreign request";
  EXPECT_FALSE(decisions::names_foreign_controller(frame(foreign, false, true), own, false)) << "a reply";
  EXPECT_FALSE(decisions::names_foreign_controller(frame(foreign, true, true), own, false)) << "a single frame";
  EXPECT_FALSE(decisions::names_foreign_controller(frame(foreign, false, false), own, false)) << "a continuation";
  EXPECT_FALSE(decisions::names_foreign_controller(frame(own, true, false), own, false)) << "our own request";
  EXPECT_FALSE(decisions::names_foreign_controller(frame(foreign, true, false), own, true)) << "a registered device";
}

// ========================================================================================
// Reading poll refusal (ADR 0146)
// ========================================================================================

namespace {
IoFrame error_reply_with(std::initializer_list<uint8_t> payload) {
  IoFrame frame{};
  const std::vector<uint8_t> bytes(payload);
  set_cmd(frame, CMD_ERROR_RESP, bytes.data(), static_cast<uint8_t>(bytes.size()));
  return frame;
}
}  // namespace

TEST(Decisions, OnlyCommandUnknownEndsAReadingPoll) {
  EXPECT_TRUE(decisions::reading_refusal_ends_poll(error_reply_with({0x08})));  // FE 08
  for (const uint8_t code : {0x28, 0x38, 0x70, 0x10, 0x00})
    EXPECT_FALSE(decisions::reading_refusal_ends_poll(error_reply_with({code}))) << "code byte " << int(code);
}

TEST(Decisions, AnEmptyErrorReplyOrAnotherCommandDoesNotEndAReadingPoll) {
  EXPECT_FALSE(decisions::reading_refusal_ends_poll(error_reply_with({})));
  IoFrame other{};
  const uint8_t payload[1] = {RESULT_COMMAND_UNKNOWN};
  set_cmd(other, CMD_PRIVATE_RESP, payload, sizeof(payload));
  EXPECT_FALSE(decisions::reading_refusal_ends_poll(other));
}

// === A changed limitation reading reads the status ===

TEST(Decisions, AChangeBetweenTwoKnownValuesOfALimitationReadsTheStatusInBothDirections) {
  EXPECT_TRUE(decisions::reading_change_reads_status(true, 0.0F, 1.0F)) << "rain on: the window closes";
  EXPECT_TRUE(decisions::reading_change_reads_status(true, 1.0F, 0.0F)) << "rain off or an override";
}

TEST(Decisions, TheFirstValueAfterBootAndADropToUnknownReadNoStatus) {
  EXPECT_FALSE(decisions::reading_change_reads_status(true, std::nullopt, 1.0F));
  EXPECT_FALSE(decisions::reading_change_reads_status(true, 1.0F, std::nullopt));
  EXPECT_FALSE(decisions::reading_change_reads_status(true, std::nullopt, std::nullopt));
}

TEST(Decisions, AnUnchangedLimitationReadsNoStatus) {
  EXPECT_FALSE(decisions::reading_change_reads_status(true, 1.0F, 1.0F));
}

TEST(Decisions, AChangedLimitReadsTheStatusOnlyBetweenTwoKnownLimits) {
  EXPECT_TRUE(decisions::limit_change_reads_status(uint16_t{0x0000}, uint16_t{0xC800})) << "an override ended in rain";
  EXPECT_TRUE(decisions::limit_change_reads_status(uint16_t{0xC800}, uint16_t{0x6400})) << "a remote's override began";
  EXPECT_FALSE(decisions::limit_change_reads_status(uint16_t{0xC800}, uint16_t{0xC800}));
  EXPECT_FALSE(decisions::limit_change_reads_status(std::nullopt, uint16_t{0xC800})) << "the first limit after boot";
  EXPECT_FALSE(decisions::limit_change_reads_status(uint16_t{0xC800}, std::nullopt));
}

TEST(Decisions, AChangeOfAReadingThatCannotMoveTheDeviceReadsNoStatus) {
  EXPECT_FALSE(decisions::reading_change_reads_status(false, 20.0F, 30.0F));
}

// ========================================================================================
// Remaining time and settle delay of a status reply
// ========================================================================================

namespace {
IoFrame status_reply_with(std::initializer_list<uint8_t> payload) {
  IoFrame frame{};
  const std::vector<uint8_t> bytes(payload);
  set_cmd(frame, CMD_PRIVATE_RESP, bytes.data(), static_cast<uint8_t>(bytes.size()));
  return frame;
}
}  // namespace

TEST(Decisions, ARemainingTimeIsReadBigEndianFromBytesSixAndSevenOfATrustedStatusPollReply) {
  const IoFrame reply = status_reply_with({0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 0x2C});
  EXPECT_EQ(decisions::decode_remaining_time_s(reply, /*trust_position=*/true), std::optional<uint16_t>(300));
}

TEST(Decisions, AReplyThatIsNotATrustedStatusPollReplyCarriesNoRemainingTime) {
  // The reply to a command lays its bytes out differently: these two hold something else there.
  const IoFrame reply = status_reply_with({0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x06, 0x00});
  EXPECT_FALSE(decisions::decode_remaining_time_s(reply, /*trust_position=*/false).has_value());
}

TEST(Decisions, AReplyTooShortForARemainingTimeCarriesNone) {
  const IoFrame reply = status_reply_with({0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01});
  EXPECT_FALSE(decisions::decode_remaining_time_s(reply, /*trust_position=*/true).has_value());
}

TEST(Decisions, AnAllOnesRemainingTimeMeansTheDeviceProvidesNone) {
  const IoFrame reply = status_reply_with({0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xFF, 0xFF});
  EXPECT_FALSE(decisions::decode_remaining_time_s(reply, /*trust_position=*/true).has_value());
}

TEST(Decisions, AZeroRemainingTimeIsAValueNotAnAbsence) {
  const IoFrame reply = status_reply_with({0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00});
  EXPECT_EQ(decisions::decode_remaining_time_s(reply, /*trust_position=*/true), std::optional<uint16_t>(0));
}

TEST(Decisions, AStoppedDeviceHasNoNextPollDelay) {
  IoDevice dev{};
  dev.is_stopped = true;
  StatusPollPolicy policy;
  EXPECT_EQ(
      decisions::compute_private_response_delay_ms(dev, std::optional<uint16_t>(5), policy.get_interval("aabbcc")), 0U);
  EXPECT_EQ(decisions::compute_status_update_delay_ms(dev, policy.get_interval("aabbcc")), 0U);
}

TEST(Decisions, AMovingDeviceIsPolledAtTheDefaultDelayWhenItConfiguresNoIntervalAndSendsNoRemainingTime) {
  IoDevice dev{};
  dev.is_stopped = false;
  StatusPollPolicy policy;
  EXPECT_EQ(decisions::compute_private_response_delay_ms(dev, std::nullopt, policy.get_interval("aabbcc")),
            DEFAULT_SETTLE_POLL_DELAY_MS);
  EXPECT_EQ(decisions::compute_status_update_delay_ms(dev, policy.get_interval("aabbcc")),
            DEFAULT_SETTLE_POLL_DELAY_MS);
}

TEST(Decisions, ARemainingTimeShortensTheDelayByASecondOfMarginAndNeverLengthensIt) {
  IoDevice dev{};
  dev.is_stopped = false;
  StatusPollPolicy policy;
  policy.set_interval("aabbcc", 10000);
  // 2 s left plus the 1 s margin: shorter than the 10 s interval.
  EXPECT_EQ(
      decisions::compute_private_response_delay_ms(dev, std::optional<uint16_t>(2), policy.get_interval("aabbcc")),
      3000U);
  // 60 s left: the configured interval stays.
  EXPECT_EQ(
      decisions::compute_private_response_delay_ms(dev, std::optional<uint16_t>(60), policy.get_interval("aabbcc")),
      10000U);
  // A device-originated update carries no remaining time: the interval.
  EXPECT_EQ(decisions::compute_status_update_delay_ms(dev, policy.get_interval("aabbcc")), 10000U);
}
