/// @file radio_lr1121.cpp
/// @brief LR1121 radio driver implementation for IO-Homecontrol.
/// @ingroup hioc_radio
///
/// See radio_lr1121.h for the architectural context: this driver is a re-plumbed
/// RadioSX1262 over a different SPI command set. Everything about the software UART
/// PHY (TX bit-encoding, RX probe/CRC recovery) is identical to the SX1262 and lives
/// in radio_soft_phy.{h,cpp}; the IRQ-driven RX/TX orchestration both drivers share is
/// in SoftPhyDriverBase (radio_soft_phy_driver_base.{h,cpp}). This file only has to
/// reproduce the LR1121-specific transport (16-bit opcodes, two-transaction
/// command/response, 32-bit IRQ word) and the chip's own GFSK/RF-switch/TCXO/PA
/// configuration.

// Opcode payloads, line-coding widths, and recovery thresholds are written in the same shape
// as the chip protocol and on-air framing they reproduce.
// NOLINTBEGIN(cppcoreguidelines-avoid-magic-numbers,readability-magic-numbers)

#include "radio_lr1121.h"
#include "esphome/core/log.h"
#include "esphome/core/application.h"

#include <cinttypes>

namespace esphome {
namespace home_io_control {

static const char *const TAG = "home_io_control.lr1121";

// === Device-error decoding ===

namespace {

/// GetErrors bit → name table used by lr1121_format_device_errors().
constexpr DeviceErrorBit LR1121_DEVICE_ERROR_BITS[] = {
    {LR1121_ERR_LF_RC_CALIB, "LF_RC_CALIB_ERR"},     {LR1121_ERR_HF_RC_CALIB, "HF_RC_CALIB_ERR"},
    {LR1121_ERR_ADC_CALIB, "ADC_CALIB_ERR"},         {LR1121_ERR_PLL_CALIB, "PLL_CALIB_ERR"},
    {LR1121_ERR_IMG_CALIB, "IMG_CALIB_ERR"},         {LR1121_ERR_HF_XOSC_START, "HF_XOSC_START_ERR"},
    {LR1121_ERR_LF_XOSC_START, "LF_XOSC_START_ERR"}, {LR1121_ERR_PLL_LOCK, "PLL_LOCK_ERR"},
};

}  // namespace

void lr1121_format_device_errors(uint16_t errors, char *buf, size_t buf_size) {
  format_device_error_bits(errors, LR1121_DEVICE_ERROR_BITS, buf, buf_size);
}

bool lr1121_chip_was_reset(uint8_t stat2) {
  return ((stat2 >> 1) & 0x07) == 1;  // Stat2 bits 3:1, 1 = STDBY_RC
}

const char *lr1121_chip_mode_name(uint8_t stat2) {
  // Stat2 bits 3:1 = chip mode; bit 0 = running from flash; bits 7:4 = reset cause, which every
  // GetStatus clears (see report_tx_timeout_state()).
  static constexpr const char *NAMES[] = {"SLEEP", "STDBY_RC", "STDBY_XOSC", "FS", "RX", "TX", "LOC"};
  uint8_t const mode = (stat2 >> 1) & 0x07;
  return mode < sizeof(NAMES) / sizeof(NAMES[0]) ? NAMES[mode] : "?";
}

// === SPI Communication (16-bit opcode, two-transaction) ===

void RadioLR1121::write_command_(uint16_t opcode, const uint8_t *params, uint8_t len) {
  // Write-only phase: MISO is don't-care while we send the opcode + params, so spi_write()
  // (MOSI only) is used rather than spi_transfer() — the two are equivalent on real hardware,
  // but only spi_write() correctly signals "no response byte here" to the SpiAccess contract.
  this->wait_busy_();
  this->spi_->spi_enable();
  this->spi_->spi_write((opcode >> 8) & 0xFF);
  this->spi_->spi_write(opcode & 0xFF);
  for (uint8_t i = 0; i < len; i++)
    this->spi_->spi_write(params[i]);
  this->spi_->spi_disable();
}

void RadioLR1121::read_command_(uint16_t opcode, const uint8_t *params, uint8_t params_len, uint8_t *out,
                                uint8_t out_len) {
  // First transaction: send opcode + request params, NSS up. The chip raises BUSY while it
  // prepares the response.
  this->write_command_(opcode, params, params_len);
  // Second transaction: wait BUSY low again, then clock out Stat1 followed by the response
  // (MOSI don't-care here, so spi_read() rather than spi_transfer(0x00)).
  this->wait_busy_();
  this->spi_->spi_enable();
  this->last_stat1_ = this->spi_->spi_read();  // Stat1 — command status byte.
  for (uint8_t i = 0; i < out_len; i++)
    out[i] = this->spi_->spi_read();
  this->spi_->spi_disable();
  this->log_command_status_(opcode);
}

void RadioLR1121::log_command_status_(uint16_t opcode) const {
  // Stat1 bits [3:1] encode the previous command's fate (0=CMD_FAIL, 1=CMD_PERR "processing
  // error", 2=CMD_OK, 3=CMD_DAT); bit 0 is a separate IRQ-active flag. Any FAIL/PERR means the
  // chip silently rejected the command — surfaced unconditionally (not gated on
  // IOHOME_FRAME_LOG) because without it a rejected command leaves no trace.
  uint8_t const cmd_status = (this->last_stat1_ >> 1) & 0x07;
  if (cmd_status == 0x00 || cmd_status == 0x01) {
    ESP_LOGW(TAG, "cmd 0x%04X rejected: stat1=0x%02X (%s)", opcode, this->last_stat1_,
             cmd_status == 0x00 ? "CMD_FAIL" : "CMD_PERR");
  }
#ifdef IOHOME_FRAME_LOG
  ESP_LOGV(TAG, "cmd 0x%04X stat1=0x%02X", opcode, this->last_stat1_);
#endif
}

void RadioLR1121::write_reg_mem_mask32_(uint32_t addr, uint32_t mask, uint32_t value) {
  uint8_t params[12] = {
      (uint8_t) (addr >> 24),  (uint8_t) (addr >> 16),  (uint8_t) (addr >> 8),  (uint8_t) addr,
      (uint8_t) (mask >> 24),  (uint8_t) (mask >> 16),  (uint8_t) (mask >> 8),  (uint8_t) mask,
      (uint8_t) (value >> 24), (uint8_t) (value >> 16), (uint8_t) (value >> 8), (uint8_t) value,
  };
  this->write_command_(LR1121_CMD_WRITE_REG_MEM_MASK32, params, sizeof(params));
}

void RadioLR1121::apply_high_acp_workaround_() {
  this->write_reg_mem_mask32_(LR1121_REG_HIGH_ACP_WORKAROUND_ADDR, LR1121_REG_HIGH_ACP_WORKAROUND_MASK,
                              LR1121_REG_HIGH_ACP_WORKAROUND_VALUE);
}

void RadioLR1121::apply_gfsk_workaround_() {
  this->write_reg_mem_mask32_(LR1121_REG_GFSK_WORKAROUND_1_ADDR, LR1121_REG_GFSK_WORKAROUND_1_MASK,
                              LR1121_REG_GFSK_WORKAROUND_1_VALUE);
  this->write_reg_mem_mask32_(LR1121_REG_GFSK_WORKAROUND_2_ADDR, LR1121_REG_GFSK_WORKAROUND_2_MASK,
                              LR1121_REG_GFSK_WORKAROUND_2_VALUE);
  this->write_reg_mem_mask32_(LR1121_REG_GFSK_WORKAROUND_3_ADDR, LR1121_REG_GFSK_WORKAROUND_3_MASK,
                              LR1121_REG_GFSK_WORKAROUND_3_VALUE);
}

void RadioLR1121::calibrate_image_() {
  uint8_t params[2] = {LR1121_IMAGE_CAL_FREQ1, LR1121_IMAGE_CAL_FREQ2};
  this->write_command_(LR1121_CMD_CALIBRATE_IMAGE, params, sizeof(params));
}

void RadioLR1121::write_buffer_(const uint8_t *data, uint8_t len) {
  this->write_command_(LR1121_CMD_WRITE_BUFFER, data, len);
}

void RadioLR1121::read_buffer_(uint8_t offset, uint8_t len, uint8_t *data) {
  uint8_t params[2] = {offset, len};
  this->read_command_(LR1121_CMD_READ_BUFFER, params, sizeof(params), data, len);
}

uint32_t RadioLR1121::read_irq_status_raw() {
  uint8_t stat2 = 0;
  return this->read_status_(stat2);
}

uint32_t RadioLR1121::read_status_(uint8_t &stat2) {
  // GetStatus reads the IRQ status non-destructively (it clears only Stat2's reset-cause bits, so
  // they read back cleared here): it returns Stat1, Stat2, then the 32-bit
  // IRQ status word — cross-checked against RadioLib's
  // LRxxxx::getIrqStatus(): 6 bytes total [Stat1, Stat2, IRQ_b3..IRQ_b0]. read_command_
  // already consumes Stat1 into last_stat1_, so only 5 more bytes remain: Stat2 (resp[0])
  // followed by the 4 IRQ bytes (resp[1..4]).
  uint8_t resp[5] = {0};
  this->read_command_(LR1121_CMD_GET_STATUS, nullptr, 0, resp, sizeof(resp));
  stat2 = resp[0];
  return (static_cast<uint32_t>(resp[1]) << 24) | (static_cast<uint32_t>(resp[2]) << 16) |
         (static_cast<uint32_t>(resp[3]) << 8) | static_cast<uint32_t>(resp[4]);
}

// === Packet params helper ===

void RadioLR1121::set_packet_params_(uint16_t preamble_len, uint8_t payload_len, uint8_t packet_type,
                                     uint8_t crc_type) {
  // Field order and the byte->bit preamble conversion are shared with SX1262 — see
  // SoftPhyDriverBase::build_gfsk_packet_params. Only the detector length (16 bits here), the
  // sync-word selector, and the opcode/transport are LR1121-specific.
  uint8_t params[GFSK_PACKET_PARAMS_LEN];
  build_gfsk_packet_params({.preamble_bytes = preamble_len,
                            .preamble_detector = LR1121_PREAMBLE_DETECTOR_16_BIT,
                            .sync_word_param = LR1121_SYNC_WORD_PARAM_24_BITS,
                            .packet_type = packet_type,
                            .payload_len = payload_len,
                            .crc_type = crc_type},
                           params);
  this->write_command_(LR1121_CMD_SET_PACKET_PARAMS, params, sizeof(params));
}

void RadioLR1121::set_rx_packet_params() {
  // Same fixed-length raw-probe strategy as SX1262 (SOFT_PHY_RX_PROBE_PACKET_LEN, shared —
  // see its doc comment in radio_soft_phy_driver_base.h): the LR1121 gets the identical
  // treatment because the reasoning is about UART-packed frame sizes, not chip-specific
  // packet-engine behavior.
  this->set_packet_params_(8, SOFT_PHY_RX_PROBE_PACKET_LEN, LR1121_GFSK_PACKET_FIXED_LENGTH, LR1121_GFSK_CRC_OFF);
}

void RadioLR1121::write_modulation_params_() {
  // LR1121 GFSK modulation parameters for the IO-Homecontrol 868 MHz waveform. RF frequency,
  // bitrate and fdev are written as plain Hz / bit/s 32-bit values — no PLL-step math needed,
  // unlike SX1262. Field order (bitrate, pulse shape, bandwidth, fdev) cross-checked against
  // RadioLib/Semtech and confirmed on real hardware.
  uint32_t const bitrate_bps = 38400;
  uint32_t const fdev_hz = 19200;
  uint8_t mod_params[10] = {
      (uint8_t) (bitrate_bps >> 24),
      (uint8_t) (bitrate_bps >> 16),
      (uint8_t) (bitrate_bps >> 8),
      (uint8_t) bitrate_bps,                      // Bitrate: 38400 bps
      0x0B,                                       // Pulse shape: Gaussian BT=1.0 (same encoding as SX126x)
      static_cast<uint8_t>(this->rx_bandwidth_),  // Bandwidth: runtime-tunable (same encoding as SX126x)
      (uint8_t) (fdev_hz >> 24),
      (uint8_t) (fdev_hz >> 16),
      (uint8_t) (fdev_hz >> 8),
      (uint8_t) fdev_hz,  // Fdev: 19200 Hz
  };
  this->write_command_(LR1121_CMD_SET_MODULATION_PARAMS, mod_params, sizeof(mod_params));

  // GFSK workaround register trio — RadioLib/Semtech apply this after every
  // modulation-params write, not just once at init, so it must re-run on every bandwidth retune.
  this->apply_gfsk_workaround_();
}

uint16_t RadioLR1121::get_errors_() {
  uint8_t errors_raw[2] = {0};
  this->read_command_(LR1121_CMD_GET_ERRORS, nullptr, 0, errors_raw, sizeof(errors_raw));
  return (static_cast<uint16_t>(errors_raw[0]) << 8) | errors_raw[1];
}

void RadioLR1121::clear_errors_() { this->write_command_(LR1121_CMD_CLEAR_ERRORS, nullptr, 0); }

void RadioLR1121::clear_irq_status(uint32_t irq_mask) {
  uint8_t clear_irq[4] = {
      (uint8_t) ((irq_mask >> 24) & 0xFF),
      (uint8_t) ((irq_mask >> 16) & 0xFF),
      (uint8_t) ((irq_mask >> 8) & 0xFF),
      (uint8_t) (irq_mask & 0xFF),
  };
  this->write_command_(LR1121_CMD_CLEAR_IRQ, clear_irq, sizeof(clear_irq));
}

void RadioLR1121::fill_capture_info(bool blocking_wait, uint32_t irq_status, uint8_t rx_offset, uint8_t reported_len,
                                    const uint8_t *raw, uint8_t raw_len, const uint8_t *frame, uint8_t frame_len) {
  // After RX_DONE, GetPktStatus (0x0204) is atomically tied to the packet just received: byte[0]
  // is rssi_sync (RSSI at sync-word detection), matching the sync-not-avg field SX1262 uses
  // (packet_status[1] there). On the early-completion path the chip has not reached its own end of
  // packet, so GetPktStatus still holds the previous reception's status (bench: 72 of 89
  // consecutive reads identical) and the level sampled at sync stands in for it instead.
  uint8_t pkt_status[4] = {0};
  this->read_command_(LR1121_CMD_GET_PKT_STATUS, nullptr, 0, pkt_status, sizeof(pkt_status));

  int16_t rssi_dbm = 0;
  bool rssi_known = true;
  if (this->early_completion_path_() != EarlyCompletionPath::NONE) {
    rssi_dbm = this->raw_rssi_to_dbm_(this->rssi_at_sync_raw_);
    // Inside a wait: unknown unless the level at sync stands clear of the floor read after the frame,
    // since a sync noticed after the frame ended reads the floor both times. Idle: no floor was
    // read (the next frame of a one-way burst makes it equal the frame's own level), so the level
    // at sync stands.
    if (this->early_completion_path_() == EarlyCompletionPath::IN_WAIT)
      rssi_known = rssi_dbm >= this->raw_rssi_to_dbm_(this->rssi_floor_raw_) + LR1121_LATE_NOTICE_MARGIN_DB;
  } else {
    rssi_dbm = this->raw_rssi_to_dbm_(pkt_status[0]);
  }

  this->populate_capture_base_(blocking_wait, this->current_freq_, rssi_dbm, raw, raw_len, frame, frame_len,
                               rssi_known);
  this->last_capture_.rx_done = (irq_status & LR1121_IRQ_RX_DONE) != 0;
  this->last_capture_.crc_error = (irq_status & LR1121_IRQ_CRC_ERR) != 0;
  // RadioCaptureInfo::irq_status is uint16_t; map the 32-bit word down by taking bits [2..10]
  // and shifting right by 2. This is the one place that conversion happens.
  this->last_capture_.irq_status = static_cast<uint16_t>((irq_status >> 2) & 0x01FF);
  this->last_capture_.packet_status = pkt_status[3];
  this->last_capture_.rx_offset = rx_offset;
  this->last_capture_.reported_len = reported_len;
}

uint8_t RadioLR1121::read_rssi_raw_byte() {
  uint8_t raw = 0;
  this->read_command_(LR1121_CMD_GET_RSSI_INST, nullptr, 0, &raw, 1);
  return raw;
}

void RadioLR1121::sample_level_at_sync() { this->rssi_at_sync_raw_ = this->read_rssi_raw_byte(); }

void RadioLR1121::sample_level_after_frame() { this->rssi_floor_raw_ = this->read_rssi_raw_byte(); }

void RadioLR1121::get_rx_buffer_status(uint8_t &reported_len, uint8_t &rx_offset) {
  // GetRxBufferStatus response layout mirrors SX1262: [length, offset].
  uint8_t rx_status[2] = {0};
  this->read_command_(LR1121_CMD_GET_RX_BUFFER_STATUS, nullptr, 0, rx_status, sizeof(rx_status));
  reported_len = rx_status[0];
  rx_offset = rx_status[1];
}

void RadioLR1121::start_tx() {
  // Tick base is 30.52us (32.768kHz RTC), so 0x03E800 is ~7.8s. TX is actually bounded by the
  // shared send_packet()'s air-time-based guard (tx_done_timeout_ms()), independent of this chip-level value.
  uint8_t tx_timeout[3] = {0x03, 0xE8, 0x00};
  this->write_command_(LR1121_CMD_SET_TX, tx_timeout, sizeof(tx_timeout));
}

// === ISR ===

void IRAM_ATTR RadioLR1121::gpio_intr(RadioLR1121 *arg) { arg->mark_dio_fired_from_isr(); }

// === Initialization ===

bool RadioLR1121::init() {
  // --- Pin setup ---
  this->rst_pin_->setup();
  this->irq_pin_->setup();
  this->busy_pin_->setup();

  // --- Hardware reset ---
  this->reset_hardware_();
  this->wait_busy_();
  if (this->failed_)
    return false;

  this->configure_radio_();
  if (this->failed_)
    return false;

  ESP_LOGI(TAG, "LR1121 initialized");
  return true;
}

bool RadioLR1121::report_tx_timeout_state(uint32_t irq_status) {
  uint8_t stat2 = 0;
  (void) this->read_status_(stat2);
  uint16_t const errors = this->get_errors_();
  char errbuf[DEVICE_ERROR_STR_SIZE];
  lr1121_format_device_errors(errors, errbuf, sizeof(errbuf));
  // configure_radio_() sets the TX fallback to STDBY_XOSC, so: STDBY_XOSC with TX-done flagged = the
  // frame ended and only the interrupt went missing (DIO1 path); STDBY_XOSC without it = SetTx never
  // took effect; STDBY_RC = the chip reset or browned out and lost that setting with the rest of its
  // configuration; TX = still sending long past the air time. A set error flag names the block that
  // failed. The reset-cause bits of Stat2 are not decoded: GetStatus clears them, and the TX wait
  // polls GetStatus right up to this call, so they would read "cleared" even after a reset.
  ESP_LOGE(TAG, "TX timeout chip state: stat2 0x%02X (mode=%s), tx_done=%d, device errors 0x%04X (%s), DIO1=%d BUSY=%d",
           stat2, lr1121_chip_mode_name(stat2), (irq_status & this->tx_done_bit()) != 0, errors, errbuf,
           this->irq_pin_->digital_read(), this->busy_pin_->digital_read());
  return lr1121_chip_was_reset(stat2);
}

void RadioLR1121::restore_configuration_after_reset() { this->configure_radio_(); }

void RadioLR1121::dump_debug() {
  uint8_t version[4] = {0};
  this->read_command_(LR1121_CMD_GET_VERSION, nullptr, 0, version, sizeof(version));
  uint32_t const irq = this->read_irq_status_raw();
  uint16_t const errors = this->get_errors_();

  ESP_LOGCONFIG(TAG, "  LR1121 Diagnostic:");
  ESP_LOGCONFIG(TAG, "    TCXO voltage: %s", tcxo_voltage_label(this->tcxo_voltage_code_));
  ESP_LOGCONFIG(TAG, "    Device type: 0x%02X (expect 0x%02X)", version[1], LR1121_DEVICE_TYPE);
  ESP_LOGCONFIG(TAG, "    HW version: 0x%02X, FW version: %u.%u", version[0], version[2], version[3]);
  if (lr1121_firmware_is_outdated(version[2], version[3])) {
    ESP_LOGCONFIG(TAG,
                  "    Newer firmware available (%u.%u, %s), see "
                  "https://laberning.github.io/home_io_control/lr1121_firmware.html",
                  LR1121_KNOWN_LATEST_FW_MAJOR, LR1121_KNOWN_LATEST_FW_MINOR, LR1121_KNOWN_LATEST_FW_KIND);
  }
  ESP_LOGCONFIG(TAG, "    BUSY=%d IRQ=%d", this->busy_pin_->digital_read(), this->irq_pin_->digital_read());
  ESP_LOGCONFIG(TAG, "    BUSY wait overruns (task preempted, chip ready): %" PRIu32, this->get_busy_overruns_());
  ESP_LOGCONFIG(TAG, "    IRQ status: 0x%08" PRIX32, irq);
  char errbuf[DEVICE_ERROR_STR_SIZE];
  lr1121_format_device_errors(errors, errbuf, sizeof(errbuf));
  ESP_LOGCONFIG(TAG, "    Device errors: 0x%04X (%s)", errors, errbuf);
  ESP_LOGCONFIG(TAG, "    Last Stat1: 0x%02X", this->last_stat1_);
  this->dump_init_device_errors_(TAG, lr1121_format_device_errors);
}

void RadioLR1121::configure_radio_() {
  // 1. Identity check: GetVersion — device type must be LR1121 (0x03). Response layout
  //    cross-checked against RadioLib's LR11x0::getVersion(): [hw_version, device_type,
  //    fw_major, fw_minor] (4 bytes) — device type is byte 1, not byte 0.
  uint8_t version[4] = {0};
  this->read_command_(LR1121_CMD_GET_VERSION, nullptr, 0, version, sizeof(version));
  if (version[1] != LR1121_DEVICE_TYPE) {
    ESP_LOGE(TAG, "Unexpected device type 0x%02X (expected 0x%02X) — not an LR1121?", version[1], LR1121_DEVICE_TYPE);
    this->fail_("chip does not identify as an LR1121 -- check radio_type, SPI wiring and the board");
    return;
  }
  ESP_LOGI(TAG, "LR1121 detected: hw=0x%02X fw=%u.%u", version[0], version[2], version[3]);

  // 2. TCXO: the YAML TCXO_VOLTAGE_OPTIONS code (1_6V=0x00 .. 3_3V=0x07, hub_validators.py) is already
  //    the LR1121's own SetTcxoMode voltage code — the same 0-based enum the SX1262's
  //    SetDIO3AsTCXOCtrl takes — so it goes straight through with no mapping. TCXO_VOLTAGE_NONE
  //    marks a bare-crystal board: skip SetTcxoMode entirely and let calibration run on the
  //    plain crystal.
  if (this->tcxo_voltage_code_ != TCXO_VOLTAGE_NONE) {
    uint8_t tcxo_params[4] = {this->tcxo_voltage_code_, LR1121_TCXO_STARTUP_DELAY_TICKS_MSB,
                              LR1121_TCXO_STARTUP_DELAY_TICKS_MID, LR1121_TCXO_STARTUP_DELAY_TICKS_LSB};
    this->write_command_(LR1121_CMD_SET_TCXO_MODE, tcxo_params, sizeof(tcxo_params));
  }

  // 3. Clear errors, then calibrate all blocks — order matters: calibration must run on the
  //    reference clock just configured above (the TCXO, or the bare crystal when SetTcxoMode was
  //    skipped), and the clear wipes the expected POR error latch first.
  this->clear_errors_();
  uint8_t const cal_all = LR1121_CALIBRATE_ALL_BLOCKS;
  this->write_command_(LR1121_CMD_CALIBRATE, &cal_all, 1);
  delay(5);  // Wait for calibration to complete (same margin as SX1262).

  // 3b. Banded image calibration — Calibrate(0x3F) calibrates the IMG block at
  //     the chip's default band, not ours; both reference drivers issue an explicit banded call.
  this->calibrate_image_();

  // 4. RF switch: T3-S3 DIO5/DIO6 table (secondhand, see radio_lr1121.h constants).
  uint8_t rfswitch_params[8] = {
      LR1121_RFSWITCH_ENABLE_DIO5_DIO6,
      LR1121_RFSWITCH_STANDBY,
      LR1121_RFSWITCH_RX,
      LR1121_RFSWITCH_TX,
      LR1121_RFSWITCH_TX_HP,
      LR1121_RFSWITCH_TX_HF,
      LR1121_RFSWITCH_GNSS,
      LR1121_RFSWITCH_WIFI,
  };
  this->write_command_(LR1121_CMD_SET_DIO_AS_RF_SWITCH, rfswitch_params, sizeof(rfswitch_params));

  // 5. GFSK packet type.
  uint8_t const pkt_type = LR1121_PACKET_TYPE_GFSK;
  this->write_command_(LR1121_CMD_SET_PACKET_TYPE, &pkt_type, 1);

  // 6. Set frequency to channel 2 (868.95 MHz) — plain Hz, no PLL-step conversion.
  this->set_frequency_register(FREQ_CH2);

  // 7. Apply GFSK modulation parameters (detailed values live in write_modulation_params_()).
  this->write_modulation_params_();

  // 8. Default RX packet params: fixed-length GFSK with software CRC (hardware CRC unusable —
  //    same reasoning as SX1262, see radio_sx1262.cpp file header).
  this->set_rx_packet_params();

  // 9. Sync word: 0x57 0xFD 0x99 + zero padding — same derivation as SX1262 (see the comment on
  //    RadioSX1262::configure_radio_()'s equivalent step): SX1276's raw sync bytes {0x55, 0xFF,
  //    0x33} run through the UART encoder and read 6 bits into the first cell, not an independent
  //    hypothesis. Written via the LR1121's own SetGfskSyncWord opcode rather than a raw register
  //    write.
  uint8_t sync_word[8] = {0x57, 0xFD, 0x99, 0x00, 0x00, 0x00, 0x00, 0x00};
  this->write_command_(LR1121_CMD_SET_GFSK_SYNC_WORD, sync_word, sizeof(sync_word));

  // 10. PA config: always the HP PA (paSel=1, regPaSupply=VBAT), whatever tx_power_ is. The
  //     LR1121 has two sub-GHz PAs (cross-checked against RadioLib's LR1120::setOutputPower()/
  //     checkOutputPower()): LP covers -17..14dBm, HP -9..22dBm. On the LilyGo T3-S3 the LP path
  //     puts nothing on the air: at tx_power 10 the chip reports TX done, yet neither an SX1276
  //     next to it nor an SDR sees a single frame, while 17dBm on the same build is clean. The
  //     board most likely wires only the HP output to the antenna. HP's range covers the whole
  //     YAML range (0..22), so low settings keep working through it.
  uint8_t pa_config[4] = {
      0x01,  // paSel: 1 = HP
      0x01,  // regPaSupply: 1 = VBAT (required by HP)
      0x04,  // paDutyCycle
      0x07,  // paHpSel
  };
  this->write_command_(LR1121_CMD_SET_PA_CONFIG, pa_config, sizeof(pa_config));

  // 11. TX params: power in dBm, clamped to the HP PA's valid range (see step 10).
  //     The ramp register is LR11x0-specific, not the SX126x encoding. RadioLib's
  //     LR1120::setOutputPower() passes `roundRampTime(us) - 3` — the shared ramp-time enum
  //     starts with three LR2021-only fast steps (2/4/8us) that don't exist on the LR11x0, so its
  //     own register value for a given ramp time is 3 less than the shared table's index. 0x0C is
  //     ~200us on this chip (0x04 would be ~80us).
  int8_t const min_power = -9;  // HP PA's floor
  int8_t const max_power = 22;  // HP PA's ceiling
  int8_t const power = std::max(min_power, std::min(max_power, (int8_t) this->tx_power_));
  uint8_t tx_params[2] = {(uint8_t) power, 0x0C};
  this->write_command_(LR1121_CMD_SET_TX_PARAMS, tx_params, sizeof(tx_params));

  // 12. Keep the crystal path alive after RX/TX completion.
  uint8_t const fallback_mode = LR1121_FALLBACK_STDBY_XOSC;
  this->write_command_(LR1121_CMD_SET_RX_TX_FALLBACK_MODE, &fallback_mode, 1);

  // 13. IRQ config: two 32-bit masks — first DIO's mask (routed to DIO9) + second DIO's mask
  //     (unused, mask 0). Cross-checked against RadioLib's LRxxxx::setDioIrqParams(irq1, irq2):
  //     the command takes exactly these two fields, no separate "enable" field.
  uint8_t irq_params[8] = {
      (uint8_t) (LR1121_IRQ_DIO_ENABLE_MASK >> 24),
      (uint8_t) (LR1121_IRQ_DIO_ENABLE_MASK >> 16),
      (uint8_t) (LR1121_IRQ_DIO_ENABLE_MASK >> 8),
      (uint8_t) LR1121_IRQ_DIO_ENABLE_MASK,  // DIO9 (irq1) mask
      0x00,
      0x00,
      0x00,
      0x00,  // second IRQ output — unused
  };
  this->write_command_(LR1121_CMD_SET_DIO_IRQ_PARAMS, irq_params, sizeof(irq_params));

  // 14. Attach the DIO9 interrupt, once: the host side survives a chip reset.
  if (!this->irq_interrupt_attached_) {
    this->irq_pin_->attach_interrupt(&RadioLR1121::gpio_intr, this, gpio::INTERRUPT_RISING_EDGE);
    this->irq_interrupt_attached_ = true;
  }

  // 15. Clear any pending IRQs / errors — recording the error word first, since that is the only
  //     trace of a calibration or TCXO fault from bring-up. A healthy chip leaves it zero (confirmed
  //     on the T3-S3), so a non-zero word is a genuine fault and is warned about.
  this->clear_irq_status(0xFFFFFFFF);
  this->record_init_device_errors_(TAG, "LR1121", this->get_errors_(), lr1121_format_device_errors);
  this->clear_errors_();

  // 16. Enter continuous receive.
  this->set_mode_rx();
}

// === Mode control ===

void RadioLR1121::set_mode_standby() {
  uint8_t const stdby_xosc = 0x01;  // Same small sequential enum as SetRxTxFallbackMode (0x01=STDBY_XOSC there too).
  this->write_command_(LR1121_CMD_SET_STANDBY, &stdby_xosc, 1);
}

void RadioLR1121::set_mode_rx() {
  // High-ACP workaround — Semtech applies this unconditionally before every
  // SetRx, so it lives here rather than only at init to cover every set_mode_rx() call site.
  this->apply_high_acp_workaround_();
  uint8_t rx_continuous[3] = {0xFF, 0xFF, 0xFF};  // 0xFFFFFF = continuous, same sentinel as SX1262.
  this->write_command_(LR1121_CMD_SET_RX, rx_continuous, sizeof(rx_continuous));
}

// === Frequency control ===

void RadioLR1121::set_frequency_register(uint32_t freq_hz) {
  uint8_t params[4] = {
      (uint8_t) (freq_hz >> 24),
      (uint8_t) (freq_hz >> 16),
      (uint8_t) (freq_hz >> 8),
      (uint8_t) freq_hz,
  };
  this->write_command_(LR1121_CMD_SET_RF_FREQUENCY, params, sizeof(params));
  this->current_freq_ = freq_hz;
}

void RadioLR1121::set_rx_bandwidth_(LR1121RxBandwidth bandwidth) {
  this->rx_bandwidth_ = bandwidth;
  this->write_modulation_params_();
}

}  // namespace home_io_control
}  // namespace esphome

// NOLINTEND(cppcoreguidelines-avoid-magic-numbers,readability-magic-numbers)
