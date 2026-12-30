/// @file operation_queue_test.cpp
/// @brief Unit tests for OperationQueue.
///
/// Covers: FIFO ordering, position+tilt coalescing in both directions,
/// cross-device non-coalescing, status/name deduplication, discover-and-pair
/// priority front-push with poll flushing, and dedup of discover-and-pair.

#include "operation_queue.h"

#include <gtest/gtest.h>

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

using namespace esphome::home_io_control;

// ============================================================================
// FIFO ordering
// ============================================================================

TEST(OperationQueue, FifoOrder) {
  OperationQueue q;
  q.enqueue_set_position("A", 10);
  q.enqueue_set_position("B", 20);
  q.enqueue_set_position("C", 30);

  EXPECT_EQ(q.size(), 3u);
  EXPECT_EQ(q.pop()->device_id, "A");
  EXPECT_EQ(q.pop()->device_id, "B");
  EXPECT_EQ(q.pop()->device_id, "C");
  EXPECT_FALSE(q.pop().has_value());
}

TEST(OperationQueue, EmptyReturnsFalse) {
  OperationQueue q;
  EXPECT_TRUE(q.empty());
  EXPECT_FALSE(q.pop().has_value());
}

// ============================================================================
// Position + tilt coalescing
// ============================================================================

TEST(OperationQueue, CoalescePositionWithPendingTilt) {
  OperationQueue q;
  q.enqueue_set_tilt("DEV", 75);
  bool coalesced = q.enqueue_set_position("DEV", 50);

  EXPECT_TRUE(coalesced) << "position arriving after tilt should coalesce";
  ASSERT_EQ(q.size(), 1u);
  const auto &op = q.front();
  EXPECT_EQ(op.type, PendingOperationType::SET_POSITION_AND_TILT);
  EXPECT_EQ(op.position, 50u);
  EXPECT_EQ(op.tilt, 75u);
}

TEST(OperationQueue, AnAutomaticPositionIsNeverMergedWithATilt) {
  OperationQueue tilt_first;
  tilt_first.enqueue_set_tilt("DEV", 75);
  tilt_first.enqueue_set_position_automatic("DEV", 50);
  ASSERT_EQ(tilt_first.size(), 2u) << "the merged frame would go out at the normal priority";
  EXPECT_EQ(tilt_first.front().type, PendingOperationType::SET_TILT);

  OperationQueue automatic_first;
  automatic_first.enqueue_set_position_automatic("DEV", 50);
  EXPECT_FALSE(automatic_first.enqueue_set_tilt("DEV", 75));
  ASSERT_EQ(automatic_first.size(), 2u);
  EXPECT_EQ(automatic_first.front().type, PendingOperationType::SET_POSITION_AUTOMATIC);
}

TEST(OperationQueue, CoalesceTiltWithPendingPosition) {
  OperationQueue q;
  q.enqueue_set_position("DEV", 50);
  bool coalesced = q.enqueue_set_tilt("DEV", 75);

  EXPECT_TRUE(coalesced) << "tilt arriving after position should coalesce";
  ASSERT_EQ(q.size(), 1u);
  const auto &op = q.front();
  EXPECT_EQ(op.type, PendingOperationType::SET_POSITION_AND_TILT);
  EXPECT_EQ(op.position, 50u);
  EXPECT_EQ(op.tilt, 75u);
}

TEST(OperationQueue, CoalesceDoesNotAffectDifferentDevice) {
  OperationQueue q;
  q.enqueue_set_position("A", 10);
  bool coalesced = q.enqueue_set_tilt("B", 20);

  EXPECT_FALSE(coalesced) << "tilt for a different device should not coalesce";
  EXPECT_EQ(q.size(), 2u);
  EXPECT_EQ(q[0].type, PendingOperationType::SET_POSITION);
  EXPECT_EQ(q[1].type, PendingOperationType::SET_TILT);
}

TEST(OperationQueue, NoCoalescePositionWithPosition) {
  OperationQueue q;
  q.enqueue_set_position("DEV", 30);
  bool coalesced = q.enqueue_set_position("DEV", 60);

  EXPECT_FALSE(coalesced) << "two SET_POSITION ops should not coalesce";
  EXPECT_EQ(q.size(), 2u);
}

TEST(OperationQueue, NoCoalesceTiltWithTilt) {
  OperationQueue q;
  q.enqueue_set_tilt("DEV", 30);
  bool coalesced = q.enqueue_set_tilt("DEV", 60);

  EXPECT_FALSE(coalesced) << "two SET_TILT ops should not coalesce";
  EXPECT_EQ(q.size(), 2u);
}

TEST(OperationQueue, CoalesceWorksAroundBackgroundOpsForDifferentDevices) {
  OperationQueue q;
  q.enqueue_request_status("OTHER");
  q.enqueue_set_position("DEV", 40);
  q.enqueue_set_tilt("DEV", 60);

  // "OTHER" status poll sits after the coalesced DEV control op.
  ASSERT_EQ(q.size(), 2u) << "coalesced control op + other-device status poll = 2 ops";
  EXPECT_EQ(q[0].type, PendingOperationType::SET_POSITION_AND_TILT) << "control op should precede background poll";
  EXPECT_EQ(q[0].position, 40u);
  EXPECT_EQ(q[0].tilt, 60u);
  EXPECT_EQ(q[1].type, PendingOperationType::REQUEST_STATUS);
}

// ============================================================================
// SET_TILT standalone stores tilt in op.position (dispatch protocol)
// ============================================================================

TEST(OperationQueue, SetTiltStoresInPositionField) {
  OperationQueue q;
  q.enqueue_set_tilt("DEV", 88);

  ASSERT_EQ(q.size(), 1u);
  EXPECT_EQ(q.front().type, PendingOperationType::SET_TILT);
  // Standalone SET_TILT stores the tilt in op.position for the dispatcher.
  EXPECT_EQ(q.front().position, 88u);
}

// ============================================================================
// Status / name deduplication
// ============================================================================

TEST(OperationQueue, RequestStatusDeduplicates) {
  OperationQueue q;
  bool pushed1 = q.enqueue_request_status("DEV");
  bool pushed2 = q.enqueue_request_status("DEV");

  EXPECT_TRUE(pushed1);
  EXPECT_FALSE(pushed2) << "duplicate status request should be suppressed";
  EXPECT_EQ(q.size(), 1u);
}

TEST(OperationQueue, RequestStatusDifferentDevicesNotDeduped) {
  OperationQueue q;
  q.enqueue_request_status("A");
  q.enqueue_request_status("B");

  EXPECT_EQ(q.size(), 2u) << "status requests for different devices are independent";
}

TEST(OperationQueue, RequestNameDeduplicates) {
  OperationQueue q;
  bool pushed1 = q.enqueue_request_name("DEV");
  bool pushed2 = q.enqueue_request_name("DEV");

  EXPECT_TRUE(pushed1);
  EXPECT_FALSE(pushed2) << "duplicate name request should be suppressed";
  EXPECT_EQ(q.size(), 1u);
}

TEST(OperationQueue, ADeviceReadingAndAStatusReadOfOneDeviceAreIndependent) {
  OperationQueue q;
  q.enqueue_request_status("DEV");
  q.enqueue_request_device_reading("DEV", static_cast<DeviceReading>(4));

  EXPECT_EQ(q.size(), 2u) << "a status poll does not stand in for a read of a reading";
}

TEST(OperationQueue, ADeviceReadingIsBackgroundWorkQueuedOncePerDeviceAndReading) {
  EXPECT_TRUE(OperationQueue::is_background_op(PendingOperationType::REQUEST_DEVICE_READING));

  OperationQueue q;
  EXPECT_TRUE(q.enqueue_request_device_reading("DEV", static_cast<DeviceReading>(4)));
  EXPECT_FALSE(q.enqueue_request_device_reading("DEV", static_cast<DeviceReading>(4)))
      << "the same reading of the same device is not queued twice";
  EXPECT_TRUE(q.enqueue_request_device_reading("DEV", static_cast<DeviceReading>(5)))
      << "another reading of the device is its own read";
  EXPECT_TRUE(q.enqueue_request_device_reading("OTHER", static_cast<DeviceReading>(4)));
  ASSERT_EQ(q.size(), 3u);
  EXPECT_EQ(q.front().reading, static_cast<DeviceReading>(4));
}

TEST(OperationQueue, APriorityLockReadIsBackgroundWorkQueuedOncePerDevice) {
  EXPECT_TRUE(OperationQueue::is_background_op(PendingOperationType::REQUEST_PRIORITY_LOCK));

  OperationQueue q;
  EXPECT_TRUE(q.enqueue_request_priority_lock("DEV"));
  EXPECT_FALSE(q.enqueue_request_priority_lock("DEV")) << "a read of the device is already waiting";
  EXPECT_TRUE(q.enqueue_request_priority_lock("OTHER"));
  EXPECT_EQ(q.size(), 2u);
}

TEST(OperationQueue, AProductCheckIsBackgroundWorkQueuedOncePerDeviceAndYieldsToACommand) {
  EXPECT_TRUE(OperationQueue::is_background_op(PendingOperationType::REQUEST_PRODUCT_CHECK));

  OperationQueue q;
  EXPECT_TRUE(q.enqueue_request_product_check("DEV"));
  EXPECT_FALSE(q.enqueue_request_product_check("DEV"));
  EXPECT_TRUE(q.enqueue_request_product_check("OTHER"));
  q.enqueue_set_position("DEV", 50);

  ASSERT_EQ(q.size(), 3u);
  EXPECT_EQ(q[0].type, PendingOperationType::SET_POSITION);
  EXPECT_EQ(q[1].type, PendingOperationType::REQUEST_PRODUCT_CHECK);
}

TEST(OperationQueue, ACommandRunsAheadOfAPriorityLockReadAndKeepsItQueued) {
  OperationQueue q;
  q.enqueue_request_priority_lock("DEV");
  q.enqueue_set_position("DEV", 50);

  ASSERT_EQ(q.size(), 2u) << "a command reply does not answer the lock question";
  EXPECT_EQ(q[0].type, PendingOperationType::SET_POSITION);
  EXPECT_EQ(q[1].type, PendingOperationType::REQUEST_PRIORITY_LOCK);
}

TEST(OperationQueue, PairingFlushesAWaitingPriorityLockRead) {
  OperationQueue q;
  q.enqueue_request_priority_lock("DEV");
  q.enqueue_discover_and_pair();

  ASSERT_EQ(q.size(), 1u);
  EXPECT_EQ(q.front().type, PendingOperationType::DISCOVER_AND_PAIR);
}

TEST(OperationQueue, ACommandIsQueuedAheadOfADeviceReading) {
  OperationQueue q;
  q.enqueue_request_device_reading("DEV", static_cast<DeviceReading>(4));
  q.enqueue_device_command("DEV", CoverCommand::STOP);
  EXPECT_EQ(q.front().type, PendingOperationType::DEVICE_COMMAND);
}

// ============================================================================
// Discover-and-pair priority + flushing
// ============================================================================

TEST(OperationQueue, DiscoverAndPairFlushesPollsAndPushesToFront) {
  OperationQueue q;
  q.enqueue_request_status("A");
  q.enqueue_request_name("B");
  q.enqueue_set_position("C", 50);

  bool pushed = q.enqueue_discover_and_pair();

  EXPECT_TRUE(pushed);
  ASSERT_EQ(q.size(), 2u) << "status+name flushed, position+discover remain";
  EXPECT_EQ(q.front().type, PendingOperationType::DISCOVER_AND_PAIR) << "discover should be at front";
  EXPECT_EQ(q.back().type, PendingOperationType::SET_POSITION) << "position command should be preserved";
}

TEST(OperationQueue, DiscoverAndPairFlushesQueuedDeviceReadings) {
  OperationQueue q;
  q.enqueue_request_device_reading("A", static_cast<DeviceReading>(4));

  q.enqueue_discover_and_pair();

  ASSERT_EQ(q.size(), 1u) << "a read of a reading must not consume the short pairing window";
  EXPECT_EQ(q.front().type, PendingOperationType::DISCOVER_AND_PAIR);
}

TEST(OperationQueue, DiscoverAndPairDeduplicates) {
  OperationQueue q;
  bool first = q.enqueue_discover_and_pair();
  bool second = q.enqueue_discover_and_pair();

  EXPECT_TRUE(first);
  EXPECT_FALSE(second) << "duplicate discover should be suppressed";
  EXPECT_EQ(q.size(), 1u);
}

// ============================================================================
// Binary entity encoding
// ============================================================================

TEST(OperationQueue, SetLightStateOnEncoding) {
  OperationQueue q;
  q.enqueue_set_light_state("DEV", true);
  ASSERT_EQ(q.size(), 1u);
  EXPECT_EQ(q.front().type, PendingOperationType::SET_LIGHT_STATE);
  EXPECT_EQ(q.front().position, BINARY_ENTITY_ON_POSITION);
}

TEST(OperationQueue, SetLightStateOffEncoding) {
  OperationQueue q;
  q.enqueue_set_light_state("DEV", false);
  EXPECT_EQ(q.front().position, BINARY_ENTITY_OFF_POSITION);
}

TEST(OperationQueue, SetLockStateLockedEncoding) {
  OperationQueue q;
  q.enqueue_set_lock_state("DEV", true);
  ASSERT_EQ(q.size(), 1u);
  EXPECT_EQ(q.front().type, PendingOperationType::SET_LOCK_STATE);
  // locked → OFF_POSITION (100)
  EXPECT_EQ(q.front().position, BINARY_ENTITY_OFF_POSITION);
}

TEST(OperationQueue, SetLockStateUnlockedEncoding) {
  OperationQueue q;
  q.enqueue_set_lock_state("DEV", false);
  // unlocked → ON_POSITION (0)
  EXPECT_EQ(q.front().position, BINARY_ENTITY_ON_POSITION);
}

TEST(OperationQueue, SetSwitchStateOnEncoding) {
  OperationQueue q;
  q.enqueue_set_switch_state("DEV", true);
  ASSERT_EQ(q.size(), 1u);
  EXPECT_EQ(q.front().type, PendingOperationType::SET_SWITCH_STATE);
  EXPECT_EQ(q.front().position, BINARY_ENTITY_ON_POSITION);
}

// ============================================================================
// Subscript and iterator access
// ============================================================================

TEST(OperationQueue, SubscriptAccess) {
  OperationQueue q;
  q.enqueue_set_position("X", 11);
  q.enqueue_set_position("Y", 22);
  EXPECT_EQ(q[0].device_id, "X");
  EXPECT_EQ(q[1].device_id, "Y");
}

TEST(OperationQueue, IteratorAccess) {
  OperationQueue q;
  q.enqueue_set_position("P", 5);
  q.enqueue_set_position("Q", 6);

  int count = 0;
  for (const auto &op : q) {
    EXPECT_EQ(op.type, PendingOperationType::SET_POSITION);
    count++;
  }
  EXPECT_EQ(count, 2);
}

// ============================================================================
// Control command priority over background polls
// ============================================================================

TEST(OperationQueue, ControlCommandPopsBeforeBackgroundPolls) {
  OperationQueue q;
  q.enqueue_request_status("DEV");
  q.enqueue_request_name("DEV2");
  q.enqueue_set_position("DEV", 50);

  // SET_POSITION(DEV) should be at the front, ahead of both background polls.
  ASSERT_EQ(q.size(), 2u) << "REQUEST_STATUS for DEV dropped; REQUEST_NAME and SET_POSITION remain";
  EXPECT_EQ(q.front().type, PendingOperationType::SET_POSITION) << "control op should come before background poll";
  EXPECT_EQ(q.back().type, PendingOperationType::REQUEST_NAME);
}

TEST(OperationQueue, MultipleControlOpsPreserveFifoAmongThemselves) {
  OperationQueue q;
  q.enqueue_request_status("X");
  q.enqueue_set_position("A", 10);
  q.enqueue_set_position("B", 20);
  q.enqueue_device_command("C", CoverCommand::STOP);

  // All three control ops precede the background poll.
  ASSERT_EQ(q.size(), 4u);
  EXPECT_EQ(q[0].device_id, "A");
  EXPECT_EQ(q[1].device_id, "B");
  EXPECT_EQ(q[2].device_id, "C");
  EXPECT_EQ(q[3].type, PendingOperationType::REQUEST_STATUS);
}

TEST(OperationQueue, StalePollForSameDeviceDroppedOnControlEnqueue) {
  OperationQueue q;
  q.enqueue_request_status("DEV");
  q.enqueue_request_status("OTHER");

  q.enqueue_set_position("DEV", 80);

  // REQUEST_STATUS for DEV dropped; REQUEST_STATUS for OTHER and SET_POSITION(DEV) remain.
  ASSERT_EQ(q.size(), 2u) << "same-device status poll should be dropped";
  EXPECT_EQ(q[0].type, PendingOperationType::SET_POSITION) << "control op precedes surviving background poll";
  EXPECT_EQ(q[0].device_id, "DEV");
  EXPECT_EQ(q[1].type, PendingOperationType::REQUEST_STATUS);
  EXPECT_EQ(q[1].device_id, "OTHER");
}

TEST(OperationQueue, RequestNameNotDroppedOnControlEnqueue) {
  OperationQueue q;
  q.enqueue_request_name("DEV");
  q.enqueue_set_position("DEV", 50);

  ASSERT_EQ(q.size(), 2u) << "REQUEST_NAME should not be dropped (only REQUEST_STATUS is)";
  EXPECT_EQ(q[0].type, PendingOperationType::SET_POSITION);
  EXPECT_EQ(q[1].type, PendingOperationType::REQUEST_NAME);
}

TEST(OperationQueue, QueuedDeviceReadingSurvivesAndYieldsToControlEnqueue) {
  OperationQueue q;
  q.enqueue_request_device_reading("DEV", static_cast<DeviceReading>(4));
  q.enqueue_set_position("DEV", 50);

  ASSERT_EQ(q.size(), 2u) << "a command reply does not answer a read of a reading, so it is kept";
  EXPECT_EQ(q[0].type, PendingOperationType::SET_POSITION);
  EXPECT_EQ(q[1].type, PendingOperationType::REQUEST_DEVICE_READING);
}

TEST(OperationQueue, DiscoverAndPairPopsBeforeControlOp) {
  OperationQueue q;
  q.enqueue_set_position("DEV", 50);
  q.enqueue_discover_and_pair();

  ASSERT_EQ(q.size(), 2u);
  EXPECT_EQ(q.front().type, PendingOperationType::DISCOVER_AND_PAIR)
      << "DISCOVER_AND_PAIR should precede a subsequently-added control op";
}

// ========================================================================================
// 1W commands
// ========================================================================================

TEST(OperationQueue, OneWayCommandsAreControlOpsAndPrecedeBackgroundPolls) {
  OperationQueue q;
  q.enqueue_request_status("DEV");
  q.enqueue_oneway_command("awning_remote", CoverCommand::STOP);

  ASSERT_EQ(q.size(), 2u);
  EXPECT_EQ(q[0].type, PendingOperationType::ONEWAY_COMMAND) << "a user press must not queue behind a background poll";
  EXPECT_EQ(q[0].device_id, "awning_remote") << "device_id carries the controller-identity handle for 1W ops";
  EXPECT_EQ(q[0].command, CoverCommand::STOP);
  EXPECT_EQ(q[1].type, PendingOperationType::REQUEST_STATUS);
}

TEST(OperationQueue, RepeatedOneWayCommandsAreNeitherCoalescedNorDeduplicated) {
  // A 2W command can be superseded because the device reports what it did. A 1W command cannot be
  // confirmed at all, so dropping one drops a press with nothing to notice it -- and each press
  // consumes its own sequence, so merging two would leave a gap that reads as a lost frame.
  OperationQueue q;
  q.enqueue_oneway_command("awning_remote", CoverCommand::STOP);
  q.enqueue_oneway_command("awning_remote", CoverCommand::STOP);
  q.enqueue_oneway_position("awning_remote", 50, std::nullopt);

  EXPECT_EQ(q.size(), 3u) << "every 1W press must survive as its own operation";
}

TEST(OperationQueue, EveryOneWayCommandAndPositionGetsItsOwnNonZeroTicketThatTheOperationCarries) {
  OperationQueue q;
  const uint32_t first = q.enqueue_oneway_command("awning_remote", CoverCommand::STOP);
  const uint32_t second = q.enqueue_oneway_position("awning_remote", 50, std::nullopt);
  const uint32_t third = q.enqueue_oneway_command("other_remote", CoverCommand::STOP);

  EXPECT_NE(first, 0u);
  EXPECT_NE(second, 0u);
  EXPECT_NE(third, 0u);
  EXPECT_NE(first, second);
  EXPECT_NE(second, third);
  EXPECT_NE(first, third);
  ASSERT_EQ(q.size(), 3u);
  EXPECT_EQ(q[0].ticket, first);
  EXPECT_EQ(q[1].ticket, second);
  EXPECT_EQ(q[2].ticket, third);
}

TEST(OperationQueue, TheOneWayTicketCountsUpAndSkipsZeroWhenItWraps) {
  EXPECT_EQ(OperationQueue::ticket_after(0), 1u) << "the first ticket after a boot";
  EXPECT_EQ(OperationQueue::ticket_after(41), 42u);
  EXPECT_EQ(OperationQueue::ticket_after(UINT32_MAX), 1u) << "0 means no ticket on a report";
}

TEST(OperationQueue, EveryCoverOperationAnActionMayAwaitGetsATicketFromTheSameCounter) {
  OperationQueue q;
  const uint32_t command = q.enqueue_device_command("DEV", CoverCommand::FORCE_OPEN);
  const uint32_t automatic = q.enqueue_set_position_automatic("DEV", 50);
  const uint32_t store = q.enqueue_set_favorite_position("DEV", 40);
  const uint32_t clear = q.enqueue_clear_favorite_position("DEV");
  const uint32_t oneway = q.enqueue_oneway_position("awning_remote", 50, std::nullopt);

  const std::vector<uint32_t> tickets{command, automatic, store, clear, oneway};
  for (size_t i = 0; i < tickets.size(); i++) {
    EXPECT_NE(tickets[i], 0u);
    ASSERT_EQ(q[i].ticket, tickets[i]) << "the operation carries the ticket its caller got";
    for (size_t j = i + 1; j < tickets.size(); j++)
      EXPECT_NE(tickets[i], tickets[j]);
  }
  EXPECT_EQ(q[0].type, PendingOperationType::DEVICE_COMMAND);
  EXPECT_EQ(q[1].type, PendingOperationType::SET_POSITION_AUTOMATIC);
  EXPECT_EQ(q[2].type, PendingOperationType::SET_FAVORITE_POSITION);
  EXPECT_EQ(q[3].type, PendingOperationType::CLEAR_FAVORITE_POSITION);
}

TEST(OperationQueue, TwoCommandsOfTheSameKindStayTwoOperationsWithTheirOwnTickets) {
  OperationQueue q;
  const uint32_t first = q.enqueue_device_command("DEV", CoverCommand::STOP);
  const uint32_t second = q.enqueue_device_command("DEV", CoverCommand::STOP);

  EXPECT_EQ(q.size(), 2u) << "a caller that waits for its ticket must not see its operation merged away";
  EXPECT_NE(first, second);
}

TEST(OperationQueue, OtherOperationsCarryNoTicket) {
  OperationQueue q;
  q.enqueue_request_status("DEV");
  q.enqueue_oneway_enroll("awning_remote");

  ASSERT_EQ(q.size(), 2u);
  EXPECT_EQ(q[0].ticket, 0u);
  EXPECT_EQ(q[1].ticket, 0u) << "enrollment traffic is not a command a caller waits for";
}

TEST(OperationQueue, AOneWayCommandDoesNotDropADeviceStatusPoll) {
  // The stale-poll drop assumes device_id names a device whose reply supersedes the poll. For 1W
  // it names an identity, and no reply is coming -- so a handle colliding with a device ID must
  // not silently cancel that device's poll.
  OperationQueue q;
  q.enqueue_request_status("SAME");
  q.enqueue_oneway_command("SAME", CoverCommand::STOP);

  ASSERT_EQ(q.size(), 2u) << "the poll must survive a 1W command that happens to share its handle";
  EXPECT_EQ(q[1].type, PendingOperationType::REQUEST_STATUS);
}

TEST(OperationQueue, ATiltIsATicketedControlOperationThatKeepsItsValueInItsOwnField) {
  OperationQueue q;
  q.enqueue_request_status("DEV");
  const uint32_t ticket = q.enqueue_oneway_tilt("blind_remote", 40);

  EXPECT_NE(ticket, 0u);
  ASSERT_EQ(q.size(), 2u);
  EXPECT_EQ(q[0].type, PendingOperationType::ONEWAY_TILT) << "a control operation runs before waiting polls";
  EXPECT_EQ(q[0].device_id, "blind_remote");
  EXPECT_EQ(q[0].ticket, ticket);
  ASSERT_TRUE(q[0].oneway_tilt.has_value());
  EXPECT_EQ(*q[0].oneway_tilt, 40);
  EXPECT_EQ(q[0].position, 0) << "the value is not in the position field";
}

TEST(OperationQueue, TwoTiltsOfOneIdentityAreNeverMerged) {
  // Each tilt is its own burst and its own sequence, as with positions.
  OperationQueue q;
  const uint32_t first = q.enqueue_oneway_tilt("blind_remote", 40);
  const uint32_t second = q.enqueue_oneway_tilt("blind_remote", 40);
  q.enqueue_oneway_position("blind_remote", 0, std::nullopt);

  EXPECT_EQ(q.size(), 3u);
  EXPECT_NE(first, second);
}

TEST(OperationQueue, ATiltDoesNotCancelAStatusPollThatSharesItsHandle) {
  OperationQueue q;
  q.enqueue_request_status("SAME");
  q.enqueue_oneway_tilt("SAME", 10);

  ASSERT_EQ(q.size(), 2u) << "1W handles name identities, not devices";
  EXPECT_EQ(q[1].type, PendingOperationType::REQUEST_STATUS);
}

TEST(OperationQueue, APositionCarriesItsTiltInTheTiltFieldAndKeepsItsPosition) {
  OperationQueue q;
  const uint32_t ticket = q.enqueue_oneway_position("blind_remote", 30, std::optional<uint8_t>(60));

  EXPECT_NE(ticket, 0u);
  ASSERT_EQ(q.size(), 1u);
  EXPECT_EQ(q[0].type, PendingOperationType::ONEWAY_POSITION) << "no further operation kind carries both";
  EXPECT_EQ(q[0].position, 30);
  ASSERT_TRUE(q[0].oneway_tilt.has_value());
  EXPECT_EQ(*q[0].oneway_tilt, 60);
}

TEST(OperationQueue, APlainPositionCarriesNoTilt) {
  OperationQueue q;
  q.enqueue_oneway_position("blind_remote", 30, std::nullopt);

  ASSERT_EQ(q.size(), 1u);
  EXPECT_FALSE(q[0].oneway_tilt.has_value());
}

TEST(OperationQueue, TwoPositionsWithTiltsOfOneIdentityAreNeverMerged) {
  OperationQueue q;
  const uint32_t first = q.enqueue_oneway_position("blind_remote", 30, std::optional<uint8_t>(60));
  const uint32_t second = q.enqueue_oneway_position("blind_remote", 30, std::optional<uint8_t>(60));

  EXPECT_EQ(q.size(), 2u);
  EXPECT_NE(first, second);
}

TEST(OperationQueue, OneWayOpsAreNotBackgroundWork) {
  EXPECT_FALSE(OperationQueue::is_background_op(PendingOperationType::ONEWAY_COMMAND))
      << "a 1W press is a user command and must never yield to one";
  EXPECT_FALSE(OperationQueue::is_background_op(PendingOperationType::ONEWAY_POSITION));
  EXPECT_FALSE(OperationQueue::is_background_op(PendingOperationType::ONEWAY_TILT));
  EXPECT_FALSE(OperationQueue::is_background_op(PendingOperationType::ONEWAY_ENROLL));
  EXPECT_FALSE(OperationQueue::is_background_op(PendingOperationType::ONEWAY_UNENROLL));
}

// ========================================================================================
// 1W enrollment / un-enrollment
// ========================================================================================

TEST(OperationQueue, OneWayEnrollmentIsAControlOpAndPrecedesBackgroundPolls) {
  OperationQueue q;
  q.enqueue_request_status("DEV");
  q.enqueue_oneway_enroll("awning_remote");

  ASSERT_EQ(q.size(), 2u);
  EXPECT_EQ(q[0].type, PendingOperationType::ONEWAY_ENROLL);
  EXPECT_EQ(q[0].device_id, "awning_remote") << "device_id carries the controller-identity handle, like every 1W op";
  EXPECT_EQ(q[1].type, PendingOperationType::REQUEST_STATUS);
}

TEST(OperationQueue, OneWayUnenrollmentIsAControlOpAndPrecedesBackgroundPolls) {
  OperationQueue q;
  q.enqueue_request_status("DEV");
  q.enqueue_oneway_unenroll("awning_remote");

  ASSERT_EQ(q.size(), 2u);
  EXPECT_EQ(q[0].type, PendingOperationType::ONEWAY_UNENROLL);
  EXPECT_EQ(q[1].type, PendingOperationType::REQUEST_STATUS);
}

TEST(OperationQueue, EnrollOpsDoNotCancelAStatusPoll) {
  // The push_control_() trap this project has already been bitten by once for ONEWAY_COMMAND/
  // ONEWAY_POSITION: a new 1W op type not added to the addresses_a_device predicate silently
  // cancels a device's status poll whenever the identity handle happens to match a device ID.
  OperationQueue q;
  q.enqueue_request_status("SAME");
  q.enqueue_oneway_enroll("SAME");
  q.enqueue_request_status("OTHER");
  q.enqueue_oneway_unenroll("OTHER");

  ASSERT_EQ(q.size(), 4u) << "neither status poll may be dropped by the enroll/unenroll op that shares its handle";
}

TEST(OperationQueue, SetFanPositionIsAControlOperationAheadOfPolls) {
  OperationQueue q;
  q.enqueue_request_status("OTHER");
  q.enqueue_set_fan_position("DEV", 25);
  q.enqueue_request_status("DEV");
  q.enqueue_set_fan_position("DEV", 50);  // the command supersedes the queued poll of the same device

  ASSERT_EQ(q.size(), 3u);
  EXPECT_EQ(q[0].type, PendingOperationType::SET_FAN_POSITION);
  EXPECT_EQ(q[0].position, 25u);
  EXPECT_EQ(q[1].type, PendingOperationType::SET_FAN_POSITION);
  EXPECT_EQ(q[2].type, PendingOperationType::REQUEST_STATUS);
  EXPECT_EQ(q[2].device_id, "OTHER");
}

// --- pop_unless_held: background operations of a device in a data transfer wait ---

TEST(OperationQueue, PopUnlessHeldLeavesAHeldBackgroundOperationInPlaceAndTakesTheNext) {
  OperationQueue q;
  q.enqueue_request_status("AAA111");
  q.enqueue_request_name("BBB222");
  const auto held = [](const PendingOperation &op) { return op.device_id == "AAA111"; };

  const auto op = q.pop_unless_held(held);

  ASSERT_TRUE(op.has_value());
  EXPECT_EQ(op->type, PendingOperationType::REQUEST_NAME);
  EXPECT_EQ(op->device_id, "BBB222");
  ASSERT_EQ(q.size(), 1u);
  EXPECT_EQ(q.front().device_id, "AAA111") << "the held poll keeps its place";
}

TEST(OperationQueue, PopUnlessHeldReturnsNothingWhenEveryEntryIsHeldAndWhenEmpty) {
  OperationQueue q;
  const auto all = [](const PendingOperation &) { return true; };
  EXPECT_FALSE(q.pop_unless_held(all).has_value());
  q.enqueue_request_status("AAA111");
  q.enqueue_request_device_reading("AAA111", static_cast<DeviceReading>(4));
  EXPECT_FALSE(q.pop_unless_held(all).has_value());
  EXPECT_EQ(q.size(), 2u);
}

TEST(OperationQueue, PopUnlessHeldNeverHoldsAControlOperationOrPairing) {
  OperationQueue q;
  q.enqueue_request_status("AAA111");
  q.enqueue_set_position("AAA111", 40);  // drops the stale poll of the same device
  q.enqueue_request_status("AAA111");
  q.enqueue_discover_and_pair();  // flushes every background poll and goes first
  const auto all = [](const PendingOperation &) { return true; };

  const auto first = q.pop_unless_held(all);
  ASSERT_TRUE(first.has_value());
  EXPECT_EQ(first->type, PendingOperationType::DISCOVER_AND_PAIR);
  const auto second = q.pop_unless_held(all);
  ASSERT_TRUE(second.has_value());
  EXPECT_EQ(second->type, PendingOperationType::SET_POSITION) << "held() is not even asked about a control operation";
}

TEST(OperationQueue, PopUnlessHeldTakesTheFrontWhenNothingIsHeld) {
  OperationQueue q;
  q.enqueue_request_status("AAA111");
  q.enqueue_request_status("BBB222");
  const auto op = q.pop_unless_held([](const PendingOperation &) { return false; });
  ASSERT_TRUE(op.has_value());
  EXPECT_EQ(op->device_id, "AAA111");
}

// ============================================================================
// Heater writes (ADR 0141)
// ============================================================================

namespace {

HeaterWriteRequest write_of(const std::string &device_id, std::vector<HeaterWriteStep> steps) {
  return {device_id, std::move(steps)};
}

HeaterWriteStep register_step(DeviceRegister fn, float value) {
  return {.target = fn, .value = value, .read_back = true};
}

}  // namespace

TEST(OperationQueueHeaterWrite, AWriteRunsBeforeWaitingPollsAndKeepsThePollOfItsDevice) {
  OperationQueue q;
  q.enqueue_request_status("AAA111");
  q.enqueue_request_name("BBB222");

  const auto queued = q.enqueue_heater_write(write_of("AAA111", {register_step(DeviceRegister::NIGHT_LIGHT, 1.0F)}));

  EXPECT_EQ(queued.replaced_ticket, 0u);
  ASSERT_EQ(q.size(), 3u);
  EXPECT_EQ(q[0].type, PendingOperationType::HEATER_WRITE) << "ahead of the polls";
  EXPECT_EQ(q[0].device_id, "AAA111");
  EXPECT_EQ(q[0].ticket, queued.ticket);
  EXPECT_NE(queued.ticket, 0u);
  EXPECT_EQ(q[1].type, PendingOperationType::REQUEST_STATUS)
      << "the heater's poll reads registers the write's read-back does not";
  EXPECT_EQ(q[2].type, PendingOperationType::REQUEST_NAME);
}

TEST(OperationQueueHeaterWrite, WritesRunInTheOrderTheyWereQueuedAndAfterEarlierControlOperations) {
  OperationQueue q;
  q.enqueue_set_position("CCC333", 10);
  q.enqueue_heater_write(write_of("AAA111", {register_step(DeviceRegister::NIGHT_LIGHT, 1.0F)}));
  q.enqueue_heater_write(write_of("BBB222", {register_step(DeviceRegister::NIGHT_LIGHT, 1.0F)}));

  EXPECT_EQ(q.pop()->type, PendingOperationType::SET_POSITION);
  EXPECT_EQ(q.pop()->device_id, "AAA111");
  EXPECT_EQ(q.pop()->device_id, "BBB222");
}

TEST(OperationQueueHeaterWrite, ANewerWriteOfTheSameRegisterReplacesTheWaitingOneInItsPlace) {
  OperationQueue q;
  const auto first = q.enqueue_heater_write(write_of("AAA111", {register_step(DeviceRegister::NIGHT_LIGHT, 1.0F)}));
  q.enqueue_set_position("BBB222", 10);

  const auto second = q.enqueue_heater_write(write_of("AAA111", {register_step(DeviceRegister::NIGHT_LIGHT, 0.0F)}));

  EXPECT_EQ(second.replaced_ticket, first.ticket) << "the caller reports the replaced request as dropped";
  EXPECT_NE(second.ticket, first.ticket);
  ASSERT_EQ(q.size(), 2u);
  EXPECT_EQ(q[0].type, PendingOperationType::HEATER_WRITE) << "it keeps the place of the one it replaced";
  EXPECT_EQ(q[0].ticket, second.ticket);
  ASSERT_EQ(q[0].heater_steps.size(), 1u);
  EXPECT_FLOAT_EQ(q[0].heater_steps[0].value, 0.0F) << "the newest value wins";
}

TEST(OperationQueueHeaterWrite, ANewerWriteThatCoversEveryStepOfTheWaitingOneReplacesIt) {
  OperationQueue q;
  const auto first = q.enqueue_heater_write(write_of("AAA111", {register_step(DeviceRegister::NIGHT_LIGHT, 1.0F)}));

  const auto second =
      q.enqueue_heater_write(write_of("AAA111", {register_step(DeviceRegister::NIGHT_LIGHT_BRIGHTNESS, 50.0F),
                                                 register_step(DeviceRegister::NIGHT_LIGHT, 1.0F)}));

  EXPECT_EQ(second.replaced_ticket, first.ticket);
  ASSERT_EQ(q.size(), 1u);
  EXPECT_EQ(q[0].heater_steps.size(), 2u);
}

TEST(OperationQueueHeaterWrite, ANewerWriteThatLeavesOutAStepOfTheWaitingOneQueuesBesideIt) {
  OperationQueue q;
  q.enqueue_heater_write(write_of("AAA111", {register_step(DeviceRegister::NIGHT_LIGHT_BRIGHTNESS, 50.0F),
                                             register_step(DeviceRegister::NIGHT_LIGHT, 1.0F)}));

  const auto second = q.enqueue_heater_write(write_of("AAA111", {register_step(DeviceRegister::NIGHT_LIGHT, 0.0F)}));

  EXPECT_EQ(second.replaced_ticket, 0u) << "the brightness the older asked would be lost";
  EXPECT_EQ(q.size(), 2u);
}

TEST(OperationQueueHeaterWrite, WritesOfOtherRegistersOrOtherDevicesAreNotReplaced) {
  OperationQueue q;
  q.enqueue_heater_write(write_of("AAA111", {register_step(DeviceRegister::NIGHT_LIGHT, 1.0F)}));

  EXPECT_EQ(q.enqueue_heater_write(write_of("AAA111", {register_step(DeviceRegister::OPEN_WINDOW_DETECTION, 1.0F)}))
                .replaced_ticket,
            0u);
  EXPECT_EQ(
      q.enqueue_heater_write(write_of("BBB222", {register_step(DeviceRegister::NIGHT_LIGHT, 1.0F)})).replaced_ticket,
      0u);
  EXPECT_EQ(q.size(), 3u);
}

TEST(OperationQueueHeaterWrite, AReadingIsTheSameTargetAsItself) {
  OperationQueue q;
  const HeaterWriteStep boost_on{.target = DeviceReading::HOT_WATER_BOOST, .value = 1.0F};
  const HeaterWriteStep boost_off{.target = DeviceReading::HOT_WATER_BOOST, .value = 0.0F};
  const HeaterWriteStep away_on{.target = DeviceReading::HOT_WATER_AWAY, .value = 1.0F};
  const auto first = q.enqueue_heater_write(write_of("AAA111", {boost_on}));

  EXPECT_EQ(q.enqueue_heater_write(write_of("AAA111", {boost_off})).replaced_ticket, first.ticket);
  EXPECT_EQ(q.enqueue_heater_write(write_of("AAA111", {away_on})).replaced_ticket, 0u) << "another reading";
}

TEST(OperationQueueHeaterWrite, ARunningWriteIsNeverReplacedBecauseItIsNoLongerInTheQueue) {
  OperationQueue q;
  const auto first = q.enqueue_heater_write(write_of("AAA111", {register_step(DeviceRegister::NIGHT_LIGHT, 1.0F)}));
  ASSERT_TRUE(q.pop().has_value());

  const auto second = q.enqueue_heater_write(write_of("AAA111", {register_step(DeviceRegister::NIGHT_LIGHT, 0.0F)}));

  EXPECT_EQ(second.replaced_ticket, 0u);
  EXPECT_EQ(q.size(), 1u);
  EXPECT_NE(second.ticket, first.ticket);
}

TEST(OperationQueueHeaterWrite, TicketsAreNeverZeroAndDifferFromTheOneWayOnes) {
  OperationQueue q;
  const uint32_t oneway = q.enqueue_oneway_position("abc", 10, std::nullopt);
  const auto write = q.enqueue_heater_write(write_of("AAA111", {register_step(DeviceRegister::NIGHT_LIGHT, 1.0F)}));
  EXPECT_NE(write.ticket, 0u);
  EXPECT_NE(write.ticket, oneway);
}

TEST(OperationQueueHeaterWrite, AHeaterWriteIsNotABackgroundOperation) {
  EXPECT_FALSE(OperationQueue::is_background_op(PendingOperationType::HEATER_WRITE));
}

// === A water heater's request of up to three steps ===

namespace {

HeaterWriteStep reading_step(ReadingRef reading, float value) { return {.target = reading, .value = value}; }

}  // namespace

TEST(OperationQueueHeaterWrite, ATargetOnlyRequestQueuesBehindAWaitingModeRequestAndLosesNothing) {
  OperationQueue q;
  const auto mode = q.enqueue_heater_write(write_of("AAA111", {reading_step(DeviceReading::HOT_WATER_MODE, 1.0F)}));

  const auto target =
      q.enqueue_heater_write(write_of("AAA111", {reading_step(DeviceReading::HOT_WATER_TARGET, 54.0F)}));

  EXPECT_EQ(target.replaced_ticket, 0u);
  ASSERT_EQ(q.size(), 2u);
  EXPECT_EQ(q[0].ticket, mode.ticket) << "the mode runs first";
  EXPECT_EQ(q[1].ticket, target.ticket);
}

TEST(OperationQueueHeaterWrite, ATargetRequestReplacesAWaitingTargetRequest) {
  OperationQueue q;
  const auto first = q.enqueue_heater_write(write_of("AAA111", {reading_step(DeviceReading::HOT_WATER_TARGET, 50.0F)}));

  const auto second =
      q.enqueue_heater_write(write_of("AAA111", {reading_step(DeviceReading::HOT_WATER_TARGET, 54.0F)}));

  EXPECT_EQ(second.replaced_ticket, first.ticket);
  ASSERT_EQ(q.size(), 1u);
  EXPECT_FLOAT_EQ(q[0].heater_steps[0].value, 54.0F);
}

TEST(OperationQueueHeaterWrite, ATargetOnlyRequestQueuesBehindAWaitingModeAndTargetRequest) {
  OperationQueue q;
  const auto both = q.enqueue_heater_write(write_of("AAA111", {reading_step(DeviceReading::HOT_WATER_MODE, 1.0F),
                                                               reading_step(DeviceReading::HOT_WATER_TARGET, 50.0F)}));

  const auto target =
      q.enqueue_heater_write(write_of("AAA111", {reading_step(DeviceReading::HOT_WATER_TARGET, 54.0F)}));

  EXPECT_EQ(target.replaced_ticket, 0u) << "the mode step of the waiting request is not lost";
  ASSERT_EQ(q.size(), 2u);
  EXPECT_EQ(q[0].ticket, both.ticket);
  EXPECT_EQ(q[0].heater_steps.size(), 2u);
}

TEST(OperationQueueHeaterWrite, ARequestWithModeAwayAndTargetReplacesAWaitingTargetRequest) {
  OperationQueue q;
  const auto target =
      q.enqueue_heater_write(write_of("AAA111", {reading_step(DeviceReading::HOT_WATER_TARGET, 50.0F)}));

  const auto all = q.enqueue_heater_write(write_of(
      "AAA111", {reading_step(DeviceReading::HOT_WATER_MODE, 1.0F), reading_step(DeviceReading::HOT_WATER_AWAY, 0.0F),
                 reading_step(DeviceReading::HOT_WATER_TARGET, 54.0F)}));

  EXPECT_EQ(all.replaced_ticket, target.ticket);
  ASSERT_EQ(q.size(), 1u);
  EXPECT_EQ(q[0].heater_steps.size(), 3u);
}

TEST(OperationQueueHeaterWrite, ATargetOnlyRequestQueuesBehindAWaitingAwayRequest) {
  OperationQueue q;
  const auto away = q.enqueue_heater_write(write_of("AAA111", {reading_step(DeviceReading::HOT_WATER_AWAY, 1.0F)}));

  const auto target =
      q.enqueue_heater_write(write_of("AAA111", {reading_step(DeviceReading::HOT_WATER_TARGET, 54.0F)}));

  EXPECT_EQ(target.replaced_ticket, 0u);
  ASSERT_EQ(q.size(), 2u);
  EXPECT_EQ(q[0].ticket, away.ticket) << "away runs first, so the target is judged on it";
  EXPECT_EQ(q[1].ticket, target.ticket);
}

TEST(OperationQueueHeaterWrite, AnAwayOnlyRequestQueuesBehindAWaitingTargetRequest) {
  OperationQueue q;
  const auto target =
      q.enqueue_heater_write(write_of("AAA111", {reading_step(DeviceReading::HOT_WATER_TARGET, 54.0F)}));

  const auto away = q.enqueue_heater_write(write_of("AAA111", {reading_step(DeviceReading::HOT_WATER_AWAY, 1.0F)}));

  EXPECT_EQ(away.replaced_ticket, 0u) << "the waiting target is not lost";
  ASSERT_EQ(q.size(), 2u);
  EXPECT_EQ(q[0].ticket, target.ticket);
  EXPECT_EQ(q[1].ticket, away.ticket);
}

// === A climate request: the fields of a climate card (ADR 0143) ===

namespace {

HeaterWriteStep climate_step(HeatingWriteRequest request) { return {.target = request}; }

HeaterWriteStep mode_step(HeatingHvacMode hvac) { return climate_step({.kind = HeatingWriteKind::MODE, .hvac = hvac}); }

HeaterWriteStep target_step(float target_c) {
  return climate_step({.kind = HeatingWriteKind::TARGET, .target_c = target_c});
}

HeaterWriteStep preset_step(HeatingPresetId id) {
  return climate_step({.kind = HeatingWriteKind::PRESET, .preset = id});
}

HeaterWriteStep custom_preset_step(const char *name) {
  return climate_step({.kind = HeatingWriteKind::PRESET, .preset = HeatingPresetId::CUSTOM, .custom_name = name});
}

}  // namespace

TEST(OperationQueueHeaterWrite, ANewerRequestForTheSameClimateFieldReplacesTheWaitingOneWhateverItsValue) {
  OperationQueue q;
  const auto first = q.enqueue_heater_write(write_of("AAA111", {mode_step(HeatingHvacMode::HEAT)}));

  const auto second = q.enqueue_heater_write(write_of("AAA111", {mode_step(HeatingHvacMode::OFF)}));

  EXPECT_EQ(second.replaced_ticket, first.ticket);
  ASSERT_EQ(q.size(), 1u);
  EXPECT_EQ(std::get<HeatingWriteRequest>(q[0].heater_steps[0].target).hvac, HeatingHvacMode::OFF) << "newest wins";

  const auto target = q.enqueue_heater_write(write_of("AAA111", {target_step(20.0F)}));
  EXPECT_EQ(target.replaced_ticket, 0u) << "another field is another request";
  EXPECT_EQ(q.enqueue_heater_write(write_of("AAA111", {target_step(21.0F)})).replaced_ticket, target.ticket);
}

TEST(OperationQueueHeaterWrite, ACustomPresetAndAStandardPresetAreTwoFieldsAndTwoCustomPresetsAreOne) {
  OperationQueue q;
  const auto custom = q.enqueue_heater_write(write_of("AAA111", {custom_preset_step("Program")}));

  EXPECT_EQ(q.enqueue_heater_write(write_of("AAA111", {custom_preset_step("Auto")})).replaced_ticket, custom.ticket)
      << "the name is the value, not the field";
  EXPECT_EQ(q.enqueue_heater_write(write_of("AAA111", {preset_step(HeatingPresetId::ECO)})).replaced_ticket, 0u);
  EXPECT_EQ(q.size(), 2u);
}

TEST(OperationQueueHeaterWrite, ANewerClimateRequestReplacesTheLastWaitingOneOnlyWhenItWritesEveryFieldOfIt) {
  OperationQueue q;
  const auto waiting =
      q.enqueue_heater_write(write_of("AAA111", {mode_step(HeatingHvacMode::HEAT), target_step(20.0F)}));

  const auto mode_only = q.enqueue_heater_write(write_of("AAA111", {mode_step(HeatingHvacMode::OFF)}));
  EXPECT_EQ(mode_only.replaced_ticket, 0u) << "it leaves the target of the waiting one out";
  EXPECT_EQ(q.size(), 2u);

  const auto both = q.enqueue_heater_write(write_of("AAA111", {target_step(22.0F), mode_step(HeatingHvacMode::AUTO)}));
  EXPECT_EQ(both.replaced_ticket, mode_only.ticket) << "the last waiting one writes the mode, and so does this";
  ASSERT_EQ(q.size(), 2u);
  EXPECT_EQ(q[0].ticket, waiting.ticket) << "the first waiting request is not the last one: it stays as it is";
  EXPECT_EQ(q[1].ticket, both.ticket);
}

TEST(OperationQueueHeaterWrite, AClimateFieldIsNeverTheSameTargetAsARegisterOrAReadingAndAWaitingPollIsKept) {
  OperationQueue q;
  q.enqueue_request_status("AAA111");
  const auto climate = q.enqueue_heater_write(write_of("AAA111", {target_step(20.0F)}));

  EXPECT_EQ(q.enqueue_heater_write(write_of("AAA111", {target_step(21.0F)})).replaced_ticket, climate.ticket);
  EXPECT_EQ(q.enqueue_heater_write(write_of("AAA111", {register_step(DeviceRegister::COMFORT_SETPOINT, 20.0F)}))
                .replaced_ticket,
            0u);
  EXPECT_EQ(q.enqueue_heater_write(write_of("AAA111", {reading_step(DeviceReading::HOT_WATER_TARGET, 54.0F)}))
                .replaced_ticket,
            0u);

  size_t polls = 0;
  for (const auto &op : q)
    polls += op.type == PendingOperationType::REQUEST_STATUS ? 1 : 0;
  EXPECT_EQ(polls, 1u) << "the heater's poll reads registers the write's read-back does not cover";
}

// === Writes of one device keep the order they were given in ===

TEST(OperationQueueHeaterWrite, TargetPresetTargetOfOneDeviceAreThreeRequestsInThatOrder) {
  OperationQueue q;
  const auto first = q.enqueue_heater_write(write_of("AAA111", {target_step(20.0F)}));
  const auto preset = q.enqueue_heater_write(write_of("AAA111", {custom_preset_step("Program")}));

  const auto second = q.enqueue_heater_write(write_of("AAA111", {target_step(22.0F)}));

  EXPECT_EQ(second.replaced_ticket, 0u) << "the preset sits between them: the target is planned on what it leaves";
  ASSERT_EQ(q.size(), 3u);
  EXPECT_EQ(q[0].ticket, first.ticket);
  EXPECT_EQ(q[1].ticket, preset.ticket);
  EXPECT_EQ(q[2].ticket, second.ticket);
}

TEST(OperationQueueHeaterWrite, TargetTargetOfOneDeviceSendsOnlyTheLastAndReportsTheOtherAsReplaced) {
  OperationQueue q;
  int own = 0;
  HeaterWriteRequest older = write_of("AAA111", {target_step(20.0F)});
  older.origin = &own;
  const auto first = q.enqueue_heater_write(older);

  const auto second = q.enqueue_heater_write(write_of("AAA111", {target_step(22.0F)}));

  EXPECT_EQ(second.replaced_ticket, first.ticket);
  EXPECT_EQ(second.replaced_origin, &own) << "the dropped report reaches the entity that asked for the first";
  ASSERT_EQ(q.size(), 1u);
  EXPECT_FLOAT_EQ(std::get<HeatingWriteRequest>(q[0].heater_steps[0].target).target_c, 22.0F);
}

TEST(OperationQueueHeaterWrite, ModeTargetModeOfOneDeviceDoNotReplaceTheFirstMode) {
  OperationQueue q;
  q.enqueue_heater_write(write_of("AAA111", {mode_step(HeatingHvacMode::HEAT)}));
  q.enqueue_heater_write(write_of("AAA111", {target_step(20.0F)}));

  const auto mode = q.enqueue_heater_write(write_of("AAA111", {mode_step(HeatingHvacMode::OFF)}));

  EXPECT_EQ(mode.replaced_ticket, 0u);
  EXPECT_EQ(q.size(), 3u);
}

TEST(OperationQueueHeaterWrite, WaterHeaterModeTargetModeAndTargetAwayTargetKeepTheirOrder) {
  OperationQueue q;
  q.enqueue_heater_write(write_of("AAA111", {reading_step(DeviceReading::HOT_WATER_MODE, 1.0F)}));
  q.enqueue_heater_write(write_of("AAA111", {reading_step(DeviceReading::HOT_WATER_TARGET, 54.0F)}));
  EXPECT_EQ(
      q.enqueue_heater_write(write_of("AAA111", {reading_step(DeviceReading::HOT_WATER_MODE, 2.0F)})).replaced_ticket,
      0u);
  EXPECT_EQ(q.size(), 3u);

  OperationQueue away;
  away.enqueue_heater_write(write_of("AAA111", {reading_step(DeviceReading::HOT_WATER_TARGET, 50.0F)}));
  away.enqueue_heater_write(write_of("AAA111", {reading_step(DeviceReading::HOT_WATER_AWAY, 1.0F)}));
  EXPECT_EQ(away.enqueue_heater_write(write_of("AAA111", {reading_step(DeviceReading::HOT_WATER_TARGET, 54.0F)}))
                .replaced_ticket,
            0u);
  EXPECT_EQ(away.size(), 3u);
}

TEST(OperationQueueHeaterWrite, AWriteOfAnotherDeviceBetweenTwoWritesOfOneDeviceDoesNotPreventTheReplacement) {
  OperationQueue q;
  const auto first = q.enqueue_heater_write(write_of("AAA111", {target_step(20.0F)}));
  q.enqueue_heater_write(write_of("BBB222", {target_step(18.0F)}));
  q.enqueue_set_position("CCC333", 10);

  const auto second = q.enqueue_heater_write(write_of("AAA111", {target_step(22.0F)}));

  EXPECT_EQ(second.replaced_ticket, first.ticket);
  ASSERT_EQ(q.size(), 3u);
  EXPECT_EQ(q[0].ticket, second.ticket) << "in the place of the replaced request";
}

TEST(OperationQueue, TwoZonesOfAReadingAreTwoReads) {
  OperationQueue q;
  EXPECT_TRUE(q.enqueue_request_device_reading("DEV", {DeviceReading::ATLANTIC_ZONE_TEMPERATURE, 1}));
  EXPECT_TRUE(q.enqueue_request_device_reading("DEV", {DeviceReading::ATLANTIC_ZONE_TEMPERATURE, 2}));
  EXPECT_FALSE(q.enqueue_request_device_reading("DEV", {DeviceReading::ATLANTIC_ZONE_TEMPERATURE, 2}));
  ASSERT_EQ(q.size(), 2u);
  EXPECT_EQ(q.front().reading.zone, 1);
  EXPECT_EQ(q.back().reading.zone, 2);
}

TEST(OperationQueueHeaterWrite, AWriteOfAnotherZoneDoesNotReplaceTheWaitingOne) {
  OperationQueue q;
  q.enqueue_heater_write(write_of("AAA111", {reading_step({DeviceReading::ATLANTIC_COMFORT_TARGET, 1}, 20.0F)}));
  const auto second =
      q.enqueue_heater_write(write_of("AAA111", {reading_step({DeviceReading::ATLANTIC_COMFORT_TARGET, 2}, 18.0F)}));
  EXPECT_EQ(second.replaced_ticket, 0u);
  const auto newer =
      q.enqueue_heater_write(write_of("AAA111", {reading_step({DeviceReading::ATLANTIC_COMFORT_TARGET, 2}, 19.0F)}));
  EXPECT_EQ(newer.replaced_ticket, second.ticket);
  EXPECT_EQ(q.size(), 2u);
}

// ============================================================================
// Held heater writes (ADR 0178)
// ============================================================================

namespace {

HeaterWriteRequest light_write(const std::string &device_id, float value) {
  return write_of(device_id, {register_step(DeviceRegister::NIGHT_LIGHT, value)});
}

}  // namespace

TEST(OperationQueueHeldWrite, AHeldWriteHoldsTheLaterWritesOfItsDeviceAndOfNoOther) {
  OperationQueue q;
  q.enqueue_heater_write(light_write("AAA111", 1.0F));
  q.enqueue_heater_write(write_of("AAA111", {register_step(DeviceRegister::OPERATING_MODE, 1.0F)}));
  q.enqueue_heater_write(light_write("BBB222", 1.0F));
  std::vector<std::string> behind;

  const auto op = q.pop_unless_held([](PendingOperation &waiting) { return waiting.device_id == "AAA111"; },
                                    [&behind](PendingOperation &waiting) { behind.push_back(waiting.device_id); });

  ASSERT_TRUE(op.has_value());
  EXPECT_EQ(op->device_id, "BBB222");
  EXPECT_EQ(behind, std::vector<std::string>{"AAA111"});
  EXPECT_EQ(q.size(), 2u);
  EXPECT_FALSE(q.pop_unless_held([](PendingOperation &) { return true; }).has_value());
}

TEST(OperationQueueHeldWrite, OtherControlOperationsAreNeverHeld) {
  OperationQueue q;
  q.enqueue_set_position("AAA111", 10);

  EXPECT_TRUE(q.pop_unless_held([](PendingOperation &) { return true; }).has_value());
}

TEST(OperationQueueHeldWrite, AWritePutBackRunsBeforeTheLaterWritesOfItsDevice) {
  OperationQueue q;
  const auto first = q.enqueue_heater_write(light_write("AAA111", 1.0F));
  auto op = q.pop();
  q.enqueue_heater_write(light_write("AAA111", 0.0F));
  q.enqueue_request_status("AAA111");

  q.put_back_heater_write(std::move(*op));

  ASSERT_EQ(q.size(), 3u);
  EXPECT_EQ(q[0].ticket, first.ticket);
  EXPECT_EQ(q[2].type, PendingOperationType::REQUEST_STATUS);
}

TEST(OperationQueueHeldWrite, ARequestThatHasRunAStepIsNotReplaced) {
  OperationQueue q;
  q.enqueue_heater_write(light_write("AAA111", 1.0F));
  auto op = q.pop();
  op->heater_wait.progress.results.push_back(HeaterWriteStepResult::ACCEPTED);
  q.put_back_heater_write(std::move(*op));

  const auto second = q.enqueue_heater_write(light_write("AAA111", 0.0F));

  EXPECT_EQ(second.replaced_ticket, 0u);
  EXPECT_EQ(q.size(), 2u);
}

TEST(OperationQueueHeldWrite, AReplacedRequestStartsItsWaitAgain) {
  OperationQueue q;
  q.enqueue_heater_write(light_write("AAA111", 1.0F));
  auto op = q.pop();
  op->heater_wait.since_ms = 100;
  op->heater_wait.tried_ms = 200;
  q.put_back_heater_write(std::move(*op));

  q.enqueue_heater_write(light_write("AAA111", 0.0F));

  ASSERT_EQ(q.size(), 1u);
  EXPECT_FALSE(q[0].heater_wait.since_ms.has_value());
  EXPECT_FALSE(q[0].heater_wait.tried_ms.has_value());
}
