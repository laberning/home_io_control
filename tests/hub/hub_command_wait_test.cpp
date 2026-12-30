/// @file hub_command_wait_test.cpp
/// @brief A write to a unit whose commands wait for the data transport (ADR 0178), on the hub with a manual clock and
/// scripted answers: it waits for a short quiet time, is asked again after a busy answer, is given up after ten
/// seconds, and never sends a value twice.
///
/// The unit under test is an Atlantic boiler, whose kind has the capability. A second boiler has it taken off its
/// record and stands for the kinds that refuse a write.

#include "hub_core.h"
#include "platform_climate.h"
#include "proto_commands.h"
#include "proto_frame.h"
#include "proto_timing.h"

#include "esphome/core/application.h"

#include "hub_rig.h"
#include "log_capture.h"
#include "management_test_fixture.h"
#include "reading_store.h"

#include <gtest/gtest.h>

#include <string>
#include <vector>

using namespace esphome::home_io_control;
using test::make_rx_packet;

namespace {

const uint8_t OTHER_CONTROLLER[NODE_ID_SIZE] = {0x12, 0x34, 0x56};

constexpr DeviceReading MODE = DeviceReading::BOILER_HEATING_MODE;
constexpr DeviceReading COMFORT = DeviceReading::ATLANTIC_COMFORT_TARGET;

/// A hub with two boilers: "ABC123", whose commands wait, and "DEF456", whose record lacks the capability.
struct Rig {
  esphome::test_clock::ManualClock clock;
  test::TestableHub hub;
  MockRadio radio;
  std::vector<HeaterWriteReport> reports;

  explicit Rig(uint32_t start_ms = 200000) : clock(start_ms) {
    management_test::setup_component(hub, radio);
    hub.add_device("DEF456");
    test::set_kind(waiting(), DeviceType::HEAT_PUMP, 2);
    IoDevice &plain = *hub.get_device("DEF456");
    test::set_kind(plain, DeviceType::HEAT_PUMP, 2);
    plain.features = plain.features.without(device_feature::COMMANDS_WAIT_FOR_TRANSPORT);
    // A saved target is written only after it was read (ADR 0168).
    for (const char *id : {"ABC123", "DEF456"})
      test::store_reading(*hub.get_device(id), COMFORT, 19.0F);
    hub.add_heater_write_report_callback([this](const HeaterWriteReport &report) { reports.push_back(report); });
  }

  IoDevice &waiting() { return *hub.get_device("ABC123"); }

  uint32_t write(DeviceReading reading, float value, const std::string &device_id = "ABC123") {
    return hub.queue_heater_write({device_id, {{.target = reading, .value = value}}});
  }

  void dispatch() { hub.process_pending_operation_(); }

  /// Another controller's transfer frame to a device, heard now.
  void foreign_frame(const std::string &device_id = "ABC123") {
    IoFrame frame{};
    init_frame(frame, true, false, true, false);
    set_src(frame, OTHER_CONTROLLER);
    set_dst(frame, hub.get_device(device_id)->node_id);
    const uint8_t payload[] = {0x08, 0x00, 0x00, 0x80, 0x03, 0x00, 0x00, 0x00, 0x00};
    set_cmd(frame, CMD_TRANSFER_OPEN, payload, sizeof(payload));
    hub.process_received_packet_(make_rx_packet(frame));
  }

  void reply(uint8_t cmd, const std::vector<uint8_t> &payload, const std::string &from = "ABC123") {
    IoFrame frame{};
    init_frame(frame, true, false, true, false);
    set_src(frame, hub.get_device(from)->node_id);
    set_dst(frame, hub.node_id_);
    set_cmd(frame, cmd, payload.data(), payload.size());
    radio.queue_rx(make_rx_packet(frame));
  }

  /// The three answers to an accepted write of a value of `length` bytes.
  void accept(uint8_t length, const std::string &from = "ABC123") {
    reply(CMD_TRANSFER_WRITE_OPEN_RESP, {0x7C, 0x00, 0x00, length}, from);
    reply(CMD_UNKNOWN4A_RESP, {0x7C, 0x00, 0x01}, from);
    reply(CMD_UNKNOWN4A_RESP, {0x7C, 0x00, 0x00}, from);
  }
  void busy() { reply(CMD_TRANSFER_WRITE_OPEN_RESP, {0x00, TRANSFER_STATUS_BUSY, 0x00, 0x00}); }

  /// The results of the STEP reports, in order.
  std::vector<HeaterWriteStepResult> steps() const {
    std::vector<HeaterWriteStepResult> results;
    for (const HeaterWriteReport &report : reports) {
      if (report.kind == HeaterWriteReportKind::STEP)
        results.push_back(report.result);
    }
    return results;
  }
  size_t count(HeaterWriteReportKind kind) const {
    return std::count_if(reports.begin(), reports.end(), [kind](const auto &report) { return report.kind == kind; });
  }
  /// How many warnings say a write was given up.
  static size_t given_up_warnings(const test::LogCapture &log) {
    return std::count_if(log.lines().begin(), log.lines().end(), [](const auto &line) {
      return line.level == 'W' && line.format.find("stayed busy") != std::string::npos;
    });
  }
};

using Results = std::vector<HeaterWriteStepResult>;

}  // namespace

// === Waiting for the quiet time ===

TEST(HubCommandWait, AWriteWaitsUntilTheUnitWasQuietForTheShortTimeAndThenRuns) {
  Rig rig;
  rig.foreign_frame();
  rig.write(MODE, 2.0F);

  rig.dispatch();
  esphome::test_clock::advance_ms(TRANSFER_COMMAND_QUIET_MS - 100);
  rig.dispatch();
  EXPECT_EQ(rig.radio.get_send_count(), 0);
  EXPECT_TRUE(rig.reports.empty());
  EXPECT_EQ(rig.hub.op_queue_.size(), 1u);

  esphome::test_clock::advance_ms(100);
  rig.accept(1);
  rig.dispatch();

  EXPECT_EQ(rig.radio.get_send_count(), 3) << "open, block and close";
  EXPECT_EQ(rig.steps(), Results{HeaterWriteStepResult::ACCEPTED});
  EXPECT_EQ(rig.count(HeaterWriteReportKind::DONE), 1u);
  EXPECT_TRUE(rig.hub.op_queue_.empty());
}

TEST(HubCommandWait, AHeldWriteIsNotLoggedOnEveryPass) {
  Rig rig;
  rig.foreign_frame();
  rig.write(MODE, 2.0F);
  rig.dispatch();
  const test::LogCapture log;

  for (int pass = 0; pass < 20; pass++)
    rig.dispatch();

  EXPECT_TRUE(log.lines().empty());
}

TEST(HubCommandWait, AKindWithoutTheCapabilityIsStillRefusedAtOnce) {
  Rig rig;
  rig.foreign_frame("DEF456");
  rig.write(MODE, 2.0F, "DEF456");

  rig.dispatch();

  EXPECT_EQ(rig.radio.get_send_count(), 0);
  EXPECT_EQ(rig.steps(), Results{HeaterWriteStepResult::NOT_SENT});
  EXPECT_TRUE(rig.hub.op_queue_.empty());
}

TEST(HubCommandWait, AKindWithoutTheCapabilityKeepsNotAcknowledgedForABusyAnswer) {
  Rig rig;
  rig.reply(CMD_TRANSFER_WRITE_OPEN_RESP, {0x00, TRANSFER_STATUS_BUSY, 0x00, 0x00}, "DEF456");
  rig.write(MODE, 2.0F, "DEF456");

  rig.dispatch();

  EXPECT_EQ(rig.steps(), Results{HeaterWriteStepResult::NOT_ACKNOWLEDGED});
  EXPECT_TRUE(rig.hub.op_queue_.empty());
}

TEST(HubCommandWait, OtherDevicesRunWhileOneWaitsAndItsOwnLaterWritesStayBehind) {
  Rig rig;
  rig.foreign_frame();
  const uint32_t first = rig.write(MODE, 2.0F);
  const uint32_t second = rig.write(COMFORT, 20.0F);
  rig.write(MODE, 3.0F, "DEF456");

  rig.accept(1, "DEF456");
  rig.dispatch();

  EXPECT_EQ(rig.radio.get_send_count(), 3);
  EXPECT_EQ(rig.steps(), Results{HeaterWriteStepResult::ACCEPTED});
  ASSERT_EQ(rig.hub.op_queue_.size(), 2u);
  EXPECT_EQ(rig.hub.op_queue_[0].ticket, first);
  EXPECT_EQ(rig.hub.op_queue_[1].ticket, second);
}

// === A busy answer ===

TEST(HubCommandWait, ABusyAnswerIsAskedAgainAfterThePauseAndReportedOnce) {
  Rig rig;
  rig.write(MODE, 2.0F);
  rig.busy();

  rig.dispatch();
  EXPECT_EQ(rig.radio.get_send_count(), 1) << "the open only, no block";
  EXPECT_TRUE(rig.reports.empty());
  ASSERT_EQ(rig.hub.op_queue_.size(), 1u);
  EXPECT_FALSE(rig.hub.radio_work_running());

  rig.dispatch();
  EXPECT_EQ(rig.radio.get_send_count(), 1) << "not before the pause is over, although no foreign frame was heard";

  esphome::test_clock::advance_ms(TRANSFER_COMMAND_QUIET_MS);
  rig.accept(1);
  rig.dispatch();

  EXPECT_EQ(rig.radio.get_send_count(), 4);
  EXPECT_EQ(rig.steps(), Results{HeaterWriteStepResult::ACCEPTED});
  EXPECT_EQ(rig.count(HeaterWriteReportKind::STEP_OVER), 1u);
  EXPECT_EQ(rig.count(HeaterWriteReportKind::DONE), 1u);
}

TEST(HubCommandWait, AStepThatRanIsNotSentAgainAndItsRequestIsNotReplaced) {
  Rig rig;
  const HeaterWriteRequest request{"ABC123", {{.target = MODE, .value = 2.0F}, {.target = COMFORT, .value = 20.0F}}};
  const uint32_t first = rig.hub.queue_heater_write(request);
  rig.accept(1);
  rig.busy();
  rig.dispatch();
  ASSERT_EQ(rig.radio.get_send_count(), 4);
  ASSERT_EQ(rig.steps(), Results{HeaterWriteStepResult::ACCEPTED});
  EXPECT_EQ(rig.count(HeaterWriteReportKind::DONE), 0u);

  rig.hub.queue_heater_write(request);

  EXPECT_EQ(rig.count(HeaterWriteReportKind::DROPPED), 0u);
  ASSERT_EQ(rig.hub.op_queue_.size(), 2u);
  EXPECT_EQ(rig.hub.op_queue_[0].ticket, first) << "the newer request queues behind";

  esphome::test_clock::advance_ms(TRANSFER_COMMAND_QUIET_MS);
  rig.accept(2);
  rig.dispatch();

  EXPECT_EQ(rig.radio.get_send_count(), 7) << "the second step only";
  EXPECT_EQ(rig.steps().size(), 2u);
  EXPECT_EQ(rig.count(HeaterWriteReportKind::DONE), 1u);
}

TEST(HubCommandWait, ABlockThatIsNotAcknowledgedIsNotSentAgain) {
  Rig rig;
  rig.write(MODE, 2.0F);
  rig.reply(CMD_TRANSFER_WRITE_OPEN_RESP, {0x7C, 0x00, 0x00, 0x01});

  rig.dispatch();

  EXPECT_EQ(rig.steps(), Results{HeaterWriteStepResult::NOT_ACKNOWLEDGED});
  EXPECT_TRUE(rig.hub.op_queue_.empty());
}

TEST(HubCommandWait, AnUnansweredOpenIsNotTriedAgain) {
  Rig rig;
  rig.write(MODE, 2.0F);

  rig.dispatch();

  EXPECT_EQ(rig.steps(), Results{HeaterWriteStepResult::NOT_ACKNOWLEDGED});
  EXPECT_TRUE(rig.hub.op_queue_.empty());
}

TEST(HubCommandWait, AStartWhoseLengthWentOutIsNotAskedAgain) {
  Rig rig;
  rig.hub.heater_controller_.set_run_length("ABC123", DeviceReading::BOILER_OVERRIDE_DURATION, 24.0F);
  rig.write(DeviceReading::BOILER_OVERRIDE, 1.0F);
  rig.accept(2);  // the length
  rig.busy();     // the start

  rig.dispatch();

  EXPECT_EQ(rig.steps(), Results{HeaterWriteStepResult::NOT_SENT});
  EXPECT_TRUE(rig.hub.op_queue_.empty()) << "asking again would send the length a second time";
}

// === Giving up ===

namespace {

/// Keep another controller's frames coming and dispatch until `elapsed_ms` after now.
void stay_busy(Rig &rig, uint32_t elapsed_ms) {
  for (uint32_t passed = 0; passed < elapsed_ms; passed += 500) {
    rig.foreign_frame();
    rig.dispatch();
    esphome::test_clock::advance_ms(500);
  }
}

}  // namespace

TEST(HubCommandWait, AWriteIsGivenUpAfterTenSecondsWithOneWarning) {
  for (const uint32_t start : {200000U, 0xFFFFFFFFU - 4000U}) {  // the second wraps millis() during the wait
    SCOPED_TRACE(start);
    Rig rig{start};
    const test::LogCapture log;
    rig.write(MODE, 2.0F);

    stay_busy(rig, TRANSFER_COMMAND_WAIT_MS);
    EXPECT_TRUE(rig.reports.empty()) << "not given up before the time is over";
    EXPECT_EQ(rig.hub.op_queue_.size(), 1u);

    rig.foreign_frame();
    rig.dispatch();

    EXPECT_EQ(rig.radio.get_send_count(), 0);
    EXPECT_EQ(rig.steps(), Results{HeaterWriteStepResult::NOT_SENT});
    EXPECT_EQ(rig.count(HeaterWriteReportKind::DONE), 1u);
    EXPECT_TRUE(rig.hub.op_queue_.empty());
    EXPECT_EQ(Rig::given_up_warnings(log), 1u);
  }
}

TEST(HubCommandWait, ACardShowsTheWaitingCommandAndTakesItBackWhenItIsGivenUp) {
  Rig rig;
  IOHomeBoilerClimate card;
  card.set_parent(&rig.hub);
  card.set_device_id("ABC123");
  card.setup();
  test::store_wire(rig.waiting(), MODE, static_cast<int>(BoilerHeatingMode::INTERNAL_SCHEDULING));
  test::store_reading(rig.waiting(), DeviceReading::ATLANTIC_HEATING_TARGET, 17.0F);
  rig.hub.registry_.notify("ABC123");
  rig.foreign_frame();
  const int published = card.publish_count_;

  auto call = card.make_call();
  call.set_mode(esphome::climate::CLIMATE_MODE_HEAT);
  call.set_target_temperature(21.0F);
  call.perform();
  EXPECT_EQ(card.publish_count_, published + 1) << "at once, before the queue ran";

  stay_busy(rig, TRANSFER_COMMAND_WAIT_MS);
  EXPECT_EQ(card.mode, esphome::climate::CLIMATE_MODE_HEAT) << "the command still waits";
  EXPECT_FLOAT_EQ(card.target_temperature, 21.0F);
  EXPECT_EQ(card.publish_count_, published + 1);

  stay_busy(rig, 500);

  EXPECT_TRUE(rig.hub.op_queue_.empty());
  EXPECT_EQ(rig.radio.get_send_count(), 0);
  EXPECT_EQ(card.mode, esphome::climate::CLIMATE_MODE_AUTO);
  EXPECT_FLOAT_EQ(card.target_temperature, 17.0F);
}

TEST(HubCommandWait, AUnitThatStaysBusyIsGivenUpAsNotSent) {
  Rig rig;
  const test::LogCapture log;
  rig.write(MODE, 2.0F);

  for (int attempt = 0; attempt < 20 && !rig.hub.op_queue_.empty(); attempt++) {
    rig.busy();
    rig.dispatch();
    esphome::test_clock::advance_ms(TRANSFER_COMMAND_QUIET_MS);
  }

  EXPECT_TRUE(rig.hub.op_queue_.empty());
  EXPECT_EQ(rig.steps(), Results{HeaterWriteStepResult::NOT_SENT});
  EXPECT_EQ(rig.count(HeaterWriteReportKind::DONE), 1u);
  EXPECT_EQ(Rig::given_up_warnings(log), 1u);
}

TEST(HubCommandWait, TheStepsAfterTheGivenUpOneFollowTheirUsualRules) {
  Rig rig;
  rig.foreign_frame();
  rig.hub.queue_heater_write({"ABC123", {{.target = MODE, .value = 2.0F}, {.target = COMFORT, .value = 20.0F}}});
  rig.dispatch();
  esphome::test_clock::advance_ms(TRANSFER_COMMAND_WAIT_MS);
  rig.busy();  // the last try of the first step
  rig.dispatch();
  ASSERT_TRUE(rig.reports.empty());
  rig.accept(2);

  rig.dispatch();

  EXPECT_EQ(rig.steps(), (Results{HeaterWriteStepResult::NOT_SENT, HeaterWriteStepResult::ACCEPTED}));
  EXPECT_EQ(rig.radio.get_send_count(), 4);
}

TEST(HubCommandWait, ARequestOfSeveralStepsIsGivenUpWithOneWarning) {
  Rig rig;
  const test::LogCapture log;
  rig.hub.queue_heater_write({"ABC123",
                              {{.target = MODE, .value = 2.0F},
                               {.target = COMFORT, .value = 20.0F},
                               {.target = DeviceReading::BOILER_OVERRIDE, .value = 1.0F}}});

  stay_busy(rig, TRANSFER_COMMAND_WAIT_MS + 500);

  EXPECT_EQ(rig.steps(), Results(3, HeaterWriteStepResult::NOT_SENT));
  EXPECT_EQ(rig.count(HeaterWriteReportKind::STEP_OVER), 3u);
  EXPECT_EQ(rig.count(HeaterWriteReportKind::DONE), 1u);
  EXPECT_EQ(rig.radio.get_send_count(), 0);
  EXPECT_EQ(log.count('W'), 1u);
}

TEST(HubCommandWait, TwoWritesWhoseTimeIsOverBothRunOnceTheUnitIsFree) {
  Rig rig;
  rig.write(MODE, 2.0F);
  rig.write(COMFORT, 20.0F);
  stay_busy(rig, TRANSFER_COMMAND_WAIT_MS - 500);
  esphome::test_clock::advance_ms(TRANSFER_COMMAND_QUIET_MS);

  rig.accept(1);
  rig.dispatch();
  rig.accept(2);
  rig.dispatch();

  EXPECT_EQ(rig.steps(), (Results{HeaterWriteStepResult::ACCEPTED, HeaterWriteStepResult::ACCEPTED}));
  EXPECT_EQ(rig.count(HeaterWriteReportKind::DONE), 2u);
}

TEST(HubCommandWait, ABusyAnswerAfterTheTimeIsOverEndsTheWrite) {
  Rig rig;
  const test::LogCapture log;
  rig.write(MODE, 2.0F);
  stay_busy(rig, TRANSFER_COMMAND_WAIT_MS - 500);
  esphome::test_clock::advance_ms(TRANSFER_COMMAND_QUIET_MS);

  rig.busy();
  rig.dispatch();
  rig.dispatch();

  EXPECT_EQ(rig.radio.get_send_count(), 1);
  EXPECT_EQ(rig.steps(), Results{HeaterWriteStepResult::NOT_SENT});
  EXPECT_EQ(rig.count(HeaterWriteReportKind::DONE), 1u);
  EXPECT_EQ(Rig::given_up_warnings(log), 1u);
  EXPECT_TRUE(rig.hub.op_queue_.empty());
}

TEST(HubCommandWait, AWriteBehindAHeldOneCountsItsOwnWaitFromThenOn) {
  Rig rig;
  rig.write(MODE, 2.0F);
  rig.write(COMFORT, 20.0F);

  stay_busy(rig, TRANSFER_COMMAND_WAIT_MS);
  rig.foreign_frame();
  rig.dispatch();
  rig.dispatch();

  EXPECT_EQ(rig.steps(), (Results{HeaterWriteStepResult::NOT_SENT, HeaterWriteStepResult::NOT_SENT}));
  EXPECT_TRUE(rig.hub.op_queue_.empty()) << "both failed about ten seconds after they were given";
}

TEST(HubCommandWait, ANewerCommandReplacesAWaitingOneAndGetsItsOwnTime) {
  Rig rig;
  const uint32_t first = rig.write(MODE, 2.0F);
  stay_busy(rig, TRANSFER_COMMAND_WAIT_MS - 1000);

  rig.write(MODE, 3.0F);
  ASSERT_EQ(rig.reports.size(), 1u);
  EXPECT_EQ(rig.reports[0].ticket, first);
  EXPECT_EQ(rig.reports[0].kind, HeaterWriteReportKind::DROPPED);
  stay_busy(rig, 5000);

  EXPECT_EQ(rig.hub.op_queue_.size(), 1u) << "the newer command has its own ten seconds";
}

// === The read-back ===

TEST(HubCommandWait, TheReadBackOfAWriteStartsAfterTheShortQuietTime) {
  esphome::test_scheduler::clear();
  Rig rig;
  rig.hub.set_device_reading_poll_interval("ABC123", MODE, DEVICE_READING_MIN_INTERVAL_MS);
  rig.write(MODE, 2.0F);
  rig.accept(1);
  rig.dispatch();
  ASSERT_EQ(rig.radio.get_send_count(), 3);
  rig.foreign_frame();

  esphome::test_scheduler::run_until(esphome::millis() + TRANSFER_COMMAND_QUIET_MS + 2 * TRANSFER_FOREIGN_RETRY_MS);

  EXPECT_GT(rig.radio.get_send_count(), 3) << "long before the fifteen seconds of a scheduled read";
  esphome::test_scheduler::clear();
}

TEST(HubCommandWait, AWriteBehindAReadBackOfItsUnitWaitsForItsEndAndIsNotGivenUp) {
  esphome::test_scheduler::clear();
  Rig rig;
  rig.hub.set_device_reading_poll_interval("ABC123", MODE, DEVICE_READING_MIN_INTERVAL_MS);
  rig.write(MODE, 2.0F);
  rig.accept(1);
  rig.dispatch();
  rig.reply(CMD_TRANSFER_OPEN_RESP, {0x10, 0x00, 0x00, 0x03});
  esphome::test_scheduler::run_until(esphome::millis() + 1);
  ASSERT_TRUE(rig.hub.transfer_open_to("ABC123")) << "precondition: the read-back is open";
  const int sent_before = rig.radio.get_send_count();

  rig.write(COMFORT, 20.0F);
  rig.dispatch();
  esphome::test_clock::advance_ms(TRANSFER_COMMAND_WAIT_MS + 1000);
  rig.dispatch();
  EXPECT_EQ(rig.radio.get_send_count(), sent_before);
  EXPECT_EQ(rig.hub.op_queue_.size(), 1u) << "held, not given up";

  for (int pass = 0; pass < 10 && rig.hub.transfer_open_to("ABC123"); pass++) {
    esphome::test_scheduler::run_due();
    esphome::test_clock::advance_ms(TRANSFER_STEP_GAP_MS);
  }
  ASSERT_FALSE(rig.hub.transfer_open_to("ABC123"));
  rig.accept(2);
  rig.dispatch();

  EXPECT_EQ(rig.steps(), (Results{HeaterWriteStepResult::ACCEPTED, HeaterWriteStepResult::ACCEPTED}));
  esphome::test_scheduler::clear();
}

// === Around a held write ===

TEST(HubCommandWait, AHeldWriteOfARemovedDeviceEndsWithOneLastReport) {
  Rig rig;
  rig.foreign_frame();
  rig.write(MODE, 2.0F);
  rig.dispatch();
  rig.waiting().registered_by_pairing = true;
  ASSERT_TRUE(rig.hub.registry_.remove_registered_by_pairing("ABC123"));

  rig.dispatch();

  EXPECT_EQ(rig.radio.get_send_count(), 0);
  EXPECT_EQ(rig.steps(), Results{HeaterWriteStepResult::NOT_SENT});
  EXPECT_EQ(rig.count(HeaterWriteReportKind::DONE), 1u);
}

TEST(HubCommandWait, APollBehindAHeldWriteStillYieldsWhileBackgroundWorkIsNotAllowed) {
  Rig rig;
  rig.foreign_frame();
  rig.write(MODE, 2.0F);
  rig.hub.op_queue_.enqueue_request_status("DEF456");
  rig.hub.set_radio_test_mode(true);

  rig.dispatch();

  EXPECT_EQ(rig.radio.get_send_count(), 0);
  EXPECT_EQ(rig.hub.op_queue_.size(), 2u);
}

TEST(HubCommandWait, PairingKeepsAHeldWriteAndRunsAheadOfIt) {
  Rig rig;
  rig.foreign_frame();
  rig.write(MODE, 2.0F);
  rig.hub.op_queue_.enqueue_request_status("DEF456");

  rig.hub.op_queue_.enqueue_discover_and_pair();

  ASSERT_EQ(rig.hub.op_queue_.size(), 2u) << "the poll is flushed, the write stays";
  EXPECT_EQ(rig.hub.op_queue_[0].type, PendingOperationType::DISCOVER_AND_PAIR);
  EXPECT_EQ(rig.hub.op_queue_[1].type, PendingOperationType::HEATER_WRITE);
}
