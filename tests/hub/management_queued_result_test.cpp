/// @file management_queued_result_test.cpp
/// @brief A hub action that only queues its command publishes one result, when the device has answered (ADR 0155).

#include "hub_events.h"
#include "management_actions.h"

#include "hub_operations_fixture.h"
#include "recording_event_listener.h"
#include "hub_rig.h"

#include <gtest/gtest.h>

#include <string>
#include <vector>

using namespace esphome::home_io_control;
using namespace hub_operations_test;

namespace {

void queue_reply(MockRadio &radio, const IoFrame &reply) {
  uint8_t raw[64];
  RadioRxPacket pkt{};
  pkt.len = serialize(reply, raw, sizeof(raw));
  memcpy(pkt.data, raw, pkt.len);
  pkt.freq_hz = FREQ_CH2;
  radio.queue_rx(pkt);
}

/// One queued action: how to call it, the kind of device it needs, and what its result says about itself.
struct Action {
  const char *name;
  ManagementArgs args;
  DeviceType type;
  uint8_t subtype;
  const char *subject;                               ///< Starts the message of the final result.
  size_t exchanges_taken;                            ///< Replies the device must give for the command to be taken.
  const char *taken{"the device took the command"};  ///< What the message says after the subject when it was taken.
  const char *note{""};  ///< What the message ends with when the command failed, after the text of the failure.
};

const std::vector<Action> ACTIONS = {
    {"force_open_device", {"ABC123"}, DeviceType::ROLLER_SHUTTER, 0, "force open", 1},
    {"open_in_rain_device",
     {"ABC123"},
     DeviceType::WINDOW_OPENER,
     1,
     "open in rain",
     1,
     "the window took the normal open",
     "; no rain override was sent"},
    {"set_position_automatic", {"ABC123", "30"}, DeviceType::ROLLER_SHUTTER, 0, "automatic position", 1},
    {"set_favorite_position", {"ABC123", "40"}, DeviceType::ROLLER_SHUTTER, 0, "favorite position write", 1},
    {"clear_favorite_position", {"ABC123"}, DeviceType::ROLLER_SHUTTER, 0, "favorite position clear", 1},
};

/// A hub with the device an action needs, an event listener and a radio that has nothing to say yet.
struct Fixture {
  explicit Fixture(const Action &action) {
    setup_cover_component(hub, radio);
    test::set_kind(*hub.get_device("ABC123"), action.type, action.subtype);
    hub.hub_events_.add_listener(listener);
    // Several tests send the command twice (a repeat of an unanswered one); the budget is the hub's own.
  }

  /// Start the action through run(); the queued operation has not run when this returns.
  ManagementActionResult call(const Action &action) { return hub.management_actions_.run(action.name, action.args); }

  /// Run the queued operation, and the radio work after it.
  void run_queue() {
    while (!hub.op_queue_.empty())
      hub.process_pending_operation_();
  }

  /// The one event published so far.
  const HubEventFields &only_event() const {
    EXPECT_EQ(listener.received.size(), 1u);
    return listener.received.back().fields;
  }

  test::TestableHub hub;
  MockRadio radio;
  test::RecordingEventListener listener;
};

}  // namespace

TEST(ManagementQueuedResult, ACallThatQueuedPublishesNothingUntilTheDeviceHasAnswered) {
  for (const Action &action : ACTIONS) {
    SCOPED_TRACE(action.name);
    Fixture f(action);

    const ManagementActionResult at_call = f.call(action);

    EXPECT_NE(at_call.awaiting_ticket, 0u);
    EXPECT_FALSE(at_call.success) << "nothing is known about the device yet";
    EXPECT_TRUE(f.listener.received.empty()) << "the one result follows when the operation has finished";
    EXPECT_EQ(f.hub.op_queue_.size(), 1u);
  }
}

TEST(ManagementQueuedResult, ATakenCommandPublishesOneVerifiedSuccess) {
  for (const Action &action : ACTIONS) {
    SCOPED_TRACE(action.name);
    Fixture f(action);
    for (size_t i = 0; i < action.exchanges_taken; i++)
      queue_reply(f.radio, build_status_response(f.hub.node_id_));
    f.call(action);

    f.run_queue();

    const HubEventFields &event = f.only_event();
    EXPECT_EQ(event.at("action"), action.name);
    EXPECT_EQ(event.at("device_id"), "ABC123");
    EXPECT_EQ(event.at("success"), "true");
    EXPECT_EQ(event.at("verified"), "true");
    EXPECT_EQ(event.at("message"), std::string(action.subject) + ": " + action.taken);
    EXPECT_EQ(event.count("result_code"), 0u);
  }
}

TEST(ManagementQueuedResult, ARefusedCommandPublishesOneFailureWithTheDevicesResultCode) {
  for (const Action &action : ACTIONS) {
    SCOPED_TRACE(action.name);
    Fixture f(action);
    // The first frame of every action is the one the device refuses (code 9: the device did not execute, such as a
    // window that keeps its rain lock).
    queue_reply(f.radio, build_error_response(f.hub.node_id_, RESULT_NO_EXECUTION));
    f.call(action);

    f.run_queue();

    const HubEventFields &event = f.only_event();
    EXPECT_EQ(event.at("action"), action.name);
    EXPECT_EQ(event.at("success"), "false");
    EXPECT_EQ(event.at("verified"), "false");
    EXPECT_EQ(event.at("result_code"), "09");
    EXPECT_EQ(event.at("result_code_name"), command_result_name(RESULT_NO_EXECUTION));
    EXPECT_EQ(event.at("message").find(std::string(action.subject) + ": the device refused the command ("), 0u)
        << event.at("message");
    EXPECT_TRUE(event.at("message").ends_with(action.note)) << event.at("message");
  }
}

TEST(ManagementQueuedResult, ADeviceThatKeptToItsLimitPublishesOneFailureWithTheCodeOfItsReply) {
  // A VELUX window under its rain protection answers an open, also one at raised priority, with a normal reply that
  // carries result code 9, and stays closed (issue #272).
  for (const Action &action : ACTIONS) {
    if (std::string(action.name) != "force_open_device" && std::string(action.name) != "set_position_automatic")
      continue;
    SCOPED_TRACE(action.name);
    Fixture f(action);
    f.hub.get_device("ABC123")->automation_lock = AutomationLock::LOCKED;
    queue_reply(f.radio, build_limited_status_response(f.hub.node_id_));
    f.call(action);

    f.run_queue();

    const HubEventFields &event = f.only_event();
    EXPECT_EQ(event.at("action"), action.name);
    EXPECT_EQ(event.at("success"), "false");
    EXPECT_EQ(event.at("verified"), "false");
    EXPECT_EQ(event.at("result_code"), "48") << "the code in the form a refusal carries it";
    EXPECT_EQ(event.at("result_code_name"), "PARAMETER_LIMITATION_ADJUSTMENT");
    EXPECT_EQ(event.at("message").find(std::string(action.subject) + ": the device kept to its limit"), 0u)
        << event.at("message");
    if (std::string(action.name) == "set_position_automatic") {
      EXPECT_EQ(f.hub.get_device("ABC123")->automation_lock, AutomationLock::FREE)
          << "the device answered at automation priority";
    }
  }
}

TEST(ManagementQueuedResult, AWindowThatTookTheNormalOpenReportsThatWayAndGetsNoOverride) {
  const Action &action = ACTIONS[1];
  Fixture f(action);
  queue_reply(f.radio, build_status_response(f.hub.node_id_));
  queue_reply(f.radio, build_status_response(f.hub.node_id_));
  f.call(action);

  f.run_queue();

  EXPECT_EQ(f.radio.get_sent_data().size(), 1u);
  EXPECT_EQ(f.only_event().at("success"), "true");
  EXPECT_EQ(f.only_event().at("verified"), "true");
  EXPECT_EQ(f.only_event().at("message"), "open in rain: the window took the normal open");
}

TEST(ManagementQueuedResult, AWindowThatKeptToItsLimitOnTheNormalOpenReportsTheOverrideWithItsTimeAndPosition) {
  const Action &action = ACTIONS[1];
  Fixture f(action);
  queue_reply(f.radio, build_limited_status_response(f.hub.node_id_));
  queue_reply(f.radio, build_status_response(f.hub.node_id_));
  queue_reply(f.radio, build_status_response(f.hub.node_id_));
  f.call(action);

  f.run_queue();

  EXPECT_EQ(f.radio.get_sent_data().size(), 3u);
  EXPECT_EQ(f.only_event().at("success"), "true");
  EXPECT_EQ(f.only_event().at("verified"), "true");
  EXPECT_EQ(f.only_event().at("message"),
            "open in rain: the window kept to its rain limit on the normal open, so the rain override opened it to "
            "50 % for 15 minutes");
}

TEST(ManagementQueuedResult, ANormalOpenTheWindowChallengedAndNeverClosedIsDeliveredWithNoOverride) {
  const Action &action = ACTIONS[1];
  Fixture f(action);
  f.call(action);
  queue_reply(f.radio, build_challenge_request(f.hub.get_device("ABC123")->node_id, f.hub.node_id_));

  f.run_queue();

  EXPECT_EQ(f.only_event().at("success"), "true");
  EXPECT_EQ(f.only_event().at("verified"), "false");
  EXPECT_EQ(f.only_event().at("message"),
            "open in rain: the window received the normal open but never closed the exchange, so no rain override was "
            "sent; see the cover state");
}

TEST(ManagementQueuedResult, AnOpenInRainDuringTheHubsOwnOverrideDoesNotClaimANormalOpen) {
  const Action &action = ACTIONS[1];
  Fixture f(action);
  f.hub.get_device("ABC123")->own_rain_override_started_ms = esphome::millis();
  queue_reply(f.radio, build_status_response(f.hub.node_id_));
  queue_reply(f.radio, build_status_response(f.hub.node_id_));
  f.call(action);

  f.run_queue();

  EXPECT_EQ(f.radio.get_sent_data().size(), 2u);
  EXPECT_EQ(f.only_event().at("message"),
            "open in rain: the hub's rain override was still running, so the rain override opened it to 50 % for "
            "15 minutes");
}

TEST(ManagementQueuedResult, ARainOverrideMoveTheWindowNeverClosedIsNotReportedAsOpened) {
  const Action &action = ACTIONS[1];
  Fixture f(action);
  f.call(action);
  queue_reply(f.radio, build_limited_status_response(f.hub.node_id_));
  queue_reply(f.radio, build_status_response(f.hub.node_id_));
  queue_reply(f.radio, build_challenge_request(f.hub.get_device("ABC123")->node_id, f.hub.node_id_));

  f.run_queue();

  EXPECT_EQ(f.only_event().at("success"), "true");
  EXPECT_EQ(f.only_event().at("verified"), "false");
  EXPECT_EQ(f.only_event().at("message"),
            "open in rain: the window kept to its rain limit on the normal open, so the rain override was sent for "
            "15 minutes; the window received the move to 50 % but never closed the exchange; see the cover state");
}

TEST(ManagementQueuedResult, AWindowThatKeptToItsLimitOnTheRainAllowanceGetsNoMoveAndReportsTheLimit) {
  const Action &action = ACTIONS[1];
  Fixture f(action);
  queue_reply(f.radio, build_limited_status_response(f.hub.node_id_));
  queue_reply(f.radio, build_limited_status_response(f.hub.node_id_));
  queue_reply(f.radio, build_status_response(f.hub.node_id_));
  f.call(action);

  f.run_queue();

  EXPECT_EQ(f.radio.get_sent_data().size(), 2u) << "no move follows an allowance the window did not take";
  EXPECT_EQ(f.only_event().at("success"), "false");
  EXPECT_EQ(f.only_event().at("result_code"), "48");
  EXPECT_EQ(f.only_event().at("message").find("open in rain: the device kept to its limit"), 0u)
      << f.only_event().at("message");
}

TEST(ManagementQueuedResult, AWindowThatTookTheAllowanceAndKeptToItsLimitOnTheMoveReportsTheLimit) {
  const Action &action = ACTIONS[1];
  Fixture f(action);
  queue_reply(f.radio, build_limited_status_response(f.hub.node_id_));
  queue_reply(f.radio, build_status_response(f.hub.node_id_));
  queue_reply(f.radio, build_limited_status_response(f.hub.node_id_));
  f.call(action);

  f.run_queue();

  EXPECT_EQ(f.radio.get_sent_data().size(), 3u);
  EXPECT_EQ(f.only_event().at("success"), "false");
  EXPECT_EQ(f.only_event().at("result_code"), "48");
}

TEST(ManagementQueuedResult, AFavoriteWriteAnsweredWithCodeNineIsStillTaken) {
  // Only the reply to an EXECUTE ends a command as limited; a stored-position write keeps its own acknowledgement.
  for (const Action &action : {ACTIONS[3], ACTIONS[4]}) {
    SCOPED_TRACE(action.name);
    Fixture f(action);
    queue_reply(f.radio, build_limited_status_response(f.hub.node_id_));
    f.call(action);

    f.run_queue();

    EXPECT_EQ(f.only_event().at("success"), "true");
    EXPECT_EQ(f.only_event().count("result_code"), 0u);
  }
}

TEST(ManagementQueuedResult, ACommandTheDeviceNeverAnsweredPublishesOneFailureSayingSo) {
  for (const Action &action : ACTIONS) {
    SCOPED_TRACE(action.name);
    Fixture f(action);  // no reply queued
    f.call(action);

    f.run_queue();

    const HubEventFields &event = f.only_event();
    EXPECT_EQ(event.at("success"), "false");
    EXPECT_EQ(event.at("verified"), "false");
    EXPECT_EQ(event.at("message"), std::string(action.subject) + ": no answer from the device" + action.note);
    EXPECT_EQ(event.count("result_code"), 0u);
  }
}

TEST(ManagementQueuedResult, ACommandTheDeviceChallengedAndNeverClosedIsDeliveredButNotVerified) {
  for (const Action &action : ACTIONS) {
    // The commands that are an EXECUTE; a stored-position write that is never closed counts as unanswered, and the rain
    // override's allowance must be closed (the next test).
    if (std::string(action.name) != "force_open_device" && std::string(action.name) != "set_position_automatic")
      continue;
    SCOPED_TRACE(action.name);
    Fixture f(action);
    f.call(action);
    queue_reply(f.radio, build_challenge_request(f.hub.get_device("ABC123")->node_id, f.hub.node_id_));

    f.run_queue();

    const HubEventFields &event = f.only_event();
    EXPECT_EQ(event.at("success"), "true");
    EXPECT_EQ(event.at("verified"), "false");
    EXPECT_NE(event.at("message").find(std::string(action.subject) + ": the device received the command"),
              std::string::npos)
        << event.at("message");
  }
}

TEST(ManagementQueuedResult, AWindowThatNeverClosedTheRainAllowanceIsNotReportedAsDelivered) {
  // No move follows an allowance the window did not close, so the action cannot say the window opened.
  const Action &action = ACTIONS[1];
  Fixture f(action);
  f.call(action);
  queue_reply(f.radio, build_limited_status_response(f.hub.node_id_));
  queue_reply(f.radio, build_challenge_request(f.hub.get_device("ABC123")->node_id, f.hub.node_id_));

  f.run_queue();

  EXPECT_EQ(f.only_event().at("success"), "false");
  EXPECT_EQ(f.only_event().at("message"), "open in rain: no answer from the device; the rain override was sent");
}

TEST(ManagementQueuedResult, AWindowThatTookTheAllowanceButRefusesTheMoveReportsItsRefusal) {
  const Action &action = ACTIONS[1];
  Fixture f(action);
  queue_reply(f.radio, build_limited_status_response(f.hub.node_id_));
  queue_reply(f.radio, build_status_response(f.hub.node_id_));
  queue_reply(f.radio, build_error_response(f.hub.node_id_, RESULT_NO_EXECUTION));
  f.call(action);

  f.run_queue();

  EXPECT_EQ(f.only_event().at("success"), "false");
  EXPECT_EQ(f.only_event().at("result_code"), "09");
  EXPECT_NE(f.only_event().at("message").find("; the rain override was sent"), std::string::npos)
      << f.only_event().at("message");
}

TEST(ManagementQueuedResult, ACommandTheHubCouldNotSendPublishesOneFailureSayingNothingWentOut) {
  for (const Action &action : ACTIONS) {
    SCOPED_TRACE(action.name);
    Fixture f(action);
    f.call(action);
    f.hub.initialized_ = false;  // the hub is no longer set up when the operation comes up

    f.run_queue();

    const HubEventFields &event = f.only_event();
    EXPECT_EQ(event.at("success"), "false");
    EXPECT_EQ(event.at("message").find(std::string(action.subject) + ": not sent"), 0u) << event.at("message");
    EXPECT_TRUE(f.radio.get_sent_data().empty());
  }
}

TEST(ManagementQueuedResult, ADeviceRemovedBeforeItsOperationRanStillGetsOneResultSayingNothingWentOut) {
  for (const Action &action : ACTIONS) {
    SCOPED_TRACE(action.name);
    Fixture f(action);
    f.call(action);
    f.hub.get_device("ABC123")->registered_by_pairing = true;
    ASSERT_TRUE(f.hub.registry_.remove_registered_by_pairing("ABC123"));

    f.run_queue();

    const HubEventFields &event = f.only_event();
    EXPECT_EQ(event.at("success"), "false");
    EXPECT_EQ(event.at("message").find(std::string(action.subject) + ": not sent"), 0u) << event.at("message");
    EXPECT_TRUE(f.radio.get_sent_data().empty());
  }
}

TEST(ManagementQueuedResult, AFavoriteWriteTheDeviceChallengedAndNeverClosedIsReportedAsUnanswered) {
  // A stored-position write needs the device's reply; a challenge alone does not say the position was stored.
  for (const Action &action : {ACTIONS[3], ACTIONS[4]}) {
    SCOPED_TRACE(action.name);
    Fixture f(action);
    f.call(action);
    queue_reply(f.radio, build_challenge_request(f.hub.get_device("ABC123")->node_id, f.hub.node_id_));

    f.run_queue();

    EXPECT_EQ(f.only_event().at("success"), "false");
    EXPECT_EQ(f.only_event().at("message"), std::string(action.subject) + ": no answer from the device");
  }
}

TEST(ManagementQueuedResult, AnOperationThatLeftTheQueueWithoutRunningStillAnswersOnce) {
  for (const Action &action : ACTIONS) {
    SCOPED_TRACE(action.name);
    Fixture f(action);
    const uint32_t ticket = f.call(action).awaiting_ticket;

    for (const auto &callback : f.hub.cover_operation_report_callbacks_)
      callback({.ticket = ticket, .outcome = CoverOperationOutcome::DROPPED});

    const HubEventFields &event = f.only_event();
    EXPECT_EQ(event.at("success"), "false");
    EXPECT_EQ(event.at("message"),
              std::string(action.subject) + ": not run; the command left the queue before it was sent");
  }
}

TEST(ManagementQueuedResult, EveryCallPublishesExactlyOneResult) {
  const Action &action = ACTIONS[0];
  Fixture f(action);
  queue_reply(f.radio, build_status_response(f.hub.node_id_));
  const uint32_t ticket = f.call(action).awaiting_ticket;
  f.run_queue();
  ASSERT_EQ(f.listener.received.size(), 1u);

  // A second report for the same ticket (and one for a ticket nobody awaits) adds nothing.
  for (const auto &callback : f.hub.cover_operation_report_callbacks_) {
    callback({.ticket = ticket, .outcome = CoverOperationOutcome::NO_ANSWER});
    callback({.ticket = ticket + 1000, .outcome = CoverOperationOutcome::TAKEN});
  }
  EXPECT_EQ(f.listener.received.size(), 1u);
}

TEST(ManagementQueuedResult, ARefusalBeforeAnythingIsQueuedIsPublishedAtOnce) {
  const Action &action = ACTIONS[0];
  Fixture f(action);

  const ManagementActionResult unknown_device = f.hub.management_actions_.run("force_open_device", {"123456"});
  EXPECT_EQ(unknown_device.awaiting_ticket, 0u);
  ASSERT_EQ(f.listener.received.size(), 1u);
  EXPECT_EQ(f.listener.received.back().fields.at("message"), "device is not registered on this hub");

  test::set_kind(*f.hub.get_device("ABC123"), DeviceType::LIGHT);
  f.hub.management_actions_.run("set_favorite_position", {"ABC123", "40"});
  f.hub.management_actions_.run("set_position_automatic", {"ABC123", "101"});
  EXPECT_EQ(f.listener.received.size(), 3u) << "one result per call";
  EXPECT_TRUE(f.hub.op_queue_.empty());
  f.run_queue();
  EXPECT_EQ(f.listener.received.size(), 3u) << "nothing follows a refusal";
}

TEST(ManagementQueuedResult, TwoQueuedActionsEachGetTheirOwnResultInTheOrderTheyRan) {
  Fixture f(ACTIONS[0]);
  queue_reply(f.radio, build_error_response(f.hub.node_id_, RESULT_NO_EXECUTION));
  queue_reply(f.radio, build_status_response(f.hub.node_id_));
  f.call(ACTIONS[0]);
  f.call(ACTIONS[4]);

  f.run_queue();

  ASSERT_EQ(f.listener.received.size(), 2u);
  EXPECT_EQ(f.listener.received[0].fields.at("action"), "force_open_device");
  EXPECT_EQ(f.listener.received[0].fields.at("success"), "false");
  EXPECT_EQ(f.listener.received[1].fields.at("action"), "clear_favorite_position");
  EXPECT_EQ(f.listener.received[1].fields.at("success"), "true");
}

TEST(ManagementQueuedResult, ACoverEntitysQueuedCommandPublishesNothing) {
  Fixture f(ACTIONS[0]);
  queue_reply(f.radio, build_status_response(f.hub.node_id_));
  EXPECT_NE(f.hub.queue_device_command("ABC123", CoverCommand::STOP), 0u);

  f.run_queue();

  EXPECT_TRUE(f.listener.received.empty()) << "no action awaits its ticket";
}
