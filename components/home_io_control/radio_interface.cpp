/// @file radio_interface.cpp
/// @brief Implementation of non-inline RadioDriver methods.
/// @ingroup hioc_radio

#include "radio_interface.h"
#include "esphome/core/application.h"
#include "esphome/core/log.h"

#include <cinttypes>

namespace esphome {
namespace home_io_control {

static const char *const TAG = "home_io_control.radio";

namespace {

constexpr uint32_t RADIO_RESET_PULSE_DELAY_MS =
    10;  ///< Reset low/high pulse used by both radio drivers during hardware reset.

}  // namespace

const char *firmware_update_status_name(FirmwareUpdateStatus status) {
  switch (status) {
    case FirmwareUpdateStatus::DONE:
      return "done";
    case FirmwareUpdateStatus::UNSUPPORTED:
      return "this radio cannot update its own firmware";
    case FirmwareUpdateStatus::NOT_UPDATABLE:
      return "the link does not reach the radio's update stage";
    case FirmwareUpdateStatus::IMAGE_REFUSED:
      return "the firmware image was refused before anything was sent";
    case FirmwareUpdateStatus::NO_LOADER:
      return "the radio's firmware has no update loader: install it once over USB";
    case FirmwareUpdateStatus::ENTER_FAILED:
      return "the radio did not enter its update stage";
    case FirmwareUpdateStatus::BEGIN_FAILED:
      return "the radio did not take the image header";
    case FirmwareUpdateStatus::TRANSFER_FAILED:
      return "the transfer failed";
    case FirmwareUpdateStatus::VERIFY_FAILED:
      return "the radio rejected the stored firmware";
    case FirmwareUpdateStatus::START_FAILED:
      return "the radio did not start the new firmware";
  }
  return "?";
}

void RadioDriver::reset_hardware_() {
  if (this->rst_pin_ != nullptr) {
    this->rst_pin_->digital_write(false);
    delay(RADIO_RESET_PULSE_DELAY_MS);
    this->rst_pin_->digital_write(true);
    delay(RADIO_RESET_PULSE_DELAY_MS);
  }
}

std::optional<int16_t> RadioDriver::measure_channel_level(uint32_t freq_hz) {
  // The idle receiver hops, so it is usually on another channel than the one about to be used:
  // measure where the frame will go, not where the receiver happens to be.
  if (this->reading_needs_retune(freq_hz)) {
    uint32_t const start_us = micros();
    uint32_t const settle_us = this->cca_settle_us();
    this->retune_for_reading(freq_hz);
    delayMicroseconds(settle_us);
    if (!this->cca_retune_logged_) {
      this->cca_retune_logged_ = true;
      ESP_LOGD(TAG, "Clear-channel check retuned to %" PRIu32 " Hz: %" PRIu32 " us including %" PRIu32 " us settle",
               this->band().air_hz_of(freq_hz), micros() - start_us, settle_us);
    }
  }
  return this->read_rssi();
}

std::optional<int16_t> RadioDriver::channel_busy_level_(const RadioTxConfig &tx_config) {
  if (!tx_config.cca_threshold_dbm.has_value())
    return std::nullopt;
  std::optional<int16_t> const level = this->measure_channel_level(tx_config.freq_hz);
  if (level.has_value() && *level >= *tx_config.cca_threshold_dbm)
    return level;
  return std::nullopt;
}

}  // namespace home_io_control
}  // namespace esphome
