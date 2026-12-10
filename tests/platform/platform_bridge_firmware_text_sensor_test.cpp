/// @file platform_bridge_firmware_text_sensor_test.cpp
/// @brief The "Bridge Firmware" text sensor publishes at setup and on the hub's radio state callback, never on time.

#include "platform_bridge_update_controls.h"

#include "hub_port_doubles.h"

#include <gtest/gtest.h>

using namespace esphome::home_io_control;

// ============================================================================
// PlatformBridgeFirmwareTextSensor test suite
// ============================================================================
// The sensor shows the hub's bridge firmware line. It publishes once at setup and whenever the hub says that the
// radio's state changed; it has no timer, so time passing changes nothing.

TEST(PlatformBridgeFirmwareTextSensor, PublishesTheHubsTextOnceAtSetup) {
  test::ControlPortDouble hub;
  hub.bridge_status = "0.0.1 (up to date)";

  IOHomeBridgeFirmwareTextSensor sensor;
  sensor.set_parent(&hub);
  sensor.setup();

  EXPECT_EQ(sensor.state, "0.0.1 (up to date)");
  EXPECT_EQ(hub.radio_state_callbacks.size(), 1u);
}

TEST(PlatformBridgeFirmwareTextSensor, PublishesWhenTheHubSaysTheRadioChangedAndNotOnTime) {
  esphome::test_clock::ManualClock clock;
  test::ControlPortDouble hub;
  hub.bridge_status = "0.0.1 (update to 0.0.2 available)";
  IOHomeBridgeFirmwareTextSensor sensor;
  sensor.set_parent(&hub);
  sensor.setup();

  hub.bridge_status = "0.0.2 (up to date)";
  for (int i = 0; i < 10; i++) {
    esphome::test_clock::advance_ms(10000);
    sensor.loop();
  }
  EXPECT_EQ(sensor.state, "0.0.1 (update to 0.0.2 available)") << "no event: the sensor does not look again";

  hub.raise_radio_state_change();
  EXPECT_EQ(sensor.state, "0.0.2 (up to date)");
}
