/// @file heater_room_sensors_test.cpp
/// @brief HeaterController: a towel dryer's room sensors (register 0x0140: light level, humidity, temperature) are
/// read once at a poll where the YAML declares at least one of them, show the three values together, and show no state
/// for a dryer without the sensors (the fixed pattern of a Thermor Allure 3 G, a missed, an empty or a repeated
/// answer).

#include "heater_controller.h"
#include "decisions_registers.h"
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

constexpr uint8_t ROOM_OCCUPANCY_REGISTER = 0x3F;
constexpr uint8_t ROOM_SENSORS_REGISTER = 0x40;
constexpr uint8_t ENERGY_REGISTER = 0x16;
constexpr uint8_t ROOM_TEMPERATURE_REGISTER = 0x15;
constexpr uint8_t WORKING_RATE_REGISTER = 0x26;

/// A Symphonik's push of issue #263: nobody, light 10, 37.7 %, 22.1 degrees.
const std::vector<uint8_t> SENSORS_ANSWER = {0x00, 0x0A, 0x00, 0x79, 0x01, 0xDD, 0x00};
/// What a dryer without the sensors answers (issue #285).
const std::vector<uint8_t> NO_SENSORS_ANSWER = {0x00, 0x00, 0x00, 0xE8, 0x03, 0x00, 0x00};

/// A towel dryer whose boot reads are done, so a poll is its recurring registers and the asked ones.
IoDevice *make_settled_towel_dryer(HeaterControllerFixture &fx) {
  IoDevice *dev = make_towel_dryer(fx);
  dev->model_checked = true;
  test::store_reading(*dev, DeviceReading::MAX_SETPOINT, 28.0F);
  return dev;
}

/// The answers of a towel dryer's five core registers, each different from the one before it.
void queue_core_registers(HeaterControllerFixture &fx) {
  queue_read_reply(fx, ROOM_TEMPERATURE_REGISTER, {0x1B, 0x08});
  queue_read_reply(fx, 0x03, {0xC3, 0x00});
  queue_read_reply(fx, DRYER_MODE, {0x01});
  queue_read_reply(fx, DRYER_TIMED_RUN, {0x00});
  queue_read_reply(fx, WORKING_RATE_REGISTER, {0x05});
}

/// How often the sent frames read one register.
std::ptrdiff_t reads_of(const HeaterControllerFixture &fx, uint8_t reg) {
  const auto registers = sent_registers(fx);
  return std::count(registers.begin(), registers.end(), reg);
}

/// How often the log says a register repeats the previous answer or has no value.
std::ptrdiff_t log_lines_saying(const test::LogCapture &log, const char *fragment) {
  return std::count_if(log.lines().begin(), log.lines().end(), [fragment](const test::LogCapture::Line &line) {
    return line.text.find(fragment) != std::string::npos;
  });
}

/// Ask for all three readings, as a climate entry that declares `humidity:`, `room_temperature:` and `light_level:`.
void declare_all_three(HeaterControllerFixture &fx) {
  for (const DeviceReading reading :
       {DeviceReading::ROOM_HUMIDITY, DeviceReading::ROOM_SENSOR_TEMPERATURE, DeviceReading::ROOM_LIGHT_LEVEL})
    fx.controller.enable_device_reading("ABC123", reading);
}

/// Whether none of the three readings holds a value.
bool shows_no_state(const IoDevice &dev) {
  return !reading_value(dev, DeviceReading::ROOM_HUMIDITY) &&
         !reading_value(dev, DeviceReading::ROOM_SENSOR_TEMPERATURE) &&
         !reading_value(dev, DeviceReading::ROOM_LIGHT_LEVEL);
}

}  // namespace

// === Declared or not ===

TEST(RoomSensors, ADryerWithoutADeclaredSensorNeverReadsRegister0x40) {
  HeaterControllerFixture fx;
  IoDevice *dev = make_settled_towel_dryer(fx);
  queue_core_registers(fx);

  EXPECT_TRUE(fx.controller.poll("ABC123"));

  EXPECT_EQ(reads_of(fx, ROOM_SENSORS_REGISTER), 0);
  EXPECT_EQ(test::read_state(*dev, DeviceRegister::ROOM_SENSORS), test::ReadState::NOT_ASKED);
  EXPECT_TRUE(shows_no_state(*dev));
}

TEST(RoomSensors, TheThreeSensorsAreOneReadAtEveryPollHoweverManyAreDeclared) {
  HeaterControllerFixture fx;
  IoDevice *dev = make_settled_towel_dryer(fx);
  declare_all_three(fx);
  queue_core_registers(fx);
  queue_read_reply(fx, ROOM_SENSORS_REGISTER, SENSORS_ANSWER);

  EXPECT_TRUE(fx.controller.poll("ABC123"));

  EXPECT_EQ(reads_of(fx, ROOM_SENSORS_REGISTER), 1) << "three entities, one read";
  EXPECT_FLOAT_EQ(*reading_value(*dev, DeviceReading::ROOM_LIGHT_LEVEL), 10.0F);
  EXPECT_FLOAT_EQ(*reading_value(*dev, DeviceReading::ROOM_HUMIDITY), 37.7F);
  EXPECT_FLOAT_EQ(*reading_value(*dev, DeviceReading::ROOM_SENSOR_TEMPERATURE), 22.1F);

  queue_core_registers(fx);
  queue_read_reply(fx, ROOM_SENSORS_REGISTER, {0x01, 0x01, 0x00, 0x7C, 0x01, 0xDA, 0x00});
  const size_t sent_before = fx.radio.get_sent_data().size();
  EXPECT_TRUE(fx.controller.poll("ABC123"));
  const auto registers = sent_registers(fx);
  EXPECT_EQ(
      std::count(registers.begin() + static_cast<std::ptrdiff_t>(sent_before), registers.end(), ROOM_SENSORS_REGISTER),
      1)
      << "read at every poll";
  EXPECT_FLOAT_EQ(*reading_value(*dev, DeviceReading::ROOM_HUMIDITY), 38.0F) << "the new value replaces the old";
  EXPECT_FLOAT_EQ(*reading_value(*dev, DeviceReading::ROOM_SENSOR_TEMPERATURE), 21.8F);
}

TEST(RoomSensors, OneDeclaredSensorIsEnoughToReadTheRegister) {
  HeaterControllerFixture fx;
  IoDevice *dev = make_settled_towel_dryer(fx);
  fx.controller.enable_device_reading("ABC123", DeviceReading::ROOM_HUMIDITY);
  queue_core_registers(fx);
  queue_read_reply(fx, ROOM_SENSORS_REGISTER, SENSORS_ANSWER);

  EXPECT_TRUE(fx.controller.poll("ABC123"));

  EXPECT_EQ(reads_of(fx, ROOM_SENSORS_REGISTER), 1);
  EXPECT_FLOAT_EQ(*reading_value(*dev, DeviceReading::ROOM_HUMIDITY), 37.7F);
}

TEST(RoomSensors, TheSensorsAreRefusedOnARadiatorWhichHasNone) {
  HeaterControllerFixture fx;
  IoDevice *radiator = make_heater(fx);

  fx.controller.enable_device_reading("ABC123", DeviceReading::ROOM_HUMIDITY);

  EXPECT_EQ(test::read_state(*radiator, DeviceRegister::ROOM_SENSORS), test::ReadState::NOT_ASKED);
}

// === A dryer without the sensors ===

TEST(RoomSensors, ADryerThatAnswersTheNoSensorsPatternShowsNoStateAndIsNotAskedAgainThisBoot) {
  HeaterControllerFixture fx;
  IoDevice *dev = make_settled_towel_dryer(fx);
  declare_all_three(fx);
  test::LogCapture log(/*with_text=*/true);
  queue_core_registers(fx);
  queue_read_reply(fx, ROOM_SENSORS_REGISTER, NO_SENSORS_ANSWER);

  EXPECT_TRUE(fx.controller.poll("ABC123")) << "a dryer without the sensors is no poll failure";

  EXPECT_TRUE(shows_no_state(*dev)) << "not 100.0 %, 0 degrees";
  EXPECT_EQ(test::read_state(*dev, DeviceRegister::ROOM_SENSORS), test::ReadState::ABSENT);
  EXPECT_EQ(log_lines_saying(log, "reports no value for"), 1);

  queue_core_registers(fx);
  EXPECT_TRUE(fx.controller.poll("ABC123"));
  EXPECT_EQ(reads_of(fx, ROOM_SENSORS_REGISTER), 1) << "not asked again until the next boot";
  EXPECT_EQ(log_lines_saying(log, "reports no value for"), 1) << "logged once";
}

TEST(RoomSensors, ADryerThatAnswersEmptyShowsNoState) {
  HeaterControllerFixture fx;
  IoDevice *dev = make_settled_towel_dryer(fx);
  declare_all_three(fx);
  queue_core_registers(fx);
  queue_read_reply(fx, ROOM_SENSORS_REGISTER, {});

  EXPECT_TRUE(fx.controller.poll("ABC123"));

  EXPECT_TRUE(shows_no_state(*dev));
  EXPECT_EQ(test::read_state(*dev, DeviceRegister::ROOM_SENSORS), test::ReadState::ABSENT);
}

TEST(RoomSensors, ADryerThatTurnsIntoTheNoSensorsPatternDropsTheValuesItShowed) {
  HeaterControllerFixture fx;
  IoDevice *dev = make_settled_towel_dryer(fx);
  declare_all_three(fx);
  queue_core_registers(fx);
  queue_read_reply(fx, ROOM_SENSORS_REGISTER, SENSORS_ANSWER);
  ASSERT_TRUE(fx.controller.poll("ABC123"));
  ASSERT_FALSE(shows_no_state(*dev));

  queue_core_registers(fx);
  queue_read_reply(fx, ROOM_SENSORS_REGISTER, NO_SENSORS_ANSWER);
  EXPECT_TRUE(fx.controller.poll("ABC123"));

  EXPECT_TRUE(shows_no_state(*dev));
}

TEST(RoomSensors, ADryerThatAnswersWithThePreviousRepliesBytesShowsNoState) {
  HeaterControllerFixture fx;
  IoDevice *dev = make_settled_towel_dryer(fx);
  declare_all_three(fx);
  fx.controller.enable_device_reading("ABC123", DeviceReading::ENERGY_TOTAL);
  test::LogCapture log(/*with_text=*/true);
  queue_core_registers(fx);
  // The energy total answers 7 bytes here only to make the copy exact: a dryer without the sensors answers 0x40 with
  // the bytes of the read before it. The control read (the working rate) and the second answer show that it follows it.
  queue_read_reply(fx, ENERGY_REGISTER, SENSORS_ANSWER);
  queue_read_reply(fx, ROOM_SENSORS_REGISTER, SENSORS_ANSWER);
  queue_read_reply(fx, WORKING_RATE_REGISTER, {0x05});
  queue_read_reply(fx, ROOM_SENSORS_REGISTER, {0x05});

  EXPECT_TRUE(fx.controller.poll("ABC123")) << "a repeat is no failure of the link";

  EXPECT_TRUE(shows_no_state(*dev)) << "a copied answer is not a measurement";
  EXPECT_EQ(test::read_state(*dev, DeviceRegister::ROOM_SENSORS), test::ReadState::ABSENT);
  EXPECT_EQ(log_lines_saying(log, "repeats the previous answer"), 1);
}

TEST(RoomSensors, ADryerThatCopiesThePresenceAnswerReadJustBeforeShowsNoStateOnTheSensorsAndKeepsThePresence) {
  // The realistic copy: with `occupancy:` declared too, register 0x3F is read right before 0x40, and a dryer without
  // the room sensors answers 0x40 with its two bytes. The judge (ADR 0104) reads a control and asks again.
  HeaterControllerFixture fx;
  IoDevice *dev = make_settled_towel_dryer(fx);
  declare_all_three(fx);
  fx.controller.enable_device_reading("ABC123", DeviceReading::ROOM_OCCUPANCY);
  test::LogCapture log(/*with_text=*/true);
  queue_core_registers(fx);
  queue_read_reply(fx, ROOM_OCCUPANCY_REGISTER, {0x01, 0x00});
  queue_read_reply(fx, ROOM_SENSORS_REGISTER, {0x01, 0x00});
  queue_read_reply(fx, WORKING_RATE_REGISTER, {0x05});
  queue_read_reply(fx, ROOM_SENSORS_REGISTER, {0x05});

  EXPECT_TRUE(fx.controller.poll("ABC123"));

  EXPECT_TRUE(shows_no_state(*dev));
  EXPECT_EQ(test::read_state(*dev, DeviceRegister::ROOM_SENSORS), test::ReadState::ABSENT);
  EXPECT_EQ(log_lines_saying(log, "repeats the previous answer"), 1);
  EXPECT_FLOAT_EQ(*reading_value(*dev, DeviceReading::ROOM_OCCUPANCY), 1.0F) << "the presence is its own register";
}

TEST(RoomSensors, AMissedReadKeepsTheLastValuesAndTheAskAndIsNoPollFailure) {
  HeaterControllerFixture fx;
  IoDevice *dev = make_settled_towel_dryer(fx);
  declare_all_three(fx);
  queue_core_registers(fx);
  queue_read_reply(fx, ROOM_SENSORS_REGISTER, SENSORS_ANSWER);
  ASSERT_TRUE(fx.controller.poll("ABC123"));

  queue_core_registers(fx);  // no reply to the read of 0x40

  EXPECT_TRUE(fx.controller.poll("ABC123"));
  EXPECT_FLOAT_EQ(*reading_value(*dev, DeviceReading::ROOM_HUMIDITY), 37.7F);
  EXPECT_EQ(test::read_state(*dev, DeviceRegister::ROOM_SENSORS), test::ReadState::ASKED);
  EXPECT_TRUE(fx.backoffs.empty());
}
