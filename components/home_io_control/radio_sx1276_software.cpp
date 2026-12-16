/// @file radio_sx1276_software.cpp
/// @brief SX1276 driver that frames IO-Homecontrol in software.
/// @ingroup hioc_radio

// This file is mostly chip-register programming and packed bit masks. Naming every literal that
// mirrors the datasheet hurts readability more than it helps, so the magic-number checks are
// suppressed at file scope here.
// NOLINTBEGIN(cppcoreguidelines-avoid-magic-numbers,readability-magic-numbers)

#include "radio_sx1276_software.h"
#include "esphome/core/log.h"

#include <algorithm>
#include <cinttypes>

namespace esphome {
namespace home_io_control {

static const char *const TAG = "home_io_control.sx1276_software";

// === Radio mode control ===

void RadioSX1276Software::set_mode_(uint8_t mode) {
  if (!this->chip_.set_mode(mode)) {
    ESP_LOGE(TAG, "Radio mode change timeout");
    this->fail_(SX1276_FAIL_MODE);
  }
}

void RadioSX1276Software::set_mode_rx() { this->set_mode_(MODE_RX); }
void RadioSX1276Software::set_mode_standby() { this->set_mode_(MODE_STDBY); }

void RadioSX1276Software::run_image_cal_() {
  this->set_mode_(MODE_STDBY);
  if (!this->chip_.calibrate_image()) {
    ESP_LOGE(TAG, "Image calibration timeout");
    this->fail_(SX1276_FAIL_IMAGE_CAL);
  }
}

void IRAM_ATTR RadioSX1276Software::gpio_intr(RadioSX1276Software *arg) { arg->mark_dio_fired_from_isr(); }

// === Initialization ===

bool RadioSX1276Software::init() {
  this->rst_pin_->setup();
  this->dio0_pin_->setup();
  this->dio0_pin_->attach_interrupt(&RadioSX1276Software::gpio_intr, this, gpio::INTERRUPT_RISING_EDGE);
  if (this->dio4_pin_ != nullptr)
    this->dio4_pin_->setup();

  this->reset_hardware_();

  // Version check — SX1276 should return 0x12
  if (this->chip_.read_register(REG_VERSION) != 0x12) {
    ESP_LOGE(TAG, "SX1276 not found");
    this->fail_(SX1276_FAIL_NOT_FOUND);
    return false;
  }

  this->configure_radio_();
  if (this->failed_)
    return false;

  ESP_LOGI(TAG, "SX1276 initialized (software framing)");
  return true;
}

void RadioSX1276Software::configure_radio_() {
  // The same chip as RadioSX1276 with IoHomeOn off: the packet engine only moves fixed-length raw
  // bytes, and the shared software codec does the rest. What differs from the other driver is
  // spelled out below; the receiver, modem and output settings are Sx1276Chip's.
  this->chip_.write_register(REG_OP_MODE, 0x00);  // FSK + Sleep
  delay(10);

  // Frequency: channel 2 (868.95 MHz), through change_frequency() so the driver's own record of the
  // channel matches the chip, also when this runs again after a chip reset.
  this->change_frequency(FREQ_CH2);

  this->set_mode_(MODE_STDBY);
  this->run_image_cal_();
  if (this->failed_)
    return;
  this->set_mode_(MODE_STDBY);

  this->chip_.write_register(REG_OSC, 0x07);  // Clock out off
  // Fixed length, no DC-free coding, no CRC or address filtering, packet mode: IoHomeOn and PowerFrame off.
  this->chip_.write_register(REG_PACKET_CONFIG1, 0x00);
  this->chip_.write_register(REG_PACKET_CONFIG2, 0x40);
  // 0x72 = AutoRestartRx without PLL wait (01) | preamble polarity 0x55 | sync on | SyncSize 2 = 3 bytes. With the
  // 0x55 polarity the preamble alternates straight into the sync word, as it does on air.
  this->chip_.write_register(REG_SYNC_CONFIG, 0x72);
  // DIO0: PayloadReady while receiving, PacketSent while sending. DIO4: PreambleDetect. DIO2 is also mapped to
  // SyncAddress, but this component's pin set does not include it (see RadioSX1276::configure_radio_()).
  this->chip_.write_register(REG_DIO_MAPPING1, 0x3D);
  this->chip_.write_register(REG_DIO_MAPPING2, 0xF1);
  this->chip_.configure_hop_and_ramp();
  this->chip_.write_register(REG_FIFO_THRESH, 0x80);  // TX start FIFO not empty
  this->chip_.write_register(REG_PAYLOAD_LENGTH, SOFT_PHY_RX_PROBE_PACKET_LEN);
  this->chip_.configure_receiver_and_output();

  // Sync word 0x57 0xFD 0x99: the UART-coded form of the SX1276's own `55 FF 33` that the SX1262 and LR1121
  // program too (see RadioSX1262::configure_radio_()).
  this->chip_.write_register(REG_SYNC_VALUE1, 0x57);
  this->chip_.write_register(REG_SYNC_VALUE1 + 1, 0xFD);
  this->chip_.write_register(REG_SYNC_VALUE1 + 2, 0x99);

  this->tx_params_programmed_ = false;
  this->clear_irq_status(0xFFFFFFFF);  // no byte of an earlier configuration is in front of the first reception
  this->set_mode_rx();
}

// === Frequency ===

void RadioSX1276Software::change_frequency(uint32_t freq_hz) {
  this->set_frequency_register(freq_hz);
  this->release_preamble_hold_();  // a preamble held on the old channel says nothing about this one
  // Nor does a frame cut short there: its bytes would stand in front of the next one's.
  this->clear_irq_status(0xFFFFFFFF);
  this->clear_dio_fired();
}

void RadioSX1276Software::set_frequency_register(uint32_t freq_hz) {
  this->chip_.retune(freq_hz);
  this->current_freq_ = freq_hz;
}

// === Packet parameters and FIFO ===

void RadioSX1276Software::set_tx_packet_params(uint16_t preamble_len, uint8_t payload_len) {
  this->chip_.write_register(REG_PREAMBLE_MSB, preamble_len >> 8);
  this->chip_.write_register(REG_PREAMBLE_LSB, preamble_len & 0xFF);
  this->chip_.write_register(REG_PAYLOAD_LENGTH, payload_len);
  this->tx_params_programmed_ = true;
}

void RadioSX1276Software::set_rx_packet_params() {
  if (!this->tx_params_programmed_)
    return;
  this->chip_.write_register(REG_PAYLOAD_LENGTH, SOFT_PHY_RX_PROBE_PACKET_LEN);
  this->tx_params_programmed_ = false;
}

void RadioSX1276Software::clear_irq_status(uint32_t irq_mask) {
  if (irq_mask != 0xFFFFFFFF)
    return;
  this->chip_.empty_fifo();
  this->rx_kept_len_ = 0;
  this->idle_sync_held_ = false;
}

void RadioSX1276Software::get_rx_buffer_status(uint8_t &reported_len, uint8_t &rx_offset) {
  reported_len = SOFT_PHY_RX_PROBE_PACKET_LEN;
  rx_offset = 0;
}

void RadioSX1276Software::read_rx_buffer(uint8_t offset, uint8_t *data, uint8_t len) {
  // The FIFO gives each byte out once, in order, so what a reception has already given up is kept and a
  // later read takes only the bytes after it. The chip holds no more than the fixed raw length.
  auto const end =
      static_cast<uint8_t>(std::min<uint16_t>(static_cast<uint16_t>(offset) + len, sizeof(this->rx_kept_)));
  if (end > this->rx_kept_len_) {
    this->chip_.read_fifo(this->rx_kept_ + this->rx_kept_len_, end - this->rx_kept_len_);
    this->rx_kept_len_ = end;
  }
  for (uint8_t i = 0; i < len; i++) {
    uint16_t const index = static_cast<uint16_t>(offset) + i;
    data[i] = index < this->rx_kept_len_ ? this->rx_kept_[index] : 0;
  }
}

// === Packet RX ===

bool RadioSX1276Software::wait_for_packet(RadioRxPacket &packet, uint32_t timeout_ms) {
  if (SoftPhyDriverBase::wait_for_packet(packet, timeout_ms))
    return true;
  // Bytes are kept only while a reception is open. One still open here has had more than the air time of the
  // fixed length (SOFT_PHY_POST_SYNC_GRACE_MS) without a PayloadReady. A DIO0 edge nobody has taken says the
  // payload did arrive and only this wait came back too late for it (a preempted task): it stays for the next one.
  if (this->rx_kept_len_ != 0 && !this->is_dio_fired())
    this->reset_rx_state_();
  return false;
}

bool RadioSX1276Software::poll_for_frame_in_progress() {
  if (!this->is_sync_detected()) {
    if (this->idle_sync_held_) {
      // The chip dropped the reception itself. Its bytes and its level are not the next frame's, and a
      // preamble hold can keep the hop, which would drop them, away until that frame is here.
      this->clear_irq_status(0xFFFFFFFF);
      this->chip_.clear_rssi_latch();
    }
    return false;
  }
  if (this->is_dio_fired())
    return true;  // the payload is ready: the next check_for_packet() fetches it
  if (this->idle_sync_held_) {
    this->reset_rx_state_();
    return false;
  }
  this->idle_sync_held_ = true;
  this->release_preamble_hold_();  // the frame the preamble announced has arrived
  this->note_reception_in_progress_();
  this->chip_.latch_rssi();
  return true;
}

// === Packet TX ===

void RadioSX1276Software::start_tx() {
  uint8_t const op_mode = this->chip_.read_register(REG_OP_MODE);
  this->chip_.write_register(REG_OP_MODE, (op_mode & 0xF8) | MODE_TX);
}

bool RadioSX1276Software::report_tx_timeout_state(uint32_t irq_status) {
  (void) irq_status;  // the shared flow has logged the status word already
  uint8_t const op_mode = this->chip_.read_register(REG_OP_MODE);
  ESP_LOGE(TAG, "TX never completed (RegOpMode 0x%02X)", op_mode);
  return sx1276_chip_was_reset(op_mode);
}

// === Capture ===

void RadioSX1276Software::fill_capture_info(bool blocking_wait, uint32_t irq_status, uint8_t rx_offset,
                                            uint8_t reported_len, const uint8_t *raw, uint8_t raw_len,
                                            const uint8_t *frame, uint8_t frame_len) {
  // The level latched when the sync word was seen is the frame's own; read now it would be the noise floor.
  std::optional<uint8_t> const rssi = this->chip_.latched_rssi();
  this->populate_capture_base_(blocking_wait, this->current_freq_, rssi.has_value() ? this->raw_rssi_to_dbm_(*rssi) : 0,
                               raw, raw_len, frame, frame_len, rssi.has_value());
  this->chip_.clear_rssi_latch();  // consumed: the next frame gets its own level
  this->last_capture_.rx_done = (irq_status & SX1276_SW_IRQ_RX_DONE) != 0;
  // The chip checks no CRC in this mode: a damaged frame reaches the software decoder, which rejects it.
  this->last_capture_.crc_error = false;
  this->last_capture_.irq_flags1 = static_cast<uint8_t>(irq_status & 0xFF);
  this->last_capture_.irq_flags2 = static_cast<uint8_t>((irq_status >> 8) & 0xFF);
  this->last_capture_.rx_offset = rx_offset;
  this->last_capture_.reported_len = reported_len;
}

void RadioSX1276Software::dump_debug() {
  ESP_LOGCONFIG(TAG, "  SX1276 (software framing) Diagnostic:");
  ESP_LOGCONFIG(TAG, "    PA output: %s", this->chip_.uses_pa_boost() ? "PA_BOOST" : "RFO");
  ESP_LOGCONFIG(TAG, "    Opmode=0x%02X irq1=0x%02X irq2=0x%02X freq=%" PRIu32, this->chip_.read_register(REG_OP_MODE),
                this->chip_.read_register(REG_IRQ_FLAGS1), this->chip_.read_register(REG_IRQ_FLAGS2),
                this->current_freq_);
}

}  // namespace home_io_control
}  // namespace esphome

// NOLINTEND(cppcoreguidelines-avoid-magic-numbers,readability-magic-numbers)
