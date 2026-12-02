/// @file heater_duration_write_test.cpp
/// @brief HeaterController: a towel dryer's boost and drying durations are written as the new minutes then the maximum
/// the dryer last reported, read back, and refused while the dryer has reported no maximum or the value is above it.
///
/// The shape of the write is an assumption taken from the shape of the read; no dryer has been written these
/// registers, so the frames below are what the hub sends, not what a dryer is known to take.

#include "heater_controller.h"
#include "proto_device_readings.h"
#include "proto_heating.h"

#include "heater_controller_fixture.h"
#include "heater_controller_helpers.h"
#include "log_capture.h"
#include "reading_store.h"

#include <algorithm>
#include <vector>

using namespace esphome::home_io_control;
using namespace heater_controller_test;

namespace {

constexpr uint8_t BOOST_DURATION_REGISTER = 0x3B;
constexpr uint8_t DRYING_DURATION_REGISTER = 0x3D;

/// A towel dryer whose boot reads are done.
IoDevice *make_settled_towel_dryer(HeaterControllerFixture &fx) {
  IoDevice *dev = make_towel_dryer(fx);
  dev->model_checked = true;
  test::store_reading(*dev, DeviceReading::MAX_SETPOINT, 28.0F);
  return dev;
}

/// What a queued write of one reading came to: how its step ended and in which order the reports came.
struct Written {
  std::vector<HeaterWriteReportKind> kinds;
  std::vector<HeaterWriteStepResult> step_results;
};

/// Run the write of one duration as the number entity queues it: one step on the reading.
Written write_duration(HeaterControllerFixture &fx, DeviceReading reading, float minutes) {
  Written written;
  fx.controller.run_write({"ABC123", {{.target = reading, .value = minutes}}}, [&written](const HeaterWriteReport &r) {
    written.kinds.push_back(r.kind);
    if (r.kind == HeaterWriteReportKind::STEP)
      written.step_results.push_back(r.result);
  });
  return written;
}

/// The payload bytes of the n-th frame sent, a write or a read of a register (six bytes for a write of two).
std::vector<uint8_t> payload_of(const HeaterControllerFixture &fx, size_t n, size_t len) {
  return sent_payload(fx.radio.get_sent_data().at(n), len);
}

std::ptrdiff_t log_lines_saying(const test::LogCapture &log, const char *fragment) {
  return std::count_if(log.lines().begin(), log.lines().end(), [fragment](const test::LogCapture::Line &line) {
    return line.text.find(fragment) != std::string::npos;
  });
}

}  // namespace

// === What a read keeps ===

TEST(DurationWrite, ARegisterReadKeepsTheDurationAndTheMaximumTheDryerReportedWithIt) {
  HeaterControllerFixture fx;
  IoDevice *dev = make_settled_towel_dryer(fx);
  fx.controller.enable_device_reading("ABC123", DeviceReading::BOOST_DURATION);
  queue_read_reply(fx, BOOST_DURATION_REGISTER, {0x1E, 0x3C});

  float minutes = NAN;
  EXPECT_TRUE(
      fx.controller.read_heating_register("ABC123", DeviceRegister::BOOST_DURATION, &minutes, EXCHANGE_RETRY_COUNT));

  EXPECT_FLOAT_EQ(minutes, 30.0F);
  EXPECT_EQ(test::wire_read(*dev, DeviceReading::BOOST_DURATION), 30);
  EXPECT_EQ(test::wire_read(*dev, DeviceReading::BOOST_DURATION_LIMIT), 60);
  EXPECT_EQ(register_reported_limit(*dev, DeviceRegister::BOOST_DURATION), std::optional<uint8_t>{60});
  EXPECT_EQ(register_reported_limit(*dev, DeviceRegister::DRYING_DURATION), std::nullopt)
      << "the drying register has not been read: its limit is not known";
}

// === The write ===

TEST(DurationWrite, TheBoostDurationIsSentWithTheReportedMaximumAndReadBack) {
  HeaterControllerFixture fx;
  IoDevice *dev = make_settled_towel_dryer(fx);
  test::store_reading(*dev, DeviceReading::BOOST_DURATION, 60);
  test::store_reading(*dev, DeviceReading::BOOST_DURATION_LIMIT, 60);
  fx.queue_register_ack({0x0C, 0x61, 0x01, BOOST_DURATION_REGISTER, 0x14, 0x3C});
  queue_read_reply(fx, BOOST_DURATION_REGISTER, {0x14, 0x3C});

  const Written written = write_duration(fx, DeviceReading::BOOST_DURATION, 20.0F);

  ASSERT_EQ(fx.radio.get_sent_data().size(), 2u);
  EXPECT_EQ(payload_of(fx, 0, 6), (std::vector<uint8_t>{0x0C, 0x61, 0x01, BOOST_DURATION_REGISTER, 0x14, 0x3C}))
      << "the new minutes, then the maximum the dryer reported";
  EXPECT_EQ(payload_of(fx, 1, 4), (std::vector<uint8_t>{0x0C, 0x60, 0x01, BOOST_DURATION_REGISTER}))
      << "the register is read back";
  EXPECT_EQ(written.step_results, (std::vector<HeaterWriteStepResult>{HeaterWriteStepResult::ACCEPTED}));
  EXPECT_EQ(written.kinds.back(), HeaterWriteReportKind::DONE);
  EXPECT_EQ(test::wire_read(*dev, DeviceReading::BOOST_DURATION), 20) << "what the dryer answered";
}

TEST(DurationWrite, TheDryingDurationIsSentWithItsOwnMaximum) {
  HeaterControllerFixture fx;
  IoDevice *dev = make_settled_towel_dryer(fx);
  test::store_reading(*dev, DeviceReading::DRYING_DURATION, 30);
  test::store_reading(*dev, DeviceReading::DRYING_DURATION_LIMIT, 120);
  test::store_reading(*dev, DeviceReading::BOOST_DURATION_LIMIT, 60);
  fx.queue_register_ack({0x0C, 0x61, 0x01, DRYING_DURATION_REGISTER, 0x5A, 0x78});
  queue_read_reply(fx, DRYING_DURATION_REGISTER, {0x5A, 0x78});

  write_duration(fx, DeviceReading::DRYING_DURATION, 90.0F);

  ASSERT_EQ(fx.radio.get_sent_data().size(), 2u);
  EXPECT_EQ(payload_of(fx, 0, 6), (std::vector<uint8_t>{0x0C, 0x61, 0x01, DRYING_DURATION_REGISTER, 0x5A, 0x78}));
  EXPECT_EQ(test::wire_read(*dev, DeviceReading::DRYING_DURATION), 90);
}

TEST(DurationWrite, TheHeatingControlActionWritesTheSameFrame) {
  HeaterControllerFixture fx;
  IoDevice *dev = make_settled_towel_dryer(fx);
  test::store_reading(*dev, DeviceReading::BOOST_DURATION_LIMIT, 35);
  fx.queue_register_ack({0x0C, 0x61, 0x01, BOOST_DURATION_REGISTER, 0x0F, 0x23});

  EXPECT_EQ(fx.controller.send_heating_command("ABC123", DeviceRegister::BOOST_DURATION, 15.0F),
            HeaterWriteStepResult::ACCEPTED);

  ASSERT_EQ(fx.radio.get_sent_data().size(), 1u);
  EXPECT_EQ(payload_of(fx, 0, 6), (std::vector<uint8_t>{0x0C, 0x61, 0x01, BOOST_DURATION_REGISTER, 0x0F, 0x23}))
      << "the maximum is the dryer's own, 35 here";
}

// === Refusals ===

TEST(DurationWrite, ADryerThatHasReportedNoMaximumIsNotWrittenAndKeepsItsValue) {
  HeaterControllerFixture fx;
  IoDevice *dev = make_settled_towel_dryer(fx);
  test::store_reading(*dev, DeviceReading::BOOST_DURATION, 60);
  test::LogCapture log(true);

  const Written written = write_duration(fx, DeviceReading::BOOST_DURATION, 20.0F);

  EXPECT_TRUE(fx.radio.get_sent_data().empty()) << "the second byte is never made up";
  EXPECT_EQ(written.step_results, (std::vector<HeaterWriteStepResult>{HeaterWriteStepResult::NOT_SENT}));
  EXPECT_EQ(test::wire_read(*dev, DeviceReading::BOOST_DURATION), 60);
  EXPECT_GE(log_lines_saying(log, "has not reported its limit"), 1);
}

TEST(DurationWrite, TheActionToo_NothingIsSentWithoutAReportedMaximum) {
  HeaterControllerFixture fx;
  make_settled_towel_dryer(fx);
  test::LogCapture log(true);

  EXPECT_EQ(fx.controller.send_heating_command("ABC123", DeviceRegister::DRYING_DURATION, 30.0F),
            HeaterWriteStepResult::NOT_SENT);

  EXPECT_TRUE(fx.radio.get_sent_data().empty());
  EXPECT_GE(log_lines_saying(log, "has not reported its limit"), 1);
}

TEST(DurationWrite, AValueAboveTheReportedMaximumIsNotSent) {
  HeaterControllerFixture fx;
  IoDevice *dev = make_settled_towel_dryer(fx);
  test::store_reading(*dev, DeviceReading::BOOST_DURATION, 15);
  test::store_reading(*dev, DeviceReading::BOOST_DURATION_LIMIT, 35);

  const Written written = write_duration(fx, DeviceReading::BOOST_DURATION, 36.0F);

  EXPECT_TRUE(fx.radio.get_sent_data().empty());
  EXPECT_EQ(written.step_results, (std::vector<HeaterWriteStepResult>{HeaterWriteStepResult::NOT_SENT}));
  EXPECT_EQ(test::wire_read(*dev, DeviceReading::BOOST_DURATION), 15);
}

TEST(DurationWrite, ANonWholeOrZeroDurationIsNotSent) {
  HeaterControllerFixture fx;
  IoDevice *dev = make_settled_towel_dryer(fx);
  test::store_reading(*dev, DeviceReading::BOOST_DURATION_LIMIT, 60);

  for (const float minutes : {0.0F, 20.5F, -1.0F, 61.0F, NAN})
    write_duration(fx, DeviceReading::BOOST_DURATION, minutes);

  EXPECT_TRUE(fx.radio.get_sent_data().empty());
}

TEST(DurationWrite, AWriteTheDryerDoesNotAcknowledgeIsNotReadBackAndKeepsTheValue) {
  HeaterControllerFixture fx;
  IoDevice *dev = make_settled_towel_dryer(fx);
  test::store_reading(*dev, DeviceReading::BOOST_DURATION, 60);
  test::store_reading(*dev, DeviceReading::BOOST_DURATION_LIMIT, 60);

  const Written written = write_duration(fx, DeviceReading::BOOST_DURATION, 20.0F);

  EXPECT_EQ(written.step_results, (std::vector<HeaterWriteStepResult>{HeaterWriteStepResult::NOT_ACKNOWLEDGED}));
  EXPECT_EQ(test::wire_read(*dev, DeviceReading::BOOST_DURATION), 60);
  const auto registers = sent_registers(fx);
  EXPECT_TRUE(
      std::all_of(registers.begin(), registers.end(), [](uint8_t reg) { return reg == BOOST_DURATION_REGISTER; }));
  EXPECT_EQ(
      std::ranges::count_if(fx.radio.get_sent_data(), [](const std::vector<uint8_t> &tx) { return tx.at(10) == 0x60; }),
      0)
      << "no read-back of a write that was not acknowledged";
}

TEST(DurationWrite, ARadiatorHasNoWayToWriteADurationAndSendsNothing) {
  HeaterControllerFixture fx;
  IoDevice *radiator = make_heater(fx);
  test::store_reading(*radiator, DeviceReading::BOOST_DURATION_LIMIT, 60);

  const Written written = write_duration(fx, DeviceReading::BOOST_DURATION, 20.0F);

  EXPECT_TRUE(fx.radio.get_sent_data().empty());
  EXPECT_EQ(written.step_results, (std::vector<HeaterWriteStepResult>{HeaterWriteStepResult::NOT_SENT}));
}

TEST(DurationWrite, ADurationIsNotWrittenToAnUnknownDevice) {
  HeaterControllerFixture fx;

  const Written written = write_duration(fx, DeviceReading::BOOST_DURATION, 20.0F);

  EXPECT_TRUE(fx.radio.get_sent_data().empty());
  EXPECT_EQ(written.step_results, (std::vector<HeaterWriteStepResult>{HeaterWriteStepResult::NOT_SENT}));
}
