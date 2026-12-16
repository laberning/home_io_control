/// @file radio_sx1276_chip.cpp
/// @brief SX1276 register access and the settings shared by both SX1276 drivers.
/// @ingroup hioc_radio

// This file is mostly chip-register programming and packed bit masks. Naming every literal that
// mirrors the datasheet hurts readability more than it helps, so the magic-number checks are
// suppressed at file scope here.
// NOLINTBEGIN(cppcoreguidelines-avoid-magic-numbers,readability-magic-numbers)

#include "radio_sx1276_chip.h"
#include "radio_poll.h"

#include <algorithm>

namespace esphome {
namespace home_io_control {

// === SPI register access ===

uint8_t Sx1276Chip::read_register(uint8_t reg) {
  this->spi_->spi_enable();
  this->spi_->spi_write(reg & 0x7F);
  uint8_t const value = this->spi_->spi_read();
  this->spi_->spi_disable();
  return value;
}

void Sx1276Chip::write_register(uint8_t reg, uint8_t value) {
  this->spi_->spi_enable();
  this->spi_->spi_write(reg | 0x80);
  this->spi_->spi_write(value);
  this->spi_->spi_disable();
}

uint16_t Sx1276Chip::read_irq_flags() {
  this->spi_->spi_enable();
  this->spi_->spi_write(REG_IRQ_FLAGS1 & 0x7F);
  uint8_t const flags1 = this->spi_->spi_read();  // the address advances: the next byte is RegIrqFlags2
  uint8_t const flags2 = this->spi_->spi_read();
  this->spi_->spi_disable();
  return static_cast<uint16_t>(flags1 | (flags2 << 8));
}

void Sx1276Chip::write_fifo(const uint8_t *data, uint8_t len) {
  this->spi_->spi_enable();
  this->spi_->spi_write(REG_FIFO | 0x80);
  for (uint8_t i = 0; i < len; i++)
    this->spi_->spi_transfer(data[i]);
  this->spi_->spi_disable();
}

void Sx1276Chip::read_fifo(uint8_t *data, uint8_t len) {
  this->spi_->spi_enable();
  this->spi_->spi_write(REG_FIFO & 0x7F);  // the FIFO address does not advance: every byte is the next one
  for (uint8_t i = 0; i < len; i++)
    data[i] = this->spi_->spi_read();
  this->spi_->spi_disable();
}

// === Mode, calibration, frequency ===

bool Sx1276Chip::set_mode(uint8_t mode) {
  this->clear_rssi_latch();  // any mode change ends the reception the latch belonged to
  uint8_t const current = this->read_register(REG_OP_MODE);
  this->write_register(REG_OP_MODE, (current & ~MODE_MASK) | (mode & MODE_MASK));
  // Judged on a register sample taken after the deadline (see poll_until), so a task preempted past
  // the timeout cannot fail a chip that has already reached the mode.
  PollResult const r = poll_until(
      [this, mode] {
        uint8_t const cur_mode = this->read_register(REG_OP_MODE) & MODE_MASK;
        return cur_mode == mode || (mode == MODE_RX && cur_mode == 0x04);
      },
      50);
  return r.ready;
}

bool Sx1276Chip::calibrate_image() {
  this->write_register(REG_IMAGE_CAL, 0x40);
  PollResult const r = poll_until([this] { return (this->read_register(REG_IMAGE_CAL) & 0x20) == 0; }, 20);
  return r.ready;
}

void Sx1276Chip::retune(uint32_t freq_hz) {
  uint64_t const frf = ((uint64_t) freq_hz << 19) / FXOSC;
  this->write_register(REG_FRF_MSB, (uint8_t) ((frf >> 16) & 0xFF));
  this->write_register(REG_FRF_MID, (uint8_t) ((frf >> 8) & 0xFF));
  this->write_register(REG_FRF_LSB, (uint8_t) (frf & 0xFF));
  this->clear_rssi_latch();  // a level taken on the old channel
  // A retune in RX (FastHop: FRF only, no mode change) keeps the receiver's state from the old
  // channel: PreambleDetect stays latched and AGC/AFC stay where a preamble, or noise, left them.
  // Restarting the chain clears both, so the next channel's preamble detection is its own. Without
  // it the idle hop cannot tell a preamble arriving here from one seen long ago, and on the bench a
  // V2 waiting for a hub missed 30 of 52 clean 213 ms-preamble searches; with it and the preamble
  // hold in reception_in_progress(), 0 of 41.
  if (this->is_receiving())
    this->restart_receiver();
}

// === Settings both drivers program alike ===

void Sx1276Chip::set_rx_bandwidth(SX1276RxBandwidth bandwidth) {
  this->rx_bandwidth_ = bandwidth;
  // The enum value is the RegRxBw register byte; AFC bandwidth uses the same encoding.
  this->write_register(REG_RX_BW, static_cast<uint8_t>(bandwidth));
  this->write_register(REG_AFC_BW, static_cast<uint8_t>(bandwidth));
}

void Sx1276Chip::configure_hop_and_ramp() {
  this->write_register(REG_PLLHOP, this->read_register(REG_PLLHOP) | 0x80);  // Fast hop
  this->write_register(REG_PA_RAMP, 0x2D);  // Gaussian BT=1.0 shaping (0x20) | 15μs ramp (0x0D)
}

void Sx1276Chip::configure_receiver_and_output() {
  this->write_register(REG_RSSI_CONFIG, 0x02);           // RSSI smoothing 8
  this->write_register(REG_RX_CONFIG, RX_CONFIG_VALUE);  // Restart collision, AFC, AGC, preamble
  this->write_register(REG_AFC_FEI, 0x01);               // AFC auto clear
  this->write_register(REG_LNA, 0x23);                   // Max gain, boost on
  this->write_register(REG_PREAMBLE_DETECT, 0xAA);       // Detect on, 2 bytes, tol 10
  // RX/AFC bandwidth: sourced from the runtime-tunable rx_bandwidth_ (default BW_41_7_KHZ = 0x13).
  // Carson-rule bandwidth for 38400 bps + 19200 Hz deviation is ~77 kHz; the default is tighter
  // than theoretical but maximizes sensitivity by rejecting out-of-band noise. Validated against
  // real devices. See SX1276RxBandwidth for the selectable options.
  this->set_rx_bandwidth(this->rx_bandwidth_);

  // Bitrate 38400 bps
  uint32_t const br = FXOSC / 38400;
  this->write_register(REG_BITRATE_MSB, (br >> 8) & 0xFF);
  this->write_register(REG_BITRATE_LSB, br & 0xFF);

  // Deviation 19200 Hz
  auto fd = (uint32_t) ((19200.0F / FXOSC) * (1 << 19));
  this->write_register(REG_FDEV_MSB, (fd >> 8) & 0xFF);
  this->write_register(REG_FDEV_LSB, fd & 0xFF);

  // PA config
  if (this->uses_pa_boost()) {
    uint8_t p = std::max(this->tx_power_, (uint8_t) 2);
    p = std::min(p, (uint8_t) 17);
    this->write_register(REG_PA_CONFIG, SX1276_PA_SELECT_PA_BOOST | (p - 2));
  } else {
    this->write_register(REG_PA_CONFIG, std::min(this->tx_power_, (uint8_t) 14));
  }
  this->write_register(REG_OCP, 0x3B);  // OCP on, 240mA

  // Preamble 1024 bytes default (changed per-packet)
  this->write_register(REG_PREAMBLE_MSB, 0x04);
  this->write_register(REG_PREAMBLE_LSB, 0x00);
}

// === Signal level ===

void Sx1276Chip::latch_rssi() {
  if (this->rssi_latched_)
    return;
  this->rssi_at_sync_raw_ = this->read_register(REG_RSSI_VALUE);
  this->rssi_latched_ = true;
}

}  // namespace home_io_control
}  // namespace esphome

// NOLINTEND(cppcoreguidelines-avoid-magic-numbers,readability-magic-numbers)
