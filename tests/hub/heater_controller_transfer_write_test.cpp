/// @file heater_controller_transfer_write_test.cpp
/// @brief HeaterController::write_value() for a row that writes an entry of the device's data object (ADR 0152): the
/// session's three requests go out through the hub's recorded exchange, a write gives way to foreign traffic, and
/// the accepted ones are read back (HeaterControllerFixture, MockRadio-scripted answers).

#include "heater_controller.h"
#include "proto_constants.h"
#include "device_readings.h"

#include "heater_controller_fixture.h"
#include "heater_controller_helpers.h"
#include "log_capture.h"

#include <gtest/gtest.h>

#include <string>
#include <utility>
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

/// An Atlantic heat pump: subtype 1.
IoDevice *make_heat_pump(HeaterControllerFixture &fx) {
  IoDevice *dev = fx.add_device_of_kind(DeviceType::HEAT_PUMP, 1);
  EXPECT_NE(dev, nullptr);
  return dev;
}

/// What a read of the entry stored: the value the unit holds, which a write of a read-first setting needs (ADR 0168).
void read_from_unit(IoDevice &dev, ReadingRef reading, float value = 20.0F) {
  esphome::home_io_control::store_reading(dev, reading, value);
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
  // The mode itself, then the target, the period, heating on or off and the override that now follow it.
  EXPECT_EQ(fx.data_object_reads,
            (std::vector<DeviceReading>{DeviceReading::BOILER_HEATING_MODE, DeviceReading::ATLANTIC_HEATING_TARGET,
                                        DeviceReading::BOILER_HEATING_PERIOD, DeviceReading::BOILER_HEATING,
                                        DeviceReading::BOILER_OVERRIDE, DeviceReading::BOILER_OVERRIDE_TIME_LEFT}));
  EXPECT_EQ(fx.data_object_reads_twice, (std::vector<bool>{true, false, false, false, false, false}))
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
  read_from_unit(*make_boiler(fx), DeviceReading::ATLANTIC_COMFORT_TARGET);
  EXPECT_EQ(fx.controller.write_value("ABC123", DeviceReading::ATLANTIC_COMFORT_TARGET, 35.5F),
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
  read_from_unit(*make_boiler(fx), DeviceReading::ATLANTIC_ECO_TARGET);
  EXPECT_EQ(fx.controller.write_value("ABC123", DeviceReading::ATLANTIC_ECO_TARGET, 17.5F),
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
  return {.recipe = TRANSFER_RECIPE_ATLANTIC_HEAT_PUMP,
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
     .feature = DeviceFeature::ATLANTIC_TEMPERATURES,
     .scope = ReadingScope::ZONE,
     .write = ValueWrite{.target = TransferEntryWrite{.entry = ENTRY_BELOW_THE_HEATING_MODE,
                                                      .zone_distance = TRANSFER_ZONE_DISTANCE},
                         .changes = ZONE_CHANGES}},
    {.name = "heating_target",
     .source = zone_source(0x00F1, TRANSFER_ZONE_DISTANCE),
     .reading = DeviceReading::ATLANTIC_HEATING_TARGET,
     .poll = ReadingPoll::WHEN_ASKED,
     .feature = DeviceFeature::ATLANTIC_TEMPERATURES,
     .scope = ReadingScope::ZONE},
    {.name = "error_code",
     .source = zone_source(0x02DA, 0),
     .reading = DeviceReading::BOILER_ERROR_CODE,
     .poll = ReadingPoll::WHEN_ASKED,
     .feature = DeviceFeature::ATLANTIC_TEMPERATURES},
};

}  // namespace

// A write that names a reading of the whole unit beside one of the zone, which no production row does.
TEST(BoilerWrite, AWriteOfASecondZoneGoesToItsEntryAndReadsThatZoneBack) {
  const ScopedReadingTable tables{ZONED_WRITE_TABLE};
  HeaterControllerFixture fx;
  IoDevice *dev = make_heat_pump(fx);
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

// === The saved comfort and eco targets of a zone, on both units ===

namespace {

/// The write open of a two-byte entry at @p offset.
std::vector<uint8_t> open_of(uint8_t offset) {
  return {CMD_TRANSFER_WRITE_OPEN, 0x01, 0x0C, 0x00, 0x10, 0x01, 0x00, offset, 0x00, 0x02};
}

struct PresetCase {
  uint8_t subtype;
  DeviceReading reading;
  uint8_t zone;
  uint8_t offset;
};

constexpr PresetCase PRESET_CASES[] = {
    {1, DeviceReading::ATLANTIC_COMFORT_TARGET, 1, 0x89}, {1, DeviceReading::ATLANTIC_COMFORT_TARGET, 2, 0x8A},
    {1, DeviceReading::ATLANTIC_ECO_TARGET, 1, 0x9A},     {1, DeviceReading::ATLANTIC_ECO_TARGET, 2, 0x9B},
    {2, DeviceReading::ATLANTIC_COMFORT_TARGET, 1, 0x89}, {2, DeviceReading::ATLANTIC_ECO_TARGET, 1, 0x9A},
};

}  // namespace

TEST(AtlanticPresetWrite, ATargetOfEachZoneGoesToItsEntryAndReadsTheSavedAndTheTargetInForceBack) {
  for (const PresetCase &c : PRESET_CASES) {
    SCOPED_TRACE(testing::Message() << "subtype " << int(c.subtype) << " offset " << int(c.offset));
    HeaterControllerFixture fx;
    IoDevice *dev = fx.add_device_of_kind(DeviceType::HEAT_PUMP, c.subtype);
    const ReadingRef target{c.reading, c.zone};
    read_from_unit(*dev, target);
    queue_accepting_boiler(fx, 2);

    EXPECT_EQ(fx.controller.write_value("ABC123", target, 21.5F), HeaterWriteStepResult::ACCEPTED);

    ASSERT_EQ(fx.transfer_requests.size(), 3u);
    EXPECT_EQ(fx.transfer_requests[0], open_of(c.offset));
    EXPECT_EQ(fx.transfer_requests[1], (std::vector<uint8_t>{CMD_UNKNOWN4A_REQ, 0x7C, 0x00, 0x01, 0x00, 0xD7}));
    EXPECT_EQ(fx.data_object_reads, (std::vector<DeviceReading>{c.reading, DeviceReading::ATLANTIC_HEATING_TARGET}));
    EXPECT_EQ(fx.data_object_read_zones, (std::vector<uint8_t>{c.zone, c.zone}));
  }
}

TEST(AtlanticPresetWrite, ATargetNotYetReadFromItsZoneIsNotWrittenButReadAtOnce) {
  for (const PresetCase &c : PRESET_CASES) {
    SCOPED_TRACE(testing::Message() << "subtype " << int(c.subtype) << " offset " << int(c.offset));
    HeaterControllerFixture fx;
    IoDevice *dev = fx.add_device_of_kind(DeviceType::HEAT_PUMP, c.subtype);
    // The other zone and the other target were read, the one written was not.
    read_from_unit(*dev, {c.reading, static_cast<uint8_t>(c.zone == 1 ? 2 : 1)});
    read_from_unit(*dev, {c.reading == DeviceReading::ATLANTIC_ECO_TARGET ? DeviceReading::ATLANTIC_COMFORT_TARGET
                                                                          : DeviceReading::ATLANTIC_ECO_TARGET,
                          c.zone});

    EXPECT_EQ(fx.controller.write_value("ABC123", {c.reading, c.zone}, 21.5F), HeaterWriteStepResult::NOT_SENT);
    EXPECT_TRUE(fx.transfer_requests.empty());
    // The schedule may ask only an hour after a missed first read, so the refused write asks now.
    EXPECT_EQ(fx.data_object_reads, std::vector<DeviceReading>{c.reading});
    EXPECT_EQ(fx.data_object_read_zones, std::vector<uint8_t>{c.zone});
    EXPECT_EQ(fx.data_object_reads_twice, std::vector<bool>{false}) << "nothing was written, the first answer counts";
  }
}

TEST(AtlanticPresetWrite, AZoneTheKindDoesNotHaveIsNotWritten) {
  for (const auto &[subtype, zone] : {std::pair<uint8_t, uint8_t>{2, 2}, {1, 3}}) {
    SCOPED_TRACE(testing::Message() << "subtype " << int(subtype) << " zone " << int(zone));
    HeaterControllerFixture fx;
    IoDevice *dev = fx.add_device_of_kind(DeviceType::HEAT_PUMP, subtype);
    const ReadingRef target{DeviceReading::ATLANTIC_COMFORT_TARGET, zone};
    read_from_unit(*dev, target);
    EXPECT_EQ(fx.controller.write_value("ABC123", target, 21.5F), HeaterWriteStepResult::NOT_SENT);
    EXPECT_TRUE(fx.transfer_requests.empty());
  }
}

TEST(AtlanticPresetWrite, TheCommandOfEitherUnitWaitsForABusyDataTransport) {
  for (const uint8_t subtype : {1, 2}) {
    SCOPED_TRACE(int(subtype));
    HeaterControllerFixture fx;
    read_from_unit(*fx.add_device_of_kind(DeviceType::HEAT_PUMP, subtype), DeviceReading::ATLANTIC_COMFORT_TARGET);
    fx.transfer_in_use = true;
    HeaterWriteProgress progress;
    const HeaterWriteRequest request{"ABC123", {{.target = DeviceReading::ATLANTIC_COMFORT_TARGET, .value = 21.0F}}};

    EXPECT_EQ(fx.controller.run_write(request, {}, &progress), HeaterWriteRunEnd::ASK_AGAIN);
    EXPECT_TRUE(fx.transfer_requests.empty());
  }
}

// === A unit that answers a write with an error reply ===

namespace {

/// Writes zone 1's comfort target of a heat pump whose answers are already queued; returns the warnings logged and
/// checks that the step is reported as not accepted and nothing is read back.
std::string warnings_of_a_refused_write(HeaterControllerFixture &fx) {
  const test::LogCapture log{true};
  std::vector<HeaterWriteStepResult> results;
  const HeaterWriteRequest request{"ABC123", {{.target = DeviceReading::ATLANTIC_COMFORT_TARGET, .value = 21.0F}}};
  fx.controller.run_write(request, [&results](const HeaterWriteReport &report) {
    if (report.kind == HeaterWriteReportKind::STEP)
      results.push_back(report.result);
  });
  EXPECT_EQ(results, std::vector<HeaterWriteStepResult>{HeaterWriteStepResult::NOT_ACKNOWLEDGED});
  EXPECT_TRUE(fx.data_object_reads.empty());
  std::string warnings;
  for (const auto &line : log.lines()) {
    if (line.level == 'W')
      warnings += line.text + "\n";
  }
  return warnings;
}

void heat_pump_that_was_read(HeaterControllerFixture &fx) {
  read_from_unit(*make_heat_pump(fx), DeviceReading::ATLANTIC_COMFORT_TARGET);
}

}  // namespace

TEST(AtlanticPresetWrite, ABadMacAnswerIsNamedAndSaysTheUnitDoesNotKnowTheHubsNodeId) {
  HeaterControllerFixture fx;
  heat_pump_that_was_read(fx);
  fx.queue_reply(CMD_ERROR_RESP, {RESULT_BAD_MAC});
  const std::string warnings = warnings_of_a_refused_write(fx);
  EXPECT_NE(warnings.find("BAD_MAC"), std::string::npos) << warnings;
  EXPECT_NE(warnings.find("node_id"), std::string::npos) << warnings;
  EXPECT_NE(warnings.find("key extraction"), std::string::npos) << warnings;
  EXPECT_EQ(fx.transfer_requests.size(), 1u) << "no block follows";
}

TEST(AtlanticPresetWrite, AnotherErrorReplyIsNamedWithoutTheKeyHint) {
  HeaterControllerFixture fx;
  heat_pump_that_was_read(fx);
  fx.queue_reply(CMD_ERROR_RESP, {RESULT_COMMAND_REJECTED});
  const std::string warnings = warnings_of_a_refused_write(fx);
  EXPECT_NE(warnings.find("COMMAND_REJECTED"), std::string::npos) << warnings;
  EXPECT_EQ(warnings.find("key extraction"), std::string::npos) << warnings;
}

TEST(AtlanticPresetWrite, AnErrorReplyToTheDataBlockIsNamedAndTheTransferClosed) {
  HeaterControllerFixture fx;
  heat_pump_that_was_read(fx);
  fx.queue_reply(CMD_TRANSFER_WRITE_OPEN_RESP, {0x7C, 0x00, 0x00, 0x02});
  fx.queue_reply(CMD_ERROR_RESP, {RESULT_BAD_MAC});
  const std::string warnings = warnings_of_a_refused_write(fx);
  EXPECT_NE(warnings.find("BAD_MAC"), std::string::npos) << warnings;
  ASSERT_EQ(fx.transfer_requests.size(), 3u);
  EXPECT_EQ(fx.transfer_requests[2], (std::vector<uint8_t>{CMD_UNKNOWN4A_REQ, 0x7C, 0x00, 0x00}));
}

TEST(AtlanticPresetWrite, ASilentUnitIsReportedAsNoAnswerAndNamesNoError) {
  HeaterControllerFixture fx;
  heat_pump_that_was_read(fx);
  const std::string warnings = warnings_of_a_refused_write(fx);
  EXPECT_NE(warnings.find("no answer"), std::string::npos) << warnings;
  EXPECT_EQ(warnings.find("BAD_MAC"), std::string::npos) << warnings;
}

// === A unit whose commands wait (ADR 0178) ===

TEST(WaitingUnitWrite, ABusyTransportAsksToRunAgainAndReportsNothingUnlessTheRequestCannotRunAgain) {
  HeaterControllerFixture fx;
  make_boiler(fx);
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
