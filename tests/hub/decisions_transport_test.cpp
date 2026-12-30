/// @file decisions_transport_test.cpp
/// @brief The rule for a command to a unit whose commands wait (ADR 0178): run, wait or give up, and the quiet time.

#include "decisions_transport.h"
#include "device_types.h"

#include <gtest/gtest.h>

#include <optional>

using namespace esphome::home_io_control;
using decisions::command_wait;
using decisions::CommandWait;
using decisions::TransportUse;

TEST(DecisionsTransport, AFreeTransportRunsTheCommandAndAUsedOneMakesItWait) {
  EXPECT_EQ(command_wait(TransportUse::FREE, std::nullopt, std::nullopt, 5000), CommandWait::RUN);
  EXPECT_EQ(command_wait(TransportUse::FOREIGN, std::nullopt, std::nullopt, 5000), CommandWait::WAIT);
}

TEST(DecisionsTransport, ACommandThatWasTurnedAwayPausesForTheShortQuietTime) {
  EXPECT_EQ(command_wait(TransportUse::FREE, 5000, 5000, 5000 + TRANSFER_COMMAND_QUIET_MS - 1), CommandWait::WAIT);
  EXPECT_EQ(command_wait(TransportUse::FREE, 5000, 5000, 5000 + TRANSFER_COMMAND_QUIET_MS), CommandWait::RUN);
}

TEST(DecisionsTransport, ABusyUnitIsGivenUpTenSecondsAfterTheWaitBegan) {
  for (const uint32_t since : {5000U, 0xFFFFFFFFU - 4000U}) {  // the second wraps millis()
    EXPECT_EQ(command_wait(TransportUse::FOREIGN, std::nullopt, since, since + TRANSFER_COMMAND_WAIT_MS - 1),
              CommandWait::WAIT);
    EXPECT_EQ(command_wait(TransportUse::FOREIGN, std::nullopt, since, since + TRANSFER_COMMAND_WAIT_MS),
              CommandWait::GIVE_UP);
  }
}

TEST(DecisionsTransport, AWriteWhoseTimeIsOverRunsOnAFreeTransportUnlessItWasJustTurnedAway) {
  for (const uint32_t since : {5000U, 0xFFFFFFFFU - 4000U}) {  // the second wraps millis()
    const uint32_t over = since + TRANSFER_COMMAND_WAIT_MS;
    EXPECT_EQ(command_wait(TransportUse::FREE, std::nullopt, since, over), CommandWait::RUN);
    EXPECT_EQ(command_wait(TransportUse::FREE, over - TRANSFER_COMMAND_QUIET_MS, since, over), CommandWait::RUN);
    EXPECT_EQ(command_wait(TransportUse::FREE, over - 1, since, over), CommandWait::GIVE_UP);
    EXPECT_EQ(command_wait(TransportUse::FREE, over, since, over + TRANSFER_COMMAND_QUIET_MS), CommandWait::GIVE_UP)
        << "one try after the time is over, also when the loop comes back late";
  }
}

TEST(DecisionsTransport, AReadOfTheHubIsWaitedForHoweverLongTheWriteWaits) {
  EXPECT_EQ(command_wait(TransportUse::OWN_READ, std::nullopt, std::nullopt, 5000), CommandWait::WAIT);
  EXPECT_EQ(command_wait(TransportUse::OWN_READ, std::nullopt, 5000, 5000 + 2 * TRANSFER_COMMAND_WAIT_MS),
            CommandWait::WAIT);
}

TEST(DecisionsTransport, OnlyAUnitWhoseCommandsWaitHasTheShortQuietTime) {
  EXPECT_EQ(decisions::transport_quiet_ms(device_features(DeviceType::ZONE_CONTROL, 0, DeviceModel::NONE)),
            TRANSFER_COMMAND_QUIET_MS);
  // The heat pump's commands wait, the boiler's writes are confirmed with the long quiet time.
  EXPECT_EQ(decisions::transport_quiet_ms(device_features(DeviceType::HEAT_PUMP, 1, DeviceModel::NONE)),
            TRANSFER_COMMAND_QUIET_MS);
  EXPECT_EQ(decisions::transport_quiet_ms(device_features(DeviceType::HEAT_PUMP, 2, DeviceModel::NONE)),
            TRANSFER_FOREIGN_QUIET_MS);
}
