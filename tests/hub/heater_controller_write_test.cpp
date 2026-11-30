/// @file heater_controller_write_test.cpp
/// @brief HeaterController::run_write(): the queued heater write runs its steps in order, reads the acknowledged ones
/// back newest first, and reports each step and the end (HeaterControllerFixture; ADR 0141).
///
/// The frames themselves, in the order an entity's call produces them, are held by the frame-sequence suite
/// (tests/platform/heater_write_sequences_test.cpp); these tests hold the controller's rules: what runs, what is
/// read back, what is reported.

#include "heater_controller.h"
#include "heater_write_request.h"
#include "proto_dhw.h"
#include "proto_heating.h"

#include "heater_controller_fixture.h"
#include "heater_controller_helpers.h"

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

TEST(HeaterControllerWrite, EachStepIsReportedRightAfterItAndTheEndAfterTheReadBacks) {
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

  ASSERT_EQ(reports.size(), 3u);
  EXPECT_EQ(reports[0].kind, HeaterWriteReportKind::STEP);
  EXPECT_EQ(reports[0].step, 0u);
  EXPECT_EQ(reports[0].result, HeaterWriteStepResult::ACCEPTED);
  EXPECT_EQ(frames_when_reported[0], 1u) << "after the first write, before the second";
  EXPECT_EQ(reports[1].kind, HeaterWriteReportKind::STEP);
  EXPECT_EQ(reports[1].step, 1u);
  EXPECT_EQ(frames_when_reported[1], 2u);
  EXPECT_EQ(reports[2].kind, HeaterWriteReportKind::DONE);
  EXPECT_EQ(frames_when_reported[2], 4u) << "after the read-backs";
  for (const HeaterWriteReport &report : reports)
    EXPECT_EQ(report.ticket, 0u) << "the ticket is the hub's to fill in";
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
  fx.execute_result = false;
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
