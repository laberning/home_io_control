/// @file corpus_calypso_clock_test.cpp
/// @brief The clock register (0x000F) of a heat-pump water heater against real replies from an Atlantic Calypso
/// Connecté (issue #198): every captured answer decodes to the date and time its bytes spell, the weekday byte is 0xFF,
/// the rule of ADR 0164 leaves the weekday out and finds the clock behind the hub's time, and the hub's own write for
/// that time carries the real weekday.

#include "corpus_generated.h"
#include "corpus_test_helpers.h"
#include "decisions_clock.h"
#include "device_heater_clock.h"
#include "proto_frame.h"
#include "proto_private_registers.h"

#include <gtest/gtest.h>

#include <optional>
#include <span>
#include <vector>

using namespace esphome::home_io_control;

namespace {

/// The decoded clock a captured reply of register 0x000F holds.
template<size_t N> DecodedHeaterClock decoded_clock(const uint8_t (&bytes)[N]) {
  const IoFrame frame = corpus_test::frame_of(bytes);
  EXPECT_TRUE(private_reply_echoes_register(frame, WATER_HEATER_READABLE_CLOCK.register_high,
                                            WATER_HEATER_READABLE_CLOCK.register_low));
  const auto decoded = decode_heater_clock(std::span<const uint8_t>(frame.data + PRIVATE_REGISTER_VALUE_OFFSET,
                                                                    frame.data_len - PRIVATE_REGISTER_VALUE_OFFSET));
  EXPECT_TRUE(decoded.has_value());
  return decoded.value_or(DecodedHeaterClock{});
}

void expect_clock(const DecodedHeaterClock &decoded, uint16_t year, uint8_t month, uint8_t day, uint8_t hour,
                  uint8_t minute, uint8_t second) {
  EXPECT_TRUE(decoded.fields_valid);
  EXPECT_EQ(format_heater_clock(decoded.clock), format_heater_clock({year, month, day, hour, minute, second}));
  EXPECT_EQ(decoded.weekday_byte, HEATER_CLOCK_WEEKDAY_UNREPORTED);
}

}  // namespace

TEST(CorpusCalypsoClock, TheFirstAnswerReadsTuesdayThe3rdOfNovember2026At22_18_35WithWeekdayFF) {
  expect_clock(decoded_clock(corpus::atlantic_calypso_exchange_clock_read_frame0_bytes), 2026, 11, 3, 22, 18, 35);
}

TEST(CorpusCalypsoClock, TheSecondAnswerOfTheSameEveningIs38MinutesLaterOnTheHeatersClock) {
  const DecodedHeaterClock first = decoded_clock(corpus::atlantic_calypso_exchange_clock_read_frame0_bytes);
  const DecodedHeaterClock second = decoded_clock(corpus::atlantic_calypso_exchange_clock_read_frame1_bytes);
  expect_clock(second, 2026, 11, 3, 22, 56, 41);
  EXPECT_EQ(heater_clock_seconds_apart(second.clock, first.clock), (38U * 60U) + 6U);
}

TEST(CorpusCalypsoClock, TheLaterAnswersReadFridayThe6thAndSundayThe8thOfNovember2026) {
  expect_clock(decoded_clock(corpus::atlantic_calypso_exchange_clock_read_frame2_bytes), 2026, 11, 6, 22, 14, 20);
  expect_clock(decoded_clock(corpus::atlantic_calypso_exchange_clock_read_frame3_bytes), 2026, 11, 8, 21, 15, 39);
}

TEST(CorpusCalypsoClock, TheRuleLeavesTheWeekdayOutAndFindsTheClockBehindTheHubWhenTheHubsTimeIsSevenMinutesLater) {
  const DecodedHeaterClock answer = decoded_clock(corpus::atlantic_calypso_exchange_clock_read_frame0_bytes);
  const HeaterClock hub{.year = 2026, .month = 11, .day = 3, .hour = 22, .minute = 25, .second = 56};
  EXPECT_EQ(decisions::classify_heater_clock(answer, hub, decisions::HEATER_CLOCK_TOLERANCE_S,
                                             WATER_HEATER_READABLE_CLOCK.weekday_may_be_unreported),
            decisions::HeaterClockVerdict::TO_BE_SET)
      << "seven minutes behind";
  EXPECT_EQ(decisions::heater_clock_difference_s(answer, hub), std::optional<int64_t>(-441));
  const HeaterClock hub_in_step{.year = 2026, .month = 11, .day = 3, .hour = 22, .minute = 18, .second = 50};
  EXPECT_EQ(decisions::classify_heater_clock(answer, hub_in_step, decisions::HEATER_CLOCK_TOLERANCE_S,
                                             WATER_HEATER_READABLE_CLOCK.weekday_may_be_unreported),
            decisions::HeaterClockVerdict::IN_STEP)
      << "the FF weekday does not make a clock in step wrong";
}

TEST(CorpusCalypsoClock, TheHubsWriteForTheCapturedTimeCarriesTheRealWeekdayOfTheWaterHeatersRegister) {
  const DecodedHeaterClock answer = decoded_clock(corpus::atlantic_calypso_exchange_clock_read_frame0_bytes);
  uint8_t payload[HEATER_CLOCK_PAYLOAD_SIZE] = {};
  ASSERT_EQ(encode_clock_register_write(WATER_HEATER_READABLE_CLOCK.register_high,
                                        WATER_HEATER_READABLE_CLOCK.register_low, answer.clock, payload),
            HEATER_CLOCK_PAYLOAD_SIZE);
  // `0C 61 00 0F`, then the clock as captured with Tuesday as 1 where the heater answers FF.
  const uint8_t expected[] = {0x0C, 0x61, 0x00, 0x0F, 0x23, 0x12, 0x16, 0x03, 0x01, 0x0B, 0xEA, 0x07};
  EXPECT_EQ(std::vector<uint8_t>(payload, payload + sizeof(payload)),
            std::vector<uint8_t>(expected, expected + sizeof(expected)));
}
