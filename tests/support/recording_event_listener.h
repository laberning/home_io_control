/// @file
/// @brief A HubEventListener that records what it receives, for tests of the hub's event exit.
#pragma once

#include "hub_events.h"

#include <utility>
#include <vector>

namespace test {

/// Records every event it is delivered; `accepting` switches whether it wants any (a listener that cannot send).
class RecordingEventListener : public esphome::home_io_control::HubEventListener {
 public:
  /// One delivered event.
  struct Received {
    esphome::home_io_control::HubEventKind kind;      ///< The event kind.
    esphome::home_io_control::HubEventFields fields;  ///< The event's fields.
  };

  [[nodiscard]] bool wants(esphome::home_io_control::HubEventKind /*kind*/) const override { return this->accepting; }

  void on_event(esphome::home_io_control::HubEventKind kind,
                const esphome::home_io_control::HubEventFields &fields) override {
    this->received.push_back({kind, fields});
  }

  /// @return How many delivered events were of `kind`.
  [[nodiscard]] size_t count(esphome::home_io_control::HubEventKind kind) const {
    size_t n = 0;
    for (const auto &event : this->received)
      n += event.kind == kind ? 1 : 0;
    return n;
  }

  bool accepting{true};            ///< What wants() answers for every kind.
  std::vector<Received> received;  ///< The events delivered, in order.
};

}  // namespace test
