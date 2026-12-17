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
