#pragma once

/// @file radio_soft_phy.h
/// @brief Software PHY for radios without IoHomeOn hardware framing.
/// @ingroup hioc_radio
///
/// Chips such as the SX1262 and LR1121 have no hardware mode equivalent to the SX1276's
/// IoHomeOn: they provide generic GFSK framing only. The SX1276 itself has a second driver that
/// leaves IoHomeOn off and frames the same way (ADR 0170). This header
/// declares the chip-agnostic pieces such a driver needs to reproduce IO-Homecontrol framing
/// in software — UART bit-encoding for TX, and a UART-decode probe (with CRC validation) to
/// recover frame boundaries from an unaligned raw RX bitstream.

#include "radio_interface.h"

#include <cstdint>

namespace esphome {
namespace home_io_control {

/// @brief Result of the UART probe: best candidate frame within a raw capture.
struct UartProbeResult {
  bool valid{false};       ///< A plausible frame was found.
  bool damaged{false};     ///< No CRC-valid frame, but a reception that has the shape of one (see is_damaged_decode()).
  uint8_t bit_offset{0};   ///< Bit offset where the best decode started.
  uint8_t decoded_len{0};  ///< Total number of bytes decoded at that offset.
  uint8_t frame_start{0};  ///< Index into decoded buffer where the frame begins.
  uint8_t frame_len{0};    ///< Length of the candidate IoFrame (decoded bytes).
  uint8_t decoded[RADIO_PACKET_BUFFER_SIZE]{};  ///< Full decoded UART stream at the chosen offset.
  /// Bit changed to make the CRC match, as RadioRxPacket::corrected_bit, or RX_NOT_CORRECTED. `decoded` holds the
  /// stream with that bit already flipped.
  int16_t corrected_bit{RX_NOT_CORRECTED};
};

/// @brief Decode a UART-encoded bitstream from the given bit offset, skipping up to
/// `UART_MAX_IDLE_BITS` idle bits between two cells.
///
/// With `max_framing_errors` 0 (the default) the decode ends at the first cell whose start or stop
/// bit is wrong, which is where a frame ends. Above 0 it is the lenient decode of
/// find_uart_probe()'s second pass: it reads every cell at the fixed 10-bit stride, without
/// skipping idle bits, and inside the length the first cell announces (frame, MAC trailer and CRC)
/// a cell with a wrong start or stop bit is read all the same, up to that many times. The first
/// cell is always strict, because its framing is what places the probe. Past the announced length
/// the decode ends as in the strict one.
uint8_t decode_uart_probe(const uint8_t *raw, uint8_t raw_len, uint8_t bit_offset, uint8_t *decoded,
                          uint8_t decoded_max_len, uint8_t max_framing_errors = 0);

/// @brief Wrong start or stop bits find_uart_probe()'s lenient pass tolerates in one frame.
///
/// A weak frame's errors are single bits spread over the whole frame, and one that falls on a start
/// or stop bit ends the strict decode although the data bits around it are right. Accepting it
/// is safe because the CRC still has to match; offline, over 383 damaged receptions of an SX1276
/// at about -93 dBm, this recovered 69 with their exact content, and 200 000 random buffers gave no
/// frame. Two keeps the search close to a frame that is already nearly right.
static constexpr uint8_t UART_MAX_FRAMING_ERRORS = 2;

/// @brief Whether a decoded UART stream is a frame that arrived damaged: its first cell is a valid frame
/// start and the cells that follow reach the length it announces, so a reply was on air and only its content
/// is wrong.
///
/// Called for a stream that holds no CRC-valid frame. The first cell must announce a length in
/// `FRAME_MIN_SIZE`..`FRAME_MAX_SIZE`, at least that many cells plus the CRC must have decoded, and the CRC
/// at that length must fail (a frame whose CRC matches arrived intact, whatever its command). A reception cut
/// short, and noise whose first cell happens to frame, fail one of these; a random buffer passes them only
/// rarely, and a wrong mark costs a caller no more than the wait it may end early. The MAC trailer of a 1W
/// frame is not counted in the length: such a frame cut inside its trailer is marked too, at the same cost.
/// @param decoded Decoded bytes of one alignment (decode_uart_probe()).
/// @param decoded_len Number of decoded bytes.
/// @return true if the stream is shaped like a frame.
bool is_damaged_decode(const uint8_t *decoded, uint8_t decoded_len);

/// @brief Search raw RX buffer for the best CRC-validated IO-Homecontrol frame.
///
/// When no alignment gives a CRC-valid frame, `damaged` tells whether one gave a stream shaped like a frame.
/// With `correct_one_bit` a third pass follows the strict and the lenient one (ADR 0171): at each alignment whose
/// stream is shaped like a damaged frame it flips one bit at a time, in the order the bits arrived, and takes the
/// first flip that gives a frame with a matching CRC. The announced length (CTRL0's length bits) is never flipped.
/// The result then has `corrected_bit` set. A frame that is right as received is never altered, and a reception
/// with two or more wrong bits is rejected, except for the rare one whose CRC a single flip happens to satisfy
/// (about 1 in 170 of a 23-byte frame's receptions with three wrong bits, almost none with two); the caller's scope
/// rule is what keeps that from doing harm.
/// @param raw Raw bytes from the radio buffer.
/// @param raw_len Number of raw bytes available.
/// @param correct_one_bit Run the one-bit pass.
UartProbeResult find_uart_probe(const uint8_t *raw, uint8_t raw_len, bool correct_one_bit = false);

/// @brief Check if a command ID is one of the known IO-Homecontrol commands.
///
/// This is a gate, not a directory: find_uart_probe() only accepts a CRC-valid candidate whose
/// cmd passes this check (or whose CTRL0_PROTOCOL_1W bit is set), so a command missing here makes
/// every SX1262/LR1121 reception of that opcode silently unrecoverable on this software PHY —
/// the frame is on air, its CRC matches, and it still never reaches the parser. Exposed (out of
/// radio_soft_phy.cpp's anonymous namespace) so tests can iterate every accepted command directly
/// instead of hand-maintaining a parallel list that can drift out of sync with this one.
/// @param cmd Command byte.
/// @return true if cmd matches a known command constant.
bool is_known_io_command(uint8_t cmd);

/// @brief Bits an on-air UART cell spends per protocol byte: start(1) + data(8) + stop(1).
static constexpr uint8_t UART_CELL_BITS = 10;

/// @brief Number of leading bit alignments the UART probe tries when locating a frame start.
///
/// The chip hands us raw bytes with no guaranteed cell alignment, so decode_uart_probe() sweeps
/// starting positions 0..UART_PROBE_MAX_BIT_OFFSET-1. A recovered frame can therefore begin up to
/// `UART_PROBE_MAX_BIT_OFFSET - 1` bits into the raw buffer — buffer-sizing asserts must budget
/// for that slack on top of the frame's own packed length.
static constexpr uint8_t UART_PROBE_MAX_BIT_OFFSET = 10;

/// @brief Idle bits decode_uart_probe() skips between two cells before it requires a start bit.
///
/// A UART line rests high between characters, and a transmitter that hands its UART the next byte
/// late leaves it there for a bit time or more. The Atlantic IO-Homecontrol pilot-wire interface
/// (ref. 602 251) pauses one or two bit times inside most of its frames, most often right after the
/// destination address, as received on an SX1262. Read at a fixed 10-bit stride, each such frame was
/// lost from the pause on — `decoded_len=5` and a "did not parse as a frame" line for a frame whose
/// CRC is valid. Skipping the idle bits resynchronizes on every start bit, as a hardware UART does.
/// Two is the longest pause seen and three leaves a bit of margin; acceptance still rests on the frame
/// checks and the CRC of find_uart_probe(). Pauses lengthen a frame past its packed size, so they come
/// out of the slack the raw buffers already carry (see SOFT_PHY_MAX_WIRE_FRAME_RAW_BYTES).
static constexpr uint8_t UART_MAX_IDLE_BITS = 3;

/// @brief Raw on-air bytes needed to carry a whole frame: `frame_len` protocol bytes plus the
/// two trailing CRC bytes, each UART-packed into a 10-bit cell.
///
/// This is what makes a length-driven receive possible at all: a frame's own size is knowable
/// from its first decoded byte, so the raw byte count it will occupy is knowable too — no chip
/// needs to tell us where the frame ends.
/// @param frame_len Protocol frame length in bytes (CTRL0's own length field, +1).
/// @return Raw byte count, rounded up to whole bytes.
uint8_t soft_phy_raw_bytes_for_frame(uint8_t frame_len);

// IO868_LINE_RATE_BPS (the protocol's 38400 bps) lives in radio_interface.h, beside the preamble
// duration conversion that shares it.
/// Microseconds in a second, for the air-time arithmetic below.
static constexpr uint32_t SOFT_PHY_US_PER_SECOND = 1000000;
/// Microseconds per millisecond, for comparing an air time with a bound in milliseconds.
static constexpr uint32_t SOFT_PHY_US_PER_MS = 1000;

/// @brief On-air time in microseconds for `bits` bit periods at the protocol's line rate.
///
/// One bit is 1 / 38400 s = 26.04 µs. Computed as an integer division rounded *up*, so the result
/// never falls short and a caller that waits on it never reads the chip's buffer early. The
/// numerator is 64-bit: in 32 bits it would wrap above 4294 bits, and a 2048-byte wake-up
/// preamble is a real transmission length.
constexpr uint32_t soft_phy_bits_air_time_us(uint64_t bits) {
  return static_cast<uint32_t>((bits * SOFT_PHY_US_PER_SECOND + IO868_LINE_RATE_BPS - 1) / IO868_LINE_RATE_BPS);
}

/// @brief On-air time in microseconds for `raw_bytes` bytes at the protocol's line rate.
///
/// One byte is 8 / 38400 s = 208.333 µs, rounded up (see @ref soft_phy_bits_air_time_us).
constexpr uint32_t soft_phy_air_time_us(uint32_t raw_bytes) {
  return soft_phy_bits_air_time_us(static_cast<uint64_t>(raw_bytes) * BITS_PER_BYTE);
}

/// Sync word bytes on air after the preamble (`55 FF 33` in the SX1276's own mode, the UART-coded
/// equivalent on the software PHY): three on every 868 MHz chip.
static constexpr uint16_t IO868_SYNC_WORD_BYTES = 3;

/// Bits the software PHY sends per preamble byte: the preamble is a raw byte stream, so each byte
/// is 8 bit periods. Chips whose coder frames preamble bytes differently pass their own number.
static constexpr uint8_t SOFT_PHY_PREAMBLE_BITS_PER_BYTE = 8;

/// @brief Time on air of one 868 MHz transmission: preamble, sync word, and the frame plus its CRC,
/// each byte of the latter a 10-bit UART cell, at the protocol's line rate.
///
/// The sync word and the coded frame are the same on every 868 MHz chip. The preamble is not: how
/// many bit periods one programmed preamble byte occupies depends on the chip's coder, so each
/// driver passes its own number and its `tx_air_time_us()` is this formula.
/// @param preamble_len           Preamble length in programmed bytes.
/// @param frame_len              Frame length in bytes, without the CRC.
/// @param preamble_bits_per_byte Bit periods one programmed preamble byte occupies on air.
/// @return Air time in microseconds, rounded up.
uint32_t io868_tx_air_time_us(uint16_t preamble_len, uint8_t frame_len, uint8_t preamble_bits_per_byte);

/// @brief Slack a driver allows past a transmission's own air time before it gives up waiting for
/// the chip's TX-done interrupt.
///
/// Covers what happens around the air time on every 868 MHz chip: PLL lock and PA ramp before the
/// first bit, the front-end switch, the 100 µs poll step and task preemption on the ESP32 loop.
/// Each of these is milliseconds at most, so a chip that has not reported TX-done this long after
/// its frame should have ended has stopped transmitting (reset, brown-out, lost interrupt mapping)
/// and waiting longer only blocks the loop: a 1W command sends four copies, each of which would
/// otherwise wait out a fixed multi-second guard.
static constexpr uint32_t TX_DONE_GUARD_MS = 250;

/// @brief How long a driver waits for TX-done after starting a transmission.
/// @param air_time_us The transmission's air time (`RadioDriver::tx_air_time_us()`).
/// @return The air time rounded up to whole milliseconds, plus @ref TX_DONE_GUARD_MS.
constexpr uint32_t tx_done_timeout_ms(uint32_t air_time_us) {
  return ((air_time_us + SOFT_PHY_US_PER_MS - 1) / SOFT_PHY_US_PER_MS) + TX_DONE_GUARD_MS;
}

/// @brief Recover a frame's total length from the very first UART cell of a reception.
///
/// CTRL0 bits [4:0] hold `frame_length - 1` (see proto_frame.h), and CTRL0 is the first byte
/// after the sync word — so ten bits of air time are enough to learn how long the whole frame
/// will be. Alignment is not yet known at that point, so every probe offset is tried and the
/// largest plausible answer wins: over-waiting by a few bytes costs a little latency, whereas
/// under-waiting would truncate the frame.
/// @param raw Raw bytes read from the chip's data buffer, starting at the reception's own offset.
/// @param raw_len Number of raw bytes available (three is enough at any alignment).
/// @return Plausible frame length in bytes, or 0 when no offset yields one.
uint8_t soft_phy_peek_frame_length(const uint8_t *raw, uint8_t raw_len);

/// @brief UART-encode a buffer of bytes (start bit 0, 8 data bits LSB-first, stop bit 1).
/// @return Number of encoded bytes, or 0 if the output buffer is too small.
uint8_t uart_encode_packet(const uint8_t *data, uint8_t len, uint8_t *encoded, uint8_t encoded_max_len);

}  // namespace home_io_control
}  // namespace esphome
