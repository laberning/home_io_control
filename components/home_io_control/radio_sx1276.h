#pragma once

/// @file radio_sx1276.h
/// @brief SX1276 radio driver for IO-Homecontrol.
/// @ingroup hioc_radio
///
/// Implements the RadioDriver interface for the Semtech SX1276 transceiver.
/// Configures the chip in FSK mode with the IoHomeOn hardware feature that
/// handles CRC and packet framing specific to the IO-Homecontrol protocol. The chip's second
/// driver, which frames in software, is RadioSX1276Software (`radio_sx1276_software.h`, ADR 0170);
/// what belongs to the chip itself lives in `radio_sx1276_chip.h`.

#include "radio_interface.h"
#include "radio_preamble_hold.h"
#include "radio_soft_phy.h"  // io868_tx_air_time_us(), soft_phy_air_time_us()
#include "radio_sx1276_chip.h"
#include "esphome/core/hal.h"

namespace esphome {
namespace home_io_control {

/// Bit periods the SX1276 sends per programmed preamble byte: its IoHomeOn coder frames each
/// preamble byte with a start and a stop bit like a data byte, so a preamble of N bytes is 10 N
/// bit periods, a quarter longer than the 8 N of a raw byte stream. Bench measurement of the
/// transmitted bursts: 32 bytes occupied 332 bits, 80 bytes 812 bits, 2048 bytes 20,484 bits
/// (533 ms); the software-PHY chips sent 16,390 bits (427 ms) for the same 2048 bytes.
static constexpr uint8_t SX1276_PREAMBLE_BITS_PER_BYTE = 10;

// ============================================================================
// SX1276 Radio Driver
// ============================================================================

/// @brief SX1276 implementation of RadioDriver.
/// @ingroup hioc_radio
///
/// Manages the SX1276 via SPI using the SpiAccess interface. Configures the chip
/// in FSK mode with IoHomeOn for hardware CRC and IO‑Homecontrol packet framing.
class RadioSX1276 : public RadioDriver {
 public:
  RadioSX1276(SpiAccess *spi, InternalGPIOPin *rst_pin, InternalGPIOPin *dio0_pin, InternalGPIOPin *dio4_pin,
              uint8_t tx_power, uint8_t pa_pin)
      : RadioDriver(rst_pin), chip_(spi, tx_power, pa_pin), dio0_pin_(dio0_pin), dio4_pin_(dio4_pin) {
    this->response_preamble_ = this->preamble_bytes_for_ms(RESPONSE_PREAMBLE_MS);
  }

  /// @brief Initialize the SX1276 radio (reset, calibrate, configure registers).
  /// @return true on success; false on failure (e.g., version check).
  bool init() override;
  /// @brief Transmit a frame with specified frequency and preamble.
  /// @param data Pointer to payload bytes.
  /// @param len Payload length.
  /// @param tx_config Transmission config (frequency, preamble).
  /// @return SENT, CHANNEL_BUSY or FAILED (no PacketSent within the air time plus guard). The chip
  /// is in Rx on return in every case.
  TxResult send_packet(const uint8_t *data, uint8_t len, const RadioTxConfig &tx_config) override;
  /// @brief Blocking wait for a packet with timeout.
  /// @param packet Output: received packet (freq, len, data).
  /// @param timeout_ms Maximum time to wait.
  /// @return true if a packet was received; false on timeout.
  bool wait_for_packet(RadioRxPacket &packet, uint32_t timeout_ms) override;
  /// @brief Non‑blocking check for a received packet (called from loop).
  /// @param packet Output: received packet if any.
  /// @return true if a packet was read; false if no interrupt fired.
  bool check_for_packet(RadioRxPacket &packet) override;
  /// @brief Change RF frequency using fast hop (no standby needed).
  /// @param freq_hz New frequency in Hz.
  void change_frequency(uint32_t freq_hz) override;
  /// @brief Read instantaneous RSSI (dBm) while in RX mode (used for LBT).
  ///
  /// Live read of the channel, the right measurement before a send. A received frame's level in
  /// RadioCaptureInfo::rssi_dbm is a different reading: the one latched when its sync word was seen.
  /// @return RSSI in dBm (negative).
  std::optional<int16_t> read_rssi() override;
  /// @copydoc RadioDriver::is_sync_detected
  bool is_sync_detected() override;
  /// @copydoc RadioDriver::is_preamble_detected
  bool is_preamble_detected() override;
  /// @copydoc RadioDriver::reception_in_progress
  ///
  /// Read live from REG_IRQ_FLAGS1 rather than recorded from check_for_packet(): DIO0 carries
  /// PayloadReady only, so this driver's check_for_packet() returns before reading any register
  /// while a frame is still arriving and has nothing to record (issue #81).
  ///
  /// Holds on SyncAddressMatch (the frame itself, bounded by RX_HOP_HOLDOFF_US) and on
  /// PreambleDetect (a start preamble whose sync word is still to come): a hold of
  /// SX1276_IDLE_PREAMBLE_HOLD_MS, renewed on the same channel while the preamble is detected again
  /// (see PreambleHold), bounded by IDLE_PREAMBLE_HOLD_CHAIN_MS. The preamble hold is meaningful
  /// only because change_frequency() restarts the receiver, which clears the flag; without that it
  /// latches on the first preamble (or noise) and stays set across hops. A renew is that same
  /// restart on the held channel.
  [[nodiscard]] bool reception_in_progress() override;
  /// @brief Per-channel dwell for a rotating listen (SX1276).
  ///
  /// The SX1276 supports FastHop (PllHop), so frequency changes need no standby transition and a
  /// short slice is enough. Governs discovery and the broadcast roll-call alike (see @ref
  /// RadioDriver::hop_dwell_ms). The value comes from the user-facing
  /// `sx1276_discovery_hop_slice_ms` tuning field.
  [[nodiscard]] uint16_t hop_dwell_ms(const TuningConfig &tuning) const override {
    return tuning.sx1276_discovery_hop_slice_ms;
  }
  /// @copydoc RadioDriver::cca_settle_us
  [[nodiscard]] uint32_t cca_settle_us() const override { return SX1276_CCA_SETTLE_US; }
  /// @copydoc RadioDriver::channel_check_ms
  [[nodiscard]] uint32_t channel_check_ms() const override { return SX1276_CHANNEL_CHECK_MS; }
  /// @copydoc RadioDriver::tx_setup_ms
  [[nodiscard]] uint32_t tx_setup_ms() const override { return SX1276_TX_SETUP_MS; }
  /// @brief TX→RX turnaround capability (SX1276): fast.
  ///
  /// The IoHomeOn TX path returns to RX quickly enough that immediate replies
  /// (including the pairing key-confirm 0x33) are caught through the standard
  /// exchange wait — validated by real-hardware pairing on this driver.
  [[nodiscard]] bool has_fast_tx_rx_turnaround() const override { return true; }
  /// @brief Transmit time (SX1276): the preamble at `SX1276_PREAMBLE_BITS_PER_BYTE` bits per
  /// byte, then the sync word and the IoHomeOn-coded frame at the protocol line rate. The sync
  /// word and frame match the software PHY's waveform; the preamble does not.
  [[nodiscard]] uint32_t tx_air_time_us(uint8_t len, const RadioTxConfig &cfg) const override {
    return io868_tx_air_time_us(cfg.preamble_len, len, SX1276_PREAMBLE_BITS_PER_BYTE);
  }
  /// @brief Bit periods per preamble byte: `SX1276_PREAMBLE_BITS_PER_BYTE`, the IoHomeOn coder frames
  /// each preamble byte like a data byte.
  [[nodiscard]] uint8_t preamble_bits_per_byte() const override { return SX1276_PREAMBLE_BITS_PER_BYTE; }
  /// @brief Preamble for response/continuation frames (SX1276): the `response_preamble_ms` tuning
  /// converted at `SX1276_PREAMBLE_BITS_PER_BYTE` bits per byte.
  [[nodiscard]] uint16_t response_preamble() const override { return this->response_preamble_; }
  /// @brief Apply SX1276 runtime tuning: RX bandwidth and response preamble.
  void apply_tuning(const TuningConfig &tuning) override {
    this->chip_.set_rx_bandwidth(tuning.sx1276_rx_bandwidth);
    this->set_response_preamble_(this->preamble_bytes_for_ms(tuning.response_preamble_ms));
  }
  /// @brief Switch radio into continuous receive mode.
  void set_mode_rx() override;
  /// @brief Switch radio into standby mode.
  void set_mode_standby() override;
  /// @copydoc RadioDriver::chip_name
  [[nodiscard]] const char *chip_name() const override { return "sx1276"; }
  /// @brief Dump radio‑specific debug info to log.
  void dump_debug() override;

 protected:
  // --- Tuning helpers (applied via apply_tuning) ---
  /// Set the preamble length used for response/continuation frames within an exchange.
  /// @param preamble Preamble length in bytes.
  void set_response_preamble_(uint16_t preamble) { this->response_preamble_ = preamble; }

  /// The PreambleDetect half of reception_in_progress(): true while the idle preamble hold, with
  /// its renewals, says to stay on the channel.
  bool preamble_hold_();

  // --- Radio hardware control ---
  /// Set the operating mode (sleep/standby/tx/rx) and wait for mode completion.
  /// @param mode One of MODE_SLEEP, MODE_STDBY, MODE_TX, or MODE_RX.
  void set_mode_(uint8_t mode);
  /// Perform full radio configuration (called during init).
  void configure_radio_();
  /// Run image calibration routine (required after reset).
  void run_image_cal_();
  /// End every transmission, sent or timed out, in Rx with the short RX preamble restored. The
  /// idle hop only retunes (FastHop), so a chip left outside Rx would never receive again, and its
  /// RSSI register would keep the last level forever, which can make every clear-channel check
  /// read busy (issue #228).
  void return_to_rx_after_tx_();
  /// Wait until FIFO payload is ready (polling for TX/RX readiness).
  /// @param timeout_ms How long to wait.
  /// @param saw_dio0 Output: true if DIO0 fired.
  /// @param irq1 Output: IRQ flags 1.
  /// @param irq2 Output: IRQ flags 2.
  /// @return true if payload ready before timeout; false otherwise.
  bool poll_until_payload_ready_(uint32_t timeout_ms, bool &saw_dio0, uint8_t &irq1, uint8_t &irq2);
  /// Read a packet from the RX FIFO into a buffer.
  /// @param buf Output buffer.
  /// @param buf_size Size of buf.
  /// @return Number of bytes read.
  uint8_t read_fifo_packet_(uint8_t *buf, uint8_t buf_size);
  /// Populate last_capture_ from raw telemetry.
  /// Note: `crc_error` is never set on this driver — in IoHomeOn mode the hardware
  /// silently drops frames with a bad CRC before they reach the FIFO.
  /// @param blocking_wait if this was a blocking receive.
  /// @param irq1 IRQ flags 1.
  /// @param irq2 IRQ flags 2.
  /// @param rssi Raw REG_RSSI_VALUE of the frame (level at sync-word detection, see Sx1276Chip::latched_rssi()), or
  ///   nullopt when unknown.
  /// @param raw Pointer to raw bytes (may be nullptr).
  /// @param raw_len Length of raw buffer.
  /// @param frame Pointer to parsed frame bytes (may be nullptr).
  /// @param frame_len Length of parsed frame.
  void fill_capture_info_(bool blocking_wait, uint8_t irq1, uint8_t irq2, std::optional<uint8_t> rssi,
                          const uint8_t *raw, uint8_t raw_len, const uint8_t *frame, uint8_t frame_len);

  /// DIO0 ISR — sets dio_fired flag. Runs in interrupt context.
  static void gpio_intr(RadioSX1276 *arg);

  Sx1276Chip chip_;  ///< Register access and the settings both SX1276 drivers share.
  InternalGPIOPin *dio0_pin_;
  InternalGPIOPin *dio4_pin_;
  uint16_t response_preamble_{
      0};  ///< Response preamble in bytes: the `response_preamble_ms` tuning, set in the constructor.
  uint32_t sync_hold_since_us_{0};  ///< First-sighting timestamp for reception_in_progress()'s un-stick bound.
  /// reception_in_progress()'s preamble hold, with its renewals.
  PreambleHold preamble_hold_state_{
      {SX1276_IDLE_PREAMBLE_HOLD_MS, SX1276_IDLE_RENEW_REDETECT_MS, IDLE_PREAMBLE_HOLD_CHAIN_MS}};
};

}  // namespace home_io_control
}  // namespace esphome
