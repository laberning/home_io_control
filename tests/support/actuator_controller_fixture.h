#pragma once

/// @file actuator_controller_fixture.h
/// @brief Test double for the hub side of ActuatorController: a real registry and poll policy, recording fakes for
/// the injected calls and no radio.
/// @ingroup hioc_hub
///
/// ActuatorControllerFixture owns a DeviceRegistry, a StatusPollPolicy and one ActuatorController, and wires the
/// controller's injected hub calls to itself:
///   - `exchange_and_update` records the request and answers with the next scripted CommandAnswer (`answers`), else
///   with
///     `default_answer`; nothing is transmitted and no reply is decoded.
///   - `begin_status_poll_tracking` records the call and opens the real StatusPollPolicy window, as the hub does.
///   - `arm_confirmation_poll` records the call.
///   - `poll_backoff` records the call and moves the real StatusPollPolicy onto its retry ladder, as the hub does.
///   - `automatic_move_answered` records the answer.
/// A test needs neither a hub object nor a radio.

#include "actuator_controller.h"
#include "device_registry.h"
#include "proto_commands.h"
#include "proto_frame.h"
#include "status_poll_policy.h"
#include "tuning_config.h"

#include "test_helpers.h"

#include <cstdint>
#include <deque>
#include <string>
#include <utility>
#include <vector>

namespace actuator_controller_test {

using namespace esphome::home_io_control;

/// One call of the injected `exchange_and_update`.
struct RecordedExchange {
  std::string device_id;
  IoFrame request;
  bool warn_on_no_response;
  uint32_t retry_after_fail_ms;
  decisions::AttemptRequest attempts;
  bool wants_reply;  ///< The caller passed a place for the reply.
};

/// One call of the injected `arm_confirmation_poll`.
struct RecordedConfirmationPoll {
  std::string device_id;
  bool for_stop;
};

/// Hub-free host for an ActuatorController; see the file comment.
class ActuatorControllerFixture {
 public:
  ActuatorControllerFixture() : controller(node_id, &initialized, registry, poll_policy, tuning, make_hub()) {}

  ActuatorControllerFixture(const ActuatorControllerFixture &) = delete;
  ActuatorControllerFixture &operator=(const ActuatorControllerFixture &) = delete;

  /// Register "ABC123" of the given kind, as the INFO2 path resolves it.
  /// @return The stored record.
  IoDevice *add_device_of_kind(DeviceType type = DeviceType::ROLLER_SHUTTER, uint8_t subtype = 0) {
    registry.add("ABC123", DeviceConfig{});
    IoDevice *dev = registry.get("ABC123");
    if (dev != nullptr)
      test::set_kind(*dev, type, subtype);
    return dev;
  }

  /// Script the end of the next exchange(s): each call to `exchange_and_update` takes the front of the list.
  void answer_with(std::initializer_list<CommandAnswer::Kind> kinds) {
    for (const CommandAnswer::Kind kind : kinds)
      answers.push_back(CommandAnswer{kind});
  }

  uint8_t node_id[NODE_ID_SIZE] = {0xC0, 0xFF, 0xEE};
  bool initialized{true};
  TuningConfig tuning{};
  DeviceRegistry registry;
  StatusPollPolicy poll_policy;
  ActuatorController controller;

  /// What `exchange_and_update` answers once `answers` is empty.
  CommandAnswer default_answer{CommandAnswer::Kind::TAKEN};
  std::deque<CommandAnswer> answers;
  std::vector<RecordedExchange> exchanges;
  std::vector<std::pair<std::string, uint32_t>> tracking_opened;  ///< `begin_status_poll_tracking`: device and delay.
  std::vector<RecordedConfirmationPoll> confirmation_polls;
  std::vector<std::string> backoffs;  ///< The `poll_backoff` calls: the device.
  std::vector<std::pair<std::string, CommandAnswer>> automatic_answers;

 private:
  ActuatorControllerHub make_hub() {
    ActuatorControllerHub hub;
    hub.exchange_and_update = [this](const std::string &device_id, const IoFrame &request, bool warn_on_no_response,
                                     uint32_t retry_after_fail_ms, const decisions::AttemptRequest &attempts,
                                     IoFrame *reply_out) {
      exchanges.push_back(
          {device_id, request, warn_on_no_response, retry_after_fail_ms, attempts, reply_out != nullptr});
      if (answers.empty())
        return default_answer;
      const CommandAnswer answer = answers.front();
      answers.pop_front();
      return answer;
    };
    hub.begin_status_poll_tracking = [this](const std::string &device_id, uint32_t initial_delay_ms) {
      tracking_opened.emplace_back(device_id, initial_delay_ms);
      poll_policy.begin_tracking(device_id, initial_delay_ms, esphome::millis());
    };
    hub.arm_confirmation_poll = [this](const std::string &device_id, bool for_stop) {
      confirmation_polls.push_back({device_id, for_stop});
    };
    hub.poll_backoff = [this](const std::string &device_id) {
      backoffs.push_back(device_id);
      poll_policy.on_exchange_failed(device_id, false, esphome::millis(), false);
    };
    hub.automatic_move_answered = [this](const std::string &device_id, const CommandAnswer &answer) {
      automatic_answers.emplace_back(device_id, answer);
    };
    return hub;
  }
};

}  // namespace actuator_controller_test
