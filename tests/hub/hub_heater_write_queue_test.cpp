/// @file hub_heater_write_queue_test.cpp
/// @brief A heater write queued through the heating port: the hub runs it from its loop, ahead of waiting polls, and
/// reports every step and the end by the request's ticket (ADR 0141).

#include "hub_core.h"
#include "proto_heating.h"

#include "management_test_fixture.h"

#include <gtest/gtest.h>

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

TEST(HubHeaterWriteQueue, EveryReportCarriesTheTicketOfItsRequestAndTheLastOneEndsIt) {
  Rig rig;
  const uint32_t ticket = rig.hub.queue_heater_write(Rig::switch_on());

  rig.hub.process_pending_operation_();

  ASSERT_GE(rig.reports.size(), 2u);
  for (const HeaterWriteReport &report : rig.reports)
    EXPECT_EQ(report.ticket, ticket);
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
  ASSERT_EQ(rig.reports.size(), 2u);
  EXPECT_EQ(rig.reports[0].kind, HeaterWriteReportKind::STEP);
  EXPECT_EQ(rig.reports[0].result, HeaterWriteStepResult::NOT_SENT);
  EXPECT_EQ(rig.reports[1].kind, HeaterWriteReportKind::DONE);
  EXPECT_EQ(rig.reports[1].ticket, ticket);
}

TEST(HubHeaterWriteQueue, ARequestWhileTheHubIsNotSetUpEndsWithNotSentReports) {
  Rig rig;
  rig.hub.initialized_ = false;
  rig.hub.queue_heater_write(Rig::switch_on());

  rig.hub.process_pending_operation_();

  EXPECT_TRUE(rig.radio.get_tx_configs().empty());
  ASSERT_EQ(rig.reports.size(), 2u);
  EXPECT_EQ(rig.reports[0].result, HeaterWriteStepResult::NOT_SENT);
  EXPECT_EQ(rig.reports[1].kind, HeaterWriteReportKind::DONE);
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
