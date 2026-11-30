/// @file heater_write_follower_test.cpp
/// @brief Tests for HeaterWriteFollower (platform_entity_base.h): an entity's own reports and the count of its requests
/// that are not over.

#include "hub_port_doubles.h"
#include "platform_entity_base.h"

#include <gtest/gtest.h>

#include <vector>

using namespace esphome::home_io_control;

namespace {

/// A request that writes one register of a heater.
HeaterWriteRequest one_step_request() { return {"ABC123", {{.target = DeviceRegister::NIGHT_LIGHT, .value = 1.0F}}}; }

/// A port that, like the hub, reports the waiting request a newer one replaces as dropped from inside
/// queue_heater_write(), before it returns the newer one's ticket.
class ReplacingPort : public test::HeatingPortDouble {
 public:
  uint32_t queue_heater_write(const HeaterWriteRequest &request) override {
    const uint32_t ticket = HeatingPortDouble::queue_heater_write(request);
    if (ticket > 1)
      this->report_heater_write({.ticket = ticket - 1, .kind = HeaterWriteReportKind::DROPPED});
    return ticket;
  }
};

}  // namespace

TEST(HeaterWriteFollower, ARequestReplacedWhileTheNewerOneIsQueuedLeavesTheEntityWaiting) {
  ReplacingPort port;
  HeaterWriteFollower follower;
  std::vector<std::pair<HeaterWriteReportKind, bool>> seen;  // each report, and whether waiting() held then
  follower.follow(&port, [&](const HeaterWriteReport &report) { seen.emplace_back(report.kind, follower.waiting()); });

  follower.queue(port, one_step_request());
  follower.queue(port, one_step_request());

  ASSERT_EQ(seen.size(), 1u);
  EXPECT_EQ(seen[0].first, HeaterWriteReportKind::DROPPED) << "the first request's last report";
  EXPECT_TRUE(seen[0].second) << "the newer request is not over: its end is still to come";
  port.finish_heater_write({HeaterWriteStepResult::ACCEPTED}, 2);
  EXPECT_FALSE(follower.waiting());
}

TEST(HeaterWriteFollower, EveryLiveRequestIsFollowedUntilItsOwnLastReport) {
  test::HeatingPortDouble port;
  HeaterWriteFollower follower;
  std::vector<std::pair<uint32_t, HeaterWriteReportKind>> seen;
  follower.follow(&port, [&seen](const HeaterWriteReport &report) { seen.emplace_back(report.ticket, report.kind); });

  follower.queue(port, one_step_request());
  follower.queue(port, one_step_request());
  EXPECT_TRUE(follower.waiting());

  port.finish_heater_write({HeaterWriteStepResult::ACCEPTED}, 1);
  EXPECT_TRUE(follower.waiting()) << "the second request is still live";
  port.finish_heater_write({HeaterWriteStepResult::ACCEPTED}, 2);
  EXPECT_FALSE(follower.waiting());

  ASSERT_EQ(seen.size(), 6u);
  EXPECT_EQ(seen[0], std::make_pair(1u, HeaterWriteReportKind::STEP));
  EXPECT_EQ(seen[1], std::make_pair(1u, HeaterWriteReportKind::STEP_OVER));
  EXPECT_EQ(seen[2], std::make_pair(1u, HeaterWriteReportKind::DONE));
  EXPECT_EQ(seen[5], std::make_pair(2u, HeaterWriteReportKind::DONE));
}

TEST(HeaterWriteFollower, TheReportsOfAStepDoNotEndARequestOnlyItsLastReportDoes) {
  test::HeatingPortDouble port;
  HeaterWriteFollower follower;
  follower.follow(&port, [](const HeaterWriteReport &) {});
  follower.queue(port, one_step_request());

  port.report_heater_step(1, 0);
  port.report_heater_step_over(1, 0);
  EXPECT_TRUE(follower.waiting()) << "both moments of a step are reports inside the request";

  port.report_heater_write({.ticket = 1, .kind = HeaterWriteReportKind::DONE});
  EXPECT_FALSE(follower.waiting());
}

TEST(HeaterWriteFollower, TheReportsOfAnotherEntitysRequestAreIgnoredEvenForTheSameDeviceAndTicket) {
  test::HeatingPortDouble port;
  HeaterWriteFollower mine;
  HeaterWriteFollower other;
  int seen_by_mine = 0;
  int seen_by_other = 0;
  mine.follow(&port, [&seen_by_mine](const HeaterWriteReport &) { ++seen_by_mine; });
  other.follow(&port, [&seen_by_other](const HeaterWriteReport &) { ++seen_by_other; });
  mine.queue(port, one_step_request());
  other.queue(port, one_step_request());

  port.finish_heater_write({HeaterWriteStepResult::ACCEPTED}, 2);

  EXPECT_EQ(seen_by_mine, 0);
  EXPECT_TRUE(mine.waiting()) << "a report of the other entity's request does not end mine";
  EXPECT_EQ(seen_by_other, 3);
  EXPECT_FALSE(other.waiting());
}

TEST(HeaterWriteFollower, AReportWithNoOriginOrAForeignOneIsNotFollowed) {
  test::HeatingPortDouble port;
  HeaterWriteFollower follower;
  int seen = 0;
  follower.follow(&port, [&seen](const HeaterWriteReport &) { ++seen; });
  follower.queue(port, one_step_request());
  const int foreign = 0;

  port.report_heater_write({.ticket = 99, .kind = HeaterWriteReportKind::DONE});
  port.report_heater_write({.ticket = 1, .origin = &foreign, .kind = HeaterWriteReportKind::DONE});

  EXPECT_EQ(seen, 0);
  EXPECT_TRUE(follower.waiting());
}

TEST(HeaterWriteFollower, DoneAndDroppedEachEndExactlyOneRequest) {
  test::HeatingPortDouble port;
  HeaterWriteFollower follower;
  follower.follow(&port, [](const HeaterWriteReport &) {});
  follower.queue(port, one_step_request());
  follower.queue(port, one_step_request());

  port.report_heater_write({.ticket = 1, .kind = HeaterWriteReportKind::DROPPED});
  EXPECT_TRUE(follower.waiting()) << "one request is still not over";
  port.report_heater_write({.ticket = 2, .kind = HeaterWriteReportKind::DONE});
  EXPECT_FALSE(follower.waiting());
}

TEST(HeaterWriteFollower, AnyNumberOfRequestsIsFollowedToTheEndWithNothingDropped) {
  test::HeatingPortDouble port;
  HeaterWriteFollower follower;
  size_t over = 0;
  follower.follow(&port, [&over](const HeaterWriteReport &report) {
    over += report.kind == HeaterWriteReportKind::DONE || report.kind == HeaterWriteReportKind::DROPPED ? 1 : 0;
  });

  constexpr uint32_t REQUESTS = 20;
  for (uint32_t i = 0; i < REQUESTS; ++i)
    follower.queue(port, one_step_request());
  for (uint32_t ticket = 1; ticket < REQUESTS; ++ticket) {
    port.finish_heater_write({HeaterWriteStepResult::ACCEPTED}, ticket);
    EXPECT_TRUE(follower.waiting()) << "request " << REQUESTS << " is still not over";
  }
  port.finish_heater_write({HeaterWriteStepResult::ACCEPTED}, REQUESTS);

  EXPECT_EQ(over, REQUESTS) << "every request, the oldest too, delivered its last report";
  EXPECT_FALSE(follower.waiting());
}

TEST(HeaterWriteFollower, TheQueuedRequestCarriesTheFollowersOriginAndTheRequestOfTheCallerIsLeftAlone) {
  test::HeatingPortDouble port;
  HeaterWriteFollower follower;
  follower.follow(&port, [](const HeaterWriteReport &) {});
  const HeaterWriteRequest request = one_step_request();

  follower.queue(port, request);

  ASSERT_EQ(port.heater_writes.size(), 1u);
  EXPECT_EQ(port.heater_writes[0].origin, &follower);
  EXPECT_EQ(request.origin, nullptr);
}
