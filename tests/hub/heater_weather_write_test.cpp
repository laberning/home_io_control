/// @file heater_weather_write_test.cpp
/// @brief HeaterController: a towel dryer's weather display is written one register at a time as the vendor bridge
/// writes it (issue #285), read back, and a value the register refuses, a dryer without the capability or a write the
/// dryer does not acknowledge sends nothing or leaves the old reading.

#include "heater_controller.h"
#include "proto_device_readings.h"
#include "proto_heating.h"

#include "heater_controller_fixture.h"
#include "heater_controller_helpers.h"
#include "reading_store.h"

#include <algorithm>
#include <cmath>
#include <vector>

using namespace esphome::home_io_control;
using namespace heater_controller_test;

namespace {

constexpr uint8_t CONDITION_REGISTER = 0x49;
constexpr uint8_t MINIMUM_REGISTER = 0x50;
constexpr uint8_t MAXIMUM_REGISTER = 0x51;

/// A towel dryer whose boot reads are done.
IoDevice *make_settled_towel_dryer(HeaterControllerFixture &fx) {
  IoDevice *dev = make_towel_dryer(fx);
  dev->model_checked = true;
  test::store_reading(*dev, DeviceReading::MAX_SETPOINT, 28.0F);
  return dev;
}

/// How a queued write of one reading ended.
struct Written {
  std::vector<HeaterWriteStepResult> step_results;
  HeaterWriteReportKind last{HeaterWriteReportKind::DROPPED};
};

/// Run the write of one reading as an entity queues it: one reading step.
Written write_reading(HeaterControllerFixture &fx, DeviceReading reading, float value) {
  Written written;
  fx.controller.run_write({"ABC123", {{.target = reading, .value = value}}}, [&written](const HeaterWriteReport &r) {
    written.last = r.kind;
    if (r.kind == HeaterWriteReportKind::STEP)
      written.step_results.push_back(r.result);
  });
  return written;
}

std::vector<uint8_t> payload_of(const HeaterControllerFixture &fx, size_t n, size_t len) {
  return sent_payload(fx.radio.get_sent_data().at(n), len);
}

}  // namespace

TEST(WeatherWrite, AMinimumBelowZeroIsSentInTwosComplementAndReadBackAsTheNumber) {
  HeaterControllerFixture fx;
  IoDevice *dev = make_settled_towel_dryer(fx);
  fx.queue_register_ack({0x0C, 0x61, 0x01, MINIMUM_REGISTER, 0xFD});
  queue_read_reply(fx, MINIMUM_REGISTER, {0xFD});

  const Written written = write_reading(fx, DeviceReading::WEATHER_MIN_TEMPERATURE, -3.0F);

  ASSERT_EQ(fx.radio.get_sent_data().size(), 2u);
  EXPECT_EQ(payload_of(fx, 0, 5), (std::vector<uint8_t>{0x0C, 0x61, 0x01, MINIMUM_REGISTER, 0xFD}))
      << "the bridge's frame of issue #285";
  EXPECT_EQ(payload_of(fx, 1, 4), (std::vector<uint8_t>{0x0C, 0x60, 0x01, MINIMUM_REGISTER})) << "read back";
  EXPECT_EQ(written.step_results, (std::vector<HeaterWriteStepResult>{HeaterWriteStepResult::ACCEPTED}));
  EXPECT_EQ(written.last, HeaterWriteReportKind::DONE);
  ASSERT_TRUE(reading_value(*dev, DeviceReading::WEATHER_MIN_TEMPERATURE).has_value());
  EXPECT_FLOAT_EQ(*reading_value(*dev, DeviceReading::WEATHER_MIN_TEMPERATURE), -3.0F);
}

TEST(WeatherWrite, AForecastOfMinusOneDegreeIsSentAsFFAndShownAsMinusOne) {
  HeaterControllerFixture fx;
  IoDevice *dev = make_settled_towel_dryer(fx);
  fx.queue_register_ack({0x0C, 0x61, 0x01, MAXIMUM_REGISTER, 0xFF});
  queue_read_reply(fx, MAXIMUM_REGISTER, {0xFF});

  const Written written = write_reading(fx, DeviceReading::WEATHER_MAX_TEMPERATURE, -1.0F);

  ASSERT_EQ(fx.radio.get_sent_data().size(), 2u);
  EXPECT_EQ(payload_of(fx, 0, 5), (std::vector<uint8_t>{0x0C, 0x61, 0x01, MAXIMUM_REGISTER, 0xFF}));
  EXPECT_EQ(written.step_results, (std::vector<HeaterWriteStepResult>{HeaterWriteStepResult::ACCEPTED}));
  ASSERT_TRUE(reading_value(*dev, DeviceReading::WEATHER_MAX_TEMPERATURE).has_value()) << "FF is a value";
  EXPECT_FLOAT_EQ(*reading_value(*dev, DeviceReading::WEATHER_MAX_TEMPERATURE), -1.0F);
}

TEST(WeatherWrite, AMaximumAndACodeAreWrittenAsTheBridgeWritesThem) {
  HeaterControllerFixture fx;
  IoDevice *dev = make_settled_towel_dryer(fx);
  fx.queue_register_ack({0x0C, 0x61, 0x01, MAXIMUM_REGISTER, 0x0E});
  queue_read_reply(fx, MAXIMUM_REGISTER, {0x0E});
  fx.queue_register_ack({0x0C, 0x61, 0x01, CONDITION_REGISTER, 0x06});
  queue_read_reply(fx, CONDITION_REGISTER, {0x06});

  write_reading(fx, DeviceReading::WEATHER_MAX_TEMPERATURE, 14.0F);
  write_reading(fx, DeviceReading::WEATHER_CONDITION, 6.0F);

  ASSERT_EQ(fx.radio.get_sent_data().size(), 4u);
  EXPECT_EQ(payload_of(fx, 0, 5), (std::vector<uint8_t>{0x0C, 0x61, 0x01, MAXIMUM_REGISTER, 0x0E}));
  EXPECT_EQ(payload_of(fx, 2, 5), (std::vector<uint8_t>{0x0C, 0x61, 0x01, CONDITION_REGISTER, 0x06}));
  EXPECT_FLOAT_EQ(*reading_value(*dev, DeviceReading::WEATHER_MAX_TEMPERATURE), 14.0F);
  EXPECT_FLOAT_EQ(*reading_value(*dev, DeviceReading::WEATHER_CONDITION), 6.0F);
}

TEST(WeatherWrite, EachRegisterIsWrittenOnItsOwn) {
  HeaterControllerFixture fx;
  make_settled_towel_dryer(fx);
  fx.queue_register_ack({0x0C, 0x61, 0x01, CONDITION_REGISTER, 0x0D});
  queue_read_reply(fx, CONDITION_REGISTER, {0x0D});

  write_reading(fx, DeviceReading::WEATHER_CONDITION, 13.0F);

  const auto registers = sent_registers(fx);
  EXPECT_TRUE(std::all_of(registers.begin(), registers.end(), [](uint8_t reg) { return reg == CONDITION_REGISTER; }))
      << "no other register of the display is touched";
}

TEST(WeatherWrite, AValueTheRegisterRefusesIsNeverSentAndKeepsTheOldReading) {
  HeaterControllerFixture fx;
  IoDevice *dev = make_settled_towel_dryer(fx);
  test::store_reading(*dev, DeviceReading::WEATHER_MIN_TEMPERATURE, 2);
  test::store_reading(*dev, DeviceReading::WEATHER_CONDITION, 4);

  for (const float refused : {0.5F, -2.5F, 128.0F, -129.0F, NAN})
    write_reading(fx, DeviceReading::WEATHER_MIN_TEMPERATURE, refused);
  for (const float refused : {21.0F, 255.0F, -1.0F, 4.5F, NAN})
    write_reading(fx, DeviceReading::WEATHER_CONDITION, refused);

  EXPECT_TRUE(fx.radio.get_sent_data().empty());
  EXPECT_FLOAT_EQ(*reading_value(*dev, DeviceReading::WEATHER_MIN_TEMPERATURE), 2.0F);
  EXPECT_FLOAT_EQ(*reading_value(*dev, DeviceReading::WEATHER_CONDITION), 4.0F);
}

TEST(WeatherWrite, AWriteTheDryerDoesNotAcknowledgeIsNotReadBackAndKeepsTheOldReading) {
  HeaterControllerFixture fx;
  IoDevice *dev = make_settled_towel_dryer(fx);
  test::store_reading(*dev, DeviceReading::WEATHER_MAX_TEMPERATURE, 8);

  const Written written = write_reading(fx, DeviceReading::WEATHER_MAX_TEMPERATURE, 14.0F);

  EXPECT_EQ(written.step_results, (std::vector<HeaterWriteStepResult>{HeaterWriteStepResult::NOT_ACKNOWLEDGED}));
  EXPECT_FLOAT_EQ(*reading_value(*dev, DeviceReading::WEATHER_MAX_TEMPERATURE), 8.0F);
  EXPECT_EQ(
      std::ranges::count_if(fx.radio.get_sent_data(), [](const std::vector<uint8_t> &tx) { return tx.at(10) == 0x60; }),
      0)
      << "no read-back of a write that was not acknowledged";
}

TEST(WeatherWrite, ARadiatorHasNoWeatherDisplayAndSendsNothing) {
  HeaterControllerFixture fx;
  make_heater(fx);

  for (const DeviceReading reading : {DeviceReading::WEATHER_CONDITION, DeviceReading::WEATHER_MIN_TEMPERATURE,
                                      DeviceReading::WEATHER_MAX_TEMPERATURE}) {
    const Written written = write_reading(fx, reading, 4.0F);
    EXPECT_EQ(written.step_results, (std::vector<HeaterWriteStepResult>{HeaterWriteStepResult::NOT_ACKNOWLEDGED}));
  }

  EXPECT_TRUE(fx.radio.get_sent_data().empty());
}

TEST(WeatherWrite, TheHeatingControlActionDoesNotOfferTheWeatherRegisters) {
  HeaterControllerFixture fx;
  make_settled_towel_dryer(fx);

  for (const DeviceRegister fn : {DeviceRegister::WEATHER_CONDITION, DeviceRegister::WEATHER_MIN_TEMPERATURE,
                                  DeviceRegister::WEATHER_MAX_TEMPERATURE}) {
    EXPECT_TRUE(heating_action_function_name(fn).empty()) << device_register_name(fn);
    EXPECT_FALSE(heating_action_function(std::string("set_") + device_register_name(fn)).has_value())
        << device_register_name(fn);
  }
}
