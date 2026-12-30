/// @file water_heater_heating_slots_test.cpp
/// @brief HeaterController: the heating slots of a heat-pump water heater (register 0x000B) are read at the poll when
/// an entry declared them, shown only when valid, written together after a read, and read back (ADR 0168). The
/// operating range (register 0x000A) is a named reading whose write waits for its first read.

#include "device_dhw.h"
#include "device_heating_slots.h"
#include "device_model.h"
#include "device_readings.h"
#include "heater_controller.h"

#include "heater_controller_fixture.h"
#include "heater_controller_helpers.h"
#include "log_capture.h"
#include "reading_store.h"

#include <algorithm>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

using namespace esphome::home_io_control;
using namespace heater_controller_test;

namespace {

constexpr uint8_t ONE_TRY = 1;
constexpr uint8_t RANGE_REGISTER = 0x0A;

constexpr HeatingSlots HELD{.first = {.start = {22, 0}, .end = {10, 0}}, .second = {.start = {16, 0}, .end = {18, 0}}};
const std::vector<uint8_t> HELD_BYTES = {0x16, 0x00, 0x0A, 0x00, 0x10, 0x00, 0x12, 0x00};

/// A new value as a person would type it: 23:00 to 11:00 and 15:00 to 17:00.
constexpr HeatingSlots NEW_SLOTS{.first = {.start = {23, 0}, .end = {11, 0}},
                                 .second = {.start = {15, 0}, .end = {17, 0}}};
const std::vector<uint8_t> NEW_BYTES = {0x17, 0x00, 0x0B, 0x00, 0x0F, 0x00, 0x11, 0x00};

/// The heater's answer to a read of a register of family 0x00, as the water heater registers are.
void queue_water_read(HeaterControllerFixture &fx, uint8_t register_low, const std::vector<uint8_t> &value) {
  std::vector<uint8_t> payload = {0x0C, 0x60, DHW_REGISTER_HIGH_BYTE, register_low};
  payload.insert(payload.end(), value.begin(), value.end());
  fx.queue_register_ack(payload);
}

void queue_slots_read(HeaterControllerFixture &fx, const std::vector<uint8_t> &value) {
  queue_water_read(fx, DHW_HEATING_SLOTS_REGISTER, value);
}

void queue_slots_write_ack(HeaterControllerFixture &fx) {
  fx.queue_register_ack({0x0C, 0x61, DHW_REGISTER_HIGH_BYTE, DHW_HEATING_SLOTS_REGISTER});
}

/// A water heater of one model.
IoDevice *make_model(HeaterControllerFixture &fx, DeviceModel model) {
  DeviceConfig config;
  config.type = DeviceType::DOMESTIC_HOT_WATER;
  config.model = model;
  config.entity_class = DeviceCapabilityClass::WATER_HEATER;
  return fx.add_device(config);
}

/// A Calypso whose entry declared the slots.
IoDevice *make_slots_calypso(HeaterControllerFixture &fx) {
  IoDevice *dev = make_water_heater(fx);
  fx.controller.enable_heating_slots("ABC123");
  return dev;
}

size_t frames_to(const HeaterControllerFixture &fx, uint8_t register_low, uint8_t direction) {
  size_t count = 0;
  for (const auto &tx : fx.radio.get_sent_data())
    if (tx.at(11) == DHW_REGISTER_HIGH_BYTE && sent_register(tx) == register_low && tx.at(10) == direction)
      ++count;
  return count;
}

size_t slot_reads(const HeaterControllerFixture &fx) {
  return frames_to(fx, DHW_HEATING_SLOTS_REGISTER, PRIVATE_REGISTER_DIRECTION_GET);
}
size_t slot_writes(const HeaterControllerFixture &fx) {
  return frames_to(fx, DHW_HEATING_SLOTS_REGISTER, PRIVATE_REGISTER_DIRECTION_SET);
}

size_t lines_saying(const test::LogCapture &log, char level, const char *fragment) {
  return static_cast<size_t>(
      std::count_if(log.lines().begin(), log.lines().end(), [level, fragment](const test::LogCapture::Line &line) {
        return line.level == level && line.text.find(fragment) != std::string::npos;
      }));
}

struct Written {
  std::vector<HeaterWriteStepResult> step_results;
  HeaterWriteReportKind last{HeaterWriteReportKind::DROPPED};
};

Written write_slots(HeaterControllerFixture &fx, const HeatingSlots &slots) {
  Written written;
  fx.controller.run_write({"ABC123", {{.target = slots, .read_back = true}}}, [&written](const HeaterWriteReport &r) {
    written.last = r.kind;
    if (r.kind == HeaterWriteReportKind::STEP)
      written.step_results.push_back(r.result);
  });
  return written;
}

}  // namespace

// === Capability ===

TEST(WaterHeaterHeatingSlots, TheHeatPumpKindsHaveTheHeatingProgramAndTheElectricOneDoesNot) {
  const auto has_program = [](DeviceModel model) {
    HeaterControllerFixture fx;
    return has_feature(make_model(fx, model)->features, DeviceFeature::HOT_WATER_HEATING_PROGRAM);
  };
  EXPECT_TRUE(has_program(DeviceModel::NONE));
  EXPECT_TRUE(has_program(DeviceModel::CALYPSO_SPLIT));
  EXPECT_TRUE(has_program(DeviceModel::EXPLORER_V4));
  EXPECT_FALSE(has_program(DeviceModel::ELECTRIC_WATER_HEATER));
}

// === The read at the poll ===

TEST(WaterHeaterHeatingSlots, AHeaterWhoseEntryDidNotDeclareSlotsIsNeverAskedForThem) {
  HeaterControllerFixture fx;
  make_water_heater(fx);
  fx.controller.poll_heating_slots("ABC123", ONE_TRY);
  EXPECT_TRUE(fx.radio.get_sent_data().empty());
}

TEST(WaterHeaterHeatingSlots, ADeclaredHeaterIsReadAtThePollAndTheSlotsAreStored) {
  HeaterControllerFixture fx;
  IoDevice *dev = make_slots_calypso(fx);
  queue_slots_read(fx, HELD_BYTES);

  fx.controller.poll_heating_slots("ABC123", ONE_TRY);

  EXPECT_EQ(slot_reads(fx), 1U);
  ASSERT_TRUE(dev->heating_slots.has_value());
  EXPECT_EQ(*dev->heating_slots, HELD);
}

TEST(WaterHeaterHeatingSlots, AnAnswerWithTheHeldSlotsIsCountedAndAnnounced) {
  HeaterControllerFixture fx;
  IoDevice *dev = make_slots_calypso(fx);
  dev->heating_slots = HELD;
  size_t announced = 0;  // with the read counted; the exchange itself announces its link health before that
  uint8_t reads_before = 0;
  fx.registry.subscribe(
      [&](const std::string &, const IoDevice &d) { announced += d.heating_slots_reads != reads_before ? 1 : 0; });
  queue_slots_read(fx, HELD_BYTES);

  fx.controller.poll_heating_slots("ABC123", ONE_TRY);

  EXPECT_EQ(dev->heating_slots_reads, 1) << "an entity that waits for this read needs it (ADR 0179)";
  EXPECT_EQ(announced, 1U);

  dev->optimistic_state = false;
  reads_before = dev->heating_slots_reads;
  queue_slots_read(fx, HELD_BYTES);
  fx.controller.poll_heating_slots("ABC123", ONE_TRY);
  EXPECT_EQ(announced, 1U) << "with the option off nothing waits, so an unchanged answer is not announced";
}

TEST(WaterHeaterHeatingSlots, TheElectricHeaterIsNeverAskedAndNeverWritten) {
  HeaterControllerFixture fx;
  IoDevice *dev = make_model(fx, DeviceModel::ELECTRIC_WATER_HEATER);
  fx.controller.enable_heating_slots("ABC123");
  fx.controller.poll_heating_slots("ABC123", ONE_TRY);
  dev->heating_slots = HELD;
  EXPECT_EQ(write_slots(fx, NEW_SLOTS).step_results,
            (std::vector<HeaterWriteStepResult>{HeaterWriteStepResult::NOT_SENT}));
  EXPECT_TRUE(fx.radio.get_sent_data().empty());
}

TEST(WaterHeaterHeatingSlots, AMissedReadKeepsWhatTheHeaterAnsweredBefore) {
  HeaterControllerFixture fx;
  IoDevice *dev = make_slots_calypso(fx);
  dev->heating_slots = HELD;

  fx.controller.poll_heating_slots("ABC123", ONE_TRY);  // no reply

  EXPECT_EQ(dev->heating_slots, std::optional<HeatingSlots>(HELD));
}

TEST(WaterHeaterHeatingSlots, AnEmptyAnswerAfterAValidOneClearsTheSlotsAndEndsTheWriting) {
  HeaterControllerFixture fx;
  IoDevice *dev = make_slots_calypso(fx);
  dev->heating_slots = HELD;
  queue_slots_read(fx, {});

  fx.controller.poll_heating_slots("ABC123", ONE_TRY);

  EXPECT_FALSE(dev->heating_slots.has_value());
  EXPECT_EQ(dev->heating_slots_reads, 1) << "an answer, and the last one: the register is not asked again";
  EXPECT_EQ(write_slots(fx, NEW_SLOTS).step_results,
            (std::vector<HeaterWriteStepResult>{HeaterWriteStepResult::NOT_SENT}));
  EXPECT_EQ(slot_writes(fx), 0U);
}

TEST(WaterHeaterHeatingSlots, AnEmptyAnswerIsLoggedOnceAndNotAskedAgain) {
  test::LogCapture log(/*with_text=*/true);
  HeaterControllerFixture fx;
  IoDevice *dev = make_slots_calypso(fx);
  queue_slots_read(fx, {});

  fx.controller.poll_heating_slots("ABC123", ONE_TRY);
  fx.controller.poll_heating_slots("ABC123", ONE_TRY);

  EXPECT_EQ(slot_reads(fx), 1U);
  EXPECT_FALSE(dev->heating_slots.has_value());
  EXPECT_EQ(lines_saying(log, 'I', "has no heating slots"), 1U);
}

TEST(WaterHeaterHeatingSlots, AnInvalidAnswerShowsNoTextWritesNothingAndWarnsOnce) {
  test::LogCapture log(/*with_text=*/true);
  HeaterControllerFixture fx;
  IoDevice *dev = make_slots_calypso(fx);
  dev->heating_slots = HELD;
  queue_slots_read(fx, {0x18, 0x00, 0x0A, 0x00, 0x10, 0x00, 0x12, 0x00});
  queue_slots_read(fx, {0x18, 0x00, 0x0A, 0x00, 0x10, 0x00, 0x12, 0x00});

  fx.controller.poll_heating_slots("ABC123", ONE_TRY);
  fx.controller.poll_heating_slots("ABC123", ONE_TRY);

  EXPECT_FALSE(dev->heating_slots.has_value()) << "what was held is cleared, so nothing is written over it";
  EXPECT_EQ(slot_reads(fx), 2U) << "asked again at every poll";
  EXPECT_EQ(lines_saying(log, 'W', "no time of day"), 1U);
  EXPECT_EQ(write_slots(fx, NEW_SLOTS).step_results,
            (std::vector<HeaterWriteStepResult>{HeaterWriteStepResult::NOT_SENT}));
  EXPECT_EQ(slot_writes(fx), 0U);
}

// === The write ===

TEST(WaterHeaterHeatingSlots, AWriteBeforeAValidReadIsNotSent) {
  HeaterControllerFixture fx;
  make_slots_calypso(fx);

  const Written written = write_slots(fx, NEW_SLOTS);

  EXPECT_EQ(written.step_results, (std::vector<HeaterWriteStepResult>{HeaterWriteStepResult::NOT_SENT}));
  EXPECT_TRUE(fx.radio.get_sent_data().empty());
}

TEST(WaterHeaterHeatingSlots, AWriteSendsBothSlotsInOneFrameAndIsReadBack) {
  HeaterControllerFixture fx;
  IoDevice *dev = make_slots_calypso(fx);
  dev->heating_slots = HELD;
  queue_slots_write_ack(fx);
  queue_slots_read(fx, NEW_BYTES);

  const Written written = write_slots(fx, NEW_SLOTS);

  ASSERT_EQ(fx.radio.get_sent_data().size(), 2U);
  EXPECT_EQ(sent_payload(fx.radio.get_sent_data()[0], 12),
            (std::vector<uint8_t>{0x0C, 0x61, 0x00, 0x0B, 0x17, 0x00, 0x0B, 0x00, 0x0F, 0x00, 0x11, 0x00}));
  EXPECT_EQ(sent_payload(fx.radio.get_sent_data()[1], 4), (std::vector<uint8_t>{0x0C, 0x60, 0x00, 0x0B}));
  EXPECT_EQ(written.step_results, (std::vector<HeaterWriteStepResult>{HeaterWriteStepResult::ACCEPTED}));
  EXPECT_EQ(written.last, HeaterWriteReportKind::DONE);
  ASSERT_TRUE(dev->heating_slots.has_value());
  EXPECT_EQ(*dev->heating_slots, NEW_SLOTS);
}

TEST(WaterHeaterHeatingSlots, TheReadBackDecidesWhatIsShownWhenTheHeaterKeptOtherSlots) {
  HeaterControllerFixture fx;
  IoDevice *dev = make_slots_calypso(fx);
  dev->heating_slots = HELD;
  queue_slots_write_ack(fx);
  queue_slots_read(fx, HELD_BYTES);

  write_slots(fx, NEW_SLOTS);

  ASSERT_TRUE(dev->heating_slots.has_value());
  EXPECT_EQ(*dev->heating_slots, HELD) << "the typed value is never shown, only what the heater reports";
}

TEST(WaterHeaterHeatingSlots, AWriteTheHeaterDoesNotAcknowledgeKeepsTheHeldSlots) {
  HeaterControllerFixture fx;
  IoDevice *dev = make_slots_calypso(fx);
  dev->heating_slots = HELD;

  const Written written = write_slots(fx, NEW_SLOTS);

  EXPECT_EQ(written.step_results, (std::vector<HeaterWriteStepResult>{HeaterWriteStepResult::NOT_ACKNOWLEDGED}));
  EXPECT_EQ(*dev->heating_slots, HELD);
}

TEST(WaterHeaterHeatingSlots, AnAcknowledgementOfAnotherRegisterIsNoAcknowledgement) {
  HeaterControllerFixture fx;
  IoDevice *dev = make_slots_calypso(fx);
  dev->heating_slots = HELD;
  fx.queue_register_ack({0x0C, 0x61, DHW_REGISTER_HIGH_BYTE, RANGE_REGISTER});

  const Written written = write_slots(fx, NEW_SLOTS);

  EXPECT_EQ(written.step_results, (std::vector<HeaterWriteStepResult>{HeaterWriteStepResult::NOT_ACKNOWLEDGED}));
}

TEST(WaterHeaterHeatingSlots, ASlotsValueTheLimitsRefuseIsNeverSent) {
  HeaterControllerFixture fx;
  IoDevice *dev = make_slots_calypso(fx);
  dev->heating_slots = HELD;
  HeatingSlots too_short = NEW_SLOTS;
  too_short.first.end = {1, 0};

  const Written written = write_slots(fx, too_short);

  EXPECT_EQ(written.step_results, (std::vector<HeaterWriteStepResult>{HeaterWriteStepResult::NOT_SENT}));
  EXPECT_TRUE(fx.radio.get_sent_data().empty());
}

TEST(WaterHeaterHeatingSlots, AFirstSlotOverTwelveHoursIsSentToACalypsoAndNotToASplit) {
  HeatingSlots thirteen_hours = NEW_SLOTS;
  thirteen_hours.first.end = {12, 0};
  thirteen_hours.second.end = thirteen_hours.second.start;
  const auto writes_to = [&thirteen_hours](DeviceModel model) {
    HeaterControllerFixture fx;
    make_model(fx, model)->heating_slots = HELD;
    queue_slots_write_ack(fx);
    write_slots(fx, thirteen_hours);
    return slot_writes(fx);
  };
  EXPECT_EQ(writes_to(DeviceModel::NONE), 1U);
  EXPECT_EQ(writes_to(DeviceModel::CALYPSO_SPLIT), 0U);
}

// === The operating range ===

TEST(WaterHeaterOperatingRange, TheRegisterHasFiveNamesAndRefusesAnyOtherNumber) {
  EXPECT_STREQ(dhw_operating_range_name(4), "around_the_clock");
  EXPECT_STREQ(dhw_operating_range_name(2), "element_off_peak");
  EXPECT_STREQ(dhw_operating_range_name(1), "time_slots");
  EXPECT_EQ(dhw_operating_range_code("around_the_clock"), std::optional<uint8_t>(4));
  EXPECT_EQ(dhw_operating_range_code("time_slots"), std::optional<uint8_t>(1));
  EXPECT_FALSE(dhw_operating_range_code("nonsense").has_value());
}

TEST(WaterHeaterOperatingRange, AWriteBeforeTheFirstReadIsNotSent) {
  HeaterControllerFixture fx;
  make_water_heater(fx);
  EXPECT_EQ(fx.controller.write_value("ABC123", DeviceReading::HOT_WATER_OPERATING_RANGE, 1.0F),
            HeaterWriteStepResult::NOT_SENT);
  EXPECT_TRUE(fx.radio.get_sent_data().empty());
}

TEST(WaterHeaterOperatingRange, AValueThatIsNoRangeIsKeptAsReadAndNotWrittenOver) {
  HeaterControllerFixture fx;
  IoDevice *dev = make_water_heater(fx);
  queue_water_read(fx, RANGE_REGISTER, {0x09});

  EXPECT_TRUE(fx.controller.read_heating_register("ABC123", DeviceRegister::DHW_OPERATING_RANGE, nullptr, ONE_TRY));

  EXPECT_FALSE(reading_absent(*dev, DeviceReading::HOT_WATER_OPERATING_RANGE)) << "asked again at the next poll";
  EXPECT_EQ(reading_value(*dev, DeviceReading::HOT_WATER_OPERATING_RANGE), std::optional<float>(9.0F));
  EXPECT_EQ(fx.controller.write_value("ABC123", DeviceReading::HOT_WATER_OPERATING_RANGE, 1.0F),
            HeaterWriteStepResult::NOT_SENT);
  EXPECT_EQ(frames_to(fx, RANGE_REGISTER, PRIVATE_REGISTER_DIRECTION_SET), 0U);
}

TEST(WaterHeaterOperatingRange, ACodeAboveTheFiveIsNeverWritten) {
  EXPECT_TRUE(heating_write_accepts(DeviceRegister::DHW_OPERATING_RANGE, 0.0F));
  EXPECT_TRUE(heating_write_accepts(DeviceRegister::DHW_OPERATING_RANGE, 4.0F));
  EXPECT_FALSE(heating_write_accepts(DeviceRegister::DHW_OPERATING_RANGE, 5.0F));
}

TEST(WaterHeaterOperatingRange, AWriteAfterARead) {
  HeaterControllerFixture fx;
  IoDevice *dev = make_water_heater(fx);
  test::store_reading(*dev, DeviceReading::HOT_WATER_OPERATING_RANGE, 4);
  fx.queue_register_ack({0x0C, 0x61, DHW_REGISTER_HIGH_BYTE, RANGE_REGISTER, 0x01});
  queue_water_read(fx, RANGE_REGISTER, {0x01});

  EXPECT_EQ(fx.controller.write_value("ABC123", DeviceReading::HOT_WATER_OPERATING_RANGE, 1.0F),
            HeaterWriteStepResult::ACCEPTED);
  EXPECT_EQ(sent_payload(fx.radio.get_sent_data().at(0), 5),
            (std::vector<uint8_t>{0x0C, 0x61, 0x00, RANGE_REGISTER, 0x01}));
}
