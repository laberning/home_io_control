/// @file
/// @brief Out-of-line bodies of the co-processor update's text sensor.
/// @ingroup hioc_platforms

#include "platform_coprocessor_update_controls.h"

#ifdef IOHOME_COPROCESSOR_FIRMWARE_UPDATE

#include "esphome/core/hal.h"
#include "esphome/core/log.h"

namespace esphome {
namespace home_io_control {

void IOHomeCoprocessorFirmwareTextSensor::setup() {
  if (this->control_port_ == nullptr)
    return;
  this->control_port_->add_radio_state_callback([this]() { this->publish_status_(); });
  this->publish_status_();  // the hub is set up before its entities: the radio's start state is known
}

void IOHomeCoprocessorFirmwareTextSensor::publish_status_() {
  std::string const status = this->control_port_->coprocessor_firmware_status();
  if (!this->has_state() || this->state != status)
    this->publish_state(status);
}

void IOHomeCoprocessorFirmwareTextSensor::dump_config() {
  // [[maybe_unused]]: LOG_TEXT_SENSOR consumes TAG only in the firmware build; the host stub expands it away.
  [[maybe_unused]] static const char *const TAG = "home_io_control.coprocessor_firmware";
  LOG_TEXT_SENSOR("", "Co-processor Firmware", this);
}

}  // namespace home_io_control
}  // namespace esphome

#endif  // IOHOME_COPROCESSOR_FIRMWARE_UPDATE
