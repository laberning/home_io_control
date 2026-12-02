/// @file corpus_heater_clock_test.cpp
/// @brief The clock register (0x010F) of the heater codec (proto_heater_clock.h) against real replies from two Atlantic
/// Adelis towel dryers (issue #202): every captured answer decodes to the date and time its bytes spell, and the
/// weekday byte equals the weekday the hub computes for that date.

#include "corpus_generated.h"
#include "corpus_test_helpers.h"
#include "proto_frame.h"
#include "proto_heater_clock.h"
#include "proto_private_registers.h"

#include <gtest/gtest.h>

#include <span>

using namespace esphome::home_io_control;

namespace {

/// The decoded clock a captured reply of register 0x010F holds.
template<size_t N> DecodedHeaterClock decoded_clock(const uint8_t (&bytes)[N]) {
  const IoFrame frame = corpus_test::frame_of(bytes);
  EXPECT_TRUE(private_reply_echoes_register(frame, 0x01, HEATER_CLOCK_REGISTER));
  const auto decoded = decode_heater_clock(std::span<const uint8_t>(frame.data + PRIVATE_REGISTER_VALUE_OFFSET,
                                                                    frame.data_len - PRIVATE_REGISTER_VALUE_OFFSET));
  EXPECT_TRUE(decoded.has_value());
  return decoded.value_or(DecodedHeaterClock{});
}

void expect_clock(const DecodedHeaterClock &decoded, uint16_t year, uint8_t month, uint8_t day, uint8_t hour,
                  uint8_t minute, uint8_t second, uint8_t weekday) {
  EXPECT_TRUE(decoded.fields_valid);
  EXPECT_EQ(format_heater_clock(decoded.clock), format_heater_clock({year, month, day, hour, minute, second}));
  EXPECT_EQ(decoded.weekday_byte, weekday);
  EXPECT_EQ(heater_clock_weekday(decoded.clock), decoded.weekday_byte) << "the hub's weekday for the captured date";
}

}  // namespace

TEST(CorpusHeaterClock, TheFirstAdelisReadsWednesdayThe4thOfNovember2026At17_42_28) {
  expect_clock(decoded_clock(corpus::atlantic_adelis_probe_register_01_sweep_frame15_bytes), 2026, 11, 4, 17, 42, 28,
               2);
}

TEST(CorpusHeaterClock, TheSecondReadOfTheSameAdelisIs22MinutesLater) {
  expect_clock(decoded_clock(corpus::atlantic_adelis_probe_register_01_sweep_frame47_bytes), 2026, 11, 4, 18, 4, 47, 2);
}

TEST(CorpusHeaterClock, TheSecondAdelisReadsFridayThe6thOfNovember2026) {
  expect_clock(decoded_clock(corpus::atlantic_adelis_probe_register_01_sweep_drying_frame15_bytes), 2026, 11, 6, 18, 35,
               25, 4);
}
