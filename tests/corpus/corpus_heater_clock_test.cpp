/// @file corpus_heater_clock_test.cpp
/// @brief The clock register (0x010F) of the heater codec (device_heater_clock.h) against real replies from two
/// Atlantic Adelis towel dryers (issue #202) and a Thermor Allure 3 G's acknowledgements of a vendor bridge's clock
/// writes (issue #285): every captured answer decodes to the date and time its bytes spell, the weekday byte equals the
/// weekday the hub computes for that date, and the hub encodes each captured write byte for byte.

#include "corpus_generated.h"
#include "corpus_test_helpers.h"
#include "proto_frame.h"
#include "device_heater_clock.h"
#include "proto_private_registers.h"

#include <gtest/gtest.h>

#include <span>
#include <vector>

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

/// The captured write frame's data is what the hub's encoder (encode_heater_clock_write()) builds for the clock.
template<size_t N> void expect_hub_writes_the_same(const uint8_t (&write)[N], const HeaterClock &clock) {
  const IoFrame frame = corpus_test::frame_of(write);
  uint8_t payload[HEATER_CLOCK_PAYLOAD_SIZE] = {};
  ASSERT_EQ(encode_heater_clock_write(clock, payload), HEATER_CLOCK_PAYLOAD_SIZE);
  EXPECT_EQ(std::vector<uint8_t>(frame.data, frame.data + frame.data_len),
            std::vector<uint8_t>(payload, payload + HEATER_CLOCK_PAYLOAD_SIZE));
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

// A vendor bridge's clock write to a Thermor Allure 3 G (issue #285): the acknowledgement echoes the register and the
// eight clock bytes, which decode to the date and time the bridge wrote, with the weekday the hub computes.
TEST(CorpusHeaterClock, TheBridgesWriteToTheAllureIsSunday29November2026At09_10_01) {
  expect_clock(decoded_clock(corpus::thermor_allure_exchange_clock_write_frame1_bytes), 2026, 11, 29, 9, 10, 1, 6);
}

TEST(CorpusHeaterClock, TheBridgesWriteSentTwiceIsAcknowledgedOnceWithSunday29November2026At10_18_27) {
  expect_clock(decoded_clock(corpus::thermor_allure_exchange_clock_write_sent_twice_frame2_bytes), 2026, 11, 29, 10, 18,
               27, 6);
}

// The hub's own clock write for the date and time the bridge set is the bridge's write, byte for byte, in every copy.
TEST(CorpusHeaterClock, TheHubEncodesEveryCapturedBridgeClockWriteByteForByte) {
  expect_hub_writes_the_same(corpus::thermor_allure_exchange_clock_write_frame0_bytes,
                             decoded_clock(corpus::thermor_allure_exchange_clock_write_frame1_bytes).clock);
  const HeaterClock sent_twice =
      decoded_clock(corpus::thermor_allure_exchange_clock_write_sent_twice_frame2_bytes).clock;
  expect_hub_writes_the_same(corpus::thermor_allure_exchange_clock_write_sent_twice_frame0_bytes, sent_twice);
  expect_hub_writes_the_same(corpus::thermor_allure_exchange_clock_write_sent_twice_frame1_bytes, sent_twice);
}
