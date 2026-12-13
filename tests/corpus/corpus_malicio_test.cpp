/// @file corpus_malicio_test.cpp
/// @brief A Thermor Malicio flat electric water heater (`io_model: electric_water_heater`): the writes its vendor
/// bridge was overheard sending, and its answers to the hub's register reads.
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
