/// @file heater_controller_transfer_write_test.cpp
/// @brief HeaterController::write_value() for a row that writes an entry of the device's data object (ADR 0152): the
/// session's three requests go out through the hub's recorded exchange, a write gives way to foreign traffic, and
/// the accepted ones are read back (HeaterControllerFixture, MockRadio-scripted answers).

#include "heater_controller.h"
#include "proto_constants.h"
#include "device_readings.h"

#include "heater_controller_fixture.h"
#include "heater_controller_helpers.h"

#include <gtest/gtest.h>

#include <vector>

using namespace esphome::home_io_control;
using namespace heater_controller_test;

namespace {

/// An Atlantic boiler: a heat pump of subtype 2.
IoDevice *make_boiler(HeaterControllerFixture &fx) {
  IoDevice *dev = fx.add_device_of_kind(DeviceType::HEAT_PUMP, 2);
  EXPECT_NE(dev, nullptr);
  return dev;
}

/// The boiler's three answers to an accepted write of an entry of `length` bytes, as the owner captured them.
void queue_accepting_boiler(HeaterControllerFixture &fx, uint8_t length) {
  fx.queue_reply(CMD_TRANSFER_WRITE_OPEN_RESP, {0x7C, 0x00, 0x00, length});
  fx.queue_reply(CMD_UNKNOWN4A_RESP, {0x7C, 0x00, 0x01});
  fx.queue_reply(CMD_UNKNOWN4A_RESP, {0x7C, 0x00, 0x00});
}

}  // namespace

TEST(BoilerWrite, AnAcceptedHeatingModeIsSentAsTheCapturedThreeRequestsAndReadBack) {
  HeaterControllerFixture fx;
  make_boiler(fx);
  queue_accepting_boiler(fx, 1);
  EXPECT_EQ(fx.controller.write_value("ABC123", DeviceReading::BOILER_HEATING_MODE, 1.0F),
            HeaterWriteStepResult::ACCEPTED);
  ASSERT_EQ(fx.transfer_requests.size(), 3u);
  EXPECT_EQ(fx.transfer_requests[0],
            (std::vector<uint8_t>{CMD_TRANSFER_WRITE_OPEN, 0x01, 0x0C, 0x00, 0x10, 0x01, 0x00, 0x2F, 0x00, 0x01}));
  EXPECT_EQ(fx.transfer_requests[1], (std::vector<uint8_t>{CMD_UNKNOWN4A_REQ, 0x7C, 0x00, 0x01, 0x01}));
  EXPECT_EQ(fx.transfer_requests[2], (std::vector<uint8_t>{CMD_UNKNOWN4A_REQ, 0x7C, 0x00, 0x00}));
  // The mode itself, then the target, the period and heating on or off that now follow it.
  EXPECT_EQ(fx.data_object_reads,
            (std::vector<DeviceReading>{DeviceReading::BOILER_HEATING_MODE, DeviceReading::ATLANTIC_HEATING_TARGET,
                                        DeviceReading::BOILER_HEATING_PERIOD, DeviceReading::BOILER_HEATING}));
  EXPECT_EQ(fx.data_object_reads_twice, (std::vector<bool>{true, false, false, false}))
      << "the written entry answers one byte to its first read, the target in force answers its value";
}

TEST(BoilerWrite, AHotWaterTargetNamesTheTargetInForceForTheReadBack) {
  HeaterControllerFixture fx;
  make_boiler(fx);
  queue_accepting_boiler(fx, 1);
  EXPECT_EQ(fx.controller.write_value("ABC123", DeviceReading::BOILER_HOT_WATER_ECO_TARGET, 55.0F),
            HeaterWriteStepResult::ACCEPTED);
  ASSERT_EQ(fx.transfer_requests.size(), 3u);
  EXPECT_EQ(fx.transfer_requests[1], (std::vector<uint8_t>{CMD_UNKNOWN4A_REQ, 0x7C, 0x00, 0x01, 55}));
  EXPECT_EQ(fx.data_object_reads, (std::vector<DeviceReading>{DeviceReading::BOILER_HOT_WATER_ECO_TARGET,
                                                              DeviceReading::ATLANTIC_HOT_WATER_TARGET}));
}

TEST(BoilerWrite, ATargetOutsideItsRangeIsRefusedBeforeAnythingIsSent) {
  HeaterControllerFixture fx;
  make_boiler(fx);
  EXPECT_EQ(fx.controller.write_value("ABC123", DeviceReading::BOILER_COMFORT_TARGET, 35.5F),
            HeaterWriteStepResult::NOT_SENT);
  EXPECT_EQ(fx.controller.write_value("ABC123", DeviceReading::BOILER_HOT_WATER_COMFORT_TARGET, 29.0F),
            HeaterWriteStepResult::NOT_SENT);
  EXPECT_EQ(fx.controller.write_value("ABC123", DeviceReading::BOILER_HEATING_MODE, 4.0F),
            HeaterWriteStepResult::NOT_SENT)
      << "a mode the hub does not name is not written";
  EXPECT_TRUE(fx.transfer_requests.empty());
}

TEST(BoilerWrite, AnotherControllersTrafficOrAnOpenReadHoldsTheWriteBack) {
  HeaterControllerFixture fx;
  make_boiler(fx);
  fx.transfer_in_use = true;
  EXPECT_EQ(fx.controller.write_value("ABC123", DeviceReading::BOILER_HEATING_MODE, 2.0F),
            HeaterWriteStepResult::NOT_SENT);
  EXPECT_TRUE(fx.transfer_requests.empty());
  EXPECT_TRUE(fx.data_object_reads.empty());
}

TEST(BoilerWrite, ADeviceTheYamlDoesNotDeclareAsABoilerIsNotWritten) {
  HeaterControllerFixture fx;
  fx.add_device_of_kind(DeviceType::HEAT_PUMP, 1);  // an Atlantic heat pump has no boiler settings
  EXPECT_EQ(fx.controller.write_value("ABC123", DeviceReading::BOILER_HEATING_MODE, 2.0F),
            HeaterWriteStepResult::NOT_SENT);
  EXPECT_EQ(fx.controller.write_value("NOSUCH", DeviceReading::BOILER_HEATING_MODE, 2.0F),
            HeaterWriteStepResult::NOT_SENT);
  EXPECT_TRUE(fx.transfer_requests.empty());
}

TEST(BoilerWrite, ABoilerThatDeclinesTheOpenIsNotWrittenAndNothingIsReadBack) {
  HeaterControllerFixture fx;
  make_boiler(fx);
  fx.queue_reply(CMD_TRANSFER_WRITE_OPEN_RESP, {0x00, 0x04, 0x00, 0x00});
  EXPECT_EQ(fx.controller.write_value("ABC123", DeviceReading::BOILER_HEATING_MODE, 2.0F),
            HeaterWriteStepResult::NOT_ACKNOWLEDGED);
  EXPECT_EQ(fx.transfer_requests.size(), 1u) << "no block follows a declined open";
  EXPECT_TRUE(fx.data_object_reads.empty());
}

TEST(BoilerWrite, ASilentBoilerIsNotAcknowledged) {
  HeaterControllerFixture fx;
  make_boiler(fx);
  EXPECT_EQ(fx.controller.write_value("ABC123", DeviceReading::BOILER_ECO_TARGET, 17.5F),
            HeaterWriteStepResult::NOT_ACKNOWLEDGED);
  EXPECT_TRUE(fx.data_object_reads.empty());
}

TEST(BoilerWrite, AnOverrideStartsOnceTheLengthTheUserSetIsWritten) {
  // Issue #281: the boiler takes the length of an override when the override starts, and the length cannot be read,
  // so the hub writes the one it keeps right before the start.
  HeaterControllerFixture fx;
  make_boiler(fx);
  fx.controller.set_run_length("ABC123", DeviceReading::BOILER_OVERRIDE_DURATION, 24.0F);
  queue_accepting_boiler(fx, 2);
  queue_accepting_boiler(fx, 2);
  EXPECT_EQ(fx.controller.write_value("ABC123", DeviceReading::BOILER_OVERRIDE, 1.0F), HeaterWriteStepResult::ACCEPTED);
  ASSERT_EQ(fx.transfer_requests.size(), 6u);
  EXPECT_EQ(fx.transfer_requests[0],
            (std::vector<uint8_t>{CMD_TRANSFER_WRITE_OPEN, 0x01, 0x0C, 0x00, 0x10, 0x01, 0x01, 0x1B, 0x00, 0x02}));
  EXPECT_EQ(fx.transfer_requests[1], (std::vector<uint8_t>{CMD_UNKNOWN4A_REQ, 0x7C, 0x00, 0x01, 0x00, 0x18}));
  EXPECT_EQ(fx.transfer_requests[3],
            (std::vector<uint8_t>{CMD_TRANSFER_WRITE_OPEN, 0x01, 0x0C, 0x00, 0x10, 0x01, 0x02, 0xDD, 0x00, 0x02}));
  EXPECT_EQ(fx.transfer_requests[4], (std::vector<uint8_t>{CMD_UNKNOWN4A_REQ, 0x7C, 0x00, 0x01, 0x00, 0x01}));
  EXPECT_EQ(fx.data_object_reads, (std::vector<DeviceReading>{
                                      DeviceReading::BOILER_OVERRIDE, DeviceReading::ATLANTIC_HEATING_TARGET,
                                      DeviceReading::BOILER_HEATING_PERIOD, DeviceReading::BOILER_OVERRIDE_TIME_LEFT}))
      << "the length is the hub's own, so nothing reads it back";
}

TEST(BoilerWrite, WithoutASetLengthAnOverrideStartsWithTheLengthTheBoilerKeeps) {
  HeaterControllerFixture fx;
  make_boiler(fx);
  queue_accepting_boiler(fx, 2);
  EXPECT_EQ(fx.controller.write_value("ABC123", DeviceReading::BOILER_OVERRIDE, 1.0F), HeaterWriteStepResult::ACCEPTED);
  ASSERT_EQ(fx.transfer_requests.size(), 3u);
  EXPECT_EQ(fx.transfer_requests[0][7], 0xDD);
}

TEST(BoilerWrite, AnOverrideEndsWithoutALengthWrite) {
  HeaterControllerFixture fx;
  make_boiler(fx);
  fx.controller.set_run_length("ABC123", DeviceReading::BOILER_OVERRIDE_DURATION, 2.0F);
  queue_accepting_boiler(fx, 2);
  EXPECT_EQ(fx.controller.write_value("ABC123", DeviceReading::BOILER_OVERRIDE, 0.0F), HeaterWriteStepResult::ACCEPTED);
  ASSERT_EQ(fx.transfer_requests.size(), 3u);
  EXPECT_EQ(fx.transfer_requests[1], (std::vector<uint8_t>{CMD_UNKNOWN4A_REQ, 0x7C, 0x00, 0x01, 0x00, 0x00}));
}

TEST(BoilerWrite, AnOverrideWhoseLengthIsNotTakenIsNotStarted) {
  HeaterControllerFixture fx;
  make_boiler(fx);
  fx.controller.set_run_length("ABC123", DeviceReading::BOILER_OVERRIDE_DURATION, 2.0F);
  fx.queue_reply(CMD_TRANSFER_WRITE_OPEN_RESP, {0x00, 0x04, 0x00, 0x00});
  EXPECT_EQ(fx.controller.write_value("ABC123", DeviceReading::BOILER_OVERRIDE, 1.0F),
            HeaterWriteStepResult::NOT_ACKNOWLEDGED);
  EXPECT_EQ(fx.transfer_requests.size(), 1u) << "the start is not sent";
  EXPECT_TRUE(fx.data_object_reads.empty());
}

TEST(BoilerWrite, OnlyABoilerKeepsTheLengthOfAnOverride) {
  HeaterControllerFixture fx;
  IoDevice *boiler = make_boiler(fx);
  fx.controller.set_run_length("ABC123", DeviceReading::BOILER_OVERRIDE_DURATION, 6.0F);
  EXPECT_EQ(run_length_setting(*boiler, DeviceReading::BOILER_OVERRIDE_DURATION), 6.0F);
  fx.controller.set_run_length("ABC123", DeviceReading::BOOST_DURATION, 20.0F);
  EXPECT_FALSE(run_length_setting(*boiler, DeviceReading::BOOST_DURATION).has_value())
      << "a towel dryer's run, not the boiler's";
}

// === Zones ===

namespace {

/// The write entry of the boiler's heating mode, one offset down: the entry of zone 1 of a table whose zone 2 is the
/// entry the hub may write.
constexpr TransferWriteEntry ENTRY_BELOW_THE_HEATING_MODE = [] {
  TransferWriteEntry entry = TRANSFER_WRITE_BOILER_HEATING_MODE;
  entry.offset -= TRANSFER_ZONE_DISTANCE;
  return entry;
}();

constexpr DeviceReading ZONE_CHANGES[] = {DeviceReading::ATLANTIC_HEATING_TARGET, DeviceReading::BOILER_ERROR_CODE};

constexpr DataObjectSource zone_source(uint16_t offset, uint16_t distance) {
  return {.recipe = TRANSFER_RECIPE_ATLANTIC_BOILER,
          .offset = offset,
          .first = 0,
          .length = 1,
          .codec = ValueCodec::BOUNDED_BYTE,
          .max_value = 0xFF,
          .zone_distance = distance};
}

constexpr DeviceReadingRow ZONED_WRITE_TABLE[] = {
    {.name = "heating_mode",
     .source = zone_source(ENTRY_BELOW_THE_HEATING_MODE.offset, TRANSFER_ZONE_DISTANCE),
     .reading = DeviceReading::BOILER_HEATING_MODE,
     .poll = ReadingPoll::WHEN_ASKED,
     .feature = DeviceFeature::BOILER_TEMPERATURES,
     .scope = ReadingScope::ZONE,
     .write = ValueWrite{.target = TransferEntryWrite{.entry = ENTRY_BELOW_THE_HEATING_MODE,
                                                      .zone_distance = TRANSFER_ZONE_DISTANCE},
                         .changes = ZONE_CHANGES}},
    {.name = "heating_target",
     .source = zone_source(0x00F1, TRANSFER_ZONE_DISTANCE),
     .reading = DeviceReading::ATLANTIC_HEATING_TARGET,
     .poll = ReadingPoll::WHEN_ASKED,
     .feature = DeviceFeature::BOILER_TEMPERATURES,
     .scope = ReadingScope::ZONE},
    {.name = "error_code",
     .source = zone_source(0x02DA, 0),
     .reading = DeviceReading::BOILER_ERROR_CODE,
     .poll = ReadingPoll::WHEN_ASKED,
     .feature = DeviceFeature::BOILER_TEMPERATURES},
};

}  // namespace

// No kind writes a further zone yet; the table stands for the one that will.
TEST(BoilerWrite, AWriteOfASecondZoneGoesToItsEntryAndReadsThatZoneBack) {
  const ScopedReadingTable tables{ZONED_WRITE_TABLE};
  HeaterControllerFixture fx;
  IoDevice *dev = make_boiler(fx);
  queue_accepting_boiler(fx, 1);
  const ReadingRef mode{DeviceReading::BOILER_HEATING_MODE, 2};
  test::store_reading(*dev, DeviceReading::BOILER_HEATING_MODE, 1);
  esphome::home_io_control::store_reading(*dev, mode, 1.0F);

  EXPECT_EQ(fx.controller.write_value("ABC123", mode, 1.0F), HeaterWriteStepResult::ACCEPTED);

  ASSERT_EQ(fx.transfer_requests.size(), 3u);
  EXPECT_EQ(fx.transfer_requests[0],
            (std::vector<uint8_t>{CMD_TRANSFER_WRITE_OPEN, 0x01, 0x0C, 0x00, 0x10, 0x01, 0x00, 0x2F, 0x00, 0x01}));
  EXPECT_EQ(fx.data_object_reads,
            (std::vector<DeviceReading>{DeviceReading::BOILER_HEATING_MODE, DeviceReading::ATLANTIC_HEATING_TARGET,
                                        DeviceReading::BOILER_ERROR_CODE}));
  EXPECT_EQ(fx.data_object_read_zones, (std::vector<uint8_t>{2, 2, 1}))
      << "a changed reading of the zone follows the write, one of the whole unit does not";
}

// === A unit whose commands wait (ADR 0178) ===

TEST(WaitingUnitWrite, ABusyTransportAsksToRunAgainAndReportsNothingUnlessTheRequestCannotRunAgain) {
  HeaterControllerFixture fx;
  make_boiler(fx)->features |= device_feature::COMMANDS_WAIT_FOR_TRANSPORT;
  fx.transfer_in_use = true;
  const HeaterWriteRequest request{"ABC123", {{.target = DeviceReading::BOILER_HEATING_MODE, .value = 2.0F}}};
  std::vector<HeaterWriteReportKind> reports;
  const HeaterWriteReportFn record = [&reports](const HeaterWriteReport &report) { reports.push_back(report.kind); };
  HeaterWriteProgress progress;

  EXPECT_EQ(fx.controller.run_write(request, record, &progress), HeaterWriteRunEnd::ASK_AGAIN);
  EXPECT_TRUE(reports.empty());
  EXPECT_TRUE(progress.results.empty());
  EXPECT_TRUE(fx.transfer_requests.empty());

  EXPECT_EQ(fx.controller.run_write(request, record), HeaterWriteRunEnd::DONE);
  EXPECT_EQ(reports.back(), HeaterWriteReportKind::DONE);
}
