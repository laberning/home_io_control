/// @file heater_register_repeat_test.cpp
/// @brief HeaterController: a register value counts once it is shown not to repeat the heater's previous answer
/// (decisions_registers.h, ADR 0104), through the reads of the poll, the temperature in force and the model check.

#include "heater_controller.h"
#include "decisions_registers.h"
#include "proto_heating.h"
#include "proto_private_registers.h"

#include "corpus_test_helpers.h"
#include "heater_controller_fixture.h"
#include "heater_controller_helpers.h"
#include "log_capture.h"

#include <algorithm>
#include <cmath>
#include <vector>

using namespace esphome::home_io_control;
using namespace heater_controller_test;

namespace {

using Bytes = std::vector<uint8_t>;

constexpr uint8_t ONE_TRY = 1;  ///< A read that is not answered costs one frame, so a script stays short.

/// Queue the heater's answers to the reads of the registers `regs`, in order, each with its value bytes.
void queue_answers(HeaterControllerFixture &fx, const std::vector<std::pair<uint8_t, Bytes>> &answers) {
  for (const auto &[reg, value] : answers)
    queue_read_reply(fx, reg, value);
}

/// Read one register of the radiator the way a poll does.
bool read(HeaterControllerFixture &fx, DeviceRegister fn) {
  return fx.controller.read_heating_register("ABC123", fn, nullptr, ONE_TRY);
}

/// The value bytes a stored register reading shows as a whole number, -1 when none is stored.
int stored(const IoDevice &dev, DeviceRegister fn) { return test::wire_read(dev, fn); }

/// A heater with a night light whose boot reads are done, so a poll is its recurring registers only.
IoDevice *make_settled_heater_with_light(HeaterControllerFixture &fx) {
  IoDevice *dev = make_heater(fx);
  test::set_kind(*dev, DeviceType::ELECTRICAL_HEATER, 1, DeviceModel::HEATER_WITH_LIGHT);
  dev->model_checked = true;
  test::store_reading(*dev, DeviceReading::MAX_SETPOINT, 28.0F);
  return dev;
}

/// A radiator whose boot reads are done.
IoDevice *make_settled_radiator(HeaterControllerFixture &fx) {
  IoDevice *dev = make_heater(fx);
  dev->model_checked = true;
  test::store_reading(*dev, DeviceReading::MAX_SETPOINT, 28.0F);
  return dev;
}

/// How often the sent frames read one register.
std::ptrdiff_t reads_of(const HeaterControllerFixture &fx, uint8_t reg) {
  const auto registers = sent_registers(fx);
  return std::count(registers.begin(), registers.end(), reg);
}

}  // namespace

// === The judge: reads of single registers ===

TEST(RegisterRepeat, AnAnswerThatDiffersFromTheReplyBeforeItIsStoredWithoutAnExtraExchange) {
  HeaterControllerFixture fx;
  const IoDevice *dev = make_settled_radiator(fx);
  queue_answers(fx, {{0x15, {0x1B, 0x08}}, {0x03, {0xC3, 0x00}}, {0x00, {0x02}}});

  EXPECT_TRUE(read(fx, DeviceRegister::ROOM_TEMPERATURE));
  EXPECT_TRUE(read(fx, DeviceRegister::COMFORT_SETPOINT));
  EXPECT_TRUE(read(fx, DeviceRegister::OPERATING_MODE));

  EXPECT_EQ(sent_registers(fx), (std::vector<uint8_t>{0x15, 0x03, 0x00})) << "one frame for each read";
  EXPECT_EQ(stored(*dev, DeviceRegister::OPERATING_MODE), 2);
}

TEST(RegisterRepeat, AnAnswerThatFollowedTheControlIsARepeatAndStoresNothing) {
  HeaterControllerFixture fx;
  const IoDevice *dev = make_settled_radiator(fx);
  // The regulator state (02) is read, then the mode answers 02 as well: a copy, or a heater in programme mode.
  queue_answers(fx, {{0x15, {0x1B, 0x08}}, {0x17, {0x02}}, {0x00, {0x02}}});
  ASSERT_TRUE(read(fx, DeviceRegister::ROOM_TEMPERATURE));
  ASSERT_TRUE(read(fx, DeviceRegister::REGULATOR_STATE));
  // The control read gets the room temperature, and the mode asked again answers what the control did.
  queue_answers(fx, {{0x15, {0x1B, 0x08}}, {0x00, {0x1B, 0x08}}});

  EXPECT_FALSE(read(fx, DeviceRegister::OPERATING_MODE));

  EXPECT_EQ(sent_registers(fx), (std::vector<uint8_t>{0x15, 0x17, 0x00, 0x15, 0x00}))
      << "the mode, the control (the room temperature), the mode again";
  EXPECT_EQ(stored(*dev, DeviceRegister::OPERATING_MODE), -1) << "a repeat is no reading";
}

TEST(RegisterRepeat, AnAnswerThatKeptItsBytesAfterTheControlIsARealValueAndIsStored) {
  HeaterControllerFixture fx;
  const IoDevice *dev = make_settled_radiator(fx);
  queue_answers(fx, {{0x15, {0x1B, 0x08}}, {0x17, {0x02}}, {0x00, {0x02}}});
  ASSERT_TRUE(read(fx, DeviceRegister::ROOM_TEMPERATURE));
  ASSERT_TRUE(read(fx, DeviceRegister::REGULATOR_STATE));
  queue_answers(fx, {{0x15, {0x1B, 0x08}}, {0x00, {0x02}}});

  EXPECT_TRUE(read(fx, DeviceRegister::OPERATING_MODE));

  EXPECT_EQ(sent_registers(fx), (std::vector<uint8_t>{0x15, 0x17, 0x00, 0x15, 0x00}));
  EXPECT_EQ(stored(*dev, DeviceRegister::OPERATING_MODE), 2)
      << "a real value that equals the one before it still counts";
}

TEST(RegisterRepeat, TheControlIsARegisterOfAnotherLengthEvenWhenAOneByteRegisterWasProvenLater) {
  HeaterControllerFixture fx;
  const IoDevice *dev = make_settled_radiator(fx);
  // Proven in this order: the room temperature (two bytes), the regulator state (02), the window sensor (01).
  queue_answers(fx, {{0x15, {0x1B, 0x08}}, {0x17, {0x02}}, {0x0E, {0x01}}, {0x06, {0x01}}});
  ASSERT_TRUE(read(fx, DeviceRegister::ROOM_TEMPERATURE));
  ASSERT_TRUE(read(fx, DeviceRegister::REGULATOR_STATE));
  ASSERT_TRUE(read(fx, DeviceRegister::WINDOW_OPEN));
  // The detection setting answers the window's 01. Between the two asks it really changes to 00: with the regulator
  // state as control that could not be told from a copy had it changed to 02; the room temperature leaves no doubt.
  queue_answers(fx, {{0x15, {0x1B, 0x08}}, {0x06, {0x00}}});

  EXPECT_FALSE(read(fx, DeviceRegister::OPEN_WINDOW_DETECTION)) << "neither answer is stored yet";

  EXPECT_EQ(sent_registers(fx), (std::vector<uint8_t>{0x15, 0x17, 0x0E, 0x06, 0x15, 0x06}))
      << "the control is the room temperature, not the regulator state proven after it";
  EXPECT_FALSE(reading_absent(*dev, DeviceReading::OPEN_WINDOW_DETECTION))
      << "a value that changed between the asks is no repeat: the next poll asks again";
}

TEST(RegisterRepeat, WithNoProvenRegisterOfAnotherLengthOneOfOtherBytesIsTheControl) {
  HeaterControllerFixture fx;
  const IoDevice *dev = make_settled_radiator(fx);
  queue_answers(fx, {{0x0E, {0x01}}, {0x17, {0x02}}, {0x00, {0x02}}});
  ASSERT_TRUE(read(fx, DeviceRegister::WINDOW_OPEN));
  ASSERT_TRUE(read(fx, DeviceRegister::REGULATOR_STATE));
  queue_answers(fx, {{0x0E, {0x01}}, {0x00, {0x02}}});

  EXPECT_TRUE(read(fx, DeviceRegister::OPERATING_MODE));

  EXPECT_EQ(sent_registers(fx), (std::vector<uint8_t>{0x0E, 0x17, 0x00, 0x0E, 0x00}));
  EXPECT_EQ(stored(*dev, DeviceRegister::OPERATING_MODE), 2);
}

TEST(RegisterRepeat, AProvenRegisterIsNotCheckedAgainInThisBoot) {
  HeaterControllerFixture fx;
  make_settled_radiator(fx);
  queue_answers(fx, {{0x15, {0x1B, 0x08}}, {0x17, {0x02}}, {0x00, {0x02}}});
  ASSERT_TRUE(read(fx, DeviceRegister::ROOM_TEMPERATURE));
  ASSERT_TRUE(read(fx, DeviceRegister::REGULATOR_STATE));
  queue_answers(fx, {{0x15, {0x1B, 0x08}}, {0x00, {0x02}}});
  ASSERT_TRUE(read(fx, DeviceRegister::OPERATING_MODE));
  const size_t sent_before = fx.radio.get_sent_data().size();

  // The mode answers 02 again, right after the regulator state answered 02 again: no exchange but the reads.
  queue_answers(fx, {{0x17, {0x02}}, {0x00, {0x02}}});
  EXPECT_TRUE(read(fx, DeviceRegister::REGULATOR_STATE));
  EXPECT_TRUE(read(fx, DeviceRegister::OPERATING_MODE));

  EXPECT_EQ(fx.radio.get_sent_data().size() - sent_before, 2u);
}

TEST(RegisterRepeat, AMissedControlStoresNothingAndTheNextReadSettlesIt) {
  HeaterControllerFixture fx;
  const IoDevice *dev = make_settled_radiator(fx);
  queue_answers(fx, {{0x15, {0x1B, 0x08}}, {0x17, {0x02}}, {0x00, {0x02}}});
  ASSERT_TRUE(read(fx, DeviceRegister::ROOM_TEMPERATURE));
  ASSERT_TRUE(read(fx, DeviceRegister::REGULATOR_STATE));

  // The control read is not answered.
  EXPECT_FALSE(read(fx, DeviceRegister::OPERATING_MODE));
  EXPECT_EQ(sent_registers(fx), (std::vector<uint8_t>{0x15, 0x17, 0x00, 0x15}));
  EXPECT_EQ(stored(*dev, DeviceRegister::OPERATING_MODE), -1) << "nothing is stored while the answer is unsettled";

  // The next read of the register starts again with the answer, the control and the second answer.
  queue_answers(fx, {{0x00, {0x02}}, {0x15, {0x1B, 0x08}}, {0x00, {0x02}}});
  EXPECT_TRUE(read(fx, DeviceRegister::OPERATING_MODE));
  EXPECT_EQ(stored(*dev, DeviceRegister::OPERATING_MODE), 2);
}

TEST(RegisterRepeat, AMissedSecondAnswerStoresNothing) {
  HeaterControllerFixture fx;
  const IoDevice *dev = make_settled_radiator(fx);
  queue_answers(fx, {{0x15, {0x1B, 0x08}}, {0x17, {0x02}}, {0x00, {0x02}}, {0x15, {0x1B, 0x08}}});
  ASSERT_TRUE(read(fx, DeviceRegister::ROOM_TEMPERATURE));
  ASSERT_TRUE(read(fx, DeviceRegister::REGULATOR_STATE));

  EXPECT_FALSE(read(fx, DeviceRegister::OPERATING_MODE));  // the second answer never comes

  EXPECT_EQ(sent_registers(fx), (std::vector<uint8_t>{0x15, 0x17, 0x00, 0x15, 0x00}));
  EXPECT_EQ(stored(*dev, DeviceRegister::OPERATING_MODE), -1);
}

TEST(RegisterRepeat, WithNoProvenRegisterOfOtherBytesTheAnswerIsUnsettledAtNoCost) {
  HeaterControllerFixture fx;
  const IoDevice *dev = make_settled_radiator(fx);
  queue_answers(fx, {{0x17, {0x02}}, {0x00, {0x02}}});
  ASSERT_TRUE(read(fx, DeviceRegister::REGULATOR_STATE));

  EXPECT_FALSE(read(fx, DeviceRegister::OPERATING_MODE));

  EXPECT_EQ(sent_registers(fx), (std::vector<uint8_t>{0x17, 0x00})) << "no register could control it: no extra read";
  EXPECT_EQ(stored(*dev, DeviceRegister::OPERATING_MODE), -1);
}

TEST(RegisterRepeat, TheReadBackOfAWrittenRegisterIsNotJudged) {
  HeaterControllerFixture fx;
  const IoDevice *dev = make_settled_radiator(fx);
  queue_answers(fx, {{0x17, {0x01}}});
  ASSERT_TRUE(read(fx, DeviceRegister::REGULATOR_STATE));
  // The mode is written to 01 and reads back 01: the bytes of the read before it, and no reason to doubt them.
  fx.queue_register_ack({0x0C, 0x61, 0x01, 0x00, 0x01, 0x00});
  queue_answers(fx, {{0x00, {0x01}}});

  EXPECT_EQ(fx.controller.send_heating_command("ABC123", DeviceRegister::OPERATING_MODE, 1.0F),
            HeaterWriteStepResult::ACCEPTED);
  EXPECT_TRUE(fx.controller.read_heating_register("ABC123", DeviceRegister::OPERATING_MODE, nullptr, ONE_TRY,
                                                  ReadJudging::READ_BACK));

  EXPECT_EQ(sent_registers(fx), (std::vector<uint8_t>{0x17, 0x00, 0x00}));
  EXPECT_EQ(stored(*dev, DeviceRegister::OPERATING_MODE), 1);
}

TEST(RegisterRepeat, TheAdelisClockRepeatOnTheRegisterAfterItIsFoundThroughTheControl) {
  // Register 0x0110 answered the eight clock bytes of the 0x010F read before it (corpus capture
  // atlantic_adelis_probe_register_01_sweep); on a heater that asks for the presence (register 0x0110) it is found.
  HeaterControllerFixture fx;
  IoDevice *dev = make_settled_heater_with_light(fx);
  fx.controller.enable_device_reading("ABC123", DeviceReading::OCCUPANCY);
  queue_answers(fx, {{0x15, {0x1B, 0x08}}});
  ASSERT_TRUE(read(fx, DeviceRegister::ROOM_TEMPERATURE));
  fx.queue_register_ack(corpus_test::payload_of_capture(corpus::atlantic_adelis_probe_register_01_sweep_frame47_bytes));
  IoFrame clock;
  ASSERT_TRUE(fx.controller.read_private_register("ABC123", 0x01, 0x0F, "clock", clock, ONE_TRY));
  fx.queue_register_ack(corpus_test::payload_of_capture(corpus::atlantic_adelis_probe_register_01_sweep_frame48_bytes));
  queue_answers(fx, {{0x15, {0x1B, 0x08}}, {0x10, {0x1B, 0x08}}});

  EXPECT_FALSE(read(fx, DeviceRegister::PRESENCE));

  EXPECT_EQ(sent_registers(fx), (std::vector<uint8_t>{0x15, 0x0F, 0x10, 0x15, 0x10}));
  EXPECT_EQ(stored(*dev, DeviceRegister::PRESENCE), -1);
}

// === The callers ===

namespace {

/// The replies of one poll of a heater with a light up to the night light, the answers distinct from each other.
void queue_light_heater_core(HeaterControllerFixture &fx) {
  queue_answers(fx, {{0x15, {0x1B, 0x08}},
                     {0x03, {0xC3, 0x00}},
                     {0x00, {0x01}},
                     {0x17, {0x02}},
                     {0x0E, {0x00}},
                     {0x06, {0x01}},
                     {0x44, {0x00}},
                     {0x42, {0x00, 0x00}}});
}

}  // namespace

TEST(RegisterRepeat, ARepeatedReadingIsMarkedAbsentForTheBootAndLoggedOnce) {
  HeaterControllerFixture fx;
  IoDevice *dev = make_settled_heater_with_light(fx);
  fx.controller.enable_device_reading("ABC123", DeviceReading::OCCUPANCY);
  fx.controller.enable_device_reading("ABC123", DeviceReading::OCCUPANCY_DETECTION);
  test::LogCapture log(/*with_text=*/true);
  queue_light_heater_core(fx);
  // The presence answers the bytes of the night light brightness read before it; the control (the night light) and
  // the second answer show it follows the control. The detection setting then answers a value of its own.
  queue_answers(fx, {{0x10, {0x00, 0x00}}, {0x44, {0x00}}, {0x10, {0x00}}, {0x01, {0x01}}});

  EXPECT_TRUE(fx.controller.poll("ABC123"));

  EXPECT_EQ(test::read_state(*dev, DeviceRegister::PRESENCE), test::ReadState::ABSENT);
  EXPECT_EQ(stored(*dev, DeviceRegister::PRESENCE), -1);
  EXPECT_EQ(stored(*dev, DeviceRegister::OCCUPANCY_DETECTION), 1) << "the register after it is judged on its own";
  const auto repeats = std::count_if(log.lines().begin(), log.lines().end(), [](const test::LogCapture::Line &line) {
    return line.text.find("repeats the previous answer") != std::string::npos;
  });
  EXPECT_EQ(repeats, 1);

  // The next poll does not ask for the presence again, and every register is proven: no control reads.
  const size_t sent_before = fx.radio.get_sent_data().size();
  queue_light_heater_core(fx);
  queue_answers(fx, {{0x01, {0x01}}});
  EXPECT_TRUE(fx.controller.poll("ABC123"));
  EXPECT_EQ(fx.radio.get_sent_data().size() - sent_before, 9u);
  const auto registers = sent_registers(fx);
  EXPECT_EQ(std::count(registers.begin() + static_cast<std::ptrdiff_t>(sent_before), registers.end(), 0x10), 0);
}

TEST(RegisterRepeat, ARealReadingThatEqualsTheOneBeforeItIsStoredAndNotCheckedAtTheNextPoll) {
  HeaterControllerFixture fx;
  IoDevice *dev = make_settled_heater_with_light(fx);
  fx.controller.enable_device_reading("ABC123", DeviceReading::OCCUPANCY);
  queue_light_heater_core(fx);
  // The presence answers 00 00 like the night light brightness before it; the control returns and the answer stays.
  queue_answers(fx, {{0x10, {0x00, 0x00}}, {0x44, {0x00}}, {0x10, {0x00, 0x00}}});

  EXPECT_TRUE(fx.controller.poll("ABC123"));
  EXPECT_EQ(test::read_state(*dev, DeviceRegister::PRESENCE), test::ReadState::ASKED);
  EXPECT_EQ(stored(*dev, DeviceRegister::PRESENCE), 0);
  EXPECT_EQ(reads_of(fx, 0x10), 2) << "the answer and the second answer";

  const size_t sent_before = fx.radio.get_sent_data().size();
  queue_light_heater_core(fx);
  queue_answers(fx, {{0x10, {0x00, 0x00}}});
  EXPECT_TRUE(fx.controller.poll("ABC123"));
  EXPECT_EQ(fx.radio.get_sent_data().size() - sent_before, 9u) << "eight registers and the presence, no control read";
}

TEST(RegisterRepeat, AnEqualAnswerNoProvenRegisterCanControlIsNoPollFailureAndIsAskedAgain) {
  HeaterControllerFixture fx;
  const IoDevice *dev = make_settled_radiator(fx);
  // The setpoint answers the bytes of the room temperature, and nothing else has been proven yet.
  queue_answers(
      fx, {{0x15, {0x1B, 0x08}}, {0x03, {0x1B, 0x08}}, {0x00, {0x01}}, {0x17, {0x02}}, {0x0E, {0x00}}, {0x06, {0x01}}});

  EXPECT_TRUE(fx.controller.poll("ABC123")) << "an unsettled answer is no failure of the link";

  EXPECT_EQ(sent_registers(fx), (std::vector<uint8_t>{0x15, 0x03, 0x00, 0x17, 0x0E, 0x06}));
  EXPECT_FALSE(test::has_reading(*dev, DeviceRegister::COMFORT_SETPOINT));
  EXPECT_TRUE(fx.backoffs.empty());

  queue_answers(
      fx, {{0x15, {0x1B, 0x08}}, {0x03, {0xC3, 0x00}}, {0x00, {0x01}}, {0x17, {0x02}}, {0x0E, {0x00}}, {0x06, {0x01}}});
  EXPECT_TRUE(fx.controller.poll("ABC123"));
  EXPECT_FLOAT_EQ(test::number_read(*dev, DeviceRegister::COMFORT_SETPOINT), 19.5F) << "asked again at the next poll";
}

TEST(RegisterRepeat, ARepeatedTemperatureInForceMarksTheHeaterWithoutItAndIsNotReadAgain) {
  HeaterControllerFixture fx;
  const IoDevice *dev = make_settled_radiator(fx);
  // In its programme, the window state answers two bytes and the register after the core registers repeats them.
  queue_answers(fx, {{0x15, {0x1B, 0x08}},
                     {0x03, {0xC3, 0x00}},
                     {0x00, {0x02}},
                     {0x17, {0x01}},
                     {0x0E, {0x00, 0x00}},
                     {RADIATOR_IN_FORCE, {0x00, 0x00}},
                     {0x17, {0x01}},
                     {RADIATOR_IN_FORCE, {0x01}},
                     {0x06, {0x00}}});

  EXPECT_TRUE(fx.controller.poll("ABC123"));

  EXPECT_EQ(sent_registers(fx), (std::vector<uint8_t>{0x15, 0x03, 0x00, 0x17, 0x0E, 0x2A, 0x17, 0x2A, 0x06}))
      << "the register, the control (the regulator state), the register again";
  EXPECT_EQ(test::in_force_of(*dev), InForceSupport::ABSENT);
  EXPECT_FALSE(test::has_reading(*dev, DeviceRegister::TEMPERATURE_IN_FORCE));

  const size_t sent_before = fx.radio.get_sent_data().size();
  queue_answers(fx, {{0x15, {0x1B, 0x08}},
                     {0x03, {0xC3, 0x00}},
                     {0x00, {0x02}},
                     {0x17, {0x01}},
                     {0x0E, {0x00, 0x00}},
                     {0x06, {0x00}}});
  EXPECT_TRUE(fx.controller.poll("ABC123"));
  EXPECT_EQ(reads_of(fx, RADIATOR_IN_FORCE), 2) << "not asked again until the next boot";
  EXPECT_EQ(fx.radio.get_sent_data().size() - sent_before, 6u);
}

TEST(RegisterRepeat, ACopiedTowelModeIsNoProofOfATowelDryer) {
  HeaterControllerFixture fx;
  IoDevice *dev = make_heater(fx);
  test::LogCapture log(/*with_text=*/true);
  queue_answers(fx, {{0x15, {0x1B, 0x08}}});
  ASSERT_TRUE(read(fx, DeviceRegister::ROOM_TEMPERATURE));
  // The radiator answers the mode register with the bytes of the name read before it.
  queue_answers(
      fx, {{0x19, {'R', 'A', 'D'}}, {DRYER_MODE, {'R', 'A', 'D'}}, {0x15, {0x1B, 0x08}}, {DRYER_MODE, {0x1B, 0x08}}});

  fx.controller.check_heater_model("ABC123", ONE_TRY);

  EXPECT_TRUE(dev->model_checked) << "both reads were answered and the control settled the mode";
  const bool says_towel_dryer = std::any_of(log.lines().begin(), log.lines().end(), [](const auto &line) {
    return line.text.find("looks like a towel dryer") != std::string::npos;
  });
  EXPECT_FALSE(says_towel_dryer) << "the copy is no towel-dryer mode";
}

TEST(RegisterRepeat, ATowelModeTheControlCannotSettleLeavesTheModelCheckForTheNextRun) {
  HeaterControllerFixture fx;
  IoDevice *dev = make_heater(fx);
  queue_answers(fx, {{0x19, {'R', 'A', 'D'}}, {DRYER_MODE, {'R', 'A', 'D'}}});

  fx.controller.check_heater_model("ABC123", ONE_TRY);

  EXPECT_FALSE(dev->model_checked) << "no proven register can control the answer yet";
  EXPECT_EQ(sent_registers(fx), (std::vector<uint8_t>{0x19, DRYER_MODE}));
}
