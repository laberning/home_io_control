/// @file hub_rain_poll_test.cpp
/// @brief Tests for the opt-in rain reading: scheduling in loop(), the limitation read, and how
///        its outcome reaches the device record.
///
/// The wet reply with originator and time 00 is the one a real window sent under rain; the one with
/// originator 02 and a running timer is constructed.

#include "decisions_status.h"
#include "hub_core.h"
#include "proto_commands.h"

#include "corpus_test_helpers.h"
#include "log_capture.h"
#include "test_helpers.h"
#include "stubs/radio_test_common.h"
#include "hub_rig.h"

#include <cstring>

using namespace esphome::home_io_control;

namespace {

constexpr const char *DEVICE_ID = "ABC123";
constexpr uint8_t DEVICE_NODE_ID[3] = {0xAB, 0xC1, 0x23};
constexpr uint32_t POLL_INTERVAL_MS = 15 * 60 * 1000;

/// The rain reading's value for "no usable reading", and for the two states it can hold.
constexpr std::optional<float> NO_VALUE = std::nullopt;
constexpr std::optional<float> DRY = 0.0F;
constexpr std::optional<float> RAIN = 1.0F;

/// A remote's rain override reads 50 % on the minimum limit (corpus
/// `velux_klr200_probe_limitation_entry_remote_override_sx1262`).
constexpr uint16_t PARTIAL_LIMIT_RAW = 0x6400;

/// The key under which the hub schedules the rain reading of a device.
std::string rain_key(const std::string &device_id = DEVICE_ID) {
  return DeviceReadingPoller::reading_key(device_id, DeviceReading::RAIN);
}

/// One hub with a roller shutter "ABC123" opted into the rain poll, and a mock radio that has
/// nothing queued yet.
class RainPollHub : public ::testing::Test {
 protected:
  void SetUp() override {
    comp.node_id_[0] = 0xC0;
    comp.node_id_[1] = 0xFF;
    comp.node_id_[2] = 0xEE;
    static const uint8_t key[] = {0xD1, 0x74, 0x34, 0x93, 0xFA, 0x94, 0x38, 0x45,
                                  0xAC, 0x43, 0x50, 0xEE, 0xFF, 0x34, 0x29, 0x34};
    std::memcpy(comp.system_key_, key, AES_KEY_SIZE);
    comp.initialized_ = true;
    comp.radio_ = &radio;
    add_cover(DEVICE_ID, /*low_power=*/false);
    comp.set_device_reading_poll_interval(DEVICE_ID, DeviceReading::RAIN, POLL_INTERVAL_MS);
    comp.register_device_callback([this](const std::string &, const IoDevice &) { notifications++; });
  }

  void add_cover(const std::string &id, bool low_power) {
    DeviceConfig cfg;
    cfg.type = DeviceType::ROLLER_SHUTTER;
    cfg.low_power = low_power;
    comp.add_device(id, cfg);
    ASSERT_NE(comp.get_device(id), nullptr);
  }

  IoDevice &device() { return *comp.get_device(DEVICE_ID); }

  /// Queue a minimum-limitation reply from the device.
  void queue_limitation_reply(uint16_t value_raw, uint8_t originator = 0, uint8_t time_raw = 0) {
    radio.queue_rx(test::make_rx_packet(
        test::make_limitation_reply(comp.node_id_, DEVICE_NODE_ID, value_raw, originator, time_raw)));
  }

  /// Queue the window's 7-byte answer to the entry read.
  void queue_entry_reply(uint16_t value_raw, uint8_t originator = 0, uint8_t time_raw = 0) {
    radio.queue_rx(test::make_rx_packet(
        test::make_limitation_entry_reply(comp.node_id_, DEVICE_NODE_ID, value_raw, originator, time_raw)));
  }

  /// One poll that finds a partial limit and draws the entry answer with @p originator.
  void poll_partial_limit_with_entry(uint8_t originator) {
    queue_limitation_reply(PARTIAL_LIMIT_RAW);
    queue_entry_reply(PARTIAL_LIMIT_RAW, originator, 0x19);
    ASSERT_TRUE(comp.readings_.read(DEVICE_ID, DeviceReading::RAIN));
  }

  /// Poll once with a reply queued, expecting the exchange to complete.
  void poll_with_reply(uint16_t value_raw, uint8_t originator = 0, uint8_t time_raw = 0) {
    queue_limitation_reply(value_raw, originator, time_raw);
    ASSERT_TRUE(comp.readings_.read(DEVICE_ID, DeviceReading::RAIN));
  }

  /// Leave the record as the hub's own rain override in rain does (ActuatorController::open_with_rain_override_()).
  void start_own_rain_override() {
    device().own_rain_override_started_ms = esphome::millis();
    device().own_rain_override_in_rain = true;
    device().minimum_limit_raw = decisions::OWN_RAIN_OVERRIDE_MINIMUM_LIMIT_RAW;
  }

  /// One scheduled poll the device leaves unanswered, then its retry, unanswered too: one counted
  /// miss. Both are popped from the schedule the way loop() would.
  void miss_poll_and_retry() {
    pop_due();
    EXPECT_FALSE(comp.readings_.read(DEVICE_ID, DeviceReading::RAIN));
    ASSERT_TRUE(comp.device_reading_poll_policy_.retry_armed(rain_key()));
    pop_due();
    EXPECT_FALSE(comp.readings_.read(DEVICE_ID, DeviceReading::RAIN));
  }

  /// Take the device's next poll off the schedule, as loop() does before it queues the poll.
  void pop_due() {
    ASSERT_TRUE(
        comp.device_reading_poll_policy_.pop_due_device(comp.device_reading_poll_policy_.get_next_poll(rain_key()), 0)
            .has_value());
  }

  test::TestableHub comp;
  MockRadio radio;
  int notifications{0};
};

}  // namespace

// ============================================================================
// Reading the limitation
// ============================================================================

struct ReplyCase {
  const char *name;
  uint16_t value_raw;
  uint8_t originator;
  uint8_t time_raw;
  std::optional<float> expected;
};

class RainPollReply : public RainPollHub, public ::testing::WithParamInterface<ReplyCase> {};

TEST_P(RainPollReply, SetsTheRainStateFromTheMinimumLimit) {
  const ReplyCase &c = GetParam();
  poll_with_reply(c.value_raw, c.originator, c.time_raw);
  EXPECT_EQ(reading_value(device(), DeviceReading::RAIN), c.expected);
}

INSTANTIATE_TEST_SUITE_P(HubRainPoll, RainPollReply,
                         ::testing::Values(ReplyCase{"dry_reply_heard_from_a_window", 0x0000, 0x00, 0x00, DRY},
                                           ReplyCase{"one_raw_unit_below_the_threshold", 0xB1FF, 0x00, 0x00, DRY},
                                           ReplyCase{"boundary_89_percent", 0xB200, 0x00, 0x00, RAIN},
                                           ReplyCase{"wet_reply_heard_from_a_window", 0xBA00, 0x00, 0x00, RAIN},
                                           // Constructed: originator and timer set, which no real reply has shown.
                                           ReplyCase{"synthetic_wet_reply", 0xBA00, 0x02, 0x1D, RAIN},
                                           ReplyCase{"fully_limited", 0xC800, 0x02, 0x1D, RAIN},
                                           ReplyCase{"high_value_is_rain_whoever_set_it", 0xBA00, 0x00, 0x00, RAIN}),
                         [](const ::testing::TestParamInfo<ReplyCase> &info) { return std::string(info.param.name); });

TEST_F(RainPollHub, TheCapturedWindowRepliesReadDryThenRain) {
  // A VELUX window with a wired rain sensor: frame 0 answers the minimum read dry, frame 2 under rain.
  constexpr const char *CAPTURE = "velux_window_probe_limitation_rain_sx1262";
  radio.queue_rx(
      test::make_rx_packet(corpus_test::readdressed_capture_frame(CAPTURE, 0, DEVICE_NODE_ID, comp.node_id_)));
  ASSERT_TRUE(comp.readings_.read(DEVICE_ID, DeviceReading::RAIN));
  EXPECT_EQ(reading_value(device(), DeviceReading::RAIN), DRY);

  radio.queue_rx(
      test::make_rx_packet(corpus_test::readdressed_capture_frame(CAPTURE, 2, DEVICE_NODE_ID, comp.node_id_)));
  ASSERT_TRUE(comp.readings_.read(DEVICE_ID, DeviceReading::RAIN));
  EXPECT_EQ(reading_value(device(), DeviceReading::RAIN), RAIN);
}

TEST_F(RainPollHub, AnAnsweredPollStampsLinkHealthAndNotifiesSubscribers) {
  ASSERT_EQ(device().last_seen_ms, 0u);

  poll_with_reply(0x0000);

  EXPECT_NE(device().last_seen_ms, 0u);
  EXPECT_GE(notifications, 1);
}

TEST_F(RainPollHub, SendsExactlyTheMinimumLimitationRequest) {
  poll_with_reply(0x0000);

  ASSERT_EQ(radio.get_sent_data().size(), 1u) << "one start frame, no challenge, no maximum-limit read";
  const auto &tx = radio.get_sent_data().front();
  ASSERT_GE(tx.size(), 12u);
  EXPECT_EQ(tx[8], CMD_LIMITATION_STATUS_REQ);
  EXPECT_EQ(tx[9], 0x80) << "minimum limit selector";
  EXPECT_EQ(tx[10], 0x00);
  EXPECT_EQ(tx[11], 0x00);
  EXPECT_EQ(tx[1] & CTRL1_LOW_POWER, 0) << "an always-alive device is not woken with the low-power flag";
}

TEST_F(RainPollHub, ADryAndAFullyLimitedPollSendTheSingleRequestTheyAlwaysSent) {
  for (const uint16_t value_raw : {uint16_t{0x0000}, uint16_t{0xB200}, uint16_t{0xC800}}) {
    const size_t before = radio.get_sent_data().size();
    poll_with_reply(value_raw);
    ASSERT_EQ(radio.get_sent_data().size(), before + 1) << "value 0x" << std::hex << value_raw;
    EXPECT_EQ(radio.get_sent_data().back()[9], 0x80);
  }
}

TEST_F(RainPollHub, APartialLimitSendsOneMoreReadForTheWindowsEntry) {
  poll_partial_limit_with_entry(ORIGINATOR_USER_REMOTE);

  ASSERT_EQ(radio.get_sent_data().size(), 2u);
  const auto &minimum = radio.get_sent_data()[0];
  const auto &entry = radio.get_sent_data()[1];
  EXPECT_EQ(minimum[8], CMD_LIMITATION_STATUS_REQ);
  EXPECT_EQ(minimum[9], 0x80);
  ASSERT_GE(entry.size(), 12u);
  EXPECT_EQ(entry[8], CMD_LIMITATION_STATUS_REQ);
  EXPECT_EQ(entry[9], LIMITATION_ENTRY_SELECTOR_HEARD_00);
  EXPECT_EQ(entry[10], 0x00);
  EXPECT_EQ(entry[11], 0x00);
}

TEST_F(RainPollHub, ARemotesOverrideKeepsRainShownAndKeepsDryShown) {
  poll_with_reply(0xBA00);
  ASSERT_EQ(reading_value(device(), DeviceReading::RAIN), RAIN);
  poll_partial_limit_with_entry(ORIGINATOR_USER_REMOTE);
  EXPECT_EQ(reading_value(device(), DeviceReading::RAIN), RAIN) << "it rained before the remote's override";

  poll_with_reply(0x0000);
  ASSERT_EQ(reading_value(device(), DeviceReading::RAIN), DRY);
  poll_partial_limit_with_entry(ORIGINATOR_USER_REMOTE);
  EXPECT_EQ(reading_value(device(), DeviceReading::RAIN), DRY);
}

TEST_F(RainPollHub, APartialLimitWhoseEntryNamesTheRainSensorIsRain) {
  poll_with_reply(0x0000);
  poll_partial_limit_with_entry(ORIGINATOR_RAIN_SENSOR);
  EXPECT_EQ(reading_value(device(), DeviceReading::RAIN), RAIN);
}

TEST_F(RainPollHub, AWindowThatLeavesTheEntryReadUnansweredIsJudgedByTheValue) {
  poll_with_reply(0xBA00);
  queue_limitation_reply(PARTIAL_LIMIT_RAW);  // no entry answer queued

  ASSERT_TRUE(comp.readings_.read(DEVICE_ID, DeviceReading::RAIN)) << "the minimum answer is a reading";

  EXPECT_EQ(reading_value(device(), DeviceReading::RAIN), DRY);
  EXPECT_EQ(comp.device_reading_poll_policy_.get_failures(rain_key()), 0u);
}

TEST_F(RainPollHub, AnAnswerOfAnotherShapeToTheEntryReadIsJudgedByTheValue) {
  poll_with_reply(0xBA00);
  queue_limitation_reply(PARTIAL_LIMIT_RAW);
  queue_limitation_reply(0xC800, ORIGINATOR_USER_REMOTE);  // a 5-byte answer to the entry read

  ASSERT_TRUE(comp.readings_.read(DEVICE_ID, DeviceReading::RAIN));

  EXPECT_EQ(reading_value(device(), DeviceReading::RAIN), DRY);
}

TEST_F(RainPollHub, TheHubsOwnRainOverrideKeepsRainShownInOneRequestWhileItRuns) {
  poll_with_reply(0xBA00);
  const size_t before = radio.get_sent_data().size();
  device().own_rain_override_started_ms = esphome::millis();
  device().own_rain_override_in_rain = true;

  poll_with_reply(0x0000);  // the window reads like dry weather after the hub's override

  EXPECT_EQ(reading_value(device(), DeviceReading::RAIN), RAIN);
  EXPECT_EQ(radio.get_sent_data().size(), before + 1);
}

TEST_F(RainPollHub, AnOwnRainOverrideStartedInDryWeatherLeavesTheSensorDryAndIsStillRemembered) {
  poll_with_reply(0x0000);
  device().own_rain_override_started_ms = esphome::millis();

  poll_with_reply(0x0000);

  EXPECT_EQ(reading_value(device(), DeviceReading::RAIN), DRY);
  EXPECT_TRUE(device().own_rain_override_started_ms.has_value()) << "the next open in rain still needs it";
}

TEST_F(RainPollHub, TheHubsOwnRainOverrideIsOverAfterItsTime) {
  poll_with_reply(0xBA00);
  device().own_rain_override_started_ms = esphome::millis() - decisions::OWN_RAIN_OVERRIDE_HOLD_MS;
  device().own_rain_override_in_rain = true;

  poll_with_reply(0x0000);

  EXPECT_EQ(reading_value(device(), DeviceReading::RAIN), DRY);
  EXPECT_FALSE(device().own_rain_override_started_ms.has_value())
      << "an override that is over is forgotten, so a wrapped millis() cannot bring it back";
}

TEST_F(RainPollHub, APartialLimitDuringTheHubsOwnRainOverrideAsksNothingMore) {
  poll_with_reply(0xBA00);
  const size_t before = radio.get_sent_data().size();
  device().own_rain_override_started_ms = esphome::millis();
  device().own_rain_override_in_rain = true;

  poll_with_reply(PARTIAL_LIMIT_RAW);

  EXPECT_EQ(radio.get_sent_data().size(), before + 1) << "the hub's own override decides alone";
  EXPECT_EQ(reading_value(device(), DeviceReading::RAIN), RAIN);
  EXPECT_TRUE(device().own_rain_override_started_ms.has_value());
}

TEST_F(RainPollHub, LowPowerDeviceGetsTheLowPowerFlag) {
  add_cover("ABC124", /*low_power=*/true);
  comp.set_device_reading_poll_interval("ABC124", DeviceReading::RAIN, POLL_INTERVAL_MS);

  comp.readings_.read("ABC124", DeviceReading::RAIN);

  ASSERT_FALSE(radio.get_sent_data().empty());
  EXPECT_NE(radio.get_sent_data().front()[1] & CTRL1_LOW_POWER, 0);
}

TEST_F(RainPollHub, ARainPollNeverMovesPositionTargetOrMotionState) {
  device().position = 40.0f;
  device().target = 40.0f;
  device().is_stopped = true;

  poll_with_reply(0xBA00, 0x02, 0x1D);

  EXPECT_EQ(device().position, 40.0f);
  EXPECT_EQ(device().target, 40.0f);
  EXPECT_TRUE(device().is_stopped);
}

TEST_F(RainPollHub, ThePollIsIndependentOfTheDerivedRainFlag) {
  poll_with_reply(0xBA00, 0x02, 0x1D);
  EXPECT_FALSE(device().limited_by_rain) << "a rain reading does not set the status-derived flag";

  device().limited_by_rain = true;
  poll_with_reply(0x0000);
  EXPECT_TRUE(device().limited_by_rain) << "a dry reading does not clear it";
}

TEST_F(RainPollHub, UnknownDeviceAndUninitializedHubReadNothing) {
  EXPECT_FALSE(comp.readings_.read("000000", DeviceReading::RAIN));
  comp.initialized_ = false;
  EXPECT_FALSE(comp.readings_.read(DEVICE_ID, DeviceReading::RAIN));
  EXPECT_TRUE(radio.get_sent_data().empty());
}

// ============================================================================
// Misses
// ============================================================================

TEST_F(RainPollHub, AnUnansweredPollIsAskedAgainAfterAMinuteBeforeItCounts) {
  poll_with_reply(0xBA00, 0x02, 0x1D);

  pop_due();
  const uint32_t before = esphome::millis();
  EXPECT_FALSE(comp.readings_.read(DEVICE_ID, DeviceReading::RAIN)) << "nothing queued: the device stays silent";

  EXPECT_EQ(reading_value(device(), DeviceReading::RAIN), RAIN);
  EXPECT_EQ(comp.device_reading_poll_policy_.get_failures(rain_key()), 0u);
  EXPECT_TRUE(comp.device_reading_poll_policy_.retry_armed(rain_key()));
  const uint32_t retry_at = comp.device_reading_poll_policy_.get_next_poll(rain_key());
  EXPECT_GE(retry_at, before + PERIODIC_POLL_MISS_RETRY_MS);
  EXPECT_LE(retry_at, esphome::millis() + PERIODIC_POLL_MISS_RETRY_MS) << "a minute after the miss, not an interval";
}

TEST_F(RainPollHub, OneMissKeepsTheLastReading) {
  poll_with_reply(0xBA00, 0x02, 0x1D);
  ASSERT_EQ(reading_value(device(), DeviceReading::RAIN), RAIN);

  miss_poll_and_retry();

  EXPECT_EQ(reading_value(device(), DeviceReading::RAIN), RAIN);
  EXPECT_EQ(comp.device_reading_poll_policy_.get_failures(rain_key()), 1u);
}

TEST_F(RainPollHub, ThreeMissesInARowMakeTheReadingUnknown) {
  poll_with_reply(0xBA00, 0x02, 0x1D);

  for (int i = 0; i < PERIODIC_POLL_FAILURES_BEFORE_UNKNOWN - 1; ++i) {
    miss_poll_and_retry();
    EXPECT_EQ(reading_value(device(), DeviceReading::RAIN), RAIN) << "miss " << i + 1;
  }
  miss_poll_and_retry();

  EXPECT_EQ(reading_value(device(), DeviceReading::RAIN), NO_VALUE);
}

TEST_F(RainPollHub, AnAnswerAfterMissesSetsTheStateAndClearsTheCount) {
  EXPECT_FALSE(comp.readings_.read(DEVICE_ID, DeviceReading::RAIN));
  EXPECT_FALSE(comp.readings_.read(DEVICE_ID, DeviceReading::RAIN));

  poll_with_reply(0x0000);

  EXPECT_EQ(reading_value(device(), DeviceReading::RAIN), DRY);
  EXPECT_EQ(comp.device_reading_poll_policy_.get_failures(rain_key()), 0u);
}

TEST_F(RainPollHub, AMissLeavesTheStatusPollLadderAlone) {
  comp.set_device_status_poll_interval(DEVICE_ID, 2000);
  const uint32_t next_update = comp.poll_policy_.get_next_update(DEVICE_ID);

  EXPECT_FALSE(comp.readings_.read(DEVICE_ID, DeviceReading::RAIN));

  EXPECT_EQ(comp.poll_policy_.get_status_poll_failures(DEVICE_ID), 0u);
  EXPECT_EQ(comp.poll_policy_.get_auth_poll_failures(DEVICE_ID), 0u);
  EXPECT_EQ(comp.poll_policy_.get_next_update(DEVICE_ID), next_update);
}

TEST_F(RainPollHub, AMissCountsInTheExchangeFailureDiagnostics) {
  ASSERT_EQ(device().exchange_timeout_count, 0u);

  EXPECT_FALSE(comp.readings_.read(DEVICE_ID, DeviceReading::RAIN));

  EXPECT_EQ(device().exchange_timeout_count, 1u) << "a missed rain poll is an unanswered request like any other";
}

TEST_F(RainPollHub, AnErrorReplyOtherThanCommandUnknownIsAMissAndIsRecorded) {
  IoFrame error{};
  init_frame(error, true, false, true, false);
  set_dst(error, comp.node_id_);
  set_src(error, DEVICE_NODE_ID);
  const uint8_t payload[1] = {RESULT_PRIORITY_LOCKED};
  set_cmd(error, CMD_ERROR_RESP, payload, sizeof(payload));
  radio.queue_rx(test::make_rx_packet(error));

  EXPECT_FALSE(comp.readings_.read(DEVICE_ID, DeviceReading::RAIN));

  EXPECT_EQ(reading_value(device(), DeviceReading::RAIN), NO_VALUE);
  EXPECT_EQ(comp.device_reading_poll_policy_.get_failures(rain_key()), 1u);
  EXPECT_EQ(device().last_result_code, RESULT_PRIORITY_LOCKED);
  EXPECT_FALSE(comp.device_reading_poll_policy_.first_error_reply(rain_key())) << "the warning was spent on this reply";
}

TEST_F(RainPollHub, CommandUnknownStopsTheRainPollAndClearsTheReading) {
  poll_with_reply(0xBA00);  // rain
  ASSERT_EQ(reading_value(device(), DeviceReading::RAIN), RAIN);
  IoFrame error{};
  init_frame(error, true, false, true, false);
  set_dst(error, comp.node_id_);
  set_src(error, DEVICE_NODE_ID);
  const uint8_t payload[1] = {RESULT_COMMAND_UNKNOWN};
  set_cmd(error, CMD_ERROR_RESP, payload, sizeof(payload));
  radio.queue_rx(test::make_rx_packet(error));
  const test::LogCapture log(/*with_text=*/true);

  EXPECT_FALSE(comp.readings_.read(DEVICE_ID, DeviceReading::RAIN));

  EXPECT_EQ(reading_value(device(), DeviceReading::RAIN), NO_VALUE);
  EXPECT_EQ(comp.device_reading_poll_policy_.get_interval(rain_key()), 0u);
  size_t stop_lines = 0;
  for (const auto &line : log.lines()) {
    if (line.level == 'W' && line.text.find("not asking again until restart") != std::string::npos) {
      stop_lines++;
      EXPECT_NE(line.text.find("Remove rain_sensor_poll_interval"), std::string::npos);
    }
  }
  EXPECT_EQ(stop_lines, 1u);
}

TEST_F(RainPollHub, AnotherCommandAnswersAsAMissAndIsNeverAppliedAsStatus) {
  device().position = 40.0f;
  IoFrame status{};
  init_frame(status, true, false, true, false);
  set_dst(status, comp.node_id_);
  set_src(status, DEVICE_NODE_ID);
  const uint8_t payload[8] = {test::STATUS_BYTE_AT_REST, 0x00, 0xC8, 0x00, 0xC8, 0x00, 0x00, 0x00};
  set_cmd(status, CMD_PRIVATE_RESP, payload, sizeof(payload));
  radio.queue_rx(test::make_rx_packet(status));

  EXPECT_FALSE(comp.readings_.read(DEVICE_ID, DeviceReading::RAIN));

  EXPECT_EQ(comp.device_reading_poll_policy_.get_failures(rain_key()), 1u);
  EXPECT_EQ(device().position, 40.0f) << "a limitation read's reply is never parsed as a status";
}

TEST_F(RainPollHub, AnotherCommandAnswerIsAQuietMissThatKeepsTheErrorWarning) {
  IoFrame status{};
  init_frame(status, true, false, true, false);
  set_dst(status, comp.node_id_);
  set_src(status, DEVICE_NODE_ID);
  const uint8_t payload[8] = {test::STATUS_BYTE_AT_REST, 0x00, 0xC8, 0x00, 0xC8, 0x00, 0x00, 0x00};
  set_cmd(status, CMD_PRIVATE_RESP, payload, sizeof(payload));
  radio.queue_rx(test::make_rx_packet(status));

  EXPECT_FALSE(comp.readings_.read(DEVICE_ID, DeviceReading::RAIN));

  EXPECT_TRUE(comp.device_reading_poll_policy_.first_error_reply(rain_key()))
      << "an answer of another shape is logged at debug only; the one warning stays for an error reply";
}

namespace {
/// @return How many logged lines report a limitation answer's non-zero result code.
size_t result_code_lines(const test::LogCapture &log) {
  size_t lines = 0;
  for (const auto &line : log.lines()) {
    if (line.format.find("limitation read answered with result code") != std::string::npos)
      lines++;
  }
  return lines;
}
}  // namespace

TEST_F(RainPollHub, ALimitationReplyWithANonZeroResultCodeIsAMissAndIsLogged) {
  radio.queue_rx(
      test::make_rx_packet(test::make_limitation_reply(comp.node_id_, DEVICE_NODE_ID, 0xBA00, 0x02, 0x1D, 0x2D)));
  const test::LogCapture log;

  EXPECT_FALSE(comp.readings_.read(DEVICE_ID, DeviceReading::RAIN));

  EXPECT_EQ(reading_value(device(), DeviceReading::RAIN), NO_VALUE);
  EXPECT_EQ(comp.device_reading_poll_policy_.get_failures(rain_key()), 1u);
  EXPECT_EQ(result_code_lines(log), 1u) << "the non-zero result code is logged with its name";
}

TEST_F(RainPollHub, AReplyWithResultCodeZeroAndAnotherStateReadsDry) {
  // The awning's answer 05 00 00 00 00: result code 0, state 5 (ADR 0125).
  radio.queue_rx(
      test::make_rx_packet(test::make_limitation_reply(comp.node_id_, DEVICE_NODE_ID, 0x0000, 0x00, 0x00, 0x05)));
  const test::LogCapture log;

  ASSERT_TRUE(comp.readings_.read(DEVICE_ID, DeviceReading::RAIN));

  EXPECT_EQ(reading_value(device(), DeviceReading::RAIN), DRY);
  EXPECT_EQ(result_code_lines(log), 0u);
}

// ============================================================================
// Moving device
// ============================================================================

TEST_F(RainPollHub, AMovingDeviceIsNotAskedAndTheNextPollMovesForward) {
  esphome::test_clock::ManualClock clock;
  esphome::test_random::set(UINT32_MAX);
  comp.set_device_reading_poll_interval(DEVICE_ID, DeviceReading::RAIN,
                                        POLL_INTERVAL_MS);  // first poll at the far end: 45 s away
  device().is_stopped = false;
  const uint32_t now = esphome::millis();

  EXPECT_FALSE(comp.readings_.read(DEVICE_ID, DeviceReading::RAIN));

  EXPECT_TRUE(radio.get_sent_data().empty()) << "nothing is transmitted to a moving device";
  EXPECT_EQ(comp.device_reading_poll_policy_.get_next_poll(rain_key()), now + PERIODIC_POLL_MOVING_RETRY_MS);
  EXPECT_EQ(comp.device_reading_poll_policy_.get_failures(rain_key()), 0u) << "waiting for a manoeuvre is not a miss";
}

// ============================================================================
// Scheduling in loop()
// ============================================================================

TEST_F(RainPollHub, LoopQueuesALimitationReadWhenThePollIsDue) {
  esphome::test_clock::ManualClock clock;
  comp.set_device_reading_poll_interval(DEVICE_ID, DeviceReading::RAIN, POLL_INTERVAL_MS);
  esphome::test_clock::advance_ms(PERIODIC_POLL_INITIAL_DELAY_MS + PERIODIC_POLL_INITIAL_SPREAD_MS);

  comp.loop();

  ASSERT_EQ(comp.op_queue_.size(), 1u);
  EXPECT_EQ(comp.op_queue_.front().type, PendingOperationType::REQUEST_DEVICE_READING);
  EXPECT_EQ(comp.op_queue_.front().device_id, DEVICE_ID);
  EXPECT_EQ(comp.op_queue_.front().reading, static_cast<uint8_t>(DeviceReading::RAIN));
}

TEST_F(RainPollHub, LoopQueuesNothingBeforeThePollIsDue) {
  esphome::test_clock::ManualClock clock;
  comp.set_device_reading_poll_interval(DEVICE_ID, DeviceReading::RAIN, POLL_INTERVAL_MS);
  esphome::test_clock::advance_ms(PERIODIC_POLL_INITIAL_DELAY_MS - 1);

  comp.loop();

  EXPECT_TRUE(comp.op_queue_.empty());
}

TEST_F(RainPollHub, ACoverWithoutAnIntervalIsNeverPolled) {
  esphome::test_clock::ManualClock clock;
  add_cover("ABC124", /*low_power=*/false);
  comp.set_device_reading_poll_interval(DEVICE_ID, DeviceReading::RAIN, 0);
  esphome::test_clock::advance_ms(3 * POLL_INTERVAL_MS);

  comp.loop();

  EXPECT_TRUE(comp.op_queue_.empty());
  EXPECT_TRUE(radio.get_sent_data().empty());
}

TEST_F(RainPollHub, EveryPollIntervalSetterIgnoresAnUnknownDevice) {
  const DeviceReading readings[] = {DeviceReading::RAIN, DeviceReading::SUN_LEVEL, DeviceReading::BATTERY_LEVEL};
  for (const DeviceReading reading : readings)
    comp.set_device_reading_poll_interval("NOPE00", reading, POLL_INTERVAL_MS);
  comp.set_device_status_refresh_interval("NOPE00", POLL_INTERVAL_MS);

  for (const DeviceReading reading : readings) {
    EXPECT_EQ(comp.device_reading_poll_policy_.get_interval(DeviceReadingPoller::reading_key("NOPE00", reading)), 0u);
  }
  EXPECT_EQ(comp.status_refresh_policy_.get_interval("NOPE00"), 0u);
}

TEST_F(RainPollHub, TwoCoversWithTheSameIntervalStartAndRepeatAtDifferentTimes) {
  esphome::test_clock::ManualClock clock;
  add_cover("ABC124", /*low_power=*/false);
  esphome::test_random::set(0);
  comp.set_device_reading_poll_interval(DEVICE_ID, DeviceReading::RAIN, POLL_INTERVAL_MS);
  esphome::test_random::set(UINT32_MAX);
  comp.set_device_reading_poll_interval("ABC124", DeviceReading::RAIN, POLL_INTERVAL_MS);
  EXPECT_NE(comp.device_reading_poll_policy_.get_next_poll(rain_key()),
            comp.device_reading_poll_policy_.get_next_poll(rain_key("ABC124")));

  esphome::test_clock::advance_ms(PERIODIC_POLL_INITIAL_DELAY_MS + PERIODIC_POLL_INITIAL_SPREAD_MS);
  esphome::test_random::set(0);
  comp.loop();
  esphome::test_random::set(UINT32_MAX);
  comp.loop();

  // loop() also dispatches a queued read, so the proof that both came due is that both re-armed.
  const uint32_t now = esphome::millis();
  EXPECT_GT(comp.device_reading_poll_policy_.get_next_poll(rain_key()), now);
  EXPECT_GT(comp.device_reading_poll_policy_.get_next_poll(rain_key("ABC124")), now);
  EXPECT_NE(comp.device_reading_poll_policy_.get_next_poll(rain_key()),
            comp.device_reading_poll_policy_.get_next_poll(rain_key("ABC124")));
}

TEST_F(RainPollHub, DispatchRunsTheLimitationRead) {
  comp.op_queue_.enqueue_request_device_reading(DEVICE_ID, static_cast<uint8_t>(DeviceReading::RAIN));
  queue_limitation_reply(0xBA00, 0x02, 0x1D);

  comp.process_pending_operation_();

  EXPECT_EQ(reading_value(device(), DeviceReading::RAIN), RAIN);
}

// ============================================================================
// A changed limitation reads the status
// ============================================================================

namespace {

constexpr uint16_t DRY_LIMIT_RAW = 0x0000;
constexpr uint16_t WET_LIMIT_RAW = 0xC800;  ///< 100 %, the rain lock of a VELUX INTEGRA window

/// A 0x04 status reply of the device: at rest or moving, target and current position raw.
IoFrame status_reply_of_device(const uint8_t own[3], bool stopped, uint16_t target_raw, uint16_t current_raw) {
  IoFrame frame{};
  init_frame(frame, true, false, false, false);
  set_dst(frame, own);
  set_src(frame, DEVICE_NODE_ID);
  const uint8_t payload[8] = {stopped ? test::STATUS_BYTE_AT_REST : test::STATUS_BYTE_MOVING,
                              0x00,
                              static_cast<uint8_t>(target_raw >> 8),
                              static_cast<uint8_t>(target_raw & 0xFF),
                              static_cast<uint8_t>(current_raw >> 8),
                              static_cast<uint8_t>(current_raw & 0xFF),
                              0x00,
                              0x00};
  EXPECT_TRUE(set_cmd(frame, CMD_PRIVATE_RESP, payload, sizeof(payload)));
  return frame;
}

}  // namespace

TEST_F(RainPollHub, TheFirstRainValueAfterBootQueuesNoStatusRead) {
  poll_with_reply(WET_LIMIT_RAW);
  EXPECT_EQ(reading_value(device(), DeviceReading::RAIN), RAIN);
  EXPECT_TRUE(comp.op_queue_.empty()) << "unknown -> known says nothing about a change of the window";
}

TEST_F(RainPollHub, RainTurningOnQueuesOneStatusRead) {
  poll_with_reply(DRY_LIMIT_RAW);
  ASSERT_TRUE(comp.op_queue_.empty());
  const test::LogCapture log(true);

  poll_with_reply(WET_LIMIT_RAW);

  ASSERT_EQ(comp.op_queue_.size(), 1u);
  EXPECT_EQ(comp.op_queue_.front().type, PendingOperationType::REQUEST_STATUS);
  EXPECT_EQ(comp.op_queue_.front().device_id, DEVICE_ID);
  size_t reasons = 0;
  for (const auto &line : log.lines())
    if (line.level == 'D' &&
        line.text.find("rain 0 -> 1 (minimum limit 100% (C8 00)): reading its status") != std::string::npos)
      reasons++;
  EXPECT_EQ(reasons, 1u);
}

TEST_F(RainPollHub, RainTurningOffQueuesOneStatusRead) {
  poll_with_reply(WET_LIMIT_RAW);
  poll_with_reply(DRY_LIMIT_RAW);

  ASSERT_EQ(comp.op_queue_.size(), 1u);
  EXPECT_EQ(comp.op_queue_.front().type, PendingOperationType::REQUEST_STATUS);
}

TEST_F(RainPollHub, TheEndOfTheHubsOwnOverrideInRainReadsTheStatusWhileTheSensorStaysOn) {
  // Issue #272: the window closes by itself when the override ends, and only its limit tells.
  poll_with_reply(WET_LIMIT_RAW);
  start_own_rain_override();

  poll_with_reply(DRY_LIMIT_RAW);  // the window reads like dry weather during the hub's override
  EXPECT_TRUE(comp.op_queue_.empty()) << "the hub follows its own move; the poll learns nothing new";

  poll_with_reply(WET_LIMIT_RAW);
  EXPECT_EQ(reading_value(device(), DeviceReading::RAIN), RAIN);
  ASSERT_EQ(comp.op_queue_.size(), 1u);
  EXPECT_EQ(comp.op_queue_.front().type, PendingOperationType::REQUEST_STATUS);
}

TEST_F(RainPollHub, AnOwnOverrideThatStartsAndEndsBetweenTwoPollsReadsTheStatus) {
  // At the recommended interval of 15 minutes no poll may fall into the override: both read the rain limit.
  poll_with_reply(WET_LIMIT_RAW);
  start_own_rain_override();

  poll_with_reply(WET_LIMIT_RAW);
  EXPECT_EQ(reading_value(device(), DeviceReading::RAIN), RAIN);
  ASSERT_EQ(comp.op_queue_.size(), 1u);
  EXPECT_EQ(comp.op_queue_.front().type, PendingOperationType::REQUEST_STATUS);
  ASSERT_TRUE(comp.op_queue_.pop().has_value());

  poll_with_reply(WET_LIMIT_RAW);
  EXPECT_TRUE(comp.op_queue_.empty()) << "one read for one end";
}

TEST_F(RainPollHub, AnAnswerWithoutAValueLeavesTheLastLimitToCompareWith) {
  poll_with_reply(DRY_LIMIT_RAW);
  radio.queue_rx(  // result code 13: the device gave no value
      test::make_rx_packet(
          test::make_limitation_reply(comp.node_id_, DEVICE_NODE_ID, WET_LIMIT_RAW, 0x00, 0x00, 0x2D)));
  EXPECT_FALSE(comp.readings_.read(DEVICE_ID, DeviceReading::RAIN));
  queue_limitation_reply(0xD200);  // not a percentage
  EXPECT_FALSE(comp.readings_.read(DEVICE_ID, DeviceReading::RAIN));
  EXPECT_TRUE(comp.op_queue_.empty());

  poll_with_reply(DRY_LIMIT_RAW);
  EXPECT_TRUE(comp.op_queue_.empty()) << "the limit never changed";
}

TEST_F(RainPollHub, TheStartAndTheEndOfARemotesOverrideReadTheStatusWhileTheSensorStaysOn) {
  poll_with_reply(WET_LIMIT_RAW);
  poll_partial_limit_with_entry(ORIGINATOR_USER_REMOTE);
  ASSERT_EQ(reading_value(device(), DeviceReading::RAIN), RAIN);
  ASSERT_EQ(comp.op_queue_.size(), 1u) << "the remote opened the window";
  ASSERT_TRUE(comp.op_queue_.pop().has_value());

  poll_with_reply(WET_LIMIT_RAW);
  EXPECT_EQ(reading_value(device(), DeviceReading::RAIN), RAIN);
  ASSERT_EQ(comp.op_queue_.size(), 1u) << "the window closed by itself";
  EXPECT_EQ(comp.op_queue_.front().type, PendingOperationType::REQUEST_STATUS);
}

TEST_F(RainPollHub, AnUnchangedRainReadingQueuesNoStatusRead) {
  poll_with_reply(WET_LIMIT_RAW);
  poll_with_reply(WET_LIMIT_RAW);
  EXPECT_TRUE(comp.op_queue_.empty());
}

TEST_F(RainPollHub, ADropToUnknownQueuesNoStatusRead) {
  poll_with_reply(WET_LIMIT_RAW);
  for (int miss = 0; miss < 3; miss++)
    miss_poll_and_retry();
  EXPECT_EQ(reading_value(device(), DeviceReading::RAIN), NO_VALUE);
  EXPECT_TRUE(comp.op_queue_.empty());
}

TEST_F(RainPollHub, TheFirstAnswerAfterAGapReadsTheStatusWhenTheLimitChanged) {
  poll_with_reply(DRY_LIMIT_RAW);
  for (int miss = 0; miss < 3; miss++)
    miss_poll_and_retry();
  ASSERT_EQ(reading_value(device(), DeviceReading::RAIN), NO_VALUE);
  ASSERT_TRUE(comp.op_queue_.empty());

  poll_with_reply(WET_LIMIT_RAW);

  ASSERT_EQ(comp.op_queue_.size(), 1u) << "rain closed the window while the hub heard nothing";
}

TEST_F(RainPollHub, AWindowThatRainClosesIsFollowedToItsStopAndShowsClosed) {
  esphome::test_clock::ManualClock clock;
  device().position = 50.0F;
  device().target = 50.0F;
  poll_with_reply(DRY_LIMIT_RAW);
  poll_with_reply(WET_LIMIT_RAW);  // the rain poll learns of the lock
  ASSERT_EQ(comp.op_queue_.size(), 1u);

  // The status read finds the window still closing (target 0 %, now 12.5 %); the follow-up finds it closed.
  radio.queue_rx(test::make_rx_packet(status_reply_of_device(comp.node_id_, false, 0x0000, 0x1900)));
  comp.process_pending_operation_();
  EXPECT_FALSE(device().is_stopped);
  EXPECT_NEAR(device().position, 12.5F, 0.5F);
  ASSERT_NE(comp.poll_policy_.get_next_update(DEVICE_ID), 0u) << "a moving answer opens the follow-up";

  radio.queue_rx(test::make_rx_packet(status_reply_of_device(comp.node_id_, true, 0x0000, 0x0000)));
  // Take the follow-up off the schedule and queue it, as loop() does when it comes due.
  const auto due = comp.poll_policy_.pop_due_device(comp.poll_policy_.get_next_update(DEVICE_ID) + 1);
  ASSERT_TRUE(due.has_value());
  comp.queue_request_device_status(*due);
  comp.process_pending_operation_();

  EXPECT_TRUE(device().is_stopped);
  EXPECT_NEAR(device().position, 0.0F, 0.5F);
}
