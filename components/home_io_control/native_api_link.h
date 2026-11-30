#pragma once

/// @file native_api_link.h
/// @brief The hub's one link to Home Assistant's native API, and the only code that names it.
/// @ingroup hioc_hub
///
/// NativeApiLink offers the action table of ManagementActions to Home Assistant, each row as an action whose call is
/// ManagementActions::run(), and listens on HubEvents, sending an event while a client is connected. It takes both by
/// reference and never includes the hub. The ESPHome API headers are included in native_api_link.cpp alone, behind
/// `USE_API`, which the component's code generation defines when `api:` is in the configuration (ADR 0137); without
/// it the link is empty: available() is false, nothing is registered and no event is wanted. `make include-graph`
/// keeps every other file away from the API.

#include "hub_events.h"
#include "management_actions.h"

namespace esphome {
namespace home_io_control {

/// @brief Connects ManagementActions and HubEvents to Home Assistant through ESPHome's native API.
/// @ingroup hioc_hub
class NativeApiLink : public HubEventListener {
 public:
  /// @brief Listen on `events` from construction on.
  /// @param actions The action table to offer; must outlive the link.
  /// @param events The hub's event exit; must outlive the link.
  NativeApiLink(ManagementActions &actions, HubEvents &events);

  NativeApiLink(const NativeApiLink &) = delete;
  NativeApiLink &operator=(const NativeApiLink &) = delete;

  /// @brief Whether this build has the native API at all.
  /// @return false in a build without `api:`.
  [[nodiscard]] static bool available();

  /// @brief Register every row of the action table with Home Assistant; a probe row only with `diagnostic_probes:
  /// true`.
  ///
  /// Called once from the hub's setup(). In a build without the native API it logs once that the Home Assistant
  /// actions and events are not available and registers nothing.
  void register_actions();

  /// @copydoc HubEventListener::wants
  /// @details True while a client is connected to the native API server.
  [[nodiscard]] bool wants(HubEventKind kind) const override;

  /// @copydoc HubEventListener::on_event
  /// @details Sends the event to Home Assistant under the kind's name (hub_event_name()).
  void on_event(HubEventKind kind, const HubEventFields &fields) override;

 private:
  ManagementActions &actions_;
};

}  // namespace home_io_control
}  // namespace esphome
