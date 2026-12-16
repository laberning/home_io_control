/// @file radio_sx1276.cpp
/// @brief SX1276 radio driver implementation for IO-Homecontrol.
/// @ingroup hioc_radio

// This file is mostly chip-register programming and packed bit masks. Naming every literal that
// mirrors the datasheet hurts readability more than it helps, so the magic-number checks are
// suppressed at file scope here.
// NOLINTBEGIN(cppcoreguidelines-avoid-magic-numbers,readability-magic-numbers)

#include "radio_sx1276.h"
#include "log_frame.h"
#include "esphome/core/log.h"
#include "esphome/core/application.h"

#include <cinttypes>

namespace esphome {
namespace home_io_control {

static const char *const TAG = "home_io_control.sx1276";

// === Radio mode control ===

void RadioSX1276::set_mode_(uint8_t mode) {
  if (!this->chip_.set_mode(mode)) {
    ESP_LOGE(TAG, "Radio mode change timeout");
    this->fail_(SX1276_FAIL_MODE);
  }
}

void RadioSX1276::set_mode_rx() { this->set_mode_(MODE_RX); }
void RadioSX1276::set_mode_standby() { this->set_mode_(MODE_STDBY); }

void RadioSX1276::run_image_cal_() {
  this->set_mode_(MODE_STDBY);
  if (!this->chip_.calibrate_image()) {
    ESP_LOGE(TAG, "Image calibration timeout");
    this->fail_(SX1276_FAIL_IMAGE_CAL);
  }
}

void IRAM_ATTR RadioSX1276::gpio_intr(RadioSX1276 *arg) { arg->mark_dio_fired_from_isr(); }

void RadioSX1276::fill_capture_info_(bool blocking_wait, uint8_t irq1, uint8_t irq2, std::optional<uint8_t> rssi,
                                     const uint8_t *raw, uint8_t raw_len, const uint8_t *frame, uint8_t frame_len) {
  this->populate_capture_base_(blocking_wait, this->current_freq_, rssi.has_value() ? -(int16_t) *rssi / 2 : 0, raw,
                               raw_len, frame, frame_len, rssi.has_value());
  this->last_capture_.rx_done = (irq2 & 0x04) != 0;
  this->last_capture_.irq_flags1 = irq1;
  this->last_capture_.irq_flags2 = irq2;
  // IRQ_FLAGS2 bit 1 = PayloadCrcError. In IoHomeOn mode the chip filters
  // bad-CRC frames in hardware before raising RxDone, so this bit is never
  // set when a packet is delivered. Always false on SX1276.
  this->last_capture_.crc_error = false;
  this->last_capture_.reported_len = raw_len;
}

void RadioSX1276::change_frequency(uint32_t freq_hz) {
  this->chip_.retune(freq_hz);
  this->current_freq_ = freq_hz;
  this->preamble_hold_state_.release();  // a preamble held on the old channel says nothing about this one
}

std::optional<int16_t> RadioSX1276::read_rssi() { return -(int16_t) this->chip_.read_rssi_raw() / 2; }

bool RadioSX1276::is_sync_detected() {
  return (this->chip_.read_register(REG_IRQ_FLAGS1) & 0x01) != 0;  // Bit 0 = SyncAddressMatch
}

bool RadioSX1276::is_preamble_detected() {
  return (this->chip_.read_register(REG_IRQ_FLAGS1) & 0x02) != 0;  // Bit 1 = PreambleDetect
}

bool RadioSX1276::preamble_hold_() {
  return this->preamble_hold_state_.hold_renewing(
      millis(), [this] { return this->is_preamble_detected(); },
      [this] { this->change_frequency(this->current_freq_); });
}

bool RadioSX1276::reception_in_progress() {
  if (!this->is_sync_detected()) {
    this->sync_hold_since_us_ = 0;
    this->chip_.clear_rssi_latch();  // the flag is gone, so is the reception a latched level belonged to
    return this->preamble_hold_();
  }
  this->preamble_hold_state_.release();  // the frame the preamble announced has arrived
  uint32_t const now = micros();
  if (this->sync_hold_since_us_ == 0) {
    this->sync_hold_since_us_ = now;  // first sighting of this reception
    this->chip_.latch_rssi();
    return true;
  }
  if (now - this->sync_hold_since_us_ < RX_HOP_HOLDOFF_US)
    return true;
  // The bit has outlived any real frame. SyncAddressMatch is read-only in packet mode and clears
  // only on leaving Rx or emptying the FIFO, and a hop does neither (change_frequency() writes FRF
  // only) — so without this the stale bit would block hopping for good. Cycle out of Rx once,
  // which is the clear the datasheet guarantees, then let the hop proceed. Costs the same
  // standby->RX transition the other two radios pay on *every* hop, and only on this path.
  this->set_mode_standby();
  this->set_mode_rx();
  this->sync_hold_since_us_ = 0;
  return false;
}

// === Initialization ===

bool RadioSX1276::init() {
  this->rst_pin_->setup();
  this->dio0_pin_->setup();
  // Attach DIO0 interrupt
  this->dio0_pin_->attach_interrupt(&RadioSX1276::gpio_intr, this, gpio::INTERRUPT_RISING_EDGE);
  if (this->dio4_pin_ != nullptr)
    this->dio4_pin_->setup();

  // Hardware reset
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

  ESP_LOGI(TAG, "SX1276 initialized");
  return true;
}

void RadioSX1276::configure_radio_() {
  // This routine programs the SX1276 into FSK mode with the IoHomeOn feature enabled.
  // IoHomeOn is critical: it enables hardware CRC (CCITT) and enforces the exact
  // frame structure expected by the IO‑Homecontrol protocol. Without it, the radio
  // would not recognize frames or compute correct CRCs. Every register value below
  // has been validated against working Somfy/VELUX captures and Semtech's recommended
  // configuration for IoHomeOn. Do not change unless you have on‑air captures to
  // prove compatibility.
  this->chip_.write_register(REG_OP_MODE, 0x00);  // FSK + Sleep
  delay(10);

  // Frequency: channel 2 (868.95 MHz). Through change_frequency() so the driver's own record of
  // the channel matches the chip, also when this runs again after a chip reset.
  this->change_frequency(FREQ_CH2);

  this->set_mode_(MODE_STDBY);
  this->run_image_cal_();
  if (this->failed_)
    return;
  this->set_mode_(MODE_STDBY);

  this->chip_.write_register(REG_OSC, 0x07);  // Clock out off
  this->chip_.write_register(REG_PACKET_CONFIG1,
                             0x90);  // Variable len, CRC on, CCITT
                                     // IoHomeOn is the crucial difference from a generic FSK setup: Semtech's SX1276
                                     // can speak the protocol natively enough to handle CRC and frame boundaries for
                                     // us. This path serves as the baseline against which SX1262 captures are compared.
  this->chip_.write_register(REG_PACKET_CONFIG2, 0x70);  // Packet mode, IoHomeOn, PowerFrame
  this->chip_.write_register(REG_SYNC_CONFIG, 0x50);     // Auto restart PLL off, AA, sync on
  // DIO0: PayloadReady/PacketSent. DIO2 is also mapped to SyncAddress here, but the component
  // only exposes dio0_pin_/dio4_pin_ in its pin config — the component never wires or reads DIO2,
  // so this mapping is inert. This chip's idle-hop gating (reception_in_progress()) reads
  // SyncAddressMatch via SPI polling instead (see RadioSX1276::reception_in_progress()).
  this->chip_.write_register(REG_DIO_MAPPING1, 0x3D);
  this->chip_.write_register(REG_DIO_MAPPING2, 0xF1);  // DIO4: PreambleDetect
  this->chip_.configure_hop_and_ramp();
  this->chip_.write_register(REG_FIFO_THRESH, 0x80);     // TX start FIFO not empty
  this->chip_.write_register(REG_PAYLOAD_LENGTH, 0xFF);  // Max payload
  this->chip_.configure_receiver_and_output();

  // Sync word: 0x55, 0xFF, 0x33 in registers → on‑air `55 FF 33`. This is the real-Deal confirmed-working sync for
  // IO‑Homecontrol with the SX1276. SyncSize=2 (REG_SYNC_CONFIG bits 2:0 = 0x2) matches the first 2 bytes {0x55, 0xFF}.
  // The 3rd byte 0x33 is transmitted on‑air but not compared by the chip in SyncSize=2 mode.
  uint8_t const sc = this->chip_.read_register(REG_SYNC_CONFIG);
  this->chip_.write_register(REG_SYNC_CONFIG,
                             (sc & 0xF8) | 0x02);  // SyncSize=2: 2 matched bytes `55 FF`; 3rd `33` unused
  this->chip_.write_register(REG_SYNC_VALUE1, 0x55);
  this->chip_.write_register(REG_SYNC_VALUE1 + 1, 0xFF);
  this->chip_.write_register(REG_SYNC_VALUE1 + 2, 0x33);

  this->set_mode_rx();
}

// === Packet TX/RX ===

TxResult RadioSX1276::send_packet(const uint8_t *data, uint8_t len, const RadioTxConfig &tx_config) {
  if (len == 0 || len > RADIO_PACKET_BUFFER_SIZE)
    return TxResult::failed();
  // Measured in RX, before standby: the check needs the receiver running on the TX channel.
  if (auto busy = this->channel_busy_level_(tx_config))
    return TxResult::channel_busy(*busy);
#ifdef IOHOME_FRAME_LOG
  log_frame("TX", data, len, this->band().air_hz_of(tx_config.freq_hz), tx_config.preamble_len);
#endif
  this->set_mode_standby();
  // The receiver and the transmitter share one FIFO, and neither Rx to standby nor standby to Tx
  // clears it (datasheet Table 28). A reception cut short by this switch, such as a frame that
  // started during the clear-channel readings, would leave its bytes in front of ours, and the
  // packet engine would take our frame's length from the wrong byte. Setting FifoOverrun empties
  // the FIFO.
  this->chip_.write_register(REG_IRQ_FLAGS2, IRQ2_FIFO_OVERRUN);
  this->chip_.write_register(REG_PREAMBLE_MSB, tx_config.preamble_len >> 8);
  this->chip_.write_register(REG_PREAMBLE_LSB, tx_config.preamble_len & 0xFF);
  this->change_frequency(tx_config.freq_hz);

  // Write data to FIFO
  this->chip_.write_fifo(data, len);

  this->clear_dio_fired();
  uint8_t const opmode = this->chip_.read_register(REG_OP_MODE);
  this->chip_.write_register(REG_OP_MODE, (opmode & 0xF8) | MODE_TX);

  // Bounded by the frame's own air time plus a guard, so a chip that stopped transmitting costs a
  // fraction of a second instead of blocking the loop.
  uint32_t const timeout_ms = tx_done_timeout_ms(this->tx_air_time_us(len, tx_config));
  uint32_t const start = millis();
  while (!this->is_dio_fired()) {
    if (millis() - start > timeout_ms) {
      // Read before leaving Tx: RegIrqFlags1 says whether the chip was ready to send (ModeReady,
      // TxReady, PllLock), RegIrqFlags2 how far it got (FifoEmpty, FifoLevel, PacketSent).
      uint8_t const op_mode = this->chip_.read_register(REG_OP_MODE);
      ESP_LOGE(TAG,
               "TX timeout after %" PRIu32
               " ms — DIO0 never fired (RegOpMode 0x%02X, RegIrqFlags1 0x%02X, RegIrqFlags2 0x%02X)",
               timeout_ms, op_mode, this->chip_.read_register(REG_IRQ_FLAGS1),
               this->chip_.read_register(REG_IRQ_FLAGS2));
      if (sx1276_chip_was_reset(op_mode)) {
        // Everything configure_radio_() programmed is gone (FSK packet engine, IoHomeOn, frequency,
        // sync word, DIO mapping), so re-entering RX alone would leave it deaf until the next boot.
        ESP_LOGW(TAG, "SX1276 reset during the transmission and lost its configuration (supply dip?): "
                      "configuring it again");
        this->configure_radio_();
        if (this->failed_)
          return TxResult::failed();
      }
      this->return_to_rx_after_tx_();
      return TxResult::failed();
    }
    App.feed_wdt();
    delayMicroseconds(100);
  }

  this->return_to_rx_after_tx_();
  return TxResult::ok();
}

void RadioSX1276::return_to_rx_after_tx_() {
  // Straight from Tx to Rx, as fast as possible for an immediate reply. Leaving Tx clears the FIFO
  // (datasheet Table 28), so after a timeout the frame that never finished is gone too.
  this->chip_.write_register(REG_PREAMBLE_MSB, 0x00);  // RX preamble: 8 bytes
  this->chip_.write_register(REG_PREAMBLE_LSB, 0x08);
  this->set_mode_rx();
}

bool RadioSX1276::poll_until_payload_ready_(uint32_t timeout_ms, bool &saw_dio0, uint8_t &irq1, uint8_t &irq2) {
  uint32_t const start = millis();
  while (true) {
    if (this->is_dio_fired()) {
      saw_dio0 = true;
      break;
    }
    irq1 = this->chip_.read_register(REG_IRQ_FLAGS1);
    if ((irq1 & 0x01) != 0) {  // SyncAddressMatch: the frame is on air now; read its level first
      this->chip_.latch_rssi();
    } else {  // no reception, or one the chip dropped on a bad CRC: the next sync is a new frame
      this->chip_.clear_rssi_latch();
    }
    irq2 = this->chip_.read_register(REG_IRQ_FLAGS2);
    if ((irq2 & 0x04) != 0)
      break;
    if (millis() - start > timeout_ms)
      return false;
    App.feed_wdt();
    delay(1);
  }
  this->clear_dio_fired();
  if (saw_dio0) {
    irq1 = this->chip_.read_register(REG_IRQ_FLAGS1);
    irq2 = this->chip_.read_register(REG_IRQ_FLAGS2);
  }
  return true;
}

uint8_t RadioSX1276::read_fifo_packet_(uint8_t *buf, uint8_t buf_size) {
  uint8_t len = 0;
  while (((this->chip_.read_register(REG_IRQ_FLAGS2) & 0x40) == 0) && len < buf_size)
    buf[len++] = this->chip_.read_register(REG_FIFO);
  return len;
}

bool RadioSX1276::wait_for_packet(RadioRxPacket &packet, uint32_t timeout_ms) {
  this->prepare_blocking_receive_(packet);
  this->clear_dio_fired();

  bool saw_dio0 = false;
  uint8_t irq1 = 0;
  uint8_t irq2 = 0;
  if (!this->poll_until_payload_ready_(timeout_ms, saw_dio0, irq1, irq2))
    return false;

  std::optional<uint8_t> const rssi = this->chip_.latched_rssi();
  if ((irq2 & 0x04) == 0) {
    this->fill_capture_info_(true, irq1, irq2, rssi, nullptr, 0, nullptr, 0);
    return false;
  }
  this->chip_.clear_rssi_latch();  // consumed: the next frame gets its own level

  packet.len = this->read_fifo_packet_(packet.data, sizeof(packet.data));
  packet.freq_hz = this->current_freq_;
  this->fill_capture_info_(true, irq1, irq2, rssi, packet.data, packet.len, packet.data, packet.len);
#ifdef IOHOME_FRAME_LOG
  if (packet.len > 0)
    log_frame("RX", packet.data, packet.len, this->band().air_hz_of(this->current_freq_));
#endif
  return packet.len > 0;
}

bool RadioSX1276::check_for_packet(RadioRxPacket &packet) {
  if (!this->is_dio_fired())
    return false;
  this->prepare_nonblocking_receive_(packet);

  uint8_t const irq1 = this->chip_.read_register(REG_IRQ_FLAGS1);
  uint8_t const irq2 = this->chip_.read_register(REG_IRQ_FLAGS2);
  std::optional<uint8_t> const rssi = this->chip_.latched_rssi();
  if ((irq2 & 0x04) != 0) {
    this->chip_.clear_rssi_latch();  // consumed: the next frame gets its own level
    // The frame the preamble announced has arrived. The idle hop may not have read SyncAddressMatch
    // while it was on air (a long loop pass), and a running slice reads nothing, so end the hold here.
    this->preamble_hold_state_.release();
    packet.len = this->read_fifo_packet_(packet.data, sizeof(packet.data));
    packet.freq_hz = this->current_freq_;
    this->fill_capture_info_(false, irq1, irq2, rssi, packet.data, packet.len, packet.data, packet.len);
#ifdef IOHOME_FRAME_LOG
    if (packet.len > 0)
      log_frame("RX", packet.data, packet.len, this->band().air_hz_of(this->current_freq_));
#endif
    return packet.len > 0;
  }
  this->fill_capture_info_(false, irq1, irq2, rssi, nullptr, 0, nullptr, 0);
  if ((irq2 & IRQ2_FIFO_OVERRUN) != 0) {  // clear it, and the FIFO with it
    this->chip_.write_register(REG_IRQ_FLAGS2, IRQ2_FIFO_OVERRUN);
  }
  return false;
}

void RadioSX1276::dump_debug() {
  ESP_LOGCONFIG(TAG, "  SX1276 Diagnostic:");
  ESP_LOGCONFIG(TAG, "    PA output: %s", this->chip_.uses_pa_boost() ? "PA_BOOST" : "RFO");
  ESP_LOGCONFIG(TAG, "    Opmode=0x%02X irq1=0x%02X irq2=0x%02X freq=%" PRIu32, this->chip_.read_register(REG_OP_MODE),
                this->chip_.read_register(REG_IRQ_FLAGS1), this->chip_.read_register(REG_IRQ_FLAGS2),
                this->current_freq_);
}

}  // namespace home_io_control
}  // namespace esphome

// NOLINTEND(cppcoreguidelines-avoid-magic-numbers,readability-magic-numbers)
