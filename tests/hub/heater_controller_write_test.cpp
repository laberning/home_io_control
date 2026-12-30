/// @file heater_controller_write_test.cpp
/// @brief HeaterController::run_write(): the queued heater write runs its steps in order, reads the acknowledged ones
/// back newest first, and reports each step and the end (HeaterControllerFixture; ADR 0141).
///
/// The frames themselves, in the order an entity's call produces them, are held by the frame-sequence suite
/// (tests/platform/heater_write_sequences_test.cpp); these tests hold the controller's rules: what runs, what is
/// read back, what is reported.

#include "heater_controller.h"
#include "heater_write_request.h"
#include "device_dhw.h"
#include "device_heating.h"

#include "heater_controller_fixture.h"
#include "heater_controller_helpers.h"
#include "log_capture.h"
#include "water_heater_values.h"

#include <gtest/gtest.h>

#include <variant>
#include <vector>

using namespace esphome::home_io_control;
using namespace heater_controller_test;

namespace {

/// A heater with a night light: brightness register 0x42, on/off register 0x44.
IoDevice *make_light_heater(HeaterControllerFixture &fx) {
  IoDevice *dev = make_heater(fx);
  test::set_kind(*dev, DeviceType::ELECTRICAL_HEATER, 1, DeviceModel::HEATER_WITH_LIGHT);
  return dev;
}

constexpr uint8_t BRIGHTNESS_REGISTER = 0x42;
constexpr uint8_t ON_OFF_REGISTER = 0x44;

/// The two register steps of a night light switched on at a new brightness, both read back.
HeaterWriteRequest light_request(bool brightness_first_step = true) {
  HeaterWriteRequest request{"ABC123", {}};
  if (brightness_first_step)
    request.steps.push_back({.target = DeviceRegister::NIGHT_LIGHT_BRIGHTNESS, .value = 66.0F, .read_back = true});
  request.steps.push_back({.target = DeviceRegister::NIGHT_LIGHT, .value = 1.0F, .read_back = true});
  return request;
}

/// What a run reported, in order.
struct Reports {
  std::vector<HeaterWriteReport> all;
  HeaterWriteReportFn fn() {
    return [this](const HeaterWriteReport &report) { this->all.push_back(report); };
  }
  [[nodiscard]] std::vector<HeaterWriteStepResult> step_results() const {
    std::vector<HeaterWriteStepResult> results;
    for (const HeaterWriteReport &report : this->all) {
      if (report.kind == HeaterWriteReportKind::STEP)
        results.push_back(report.result);
    }
    return results;
  }
};

/// Whether frame @p tx is a write (0x61) and not a read.
bool is_write(const std::vector<uint8_t> &tx) { return tx.at(10) == 0x61; }

}  // namespace

TEST(HeaterControllerWrite, TheStepsAreWrittenInOrderAndThenReadBackNewestFirst) {
  HeaterControllerFixture fx;
  make_light_heater(fx);
  fx.queue_register_ack({0x0C, 0x61, 0x01, BRIGHTNESS_REGISTER, 0x88, 0x13});
  fx.queue_register_ack({0x0C, 0x61, 0x01, ON_OFF_REGISTER, 0x01});
  fx.queue_register_ack({0x0C, 0x60, 0x01, ON_OFF_REGISTER, 0x01});
  fx.queue_register_ack({0x0C, 0x60, 0x01, BRIGHTNESS_REGISTER, 0x88, 0x13});
  Reports reports;

  fx.controller.run_write(light_request(), reports.fn());

  const auto &sent = fx.radio.get_sent_data();
  ASSERT_EQ(sent.size(), 4u);
  EXPECT_TRUE(is_write(sent[0]));
  EXPECT_EQ(sent_register(sent[0]), BRIGHTNESS_REGISTER) << "the first step goes first";
  EXPECT_TRUE(is_write(sent[1]));
  EXPECT_EQ(sent_register(sent[1]), ON_OFF_REGISTER);
  EXPECT_FALSE(is_write(sent[2]));
  EXPECT_EQ(sent_register(sent[2]), ON_OFF_REGISTER) << "the register written last is read first";
  EXPECT_FALSE(is_write(sent[3]));
  EXPECT_EQ(sent_register(sent[3]), BRIGHTNESS_REGISTER);
}

TEST(HeaterControllerWrite, EachStepIsReportedRightAfterItsWriteAndWhenItsReadBackIsDoneAndTheEndAfterThem) {
  HeaterControllerFixture fx;
  make_light_heater(fx);
  fx.queue_register_ack({0x0C, 0x61, 0x01, BRIGHTNESS_REGISTER, 0x88, 0x13});
  fx.queue_register_ack({0x0C, 0x61, 0x01, ON_OFF_REGISTER, 0x01});
  fx.queue_register_ack({0x0C, 0x60, 0x01, ON_OFF_REGISTER, 0x01});
  fx.queue_register_ack({0x0C, 0x60, 0x01, BRIGHTNESS_REGISTER, 0x88, 0x13});
  std::vector<size_t> frames_when_reported;
  std::vector<HeaterWriteReport> reports;

  fx.controller.run_write(light_request(), [&](const HeaterWriteReport &report) {
    reports.push_back(report);
    frames_when_reported.push_back(fx.radio.get_sent_data().size());
  });

  ASSERT_EQ(reports.size(), 5u);
  EXPECT_EQ(reports[0].kind, HeaterWriteReportKind::STEP);
  EXPECT_EQ(std::get<DeviceRegister>(reports[0].step.target), DeviceRegister::NIGHT_LIGHT_BRIGHTNESS)
      << "the report carries the step it is about";
  EXPECT_FLOAT_EQ(reports[0].step.value, 66.0F);
  EXPECT_EQ(reports[0].result, HeaterWriteStepResult::ACCEPTED);
  EXPECT_EQ(frames_when_reported[0], 1u) << "after the first write, before the second";
  EXPECT_EQ(reports[1].kind, HeaterWriteReportKind::STEP);
  EXPECT_EQ(std::get<DeviceRegister>(reports[1].step.target), DeviceRegister::NIGHT_LIGHT);
  EXPECT_FLOAT_EQ(reports[1].step.value, 1.0F);
  EXPECT_EQ(frames_when_reported[1], 2u);
  // The read-backs follow the last write, the register written last first; a step is over when its own is done.
  EXPECT_EQ(reports[2].kind, HeaterWriteReportKind::STEP_OVER);
  EXPECT_EQ(std::get<DeviceRegister>(reports[2].step.target), DeviceRegister::NIGHT_LIGHT);
  EXPECT_EQ(frames_when_reported[2], 3u) << "after the read-back of the switch";
  EXPECT_EQ(reports[3].kind, HeaterWriteReportKind::STEP_OVER);
  EXPECT_EQ(std::get<DeviceRegister>(reports[3].step.target), DeviceRegister::NIGHT_LIGHT_BRIGHTNESS);
  EXPECT_EQ(frames_when_reported[3], 4u) << "after the read-back of the brightness";
  EXPECT_EQ(reports[4].kind, HeaterWriteReportKind::DONE);
  EXPECT_EQ(frames_when_reported[4], 4u) << "after the read-backs";
  for (const HeaterWriteReport &report : reports)
    EXPECT_EQ(report.ticket, 0u) << "the ticket is the hub's to fill in";
}

TEST(HeaterControllerWrite, AStepWithNoReadBackIsOverRightAfterItsReportAndANotSentOneToo) {
  HeaterControllerFixture fx;
  make_water_heater(fx);
  Reports reports;
  fx.controller.run_write({"ABC123", {{.target = DeviceReading::HOT_WATER_TARGET, .value = 54.0F}}}, reports.fn());
  ASSERT_EQ(reports.all.size(), 3u);
  EXPECT_EQ(reports.all[0].kind, HeaterWriteReportKind::STEP);
  EXPECT_EQ(reports.all[1].kind, HeaterWriteReportKind::STEP_OVER) << "its read-back is inside its write";
  EXPECT_EQ(reports.all[1].result, reports.all[0].result);
  EXPECT_EQ(reports.all[2].kind, HeaterWriteReportKind::DONE);

  HeaterControllerFixture unknown;
  Reports not_sent;
  const test::LogCapture unknown_log;
  unknown.controller.run_write({"ABC123", {{.target = DeviceReading::HOT_WATER_TARGET, .value = 54.0F}}},
                               not_sent.fn());
  ASSERT_EQ(not_sent.all.size(), 3u);
  EXPECT_EQ(not_sent.all[0].result, HeaterWriteStepResult::NOT_SENT);
  EXPECT_EQ(not_sent.all[1].kind, HeaterWriteReportKind::STEP_OVER);
  EXPECT_EQ(not_sent.all[1].result, HeaterWriteStepResult::NOT_SENT);
  EXPECT_EQ(unknown_log.count('W'), 1u) << "one line for the request, which the entities no longer repeat";
}

TEST(HeaterControllerWrite, ARequestForAnUnknownDeviceGivesOneWarningHoweverManyStepsItHas) {
  HeaterControllerFixture fx;
  Reports reports;
  const test::LogCapture log;

  fx.controller.run_write({"FFFFFF",
                           {{.target = DeviceRegister::NIGHT_LIGHT_BRIGHTNESS, .value = 66.0F, .read_back = true},
                            {.target = DeviceRegister::NIGHT_LIGHT, .value = 1.0F, .read_back = true}}},
                          reports.fn());

  EXPECT_EQ(reports.step_results(),
            (std::vector<HeaterWriteStepResult>{HeaterWriteStepResult::NOT_SENT, HeaterWriteStepResult::NOT_SENT}));
  EXPECT_EQ(log.count('W'), 1u);
  EXPECT_TRUE(fx.radio.get_sent_data().empty());
}

TEST(HeaterControllerWrite, AValueTheRowRefusesIsReportedAsNotSentWithOneWarningAndNothingOnTheAir) {
  HeaterControllerFixture fx;
  make_water_heater(fx);
  Reports reports;
  const test::LogCapture log;

  fx.controller.run_write({"ABC123", {{.target = DeviceReading::HOT_WATER_TARGET, .value = 19.5F}}}, reports.fn());

  ASSERT_EQ(reports.all.size(), 3u);
  EXPECT_EQ(reports.all[0].kind, HeaterWriteReportKind::STEP);
  EXPECT_EQ(reports.all[0].result, HeaterWriteStepResult::NOT_SENT);
  EXPECT_EQ(reports.all[1].kind, HeaterWriteReportKind::STEP_OVER);
  EXPECT_EQ(reports.all[1].result, HeaterWriteStepResult::NOT_SENT);
  EXPECT_EQ(log.count('W'), 1u);
  EXPECT_TRUE(fx.radio.get_sent_data().empty());
}

TEST(HeaterControllerWrite, ARegisterValueTheRulesRefuseIsReportedAsNotSentWithOneWarningAndNothingOnTheAir) {
  HeaterControllerFixture fx;
  make_heater(fx);
  Reports reports;
  const test::LogCapture log;

  // 28.1 C is above what the comfort setpoint's rule takes.
  fx.controller.run_write({"ABC123", {{.target = DeviceRegister::COMFORT_SETPOINT, .value = 28.1F}}}, reports.fn());

  ASSERT_EQ(reports.all.size(), 3u);
  EXPECT_EQ(reports.all[0].result, HeaterWriteStepResult::NOT_SENT);
  EXPECT_EQ(reports.all[1].result, HeaterWriteStepResult::NOT_SENT);
  EXPECT_EQ(log.count('W'), 1u);
  EXPECT_TRUE(fx.radio.get_sent_data().empty());
}

TEST(HeaterControllerWrite, ARegisterTheDeviceDoesNotTakeIsReportedAsNotSentWithOneWarningAndNothingOnTheAir) {
  HeaterControllerFixture fx;
  make_heater(fx);
  Reports reports;
  const test::LogCapture log;

  fx.controller.run_write({"ABC123", {{.target = DeviceRegister::DHW_MODE, .value = 1.0F}}}, reports.fn());

  EXPECT_EQ(reports.step_results(), (std::vector<HeaterWriteStepResult>{HeaterWriteStepResult::NOT_SENT}));
  EXPECT_EQ(log.count('W'), 1u);
  EXPECT_TRUE(fx.radio.get_sent_data().empty());
}

TEST(HeaterControllerWrite, AStepTheHeaterDidNotAcknowledgeIsNotReadBackAndTheNextStepIsStillWritten) {
  HeaterControllerFixture fx;
  make_light_heater(fx);
  fx.radio.queue_rx_hold_until_sent(EXCHANGE_RETRY_COUNT + 1);  // silent through every try of the brightness write
  fx.queue_register_ack({0x0C, 0x61, 0x01, ON_OFF_REGISTER, 0x01});
  fx.queue_register_ack({0x0C, 0x60, 0x01, ON_OFF_REGISTER, 0x01});
  Reports reports;

  fx.controller.run_write(light_request(), reports.fn());

  EXPECT_EQ(reports.step_results(), (std::vector<HeaterWriteStepResult>{HeaterWriteStepResult::NOT_ACKNOWLEDGED,
                                                                        HeaterWriteStepResult::ACCEPTED}));
  EXPECT_EQ(reports.all.back().kind, HeaterWriteReportKind::DONE);
  EXPECT_EQ(sent_registers(fx), (std::vector<uint8_t>{BRIGHTNESS_REGISTER, BRIGHTNESS_REGISTER, BRIGHTNESS_REGISTER,
                                                      ON_OFF_REGISTER, ON_OFF_REGISTER}))
      << "every try of the brightness write, the switch, the switch's read-back and no read-back of the brightness";
}

TEST(HeaterControllerWrite, ARefusalIsAnUnacknowledgedStepAndIsNotReadBack) {
  HeaterControllerFixture fx;
  make_light_heater(fx);
  fx.queue_reply(CMD_ERROR_RESP, {RESULT_LIMITATION_BY_WIND});
  Reports reports;

  fx.controller.run_write(light_request(/*brightness_first_step=*/false), reports.fn());

  EXPECT_EQ(reports.step_results(), (std::vector<HeaterWriteStepResult>{HeaterWriteStepResult::NOT_ACKNOWLEDGED}));
  EXPECT_EQ(fx.radio.get_sent_data().size(), 1u) << "the refused write only";
}

TEST(HeaterControllerWrite, AStepWithoutAReadBackIsNotReadBack) {
  HeaterControllerFixture fx;
  make_light_heater(fx);
  fx.queue_register_ack({0x0C, 0x61, 0x01, ON_OFF_REGISTER, 0x01});
  HeaterWriteRequest request{"ABC123", {{.target = DeviceRegister::NIGHT_LIGHT, .value = 1.0F, .read_back = false}}};

  fx.controller.run_write(request, nullptr);

  EXPECT_EQ(fx.radio.get_sent_data().size(), 1u);
}

TEST(HeaterControllerWrite, TheReadBackKeepsTheFullRetryBudget) {
  HeaterControllerFixture fx;
  make_light_heater(fx);
  fx.queue_register_ack({0x0C, 0x61, 0x01, ON_OFF_REGISTER, 0x01});  // the write is acknowledged, the read-back is not

  fx.controller.run_write(light_request(/*brightness_first_step=*/false), nullptr);

  const auto &sent = fx.radio.get_sent_data();
  ASSERT_GT(sent.size(), 1u);
  size_t read_tries = 0;
  for (size_t i = 1; i < sent.size(); i++) {
    EXPECT_FALSE(is_write(sent[i]));
    read_tries++;
  }
  EXPECT_EQ(read_tries, static_cast<size_t>(EXCHANGE_RETRY_COUNT))
      << "the user waits on it: the full budget, not a poll's " << static_cast<int>(SCHEDULED_POLL_MAX_TRIES);
}

TEST(HeaterControllerWrite, AReadingStepIsWrittenThroughTheWaterHeatersOneDoorAndReadsBackByItsRow) {
  HeaterControllerFixture fx;
  make_water_heater(fx);
  fx.queue_register_ack({0x0C, 0x61, 0x00, 0x00, 0x00});  // the heater acks the duration without keeping it
  fx.queue_register_ack({0x0C, 0x60, 0x00, 0x00, 0x01});  // its read-back
  Reports reports;

  fx.controller.run_write({"ABC123", {{.target = DeviceReading::HOT_WATER_BOOST, .value = 1.0F}}}, reports.fn());

  EXPECT_EQ(sent_payload(fx.radio.get_sent_data()[0], 5), (std::vector<uint8_t>{0x0C, 0x61, 0x00, 0x00, 0x01}))
      << "what write_value() sends for a boost";
  ASSERT_EQ(fx.executes.size(), 1u);
  EXPECT_EQ(fx.executes[0].action, "hot water boost");
  EXPECT_EQ(fx.status_reads.size(), 1u) << "the row's own read-back, not a second one";
  EXPECT_EQ(reports.step_results(), (std::vector<HeaterWriteStepResult>{HeaterWriteStepResult::ACCEPTED}));
  EXPECT_EQ(reports.all.back().kind, HeaterWriteReportKind::DONE);
}

TEST(HeaterControllerWrite, AReadingStepTheHeaterRefusesIsReportedNotAcknowledged) {
  HeaterControllerFixture fx;
  make_water_heater(fx);
  fx.execute_result = HeaterWriteStepResult::NOT_ACKNOWLEDGED;
  Reports reports;

  fx.controller.run_write({"ABC123", {{.target = DeviceReading::HOT_WATER_AWAY, .value = 0.0F}}}, reports.fn());

  EXPECT_EQ(reports.step_results(), (std::vector<HeaterWriteStepResult>{HeaterWriteStepResult::NOT_ACKNOWLEDGED}));
  EXPECT_TRUE(fx.status_reads.empty()) << "an EXECUTE the heater did not accept is not read back";
}

TEST(HeaterControllerWrite, ADeviceTheHubDoesNotKnowIsSentNothingAndEveryStepIsNotSent) {
  HeaterControllerFixture fx;
  Reports reports;

  fx.controller.run_write(light_request(), reports.fn());

  EXPECT_TRUE(fx.radio.get_sent_data().empty());
  EXPECT_EQ(reports.step_results(),
            (std::vector<HeaterWriteStepResult>{HeaterWriteStepResult::NOT_SENT, HeaterWriteStepResult::NOT_SENT}));
  EXPECT_EQ(reports.all.back().kind, HeaterWriteReportKind::DONE) << "the request still ends";
}

TEST(HeaterControllerWrite, WhileTheHubIsNotSetUpNothingIsSentAndTheRequestEnds) {
  HeaterControllerFixture fx;
  make_light_heater(fx);
  fx.initialized = false;
  Reports reports;

  fx.controller.run_write(light_request(), reports.fn());

  EXPECT_TRUE(fx.radio.get_sent_data().empty());
  EXPECT_EQ(reports.step_results(),
            (std::vector<HeaterWriteStepResult>{HeaterWriteStepResult::NOT_SENT, HeaterWriteStepResult::NOT_SENT}));
  EXPECT_EQ(reports.all.back().kind, HeaterWriteReportKind::DONE);
}

TEST(HeaterControllerWrite, ARequestWithoutStepsJustEnds) {
  HeaterControllerFixture fx;
  make_light_heater(fx);
  Reports reports;

  fx.controller.run_write({"ABC123", {}}, reports.fn());

  ASSERT_EQ(reports.all.size(), 1u);
  EXPECT_EQ(reports.all[0].kind, HeaterWriteReportKind::DONE);
}

TEST(HeaterControllerWrite, AnAcknowledgedWriteMovesTheHeatersNextPollToThePostWriteDelay) {
  HeaterControllerFixture fx;
  make_light_heater(fx);
  fx.queue_register_ack({0x0C, 0x61, 0x01, ON_OFF_REGISTER, 0x01});
  fx.queue_register_ack({0x0C, 0x60, 0x01, ON_OFF_REGISTER, 0x01});

  fx.controller.run_write(light_request(/*brightness_first_step=*/false), nullptr);

  ASSERT_FALSE(fx.timers.empty());
  EXPECT_EQ(fx.timers.back().delay_ms, HEATING_POST_WRITE_POLL_DELAY_MS);
}

// === A step that completes the step before it ===

namespace {

/// The night light's two steps, the switch sent only if the brightness before it was acknowledged.
HeaterWriteRequest light_request_switch_after_brightness() {
  HeaterWriteRequest request = light_request();
  request.steps[1].condition = HeaterWriteCondition::PREVIOUS_STEP_ACCEPTED;
  return request;
}

}  // namespace

TEST(HeaterControllerWrite, AStepAfterAnUnacknowledgedOneIsNotSentWhenItNeedsThatOneAccepted) {
  HeaterControllerFixture fx;
  make_light_heater(fx);
  fx.radio.queue_rx_hold_until_sent(EXCHANGE_RETRY_COUNT + 1);  // silent through every try of the brightness write
  Reports reports;
  const test::LogCapture log;

  fx.controller.run_write(light_request_switch_after_brightness(), reports.fn());

  EXPECT_EQ(reports.step_results(), (std::vector<HeaterWriteStepResult>{HeaterWriteStepResult::NOT_ACKNOWLEDGED,
                                                                        HeaterWriteStepResult::NOT_SENT}));
  EXPECT_EQ(reports.all.back().kind, HeaterWriteReportKind::DONE);
  EXPECT_EQ(sent_registers(fx), (std::vector<uint8_t>{BRIGHTNESS_REGISTER, BRIGHTNESS_REGISTER, BRIGHTNESS_REGISTER}))
      << "every try of the brightness write and nothing of the switch";
  EXPECT_GE(log.count('W'), 1u);
}

TEST(HeaterControllerWrite, AStepAfterAnAcknowledgedOneIsSentWhenItNeedsThatOneAccepted) {
  HeaterControllerFixture fx;
  make_light_heater(fx);
  fx.queue_register_ack({0x0C, 0x61, 0x01, BRIGHTNESS_REGISTER, 0x88, 0x13});
  fx.queue_register_ack({0x0C, 0x61, 0x01, ON_OFF_REGISTER, 0x01});
  fx.queue_register_ack({0x0C, 0x60, 0x01, ON_OFF_REGISTER, 0x01});
  fx.queue_register_ack({0x0C, 0x60, 0x01, BRIGHTNESS_REGISTER, 0x88, 0x13});
  Reports reports;

  fx.controller.run_write(light_request_switch_after_brightness(), reports.fn());

  EXPECT_EQ(reports.step_results(),
            (std::vector<HeaterWriteStepResult>{HeaterWriteStepResult::ACCEPTED, HeaterWriteStepResult::ACCEPTED}));
}

TEST(HeaterControllerWrite, AFirstStepThatNeedsTheOneBeforeItAcceptedIsNotSent) {
  HeaterControllerFixture fx;
  make_light_heater(fx);
  Reports reports;

  fx.controller.run_write({"ABC123",
                           {{.target = DeviceRegister::NIGHT_LIGHT,
                             .value = 1.0F,
                             .condition = HeaterWriteCondition::PREVIOUS_STEP_ACCEPTED}}},
                          reports.fn());

  EXPECT_EQ(reports.step_results(), (std::vector<HeaterWriteStepResult>{HeaterWriteStepResult::NOT_SENT}));
  EXPECT_TRUE(fx.radio.get_sent_data().empty());
}

// === A water heater's target step and its condition ===

namespace {

/// A target step that is sent only if the water heater takes a target when it comes up.
HeaterWriteStep conditional_target(float celsius) {
  return {.target = DeviceReading::HOT_WATER_TARGET,
          .value = celsius,
          .condition = HeaterWriteCondition::WATER_HEATER_TAKES_TARGET};
}

/// The actions of the EXECUTEs the controller sent.
std::vector<std::string> executed_actions(const HeaterControllerFixture &fx) {
  std::vector<std::string> actions;
  for (const RecordedExecute &execute : fx.executes)
    actions.push_back(execute.action);
  return actions;
}

/// The report of the @p step-th step (0-based), by the order the steps were reported in.
const HeaterWriteReport &step_report(const Reports &reports, size_t step) {
  size_t seen = 0;
  for (const HeaterWriteReport &report : reports.all) {
    if (report.kind == HeaterWriteReportKind::STEP && seen++ == step)
      return report;
  }
  ADD_FAILURE() << "no report of step " << step;
  return reports.all.front();
}

}  // namespace

TEST(HeaterControllerWrite, ATargetIsSentWhenTheHeaterHasNotBeenReadYet) {
  HeaterControllerFixture fx;
  make_water_heater(fx);
  Reports reports;

  fx.controller.run_write({"ABC123", {conditional_target(54.0F)}}, reports.fn());

  EXPECT_EQ(executed_actions(fx), (std::vector<std::string>{"hot water target"}));
  EXPECT_EQ(step_report(reports, 0).result, HeaterWriteStepResult::ACCEPTED);
}

TEST(HeaterControllerWrite, ATargetIsNotSentWhileTheHeaterReportsAwayAndIsReportedNotSentWithTheReason) {
  HeaterControllerFixture fx;
  IoDevice *dev = make_water_heater(fx);
  test::seed_water_heater(*dev, {.mode = static_cast<int16_t>(DhwMode::MANUAL_ECO_ON), .away = 1});
  Reports reports;
  test::LogCapture log(/*with_text=*/true);

  fx.controller.run_write({"ABC123", {conditional_target(54.0F)}}, reports.fn());

  EXPECT_TRUE(fx.executes.empty());
  EXPECT_TRUE(fx.radio.get_sent_data().empty());
  EXPECT_EQ(step_report(reports, 0).result, HeaterWriteStepResult::NOT_SENT);
  EXPECT_EQ(reports.all.back().kind, HeaterWriteReportKind::DONE);
  ASSERT_EQ(log.count('W'), 1u);
  EXPECT_EQ(log.lines().back().text, "Device ABC123: target ignored while away, the heater holds no target then");
}

TEST(HeaterControllerWrite, ATargetIsNotSentInTheHeatersAutomaticModeAndTheWarningSaysSo) {
  HeaterControllerFixture fx;
  IoDevice *dev = make_water_heater(fx);
  test::seed_water_heater(*dev, {.mode = static_cast<int16_t>(DhwMode::AUTO), .away = 0});
  Reports reports;
  test::LogCapture log(/*with_text=*/true);

  fx.controller.run_write({"ABC123", {conditional_target(54.0F)}}, reports.fn());

  EXPECT_TRUE(fx.executes.empty());
  EXPECT_EQ(step_report(reports, 0).result, HeaterWriteStepResult::NOT_SENT);
  ASSERT_EQ(log.count('W'), 1u);
  EXPECT_EQ(log.lines().back().text, "Device ABC123: target ignored in automatic mode, the heater chooses its own");
}

TEST(HeaterControllerWrite, AStepWithoutAConditionIsSentWhateverTheHeaterHolds) {
  HeaterControllerFixture fx;
  IoDevice *dev = make_water_heater(fx);
  test::seed_water_heater(*dev, {.mode = static_cast<int16_t>(DhwMode::AUTO), .away = 1});

  fx.controller.run_write({"ABC123", {{.target = DeviceReading::HOT_WATER_TARGET, .value = 54.0F}}}, nullptr);

  EXPECT_EQ(executed_actions(fx), (std::vector<std::string>{"hot water target"}));
}

TEST(HeaterControllerWrite, ARequestThatStartsAwaySendsNoTargetAndOneThatEndsItSendsTheTarget) {
  HeaterControllerFixture starts;
  IoDevice *resting = make_water_heater(starts);
  test::seed_water_heater(*resting, {.mode = static_cast<int16_t>(DhwMode::MANUAL_ECO_ON), .away = 0});
  Reports start_reports;
  test::LogCapture start_log(/*with_text=*/true);
  starts.controller.run_write(
      {"ABC123", {{.target = DeviceReading::HOT_WATER_AWAY, .value = 1.0F}, conditional_target(54.0F)}},
      start_reports.fn());
  EXPECT_EQ(step_report(start_reports, 1).result, HeaterWriteStepResult::NOT_SENT) << "judged on the request's away";
  EXPECT_EQ(start_log.lines().back().text, "Device ABC123: target ignored while away, the heater holds no target then");
  for (const std::string &action : executed_actions(starts))
    EXPECT_NE(action, "hot water target");

  HeaterControllerFixture ends;
  IoDevice *away = make_water_heater(ends);
  test::seed_water_heater(*away, {.mode = static_cast<int16_t>(DhwMode::MANUAL_ECO_ON), .away = 1});
  Reports end_reports;
  ends.controller.run_write(
      {"ABC123", {{.target = DeviceReading::HOT_WATER_AWAY, .value = 0.0F}, conditional_target(54.0F)}},
      end_reports.fn());
  EXPECT_EQ(step_report(end_reports, 1).result, HeaterWriteStepResult::ACCEPTED)
      << "the heater still reports away until it is read again; the request's own away decides";
  EXPECT_EQ(executed_actions(ends).back(), "hot water target");
}

TEST(HeaterControllerWrite, AModeStepIsWrittenAsARegisterThenReadBackAndTheTargetOfTheHeaterIsReadAfterIt) {
  HeaterControllerFixture fx;
  IoDevice *dev = make_water_heater(fx);
  test::seed_water_heater(*dev, {.mode = static_cast<int16_t>(DhwMode::AUTO), .away = 0});
  fx.queue_register_ack({0x0C, 0x61, 0x00, 0x06, 0x01});
  fx.queue_register_ack({0x0C, 0x60, 0x00, 0x06, 0x01});
  Reports reports;

  fx.controller.run_write(
      {"ABC123",
       {{.target = DeviceReading::HOT_WATER_MODE, .value = static_cast<float>(DhwMode::MANUAL_ECO_ON)},
        conditional_target(54.0F)}},
      reports.fn());

  const auto &sent = fx.radio.get_sent_data();
  ASSERT_EQ(sent.size(), 2u);
  EXPECT_TRUE(is_write(sent[0]));
  EXPECT_FALSE(is_write(sent[1]));
  ASSERT_EQ(fx.status_reads.size(), 2u) << "the target read after the mode, and the target's own read-back";
  EXPECT_EQ(step_report(reports, 0).result, HeaterWriteStepResult::ACCEPTED);
  EXPECT_EQ(step_report(reports, 1).result, HeaterWriteStepResult::ACCEPTED)
      << "judged on the manual mode the read-back stored, not on the automatic mode held before";
  EXPECT_EQ(executed_actions(fx), (std::vector<std::string>{"hot water target"}));
}

TEST(HeaterControllerWrite, AModeChangeToAutomaticDropsTheTargetOfTheSameRequest) {
  HeaterControllerFixture fx;
  IoDevice *dev = make_water_heater(fx);
  test::seed_water_heater(*dev, {.mode = static_cast<int16_t>(DhwMode::MANUAL_ECO_ON), .away = 0});
  fx.queue_register_ack({0x0C, 0x61, 0x00, 0x06, 0x00});
  fx.queue_register_ack({0x0C, 0x60, 0x00, 0x06, 0x00});
  Reports reports;
  test::LogCapture log(/*with_text=*/true);

  fx.controller.run_write({"ABC123",
                           {{.target = DeviceReading::HOT_WATER_MODE, .value = static_cast<float>(DhwMode::AUTO)},
                            conditional_target(54.0F)}},
                          reports.fn());

  EXPECT_EQ(step_report(reports, 1).result, HeaterWriteStepResult::NOT_SENT);
  EXPECT_EQ(log.lines().back().text, "Device ABC123: target ignored in automatic mode, the heater chooses its own");
  EXPECT_TRUE(fx.executes.empty());
}

TEST(HeaterControllerWrite, AModeWriteTheHeaterRefusedLeavesTheTargetJudgedOnTheModeItStillHolds) {
  HeaterControllerFixture fx;
  IoDevice *dev = make_water_heater(fx);
  test::seed_water_heater(*dev, {.mode = static_cast<int16_t>(DhwMode::AUTO), .away = 0});
  // No reply is queued: the mode write is not acknowledged.
  Reports reports;
  test::LogCapture log(/*with_text=*/true);

  fx.controller.run_write(
      {"ABC123",
       {{.target = DeviceReading::HOT_WATER_MODE, .value = static_cast<float>(DhwMode::MANUAL_ECO_ON)},
        conditional_target(54.0F)}},
      reports.fn());

  EXPECT_EQ(step_report(reports, 0).result, HeaterWriteStepResult::NOT_ACKNOWLEDGED);
  EXPECT_EQ(step_report(reports, 1).result, HeaterWriteStepResult::NOT_SENT);
  EXPECT_EQ(log.lines().back().text, "Device ABC123: target ignored in automatic mode, the heater chooses its own")
      << "the heater is where it was, whatever mode was asked for";
}

TEST(HeaterControllerWrite, ATargetStepOfADeviceTheHubDoesNotKnowIsNotSentAndHasNoReason) {
  HeaterControllerFixture fx;
  Reports reports;

  fx.controller.run_write({"ABC123", {conditional_target(54.0F)}}, reports.fn());

  EXPECT_EQ(step_report(reports, 0).result, HeaterWriteStepResult::NOT_SENT);
}

TEST(HeaterControllerWrite, AReadingStepIsReportedWhenItsWriteIsAcceptedBeforeAnythingIsReadBack) {
  HeaterControllerFixture fx;
  make_water_heater(fx);
  fx.queue_register_ack({0x0C, 0x61, 0x01, 0x06, 0x00, 0x00});
  std::vector<std::pair<HeaterWriteReportKind, size_t>> reported;

  fx.controller.run_write(
      {"ABC123", {{.target = DeviceReading::HOT_WATER_MODE, .value = static_cast<float>(DhwMode::MANUAL_ECO_ON)}}},
      [&](const HeaterWriteReport &report) { reported.emplace_back(report.kind, fx.radio.get_sent_data().size()); });

  ASSERT_EQ(reported.size(), 3u);
  EXPECT_EQ(reported[0], std::make_pair(HeaterWriteReportKind::STEP, size_t{1})) << "after the write alone";
  EXPECT_GT(reported[1].second, 1u) << "the step is over after the read its row names";
}
