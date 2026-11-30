/// @file hub_exchange_refusal_test.cpp
/// @brief The hub starts no exchange while other radio work runs (ADR 0141): the one refusal in send_and_receive_(),
/// what a refused exchange leaves behind, and what each caller does with it.

#include "heater_controller.h"
#include "hub_core.h"
#include "proto_commands.h"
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
  EXPECT_EQ(log.count('W'), 1u) << "one line names the refusal";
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

TEST(HubExchangeRefusal, ARefusedExchangeIsNoFailureOfTheDevice) {
  Rig rig;
  rig.hub.busy_ = true;
  IoFrame response{};
  const IoDevice *dev = rig.hub.registry_.get("ABC123");
  const uint16_t timeouts_before = dev->exchange_timeout_count;
  const uint16_t attempts_before = dev->exchange_attempt_count;
  const uint16_t unconfirmed_before = dev->exchange_unconfirmed_count;

  const auto result = rig.hub.exchange_and_record_("ABC123", rig.request(), response, {true, 1000, 3});

  EXPECT_EQ(result, RefusalHub::RequestResult::REFUSED);
  EXPECT_EQ(dev->exchange_timeout_count, timeouts_before);
  EXPECT_EQ(dev->exchange_attempt_count, attempts_before);
  EXPECT_EQ(dev->exchange_unconfirmed_count, unconfirmed_before);
  EXPECT_EQ(rig.hub.poll_policy_.get_status_poll_failures("ABC123"), 0u) << "no poll backoff for a device never asked";
  EXPECT_EQ(rig.hub.poll_policy_.get_auth_poll_failures("ABC123"), 0u);
  EXPECT_TRUE(rig.radio.get_tx_configs().empty());
}

TEST(HubExchangeRefusal, ARefusedHeaterPollIsNoMissAndStartsNoBackoff) {
  Rig rig;
  rig.hub.busy_ = true;
  const IoDevice *dev = rig.hub.registry_.get("ABC123");
  const uint16_t timeouts_before = dev->exchange_timeout_count;

  const bool polled = rig.hub.request_device_status("ABC123");

  EXPECT_FALSE(polled);
  EXPECT_TRUE(rig.radio.get_tx_configs().empty());
  EXPECT_EQ(dev->exchange_timeout_count, timeouts_before);
  EXPECT_EQ(rig.hub.poll_policy_.get_status_poll_failures("ABC123"), 0u);
}

TEST(HubExchangeRefusal, ARefusedHeaterWriteAndReadSendNothingAndFail) {
  Rig rig;
  test::LogCapture log;
  rig.hub.busy_ = true;
  float value = 0.0F;
  const IoDevice *dev = rig.hub.registry_.get("ABC123");
  const uint16_t timeouts_before = dev->exchange_timeout_count;

  EXPECT_FALSE(rig.hub.send_heating_command("ABC123", DeviceRegister::COMFORT_SETPOINT, 20.0F));
  EXPECT_FALSE(rig.hub.read_heating_register("ABC123", DeviceRegister::COMFORT_SETPOINT, &value, EXCHANGE_RETRY_COUNT));

  EXPECT_TRUE(rig.radio.get_tx_configs().empty());
  EXPECT_EQ(dev->exchange_timeout_count, timeouts_before);
  // One refusal line each, and no line that blames the device for an acknowledgement it was never asked for.
  EXPECT_EQ(log.count('W'), 2u);
  for (const auto &line : log.lines())
    EXPECT_EQ(line.format.find("CMD_WRITE_PRIVATE_ACK"), std::string::npos) << line.format;
}

TEST(HubExchangeRefusal, ARefusedCommandSendsNothingAndStartsNoBackoff) {
  Rig rig;
  rig.hub.busy_ = true;

  const bool sent = rig.hub.set_switch_state("ABC123", true);

  EXPECT_FALSE(sent);
  EXPECT_TRUE(rig.radio.get_tx_configs().empty());
  EXPECT_EQ(rig.hub.poll_policy_.get_status_poll_failures("ABC123"), 0u);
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
