#pragma once

/// @file recording_trigger_action.h
/// @brief An automation action that records the arguments of the trigger it runs from, for tests of the hub's triggers.

#include "hub_event_fields.h"
#include "hub_events.h"

#include "esphome/core/automation.h"

#include <string>
#include <vector>

namespace test {

/// Records what a trigger hands to its automation: the map `data` and every string or boolean variable as text, in
/// the order of the trigger's arguments.
template<typename... Ts> class RecordingAction : public esphome::Action<Ts...> {
 public:
  void play(const Ts &...x) override { (this->record_(x), ...); }

  esphome::home_io_control::HubEventFields data;  ///< The map the trigger handed over.
  std::vector<std::string> variables;             ///< The named variables, as text ("true"/"false" for a boolean).

 private:
  void record_(const esphome::home_io_control::HubEventFields &fields) { this->data = fields; }
  void record_(const std::string &text) { this->variables.push_back(text); }
  void record_(bool flag) { this->variables.push_back(esphome::home_io_control::detail::event_bool(flag)); }
};

/// An Automation on a trigger with a RecordingAction in it, the way generated code wires a trigger.
template<typename... Ts> class RecordedTrigger {
 public:
  explicit RecordedTrigger(esphome::Trigger<Ts...> &trigger) : automation_(&trigger) {
    this->automation_.add_action(&this->action);
  }

  RecordingAction<Ts...> action;

 private:
  esphome::Automation<Ts...> automation_;
};

// The arguments of a trigger class are deduced from its `Trigger<Ts...>` base.
template<typename... Ts> RecordedTrigger(esphome::Trigger<Ts...> &) -> RecordedTrigger<Ts...>;

}  // namespace test
