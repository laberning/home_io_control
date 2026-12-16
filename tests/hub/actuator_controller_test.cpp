/// @file actuator_controller_test.cpp
/// @brief ActuatorController without a hub: the execute path every command shares (an accepted move, an accepted stop,
/// a command the device does not take, a frame that cannot be built, an unknown or not set up hub), the commands built
/// on it and the status and name reads (ActuatorControllerFixture).
/// @ingroup hioc_hub
///
/// The bytes of every command are in actuator_command_frames_test.cpp, which goes through the hub's queue. What crosses
/// the hub's own bookkeeping (the exchange, the status decoder, the settle poll, the automation lock) is tested through
/// the hub in hub_operations_test.cpp, hub_operations_status_request_test.cpp and hub_management_test.cpp.

#include "actuator_controller.h"
#include "decisions_status.h"
#include "proto_commands.h"
#include "proto_device_kinds.h"
#include "proto_frame.h"
#include "status_poll_policy.h"

#include "actuator_controller_fixture.h"
#include "esphome/core/hal.h"

#include <string>
#include <vector>

using namespace esphome::home_io_control;
using namespace actuator_controller_test;

namespace {

/// A guard that lets every device through.
bool accepts_any(const IoDevice &) { return true; }

/// A builder that fills a status request, the way a command's builder fills its own frame.
bool builds_a_request(IoFrame &request, const IoDevice &dev) {
  static const uint8_t own[NODE_ID_SIZE] = {0xC0, 0xFF, 0xEE};
  return create_get_status(request, own, dev.node_id, dev.low_power);
}

/// A builder for a frame that cannot be built.
bool builds_nothing(IoFrame &, const IoDevice &) { return false; }

constexpr ExecuteRequestSpec MOVE{"test move", false};

}  // namespace

// === An accepted command ===

TEST(ActuatorController, AnAcceptedMoveStampsMovingEvidenceOpensTrackingAndArmsTheConfirmingPoll) {
  ActuatorControllerFixture fx;
  IoDevice *dev = fx.add_device_of_kind();
  ASSERT_EQ(dev->last_moving_evidence_ms, 0u);

  EXPECT_TRUE(fx.controller.set_device_position("ABC123", 50));

  ASSERT_EQ(fx.exchanges.size(), 1u);
  EXPECT_EQ(fx.exchanges[0].request.cmd, CMD_EXECUTE);
  EXPECT_TRUE(fx.exchanges[0].warn_on_no_response);
  EXPECT_EQ(fx.exchanges[0].retry_after_fail_ms, 0u) << "a command takes no poll backoff from the exchange itself";
  EXPECT_NE(dev->last_moving_evidence_ms, 0u) << "an accepted movement means the receiver is travelling now";
  ASSERT_EQ(fx.tracking_opened.size(), 1u);
  EXPECT_EQ(fx.tracking_opened[0].first, "ABC123");
  ASSERT_EQ(fx.confirmation_polls.size(), 1u);
  EXPECT_EQ(fx.confirmation_polls[0].device_id, "ABC123");
  EXPECT_FALSE(fx.confirmation_polls[0].for_stop);
  EXPECT_TRUE(fx.backoffs.empty());
}

TEST(ActuatorController, ACommandWhoseCopiesHaveOneEffectTakesTheCommandAttemptPlan) {
  ActuatorControllerFixture fx;
  fx.add_device_of_kind();

  fx.controller.set_device_position("ABC123", 50);
  fx.controller.execute_device_command("ABC123", CoverCommand::FAVORITE);

  ASSERT_EQ(fx.exchanges.size(), 2u);
  EXPECT_TRUE(fx.exchanges[0].attempts.planned);
  EXPECT_EQ(fx.exchanges[0].attempts.kind, decisions::ReadKind::COMMAND) << "an absolute position is safe to repeat";
  EXPECT_FALSE(fx.exchanges[1].attempts.planned)
      << "the stored position toggles a moving motor, so it keeps the plain tries";
}

TEST(ActuatorController, AnAcceptedStopConfirmsTheOptimisticStopAndKeepsTheMovingEvidence) {
  ActuatorControllerFixture fx;
  IoDevice *dev = fx.add_device_of_kind();
  fx.registry.apply_optimistic_target("ABC123", 50.0F);
  fx.registry.apply_optimistic_stop("ABC123", /*restorable=*/true);
  ASSERT_EQ(dev->last_moving_evidence_ms, 0u);

  EXPECT_TRUE(fx.controller.execute_device_command("ABC123", CoverCommand::STOP).accepted());

  ASSERT_EQ(fx.confirmation_polls.size(), 1u);
  EXPECT_TRUE(fx.confirmation_polls[0].for_stop) << "a STOP settles under its own cap";
  EXPECT_EQ(dev->last_moving_evidence_ms, 0u) << "the STOP's own ack decides the moving evidence, not the hub";
  fx.registry.rollback_optimistic("ABC123", /*failed_stop=*/true);
  EXPECT_EQ(effective_target(*dev), UNKNOWN_POSITION)
      << "a delivered STOP must not bring back the movement it replaced";
}

// === A command the device does not take ===

TEST(ActuatorController, ACommandTheDeviceDoesNotAnswerWithdrawsThePredictionAndBacksOffThePoll) {
  ActuatorControllerFixture fx;
  IoDevice *dev = fx.add_device_of_kind();
  fx.registry.apply_optimistic_target("ABC123", 50.0F);
  ASSERT_EQ(effective_target(*dev), 50.0F);
  fx.default_answer = CommandAnswer{};

  EXPECT_FALSE(fx.controller.set_device_position("ABC123", 50));

  EXPECT_EQ(effective_target(*dev), UNKNOWN_POSITION) << "the cover must not animate a move that is not happening";
  EXPECT_EQ(dev->last_moving_evidence_ms, 0u);
  EXPECT_TRUE(fx.confirmation_polls.empty()) << "nothing to confirm";
  ASSERT_EQ(fx.backoffs.size(), 1u);
  EXPECT_EQ(fx.backoffs[0], "ABC123");
}

TEST(ActuatorController, ACommandTheDeviceRefusesWithdrawsThePredictionAndBacksOffThePoll) {
  ActuatorControllerFixture fx;
  IoDevice *dev = fx.add_device_of_kind();
  fx.registry.apply_optimistic_target("ABC123", 50.0F);
  fx.default_answer = CommandAnswer{CommandAnswer::Kind::REFUSED, RESULT_PARAMETER_LIMITATION_ADJUSTMENT};

  const CommandAnswer answer = fx.controller.execute_device_command("ABC123", CoverCommand::FORCE_OPEN);
  fx.controller.set_device_position("ABC123", 50);

  EXPECT_EQ(answer.kind, CommandAnswer::Kind::REFUSED);
  EXPECT_EQ(answer.result_code, RESULT_PARAMETER_LIMITATION_ADJUSTMENT) << "the answer is handed back as it ended";
  EXPECT_EQ(effective_target(*dev), UNKNOWN_POSITION);
  EXPECT_EQ(fx.backoffs.size(), 2u);
}

TEST(ActuatorController, AStopTheDeviceDoesNotTakeBringsTheMovementBack) {
  ActuatorControllerFixture fx;
  IoDevice *dev = fx.add_device_of_kind();
  fx.registry.apply_optimistic_target("ABC123", 50.0F);
  fx.registry.apply_optimistic_stop("ABC123", /*restorable=*/true);
  fx.default_answer = CommandAnswer{};

  EXPECT_FALSE(fx.controller.execute_device_command("ABC123", CoverCommand::STOP).accepted());

  EXPECT_EQ(effective_target(*dev), 50.0F) << "a failed STOP leaves the device doing what it was doing";
}

TEST(ActuatorController, ACommandChallengedAndNeverClosedCountsAsDelivered) {
  ActuatorControllerFixture fx;
  IoDevice *dev = fx.add_device_of_kind();
  fx.default_answer = CommandAnswer{CommandAnswer::Kind::UNCONFIRMED};

  EXPECT_TRUE(fx.controller.set_device_position("ABC123", 50));

  EXPECT_NE(dev->last_moving_evidence_ms, 0u);
  EXPECT_EQ(fx.confirmation_polls.size(), 1u) << "the confirming poll corrects it if the device did not act";
  EXPECT_TRUE(fx.backoffs.empty());
}

// === A command that does not start ===

TEST(ActuatorController, AFrameThatCannotBeBuiltPutsBackTheTrackingAnEarlierCommandOpened) {
  ActuatorControllerFixture fx;
  fx.add_device_of_kind();
  const uint32_t now = esphome::millis();
  fx.poll_policy.begin_tracking("ABC123", 4000, now);
  const StatusPollPolicy::TrackingSnapshot before = fx.poll_policy.snapshot_tracking("ABC123");
  ASSERT_TRUE(before.tracking.has_value());

  const CommandAnswer answer = fx.controller.try_execute_operation("ABC123", MOVE, accepts_any, "any", builds_nothing);

  EXPECT_EQ(answer.kind, CommandAnswer::Kind::NOT_STARTED);
  EXPECT_EQ(fx.tracking_opened.size(), 1u) << "the window is opened before the frame is built";
  EXPECT_TRUE(fx.exchanges.empty());
  const StatusPollPolicy::TrackingSnapshot after = fx.poll_policy.snapshot_tracking("ABC123");
  ASSERT_TRUE(after.tracking.has_value());
  EXPECT_EQ(after.tracking->poll_deadline, before.tracking->poll_deadline)
      << "a command that does not go out changes nothing";
  EXPECT_EQ(after.tracking->next_update, before.tracking->next_update);
  EXPECT_TRUE(fx.confirmation_polls.empty());
  EXPECT_TRUE(fx.backoffs.empty());
}

TEST(ActuatorController, ARejectedFrameOfAMoveWithdrawsThePrediction) {
  ActuatorControllerFixture fx;
  IoDevice *dev = fx.add_device_of_kind();
  fx.registry.apply_optimistic_target("ABC123", 50.0F);

  const CommandAnswer answer = fx.controller.run_execute_operation("ABC123", MOVE, accepts_any, "any", builds_nothing);

  EXPECT_EQ(answer.kind, CommandAnswer::Kind::NOT_STARTED);
  EXPECT_EQ(effective_target(*dev), UNKNOWN_POSITION);
}

TEST(ActuatorController, AGuardThatRejectsTheDeviceSendsNothingAndOpensNoTracking) {
  ActuatorControllerFixture fx;
  fx.add_device_of_kind(DeviceType::LIGHT);

  EXPECT_FALSE(fx.controller.set_device_position("ABC123", 50)) << "a light without `dimmable` takes no mid position";
  EXPECT_FALSE(fx.controller.set_lock_state("ABC123", true)) << "a light is no lock";
  EXPECT_FALSE(fx.controller.set_switch_state("ABC123", true));
  EXPECT_FALSE(fx.controller.set_fan_position("ABC123", 0));
  EXPECT_FALSE(fx.controller.set_device_tilt("ABC123", 50));

  EXPECT_TRUE(fx.exchanges.empty());
  EXPECT_TRUE(fx.tracking_opened.empty());
}

TEST(ActuatorController, AnUnknownDeviceIsNotStarted) {
  ActuatorControllerFixture fx;
  fx.add_device_of_kind();

  EXPECT_EQ(fx.controller.try_execute_operation("FFFFFF", MOVE, accepts_any, "any", builds_a_request).kind,
            CommandAnswer::Kind::NOT_STARTED);
  EXPECT_FALSE(fx.controller.set_device_position("FFFFFF", 50));
  EXPECT_FALSE(fx.controller.set_light_position("FFFFFF", 50));
  EXPECT_EQ(fx.controller.execute_device_command("FFFFFF", CoverCommand::STOP).kind, CommandAnswer::Kind::NOT_STARTED);
  EXPECT_EQ(fx.controller.set_device_position_automatic("FFFFFF", 50).kind, CommandAnswer::Kind::NOT_STARTED);

  EXPECT_TRUE(fx.exchanges.empty());
  EXPECT_TRUE(fx.tracking_opened.empty());
  EXPECT_TRUE(fx.automatic_answers.empty());
}

TEST(ActuatorController, ACommandBeforeTheHubIsSetUpIsNotStartedAndWithdrawsThePrediction) {
  ActuatorControllerFixture fx;
  IoDevice *dev = fx.add_device_of_kind();
  fx.registry.apply_optimistic_target("ABC123", 50.0F);
  fx.initialized = false;

  EXPECT_FALSE(fx.controller.set_device_position("ABC123", 50));
  EXPECT_FALSE(fx.controller.read_status("ABC123"));
  EXPECT_FALSE(fx.controller.read_name("ABC123"));

  EXPECT_EQ(effective_target(*dev), UNKNOWN_POSITION);
  EXPECT_TRUE(fx.exchanges.empty());
  EXPECT_TRUE(fx.tracking_opened.empty());
  EXPECT_TRUE(fx.backoffs.empty()) << "a command that never went out says nothing about the device";
}

// === The rain override ===

TEST(ActuatorController, TheRainOverrideMovesTheWindowOnlyAfterTheWindowTookTheOverride) {
  ActuatorControllerFixture fx;
  fx.add_device_of_kind(DeviceType::WINDOW_OPENER, 1);
  fx.answer_with({CommandAnswer::Kind::LIMITED, CommandAnswer::Kind::TAKEN, CommandAnswer::Kind::TAKEN});

  EXPECT_TRUE(fx.controller.execute_device_command("ABC123", CoverCommand::RAIN_OVERRIDE_OPEN).accepted());

  ASSERT_EQ(fx.exchanges.size(), 3u) << "the normal open, the override and the move";
  EXPECT_EQ(fx.exchanges[0].request.cmd, CMD_EXECUTE);
  EXPECT_EQ(fx.confirmation_polls.size(), 3u);
}

TEST(ActuatorController, TheRainOverrideSendsNoMoveWhenTheOverrideWasChallengedAndNeverClosed) {
  ActuatorControllerFixture fx;
  fx.add_device_of_kind(DeviceType::WINDOW_OPENER, 1);
  fx.answer_with({CommandAnswer::Kind::LIMITED, CommandAnswer::Kind::UNCONFIRMED});

  const CommandAnswer answer = fx.controller.execute_device_command("ABC123", CoverCommand::RAIN_OVERRIDE_OPEN);

  EXPECT_FALSE(answer.accepted()) << "no move follows, so the command ends as unanswered";
  EXPECT_EQ(fx.exchanges.size(), 2u);
}

namespace {

/// A window with the rain reading holding @p rain.
IoDevice *window_with_rain(ActuatorControllerFixture &fx, float rain) {
  IoDevice *dev = fx.add_device_of_kind(DeviceType::WINDOW_OPENER, 1);
  store_reading(*dev, DeviceReading::RAIN, rain);
  return dev;
}

}  // namespace

TEST(ActuatorController, AnAcceptedRainOverrideWhileItRainsIsRememberedForTheRainReading) {
  ActuatorControllerFixture fx;
  IoDevice *dev = window_with_rain(fx, 1.0F);
  fx.answer_with({CommandAnswer::Kind::LIMITED, CommandAnswer::Kind::TAKEN, CommandAnswer::Kind::TAKEN});

  EXPECT_TRUE(fx.controller.execute_device_command("ABC123", CoverCommand::RAIN_OVERRIDE_OPEN).accepted());

  EXPECT_TRUE(dev->own_rain_override_started_ms.has_value());
  EXPECT_TRUE(dev->own_rain_override_in_rain);
  EXPECT_EQ(dev->minimum_limit_raw, decisions::OWN_RAIN_OVERRIDE_MINIMUM_LIMIT_RAW) << "the override lifted the limit";
}

TEST(ActuatorController, ARainOverrideWhoseMoveEndedUnconfirmedIsRemembered) {
  ActuatorControllerFixture fx;
  IoDevice *dev = window_with_rain(fx, 1.0F);
  fx.answer_with({CommandAnswer::Kind::LIMITED, CommandAnswer::Kind::TAKEN, CommandAnswer::Kind::UNCONFIRMED});

  fx.controller.execute_device_command("ABC123", CoverCommand::RAIN_OVERRIDE_OPEN);

  EXPECT_TRUE(dev->own_rain_override_in_rain) << "the window took the allowance";
}

TEST(ActuatorController, ARainOverrideInDryWeatherIsNotHeldForTheRainReading) {
  ActuatorControllerFixture fx;
  IoDevice *dev = window_with_rain(fx, 0.0F);
  fx.answer_with({CommandAnswer::Kind::LIMITED, CommandAnswer::Kind::TAKEN, CommandAnswer::Kind::TAKEN});

  EXPECT_TRUE(fx.controller.execute_device_command("ABC123", CoverCommand::RAIN_OVERRIDE_OPEN).accepted());

  EXPECT_FALSE(dev->own_rain_override_in_rain);
}

TEST(ActuatorController, ARainOverrideWithoutARainReadingIsNotHeldForIt) {
  ActuatorControllerFixture fx;
  IoDevice *dev = fx.add_device_of_kind(DeviceType::WINDOW_OPENER, 1);
  fx.answer_with({CommandAnswer::Kind::LIMITED, CommandAnswer::Kind::TAKEN, CommandAnswer::Kind::TAKEN});

  EXPECT_TRUE(fx.controller.execute_device_command("ABC123", CoverCommand::RAIN_OVERRIDE_OPEN).accepted());

  EXPECT_FALSE(dev->own_rain_override_in_rain);
}

TEST(ActuatorController, ARainOverrideThatWasNotTakenInBothCommandsIsNotHeldForTheRainReading) {
  {
    ActuatorControllerFixture fx;
    IoDevice *dev = window_with_rain(fx, 1.0F);
    fx.answer_with({CommandAnswer::Kind::LIMITED, CommandAnswer::Kind::UNCONFIRMED});
    fx.controller.execute_device_command("ABC123", CoverCommand::RAIN_OVERRIDE_OPEN);
    EXPECT_FALSE(dev->own_rain_override_started_ms.has_value()) << "the allowance was never closed";
  }
  {
    ActuatorControllerFixture fx;
    IoDevice *dev = window_with_rain(fx, 1.0F);
    fx.answer_with({CommandAnswer::Kind::LIMITED, CommandAnswer::Kind::TAKEN, CommandAnswer::Kind::LIMITED});
    fx.controller.execute_device_command("ABC123", CoverCommand::RAIN_OVERRIDE_OPEN);
    EXPECT_FALSE(dev->own_rain_override_in_rain) << "the window kept to its limit on the move";
  }
  {
    ActuatorControllerFixture fx;
    IoDevice *dev = window_with_rain(fx, 1.0F);
    dev->minimum_limit_raw = STATUS_POS_MAX;
    fx.answer_with({CommandAnswer::Kind::LIMITED, CommandAnswer::Kind::TAKEN, CommandAnswer::Kind::REFUSED});
    fx.controller.execute_device_command("ABC123", CoverCommand::RAIN_OVERRIDE_OPEN);
    EXPECT_EQ(dev->minimum_limit_raw, STATUS_POS_MAX) << "the rain limit stands";
    EXPECT_FALSE(dev->own_rain_override_in_rain) << "the move was refused";
  }
}

namespace {

/// Run the open in rain against the answers scripted in @p fx.
CommandAnswer open_in_rain(ActuatorControllerFixture &fx) {
  return fx.controller.execute_device_command("ABC123", CoverCommand::RAIN_OVERRIDE_OPEN);
}

}  // namespace

TEST(ActuatorController, OpenInRainSendsOnlyTheNormalOpenWhenTheWindowTakesIt) {
  ActuatorControllerFixture fx;
  IoDevice *dev = window_with_rain(fx, 1.0F);
  fx.answer_with({CommandAnswer::Kind::TAKEN});

  const CommandAnswer answer = open_in_rain(fx);

  EXPECT_EQ(answer.kind, CommandAnswer::Kind::TAKEN);
  EXPECT_EQ(answer.way, RainOpeningWay::NORMAL_OPEN);
  EXPECT_EQ(fx.exchanges.size(), 1u);
  EXPECT_FALSE(dev->own_rain_override_started_ms.has_value()) << "a normal open leaves the rain reading alone";
  EXPECT_NE(dev->minimum_limit_raw, decisions::OWN_RAIN_OVERRIDE_MINIMUM_LIMIT_RAW);
}

TEST(ActuatorController, OpenInRainSendsTheOverrideAfterALimitAndLeavesNoBackoffFromTheOpen) {
  ActuatorControllerFixture fx;
  window_with_rain(fx, 1.0F);
  fx.answer_with({CommandAnswer::Kind::LIMITED, CommandAnswer::Kind::TAKEN, CommandAnswer::Kind::TAKEN});

  const CommandAnswer answer = open_in_rain(fx);

  EXPECT_EQ(answer.kind, CommandAnswer::Kind::TAKEN);
  EXPECT_EQ(answer.way, RainOpeningWay::OVERRIDE);
  EXPECT_EQ(fx.exchanges.size(), 3u);
  EXPECT_TRUE(fx.backoffs.empty()) << "an open that meets the limit is a step, not a failure";
}

TEST(ActuatorController, OpenInRainSendsNoOverrideWhenTheNormalOpenEndsInAnythingButALimit) {
  const CommandAnswer::Kind ends[] = {CommandAnswer::Kind::REFUSED, CommandAnswer::Kind::NONE,
                                      CommandAnswer::Kind::UNCONFIRMED};
  for (const CommandAnswer::Kind end : ends) {
    ActuatorControllerFixture fx;
    IoDevice *dev = window_with_rain(fx, 1.0F);
    fx.answer_with({end, CommandAnswer::Kind::TAKEN, CommandAnswer::Kind::TAKEN});

    const CommandAnswer answer = open_in_rain(fx);

    EXPECT_EQ(answer.kind, end);
    EXPECT_EQ(answer.way, RainOpeningWay::NORMAL_OPEN);
    EXPECT_EQ(fx.exchanges.size(), 1u) << "no override is sent";
    EXPECT_FALSE(dev->own_rain_override_started_ms.has_value());
  }
}

TEST(ActuatorController, OpenInRainWithholdsThePredictionAndBacksOffAfterARefusedNormalOpen) {
  ActuatorControllerFixture fx;
  IoDevice *dev = window_with_rain(fx, 1.0F);
  fx.registry.apply_optimistic_target("ABC123", 0.0F);
  fx.answer_with({CommandAnswer::Kind::NONE});

  open_in_rain(fx);

  EXPECT_EQ(effective_target(*dev), UNKNOWN_POSITION) << "a failed open is withdrawn like any other";
  EXPECT_EQ(fx.backoffs.size(), 1u);
}

TEST(ActuatorController, OpenInRainSkipsTheNormalOpenWhileTheHubsOwnOverrideRuns) {
  ActuatorControllerFixture fx;
  IoDevice *dev = window_with_rain(fx, 1.0F);
  dev->own_rain_override_started_ms = esphome::millis();
  fx.answer_with({CommandAnswer::Kind::TAKEN, CommandAnswer::Kind::TAKEN});

  const CommandAnswer answer = open_in_rain(fx);

  EXPECT_EQ(answer.way, RainOpeningWay::OVERRIDE_AGAIN);
  ASSERT_EQ(fx.exchanges.size(), 2u) << "the override's two commands, no normal open in front";
}

TEST(ActuatorController, OpenInRainGoesOnToTheOverrideOnTheWindowsAnswerWhateverTheRainReadingSays) {
  // A normal open that meets the limit while the sensor showed dry weather still goes on to the override: the window's
  // answer decides, not the reading, which is as old as the last poll.
  ActuatorControllerFixture fx;
  IoDevice *dev = window_with_rain(fx, 0.0F);
  fx.answer_with({CommandAnswer::Kind::LIMITED, CommandAnswer::Kind::TAKEN, CommandAnswer::Kind::TAKEN});

  const CommandAnswer answer = open_in_rain(fx);

  EXPECT_EQ(answer.way, RainOpeningWay::OVERRIDE);
  EXPECT_EQ(fx.exchanges.size(), 3u);
  EXPECT_FALSE(dev->own_rain_override_in_rain) << "no rain was shown, so the sensor stays as it is";
}

TEST(ActuatorController, ARepeatedOpenInRainSkipsTheNormalOpenAlsoWhenTheRainReadingIsDryOrMissing) {
  // During the override the window reports no limit, so a normal open could open it fully in rain.
  for (const std::optional<float> rain :
       {std::optional<float>(1.0F), std::optional<float>(0.0F), std::optional<float>()}) {
    ActuatorControllerFixture fx;
    IoDevice *dev = fx.add_device_of_kind(DeviceType::WINDOW_OPENER, 1);
    if (rain.has_value())
      store_reading(*dev, DeviceReading::RAIN, *rain);
    fx.answer_with({CommandAnswer::Kind::LIMITED, CommandAnswer::Kind::TAKEN, CommandAnswer::Kind::TAKEN,
                    CommandAnswer::Kind::TAKEN, CommandAnswer::Kind::TAKEN});

    EXPECT_EQ(open_in_rain(fx).way, RainOpeningWay::OVERRIDE);
    EXPECT_EQ(open_in_rain(fx).way, RainOpeningWay::OVERRIDE_AGAIN);

    EXPECT_EQ(fx.exchanges.size(), 5u) << "three for the first call, the override's two for the second";
    EXPECT_EQ(dev->own_rain_override_in_rain, rain == std::optional<float>(1.0F));
  }
}

TEST(ActuatorController, OpenInRainStartsWithTheNormalOpenAgainOnceTheHubsOverrideIsOver) {
  ActuatorControllerFixture fx;
  IoDevice *dev = window_with_rain(fx, 1.0F);
  dev->own_rain_override_started_ms = esphome::millis() - decisions::OWN_RAIN_OVERRIDE_HOLD_MS;
  fx.answer_with({CommandAnswer::Kind::TAKEN});

  EXPECT_EQ(open_in_rain(fx).way, RainOpeningWay::NORMAL_OPEN);

  EXPECT_FALSE(dev->own_rain_override_started_ms.has_value()) << "an override that is over is forgotten";
}

TEST(ActuatorController, ARepeatedOverrideWhoseMoveFailsKeepsTheRainReadingHeldByTheFirst) {
  ActuatorControllerFixture fx;
  IoDevice *dev = window_with_rain(fx, 1.0F);
  fx.answer_with({CommandAnswer::Kind::LIMITED, CommandAnswer::Kind::TAKEN, CommandAnswer::Kind::TAKEN,
                  CommandAnswer::Kind::TAKEN, CommandAnswer::Kind::NONE});

  open_in_rain(fx);
  open_in_rain(fx);

  EXPECT_TRUE(decisions::own_rain_override_shows_rain(*dev, esphome::millis()));
}

TEST(ActuatorController, TheRainOverrideSendsNothingToAWindowWithoutTheCapability) {
  ActuatorControllerFixture fx;
  fx.add_device_of_kind();  // a roller shutter

  EXPECT_EQ(fx.controller.execute_device_command("ABC123", CoverCommand::RAIN_OVERRIDE_OPEN).kind,
            CommandAnswer::Kind::NOT_STARTED);

  EXPECT_TRUE(fx.exchanges.empty());
}

// === A move at automation priority ===

TEST(ActuatorController, AMoveAtAutomationPriorityHandsItsAnswerToTheHub) {
  ActuatorControllerFixture fx;
  fx.add_device_of_kind();
  fx.default_answer = CommandAnswer{CommandAnswer::Kind::REFUSED, RESULT_PARAMETER_LIMITATION_ADJUSTMENT};

  const CommandAnswer answer = fx.controller.set_device_position_automatic("ABC123", 40);

  ASSERT_EQ(fx.automatic_answers.size(), 1u);
  EXPECT_EQ(fx.automatic_answers[0].first, "ABC123");
  EXPECT_EQ(fx.automatic_answers[0].second.kind, CommandAnswer::Kind::REFUSED);
  EXPECT_EQ(answer.kind, CommandAnswer::Kind::REFUSED);
}

TEST(ActuatorController, AMoveAtAutomationPriorityToAPositionTheDeviceDoesNotTakeSendsNothing) {
  ActuatorControllerFixture fx;
  fx.add_device_of_kind(DeviceType::GARAGE_OPENER, SUBTYPE_MAIN_PARAMETER_ONLY);  // open, close and stop only

  const CommandAnswer answer = fx.controller.set_device_position_automatic("ABC123", 50);

  EXPECT_EQ(answer.kind, CommandAnswer::Kind::NOT_STARTED);
  EXPECT_TRUE(fx.exchanges.empty());
  ASSERT_EQ(fx.automatic_answers.size(), 1u) << "the hub is told what the move came to, a refusal to start included";
  EXPECT_EQ(fx.automatic_answers[0].second.kind, CommandAnswer::Kind::NOT_STARTED);
}

// === The favourite position ===

TEST(ActuatorController, AFavouriteWriteIsNotAMoveAndWithdrawsNothing) {
  ActuatorControllerFixture fx;
  IoDevice *dev = fx.add_device_of_kind();
  fx.registry.apply_optimistic_target("ABC123", 50.0F);
  fx.default_answer = CommandAnswer{};

  EXPECT_FALSE(fx.controller.set_favorite_position("ABC123", 30).accepted());

  EXPECT_EQ(effective_target(*dev), 50.0F) << "a stored position moves nothing, so there is no prediction to withdraw";
  EXPECT_TRUE(fx.exchanges[0].wants_reply) << "the acknowledgement is read from the reply";
  EXPECT_EQ(fx.backoffs.size(), 1u);
}

TEST(ActuatorController, AFavouriteWriteToACoverWithoutOneSendsNothing) {
  ActuatorControllerFixture fx;
  fx.add_device_of_kind(DeviceType::GARAGE_OPENER, SUBTYPE_MAIN_PARAMETER_ONLY);

  EXPECT_EQ(fx.controller.set_favorite_position("ABC123", 30).kind, CommandAnswer::Kind::NOT_STARTED);
  EXPECT_EQ(fx.controller.clear_favorite_position("ABC123").kind, CommandAnswer::Kind::NOT_STARTED);

  EXPECT_TRUE(fx.exchanges.empty());
}

// === Reads ===

TEST(ActuatorController, AStatusReadOfATrackedDeviceCarriesTheLadderRetry) {
  ActuatorControllerFixture fx;
  fx.add_device_of_kind();
  fx.poll_policy.begin_tracking("ABC123", 4000, esphome::millis());

  EXPECT_TRUE(fx.controller.read_status("ABC123"));

  ASSERT_EQ(fx.exchanges.size(), 1u);
  EXPECT_EQ(fx.exchanges[0].request.cmd, CMD_PRIVATE);
  EXPECT_FALSE(fx.exchanges[0].warn_on_no_response);
  EXPECT_EQ(fx.exchanges[0].retry_after_fail_ms, STATUS_RETRY_AFTER_FAIL_MS);
}

TEST(ActuatorController, AOneOffStatusReadIsASettlingReadWithoutALadder) {
  ActuatorControllerFixture fx;
  fx.add_device_of_kind();

  EXPECT_TRUE(fx.controller.read_status("ABC123"));

  ASSERT_EQ(fx.exchanges.size(), 1u);
  EXPECT_EQ(fx.exchanges[0].retry_after_fail_ms, 0u);
  EXPECT_TRUE(fx.exchanges[0].attempts.planned);
  EXPECT_EQ(fx.exchanges[0].attempts.kind, decisions::ReadKind::SETTLING);
}

TEST(ActuatorController, ACatchUpReadThatGetsNoAnswerIsAskedAgain) {
  ActuatorControllerFixture fx;
  fx.add_device_of_kind();
  constexpr uint32_t NOW_MS = 42000;
  constexpr uint32_t CATCHUP_DELAY_MS = 5000;
  esphome::test_clock::ManualClock clock(NOW_MS);
  fx.tuning.remote_activity_catchup_poll_ms = CATCHUP_DELAY_MS;
  fx.poll_policy.start_catchup_read("ABC123");
  fx.default_answer = CommandAnswer{};

  EXPECT_FALSE(fx.controller.read_status("ABC123"));

  ASSERT_EQ(fx.exchanges.size(), 1u);
  EXPECT_TRUE(fx.exchanges[0].attempts.state_unknown) << "the read's evidence about the receiver may be stale";
  EXPECT_TRUE(fx.poll_policy.take_due_catchup_retries(NOW_MS + CATCHUP_DELAY_MS - 1).empty());
  EXPECT_EQ(fx.poll_policy.take_due_catchup_retries(NOW_MS + CATCHUP_DELAY_MS), std::vector<std::string>{"ABC123"})
      << "the miss arms one retry, the tuned delay later";
}

TEST(ActuatorController, AnAnsweredCatchUpReadLeavesNothingToRetry) {
  ActuatorControllerFixture fx;
  fx.add_device_of_kind();
  constexpr uint32_t NOW_MS = 42000;
  constexpr uint32_t CATCHUP_DELAY_MS = 5000;
  esphome::test_clock::ManualClock clock(NOW_MS);
  fx.tuning.remote_activity_catchup_poll_ms = CATCHUP_DELAY_MS;
  fx.poll_policy.start_catchup_read("ABC123");

  EXPECT_TRUE(fx.controller.read_status("ABC123"));

  EXPECT_TRUE(fx.poll_policy.take_due_catchup_retries(NOW_MS + 10 * CATCHUP_DELAY_MS).empty());
}

TEST(ActuatorController, AStatusReadOfADeviceThatTakesNoStatusRequestSendsNothing) {
  ActuatorControllerFixture fx;
  fx.add_device_of_kind(DeviceType::REMOTE_CONTROLLER);

  EXPECT_FALSE(fx.controller.read_status("ABC123"));

  EXPECT_TRUE(fx.exchanges.empty());
}

TEST(ActuatorController, ANameReadIsAnAcceptedExchangeAndItsReplyIsTheHubsToDecode) {
  ActuatorControllerFixture fx;
  fx.add_device_of_kind();

  EXPECT_TRUE(fx.controller.read_name("ABC123"));

  ASSERT_EQ(fx.exchanges.size(), 1u);
  EXPECT_EQ(fx.exchanges[0].request.cmd, CMD_GET_NAME);
  EXPECT_EQ(fx.exchanges[0].retry_after_fail_ms, 0u);

  fx.default_answer = CommandAnswer{};
  EXPECT_FALSE(fx.controller.read_name("ABC123"));
}
