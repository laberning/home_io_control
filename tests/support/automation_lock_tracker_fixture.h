#pragma once

/// @file automation_lock_tracker_fixture.h
/// @brief Test double for the hub side of AutomationLockTracker: a real registry and poll policy, a recording fake for
/// the injected exchange and a mock radio that is never driven.
/// @ingroup hioc_hub
///
/// AutomationLockTrackerFixture owns a DeviceRegistry, a PeriodicPollPolicy and one AutomationLockTracker, and wires
/// the tracker's injected hub call to itself: `exchange` records the request and answers with the next scripted result
/// and reply (`script`), else with `default_result`; nothing is transmitted. A test needs neither a hub object nor a
/// radio exchange.

#include "automation_lock_tracker.h"
#include "device_registry.h"
#include "hub_exchange.h"
#include "periodic_poll_policy.h"
#include "proto_commands.h"
#include "proto_constants.h"
#include "proto_frame.h"

#include "stubs/radio_test_common.h"
#include "test_helpers.h"

#include <cstdint>
#include <deque>
#include <string>
#include <vector>

namespace automation_lock_tracker_test {

using namespace esphome::home_io_control;

/// One call of the injected `exchange`.
struct RecordedExchange {
  std::string device_id;
  IoFrame request;
  uint8_t max_tries;
};

/// One scripted end of an exchange: how it ended and the reply frame that goes with it.
struct ScriptedExchange {
  RequestResult result;
  IoFrame reply{};
};

/// Hub-free host for an AutomationLockTracker; see the file comment.
class AutomationLockTrackerFixture {
 public:
  static constexpr const char *DEVICE_ID = "ABC123";
  static constexpr uint8_t DEVICE_NODE_ID[NODE_ID_SIZE] = {0xAB, 0xC1, 0x23};

  AutomationLockTrackerFixture() : tracker(node_id, &initialized, &radio_pointer, registry, policy, make_hub()) {}

  AutomationLockTrackerFixture(const AutomationLockTrackerFixture &) = delete;
  AutomationLockTrackerFixture &operator=(const AutomationLockTrackerFixture &) = delete;

  /// Register "ABC123" as a roller shutter that does or does not declare `automation_lock: true`.
  /// @return The stored record.
  IoDevice *add_cover(bool opted_in = true) {
    DeviceConfig config;
    config.type = DeviceType::ROLLER_SHUTTER;
    config.automation_lock_read = opted_in;
    registry.add(DEVICE_ID, config);
    return registry.get(DEVICE_ID);
  }

  /// Script the end of the next exchange: each call to `exchange` takes the front of the list.
  void answer_with(RequestResult result, const IoFrame &reply = IoFrame{}) { script.push_back({result, reply}); }

  /// Script the answer of a device that holds a lock at the level asked (CMD_PRIORITY_LEVEL_RESP with data).
  void answer_locked() {
    answer_with(RequestResult::REPLY,
                test::make_device_reply(node_id, CMD_PRIORITY_LEVEL_RESP, {0x05, 0xFF, 0x01}, DEVICE_NODE_ID));
  }

  /// Script an error reply of the device (`FE <code>`) to the next exchange.
  void answer_with_error(uint8_t result_code) {
    answer_with(RequestResult::ERROR_REPLY,
                test::make_device_reply(node_id, CMD_ERROR_RESP, {result_code}, DEVICE_NODE_ID));
  }

  /// Script the answer of a device with no lock at the level asked (`FE 05`).
  void answer_free() { answer_with_error(RESULT_CODE_0_STATE_DONE); }

  /// Script a read the device leaves unanswered.
  void answer_with_silence() { answer_with(RequestResult::FAILED); }

  /// Let the schedule hand out the cover's next read and run it, the way the hub's loop and queue do: the manual
  /// clock moves to the due time, the policy pops the device and the tracker reads.
  void run_due_read() {
    const uint32_t due = policy.get_next_poll(DEVICE_ID);
    const auto wait = static_cast<int32_t>(due - esphome::millis());
    if (wait > 0)
      esphome::test_clock::advance_ms(static_cast<uint32_t>(wait));
    static_cast<void>(policy.pop_due_device(esphome::millis(), 0));  // the hub's loop takes it from the schedule
    tracker.read(DEVICE_ID);
  }

  uint8_t node_id[NODE_ID_SIZE] = {0xC0, 0xFF, 0xEE};
  bool initialized{true};
  MockRadio radio;
  RadioDriver *radio_pointer{&radio};
  DeviceRegistry registry;
  PeriodicPollPolicy policy;
  AutomationLockTracker tracker;

  /// What `exchange` answers once `script` is empty.
  RequestResult default_result{RequestResult::FAILED};
  std::deque<ScriptedExchange> script;
  std::vector<RecordedExchange> exchanges;

 private:
  AutomationLockTrackerHub make_hub() {
    AutomationLockTrackerHub hub;
    hub.exchange = [this](const std::string &device_id, const IoFrame &request, IoFrame &response, uint8_t max_tries) {
      exchanges.push_back({device_id, request, max_tries});
      if (script.empty())
        return default_result;
      const ScriptedExchange scripted = script.front();
      script.pop_front();
      response = scripted.reply;
      return scripted.result;
    };
    return hub;
  }
};

}  // namespace automation_lock_tracker_test
