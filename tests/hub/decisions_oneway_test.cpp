#include "decisions_oneway.h"

#include "test_helpers.h"

using namespace esphome::home_io_control;
using namespace test;

// ============================================================================
// One-way rules: burst de-duplication, background-poll deferral and burst start.
// ============================================================================
// Pure helpers in decisions_oneway.h, tested without radio or timing.

// ============================================================================
// 1W burst suppression — is_duplicate_1w_frame()
// ============================================================================
// The key includes the decoded intent, not just the command byte: a move and a
// stop are both CMD_EXECUTE and differ only in main0.

namespace {

decisions::OneWayDedupState dedup_state(const char *src, uint8_t cmd, bool has_intent, uint8_t main0,
                                        uint32_t timestamp, const uint8_t dst[NODE_ID_SIZE] = BROADCAST_DISCOVER_ALT) {
  decisions::OneWayDedupState state{src, cmd, has_intent, main0, 0x00, timestamp};
  memcpy(state.dst, dst, NODE_ID_SIZE);
  return state;
}

decisions::OneWayDedupState sequenced_state(const char *src, uint8_t main0, uint16_t sequence, uint32_t timestamp,
                                            const uint8_t dst[NODE_ID_SIZE] = BROADCAST_DISCOVER_ALT) {
  decisions::OneWayDedupState state = dedup_state(src, CMD_EXECUTE, true, main0, timestamp, dst);
  state.has_sequence = true;
  state.sequence = sequence;
  return state;
}

constexpr uint8_t ROLLER_SHUTTER_CLASS[NODE_ID_SIZE] = {0x00, 0x00, 0xBF};
constexpr uint8_t AWNING_CLASS[NODE_ID_SIZE] = {0x00, 0x00, 0xFF};
constexpr uint8_t VENETIAN_BLIND_CLASS[NODE_ID_SIZE] = {0x00, 0x00, 0x7F};

constexpr uint32_t DEDUP_WINDOW_MS = 2000;

}  // namespace

TEST(Decisions, OneWayDedupSameSequenceInsideWindowIsARepeat) {
  const auto last = sequenced_state("AABBCC", 0xC8, 0x1F44, 1000);
  EXPECT_TRUE(decisions::is_duplicate_1w_frame(last, sequenced_state("AABBCC", 0xC8, 0x1F44, 1040), DEDUP_WINDOW_MS));
}

TEST(Decisions, OneWayDedupNewSequenceIsANewPressInsideTheWindow) {
  const auto last = sequenced_state("AABBCC", 0xC8, 0x1F44, 1000);
  EXPECT_FALSE(decisions::is_duplicate_1w_frame(last, sequenced_state("AABBCC", 0xC8, 0x1F47, 1200), DEDUP_WINDOW_MS))
      << "same sender, command and intent 200 ms apart, but a new rolling sequence";
}

TEST(Decisions, OneWayDedupSameSequenceAfterTheWindowIsNew) {
  const auto last = sequenced_state("AABBCC", 0xC8, 0x1F44, 1000);
  EXPECT_FALSE(decisions::is_duplicate_1w_frame(last, sequenced_state("AABBCC", 0xC8, 0x1F44, 3000), DEDUP_WINDOW_MS));
}

TEST(Decisions, OneWayDedupSequenceRuleSurvivesTheMillisWrap) {
  const uint32_t before_wrap = UINT32_MAX - 10;
  const auto last = sequenced_state("AABBCC", 0xC8, 0x1F44, before_wrap);
  EXPECT_TRUE(decisions::is_duplicate_1w_frame(last, sequenced_state("AABBCC", 0xC8, 0x1F44, before_wrap + 50),
                                               DEDUP_WINDOW_MS));
}

TEST(Decisions, OneWayDedupOneSidedSequenceFallsBackToTheKey) {
  const auto last = sequenced_state("AABBCC", 0xC8, 0x1F44, 1000);
  const auto incoming = dedup_state("AABBCC", CMD_EXECUTE, true, 0xC8, 1100);
  EXPECT_TRUE(decisions::is_duplicate_1w_frame(last, incoming, DEDUP_WINDOW_MS));
}

TEST(Decisions, OneWayDedupOneTriggerSweptAcrossClassesIsOnePress) {
  // A sensor sends one trigger to several device classes, each class frame with its own sequence
  // (corpus: node 540B83, 0x6050 to 00043F and 0x6052 to 00047F in one burst).
  constexpr uint8_t HORIZONTAL_AWNING_CLASS[NODE_ID_SIZE] = {0x00, 0x04, 0x3F};
  constexpr uint8_t SECOND_CLASS[NODE_ID_SIZE] = {0x00, 0x04, 0x7F};
  const auto last = sequenced_state("540B83", 0xD1, 0x6050, 1000, HORIZONTAL_AWNING_CLASS);
  EXPECT_TRUE(decisions::is_duplicate_1w_frame(last, sequenced_state("540B83", 0xD1, 0x6052, 1100, SECOND_CLASS),
                                               DEDUP_WINDOW_MS))
      << "a new sequence to another class with the same intent is the same trigger";
  EXPECT_FALSE(decisions::is_duplicate_1w_frame(last, sequenced_state("540B83", 0xD2, 0x6052, 1100, SECOND_CLASS),
                                                DEDUP_WINDOW_MS))
      << "a different intent stays a new press";
}

TEST(Decisions, OneWayDedupFirstFrameIsNeverADuplicate) {
  const decisions::OneWayDedupState nothing_seen_yet{};
  const auto incoming = dedup_state("AABBCC", CMD_EXECUTE, true, 0xC8, 1000);

  EXPECT_FALSE(decisions::is_duplicate_1w_frame(nothing_seen_yet, incoming, DEDUP_WINDOW_MS))
      << "with no previous frame recorded the src IDs differ, so nothing can be suppressed";
}

TEST(Decisions, OneWayDedupSuppressesIdenticalRepeatInsideWindow) {
  const auto last = dedup_state("AABBCC", CMD_EXECUTE, true, 0xC8, 1000);
  const auto repeat = dedup_state("AABBCC", CMD_EXECUTE, true, 0xC8, 1040);

  EXPECT_TRUE(decisions::is_duplicate_1w_frame(last, repeat, DEDUP_WINDOW_MS))
      << "the 4x reliability burst must collapse into one logical press";
}

TEST(Decisions, OneWayDedupAllowsIdenticalRepeatAfterWindow) {
  const auto last = dedup_state("AABBCC", CMD_EXECUTE, true, 0xC8, 1000);
  const auto later = dedup_state("AABBCC", CMD_EXECUTE, true, 0xC8, 1000 + DEDUP_WINDOW_MS);

  EXPECT_FALSE(decisions::is_duplicate_1w_frame(last, later, DEDUP_WINDOW_MS))
      << "a genuine second press after the window is a new logical press";
}

TEST(Decisions, OneWayDedupDoesNotSuppressStopAfterMove) {
  // Both frames are CMD_EXECUTE; only main0 differs. Keying on the command byte alone would
  // discard the stop, losing the sender event, the optimistic clear, and the immediate poll.
  const auto move = dedup_state("AABBCC", CMD_EXECUTE, true, 0xC8, 1000);
  const auto stop = dedup_state("AABBCC", CMD_EXECUTE, true, POS_STOP, 1500);

  EXPECT_FALSE(decisions::is_duplicate_1w_frame(move, stop, DEDUP_WINDOW_MS))
      << "a stop pressed shortly after a move carries a different intent and must be processed";
}

TEST(Decisions, OneWayDedupDoesNotSuppressDifferentRemote) {
  const auto last = dedup_state("AABBCC", CMD_EXECUTE, true, 0xC8, 1000);
  const auto other_remote = dedup_state("DDEEFF", CMD_EXECUTE, true, 0xC8, 1040);

  EXPECT_FALSE(decisions::is_duplicate_1w_frame(last, other_remote, DEDUP_WINDOW_MS))
      << "two remotes pressed at once are two presses";
}

TEST(Decisions, OneWayDedupIgnoresIntentBytesWhenNoIntentWasDecoded) {
  // Commands without a decodable intent (e.g. write-private) carry stale main0/main1; the key
  // must fall back to src+cmd for them rather than comparing meaningless bytes.
  const auto last = dedup_state("AABBCC", CMD_WRITE_PRIVATE, false, 0x11, 1000);
  const auto repeat = dedup_state("AABBCC", CMD_WRITE_PRIVATE, false, 0x99, 1040);

  EXPECT_TRUE(decisions::is_duplicate_1w_frame(last, repeat, DEDUP_WINDOW_MS))
      << "intent-less commands dedup on src+cmd+dst, never on the meaningless intent bytes";
}

TEST(Decisions, OneWayDedupKeepsEachClassOfAnIntentLessSweep) {
  // A VELUX KLI GEAR press sends 0x2E to roller_shutter (00 00 BF) then awning (00 00 FF) ~600 ms
  // apart (issue #74). Each class it names is one a new controller must enroll on, so each is logged.
  const auto first_class = dedup_state("5A9E00", CMD_DISCOVER_ALT_REQ, false, 0x00, 1000, ROLLER_SHUTTER_CLASS);
  const auto second_class = dedup_state("5A9E00", CMD_DISCOVER_ALT_REQ, false, 0x00, 1600, AWNING_CLASS);

  EXPECT_FALSE(decisions::is_duplicate_1w_frame(first_class, second_class, DEDUP_WINDOW_MS))
      << "an intent-less frame to a different destination is not a repeat";
}

TEST(Decisions, OneWayDedupIgnoresDestinationForAnIntentBearingPress) {
  // Sender events and optimistic state hang off intent-bearing frames: one press must stay one
  // press even if a remote sends the same intent to more than one address.
  const auto to_all = dedup_state("AABBCC", CMD_EXECUTE, true, 0xC8, 1000, BROADCAST_DISCOVER_ALT);
  const auto to_class = dedup_state("AABBCC", CMD_EXECUTE, true, 0xC8, 1040, VENETIAN_BLIND_CLASS);

  EXPECT_TRUE(decisions::is_duplicate_1w_frame(to_all, to_class, DEDUP_WINDOW_MS))
      << "the destination must not split one intent-bearing press into two";
}

TEST(Decisions, OneWayDedupSurvivesMillisWrap) {
  const auto last = dedup_state("AABBCC", CMD_EXECUTE, true, 0xC8, 0xFFFFFF00);
  const auto after_wrap = dedup_state("AABBCC", CMD_EXECUTE, true, 0xC8, 0x00000040);

  EXPECT_TRUE(decisions::is_duplicate_1w_frame(last, after_wrap, DEDUP_WINDOW_MS))
      << "unsigned subtraction must keep the window correct across the millis() wrap";
}

// ============================================================================
// Background-poll deferral — defer_background_poll_for_1w_activity()
// ============================================================================

TEST(Decisions, DeferHoldsBackgroundPollDuringRemoteActivity) {
  EXPECT_TRUE(decisions::defer_background_poll_for_1w_activity(/*next_op_is_background=*/true,
                                                               /*first_1w_activity_ms=*/1000,
                                                               /*last_1w_activity_ms=*/1000,
                                                               /*now=*/1100, /*quiet_ms=*/700,
                                                               /*max_defer_ms=*/5000))
      << "a poll must not seize the radio while the remote that triggered it is still transmitting";
}

TEST(Decisions, DeferReleasesBackgroundPollAfterQuietPeriod) {
  EXPECT_FALSE(decisions::defer_background_poll_for_1w_activity(true, 1000, 1000, 1700, 700, 5000))
      << "the hold must expire exactly at the quiet period, not linger";
}

TEST(Decisions, DeferNeverHoldsBackControlOperations) {
  EXPECT_FALSE(decisions::defer_background_poll_for_1w_activity(/*next_op_is_background=*/false,
                                                                /*first_1w_activity_ms=*/1000,
                                                                /*last_1w_activity_ms=*/1000,
                                                                /*now=*/1100, /*quiet_ms=*/700,
                                                                /*max_defer_ms=*/5000))
      << "a user command must not wait on a remote the user may not even own";
}

TEST(Decisions, DeferIsInactiveBeforeAnyRemoteIsHeard) {
  EXPECT_FALSE(decisions::defer_background_poll_for_1w_activity(true, /*first_1w_activity_ms=*/0,
                                                                /*last_1w_activity_ms=*/0,
                                                                /*now=*/500, /*quiet_ms=*/700,
                                                                /*max_defer_ms=*/5000))
      << "0 means no 1W frame has ever been seen, not 'heard one at boot'";
}

TEST(Decisions, DeferHoldsThroughRepeatedReArmingUnderTheCap) {
  // Burst started at 0; a frame every 500ms keeps re-arming the quiet-period hold, but the cap
  // (5000ms from burst start) has not been reached yet.
  EXPECT_TRUE(decisions::defer_background_poll_for_1w_activity(true, /*first_1w_activity_ms=*/0,
                                                               /*last_1w_activity_ms=*/4500,
                                                               /*now=*/4600, /*quiet_ms=*/700,
                                                               /*max_defer_ms=*/5000))
      << "sustained sub-quiet_ms traffic must keep deferring right up to the cap";
}

TEST(Decisions, DeferReleasesAtTheCapEvenMidBurst) {
  // Same sustained traffic, but now() has reached the cap measured from first_1w_activity_ms —
  // the poll must be let through even though the most recent frame is still within quiet_ms.
  EXPECT_FALSE(decisions::defer_background_poll_for_1w_activity(true, /*first_1w_activity_ms=*/0,
                                                                /*last_1w_activity_ms=*/4900,
                                                                /*now=*/5000, /*quiet_ms=*/700,
                                                                /*max_defer_ms=*/5000))
      << "sustained 1W traffic must not starve a background poll past max_defer_ms";
}

// ============================================================================
// Burst start-of-window detection — oneway_burst_started_fresh()
// ============================================================================

TEST(Decisions, BurstStartsFreshWhenNoneSeenYet) {
  EXPECT_TRUE(decisions::oneway_burst_started_fresh(/*last_1w_activity_ms=*/0, /*now=*/500, /*quiet_ms=*/700));
}

TEST(Decisions, BurstStartsFreshAfterQuietGap) {
  EXPECT_TRUE(decisions::oneway_burst_started_fresh(/*last_1w_activity_ms=*/1000, /*now=*/1700, /*quiet_ms=*/700))
      << "a gap reaching quiet_ms means the previous burst already ended";
}

TEST(Decisions, BurstContinuesWithinQuietGap) {
  EXPECT_FALSE(decisions::oneway_burst_started_fresh(/*last_1w_activity_ms=*/1000, /*now=*/1699, /*quiet_ms=*/700))
      << "a frame arriving just inside quiet_ms extends the current burst rather than starting a new one";
}

// ============================================================================
// Frames heard during an exchange — keep_overheard_frame_for_oneway_handling()
// ============================================================================

TEST(Decisions, OverheardOneWayFrameIsKeptForTheRemoteHandling) {
  IoFrame f{};
  init_frame(f, /*is_2w=*/false, /*start=*/true, /*end=*/true, /*low_power=*/false);
  EXPECT_TRUE(decisions::keep_overheard_frame_for_oneway_handling(f));
}

TEST(Decisions, OverheardTwoWayFrameIsNotKept) {
  IoFrame f{};
  init_frame(f, /*is_2w=*/true, /*start=*/true, /*end=*/true, /*low_power=*/false);
  EXPECT_FALSE(decisions::keep_overheard_frame_for_oneway_handling(f));
}

// ============================================================================
// The hub's own one-way command — follows_own_oneway_command() (ADR 0116)
// ============================================================================

TEST(DecisionsOneWay, OwnCommandIsFollowedOnlyWhenItReachedTheRadioAndCarriesACommand) {
  EXPECT_TRUE(decisions::follows_own_oneway_command(/*transmitted=*/true, /*has_intent=*/true));
  EXPECT_FALSE(decisions::follows_own_oneway_command(false, true))
      << "a burst that never left the radio changes nothing";
  EXPECT_FALSE(decisions::follows_own_oneway_command(true, false)) << "an enrollment frame carries no command";
  EXPECT_FALSE(decisions::follows_own_oneway_command(false, false));
}

// ============================================================================
// The state an assumed-state cover of a one-way controller shows (ADR 0117)
// ============================================================================

namespace {

/// A decoded frame as a receiver reads it: main byte @p main0 (wire value), with a command.
OneWayFrameInfo frame_with_main(uint8_t main0, bool has_intent = true) {
  OneWayFrameInfo info{};
  info.has_intent = has_intent;
  info.main0 = main0;
  return info;
}

}  // namespace

TEST(DecisionsOneWay, TheHubsOwnFiftyPercentIsAPositionAndAHeardOneIsNot) {
  // 0x64 is 50 % doubled and also the byte some remotes send for a force-open button. A heard frame cannot say
  // which; the hub's own position frame can, and its report says so.
  OneWayFrameInfo heard = frame_with_main(POS_FORCE_OPEN);
  EXPECT_FALSE(oneway_frame_target(heard).has_value());
  EXPECT_FALSE(decisions::oneway_cover_intent_from_frame(heard, false, /*reads_tilt=*/false).has_value());
  EXPECT_FALSE(decisions::oneway_cover_travel_intent_from_frame(heard, false).has_value());

  OneWayFrameInfo own = frame_with_main(POS_FORCE_OPEN);
  own.main_is_position = true;
  const std::optional<float> target = oneway_frame_target(own);
  ASSERT_TRUE(target.has_value());
  EXPECT_FLOAT_EQ(*target, 50.0F);
  const auto travel = decisions::oneway_cover_travel_intent_from_frame(own, false);
  ASSERT_TRUE(travel.has_value());
  EXPECT_FLOAT_EQ(travel->level, 0.5F);
  const auto mirrored = decisions::oneway_cover_travel_intent_from_frame(own, true);
  ASSERT_TRUE(mirrored.has_value());
  EXPECT_FLOAT_EQ(mirrored->level, 0.5F) << "50 % is its own mirror";
  EXPECT_EQ(decisions::oneway_cover_intent_from_frame(own, false, /*reads_tilt=*/false),
            decisions::OneWayCoverIntent::OPEN)
      << "a cover without travel times snaps a position to an end; exactly the middle counts as open";
}

TEST(DecisionsOneWay, TheMarkOfAPositionChangesNoOtherReading) {
  for (const uint8_t main0 : {uint8_t{0x00}, uint8_t{0x28}, uint8_t{0x96}, uint8_t{0xC8}}) {
    OneWayFrameInfo plain = frame_with_main(main0);
    OneWayFrameInfo marked = frame_with_main(main0);
    marked.main_is_position = true;
    EXPECT_EQ(oneway_frame_target(plain), oneway_frame_target(marked)) << "main byte 0x" << std::hex << int(main0);
  }
  OneWayFrameInfo above = frame_with_main(POS_FAVORITE);
  above.main_is_position = true;
  EXPECT_FALSE(oneway_frame_target(above).has_value()) << "a byte above the position range is never a position";
}

TEST(DecisionsOneWay, EveryIntentShowsItsOwnEndStateWhateverCameBefore) {
  EXPECT_EQ(decisions::oneway_cover_state_after(decisions::OneWayCoverIntent::OPEN), decisions::OneWayCoverState::OPEN);
  EXPECT_EQ(decisions::oneway_cover_state_after(decisions::OneWayCoverIntent::CLOSE),
            decisions::OneWayCoverState::CLOSED);
  EXPECT_EQ(decisions::oneway_cover_state_after(decisions::OneWayCoverIntent::STOP),
            decisions::OneWayCoverState::STOPPED)
      << "a stop leaves the position unknown, it is neither end";
}

TEST(DecisionsOneWay, ACoverReadsOpenCloseAndStopFromTheWireValues) {
  EXPECT_EQ(decisions::oneway_cover_intent_from_frame(frame_with_main(0x00), false, /*reads_tilt=*/false),
            decisions::OneWayCoverIntent::OPEN);
  EXPECT_EQ(decisions::oneway_cover_intent_from_frame(frame_with_main(0xC8), false, /*reads_tilt=*/false),
            decisions::OneWayCoverIntent::CLOSE);
  EXPECT_EQ(decisions::oneway_cover_intent_from_frame(frame_with_main(POS_STOP), false, /*reads_tilt=*/false),
            decisions::OneWayCoverIntent::STOP);
}

TEST(DecisionsOneWay, ACoverTreatsAPositionAsItsNearerEnd) {
  // Wire value = percent * 2: 0x28 = 20 %, 0x8C = 70 %.
  EXPECT_EQ(decisions::oneway_cover_intent_from_frame(frame_with_main(0x28), false, /*reads_tilt=*/false),
            decisions::OneWayCoverIntent::OPEN);
  EXPECT_EQ(decisions::oneway_cover_intent_from_frame(frame_with_main(0x8C), false, /*reads_tilt=*/false),
            decisions::OneWayCoverIntent::CLOSE);
}

TEST(DecisionsOneWay, AnInvertedIdentitysWireValuesAreMirroredButItsStopIsNot) {
  EXPECT_EQ(decisions::oneway_cover_intent_from_frame(frame_with_main(0x00), true, /*reads_tilt=*/false),
            decisions::OneWayCoverIntent::CLOSE)
      << "wire 0 is closed on an inverted kind";
  EXPECT_EQ(decisions::oneway_cover_intent_from_frame(frame_with_main(0xC8), true, /*reads_tilt=*/false),
            decisions::OneWayCoverIntent::OPEN);
  EXPECT_EQ(decisions::oneway_cover_intent_from_frame(frame_with_main(0x28), true, /*reads_tilt=*/false),
            decisions::OneWayCoverIntent::CLOSE)
      << "20 % on the wire is 80 % for the user";
  EXPECT_EQ(decisions::oneway_cover_intent_from_frame(frame_with_main(POS_STOP), true, /*reads_tilt=*/false),
            decisions::OneWayCoverIntent::STOP);
}

TEST(DecisionsOneWay, AFrameThatSaysNothingACoverCanShowChangesNothing) {
  for (const uint8_t named : {POS_FAVORITE, POS_UNKNOWN, POS_SECURED_TARGET, POS_DEFAULT, POS_FORCE_OPEN}) {
    EXPECT_FALSE(
        decisions::oneway_cover_intent_from_frame(frame_with_main(named), false, /*reads_tilt=*/false).has_value())
        << "named or unresolved main byte 0x" << std::hex << int(named);
  }
  EXPECT_FALSE(decisions::oneway_cover_intent_from_frame(frame_with_main(0x00, /*has_intent=*/false), false,
                                                         /*reads_tilt=*/false)
                   .has_value())
      << "a frame without a command, whatever its main byte holds";
}

// === Setting an identity's next sequence ===

TEST(DecisionsOneWay, ASequenceAboveTheCurrentOneIsAcceptedWithoutAllowLower) {
  const auto decision = decisions::decide_sequence_set(100, 101, false, 0);
  EXPECT_TRUE(decision.accepted);
  EXPECT_EQ(decision.commands_before_wrap, 65536u - 101u);
}

TEST(DecisionsOneWay, ASequenceEqualToOrBelowTheCurrentOneIsRefusedWithoutAllowLower) {
  EXPECT_FALSE(decisions::decide_sequence_set(100, 100, false, 0).accepted) << "a replay of the number in step";
  EXPECT_FALSE(decisions::decide_sequence_set(100, 99, false, 0).accepted);
  EXPECT_FALSE(decisions::decide_sequence_set(65535, 0, false, 0).accepted) << "going across the wrap is lower, too";
}

TEST(DecisionsOneWay, AllowLowerAcceptsEqualAndLowerValues) {
  EXPECT_TRUE(decisions::decide_sequence_set(100, 100, true, 0).accepted);
  EXPECT_TRUE(decisions::decide_sequence_set(100, 0, true, 0).accepted);
}

TEST(DecisionsOneWay, TheCommandsLeftBeforeTheWrapCountUpToAndIncluding65535) {
  EXPECT_EQ(decisions::decide_sequence_set(0, 65535, false, 0).commands_before_wrap, 1u);
  EXPECT_EQ(decisions::decide_sequence_set(5, 0, true, 0).commands_before_wrap, 65536u);
  EXPECT_EQ(decisions::decide_sequence_set(0, 1237, false, 0).commands_before_wrap, 64299u);
}

TEST(DecisionsOneWay, ASetValueBelowInitialSequenceIsNotKeptAtBoot) {
  EXPECT_TRUE(decisions::decide_sequence_set(500, 4000, false, 0).kept_at_boot);
  EXPECT_TRUE(decisions::decide_sequence_set(500, 500, true, 500).kept_at_boot) << "equal is kept";
  EXPECT_FALSE(decisions::decide_sequence_set(500, 10, true, 500).kept_at_boot)
      << "the next boot jumps forward to initial_sequence";
  EXPECT_TRUE(decisions::decide_sequence_set(40000, 10, true, 40000).kept_at_boot)
      << "half the range or more below initial_sequence, the stored value stands";
}

// ============================================================================
// Travel estimate (ADR 0127): a pure function of (estimate, intent, time)
// ============================================================================

namespace {

using decisions::TravelDirection;
using decisions::TravelEstimate;
using decisions::TravelIntent;
using decisions::TravelRates;

constexpr TravelRates RATES{20000, 10000};  // 20 s to rise from 0 to 1, 10 s to fall: unequal on purpose
constexpr uint32_t T0 = 1000;

/// An idle estimate at @p level.
TravelEstimate idle_at(float level) { return {level, level, T0}; }

}  // namespace

TEST(DecisionsTravel, ARunToTheTopRisesAtTheRiseRateAndEndsIdleAtTheEnd) {
  const TravelEstimate run = decisions::travel_after(idle_at(0.0F), RATES, TravelIntent::go_to(1.0F), T0);

  EXPECT_FLOAT_EQ(decisions::travel_level_at(run, RATES, T0 + 10000), 0.5F);
  EXPECT_EQ(decisions::travel_direction_at(run, RATES, T0 + 10000), TravelDirection::UP);
  EXPECT_FLOAT_EQ(decisions::travel_level_at(run, RATES, T0 + 20000), 1.0F);
  EXPECT_EQ(decisions::travel_direction_at(run, RATES, T0 + 20000), TravelDirection::IDLE);
  EXPECT_FLOAT_EQ(decisions::travel_level_at(run, RATES, T0 + 60000), 1.0F) << "never beyond the end stop";
}

TEST(DecisionsTravel, ARunToTheBottomFallsAtTheFallRate) {
  const TravelEstimate run = decisions::travel_after(idle_at(1.0F), RATES, TravelIntent::go_to(0.0F), T0);

  EXPECT_FLOAT_EQ(decisions::travel_level_at(run, RATES, T0 + 5000), 0.5F);
  EXPECT_EQ(decisions::travel_direction_at(run, RATES, T0 + 5000), TravelDirection::DOWN);
  EXPECT_EQ(decisions::travel_direction_at(run, RATES, T0 + 10000), TravelDirection::IDLE);
}

TEST(DecisionsTravel, AStopFreezesTheEstimateWhereItIs) {
  const TravelEstimate run = decisions::travel_after(idle_at(0.0F), RATES, TravelIntent::go_to(1.0F), T0);

  const TravelEstimate stopped = decisions::travel_after(run, RATES, TravelIntent::stop(), T0 + 5000);

  EXPECT_FLOAT_EQ(decisions::travel_level_at(stopped, RATES, T0 + 5000), 0.25F);
  EXPECT_FLOAT_EQ(decisions::travel_level_at(stopped, RATES, T0 + 50000), 0.25F) << "it stays there";
  EXPECT_EQ(decisions::travel_direction_at(stopped, RATES, T0 + 50000), TravelDirection::IDLE);
}

TEST(DecisionsTravel, AReversalMidWayTurnsAroundFromTheLevelReached) {
  const TravelEstimate up = decisions::travel_after(idle_at(0.0F), RATES, TravelIntent::go_to(1.0F), T0);

  const TravelEstimate down = decisions::travel_after(up, RATES, TravelIntent::go_to(0.0F), T0 + 10000);  // at 0.5

  EXPECT_EQ(decisions::travel_direction_at(down, RATES, T0 + 10000), TravelDirection::DOWN);
  EXPECT_FLOAT_EQ(decisions::travel_level_at(down, RATES, T0 + 12000), 0.3F) << "falls at the fall rate, not the rise";
}

TEST(DecisionsTravel, GoToAPercentageTravelsThereAndStopsThere) {
  const TravelEstimate run = decisions::travel_after(idle_at(1.0F), RATES, TravelIntent::go_to(0.4F), T0);

  EXPECT_EQ(decisions::travel_direction_at(run, RATES, T0 + 3000), TravelDirection::DOWN);
  EXPECT_FLOAT_EQ(decisions::travel_level_at(run, RATES, T0 + 3000), 0.7F);
  EXPECT_FLOAT_EQ(decisions::travel_level_at(run, RATES, T0 + 6000), 0.4F);
  EXPECT_EQ(decisions::travel_direction_at(run, RATES, T0 + 6000), TravelDirection::IDLE);
  EXPECT_FLOAT_EQ(decisions::travel_level_at(run, RATES, T0 + 30000), 0.4F) << "it does not run on to the end";
}

TEST(DecisionsTravel, AFullRunEndsAtTheEndStopWhateverTheEstimateWasBefore) {
  // The estimate thought the cover was at 0.8, but a missed press left it at the bottom. A full close run still
  // ends at the bottom, and the estimate then agrees with the cover again.
  const TravelEstimate run = decisions::travel_after(idle_at(0.8F), RATES, TravelIntent::go_to(0.0F), T0);

  const TravelEstimate arrived = decisions::travel_settled(run, RATES, T0 + 10000);

  EXPECT_FLOAT_EQ(arrived.level, 0.0F);
  EXPECT_FLOAT_EQ(arrived.target, 0.0F);
  EXPECT_EQ(decisions::travel_direction_at(arrived, RATES, T0 + 10000), TravelDirection::IDLE);
}

TEST(DecisionsTravel, AGoToTheLevelItAlreadyHasStaysIdle) {
  const TravelEstimate same = decisions::travel_after(idle_at(0.5F), RATES, TravelIntent::go_to(0.5F), T0);

  EXPECT_EQ(decisions::travel_direction_at(same, RATES, T0 + 1000), TravelDirection::IDLE);
  EXPECT_FLOAT_EQ(decisions::travel_level_at(same, RATES, T0 + 1000), 0.5F);
}

TEST(DecisionsTravel, ALevelOutsideTheScaleIsClampedToTheEnds) {
  EXPECT_FLOAT_EQ(TravelIntent::go_to(1.7F).level, 1.0F);
  EXPECT_FLOAT_EQ(TravelIntent::go_to(-0.2F).level, 0.0F);
}

TEST(DecisionsTravel, ARunAcrossTheMillisWrapKeepsItsElapsedTime) {
  constexpr uint32_t START = 0xFFFFF000U;  // 4096 ms before the wrap
  const TravelEstimate run = decisions::travel_after(idle_at(0.0F), RATES, TravelIntent::go_to(1.0F), START);

  EXPECT_FLOAT_EQ(decisions::travel_level_at(run, RATES, START + 10000U), 0.5F) << "10 s, 5.9 s of them after the wrap";
  EXPECT_EQ(decisions::travel_direction_at(run, RATES, START + 20000U), TravelDirection::IDLE);
}

TEST(DecisionsTravel, ASettledEndStaysPutHoweverLongTheCoverThenIdles) {
  const TravelEstimate run = decisions::travel_after(idle_at(0.0F), RATES, TravelIntent::go_to(1.0F), T0);
  const TravelEstimate arrived = decisions::travel_settled(run, RATES, T0 + 20000);

  EXPECT_FLOAT_EQ(decisions::travel_level_at(arrived, RATES, T0 + 20000 + 0x80000000U), 1.0F);
}

TEST(DecisionsTravel, AZeroDurationIsAnInstantRunNotADivisionByZero) {
  const TravelRates instant{0, 0};
  const TravelEstimate up = decisions::travel_after(idle_at(0.0F), instant, TravelIntent::go_to(1.0F), T0);
  EXPECT_FLOAT_EQ(decisions::travel_level_at(up, instant, T0), 1.0F);
  const TravelEstimate down = decisions::travel_after(idle_at(1.0F), instant, TravelIntent::go_to(0.0F), T0);
  EXPECT_FLOAT_EQ(decisions::travel_level_at(down, instant, T0), 0.0F);
}

TEST(DecisionsTravel, ARunIsPublishedWhenItsDirectionChangesAndOnceASecondWhileItMoves) {
  using decisions::travel_publish_due;
  constexpr uint32_t INTERVAL = decisions::TRAVEL_PUBLISH_INTERVAL_MS;

  EXPECT_FALSE(travel_publish_due(TravelDirection::IDLE, TravelDirection::IDLE, 0, 500000, INTERVAL))
      << "idle and unchanged is never due";
  EXPECT_TRUE(travel_publish_due(TravelDirection::UP, TravelDirection::IDLE, 100, 100, INTERVAL)) << "a start";
  EXPECT_TRUE(travel_publish_due(TravelDirection::IDLE, TravelDirection::UP, 100, 100, INTERVAL)) << "the end";
  EXPECT_TRUE(travel_publish_due(TravelDirection::DOWN, TravelDirection::UP, 100, 100, INTERVAL)) << "a reversal";
  EXPECT_FALSE(travel_publish_due(TravelDirection::UP, TravelDirection::UP, 100, 100 + INTERVAL - 1, INTERVAL));
  EXPECT_TRUE(travel_publish_due(TravelDirection::UP, TravelDirection::UP, 100, 100 + INTERVAL, INTERVAL));
  EXPECT_TRUE(travel_publish_due(TravelDirection::UP, TravelDirection::UP, 0xFFFFFF00U, 0x100U + 700U, INTERVAL))
      << "the second counts across the millis() wrap";
}

TEST(DecisionsOneWay, ACoverWithTravelTimesKeepsAPositionFrameAsItsPercentage) {
  const auto closed = decisions::oneway_cover_travel_intent_from_frame(frame_with_main(0xC8), false);
  ASSERT_TRUE(closed.has_value());
  EXPECT_EQ(closed->kind, TravelIntent::Kind::GO_TO);
  EXPECT_FLOAT_EQ(closed->level, 0.0F);
  EXPECT_FLOAT_EQ(decisions::oneway_cover_travel_intent_from_frame(frame_with_main(0x00), false)->level, 1.0F);
  EXPECT_FLOAT_EQ(decisions::oneway_cover_travel_intent_from_frame(frame_with_main(0x8C), false)->level, 0.3F)
      << "70 % closed is 30 % open";
  EXPECT_FLOAT_EQ(decisions::oneway_cover_travel_intent_from_frame(frame_with_main(0x28), false)->level, 0.8F);
}

TEST(DecisionsOneWay, ATravelIntentUndoesTheMirrorOfAnInvertedIdentity) {
  EXPECT_FLOAT_EQ(decisions::oneway_cover_travel_intent_from_frame(frame_with_main(0x00), true)->level, 0.0F)
      << "wire 0 is closed on an inverted kind";
  EXPECT_FLOAT_EQ(decisions::oneway_cover_travel_intent_from_frame(frame_with_main(0x8C), true)->level, 0.7F);
}

TEST(DecisionsOneWay, ATravelIntentIsAStopAndNamedPositionsAndSilentFramesChangeNothing) {
  const auto stop = decisions::oneway_cover_travel_intent_from_frame(frame_with_main(POS_STOP), false);
  ASSERT_TRUE(stop.has_value());
  EXPECT_EQ(stop->kind, TravelIntent::Kind::STOP);
  for (const uint8_t named : {POS_FAVORITE, POS_UNKNOWN, POS_SECURED_TARGET, POS_DEFAULT, POS_FORCE_OPEN})
    EXPECT_FALSE(decisions::oneway_cover_travel_intent_from_frame(frame_with_main(named), false).has_value());
  EXPECT_FALSE(
      decisions::oneway_cover_travel_intent_from_frame(frame_with_main(0x00, /*has_intent=*/false), false).has_value());
}

// ============================================================================
// A light's frames (ADR 0128): an end fades, a level in between is there at once
// ============================================================================

TEST(DecisionsTravel, AJumpIsAtItsLevelAtOnceWhateverTheEstimateWasDoing) {
  const TravelEstimate run = decisions::travel_after(idle_at(0.0F), RATES, TravelIntent::go_to(1.0F), T0);

  const TravelEstimate jumped = decisions::travel_after(run, RATES, TravelIntent::jump_to(0.25F), T0 + 2000);

  EXPECT_FLOAT_EQ(decisions::travel_level_at(jumped, RATES, T0 + 2000), 0.25F);
  EXPECT_EQ(decisions::travel_direction_at(jumped, RATES, T0 + 2000), TravelDirection::IDLE);
  EXPECT_FLOAT_EQ(decisions::travel_level_at(jumped, RATES, T0 + 90000), 0.25F) << "and stays there";
  EXPECT_FLOAT_EQ(TravelIntent::jump_to(1.7F).level, 1.0F) << "clamped like go_to()";
}

TEST(DecisionsOneWay, ALightFadesToAnEndAndJumpsToALevelBetweenTheEnds) {
  const auto on = decisions::oneway_light_travel_intent_from_frame(frame_with_main(0x00), false);
  const auto off = decisions::oneway_light_travel_intent_from_frame(frame_with_main(0xC8), false);
  ASSERT_TRUE(on.has_value());
  ASSERT_TRUE(off.has_value());
  EXPECT_EQ(on->kind, TravelIntent::Kind::GO_TO);
  EXPECT_FLOAT_EQ(on->level, 1.0F);
  EXPECT_EQ(off->kind, TravelIntent::Kind::GO_TO);
  EXPECT_FLOAT_EQ(off->level, 0.0F);

  const auto quarter = decisions::oneway_light_travel_intent_from_frame(frame_with_main(0x96), false);  // 75 % wire
  ASSERT_TRUE(quarter.has_value());
  EXPECT_EQ(quarter->kind, TravelIntent::Kind::JUMP_TO);
  EXPECT_FLOAT_EQ(quarter->level, 0.25F) << "wire 0 is full brightness, so 75 on the wire is 25 % bright";
  EXPECT_EQ(decisions::oneway_cover_travel_intent_from_frame(frame_with_main(0x96), false)->kind,
            TravelIntent::Kind::GO_TO)
      << "the cover keeps travelling to the same frame";
}

TEST(DecisionsOneWay, ALightReadsAStopAndSilentFramesLikeACoverAndMirrorsAnInvertedIdentity) {
  EXPECT_EQ(decisions::oneway_light_travel_intent_from_frame(frame_with_main(POS_STOP), false)->kind,
            TravelIntent::Kind::STOP);
  EXPECT_FALSE(decisions::oneway_light_travel_intent_from_frame(frame_with_main(POS_FAVORITE), false).has_value());
  EXPECT_FALSE(
      decisions::oneway_light_travel_intent_from_frame(frame_with_main(0x00, /*has_intent=*/false), false).has_value());
  EXPECT_FLOAT_EQ(decisions::oneway_light_travel_intent_from_frame(frame_with_main(0x96), true)->level, 0.75F);
}

// ============================================================================
// plan_oneway_slider(): a slider value as commands (ADR 0128)
// ============================================================================

namespace {

using decisions::OneWaySliderPlan;
using decisions::OneWaySliderWay;
using Send = decisions::OneWaySliderPlan::Send;

/// Plan for @p requested from an estimate that was idle at @p level at T0, asked @p after_ms later.
OneWaySliderPlan plan_from_rest(float level, float requested, OneWaySliderWay way, uint32_t after_ms = 0) {
  return decisions::plan_oneway_slider(idle_at(level), RATES, T0 + after_ms, requested, way);
}

}  // namespace

TEST(DecisionsSlider, ATimedValueAboveTheEstimateOpensAndStopsAfterTheRestOfTheRiseTime) {
  const OneWaySliderPlan plan = plan_from_rest(0.2F, 0.7F, OneWaySliderWay::TIMED);

  EXPECT_EQ(plan.send, Send::OPEN);
  ASSERT_TRUE(plan.stop_after_ms.has_value());
  EXPECT_EQ(*plan.stop_after_ms, 10000u) << "half the scale at 20 s for the full rise";
}

TEST(DecisionsSlider, ATimedValueBelowTheEstimateClosesAndStopsAfterTheRestOfTheFallTime) {
  const OneWaySliderPlan plan = plan_from_rest(0.9F, 0.4F, OneWaySliderWay::TIMED);

  EXPECT_EQ(plan.send, Send::CLOSE);
  ASSERT_TRUE(plan.stop_after_ms.has_value());
  EXPECT_EQ(*plan.stop_after_ms, 5000u) << "half the scale at 10 s for the full fall";
}

TEST(DecisionsSlider, ACoverThatStartsOpenClosesWithTheCloseTimeToAValueAndOpensBackWithTheOpenTime) {
  // A cover is open at boot (level 1.0); its open time is the rise, its close time the fall.
  const OneWaySliderPlan close = plan_from_rest(1.0F, 0.25F, OneWaySliderWay::TIMED);
  const OneWaySliderPlan reopen = plan_from_rest(0.25F, 0.75F, OneWaySliderWay::TIMED);

  EXPECT_EQ(close.send, Send::CLOSE);
  EXPECT_EQ(close.stop_after_ms.value_or(0), 7500u) << "0.75 of the scale at 10 s for the full close";
  EXPECT_EQ(reopen.send, Send::OPEN);
  EXPECT_EQ(reopen.stop_after_ms.value_or(0), 10000u) << "half the scale at 20 s for the full open";
}

TEST(DecisionsSlider, AValueAtAnEndSendsThePlainCommandAndNoStop) {
  const OneWaySliderPlan full = plan_from_rest(0.3F, 1.0F, OneWaySliderWay::TIMED);
  const OneWaySliderPlan off = plan_from_rest(0.3F, 0.0F, OneWaySliderWay::TIMED);

  EXPECT_EQ(full.send, Send::OPEN);
  EXPECT_FALSE(full.stop_after_ms.has_value()) << "the end stop re-anchors the estimate";
  EXPECT_EQ(off.send, Send::CLOSE);
  EXPECT_FALSE(off.stop_after_ms.has_value());
  EXPECT_EQ(plan_from_rest(0.3F, 3.0F, OneWaySliderWay::TIMED).send, Send::OPEN) << "clamped";
}

TEST(DecisionsSlider, ARetargetMidFadeIsPlannedFromTheLevelReachedSoFar) {
  // Opening from 0 since T0; after 5 s the estimate is at 0.25. A new value 0.5 needs 5 s more.
  const TravelEstimate rising = decisions::travel_after(idle_at(0.0F), RATES, TravelIntent::go_to(1.0F), T0);

  const OneWaySliderPlan plan = decisions::plan_oneway_slider(rising, RATES, T0 + 5000, 0.5F, OneWaySliderWay::TIMED);

  EXPECT_EQ(plan.send, Send::OPEN);
  EXPECT_EQ(plan.stop_after_ms.value_or(0), 5000u);
}

TEST(DecisionsSlider, AReversalMidFadeSendsTheOppositeCommandWithTheFallTimeOfTheDistance) {
  const TravelEstimate rising = decisions::travel_after(idle_at(0.0F), RATES, TravelIntent::go_to(1.0F), T0);

  const OneWaySliderPlan plan = decisions::plan_oneway_slider(rising, RATES, T0 + 10000, 0.3F, OneWaySliderWay::TIMED);

  EXPECT_EQ(plan.send, Send::CLOSE) << "at 0.5 and rising, a lower value turns around";
  EXPECT_EQ(plan.stop_after_ms.value_or(0), 2000u) << "0.2 of the scale at 10 s for the full fall";
}

TEST(DecisionsSlider, TheValueTheEstimateIsAlreadyAtSendsNothingAtRestAndAStopWhileMoving) {
  EXPECT_EQ(plan_from_rest(0.5F, 0.5F, OneWaySliderWay::TIMED).send, Send::NOTHING);

  const TravelEstimate rising = decisions::travel_after(idle_at(0.0F), RATES, TravelIntent::go_to(1.0F), T0);
  const OneWaySliderPlan plan = decisions::plan_oneway_slider(rising, RATES, T0 + 10000, 0.5F, OneWaySliderWay::TIMED);
  EXPECT_EQ(plan.send, Send::STOP) << "asked to stay where it is while it fades past";
  EXPECT_FALSE(plan.stop_after_ms.has_value()) << "the stop goes out now, not later";
}

TEST(DecisionsSlider, AFrameValueIsOnePositionFrameOnTheUsersScaleWithNoStop) {
  const OneWaySliderPlan plan = plan_from_rest(0.0F, 0.25F, OneWaySliderWay::FRAME);

  EXPECT_EQ(plan.send, Send::POSITION);
  EXPECT_EQ(plan.position_percent, 75) << "0 is full brightness and 100 is off";
  EXPECT_FALSE(plan.stop_after_ms.has_value());
  EXPECT_EQ(plan_from_rest(0.4F, 1.0F, OneWaySliderWay::FRAME).position_percent, 0);
  EXPECT_EQ(plan_from_rest(0.4F, 0.0F, OneWaySliderWay::FRAME).position_percent, 100);
  EXPECT_EQ(plan_from_rest(0.4F, 0.4F, OneWaySliderWay::FRAME).send, Send::POSITION) << "sent whatever the estimate is";
}

TEST(DecisionsSlider, APlanAcrossTheMillisWrapUsesTheElapsedTime) {
  const TravelEstimate rising = decisions::travel_after(idle_at(0.0F), RATES, TravelIntent::go_to(1.0F), 0xFFFFF000U);

  const OneWaySliderPlan plan =
      decisions::plan_oneway_slider(rising, RATES, 0xFFFFF000U + 8000U, 0.6F, OneWaySliderWay::TIMED);

  EXPECT_EQ(plan.send, Send::OPEN);
  EXPECT_EQ(plan.stop_after_ms.value_or(0), 4000u) << "at 0.4 after 8 s; 0.2 more takes 4 s";
}

// ============================================================================
// Wake-up advice for a Somfy one-way receiver — wake_up_too_long_for()
// ============================================================================
// ADR 0118: a Somfy Izymo obeyed a wake-up of up to 515 ms and ignored most at 520 ms and all from 530 ms.

namespace {

OneWayControllerIdentity wake_identity(uint8_t manufacturer, OneWayPowerClass power_class) {
  OneWayControllerIdentity identity{};
  identity.manufacturer = manufacturer;
  identity.power_class = power_class;
  return identity;
}

}  // namespace

TEST(Decisions, WakeUpUnderTheIgnoredLengthIsQuietForASomfyLowPowerIdentity) {
  const auto identity = wake_identity(MANUFACTURER_SOMFY, OneWayPowerClass::LOW_POWER);
  EXPECT_FALSE(decisions::wake_up_too_long_for(identity, 510.0F));
  EXPECT_FALSE(decisions::wake_up_too_long_for(identity, 515.0F));
}

TEST(Decisions, WakeUpAtOrAboveTheIgnoredLengthWarnsForASomfyLowPowerIdentity) {
  const auto identity = wake_identity(MANUFACTURER_SOMFY, OneWayPowerClass::LOW_POWER);
  EXPECT_TRUE(decisions::wake_up_too_long_for(identity, 520.0F));
  EXPECT_TRUE(decisions::wake_up_too_long_for(identity, 600.0F));
}

TEST(Decisions, WakeUpAdviceCoversAnUnsetManufacturerBecauseItTransmitsWithTheSomfyProfile) {
  EXPECT_TRUE(decisions::wake_up_too_long_for(wake_identity(UNSET_MANUFACTURER, OneWayPowerClass::LOW_POWER), 600.0F));
}

TEST(Decisions, WakeUpAdviceIsNeverGivenForAVeluxIdentity) {
  EXPECT_FALSE(decisions::wake_up_too_long_for(wake_identity(MANUFACTURER_VELUX, OneWayPowerClass::LOW_POWER), 600.0F));
}

TEST(Decisions, WakeUpAdviceIsNeverGivenWithoutTheWakeUpCopy) {
  EXPECT_FALSE(
      decisions::wake_up_too_long_for(wake_identity(MANUFACTURER_SOMFY, OneWayPowerClass::ALWAYS_ALIVE), 1000.0F));
}

// ============================================================================
// What follows a linked remote's frame — follow_for_linked_remote_frame()
// ============================================================================
// Unknown means read: only the temperature report of issue #282 is left without one.

namespace {

constexpr uint8_t LINKED_REMOTE[NODE_ID_SIZE] = {0x9D, 0x60, 0x85};

decisions::LinkedRemoteFollow follow_of(uint8_t cmd, const std::vector<uint8_t> &params) {
  return decisions::follow_for_linked_remote_frame(
      decode_1w_frame(make_oneway_signed_frame(LINKED_REMOTE, cmd, params)));
}

}  // namespace

TEST(DecisionsLinkedRemoteFollow, ATemperatureReportIsNotFollowed) {
  EXPECT_EQ(decisions::follow_for_linked_remote_frame(decode_1w_frame(make_oneway_temperature_report(LINKED_REMOTE))),
            decisions::LinkedRemoteFollow::NOTHING);
}

TEST(DecisionsLinkedRemoteFollow, EveryOtherFrameIsFollowed) {
  using decisions::LinkedRemoteFollow;
  // EXECUTE open, close and stop (originator, ACEI, main parameter 2 bytes, FPI1, FPI2).
  EXPECT_EQ(follow_of(CMD_EXECUTE, {ORIGINATOR_USER_REMOTE, 0x41, 0x00, 0x00, 0x00, 0x00}), LinkedRemoteFollow::READ);
  EXPECT_EQ(follow_of(CMD_EXECUTE, {ORIGINATOR_USER_REMOTE, 0x41, 0xC8, 0x00, 0x00, 0x00}), LinkedRemoteFollow::READ);
  EXPECT_EQ(follow_of(CMD_EXECUTE, {ORIGINATOR_USER_REMOTE, 0x41, POS_STOP, 0x00, 0x00, 0x00}),
            LinkedRemoteFollow::READ);
  // The UP press of a VELUX 3UR B01 (decoded as OPEN).
  EXPECT_EQ(follow_of(CMD_WRITE_PRIVATE, {MANUFACTURER_VELUX, 0x0E, 0x03}), LinkedRemoteFollow::READ);
  // The Somfy My press: a WRITE_PRIVATE without a decoded command that moves the cover.
  EXPECT_EQ(follow_of(CMD_WRITE_PRIVATE, {0x02, 0xFF, 0x01, 0x43, 0x02, 0x05, 0xFF, 0x00}), LinkedRemoteFollow::READ);
  // A beacon during a hold, and an IDENTIFY after an A/M flip (data 01 00).
  EXPECT_EQ(follow_of(CMD_WRITE_PRIVATE, {0x02, 0xFF, 0x01, 0x43, 0x01}), LinkedRemoteFollow::READ);
  EXPECT_EQ(follow_of(CMD_IDENTIFY, {0x01, 0x00}), LinkedRemoteFollow::READ);
  // The PROG gesture commands.
  EXPECT_EQ(follow_of(CMD_ONEWAY_REMOVE, {0x01, 0x00}), LinkedRemoteFollow::READ);
  EXPECT_EQ(follow_of(CMD_ONEWAY_ADD_CONTROLLER, {0x01, 0x00}), LinkedRemoteFollow::READ);
  EXPECT_EQ(follow_of(CMD_DISCOVER_ALT_REQ, {0x01, 0x00}), LinkedRemoteFollow::READ);
  // The three 0x62 frames an Amy sends when its temperature feedback is switched on (issue #282), and the one it
  // sends when it is switched off, then the report's own bytes under 0x62.
  EXPECT_EQ(follow_of(0x62, {0x43, 0x00, 0x00, 0xC8, 0xA1, 0x00, 0x02}), LinkedRemoteFollow::READ);
  EXPECT_EQ(follow_of(0x62, {0x43, 0x00, 0x00, 0xC9, 0xA1, 0x00, 0x18, 0x00}), LinkedRemoteFollow::READ);
  EXPECT_EQ(follow_of(0x62, {0x43, 0x00, 0x00, 0xD0, 0x48, 0x07, 0x0A, 0xAC, 0x0C, 0x8D, 0xFF, 0x01, 0xFF}),
            LinkedRemoteFollow::READ);
  EXPECT_EQ(follow_of(0x62, {0x43, 0x00, 0x00, 0xC9, 0xA1, 0x00, 0x18, 0x80}), LinkedRemoteFollow::READ);
  EXPECT_EQ(follow_of(0x62, {0xD1, 0x7F, 0x01, 0x0F, 0x00, 0xD2}), LinkedRemoteFollow::READ);
  // A command nobody knows, and the report's own bytes under another command.
  EXPECT_EQ(follow_of(0x77, {0x01, 0x02, 0x03}), LinkedRemoteFollow::READ);
  EXPECT_EQ(follow_of(0x81, {0xD1, 0x7F, 0x01, 0x0F, 0x00, 0xD2}), LinkedRemoteFollow::READ);
}

// ========================================================================================
// A one-way frame for another kind of device
// ========================================================================================

TEST(DecisionsOneWay, ATypedFrameMismatchesADeviceOfAnotherKnownType) {
  OneWayFrameInfo info{};
  info.target_type = DeviceType::ROLLER_SHUTTER;
  IoDevice dev{};
  dev.type = DeviceType::EXTERIOR_VENETIAN_BLIND;
  EXPECT_TRUE(decisions::frame_type_mismatches(info, dev));
  dev.type = DeviceType::ROLLER_SHUTTER;
  EXPECT_FALSE(decisions::frame_type_mismatches(info, dev));
}

TEST(DecisionsOneWay, AnUnknownTypeOnEitherSideNeverMismatches) {
  OneWayFrameInfo info{};
  IoDevice dev{};
  dev.type = DeviceType::ROLLER_SHUTTER;
  info.target_type = DeviceType::UNKNOWN;
  EXPECT_FALSE(decisions::frame_type_mismatches(info, dev));
  info.target_type = DeviceType::ROLLER_SHUTTER;
  dev.type = DeviceType::UNKNOWN;
  EXPECT_FALSE(decisions::frame_type_mismatches(info, dev));
}

// ============================================================================
// The slat tilt a frame asks for, and what a cover makes of a frame that only carries one
// ============================================================================

namespace {

/// A decoded frame with main byte @p main0 and one functional parameter @p number of value @p value.
OneWayFrameInfo frame_with_parameter(uint8_t main0, uint8_t number, uint16_t value) {
  OneWayFrameInfo info = frame_with_main(main0);
  info.functional_parameters[0] = {.number = number, .value = value};
  info.functional_parameter_count = 1;
  return info;
}

}  // namespace

TEST(DecisionsOneWayTilt, AnAbsoluteTiltIsASetOnTheUserScale) {
  const auto tilt = decisions::oneway_tilt_intent_from_frame(frame_with_parameter(POS_STOP, 3, 0x3200));
  ASSERT_TRUE(tilt.has_value());
  EXPECT_EQ(tilt->kind, decisions::OneWayTiltIntent::Kind::SET);
  EXPECT_FLOAT_EQ(tilt->percent, 75.0F);
}

TEST(DecisionsOneWayTilt, AStepIsAChangeTowardOpenWhenTheWireValueIsBelowZero) {
  const auto open_step = decisions::oneway_tilt_intent_from_frame(frame_with_parameter(POS_STOP, 3, 0xCCA2));
  ASSERT_TRUE(open_step.has_value());
  EXPECT_EQ(open_step->kind, decisions::OneWayTiltIntent::Kind::STEP);
  EXPECT_FLOAT_EQ(open_step->percent, 7.0F);
  const auto close_step = decisions::oneway_tilt_intent_from_frame(frame_with_parameter(POS_STOP, 3, 0xCF18));
  ASSERT_TRUE(close_step.has_value());
  EXPECT_FLOAT_EQ(close_step->percent, -56.0F);
}

TEST(DecisionsOneWayTilt, CurrentIgnoreOtherParametersAndSilentFramesAskForNoTilt) {
  EXPECT_FALSE(decisions::oneway_tilt_intent_from_frame(frame_with_parameter(POS_STOP, 3, MAIN_PARAMETER_STOP)));
  EXPECT_FALSE(decisions::oneway_tilt_intent_from_frame(frame_with_parameter(POS_STOP, 3, MAIN_PARAMETER_KEEP)));
  EXPECT_FALSE(decisions::oneway_tilt_intent_from_frame(frame_with_parameter(POS_STOP, 3, 0xD0D1)));
  EXPECT_FALSE(decisions::oneway_tilt_intent_from_frame(frame_with_parameter(POS_STOP, 1, 0xCCA2)))
      << "FP1 is no slat orientation";
  EXPECT_FALSE(decisions::oneway_tilt_intent_from_frame(frame_with_main(POS_STOP)));
  OneWayFrameInfo silent = frame_with_parameter(POS_STOP, 3, 0xCCA2);
  silent.has_intent = false;
  EXPECT_FALSE(decisions::oneway_tilt_intent_from_frame(silent));
}

TEST(DecisionsOneWayTilt, ACoverWithoutTravelTimesShowsNothingForAWheelStepButStillAStop) {
  EXPECT_FALSE(
      decisions::oneway_cover_intent_from_frame(frame_with_parameter(POS_STOP, 3, 0xCCA2), false, /*reads_tilt=*/true)
          .has_value())
      << "closed stays closed";
  EXPECT_FALSE(
      decisions::oneway_cover_intent_from_frame(frame_with_parameter(POS_STOP, 3, 0xCCA2), true, /*reads_tilt=*/true)
          .has_value());
  EXPECT_EQ(decisions::oneway_cover_intent_from_frame(frame_with_parameter(POS_STOP, 3, MAIN_PARAMETER_STOP), false,
                                                      /*reads_tilt=*/true),
            decisions::OneWayCoverIntent::STOP)
      << "the remote's STOP carries FP3 = current";
  EXPECT_EQ(decisions::oneway_cover_intent_from_frame(frame_with_main(POS_STOP), false, /*reads_tilt=*/false),
            decisions::OneWayCoverIntent::STOP);
}

TEST(DecisionsOneWayTilt, ATimedCoverFreezesItsEstimateForAWheelStep) {
  const auto step = decisions::oneway_cover_travel_intent_from_frame(frame_with_parameter(POS_STOP, 3, 0xCCA2), false);
  ASSERT_TRUE(step.has_value());
  EXPECT_EQ(step->kind, TravelIntent::Kind::STOP);
}

TEST(DecisionsOneWayTilt, AMoveWithATiltStillMovesTheCover) {
  EXPECT_EQ(
      decisions::oneway_cover_intent_from_frame(frame_with_parameter(0xC8, 3, 0xCD2E), false, /*reads_tilt=*/true),
      decisions::OneWayCoverIntent::CLOSE);
  const auto go = decisions::oneway_cover_travel_intent_from_frame(frame_with_parameter(0xC8, 3, 0xCD2E), false);
  ASSERT_TRUE(go.has_value());
  EXPECT_EQ(go->kind, TravelIntent::Kind::GO_TO);
}

TEST(DecisionsOneWayTilt, AWheelStepIsAStopOnAKindThatDoesNotReadFunctionalParameterThreeAsATilt) {
  EXPECT_EQ(decisions::oneway_cover_intent_from_frame(frame_with_parameter(POS_STOP, 3, 0xCCA2), false,
                                                      /*reads_tilt=*/false),
            decisions::OneWayCoverIntent::STOP)
      << "on another kind functional parameter 3 is something else, so the frame stays the stop it says";
  EXPECT_FALSE(decisions::oneway_main_only_carries_tilt(frame_with_parameter(POS_STOP, 3, 0xCCA2), false));
  EXPECT_TRUE(decisions::oneway_main_only_carries_tilt(frame_with_parameter(POS_STOP, 3, 0xCCA2), true));
}

TEST(DecisionsOneWayTilt, TheCarrierRuleAndTheIntentTextReadBothMainBytes) {
  OneWayFrameInfo current = frame_with_parameter(POS_STOP, 3, 0xCCA2);
  EXPECT_TRUE(decisions::oneway_main_only_carries_tilt(current, true));
  char text[ONEWAY_INTENT_BUFFER_SIZE];
  ASSERT_TRUE(format_1w_tilt_intent(POS_STOP, 0x00, 0xCCA2, text, sizeof(text)));
  EXPECT_STREQ(text, "TILT +7%");

  // The same main parameter in both: "current" has a second byte of 0, so another second byte is no "current".
  current.main1 = 0x01;
  EXPECT_FALSE(decisions::oneway_main_only_carries_tilt(current, true));
  ASSERT_TRUE(format_1w_tilt_intent(POS_STOP, 0x01, 0xCCA2, text, sizeof(text)));
  EXPECT_STRNE(text, "TILT +7%") << "the text follows the same rule as the decision";
}

TEST(DecisionsOneWayTilt, AnAbsoluteTiltSetsTheTiltAndMakesItKnown) {
  const decisions::OneWayTilt unknown{};
  EXPECT_FALSE(unknown.known);

  const auto set = decisions::oneway_tilt_after(
      unknown, decisions::OneWayTiltIntent{.kind = decisions::OneWayTiltIntent::Kind::SET, .percent = 75.0F});

  EXPECT_TRUE(set.known);
  EXPECT_FLOAT_EQ(set.percent, 75.0F);
}

TEST(DecisionsOneWayTilt, AStepBeforeAnyAbsoluteTiltLeavesTheTiltUnknown) {
  const auto step = decisions::oneway_tilt_after(
      decisions::OneWayTilt{},
      decisions::OneWayTiltIntent{.kind = decisions::OneWayTiltIntent::Kind::STEP, .percent = 7.0F});

  EXPECT_FALSE(step.known);
  EXPECT_FLOAT_EQ(step.percent, 0.0F);
}

TEST(DecisionsOneWayTilt, AStepAfterAKnownTiltAddsItsPointsAndClampsToTheScale) {
  const auto step = [](decisions::OneWayTilt tilt, float points) {
    return decisions::oneway_tilt_after(
        tilt, decisions::OneWayTiltIntent{.kind = decisions::OneWayTiltIntent::Kind::STEP, .percent = points});
  };
  const decisions::OneWayTilt at_50{.percent = 50.0F, .known = true};

  EXPECT_FLOAT_EQ(step(at_50, 7.0F).percent, 57.0F);
  EXPECT_FLOAT_EQ(step(at_50, -56.0F).percent, 0.0F) << "clamped at closed";
  EXPECT_FLOAT_EQ(step(at_50, 56.0F).percent, 100.0F) << "clamped at open";
  EXPECT_TRUE(step(at_50, -56.0F).known) << "a clamped tilt is still a tilt";
  EXPECT_FLOAT_EQ(step(step(at_50, 56.0F), -7.0F).percent, 93.0F) << "a step from the clamped value, not the overshoot";
}

TEST(DecisionsOneWayTilt, AnAbsoluteTiltOutsideTheScaleIsClamped) {
  const auto set = [](float percent) {
    return decisions::oneway_tilt_after(
        decisions::OneWayTilt{},
        decisions::OneWayTiltIntent{.kind = decisions::OneWayTiltIntent::Kind::SET, .percent = percent});
  };
  EXPECT_FLOAT_EQ(set(120.0F).percent, 100.0F);
  EXPECT_FLOAT_EQ(set(-3.0F).percent, 0.0F);
}

// ============================================================================
// oneway_tilt_for_position(): the one rule for a tilt in a position frame
// ============================================================================

namespace {

using decisions::OneWayTilt;
using decisions::OneWayTiltRequest;

constexpr uint8_t POSITION_AT_OPEN_END = 0;
constexpr uint8_t POSITION_AT_CLOSED_END = 100;
constexpr uint8_t POSITION_BETWEEN = 40;

OneWayTiltRequest request(std::optional<uint8_t> explicit_tilt, bool with_position, OneWayTilt known) {
  return {.explicit_tilt = explicit_tilt, .with_position = with_position, .known = known};
}

}  // namespace

TEST(DecisionsTiltWithPosition, ATiltTheCallNamesAlwaysGoesEvenAtAnEnd) {
  const OneWayTilt unknown{};
  for (const uint8_t position : {POSITION_AT_OPEN_END, POSITION_BETWEEN, POSITION_AT_CLOSED_END}) {
    EXPECT_EQ(decisions::oneway_tilt_for_position(position, request(std::optional<uint8_t>(25), false, unknown)),
              std::optional<uint8_t>(25))
        << "position " << static_cast<int>(position);
  }
}

TEST(DecisionsTiltWithPosition, ANamedTiltWinsOverTheKnownOne) {
  const OneWayTilt known{.percent = 80.0F, .known = true};
  EXPECT_EQ(decisions::oneway_tilt_for_position(POSITION_BETWEEN, request(std::optional<uint8_t>(10), true, known)),
            std::optional<uint8_t>(10));
}

TEST(DecisionsTiltWithPosition, TheOptionAddsTheKnownTiltBetweenTheEnds) {
  const OneWayTilt known{.percent = 62.4F, .known = true};
  EXPECT_EQ(decisions::oneway_tilt_for_position(POSITION_BETWEEN, request(std::nullopt, true, known)),
            std::optional<uint8_t>(62));
  EXPECT_EQ(decisions::oneway_tilt_for_position(1, request(std::nullopt, true, known)), std::optional<uint8_t>(62));
  EXPECT_EQ(decisions::oneway_tilt_for_position(99, request(std::nullopt, true, known)), std::optional<uint8_t>(62));
}

TEST(DecisionsTiltWithPosition, TheOptionAddsNothingAtAnEnd) {
  const OneWayTilt known{.percent = 62.0F, .known = true};
  EXPECT_FALSE(decisions::oneway_tilt_for_position(POSITION_AT_OPEN_END, request(std::nullopt, true, known)));
  EXPECT_FALSE(decisions::oneway_tilt_for_position(POSITION_AT_CLOSED_END, request(std::nullopt, true, known)));
}

TEST(DecisionsTiltWithPosition, TheOptionAddsNothingWhenNoTiltIsKnown) {
  EXPECT_FALSE(decisions::oneway_tilt_for_position(POSITION_BETWEEN, request(std::nullopt, true, OneWayTilt{})))
      << "a stored percent means nothing until a tilt was sent or heard";
  EXPECT_FALSE(decisions::oneway_tilt_for_position(
      POSITION_BETWEEN, request(std::nullopt, true, OneWayTilt{.percent = 50.0F, .known = false})));
}

TEST(DecisionsTiltWithPosition, WithTheOptionOffAKnownTiltStaysBehind) {
  const OneWayTilt known{.percent = 62.0F, .known = true};
  EXPECT_FALSE(decisions::oneway_tilt_for_position(POSITION_BETWEEN, request(std::nullopt, false, known)));
}

TEST(DecisionsTiltWithPosition, TheKnownTiltIsClampedToTheScale) {
  EXPECT_EQ(decisions::oneway_tilt_for_position(
                POSITION_BETWEEN, request(std::nullopt, true, OneWayTilt{.percent = 140.0F, .known = true})),
            std::optional<uint8_t>(100));
}

TEST(DecisionsTiltWithPosition, ThePositionFrameOfASliderValueCarriesWhatTheRuleAnswers) {
  const TravelEstimate at = idle_at(0.5F);
  const OneWayTilt known{.percent = 30.0F, .known = true};

  const OneWaySliderPlan between =
      decisions::plan_oneway_slider(at, RATES, T0, 0.6F, OneWaySliderWay::FRAME, request(std::nullopt, true, known));
  const OneWaySliderPlan open_end =
      decisions::plan_oneway_slider(at, RATES, T0, 1.0F, OneWaySliderWay::FRAME, request(std::nullopt, true, known));
  const OneWaySliderPlan closed_end_named = decisions::plan_oneway_slider(
      at, RATES, T0, 0.0F, OneWaySliderWay::FRAME, request(std::optional<uint8_t>(70), false, known));
  const OneWaySliderPlan rounds_to_an_end =
      decisions::plan_oneway_slider(at, RATES, T0, 0.996F, OneWaySliderWay::FRAME, request(std::nullopt, true, known));

  EXPECT_EQ(between.send, Send::POSITION);
  EXPECT_EQ(between.position_percent, 40);
  EXPECT_EQ(between.tilt_percent, std::optional<uint8_t>(30));
  EXPECT_FALSE(open_end.tilt_percent.has_value());
  EXPECT_EQ(closed_end_named.position_percent, 100);
  EXPECT_EQ(closed_end_named.tilt_percent, std::optional<uint8_t>(70)) << "both named: an end carries the tilt";
  EXPECT_EQ(rounds_to_an_end.position_percent, 0);
  EXPECT_FALSE(rounds_to_an_end.tilt_percent.has_value()) << "the frame is at an end, so it stays the plain one";
}

TEST(DecisionsTiltWithPosition, ATimedRunNeverCarriesATilt) {
  const TravelEstimate at = idle_at(0.2F);
  const OneWayTilt known{.percent = 30.0F, .known = true};

  const OneWaySliderPlan plan = decisions::plan_oneway_slider(at, RATES, T0, 0.7F, OneWaySliderWay::TIMED,
                                                              request(std::optional<uint8_t>(55), true, known));

  EXPECT_EQ(plan.send, Send::OPEN);
  EXPECT_FALSE(plan.tilt_percent.has_value());
}
