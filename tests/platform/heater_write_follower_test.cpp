/// @file heater_write_follower_test.cpp
/// @brief Tests for HeaterWriteFollower (platform_entity_base.h): the set of an entity's live requests and its bound.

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

  ASSERT_EQ(seen.size(), 4u);
  EXPECT_EQ(seen[0], std::make_pair(1u, HeaterWriteReportKind::STEP));
  EXPECT_EQ(seen[1], std::make_pair(1u, HeaterWriteReportKind::DONE));
  EXPECT_EQ(seen[3], std::make_pair(2u, HeaterWriteReportKind::DONE));
}

TEST(HeaterWriteFollower, TheReportsOfAnotherRequestAreNotFollowed) {
  test::HeatingPortDouble port;
  HeaterWriteFollower follower;
  int seen = 0;
  follower.follow(&port, [&seen](const HeaterWriteReport &) { ++seen; });
  follower.queue(port, one_step_request());

  port.report_heater_write({.ticket = 99, .kind = HeaterWriteReportKind::DONE});

  EXPECT_EQ(seen, 0);
  EXPECT_TRUE(follower.waiting());
}

TEST(HeaterWriteFollower, ARequestThatIsOverIsNotFollowedAgain) {
  test::HeatingPortDouble port;
  HeaterWriteFollower follower;
  int seen = 0;
  follower.follow(&port, [&seen](const HeaterWriteReport &) { ++seen; });
  follower.queue(port, one_step_request());

  port.report_heater_write({.ticket = 1, .kind = HeaterWriteReportKind::DROPPED});
  port.report_heater_write({.ticket = 1, .kind = HeaterWriteReportKind::DONE});

  EXPECT_EQ(seen, 1);
  EXPECT_FALSE(follower.waiting());
}

TEST(HeaterWriteFollower, MoreRequestsThanTheBoundStopFollowingTheOldestAndNeverOverflow) {
  test::HeatingPortDouble port;
  HeaterWriteFollower follower;
  std::vector<uint32_t> followed;
  follower.follow(&port, [&followed](const HeaterWriteReport &report) { followed.push_back(report.ticket); });

  const uint32_t queued = static_cast<uint32_t>(HeaterWriteFollower::MAX_LIVE_REQUESTS) + 1;
  for (uint32_t i = 0; i < queued; ++i)
    follower.queue(port, one_step_request());
  for (uint32_t ticket = 1; ticket <= queued; ++ticket)
    port.report_heater_write({.ticket = ticket, .kind = HeaterWriteReportKind::DONE});

  EXPECT_EQ(followed.size(), HeaterWriteFollower::MAX_LIVE_REQUESTS) << "the oldest request is no longer followed";
  EXPECT_EQ(followed.front(), 2u);
  EXPECT_FALSE(follower.waiting());
}
