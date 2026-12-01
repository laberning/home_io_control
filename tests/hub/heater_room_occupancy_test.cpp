/// @file heater_room_occupancy_test.cpp
/// @brief HeaterController: a towel dryer's presence sensor (register 0x013F) is read at a poll only where the YAML
/// declares it, shows 0 and 1 from the first byte, and shows no state for a missed, empty or repeated answer.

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
constexpr uint8_t ENERGY_REGISTER = 0x16;
constexpr uint8_t ROOM_TEMPERATURE_REGISTER = 0x15;
constexpr uint8_t WORKING_RATE_REGISTER = 0x26;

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

/// The value the presence reading shows, -1 for no state.
int shown(const IoDevice &dev) { return test::wire_read(dev, DeviceReading::ROOM_OCCUPANCY); }

/// How often the log says a register repeats the previous answer or has no value.
std::ptrdiff_t log_lines_saying(const test::LogCapture &log, const char *fragment) {
  return std::count_if(log.lines().begin(), log.lines().end(), [fragment](const test::LogCapture::Line &line) {
    return line.text.find(fragment) != std::string::npos;
  });
}

}  // namespace

// === Declared or not ===

TEST(RoomOccupancy, ADryerWithoutTheSensorNeverReadsRegister0x3F) {
  HeaterControllerFixture fx;
  IoDevice *dev = make_settled_towel_dryer(fx);
  queue_core_registers(fx);

  EXPECT_TRUE(fx.controller.poll("ABC123"));

  EXPECT_EQ(reads_of(fx, ROOM_OCCUPANCY_REGISTER), 0);
  EXPECT_EQ(test::read_state(*dev, DeviceRegister::ROOM_OCCUPANCY), test::ReadState::NOT_ASKED);
  EXPECT_EQ(shown(*dev), -1);
}

TEST(RoomOccupancy, TheSensorIsRefusedOnARadiatorWhichHasItsOwnPresenceRegister) {
  HeaterControllerFixture fx;
  IoDevice *radiator = make_heater(fx);

  fx.controller.enable_device_reading("ABC123", DeviceReading::ROOM_OCCUPANCY);

  EXPECT_EQ(test::read_state(*radiator, DeviceRegister::ROOM_OCCUPANCY), test::ReadState::NOT_ASKED);
}

TEST(RoomOccupancy, TheDryersSensorLeavesTheRadiatorsPresenceReadingAlone) {
  HeaterControllerFixture fx;
  IoDevice *dev = make_settled_towel_dryer(fx);

  fx.controller.enable_device_reading("ABC123", DeviceReading::ROOM_OCCUPANCY);
  fx.controller.enable_device_reading("ABC123", DeviceReading::OCCUPANCY);

  EXPECT_EQ(test::read_state(*dev, DeviceRegister::ROOM_OCCUPANCY), test::ReadState::ASKED);
  EXPECT_EQ(test::read_state(*dev, DeviceRegister::PRESENCE), test::ReadState::NOT_ASKED) << "a dryer has no 0x0110";
}

// === The states ===

TEST(RoomOccupancy, AnEmptyRoomReadsOffAndSomeoneInTheRoomReadsOnFromTheFirstByte) {
  HeaterControllerFixture fx;
  IoDevice *dev = make_settled_towel_dryer(fx);
  fx.controller.enable_device_reading("ABC123", DeviceReading::ROOM_OCCUPANCY);
  EXPECT_EQ(shown(*dev), -1) << "no state before the first read";

  queue_core_registers(fx);
  queue_read_reply(fx, ROOM_OCCUPANCY_REGISTER, {0x00, 0x00});
  EXPECT_TRUE(fx.controller.poll("ABC123"));
  EXPECT_EQ(shown(*dev), 0);

  queue_core_registers(fx);
  queue_read_reply(fx, ROOM_OCCUPANCY_REGISTER, {0x01, 0x00});
  EXPECT_TRUE(fx.controller.poll("ABC123"));
  EXPECT_EQ(shown(*dev), 1);

  // The second byte is not read: its value changes nothing.
  queue_core_registers(fx);
  queue_read_reply(fx, ROOM_OCCUPANCY_REGISTER, {0x00, 0x07});
  EXPECT_TRUE(fx.controller.poll("ABC123"));
  EXPECT_EQ(shown(*dev), 0);
  EXPECT_EQ(test::read_state(*dev, DeviceRegister::ROOM_OCCUPANCY), test::ReadState::ASKED) << "read at every poll";
}

TEST(RoomOccupancy, TheSensorIsReadRightAfterTheCoreRegistersAtEveryPoll) {
  HeaterControllerFixture fx;
  make_settled_towel_dryer(fx);
  fx.controller.enable_device_reading("ABC123", DeviceReading::ROOM_OCCUPANCY);
  queue_core_registers(fx);
  queue_read_reply(fx, ROOM_OCCUPANCY_REGISTER, {0x00, 0x00});

  EXPECT_TRUE(fx.controller.poll("ABC123"));

  const auto registers = sent_registers(fx);
  ASSERT_GE(registers.size(), 6u);
  EXPECT_EQ(registers[5], ROOM_OCCUPANCY_REGISTER);
}

TEST(RoomOccupancy, AValueThatIsNeitherZeroNorOneIsNoState) {
  HeaterControllerFixture fx;
  IoDevice *dev = make_settled_towel_dryer(fx);
  fx.controller.enable_device_reading("ABC123", DeviceReading::ROOM_OCCUPANCY);
  queue_core_registers(fx);
  queue_read_reply(fx, ROOM_OCCUPANCY_REGISTER, {0x02, 0x00});

  EXPECT_TRUE(fx.controller.poll("ABC123"));

  EXPECT_EQ(shown(*dev), -1) << "a flag byte above 1 is not presence";
}

// === A missed, an empty and a repeated answer ===

TEST(RoomOccupancy, AMissedReadKeepsTheLastStateAndTheAskAndIsNoPollFailure) {
  HeaterControllerFixture fx;
  IoDevice *dev = make_settled_towel_dryer(fx);
  fx.controller.enable_device_reading("ABC123", DeviceReading::ROOM_OCCUPANCY);
  queue_core_registers(fx);
  queue_read_reply(fx, ROOM_OCCUPANCY_REGISTER, {0x01, 0x00});
  ASSERT_TRUE(fx.controller.poll("ABC123"));
  ASSERT_EQ(shown(*dev), 1);

  queue_core_registers(fx);  // no reply to the read of 0x3F

  EXPECT_TRUE(fx.controller.poll("ABC123"));
  EXPECT_EQ(shown(*dev), 1);
  EXPECT_EQ(test::read_state(*dev, DeviceRegister::ROOM_OCCUPANCY), test::ReadState::ASKED);
  EXPECT_TRUE(fx.backoffs.empty());
}

TEST(RoomOccupancy, ADryerThatAnswersWithoutAValueShowsNoStateAndIsNotAskedAgainThisBoot) {
  HeaterControllerFixture fx;
  IoDevice *dev = make_settled_towel_dryer(fx);
  fx.controller.enable_device_reading("ABC123", DeviceReading::ROOM_OCCUPANCY);
  test::LogCapture log(/*with_text=*/true);
  queue_core_registers(fx);
  queue_read_reply(fx, ROOM_OCCUPANCY_REGISTER, {});

  EXPECT_TRUE(fx.controller.poll("ABC123")) << "a missing register is no poll failure";

  EXPECT_EQ(shown(*dev), -1);
  EXPECT_EQ(test::read_state(*dev, DeviceRegister::ROOM_OCCUPANCY), test::ReadState::ABSENT);
  EXPECT_EQ(log_lines_saying(log, "reports no value for"), 1);

  queue_core_registers(fx);
  EXPECT_TRUE(fx.controller.poll("ABC123"));
  EXPECT_EQ(reads_of(fx, ROOM_OCCUPANCY_REGISTER), 1) << "not asked again until the next boot";
  EXPECT_EQ(log_lines_saying(log, "reports no value for"), 1) << "logged once";
}

TEST(RoomOccupancy, ADryerThatAnswersWithThePreviousRepliesBytesShowsNoStateNotPresence) {
  HeaterControllerFixture fx;
  IoDevice *dev = make_settled_towel_dryer(fx);
  fx.controller.enable_device_reading("ABC123", DeviceReading::ROOM_OCCUPANCY);
  fx.controller.enable_device_reading("ABC123", DeviceReading::ENERGY_TOTAL);
  test::LogCapture log(/*with_text=*/true);
  queue_core_registers(fx);
  // The energy total (0x16) answers 01 00, and a dryer without the sensor answers 0x3F with the same two bytes: read
  // as a value that is presence. The control read (the working rate, the register last proven with other bytes) and
  // the second answer show that it follows the control.
  queue_read_reply(fx, ENERGY_REGISTER, {0x01, 0x00});
  queue_read_reply(fx, ROOM_OCCUPANCY_REGISTER, {0x01, 0x00});
  queue_read_reply(fx, WORKING_RATE_REGISTER, {0x05});
  queue_read_reply(fx, ROOM_OCCUPANCY_REGISTER, {0x05});

  EXPECT_TRUE(fx.controller.poll("ABC123")) << "a repeat is no failure of the link";

  EXPECT_EQ(shown(*dev), -1) << "a copied 01 is not presence";
  EXPECT_EQ(test::read_state(*dev, DeviceRegister::ROOM_OCCUPANCY), test::ReadState::ABSENT);
  EXPECT_EQ(log_lines_saying(log, "repeats the previous answer"), 1);

  const size_t sent_before = fx.radio.get_sent_data().size();
  queue_core_registers(fx);
  queue_read_reply(fx, ENERGY_REGISTER, {0x01, 0x00});
  EXPECT_TRUE(fx.controller.poll("ABC123"));
  const auto registers = sent_registers(fx);
  EXPECT_EQ(std::count(registers.begin() + static_cast<std::ptrdiff_t>(sent_before), registers.end(),
                       ROOM_OCCUPANCY_REGISTER),
            0)
      << "not asked again until the next boot";
}

TEST(RoomOccupancy, ARealEmptyRoomThatEqualsTheReplyBeforeItIsSettledByTheControlAndShowsOff) {
  HeaterControllerFixture fx;
  IoDevice *dev = make_settled_towel_dryer(fx);
  fx.controller.enable_device_reading("ABC123", DeviceReading::ROOM_OCCUPANCY);
  fx.controller.enable_device_reading("ABC123", DeviceReading::ENERGY_TOTAL);
  queue_core_registers(fx);
  // The energy total reads 0 kWh (00 00), and so does the empty room: the same bytes as the read before it. The
  // control read returns, and the second answer stays 00 00: the dryer's own value.
  queue_read_reply(fx, ENERGY_REGISTER, {0x00, 0x00});
  queue_read_reply(fx, ROOM_OCCUPANCY_REGISTER, {0x00, 0x00});
  queue_read_reply(fx, WORKING_RATE_REGISTER, {0x05});
  queue_read_reply(fx, ROOM_OCCUPANCY_REGISTER, {0x00, 0x00});

  EXPECT_TRUE(fx.controller.poll("ABC123"));

  EXPECT_EQ(shown(*dev), 0) << "off, because the dryer said so twice";
  EXPECT_EQ(test::read_state(*dev, DeviceRegister::ROOM_OCCUPANCY), test::ReadState::ASKED);
  EXPECT_EQ(reads_of(fx, ROOM_OCCUPANCY_REGISTER), 2) << "the answer and the second answer";

  // The register is proven now: the same bytes at the next poll cost no control read.
  const size_t sent_before = fx.radio.get_sent_data().size();
  queue_core_registers(fx);
  queue_read_reply(fx, ENERGY_REGISTER, {0x00, 0x00});
  queue_read_reply(fx, ROOM_OCCUPANCY_REGISTER, {0x00, 0x00});
  EXPECT_TRUE(fx.controller.poll("ABC123"));
  EXPECT_EQ(shown(*dev), 0);
  const auto registers = sent_registers(fx);
  EXPECT_EQ(std::count(registers.begin() + static_cast<std::ptrdiff_t>(sent_before), registers.end(),
                       ROOM_OCCUPANCY_REGISTER),
            1);
}
