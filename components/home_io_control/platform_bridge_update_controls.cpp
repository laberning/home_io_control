/// @file
/// @brief Out-of-line bodies of the bridge update's text sensor.
/// @ingroup hioc_platforms

#include "platform_bridge_update_controls.h"

#ifdef IOHOME_BRIDGE_FIRMWARE_UPDATE

#include "esphome/core/hal.h"
#include "esphome/core/log.h"

namespace esphome {
namespace home_io_control {

/// How often the status is read from the hub: the bridge's state changes rarely and by an operation the user starts.
static constexpr uint32_t BRIDGE_STATUS_CHECK_MS = 5000;

void IOHomeBridgeFirmwareTextSensor::loop() {
  if (this->control_port_ == nullptr)
    return;
  uint32_t const now = millis();
  if (this->last_check_ms_ != 0 && now - this->last_check_ms_ < BRIDGE_STATUS_CHECK_MS)
    return;
  this->last_check_ms_ = now == 0 ? 1 : now;
  std::string const status = this->control_port_->bridge_firmware_status();
  if (!this->has_state() || this->state != status)
    this->publish_state(status);
}

void IOHomeBridgeFirmwareTextSensor::dump_config() {
  // [[maybe_unused]]: LOG_TEXT_SENSOR consumes TAG only in the firmware build; the host stub expands it away.
  [[maybe_unused]] static const char *const TAG = "home_io_control.bridge_firmware";
  LOG_TEXT_SENSOR("", "Bridge Firmware", this);
}

}  // namespace home_io_control
}  // namespace esphome

#endif  // IOHOME_BRIDGE_FIRMWARE_UPDATE
