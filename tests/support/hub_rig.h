#pragma once

/// @file hub_rig.h
/// @brief The one test hub: IOHomeControlComponent with every protected member the tests touch opened, and the steps
/// that bring it to a started state on a radio.
/// @ingroup hioc_hub
///
/// A test that needs a member or behaviour of its own derives from test::TestableHub; no other class under tests/
/// derives from the hub, except the one that tests the access levels themselves. A member the tests need and the
/// list below lacks is promoted here once.

#include "hub_core.h"
#include "radio_interface.h"
#include "proto_crypto.h"

#include <cstring>

namespace test {

using namespace esphome::home_io_control;

/// The hub with its protected members promoted to public for tests; they stay protected in the production hub.
class TestableHub : public IOHomeControlComponent {
 public:
  /// Give the hub its radio the way setup() does: the hub is the radio's state listener, and the first loop() pass
  /// reports the state the radio starts in. The caller still owns the radio.
  void attach_radio(RadioDriver *radio) {
    this->radio_ = radio;
    radio->set_state_listener(this);
    this->radio_state_dirty_ = true;
  }

  /// Clear the failure a setup() that stops at the radio leaves behind, so the hub can run on a test radio.
  void lift_setup_failure() { this->failed_ = false; }

  using IOHomeControlComponent::RequestOptions;
  using IOHomeControlComponent::RequestResult;
  using IOHomeControlComponent::act_on_foreign_frame_;
  using IOHomeControlComponent::apply_device_reading_answer_;
  using IOHomeControlComponent::authenticate_request_;
  using IOHomeControlComponent::automation_lock_read_policy_;
  using IOHomeControlComponent::automation_lock_reads_ended_;
  using IOHomeControlComponent::background_radio_allowed_;
  using IOHomeControlComponent::begin_status_poll_tracking_;
  using IOHomeControlComponent::busy_;
  using IOHomeControlComponent::clear_favorite_position_;
  using IOHomeControlComponent::convert_legacy_preamble_bytes_;
  using IOHomeControlComponent::cover_operation_report_callbacks_;
  using IOHomeControlComponent::defer_background_poll_;
  using IOHomeControlComponent::device_reading_key;
  using IOHomeControlComponent::device_reading_poll_policy_;
  using IOHomeControlComponent::discover_and_pair_;
  using IOHomeControlComponent::exchange_and_record_;
  using IOHomeControlComponent::exchange_engine_;
  using IOHomeControlComponent::execute_device_command_;
  using IOHomeControlComponent::execute_request_and_update_;
  using IOHomeControlComponent::heater_controller_;
  using IOHomeControlComponent::hub_events_;
  using IOHomeControlComponent::idle_loop_;
  using IOHomeControlComponent::initialized_;
  using IOHomeControlComponent::key_extraction_;
  using IOHomeControlComponent::key_extraction_awaiting_reply_;
  using IOHomeControlComponent::last_pairing_end_ms_;
  using IOHomeControlComponent::listen_for_key_extraction_peer_;
  using IOHomeControlComponent::log_wifi_coexistence_hint_;
  using IOHomeControlComponent::make_heater_controller_hub_;
  using IOHomeControlComponent::management_actions_;
  using IOHomeControlComponent::maybe_fire_sender_event_;
  using IOHomeControlComponent::node_id_;
  using IOHomeControlComponent::note_stop_reached_;
  using IOHomeControlComponent::notify_device_update_;
  using IOHomeControlComponent::on_overheard_frame;
  using IOHomeControlComponent::oneway_key_adoption_;
  using IOHomeControlComponent::oneway_receiver_;
  using IOHomeControlComponent::oneway_transmitter_;
  using IOHomeControlComponent::op_queue_;
  using IOHomeControlComponent::pair_declared_device_;
  using IOHomeControlComponent::pairing_engine_;
  using IOHomeControlComponent::pairing_telemetry_;
  using IOHomeControlComponent::poll_policy_;
  using IOHomeControlComponent::process_pending_operation_;
  using IOHomeControlComponent::process_received_packet_;
  using IOHomeControlComponent::queue_automation_lock_read_;
  using IOHomeControlComponent::queue_discover_and_pair;
  using IOHomeControlComponent::radio_;
  using IOHomeControlComponent::radio_failure_reason_;
  using IOHomeControlComponent::radio_state_dirty_;
  using IOHomeControlComponent::read_priority_lock_;
  using IOHomeControlComponent::register_management_actions_;
  using IOHomeControlComponent::registry_;
  using IOHomeControlComponent::request_device_name_;
  using IOHomeControlComponent::request_device_reading_;
  using IOHomeControlComponent::request_device_status_;
  using IOHomeControlComponent::resolve_1w_target_devices_;
  using IOHomeControlComponent::schedule_status_poll_;
  using IOHomeControlComponent::select_and_construct_radio_;
  using IOHomeControlComponent::send_and_receive_;
  using IOHomeControlComponent::set_automation_lock_;
  using IOHomeControlComponent::set_device_position_;
  using IOHomeControlComponent::set_device_position_automatic_;
  using IOHomeControlComponent::set_device_tilt_;
  using IOHomeControlComponent::set_fan_position_;
  using IOHomeControlComponent::set_favorite_position_;
  using IOHomeControlComponent::set_lock_state_;
  using IOHomeControlComponent::set_switch_state_;
  using IOHomeControlComponent::settle_ended_status_tracking_;
  using IOHomeControlComponent::start_initialized_radio_;
  using IOHomeControlComponent::status_refresh_policy_;
  using IOHomeControlComponent::system_key_;
  using IOHomeControlComponent::transfer_reader_;
  using IOHomeControlComponent::transmit_frame_;
  using IOHomeControlComponent::try_execute_operation_;
  using IOHomeControlComponent::tuning_;
  using IOHomeControlComponent::update_device_status_;
  using IOHomeControlComponent::warn_if_blocking_over_;
  using IOHomeControlComponent::wifi_centre_hz;
  using IOHomeControlComponent::wifi_hint_done_;
#ifdef IOHOME_LR1121_FIRMWARE_UPDATE
  using IOHomeControlComponent::lr1121_firmware_update_;
  using IOHomeControlComponent::run_lr1121_boot_time_bootloader_read_;
  using IOHomeControlComponent::cache_lr1121_flash_verdict_;
#endif
};

/// Bring @p hub to the started state the tests drive: the node ID and system key set, @p radio attached and the hub
/// initialised. Node ID and key stay each file's own constants because they appear in the frames it expects.
inline void start_hub(TestableHub &hub, RadioDriver &radio, const uint8_t node_id[NODE_ID_SIZE],
                      const uint8_t key[AES_KEY_SIZE]) {
  std::memcpy(hub.node_id_, node_id, NODE_ID_SIZE);
  std::memcpy(hub.system_key_, key, AES_KEY_SIZE);
  hub.attach_radio(&radio);
  hub.initialized_ = true;
}

}  // namespace test
