#pragma once

/// @file radio_sx1276_software.h
/// @brief SX1276 driver that frames IO-Homecontrol in software, on the shared software-PHY base.
/// @ingroup hioc_radio
///
/// The SX1276's IoHomeOn mode (RadioSX1276) decodes characters, length and CRC in the chip and
/// loses every frame that pauses between two characters (ADR 0170). This driver leaves that mode
/// off: the chip receives and sends a fixed-length raw bit stream, and the shared software codec
/// (`radio_soft_phy.h`) encodes and decodes it, as for the SX1262 and LR1121. The register map,
/// calibration, frequency, bandwidth, power and signal level are the chip's own and live in
/// Sx1276Chip; this class holds how the chip is made to frame.

#include "radio_soft_phy_driver_base.h"
#include "radio_sx1276_chip.h"

#include <cstdint>

namespace esphome {
namespace home_io_control {

// The base reads one status word from the chip. For the SX1276 it is RegIrqFlags1 in the low byte and
// RegIrqFlags2 in the high byte, which Sx1276Chip::read_irq_flags() returns.
/// Status word bit: the sync word was seen (RegIrqFlags1 SyncAddressMatch).
static constexpr uint32_t SX1276_SW_IRQ_SYNC = IRQ1_SYNC_ADDRESS_MATCH;
/// Status word bit: a preamble is detected (RegIrqFlags1 PreambleDetect).
static constexpr uint32_t SX1276_SW_IRQ_PREAMBLE = IRQ1_PREAMBLE_DETECT;
/// Status word bit: the fixed-length payload is in the FIFO (RegIrqFlags2 PayloadReady).
static constexpr uint32_t SX1276_SW_IRQ_RX_DONE = static_cast<uint32_t>(IRQ2_PAYLOAD_READY) << 8;
/// Status word bit: the transmission is over (RegIrqFlags2 PacketSent).
static constexpr uint32_t SX1276_SW_IRQ_TX_DONE = static_cast<uint32_t>(IRQ2_PACKET_SENT) << 8;
/// Bits that end a wait: a frame has started or is complete. A detected preamble does not, and the
/// PacketSent flag belongs to a transmission, so neither is in it.
static constexpr uint32_t SX1276_SW_IRQ_ACTIVITY_MASK = SX1276_SW_IRQ_SYNC | SX1276_SW_IRQ_RX_DONE;

/// @brief The SX1276 with the IoHomeOn mode off: framing, CRC and the line code are done in software.
/// @ingroup hioc_radio
///
/// Receiving, the chip is a fixed-length packet receiver of `SOFT_PHY_RX_PROBE_PACKET_LEN` raw bytes.
/// Its FIFO gives each byte out once, but the shared flow reads a reception more than once (the
/// start of the frame for its length, then the frame, then, if that fails, the whole raw window), so
/// the driver keeps the bytes it has read of the current reception and serves later reads from them.
/// Bytes of one reception are never mixed with the next: every end of a reception empties the FIFO
/// and drops the kept bytes together, a channel change and an abandoned reception included.
///
/// Reading the chip while a frame arrives damages weak frames, so after the sync word is seen (and the
/// level taken) the driver reads the FIFO twice at most while the frame can be on air: once when the
/// shortest frame can be complete, for the length, and once when the frame has had its time on air (see
/// @ref reception_needs_quiet). Waiting in between uses no SPI. A frame that outlasts the second read is
/// finished after the fixed raw length. An idle reception, which has no sync interrupt to start a length-driven
/// receive from, is read once, when the chip reports the fixed-length payload.
class RadioSX1276Software : public SoftPhyDriverBase {
 public:
  /// Same pins and limits as RadioSX1276: the two drivers differ in framing only.
  RadioSX1276Software(SpiAccess *spi, InternalGPIOPin *rst_pin, InternalGPIOPin *dio0_pin, InternalGPIOPin *dio4_pin,
                      uint8_t tx_power, uint8_t pa_pin)
      : SoftPhyDriverBase(rst_pin, nullptr, 0, 0),
        chip_(spi, tx_power, pa_pin),
        dio0_pin_(dio0_pin),
        dio4_pin_(dio4_pin) {}

  /// @copydoc RadioDriver::init
  bool init() override;
  /// @brief Apply SX1276 runtime tuning: RX bandwidth and response preamble. The same options as
  /// RadioSX1276 reads; the post-TX settle is not one of them.
  void apply_tuning(const TuningConfig &tuning) override {
    this->chip_.set_rx_bandwidth(tuning.sx1276_rx_bandwidth);
    this->set_response_preamble_(this->preamble_bytes_for_ms(tuning.response_preamble_ms));
  }
  /// @brief Per-channel dwell for a rotating listen: the `sx1276_discovery_hop_slice_ms` tuning, the
  /// same field the driver in the chip's own mode reads (the chip's FastHop makes a short slice enough).
  [[nodiscard]] uint16_t hop_dwell_ms(const TuningConfig &tuning) const override {
    return tuning.sx1276_discovery_hop_slice_ms;
  }
  /// @copydoc RadioDriver::cca_settle_us
  [[nodiscard]] uint32_t cca_settle_us() const override { return SX1276_CCA_SETTLE_US; }
  /// @copydoc RadioDriver::channel_check_ms
  [[nodiscard]] uint32_t channel_check_ms() const override { return SX1276_CHANNEL_CHECK_MS; }
  /// @copydoc RadioDriver::tx_setup_ms
  ///
  /// \todo The value was measured with the driver in the chip's own mode; measure it for this one.
  [[nodiscard]] uint32_t tx_setup_ms() const override { return SX1276_TX_SETUP_MS; }
  /// @brief TX→RX turnaround capability: reported slow until measured.
  ///
  /// The exchange then catches a device's immediate reply, such as the pairing key-confirm, through the
  /// dedicated wait with a key-init re-trigger, which every driver supports.
  /// \todo Measure the turnaround on the bench; the chip itself switches from Tx to Rx quickly.
  [[nodiscard]] bool has_fast_tx_rx_turnaround() const override { return false; }
  /// @copydoc RadioDriver::wait_for_packet
  ///
  /// A reception that began and never reached PayloadReady is dropped here: the sync flag cannot be cleared
  /// alone, so the next wait would take it, and the bytes kept of that reception, for a new frame. One whose
  /// PayloadReady arrived as the wait ran out is left for the next wait or check_for_packet().
  bool wait_for_packet(RadioRxPacket &packet, uint32_t timeout_ms) override;
  /// @brief Retune with the chip's fast hop (no standby), as RadioSX1276 does.
  ///
  /// Whatever had arrived on the old channel is dropped: the FIFO, the bytes kept of it and the DIO0 latch.
  void change_frequency(uint32_t freq_hz) override;
  /// @copydoc RadioDriver::set_mode_rx
  void set_mode_rx() override;
  /// @copydoc RadioDriver::set_mode_standby
  void set_mode_standby() override;
  /// @brief Name for logs and diagnostics: `sx1276_software`, so a log line says which framing produced it.
  [[nodiscard]] const char *chip_name() const override { return "sx1276_software"; }
  /// @brief Dump SX1276 debug info to the log.
  void dump_debug() override;

 protected:
  // --- Chip bring-up ---
  /// Set the operating mode and wait for it; a timeout latches the driver's failure.
  void set_mode_(uint8_t mode);
  /// Run the image calibration (required after reset); a timeout latches the driver's failure.
  void run_image_cal_();
  /// Program the chip for fixed-length raw reception and sending: the registers the framing decides, around the
  /// ones Sx1276Chip programs. Ends in Rx.
  void configure_radio_();
  /// @brief Program a chip that reset on its own back to the state init() left it in, ending in Rx.
  void restore_configuration_after_reset() override { this->configure_radio_(); }
  /// @brief Log RegOpMode after a transmission that never reported PacketSent, and say whether the chip reset.
  /// @return true when RegOpMode shows the reset value: everything configure_radio_() wrote is gone.
  bool report_tx_timeout_state(uint32_t irq_status) override;

  // --- SoftPhyDriverBase primitives ---
  /// @copydoc SoftPhyDriverBase::read_irq_status_raw
  uint32_t read_irq_status_raw() override { return this->chip_.read_irq_flags(); }
  /// @copydoc SoftPhyDriverBase::clear_irq_status
  ///
  /// Only a full clear does anything: it empties the FIFO (and with it PayloadReady and FifoOverrun) and drops
  /// the bytes kept of the reception. The sync and preamble flags are read-only in packet mode and clear by
  /// themselves when the receiver leaves Rx, and a write to the chip while a frame arrives is what this driver
  /// avoids, so a partial clear is a no-op.
  void clear_irq_status(uint32_t irq_mask) override;
  /// @copydoc SoftPhyDriverBase::sync_word_valid_bit
  [[nodiscard]] uint32_t sync_word_valid_bit() const override { return SX1276_SW_IRQ_SYNC; }
  /// @copydoc SoftPhyDriverBase::rx_done_bit
  [[nodiscard]] uint32_t rx_done_bit() const override { return SX1276_SW_IRQ_RX_DONE; }
  /// @copydoc SoftPhyDriverBase::tx_done_bit
  [[nodiscard]] uint32_t tx_done_bit() const override { return SX1276_SW_IRQ_TX_DONE; }
  /// @copydoc SoftPhyDriverBase::preamble_detected_bit
  [[nodiscard]] uint32_t preamble_detected_bit() const override { return SX1276_SW_IRQ_PREAMBLE; }
  /// @copydoc SoftPhyDriverBase::activity_irq_mask
  [[nodiscard]] uint32_t activity_irq_mask() const override { return SX1276_SW_IRQ_ACTIVITY_MASK; }
  /// @copydoc SoftPhyDriverBase::early_rx_read_offset
  ///
  /// The FIFO fills from the first received byte, so a length-driven receive reads from offset 0.
  [[nodiscard]] int16_t early_rx_read_offset() const override { return 0; }
  /// @copydoc SoftPhyDriverBase::reception_needs_quiet
  ///
  /// Yes: register reads during a reception damaged frames of a weak device (ADR 0170).
  [[nodiscard]] bool reception_needs_quiet() const override { return true; }
  /// @copydoc SoftPhyDriverBase::restarts_receiver_after_empty_listen
  ///
  /// No: the chip's receiver keeps running, as in the chip's own mode. Standby and back costs the PLL lock and
  /// the receiver start-up in every 5 ms slice of a scan, in which a weak device's frame is then missed.
  [[nodiscard]] bool restarts_receiver_after_empty_listen() const override { return false; }
  /// @copydoc SoftPhyDriverBase::poll_for_frame_in_progress
  ///
  /// The chip has no sync interrupt in this component's pin set, so the idle hop reads the sync flag once per
  /// check and, on a sighting, holds the channel for the frame, which is then read when its payload is ready.
  /// The flag is read-only and stays set until the FIFO is emptied, so a flag still there when the hold has run
  /// out, with no payload to fetch, belongs to a reception the chip gave up: the receiver is restarted and the
  /// hop goes on.
  [[nodiscard]] bool poll_for_frame_in_progress() override;
  /// @copydoc SoftPhyDriverBase::sample_level_at_sync
  ///
  /// RegRssiValue is live and follows the channel, so the frame's level is taken now.
  void sample_level_at_sync() override { this->chip_.latch_rssi(); }
  /// @copydoc SoftPhyDriverBase::set_frequency_register
  void set_frequency_register(uint32_t freq_hz) override;
  /// @copydoc SoftPhyDriverBase::set_rx_packet_params
  ///
  /// Back to the fixed raw receive length after a transmission set the length of its own frame.
  void set_rx_packet_params() override;
  /// @copydoc SoftPhyDriverBase::set_tx_packet_params
  ///
  /// The packet engine sends exactly RegPayloadLength bytes from the FIFO: the encoded frame.
  void set_tx_packet_params(uint16_t preamble_len, uint8_t payload_len) override;
  /// @copydoc SoftPhyDriverBase::read_rssi_raw_byte
  uint8_t read_rssi_raw_byte() override { return this->chip_.read_rssi_raw(); }
  /// @copydoc SoftPhyDriverBase::write_tx_buffer
  void write_tx_buffer(const uint8_t *data, uint8_t len) override { this->chip_.write_fifo(data, len); }
  /// @copydoc SoftPhyDriverBase::get_rx_buffer_status
  ///
  /// The receiver is fixed-length, so a reception is always `SOFT_PHY_RX_PROBE_PACKET_LEN` raw bytes from offset 0.
  void get_rx_buffer_status(uint8_t &reported_len, uint8_t &rx_offset) override;
  /// @copydoc SoftPhyDriverBase::read_rx_buffer
  ///
  /// Bytes not yet read of the current reception come from the FIFO in one burst; bytes read before come from
  /// the copy kept here. Bytes past the fixed raw length are never on the chip and read as zero.
  void read_rx_buffer(uint8_t offset, uint8_t *data, uint8_t len) override;
  /// @copydoc SoftPhyDriverBase::start_tx
  void start_tx() override;
  /// @copydoc SoftPhyDriverBase::fill_capture_info
  void fill_capture_info(bool blocking_wait, uint32_t irq_status, uint8_t rx_offset, uint8_t reported_len,
                         const uint8_t *raw, uint8_t raw_len, const uint8_t *frame, uint8_t frame_len) override;

  /// DIO0 ISR: PayloadReady while receiving, PacketSent while sending. Runs in interrupt context.
  static void gpio_intr(RadioSX1276Software *arg);

  Sx1276Chip chip_;  ///< Register access and the settings both SX1276 drivers share.
  InternalGPIOPin *dio0_pin_;
  InternalGPIOPin *dio4_pin_;
  /// Bytes already read from the FIFO for the current reception, from offset 0.
  uint8_t rx_kept_[SOFT_PHY_RX_PROBE_PACKET_LEN]{};
  uint8_t rx_kept_len_{0};  ///< How many of @ref rx_kept_ are valid.
  /// The idle hop has held the channel once for the sync flag that is set now.
  bool idle_sync_held_{false};
  /// A transmission wrote the payload length of its own frame, so the receive length is to be written again.
  bool tx_params_programmed_{false};
};

}  // namespace home_io_control
}  // namespace esphome
