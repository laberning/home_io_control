/// @file corpus_calypso_heating_slots_test.cpp
/// @brief The heating slots register (0x000B) and the operating range register (0x000A) of a heat-pump water heater
/// against real replies from an Atlantic Calypso Connecté (issue #198): the captured slots decode to what the display
/// showed, and the three captured ranges have their names (ADR 0168).

#include "corpus_generated.h"
#include "corpus_test_helpers.h"
#include "device_dhw.h"
#include "device_heating_slots.h"
#include "proto_frame.h"
#include "proto_private_registers.h"

#include <gtest/gtest.h>

#include <span>
#include <string_view>

using namespace esphome::home_io_control;

namespace {

template<size_t N> std::span<const uint8_t> value_of(const uint8_t (&bytes)[N], uint8_t register_low) {
  static IoFrame frame;
  frame = corpus_test::frame_of(bytes);
  EXPECT_TRUE(private_reply_echoes_register(frame, DHW_REGISTER_HIGH_BYTE, register_low));
  return std::span<const uint8_t>(frame.data + PRIVATE_REGISTER_VALUE_OFFSET,
                                  frame.data_len - PRIVATE_REGISTER_VALUE_OFFSET);
}

}  // namespace

TEST(CorpusCalypsoHeatingSlots, TheCapturedValueReadsTenPmToTenAmAndFourToSixPm) {
  const auto slots = decode_heating_slots(
      value_of(corpus::atlantic_calypso_exchange_heating_slots_read_frame0_bytes, DHW_HEATING_SLOTS_REGISTER));
  ASSERT_TRUE(slots.has_value());
  EXPECT_EQ(format_heating_slots(*slots), "22:00-10:00, 16:00-18:00");
}

TEST(CorpusCalypsoHeatingSlots, TheThreeCapturedRangesAreTheTwentyFourHourTheOffPeakElementAndTheProgrammedOne) {
  const auto range = [](const auto &bytes) {
    const auto value = value_of(bytes, 0x0A);
    EXPECT_EQ(value.size(), 1U);
    return std::string_view(dhw_operating_range_name(value[0]));
  };
  EXPECT_EQ(range(corpus::atlantic_calypso_exchange_heating_slots_read_frame1_bytes), "around_the_clock");
  EXPECT_EQ(range(corpus::atlantic_calypso_exchange_heating_slots_read_frame2_bytes), "element_off_peak");
  EXPECT_EQ(range(corpus::atlantic_calypso_exchange_heating_slots_read_frame3_bytes), "time_slots");
}
