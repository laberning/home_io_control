/// @file radio_soft_phy.cpp
/// @brief Software PHY implementation for radios without IoHomeOn hardware framing.
/// @ingroup hioc_radio

// Line-coding widths and recovery thresholds are written in the same shape as the on-air
// framing they reproduce.
// NOLINTBEGIN(cppcoreguidelines-avoid-magic-numbers,readability-magic-numbers)

#include "radio_soft_phy.h"

#include "proto_constants.h"

#include <algorithm>
#include <cstring>
#include <utility>

namespace esphome {
namespace home_io_control {

// UART_PROBE_MAX_BIT_OFFSET (the number of leading bit alignments the probe sweeps) is defined in
// radio_soft_phy.h so the buffer-sizing static_asserts in radio_soft_phy_driver_base.h can see it.

namespace {

/// Extract a single bit (MSB‑first) from a byte buffer.
/// Used by UART decoding to scan raw radio samples.
/// @param data Input byte buffer.
/// @param bit_pos Global bit index within buffer.
/// @return The bit value (0 or 1).
uint8_t get_bit_msb(const uint8_t *data, uint16_t bit_pos) { return (data[bit_pos / 8] >> (7 - (bit_pos % 8))) & 0x01; }

}  // namespace

/// Decode a raw UART‑encoded bitstream into bytes.
/// IO‑Homecontrol uses a UART‑like encoding over the air: each byte is represented
/// by a 10‑bit sequence (start bit 0, 8 data bits LSB‑first, stop bit 1). This
/// function walks the raw bitstream cell by cell from `bit_offset` and recovers the
/// original bytes, skipping up to UART_MAX_IDLE_BITS idle (1) bits between two cells.
/// It stops at the first cell whose start bit is not 0 or whose stop bit is not 1, unless
/// `max_framing_errors` excuses it (see radio_soft_phy.h).
/// @param raw Raw bytes from the radio buffer.
/// @param raw_len Number of raw bytes available.
/// @param bit_offset Initial bit position to start decoding (probe offset).
/// @param decoded Output buffer for decoded bytes.
/// @param decoded_max_len Capacity of decoded buffer.
/// @param max_framing_errors Wrong start or stop bits tolerated inside the announced length.
/// @return Number of bytes successfully decoded.
uint8_t decode_uart_probe(const uint8_t *raw, uint8_t raw_len, uint8_t bit_offset, uint8_t *decoded,
                          uint8_t decoded_max_len, uint8_t max_framing_errors) {
  // Bit numbering: we read MSB-first across byte boundaries. The UART frame structure
  // within the bitstream is: start(0), data0, data1, ..., data7, stop(1). Byte values
  // are LSB-first within the 8 data bits (bit 0 arrives first after start).
  // We verify the start bit is 0 and stop bit is 1; if not, the probe offset is wrong.
  uint16_t bit_pos = bit_offset;
  uint16_t const total_bits = raw_len * 8;
  uint8_t decoded_len = 0;
  uint8_t framing_errors = 0;
  // Cells the first one announces (frame, MAC trailer, CRC): only inside them is a framing error
  // tolerated, so the lenient decode never runs on into what follows a frame.
  uint16_t announced_cells = 0;

  while (bit_pos + 10 <= total_bits && decoded_len < decoded_max_len) {
    // Between two cells the line idles high, so a transmitter that pauses leaves 1s before the next
    // start bit (see UART_MAX_IDLE_BITS); skipping them resynchronizes on every start bit. Never
    // before the first cell: its position is the caller's bit_offset, which find_uart_probe() sweeps.
    // The strict bound keeps a whole cell in range after each skipped bit.
    // The lenient decode reads at the fixed stride: a start bit turned into a 1 would read as a pause
    // and misplace every cell after it, and pauses are the strict pass's to find.
    if (decoded_len > 0 && max_framing_errors == 0) {
      for (uint8_t idle = 0; idle < UART_MAX_IDLE_BITS && bit_pos + 10 < total_bits && get_bit_msb(raw, bit_pos) == 1;
           idle++)
        bit_pos++;
    }
    if (get_bit_msb(raw, bit_pos) != 0 || get_bit_msb(raw, bit_pos + 9) != 1) {
      // A wrong start or stop bit: the frame ends here, unless the lenient decode is inside the
      // announced length and has errors to spare.
      if (decoded_len == 0 || framing_errors >= max_framing_errors || decoded_len >= announced_cells)
        break;
      framing_errors++;
    }

    uint8_t value = 0;
    for (uint8_t index = 0; index < 8; index++)
      value |= get_bit_msb(raw, bit_pos + 1 + index) << index;

    decoded[decoded_len++] = value;
    if (decoded_len == 1)
      announced_cells = (uint16_t) ((value & CTRL0_LENGTH_MASK) + 1) + FRAME_MAX_TRAILER_SIZE + FRAME_CRC_SIZE;
    bit_pos += 10;
  }

  return decoded_len;
}

/// This list missing CMD_GET_GENERAL_INFO3_RESP (0x59) is exactly what turned a real Q2 probe
/// reply into a false "no reply" timeout on real hardware (2026-08-16); the same audit also found
/// CMD_IDENTIFY and CMD_WRITE_PRIVATE/CMD_WRITE_PRIVATE_ACK missing, unrelated to that probe but
/// affecting the already-shipped identify_device() action (and climate writes) on SX1262/LR1121.
/// Add every new opcode this codebase sends a request for, or expects a reply to, here as well as
/// in proto_constants.h.
/// The data transport is included in both directions. The replies CMD_TRANSFER_OPEN_RESP (0x47),
/// CMD_TRANSFER_WRITE_OPEN_RESP (0x49) and CMD_UNKNOWN4A_RESP (0x4B) answer the hub's own reads and writes (ADR 0062,
/// ADR 0152; 0x4B also answers CMD_GET_GENERAL_INFO3 on some devices). The requests CMD_TRANSFER_OPEN (0x46),
/// CMD_TRANSFER_WRITE_OPEN (0x48) and CMD_UNKNOWN4A_REQ (0x4A) only ever arrive from another controller: the transfer
/// reader gives way to that controller (ADR 0099), and must hear its requests even when it misses the answers.
/// Declared in radio_soft_phy.h so tests can enumerate every accepted command directly.
bool is_known_io_command(uint8_t cmd) {
  switch (cmd) {
    case CMD_EXECUTE:
    case CMD_PRIVATE:
    case CMD_PRIVATE_RESP:
    case CMD_PRIVATE2:
    case CMD_PRIVATE2_RESP:
    case CMD_IDENTIFY:
    case CMD_WRITE_PRIVATE:
    case CMD_WRITE_PRIVATE_ACK:
    case CMD_LIMITATION_STATUS_REQ:
    case CMD_LIMITATION_STATUS_RESP:
    // A motor that holds a lock at the level asked answers the `priority_level` probe with this (PR #268).
    case CMD_PRIORITY_LEVEL_RESP:
    case CMD_DISCOVER_REQ:
    case CMD_DISCOVER_RESP:
    case CMD_DISCOVER_SPE_REQ:
    case CMD_DISCOVER_SPE_RESP:
    case CMD_DISCOVER_CONFIRM:
    case CMD_DISCOVER_CONFIRM_ACK:
    // A foreign controller adding the key-extraction responder as a product follows its 0x36/0x37
    // with an addressed 0x2E (issue #162, a Somfy Nina io), and a pull answers with these replies.
    // Dropping them here turns a CRC-valid frame into an unreadable raw-byte parse_fail line.
    case CMD_DISCOVER_ALT_REQ:
    case CMD_DISCOVER_ALT_RESP:
    case CMD_KEY_INIT:
    case CMD_KEY_TRANSFER:
    case CMD_KEY_CONFIRM:
    case CMD_LAUNCH_KEY_TRANSFER:
    case CMD_NODE_VERIFY_REQ:
    case CMD_NODE_VERIFY_RESP:
    case CMD_CHALLENGE_REQ:
    case CMD_CHALLENGE_RESP:
    case CMD_TRANSFER_OPEN:
    case CMD_TRANSFER_OPEN_RESP:
    case CMD_TRANSFER_WRITE_OPEN:
    case CMD_TRANSFER_WRITE_OPEN_RESP:
    case CMD_UNKNOWN4A_REQ:
    case CMD_UNKNOWN4A_RESP:
    case CMD_GET_NAME:
    case CMD_GET_NAME_RESP:
    case CMD_SET_NAME:
    case CMD_SET_NAME_RESP:
    case CMD_GET_INFO1:
    case CMD_GET_INFO1_RESP:
    case CMD_GET_INFO2:
    case CMD_GET_INFO2_RESP:
    case CMD_GET_GENERAL_INFO3:
    case CMD_GET_GENERAL_INFO3_RESP:
    case CMD_SET_CONFIG1:
    case CMD_SET_CONFIG1_RESP:
    case CMD_SUBSCRIBE_EVENT:
    case CMD_STATUS_UPDATE:
    case CMD_STATUS_UPDATE_RESP:
    case CMD_ERROR_RESP:
      return true;
    default:
      return false;
  }
}

namespace {

/// @brief Check if a UART-decoded frame is plausible as an IO-Homecontrol packet.
/// Accepts frames at or above FRAME_MIN_SIZE (9 bytes) that contain a known command
/// or have the 1W protocol bit set. This allows short frames like CMD_KEY_CONFIRM (9 bytes)
/// and CMD_ERROR_RESP (10 bytes) to pass through when CRC validates.
/// @param frame Parsed IoFrame candidate.
/// @param candidate_len Total decoded length of the candidate.
/// @return true if the frame looks like a real protocol packet.
bool is_plausible_uart_frame(const IoFrame &frame, uint8_t candidate_len) {
  if (candidate_len < FRAME_MIN_SIZE)
    return false;
  if (is_known_io_command(frame.cmd))
    return true;
  return (frame.ctrl0 & CTRL0_PROTOCOL_1W) != 0;
}

/// @brief Whether the CRC that follows the first @p candidate_len bytes of @p frame matches them.
/// @param frame Decoded bytes, at least `candidate_len + FRAME_CRC_SIZE` of them.
/// @param candidate_len Length of the frame without its CRC.
bool frame_crc_matches(const uint8_t *frame, uint8_t candidate_len) {
  const uint16_t computed_crc = crc_ccitt(frame, candidate_len);
  const uint16_t received_crc = (uint16_t) frame[candidate_len] | ((uint16_t) frame[candidate_len + 1] << 8);
  return computed_crc == received_crc;
}

/// @brief Whether the first @p candidate_len bytes of @p frame parse as a plausible frame (see
/// is_plausible_uart_frame()).
bool is_parsable_plausible_frame(const uint8_t *frame, uint8_t candidate_len) {
  IoFrame parsed;
  return parse(frame, candidate_len, parsed) && is_plausible_uart_frame(parsed, candidate_len);
}

}  // namespace

/// @brief Try to find a CRC-valid IO-Homecontrol frame within a decoded UART byte stream.
/// @param decoded Decoded byte buffer from UART probe.
/// @param decoded_len Number of decoded bytes.
/// @return Frame start index and length if found, or {0, 0} if no valid frame.
static std::pair<uint8_t, uint8_t> find_crc_valid_frame(const uint8_t *decoded, uint8_t decoded_len) {
  for (uint8_t start = 0; start < decoded_len; start++) {
    // FRAME_MAX_WIRE_SIZE (declared + trailer + CRC) rather than FRAME_MAX_SIZE, so a MAC-bearing
    // 1W frame's longer non-CRC length (see IoFrame::has_mac) is reachable by this downward
    // search. Trying the extra candidate lengths above the old declared-only bound does not add
    // false-match surface for other frame types: parse() only accepts a declared_len +
    // HMAC_SIZE-shaped buffer for a command that actually carries a trailer
    // (frame_carries_mac_trailer(), proto_frame.{h,cpp}) — for every other command those extra
    // lengths are rejected by parse() itself, before this loop ever reaches the CRC comparison,
    // so there is no length here that could produce a spurious CRC match against a fabricated
    // 6-byte MAC for an existing non-trailer frame type.
    const uint8_t max_candidate_len = std::min<uint8_t>(decoded_len - start, FRAME_MAX_WIRE_SIZE);
    for (uint8_t candidate_len = max_candidate_len; candidate_len >= FRAME_MIN_SIZE; candidate_len--) {
      if (!is_parsable_plausible_frame(decoded + start, candidate_len))
        continue;
      if (start + candidate_len + 2 > decoded_len)
        continue;
      if (!frame_crc_matches(decoded + start, candidate_len))
        continue;
      return {start, candidate_len};
    }
  }
  return {0, 0};
}

bool is_damaged_decode(const uint8_t *decoded, uint8_t decoded_len) {
  if (decoded_len == 0)
    return false;
  const auto frame_len = static_cast<uint8_t>((decoded[0] & CTRL0_LENGTH_MASK) + 1);
  if (frame_len < FRAME_MIN_SIZE || frame_len > FRAME_MAX_SIZE)
    return false;
  if (decoded_len < frame_len + FRAME_CRC_SIZE)
    return false;
  // A frame whose CRC matches at the announced length arrived intact; the probe rejected it for its command (one the
  // hub does not know), and it is handled as any other frame the hub cannot use, not as a lost reply.
  const uint16_t received_crc = (uint16_t) decoded[frame_len] | ((uint16_t) decoded[frame_len + 1] << 8);
  return crc_ccitt(decoded, frame_len) != received_crc;
}

namespace {

/// @brief Flip one bit of a decoded stream that starts with a damaged frame so that its CRC matches.
///
/// Tries the announced length and the length with a MAC trailer (the CRC follows the trailer on a 1W frame), and in
/// each the bits of the frame and of its CRC in the order they arrived. The length bits of CTRL0 are skipped: a
/// different length is a different frame, not a corrected one. The first flip that gives a CRC match and a frame
/// that parses as a plausible one is kept in `decoded`.
/// @param decoded Decoded bytes of one alignment; changed in place on success.
/// @param decoded_len Number of decoded bytes; the first cell must be a frame start (is_damaged_decode()).
/// @param frame_len Set to the corrected frame's length (without its CRC) on success.
/// @param corrected_bit Set to the changed bit as RadioRxPacket::corrected_bit on success.
/// @return true if one flipped bit gave a frame.
bool correct_one_bit_error(uint8_t *decoded, uint8_t decoded_len, uint8_t &frame_len, int16_t &corrected_bit) {
  const auto announced_len = static_cast<uint8_t>((decoded[0] & CTRL0_LENGTH_MASK) + 1);
  for (uint8_t const candidate_len : {announced_len, static_cast<uint8_t>(announced_len + FRAME_MAX_TRAILER_SIZE)}) {
    if (candidate_len + FRAME_CRC_SIZE > decoded_len)
      continue;
    const uint8_t span = candidate_len + FRAME_CRC_SIZE;
    for (uint8_t byte = 0; byte < span; byte++) {
      for (uint8_t bit = 0; bit < BITS_PER_BYTE; bit++) {
        const auto mask = static_cast<uint8_t>(1U << bit);
        if (byte == 0 && (mask & CTRL0_LENGTH_MASK) != 0)
          continue;
        decoded[byte] ^= mask;
        if (frame_crc_matches(decoded, candidate_len) && is_parsable_plausible_frame(decoded, candidate_len)) {
          frame_len = candidate_len;
          corrected_bit = static_cast<int16_t>((byte * BITS_PER_BYTE) + bit);
          return true;
        }
        decoded[byte] ^= mask;
      }
    }
  }
  return false;
}

}  // namespace

UartProbeResult find_uart_probe(const uint8_t *raw, uint8_t raw_len, bool correct_one_bit) {
  // The raw RX buffer contains the demodulated bits packed as bytes. Due to unknown bit
  // alignment, we probe up to UART_PROBE_MAX_BIT_OFFSET (10) different starting positions.
  // For each offset we attempt UART decoding; if decoding yields a plausible frame length
  // (>= minimum) and contains a known command ID or indicates a 1W frame, we keep it as a
  // candidate. CRC-CCITT validation is used as the primary selection criterion: a frame that
  // passes CRC is preferred over one that merely parses. This rejects frames corrupted by
  // demodulator bit errors after TX→RX transitions.
  UartProbeResult best{};

  // Two passes: the strict decode first, so a frame it finds is never decoded leniently; the
  // lenient one (UART_MAX_FRAMING_ERRORS) only when no alignment gave a CRC-valid frame. What is
  // logged for a rejected reception is the strict pass's best decode.
  for (uint8_t const max_framing_errors : {(uint8_t) 0, UART_MAX_FRAMING_ERRORS}) {
    for (uint8_t bit_offset = 0; bit_offset < UART_PROBE_MAX_BIT_OFFSET; bit_offset++) {
      uint8_t decoded[RADIO_PACKET_BUFFER_SIZE] = {0};
      uint8_t const decoded_len =
          decode_uart_probe(raw, raw_len, bit_offset, decoded, sizeof(decoded), max_framing_errors);
      if (decoded_len == 0)
        continue;

      if (max_framing_errors == 0 && decoded_len > best.decoded_len && !best.valid) {
        best.bit_offset = bit_offset;
        best.decoded_len = decoded_len;
        memcpy(best.decoded, decoded, decoded_len);
      }

      auto [frame_start, frame_len] = find_crc_valid_frame(decoded, decoded_len);
      if (frame_len == 0 && is_damaged_decode(decoded, decoded_len))
        best.damaged = true;
      if (frame_len > 0) {
        best.damaged = false;
        best.valid = true;
        best.bit_offset = bit_offset;
        best.decoded_len = decoded_len;
        best.frame_start = frame_start;
        best.frame_len = frame_len;
        memcpy(best.decoded, decoded, decoded_len);
        return best;
      }
    }
  }
  if (!correct_one_bit)
    return best;

  // Third pass (ADR 0171): only a stream shaped like a damaged frame is worth one flip per bit, and the lenient decode
  // reads every cell the first one announces, so a framing error does not hide the bits behind it.
  for (uint8_t bit_offset = 0; bit_offset < UART_PROBE_MAX_BIT_OFFSET; bit_offset++) {
    uint8_t decoded[RADIO_PACKET_BUFFER_SIZE] = {0};
    uint8_t const decoded_len =
        decode_uart_probe(raw, raw_len, bit_offset, decoded, sizeof(decoded), UART_MAX_FRAMING_ERRORS);
    if (!is_damaged_decode(decoded, decoded_len))
      continue;
    uint8_t frame_len = 0;
    int16_t corrected_bit = RX_NOT_CORRECTED;
    if (!correct_one_bit_error(decoded, decoded_len, frame_len, corrected_bit))
      continue;
    best.damaged = false;
    best.valid = true;
    best.bit_offset = bit_offset;
    best.decoded_len = decoded_len;
    best.frame_start = 0;
    best.frame_len = frame_len;
    best.corrected_bit = corrected_bit;
    memcpy(best.decoded, decoded, decoded_len);
    return best;
  }
  return best;
}

// === Length-driven receive helpers ===

uint8_t soft_phy_raw_bytes_for_frame(uint8_t frame_len) {
  // The CRC is appended before UART packing (see SoftPhyDriverBase::send_packet), so it occupies
  // two cells of its own.
  const uint16_t cells = (uint16_t) frame_len + FRAME_CRC_SIZE;
  const uint16_t bits = cells * UART_CELL_BITS;
  return (uint8_t) ((bits + 7) / 8);
}

uint32_t io868_tx_air_time_us(uint16_t preamble_len, uint8_t frame_len, uint8_t preamble_bits_per_byte) {
  const uint64_t preamble_bits = (uint64_t) preamble_len * preamble_bits_per_byte;
  const uint64_t coded_bits =
      (uint64_t) (IO868_SYNC_WORD_BYTES + soft_phy_raw_bytes_for_frame(frame_len)) * BITS_PER_BYTE;
  return soft_phy_bits_air_time_us(preamble_bits + coded_bits);
}

uint8_t soft_phy_peek_frame_length(const uint8_t *raw, uint8_t raw_len) {
  uint8_t best = 0;
  for (uint8_t bit_offset = 0; bit_offset < UART_PROBE_MAX_BIT_OFFSET; bit_offset++) {
    uint8_t ctrl0 = 0;
    if (decode_uart_probe(raw, raw_len, bit_offset, &ctrl0, 1) != 1)
      continue;  // start/stop bits don't frame here — wrong alignment
    const auto frame_len = (uint8_t) ((ctrl0 & CTRL0_LENGTH_MASK) + 1);
    if (frame_len < FRAME_MIN_SIZE || frame_len > FRAME_MAX_SIZE)
      continue;
    best = std::max(frame_len, best);
  }
  return best;
}

// === Software UART encode (TX) ===

uint8_t uart_encode_packet(const uint8_t *data, uint8_t len, uint8_t *encoded, uint8_t encoded_max_len) {
  if (len == 0 || encoded_max_len == 0)
    return 0;

  memset(encoded, 0, encoded_max_len);
  uint16_t bit_pos = 0;
  const uint16_t total_bits = len * 10;
  if (((total_bits + 7) / 8) > encoded_max_len)
    return 0;

  auto write_bit = [encoded](uint16_t pos, uint8_t bit) {
    if (bit != 0)
      encoded[pos / 8] |= 1U << (7 - (pos % 8));
  };

  for (uint8_t byte_index = 0; byte_index < len; byte_index++) {
    const uint8_t value = data[byte_index];

    write_bit(bit_pos++, 0);  // UART start bit
    for (uint8_t bit_index = 0; bit_index < 8; bit_index++)
      write_bit(bit_pos++, (value >> bit_index) & 0x01);
    write_bit(bit_pos++, 1);  // UART stop bit
  }

  // A 10-bit cell only lands on a byte boundary every fourth byte, so the last byte of the buffer
  // is usually part data, part leftover — and the chip transmits it whole either way. Those
  // leftover bits are line-idle time, and a UART line idles *high*: zero-filling them puts what
  // looks like a start bit on air immediately after the frame's last stop bit. The SX1276's
  // IoHomeOn coder, which this software PHY exists to reproduce, never emits that. Pad with ones.
  const uint8_t encoded_len = (total_bits + 7) / 8;
  for (uint16_t pad_pos = total_bits; pad_pos < (uint16_t) encoded_len * 8; pad_pos++)
    write_bit(pad_pos, 1);

  return encoded_len;
}

}  // namespace home_io_control
}  // namespace esphome

// NOLINTEND(cppcoreguidelines-avoid-magic-numbers,readability-magic-numbers)
