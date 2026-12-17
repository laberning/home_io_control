/// @file heater_controller_dhw_test.cpp
/// @brief HeaterController: the water heater's writes and reads (HeaterControllerFixture).

#include "heater_controller.h"
#include "payload_frame.h"
#include "reading_store.h"
#include "water_heater_values.h"
#include "decisions_status.h"
#include "proto_codecs.h"
#include "proto_commands.h"
#include "device_readings.h"
#include "device_dhw.h"
#include "proto_frame.h"
#include "device_heating.h"
#include "device_heating_profiles.h"
#include "proto_private_registers.h"

#include "heater_controller_fixture.h"
#include "heater_controller_helpers.h"

#include <array>
#include <cmath>
#include <functional>
#include <variant>
#include <vector>

using namespace esphome::home_io_control;
using namespace heater_controller_test;

// === Water heater ===

TEST(HeaterController, ATargetOutsideTheHeatersRangeIsNeverSent) {
  HeaterControllerFixture fx;
  make_water_heater(fx);
  EXPECT_EQ(fx.controller.write_value("ABC123", DeviceReading::HOT_WATER_TARGET, 19.5F),
            HeaterWriteStepResult::NOT_SENT);
  EXPECT_EQ(fx.controller.write_value("ABC123", DeviceReading::HOT_WATER_TARGET, 62.5F),
            HeaterWriteStepResult::NOT_SENT);
  EXPECT_EQ(fx.controller.write_value("ABC123", DeviceReading::HOT_WATER_TARGET, NAN), HeaterWriteStepResult::NOT_SENT);
  EXPECT_TRUE(fx.radio.get_sent_data().empty());
  EXPECT_TRUE(fx.executes.empty());
}

TEST(HeaterController, TheTargetIsAMainParameterOnlyExecuteThroughTheBareOperation) {
  HeaterControllerFixture fx;
  const IoDevice *dev = make_water_heater(fx);

  EXPECT_EQ(fx.controller.write_value("ABC123", DeviceReading::HOT_WATER_TARGET, 54.0F),
            HeaterWriteStepResult::ACCEPTED);

  ASSERT_EQ(fx.executes.size(), 1u);
  EXPECT_EQ(fx.executes[0].action, "hot water target");
  EXPECT_EQ(fx.executes[0].rejection_profile, "water heater");
  EXPECT_EQ(fx.executes[0].kind, HeaterExecuteKind::TRY) << "a water heater never moves: no overlay to roll back";
  ASSERT_TRUE(fx.executes[0].built);
  IoFrame expected;
  ASSERT_TRUE(create_execute_heating_main_parameter(expected, fx.node_id, dev->node_id, false, 0xA1E8));
  uint8_t expected_raw[64];
  uint8_t got_raw[64];
  const uint8_t expected_len = serialize(expected, expected_raw, sizeof(expected_raw));
  const uint8_t got_len = serialize(fx.executes[0].request, got_raw, sizeof(got_raw));
  EXPECT_EQ(std::vector<uint8_t>(got_raw, got_raw + got_len),
            std::vector<uint8_t>(expected_raw, expected_raw + expected_len));
  ASSERT_EQ(fx.timers.size(), 1u);
  EXPECT_EQ(fx.timers[0].id, decisions::heating_poll_timer_id(dev->node_id));
  EXPECT_EQ(fx.timers[0].delay_ms, HEATING_POST_WRITE_POLL_DELAY_MS) << "the heating state is read again soon";
}

TEST(HeaterController, TheTargetIsReadBackByTheStatusReadOfItsRowAndAMissedReadDoesNotFailTheWrite) {
  HeaterControllerFixture fx;
  make_water_heater(fx);

  EXPECT_EQ(fx.controller.write_value("ABC123", DeviceReading::HOT_WATER_TARGET, 54.0F),
            HeaterWriteStepResult::ACCEPTED);
  ASSERT_EQ(fx.status_reads.size(), 1u) << "the row's read side is the status reply";
  EXPECT_EQ(fx.status_reads[0].request.data[0], PRIVATE_STATUS_MP_FP);

  HeaterControllerFixture missed;
  make_water_heater(missed);
  missed.status_read_result = false;
  EXPECT_EQ(missed.controller.write_value("ABC123", DeviceReading::HOT_WATER_TARGET, 54.0F),
            HeaterWriteStepResult::ACCEPTED)
      << "the write was accepted";
}

TEST(HeaterController, AValueWriteOfAReadingWithNoWriteSideIsRefusedWithoutAFrame) {
  HeaterControllerFixture fx;
  make_water_heater(fx);
  EXPECT_EQ(fx.controller.write_value("ABC123", DeviceReading::HOT_WATER_ENERGY, 1.0F),
            HeaterWriteStepResult::NOT_SENT);
  EXPECT_TRUE(fx.radio.get_sent_data().empty());
  EXPECT_TRUE(fx.executes.empty());
}

TEST(HeaterController, AValueWriteToADeviceThatIsNoWaterHeaterIsRefusedWithoutAFrame) {
  HeaterControllerFixture fx;
  make_cover(fx);
  EXPECT_EQ(fx.controller.write_value("ABC123", DeviceReading::HOT_WATER_TARGET, 54.0F),
            HeaterWriteStepResult::NOT_SENT);
  EXPECT_FALSE(write_water_heater_mode(fx.controller, "ABC123", DhwMode::AUTO));
  EXPECT_TRUE(fx.radio.get_sent_data().empty());
  EXPECT_TRUE(fx.executes.empty());
}

TEST(HeaterController, ABadModeValueIsJudgedByTheRegistersRuleBeforeAnyFrame) {
  HeaterControllerFixture fx;
  make_water_heater(fx);
  EXPECT_EQ(fx.controller.write_value("ABC123", DeviceReading::HOT_WATER_MODE, 3.0F), HeaterWriteStepResult::NOT_SENT);
  EXPECT_TRUE(fx.radio.get_sent_data().empty());
}

TEST(HeaterController, TheCardRangeOfAWaterHeaterIsTheRangeOfItsTargetRow) {
  HeaterControllerFixture fx;
  const IoDevice *dev = make_water_heater(fx);
  const HeatingCardRange range = fx.controller.water_heater_target_range("ABC123");
  const HeatingCardRange row_range = device_temperature_range(*dev);
  EXPECT_FLOAT_EQ(range.min_c, row_range.min_c);
  EXPECT_FLOAT_EQ(range.max_c, row_range.max_c);
  EXPECT_FLOAT_EQ(range.max_c, DHW_TARGET_MAX_C) << "the Calypso's row";
  EXPECT_TRUE(std::isnan(fx.controller.water_heater_target_range("FFFFFF").min_c)) << "an unknown device has none";
}

namespace {

/// The bytes of the target EXECUTE a heater with this main parameter is sent.
std::vector<uint8_t> target_execute_bytes(const HeaterControllerFixture &fx, const IoDevice &dev,
                                          uint16_t main_parameter) {
  IoFrame expected;
  EXPECT_TRUE(create_execute_heating_main_parameter(expected, fx.node_id, dev.node_id, false, main_parameter));
  uint8_t raw[64];
  return std::vector<uint8_t>(raw, raw + serialize(expected, raw, sizeof(raw)));
}

/// The bytes of the request the fixture saw as its `index`-th EXECUTE.
std::vector<uint8_t> sent_execute_bytes(const HeaterControllerFixture &fx, size_t index) {
  uint8_t raw[64];
  return std::vector<uint8_t>(raw, raw + serialize(fx.executes.at(index).request, raw, sizeof(raw)));
}

}  // namespace

TEST(HeaterController, ACalypsoSplitTargetIsSentAsTheMainParameterOfTheNearestOfItsThreeSteps) {
  // The heater's three steps (issue #308): 50, 52 and 55 C are ADEA, B982 and C800; a value between two is rounded
  // here, halfway between 52 and 55 to the higher one.
  const struct {
    float asked;
    uint16_t main_parameter;
  } cases[] = {{50.0F, 0xADEA}, {52.0F, 0xB982}, {55.0F, 0xC800}, {51.0F, 0xB982},
               {50.4F, 0xADEA}, {53.4F, 0xB982}, {53.5F, 0xC800}, {54.0F, 0xC800}};
  for (const auto &c : cases) {
    HeaterControllerFixture fx;
    const IoDevice *dev = make_calypso_split(fx);
    EXPECT_EQ(fx.controller.write_value("ABC123", DeviceReading::HOT_WATER_TARGET, c.asked),
              HeaterWriteStepResult::ACCEPTED)
        << c.asked;
    ASSERT_EQ(fx.executes.size(), 1u) << c.asked;
    EXPECT_EQ(sent_execute_bytes(fx, 0), target_execute_bytes(fx, *dev, c.main_parameter)) << c.asked;
    ASSERT_EQ(fx.status_reads.size(), 1u) << "the target is read back by the status read";
  }
}

TEST(HeaterController, ACalypsoSplitTargetOutsideItsStepsIsNeverSent) {
  HeaterControllerFixture fx;
  make_calypso_split(fx);
  for (const float asked : {49.9F, 55.1F, 20.0F, 62.0F, static_cast<float>(NAN)})
    EXPECT_EQ(fx.controller.write_value("ABC123", DeviceReading::HOT_WATER_TARGET, asked),
              HeaterWriteStepResult::NOT_SENT)
        << asked;
  EXPECT_TRUE(fx.radio.get_sent_data().empty());
  EXPECT_TRUE(fx.executes.empty());
}

TEST(HeaterController, ACalypsoSplitTargetStepOfAQueuedRequestIsNotSentInAutomaticModeNorAwayButTheModeIs) {
  const HeaterWriteStep target{.target = DeviceReading::HOT_WATER_TARGET,
                               .value = 52.0F,
                               .condition = HeaterWriteCondition::WATER_HEATER_TAKES_TARGET};
  const auto run = [&target](HeaterControllerFixture &fx) {
    std::vector<HeaterWriteStepResult> reported;
    fx.controller.run_write({"ABC123", {target}}, [&reported](const HeaterWriteReport &report) {
      if (report.kind == HeaterWriteReportKind::STEP)
        reported.push_back(report.result);
    });
    return reported;
  };

  HeaterControllerFixture automatic;
  IoDevice *dev = make_calypso_split(automatic);
  store_reading(*dev, DeviceReading::HOT_WATER_MODE, static_cast<float>(DhwMode::AUTO));
  EXPECT_EQ(run(automatic), (std::vector<HeaterWriteStepResult>{HeaterWriteStepResult::NOT_SENT}))
      << "the heater chooses its own target in automatic mode";
  EXPECT_TRUE(automatic.executes.empty());

  HeaterControllerFixture away;
  store_reading(*make_calypso_split(away), DeviceReading::HOT_WATER_AWAY, 1.0F);
  EXPECT_EQ(run(away), (std::vector<HeaterWriteStepResult>{HeaterWriteStepResult::NOT_SENT}));
  EXPECT_TRUE(away.executes.empty());

  HeaterControllerFixture manual;
  IoDevice *manual_dev = make_calypso_split(manual);
  store_reading(*manual_dev, DeviceReading::HOT_WATER_MODE, static_cast<float>(DhwMode::MANUAL_ECO_ON));
  EXPECT_EQ(run(manual), (std::vector<HeaterWriteStepResult>{HeaterWriteStepResult::ACCEPTED}));
  ASSERT_EQ(manual.executes.size(), 1u);
  EXPECT_EQ(sent_execute_bytes(manual, 0), target_execute_bytes(manual, *manual_dev, 0xB982));
}

TEST(HeaterController, ARefusedTargetExecuteMovesNoPoll) {
  HeaterControllerFixture fx;
  make_water_heater(fx);
  fx.execute_result = HeaterWriteStepResult::NOT_ACKNOWLEDGED;

  EXPECT_EQ(fx.controller.write_value("ABC123", DeviceReading::HOT_WATER_TARGET, 54.0F),
            HeaterWriteStepResult::NOT_ACKNOWLEDGED);
  EXPECT_TRUE(fx.timers.empty());
}

TEST(HeaterController, AnUnacknowledgedModeWriteIsNotReadBack) {
  HeaterControllerFixture fx;
  const IoDevice *dev = make_water_heater(fx);
  EXPECT_FALSE(write_water_heater_mode(fx.controller, "ABC123", DhwMode::AUTO));
  for (const auto &tx : fx.radio.get_sent_data())
    EXPECT_EQ(tx[10], PRIVATE_REGISTER_DIRECTION_SET) << "only the write is tried";
  EXPECT_LE(fx.radio.get_sent_data().size(), static_cast<size_t>(EXCHANGE_RETRY_COUNT));
  EXPECT_EQ(test::water_heater_values(*dev).mode, -1);
  EXPECT_TRUE(fx.status_reads.empty());
}

TEST(HeaterController, TheModeIsARegisterWriteReadBackAtOnceThenTheStatusIsReadForTheTarget) {
  HeaterControllerFixture fx;
  const IoDevice *dev = make_water_heater(fx);
  fx.queue_register_ack({0x0C, 0x61, 0x00, 0x06, 0x02});
  fx.queue_register_ack({0x0C, 0x60, 0x00, 0x06, 0x02});

  EXPECT_TRUE(write_water_heater_mode(fx.controller, "ABC123", DhwMode::MANUAL_ECO_OFF));

  ASSERT_EQ(fx.radio.get_sent_data().size(), 2u);
  const auto &write = fx.radio.get_sent_data()[0];
  EXPECT_EQ(write[8], CMD_WRITE_PRIVATE);
  EXPECT_EQ(sent_payload(write, 5), (std::vector<uint8_t>{0x0C, 0x61, 0x00, 0x06, 0x02}));
  EXPECT_EQ(sent_payload(fx.radio.get_sent_data()[1], 4), (std::vector<uint8_t>{0x0C, 0x60, 0x00, 0x06}));
  EXPECT_EQ(test::water_heater_values(*dev).mode, static_cast<int16_t>(DhwMode::MANUAL_ECO_OFF));
  ASSERT_EQ(fx.status_reads.size(), 1u) << "the target follows the mode: the poll's status read";
  EXPECT_EQ(fx.status_reads[0].request.cmd, CMD_PRIVATE);
  EXPECT_EQ(fx.status_reads[0].request.data[0], PRIVATE_STATUS_MP_FP);
  EXPECT_EQ(fx.status_reads[0].retry_after_fail_ms, 0u) << "the status read arms no backoff of its own";
  EXPECT_EQ(fx.status_reads[0].max_tries, EXCHANGE_RETRY_COUNT);
  ASSERT_FALSE(fx.timers.empty());
  EXPECT_EQ(fx.timers.back().delay_ms, HEATING_POST_WRITE_POLL_DELAY_MS);
}

TEST(HeaterController, AValueWriteReadsTheReadingsItsRowNamesAfterItsOwnRow) {
  HeaterControllerFixture fx;
  make_water_heater(fx);
  fx.queue_register_ack({0x0C, 0x61, 0x00, 0x06, 0x02});
  fx.queue_register_ack({0x0C, 0x60, 0x00, 0x06, 0x02});

  // The mode goes through the one door like every value; its row names the target, which is read the way the
  // target's own row says (the status read of the poll), after the mode's own read.
  EXPECT_EQ(
      fx.controller.write_value("ABC123", DeviceReading::HOT_WATER_MODE, static_cast<float>(DhwMode::MANUAL_ECO_OFF)),
      HeaterWriteStepResult::ACCEPTED);

  ASSERT_EQ(fx.radio.get_sent_data().size(), 2u) << "the mode write and the mode's own read";
  EXPECT_EQ(sent_payload(fx.radio.get_sent_data()[1], 4), (std::vector<uint8_t>{0x0C, 0x60, 0x00, 0x06}));
  EXPECT_EQ(fx.status_reads.size(), 1u) << "then the target's read";
}

TEST(HeaterController, AValueWhoseRowNamesNothingReadsNothingMore) {
  HeaterControllerFixture fx;
  make_water_heater(fx);
  fx.queue_register_ack({0x0C, 0x61, 0x00, 0x00, 0x00});
  fx.queue_register_ack({0x0C, 0x60, 0x00, 0x00, 0x01});

  EXPECT_EQ(fx.controller.write_value("ABC123", DeviceReading::HOT_WATER_BOOST, 1.0F), HeaterWriteStepResult::ACCEPTED);

  EXPECT_EQ(fx.status_reads.size(), 1u) << "only the boost row's own status read, no target read";
}

TEST(HeaterController, AMissedStatusReadAfterAModeWriteDoesNotFailTheWrite) {
  HeaterControllerFixture fx;
  make_water_heater(fx);
  fx.status_read_result = false;
  fx.queue_register_ack({0x0C, 0x61, 0x00, 0x06, 0x00});
  fx.queue_register_ack({0x0C, 0x60, 0x00, 0x06, 0x00});

  EXPECT_TRUE(write_water_heater_mode(fx.controller, "ABC123", DhwMode::AUTO));
  ASSERT_FALSE(fx.timers.empty());
  EXPECT_EQ(fx.timers.back().delay_ms, HEATING_POST_WRITE_POLL_DELAY_MS) << "the poll still reads it soon";
}

TEST(HeaterController, BoostOnWritesTheDurationThenTheBoostWordThenReadsTheStatus) {
  HeaterControllerFixture fx;
  make_water_heater(fx);
  fx.queue_register_ack({0x0C, 0x61, 0x00, 0x00, 0x00});  // the heater acks the duration without keeping it
  fx.queue_register_ack({0x0C, 0x60, 0x00, 0x00, 0x01});  // its read-back

  EXPECT_EQ(fx.controller.write_value("ABC123", DeviceReading::HOT_WATER_BOOST, 1.0F), HeaterWriteStepResult::ACCEPTED);

  ASSERT_EQ(fx.radio.get_sent_data().size(), 2u);
  EXPECT_EQ(sent_payload(fx.radio.get_sent_data()[0], 5), (std::vector<uint8_t>{0x0C, 0x61, 0x00, 0x00, 0x01}))
      << "the duration goes first, although the heater ignores it on its own";
  ASSERT_EQ(fx.executes.size(), 1u);
  EXPECT_EQ(fx.executes[0].action, "hot water boost");
  EXPECT_EQ(fx.executes[0].kind, HeaterExecuteKind::TRY);
  ASSERT_TRUE(fx.executes[0].built);
  const IoFrame &execute = fx.executes[0].request;
  EXPECT_EQ(std::vector<uint8_t>(execute.data + execute.data_len - 6, execute.data + execute.data_len),
            (std::vector<uint8_t>{0xD4, 0x00, 0x00, 0x01, 0x49, 0x00}));
  EXPECT_EQ(fx.status_reads.size(), 1u) << "the status is read at once";
}

TEST(HeaterController, SwitchingOffSendsTheOffWordOnlyAndReadsTheStatus) {
  for (const bool boost : {true, false}) {
    HeaterControllerFixture fx;
    make_water_heater(fx);

    EXPECT_EQ((boost ? fx.controller.write_value("ABC123", DeviceReading::HOT_WATER_BOOST, 0.0F)
                     : fx.controller.write_value("ABC123", DeviceReading::HOT_WATER_AWAY, 0.0F)),
              HeaterWriteStepResult::ACCEPTED);

    EXPECT_TRUE(fx.radio.get_sent_data().empty()) << boost << ": no duration write, no read-back of one";
    ASSERT_EQ(fx.executes.size(), 1u);
    EXPECT_EQ(fx.executes[0].action, boost ? "hot water boost off" : "hot water away off");
    const IoFrame &execute = fx.executes[0].request;
    EXPECT_EQ(std::vector<uint8_t>(execute.data + execute.data_len - 6, execute.data + execute.data_len),
              (std::vector<uint8_t>{0xD4, 0x00, 0x00, 0x01, 0x4A, 0x00}));
    EXPECT_EQ(fx.status_reads.size(), 1u);
  }
}

TEST(HeaterController, AnUnacknowledgedModeWordIsNotReadBack) {
  HeaterControllerFixture fx;
  make_water_heater(fx);
  fx.execute_result = HeaterWriteStepResult::NOT_ACKNOWLEDGED;

  EXPECT_EQ(fx.controller.write_value("ABC123", DeviceReading::HOT_WATER_BOOST, 0.0F),
            HeaterWriteStepResult::NOT_ACKNOWLEDGED);
  EXPECT_TRUE(fx.status_reads.empty());
}

TEST(HeaterController, AWriteWhoseCapabilityBitIsClearIsRefusedOnceFp15IsRead) {
  HeaterControllerFixture fx;
  IoDevice *dev = make_water_heater(fx);
  test::seed_water_heater(*dev, {.capabilities = DHW_CAPABILITY_AWAY});  // no boost
  EXPECT_EQ(fx.controller.write_value("ABC123", DeviceReading::HOT_WATER_BOOST, 1.0F), HeaterWriteStepResult::NOT_SENT);
  EXPECT_EQ(fx.controller.write_value("ABC123", DeviceReading::HOT_WATER_BOOST, 0.0F), HeaterWriteStepResult::NOT_SENT)
      << "off is refused too: the word is not supported";
  test::seed_water_heater(*dev, {.capabilities = DHW_CAPABILITY_BOOST});  // no away
  EXPECT_EQ(fx.controller.write_value("ABC123", DeviceReading::HOT_WATER_AWAY, 1.0F), HeaterWriteStepResult::NOT_SENT);
  EXPECT_TRUE(fx.radio.get_sent_data().empty()) << "nothing reaches the radio";
  EXPECT_TRUE(fx.executes.empty());
}

TEST(HeaterController, ARadiatorAndACoverAreNeverSentAFamilyZeroFrame) {
  for (const DeviceType type : {DeviceType::ELECTRICAL_HEATER, DeviceType::ROLLER_SHUTTER}) {
    HeaterControllerFixture fx;
    fx.add_device_of_kind(type, type == DeviceType::ELECTRICAL_HEATER ? 1 : 0);
    EXPECT_FALSE(fx.controller.read_dhw_reading("ABC123", DeviceRegister::DHW_MODE, 1));
    EXPECT_FALSE(fx.controller.read_heating_register("ABC123", DeviceRegister::DHW_MODE, nullptr, 1));
    EXPECT_FALSE(write_water_heater_mode(fx.controller, "ABC123", DhwMode::AUTO));
    EXPECT_TRUE(fx.radio.get_sent_data().empty()) << static_cast<unsigned>(type);
  }
}

TEST(HeaterController, ARegisterIsWrittenOnlyToADeviceOfTheFamilyThatOwnsIt) {
  {
    HeaterControllerFixture fx;
    fx.add_device_of_kind(DeviceType::ELECTRICAL_HEATER, 1);
    EXPECT_EQ(fx.controller.send_heating_command("ABC123", DeviceRegister::DHW_MODE, 1.0F),
              HeaterWriteStepResult::NOT_SENT)
        << "a water heater's register never goes to a radiator";
    EXPECT_TRUE(fx.radio.get_sent_data().empty());
  }
  {
    HeaterControllerFixture fx;
    make_water_heater(fx);
    EXPECT_EQ(fx.controller.send_heating_command("ABC123", DeviceRegister::OPERATING_MODE, 1.0F),
              HeaterWriteStepResult::NOT_SENT)
        << "a radiator's register never goes to a water heater";
    EXPECT_FALSE(fx.controller.read_heating_register("ABC123", DeviceRegister::ROOM_TEMPERATURE, nullptr, 1));
    EXPECT_TRUE(fx.radio.get_sent_data().empty());
  }
}

TEST(HeaterController, AWaterHeaterModeTheRegisterDoesNotDefineIsNeverSent) {
  HeaterControllerFixture fx;
  make_water_heater(fx);
  EXPECT_FALSE(write_water_heater_mode(fx.controller, "ABC123", static_cast<DhwMode>(3)));
  EXPECT_TRUE(fx.radio.get_sent_data().empty()) << "the row's rule refuses it before a frame is built";
}

TEST(HeaterController, AReadingIsFoldedIntoTheWaterHeaterRecord) {
  HeaterControllerFixture fx;
  const IoDevice *dev = make_water_heater(fx);
  fx.queue_register_ack({0x0C, 0x60, 0x00, test::dhw_register_byte(DeviceRegister::DHW_MODE), 0x01});  // manual, ECO on

  EXPECT_TRUE(fx.controller.read_dhw_reading("ABC123", DeviceRegister::DHW_MODE, 1));

  EXPECT_EQ(test::water_heater_values(*dev).mode, static_cast<int16_t>(DhwMode::MANUAL_ECO_ON));
}

TEST(HeaterController, ADhwStatusReadAsksForTheMainParameterAndFp15AndFp16) {
  HeaterControllerFixture fx;
  make_water_heater(fx);

  EXPECT_TRUE(fx.controller.read_dhw_status("ABC123", 2));
  ASSERT_EQ(fx.status_reads.size(), 1u);
  EXPECT_EQ(fx.status_reads[0].request.cmd, CMD_PRIVATE);
  EXPECT_EQ(fx.status_reads[0].request.data[1], DHW_STATUS_FPI1);
  EXPECT_EQ(fx.status_reads[0].request.data[2], DHW_STATUS_FPI2);
  EXPECT_EQ(fx.status_reads[0].max_tries, 2);

  fx.status_read_result = false;
  EXPECT_FALSE(fx.controller.read_dhw_status("ABC123", 2));
  EXPECT_FALSE(fx.controller.read_dhw_status("DEF456", 2)) << "an unknown device is never asked";
  EXPECT_EQ(fx.status_reads.size(), 2u);
}

// === The readings an entity asks for ===

TEST(HeaterController, AnAskedReadingIsReadOnEveryModelThatHasOneOfItsRows) {
  // A reading can have one row for each kind of heater (the anti-legionella setting): the device's own row counts.
  for (const DeviceModel model :
       {DeviceModel::NONE, DeviceModel::CALYPSO_SPLIT, DeviceModel::EXPLORER_V4, DeviceModel::ELECTRIC_WATER_HEATER}) {
    HeaterControllerFixture fx;
    DeviceConfig config;
    config.type = DeviceType::DOMESTIC_HOT_WATER;
    config.model = model;
    config.entity_class = DeviceCapabilityClass::WATER_HEATER;
    const IoDevice *dev = fx.add_device(config);
    ASSERT_NE(dev, nullptr);
    for (const DeviceReadingRow &row : device_readings()) {
      const auto *source = std::get_if<RegisterSource>(&row.source);
      if (source == nullptr || row.poll != ReadingPoll::WHEN_ASKED || !device_has_reading_capability(*dev, row))
        continue;
      fx.controller.enable_device_reading("ABC123", row.reading);
      EXPECT_TRUE(register_reading_wanted(*dev, source->fn)) << row.name << " on model " << static_cast<int>(model);
    }
  }
}
