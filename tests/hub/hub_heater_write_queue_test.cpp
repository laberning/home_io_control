/// @file hub_heater_write_queue_test.cpp
/// @brief A heater write queued through the heating port: the hub runs it from its loop, ahead of waiting polls, and
/// reports every step and the end by the request's ticket (ADR 0141).

#include "hub_core.h"
#include "proto_commands.h"
#include "proto_heating.h"

#include "management_test_fixture.h"
#include "reading_store.h"

#include <gtest/gtest.h>

#include <optional>
#include <vector>

using namespace esphome::home_io_control;
using namespace management_test;

namespace {

class QueueHub : public TestableManagementComponent {
 public:
  using IOHomeControlComponent::process_pending_operation_;
};

/// A hub with a heater with a night light, "ABC123", on a MockRadio, collecting the heater write reports.
struct Rig {
  QueueHub hub;
  MockRadio radio;
  std::vector<HeaterWriteReport> reports;

  Rig() {
    setup_component(hub, radio);
    test::set_kind(*hub.get_device("ABC123"), DeviceType::ELECTRICAL_HEATER, 1, DeviceModel::HEATER_WITH_LIGHT);
    hub.add_heater_write_report_callback([this](const HeaterWriteReport &report) { reports.push_back(report); });
  }

  static HeaterWriteRequest switch_on(const std::string &device_id = "ABC123") {
    return {device_id, {{.target = DeviceRegister::NIGHT_LIGHT, .value = 1.0F, .read_back = true}}};
  }
};

}  // namespace

TEST(HubHeaterWriteQueue, QueueingSendsNothingAndTheLoopRunsTheRequest) {
  Rig rig;

  const uint32_t ticket = rig.hub.queue_heater_write(Rig::switch_on());

  EXPECT_NE(ticket, 0u);
  EXPECT_TRUE(rig.radio.get_tx_configs().empty()) << "the call returns without a radio exchange";
  EXPECT_TRUE(rig.reports.empty());
  ASSERT_EQ(rig.hub.op_queue_.size(), 1u);
  EXPECT_EQ(rig.hub.op_queue_.front().type, PendingOperationType::HEATER_WRITE);

  rig.hub.process_pending_operation_();

  EXPECT_FALSE(rig.radio.get_tx_configs().empty()) << "the write goes out when the hub runs it";
  EXPECT_TRUE(rig.hub.op_queue_.empty());
}

TEST(HubHeaterWriteQueue, EveryReportCarriesTheTicketAndTheOriginOfItsRequestAndTheLastOneEndsIt) {
  Rig rig;
  const int entity = 0;
  HeaterWriteRequest request = Rig::switch_on();
  request.origin = &entity;
  const uint32_t ticket = rig.hub.queue_heater_write(request);

  rig.hub.process_pending_operation_();

  ASSERT_GE(rig.reports.size(), 2u);
  for (const HeaterWriteReport &report : rig.reports) {
    EXPECT_EQ(report.ticket, ticket);
    EXPECT_EQ(report.origin, &entity);
  }
  EXPECT_EQ(rig.reports.front().kind, HeaterWriteReportKind::STEP);
  EXPECT_EQ(rig.reports.back().kind, HeaterWriteReportKind::DONE);
}

TEST(HubHeaterWriteQueue, AWriteRunsAheadOfAWaitingPollOfItsDeviceAndThePollStays) {
  Rig rig;
  rig.hub.queue_request_device_status("ABC123");
  rig.hub.queue_heater_write(Rig::switch_on());

  ASSERT_EQ(rig.hub.op_queue_.size(), 2u);
  EXPECT_EQ(rig.hub.op_queue_[0].type, PendingOperationType::HEATER_WRITE);
  EXPECT_EQ(rig.hub.op_queue_[1].type, PendingOperationType::REQUEST_STATUS);
}

TEST(HubHeaterWriteQueue, ANewerRequestForTheSameRegisterReportsTheReplacedOneAsDroppedAtOnce) {
  Rig rig;
  const uint32_t first = rig.hub.queue_heater_write(Rig::switch_on());

  const uint32_t second = rig.hub.queue_heater_write(
      {"ABC123", {{.target = DeviceRegister::NIGHT_LIGHT, .value = 0.0F, .read_back = true}}});

  ASSERT_EQ(rig.reports.size(), 1u);
  EXPECT_EQ(rig.reports[0].ticket, first);
  EXPECT_EQ(rig.reports[0].kind, HeaterWriteReportKind::DROPPED);
  EXPECT_EQ(rig.hub.op_queue_.size(), 1u);
  EXPECT_NE(second, first);

  rig.reports.clear();
  rig.hub.process_pending_operation_();
  for (const HeaterWriteReport &report : rig.reports)
    EXPECT_EQ(report.ticket, second) << "the replaced request never runs";
}

TEST(HubHeaterWriteQueue, ARequestForADeviceTheHubDoesNotKnowEndsWithNotSentReportsAndSendsNothing) {
  Rig rig;
  const uint32_t ticket = rig.hub.queue_heater_write(Rig::switch_on("123456"));

  rig.hub.process_pending_operation_();

  EXPECT_TRUE(rig.radio.get_tx_configs().empty());
  ASSERT_EQ(rig.reports.size(), 3u);
  EXPECT_EQ(rig.reports[0].kind, HeaterWriteReportKind::STEP);
  EXPECT_EQ(rig.reports[0].result, HeaterWriteStepResult::NOT_SENT);
  EXPECT_EQ(rig.reports[1].kind, HeaterWriteReportKind::STEP_OVER);
  EXPECT_EQ(rig.reports[2].kind, HeaterWriteReportKind::DONE);
  EXPECT_EQ(rig.reports[2].ticket, ticket);
}

TEST(HubHeaterWriteQueue, ARequestWhileTheHubIsNotSetUpEndsWithNotSentReports) {
  Rig rig;
  rig.hub.initialized_ = false;
  rig.hub.queue_heater_write(Rig::switch_on());

  rig.hub.process_pending_operation_();

  EXPECT_TRUE(rig.radio.get_tx_configs().empty());
  ASSERT_EQ(rig.reports.size(), 3u);
  EXPECT_EQ(rig.reports[0].result, HeaterWriteStepResult::NOT_SENT);
  EXPECT_EQ(rig.reports[1].kind, HeaterWriteReportKind::STEP_OVER);
  EXPECT_EQ(rig.reports[2].kind, HeaterWriteReportKind::DONE);
}

TEST(HubHeaterWriteQueue, TheHubIsIdleAgainAfterTheRequestRanAndRunsTheNextOperation) {
  Rig rig;
  rig.hub.queue_heater_write(Rig::switch_on());
  rig.hub.queue_request_device_status("ABC123");

  rig.hub.process_pending_operation_();
  EXPECT_FALSE(rig.hub.radio_work_running());
  const size_t sent_by_write = rig.radio.get_tx_configs().size();
  rig.hub.process_pending_operation_();

  EXPECT_GT(rig.radio.get_tx_configs().size(), sent_by_write) << "the poll ran after the write";
  EXPECT_TRUE(rig.hub.op_queue_.empty());
}

// === Writes of one device keep the order they were given in ===

namespace {

using Bytes = std::vector<uint8_t>;

constexpr uint8_t DIR_GET = 0x60;
constexpr uint8_t DIR_SET = 0x61;
constexpr uint8_t FAMILY_HEATER = 0x01;
constexpr uint8_t REG_MODE = 0x00;
constexpr uint8_t REG_COMFORT = 0x03;
constexpr uint8_t REG_OVERRIDE = 0x1D;
constexpr uint8_t REG_IN_FORCE = 0x2A;  ///< The temperature in force, which this radiator reports.
constexpr uint8_t MODE_MANUAL = static_cast<uint8_t>(HeatingMode::MANUAL);
constexpr uint8_t MODE_PROG = static_cast<uint8_t>(HeatingMode::PROG);

/// A frame the hub is expected to send (command byte, then its data), and the heater's answer to it.
struct ScriptedFrame {
  Bytes wire;
  Bytes answer;  ///< The data of the acknowledgement, which echoes register and value.
};

ScriptedFrame register_read(uint8_t reg, const Bytes &value) {
  Bytes answer = {0x0C, DIR_GET, FAMILY_HEATER, reg};
  answer.insert(answer.end(), value.begin(), value.end());
  return {{CMD_WRITE_PRIVATE, 0x0C, DIR_GET, FAMILY_HEATER, reg}, answer};
}

ScriptedFrame register_write(uint8_t reg, const Bytes &value) {
  Bytes wire = {CMD_WRITE_PRIVATE, 0x0C, DIR_SET, FAMILY_HEATER, reg};
  wire.insert(wire.end(), value.begin(), value.end());
  Bytes answer = {0x0C, DIR_SET, FAMILY_HEATER, reg};
  answer.insert(answer.end(), value.begin(), value.end());
  return {wire, answer};
}

/// A hub with a setpoint radiator "ABC123" that holds the heating mode and reports a temperature in force, on a
/// MockRadio that answers the frames of a script one by one.
struct RadiatorRig {
  QueueHub hub;
  MockRadio radio;
  std::vector<HeaterWriteReport> reports;

  explicit RadiatorRig(HeatingMode mode) {
    setup_component(hub, radio);
    test::set_kind(*hub.get_device("ABC123"), DeviceType::ELECTRICAL_HEATER, 1);
    test::set_in_force_support(*hub.get_device("ABC123"), InForceSupport::REPORTED);
    test::store_reading(*hub.get_device("ABC123"), DeviceReading::MODE, static_cast<int16_t>(mode));
    hub.add_heater_write_report_callback([this](const HeaterWriteReport &report) { reports.push_back(report); });
  }

  /// Answer the frames of @p script in order, each one once it has been sent.
  void script(const std::vector<ScriptedFrame> &script) {
    int sent = 0;
    for (const ScriptedFrame &frame : script) {
      radio.queue_rx_hold_until_sent(++sent);
      radio.queue_rx(test::make_rx_packet(
          test::make_device_reply(hub.node_id_, CMD_WRITE_PRIVATE_ACK, frame.answer, test::DEVICE_ABC123_ID)));
    }
  }

  void run_all() {
    for (int pass = 0; pass < 16 && !hub.op_queue_.empty(); ++pass)
      hub.process_pending_operation_();
  }

  /// The command byte and data of every frame sent, in order.
  [[nodiscard]] std::vector<Bytes> sent() const {
    std::vector<Bytes> frames;
    for (const auto &raw : radio.get_sent_data())
      frames.emplace_back(raw.begin() + 8, raw.end());
    return frames;
  }

  static HeaterWriteRequest climate(HeatingWriteRequest step) { return {"ABC123", {{.target = step}}}; }
  static HeaterWriteRequest target(float target_c) {
    return climate({.kind = HeatingWriteKind::TARGET, .target_c = target_c});
  }
  static HeaterWriteRequest mode(HeatingHvacMode hvac) {
    return climate({.kind = HeatingWriteKind::MODE, .hvac = hvac});
  }
  static HeaterWriteRequest program() {
    return climate({.kind = HeatingWriteKind::PRESET, .preset = HeatingPresetId::CUSTOM, .custom_name = "Program"});
  }
};

}  // namespace

TEST(HubHeaterWriteOrder, TargetPresetTargetRunInThatOrderAndTheSecondTargetMeetsTheProgramme) {
  RadiatorRig rig(HeatingMode::MANUAL);
  rig.script({register_read(REG_MODE, {MODE_MANUAL}), register_write(REG_COMFORT, {0xC8, 0x00}),
              register_read(REG_COMFORT, {0xC8, 0x00}), register_write(REG_MODE, {MODE_PROG}),
              register_read(REG_MODE, {MODE_PROG}), register_read(REG_IN_FORCE, {0xAF, 0x00}),
              register_read(REG_MODE, {MODE_PROG}), register_read(REG_OVERRIDE, {0x00, 0x00}),
              register_read(REG_IN_FORCE, {0xAF, 0x00}), register_read(REG_COMFORT, {0xC8, 0x00}),
              register_write(REG_OVERRIDE, {0xDC, 0x00}), register_read(REG_OVERRIDE, {0xDC, 0x00})});

  rig.hub.queue_heater_write(RadiatorRig::target(20.0F));
  rig.hub.queue_heater_write(RadiatorRig::program());
  rig.hub.queue_heater_write(RadiatorRig::target(22.0F));
  ASSERT_EQ(rig.hub.op_queue_.size(), 3u) << "nothing is replaced: the preset sits between the two targets";
  rig.run_all();

  const std::vector<Bytes> expected = {
      register_read(REG_MODE, {MODE_MANUAL}).wire,     register_write(REG_COMFORT, {0xC8, 0x00}).wire,
      register_read(REG_COMFORT, {0xC8, 0x00}).wire,   register_write(REG_MODE, {MODE_PROG}).wire,
      register_read(REG_MODE, {MODE_PROG}).wire,       register_read(REG_IN_FORCE, {0xAF, 0x00}).wire,
      register_read(REG_MODE, {MODE_PROG}).wire,       register_read(REG_OVERRIDE, {0x00, 0x00}).wire,
      register_read(REG_IN_FORCE, {0xAF, 0x00}).wire,  register_read(REG_COMFORT, {0xC8, 0x00}).wire,
      register_write(REG_OVERRIDE, {0xDC, 0x00}).wire, register_read(REG_OVERRIDE, {0xDC, 0x00}).wire};
  EXPECT_EQ(rig.sent(), expected) << "comfort 20, then the programme, then an override of 22";
  for (const HeaterWriteReport &report : rig.reports)
    EXPECT_NE(report.kind, HeaterWriteReportKind::DROPPED);
}

TEST(HubHeaterWriteOrder, TargetTargetSendsOnlyTheLastAndReportsTheFirstAsDropped) {
  RadiatorRig rig(HeatingMode::MANUAL);
  rig.script({register_read(REG_MODE, {MODE_MANUAL}), register_write(REG_COMFORT, {0xDC, 0x00}),
              register_read(REG_COMFORT, {0xDC, 0x00})});
  int origin = 0;
  HeaterWriteRequest first = RadiatorRig::target(20.0F);
  first.origin = &origin;

  const uint32_t first_ticket = rig.hub.queue_heater_write(first);
  const uint32_t second_ticket = rig.hub.queue_heater_write(RadiatorRig::target(22.0F));

  ASSERT_EQ(rig.reports.size(), 1u);
  EXPECT_EQ(rig.reports[0].kind, HeaterWriteReportKind::DROPPED);
  EXPECT_EQ(rig.reports[0].ticket, first_ticket);
  EXPECT_EQ(rig.reports[0].origin, &origin) << "the dropped report names the entity that asked for the first";
  EXPECT_EQ(rig.hub.op_queue_.size(), 1u);
  rig.run_all();
  const std::vector<Bytes> expected = {register_read(REG_MODE, {MODE_MANUAL}).wire,
                                       register_write(REG_COMFORT, {0xDC, 0x00}).wire,
                                       register_read(REG_COMFORT, {0xDC, 0x00}).wire};
  EXPECT_EQ(rig.sent(), expected);
  EXPECT_EQ(rig.reports.back().kind, HeaterWriteReportKind::DONE);
  EXPECT_EQ(rig.reports.back().ticket, second_ticket);
}

TEST(HubHeaterWriteOrder, ModeTargetModeAreThreeRequestsAndNothingIsReportedDropped) {
  RadiatorRig rig(HeatingMode::MANUAL);
  rig.hub.queue_heater_write(RadiatorRig::mode(HeatingHvacMode::HEAT));
  rig.hub.queue_heater_write(RadiatorRig::target(20.0F));
  rig.hub.queue_heater_write(RadiatorRig::mode(HeatingHvacMode::OFF));

  EXPECT_EQ(rig.hub.op_queue_.size(), 3u);
  EXPECT_TRUE(rig.reports.empty());
}

TEST(HubHeaterWriteOrder, AWaterHeaterModeTargetModeAndTargetAwayTargetAreNotReplaced) {
  QueueHub hub;
  MockRadio radio;
  setup_component(hub, radio);
  test::set_kind(*hub.get_device("ABC123"), DeviceType::DOMESTIC_HOT_WATER);
  std::vector<HeaterWriteReport> reports;
  hub.add_heater_write_report_callback([&reports](const HeaterWriteReport &report) { reports.push_back(report); });
  const auto reading = [](DeviceReading what, float value) -> HeaterWriteRequest {
    return {"ABC123", {{.target = what, .value = value}}};
  };

  hub.queue_heater_write(reading(DeviceReading::HOT_WATER_MODE, 1.0F));
  hub.queue_heater_write(reading(DeviceReading::HOT_WATER_TARGET, 54.0F));
  hub.queue_heater_write(reading(DeviceReading::HOT_WATER_MODE, 2.0F));
  hub.queue_heater_write(reading(DeviceReading::HOT_WATER_TARGET, 50.0F));
  hub.queue_heater_write(reading(DeviceReading::HOT_WATER_AWAY, 1.0F));
  hub.queue_heater_write(reading(DeviceReading::HOT_WATER_TARGET, 52.0F));

  EXPECT_EQ(hub.op_queue_.size(), 6u);
  EXPECT_TRUE(reports.empty());
}

TEST(HubHeaterWriteOrder, AWriteOfAnotherDeviceBetweenTwoWritesOfOneDeviceStillLetsTheNewerReplace) {
  RadiatorRig rig(HeatingMode::MANUAL);
  const uint32_t first = rig.hub.queue_heater_write(RadiatorRig::target(20.0F));
  rig.hub.queue_heater_write({"123456", {{.target = DeviceRegister::NIGHT_LIGHT, .value = 1.0F}}});

  rig.hub.queue_heater_write(RadiatorRig::target(22.0F));

  ASSERT_EQ(rig.reports.size(), 1u);
  EXPECT_EQ(rig.reports[0].ticket, first);
  EXPECT_EQ(rig.reports[0].kind, HeaterWriteReportKind::DROPPED);
  EXPECT_EQ(rig.hub.op_queue_.size(), 2u);
}
