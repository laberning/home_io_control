/// @file hub_exchange_refusal_test.cpp
/// @brief The hub starts no exchange while other radio work runs (ADR 0141): the one refusal in send_and_receive_(),
/// what a refused exchange leaves behind, and why nothing reaches it in normal operation.

#include "heater_controller.h"
#include "hub_core.h"
#include "proto_commands.h"
#include "proto_frame.h"
#include "proto_heating.h"
#include "lr1121_firmware_decisions.h"
#include "radio_lr1121_firmware_updater.h"

#include "exchange_fixture.h"
#include "log_capture.h"
#include "management_test_fixture.h"
#include "stubs/radio_test_common.h"
#include "stubs/scripted_spi.h"

#include <gtest/gtest.h>

#include <string>

using namespace esphome::home_io_control;
using namespace management_test;

namespace {

class RefusalHub : public TestableManagementComponent {
 public:
  using IOHomeControlComponent::exchange_and_record_;
  using IOHomeControlComponent::RequestOptions;
  using IOHomeControlComponent::RequestResult;
  using IOHomeControlComponent::send_and_receive_;
  using IOHomeControlComponent::poll_policy_;
  using IOHomeControlComponent::lr1121_firmware_update_;
  using IOHomeControlComponent::try_execute_operation_;
  using IOHomeControlComponent::process_pending_operation_;
};

/// A hub with a heater "ABC123" on a MockRadio.
struct Rig {
  RefusalHub hub;
  MockRadio radio;
  Rig() {
    setup_component(hub, radio);
    make_climate_device(hub);
  }

  /// A status read of the heater: the request every exchange of these tests asks for.
  IoFrame request() {
    IoFrame frame{};
    const IoDevice *dev = hub.registry_.get("ABC123");
    create_get_status(frame, hub.node_id_, dev->node_id, false);
    return frame;
  }
};

}  // namespace

TEST(HubExchangeRefusal, AnExchangeAskedForWhileTheHubIsBusyIsRefusedAndSendsNothing) {
  Rig rig;
  test::LogCapture log;
  rig.hub.busy_ = true;
  IoFrame response{};

  const ExchangeOutcome outcome = rig.hub.send_and_receive_(rig.request(), response, FREQ_CH2);

  EXPECT_EQ(outcome, ExchangeOutcome::REFUSED);
  EXPECT_TRUE(rig.radio.get_tx_configs().empty());
  EXPECT_TRUE(rig.hub.busy_) << "the work that holds the busy state keeps it";
  EXPECT_EQ(log.count('E'), 1u) << "one error line names the refusal as a fault of the hub";
  EXPECT_EQ(log.count('W'), 0u);
}

TEST(HubExchangeRefusal, AnExchangeAskedForInsideAnotherExchangeIsRefusedAndTheOuterOneEndsNormally) {
  Rig rig;
  bool asked = false;
  ExchangeOutcome inner = ExchangeOutcome::SUCCESS_WITH_RESPONSE;
  size_t sent_before_inner = 0;
  size_t sent_after_inner = 0;
  bool busy_inside = false;
  rig.radio.set_on_send([&] {
    if (asked)
      return;
    asked = true;
    busy_inside = rig.hub.busy_;
    IoFrame response{};
    sent_before_inner = rig.radio.get_tx_configs().size();
    inner = rig.hub.send_and_receive_(rig.request(), response, FREQ_CH2);
    sent_after_inner = rig.radio.get_tx_configs().size();
  });
  IoFrame response{};

  const ExchangeOutcome outer = rig.hub.send_and_receive_(rig.request(), response, FREQ_CH2);

  ASSERT_TRUE(asked);
  EXPECT_TRUE(busy_inside);
  EXPECT_EQ(inner, ExchangeOutcome::REFUSED);
  EXPECT_EQ(sent_after_inner, sent_before_inner) << "the nested exchange sent a frame";
  EXPECT_NE(outer, ExchangeOutcome::REFUSED);
  EXPECT_FALSE(rig.hub.busy_) << "the outer exchange leaves the hub idle";
}

TEST(HubExchangeRefusal, AnExchangeAskedForInsideAHubActionIsRefused) {
  Rig rig;
  bool asked = false;
  ExchangeOutcome inner = ExchangeOutcome::SUCCESS_WITH_RESPONSE;
  size_t nested_sent = 0;
  rig.radio.set_on_send([&] {
    if (asked)
      return;
    asked = true;
    IoFrame response{};
    const size_t before = rig.radio.get_tx_configs().size();
    inner = rig.hub.send_and_receive_(rig.request(), response, FREQ_CH2);
    nested_sent = rig.radio.get_tx_configs().size() - before;
  });

  rig.hub.management_actions_.run("identify_device", {"ABC123"});

  ASSERT_TRUE(asked) << "the action sends a request through the engine directly";
  EXPECT_EQ(inner, ExchangeOutcome::REFUSED);
  EXPECT_EQ(nested_sent, 0u);
  EXPECT_FALSE(rig.hub.radio_work_running()) << "the action is over";
}

// An action's own calls into the hub's exchange path (a rename's name read, a heating_control register write) are the
// action's work, not nested work.
TEST(HubExchangeRefusal, AHeatingControlActionStillRunsItsOwnExchange) {
  Rig rig;
  test::LogCapture log;

  const ManagementActionResult result =
      rig.hub.management_actions_.run("heating_control", {"ABC123", "set_comfort_setpoint", "20"});

  EXPECT_NE(result.message, ManagementActions::RADIO_BUSY_MESSAGE);
  EXPECT_FALSE(rig.radio.get_tx_configs().empty()) << "the write goes out";
  for (const auto &line : log.lines())
    EXPECT_EQ(line.format.find("refused"), std::string::npos) << line.format;
}

// The lifted state of an action's hub call ends with the call: the next action's own radio work is radio work again.
TEST(HubExchangeRefusal, AnExchangeInsideTheNextActionIsRefusedAfterAnActionsHubCall) {
  Rig rig;
  rig.hub.management_actions_.run("heating_control", {"ABC123", "set_comfort_setpoint", "20"});
  bool asked = false;
  ExchangeOutcome inner = ExchangeOutcome::SUCCESS_WITH_RESPONSE;
  rig.radio.set_on_send([&] {
    if (asked)
      return;
    asked = true;
    IoFrame response{};
    inner = rig.hub.send_and_receive_(rig.request(), response, FREQ_CH2);
  });

  rig.hub.management_actions_.run("identify_device", {"ABC123"});

  ASSERT_TRUE(asked);
  EXPECT_EQ(inner, ExchangeOutcome::REFUSED);
}

// Half of why no exchange is refused in normal operation: the loop starts a queued operation only while the hub is
// not busy, so it never opens one inside another exchange.
TEST(HubExchangeRefusal, TheLoopStartsNoQueuedOperationWhileTheHubIsBusy) {
  Rig rig;
  rig.hub.queue_request_device_status("ABC123");
  rig.hub.busy_ = true;

  rig.hub.loop();

  EXPECT_TRUE(rig.radio.get_tx_configs().empty()) << "nothing was sent while the hub was busy";

  rig.hub.busy_ = false;
  rig.hub.loop();

  EXPECT_FALSE(rig.radio.get_tx_configs().empty()) << "the operation stayed queued and goes out once the hub is idle";
}

// The other half: an action started in the middle of radio work is refused, so it cannot call into the hub's exchange
// path from inside an exchange. This is the case of an action's own hub call; an action started inside any exchange of
// the hub is ManagementRun.EveryActionStartedWhileTheHubIsInARadioExchangeIsRefusedWithAFailedPublishedResult.
TEST(HubExchangeRefusal, AnActionAskedForInsideAnActionsHubCallIsStillRefused) {
  Rig rig;
  bool asked = false;
  std::string nested_message;
  rig.radio.set_on_send([&] {
    if (asked)
      return;
    asked = true;
    nested_message = rig.hub.management_actions_.run("identify_device", {"ABC123"}).message;
  });

  rig.hub.management_actions_.run("heating_control", {"ABC123", "set_comfort_setpoint", "20"});

  ASSERT_TRUE(asked);
  EXPECT_EQ(nested_message, ManagementActions::RADIO_BUSY_MESSAGE);
}

TEST(HubExchangeRefusal, EveryEndingOfAnExchangeLeavesTheBusyStateAsItWas) {
  Rig rig;
  IoFrame response{};

  rig.hub.send_and_receive_(rig.request(), response, FREQ_CH2);  // nobody answers
  EXPECT_FALSE(rig.hub.busy_);

  rig.radio.queue_tx_result(false);  // the send itself fails
  rig.hub.send_and_receive_(rig.request(), response, FREQ_CH2);
  EXPECT_FALSE(rig.hub.busy_);
}

// The one place that handles a refused exchange: it ends as an exchange that got no reply, and counts nothing against
// the device. A heater read, a status poll and a command all see that same ending.
TEST(HubExchangeRefusal, ARefusedExchangeEndsAsAFailedOneAndCountsNothingAgainstTheDevice) {
  Rig rig;
  const test::LogCapture log;
  rig.hub.busy_ = true;
  IoFrame response{};
  const IoDevice *dev = rig.hub.registry_.get("ABC123");
  const uint16_t timeouts_before = dev->exchange_timeout_count;
  const uint16_t attempts_before = dev->exchange_attempt_count;
  const uint16_t unconfirmed_before = dev->exchange_unconfirmed_count;

  const auto result = rig.hub.exchange_and_record_("ABC123", rig.request(), response, {true, 1000, 3});

  EXPECT_EQ(result, RefusalHub::RequestResult::FAILED);
  EXPECT_EQ(log.count('E'), 1u) << "the refusal is logged once, where it is made";
  EXPECT_EQ(dev->exchange_timeout_count, timeouts_before);
  EXPECT_EQ(dev->exchange_attempt_count, attempts_before);
  EXPECT_EQ(dev->exchange_unconfirmed_count, unconfirmed_before);
  EXPECT_EQ(rig.hub.poll_policy_.get_status_poll_failures("ABC123"), 0u) << "no poll backoff for a device never asked";
  EXPECT_EQ(rig.hub.poll_policy_.get_auth_poll_failures("ABC123"), 0u);
  EXPECT_TRUE(rig.radio.get_tx_configs().empty());
}

TEST(HubExchangeRefusal, ACommandWhoseFrameCannotBeBuiltLeavesTheEarlierWindowAsItWas) {
  // Nothing goes out, so the window and marks of the earlier command stay as they were.
  Rig rig;
  test::set_kind(*rig.hub.get_device("ABC123"), DeviceType::ROLLER_SHUTTER);
  rig.hub.poll_policy_.begin_tracking("ABC123", 3000, esphome::millis());
  rig.hub.poll_policy_.mark_stop_settle("ABC123");
  const uint32_t deadline = rig.hub.poll_policy_.get_poll_deadline("ABC123");
  const uint32_t next_update = rig.hub.poll_policy_.get_next_update("ABC123");

  const CommandAnswer answer = rig.hub.try_execute_operation_(
      "ABC123", {"test command", false}, [](const IoDevice &) { return true; }, "any",
      [](IoFrame &, const IoDevice &) { return false; });

  EXPECT_FALSE(answer.accepted());
  EXPECT_TRUE(rig.radio.get_tx_configs().empty());
  EXPECT_EQ(rig.hub.poll_policy_.get_poll_deadline("ABC123"), deadline) << "the earlier window is still open";
  EXPECT_EQ(rig.hub.poll_policy_.get_next_update("ABC123"), next_update);
  EXPECT_TRUE(rig.hub.poll_policy_.take_stop_settle("ABC123")) << "its marks are still there";
}

// A command the hub does not send ends as NOT_STARTED, whatever kept it back, and is logged once.
TEST(HubExchangeRefusal, ACommandAGuardRejectsEndsAsNotStartedWithOneWarning) {
  Rig rig;
  const test::LogCapture log;

  const CommandAnswer answer = rig.hub.try_execute_operation_(
      "ABC123", {"test command", false}, [](const IoDevice &) { return false; }, "any",
      [](IoFrame &, const IoDevice &) { return true; });

  EXPECT_EQ(answer.kind, CommandAnswer::Kind::NOT_STARTED);
  EXPECT_EQ(log.count('W'), 1u) << "the rejection line";
  EXPECT_TRUE(rig.radio.get_tx_configs().empty());
}

TEST(HubExchangeRefusal, ACommandWhoseFrameCannotBeBuiltEndsAsNotStartedWithOneWarning) {
  Rig rig;
  const test::LogCapture log(true);

  const CommandAnswer answer = rig.hub.try_execute_operation_(
      "ABC123", {"test command", false}, [](const IoDevice &) { return true; }, "any",
      [](IoFrame &, const IoDevice &) { return false; });

  EXPECT_EQ(answer.kind, CommandAnswer::Kind::NOT_STARTED);
  ASSERT_EQ(log.count('W'), 1u);
  for (const auto &line : log.lines()) {
    if (line.level == 'W') {
      EXPECT_NE(line.text.find("ABC123"), std::string::npos) << line.text;
      EXPECT_NE(line.text.find("test command"), std::string::npos) << line.text;
      EXPECT_NE(line.text.find("could not be built"), std::string::npos) << line.text;
    }
  }
}

TEST(HubExchangeRefusal, ACommandForAnUnknownDeviceOrAnUnreadyHubEndsAsNotStarted) {
  Rig rig;
  const auto accepting = [](const IoDevice &) { return true; };
  const auto building = [](IoFrame &, const IoDevice &) { return true; };

  EXPECT_EQ(rig.hub.try_execute_operation_("FFFFFF", {"test command", false}, accepting, "any", building).kind,
            CommandAnswer::Kind::NOT_STARTED);
  rig.hub.initialized_ = false;
  EXPECT_EQ(rig.hub.try_execute_operation_("ABC123", {"test command", false}, accepting, "any", building).kind,
            CommandAnswer::Kind::NOT_STARTED);
  EXPECT_TRUE(rig.radio.get_tx_configs().empty());
}

TEST(HubExchangeRefusal, ALevelOrTemperatureCommandThatWentOutUnansweredIsReportedNotAcknowledged) {
  Rig rig;
  test::set_kind(*rig.hub.get_device("ABC123"), DeviceType::ELECTRICAL_HEATER, 0);
  EXPECT_EQ(rig.hub.heater_controller_.set_heating_level("ABC123", heating_level::ECO),
            HeaterWriteStepResult::NOT_ACKNOWLEDGED);
  EXPECT_FALSE(rig.radio.get_tx_configs().empty()) << "the frame went out";

  test::set_kind(*rig.hub.get_device("ABC123"), DeviceType::HEAT_PUMP);
  EXPECT_EQ(rig.hub.heater_controller_.set_heating_temperature("ABC123", 25600, HeatingFp{}),
            HeaterWriteStepResult::NOT_ACKNOWLEDGED);
}

// set_position_automatic only queues; the hub's loop sends the move afterwards, outside the action, so the action
// needs no hub call of its own and its move is not refused as nested.
TEST(HubExchangeRefusal, AnAutomaticMoveQueuedByTheActionGoesOutFromTheLoop) {
  Rig rig;
  test::set_kind(*rig.hub.get_device("ABC123"), DeviceType::ROLLER_SHUTTER);

  const ManagementActionResult result = rig.hub.management_actions_.run("set_position_automatic", {"ABC123", "30"});
  ASSERT_NE(result.awaiting_ticket, 0u) << result.message;
  EXPECT_TRUE(rig.radio.get_tx_configs().empty()) << "the action itself sends nothing";

  rig.hub.process_pending_operation_();

  ASSERT_FALSE(rig.radio.get_sent_data().empty()) << "the move goes out";
  IoFrame frame{};
  const auto &bytes = rig.radio.get_sent_data().front();
  ASSERT_TRUE(parse(bytes.data(), static_cast<uint8_t>(bytes.size()), frame));
  EXPECT_EQ(frame.data[1], AUTOMATIC_EXECUTE_ACEI);
}

// A hub action that talks to the radio itself does not set the hub's busy state, which is all the update
// collaborator's own guard knows: the hub ignores the press before the collaborator sees it.
TEST(HubExchangeRefusal, AnLr1121UpdatePressInsideAnActionsRadioWorkIsIgnoredWithoutTouchingTheChip) {
  Rig rig;
  ScriptedSpi spi;
  MockPin rst, busy;
  Lr1121FirmwareUpdater updater(&spi, &rst, &busy);
  rig.hub.lr1121_firmware_update_.lr1121_firmware_updater_ = &updater;
  rig.hub.lr1121_firmware_update_.lr1121_flash_verdict_known_ = true;
  rig.hub.lr1121_firmware_update_.lr1121_flash_verdict_ = FlashDecision::PROCEED;
  bool pressed = false;
  bool hub_was_busy = true;
  rig.radio.set_on_send([&] {
    if (pressed)
      return;
    pressed = true;
    hub_was_busy = rig.hub.busy_;
    rig.hub.trigger_lr1121_firmware_update();
  });

  rig.hub.management_actions_.run("identify_device", {"ABC123"});

  ASSERT_TRUE(pressed);
  EXPECT_FALSE(hub_was_busy) << "the case the collaborator's own busy guard does not see";
  EXPECT_TRUE(spi.transactions().empty()) << "a press inside an action's radio work must not reach the chip";
}
