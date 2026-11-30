#pragma once

/// @file hub_events.h
/// @brief The hub's one exit for an action result and a remote press.
/// @ingroup hioc_hub
///
/// The hub and ManagementActions emit an event kind with its fields once; every listener receives it. A listener
/// says which kinds it wants, so the sender builds the field map only when someone will use it. The Home Assistant
/// link (native_api_link.h) is the one listener today; a second one adds no sending place. The field names and the
/// builders of the maps are in hub_event_fields.h. Header-only: the exit is two loops over the listeners.

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace esphome {
namespace home_io_control {

/// What happened that a listener may want to hear about.
enum class HubEventKind : uint8_t {
  ACTION_RESULT,  ///< A management action finished (the result of ManagementActions::run()).
  SENDER_EVENT,   ///< A decoded 1W frame from an exposed sender (a remote button press or a sensor trigger).
};

/// The string fields of one event.
using HubEventFields = std::map<std::string, std::string>;

/// One row per event kind.
struct HubEventRow {
  HubEventKind kind;  ///< The kind this row describes.
  const char *name;   ///< The event's name in Home Assistant.
};

/// The event kinds and their Home Assistant event names, in `HubEventKind` order.
inline constexpr std::array<HubEventRow, 2> HUB_EVENT_ROWS{{
    {HubEventKind::ACTION_RESULT, "esphome.home_io_control_action_result"},
    {HubEventKind::SENDER_EVENT, "esphome.home_io_control_sender_event"},
}};

/// @brief The Home Assistant event name of a kind.
/// @param kind The event kind.
/// @return The name, e.g. "esphome.home_io_control_action_result".
constexpr const char *hub_event_name(HubEventKind kind) { return HUB_EVENT_ROWS[static_cast<size_t>(kind)].name; }

/// Receives the events a HubEvents emits.
/// @ingroup hioc_hub
class HubEventListener {
 public:
  virtual ~HubEventListener() = default;

  /// @brief Whether the listener would use an event of this kind right now.
  ///
  /// Asked before the fields are built and again before delivery, so a listener that cannot send (no client
  /// connected) costs the sender nothing.
  /// @param kind The event kind.
  [[nodiscard]] virtual bool wants(HubEventKind kind) const = 0;

  /// @brief Deliver one event. Called only when wants(kind) was true.
  /// @param kind The event kind.
  /// @param fields The event's fields (hub_event_fields.h).
  virtual void on_event(HubEventKind kind, const HubEventFields &fields) = 0;
};

/// @brief Fan-out of the hub's events to its listeners.
///
/// Holds non-owning pointers: a listener outlives the HubEvents it is added to, or is the owner's own member.
/// @ingroup hioc_hub
class HubEvents {
 public:
  HubEvents() = default;
  HubEvents(const HubEvents &) = delete;
  HubEvents &operator=(const HubEvents &) = delete;

  /// Add a listener; it receives every later event it wants.
  /// @param listener The listener; must outlive this object.
  void add_listener(HubEventListener &listener) { this->listeners_.push_back(&listener); }

  /// @brief Whether any listener wants an event of this kind now.
  /// @param kind The event kind.
  [[nodiscard]] bool wanted(HubEventKind kind) const {
    return std::ranges::any_of(this->listeners_,
                               [kind](const HubEventListener *listener) { return listener->wants(kind); });
  }

  /// @brief Send one event to every listener that wants it.
  /// @param kind The event kind.
  /// @param fields The event's fields (hub_event_fields.h).
  void emit(HubEventKind kind, const HubEventFields &fields) const {
    for (HubEventListener *listener : this->listeners_) {
      if (listener->wants(kind))
        listener->on_event(kind, fields);
    }
  }

 private:
  std::vector<HubEventListener *> listeners_;
};

}  // namespace home_io_control
}  // namespace esphome
