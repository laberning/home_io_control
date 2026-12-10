/// @file
/// @brief Hub-level entities of the Bridle bridge update: the update button and the firmware status text sensor.
/// @ingroup hioc_platforms

#pragma once

// IOHOME_BRIDGE_FIRMWARE_UPDATE is only visible after something pulls in esphome/core/defines.h (platform_entity_base.h
// does, through hub_ports.h): these includes must run before the #ifdef check.
#include "esphome/components/button/button.h"
#include "esphome/components/text_sensor/text_sensor.h"
#include "platform_entity_base.h"

#ifdef IOHOME_BRIDGE_FIRMWARE_UPDATE

namespace esphome {
namespace home_io_control {

/// "Update Bridge Firmware" button: the first press arms the confirmation, a second within its window starts the
/// update. A press while radio work runs is ignored.
class IOHomeBridgeFirmwareUpdateButton : public button::Button, public Component, public HubBoundEntity {
 public:
  void dump_config() override {}

 protected:
  void press_action() override { this->control_port_->trigger_bridge_firmware_update(); }
};

/// "Bridge Firmware" text sensor: the version the bridge runs and whether the carried image differs, or why the radio
/// is out (a loader without firmware, a protocol the hub refuses). Published once at start and whenever the hub tells
/// that the radio's state changed (HubControlPort::add_radio_state_callback()), when the text differs.
class IOHomeBridgeFirmwareTextSensor : public text_sensor::TextSensor, public Component, public HubBoundEntity {
 public:
  void setup() override;
  void dump_config() override;
  [[nodiscard]] float get_setup_priority() const override { return setup_priority::DATA; }

 protected:
  /// Publish the hub's bridge firmware text when it differs from the published one.
  void publish_status_();
};

}  // namespace home_io_control
}  // namespace esphome

#endif  // IOHOME_BRIDGE_FIRMWARE_UPDATE
