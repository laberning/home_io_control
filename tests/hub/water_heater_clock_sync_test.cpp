/// @file water_heater_clock_sync_test.cpp
/// @brief HeaterController: the clock of a heat-pump water heater (register 0x000F, weekday 0xFF) is read before it is
/// set, its difference to the hub's time is shown without writing, and nothing is sent for a heater whose entry has
/// neither key (ADR 0164).
///
/// The hub's time is a settable fake (HeaterControllerFixture::wall_clock_now) and the hub's own clock is
/// test_clock::ManualClock, so no real time is read. The radiators' and the electric water heater's clock tests are
/// heater_clock_sync_test.cpp and heater_controller_guelma_test.cpp.

#include "decisions_clock.h"
#include "heater_controller.h"
#include "device_dhw.h"
#include "device_heater_clock.h"
#include "device_model.h"

#include "heater_controller_fixture.h"
#include "heater_controller_helpers.h"
#include "log_capture.h"

#include <algorithm>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

using namespace esphome::home_io_control;
using namespace heater_controller_test;

namespace {

constexpr uint8_t ONE_TRY = 1;
constexpr uint32_t HOUR_MS = decisions::HEATER_CLOCK_CHECK_INTERVAL_MS;
constexpr uint8_t WEEKDAY_BYTE_OFFSET = 4;  ///< Of the eight value bytes.

/// Sunday 2026-11-29 09:10:01.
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

/// The eight value bytes of register 0x000F as a Calypso answers: the clock with a weekday byte of 0xFF.
std::vector<uint8_t> calypso_clock_bytes(const HeaterClock &clock, uint8_t weekday = HEATER_CLOCK_WEEKDAY_UNREPORTED) {
  uint8_t payload[HEATER_CLOCK_PAYLOAD_SIZE];
  const size_t length = encode_clock_register_write(DHW_REGISTER_HIGH_BYTE, DHW_CLOCK_REGISTER, clock, payload);
  std::vector<uint8_t> bytes(payload + PRIVATE_REGISTER_HEADER_SIZE, payload + length);
  bytes[WEEKDAY_BYTE_OFFSET] = weekday;
  return bytes;
}

void queue_clock_read(HeaterControllerFixture &fx, std::vector<uint8_t> value) {
  std::vector<uint8_t> payload = {0x0C, 0x60, DHW_REGISTER_HIGH_BYTE, DHW_CLOCK_REGISTER};
  payload.insert(payload.end(), value.begin(), value.end());
  fx.queue_register_ack(payload);
}

void queue_clock_read(HeaterControllerFixture &fx, const HeaterClock &clock) {
  queue_clock_read(fx, calypso_clock_bytes(clock));
}

void queue_clock_write_ack(HeaterControllerFixture &fx) {
  fx.queue_register_ack({0x0C, 0x61, DHW_REGISTER_HIGH_BYTE, DHW_CLOCK_REGISTER});
}

/// An Atlantic Explorer V4, which has the Calypso's registers; nobody has read its clock.
IoDevice *make_explorer_v4(HeaterControllerFixture &fx) {
  DeviceConfig config;
  config.type = DeviceType::DOMESTIC_HOT_WATER;
  config.model = DeviceModel::EXPLORER_V4;
  config.entity_class = DeviceCapabilityClass::WATER_HEATER;
  IoDevice *dev = fx.add_device(config);
  EXPECT_NE(dev, nullptr);
  return dev;
}

/// The frames sent to the clock register as payloads: a read is `0C 60 00 0F`, a write `0C 61 00 0F` and the clock.
std::vector<std::vector<uint8_t>> clock_frames(const HeaterControllerFixture &fx) {
  std::vector<std::vector<uint8_t>> frames;
  for (const auto &tx : fx.radio.get_sent_data()) {
    if (tx.at(11) == DHW_REGISTER_HIGH_BYTE && sent_register(tx) == DHW_CLOCK_REGISTER)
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

/// A Calypso whose entry asked to set its clock, with a valid hub time.
IoDevice *make_setting_calypso(HeaterControllerFixture &fx) {
  IoDevice *dev = make_water_heater(fx);
  fx.controller.enable_clock_sync("ABC123");
  fx.wall_clock_now = HUB_TIME;
  return dev;
}

/// A Calypso whose entry declared the difference sensor, with a valid hub time.
IoDevice *make_showing_calypso(HeaterControllerFixture &fx) {
  IoDevice *dev = make_water_heater(fx);
  fx.controller.enable_clock_difference("ABC123");
  fx.wall_clock_now = HUB_TIME;
  return dev;
}

/// One check of a clock that is off and is set and confirmed.
void run_check_that_sets(HeaterControllerFixture &fx, const HeaterClock &hub_now) {
  fx.wall_clock_now = hub_now;
  queue_clock_read(fx, later(hub_now, -600));
  queue_clock_write_ack(fx);
  queue_clock_read(fx, later(hub_now, 1));
  fx.controller.check_heater_clock("ABC123", ONE_TRY);
  esphome::test_clock::advance_ms(HOUR_MS);
}

}  // namespace

// === The capability ===

TEST(WaterHeaterClock, TheHeatPumpKindsHaveAReadableClockAndTheElectricOneOnlyAWritableClock) {
  HeaterControllerFixture fx;
  EXPECT_TRUE(has_feature(make_water_heater(fx)->features, DeviceFeature::HOT_WATER_READABLE_CLOCK)) << "Calypso";
  EXPECT_TRUE(has_feature(make_calypso_split(fx)->features, DeviceFeature::HOT_WATER_READABLE_CLOCK));
  EXPECT_TRUE(has_feature(make_explorer_v4(fx)->features, DeviceFeature::HOT_WATER_READABLE_CLOCK));
  EXPECT_FALSE(has_feature(make_water_heater(fx)->features, DeviceFeature::HOT_WATER_CLOCK)) << "not the blind write";
  EXPECT_EQ(readable_clock_kind(make_water_heater(fx)->features)->register_high, DHW_REGISTER_HIGH_BYTE);
}

// === Nothing unless an entry asked ===

TEST(WaterHeaterClock, ACalypsoWhoseEntryHasNeitherKeyIsNeverReadOrWritten) {
  HeaterControllerFixture fx;
  make_water_heater(fx);
  fx.wall_clock_now = HUB_TIME;

  fx.controller.check_heater_clock("ABC123", ONE_TRY);

  EXPECT_TRUE(fx.radio.get_sent_data().empty());
}

TEST(WaterHeaterClock, TheDifferenceOfAHeaterWithoutAReadableClockIsNeverAsked) {
  HeaterControllerFixture fx;
  fx.wall_clock_now = HUB_TIME;
  make_cover(fx);
  fx.controller.enable_clock_difference("ABC123");
  fx.controller.check_heater_clock("ABC123", ONE_TRY);
  EXPECT_TRUE(fx.radio.get_sent_data().empty());
}

TEST(WaterHeaterClock, ANoTimeSourceOrNoValidTimeSendsNothing) {
  {
    HeaterControllerFixture fx(/*with_time_source=*/false);
    make_showing_calypso(fx);
    fx.controller.check_heater_clock("ABC123", ONE_TRY);
    EXPECT_TRUE(fx.radio.get_sent_data().empty());
  }
  HeaterControllerFixture fx;
  make_showing_calypso(fx);
  fx.wall_clock_now.reset();
  fx.controller.check_heater_clock("ABC123", ONE_TRY);
  EXPECT_TRUE(fx.radio.get_sent_data().empty()) << "the time source has no time yet";
}

// === The difference is shown and never written ===

TEST(WaterHeaterClock, AHeaterBehindTheHubShowsANegativeDifferenceAndIsNotWritten) {
  esphome::test_clock::ManualClock clock;
  HeaterControllerFixture fx;
  IoDevice *dev = make_showing_calypso(fx);
  queue_clock_read(fx, later(HUB_TIME, -7200));

  fx.controller.check_heater_clock("ABC123", ONE_TRY);

  ASSERT_EQ(clock_frames(fx).size(), 1u);
  EXPECT_EQ(clock_frames(fx)[0], (std::vector<uint8_t>{0x0C, 0x60, 0x00, 0x0F}));
  EXPECT_EQ(clock_writes(fx), 0u) << "shown only: no key asked for the write";
  EXPECT_EQ(dev->clock_difference_s, std::optional<int64_t>(-7200));
}

TEST(WaterHeaterClock, AHeaterAheadOfTheHubShowsAPositiveDifference) {
  esphome::test_clock::ManualClock clock;
  HeaterControllerFixture fx;
  IoDevice *dev = make_showing_calypso(fx);
  queue_clock_read(fx, later(HUB_TIME, 45));

  fx.controller.check_heater_clock("ABC123", ONE_TRY);

  EXPECT_EQ(dev->clock_difference_s, std::optional<int64_t>(45));
}

TEST(WaterHeaterClock, ADifferenceNobodyAskedToShowIsNotKeptOnTheRecord) {
  esphome::test_clock::ManualClock clock;
  HeaterControllerFixture fx;
  IoDevice *dev = make_setting_calypso(fx);
  queue_clock_read(fx, later(HUB_TIME, 5));

  fx.controller.check_heater_clock("ABC123", ONE_TRY);

  EXPECT_FALSE(dev->clock_difference_s.has_value());
}

TEST(WaterHeaterClock, TheEntitiesAreToldTheNewDifferenceWhenItChanges) {
  esphome::test_clock::ManualClock clock;
  HeaterControllerFixture fx;
  make_showing_calypso(fx);
  std::optional<int64_t> told;
  fx.registry.subscribe([&told](const std::string &, const IoDevice &dev) { told = dev.clock_difference_s; });
  queue_clock_read(fx, later(HUB_TIME, -30));
  fx.controller.check_heater_clock("ABC123", ONE_TRY);
  EXPECT_EQ(told, std::optional<int64_t>(-30));

  esphome::test_clock::advance_ms(HOUR_MS);
  queue_clock_read(fx, later(HUB_TIME, -90));
  fx.controller.check_heater_clock("ABC123", ONE_TRY);
  EXPECT_EQ(told, std::optional<int64_t>(-90));
}

TEST(WaterHeaterClock, AClockThatIsNoDateShowsNoDifference) {
  esphome::test_clock::ManualClock clock;
  HeaterControllerFixture fx;
  IoDevice *dev = make_showing_calypso(fx);
  queue_clock_read(fx, std::vector<uint8_t>(HEATER_CLOCK_VALUE_SIZE, 0x00));  // a clock that was never set

  fx.controller.check_heater_clock("ABC123", ONE_TRY);

  EXPECT_FALSE(dev->clock_difference_s.has_value());
  EXPECT_EQ(clock_writes(fx), 0u);
}

TEST(WaterHeaterClock, ADifferenceIsReadAgainAfterTheHourAndAMissedReadKeepsTheLastValue) {
  esphome::test_clock::ManualClock clock;
  HeaterControllerFixture fx;
  IoDevice *dev = make_showing_calypso(fx);
  queue_clock_read(fx, later(HUB_TIME, -600));
  fx.controller.check_heater_clock("ABC123", ONE_TRY);
  ASSERT_EQ(dev->clock_difference_s, std::optional<int64_t>(-600));

  esphome::test_clock::advance_ms(HOUR_MS - 1000);
  fx.controller.check_heater_clock("ABC123", ONE_TRY);
  EXPECT_EQ(clock_frames(fx).size(), 1u) << "still inside the hour";

  esphome::test_clock::advance_ms(2000);
  fx.wall_clock_now = later(HUB_TIME, 3600);
  fx.controller.check_heater_clock("ABC123", ONE_TRY);  // no reply queued: the read misses
  EXPECT_EQ(clock_frames(fx).size(), 2u) << "the hour is over: the clock is read again";
  EXPECT_EQ(dev->clock_difference_s, std::optional<int64_t>(-600)) << "a missed read keeps the last value";
}

TEST(WaterHeaterClock, TheDifferenceIsClearedWhileTheHubHasNoValidTime) {
  esphome::test_clock::ManualClock clock;
  HeaterControllerFixture fx;
  IoDevice *dev = make_showing_calypso(fx);
  queue_clock_read(fx, later(HUB_TIME, -600));
  fx.controller.check_heater_clock("ABC123", ONE_TRY);
  ASSERT_TRUE(dev->clock_difference_s.has_value());

  esphome::test_clock::advance_ms(HOUR_MS / 2);  // the next read is not due: the value goes all the same
  fx.wall_clock_now.reset();
  fx.controller.check_heater_clock("ABC123", ONE_TRY);

  EXPECT_FALSE(dev->clock_difference_s.has_value());
  EXPECT_EQ(clock_frames(fx).size(), 1u) << "nothing is read without a time to compare with";
}

TEST(WaterHeaterClock, TheHourlyCheckSurvivesTheWrapOfTheMillisecondCounter) {
  esphome::test_clock::ManualClock clock;
  esphome::test_clock::set_ms(UINT32_MAX - 1000);
  HeaterControllerFixture fx;
  make_showing_calypso(fx);
  queue_clock_read(fx, HUB_TIME);
  fx.controller.check_heater_clock("ABC123", ONE_TRY);
  ASSERT_EQ(clock_frames(fx).size(), 1u);

  esphome::test_clock::advance_ms(HOUR_MS - 500);  // the counter has wrapped; the check is not yet due
  fx.controller.check_heater_clock("ABC123", ONE_TRY);
  EXPECT_EQ(clock_frames(fx).size(), 1u);

  esphome::test_clock::advance_ms(1000);
  queue_clock_read(fx, HUB_TIME);
  fx.controller.check_heater_clock("ABC123", ONE_TRY);
  EXPECT_EQ(clock_frames(fx).size(), 2u);
}

// === The weekday ===

TEST(WaterHeaterClock, AWeekdayOfFFNeverMakesAClockInStepCountAsWrong) {
  esphome::test_clock::ManualClock clock;
  HeaterControllerFixture fx;
  make_setting_calypso(fx);
  queue_clock_read(fx, later(HUB_TIME, 20));

  fx.controller.check_heater_clock("ABC123", ONE_TRY);

  EXPECT_EQ(clock_frames(fx).size(), 1u);
  EXPECT_EQ(clock_writes(fx), 0u);
}

TEST(WaterHeaterClock, AnotherWeekdayThatDoesNotFitTheDateStillMeansTheClockIsToBeSet) {
  esphome::test_clock::ManualClock clock;
  HeaterControllerFixture fx;
  make_setting_calypso(fx);
  queue_clock_read(fx, calypso_clock_bytes(HUB_TIME, 0x02));  // Wednesday on a Sunday date
  queue_clock_write_ack(fx);
  queue_clock_read(fx, HUB_TIME);

  fx.controller.check_heater_clock("ABC123", ONE_TRY);

  EXPECT_EQ(clock_writes(fx), 1u);
}

// === The clock is set when off, and confirmed ===

TEST(WaterHeaterClock, AClockThatIsOffIsWrittenWithTheRealWeekdayReadBackAndLoggedAtInfo) {
  esphome::test_clock::ManualClock clock;
  HeaterControllerFixture fx;
  IoDevice *dev = make_setting_calypso(fx);
  test::LogCapture log(/*with_text=*/true);
  queue_clock_read(fx, later(HUB_TIME, -7200));
  queue_clock_write_ack(fx);
  queue_clock_read(fx, later(HUB_TIME, 1));  // the read-back, weekday FF again

  fx.controller.check_heater_clock("ABC123", ONE_TRY);

  const auto frames = clock_frames(fx);
  ASSERT_EQ(frames.size(), 3u);
  EXPECT_EQ(frames[0], (std::vector<uint8_t>{0x0C, 0x60, 0x00, 0x0F}));
  EXPECT_EQ(frames[1], (std::vector<uint8_t>{0x0C, 0x61, 0x00, 0x0F, 0x00, 0x0A, 0x09, 0x1D, 0x06, 0x0B, 0xEA, 0x07}))
      << "the hub's time at the whole minute with Sunday as 6, never the FF the heater answers";
  EXPECT_EQ(frames[2], (std::vector<uint8_t>{0x0C, 0x60, 0x00, 0x0F}));
  EXPECT_EQ(lines_saying(log, 'I', "clock set from 2026-11-29 07:10:01 to 2026-11-29 09:10:02"), 1u);
  EXPECT_EQ(log.count('W'), 0u);
  EXPECT_FALSE(dev->clock_difference_s.has_value()) << "no sensor, no difference kept";
}

TEST(WaterHeaterClock, ASetClockIsReadAgainAfterTheHourNotBefore) {
  esphome::test_clock::ManualClock clock;
  HeaterControllerFixture fx;
  make_setting_calypso(fx);
  queue_clock_read(fx, later(HUB_TIME, -600));
  queue_clock_write_ack(fx);
  queue_clock_read(fx, HUB_TIME);
  fx.controller.check_heater_clock("ABC123", ONE_TRY);
  ASSERT_EQ(clock_frames(fx).size(), 3u);

  esphome::test_clock::advance_ms(HOUR_MS - 1000);
  fx.controller.check_heater_clock("ABC123", ONE_TRY);
  EXPECT_EQ(clock_frames(fx).size(), 3u) << "inside the hour";

  esphome::test_clock::advance_ms(2000);
  fx.wall_clock_now = later(HUB_TIME, 3600);
  queue_clock_read(fx, later(HUB_TIME, 3600));
  fx.controller.check_heater_clock("ABC123", ONE_TRY);
  EXPECT_EQ(clock_frames(fx).size(), 4u) << "the hour is over: the clock is read again, in step, not written";
  EXPECT_EQ(clock_writes(fx), 1u);
}

TEST(WaterHeaterClock, WhenBothKeysAreSetTheDifferenceAfterAWriteComesFromTheReadBack) {
  esphome::test_clock::ManualClock clock;
  HeaterControllerFixture fx;
  IoDevice *dev = make_setting_calypso(fx);
  fx.controller.enable_clock_difference("ABC123");
  queue_clock_read(fx, later(HUB_TIME, -7200));
  queue_clock_write_ack(fx);
  queue_clock_read(fx, later(HUB_TIME, 3));

  fx.controller.check_heater_clock("ABC123", ONE_TRY);

  EXPECT_EQ(clock_writes(fx), 1u);
  EXPECT_EQ(dev->clock_difference_s, std::optional<int64_t>(3)) << "the heater reads 09:10:04 against the hub's :01";
}

TEST(WaterHeaterClock, AClockThatWasNeverSetIsWrittenWhenTheEntrySetsIt) {
  esphome::test_clock::ManualClock clock;
  HeaterControllerFixture fx;
  make_setting_calypso(fx);
  queue_clock_read(fx, std::vector<uint8_t>(HEATER_CLOCK_VALUE_SIZE, 0x00));
  queue_clock_write_ack(fx);
  queue_clock_read(fx, HUB_TIME);

  fx.controller.check_heater_clock("ABC123", ONE_TRY);

  EXPECT_EQ(clock_writes(fx), 1u);
}

TEST(WaterHeaterClock, AClockSetLateInTheMinuteGetsTheNextWholeMinuteAndTheWriteHolds) {
  // Issue #308: a Calypso Split V2 takes the minute of a write and starts it at second 0.
  esphome::test_clock::ManualClock clock;
  HeaterControllerFixture fx;
  IoDevice *dev = make_setting_calypso(fx);
  fx.controller.enable_clock_difference("ABC123");
  test::LogCapture log(/*with_text=*/true);
  fx.wall_clock_now = later(HUB_TIME, 32);  // 09:10:33
  queue_clock_read(fx, later(HUB_TIME, -600));
  queue_clock_write_ack(fx);
  queue_clock_read(fx, later(HUB_TIME, 59));  // 09:11:00

  fx.controller.check_heater_clock("ABC123", ONE_TRY);

  ASSERT_EQ(clock_frames(fx).size(), 3u);
  EXPECT_EQ(clock_frames(fx)[1],
            (std::vector<uint8_t>{0x0C, 0x61, 0x00, 0x0F, 0x00, 0x0B, 0x09, 0x1D, 0x06, 0x0B, 0xEA, 0x07}));
  EXPECT_EQ(dev->clock_difference_s, std::optional<int64_t>(27)) << "half a minute at most";
  EXPECT_EQ(log.count('W'), 0u);

  // The next check finds it within the minute and leaves it alone.
  esphome::test_clock::advance_ms(HOUR_MS);
  fx.wall_clock_now = later(HUB_TIME, 3632);
  queue_clock_read(fx, later(HUB_TIME, 3659));
  fx.controller.check_heater_clock("ABC123", ONE_TRY);
  EXPECT_EQ(clock_writes(fx), 1u);
}

TEST(WaterHeaterClock, AWriteThatTookSecondsJustBeforeTheHalfMinuteHoldsAndIsNotRepeatedAnHourLater) {
  // The most a clock that was set may lag: 29 seconds of rounding and the ten seconds the exchange may take.
  esphome::test_clock::ManualClock clock;
  HeaterControllerFixture fx;
  make_setting_calypso(fx);
  test::LogCapture log(/*with_text=*/true);
  const HeaterClock hub_at_write = later(HUB_TIME, 28);  // 09:10:29
  fx.wall_clock_now = hub_at_write;
  queue_clock_read(fx, later(hub_at_write, -600));
  queue_clock_write_ack(fx);
  queue_clock_read(fx, later(hub_at_write, -39));
  fx.controller.check_heater_clock("ABC123", ONE_TRY);
  ASSERT_EQ(clock_writes(fx), 1u);
  EXPECT_EQ(clock_frames(fx)[1][PRIVATE_REGISTER_HEADER_SIZE + 1], 10) << "this minute, not the next";
  EXPECT_EQ(log.count('W'), 0u);

  esphome::test_clock::advance_ms(HOUR_MS);
  fx.wall_clock_now = later(hub_at_write, 3600);
  queue_clock_read(fx, later(hub_at_write, 3600 - 39));
  fx.controller.check_heater_clock("ABC123", ONE_TRY);
  EXPECT_EQ(clock_writes(fx), 1u) << "in step: not written again";
}

TEST(WaterHeaterClock, AClockSetJustBeforeMidnightGetsTheNextDayAndItsWeekday) {
  esphome::test_clock::ManualClock clock;
  HeaterControllerFixture fx;
  make_setting_calypso(fx);
  test::LogCapture log(/*with_text=*/true);
  fx.wall_clock_now = HeaterClock{.year = 2026, .month = 11, .day = 29, .hour = 23, .minute = 59, .second = 45};
  queue_clock_read(fx, HUB_TIME);
  queue_clock_write_ack(fx);
  queue_clock_read(fx, HeaterClock{.year = 2026, .month = 11, .day = 30});

  fx.controller.check_heater_clock("ABC123", ONE_TRY);

  ASSERT_EQ(clock_frames(fx).size(), 3u);
  EXPECT_EQ(clock_frames(fx)[1],
            (std::vector<uint8_t>{0x0C, 0x61, 0x00, 0x0F, 0x00, 0x00, 0x00, 0x1E, 0x00, 0x0B, 0xEA, 0x07}))
      << "Monday the 30th at 00:00:00";
  EXPECT_EQ(log.count('W'), 0u);
}

TEST(WaterHeaterClock, AReadBackFurtherOffThanTheRoundingMovedTheClockDidNotHold) {
  esphome::test_clock::ManualClock clock;
  HeaterControllerFixture fx;
  make_setting_calypso(fx);
  test::LogCapture log(/*with_text=*/true);
  queue_clock_read(fx, later(HUB_TIME, -600));
  queue_clock_write_ack(fx);
  queue_clock_read(fx, later(HUB_TIME, -12));  // the write moved the clock by one second: 11 is the limit

  fx.controller.check_heater_clock("ABC123", ONE_TRY);

  EXPECT_EQ(lines_saying(log, 'W', "setting its clock did not hold"), 1u);
}

// === The two stops end the writes only ===

TEST(WaterHeaterClock, AWriteThatIsNotAcknowledgedWarnsOnceAndNothingIsWrittenOrReadAgainThisBoot) {
  esphome::test_clock::ManualClock clock;
  HeaterControllerFixture fx;
  make_setting_calypso(fx);
  test::LogCapture log(/*with_text=*/true);
  queue_clock_read(fx, later(HUB_TIME, -600));  // no acknowledgement queued

  fx.controller.check_heater_clock("ABC123", ONE_TRY);

  EXPECT_EQ(lines_saying(log, 'W', "setting its clock did not hold"), 1u);
  const size_t sent = fx.radio.get_sent_data().size();
  esphome::test_clock::advance_ms(HOUR_MS * 3);
  fx.controller.check_heater_clock("ABC123", ONE_TRY);
  EXPECT_EQ(fx.radio.get_sent_data().size(), sent) << "a heater that asked only to set is not read on";
}

TEST(WaterHeaterClock, AReadBackThatIsStillOffStopsTheWritesButTheDifferenceIsStillRead) {
  esphome::test_clock::ManualClock clock;
  HeaterControllerFixture fx;
  IoDevice *dev = make_setting_calypso(fx);
  fx.controller.enable_clock_difference("ABC123");
  test::LogCapture log(/*with_text=*/true);
  queue_clock_read(fx, later(HUB_TIME, -600));
  queue_clock_write_ack(fx);
  queue_clock_read(fx, later(HUB_TIME, -590));  // the write did not hold

  fx.controller.check_heater_clock("ABC123", ONE_TRY);

  EXPECT_EQ(lines_saying(log, 'W', "setting its clock did not hold"), 1u);
  EXPECT_EQ(clock_writes(fx), 1u);
  EXPECT_EQ(dev->clock_difference_s, std::optional<int64_t>(-590)) << "what the read-back showed";

  esphome::test_clock::advance_ms(HOUR_MS);
  fx.wall_clock_now = later(HUB_TIME, 3600);
  queue_clock_read(fx, later(HUB_TIME, 3600 - 580));
  fx.controller.check_heater_clock("ABC123", ONE_TRY);

  EXPECT_EQ(clock_writes(fx), 1u) << "no second write";
  EXPECT_EQ(clock_frames(fx).size(), 4u) << "but the clock is read again an hour later";
  EXPECT_EQ(dev->clock_difference_s, std::optional<int64_t>(-580));
  EXPECT_EQ(lines_saying(log, 'W', "setting its clock did not hold"), 1u) << "the warning is not repeated";
}

TEST(WaterHeaterClock, ThreeSetsInARowEndTheWritesWithOneWarningAndTheDifferenceIsStillRead) {
  esphome::test_clock::ManualClock clock;
  HeaterControllerFixture fx;
  IoDevice *dev = make_setting_calypso(fx);
  fx.controller.enable_clock_difference("ABC123");
  test::LogCapture log(/*with_text=*/true);
  for (int hour = 0; hour < 3; hour++)
    run_check_that_sets(fx, later(HUB_TIME, hour * 3600));
  ASSERT_EQ(clock_writes(fx), 3u);

  // The fourth check finds it off again: one warning, no write; the difference is shown.
  fx.wall_clock_now = later(HUB_TIME, 3 * 3600);
  queue_clock_read(fx, later(HUB_TIME, 3 * 3600 - 600));
  fx.controller.check_heater_clock("ABC123", ONE_TRY);
  EXPECT_EQ(clock_writes(fx), 3u);
  EXPECT_EQ(lines_saying(log, 'W', "does not stay set"), 1u);
  EXPECT_EQ(dev->clock_difference_s, std::optional<int64_t>(-600));

  // An hour later the heater is read again and is still not written.
  esphome::test_clock::advance_ms(HOUR_MS);
  fx.wall_clock_now = later(HUB_TIME, 4 * 3600);
  queue_clock_read(fx, later(HUB_TIME, 4 * 3600 - 300));
  fx.controller.check_heater_clock("ABC123", ONE_TRY);
  EXPECT_EQ(clock_writes(fx), 3u);
  EXPECT_EQ(dev->clock_difference_s, std::optional<int64_t>(-300));
  EXPECT_EQ(lines_saying(log, 'W', "does not stay set"), 1u);
}

// === A heater without the register ===

TEST(WaterHeaterClock, ADifferenceIsClearedWhenTheHeaterLaterAnswersTheRegisterEmpty) {
  esphome::test_clock::ManualClock clock;
  HeaterControllerFixture fx;
  IoDevice *dev = make_showing_calypso(fx);
  queue_clock_read(fx, later(HUB_TIME, -600));
  fx.controller.check_heater_clock("ABC123", ONE_TRY);
  ASSERT_TRUE(dev->clock_difference_s.has_value());

  esphome::test_clock::advance_ms(HOUR_MS);
  queue_clock_read(fx, std::vector<uint8_t>{});
  fx.controller.check_heater_clock("ABC123", ONE_TRY);

  EXPECT_FALSE(dev->clock_difference_s.has_value()) << "the clock is not read again, so the value would stay for good";
}

TEST(WaterHeaterClock, AnExplorerV4ThatAnswersTheRegisterEmptyIsLoggedOnceAndLeftAlone) {
  esphome::test_clock::ManualClock clock;
  HeaterControllerFixture fx;
  make_explorer_v4(fx);
  fx.controller.enable_clock_sync("ABC123");
  fx.controller.enable_clock_difference("ABC123");
  fx.wall_clock_now = HUB_TIME;
  test::LogCapture log(/*with_text=*/true);
  queue_clock_read(fx, std::vector<uint8_t>{});

  fx.controller.check_heater_clock("ABC123", ONE_TRY);

  EXPECT_EQ(lines_saying(log, 'I', "has no clock"), 1u);
  EXPECT_EQ(lines_saying(log, 'I', "0x000F"), 1u) << "the line names the water heater's register";
  const size_t sent = fx.radio.get_sent_data().size();
  esphome::test_clock::advance_ms(HOUR_MS * 3);
  fx.controller.check_heater_clock("ABC123", ONE_TRY);
  EXPECT_EQ(fx.radio.get_sent_data().size(), sent) << "not asked again until the next boot";
  EXPECT_EQ(clock_writes(fx), 0u);
}
