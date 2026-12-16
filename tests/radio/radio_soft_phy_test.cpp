#include "radio_soft_phy.h"

#include "support/uart_idle_bits.h"

#include <gtest/gtest.h>
#include <cstddef>
#include <cstdint>
#include <cstdio>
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

// The two frames a pilot-wire interface answers an order with, as received from an Atlantic interface
// (ref. 602 251) set to Comfort: the 15-byte challenge (0x3C) and the 23-byte closing reply (0x04) of
// tests/corpus/captures/exchange/thermor_pilot_wire_interface_exchange_comfort_challenge.yaml, with the
// capture's remapped node IDs.
const std::vector<uint8_t> kChallenge = {0x0E, 0x00, 0xC0, 0xFF, 0xEE, 0xB1, 0xC2, 0xD3,
                                         0x3C, 0xAA, 0xEC, 0x2F, 0x34, 0x51, 0x77};
const std::vector<uint8_t> kClosingReply = {0x96, 0x00, 0xC0, 0xFF, 0xEE, 0xB1, 0xC2, 0xD3, 0x04, 0x05, 0x00, 0xFC,
                                            0x05, 0xC8, 0x00, 0x00, 0x00, 0xC0, 0xFF, 0xEE, 0x01, 0x00, 0x00};

// Where the interface paused in that exchange: one bit time before each listed cell (cells counted
// from 0 at the frame's first byte, CRC included).
const std::vector<size_t> kChallengePauses = {5, 13};
const std::vector<size_t> kClosingReplyPauses = {5};
// A closing reply of a sibling exchange in the same session paused before cells 5, 13 and 24, the
// last one between the two CRC bytes. Its bytes are not in the corpus, so the pattern is applied to
// kClosingReply.
const std::vector<size_t> kSiblingClosingReplyPauses = {5, 13, 24};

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
  const std::vector<uint8_t> clean = test::uart_packed_on_air_bytes(kChallenge);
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

// `frame` UART-packed with `idle` idle bits before each cell in `pauses` (ascending).
static std::vector<uint8_t> with_pauses(const std::vector<uint8_t> &frame, const std::vector<size_t> &pauses,
                                        unsigned idle) {
  std::vector<uint8_t> raw = test::uart_packed_on_air_bytes(frame);
  // From the last pause to the first: each insertion moves every later cell.
  for (auto it = pauses.rbegin(); it != pauses.rend(); ++it)
    raw = test::with_idle_bits(raw, *it, idle);
  return raw;
}

// `frame` is recovered whole from a stream with a pause of `idle` bits before each cell in `pauses`.
static void expect_recovered_with_pauses(const std::vector<uint8_t> &frame, const std::vector<size_t> &pauses,
                                         unsigned idle) {
  const std::vector<uint8_t> raw = with_pauses(frame, pauses, idle);
  const UartProbeResult probe = find_uart_probe(raw.data(), static_cast<uint8_t>(raw.size()));
  ASSERT_TRUE(probe.valid) << idle << " idle bit(s) per pause";
  EXPECT_EQ(probe.bit_offset, 0) << idle << " idle bit(s) per pause";
  ASSERT_EQ(probe.frame_len, frame.size()) << idle << " idle bit(s) per pause";
  EXPECT_EQ(memcmp(probe.decoded + probe.frame_start, frame.data(), frame.size()), 0)
      << idle << " idle bit(s) per pause";
}

// The exchange's frames with the pauses the interface made in them, and with every pause stretched up
// to the limit.
TEST(UartIdleBits, TheObservedPausesAreSkipped) {
  for (unsigned idle = 1; idle <= UART_MAX_IDLE_BITS; idle++) {
    expect_recovered_with_pauses(kChallenge, kChallengePauses, idle);
    expect_recovered_with_pauses(kClosingReply, kClosingReplyPauses, idle);
  }
}

// Several pauses in one frame: after the destination address, inside the data and between the two CRC
// bytes.
TEST(UartIdleBits, AClosingReplyWithSeveralPausesIsRecovered) {
  for (unsigned idle = 1; idle <= UART_MAX_IDLE_BITS; idle++)
    expect_recovered_with_pauses(kClosingReply, kSiblingClosingReplyPauses, idle);
}

// A pause longer than UART_MAX_IDLE_BITS ends the decode where it starts, and no frame is found in
// what is left.
TEST(UartIdleBits, APauseLongerThanTheLimitIsNotAFrame) {
  const std::vector<uint8_t> raw =
      test::with_idle_bits(test::uart_packed_on_air_bytes(kChallenge), 5, UART_MAX_IDLE_BITS + 1U);
  uint8_t decoded[RADIO_PACKET_BUFFER_SIZE] = {0};
  EXPECT_EQ(decode_uart_probe(raw.data(), static_cast<uint8_t>(raw.size()), 0, decoded, sizeof(decoded)), 5);
  EXPECT_FALSE(find_uart_probe(raw.data(), static_cast<uint8_t>(raw.size())).valid);
}

// A bit flipped on air at raw bit `pos`.
std::vector<uint8_t> with_flipped_bit(std::vector<uint8_t> raw, size_t pos) {
  raw[pos / 8] = static_cast<uint8_t>(raw[pos / 8] ^ (0x80U >> (pos % 8)));
  return raw;
}

bool recovers_challenge(const std::vector<uint8_t> &raw) {
  const UartProbeResult probe = find_uart_probe(raw.data(), static_cast<uint8_t>(raw.size()));
  return probe.valid && probe.frame_len == kChallenge.size() &&
         memcmp(probe.decoded + probe.frame_start, kChallenge.data(), kChallenge.size()) == 0;
}

// A bit error on a start or stop bit leaves the data bits right: the lenient pass reads the cell at its
// place in the stride, and the CRC confirms the frame with its exact content. A start bit turned into a 1
// reads like a pause, which is why the lenient pass skips no idle bits.
TEST(UartFramingErrors, AWrongStartOrStopBitInsideTheFrameIsRecoveredWithItsContent) {
  const size_t cells = kChallenge.size() + FRAME_CRC_SIZE;
  const std::vector<uint8_t> clean = test::uart_packed_on_air_bytes(kChallenge);
  for (size_t cell = 1; cell < cells; cell++) {
    EXPECT_TRUE(recovers_challenge(with_flipped_bit(clean, cell * UART_CELL_BITS))) << "start bit of cell " << cell;
    EXPECT_TRUE(recovers_challenge(with_flipped_bit(clean, cell * UART_CELL_BITS + 9))) << "stop bit of cell " << cell;
  }
}

// The first cell places the probe, so its framing is never excused.
TEST(UartFramingErrors, AWrongStopBitInTheFirstCellIsNotAFrame) {
  const std::vector<uint8_t> raw = with_flipped_bit(test::uart_packed_on_air_bytes(kChallenge), 9);
  EXPECT_FALSE(recovers_challenge(raw));
}

// More framing errors than UART_MAX_FRAMING_ERRORS end the decode, and with it the frame.
TEST(UartFramingErrors, MoreFramingErrorsThanTheLimitAreNotAFrame) {
  std::vector<uint8_t> raw = test::uart_packed_on_air_bytes(kChallenge);
  for (size_t cell = 1; cell <= UART_MAX_FRAMING_ERRORS + 1U; cell++)
    raw = with_flipped_bit(raw, cell * 3 * UART_CELL_BITS + 9);
  EXPECT_FALSE(recovers_challenge(raw));
  EXPECT_FALSE(find_uart_probe(raw.data(), static_cast<uint8_t>(raw.size())).valid);
}

// A framing error excuses only the framing bits: a wrong data bit as well still fails the CRC.
TEST(UartFramingErrors, AWrongDataBitNextToAFramingErrorStillFailsTheCrc) {
  std::vector<uint8_t> raw = with_flipped_bit(test::uart_packed_on_air_bytes(kChallenge), 4 * UART_CELL_BITS + 9);
  raw = with_flipped_bit(raw, 6 * UART_CELL_BITS + 3);
  EXPECT_FALSE(find_uart_probe(raw.data(), static_cast<uint8_t>(raw.size())).valid);
}

// The strict decode still ends at the first framing error; tolerance is find_uart_probe()'s second pass.
TEST(UartFramingErrors, TheStrictDecodeEndsAtAFramingError) {
  const std::vector<uint8_t> raw = with_flipped_bit(test::uart_packed_on_air_bytes(kChallenge), 4 * UART_CELL_BITS + 9);
  uint8_t decoded[RADIO_PACKET_BUFFER_SIZE] = {0};
  EXPECT_EQ(decode_uart_probe(raw.data(), static_cast<uint8_t>(raw.size()), 0, decoded, sizeof(decoded)), 4);
  EXPECT_EQ(decode_uart_probe(raw.data(), static_cast<uint8_t>(raw.size()), 0, decoded, sizeof(decoded),
                              UART_MAX_FRAMING_ERRORS),
            kChallenge.size() + FRAME_CRC_SIZE);
}

// Noise must not become a frame: 20 000 pseudo-random 40-byte buffers give none, with the lenient pass
// as without it (a fixed generator, so the run is the same every time).
TEST(UartFramingErrors, RandomBuffersAreNotAFrame) {
  uint32_t state = 0x2545F491U;
  size_t frames = 0;
  for (int i = 0; i < 20000; i++) {
    uint8_t raw[40];
    for (uint8_t &byte : raw) {
      state = state * 1664525U + 1013904223U;
      byte = static_cast<uint8_t>(state >> 24);
    }
    frames += find_uart_probe(raw, sizeof(raw)).valid ? 1 : 0;
  }
  EXPECT_EQ(frames, 0U);
}

// === A reception that arrived damaged ===

// One wrong data bit leaves the first cell and the length intact: a reply was on air and only its content is wrong.
TEST(UartDamaged, AFrameWithOneWrongDataBitIsMarkedDamaged) {
  for (size_t cell = 1; cell < kChallenge.size() + FRAME_CRC_SIZE; cell++) {
    const std::vector<uint8_t> raw =
        with_flipped_bit(test::uart_packed_on_air_bytes(kChallenge), cell * UART_CELL_BITS + 3);
    const UartProbeResult probe = find_uart_probe(raw.data(), static_cast<uint8_t>(raw.size()));
    EXPECT_FALSE(probe.valid) << "cell " << cell;
    EXPECT_TRUE(probe.damaged) << "cell " << cell;
  }
}

// A frame that fails on a wrong data bit next to a framing error is as damaged as any other.
TEST(UartDamaged, AFramingErrorAndAWrongDataBitTogetherAreMarkedDamaged) {
  std::vector<uint8_t> raw = with_flipped_bit(test::uart_packed_on_air_bytes(kChallenge), 4 * UART_CELL_BITS + 9);
  raw = with_flipped_bit(raw, 6 * UART_CELL_BITS + 3);
  EXPECT_TRUE(find_uart_probe(raw.data(), static_cast<uint8_t>(raw.size())).damaged);
}

TEST(UartDamaged, AValidFrameIsNotMarkedDamaged) {
  const std::vector<uint8_t> raw = test::uart_packed_on_air_bytes(kChallenge);
  const UartProbeResult probe = find_uart_probe(raw.data(), static_cast<uint8_t>(raw.size()));
  EXPECT_TRUE(probe.valid);
  EXPECT_FALSE(probe.damaged);
}

// The announced length has to have arrived: a frame that stops early is a cut-off reception, not a damaged one.
// A frame of a command the hub does not know arrives intact: the probe rejects it, but no reply was lost.
TEST(UartDamaged, AnIntactFrameOfAnUnknownCommandIsNotMarkedDamaged) {
  std::vector<uint8_t> frame = kChallenge;
  frame[FRAME_CMD_OFFSET] = 0x7E;
  ASSERT_FALSE(is_known_io_command(frame[FRAME_CMD_OFFSET]));
  const std::vector<uint8_t> raw = test::uart_packed_on_air_bytes(frame);
  const UartProbeResult probe = find_uart_probe(raw.data(), static_cast<uint8_t>(raw.size()));
  EXPECT_FALSE(probe.valid);
  EXPECT_FALSE(probe.damaged);
}

TEST(UartDamaged, AFrameCutShortIsNotMarkedDamaged) {
  const std::vector<uint8_t> whole = test::uart_packed_on_air_bytes(kChallenge);
  for (const size_t cells : {size_t{3}, kChallenge.size() - 1, kChallenge.size()}) {
    std::vector<uint8_t> raw(whole.begin(), whole.begin() + (cells * UART_CELL_BITS) / 8);
    raw = with_flipped_bit(raw, 2 * UART_CELL_BITS + 3);
    EXPECT_FALSE(find_uart_probe(raw.data(), static_cast<uint8_t>(raw.size())).damaged) << cells << " cells";
  }
}

TEST(UartDamaged, ADecodeIsDamagedOnlyWithAValidFirstCellAndTheAnnouncedLength) {
  uint8_t stream[RADIO_PACKET_BUFFER_SIZE] = {0};
  stream[0] = 0x0E;  // announces 15 bytes
  EXPECT_FALSE(is_damaged_decode(stream, 0));
  EXPECT_FALSE(is_damaged_decode(stream, 15 + FRAME_CRC_SIZE - 1));
  EXPECT_TRUE(is_damaged_decode(stream, 15 + FRAME_CRC_SIZE));
  stream[0] = 0x02;  // 3 bytes: shorter than any frame
  EXPECT_FALSE(is_damaged_decode(stream, 40));
}

// Noise gives a valid first cell often, but rarely one that carries on for its length: the rate is printed so a
// change of the decision shows up in the log (a fixed generator, so the run is the same every time).
TEST(UartDamaged, RandomBuffersAreAlmostNeverMarkedDamaged) {
  uint32_t state = 0x2545F491U;
  size_t damaged = 0;
  constexpr int BUFFERS = 20000;
  for (int i = 0; i < BUFFERS; i++) {
    uint8_t raw[40];
    for (uint8_t &byte : raw) {
      state = state * 1664525U + 1013904223U;
      byte = static_cast<uint8_t>(state >> 24);
    }
    damaged += find_uart_probe(raw, sizeof(raw)).damaged ? 1 : 0;
  }
  std::printf("random buffers marked damaged: %zu of %d\n", damaged, BUFFERS);
  EXPECT_LT(damaged, static_cast<size_t>(BUFFERS / 100));
}
