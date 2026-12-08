#include "radio_soft_phy.h"

#include "support/uart_idle_bits.h"

#include <gtest/gtest.h>
#include <cstdint>
#include <cstring>
#include <vector>

using namespace esphome::home_io_control;

namespace {

// Extracts `out_bytes` bytes worth of bits from `buf`, MSB-first, starting at `bit_offset` —
// mirrors radio_soft_phy.cpp's private get_bit_msb() bit numbering, but as raw extraction with no
// UART start/stop framing assumed (unlike decode_uart_probe()). Test-only: scans a UART-encoded
// buffer at every one of the 10 possible bit offsets within a cell, to find which offset (if any)
// reproduces a target byte sequence.
void extract_bits(const uint8_t *buf, uint16_t bit_offset, uint8_t *out, uint8_t out_bytes) {
  for (uint8_t i = 0; i < out_bytes; i++) {
    uint8_t byte = 0;
    for (uint8_t b = 0; b < 8; b++) {
      uint16_t const pos = bit_offset + i * 8 + b;
      uint8_t const bit = (buf[pos / 8] >> (7 - (pos % 8))) & 0x01;
      byte = static_cast<uint8_t>((byte << 1) | bit);
    }
    out[i] = byte;
  }
}

// The frame and its CRC-CCITT trailer, UART-packed as they go on air — mirrors
// uart_packed_on_air_bytes() in radio_soft_phy_shared_test.cpp.
std::vector<uint8_t> on_air_bytes(const std::vector<uint8_t> &frame) {
  std::vector<uint8_t> with_crc = frame;
  const uint16_t crc = crc_ccitt(frame.data(), static_cast<uint8_t>(frame.size()));
  with_crc.push_back(static_cast<uint8_t>(crc & 0xFF));
  with_crc.push_back(static_cast<uint8_t>((crc >> 8) & 0xFF));

  uint8_t encoded[RADIO_PACKET_BUFFER_SIZE] = {0};
  const uint8_t encoded_len =
      uart_encode_packet(with_crc.data(), static_cast<uint8_t>(with_crc.size()), encoded, sizeof(encoded));
  return std::vector<uint8_t>(encoded, encoded + encoded_len);
}

// A 15-byte challenge (0x3C) and a 23-byte closing reply (0x04) between made-up addresses: the two
// frames a pilot-wire interface answers an order with.
const std::vector<uint8_t> kChallenge = {0x0E, 0x00, 0xC0, 0xFF, 0xEE, 0xAA, 0xBB, 0xCC,
                                         0x3C, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06};
const std::vector<uint8_t> kClosingReply = {0x96, 0x00, 0xC0, 0xFF, 0xEE, 0xAA, 0xBB, 0xCC, 0x04, 0x05, 0x00, 0xFC,
                                            0x02, 0x00, 0x00, 0x00, 0x00, 0xC0, 0xFF, 0xEE, 0x01, 0x00, 0x00};

// Two bytes UART-packed with no pause, for the decoder tests that place one themselves.
std::vector<uint8_t> two_cells() {
  const uint8_t data[2] = {0x5A, 0xA5};
  uint8_t encoded[4] = {0};
  const uint8_t encoded_len = uart_encode_packet(data, sizeof(data), encoded, sizeof(encoded));
  return std::vector<uint8_t>(encoded, encoded + encoded_len);
}

}  // namespace

// Where did the SX1262/LR1121 sync-word register value 57 FD 99 come from? SX1276 (hardware
// IoHomeOn, known good) uses the raw bytes 55 FF 33. This test uses the codebase's own
// uart_encode_packet() — the same software UART encoder used for every soft-PHY TX frame — as the
// oracle: encode {0x55, 0xFF, 0x33} and check whether any bit offset of the resulting stream
// reproduces 57 FD 99.
//
// Finding: it does, at exactly bit offset 6, and nowhere else in the 10-bit cell. 57 FD 99 is not
// an undocumented guess — it is what a receiver bit-synchronized 6 bits into the first UART cell
// (rather than on the cell's start bit) would see as the 24 on-air bits following SX1276's own
// raw sync bytes. That is a real, reproducible alignment (the soft-PHY RX path already searches
// all 10 offsets for this exact reason — see find_uart_probe()), not an arbitrary constant.
TEST(SyncWordDerivation, MatchesSx1276SyncEncodedAtBitOffsetSix) {
  const uint8_t sx1276_sync[3] = {0x55, 0xFF, 0x33};
  const uint8_t sx1262_register[3] = {0x57, 0xFD, 0x99};

  uint8_t encoded[8] = {0};
  uint8_t const encoded_len = uart_encode_packet(sx1276_sync, 3, encoded, sizeof(encoded));
  ASSERT_GT(encoded_len, 0);

  int match_offset = -1;
  for (uint8_t offset = 0; offset < UART_CELL_BITS; offset++) {
    uint8_t window[3];
    extract_bits(encoded, offset, window, 3);
    if (memcmp(window, sx1262_register, 3) == 0) {
      EXPECT_EQ(match_offset, -1) << "unexpected second match at offset " << static_cast<int>(offset)
                                  << " (first match was at " << match_offset << ")";
      match_offset = offset;
    }
  }

  EXPECT_EQ(match_offset, 6);
}

// Companion check: decode_uart_probe() (the RX-side oracle, i.e. "does this bit pattern look like
// a UART cell") does not, at any offset, decode 57 FD 99 back into 55 FF 33. The match found above
// only exists in the encode direction, confirming 57 FD 99 is the *product* of UART-encoding
// 55 FF 33, not an independently UART-framed value in its own right that happens to decode back to
// it.
TEST(SyncWordDerivation, RegisterValueDoesNotItselfDecodeAsUart) {
  const uint8_t sx1262_register[8] = {0x57, 0xFD, 0x99, 0x00, 0x00, 0x00, 0x00, 0x00};
  uint8_t decoded[8];

  for (uint8_t offset = 0; offset < UART_CELL_BITS; offset++) {
    uint8_t const decoded_len =
        decode_uart_probe(sx1262_register, sizeof(sx1262_register), offset, decoded, sizeof(decoded));
    if (decoded_len == 0)
      continue;
    // A spurious short decode (1-2 bytes) is possible by chance; a clean {0x55, 0xFF, 0x33} is not.
    bool full_match = decoded_len >= 3 && memcmp(decoded, "\x55\xFF\x33", 3) == 0;
    EXPECT_FALSE(full_match) << "offset " << static_cast<int>(offset) << " decoded back to 55 FF 33";
  }
}

// === Idle bits between cells (UART_MAX_IDLE_BITS) ===
// The Atlantic pilot-wire interface (ref. 602 251) pauses one or two bit times inside most of its
// frames. Regression for the frames received on an SX1262, where a fixed 10-bit stride lost every such
// frame from the pause on although its CRC was valid.

// Up to UART_MAX_IDLE_BITS idle bits between two cells are skipped; one more ends the decode there.
TEST(UartIdleBits, DecodeSkipsUpToTheLimitBetweenTwoCells) {
  for (unsigned idle = 0; idle <= UART_MAX_IDLE_BITS + 1U; idle++) {
    const std::vector<uint8_t> raw = test::with_idle_bits(two_cells(), 1, idle);
    uint8_t decoded[4] = {0};
    const uint8_t decoded_len =
        decode_uart_probe(raw.data(), static_cast<uint8_t>(raw.size()), 0, decoded, sizeof(decoded));
    if (idle <= UART_MAX_IDLE_BITS) {
      ASSERT_EQ(decoded_len, 2) << idle << " idle bit(s)";
      EXPECT_EQ(decoded[1], 0xA5) << idle << " idle bit(s)";
    } else {
      EXPECT_EQ(decoded_len, 1) << "a pause longer than UART_MAX_IDLE_BITS ends the decode";
    }
  }
}

// The offset sweep, not the idle skip, finds where a stream starts: idle bits ahead of the first cell
// leave nothing at offset 0, so the probe still reports the offset a frame began at.
TEST(UartIdleBits, IdleBitsBeforeTheFirstCellAreLeftToTheOffsetSweep) {
  const std::vector<uint8_t> raw = test::with_idle_bits(two_cells(), 0, 2);
  uint8_t decoded[4] = {0};
  EXPECT_EQ(decode_uart_probe(raw.data(), static_cast<uint8_t>(raw.size()), 0, decoded, sizeof(decoded)), 0);
  ASSERT_EQ(decode_uart_probe(raw.data(), static_cast<uint8_t>(raw.size()), 2, decoded, sizeof(decoded)), 2);
  EXPECT_EQ(decoded[0], 0x5A);
  EXPECT_EQ(decoded[1], 0xA5);
}

// Wherever a pause falls, up to the limit, the challenge is recovered whole, at the offset it began at.
TEST(UartIdleBits, AChallengeWithAPauseAfterAnyCellIsRecovered) {
  const std::vector<uint8_t> clean = on_air_bytes(kChallenge);
  const size_t cells = kChallenge.size() + FRAME_CRC_SIZE;
  for (size_t cell = 1; cell < cells; cell++) {
    for (unsigned idle = 1; idle <= UART_MAX_IDLE_BITS; idle++) {
      const std::vector<uint8_t> raw = test::with_idle_bits(clean, cell, idle);
      const UartProbeResult probe = find_uart_probe(raw.data(), static_cast<uint8_t>(raw.size()));
      ASSERT_TRUE(probe.valid) << idle << " idle bit(s) before cell " << cell;
      EXPECT_EQ(probe.bit_offset, 0) << idle << " idle bit(s) before cell " << cell;
      EXPECT_EQ(probe.frame_start, 0) << idle << " idle bit(s) before cell " << cell;
      ASSERT_EQ(probe.frame_len, kChallenge.size()) << idle << " idle bit(s) before cell " << cell;
      EXPECT_EQ(memcmp(probe.decoded, kChallenge.data(), kChallenge.size()), 0)
          << idle << " idle bit(s) before cell " << cell;
    }
  }
}

// The closing reply as the interface sent it: pauses after the destination address, inside the data
// and between the two CRC bytes.
TEST(UartIdleBits, AClosingReplyWithSeveralPausesIsRecovered) {
  // From the last pause to the first: each insertion moves every later cell.
  std::vector<uint8_t> raw = on_air_bytes(kClosingReply);
  raw = test::with_idle_bits(raw, 24, 1);
  raw = test::with_idle_bits(raw, 13, 2);
  raw = test::with_idle_bits(raw, 5, 1);

  const UartProbeResult probe = find_uart_probe(raw.data(), static_cast<uint8_t>(raw.size()));
  ASSERT_TRUE(probe.valid);
  ASSERT_EQ(probe.frame_len, kClosingReply.size());
  EXPECT_EQ(memcmp(probe.decoded + probe.frame_start, kClosingReply.data(), kClosingReply.size()), 0);
}

// A pause longer than UART_MAX_IDLE_BITS ends the decode where it starts, and no frame is found in
// what is left.
TEST(UartIdleBits, APauseLongerThanTheLimitIsNotAFrame) {
  const std::vector<uint8_t> raw = test::with_idle_bits(on_air_bytes(kChallenge), 5, UART_MAX_IDLE_BITS + 1U);
  uint8_t decoded[RADIO_PACKET_BUFFER_SIZE] = {0};
  EXPECT_EQ(decode_uart_probe(raw.data(), static_cast<uint8_t>(raw.size()), 0, decoded, sizeof(decoded)), 5);
  EXPECT_FALSE(find_uart_probe(raw.data(), static_cast<uint8_t>(raw.size())).valid);
}

// A bit error that turns a start bit into a 1 reads like a pause, and the cell after it like garbage:
// the CRC still rejects the frame, wherever the error falls.
TEST(UartIdleBits, ABitErrorOnAStartBitStillFailsTheCrc) {
  const size_t cells = kChallenge.size() + FRAME_CRC_SIZE;
  for (size_t cell = 1; cell < cells; cell++) {
    std::vector<uint8_t> raw = on_air_bytes(kChallenge);
    const size_t start_bit = cell * UART_CELL_BITS;
    raw[start_bit / 8] = static_cast<uint8_t>(raw[start_bit / 8] | (0x80U >> (start_bit % 8)));
    const UartProbeResult probe = find_uart_probe(raw.data(), static_cast<uint8_t>(raw.size()));
    const bool recovered = probe.valid && probe.frame_len == kChallenge.size() &&
                           memcmp(probe.decoded + probe.frame_start, kChallenge.data(), kChallenge.size()) == 0;
    EXPECT_FALSE(recovered) << "start bit of cell " << cell;
  }
}
