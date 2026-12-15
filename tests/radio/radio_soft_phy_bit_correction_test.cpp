/// @file radio_soft_phy_bit_correction_test.cpp
/// @brief The one-bit pass of find_uart_probe() (ADR 0171): one wrong bit gives the exact frame, the rate of wrong
/// frames for two and three wrong bits is printed and none of them is the right one, noise gives none, and a pass that
/// is not asked for changes nothing.

#include "radio_soft_phy.h"

#include "proto_commands.h"
#include "proto_frame.h"

#include "support/uart_idle_bits.h"

#include <gtest/gtest.h>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>

using namespace esphome::home_io_control;

namespace {

// The 23-byte closing reply of a pilot-wire interface (tests/corpus/captures/exchange/
// thermor_pilot_wire_interface_exchange_comfort_challenge.yaml), from the device B1C2D3 to the hub C0FFEE.
const std::vector<uint8_t> kReply = {0x96, 0x00, 0xC0, 0xFF, 0xEE, 0xB1, 0xC2, 0xD3, 0x04, 0x05, 0x00, 0xFC,
                                     0x05, 0xC8, 0x00, 0x00, 0x00, 0xC0, 0xFF, 0xEE, 0x01, 0x00, 0x00};
// The challenge of the same exchange (15 bytes).
const std::vector<uint8_t> kChallenge = {0x0E, 0x00, 0xC0, 0xFF, 0xEE, 0xB1, 0xC2, 0xD3,
                                         0x3C, 0xAA, 0xEC, 0x2F, 0x34, 0x51, 0x77};
const uint8_t kHub[NODE_ID_SIZE] = {0xC0, 0xFF, 0xEE};
const uint8_t kDevice[NODE_ID_SIZE] = {0xB1, 0xC2, 0xD3};

/// A wrong bit on air: data bit `bit` (0 = first on air) of cell `cell`, counted from the frame's first byte.
std::vector<uint8_t> with_wrong_data_bit(std::vector<uint8_t> raw, size_t cell, unsigned bit) {
  const size_t pos = cell * UART_CELL_BITS + 1 + bit;  // start bit first
  raw[pos / 8] = static_cast<uint8_t>(raw[pos / 8] ^ (0x80U >> (pos % 8)));
  return raw;
}

/// Small deterministic generator, so a run is the same every time.
struct Lcg {
  uint32_t state;
  uint32_t next() {
    state = state * 1664525U + 1013904223U;
    return state >> 8;
  }
};

bool frame_is(const UartProbeResult &probe, const std::vector<uint8_t> &frame) {
  return probe.valid && probe.frame_len == frame.size() &&
         memcmp(probe.decoded + probe.frame_start, frame.data(), frame.size()) == 0;
}

UartProbeResult probe_of(const std::vector<uint8_t> &raw, bool correct) {
  return find_uart_probe(raw.data(), static_cast<uint8_t>(raw.size()), correct);
}

}  // namespace

// === One wrong bit ===

TEST(UartBitCorrection, OneWrongDataBitInAnyCellGivesTheExactFrameAndNamesTheBit) {
  for (const std::vector<uint8_t> &frame : {kReply, kChallenge}) {
    const std::vector<uint8_t> clean = test::uart_packed_on_air_bytes(frame);
    const size_t cells = frame.size() + FRAME_CRC_SIZE;
    for (size_t cell = 0; cell < cells; cell++) {
      for (unsigned bit = 0; bit < BITS_PER_BYTE; bit++) {
        if (cell == 0 && ((1U << bit) & CTRL0_LENGTH_MASK) != 0)
          continue;  // the announced length is never flipped
        const UartProbeResult probe = probe_of(with_wrong_data_bit(clean, cell, bit), true);
        ASSERT_TRUE(frame_is(probe, frame)) << "frame of " << frame.size() << " bytes, cell " << cell << " bit " << bit;
        EXPECT_EQ(probe.corrected_bit, static_cast<int16_t>(cell * BITS_PER_BYTE + bit));
        EXPECT_FALSE(probe.damaged);
      }
    }
  }
}

TEST(UartBitCorrection, OneWrongDataBitInAFrameWithPausesIsNotCorrectedAndStaysDamaged) {
  // A pause shifts the cells off the fixed stride the lenient decode reads; such a frame is not recovered.
  const std::vector<uint8_t> paused = test::with_idle_bits(test::uart_packed_on_air_bytes(kReply), 5, 2);
  const UartProbeResult probe = probe_of(with_wrong_data_bit(paused, 8, 3), true);
  EXPECT_FALSE(probe.valid);
}

TEST(UartBitCorrection, AFrameThatIsRightAsReceivedIsNeverAltered) {
  const UartProbeResult probe = probe_of(test::uart_packed_on_air_bytes(kReply), true);
  ASSERT_TRUE(frame_is(probe, kReply));
  EXPECT_EQ(probe.corrected_bit, RX_NOT_CORRECTED);
}

TEST(UartBitCorrection, AWrongBitInTheCrcIsCorrectedToo) {
  const std::vector<uint8_t> clean = test::uart_packed_on_air_bytes(kChallenge);
  const UartProbeResult probe = probe_of(with_wrong_data_bit(clean, kChallenge.size() + 1, 6), true);
  ASSERT_TRUE(frame_is(probe, kChallenge));
  EXPECT_EQ(probe.corrected_bit, static_cast<int16_t>((kChallenge.size() + 1) * BITS_PER_BYTE + 6));
}

TEST(UartBitCorrection, ARaisedBitOnTheLengthIsNotCorrected) {
  // A flipped length bit announces another frame; its cells run past what was sent, so there is nothing to correct.
  const std::vector<uint8_t> clean = test::uart_packed_on_air_bytes(kChallenge);
  EXPECT_FALSE(probe_of(with_wrong_data_bit(clean, 0, 4), true).valid);
}

// === Not asked for ===

TEST(UartBitCorrection, WhenNotAskedForAFrameWithOneWrongBitIsDamagedAsBefore) {
  const std::vector<uint8_t> clean = test::uart_packed_on_air_bytes(kReply);
  for (size_t cell = 1; cell < kReply.size() + FRAME_CRC_SIZE; cell++) {
    const UartProbeResult probe = probe_of(with_wrong_data_bit(clean, cell, 2), false);
    EXPECT_FALSE(probe.valid) << "cell " << cell;
    EXPECT_TRUE(probe.damaged) << "cell " << cell;
    EXPECT_EQ(probe.corrected_bit, RX_NOT_CORRECTED);
  }
}

// === Two or more wrong bits ===

TEST(UartBitCorrection, AFrameWithTwoWrongBitsInTheSameCellIsRejectedUnlessACrcMatchByChance) {
  const std::vector<uint8_t> clean = test::uart_packed_on_air_bytes(kReply);
  const UartProbeResult probe = probe_of(with_wrong_data_bit(with_wrong_data_bit(clean, 12, 0), 12, 5), true);
  EXPECT_FALSE(frame_is(probe, kReply)) << "a wrong frame is never reported as the right one";
  EXPECT_TRUE(probe.damaged || probe.valid);
}

namespace {

struct WrongFrameRate {
  size_t trials{0};
  size_t corrected{0};  ///< Receptions the pass turned into a frame.
  size_t wrong{0};      ///< ... of them with another content than was sent (all, with two or more wrong bits).
};

/// Corrupt `wrong_bits` distinct data bits of the frame at random and run the one-bit pass.
WrongFrameRate measure(const std::vector<uint8_t> &frame, unsigned wrong_bits, size_t trials, uint32_t seed) {
  const std::vector<uint8_t> clean = test::uart_packed_on_air_bytes(frame);
  const size_t data_bits = (frame.size() + FRAME_CRC_SIZE) * BITS_PER_BYTE;
  Lcg rng{seed};
  WrongFrameRate rate;
  for (size_t trial = 0; trial < trials; trial++) {
    std::vector<uint8_t> raw = clean;
    std::vector<size_t> chosen;
    while (chosen.size() < wrong_bits) {
      const size_t pick = rng.next() % data_bits;
      bool fresh = true;
      for (size_t earlier : chosen)
        fresh = fresh && earlier != pick;
      if (!fresh)
        continue;
      chosen.push_back(pick);
      raw = with_wrong_data_bit(raw, pick / BITS_PER_BYTE, static_cast<unsigned>(pick % BITS_PER_BYTE));
    }
    rate.trials++;
    const UartProbeResult probe = probe_of(raw, true);
    if (!probe.valid)
      continue;
    rate.corrected++;
    if (frame_is(probe, frame))
      continue;  // cannot happen with two or more wrong bits; counted as right, not as a failure of the limit
    rate.wrong++;
  }
  return rate;
}

}  // namespace

// The rate is printed for the record. Only a challenge is ever accepted from a corrected frame (ADR 0171), so what
// the test asserts is that a frame made from two or more wrong bits is never the right one.
TEST(UartBitCorrection, AReceptionWithTwoOrThreeWrongBitsNeverBecomesTheRightFrame) {
  constexpr size_t TRIALS = 40000;
  for (unsigned wrong_bits : {2U, 3U}) {
    const WrongFrameRate rate = measure(kReply, wrong_bits, TRIALS, 0x1234ABCDU + wrong_bits);
    std::printf("%u wrong bits: %zu receptions, %zu turned into a frame (1 in %zu)\n", wrong_bits, rate.trials,
                rate.wrong, rate.wrong == 0 ? 0 : rate.trials / rate.wrong);
    EXPECT_EQ(rate.corrected, rate.wrong) << "a frame from two or more wrong bits is never the right one";
  }
}

TEST(UartBitCorrection, RandomBuffersAreNotAFrameWithTheCorrection) {
  Lcg rng{0x2545F491U};
  size_t frames = 0;
  constexpr int BUFFERS = 100000;
  for (int i = 0; i < BUFFERS; i++) {
    uint8_t raw[40];
    for (uint8_t &byte : raw)
      byte = static_cast<uint8_t>(rng.next());
    frames += find_uart_probe(raw, sizeof(raw), true).valid ? 1 : 0;
  }
  std::printf("random buffers turned into a frame: %zu of %d\n", frames, BUFFERS);
  EXPECT_EQ(frames, 0U);
}
