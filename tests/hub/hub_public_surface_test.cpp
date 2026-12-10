/// @file hub_public_surface_test.cpp
/// @brief The hub's direct operations (the ones that run an exchange at once) are not callable from outside the hub,
/// and the queued forms are (ADR 0143).
///
/// Each check asks, at compile time, whether a call is well-formed from a place that is not a member or a friend of the
/// hub: false for the hub class, true for a subclass that exposes the method with a `using` line. The subclass half
/// keeps a renamed or removed method from leaving a check that is false for the wrong reason: the `using` line then
/// no longer compiles. The list of every public method, classified, is in hub_public_surface_sync_test.cpp.

#include "hub_core.h"

#include "heater_controller.h"
#include "proto_frame.h"

#include <gtest/gtest.h>

#include <cstdint>
#include <string>

using namespace esphome::home_io_control;

namespace {

/// A hub subclass that exposes every direct operation, the way the tests' fixtures do. Never instantiated: the
/// checks below only ask whether a call compiles.
class ExposingHub : public IOHomeControlComponent {
 public:
  using IOHomeControlComponent::discover_and_pair_;
  using IOHomeControlComponent::exchange_recorded_;
  using IOHomeControlComponent::oneway_transmitter_;
  using IOHomeControlComponent::pair_declared_device_;
  using IOHomeControlComponent::pull_key_from_;
  using IOHomeControlComponent::read_priority_lock_;
  using IOHomeControlComponent::request_device_name_;
  using IOHomeControlComponent::request_device_reading_;
  using IOHomeControlComponent::request_device_status_;
  using IOHomeControlComponent::set_device_position_;
  using IOHomeControlComponent::set_device_position_and_tilt_;
  using IOHomeControlComponent::set_device_position_automatic_;
  using IOHomeControlComponent::set_device_tilt_;
  using IOHomeControlComponent::set_fan_position_;
  using IOHomeControlComponent::set_favorite_position_;
  using IOHomeControlComponent::set_light_position_;
  using IOHomeControlComponent::set_lock_state_;
  using IOHomeControlComponent::set_switch_state_;
};

/// Defines the concept @p name: whether the expression @p call is well-formed on a hub-like object `h`.
/// The arguments are the ones the hub's methods take, so one call fits every method.
#define HUB_CALL_CONCEPT(name, call) \
  template<typename Hub> \
  concept name = \
      requires(Hub &h, const std::string &id, uint8_t u8, bool flag, DeviceReading reading, const uint8_t *controller, \
               const IoFrame &request, IoFrame &response, CoverCommand cmd, DeviceRegister fn) { call; }

HUB_CALL_CONCEPT(CanSetDevicePosition, h.set_device_position_(id, u8));
HUB_CALL_CONCEPT(CanSetDevicePositionAutomatic, h.set_device_position_automatic_(id, u8));
HUB_CALL_CONCEPT(CanSetFavoritePosition, h.set_favorite_position_(id, u8));
HUB_CALL_CONCEPT(CanSetDeviceTilt, h.set_device_tilt_(id, u8));
HUB_CALL_CONCEPT(CanSetDevicePositionAndTilt, h.set_device_position_and_tilt_(id, u8, u8));
HUB_CALL_CONCEPT(CanSetLightPosition, h.set_light_position_(id, u8));
HUB_CALL_CONCEPT(CanSetFanPosition, h.set_fan_position_(id, u8));
HUB_CALL_CONCEPT(CanSetSwitchState, h.set_switch_state_(id, flag));
HUB_CALL_CONCEPT(CanSetLockState, h.set_lock_state_(id, flag));
HUB_CALL_CONCEPT(CanRequestDeviceStatus, h.request_device_status_(id));
HUB_CALL_CONCEPT(CanRequestDeviceReading, h.request_device_reading_(id, reading));
HUB_CALL_CONCEPT(CanRequestDeviceName, h.request_device_name_(id));
HUB_CALL_CONCEPT(CanReadPriorityLock, h.read_priority_lock_(id));
HUB_CALL_CONCEPT(CanDiscoverAndPair, h.discover_and_pair_());
HUB_CALL_CONCEPT(CanPairDeclaredDevice, h.pair_declared_device_(id));
HUB_CALL_CONCEPT(CanPullKeyFrom, h.pull_key_from_(controller));
HUB_CALL_CONCEPT(CanExchangeRecorded, h.exchange_recorded_(id, request, response));
HUB_CALL_CONCEPT(CanReachOneWayTransmitter, h.oneway_transmitter_);

// The two heating forwarders are gone from the hub: a heater register is written and read through the heater
// controller, which the hub does not hand out.
HUB_CALL_CONCEPT(CanSendHeatingCommand, h.send_heating_command(id, fn, 0.0F));
HUB_CALL_CONCEPT(CanReadHeatingRegister, h.read_heating_register(id, fn, nullptr, u8));

// The queued forms stay public.
HUB_CALL_CONCEPT(CanQueueSetDevicePosition, h.queue_set_device_position(id, u8));
HUB_CALL_CONCEPT(CanQueueDeviceCommand, h.queue_device_command(id, cmd));
HUB_CALL_CONCEPT(CanQueueSetDevicePositionAutomatic, h.queue_set_device_position_automatic(id, u8));
HUB_CALL_CONCEPT(CanQueueSetFavoritePosition, h.queue_set_favorite_position(id, u8));
HUB_CALL_CONCEPT(CanQueueClearFavoritePosition, h.queue_clear_favorite_position(id));
HUB_CALL_CONCEPT(CanQueueSetDeviceTilt, h.queue_set_device_tilt(id, u8));
HUB_CALL_CONCEPT(CanQueueSetDevicePositionAndTilt, h.queue_set_device_position_and_tilt(id, u8, u8));
HUB_CALL_CONCEPT(CanQueueSetLightPosition, h.queue_set_light_position(id, u8));
HUB_CALL_CONCEPT(CanQueueSetLightState, h.queue_set_light_state(id, flag));
HUB_CALL_CONCEPT(CanQueueSetFanPosition, h.queue_set_fan_position(id, u8));
HUB_CALL_CONCEPT(CanQueueSetSwitchState, h.queue_set_switch_state(id, flag));
HUB_CALL_CONCEPT(CanQueueSetLockState, h.queue_set_lock_state(id, flag));
HUB_CALL_CONCEPT(CanQueueRequestDeviceStatus, h.queue_request_device_status(id));
HUB_CALL_CONCEPT(CanQueueRequestDeviceReading, h.queue_request_device_reading(id));
HUB_CALL_CONCEPT(CanQueueRequestDeviceName, h.queue_request_device_name(id));
HUB_CALL_CONCEPT(CanQueueDiscoverAndPair, h.queue_discover_and_pair());

}  // namespace

TEST(HubPublicSurface, DirectOperationsAreNotCallableFromOutsideTheHubButAreOnASubclassThatExposesThem) {
  // Not callable on the hub class ...
  static_assert(!CanSetDevicePosition<IOHomeControlComponent>);
  static_assert(!CanSetDevicePositionAutomatic<IOHomeControlComponent>);
  static_assert(!CanSetFavoritePosition<IOHomeControlComponent>);
  static_assert(!CanSetDeviceTilt<IOHomeControlComponent>);
  static_assert(!CanSetDevicePositionAndTilt<IOHomeControlComponent>);
  static_assert(!CanSetLightPosition<IOHomeControlComponent>);
  static_assert(!CanSetFanPosition<IOHomeControlComponent>);
  static_assert(!CanSetSwitchState<IOHomeControlComponent>);
  static_assert(!CanSetLockState<IOHomeControlComponent>);
  static_assert(!CanRequestDeviceStatus<IOHomeControlComponent>);
  static_assert(!CanRequestDeviceReading<IOHomeControlComponent>);
  static_assert(!CanRequestDeviceName<IOHomeControlComponent>);
  static_assert(!CanReadPriorityLock<IOHomeControlComponent>);
  static_assert(!CanDiscoverAndPair<IOHomeControlComponent>);
  static_assert(!CanPairDeclaredDevice<IOHomeControlComponent>);
  static_assert(!CanPullKeyFrom<IOHomeControlComponent>);
  static_assert(!CanExchangeRecorded<IOHomeControlComponent>);
  static_assert(!CanReachOneWayTransmitter<IOHomeControlComponent>);

  // ... and callable on the subclass that exposes them, so each check above is false because of the access and for
  // no other reason (a renamed method fails here, or in the `using` line).
  static_assert(CanSetDevicePosition<ExposingHub>);
  static_assert(CanSetDevicePositionAutomatic<ExposingHub>);
  static_assert(CanSetFavoritePosition<ExposingHub>);
  static_assert(CanSetDeviceTilt<ExposingHub>);
  static_assert(CanSetDevicePositionAndTilt<ExposingHub>);
  static_assert(CanSetLightPosition<ExposingHub>);
  static_assert(CanSetFanPosition<ExposingHub>);
  static_assert(CanSetSwitchState<ExposingHub>);
  static_assert(CanSetLockState<ExposingHub>);
  static_assert(CanRequestDeviceStatus<ExposingHub>);
  static_assert(CanRequestDeviceReading<ExposingHub>);
  static_assert(CanRequestDeviceName<ExposingHub>);
  static_assert(CanReadPriorityLock<ExposingHub>);
  static_assert(CanDiscoverAndPair<ExposingHub>);
  static_assert(CanPairDeclaredDevice<ExposingHub>);
  static_assert(CanPullKeyFrom<ExposingHub>);
  static_assert(CanExchangeRecorded<ExposingHub>);
  static_assert(CanReachOneWayTransmitter<ExposingHub>);
  SUCCEED();
}

TEST(HubPublicSurface, TheHubHasNoHeatingForwarders) {
  static_assert(!CanSendHeatingCommand<IOHomeControlComponent>);
  static_assert(!CanReadHeatingRegister<IOHomeControlComponent>);
  // The same calls compile on the heater controller, so the two checks above are false because the hub has no such
  // method and not because the call is written wrong.
  static_assert(CanSendHeatingCommand<HeaterController>);
  static_assert(CanReadHeatingRegister<HeaterController>);
  SUCCEED();
}

TEST(HubPublicSurface, TheQueuedFormsStayCallableFromOutsideTheHub) {
  static_assert(CanQueueSetDevicePosition<IOHomeControlComponent>);
  static_assert(CanQueueDeviceCommand<IOHomeControlComponent>);
  static_assert(CanQueueSetDevicePositionAutomatic<IOHomeControlComponent>);
  static_assert(CanQueueSetFavoritePosition<IOHomeControlComponent>);
  static_assert(CanQueueClearFavoritePosition<IOHomeControlComponent>);
  static_assert(CanQueueSetDeviceTilt<IOHomeControlComponent>);
  static_assert(CanQueueSetDevicePositionAndTilt<IOHomeControlComponent>);
  static_assert(CanQueueSetLightPosition<IOHomeControlComponent>);
  static_assert(CanQueueSetLightState<IOHomeControlComponent>);
  static_assert(CanQueueSetFanPosition<IOHomeControlComponent>);
  static_assert(CanQueueSetSwitchState<IOHomeControlComponent>);
  static_assert(CanQueueSetLockState<IOHomeControlComponent>);
  static_assert(CanQueueRequestDeviceStatus<IOHomeControlComponent>);
  static_assert(CanQueueRequestDeviceReading<IOHomeControlComponent>);
  static_assert(CanQueueRequestDeviceName<IOHomeControlComponent>);
  static_assert(CanQueueDiscoverAndPair<IOHomeControlComponent>);
  SUCCEED();
}
