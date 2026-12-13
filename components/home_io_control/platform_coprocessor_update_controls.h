/// @file
/// @brief Hub-level entities of the Bridle co-processor update: the update button and the firmware status text sensor.
/// @ingroup hioc_platforms

#pragma once

// IOHOME_COPROCESSOR_FIRMWARE_UPDATE is only visible after something pulls in esphome/core/defines.h
// (platform_entity_base.h does, through hub_ports.h): these includes must run before the #ifdef check.
#include "esphome/components/button/button.h"
#include "esphome/components/text_sensor/text_sensor.h"
#include "platform_entity_base.h"

#ifdef IOHOME_COPROCESSOR_FIRMWARE_UPDATE

namespace esphome {
namespace home_io_control {

/// "Update Co-processor Firmware" button: the first press arms the confirmation, a second within its window starts the
/// update. A press while radio work runs is ignored.
class IOHomeCoprocessorFirmwareUpdateButton : public button::Button, public Component, public HubBoundEntity {
 public:
  void dump_config() override {}

 protected:
  void press_action() override { this->control_port_->trigger_coprocessor_firmware_update(); }
};

/// "Co-processor Firmware" text sensor: the version the co-processor runs and whether the carried image differs, or why
/// the radio is out (a loader without firmware, a protocol the hub refuses). Published once at start and whenever the
/// hub tells that the radio's state changed (HubControlPort::add_radio_state_callback()), when the text differs.
class IOHomeCoprocessorFirmwareTextSensor : public text_sensor::TextSensor, public Component, public HubBoundEntity {
 public:
  void setup() override;
  void dump_config() override;
  [[nodiscard]] float get_setup_priority() const override { return setup_priority::DATA; }

 protected:
  /// Publish the hub's co-processor firmware text when it differs from the published one.
  void publish_status_();
};

}  // namespace home_io_control
}  // namespace esphome

#endif  // IOHOME_COPROCESSOR_FIRMWARE_UPDATE
