/// @file corpus_malicio_test.cpp
/// @brief A Thermor Malicio flat electric water heater (`io_model: electric_water_heater`): the writes its vendor
/// bridge was overheard sending (a clock, an absence set and cancelled from the vendor's app), and its answers to the
/// hub's register reads and to a dated absence the hub programmed.
///
/// The bridge's clock write is decoded with the heater clock's decoder (ADR 0144): the layout is that of register
/// 0x010F of a radiator, at register 0x000F. The reads show that the clock cannot be read back.

#include "corpus_generated.h"
#include "corpus_test_helpers.h"
#include "device_dhw.h"
#include "device_heater_clock.h"
#include "device_heating.h"
#include "device_readings.h"
#include "proto_frame.h"
#include "reading_store.h"
#include "test_helpers.h"

#include <gtest/gtest.h>

#include <optional>
#include <span>
#include <string>
#include <vector>

using namespace esphome::home_io_control;

namespace {

/// The data of a register frame from the register number on: `<high> <low> <value...>`.
template<size_t N> std::vector<uint8_t> register_and_value(const uint8_t (&bytes)[N]) {
  const IoFrame frame = corpus_test::frame_of(bytes);
  return std::vector<uint8_t>(frame.data + 2, frame.data + frame.data_len);
}

/// The value bytes of a register frame (after `0C 6x <high> <low>`).
template<size_t N> std::vector<uint8_t> value_of(const uint8_t (&bytes)[N]) {
  const std::vector<uint8_t> all = register_and_value(bytes);
  return std::vector<uint8_t>(all.begin() + 2, all.end());
}

/// The record of a heater declared as `io_model: electric_water_heater`.
IoDevice electric_water_heater() {
  IoDevice dev;
  dev.entity_class = DeviceCapabilityClass::WATER_HEATER;
  test::set_kind(dev, DeviceType::DOMESTIC_HOT_WATER, 0, DeviceModel::ELECTRIC_WATER_HEATER);
  return dev;
}

/// The date and time a register frame carries as a heater clock, formatted, or "" when it carries none.
template<size_t N> std::string clock_of(const uint8_t (&bytes)[N]) {
  const std::vector<uint8_t> value = value_of(bytes);
  const auto clock = decode_heater_clock(std::span<const uint8_t>(value));
  return clock.has_value() && clock->fields_valid ? format_heater_clock(clock->clock) : std::string();
}

/// The weekday byte of a register frame's heater clock (Monday = 0), or -1 when it carries none.
template<size_t N> int weekday_of(const uint8_t (&bytes)[N]) {
  const std::vector<uint8_t> value = value_of(bytes);
  const auto clock = decode_heater_clock(std::span<const uint8_t>(value));
  return clock.has_value() ? clock->weekday_byte : -1;
}

}  // namespace

TEST(CorpusMalicio, TheBridgeEndsAnAbsenceWithTheFlagZeroAlone) {
  EXPECT_EQ(register_and_value(corpus::thermor_malicio_exchange_bridge_writes_frame0_bytes),
            (std::vector<uint8_t>{0x00, 0x53, 0x00}));
}

TEST(CorpusMalicio, TheBridgesWriteToRegister000FIsAHeaterClockInLocalTime) {
  const std::vector<uint8_t> all = register_and_value(corpus::thermor_malicio_exchange_bridge_writes_frame1_bytes);
  ASSERT_EQ(all.size(), 2u + HEATER_CLOCK_VALUE_SIZE);
  EXPECT_EQ(all[0], 0x00);
  EXPECT_EQ(all[1], 0x0F);
  const std::vector<uint8_t> value = value_of(corpus::thermor_malicio_exchange_bridge_writes_frame1_bytes);
  const auto clock = decode_heater_clock(std::span<const uint8_t>(value));
  ASSERT_TRUE(clock.has_value());
  EXPECT_TRUE(clock->fields_valid);
  EXPECT_EQ(format_heater_clock(clock->clock), "2026-12-12 19:16:13");
  EXPECT_EQ(clock->weekday_byte, 5) << "Saturday, Monday = 0";
}

TEST(CorpusMalicio, TheClockRegisterAnswersWithoutValueBytesSoItCannotBeReadBack) {
  for (const auto &value : {value_of(corpus::thermor_malicio_exchange_register_read_frame0_bytes),
                            value_of(corpus::thermor_malicio_exchange_register_read_frame1_bytes)}) {
    EXPECT_TRUE(value.empty());
    EXPECT_FALSE(decode_heater_clock(std::span<const uint8_t>(value)).has_value());
  }
}

TEST(CorpusMalicio, RegisterFortyHoldsTheModelName) {
  const std::vector<uint8_t> value = value_of(corpus::thermor_malicio_exchange_register_read_frame2_bytes);
  EXPECT_EQ(std::string(value.begin(), value.end()), "MALICIO ");
}

TEST(CorpusMalicio, TheAbsenceDateRegistersHoldEightBytesEach) {
  EXPECT_EQ(value_of(corpus::thermor_malicio_exchange_register_read_frame4_bytes).size(), HEATER_CLOCK_VALUE_SIZE);
  EXPECT_EQ(value_of(corpus::thermor_malicio_exchange_register_read_frame5_bytes).size(), HEATER_CLOCK_VALUE_SIZE);
}

TEST(CorpusMalicio, RegisterFortyTwoPutsTheShowerCountsOneBelowTheGuelmas) {
  IoDevice malicio = electric_water_heater();
  ASSERT_TRUE(store_register_reply(malicio, DeviceRegister::DHW_SHOWER_RANGE,
                                   value_of(corpus::thermor_malicio_exchange_register_read_frame3_bytes)));
  EXPECT_EQ(test::wire_read(malicio, DeviceReading::HOT_WATER_SHOWERS_LOWEST), 1);
  EXPECT_EQ(test::wire_read(malicio, DeviceReading::HOT_WATER_SHOWERS_HIGHEST), 3);
  EXPECT_EQ(register_scale_shift(malicio, DeviceRegister::DHW_MANUAL_SHOWERS), std::optional<int>{-1});
}

// --- An absence set and cancelled from the vendor's app ---

TEST(CorpusMalicio, TheVendorAppWritesTheStartThenTheEndThenTheFlagTwo) {
  EXPECT_EQ(register_and_value(corpus::thermor_malicio_exchange_vendor_absence_frame0_bytes)[1], 0x62);
  EXPECT_EQ(clock_of(corpus::thermor_malicio_exchange_vendor_absence_frame0_bytes), "2026-12-13 14:53:15");
  EXPECT_EQ(weekday_of(corpus::thermor_malicio_exchange_vendor_absence_frame0_bytes), 6) << "Sunday, Monday = 0";
  EXPECT_EQ(register_and_value(corpus::thermor_malicio_exchange_vendor_absence_frame1_bytes)[1], 0x63);
  EXPECT_EQ(clock_of(corpus::thermor_malicio_exchange_vendor_absence_frame1_bytes), "2026-12-15 15:03:02");
  EXPECT_EQ(weekday_of(corpus::thermor_malicio_exchange_vendor_absence_frame1_bytes), 1) << "Tuesday";
  EXPECT_EQ(register_and_value(corpus::thermor_malicio_exchange_vendor_absence_frame2_bytes),
            (std::vector<uint8_t>{0x00, 0x53, 0x02}));
  EXPECT_EQ(register_and_value(corpus::thermor_malicio_exchange_vendor_absence_frame3_bytes),
            (std::vector<uint8_t>{0x00, 0x53, 0x02}));
}

TEST(CorpusMalicio, TheVendorAppCancelsWithTheFlagZeroAlone) {
  EXPECT_EQ(register_and_value(corpus::thermor_malicio_exchange_vendor_absence_frame4_bytes),
            (std::vector<uint8_t>{0x00, 0x53, 0x00}));
}

// --- The heater's answers around a dated absence ---

TEST(CorpusMalicio, WhileADatedAbsenceRunsTheFlagReadsOneAndTheTargetSevenDegrees) {
  EXPECT_EQ(value_of(corpus::thermor_malicio_exchange_dated_absence_answers_frame0_bytes),
            (std::vector<uint8_t>{0x01}));
  EXPECT_EQ(value_of(corpus::thermor_malicio_exchange_dated_absence_answers_frame1_bytes),
            (std::vector<uint8_t>{0x00, 0x46}))
      << "70 tenths of a degree";
}

TEST(CorpusMalicio, AfterItsEndTheFlagReadsZeroAndTheTargetFiftyDegrees) {
  EXPECT_EQ(value_of(corpus::thermor_malicio_exchange_dated_absence_answers_frame2_bytes),
            (std::vector<uint8_t>{0x00}));
  EXPECT_EQ(value_of(corpus::thermor_malicio_exchange_dated_absence_answers_frame3_bytes),
            (std::vector<uint8_t>{0x01, 0xF4}))
      << "500 tenths of a degree";
}

TEST(CorpusMalicio, TheDateWritesAreAcknowledgedWithTheMinutesSent) {
  EXPECT_EQ(clock_of(corpus::thermor_malicio_exchange_dated_absence_answers_frame4_bytes), "2026-12-13 14:25:00");
  EXPECT_EQ(clock_of(corpus::thermor_malicio_exchange_dated_absence_answers_frame5_bytes), "2026-12-13 14:35:00");
}

TEST(CorpusMalicio, BeforeTheStartTheFlagReadsTwo) {
  EXPECT_EQ(value_of(corpus::thermor_malicio_exchange_dated_absence_answers_frame6_bytes),
            (std::vector<uint8_t>{0x02}));
}

TEST(CorpusMalicio, TheDateRegistersReadBackWithoutTheMinutes) {
  EXPECT_EQ(clock_of(corpus::thermor_malicio_exchange_dated_absence_answers_frame7_bytes), "2026-12-13 14:00:00");
  EXPECT_EQ(clock_of(corpus::thermor_malicio_exchange_dated_absence_answers_frame8_bytes), "2026-12-13 14:00:00");
}

TEST(CorpusMalicio, AClockWriteIsAcknowledgedWithTheTimeSent) {
  const std::vector<uint8_t> all =
      register_and_value(corpus::thermor_malicio_exchange_dated_absence_answers_frame9_bytes);
  ASSERT_GE(all.size(), 2u);
  EXPECT_EQ(all[1], 0x0F);
  EXPECT_EQ(clock_of(corpus::thermor_malicio_exchange_dated_absence_answers_frame9_bytes), "2026-12-13 14:40:06");
}
