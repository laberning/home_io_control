/// @file heater_clock_sync_test.cpp
/// @brief HeaterController: the hub keeps the clock of a register heater that asked for it in step with its time
/// source: read, compare, write when off, read back, and nothing for a heater that did not ask (ADR 0144).
///
/// The hub's time is a settable fake (HeaterControllerFixture::wall_clock_now) and the hub's own clock is
/// test_clock::ManualClock, so no real time is read.

#include "decisions_clock.h"
#include "heater_controller.h"
#include "device_heater_clock.h"
#include "device_heating.h"

#include "heater_controller_fixture.h"
#include "heater_controller_helpers.h"
#include "log_capture.h"
#include "reading_store.h"

#include <algorithm>
#include <optional>
#include <string>
#include <vector>

using namespace esphome::home_io_control;
using namespace heater_controller_test;

namespace {

constexpr uint8_t CLOCK_REGISTER_LOW = 0x0F;
constexpr uint8_t ONE_TRY = 1;
constexpr uint32_t HOUR_MS = decisions::HEATER_CLOCK_CHECK_INTERVAL_MS;

/// Sunday 2026-11-29 09:10:01, the clock of the write a vendor bridge sent (issue #285).
constexpr HeaterClock HUB_TIME{.year = 2026, .month = 11, .day = 29, .hour = 9, .minute = 10, .second = 1};

/// The hub's time moved by @p seconds (within the same day).
HeaterClock later(const HeaterClock &base, int seconds) {
  HeaterClock moved = base;
  const int total = base.hour * 3600 + base.minute * 60 + base.second + seconds;
  moved.hour = static_cast<uint8_t>(total / 3600);
  moved.minute = static_cast<uint8_t>(total / 60 % 60);
  moved.second = static_cast<uint8_t>(total % 60);
  return moved;
}

/// The eight value bytes of register 0x010F for a clock.
std::vector<uint8_t> clock_bytes(const HeaterClock &clock) {
  uint8_t payload[HEATER_CLOCK_PAYLOAD_SIZE];
  const size_t length = encode_heater_clock_write(clock, payload);
  return std::vector<uint8_t>(payload + PRIVATE_REGISTER_HEADER_SIZE, payload + length);
}

void queue_clock_read(HeaterControllerFixture &fx, const HeaterClock &clock) {
  queue_read_reply(fx, CLOCK_REGISTER_LOW, clock_bytes(clock));
}

void queue_clock_write_ack(HeaterControllerFixture &fx) {
  fx.queue_register_ack({0x0C, 0x61, 0x01, CLOCK_REGISTER_LOW});
}

/// A radiator that asked for its clock, with a valid time source.
IoDevice *make_asking_heater(HeaterControllerFixture &fx) {
  IoDevice *dev = make_heater(fx);
  fx.controller.enable_clock_sync("ABC123");
  fx.wall_clock_now = HUB_TIME;
  return dev;
}

/// The frames sent to register 0x010F, as payloads: a read is `0C 60 01 0F`, a write `0C 61 01 0F` and the clock.
std::vector<std::vector<uint8_t>> clock_frames(const HeaterControllerFixture &fx) {
  std::vector<std::vector<uint8_t>> frames;
  for (const auto &tx : fx.radio.get_sent_data()) {
    if (sent_register(tx) == CLOCK_REGISTER_LOW)
      frames.push_back(sent_payload(
          tx, tx.at(10) == PRIVATE_REGISTER_DIRECTION_SET ? HEATER_CLOCK_PAYLOAD_SIZE : PRIVATE_REGISTER_HEADER_SIZE));
  }
  return frames;
}

size_t clock_writes(const HeaterControllerFixture &fx) {
  const auto frames = clock_frames(fx);
  return static_cast<size_t>(
      std::count_if(frames.begin(), frames.end(), [](const auto &payload) { return payload[1] == 0x61; }));
}

size_t lines_saying(const test::LogCapture &log, char level, const char *fragment) {
  return static_cast<size_t>(
      std::count_if(log.lines().begin(), log.lines().end(), [level, fragment](const test::LogCapture::Line &line) {
        return line.level == level && line.text.find(fragment) != std::string::npos;
      }));
}

const std::vector<uint8_t> CORE_REGISTERS = {0x15, COMFORT_REGISTER, DRYER_MODE, DRYER_TIMED_RUN, 0x26};

/// A towel dryer whose boot reads are done, so a poll is its recurring registers.
IoDevice *make_settled_towel_dryer(HeaterControllerFixture &fx) {
  IoDevice *dev = make_towel_dryer(fx);
  dev->model_checked = true;
  test::store_reading(*dev, DeviceReading::MAX_SETPOINT, 28.0F);
  return dev;
}

}  // namespace

// === Nothing unless the heater asked, the time is valid and the heater has the capability ===

TEST(HeaterClockSync, AHeaterThatDidNotAskIsPolledWithTheFramesItGetsTodayAndNoClockFrame) {
  HeaterControllerFixture fx;
  make_settled_towel_dryer(fx);
  fx.wall_clock_now = HUB_TIME;
  // Another heater asked: its asking changes nothing for this one.
  fx.registry.add("DEF456", {});
  test::set_kind(*fx.registry.get("DEF456"), DeviceType::ELECTRICAL_HEATER, 1);
  fx.controller.enable_clock_sync("DEF456");
  queue_core_registers(fx);

  EXPECT_TRUE(fx.controller.poll("ABC123"));

  EXPECT_EQ(sent_registers(fx), CORE_REGISTERS);
  EXPECT_TRUE(clock_frames(fx).empty());
}

TEST(HeaterClockSync, AHeaterThatAskedOnAHubWithNoTimeSourceIsSentNoClockFrame) {
  HeaterControllerFixture fx(/*with_time_source=*/false);
  make_settled_towel_dryer(fx);
  fx.controller.enable_clock_sync("ABC123");
  fx.wall_clock_now = HUB_TIME;
  queue_core_registers(fx);

  EXPECT_TRUE(fx.controller.poll("ABC123"));

  EXPECT_EQ(sent_registers(fx), CORE_REGISTERS);
}

TEST(HeaterClockSync, NoClockFrameIsSentBeforeTheTimeIsValidAndTheNextPollAsksTheTimeSourceAgain) {
  HeaterControllerFixture fx;
  make_settled_towel_dryer(fx);
  fx.controller.enable_clock_sync("ABC123");
  fx.wall_clock_now.reset();
  queue_core_registers(fx);
  EXPECT_TRUE(fx.controller.poll("ABC123"));
  EXPECT_TRUE(clock_frames(fx).empty());

  fx.wall_clock_now = HUB_TIME;
  queue_core_registers(fx);
  queue_clock_read(fx, HUB_TIME);
  EXPECT_TRUE(fx.controller.poll("ABC123"));

  ASSERT_EQ(clock_frames(fx).size(), 1u) << "the time is valid now: the clock is read at this poll";
}

TEST(HeaterClockSync, AHubTimeTheClockRulesCannotUseCountsAsNoTimeAndNothingIsSent) {
  // A year past the hub's plausible range: two clocks have no distance then, so the heater would look in step.
  HeaterControllerFixture fx;
  make_asking_heater(fx);
  fx.wall_clock_now = HeaterClock{.year = 2100, .month = 1, .day = 1, .hour = 0, .minute = 0, .second = 0};
  queue_clock_read(fx, HUB_TIME);

  fx.controller.check_heater_clock("ABC123", ONE_TRY);

  EXPECT_TRUE(clock_frames(fx).empty());
}

TEST(HeaterClockSync, AskingForTheClockOnADeviceWithoutTheCapabilityChangesNothing) {
  HeaterControllerFixture fx;
  fx.wall_clock_now = HUB_TIME;
  IoDevice *cover = make_cover(fx);
  ASSERT_NE(cover, nullptr);
  fx.controller.enable_clock_sync("ABC123");
  fx.controller.check_heater_clock("ABC123", ONE_TRY);
  EXPECT_TRUE(fx.radio.get_sent_data().empty()) << "a cover";

  HeaterControllerFixture plain;
  plain.wall_clock_now = HUB_TIME;
  plain.add_device_of_kind(DeviceType::ELECTRICAL_HEATER, 0);
  plain.controller.enable_clock_sync("ABC123");
  plain.controller.check_heater_clock("ABC123", ONE_TRY);
  EXPECT_TRUE(plain.radio.get_sent_data().empty()) << "a plain electrical heater";
}

TEST(HeaterClockSync, ADeviceWhoseKindChangedAfterItAskedIsNeverSentAClockFrame) {
  HeaterControllerFixture fx;
  IoDevice *dev = make_asking_heater(fx);
  test::set_kind(*dev, DeviceType::ELECTRICAL_HEATER, 0);  // pairing replaced the declared kind

  fx.controller.check_heater_clock("ABC123", ONE_TRY);

  EXPECT_TRUE(fx.radio.get_sent_data().empty());
}

TEST(HeaterClockSync, ADeviceTheHubDoesNotKnowIsLeftAlone) {
  HeaterControllerFixture fx;
  fx.wall_clock_now = HUB_TIME;
  fx.controller.enable_clock_sync("NOPE00");
  fx.controller.check_heater_clock("NOPE00", ONE_TRY);
  EXPECT_TRUE(fx.radio.get_sent_data().empty());
}

TEST(HeaterClockSync, TheStepRunsOnlyAfterEveryRegisterOfThePollAnswered) {
  HeaterControllerFixture fx;
  make_settled_towel_dryer(fx);
  fx.controller.enable_clock_sync("ABC123");
  fx.wall_clock_now = HUB_TIME;
  // The first register does not answer: the poll fails there.
  EXPECT_FALSE(fx.controller.poll("ABC123"));

  EXPECT_TRUE(clock_frames(fx).empty());
}

// === A clock in step is left alone ===

TEST(HeaterClockSync, AClockInStepIsReadOnceNotWrittenAndLoggedAtDebugWithBothTimes) {
  esphome::test_clock::ManualClock clock;
  HeaterControllerFixture fx;
  make_settled_towel_dryer(fx);
  fx.controller.enable_clock_sync("ABC123");
  fx.wall_clock_now = HUB_TIME;
  test::LogCapture log(/*with_text=*/true);
  queue_core_registers(fx);
  queue_clock_read(fx, later(HUB_TIME, 20));

  EXPECT_TRUE(fx.controller.poll("ABC123"));

  const auto frames = clock_frames(fx);
  ASSERT_EQ(frames.size(), 1u);
  EXPECT_EQ(frames[0], (std::vector<uint8_t>{0x0C, 0x60, 0x01, 0x0F}));
  EXPECT_EQ(lines_saying(log, 'D', "2026-11-29 09:10:21"), 1u) << "the heater's time is in the line";
  EXPECT_EQ(lines_saying(log, 'D', "2026-11-29 09:10:01"), 1u) << "the hub's time is too";
  EXPECT_EQ(log.count('W'), 0u);
}

TEST(HeaterClockSync, PollsDuringTheNextHourSendNoClockFrameAndTheFirstAfterItReadsTheClockAgain) {
  esphome::test_clock::ManualClock clock;
  HeaterControllerFixture fx;
  make_settled_towel_dryer(fx);
  fx.controller.enable_clock_sync("ABC123");
  fx.wall_clock_now = HUB_TIME;
  queue_core_registers(fx);
  queue_clock_read(fx, HUB_TIME);
  ASSERT_TRUE(fx.controller.poll("ABC123"));
  ASSERT_EQ(clock_frames(fx).size(), 1u);

  esphome::test_clock::advance_ms(HOUR_MS - 1000);
  queue_core_registers(fx);
  EXPECT_TRUE(fx.controller.poll("ABC123"));
  EXPECT_EQ(clock_frames(fx).size(), 1u) << "still inside the hour";

  esphome::test_clock::advance_ms(2000);
  fx.wall_clock_now = later(HUB_TIME, 3600);
  queue_core_registers(fx);
  queue_clock_read(fx, later(HUB_TIME, 3600));
  EXPECT_TRUE(fx.controller.poll("ABC123"));
  EXPECT_EQ(clock_frames(fx).size(), 2u) << "the hour is over: the clock is read again";
  EXPECT_EQ(clock_writes(fx), 0u);
}

// === A clock that is off is set and confirmed ===

TEST(HeaterClockSync, AClockThatIsOffIsWrittenWithTheHubsTimeReadBackAndLoggedAtInfo) {
  esphome::test_clock::ManualClock clock;
  HeaterControllerFixture fx;
  make_asking_heater(fx);
  test::LogCapture log(/*with_text=*/true);
  const HeaterClock heater_time = later(HUB_TIME, -7200);  // two hours behind
  queue_clock_read(fx, heater_time);
  queue_clock_write_ack(fx);
  queue_clock_read(fx, later(HUB_TIME, 1));

  fx.controller.check_heater_clock("ABC123", ONE_TRY);

  const auto frames = clock_frames(fx);
  ASSERT_EQ(frames.size(), 3u);
  EXPECT_EQ(frames[0], (std::vector<uint8_t>{0x0C, 0x60, 0x01, 0x0F}));
  EXPECT_EQ(frames[1], (std::vector<uint8_t>{0x0C, 0x61, 0x01, 0x0F, 0x01, 0x0A, 0x09, 0x1D, 0x06, 0x0B, 0xEA, 0x07}))
      << "the bridge's bytes for the hub's time";
  EXPECT_EQ(frames[2], (std::vector<uint8_t>{0x0C, 0x60, 0x01, 0x0F}));
  EXPECT_EQ(lines_saying(log, 'I', "clock set from 2026-11-29 07:10:01 to 2026-11-29 09:10:02"), 1u);
  EXPECT_EQ(log.count('W'), 0u);
}

TEST(HeaterClockSync, ARadiatorIsGivenTheHubsOwnSecondAndItsReadBackNoMoreThanTenSeconds) {
  // A water heater's clock is set to the whole minute and judged with that rounding on top (ADR 0164); this one is not.
  esphome::test_clock::ManualClock clock;
  HeaterControllerFixture fx;
  make_asking_heater(fx);
  test::LogCapture log(/*with_text=*/true);
  const HeaterClock hub_at_write = later(HUB_TIME, 32);  // 09:10:33
  fx.wall_clock_now = hub_at_write;
  queue_clock_read(fx, later(hub_at_write, -600));
  queue_clock_write_ack(fx);
  queue_clock_read(fx, later(hub_at_write, -11));

  fx.controller.check_heater_clock("ABC123", ONE_TRY);

  ASSERT_EQ(clock_frames(fx).size(), 3u);
  EXPECT_EQ(clock_frames(fx)[1],
            (std::vector<uint8_t>{0x0C, 0x61, 0x01, 0x0F, 0x21, 0x0A, 0x09, 0x1D, 0x06, 0x0B, 0xEA, 0x07}));
  EXPECT_EQ(lines_saying(log, 'W', "setting its clock did not hold"), 1u);
}

TEST(HeaterClockSync, TheWriteIsNotFollowedByTheSettingWritesPostWritePoll) {
  esphome::test_clock::ManualClock clock;
  HeaterControllerFixture fx;
  make_asking_heater(fx);
  queue_clock_read(fx, later(HUB_TIME, -600));
  queue_clock_write_ack(fx);
  queue_clock_read(fx, HUB_TIME);

  fx.controller.check_heater_clock("ABC123", ONE_TRY);

  ASSERT_EQ(clock_writes(fx), 1u);
  EXPECT_TRUE(fx.timers.empty()) << "no poll is armed by the clock step; the 45 s poll of a setting write is not";
}

TEST(HeaterClockSync, AClockWithTheWrongWeekdayIsSetAlthoughItsTimeIsRight) {
  esphome::test_clock::ManualClock clock;
  HeaterControllerFixture fx;
  make_asking_heater(fx);
  std::vector<uint8_t> bytes = clock_bytes(HUB_TIME);
  bytes[4] = 0x02;  // Wednesday on a Sunday date
  queue_read_reply(fx, CLOCK_REGISTER_LOW, bytes);
  queue_clock_write_ack(fx);
  queue_clock_read(fx, HUB_TIME);

  fx.controller.check_heater_clock("ABC123", ONE_TRY);

  EXPECT_EQ(clock_writes(fx), 1u);
}

TEST(HeaterClockSync, AClockThatWasNeverSetWithFieldsOutOfRangeIsSet) {
  esphome::test_clock::ManualClock clock;
  HeaterControllerFixture fx;
  make_asking_heater(fx);
  queue_read_reply(fx, CLOCK_REGISTER_LOW, {0x00, 0x00, 0x00, 0x00, 0xFF, 0x00, 0x00, 0x00});
  queue_clock_write_ack(fx);
  queue_clock_read(fx, HUB_TIME);

  fx.controller.check_heater_clock("ABC123", ONE_TRY);

  EXPECT_EQ(clock_writes(fx), 1u);
}

TEST(HeaterClockSync, ASetClockIsReadAgainAfterTheHourNotBefore) {
  esphome::test_clock::ManualClock clock;
  HeaterControllerFixture fx;
  make_asking_heater(fx);
  queue_clock_read(fx, later(HUB_TIME, -600));
  queue_clock_write_ack(fx);
  queue_clock_read(fx, HUB_TIME);
  fx.controller.check_heater_clock("ABC123", ONE_TRY);
  ASSERT_EQ(clock_frames(fx).size(), 3u);

  esphome::test_clock::advance_ms(HOUR_MS - 1);
  fx.controller.check_heater_clock("ABC123", ONE_TRY);
  EXPECT_EQ(clock_frames(fx).size(), 3u);

  esphome::test_clock::advance_ms(1);
  queue_clock_read(fx, HUB_TIME);
  fx.controller.check_heater_clock("ABC123", ONE_TRY);
  EXPECT_EQ(clock_frames(fx).size(), 4u);
}

// === A change of summer time is followed ===

TEST(HeaterClockSync, ATimeSourceThatJumpedAnHourSetsTheHeaterAtTheNextHourlyCheck) {
  esphome::test_clock::ManualClock clock;
  HeaterControllerFixture fx;
  make_asking_heater(fx);
  queue_clock_read(fx, HUB_TIME);
  fx.controller.check_heater_clock("ABC123", ONE_TRY);
  ASSERT_EQ(clock_writes(fx), 0u);

  // An hour later the hub's local time has moved two hours: one for the hour, one for the change of time.
  esphome::test_clock::advance_ms(HOUR_MS);
  fx.wall_clock_now = later(HUB_TIME, 2 * 3600);
  queue_clock_read(fx, later(HUB_TIME, 3600));  // the heater's clock moved by the hour only
  queue_clock_write_ack(fx);
  queue_clock_read(fx, later(HUB_TIME, 2 * 3600));
  fx.controller.check_heater_clock("ABC123", ONE_TRY);

  EXPECT_EQ(clock_writes(fx), 1u);

  // The hour after: the heater kept the new time, so it is read and left alone; one write per change, no oscillation.
  esphome::test_clock::advance_ms(HOUR_MS);
  fx.wall_clock_now = later(HUB_TIME, 3 * 3600);
  queue_clock_read(fx, later(HUB_TIME, 3 * 3600));
  fx.controller.check_heater_clock("ABC123", ONE_TRY);
  EXPECT_EQ(clock_writes(fx), 1u);
  EXPECT_EQ(clock_frames(fx).size(), 5u) << "read, read, write, read back, read";
}

TEST(HeaterClockSync, ATimeSourceThatJumpedAnHourBackSetsTheHeaterOnceToo) {
  esphome::test_clock::ManualClock clock;
  HeaterControllerFixture fx;
  make_asking_heater(fx);
  queue_clock_read(fx, HUB_TIME);
  fx.controller.check_heater_clock("ABC123", ONE_TRY);

  // An hour later the hub's local time shows the same hour again (the change to winter time); the heater moved on.
  esphome::test_clock::advance_ms(HOUR_MS);
  queue_clock_read(fx, later(HUB_TIME, 3600));
  queue_clock_write_ack(fx);
  queue_clock_read(fx, HUB_TIME);
  fx.controller.check_heater_clock("ABC123", ONE_TRY);
  EXPECT_EQ(clock_writes(fx), 1u);

  esphome::test_clock::advance_ms(HOUR_MS);
  fx.wall_clock_now = later(HUB_TIME, 3600);
  queue_clock_read(fx, later(HUB_TIME, 3600));
  fx.controller.check_heater_clock("ABC123", ONE_TRY);
  EXPECT_EQ(clock_writes(fx), 1u) << "in step after the one write";
}

// === A clock that does not stay set is given up ===

namespace {

/// One hourly check that finds the heater ten minutes behind @p hub_now and sets it, the write holding.
void run_check_that_sets(HeaterControllerFixture &fx, const HeaterClock &hub_now) {
  fx.wall_clock_now = hub_now;
  queue_clock_read(fx, later(hub_now, -600));
  queue_clock_write_ack(fx);
  queue_clock_read(fx, hub_now);
  fx.controller.check_heater_clock("ABC123", ONE_TRY);
  esphome::test_clock::advance_ms(HOUR_MS);
}

}  // namespace

TEST(HeaterClockSync, AClockThatIsOffAgainAfterThreeSetsInARowWarnsOnceAndIsNotWrittenAgainThisBoot) {
  esphome::test_clock::ManualClock clock;
  HeaterControllerFixture fx;
  make_asking_heater(fx);
  test::LogCapture log(/*with_text=*/true);
  for (int hour = 0; hour < 3; hour++)
    run_check_that_sets(fx, later(HUB_TIME, hour * 3600));
  ASSERT_EQ(clock_writes(fx), 3u);
  ASSERT_EQ(lines_saying(log, 'W', "does not stay set"), 0u);

  // The fourth check finds it off again: one read, one warning with both times, no write.
  fx.wall_clock_now = later(HUB_TIME, 3 * 3600);
  queue_clock_read(fx, later(HUB_TIME, 3 * 3600 - 600));
  fx.controller.check_heater_clock("ABC123", ONE_TRY);

  EXPECT_EQ(clock_writes(fx), 3u);
  EXPECT_EQ(lines_saying(log, 'W', "does not stay set"), 1u);
  EXPECT_EQ(lines_saying(log, 'W', "2026-11-29 12:00:01"), 1u) << "the heater's time as read";
  EXPECT_EQ(lines_saying(log, 'W', "2026-11-29 12:10:01"), 1u) << "the hub's time";
  const size_t sent = fx.radio.get_sent_data().size();

  esphome::test_clock::advance_ms(HOUR_MS * 3);
  fx.controller.check_heater_clock("ABC123", ONE_TRY);
  EXPECT_EQ(fx.radio.get_sent_data().size(), sent) << "no further clock frame in this boot";
  EXPECT_EQ(lines_saying(log, 'W', "does not stay set"), 1u);
}

TEST(HeaterClockSync, ACheckThatFindsTheClockInStepStartsTheCountOfSetsAgain) {
  esphome::test_clock::ManualClock clock;
  HeaterControllerFixture fx;
  make_asking_heater(fx);
  test::LogCapture log(/*with_text=*/true);
  run_check_that_sets(fx, HUB_TIME);
  run_check_that_sets(fx, later(HUB_TIME, 3600));

  // In step for one check: the two sets before it no longer count.
  fx.wall_clock_now = later(HUB_TIME, 2 * 3600);
  queue_clock_read(fx, later(HUB_TIME, 2 * 3600));
  fx.controller.check_heater_clock("ABC123", ONE_TRY);
  esphome::test_clock::advance_ms(HOUR_MS);

  for (int hour = 3; hour < 6; hour++)
    run_check_that_sets(fx, later(HUB_TIME, hour * 3600));

  EXPECT_EQ(clock_writes(fx), 5u) << "two sets, a check in step, three more";
  EXPECT_EQ(lines_saying(log, 'W', "does not stay set"), 0u);
}

// === A write that does not hold is not repeated ===

TEST(HeaterClockSync, AWriteTheHeaterDoesNotAcknowledgeWarnsOnceAndStopsTheWritesForTheBoot) {
  esphome::test_clock::ManualClock clock;
  HeaterControllerFixture fx;
  make_asking_heater(fx);
  test::LogCapture log(/*with_text=*/true);
  queue_clock_read(fx, later(HUB_TIME, -600));
  // no acknowledgement queued

  fx.controller.check_heater_clock("ABC123", ONE_TRY);

  EXPECT_EQ(lines_saying(log, 'W', "setting its clock did not hold"), 1u);
  EXPECT_EQ(lines_saying(log, 'W', "2026-11-29 09:00:01"), 1u) << "the heater's time as read";
  EXPECT_EQ(lines_saying(log, 'W', "2026-11-29 09:10:01"), 1u) << "the time the hub wrote";
  const size_t sent = fx.radio.get_sent_data().size();

  esphome::test_clock::advance_ms(HOUR_MS * 3);
  fx.controller.check_heater_clock("ABC123", ONE_TRY);
  EXPECT_EQ(fx.radio.get_sent_data().size(), sent) << "no further clock frame in this boot";
}

TEST(HeaterClockSync, AReadBackThatIsStillOffWarnsOnceAndStopsTheWritesForTheBoot) {
  esphome::test_clock::ManualClock clock;
  HeaterControllerFixture fx;
  make_asking_heater(fx);
  test::LogCapture log(/*with_text=*/true);
  queue_clock_read(fx, later(HUB_TIME, -600));
  queue_clock_write_ack(fx);
  queue_clock_read(fx, later(HUB_TIME, -600));  // the heater ignored the write

  fx.controller.check_heater_clock("ABC123", ONE_TRY);

  EXPECT_EQ(lines_saying(log, 'W', "setting its clock did not hold"), 1u);
  EXPECT_EQ(lines_saying(log, 'I', "clock set"), 0u);
  EXPECT_EQ(clock_writes(fx), 1u);

  esphome::test_clock::advance_ms(HOUR_MS * 3);
  fx.controller.check_heater_clock("ABC123", ONE_TRY);
  EXPECT_EQ(clock_writes(fx), 1u);
  EXPECT_EQ(clock_frames(fx).size(), 3u);
}

TEST(HeaterClockSync, AReadBackThatGetsNoAnswerWarnsOnceAndStopsTheWritesForTheBoot) {
  esphome::test_clock::ManualClock clock;
  HeaterControllerFixture fx;
  make_asking_heater(fx);
  test::LogCapture log(/*with_text=*/true);
  queue_clock_read(fx, later(HUB_TIME, -600));
  queue_clock_write_ack(fx);

  fx.controller.check_heater_clock("ABC123", ONE_TRY);

  EXPECT_EQ(lines_saying(log, 'W', "setting its clock did not hold"), 1u);
  const size_t sent = fx.radio.get_sent_data().size();
  esphome::test_clock::advance_ms(HOUR_MS * 3);
  fx.controller.check_heater_clock("ABC123", ONE_TRY);
  EXPECT_EQ(fx.radio.get_sent_data().size(), sent);
}

// === A heater without the register is left alone ===

TEST(HeaterClockSync, AnAnswerWithoutValueBytesMeansNoClockLoggedOnceAndNeverAskedAgain) {
  esphome::test_clock::ManualClock clock;
  HeaterControllerFixture fx;
  make_asking_heater(fx);
  test::LogCapture log(/*with_text=*/true);
  queue_read_reply(fx, CLOCK_REGISTER_LOW, {});

  fx.controller.check_heater_clock("ABC123", ONE_TRY);

  EXPECT_EQ(lines_saying(log, 'I', "has no clock"), 1u);
  ASSERT_EQ(clock_frames(fx).size(), 1u);
  esphome::test_clock::advance_ms(HOUR_MS * 3);
  fx.controller.check_heater_clock("ABC123", ONE_TRY);
  EXPECT_EQ(clock_frames(fx).size(), 1u);
  EXPECT_EQ(lines_saying(log, 'I', "has no clock"), 1u) << "logged once";
}

TEST(HeaterClockSync, AnAnswerOfAnotherLengthThanEightMeansNoClock) {
  esphome::test_clock::ManualClock clock;
  HeaterControllerFixture fx;
  make_asking_heater(fx);
  test::LogCapture log(/*with_text=*/true);
  queue_read_reply(fx, CLOCK_REGISTER_LOW, {0x01, 0x02, 0x03});

  fx.controller.check_heater_clock("ABC123", ONE_TRY);

  EXPECT_EQ(lines_saying(log, 'I', "has no clock"), 1u);
  EXPECT_EQ(clock_writes(fx), 0u);
}

TEST(HeaterClockSync, AnAnswerThatRepeatsTheRegisterBeforeItAndFollowsTheControlMeansNoClock) {
  esphome::test_clock::ManualClock clock;
  HeaterControllerFixture fx;
  make_asking_heater(fx);
  test::LogCapture log(/*with_text=*/true);
  // A register that is proven answers (the room temperature), then another one answers eight bytes, which the clock
  // read then repeats; the control read and the second answer show it follows the control (ADR 0104).
  queue_read_reply(fx, 0x15, {0x1B, 0x08});
  IoFrame proven;
  ASSERT_TRUE(fx.controller.read_heating_register("ABC123", DeviceRegister::ROOM_TEMPERATURE, nullptr, ONE_TRY));
  queue_read_reply(fx, 0x1F, clock_bytes(HUB_TIME));
  IoFrame other;
  ASSERT_TRUE(fx.controller.read_private_register("ABC123", 0x01, 0x1F, "other", other, ONE_TRY));
  queue_read_reply(fx, CLOCK_REGISTER_LOW, clock_bytes(HUB_TIME));  // the copy
  queue_read_reply(fx, 0x15, {0x1B, 0x08});                         // the control
  queue_read_reply(fx, CLOCK_REGISTER_LOW, {0x1B, 0x08});           // the register follows the control

  fx.controller.check_heater_clock("ABC123", ONE_TRY);

  EXPECT_EQ(lines_saying(log, 'I', "has no clock"), 1u);
  EXPECT_EQ(clock_writes(fx), 0u);
}

TEST(HeaterClockSync, AnUnsettledAnswerChangesNothingAndTheClockIsAskedAgainAtTheNextPoll) {
  esphome::test_clock::ManualClock clock;
  HeaterControllerFixture fx;
  make_asking_heater(fx);
  test::LogCapture log(/*with_text=*/true);
  // The reply before the clock read carries the same eight bytes, and no register is proven to control it with.
  queue_read_reply(fx, 0x1F, clock_bytes(later(HUB_TIME, -600)));
  IoFrame other;
  ASSERT_TRUE(fx.controller.read_private_register("ABC123", 0x01, 0x1F, "other", other, ONE_TRY));
  queue_clock_read(fx, later(HUB_TIME, -600));

  fx.controller.check_heater_clock("ABC123", ONE_TRY);

  EXPECT_EQ(clock_frames(fx).size(), 1u);
  EXPECT_EQ(clock_writes(fx), 0u) << "an answer that may be a copy is never a reason to write";
  EXPECT_EQ(lines_saying(log, 'I', "has no clock"), 0u);

  queue_clock_read(fx, later(HUB_TIME, -600));
  fx.controller.check_heater_clock("ABC123", ONE_TRY);
  EXPECT_EQ(clock_frames(fx).size(), 2u) << "asked again, no wait of an hour";
}

TEST(HeaterClockSync, AMissingAnswerChangesNothingAndTheClockIsAskedAgainAtTheNextPoll) {
  esphome::test_clock::ManualClock clock;
  HeaterControllerFixture fx;
  make_asking_heater(fx);
  test::LogCapture log(/*with_text=*/true);

  fx.controller.check_heater_clock("ABC123", ONE_TRY);
  EXPECT_EQ(lines_saying(log, 'I', "has no clock"), 0u);
  const size_t first = clock_frames(fx).size();
  ASSERT_GE(first, 1u);

  queue_clock_read(fx, HUB_TIME);
  fx.controller.check_heater_clock("ABC123", ONE_TRY);
  EXPECT_GT(clock_frames(fx).size(), first) << "asked again, no wait of an hour";
}

// === The clock step never fails the poll ===

TEST(HeaterClockSync, WhateverTheClockStepComesToThePollEndsAsItWouldWithoutIt) {
  // Each case: the replies the clock step gets after the five core registers; the poll must answer true, move no
  // backoff and arm the regular poll timer, exactly as without the step.
  struct Case {
    const char *name;
    std::function<void(HeaterControllerFixture &)> replies;
  };
  const std::vector<Case> cases = {
      {"no answer at all", [](HeaterControllerFixture &) {}},
      {"in step", [](HeaterControllerFixture &fx) { queue_clock_read(fx, HUB_TIME); }},
      {"no clock", [](HeaterControllerFixture &fx) { queue_read_reply(fx, CLOCK_REGISTER_LOW, {}); }},
      {"a write that did not hold", [](HeaterControllerFixture &fx) { queue_clock_read(fx, later(HUB_TIME, -600)); }},
      {"a write that held",
       [](HeaterControllerFixture &fx) {
         queue_clock_read(fx, later(HUB_TIME, -600));
         queue_clock_write_ack(fx);
         queue_clock_read(fx, HUB_TIME);
       }},
  };
  for (const Case &c : cases) {
    esphome::test_clock::ManualClock clock;
    HeaterControllerFixture fx;
    make_settled_towel_dryer(fx);
    fx.controller.enable_clock_sync("ABC123");
    fx.wall_clock_now = HUB_TIME;
    queue_core_registers(fx);
    c.replies(fx);

    EXPECT_TRUE(fx.controller.poll("ABC123")) << c.name;

    EXPECT_TRUE(fx.backoffs.empty()) << c.name;
    EXPECT_EQ(fx.poll_policy.get_status_poll_failures("ABC123"), 0u) << c.name;
    ASSERT_FALSE(fx.timers.empty()) << c.name;
    EXPECT_EQ(fx.timers.back().delay_ms, HEATING_POLL_DEFAULT_INTERVAL_MS) << c.name;
  }
}
