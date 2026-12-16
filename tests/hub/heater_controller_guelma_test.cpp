/// @file heater_controller_guelma_test.cpp
/// @brief HeaterController on the production rows of a Sauter Guelma connecte (io_model: electric_water_heater): an
/// electric storage water heater whose state is all registers, whose target is a shower count written in manual mode
/// only, and whose boost and absence are flag registers (issue #247).
///
/// The replies are the heater's own, from the corpus captures `sauter_guelma_exchange_register_read` and
/// `_register_write`; the frames sent are checked byte for byte.

#include "heater_controller.h"
#include "device_readings.h"
#include "device_dhw.h"
#include "device_heating.h"
#include "decisions_clock.h"
#include "decisions_status.h"
#include "device_heater_clock.h"
#include "log_capture.h"

#include "heater_controller_fixture.h"
#include "heater_controller_helpers.h"
#include "test_helpers.h"

#include <algorithm>
#include <optional>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

using namespace esphome::home_io_control;
using namespace heater_controller_test;

namespace {

/// The payload `0C 61 00 <register> <value>` of a register write, or `0C 60 00 <register>` of a read.
std::vector<uint8_t> write_payload(uint8_t register_low, uint8_t value) {
  return {0x0C, 0x61, 0x00, register_low, value};
}
std::vector<uint8_t> read_payload(uint8_t register_low) { return {0x0C, 0x60, 0x00, register_low}; }

/// Stores an answer of register 0x42, the range of the manual shower count.
void store_shower_range(IoDevice &dev, const std::vector<uint8_t> &value) {
  EXPECT_TRUE(store_register_reply(dev, DeviceRegister::DHW_SHOWER_RANGE, value));
}

/// A Sauter Guelma declared as `io_model: electric_water_heater`.
IoDevice *make_guelma(HeaterControllerFixture &fx) {
  DeviceConfig config;
  config.type = DeviceType::DOMESTIC_HOT_WATER;
  config.model = DeviceModel::ELECTRIC_WATER_HEATER;
  config.entity_class = DeviceCapabilityClass::WATER_HEATER;
  IoDevice *dev = fx.add_device(config);
  EXPECT_NE(dev, nullptr);
  if (dev != nullptr)
    store_shower_range(*dev, {0x00, 0x02, 0x00, 0x04});  // as its register 0x42 reads (corpus)
  return dev;
}

/// A Guelma whose mode has been read as `mode`.
IoDevice *guelma_in(HeaterControllerFixture &fx, DhwMode mode) {
  IoDevice *dev = make_guelma(fx);
  test::store_reading(*dev, DeviceReading::HOT_WATER_MODE, static_cast<int>(mode));
  return dev;
}

}  // namespace

// === The model ===

TEST(GuelmaHeater, TheModelCarriesOneMemberOfEachWaterHeaterGroupAndNoneOfTheCalypsos) {
  HeaterControllerFixture fx;
  const IoDevice *dev = make_guelma(fx);
  for (const DeviceFeature member : {DeviceFeature::WATER_HEATER, DeviceFeature::HOT_WATER_REGISTERS_GUELMA,
                                     DeviceFeature::HOT_WATER_TARGET_SHOWER_STEPS, DeviceFeature::HOT_WATER_BOOST_FLAG,
                                     DeviceFeature::HOT_WATER_AWAY_FLAG})
    EXPECT_TRUE(has_feature(dev->features, member)) << static_cast<int>(member);
  for (const DeviceFeature calypso :
       {DeviceFeature::HOT_WATER_REGISTERS_CALYPSO, DeviceFeature::HOT_WATER_OPERATING_MODE_WORD,
        DeviceFeature::HOT_WATER_TARGET_20_62, DeviceFeature::HOT_WATER_BOOST_FP16, DeviceFeature::HOT_WATER_AWAY_FP16})
    EXPECT_FALSE(has_feature(dev->features, calypso)) << static_cast<int>(calypso);
  EXPECT_FALSE(device_has_status_reading(*dev)) << "its status reply carries nothing";
}

// === The poll ===

TEST(GuelmaHeater, ThePollReadsItsRegistersInOrderAndSendsNoStatusRead) {
  HeaterControllerFixture fx;
  const IoDevice *dev = make_guelma(fx);
  // The heater's answers from the corpus capture, in the order the poll reads them.
  fx.queue_register_ack({0x0C, 0x60, 0x00, 0x17, 0x01, 0x8E});              // water 39.8 C
  fx.queue_register_ack({0x0C, 0x60, 0x00, 0x06, 0x02});                    // manual
  fx.queue_register_ack({0x0C, 0x60, 0x00, 0x49, 0x02, 0xBC});              // target 70.0 C
  fx.queue_register_ack({0x0C, 0x60, 0x00, 0x52, 0x00});                    // boost off
  fx.queue_register_ack({0x0C, 0x60, 0x00, 0x53, 0x00});                    // absence off: the bytes of the boost
  fx.queue_register_ack({0x0C, 0x60, 0x00, 0x49, 0x02, 0xBC});              // control: the target again
  fx.queue_register_ack({0x0C, 0x60, 0x00, 0x53, 0x00});                    // absence off, its own value
  fx.queue_register_ack({0x0C, 0x60, 0x00, 0x46, 0x02});                    // two showers available
  fx.queue_register_ack({0x0C, 0x60, 0x00, 0x4A, 0x02});                    // two showers aimed for: the same bytes
  fx.queue_register_ack({0x0C, 0x60, 0x00, 0x49, 0x02, 0xBC});              // control: the target again
  fx.queue_register_ack({0x0C, 0x60, 0x00, 0x4A, 0x02});                    // two showers aimed for, its own value
  fx.queue_register_ack({0x0C, 0x60, 0x00, 0x32, 0x05, 0xDC});              // 1500 W
  fx.queue_register_ack({0x0C, 0x60, 0x00, 0x04, 0x00, 0xEA, 0x94, 0x74});  // 15 373 428 Wh

  EXPECT_TRUE(fx.controller.poll("ABC123"));

  EXPECT_TRUE(fx.status_reads.empty()) << "no row of the heater reads from a status reply";
  EXPECT_TRUE(fx.executes.empty());
  const auto &sent = fx.radio.get_sent_data();
  // Two registers answer with the bytes of the one before them, so each is controlled once, with the latest proven
  // register of another length (the target; ADR 0104).
  const std::vector<uint8_t> order = {0x17, 0x06, 0x49, 0x52, 0x53, 0x49, 0x53, 0x46, 0x4A, 0x49, 0x4A, 0x32, 0x04};
  ASSERT_EQ(sent.size(), order.size()) << "none of the Calypso's registers (0x00, 0x05, 0x07, 0x21)";
  for (size_t i = 0; i < order.size(); i++)
    EXPECT_EQ(sent_payload(sent[i], 4), read_payload(order[i])) << i;

  EXPECT_FLOAT_EQ(*reading_value(*dev, DeviceReading::HOT_WATER_TEMPERATURE), 39.8F);
  EXPECT_EQ(reading_wire(*dev, DeviceReading::HOT_WATER_MODE), static_cast<int>(DhwMode::MANUAL_ECO_OFF));
  EXPECT_FLOAT_EQ(*reading_value(*dev, DeviceReading::HOT_WATER_TARGET), 70.0F);
  EXPECT_EQ(reading_wire(*dev, DeviceReading::HOT_WATER_BOOST), 0);
  EXPECT_EQ(reading_wire(*dev, DeviceReading::HOT_WATER_AWAY), 0);
  EXPECT_EQ(reading_wire(*dev, DeviceReading::HOT_WATER_SHOWERS_AVAILABLE), 2);
  EXPECT_EQ(reading_wire(*dev, DeviceReading::HOT_WATER_SHOWERS_TARGET), 2);
  EXPECT_FLOAT_EQ(*reading_value(*dev, DeviceReading::HOT_WATER_HEATING_POWER), 1500.0F);
  EXPECT_NEAR(*reading_value(*dev, DeviceReading::HOT_WATER_ENERGY), 15373.428F, 0.01F) << "kWh";
}

// === The target ===

TEST(GuelmaHeater, SixtyDegreesInManualModeWritesThreeShowersAndReadsTheTargetBack) {
  HeaterControllerFixture fx;
  const IoDevice *dev = guelma_in(fx, DhwMode::MANUAL_ECO_OFF);
  fx.queue_register_ack({0x0C, 0x61, 0x00, 0x48, 0x03});        // the ack the heater sent (corpus)
  fx.queue_register_ack({0x0C, 0x60, 0x00, 0x49, 0x02, 0x58});  // the read-back: 60.0 C

  EXPECT_EQ(fx.controller.write_value("ABC123", DeviceReading::HOT_WATER_TARGET, 60.0F),
            HeaterWriteStepResult::ACCEPTED);

  const auto &sent = fx.radio.get_sent_data();
  ASSERT_EQ(sent.size(), 2u);
  EXPECT_EQ(sent_payload(sent[0], 5), write_payload(0x48, 3)) << "60 C is three showers";
  EXPECT_EQ(sent_payload(sent[1], 4), read_payload(0x49)) << "the temperature it heats to";
  EXPECT_TRUE(fx.executes.empty()) << "no main-parameter EXECUTE";
  EXPECT_TRUE(fx.status_reads.empty());
  EXPECT_FLOAT_EQ(*reading_value(*dev, DeviceReading::HOT_WATER_TARGET), 60.0F);
}

TEST(GuelmaHeater, FiftyAndSeventyDegreesAreTwoAndFourShowers) {
  for (const auto &[celsius, showers] : {std::pair{50.0F, 2}, std::pair{70.0F, 4}}) {
    HeaterControllerFixture fx;
    guelma_in(fx, DhwMode::MANUAL_ECO_OFF);
    fx.queue_register_ack({0x0C, 0x61, 0x00, 0x48, static_cast<uint8_t>(showers)});
    EXPECT_EQ(fx.controller.write_value("ABC123", DeviceReading::HOT_WATER_TARGET, celsius),
              HeaterWriteStepResult::ACCEPTED);
    ASSERT_FALSE(fx.radio.get_sent_data().empty());
    EXPECT_EQ(sent_payload(fx.radio.get_sent_data()[0], 5), write_payload(0x48, static_cast<uint8_t>(showers)))
        << celsius;
  }
}

TEST(GuelmaHeater, ATargetBetweenTheStepsOrOutsideThemSendsNothing) {
  HeaterControllerFixture fx;
  guelma_in(fx, DhwMode::MANUAL_ECO_OFF);
  for (const float celsius : {55.0F, 65.0F, 42.0F, 7.0F, 75.0F})
    EXPECT_EQ(fx.controller.write_value("ABC123", DeviceReading::HOT_WATER_TARGET, celsius),
              HeaterWriteStepResult::NOT_SENT)
        << celsius;
  EXPECT_TRUE(fx.radio.get_sent_data().empty()) << "refused, never rounded";
}

TEST(GuelmaHeater, ATargetInAutomaticModeIsRefusedWithoutAFrame) {
  HeaterControllerFixture fx;
  guelma_in(fx, DhwMode::AUTO);
  EXPECT_EQ(fx.controller.write_value("ABC123", DeviceReading::HOT_WATER_TARGET, 60.0F),
            HeaterWriteStepResult::NOT_SENT);
  EXPECT_TRUE(fx.radio.get_sent_data().empty()) << "the heater picks its own target; the manual setting stays";
}

TEST(GuelmaHeater, TheCardOffersFiftyToSeventyInStepsOfTen) {
  HeaterControllerFixture fx;
  make_guelma(fx);
  const HeatingCardRange range = fx.controller.water_heater_target_range("ABC123");
  EXPECT_FLOAT_EQ(range.min_c, 50.0F);
  EXPECT_FLOAT_EQ(range.max_c, 70.0F);
  EXPECT_EQ(fx.controller.water_heater_target_step("ABC123"), 10.0F);
}

// === The mode ===

TEST(GuelmaHeater, TheModeRowNamesAutomaticAndElectricOnly) {
  HeaterControllerFixture fx;
  make_guelma(fx);
  EXPECT_STREQ(fx.controller.water_heater_mode_name("ABC123", DhwMode::AUTO), "auto");
  EXPECT_STREQ(fx.controller.water_heater_mode_name("ABC123", DhwMode::MANUAL_ECO_OFF), "manual electric");
  EXPECT_EQ(fx.controller.water_heater_mode_name("ABC123", DhwMode::MANUAL_ECO_ON), nullptr) << "no heat pump";
}

TEST(GuelmaHeater, ManualModeIsWrittenAndTheTargetReadBack) {
  HeaterControllerFixture fx;
  const IoDevice *dev = guelma_in(fx, DhwMode::AUTO);
  fx.queue_register_ack({0x0C, 0x61, 0x00, 0x06, 0x02});        // the ack the heater sent (corpus)
  fx.queue_register_ack({0x0C, 0x60, 0x00, 0x06, 0x02});        // the mode read back
  fx.queue_register_ack({0x0C, 0x60, 0x00, 0x49, 0x01, 0xF4});  // the target read back: 50.0 C

  EXPECT_TRUE(write_water_heater_mode(fx.controller, "ABC123", DhwMode::MANUAL_ECO_OFF));

  const auto &sent = fx.radio.get_sent_data();
  ASSERT_EQ(sent.size(), 3u);
  EXPECT_EQ(sent_payload(sent[0], 5), write_payload(0x06, 2));
  EXPECT_EQ(sent_payload(sent[1], 4), read_payload(0x06));
  EXPECT_EQ(sent_payload(sent[2], 4), read_payload(0x49));
  EXPECT_EQ(reading_wire(*dev, DeviceReading::HOT_WATER_MODE), static_cast<int>(DhwMode::MANUAL_ECO_OFF));
  EXPECT_FLOAT_EQ(*reading_value(*dev, DeviceReading::HOT_WATER_TARGET), 50.0F);
}

TEST(GuelmaHeater, TheHeatPumpModeItLacksIsNeverWritten) {
  HeaterControllerFixture fx;
  make_guelma(fx);
  EXPECT_FALSE(write_water_heater_mode(fx.controller, "ABC123", DhwMode::MANUAL_ECO_ON));
  EXPECT_TRUE(fx.radio.get_sent_data().empty());
}

// === Boost and absence ===

TEST(GuelmaHeater, BoostAndAbsenceWriteTheirFlagsAndAreShownFromTheReadBack) {
  const struct {
    uint8_t register_low;
    DeviceReading reading;
    bool boost;
  } flags[] = {{0x52, DeviceReading::HOT_WATER_BOOST, true}, {0x53, DeviceReading::HOT_WATER_AWAY, false}};
  for (const auto &flag : flags) {
    for (const bool on : {true, false}) {
      HeaterControllerFixture fx;
      const IoDevice *dev = make_guelma(fx);
      fx.queue_register_ack({0x0C, 0x61, 0x00, flag.register_low, static_cast<uint8_t>(on)});
      fx.queue_register_ack({0x0C, 0x60, 0x00, flag.register_low, static_cast<uint8_t>(on)});

      EXPECT_EQ((flag.boost ? fx.controller.write_value("ABC123", DeviceReading::HOT_WATER_BOOST, on ? 1.0F : 0.0F)
                            : fx.controller.write_value("ABC123", DeviceReading::HOT_WATER_AWAY, on ? 1.0F : 0.0F)),
                HeaterWriteStepResult::ACCEPTED);

      const auto &sent = fx.radio.get_sent_data();
      ASSERT_EQ(sent.size(), 2u) << "the flag, then its read-back: no duration write, no EXECUTE";
      EXPECT_EQ(sent_payload(sent[0], 5), write_payload(flag.register_low, on ? 1 : 0));
      EXPECT_EQ(sent_payload(sent[1], 4), read_payload(flag.register_low));
      EXPECT_TRUE(fx.executes.empty());
      EXPECT_TRUE(fx.status_reads.empty());
      EXPECT_EQ(reading_wire(*dev, flag.reading), on ? 1 : 0);
    }
  }
}

TEST(GuelmaHeater, ABoostTheHeaterRefusesInAbsenceIsShownOffFromTheReadBack) {
  HeaterControllerFixture fx;
  const IoDevice *dev = make_guelma(fx);
  fx.queue_register_ack({0x0C, 0x61, 0x00, 0x52, 0x01});  // acknowledged
  fx.queue_register_ack({0x0C, 0x60, 0x00, 0x52, 0x00});  // but not kept: the heater is in absence

  fx.controller.write_value("ABC123", DeviceReading::HOT_WATER_BOOST, 1.0F);

  EXPECT_EQ(reading_wire(*dev, DeviceReading::HOT_WATER_BOOST), 0) << "the entity shows what the heater holds";
}

// === An absence that ends by itself (ADR 0161) ===

namespace {

/// Saturday 2026-12-12 15:32:52, when a vendor bridge set an absence on a Thermor Malicio (the same model row).
constexpr HeaterClock BRIDGE_START{.year = 2026, .month = 12, .day = 12, .hour = 15, .minute = 32, .second = 52};
/// The end the bridge wrote: a year later, a Sunday.
constexpr HeaterClock BRIDGE_END{.year = 2027, .month = 12, .day = 12, .hour = 15, .minute = 32, .second = 52};

/// The bridge's two date writes, as captured (registers 0x0062 and 0x0063).
const std::vector<uint8_t> START_WRITE = {0x0C, 0x61, 0x00, 0x62, 0x34, 0x20, 0x0F, 0x0C, 0x05, 0x0C, 0xEA, 0x07};
const std::vector<uint8_t> END_WRITE = {0x0C, 0x61, 0x00, 0x63, 0x34, 0x20, 0x0F, 0x0C, 0x06, 0x0C, 0xEB, 0x07};

}  // namespace

TEST(GuelmaHeater, AnAbsenceFromNowWritesTheBridgesFramesInItsOrderAndShowsTheFlagReadBack) {
  HeaterControllerFixture fx;
  fx.wall_clock_now = BRIDGE_START;
  const IoDevice *dev = make_guelma(fx);
  fx.queue_register_ack(write_payload(0x53, 0x00));  // the heater echoes each write
  fx.queue_register_ack(START_WRITE);
  fx.queue_register_ack(END_WRITE);
  fx.queue_register_ack(write_payload(0x53, 0x02));       // the ack the Malicio sent to the bridge's flag write
  fx.queue_register_ack({0x0C, 0x60, 0x00, 0x53, 0x02});  // the read-back: a dated absence runs

  std::string why;
  EXPECT_EQ(fx.controller.set_dhw_away("ABC123", std::nullopt, BRIDGE_END, &why), HeaterWriteStepResult::ACCEPTED)
      << why;

  const auto &sent = fx.radio.get_sent_data();
  ASSERT_EQ(sent.size(), 5u) << "any absence before it ended, the start, the end, the flag, the flag's read-back";
  EXPECT_EQ(sent_payload(sent[0], 5), write_payload(0x53, 0x00));
  EXPECT_EQ(sent_payload(sent[1], 12), START_WRITE);
  EXPECT_EQ(sent_payload(sent[2], 12), END_WRITE);
  EXPECT_EQ(sent_payload(sent[3], 5), write_payload(0x53, 0x02));
  EXPECT_EQ(sent_payload(sent[4], 4), read_payload(0x53));
  EXPECT_EQ(reading_wire(*dev, DeviceReading::HOT_WATER_AWAY), 2) << "a dated absence is away";
  EXPECT_TRUE(fx.executes.empty());
}

TEST(GuelmaHeater, AnAbsenceFromNowIsRefusedWithoutAFrameWhenTheHubHasNoTime) {
  HeaterControllerFixture fx;  // a time source that has no valid time yet
  make_guelma(fx);
  std::string why;
  EXPECT_EQ(fx.controller.set_dhw_away("ABC123", std::nullopt, BRIDGE_END, &why), HeaterWriteStepResult::NOT_SENT);
  EXPECT_NE(why.find("time_id"), std::string::npos) << why;
  EXPECT_TRUE(fx.radio.get_sent_data().empty());

  HeaterControllerFixture no_source(/*with_time_source=*/false);  // a hub without `time_id:`
  make_guelma(no_source);
  EXPECT_EQ(no_source.controller.set_dhw_away("ABC123", std::nullopt, BRIDGE_END), HeaterWriteStepResult::NOT_SENT);
  EXPECT_TRUE(no_source.radio.get_sent_data().empty());
}

TEST(GuelmaHeater, AnAbsenceThatWouldEndBeforeItStartsIsRefusedWithoutAFrame) {
  for (const HeaterClock &until : {BRIDGE_START, HeaterClock{.year = 2026, .month = 12, .day = 12, .hour = 15}}) {
    HeaterControllerFixture fx;
    fx.wall_clock_now = BRIDGE_START;
    make_guelma(fx);
    std::string why;
    EXPECT_EQ(fx.controller.set_dhw_away("ABC123", std::nullopt, until, &why), HeaterWriteStepResult::NOT_SENT);
    EXPECT_NE(why.find("not after the start"), std::string::npos) << why;
    EXPECT_TRUE(fx.radio.get_sent_data().empty());
  }
}

TEST(GuelmaHeater, AnUnacknowledgedDateStopsTheAbsenceBeforeTheFlag) {
  HeaterControllerFixture fx;
  fx.wall_clock_now = BRIDGE_START;
  const IoDevice *dev = make_guelma(fx);
  fx.queue_register_ack(write_payload(0x53, 0x00));
  fx.queue_register_ack(START_WRITE);  // the start is taken; nothing answers the end

  std::string why;
  EXPECT_EQ(fx.controller.set_dhw_away("ABC123", std::nullopt, BRIDGE_END, &why),
            HeaterWriteStepResult::NOT_ACKNOWLEDGED);
  EXPECT_NE(why.find("absence end"), std::string::npos) << why;
  for (const auto &frame : fx.radio.get_sent_data())
    EXPECT_NE(sent_payload(frame, 5), write_payload(0x53, 0x02)) << "the dated flag is never sent";
  EXPECT_LT(reading_wire(*dev, DeviceReading::HOT_WATER_AWAY), 1) << "nothing shows an absence";
}

TEST(GuelmaHeater, AnAbsenceWhoseEarlierOneIsNotAcknowledgedAsEndedWritesNoDate) {
  HeaterControllerFixture fx;
  fx.wall_clock_now = BRIDGE_START;
  IoDevice *dev = make_guelma(fx);
  test::store_reading(*dev, DeviceReading::HOT_WATER_AWAY, DHW_AWAY_FLAG_ON);
  // Nothing answers the flag's 0.
  std::string why;
  EXPECT_EQ(fx.controller.set_dhw_away("ABC123", std::nullopt, BRIDGE_END, &why),
            HeaterWriteStepResult::NOT_ACKNOWLEDGED);
  EXPECT_NE(why.find("absence before it"), std::string::npos) << why;
  for (const auto &frame : fx.radio.get_sent_data())
    EXPECT_EQ(sent_payload(frame, 5), write_payload(0x53, 0x00));
}

TEST(GuelmaHeater, AnAbsenceTheHeaterAcknowledgesButDoesNotHoldIsReportedAsFailed) {
  HeaterControllerFixture fx;
  fx.wall_clock_now = BRIDGE_START;
  make_guelma(fx);
  fx.queue_register_ack(write_payload(0x53, 0x00));
  fx.queue_register_ack(START_WRITE);
  fx.queue_register_ack(END_WRITE);
  fx.queue_register_ack(write_payload(0x53, 0x02));
  fx.queue_register_ack({0x0C, 0x60, 0x00, 0x53, 0x00});  // acknowledged, not kept

  std::string why;
  EXPECT_EQ(fx.controller.set_dhw_away("ABC123", std::nullopt, BRIDGE_END, &why),
            HeaterWriteStepResult::NOT_ACKNOWLEDGED);
  EXPECT_NE(why.find("does not hold it"), std::string::npos) << why;
}

TEST(GuelmaHeater, AWaterHeaterWhoseAbsenceIsNoRegisterTakesNoDatedAbsence) {
  HeaterControllerFixture fx;
  fx.wall_clock_now = BRIDGE_START;
  DeviceConfig config;
  config.type = DeviceType::DOMESTIC_HOT_WATER;  // an Atlantic Calypso: its absence is the operating-mode word
  config.entity_class = DeviceCapabilityClass::WATER_HEATER;
  ASSERT_NE(fx.add_device(config), nullptr);
  EXPECT_EQ(fx.controller.set_dhw_away("ABC123", std::nullopt, BRIDGE_END), HeaterWriteStepResult::NOT_SENT);
  EXPECT_TRUE(fx.radio.get_sent_data().empty());
}

TEST(GuelmaHeater, ThePollShowsADatedAbsenceAsAway) {
  HeaterControllerFixture fx;
  const IoDevice *dev = make_guelma(fx);
  fx.queue_register_ack({0x0C, 0x60, 0x00, 0x53, 0x02});
  float value = 0.0F;
  ASSERT_TRUE(fx.controller.read_heating_register("ABC123", DeviceRegister::DHW_AWAY_FLAG, &value, 1));
  EXPECT_FLOAT_EQ(value, 2.0F);
  EXPECT_EQ(reading_wire(*dev, DeviceReading::HOT_WATER_AWAY), 2);
}

TEST(GuelmaHeater, AnAbsenceProgrammedForLaterWritesTheGivenStartWithoutNeedingTheHubsTime) {
  HeaterControllerFixture fx(/*with_time_source=*/false);  // no `time_id:`: the start is given
  make_guelma(fx);
  fx.queue_register_ack(write_payload(0x53, 0x00));
  fx.queue_register_ack(START_WRITE);
  fx.queue_register_ack(END_WRITE);
  fx.queue_register_ack(write_payload(0x53, 0x02));
  fx.queue_register_ack({0x0C, 0x60, 0x00, 0x53, 0x02});

  std::string why;
  EXPECT_EQ(fx.controller.set_dhw_away("ABC123", BRIDGE_START, BRIDGE_END, &why), HeaterWriteStepResult::ACCEPTED)
      << why;
  const auto &sent = fx.radio.get_sent_data();
  ASSERT_EQ(sent.size(), 5u);
  EXPECT_EQ(sent_payload(sent[1], 12), START_WRITE) << "the start given, not a time of the hub's";
  EXPECT_EQ(sent_payload(sent[2], 12), END_WRITE);
}

TEST(GuelmaHeater, AnAbsenceWhoseEndIsNotAfterItsStartOrTheHubsTimeIsRefusedWithoutAFrame) {
  {
    HeaterControllerFixture fx(/*with_time_source=*/false);
    make_guelma(fx);
    std::string why;
    EXPECT_EQ(fx.controller.set_dhw_away("ABC123", BRIDGE_END, BRIDGE_START, &why), HeaterWriteStepResult::NOT_SENT);
    EXPECT_NE(why.find("not after the start"), std::string::npos) << why;
    EXPECT_TRUE(fx.radio.get_sent_data().empty());
  }
  {
    // A start and an end both in the past: the hub's time says the absence would already be over.
    HeaterControllerFixture fx;
    fx.wall_clock_now = BRIDGE_END;
    make_guelma(fx);
    std::string why;
    EXPECT_EQ(fx.controller.set_dhw_away("ABC123", BRIDGE_START, BRIDGE_END, &why), HeaterWriteStepResult::NOT_SENT);
    EXPECT_NE(why.find("hub's time"), std::string::npos) << why;
    EXPECT_TRUE(fx.radio.get_sent_data().empty());
  }
}

// === What the entity shows of a dated absence, and its dates (ADR 0161) ===

namespace {

/// The answer to a read of register 0x0062 or 0x0063: the bridge's write with the read's command byte.
std::vector<uint8_t> date_answer(const std::vector<uint8_t> &write) {
  std::vector<uint8_t> answer = write;
  answer[1] = 0x60;
  return answer;
}

/// Queues the answers of a poll whose away flag reads `flag` (2: a dated absence held, 1: an absence that runs), with
/// the given target answer. No two registers in a row answer the same bytes, so the poll sends no control read.
void queue_poll_with_absence(HeaterControllerFixture &fx, const std::vector<uint8_t> &target, uint8_t flag) {
  fx.queue_register_ack({0x0C, 0x60, 0x00, 0x17, 0x01, 0x8E});  // water 39.8 C
  fx.queue_register_ack({0x0C, 0x60, 0x00, 0x06, 0x02});        // manual
  fx.queue_register_ack(target);                                // 0x49
  fx.queue_register_ack({0x0C, 0x60, 0x00, 0x52, 0x00});        // boost off
  fx.queue_register_ack({0x0C, 0x60, 0x00, 0x53, flag});
  fx.queue_register_ack({0x0C, 0x60, 0x00, 0x46, 0x03});                    // three showers available
  fx.queue_register_ack({0x0C, 0x60, 0x00, 0x4A, 0x00});                    // none aimed for
  fx.queue_register_ack({0x0C, 0x60, 0x00, 0x32, 0x00, 0x00});              // 0 W
  fx.queue_register_ack({0x0C, 0x60, 0x00, 0x04, 0x00, 0xEA, 0x94, 0x74});  // energy
}

const std::vector<uint8_t> TARGET_50 = {0x0C, 0x60, 0x00, 0x49, 0x01, 0xF4};
const std::vector<uint8_t> TARGET_7 = {0x0C, 0x60, 0x00, 0x49, 0x00, 0x46};

}  // namespace

TEST(GuelmaHeater, ADatedAbsenceIsAwayOnlyWhileTheHeaterHeatsToItsAbsenceTarget) {
  HeaterControllerFixture fx;
  IoDevice *dev = make_guelma(fx);
  EXPECT_FALSE(water_heater_away_in_force(*dev)) << "nothing read";

  test::store_reading(*dev, DeviceReading::HOT_WATER_AWAY, 1);
  EXPECT_TRUE(water_heater_away_in_force(*dev)) << "an absence that runs";

  // Test 1 on a Thermor Malicio: the flag reads 2 from the writing on, the target 50 C until the start, 7 C after it.
  test::store_reading(*dev, DeviceReading::HOT_WATER_AWAY, DHW_AWAY_FLAG_DATED);
  fx.queue_register_ack(TARGET_50);
  float value = 0.0F;
  ASSERT_TRUE(fx.controller.read_heating_register("ABC123", DeviceRegister::DHW_ACTIVE_TARGET, &value, 1));
  EXPECT_FALSE(water_heater_away_in_force(*dev)) << "programmed, not started";
  EXPECT_EQ(water_heater_takes_target(std::nullopt, *dev), WaterHeaterTargetRefusal::NONE);

  fx.queue_register_ack(TARGET_7);
  ASSERT_TRUE(fx.controller.read_heating_register("ABC123", DeviceRegister::DHW_ACTIVE_TARGET, &value, 1));
  EXPECT_FLOAT_EQ(value, DHW_ABSENCE_TARGET_C);
  EXPECT_TRUE(water_heater_away_in_force(*dev)) << "started: the heater holds its absence target";
  EXPECT_EQ(water_heater_takes_target(std::nullopt, *dev), WaterHeaterTargetRefusal::AWAY);

  test::store_reading(*dev, DeviceReading::HOT_WATER_AWAY, 0);
  EXPECT_FALSE(water_heater_away_in_force(*dev)) << "ended: the heater cleared the flag";
}

TEST(GuelmaHeater, ThePollReadsTheDatesOfADatedAbsenceAfterItsRegisters) {
  HeaterControllerFixture fx;
  const IoDevice *dev = make_guelma(fx);
  queue_poll_with_absence(fx, TARGET_7, DHW_AWAY_FLAG_DATED);
  fx.queue_register_ack(date_answer(START_WRITE));
  fx.queue_register_ack(date_answer(END_WRITE));

  EXPECT_TRUE(fx.controller.poll("ABC123"));

  const auto &sent = fx.radio.get_sent_data();
  const std::vector<uint8_t> order = {0x17, 0x06, 0x49, 0x52, 0x53, 0x46, 0x4A, 0x32, 0x04, 0x62, 0x63};
  ASSERT_EQ(sent.size(), order.size());
  for (size_t i = 0; i < order.size(); i++)
    EXPECT_EQ(sent_payload(sent[i], 4), read_payload(order[i])) << i;
  ASSERT_TRUE(dev->dhw_absence.has_value());
  EXPECT_EQ(dev->dhw_absence->start, BRIDGE_START);
  EXPECT_EQ(dev->dhw_absence->end, BRIDGE_END);
  EXPECT_TRUE(water_heater_away_in_force(*dev));
}

TEST(GuelmaHeater, AMissedDateReadKeepsTheDatesKnownAndThePollSucceeds) {
  HeaterControllerFixture fx;
  IoDevice *dev = make_guelma(fx);
  dev->dhw_absence = DhwAbsenceWindow{.start = BRIDGE_START, .end = BRIDGE_END};
  queue_poll_with_absence(fx, TARGET_50, DHW_AWAY_FLAG_DATED);
  // Nothing answers the dates.

  EXPECT_TRUE(fx.controller.poll("ABC123")) << "the dates are no part of the poll's result";
  ASSERT_TRUE(dev->dhw_absence.has_value());
  EXPECT_EQ(dev->dhw_absence->end, BRIDGE_END);
  EXPECT_FALSE(water_heater_away_in_force(*dev)) << "held but not started";
}

TEST(GuelmaHeater, APollWithNoDatedAbsenceReadsNoDateAndForgetsTheOldOnes) {
  HeaterControllerFixture fx;
  IoDevice *dev = make_guelma(fx);
  dev->dhw_absence = DhwAbsenceWindow{.start = BRIDGE_START, .end = BRIDGE_END};  // an absence that has ended
  // The corpus poll: the flag reads 0.
  fx.queue_register_ack({0x0C, 0x60, 0x00, 0x17, 0x01, 0x8E});
  fx.queue_register_ack({0x0C, 0x60, 0x00, 0x06, 0x02});
  fx.queue_register_ack({0x0C, 0x60, 0x00, 0x49, 0x02, 0xBC});
  fx.queue_register_ack({0x0C, 0x60, 0x00, 0x52, 0x00});
  fx.queue_register_ack({0x0C, 0x60, 0x00, 0x53, 0x00});
  fx.queue_register_ack({0x0C, 0x60, 0x00, 0x49, 0x02, 0xBC});
  fx.queue_register_ack({0x0C, 0x60, 0x00, 0x53, 0x00});
  fx.queue_register_ack({0x0C, 0x60, 0x00, 0x46, 0x02});
  fx.queue_register_ack({0x0C, 0x60, 0x00, 0x4A, 0x02});
  fx.queue_register_ack({0x0C, 0x60, 0x00, 0x49, 0x02, 0xBC});
  fx.queue_register_ack({0x0C, 0x60, 0x00, 0x4A, 0x02});
  fx.queue_register_ack({0x0C, 0x60, 0x00, 0x32, 0x05, 0xDC});
  fx.queue_register_ack({0x0C, 0x60, 0x00, 0x04, 0x00, 0xEA, 0x94, 0x74});

  EXPECT_TRUE(fx.controller.poll("ABC123"));

  for (const auto &frame : fx.radio.get_sent_data()) {
    EXPECT_NE(sent_payload(frame, 4), read_payload(0x62));
    EXPECT_NE(sent_payload(frame, 4), read_payload(0x63));
  }
  EXPECT_FALSE(dev->dhw_absence.has_value());
}

// A Thermor Malicio's flag reads 1 while a dated absence runs, and its date registers answer minute 0 (corpus
// `thermor_malicio_exchange_dated_absence_answers`).
namespace {

constexpr HeaterClock at(uint8_t hour, uint8_t minute) {
  return {.year = 2026, .month = 12, .day = 13, .hour = hour, .minute = minute};
}
/// 14:25 to 14:35, as the action wrote it.
constexpr DhwAbsenceWindow WRITTEN{.start = at(14, 25), .end = at(14, 35)};

std::vector<uint8_t> date_read(uint8_t register_low, uint8_t hour) {
  return {0x0C, 0x60, 0x00, register_low, 0x00, 0x00, hour, 0x0D, 0x06, 0x0C, 0xEA, 0x07};
}

/// Polls a heater in absence whose date registers answer the two hours.
void poll_absence(HeaterControllerFixture &fx, uint8_t flag, uint8_t start_hour, uint8_t end_hour) {
  queue_poll_with_absence(fx, flag == DHW_AWAY_FLAG_ON ? TARGET_7 : TARGET_50, flag);
  fx.queue_register_ack(date_read(0x62, start_hour));
  fx.queue_register_ack(date_read(0x63, end_hour));
  EXPECT_TRUE(fx.controller.poll("ABC123"));
}

}  // namespace

TEST(GuelmaHeater, TheDatesTheHubWroteKeepTheirMinutesBeforeAndDuringTheAbsence) {
  for (const uint8_t flag : {DHW_AWAY_FLAG_DATED, DHW_AWAY_FLAG_ON}) {
    HeaterControllerFixture fx(/*with_time_source=*/false);
    IoDevice *dev = make_guelma(fx);
    dev->dhw_absence = WRITTEN;
    poll_absence(fx, flag, 14, 14);
    EXPECT_EQ(dev->dhw_absence, WRITTEN) << "flag " << static_cast<int>(flag);
  }
}

TEST(GuelmaHeater, KnownDatesGoOnceTheHourOfTheirEndIsOverWhileAnAbsenceStillRuns) {
  // The dated absence ended and one with no end began between two polls: both polls read the flag as 1.
  const struct {
    HeaterClock now;
    bool shown;
    const char *why;
  } cases[] = {
      {at(14, 24), true, "the heater's clock is a little ahead: its absence runs already"},
      {at(14, 59), true, "the hour of the end"},
      {at(15, 0), false, "the end is over"},
  };
  for (const auto &c : cases) {
    HeaterControllerFixture fx;
    fx.wall_clock_now = c.now;
    IoDevice *dev = make_guelma(fx);
    dev->dhw_absence = WRITTEN;
    poll_absence(fx, DHW_AWAY_FLAG_ON, 14, 14);
    EXPECT_EQ(dev->dhw_absence, c.shown ? std::optional(WRITTEN) : std::nullopt) << c.why;
  }
}

TEST(GuelmaHeater, OtherDatesReplaceTheOnesTheHubWrote) {
  HeaterControllerFixture fx;
  IoDevice *dev = make_guelma(fx);
  dev->dhw_absence = WRITTEN;
  poll_absence(fx, DHW_AWAY_FLAG_DATED, 14, 18);
  ASSERT_TRUE(dev->dhw_absence.has_value());
  EXPECT_EQ(dev->dhw_absence->start, WRITTEN.start);
  EXPECT_EQ(dev->dhw_absence->end, at(18, 0)) << "set from the vendor's app: the hour is all the heater tells";
}

TEST(GuelmaHeater, ARunningAbsenceTheHubDidNotSeeProgrammedShowsItsDatesWhenTheyCoverTheHubsTime) {
  const struct {
    std::optional<HeaterClock> now;
    bool shown;
    const char *why;
  } cases[] = {
      {at(14, 30), true, "in the hour the end names: its minutes are not known"},
      {at(13, 59), false, "before the start"},
      {at(15, 0), false, "the end is over: dates of an earlier absence"},
      {std::nullopt, false, "no time to judge them by"},
  };
  for (const auto &c : cases) {
    HeaterControllerFixture fx;
    fx.wall_clock_now = c.now;
    const IoDevice *dev = make_guelma(fx);
    poll_absence(fx, DHW_AWAY_FLAG_ON, 14, 14);
    EXPECT_EQ(dev->dhw_absence.has_value(), c.shown) << c.why;
  }
}

TEST(GuelmaHeater, AnAbsenceWithNoEndStartedByTheHubShowsNoDatesUntilItIsOver) {
  HeaterControllerFixture fx;
  fx.wall_clock_now = at(14, 30);
  IoDevice *dev = make_guelma(fx);
  test::store_reading(*dev, DeviceReading::HOT_WATER_AWAY, DHW_AWAY_FLAG_DATED);
  dev->dhw_absence = WRITTEN;
  fx.queue_register_ack(write_payload(0x53, 0x01));
  fx.queue_register_ack({0x0C, 0x60, 0x00, 0x53, 0x01});
  ASSERT_EQ(fx.controller.write_value("ABC123", DeviceReading::HOT_WATER_AWAY, 1.0F), HeaterWriteStepResult::ACCEPTED);
  EXPECT_FALSE(dev->dhw_absence.has_value());

  const size_t before = fx.radio.get_sent_data().size();
  queue_poll_with_absence(fx, TARGET_7, DHW_AWAY_FLAG_ON);
  EXPECT_TRUE(fx.controller.poll("ABC123"));
  EXPECT_EQ(fx.radio.get_sent_data().size() - before, 9u) << "no date is read";
  EXPECT_FALSE(dev->dhw_absence.has_value());

  queue_poll_with_absence(fx, TARGET_50, 0);
  EXPECT_TRUE(fx.controller.poll("ABC123"));
  EXPECT_FALSE(dev->dhw_absence_without_end);
}

TEST(GuelmaHeater, AwayOnDuringARunningDatedAbsenceKeepsItsDates) {
  HeaterControllerFixture fx;
  IoDevice *dev = make_guelma(fx);
  test::store_reading(*dev, DeviceReading::HOT_WATER_AWAY, DHW_AWAY_FLAG_ON);
  dev->dhw_absence = WRITTEN;
  fx.queue_register_ack(write_payload(0x53, 0x01));
  fx.queue_register_ack({0x0C, 0x60, 0x00, 0x53, 0x01});
  ASSERT_EQ(fx.controller.write_value("ABC123", DeviceReading::HOT_WATER_AWAY, 1.0F), HeaterWriteStepResult::ACCEPTED);
  EXPECT_EQ(dev->dhw_absence, WRITTEN) << "the flag already read 1: the dated absence goes on";
}

TEST(GuelmaHeater, AwayOnAfterAnOffWhoseReadBackWasMissedStartsAnAbsenceWithNoEnd) {
  HeaterControllerFixture fx;
  IoDevice *dev = make_guelma(fx);
  test::store_reading(*dev, DeviceReading::HOT_WATER_AWAY, DHW_AWAY_FLAG_ON);
  dev->dhw_absence = WRITTEN;
  fx.queue_register_ack(write_payload(0x53, 0x00));  // the dated absence ends; nothing answers the read-back
  fx.controller.write_value("ABC123", DeviceReading::HOT_WATER_AWAY, 0.0F);
  ASSERT_EQ(reading_wire(*dev, DeviceReading::HOT_WATER_AWAY), DHW_AWAY_FLAG_ON) << "the last flag read is old";

  fx.queue_register_ack(write_payload(0x53, 0x01));
  fx.queue_register_ack({0x0C, 0x60, 0x00, 0x53, 0x01});
  ASSERT_EQ(fx.controller.write_value("ABC123", DeviceReading::HOT_WATER_AWAY, 1.0F), HeaterWriteStepResult::ACCEPTED);
  EXPECT_TRUE(dev->dhw_absence_without_end) << "the registers still hold the dates of the one that was ended";
}

TEST(GuelmaHeater, AwayOffCancelsADatedAbsenceThatHasNotStarted) {
  HeaterControllerFixture fx;
  IoDevice *dev = guelma_in(fx, DhwMode::MANUAL_ECO_OFF);
  test::store_reading(*dev, DeviceReading::HOT_WATER_AWAY, DHW_AWAY_FLAG_DATED);
  test::store_reading(*dev, DeviceReading::HOT_WATER_TARGET, 50.0F);
  ASSERT_FALSE(water_heater_away_in_force(*dev)) << "programmed, not running: the card shows away off";
  fx.queue_register_ack(write_payload(0x53, 0x00));
  fx.queue_register_ack({0x0C, 0x60, 0x00, 0x53, 0x00});

  EXPECT_EQ(fx.controller.write_value("ABC123", DeviceReading::HOT_WATER_AWAY, 0.0F), HeaterWriteStepResult::ACCEPTED);
  ASSERT_FALSE(fx.radio.get_sent_data().empty());
  EXPECT_EQ(sent_payload(fx.radio.get_sent_data().front(), 5), write_payload(0x53, 0x00));
  EXPECT_EQ(reading_wire(*dev, DeviceReading::HOT_WATER_AWAY), 0);
}

TEST(GuelmaHeater, AnAcceptedDatedAbsenceKeepsItsDatesForTheEntities) {
  HeaterControllerFixture fx;
  fx.wall_clock_now = BRIDGE_START;
  const IoDevice *dev = make_guelma(fx);
  fx.queue_register_ack(write_payload(0x53, 0x00));
  fx.queue_register_ack(START_WRITE);
  fx.queue_register_ack(END_WRITE);
  fx.queue_register_ack(write_payload(0x53, 0x02));
  fx.queue_register_ack({0x0C, 0x60, 0x00, 0x53, 0x02});

  ASSERT_EQ(fx.controller.set_dhw_away("ABC123", std::nullopt, BRIDGE_END), HeaterWriteStepResult::ACCEPTED);
  ASSERT_TRUE(dev->dhw_absence.has_value());
  EXPECT_EQ(dev->dhw_absence->start, BRIDGE_START);
  EXPECT_EQ(dev->dhw_absence->end, BRIDGE_END);
}

// === The clock, written and never read (ADR 0162) ===

namespace {

/// Queues the answers of the corpus poll (the away flag reads 0), whose two controls make 13 reads.
void queue_corpus_poll(HeaterControllerFixture &fx) {
  fx.queue_register_ack({0x0C, 0x60, 0x00, 0x17, 0x01, 0x8E});
  fx.queue_register_ack({0x0C, 0x60, 0x00, 0x06, 0x02});
  fx.queue_register_ack({0x0C, 0x60, 0x00, 0x49, 0x02, 0xBC});
  fx.queue_register_ack({0x0C, 0x60, 0x00, 0x52, 0x00});
  fx.queue_register_ack({0x0C, 0x60, 0x00, 0x53, 0x00});
  fx.queue_register_ack({0x0C, 0x60, 0x00, 0x49, 0x02, 0xBC});
  fx.queue_register_ack({0x0C, 0x60, 0x00, 0x53, 0x00});
  fx.queue_register_ack({0x0C, 0x60, 0x00, 0x46, 0x02});
  fx.queue_register_ack({0x0C, 0x60, 0x00, 0x4A, 0x02});
  fx.queue_register_ack({0x0C, 0x60, 0x00, 0x49, 0x02, 0xBC});
  fx.queue_register_ack({0x0C, 0x60, 0x00, 0x4A, 0x02});
  fx.queue_register_ack({0x0C, 0x60, 0x00, 0x32, 0x05, 0xDC});
  fx.queue_register_ack({0x0C, 0x60, 0x00, 0x04, 0x00, 0xEA, 0x94, 0x74});
}
constexpr size_t CORPUS_POLL_READS = 13;

/// Queues the answers of a later poll: the two registers were controlled at the first poll, so 9 reads (ADR 0104).
void queue_later_poll(HeaterControllerFixture &fx) {
  fx.queue_register_ack({0x0C, 0x60, 0x00, 0x17, 0x01, 0x8E});
  fx.queue_register_ack({0x0C, 0x60, 0x00, 0x06, 0x02});
  fx.queue_register_ack({0x0C, 0x60, 0x00, 0x49, 0x02, 0xBC});
  fx.queue_register_ack({0x0C, 0x60, 0x00, 0x52, 0x00});
  fx.queue_register_ack({0x0C, 0x60, 0x00, 0x53, 0x00});
  fx.queue_register_ack({0x0C, 0x60, 0x00, 0x46, 0x02});
  fx.queue_register_ack({0x0C, 0x60, 0x00, 0x4A, 0x02});
  fx.queue_register_ack({0x0C, 0x60, 0x00, 0x32, 0x05, 0xDC});
  fx.queue_register_ack({0x0C, 0x60, 0x00, 0x04, 0x00, 0xEA, 0x94, 0x74});
}

/// The write the vendor bridge sent when it started, Saturday 2026-12-12 19:16:13 (register 0x000F).
constexpr HeaterClock BRIDGE_CLOCK{.year = 2026, .month = 12, .day = 12, .hour = 19, .minute = 16, .second = 13};
const std::vector<uint8_t> BRIDGE_CLOCK_WRITE = {0x0C, 0x61, 0x00, 0x0F, 0x0D, 0x10,
                                                 0x13, 0x0C, 0x05, 0x0C, 0xEA, 0x07};

void queue_clock_ack(HeaterControllerFixture &fx) { fx.queue_register_ack({0x0C, 0x61, 0x00, 0x0F}); }

/// The frames sent to register 0x000F, as their first four payload bytes.
size_t clock_frames(const HeaterControllerFixture &fx) {
  size_t count = 0;
  for (const auto &frame : fx.radio.get_sent_data()) {
    const std::vector<uint8_t> head = sent_payload(frame, 4);
    if (head[0] == 0x0C && head[2] == 0x00 && head[3] == 0x0F)
      count++;
  }
  return count;
}

/// True when a line of @p log has @p fragment in its text.
bool logged(const test::LogCapture &log, const char *fragment) {
  for (const auto &line : log.lines())
    if (line.text.find(fragment) != std::string::npos)
      return true;
  return false;
}

/// A Guelma that asked for its clock, with the hub's time at the bridge's write.
IoDevice *make_guelma_asking_for_its_clock(HeaterControllerFixture &fx) {
  IoDevice *dev = make_guelma(fx);
  fx.controller.enable_clock_sync("ABC123");
  fx.wall_clock_now = BRIDGE_CLOCK;
  return dev;
}

}  // namespace

TEST(GuelmaHeater, TheModelHasAClockTheHubMayWrite) {
  HeaterControllerFixture fx;
  EXPECT_TRUE(has_feature(make_guelma(fx)->features, DeviceFeature::HOT_WATER_CLOCK));
  EXPECT_FALSE(has_feature(make_guelma(fx)->features, DeviceFeature::HEATER_CLOCK)) << "not the radiators' read rule";
}

TEST(GuelmaHeater, APollEndsWithTheBridgesClockWriteAndNoReadOfTheClock) {
  esphome::test_clock::ManualClock clock;
  HeaterControllerFixture fx;
  make_guelma_asking_for_its_clock(fx);
  test::LogCapture log(/*with_text=*/true);
  queue_corpus_poll(fx);
  queue_clock_ack(fx);

  EXPECT_TRUE(fx.controller.poll("ABC123"));

  const auto &sent = fx.radio.get_sent_data();
  ASSERT_EQ(sent.size(), CORPUS_POLL_READS + 1) << "the poll's reads, then the write alone: nothing reads 0x000F";
  EXPECT_EQ(sent_payload(sent.back(), 12), BRIDGE_CLOCK_WRITE) << "the bridge's bytes for the same time";
  EXPECT_EQ(clock_frames(fx), 1u);
  EXPECT_TRUE(logged(log, "clock set to 2026-12-12 19:16:13"));
  EXPECT_TRUE(fx.executes.empty());
}

TEST(GuelmaHeater, TheClockIsWrittenAgainAnHourLaterNotBefore) {
  esphome::test_clock::ManualClock clock;
  HeaterControllerFixture fx;
  make_guelma_asking_for_its_clock(fx);
  queue_corpus_poll(fx);
  queue_clock_ack(fx);
  ASSERT_TRUE(fx.controller.poll("ABC123"));
  ASSERT_EQ(clock_frames(fx), 1u);

  esphome::test_clock::advance_ms(decisions::HEATER_CLOCK_CHECK_INTERVAL_MS - 1000);
  queue_later_poll(fx);
  EXPECT_TRUE(fx.controller.poll("ABC123"));
  EXPECT_EQ(clock_frames(fx), 1u) << "still inside the hour";

  esphome::test_clock::advance_ms(2000);
  queue_later_poll(fx);
  queue_clock_ack(fx);
  EXPECT_TRUE(fx.controller.poll("ABC123"));
  EXPECT_EQ(clock_frames(fx), 2u) << "the hour is over: written again, still without a read";
}

TEST(GuelmaHeater, AClockWriteTheHeaterDoesNotAcknowledgeWarnsAndIsSentAgainAtTheNextPoll) {
  esphome::test_clock::ManualClock clock;
  HeaterControllerFixture fx;
  make_guelma_asking_for_its_clock(fx);
  test::LogCapture log(/*with_text=*/true);
  queue_corpus_poll(fx);
  // no acknowledgement queued

  EXPECT_TRUE(fx.controller.poll("ABC123")) << "the clock step never fails the poll";
  EXPECT_TRUE(logged(log, "did not acknowledge its clock write"));
  const size_t after_first = clock_frames(fx);
  EXPECT_GE(after_first, 1u);

  esphome::test_clock::advance_ms(5 * 60 * 1000);
  queue_later_poll(fx);
  queue_clock_ack(fx);
  EXPECT_TRUE(fx.controller.poll("ABC123"));
  EXPECT_EQ(clock_frames(fx), after_first + 1) << "due again at the next poll, not an hour later";
}

TEST(GuelmaHeater, AHeaterThatNeverTakesItsClockIsWarnedAboutOnceAndWrittenHourlyAfterThreeMisses) {
  esphome::test_clock::ManualClock clock;
  HeaterControllerFixture fx;
  make_guelma_asking_for_its_clock(fx);
  test::LogCapture log(/*with_text=*/true);
  // Every warning counts but the exchange engine's own line, which each failed exchange of the hub logs.
  const auto warnings = [&log] {
    return std::ranges::count_if(
        log.lines(), [](const auto &line) { return line.level == 'W' && !line.text.starts_with("Exchange failed:"); });
  };
  // Each poll that tries sends at least one clock frame; nothing answers it.
  const auto poll_tries = [&fx](bool first) {
    const size_t before = clock_frames(fx);
    first ? queue_corpus_poll(fx) : queue_later_poll(fx);
    EXPECT_TRUE(fx.controller.poll("ABC123")) << "the clock step never fails the poll";
    return clock_frames(fx) > before;
  };

  EXPECT_TRUE(poll_tries(true));
  for (int miss = 2; miss <= 3; miss++) {
    esphome::test_clock::advance_ms(5 * 60 * 1000);
    EXPECT_TRUE(poll_tries(false)) << "miss " << miss;
  }
  esphome::test_clock::advance_ms(5 * 60 * 1000);
  EXPECT_FALSE(poll_tries(false)) << "three misses: the next try waits for the hour";
  esphome::test_clock::advance_ms(decisions::HEATER_CLOCK_CHECK_INTERVAL_MS);
  EXPECT_TRUE(poll_tries(false));
  esphome::test_clock::advance_ms(5 * 60 * 1000);
  EXPECT_FALSE(poll_tries(false)) << "still hourly";
  EXPECT_EQ(warnings(), 1);

  // A write that is taken ends the run: the next miss is warned about and tried again at once.
  esphome::test_clock::advance_ms(decisions::HEATER_CLOCK_CHECK_INTERVAL_MS);
  queue_later_poll(fx);
  queue_clock_ack(fx);
  EXPECT_TRUE(fx.controller.poll("ABC123"));
  esphome::test_clock::advance_ms(decisions::HEATER_CLOCK_CHECK_INTERVAL_MS);
  EXPECT_TRUE(poll_tries(false));
  EXPECT_EQ(warnings(), 2);
  esphome::test_clock::advance_ms(5 * 60 * 1000);
  EXPECT_TRUE(poll_tries(false));
}

TEST(GuelmaHeater, AClockWriteIsTakenUnlessTheAnswerHoldsAnotherTimeOrAnotherRegister) {
  std::vector<uint8_t> a_second_on = BRIDGE_CLOCK_WRITE;
  a_second_on[4]++;
  std::vector<uint8_t> a_minute_on = BRIDGE_CLOCK_WRITE;
  a_minute_on[5]++;
  const std::vector<uint8_t> cut_short(BRIDGE_CLOCK_WRITE.begin(), BRIDGE_CLOCK_WRITE.begin() + 6);
  const std::vector<uint8_t> another_register = {0x0C, 0x61, 0x00, 0x53, 0x00};
  for (const auto &[ack, taken, reason] :
       {std::tuple{BRIDGE_CLOCK_WRITE, true, ""}, std::tuple{a_second_on, true, ""},
        std::tuple{a_minute_on, false, "with another value [0D 11 13 0C 05 0C EA 07 ]"},
        std::tuple{cut_short, false, "with another value [0D 10 ]"},
        std::tuple{another_register, false, "for another register"}}) {
    esphome::test_clock::ManualClock clock;
    HeaterControllerFixture fx;
    make_guelma_asking_for_its_clock(fx);
    test::LogCapture log(/*with_text=*/true);
    queue_corpus_poll(fx);
    fx.queue_register_ack(ack);

    EXPECT_TRUE(fx.controller.poll("ABC123"));
    EXPECT_EQ(logged(log, "clock set to 2026-12-12 19:16:13"), taken);
    EXPECT_TRUE(taken || logged(log, reason)) << reason;

    const size_t before = clock_frames(fx);
    esphome::test_clock::advance_ms(5 * 60 * 1000);
    queue_later_poll(fx);
    queue_clock_ack(fx);
    EXPECT_TRUE(fx.controller.poll("ABC123"));
    EXPECT_EQ(clock_frames(fx) > before, !taken) << "a write that was not taken stays due";
  }
}

TEST(GuelmaHeater, NoClockFrameWithoutAskingOrWithoutAValidHubTime) {
  {
    HeaterControllerFixture fx;  // did not ask
    make_guelma(fx);
    fx.wall_clock_now = BRIDGE_CLOCK;
    queue_corpus_poll(fx);
    EXPECT_TRUE(fx.controller.poll("ABC123"));
    EXPECT_EQ(clock_frames(fx), 0u);
  }
  {
    HeaterControllerFixture fx;  // asked; the time source has no time yet
    make_guelma(fx);
    fx.controller.enable_clock_sync("ABC123");
    queue_corpus_poll(fx);
    EXPECT_TRUE(fx.controller.poll("ABC123"));
    EXPECT_EQ(clock_frames(fx), 0u);
  }
  {
    HeaterControllerFixture fx(/*with_time_source=*/false);  // no `time_id:`
    make_guelma(fx);
    fx.controller.enable_clock_sync("ABC123");
    fx.wall_clock_now = BRIDGE_CLOCK;
    queue_corpus_poll(fx);
    EXPECT_TRUE(fx.controller.poll("ABC123"));
    EXPECT_EQ(clock_frames(fx), 0u);
  }
}

// === The shower range: a target's count on the heater's own scale ===

namespace {

const std::vector<uint8_t> GUELMA_SHOWER_RANGE = {0x0C, 0x60, 0x00, 0x42, 0x00, 0x02, 0x00, 0x04};
const std::vector<uint8_t> MALICIO_SHOWER_RANGE = {0x0C, 0x60, 0x00, 0x42, 0x00, 0x01, 0x00, 0x03};

/// A Guelma-model heater in manual mode whose shower range has not been read.
IoDevice *heater_without_range(HeaterControllerFixture &fx) {
  IoDevice *dev = guelma_in(fx, DhwMode::MANUAL_ECO_OFF);
  EXPECT_TRUE(clear_register_reading(*dev, DeviceRegister::DHW_SHOWER_RANGE));
  return dev;
}

}  // namespace

TEST(GuelmaHeater, OnlyARangeOfThreeCountsGivesTheStepsTheirTemperatures) {
  HeaterControllerFixture fx;
  IoDevice *dev = heater_without_range(fx);
  EXPECT_EQ(register_scale_shift(*dev, DeviceRegister::DHW_MANUAL_SHOWERS), std::nullopt) << "not read yet";
  const std::vector<std::pair<std::vector<uint8_t>, std::optional<int>>> ranges = {
      {{0x00, 0x02, 0x00, 0x04}, 0},              // a Sauter Guelma
      {{0x00, 0x01, 0x00, 0x03}, -1},             // a Thermor Malicio
      {{0x00, 0x03, 0x00, 0x05}, 1},              // a higher start
      {{0x00, 0x01, 0x00, 0x04}, std::nullopt},   // four counts: the hub knows the temperatures of three
      {{0x00, 0x00, 0x00, 0x02}, std::nullopt},   // 0 counts no shower
      {{0x01, 0x01, 0x01, 0x03}, std::nullopt}};  // counts that are no byte
  for (const auto &[value, shift] : ranges) {
    store_shower_range(*dev, value);
    EXPECT_EQ(register_scale_shift(*dev, DeviceRegister::DHW_MANUAL_SHOWERS), shift)
        << static_cast<int>(value[1]) << " to " << static_cast<int>(value[3]);
  }
  EXPECT_EQ(register_scale_shift(*dev, DeviceRegister::DHW_MODE), std::optional<int>{0}) << "no range of its own";
}

TEST(GuelmaHeater, ATargetIsNotSentBeforeTheShowerRangeIsKnown) {
  HeaterControllerFixture fx;
  heater_without_range(fx);
  test::LogCapture log(/*with_text=*/true);

  EXPECT_NE(fx.controller.write_value("ABC123", DeviceReading::HOT_WATER_TARGET, 50.0F),
            HeaterWriteStepResult::ACCEPTED);
  EXPECT_TRUE(fx.radio.get_sent_data().empty());
  EXPECT_TRUE(logged(log, "has not reported its limit or range"));
}

TEST(GuelmaHeater, ThePollReadsTheShowerRangeOnceAfterItsRegisters) {
  HeaterControllerFixture fx;
  const IoDevice *dev = heater_without_range(fx);
  queue_corpus_poll(fx);
  fx.queue_register_ack(MALICIO_SHOWER_RANGE);

  EXPECT_TRUE(fx.controller.poll("ABC123"));
  const auto &sent = fx.radio.get_sent_data();
  ASSERT_EQ(sent.size(), CORPUS_POLL_READS + 1);
  EXPECT_EQ(sent_payload(sent.back(), 4), read_payload(0x42));
  EXPECT_EQ(reading_wire(*dev, DeviceReading::HOT_WATER_SHOWERS_LOWEST), 1);
  EXPECT_EQ(reading_wire(*dev, DeviceReading::HOT_WATER_SHOWERS_HIGHEST), 3);

  queue_later_poll(fx);
  EXPECT_TRUE(fx.controller.poll("ABC123"));
  for (size_t i = CORPUS_POLL_READS + 1; i < fx.radio.get_sent_data().size(); i++)
    EXPECT_NE(sent_payload(fx.radio.get_sent_data()[i], 4), read_payload(0x42)) << "read once";
}

TEST(GuelmaHeater, AMissedShowerRangeDoesNotFailThePollAndIsReadAtTheNextOne) {
  HeaterControllerFixture fx;
  const IoDevice *dev = heater_without_range(fx);
  queue_corpus_poll(fx);
  // Nothing answers the range.

  EXPECT_TRUE(fx.controller.poll("ABC123")) << "the range is no part of the poll's result";
  EXPECT_EQ(register_scale_shift(*dev, DeviceRegister::DHW_MANUAL_SHOWERS), std::nullopt);

  queue_later_poll(fx);
  fx.queue_register_ack(GUELMA_SHOWER_RANGE);
  EXPECT_TRUE(fx.controller.poll("ABC123"));
  EXPECT_EQ(register_scale_shift(*dev, DeviceRegister::DHW_MANUAL_SHOWERS), std::optional<int>{0});
}

TEST(GuelmaHeater, AShowerRangeAnsweredWithItsFirstHalfAloneIsReadAgain) {
  HeaterControllerFixture fx;
  const IoDevice *dev = heater_without_range(fx);
  queue_corpus_poll(fx);
  fx.queue_register_ack({0x0C, 0x60, 0x00, 0x42, 0x00, 0x01});

  EXPECT_TRUE(fx.controller.poll("ABC123"));
  EXPECT_EQ(register_scale_shift(*dev, DeviceRegister::DHW_MANUAL_SHOWERS), std::nullopt);

  queue_later_poll(fx);
  fx.queue_register_ack(MALICIO_SHOWER_RANGE);
  EXPECT_TRUE(fx.controller.poll("ABC123"));
  EXPECT_EQ(register_scale_shift(*dev, DeviceRegister::DHW_MANUAL_SHOWERS), std::optional<int>{-1});
}

TEST(GuelmaHeater, AShowerRangeTheHubDoesNotKnowLeavesTheTargetUnsent) {
  HeaterControllerFixture fx;
  IoDevice *dev = guelma_in(fx, DhwMode::MANUAL_ECO_OFF);
  store_shower_range(*dev, {0x00, 0x01, 0x00, 0x05});

  for (const float celsius : {50.0F, 60.0F, 70.0F})
    EXPECT_EQ(fx.controller.write_value("ABC123", DeviceReading::HOT_WATER_TARGET, celsius),
              HeaterWriteStepResult::NOT_SENT);
  // The register written directly is judged by the same rule.
  EXPECT_EQ(fx.controller.send_heating_command("ABC123", DeviceRegister::DHW_MANUAL_SHOWERS, 50.0F),
            HeaterWriteStepResult::NOT_SENT);
  EXPECT_TRUE(fx.radio.get_sent_data().empty());
}

TEST(GuelmaHeater, OnAMalicioFiftySixtyAndSeventyDegreesAreOneTwoAndThreeShowers) {
  // A Thermor Malicio reports 1 to 3 (corpus thermor_malicio_exchange_register_read); 50 C written as 2 showers made
  // it heat to 60 C.
  for (const auto &[target, showers] :
       {std::pair{50.0F, uint8_t{1}}, std::pair{60.0F, uint8_t{2}}, std::pair{70.0F, uint8_t{3}}}) {
    HeaterControllerFixture fx;
    IoDevice *dev = guelma_in(fx, DhwMode::MANUAL_ECO_OFF);
    store_shower_range(*dev, {0x00, 0x01, 0x00, 0x03});
    fx.queue_register_ack(write_payload(0x48, showers));

    EXPECT_EQ(fx.controller.write_value("ABC123", DeviceReading::HOT_WATER_TARGET, target),
              HeaterWriteStepResult::ACCEPTED);
    ASSERT_FALSE(fx.radio.get_sent_data().empty());
    EXPECT_EQ(sent_payload(fx.radio.get_sent_data().front(), 5), write_payload(0x48, showers)) << target;
  }
}

// === The readings read when an entity asks (a Thermor Malicio's, corpus
// thermor_malicio_exchange_bridge_register_reads)

namespace {

/// Queue the answers of a Guelma's poll registers, as ThePollReadsItsRegistersInOrderAndSendsNoStatusRead reads them.
void queue_guelma_poll(HeaterControllerFixture &fx) {
  fx.queue_register_ack({0x0C, 0x60, 0x00, 0x17, 0x01, 0x8E});
  fx.queue_register_ack({0x0C, 0x60, 0x00, 0x06, 0x02});
  fx.queue_register_ack({0x0C, 0x60, 0x00, 0x49, 0x02, 0xBC});
  fx.queue_register_ack({0x0C, 0x60, 0x00, 0x52, 0x00});
  fx.queue_register_ack({0x0C, 0x60, 0x00, 0x53, 0x00});
  fx.queue_register_ack({0x0C, 0x60, 0x00, 0x49, 0x02, 0xBC});
  fx.queue_register_ack({0x0C, 0x60, 0x00, 0x53, 0x00});
  fx.queue_register_ack({0x0C, 0x60, 0x00, 0x46, 0x02});
  fx.queue_register_ack({0x0C, 0x60, 0x00, 0x4A, 0x02});
  fx.queue_register_ack({0x0C, 0x60, 0x00, 0x49, 0x02, 0xBC});
  fx.queue_register_ack({0x0C, 0x60, 0x00, 0x4A, 0x02});
  fx.queue_register_ack({0x0C, 0x60, 0x00, 0x32, 0x05, 0xDC});
  fx.queue_register_ack({0x0C, 0x60, 0x00, 0x04, 0x00, 0xEA, 0x94, 0x74});
}

constexpr size_t GUELMA_POLL_READS = 13;

}  // namespace

TEST(GuelmaHeater, TheReadingsAnEntityAsksForAreReadAfterThePollsRegisters) {
  HeaterControllerFixture fx;
  const IoDevice *dev = make_guelma(fx);
  fx.controller.enable_device_reading("ABC123", DeviceReading::HOT_WATER_SECOND_TEMPERATURE);
  fx.controller.enable_device_reading("ABC123", DeviceReading::HOT_WATER_VOLUME);
  queue_guelma_poll(fx);
  fx.queue_register_ack({0x0C, 0x60, 0x00, 0x01, 0x00, 0x48});  // 72 L at 40 C
  fx.queue_register_ack({0x0C, 0x60, 0x00, 0x45, 0x01, 0xAD});  // 42.9 C

  EXPECT_TRUE(fx.controller.poll("ABC123"));

  const auto &sent = fx.radio.get_sent_data();
  ASSERT_EQ(sent.size(), GUELMA_POLL_READS + 2);
  EXPECT_EQ(sent_payload(sent[GUELMA_POLL_READS], 4), read_payload(0x01)) << "in the order of the registers";
  EXPECT_EQ(sent_payload(sent[GUELMA_POLL_READS + 1], 4), read_payload(0x45));
  EXPECT_FLOAT_EQ(*reading_value(*dev, DeviceReading::HOT_WATER_VOLUME), 72.0F);
  EXPECT_FLOAT_EQ(*reading_value(*dev, DeviceReading::HOT_WATER_SECOND_TEMPERATURE), 42.9F);
}

TEST(GuelmaHeater, AnAskedReadingTheHeaterAnswersEmptyIsNotAskedAgainAndThePollSucceeds) {
  HeaterControllerFixture fx;
  IoDevice *dev = make_guelma(fx);
  fx.controller.enable_device_reading("ABC123", DeviceReading::HOT_WATER_FAULT_CODE);
  queue_guelma_poll(fx);
  fx.queue_register_ack({0x0C, 0x60, 0x00, 0x02});  // a heater without the register: no value bytes

  EXPECT_TRUE(fx.controller.poll("ABC123")) << "an asked reading is no part of the poll's result";
  EXPECT_FALSE(register_reading_wanted(*dev, DeviceRegister::DHW_FAULT)) << "not asked again until the next boot";
}

TEST(GuelmaHeater, TheAntiLegionellaSettingIsNotReadUnlessAnEntityAsks) {
  HeaterControllerFixture fx;
  make_guelma(fx);
  queue_guelma_poll(fx);

  EXPECT_TRUE(fx.controller.poll("ABC123"));

  EXPECT_EQ(fx.radio.get_sent_data().size(), GUELMA_POLL_READS) << "no read of register 0x0C";
}

TEST(GuelmaHeater, TheAntiLegionellaSettingIsReadAsTheHeaterReportsIt) {
  HeaterControllerFixture fx;
  const IoDevice *dev = make_guelma(fx);
  fx.controller.enable_device_reading("ABC123", DeviceReading::HOT_WATER_ANTI_LEGIONELLA);
  queue_guelma_poll(fx);
  fx.queue_register_ack({0x0C, 0x60, 0x00, 0x0C, 0x01});  // 1, as the Malicio answers (corpus)

  EXPECT_TRUE(fx.controller.poll("ABC123"));

  const auto &sent = fx.radio.get_sent_data();
  ASSERT_EQ(sent.size(), GUELMA_POLL_READS + 1);
  EXPECT_EQ(sent_payload(sent[GUELMA_POLL_READS], 4), read_payload(0x0C));
  EXPECT_FLOAT_EQ(*reading_value(*dev, DeviceReading::HOT_WATER_ANTI_LEGIONELLA), 1.0F);
}

TEST(GuelmaHeater, TheAntiLegionellaSettingIsNotAskedAgainAfterAnEmptyAnswer) {
  HeaterControllerFixture fx;
  IoDevice *dev = make_guelma(fx);
  fx.controller.enable_device_reading("ABC123", DeviceReading::HOT_WATER_ANTI_LEGIONELLA);
  queue_guelma_poll(fx);
  fx.queue_register_ack({0x0C, 0x60, 0x00, 0x0C});  // a heater without the register: no value bytes

  EXPECT_TRUE(fx.controller.poll("ABC123"));
  EXPECT_FALSE(register_reading_wanted(*dev, DeviceRegister::DHW_ANTI_LEGIONELLA));
  EXPECT_FALSE(reading_value(*dev, DeviceReading::HOT_WATER_ANTI_LEGIONELLA).has_value());
}

TEST(GuelmaHeater, TheReportedModelNameIsReadOnceWhenATextSensorAsks) {
  HeaterControllerFixture fx;
  IoDevice *dev = make_guelma(fx);
  fx.controller.enable_model_name("ABC123");
  ASSERT_TRUE(dev->model_name_wanted);
  queue_guelma_poll(fx);
  fx.queue_register_ack({0x0C, 0x60, 0x00, 0x40, 'M', 'A', 'L', 'I', 'C', 'I', 'O', ' '});  // corpus

  EXPECT_TRUE(fx.controller.poll("ABC123"));

  EXPECT_TRUE(dev->model_checked);
  EXPECT_EQ(dev->reported_model_name, "MALICIO") << "the padding is trimmed";
  const auto &sent = fx.radio.get_sent_data();
  ASSERT_EQ(sent.size(), GUELMA_POLL_READS + 1);
  EXPECT_EQ(sent_payload(sent[GUELMA_POLL_READS], 4), read_payload(0x40));

  queue_later_poll(fx);
  EXPECT_TRUE(fx.controller.poll("ABC123"));
  EXPECT_EQ(fx.radio.get_sent_data().size(), GUELMA_POLL_READS + 1 + 9) << "read once";
}

TEST(GuelmaHeater, TheModelNameIsTriedAtMostAFewTimesWhenTheHeaterDoesNotAnswer) {
  HeaterControllerFixture fx;
  IoDevice *dev = make_guelma(fx);
  fx.controller.enable_model_name("ABC123");
  const auto name_reads = [&fx] {
    size_t count = 0;
    for (const auto &frame : fx.radio.get_sent_data())
      count += sent_payload(frame, 4) == read_payload(0x40) ? 1 : 0;
    return count;
  };
  queue_guelma_poll(fx);  // the name read at its end is not answered
  fx.controller.poll("ABC123");
  for (uint8_t run = 1; run < decisions::HEATER_MODEL_CHECK_MAX_RUNS; run++) {
    queue_later_poll(fx);
    fx.controller.poll("ABC123");
  }
  EXPECT_EQ(dev->model_check_attempts, decisions::HEATER_MODEL_CHECK_MAX_RUNS);
  EXPECT_FALSE(dev->model_checked);
  const size_t reads = name_reads();
  EXPECT_GE(reads, decisions::HEATER_MODEL_CHECK_MAX_RUNS);

  queue_later_poll(fx);
  fx.controller.poll("ABC123");
  EXPECT_EQ(name_reads(), reads) << "no run after the last";
  EXPECT_TRUE(dev->reported_model_name.empty());
}

TEST(GuelmaHeater, NoNameIsReadWithoutATextSensorThatAsks) {
  HeaterControllerFixture fx;
  IoDevice *dev = make_guelma(fx);
  EXPECT_FALSE(dev->model_name_wanted);
  queue_guelma_poll(fx);
  EXPECT_TRUE(fx.controller.poll("ABC123"));
  EXPECT_EQ(fx.radio.get_sent_data().size(), GUELMA_POLL_READS);
  fx.controller.enable_model_name("NOPE00");  // an unknown device: nothing happens
  EXPECT_FALSE(dev->model_name_wanted);
}
