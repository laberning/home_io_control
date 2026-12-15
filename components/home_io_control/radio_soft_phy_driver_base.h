#pragma once

/// @file radio_soft_phy_driver_base.h
/// @brief Shared driver flow for radios using the software PHY (SX1262, LR1121, SX1276 in software mode).
/// @ingroup hioc_radio
///
/// RadioSX1262 and RadioLR1121 both lack the SX1276's IoHomeOn hardware framing, so both
/// reproduce IO-Homecontrol framing in software on top of generic GFSK support
/// (`radio_soft_phy.h`'s UART bit-encode/probe). RadioSX1276Software does the same on the
/// SX1276, for devices that pause between characters (ADR 0170). Beyond that shared bit-level
/// codec, the drivers' IRQ-driven RX state machine and TX orchestration are identical in every
/// detail that isn't chip-specific transport or register encoding, so this class holds that
/// shared flow once instead of each driver maintaining its own copy.
///
/// This class holds everything the drivers do identically: `wait_for_packet()`/
/// `check_for_packet()`'s IRQ polling and sync/RX-done race resolution, `read_rx_packet()`'s
/// buffer-read and UART-probe recovery, `send_packet()`'s TX orchestration, `read_rssi()`'s
/// formula, and the response-preamble/post-TX-settle tuning fields. What genuinely differs
/// between the chips — SPI opcode encoding/transport, IRQ bit values and word width,
/// register-level packet/modulation parameter encoding, and the handful of one-off steps one
/// chip needs that the other doesn't (SX1262's buffer-base-address write, LR1121's high-ACP
/// pre-TX workaround and preamble-tolerant activity check) — stays behind virtual primitives and
/// hooks implemented by `RadioSX1262`/`RadioLR1121`/`RadioSX1276Software`.

#include "radio_interface.h"
#include "radio_preamble_hold.h"
#include "radio_soft_phy.h"

#include <cstddef>
#include <cstdint>

namespace esphome {
namespace home_io_control {

/// Fixed raw-RX probe length. Typical traffic is 23-25 byte protocol frames (34 raw bytes packed
/// with CRC); the binding case is the largest frame the probe must still recover intact — a 1W CMD
/// 0x30 add-controller with its out-of-length MAC trailer, which packs to 47 raw bytes and needs
/// up to 9 more bits of headroom for the probe's leading bit-offset sweep. 48 bytes covers that
/// (see the SOFT_PHY_MAX_WIRE_FRAME_RAW_BYTES static_assert below) without relying on either
/// chip's variable-length engine. This is a protocol-frame-size property, not a chip quirk, so
/// both drivers share one value — used here for the raw-probe threshold in @ref
/// SoftPhyDriverBase::read_rx_packet and by each driver's own `set_rx_packet_params()` for the
/// configured RX payload length.
static constexpr uint8_t SOFT_PHY_RX_PROBE_PACKET_LEN = 48;

/// Sentinel meaning "every IRQ bit counts as activity" — the default for @ref
/// SoftPhyDriverBase::activity_irq_mask. No concrete driver uses it any more: SX1262, LR1121 and
/// the SX1276 all report PreambleDetected and override this to exclude it (see
/// SX1262_IRQ_ACTIVITY_MASK / LR1121_IRQ_ACTIVITY_MASK). Kept as the base-class default for a
/// hypothetical future driver that never unmasks PreambleDetected in the first place, where "any
/// bit" is genuinely safe again.
static constexpr uint32_t SOFT_PHY_ALL_IRQ_BITS = 0xFFFFFFFF;

/// Raw bytes read in the first stage of a length-driven receive — enough to hold CTRL0's UART
/// cell (10 bits) at any of the probe's bit alignments (up to 9 bits of slack).
static constexpr uint8_t SOFT_PHY_EARLY_HEADER_RAW_BYTES = 3;

/// Air-time margin added before every mid-reception buffer read, in raw bytes.
///
/// Covers the lag between a byte finishing on air and the chip having it in its data buffer, plus
/// the granularity of the polled sync-word observation. Two byte-times is generous at this line
/// rate and still leaves a length-driven receive far ahead of the fixed-length RX_DONE.
static constexpr uint8_t SOFT_PHY_EARLY_READ_MARGIN_BYTES = 2;

/// Poll interval while waiting out a frame's remaining air time, in microseconds.
static constexpr uint32_t SOFT_PHY_EARLY_POLL_US = 100;

/// Smallest receive window a length-driven receive will be attempted in, in milliseconds.
///
/// The longest possible frame (FRAME_MAX_SIZE + CRC, UART-packed) occupies ~9.4 ms of air time, so
/// a caller with less than this left cannot finish one either way. Declining up front keeps the
/// early path from spending a short window's whole budget on a receive it cannot complete.
static constexpr uint32_t SOFT_PHY_EARLY_MIN_WINDOW_MS = 12;

/// Blocking budget @ref SoftPhyDriverBase::check_for_packet gives a length-driven receive, in
/// milliseconds — the `timeout_ms` passed to `try_early_completion_()` from the non-blocking
/// idle-loop RX path (issue #81). The real bound on how long that call can block is the frame's
/// own air time (~9.4 ms worst case, see @ref SOFT_PHY_EARLY_MIN_WINDOW_MS), not this number; this
/// value only has to be large enough not to cut a genuine frame short. It is not itself a tight
/// bound on loop() latency — the actual air time is what stays well inside a loop() tick
/// (~16-30 ms) — and either way it is dwarfed by the 1-3 s a blocking exchange already costs
/// `loop()`.
static constexpr uint32_t SOFT_PHY_IDLE_RX_COMPLETION_BUDGET_MS = 20;

/// Wait after retuning to the TX channel before the clear-channel RSSI reading. A retune on these
/// chips is standby → SetRfFrequency → SetRx (the TCXO stays on in XOSC standby), after which the
/// PLL has to relock and the instantaneous RSSI has to average over the new channel; 1 ms covers
/// that with margin and costs nothing next to a preamble.
/// \todo Confirm on the bench (Heltec V3, T3-S3 LR1121): time the retune and compare the reading
/// against one taken after a long dwell on the same channel.
static constexpr uint32_t SOFT_PHY_CCA_SETTLE_US = 1000;

/// Longest a detected preamble keeps the receiver running across dwell timeouts, in milliseconds.
///
/// A dwell that times out while PreambleDetected is latched leaves RX and the latched bit alone, so
/// the caller's linger guard keeps the channel (see SoftPhyDriverBase::preamble_hold_).
/// Restarting RX there throws the preamble away and, measured on the bench, lost frames whose sync
/// arrived within a millisecond of the restart. The cap covers a preamble detected at the start of
/// a dwell (one dwell, ~9 ms) plus the longest preamble-to-sync measured on air from a discovery
/// answer (21 ms, the key-extraction responder's 80-byte answer; real devices ~14 ms), and bounds
/// what a false detection on noise can cost.
static constexpr uint32_t SOFT_PHY_PREAMBLE_HOLD_MS = 30;

/// After a renewed idle hold restarts RX on the held channel, how long the idle hop waits for the
/// preamble to be detected again before it moves on, in milliseconds. Measured on the bench:
/// re-detection of a preamble still on air takes about 1 ms on both chips; 4 ms leaves margin.
static constexpr uint32_t SOFT_PHY_IDLE_RENEW_REDETECT_MS = 4;

/// Polling granularity added on top of an air time: the receive loops poll once per millisecond.
static constexpr uint32_t SOFT_PHY_POLL_MARGIN_MS = 2;

/// Extra time a reception gets once its sync word is seen, past the caller's deadline, in
/// milliseconds: the fixed-length probe's own air time after sync (48 raw bytes, 10 ms) plus the
/// polling margin. Without it a frame whose sync lands near the end of a dwell or linger is
/// abandoned mid-reception and lost.
static constexpr uint32_t SOFT_PHY_POST_SYNC_GRACE_MS =
    ((soft_phy_air_time_us(SOFT_PHY_RX_PROBE_PACKET_LEN) + SOFT_PHY_US_PER_MS - 1) / SOFT_PHY_US_PER_MS) +
    SOFT_PHY_POLL_MARGIN_MS;

static_assert(SOFT_PHY_IDLE_RX_COMPLETION_BUDGET_MS >= SOFT_PHY_EARLY_MIN_WINDOW_MS,
              "a budget below the minimum window makes try_early_completion_() decline every "
              "idle-path call, silently turning issue #81's fix into a no-op");

// RX_HOP_HOLDOFF_US (radio_interface.h) exists to outlast the fixed-length RX_DONE on the
// software-PHY chips. Tied here, in the one header that can see both sides of the arithmetic,
// so a change to either constant that breaks the relationship fails the build instead of
// silently turning issue #81's gate back into the bug it fixes.
static_assert(RX_HOP_HOLDOFF_US >= soft_phy_air_time_us(SOFT_PHY_RX_PROBE_PACKET_LEN),
              "the hop holdoff must outlast the fixed-length RX_DONE it exists to wait for — a "
              "shorter bound lets the hop fire while the frame it is protecting is still on air, "
              "silently turning issue #81's gate back into the bug");

/// Largest real IO-Homecontrol frame the fixed-length RX probe has to recover intact: a 1W CMD
/// 0x30 "add controller". Its 9-byte header + 20-byte payload (wrapped key[16] + manufacturer[1] +
/// data[1] + sequence[2]) = 29 declared bytes, and it carries a 6-byte authenticator as an
/// out-of-length trailer *after* the declared length but still under the CRC — so the probe must
/// hold 29 + 6 = 35 wire bytes. This is larger than any frame CTRL0's length field alone
/// describes, which is why it, not FRAME_MAX_DECLARED_SIZE, is the binding case.
static constexpr uint16_t SOFT_PHY_MAX_WIRE_FRAME_BYTES =
    FRAME_MIN_SIZE + AES_KEY_SIZE + 1 /*manufacturer*/ + 1 /*data*/ + 2 /*sequence*/ + HMAC_SIZE;

/// Raw on-air bytes that frame occupies once its 2-byte CRC is appended and the whole thing is
/// UART-packed into 10-bit cells (start + 8 data + stop), rounded up to whole bytes — the same
/// arithmetic as soft_phy_raw_bytes_for_frame(), spelled out here because that helper is not
/// constexpr. Plus `UART_PROBE_MAX_BIT_OFFSET - 1` bits: the probe locates the frame start by
/// sweeping leading alignments, so a recovered frame can begin that many bits into the raw buffer.
/// 35 + 2 = 37 cells = 370 bits, + 9 slack bits = 379 → 48 raw bytes, exactly the probe length.
/// Pauses between cells (up to UART_MAX_IDLE_BITS each, radio_soft_phy.h) are not budgeted: on this
/// frame they have the 5 bits left over, and a frame whose pauses outrun the probe is cut short and
/// fails its CRC like any truncated frame. The frames seen with pauses have 25 cells at most, which
/// leaves them 125 bits even at the worst alignment.
static constexpr uint16_t SOFT_PHY_MAX_WIRE_FRAME_RAW_BYTES =
    ((SOFT_PHY_MAX_WIRE_FRAME_BYTES + FRAME_CRC_SIZE) * UART_CELL_BITS + (UART_PROBE_MAX_BIT_OFFSET - 1) +
     BITS_PER_BYTE - 1) /
    BITS_PER_BYTE;

static_assert(SOFT_PHY_MAX_WIRE_FRAME_RAW_BYTES <= SOFT_PHY_RX_PROBE_PACKET_LEN,
              "the fixed-length RX probe must hold a UART-packed 1W 0x30 add-controller frame with "
              "its out-of-length MAC trailer and CRC, at any of the probe's leading bit alignments "
              "— a shorter probe clips the trailer (or CRC) off an enrollment frame mid-air and the "
              "frame is silently dropped");

static_assert(SOFT_PHY_RX_PROBE_PACKET_LEN <= RADIO_PACKET_BUFFER_SIZE,
              "the RX probe is read into RadioRxPacket::raw / ::data, which are "
              "RADIO_PACKET_BUFFER_SIZE bytes — if a growing frame format pushes the probe length "
              "past the buffer (via the assert above), those reads overflow");

// FRAME_MAX_WIRE_SIZE (proto_sizes.h) — a full 32-byte declared frame *plus* a trailer plus CRC —
// packs to 50 raw bytes (52 with the bit-offset slack applied above), past this 48-byte probe. It
// is unreachable only because no real frame combines a 32-byte declared length with an
// out-of-length trailer: the trailer rides exclusively on CMD 0x30, whose declared length is fixed
// at 29. If a second trailer-bearing command with a longer declared length is ever added,
// SOFT_PHY_MAX_WIRE_FRAME_BYTES above must grow to match and this probe length will need to grow
// with it.

// === Device-error decoding ===
// Both chips report a 16-bit "device errors" word (SX1262 GetDeviceErrors, LR1121 GetErrors) whose
// bit meanings differ; the decoding and the init-time capture below are shared, the tables are not.

/// One named bit of a chip's device-error word.
struct DeviceErrorBit {
  uint16_t mask;     ///< The bit (or bits) of the error word this row names.
  const char *name;  ///< Log name, e.g. `PLL_LOCK_ERR`.
};

/// Buffer size that always fits format_device_error_bits()'s longest output for either chip (every
/// named bit, `|`-joined, plus an UNKNOWN_0x%04X tail).
static constexpr size_t DEVICE_ERROR_STR_SIZE = 160;

/// @brief Expand a device-error word into a human-readable `NAME|NAME|...` string.
/// @param errors Raw device-error bitmask.
/// @param bits The chip's bit → name table, in output order.
/// @param bit_count Number of rows in @p bits.
/// @param buf Caller-owned output buffer; always NUL-terminated on return.
/// @param buf_size Size of @p buf. Use @ref DEVICE_ERROR_STR_SIZE.
///
/// Writes `"none"` when @p errors is zero, and appends `UNKNOWN_0x%04X` for any set bit with no
/// name in the table so an undocumented flag still shows up in the log.
void format_device_error_bits(uint16_t errors, const DeviceErrorBit *bits, size_t bit_count, char *buf,
                              size_t buf_size);

/// @copybrief format_device_error_bits
/// @tparam N Row count of the chip's table, deduced from the array so no caller counts it by hand.
template<size_t N>
void format_device_error_bits(uint16_t errors, const DeviceErrorBit (&bits)[N], char *buf, size_t buf_size) {
  format_device_error_bits(errors, bits, N, buf, buf_size);
}

/// A chip's own decoder, as passed to SoftPhyDriverBase::dump_init_device_errors_().
using DeviceErrorFormatter = void (*)(uint16_t errors, char *buf, size_t buf_size);

/// @brief Shared RX/TX driver flow for the software-PHY radios (SX1262, LR1121, SX1276 in software mode).
/// @ingroup hioc_radio
class SoftPhyDriverBase : public RadioDriver {
 public:
  /// @param rst_pin Active-low hardware reset pin, forwarded to RadioDriver.
  /// @param busy_pin BUSY line polled by @ref wait_busy_ before every SPI transaction — the
  ///   opcode-based chips (SX1262, LR1121) require this. A register-based chip with no BUSY line
  ///   (SX1276) passes nullptr and never calls @ref wait_busy_.
  /// @param busy_timeout_ms How long @ref wait_busy_ waits for BUSY to drop before declaring the
  ///   chip failed. Chip-specific (SX1262: 10 ms: RC-oscillator timing; LR1121: 3000 ms, matched
  ///   to RadioLib's post-reset boot-ROM wait) — this class has no opinion on the value, only on
  ///   where it's stored and how it's used.
  /// @param default_post_tx_settle_us Chip-specific default post-TX settling delay, same rationale.
  SoftPhyDriverBase(InternalGPIOPin *rst_pin, InternalGPIOPin *busy_pin, uint32_t busy_timeout_ms,
                    uint16_t default_post_tx_settle_us)
      : RadioDriver(rst_pin),
        busy_pin_(busy_pin),
        post_tx_settle_us_(default_post_tx_settle_us),
        busy_timeout_ms_(busy_timeout_ms) {
    this->response_preamble_ = this->preamble_bytes_for_ms(RESPONSE_PREAMBLE_MS);
  }

  /// @copydoc RadioDriver::send_packet
  TxResult send_packet(const uint8_t *data, uint8_t len, const RadioTxConfig &tx_config) override;
  /// @copydoc RadioDriver::wait_for_packet
  bool wait_for_packet(RadioRxPacket &packet, uint32_t timeout_ms) override;
  /// @copydoc RadioDriver::check_for_packet
  bool check_for_packet(RadioRxPacket &packet) override;
  /// @copydoc RadioDriver::arm_rx_bit_correction
  ///
  /// Without an arming wait the decoder runs exactly as it always has.
  void arm_rx_bit_correction(bool armed) override { this->rx_bit_correction_armed_ = armed; }
  /// @copydoc RadioDriver::change_frequency
  void change_frequency(uint32_t freq_hz) override;
  /// @copydoc RadioDriver::read_rssi
  ///
  /// Same formula on both chips (`-(int16_t) raw / 2`, see @ref raw_rssi_to_dbm_); only the opcode
  /// used to read the single raw byte differs, via @ref read_rssi_raw_byte. Antenna-referred: the
  /// gain of an external receive front end is removed, see @ref front_end_rx_gain_db.
  std::optional<int16_t> read_rssi() override;
  /// @copydoc RadioDriver::cca_settle_us
  [[nodiscard]] uint32_t cca_settle_us() const override { return SOFT_PHY_CCA_SETTLE_US; }
  /// @copydoc RadioDriver::is_sync_detected
  bool is_sync_detected() override;
  /// @copydoc RadioDriver::is_preamble_detected
  ///
  /// Reads the live, sticky PreambleDetected bit. A dwell that times out on a preamble keeps RX and
  /// that bit (see `preamble_hold_`), so this stays true for the rest of the hold.
  bool is_preamble_detected() override;
  /// @copydoc RadioDriver::reception_in_progress
  ///
  /// Holds on the frame itself (the recorded holdoff, RX_HOP_HOLDOFF_US) and on a start preamble
  /// whose sync word is still to come (the preamble hold). The idle hop leaves a channel after a few
  /// milliseconds, well inside a start preamble, so without the preamble hold it would retune under
  /// the frame it has just found. The hold lasts `SOFT_PHY_PREAMBLE_HOLD_MS` and is then renewed on
  /// the same channel while the preamble is detected again (see `preamble_hold_`). A running hold
  /// answers without SPI; otherwise one IRQ status read looks for a fresh PreambleDetected.
  [[nodiscard]] bool reception_in_progress() override;
  /// @brief Preamble for response/continuation frames: the `response_preamble_ms` tuning converted
  /// at 8 bits per byte (set by the concrete drivers' `apply_tuning()`).
  [[nodiscard]] uint16_t response_preamble() const override { return this->response_preamble_; }

  /// @brief Bit periods per preamble byte: 8, the preamble is a raw byte stream.
  [[nodiscard]] uint8_t preamble_bits_per_byte() const override { return SOFT_PHY_PREAMBLE_BITS_PER_BYTE; }

  /// @brief Transmit time: the preamble (8 bits per byte, a raw byte stream), sync word and
  /// UART-coded frame at the protocol line rate.
  [[nodiscard]] uint32_t tx_air_time_us(uint8_t len, const RadioTxConfig &cfg) const override {
    return io868_tx_air_time_us(cfg.preamble_len, len, SOFT_PHY_PREAMBLE_BITS_PER_BYTE);
  }

 protected:
  // --- Tuning helpers shared by both drivers (values/defaults stay chip-specific) ---
  /// Set the preamble length (bytes) used for response/continuation frames within an exchange.
  void set_response_preamble_(uint16_t preamble) { this->response_preamble_ = preamble; }
  /// Whether a reception of this wait may be corrected: the wait armed it, and the frame arrives in a blocking wait
  /// (`blocking_wait`), never as idle reception (ADR 0171).
  [[nodiscard]] bool may_correct_bit_(bool blocking_wait) const {
    return blocking_wait && this->rx_bit_correction_armed_;
  }
  /// Set the delay between TX completion and re-entering RX.
  void set_post_tx_settle_us_(uint16_t delay_us) { this->post_tx_settle_us_ = delay_us; }
  /// End the idle preamble hold: the frame it was waiting for has arrived, or the channel changed.
  void release_preamble_hold_() { this->preamble_hold_.release(); }
  /// @brief Current @ref wait_busy_ timeout, in milliseconds.
  [[nodiscard]] uint32_t get_busy_timeout_ms_() const { return this->busy_timeout_ms_; }
  /// @brief Number of @ref wait_busy_ calls that ran past their timeout and still found the chip ready.
  [[nodiscard]] uint32_t get_busy_overruns_() const { return this->busy_overruns_; }
  /// @brief Set the @ref wait_busy_ timeout, in milliseconds.
  ///
  /// Exposed so a concrete driver can widen it around a bring-up step that legitimately holds BUSY
  /// far longer than the steady-state value (SX1262 TCXO startup runs up to 50 ms against a 10 ms
  /// default) and then restore it. Pair every widen with a restore.
  void set_busy_timeout_ms_(uint32_t timeout_ms) { this->busy_timeout_ms_ = timeout_ms; }
  /// @brief Wait until @ref busy_pin_ reads low, feeding the watchdog while polling.
  ///
  /// Shared verbatim between SX1262 and LR1121 — the two chips differ only in how long they're
  /// willing to wait (`busy_timeout_ms_`). A call short-circuits once the driver has latched
  /// `failed_`: without that guard, every remaining `configure_radio_()` step after the first
  /// failure would re-run the full timeout, turning one bad boot into tens of seconds of hang at
  /// the LR1121's 3000 ms timeout (harmless but still pointless at the SX1262's 25 ms one).
  ///
  /// The timeout is judged on a BUSY sample read after the deadline, so a task preempted for longer
  /// than the timeout never fails a chip that is ready; such overruns are counted in
  /// `busy_overruns_`.
  void wait_busy_();
  /// @brief Keep the device-error word read at the end of `configure_radio_()` and warn if it is
  ///        non-zero.
  /// @param tag Log tag of the calling driver.
  /// @param chip_label Chip name for the warning, e.g. "SX1262".
  /// @param errors The word read from the chip, before the caller clears its register.
  /// @param format The calling chip's decoder for its device-error word.
  void record_init_device_errors_(const char *tag, const char *chip_label, uint16_t errors,
                                  DeviceErrorFormatter format);
  /// @brief Gain (dB) of the board's external receive front end that the chip's RSSI includes.
  ///
  /// A low-noise amplifier ahead of the radio raises every RSSI reading by its gain, which makes an
  /// idle channel look busy against a threshold defined at the antenna (listen-before-talk) and
  /// makes signal levels incomparable between boards. Drivers whose board has such a front end
  /// override this; @ref raw_rssi_to_dbm_ then reports antenna-referred values. Boards without one
  /// keep the default of 0.
  [[nodiscard]] virtual int8_t front_end_rx_gain_db() const { return 0; }
  /// @brief Convert a chip's raw RSSI byte to an antenna-referred dBm reading.
  /// @param raw Raw byte from the chip (`dBm = -raw / 2` at the radio's input, on both chips).
  /// @return The reading with @ref front_end_rx_gain_db removed. Used for every RSSI this driver
  ///         reports — live (@ref read_rssi) and per received packet — so they share one scale.
  [[nodiscard]] int16_t raw_rssi_to_dbm_(uint8_t raw) const {
    return static_cast<int16_t>((-static_cast<int16_t>(raw) / 2) - this->front_end_rx_gain_db());
  }
  /// @brief Log the init-time device errors under @p tag, or nothing when there were none.
  /// @param tag Log tag of the calling driver, so the line stays inside its own dump section.
  /// @param format The calling chip's decoder for its device-error word.
  void dump_init_device_errors_(const char *tag, DeviceErrorFormatter format) const;
  /// Device-error word a driver reads at the end of `configure_radio_()`, before it clears the
  /// chip's register. The chip still initializes and transmits with some of these set (PLL lock,
  /// calibration, TCXO start), so the config dump reports the captured value: a later read of the
  /// register would only ever see the cleared state.
  uint16_t init_device_errors_{0};
  /// BUSY line, read directly by both concrete drivers' own `dump_debug()` in addition to
  /// @ref wait_busy_, so this stays protected rather than folding entirely into the private
  /// wait-loop state below.
  InternalGPIOPin *busy_pin_;

  // --- Shared RX/TX orchestration (moved verbatim from RadioSX1262/RadioLR1121) ---
  /// Read a received packet from the buffer and return the raw bytes reported by the chip.
  /// Virtual to allow test doubles (both concrete drivers' tests override this).
  virtual bool read_rx_packet(RadioRxPacket &packet, bool blocking_wait, uint32_t irq_status);
  /// Reset RX state machine and buffer. Optionally force standby first.
  void reset_rx_state_(bool force_standby = true);
  /// Minimal path back into RX immediately after a transmission — see the definition for why this
  /// is deliberately not @ref reset_rx_state_.
  void rearm_rx_after_tx_();
  /// End a transmission whose TxDone never came, so the receiver runs again as
  /// RadioDriver::send_packet() promises: standby, then rearm_rx_after_tx_(). When the chip reset
  /// during the transmission it has lost its whole configuration, so the driver restores it first
  /// (@ref restore_configuration_after_reset) instead of asking a reset chip for standby.
  /// @param chip_reset What @ref report_tx_timeout_state found.
  void end_timed_out_tx_(bool chip_reset);

  /// @brief The GFSK SetPacketParams fields both software-PHY chips program identically.
  ///
  /// Both drivers build the same nine-byte SetPacketParams payload in the same order; only the
  /// preamble-detector length and the sync-word selector are chip constants, and only the opcode
  /// and transport differ. Everything else — the field order and the byte/bit preamble conversion
  /// that the `63e2502` fix had to patch in two places — lives in @ref build_gfsk_packet_params.
  struct SoftPhyPacketParams {
    uint16_t preamble_bytes;    ///< Byte-denominated, like every other preamble value in this codebase.
    uint8_t preamble_detector;  ///< Chip-specific detector-length selector.
    uint8_t sync_word_param;    ///< Chip-specific 24-bit sync-word selector.
    uint8_t packet_type;        ///< Known-length / fixed-length selector.
    uint8_t payload_len;        ///< Configured payload length.
    uint8_t crc_type;           ///< Chip-specific CRC-mode selector.
  };
  /// Byte count of the GFSK SetPacketParams payload — identical on both software-PHY chips.
  static constexpr uint8_t GFSK_PACKET_PARAMS_LEN = 9;
  /// @brief Fill the nine-byte GFSK SetPacketParams payload shared by both chips.
  ///
  /// Owns the field order and the ×8 preamble conversion: the SetPacketParams preamble field is
  /// bit-denominated on both chips (Semtech names it `preamble_len_in_bits` /
  /// `pbl_len_in_bit`), but every caller in this codebase passes a byte count. Address comparison
  /// and whitening are always off.
  /// @param p   The chip-independent field values (byte-denominated preamble, chip constants).
  /// @param out Buffer for exactly @ref GFSK_PACKET_PARAMS_LEN bytes.
  ///
  /// Named without the trailing `_` the file's other protected helpers carry: it uses no instance
  /// state, so clang-tidy's `readability-convert-member-functions-to-static` wants it `static`, and
  /// `.clang-tidy`'s `ClassMethodCase = lower_case` then rejects a trailing `_` on a `static`
  /// method. Leaving it `static` and dropping the underscore keeps clang-tidy quiet without a
  /// suppression.
  static void build_gfsk_packet_params(const SoftPhyPacketParams &p, uint8_t out[GFSK_PACKET_PARAMS_LEN]);

  /// @brief Read the raw IRQ status word from the radio.
  /// Virtual to allow test doubles (both concrete drivers' tests override this).
  virtual uint32_t read_irq_status_raw() = 0;
  /// Clear IRQ status bits.
  /// @param irq_mask Bitmask of IRQs to clear (each driver narrows to its own IRQ word width).
  virtual void clear_irq_status(uint32_t irq_mask) = 0;

  /// @name Chip-specific IRQ bit values
  /// Each driver's own IRQ bit constants, exposed as accessors so the shared RX/TX orchestration
  /// never needs to name a chip-specific constant directly.
  ///@{
  [[nodiscard]] virtual uint32_t sync_word_valid_bit() const = 0;
  [[nodiscard]] virtual uint32_t rx_done_bit() const = 0;
  [[nodiscard]] virtual uint32_t tx_done_bit() const = 0;
  [[nodiscard]] virtual uint32_t preamble_detected_bit() const = 0;
  ///@}

  /// @brief IRQ bits that count as "activity" for the internal `poll_until_activity_()` helper
  /// and @ref check_for_packet.
  ///
  /// Default is "any bit" — safe only for a driver whose `SetDioIrqParams`-equivalent mask never
  /// includes `PreambleDetected` in the first place, so a preamble-only reading can never reach
  /// this check. Neither current driver qualifies: both SX1262 and LR1121 unmask
  /// `PreambleDetected` (each for its own reason) and override this to exclude it — a
  /// preamble-only reading means a frame may still be arriving, and treating it as terminal
  /// activity would tear down RX mid-reception.
  [[nodiscard]] virtual uint32_t activity_irq_mask() const { return SOFT_PHY_ALL_IRQ_BITS; }

  // `SOFT_PHY_RX_PROBE_PACKET_LEN` below is a code span, not \ref: doxygen 1.18 can't resolve
  // \ref to it in a whole-project build (details in proto_sizes.h). Autolinking still links it.
  /// @brief Data-buffer offset an in-flight reception is being written to, or a negative value
  /// when this chip must not be read before RX_DONE.
  ///
  /// Neither chip's RX_DONE marks the end of the *frame*: with no hardware framing, RX runs in
  /// fixed-length mode at `SOFT_PHY_RX_PROBE_PACKET_LEN`, so RX_DONE arrives a fixed ~10 ms
  /// after the sync word no matter how short the frame actually was. That delay lands squarely on
  /// the protocol's tightest turnaround — the hub's reply to a device's challenge — so a driver
  /// that can read its buffer while reception is still running opts in here and the shared flow
  /// finishes on the frame's own air time instead (see `try_early_completion_`).
  ///
  /// Default is -1: wait for RX_DONE exactly as before. SX1262 overrides it with the RX base
  /// address it programs in configure_buffer_base(), which is where a single in-flight packet
  /// always starts. LR1121 also opts in, at the base of its one shared TX/RX buffer — see
  /// RadioLR1121::early_rx_read_offset for why a wrong guess there is safe only in combination
  /// with @ref invalidate_stale_rx_content_after_tx.
  [[nodiscard]] virtual int16_t early_rx_read_offset() const { return -1; }

  /// @brief Whether accesses to the chip during a reception can damage the frame that is arriving.
  ///
  /// The default is no: a blocking receive reads the frame's length as soon as its first cell is on air, and
  /// polls the IRQ status while it waits for RX_DONE. For a chip that answers true it stays off the bus from
  /// the sync word on, apart from the reads it needs: the first buffer read (still
  /// `SOFT_PHY_EARLY_HEADER_RAW_BYTES` bytes) comes when the shortest frame can be complete, the second when
  /// the frame has had its air time, and if that gives no valid frame the status is read again only after the
  /// whole fixed raw length has had its air time.
  [[nodiscard]] virtual bool reception_needs_quiet() const { return false; }

  /// @brief Whether a listen that ends with no sync word and no frame restarts the receiver.
  ///
  /// The default is yes: the receiver goes through standby and back into receive, which also clears whatever
  /// state the chip kept. A chip that answers false keeps receiving across the end of a listen: a rotating
  /// listen runs many short slices, and the restart leaves the receiver deaf for part of each one. The listen
  /// then leaves the chip as it is; a frame whose sync word arrives after the last status read is found by the
  /// next listen on this channel, and a retune drops it as it does for any chip. Not asked while a preamble hold
  /// runs (the hold keeps the receiver running for every chip). Asked when the hold's slice is over: a chip that
  /// answers false then keeps the preamble detection it latched until the next retune, reception or transmission.
  [[nodiscard]] virtual bool restarts_receiver_after_empty_listen() const { return true; }

  /// @brief Notice a frame that is arriving by polling the chip, for @ref reception_in_progress.
  ///
  /// A chip whose sync word raises an interrupt arms the hop holdoff in @ref check_for_packet and keeps
  /// the default (nothing). A chip with no such interrupt overrides this: when its sync word has been
  /// seen it calls `note_reception_in_progress_()` and returns true. It runs only when no holdoff
  /// is running, so it costs one status read per idle hop check and none while a frame arrives. An
  /// override also has to bound a sync flag that outlives its frame, or the idle hop never moves on.
  /// @return true when a frame is arriving.
  [[nodiscard]] virtual bool poll_for_frame_in_progress() { return false; }

  /// @brief Blocking budget for the idle-path length-driven receive, in milliseconds (issue #81).
  ///
  /// Virtual only so tests can widen it. The host clock stubs advance `millis()`/`micros()` by one
  /// unit per call (`tests/include/esphome/core/hal.h`), so a frame's few thousand microseconds of
  /// air time also burns a few thousand fake milliseconds — any production-sized budget expires
  /// inside `wait_for_air_time()`'s first stage and the whole path becomes untestable. The existing
  /// blocking-path early-completion tests dodge this by passing `wait_for_packet()` a 20000 ms
  /// timeout; this path has no caller-supplied timeout to widen, so the seam has to live here.
  [[nodiscard]] virtual uint32_t idle_rx_completion_budget_ms() const { return SOFT_PHY_IDLE_RX_COMPLETION_BUDGET_MS; }

  /// Set RF frequency via the chip's own frequency register/opcode encoding, and update
  /// `current_freq_`. Called from both @ref change_frequency and the shared `send_packet()`.
  virtual void set_frequency_register(uint32_t freq_hz) = 0;
  /// Configure RX-specific packet parameters (preamble detector length, fixed probe length).
  virtual void set_rx_packet_params() = 0;
  /// Configure TX packet parameters for one outgoing UART-encoded frame.
  /// @param preamble_len Preamble length in symbols, from the caller's RadioTxConfig.
  /// @param payload_len UART-encoded payload length in bytes.
  virtual void set_tx_packet_params(uint16_t preamble_len, uint8_t payload_len) = 0;
  /// Read the single raw RSSI byte (chip-specific opcode); formula is shared, see @ref read_rssi.
  virtual uint8_t read_rssi_raw_byte() = 0;
  /// Write the UART-encoded TX payload into the chip's TX buffer.
  virtual void write_tx_buffer(const uint8_t *data, uint8_t len) = 0;
  /// Read the chip-reported RX length and buffer offset (raw, before any clamping).
  virtual void get_rx_buffer_status(uint8_t &reported_len, uint8_t &rx_offset) = 0;
  /// Read `len` bytes from the RX buffer starting at `offset`.
  virtual void read_rx_buffer(uint8_t offset, uint8_t *data, uint8_t len) = 0;
  /// Issue the SetTx opcode with the fixed TX timeout — identical 3-byte payload on both chips,
  /// differing only in opcode/transport, so this stays a thin chip-specific wrapper.
  virtual void start_tx() = 0;
  /// Populate the RadioCaptureInfo from chip-specific telemetry (RSSI opcode, packet-status byte,
  /// and IRQ-word-width narrowing all differ per chip).
  virtual void fill_capture_info(bool blocking_wait, uint32_t irq_status, uint8_t rx_offset, uint8_t reported_len,
                                 const uint8_t *raw, uint8_t raw_len, const uint8_t *frame, uint8_t frame_len) = 0;

  /// Take the level of the frame whose sync word was just noticed. Called as the first action of
  /// `try_early_completion_()`, before any buffer read, so the level is taken while the frame is
  /// (normally) still on air. A driver whose packet status is not the frame's own until the chip's
  /// end of packet takes a live level here; the default does nothing, for a chip that latches its
  /// packet status at sync.
  virtual void sample_level_at_sync() {}
  /// Take the channel's level once the early path has the whole frame, before the teardown. A
  /// driver that sampled at sync takes the floor here, to tell a frame noticed in flight from one
  /// noticed after it ended. Called only for a frame received inside a wait
  /// (`EarlyCompletionPath::IN_WAIT`): outside a wait the next frame of a burst can already be on
  /// air, so the channel's level after the frame is not its floor. The default does nothing.
  virtual void sample_level_after_frame() {}
  /// Which receive path `try_early_completion_()` took the frame on.
  enum class EarlyCompletionPath : uint8_t {
    NONE,     ///< Not completing early: the capture is filled after RX_DONE.
    IN_WAIT,  ///< Inside `wait_for_packet()`: the caller expects a frame, typically the reply to the
              ///< hub's own transmission, and `sample_level_after_frame()` runs.
    IDLE,     ///< Inside `check_for_packet()`: any frame on the channel; `sample_level_after_frame()`
              ///< does not run.
  };
  /// The path of the capture being filled: `NONE` for one filled after RX_DONE, otherwise the path
  /// `try_early_completion_()` took. Lets @ref fill_capture_info choose between the level sampled at
  /// sync (with or without the check against the floor) and the packet status.
  [[nodiscard]] EarlyCompletionPath early_completion_path_() const { return this->early_completion_path_state_; }

  /// @brief Hook run immediately before every `SetTx`. No-op by default; LR1121 overrides this to
  /// apply its high-ACP TX-quality workaround, which Semtech's own reference applies unconditionally
  /// before every SetRx/SetTx.
  virtual void before_tx_arm() {}
  /// @brief Log the chip's own state after a transmission that never reported TX-done, before the
  /// driver leaves it, and say whether the chip reset during it. Logs nothing and returns false by
  /// default.
  ///
  /// The shared flow already logs the IRQ word; a chip with a status or error register adds what
  /// tells the cases apart: sent but the interrupt never reached the host, never started, still
  /// transmitting, back in standby after a reset or brown-out, or stopped by a device error.
  /// @param irq_status The IRQ word read after the wait gave up (@ref read_irq_status_raw), so the
  ///        override can say whether the chip itself flagged TX-done (@ref tx_done_bit).
  /// @return true if the state shows the chip reset during the transmission and lost its
  ///         configuration; the caller then calls @ref restore_configuration_after_reset.
  virtual bool report_tx_timeout_state(uint32_t irq_status) {
    (void) irq_status;
    return false;
  }
  /// @brief Program a chip that reset on its own back to the state init() left it in, ending in
  /// RX. Only called after @ref report_tx_timeout_state returned true; no-op by default.
  ///
  /// The host side (pins, interrupt handler, runtime tuning kept in members) survives a chip
  /// reset, so this is the chip's configuration sequence without the pin setup and reset pulse.
  virtual void restore_configuration_after_reset() {}
  /// @brief Hook run as part of @ref reset_rx_state_, before re-entering RX. No-op by default;
  /// SX1262 overrides this to (re-)write its buffer base address, which LR1121 doesn't need.
  virtual void configure_buffer_base() {}
  /// @brief Hook run from @ref rearm_rx_after_tx_, after a transmission and before re-entering RX.
  /// No-op by default.
  ///
  /// SX1262 has a real address split written once at init (@ref configure_buffer_base): TX always
  /// builds at its own base, RX always lands at a different one, so nothing a transmission wrote
  /// can ever appear where a length-driven receive (@ref early_rx_read_offset) later reads from.
  /// LR1121 has no such split — one shared 256-byte buffer for both directions, and `WriteBuffer`
  /// always starts from the buffer base (see `write_buffer_`'s doc comment) — so after every LR1121
  /// transmission, the offset a length-driven receive will read from holds a real, CRC-valid,
  /// UART-encoded copy of the hub's own last-sent frame. That is not noise: if
  /// `early_rx_read_offset()`'s offset guess ever turns out to be wrong, reading that residue back
  /// would pass every stage of `try_early_completion_()` and hand back the hub's own transmission as
  /// a phantom received packet — worse than doing nothing, since `check_for_packet()` would then
  /// tear down and re-arm RX (issue #81's `force_standby` path) over whatever real reception was
  /// actually in progress. RadioLR1121 overrides this to overwrite that offset with a few
  /// non-frame-shaped bytes after every TX, so a wrong offset guess degrades back to reading genuine
  /// garbage — which correctly fails the length-driven receive's stage 1 or stage 3 — instead of a
  /// valid-looking phantom frame.
  virtual void invalidate_stale_rx_content_after_tx() {}

 private:
  // === wait_for_packet/check_for_packet state-machine helpers (private) ===
  /// Poll for first *terminal* radio activity (IRQ pin or an IRQ status bit within
  /// @ref activity_irq_mask) within timeout.
  bool poll_until_activity_(uint32_t start, uint32_t timeout_ms, uint32_t &irq);
  /// At a dwell timeout: start or continue a preamble hold when `irq` has PreambleDetected set and
  /// the hold is younger than @ref SOFT_PHY_PREAMBLE_HOLD_MS (no renewal in a blocking listen). True means "leave RX
  /// running"; false means the caller resets RX, which also ends any hold.
  bool hold_rx_for_preamble_(uint32_t irq);
  /// Resolve the SYNC_WORD_VALID → RX_DONE race condition common to both chips, and — on a chip
  /// that opts into @ref early_rx_read_offset — give the length-driven receive its chance first.
  /// @param early_completed Set when a whole CRC-valid frame was recovered without waiting for
  ///   RX_DONE; `packet` is then already populated and the caller is done.
  bool resolve_sync_race_(uint32_t start, uint32_t timeout_ms, uint32_t &irq, RadioRxPacket &packet,
                          bool &early_completed);
  /// Finish a reception on the frame's own air time rather than on the chip's fixed-length
  /// RX_DONE. Returns true only when a CRC-valid frame was recovered.
  bool try_early_completion_(RadioRxPacket &packet, uint32_t sync_us, uint32_t irq_status, uint32_t start_ms,
                             uint32_t timeout_ms, EarlyCompletionPath path);
  /// Finalize receive: read the packet if RX_DONE is set, otherwise record failure.
  bool finalize_receive_(RadioRxPacket &packet, uint32_t irq);

  EarlyCompletionPath early_completion_path_state_{EarlyCompletionPath::NONE};  ///< See @ref early_completion_path_.
  bool rx_bit_correction_armed_{false};  ///< The running wait asked for the correction (@ref arm_rx_bit_correction).
  uint16_t response_preamble_;
  uint16_t post_tx_settle_us_;
  uint32_t busy_timeout_ms_;
  /// @brief How many @ref wait_busy_ calls ran past `busy_timeout_ms_` and still found the chip ready.
  ///
  /// Each one is a task preemption (Wi-Fi, flash) that outlasted the timeout while the chip was
  /// already ready; the diagnostic dump prints it so a field report shows how often it happens.
  uint32_t busy_overruns_{0};

  /// @brief The preamble hold (see @ref PreambleHold): slice, renewal and chain bound in one place.
  ///
  /// `PreambleDetected` is excluded from @ref activity_irq_mask (a bare preamble is not terminal
  /// activity), so a dwell can time out while a frame's preamble is on air. Restarting RX there (the
  /// normal timeout path, `reset_rx_state_()`) throws that preamble away; a restart within about a
  /// millisecond of the sync loses the frame. So `poll_until_activity_()`'s timeout leaves RX and the
  /// sticky bit alone while the bit is set, and `listen()`'s guard, reading the live bit through
  /// @ref is_preamble_detected, keeps the channel. On the idle path a preamble seen by
  /// `check_for_packet()` or by @ref reception_in_progress starts the same hold, which keeps the idle
  /// hop off the channel, and that path renews it (see below). The hold ends when a frame arrives,
  /// when RX is reset or re-armed (`reset_rx_state_()`, `rearm_rx_after_tx_()`), on a retune, or
  /// after @ref SOFT_PHY_PREAMBLE_HOLD_MS in a blocking listen, which bounds a false detection on
  /// noise.
  ///
  /// The idle hop renews instead of ending at the slice: a wake-up preamble (hundreds of ms) is far longer
  /// than the slice, and leaving costs about 8 ms away from the channel, an interval in which the
  /// sync word of every copy of a fixed-length preamble lands at the same phase. On the LR1121 that
  /// phase is the end of the slice or the gap, so it lost most long copies; restarting RX on the
  /// same channel keeps the receiver there and the preamble is detected again within about 1 ms
  /// (@ref SOFT_PHY_IDLE_RENEW_REDETECT_MS bounds the wait). The run is bounded by
  /// @ref IDLE_PREAMBLE_HOLD_CHAIN_MS.
  PreambleHold preamble_hold_{
      {SOFT_PHY_PREAMBLE_HOLD_MS, SOFT_PHY_IDLE_RENEW_REDETECT_MS, IDLE_PREAMBLE_HOLD_CHAIN_MS}};
};

}  // namespace home_io_control
}  // namespace esphome
