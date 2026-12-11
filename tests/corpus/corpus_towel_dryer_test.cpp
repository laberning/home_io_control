/// @file corpus_towel_dryer_test.cpp
/// @brief The towel-dryer registers of the heater codec (device_heating.h) and the TOWEL_DRYER heating
/// profile (device_heating_profiles.h) against real replies from two Atlantic Adelis towel dryers
/// (issue #202).
///
/// Only the replies were logged, so these captures pin the decoders and the profile's mapping, not
/// the requests or the exchange. The reporter read the display in the same session, which is what each
/// expectation below compares with.

#include "corpus_generated.h"
#include "corpus_test_helpers.h"
#include "heating_profiles.h"
#include "reading_store.h"
#include "decisions_pairing.h"
#include "decisions_registers.h"
#include "decisions_status.h"
#include "heater_controller.h"
#include "proto_frame.h"
#include "device_heating.h"
#include "device_heating_profiles.h"
#include "proto_private_registers.h"

#include <gtest/gtest.h>

#include <cmath>
#include <cstring>
#include <optional>
#include <span>
#include <string>

using namespace esphome::home_io_control;

namespace {

/// The HVAC mode the towel-dryer profile shows for a captured reply of register 0x0136.
template<size_t N> HeatingHvacMode shown_mode(const uint8_t (&bytes)[N]) {
  const auto wire = static_cast<uint8_t>(corpus_test::value_of(bytes, DeviceRegister::TOWEL_MODE));
  const HeatingObservedState *state = find_observed_state(test::towel_dryer_profile(), wire);
  EXPECT_NE(state, nullptr) << "mode value " << static_cast<unsigned>(wire);
  return state != nullptr ? state->hvac : HeatingHvacMode::OFF;
}

/// The preset the towel-dryer profile shows for a captured reply of register 0x013E.
template<size_t N> HeatingPresetEntry shown_preset(const uint8_t (&bytes)[N]) {
  const HeatingProfile &profile = test::towel_dryer_profile();
  const auto wire = static_cast<uint8_t>(corpus_test::value_of(bytes, DeviceRegister::TEMPORARY_STATE));
  const HeatingObservedState *state = find_observed_preset(profile, wire);
  EXPECT_NE(state, nullptr) << "temporary state " << static_cast<unsigned>(wire);
  return state != nullptr ? profile.presets[state->preset] : profile.presets[0];
}

/// The heating level a captured status reply (`status_mp_fp`) carries as its main parameter.
template<size_t N> uint8_t status_level(const uint8_t (&bytes)[N]) {
  const IoFrame frame = corpus_test::frame_of(bytes);
  // data: [status][b1][MP hi][MP lo]...
  EXPECT_GE(frame.data_len, 4u);
  const auto level =
      decode_status_reading(DeviceReading::HEATING_LEVEL, std::span<const uint8_t>(frame.data + 2, 2),
                            HEATING_LEVEL_MP_PREFIX, HEATING_TEMPERATURE_RANGE_MIN_C, HEATING_TEMPERATURE_RANGE_MAX_C);
  EXPECT_TRUE(level.has_value());
  return static_cast<uint8_t>(level.value_or(0xFF));
}

/// A towel dryer in PROG with no timed run, holding comfort setpoint `comfort_c`, reporting `in_force` in
/// register 0x0137.
template<size_t N> IoDevice programme_readings(float comfort_c, const uint8_t (&in_force)[N]) {
  IoDevice readings;
  readings.type = DeviceType::ELECTRICAL_HEATER;
  readings.subtype = 1;
  readings.model = DeviceModel::TOWEL_DRYER;
  test::store_reading(readings, DeviceReading::TOWEL_MODE, static_cast<int16_t>(TowelDryerMode::PROG));
  test::store_reading(readings, DeviceReading::TEMPORARY_STATE, static_cast<int16_t>(HeatingTemporaryState::NONE));
  test::store_reading(readings, DeviceReading::SETPOINT, comfort_c);
  test::store_reading(readings, DeviceRegister::TOWEL_TEMPERATURE_IN_FORCE,
                      corpus_test::value_of(in_force, DeviceRegister::TOWEL_TEMPERATURE_IN_FORCE));
  return readings;
}

/// What a target set on a towel dryer with these readings plans to write. The readings carry a 0x0137 reply, so
/// the dryer has reported its temperature in force, and the level of the status read that period gives.
HeatingWritePlan plan_target_from(IoDevice dev) {
  test::set_in_force_support(dev, InForceSupport::REPORTED);
  return plan_heating_write(*find_heating_profile(dev), {.kind = HeatingWriteKind::TARGET, .target_c = 18.0F},
                            heating_device_facts(&dev, true));
}

/// The value a captured write (CMD_WRITE_PRIVATE) of `fn` carries, decoded through the register's row; nullopt when the
/// frame is no write of that register.
template<size_t N> std::optional<float> written_value(const uint8_t (&bytes)[N], DeviceRegister fn) {
  const IoFrame frame = corpus_test::frame_of(bytes);
  uint8_t request[PRIVATE_REGISTER_PAYLOAD_MAX_SIZE];
  if (frame.cmd != CMD_WRITE_PRIVATE || encode_heating_read(fn, request) != PRIVATE_REGISTER_HEADER_SIZE ||
      frame.data_len <= PRIVATE_REGISTER_HEADER_SIZE || frame.data[1] != PRIVATE_REGISTER_DIRECTION_SET ||
      frame.data[0] != request[0] || frame.data[2] != request[2] || frame.data[3] != request[3])
    return std::nullopt;
  return decode_register_value(fn, std::span<const uint8_t>(frame.data + PRIVATE_REGISTER_HEADER_SIZE,
                                                            frame.data_len - PRIVATE_REGISTER_HEADER_SIZE));
}

/// Whether the encoder builds exactly the payload of a captured write of `value` to `fn`.
template<size_t N> bool encoder_builds_the_write(const uint8_t (&bytes)[N], DeviceRegister fn, float value) {
  const IoFrame frame = corpus_test::frame_of(bytes);
  uint8_t encoded[PRIVATE_REGISTER_PAYLOAD_MAX_SIZE];
  const size_t length = encode_heating_write(fn, value, encoded);
  return length == frame.data_len && frame.cmd == CMD_WRITE_PRIVATE && memcmp(encoded, frame.data, length) == 0;
}

/// Whether a captured acknowledgement (CMD_WRITE_PRIVATE_ACK) echoes the captured write before it.
template<size_t N, size_t M> bool acknowledges(const uint8_t (&write)[N], const uint8_t (&ack)[M]) {
  const IoFrame request = corpus_test::frame_of(write);
  const IoFrame reply = corpus_test::frame_of(ack);
  return reply.cmd == CMD_WRITE_PRIVATE_ACK && reply.data_len == request.data_len &&
         memcmp(reply.data, request.data, request.data_len) == 0;
}

}  // namespace

// === A towel dryer's weather display (issue #285) ===

TEST(CorpusTowelDryer, TheBridgesWeatherWritesAreWhatTheEncoderBuildsForTheSameValues) {
  using namespace corpus;
  // One set: the maximum 10, the minimum 5 and the condition code 13, each as its register's row decodes the write.
  EXPECT_EQ(written_value(thermor_allure_exchange_weather_forecast_write_frame0_bytes,
                          DeviceRegister::WEATHER_MAX_TEMPERATURE),
            std::optional<float>(10.0F));
  EXPECT_EQ(written_value(thermor_allure_exchange_weather_forecast_write_frame2_bytes,
                          DeviceRegister::WEATHER_MIN_TEMPERATURE),
            std::optional<float>(5.0F));
  EXPECT_EQ(
      written_value(thermor_allure_exchange_weather_forecast_write_frame3_bytes, DeviceRegister::WEATHER_CONDITION),
      std::optional<float>(13.0F));
  EXPECT_TRUE(encoder_builds_the_write(thermor_allure_exchange_weather_forecast_write_frame0_bytes,
                                       DeviceRegister::WEATHER_MAX_TEMPERATURE, 10.0F));
  EXPECT_TRUE(encoder_builds_the_write(thermor_allure_exchange_weather_forecast_write_frame2_bytes,
                                       DeviceRegister::WEATHER_MIN_TEMPERATURE, 5.0F));
  EXPECT_TRUE(encoder_builds_the_write(thermor_allure_exchange_weather_forecast_write_frame3_bytes,
                                       DeviceRegister::WEATHER_CONDITION,
                                       weather_condition_code("sun_cloud_rain").value()));
  // A condition code is a write of the name's code: 13 is the code the hub sends for the icon the bridge sent it for.
  EXPECT_STREQ(weather_condition_name(13), "sun_cloud_rain");
}

TEST(CorpusTowelDryer, ANegativeMinimumIsATwosComplementByteTheEncoderReproduces) {
  using namespace corpus;
  EXPECT_EQ(written_value(thermor_allure_exchange_weather_forecast_write_negative_minimum_frame0_bytes,
                          DeviceRegister::WEATHER_MAX_TEMPERATURE),
            std::optional<float>(5.0F));
  EXPECT_EQ(written_value(thermor_allure_exchange_weather_forecast_write_negative_minimum_frame1_bytes,
                          DeviceRegister::WEATHER_MIN_TEMPERATURE),
            std::optional<float>(-3.0F))
      << "FD is -3";
  EXPECT_EQ(written_value(thermor_allure_exchange_weather_forecast_write_negative_minimum_frame3_bytes,
                          DeviceRegister::WEATHER_CONDITION),
            std::optional<float>(6.0F));
  EXPECT_TRUE(encoder_builds_the_write(thermor_allure_exchange_weather_forecast_write_negative_minimum_frame0_bytes,
                                       DeviceRegister::WEATHER_MAX_TEMPERATURE, 5.0F));
  EXPECT_TRUE(encoder_builds_the_write(thermor_allure_exchange_weather_forecast_write_negative_minimum_frame1_bytes,
                                       DeviceRegister::WEATHER_MIN_TEMPERATURE, -3.0F));
  EXPECT_TRUE(encoder_builds_the_write(thermor_allure_exchange_weather_forecast_write_negative_minimum_frame3_bytes,
                                       DeviceRegister::WEATHER_CONDITION, weather_condition_code("cloud").value()));
}

TEST(CorpusTowelDryer, TheDryerEchoesEachWeatherWriteItAcknowledgesAndTheEchoDecodesAsTheValue) {
  using namespace corpus;
  EXPECT_TRUE(acknowledges(thermor_allure_exchange_weather_forecast_write_frame0_bytes,
                           thermor_allure_exchange_weather_forecast_write_frame1_bytes));
  EXPECT_TRUE(acknowledges(thermor_allure_exchange_weather_forecast_write_frame3_bytes,
                           thermor_allure_exchange_weather_forecast_write_frame4_bytes));
  EXPECT_TRUE(acknowledges(thermor_allure_exchange_weather_forecast_write_negative_minimum_frame1_bytes,
                           thermor_allure_exchange_weather_forecast_write_negative_minimum_frame2_bytes));
  EXPECT_TRUE(acknowledges(thermor_allure_exchange_weather_forecast_write_negative_minimum_frame3_bytes,
                           thermor_allure_exchange_weather_forecast_write_negative_minimum_frame4_bytes));
  EXPECT_FLOAT_EQ(corpus_test::value_of(thermor_allure_exchange_weather_forecast_write_frame1_bytes,
                                        DeviceRegister::WEATHER_MAX_TEMPERATURE),
                  10.0F);
  EXPECT_FLOAT_EQ(corpus_test::value_of(thermor_allure_exchange_weather_forecast_write_frame4_bytes,
                                        DeviceRegister::WEATHER_CONDITION),
                  13.0F);
  EXPECT_FLOAT_EQ(corpus_test::value_of(thermor_allure_exchange_weather_forecast_write_negative_minimum_frame2_bytes,
                                        DeviceRegister::WEATHER_MIN_TEMPERATURE),
                  -3.0F);
  EXPECT_FLOAT_EQ(corpus_test::value_of(thermor_allure_exchange_weather_forecast_write_negative_minimum_frame4_bytes,
                                        DeviceRegister::WEATHER_CONDITION),
                  6.0F);
}

TEST(CorpusTowelDryer, TheStatusReadNamesTheProgrammePeriodAsAHeatingLevel) {
  EXPECT_EQ(status_level(corpus::atlantic_adelis_probe_status_mp_fp_programme_frame0_bytes), heating_level::COMFORT);
  EXPECT_EQ(status_level(corpus::atlantic_adelis_probe_status_mp_fp_programme_frame1_bytes), heating_level::COMFORT)
      << "the same at 18 C as at 19 C: the level names the period, not the temperature";
  EXPECT_EQ(status_level(corpus::atlantic_adelis_probe_status_mp_fp_programme_frame2_bytes), heating_level::ECO);
}

TEST(CorpusTowelDryer, Register0137HoldsTheTemperatureInForceAndTheSetbackIsInTenths) {
  EXPECT_FLOAT_EQ(corpus_test::value_of(corpus::atlantic_adelis_probe_temperature_in_force_frame0_bytes,
                                        DeviceRegister::TOWEL_TEMPERATURE_IN_FORCE),
                  20.0F)
      << "comfort period";
  EXPECT_FLOAT_EQ(corpus_test::value_of(corpus::atlantic_adelis_probe_temperature_in_force_frame1_bytes,
                                        DeviceRegister::TOWEL_TEMPERATURE_IN_FORCE),
                  16.5F)
      << "eco period";
  EXPECT_FLOAT_EQ(
      corpus_test::value_of(corpus::atlantic_adelis_probe_register_01_sweep_frame4_bytes, DeviceRegister::ECO_SETBACK),
      3.5F);
  EXPECT_FLOAT_EQ(corpus_test::value_of(corpus::atlantic_adelis_probe_register_01_sweep_drying_frame4_bytes,
                                        DeviceRegister::ECO_SETBACK),
                  3.5F)
      << "both units hold the same setback";
}

TEST(CorpusTowelDryer, ATemporaryOverrideIsHeldInRegister011DAndTheComfortSetpointKeepsItsOwnValue) {
  using corpus_test::value_of;
  EXPECT_FLOAT_EQ(
      value_of(corpus::atlantic_adelis_probe_temporary_override_held_frame1_bytes, DeviceRegister::DEROGATED_SETPOINT),
      16.5F)
      << "the override the display showed";
  EXPECT_FLOAT_EQ(value_of(corpus::atlantic_adelis_probe_temporary_override_held_frame2_bytes,
                           DeviceRegister::TEMPERATURE_IN_FORCE),
                  16.5F);
  EXPECT_FLOAT_EQ(value_of(corpus::atlantic_adelis_probe_temporary_override_held_frame3_bytes,
                           DeviceRegister::TOWEL_TEMPERATURE_IN_FORCE),
                  16.5F)
      << "the temperature in force follows the override";
  EXPECT_FLOAT_EQ(
      value_of(corpus::atlantic_adelis_probe_temporary_override_held_frame0_bytes, DeviceRegister::COMFORT_SETPOINT),
      17.5F)
      << "the comfort setpoint is not the temperature in force while an override holds";
  EXPECT_FLOAT_EQ(
      value_of(corpus::atlantic_adelis_probe_register_01_sweep_frame61_bytes, DeviceRegister::DEROGATED_SETPOINT), 0.0F)
      << "an idle dryer reads 0 there";
}

TEST(CorpusTowelDryer, FrostFreeAndSummerAreTheManualModeAtTheirOwnSetpoints) {
  using corpus_test::value_of;
  EXPECT_EQ(shown_mode(corpus::atlantic_adelis_probe_frost_free_and_summer_frame1_bytes), HeatingHvacMode::HEAT)
      << "frost-free";
  EXPECT_EQ(shown_mode(corpus::atlantic_adelis_probe_frost_free_and_summer_frame4_bytes), HeatingHvacMode::HEAT)
      << "summer";
  EXPECT_FLOAT_EQ(
      value_of(corpus::atlantic_adelis_probe_frost_free_and_summer_frame0_bytes, DeviceRegister::COMFORT_SETPOINT),
      7.0F);
  EXPECT_FLOAT_EQ(value_of(corpus::atlantic_adelis_probe_frost_free_and_summer_frame2_bytes,
                           DeviceRegister::TOWEL_TEMPERATURE_IN_FORCE),
                  7.0F);
  EXPECT_FLOAT_EQ(
      value_of(corpus::atlantic_adelis_probe_frost_free_and_summer_frame3_bytes, DeviceRegister::COMFORT_SETPOINT),
      0.0F);
  EXPECT_FLOAT_EQ(value_of(corpus::atlantic_adelis_probe_frost_free_and_summer_frame5_bytes,
                           DeviceRegister::TOWEL_TEMPERATURE_IN_FORCE),
                  0.0F)
      << "summer is a setpoint of 0 C, below the 7 C the hub offers";
}

/// A towel dryer record that has folded in one captured status reply.
template<size_t N> IoDevice device_after_status(const uint8_t (&bytes)[N]) {
  IoDevice dev;
  dev.type = DeviceType::ELECTRICAL_HEATER;
  dev.subtype = 1;
  dev.model = DeviceModel::TOWEL_DRYER;
  apply_register_heater_status_reply("BD684B", dev, corpus_test::frame_of(bytes), true);
  return dev;
}

TEST(CorpusTowelDryer, TheStatusReplyIsTheLevelTheSensorShows) {
  const struct {
    IoDevice dev;
    const char *name;
  } levels[] = {
      {device_after_status(corpus::atlantic_adelis_probe_status_mp_fp_programme_frame0_bytes), "comfort"},
      {device_after_status(corpus::atlantic_adelis_probe_status_mp_fp_programme_frame1_bytes), "comfort"},
      {device_after_status(corpus::atlantic_adelis_probe_status_mp_fp_programme_frame2_bytes), "eco"},
      {device_after_status(corpus::atlantic_adelis_probe_status_mp_fp_frame0_bytes), "boost"},
  };
  for (const auto &level : levels) {
    ASSERT_GE(test::wire_read(level.dev, DeviceReading::HEATING_LEVEL), 0);
    EXPECT_STREQ(heating_level_name(static_cast<uint8_t>(test::wire_read(level.dev, DeviceReading::HEATING_LEVEL))),
                 level.name);
  }
}

TEST(CorpusTowelDryer, TheProgrammeTargetIsTheTemperatureInForceInBothPeriodsAndAFreshTargetFollowsThePeriod) {
  const HeatingProfile &profile = test::towel_dryer_profile();
  IoDevice comfort = programme_readings(20.0F, corpus::atlantic_adelis_probe_temperature_in_force_frame0_bytes);
  test::store_reading(
      comfort, DeviceReading::HEATING_LEVEL,
      test::wire_read(device_after_status(corpus::atlantic_adelis_probe_status_mp_fp_programme_frame0_bytes),
                      DeviceReading::HEATING_LEVEL));
  EXPECT_FLOAT_EQ(programme_temperature_in_force(profile, comfort), 20.0F);
  const HeatingWritePlan comfort_plan = plan_target_from(comfort);
  EXPECT_EQ(comfort_plan.register_fn, DeviceRegister::COMFORT_SETPOINT)
      << "a target set in a comfort period changes the comfort temperature: the dryer ignores an override there";
  EXPECT_FALSE(comfort_plan.temporary_override);

  IoDevice eco = programme_readings(20.0F, corpus::atlantic_adelis_probe_temperature_in_force_frame1_bytes);
  test::store_reading(
      eco, DeviceReading::HEATING_LEVEL,
      test::wire_read(device_after_status(corpus::atlantic_adelis_probe_status_mp_fp_programme_frame2_bytes),
                      DeviceReading::HEATING_LEVEL));
  EXPECT_FLOAT_EQ(programme_temperature_in_force(profile, eco), 16.5F);
  const HeatingWritePlan eco_plan = plan_target_from(eco);
  EXPECT_EQ(eco_plan.register_fn, DeviceRegister::DEROGATED_SETPOINT) << "a target set in an eco period is an override";
  EXPECT_TRUE(eco_plan.temporary_override);
}

TEST(CorpusTowelDryer, TheRegisterIsNoTemperatureInBoostOrDryingAndTheProfileNeverShowsIt) {
  // 0x0137 reads 1 in boost (first unit) and 2 in drying (second unit).
  const HeatingProfile &profile = test::towel_dryer_profile();
  struct Run {
    float in_force;
    HeatingTemporaryState state;
  };
  const Run runs[] = {
      {corpus_test::value_of(corpus::atlantic_adelis_probe_register_01_sweep_frame23_bytes,
                             DeviceRegister::TOWEL_TEMPERATURE_IN_FORCE),
       HeatingTemporaryState::BOOST},
      {corpus_test::value_of(corpus::atlantic_adelis_probe_register_01_sweep_drying_frame55_bytes,
                             DeviceRegister::TOWEL_TEMPERATURE_IN_FORCE),
       HeatingTemporaryState::DRYING},
  };
  for (const Run &run : runs) {
    IoDevice readings;
    test::store_reading(readings, DeviceReading::TOWEL_MODE, static_cast<int16_t>(TowelDryerMode::PROG));
    test::store_reading(readings, DeviceReading::TEMPORARY_STATE, static_cast<int16_t>(run.state));
    test::store_reading(readings, DeviceReading::SETPOINT, 19.5F);
    test::store_reading(readings, DeviceReading::TOWEL_TEMPERATURE_IN_FORCE, run.in_force);
    EXPECT_LT(run.in_force, 1.0F) << "a count, not a temperature";
    EXPECT_FALSE(programme_period_active(profile, readings));
    EXPECT_TRUE(std::isnan(programme_temperature_in_force(profile, readings)));
  }
}

TEST(CorpusTowelDryer, EachDisplayedModeIsTheModeTheCardShows) {
  EXPECT_EQ(shown_mode(corpus::atlantic_adelis_probe_mode_reads_frame0_bytes), HeatingHvacMode::HEAT) << "MANUEL";
  EXPECT_EQ(shown_mode(corpus::atlantic_adelis_probe_mode_reads_frame2_bytes), HeatingHvacMode::AUTO)
      << "PROG, comfort period";
  EXPECT_EQ(shown_mode(corpus::atlantic_adelis_probe_mode_reads_frame4_bytes), HeatingHvacMode::AUTO)
      << "PROG, eco period";
  EXPECT_EQ(shown_mode(corpus::atlantic_adelis_probe_mode_reads_frame6_bytes), HeatingHvacMode::OFF) << "off";
}

TEST(CorpusTowelDryer, TheRadiatorModeRegisterReadsOffAsFourNotZero) {
  // Register 0x0100 follows the display too, but its off is 4: the profile reads 0x0136, never 0x0100.
  EXPECT_FLOAT_EQ(
      corpus_test::value_of(corpus::atlantic_adelis_probe_mode_reads_frame1_bytes, DeviceRegister::OPERATING_MODE),
      3.0F);
  EXPECT_FLOAT_EQ(
      corpus_test::value_of(corpus::atlantic_adelis_probe_mode_reads_frame3_bytes, DeviceRegister::OPERATING_MODE),
      2.0F);
  EXPECT_FLOAT_EQ(
      corpus_test::value_of(corpus::atlantic_adelis_probe_mode_reads_frame7_bytes, DeviceRegister::OPERATING_MODE),
      static_cast<float>(HeatingMode::OFF));
  EXPECT_EQ(test::towel_dryer_profile().mode_fn, DeviceRegister::TOWEL_MODE);
}

TEST(CorpusTowelDryer, BoostAndDryingShowAsTheirPresetsAndTheElementHeats) {
  // First unit (BB0B50) in boost; second unit (BD684B) drying.
  const HeatingPresetEntry boost = shown_preset(corpus::atlantic_adelis_probe_register_01_sweep_frame30_bytes);
  EXPECT_EQ(boost.id, HeatingPresetId::BOOST);
  const HeatingPresetEntry drying = shown_preset(corpus::atlantic_adelis_probe_register_01_sweep_drying_frame62_bytes);
  ASSERT_EQ(drying.id, HeatingPresetId::CUSTOM);
  EXPECT_STREQ(drying.custom_name, "Drying");

  EXPECT_FLOAT_EQ(corpus_test::value_of(corpus::atlantic_adelis_probe_register_01_sweep_frame70_bytes,
                                        DeviceRegister::WORKING_RATE),
                  100.0F);
  EXPECT_FLOAT_EQ(corpus_test::value_of(corpus::atlantic_adelis_probe_register_01_sweep_drying_frame38_bytes,
                                        DeviceRegister::WORKING_RATE),
                  100.0F);
  EXPECT_FLOAT_EQ(corpus_test::value_of(corpus::atlantic_adelis_probe_register_01_sweep_drying_frame23_bytes,
                                        DeviceRegister::REGULATOR_STATE),
                  0.0F)
      << "the regulator reads 'none' while the element runs: the action comes from the working rate";
  EXPECT_EQ(test::towel_dryer_profile().action_source, HeatingActionSource::WORKING_RATE);
}

TEST(CorpusTowelDryer, DryingLeavesTheBaseModeAndThePolledTemperaturesReadable) {
  EXPECT_EQ(shown_mode(corpus::atlantic_adelis_probe_register_01_sweep_drying_frame54_bytes), HeatingHvacMode::HEAT);
  EXPECT_FLOAT_EQ(corpus_test::value_of(corpus::atlantic_adelis_probe_register_01_sweep_drying_frame21_bytes,
                                        DeviceRegister::ROOM_TEMPERATURE),
                  19.75F);
  const float setpoint = corpus_test::value_of(corpus::atlantic_adelis_probe_register_01_sweep_drying_frame3_bytes,
                                               DeviceRegister::COMFORT_SETPOINT);
  EXPECT_FLOAT_EQ(setpoint, 19.0F);
  EXPECT_FLOAT_EQ(corpus_test::value_of(corpus::atlantic_adelis_probe_register_01_sweep_drying_frame2_bytes,
                                        DeviceRegister::MAX_SETPOINT),
                  28.0F);
}

TEST(CorpusTowelDryer, TheModelNameRegisterLogsAsOneLine) {
  for (const IoFrame &reply :
       {corpus_test::frame_of(corpus::atlantic_adelis_probe_register_01_sweep_frame57_bytes),
        corpus_test::frame_of(corpus::atlantic_adelis_probe_register_01_sweep_drying_frame25_bytes)}) {
    ASSERT_TRUE(private_reply_echoes_register(reply, HEATING_REGISTER_HIGH_BYTE, HEATING_REGISTER_MODEL_NAME));
    EXPECT_EQ(decisions::format_heater_model_name(reply.data + PRIVATE_REGISTER_VALUE_OFFSET,
                                                  reply.data_len - PRIVATE_REGISTER_VALUE_OFFSET),
              "ADELIS 2 DIGIT");
  }
}

TEST(CorpusTowelDryer, AnAbsentRegisterIsAnEchoWithoutAValue) {
  // 0x0135 is answered with the header alone: the "empty" the model check tells apart from a value.
  const IoFrame empty = corpus_test::frame_of(corpus::atlantic_adelis_probe_register_01_sweep_drying_frame53_bytes);
  EXPECT_TRUE(private_reply_echoes_register(empty, HEATING_REGISTER_HIGH_BYTE, 0x35));
  EXPECT_EQ(empty.data_len, PRIVATE_REGISTER_VALUE_OFFSET);
  const IoFrame mode = corpus_test::frame_of(corpus::atlantic_adelis_probe_register_01_sweep_drying_frame54_bytes);
  EXPECT_GT(mode.data_len, PRIVATE_REGISTER_VALUE_OFFSET) << "0x0136 answers with a value on a towel dryer";
}

TEST(CorpusTowelDryer, TheDryersPushedReportsNameTheModeAndTheTemporaryStateRegisters) {
  // `0C 61 <high> <low> 00`: the dryer writes each register of the heating table to its controller.
  const auto register_of = [](const IoFrame &frame) {
    EXPECT_EQ(frame.cmd, CMD_WRITE_PRIVATE);
    EXPECT_GE(frame.data_len, PRIVATE_REGISTER_HEADER_SIZE);
    return std::pair<uint8_t, uint8_t>(frame.data[2], frame.data[3]);
  };
  const auto table_register = [](DeviceRegister fn) {
    uint8_t high = 0;
    uint8_t low = 0;
    EXPECT_TRUE(device_register_bytes(fn, high, low));
    return std::pair<uint8_t, uint8_t>(high, low);
  };
  EXPECT_EQ(
      register_of(corpus_test::frame_of(corpus::thermor_allure_exchange_device_pushed_register_report_frame0_bytes)),
      table_register(DeviceRegister::TOWEL_MODE));
  EXPECT_EQ(
      register_of(corpus_test::frame_of(corpus::thermor_allure_exchange_device_pushed_register_report_frame2_bytes)),
      table_register(DeviceRegister::TEMPORARY_STATE));
}

TEST(CorpusTowelDryer, TheDryersPushedReportsAreWritesToTheControllerFromTheNodeBelowTheDryer) {
  const uint8_t controller[NODE_ID_SIZE] = {0x01, 0x51, 0xF5};
  const uint8_t dryer[NODE_ID_SIZE] = {0x49, 0x5D, 0x02};
  for (const IoFrame &frame :
       {corpus_test::frame_of(corpus::thermor_allure_exchange_device_pushed_register_report_frame0_bytes),
        corpus_test::frame_of(corpus::thermor_allure_exchange_device_pushed_register_report_frame2_bytes)}) {
    ASSERT_TRUE(decisions::pushed_register_write(frame, controller).has_value());
    const decisions::PushSourceCandidates candidates = decisions::push_source_candidates(frame.src);
    ASSERT_EQ(candidates.count, 2u);
    EXPECT_EQ(0, memcmp(candidates.nodes[1].data(), dryer, NODE_ID_SIZE)) << "the read goes to the dryer";
  }
  EXPECT_FALSE(
      decisions::pushed_register_write(
          corpus_test::frame_of(corpus::thermor_allure_exchange_device_pushed_register_report_frame1_bytes), controller)
          .has_value())
      << "the bridge's acknowledgement is not a push";
}
