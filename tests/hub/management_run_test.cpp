/// @file management_run_test.cpp
/// @brief ManagementActions::run(): the one way in for every action, and the one place a result is published.

#include "hub_events.h"
#include "management_actions.h"

#include "exchange_fixture.h"
#include "log_capture.h"
#include "management_test_fixture.h"
#include "recording_event_listener.h"

#include <gtest/gtest.h>

#include <set>
#include <string>

using namespace esphome::home_io_control;
using namespace management_test;

TEST(ManagementRun, TheTableListsEveryActionOnceWithItsArguments) {
  TestableManagementComponent component;
  const auto &rows = component.management_actions_.actions();

  std::set<std::string> names;
  for (const auto &row : rows)
    names.insert(row.name);
  EXPECT_EQ(names.size(), rows.size()) << "action names are unique";
  EXPECT_EQ(rows.size(), 20u);

  const auto row_of = [&rows](const char *name) -> const ManagementActionRow & {
    for (const auto &row : rows) {
      if (std::string(row.name) == name)
        return row;
    }
    ADD_FAILURE() << "no row " << name;
    return rows.front();
  };
  const auto arg_names_of = [&row_of](const char *name) {
    const ManagementActionRow &row = row_of(name);
    return std::vector<std::string>(row.arg_names.begin(), row.arg_names.end());
  };
  EXPECT_EQ(arg_names_of("rename_device"), (std::vector<std::string>{"device_id", "new_name"}));
  EXPECT_TRUE(arg_names_of("scan_paired_devices").empty());
  EXPECT_EQ(arg_names_of("oneway_set_sequence"),
            (std::vector<std::string>{"controller_id", "sequence", "allow_lower"}));
  EXPECT_EQ(arg_names_of("oneway_set_position_and_tilt"),
            (std::vector<std::string>{"controller_id", "position", "tilt"}));
  EXPECT_EQ(arg_names_of("set_position_automatic"), (std::vector<std::string>{"device_id", "position"}));
  EXPECT_EQ(arg_names_of("set_favorite_position"), (std::vector<std::string>{"device_id", "position"}));
  EXPECT_EQ(arg_names_of("clear_favorite_position"), (std::vector<std::string>{"device_id"}));
  EXPECT_EQ(arg_names_of("open_in_rain_device"), (std::vector<std::string>{"device_id"}))
      << "the action takes no duration and no position";
  EXPECT_EQ(arg_names_of("set_away_from_until"), (std::vector<std::string>{"device_id", "from", "until"}))
      << "an empty start is the hub's time";
  EXPECT_EQ(arg_names_of("probe_sweep"), (std::vector<std::string>{"device_id", "probe", "first_index", "last_index"}));
  for (const auto &row : rows)
    EXPECT_EQ(row.probe_only, std::string(row.name).starts_with("probe_")) << row.name;
}

TEST(ManagementRun, RunReturnsTheResultOfTheOperationAndPublishesItOnce) {
  TestableManagementComponent component;
  MockRadio radio;
  setup_component(component, radio);
  test::RecordingEventListener listener;
  component.hub_events_.add_listener(listener);

  const ManagementActionResult direct = component.management_actions_.rename_device("123456", "Patio");
  EXPECT_TRUE(listener.received.empty()) << "an operation called directly publishes nothing";

  const ManagementActionResult via_run = component.management_actions_.run("rename_device", {"123456", "Patio"});

  EXPECT_EQ(via_run.message, direct.message);
  EXPECT_EQ(via_run.action, "rename_device");
  EXPECT_EQ(via_run.requested_name, direct.requested_name);
  ASSERT_EQ(listener.received.size(), 1u);
  EXPECT_EQ(listener.received.front().kind, HubEventKind::ACTION_RESULT);
  EXPECT_EQ(listener.received.front().fields.at("message"), "device is not registered on this hub");
}

TEST(ManagementRun, EveryRowRunsAndPublishesExactlyOneResult) {
  TestableManagementComponent component;  // not initialised: every operation refuses before any radio work
  component.set_diagnostic_probes_enabled(true);
  test::RecordingEventListener listener;
  component.hub_events_.add_listener(listener);

  for (const auto &row : component.management_actions_.actions()) {
    SCOPED_TRACE(row.name);
    listener.received.clear();
    const ManagementArgs args = refused_arguments(row);

    const ManagementActionResult result = component.management_actions_.run(row.name, args);

    EXPECT_EQ(result.action, row.name);
    EXPECT_FALSE(result.success);
    ASSERT_EQ(listener.received.size(), 1u);
    EXPECT_EQ(listener.received.front().fields.at("action"), row.name);
  }
}

TEST(ManagementRun, AnUnknownNameIsAFailedResultThatIsPublished) {
  TestableManagementComponent component;
  test::RecordingEventListener listener;
  component.hub_events_.add_listener(listener);

  const ManagementActionResult result = component.management_actions_.run("no_such_action", {"x"});

  EXPECT_FALSE(result.success);
  EXPECT_EQ(result.action, "no_such_action");
  EXPECT_EQ(result.message, "unknown management action");
  ASSERT_EQ(listener.received.size(), 1u);
  EXPECT_EQ(listener.received.front().fields.at("success"), "false");
}

TEST(ManagementRun, AWrongArgumentCountIsRefusedBeforeTheOperationRuns) {
  TestableManagementComponent component;
  MockRadio radio;
  setup_component(component, radio);

  const ManagementActionResult too_few = component.management_actions_.run("rename_device", {"ABC123"});
  const ManagementActionResult too_many = component.management_actions_.run("identify_device", {"ABC123", "3"});
  const ManagementActionResult none = component.management_actions_.run("scan_paired_devices", {"extra"});

  EXPECT_FALSE(too_few.success);
  EXPECT_EQ(too_few.message, "action rename_device takes 2 arguments, got 1");
  EXPECT_EQ(too_few.device_id, "ABC123");
  EXPECT_FALSE(too_many.success);
  EXPECT_EQ(too_many.message, "action identify_device takes 1 arguments, got 2");
  EXPECT_FALSE(none.success);
  EXPECT_TRUE(radio.get_sent_data().empty()) << "a refused call sends nothing";
}

TEST(ManagementRun, AProbeActionWithoutDiagnosticProbesIsRefusedWithTheProbeFieldsBeforeAnyRadioWork) {
  TestableManagementComponent component;
  MockRadio radio;
  setup_component(component, radio);
  test::RecordingEventListener listener;
  component.hub_events_.add_listener(listener);

  const ManagementActionResult result =
      component.management_actions_.run("probe_device", {"abc123", "private_fn", "0x06"});

  EXPECT_FALSE(result.success);
  EXPECT_EQ(result.message, "diagnostic probes are not enabled; set diagnostic_probes: true in YAML");
  EXPECT_TRUE(radio.get_sent_data().empty());
  ASSERT_EQ(listener.received.size(), 1u);
  const HubEventFields &fields = listener.received.front().fields;
  EXPECT_EQ(fields.at("action"), "probe_device");
  EXPECT_EQ(fields.at("device_id"), "ABC123") << "the ID is normalised, as for every other result";
  EXPECT_EQ(fields.at("probe"), "private_fn");
  EXPECT_EQ(fields.at("index"), "0x06");
  EXPECT_EQ(fields.at("success"), "false");
  EXPECT_EQ(fields.at("message"), result.message);
}

TEST(ManagementRun, AProbeSweepWithoutDiagnosticProbesIsRefusedBeforeAnyRadioWork) {
  TestableManagementComponent component;
  MockRadio radio;
  setup_component(component, radio);

  const ManagementActionResult result =
      component.management_actions_.run("probe_sweep", {"ABC123", "private_fn", "0x00", "0x02"});

  EXPECT_FALSE(result.success);
  EXPECT_NE(result.message.find("diagnostic probes are not enabled"), std::string::npos);
  EXPECT_EQ(result.probe_name, "private_fn");
  EXPECT_TRUE(radio.get_sent_data().empty());
}

TEST(ManagementRun, EveryActionStartedWhileTheHubIsInARadioExchangeIsRefusedWithAFailedPublishedResult) {
  TestableManagementComponent component;
  MockRadio radio;
  setup_component(component, radio);
  component.set_diagnostic_probes_enabled(true);
  test::RecordingEventListener listener;
  component.hub_events_.add_listener(listener);
  component.busy_ = true;  // as inside a queued operation's exchange or a pairing attempt

  for (const auto &row : component.management_actions_.actions()) {
    SCOPED_TRACE(row.name);
    listener.received.clear();
    ManagementArgs args(row.arg_names.size(), "1");
    if (!args.empty())
      args[0] = "ABC123";

    const ManagementActionResult result = component.management_actions_.run(row.name, args);

    EXPECT_FALSE(result.success);
    EXPECT_EQ(result.message, ManagementActions::RADIO_BUSY_MESSAGE);
    ASSERT_EQ(listener.received.size(), 1u) << "a refused action still publishes its result";
    EXPECT_EQ(listener.received.front().fields.at("action"), row.name);
  }
  EXPECT_TRUE(radio.get_tx_configs().empty());
}

// An ESPHome automation can run synchronously inside a radio exchange (a `logger:` `on_message:` trigger fires from the
// log lines the exchange writes). An action it starts must not open a second exchange inside the first (ADR 0013).
TEST(ManagementRun, AnActionStartedFromInsideAnotherActionsRadioExchangeIsRefusedAndSendsNothing) {
  TestableManagementComponent component;
  MockRadio radio;
  setup_component(component, radio);
  test::RecordingEventListener listener;
  component.hub_events_.add_listener(listener);
  bool started = false;
  size_t sent_before_nested = 0;
  size_t sent_after_nested = 0;
  radio.set_on_send([&] {
    if (started)
      return;
    started = true;
    sent_before_nested = radio.get_tx_configs().size();
    component.run_management_action("identify_device", {"ABC123"});
    sent_after_nested = radio.get_tx_configs().size();
  });

  const ManagementActionResult outer = component.management_actions_.run("identify_device", {"ABC123"});

  ASSERT_TRUE(started) << "the outer action sends a request";
  EXPECT_EQ(sent_after_nested, sent_before_nested) << "the nested action sent inside the outer exchange";
  ASSERT_EQ(listener.received.size(), 2u);
  EXPECT_EQ(listener.received[0].fields.at("message"), ManagementActions::RADIO_BUSY_MESSAGE)
      << "the nested action is refused first";
  EXPECT_EQ(listener.received[1].fields.at("message"), outer.message);
  EXPECT_NE(outer.message, ManagementActions::RADIO_BUSY_MESSAGE) << "the outer action runs as usual";
}

// `on_action_result:` runs at the end of run(), after the operation's radio work: an action it starts runs normally.
TEST(ManagementRun, AnActionStartedFromAnActionResultRunsAfterTheFirstHasFinished) {
  TestableManagementComponent component;
  MockRadio radio;
  setup_component(component, radio);
  test::RecordingEventListener listener;
  component.hub_events_.add_listener(listener);
  struct ChainOnce : HubEventListener {
    TestableManagementComponent *component{nullptr};
    size_t sent_before{0};
    size_t sent_after{0};
    MockRadio *radio{nullptr};
    bool done{false};
    [[nodiscard]] bool wants(HubEventKind kind) const override { return kind == HubEventKind::ACTION_RESULT; }
    void on_event(HubEventKind /*kind*/, const HubEventFields & /*fields*/) override {
      if (this->done)
        return;
      this->done = true;
      this->sent_before = this->radio->get_tx_configs().size();
      this->component->run_management_action("identify_device", {"ABC123"});
      this->sent_after = this->radio->get_tx_configs().size();
    }
  } chain;
  chain.component = &component;
  chain.radio = &radio;
  component.hub_events_.add_listener(chain);

  component.management_actions_.run("identify_device", {"ABC123"});

  ASSERT_TRUE(chain.done);
  EXPECT_GT(chain.sent_after, chain.sent_before) << "the chained action talks to the device";
  ASSERT_EQ(listener.received.size(), 2u);
  EXPECT_NE(listener.received[0].fields.at("message"), ManagementActions::RADIO_BUSY_MESSAGE);
  EXPECT_NE(listener.received[1].fields.at("message"), ManagementActions::RADIO_BUSY_MESSAGE);
}

// No refusal and no failed operation leaves the hub refusing later actions: the next action talks to its device.
TEST(ManagementRun, AnActionAfterARefusedOneAndAFailedOneRunsNormally) {
  TestableManagementComponent component;
  MockRadio radio;
  setup_component(component, radio);
  test::RecordingEventListener listener;
  component.hub_events_.add_listener(listener);

  component.busy_ = true;
  component.management_actions_.run("identify_device", {"ABC123"});
  component.busy_ = false;
  component.management_actions_.run("identify_device", {"123456"});           // no such device: the operation fails
  component.management_actions_.run("identify_device", {"ABC123", "extra"});  // wrong argument count
  ASSERT_TRUE(radio.get_tx_configs().empty());

  component.management_actions_.run("identify_device", {"ABC123"});

  EXPECT_FALSE(radio.get_tx_configs().empty()) << "the last action talks to the device";
  ASSERT_EQ(listener.received.size(), 4u);
  EXPECT_EQ(listener.received[0].fields.at("message"), ManagementActions::RADIO_BUSY_MESSAGE);
  for (size_t i = 1; i < listener.received.size(); ++i)
    EXPECT_NE(listener.received[i].fields.at("message"), ManagementActions::RADIO_BUSY_MESSAGE) << "result " << i;
}

// The hub answers a device's status report from its receive path, outside any operation: the challenge it sends, the
// wait for the answer and the three acknowledgements are radio work an automation fired by their log lines must not
// start an action inside.
TEST(ManagementRun, AnActionStartedWhileTheHubAnswersADevicesStatusReportIsRefusedAndTheAnswerCompletes) {
  TestableManagementComponent component;
  exchange_test::RespondOnChallengeMockRadio radio;
  setup_component(component, radio);
  test::RecordingEventListener listener;
  component.hub_events_.add_listener(listener);
  const uint8_t device[NODE_ID_SIZE] = {0xAB, 0xC1, 0x23};
  const IoFrame report = exchange_test::build_status_update_from_device(device, component.node_id_);
  radio.arm(report, component.system_key_, /*valid=*/true);
  int started = 0;
  size_t nested_sent = 0;
  bool nesting = false;
  radio.set_on_send([&] {
    if (nesting)
      return;
    nesting = true;
    ++started;
    const size_t before = radio.get_tx_configs().size();
    component.run_management_action("identify_device", {"ABC123"});
    nested_sent += radio.get_tx_configs().size() - before;
    nesting = false;
  });

  component.process_received_packet_(test::make_rx_packet(report));

  EXPECT_EQ(started, 4) << "an action is started at the challenge and at each of the three acknowledgements";
  EXPECT_EQ(nested_sent, 0u) << "an action sent inside the hub's answer";
  EXPECT_EQ(radio.get_tx_configs().size(), 4u) << "the answer itself completes";
  ASSERT_EQ(listener.received.size(), 4u);
  for (const auto &event : listener.received)
    EXPECT_EQ(event.fields.at("message"), ManagementActions::RADIO_BUSY_MESSAGE);
}

/// How the hub's answer to a status report ends in AHubThatAnsweredAStatusReportRunsTheNextAction.
enum class StatusAnswerEnding : uint8_t { VERIFIED, WRONG_ANSWER, NO_ANSWER, CHALLENGE_NOT_SENT, ACKS_NOT_SENT };

class StatusAnswerEndings : public ::testing::TestWithParam<StatusAnswerEnding> {};

// However the answer to a status report ends, the hub is not left busy: the next action talks to its device.
TEST_P(StatusAnswerEndings, AHubThatAnsweredAStatusReportRunsTheNextAction) {
  TestableManagementComponent component;
  exchange_test::RespondOnChallengeMockRadio radio;
  setup_component(component, radio);
  test::RecordingEventListener listener;
  component.hub_events_.add_listener(listener);
  const uint8_t device[NODE_ID_SIZE] = {0xAB, 0xC1, 0x23};
  const IoFrame report = exchange_test::build_status_update_from_device(device, component.node_id_);
  switch (GetParam()) {
    case StatusAnswerEnding::VERIFIED:
      radio.arm(report, component.system_key_, /*valid=*/true);
      break;
    case StatusAnswerEnding::WRONG_ANSWER:
      radio.arm(report, component.system_key_, /*valid=*/false);
      break;
    case StatusAnswerEnding::NO_ANSWER:
      break;
    case StatusAnswerEnding::CHALLENGE_NOT_SENT:
      radio.queue_tx_result(false);
      break;
    case StatusAnswerEnding::ACKS_NOT_SENT:
      radio.arm(report, component.system_key_, /*valid=*/true);
      radio.queue_tx_result(true);
      for (int ack = 0; ack < 3; ++ack)
        radio.queue_tx_result(false);
      break;
  }

  component.process_received_packet_(test::make_rx_packet(report));
  const size_t sent_by_answer = radio.get_tx_configs().size();
  component.management_actions_.run("identify_device", {"ABC123"});

  EXPECT_GT(radio.get_tx_configs().size(), sent_by_answer) << "the next action talks to the device";
  ASSERT_EQ(listener.received.size(), 1u);
  EXPECT_NE(listener.received.front().fields.at("message"), ManagementActions::RADIO_BUSY_MESSAGE);
}

INSTANTIATE_TEST_SUITE_P(ManagementRun, StatusAnswerEndings,
                         ::testing::Values(StatusAnswerEnding::VERIFIED, StatusAnswerEnding::WRONG_ANSWER,
                                           StatusAnswerEnding::NO_ANSWER, StatusAnswerEnding::CHALLENGE_NOT_SENT,
                                           StatusAnswerEnding::ACKS_NOT_SENT));

// A 1W burst holds the hub busy for all its copies and sends each through the same transmit as the status-report
// answer: a copy that has gone out, or failed to, leaves the burst's busy state as it was, and a send outside any
// busy work leaves the hub idle.
TEST(ManagementRun, ASendInsideBusyWorkKeepsTheHubBusyAndASendOutsideLeavesItIdle) {
  TestableManagementComponent component;
  MockRadio radio;
  setup_component(component, radio);
  test::RecordingEventListener listener;
  component.hub_events_.add_listener(listener);
  const uint8_t device[NODE_ID_SIZE] = {0xAB, 0xC1, 0x23};
  const IoFrame frame = exchange_test::build_status_update_from_device(device, component.node_id_);

  component.busy_ = true;  // as a 1W burst holds it
  radio.queue_tx_result(true);
  radio.queue_tx_result(false);
  component.transmit_frame_(frame, FREQ_CH2, SHORT_PREAMBLE);
  component.transmit_frame_(frame, FREQ_CH2, SHORT_PREAMBLE);
  component.run_management_action("identify_device", {"ABC123"});
  ASSERT_EQ(listener.received.size(), 1u);
  EXPECT_EQ(listener.received.front().fields.at("message"), ManagementActions::RADIO_BUSY_MESSAGE)
      << "an action between two copies of a burst is refused";

  component.busy_ = false;
  radio.queue_tx_result(false);
  EXPECT_FALSE(component.transmit_frame_(frame, FREQ_CH2, SHORT_PREAMBLE));
  const size_t sent_before = radio.get_tx_configs().size();
  component.run_management_action("identify_device", {"ABC123"});
  EXPECT_GT(radio.get_tx_configs().size(), sent_before) << "a failed send leaves the hub idle";
}

// The key-extraction responder listens for its peer in slices from loop(), outside any operation: an action started
// from inside a slice is refused.
TEST(ManagementRun, AnActionStartedWhileTheKeyExtractionResponderListensIsRefused) {
  esphome::test_clock::ManualClock clock;
  TestableManagementComponent component;
  MockRadio radio;
  setup_component(component, radio);
  test::RecordingEventListener listener;
  component.hub_events_.add_listener(listener);
  component.key_extraction_.key_extraction_ctx_.state = pairing_responder::ResponderState::SENT_CHALLENGE;
  component.key_extraction_.key_extraction_hold_deadline_ms_ = esphome::millis() + 5000;
  ASSERT_FALSE(component.key_extraction_.in_session_hold()) << "outside the session window the responder listens";
  const uint8_t other[NODE_ID_SIZE] = {0x12, 0x34, 0x56};
  radio.queue_rx(test::make_rx_packet(exchange_test::build_status_response(other, other)));
  bool delivered = false;
  size_t nested_sent = 0;
  radio.set_on_deliver([&] {
    if (delivered)
      return;
    delivered = true;
    const size_t before = radio.get_tx_configs().size();
    component.run_management_action("identify_device", {"ABC123"});
    nested_sent = radio.get_tx_configs().size() - before;
  });

  component.listen_for_key_extraction_peer_();

  ASSERT_TRUE(delivered) << "the listen slice hands the frame over";
  EXPECT_EQ(nested_sent, 0u) << "an action sent inside the listen slice";
  ASSERT_GE(listener.received.size(), 1u);
  EXPECT_EQ(listener.received.front().fields.at("message"), ManagementActions::RADIO_BUSY_MESSAGE);

  listener.received.clear();
  const size_t sent_before = radio.get_tx_configs().size();
  component.run_management_action("identify_device", {"ABC123"});
  EXPECT_GT(radio.get_tx_configs().size(), sent_before) << "after the slice the next action talks to the device";
  ASSERT_EQ(listener.received.size(), 1u);
  EXPECT_NE(listener.received.front().fields.at("message"), ManagementActions::RADIO_BUSY_MESSAGE);
}

TEST(ManagementRun, EveryResultIsLoggedOnceWhetherOrNotAListenerWantsIt) {
  TestableManagementComponent component;
  test::LogCapture log;

  component.management_actions_.run("rename_device", {"123456", "Patio"});

  EXPECT_EQ(log.count('W'), 1u);
}
