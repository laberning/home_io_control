/// @file heater_weather_poll_test.cpp
/// @brief HeaterController: a towel dryer's weather display (registers 0x0149, 0x0150 and 0x0151) is read at a poll
/// only where the YAML declares its entity, shows what the dryer holds (a forecast of -1 degrees included), and shows
/// no state for a missed, empty or repeated answer, while two registers that really hold the same byte keep both
/// (issue #285, decisions_registers.h, ADR 0104).

#include "heater_controller.h"
#include "decisions_registers.h"
#include "proto_device_readings.h"
#include "proto_heating.h"

#include "heater_controller_fixture.h"
#include "heater_controller_helpers.h"
#include "log_capture.h"
#include "reading_store.h"

#include <algorithm>
#include <optional>
#include <vector>

using namespace esphome::home_io_control;
using namespace heater_controller_test;

namespace {

constexpr uint8_t CONDITION_REGISTER = 0x49;
constexpr uint8_t MINIMUM_REGISTER = 0x50;
constexpr uint8_t MAXIMUM_REGISTER = 0x51;
constexpr uint8_t ROOM_TEMPERATURE_REGISTER = 0x15;
constexpr uint8_t WORKING_RATE_REGISTER = 0x26;

/// A towel dryer whose boot reads are done, so a poll is its recurring registers and the asked ones.
IoDevice *make_settled_towel_dryer(HeaterControllerFixture &fx) {
  IoDevice *dev = make_towel_dryer(fx);
  dev->model_checked = true;
  test::store_reading(*dev, DeviceReading::MAX_SETPOINT, 28.0F);
  return dev;
}

/// The three entities of the weather display are declared.
void declare_the_display(HeaterControllerFixture &fx) {
  for (const DeviceReading reading : {DeviceReading::WEATHER_CONDITION, DeviceReading::WEATHER_MIN_TEMPERATURE,
                                      DeviceReading::WEATHER_MAX_TEMPERATURE})
    fx.controller.enable_device_reading("ABC123", reading);
}

/// The answers of a towel dryer's five core registers, each different from the one before it.
void queue_core_registers(HeaterControllerFixture &fx) {
  queue_read_reply(fx, ROOM_TEMPERATURE_REGISTER, {0x1B, 0x08});
  queue_read_reply(fx, 0x03, {0xC3, 0x00});
  queue_read_reply(fx, DRYER_MODE, {0x01});
  queue_read_reply(fx, DRYER_TIMED_RUN, {0x00});
  queue_read_reply(fx, WORKING_RATE_REGISTER, {0x05});
}

std::ptrdiff_t reads_of(const HeaterControllerFixture &fx, uint8_t reg) {
  const auto registers = sent_registers(fx);
  return std::count(registers.begin(), registers.end(), reg);
}

/// What a reading shows, nullopt for no state: -1 degrees is a value, so the wire helpers' -1 is not used.
std::optional<float> shown(const IoDevice &dev, DeviceReading reading) { return reading_value(dev, reading); }

std::ptrdiff_t log_lines_saying(const test::LogCapture &log, const char *fragment) {
  return std::count_if(log.lines().begin(), log.lines().end(), [fragment](const test::LogCapture::Line &line) {
    return line.text.find(fragment) != std::string::npos;
  });
}

}  // namespace

// === Declared or not ===

TEST(WeatherPoll, ADryerWhoseYamlDeclaresNoWeatherEntityNeverReadsTheThreeRegisters) {
  HeaterControllerFixture fx;
  IoDevice *dev = make_settled_towel_dryer(fx);
  queue_core_registers(fx);

  EXPECT_TRUE(fx.controller.poll("ABC123"));

  for (const uint8_t reg : {CONDITION_REGISTER, MINIMUM_REGISTER, MAXIMUM_REGISTER})
    EXPECT_EQ(reads_of(fx, reg), 0) << static_cast<int>(reg);
  EXPECT_FALSE(shown(*dev, DeviceReading::WEATHER_CONDITION).has_value());
  EXPECT_EQ(test::read_state(*dev, DeviceRegister::WEATHER_MIN_TEMPERATURE), test::ReadState::NOT_ASKED);
}

TEST(WeatherPoll, OnlyTheRegisterOfADeclaredEntityIsRead) {
  HeaterControllerFixture fx;
  IoDevice *dev = make_settled_towel_dryer(fx);
  fx.controller.enable_device_reading("ABC123", DeviceReading::WEATHER_MAX_TEMPERATURE);
  queue_core_registers(fx);
  queue_read_reply(fx, MAXIMUM_REGISTER, {0x0E});

  EXPECT_TRUE(fx.controller.poll("ABC123"));

  EXPECT_EQ(reads_of(fx, MAXIMUM_REGISTER), 1);
  EXPECT_EQ(reads_of(fx, MINIMUM_REGISTER), 0);
  EXPECT_EQ(reads_of(fx, CONDITION_REGISTER), 0);
  EXPECT_EQ(shown(*dev, DeviceReading::WEATHER_MAX_TEMPERATURE), std::optional<float>(14.0F));
}

TEST(WeatherPoll, ARadiatorRefusesTheEntitiesBecauseItHasNoWeatherDisplay) {
  HeaterControllerFixture fx;
  IoDevice *radiator = make_heater(fx);

  declare_the_display(fx);

  for (const DeviceRegister fn : {DeviceRegister::WEATHER_CONDITION, DeviceRegister::WEATHER_MIN_TEMPERATURE,
                                  DeviceRegister::WEATHER_MAX_TEMPERATURE})
    EXPECT_EQ(test::read_state(*radiator, fn), test::ReadState::NOT_ASKED) << device_register_name(fn);
}

// === The states ===

TEST(WeatherPoll, TheThreeRegistersAreReadAtEveryPollAfterTheCoreRegistersAndShowWhatTheDryerHolds) {
  HeaterControllerFixture fx;
  IoDevice *dev = make_settled_towel_dryer(fx);
  declare_the_display(fx);
  EXPECT_FALSE(shown(*dev, DeviceReading::WEATHER_MIN_TEMPERATURE).has_value()) << "no state before the first read";

  queue_core_registers(fx);
  queue_read_reply(fx, CONDITION_REGISTER, {0x04});
  queue_read_reply(fx, MINIMUM_REGISTER, {0xFD});
  queue_read_reply(fx, MAXIMUM_REGISTER, {0x0E});
  EXPECT_TRUE(fx.controller.poll("ABC123"));

  EXPECT_EQ(shown(*dev, DeviceReading::WEATHER_CONDITION), std::optional<float>(4.0F));
  EXPECT_EQ(shown(*dev, DeviceReading::WEATHER_MIN_TEMPERATURE), std::optional<float>(-3.0F));
  EXPECT_EQ(shown(*dev, DeviceReading::WEATHER_MAX_TEMPERATURE), std::optional<float>(14.0F));
  const auto registers = sent_registers(fx);
  ASSERT_GE(registers.size(), 8u);
  EXPECT_EQ(registers[5], CONDITION_REGISTER);
  EXPECT_EQ(registers[6], MINIMUM_REGISTER);
  EXPECT_EQ(registers[7], MAXIMUM_REGISTER);
}

TEST(WeatherPoll, AValueAnotherControllerWroteShowsAtTheNextPoll) {
  HeaterControllerFixture fx;
  IoDevice *dev = make_settled_towel_dryer(fx);
  fx.controller.enable_device_reading("ABC123", DeviceReading::WEATHER_MAX_TEMPERATURE);
  queue_core_registers(fx);
  queue_read_reply(fx, MAXIMUM_REGISTER, {0x0E});
  ASSERT_TRUE(fx.controller.poll("ABC123"));

  queue_core_registers(fx);
  queue_read_reply(fx, MAXIMUM_REGISTER, {0x05});  // the vendor's bridge has sent its own forecast
  EXPECT_TRUE(fx.controller.poll("ABC123"));

  EXPECT_EQ(shown(*dev, DeviceReading::WEATHER_MAX_TEMPERATURE), std::optional<float>(5.0F));
}

TEST(WeatherPoll, AForecastOfMinusOneDegreeIsAnAnswerAndShowsAsMinusOne) {
  HeaterControllerFixture fx;
  IoDevice *dev = make_settled_towel_dryer(fx);
  fx.controller.enable_device_reading("ABC123", DeviceReading::WEATHER_MIN_TEMPERATURE);
  queue_core_registers(fx);
  queue_read_reply(fx, MINIMUM_REGISTER, {0xFF});

  EXPECT_TRUE(fx.controller.poll("ABC123"));

  EXPECT_EQ(shown(*dev, DeviceReading::WEATHER_MIN_TEMPERATURE), std::optional<float>(-1.0F));
  EXPECT_EQ(test::read_state(*dev, DeviceRegister::WEATHER_MIN_TEMPERATURE), test::ReadState::ASKED);
}

TEST(WeatherPoll, ACodeAboveTwentyIsHeldAsReadAndTheRegisterIsReadAgainAtTheNextPoll) {
  HeaterControllerFixture fx;
  IoDevice *dev = make_settled_towel_dryer(fx);
  fx.controller.enable_device_reading("ABC123", DeviceReading::WEATHER_CONDITION);
  queue_core_registers(fx);
  queue_read_reply(fx, CONDITION_REGISTER, {0x04});
  ASSERT_TRUE(fx.controller.poll("ABC123"));

  queue_core_registers(fx);
  queue_read_reply(fx, CONDITION_REGISTER, {0x15});
  EXPECT_TRUE(fx.controller.poll("ABC123")) << "no failure of the link";

  EXPECT_EQ(shown(*dev, DeviceReading::WEATHER_CONDITION), std::optional<float>(21.0F))
      << "the code is a value without an icon; the select keeps the name it showed";
  EXPECT_EQ(test::read_state(*dev, DeviceRegister::WEATHER_CONDITION), test::ReadState::ASKED);

  // The next poll reads the register again and follows the dryer back to an icon.
  queue_core_registers(fx);
  queue_read_reply(fx, CONDITION_REGISTER, {0x06});
  EXPECT_TRUE(fx.controller.poll("ABC123"));
  EXPECT_EQ(shown(*dev, DeviceReading::WEATHER_CONDITION), std::optional<float>(6.0F));
}

TEST(WeatherPoll, ADryerThatAnswersOneRegisterWithoutAValueShowsNoStateForItAndIsNotAskedAgainThisBoot) {
  HeaterControllerFixture fx;
  IoDevice *dev = make_settled_towel_dryer(fx);
  declare_the_display(fx);
  test::LogCapture log(/*with_text=*/true);
  queue_core_registers(fx);
  queue_read_reply(fx, CONDITION_REGISTER, {0x04});
  queue_read_reply(fx, MINIMUM_REGISTER, {});
  queue_read_reply(fx, MAXIMUM_REGISTER, {0x0E});

  EXPECT_TRUE(fx.controller.poll("ABC123")) << "a missing register is no poll failure";

  EXPECT_FALSE(shown(*dev, DeviceReading::WEATHER_MIN_TEMPERATURE).has_value());
  EXPECT_EQ(test::read_state(*dev, DeviceRegister::WEATHER_MIN_TEMPERATURE), test::ReadState::ABSENT);
  EXPECT_EQ(shown(*dev, DeviceReading::WEATHER_CONDITION), std::optional<float>(4.0F));
  EXPECT_EQ(shown(*dev, DeviceReading::WEATHER_MAX_TEMPERATURE), std::optional<float>(14.0F));
  EXPECT_EQ(log_lines_saying(log, "reports no value for"), 1);

  queue_core_registers(fx);
  queue_read_reply(fx, CONDITION_REGISTER, {0x04});
  queue_read_reply(fx, MAXIMUM_REGISTER, {0x0E});
  EXPECT_TRUE(fx.controller.poll("ABC123"));
  EXPECT_EQ(reads_of(fx, MINIMUM_REGISTER), 1) << "not asked again until the next boot";
}

TEST(WeatherPoll, ADryerThatAnswersWithThePreviousRepliesBytesShowsNoStateNotACopiedForecast) {
  HeaterControllerFixture fx;
  IoDevice *dev = make_settled_towel_dryer(fx);
  fx.controller.enable_device_reading("ABC123", DeviceReading::WEATHER_MIN_TEMPERATURE);
  test::LogCapture log(/*with_text=*/true);
  queue_core_registers(fx);
  // A dryer without the display answers the minimum with the bytes of the register read before it (the working rate,
  // 05). The control is the setpoint, the last register proven with an answer of another length, and the dryer
  // answers the minimum asked again with the control's bytes: a copy.
  queue_read_reply(fx, MINIMUM_REGISTER, {0x05});
  queue_read_reply(fx, 0x03, {0xC3, 0x00});
  queue_read_reply(fx, MINIMUM_REGISTER, {0xC3, 0x00});

  EXPECT_TRUE(fx.controller.poll("ABC123")) << "a repeat is no failure of the link";

  EXPECT_FALSE(shown(*dev, DeviceReading::WEATHER_MIN_TEMPERATURE).has_value()) << "a copied 05 is not a forecast";
  EXPECT_EQ(test::read_state(*dev, DeviceRegister::WEATHER_MIN_TEMPERATURE), test::ReadState::ABSENT);
  EXPECT_EQ(log_lines_saying(log, "repeats the previous answer"), 1);
}

TEST(WeatherPoll, TwoRegistersThatReallyHoldTheSameByteAreBothKept) {
  HeaterControllerFixture fx;
  IoDevice *dev = make_settled_towel_dryer(fx);
  fx.controller.enable_device_reading("ABC123", DeviceReading::WEATHER_CONDITION);
  fx.controller.enable_device_reading("ABC123", DeviceReading::WEATHER_MIN_TEMPERATURE);
  queue_core_registers(fx);
  // The reporter's dryer held 06 in the icon code and 06 in the minimum, read one after the other (issue #285). The
  // second 06 is the bytes of the reply before it, so the setpoint (the last register proven with an answer of
  // another length) is read as control and the minimum asked again: it keeps its 06, which is its own.
  queue_read_reply(fx, CONDITION_REGISTER, {0x06});
  queue_read_reply(fx, MINIMUM_REGISTER, {0x06});
  queue_read_reply(fx, 0x03, {0xC3, 0x00});
  queue_read_reply(fx, MINIMUM_REGISTER, {0x06});

  EXPECT_TRUE(fx.controller.poll("ABC123"));

  EXPECT_EQ(shown(*dev, DeviceReading::WEATHER_CONDITION), std::optional<float>(6.0F));
  EXPECT_EQ(shown(*dev, DeviceReading::WEATHER_MIN_TEMPERATURE), std::optional<float>(6.0F)) << "both are kept";
  EXPECT_EQ(test::read_state(*dev, DeviceRegister::WEATHER_MIN_TEMPERATURE), test::ReadState::ASKED);
  EXPECT_EQ(reads_of(fx, MINIMUM_REGISTER), 2) << "the answer and the second answer";
}
