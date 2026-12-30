#pragma once

/// @file device_reading_poller_fixture.h
/// @brief Test double for the hub side of DeviceReadingPoller: a real registry and poll policy, recording fakes for
/// the injected calls and a mock radio that is never driven.
/// @ingroup hioc_hub
///
/// DeviceReadingPollerFixture owns a DeviceRegistry, a PeriodicPollPolicy and one DeviceReadingPoller, and wires the
/// poller's injected hub calls to itself:
///   - `exchange` records the request and answers with the next scripted result and reply (`script`), else with
///     `default_result`; nothing is transmitted.
///   - `queue_status_request` records the device.
///   - `queue_transfer_read` records the read and keeps its completion (`transfer_done`), so a test ends the read
///     when it chooses.
/// A test needs neither a hub object nor a radio exchange.

#include "reading_poller.h"
#include "device_registry.h"
#include "hub_exchange.h"
#include "periodic_poll_policy.h"
#include "proto_commands.h"
#include "device_readings.h"
#include "proto_frame.h"

#include "stubs/radio_test_common.h"
#include "test_helpers.h"

#include <cstdint>
#include <deque>
#include <functional>
#include <string>
#include <utility>
#include <vector>

namespace device_reading_poller_test {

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

/// One call of the injected `queue_transfer_read`.
struct RecordedTransferRead {
  std::string device_id;
  size_t recipe_index;
  uint16_t offset;
  uint32_t quiet_ms;  ///< The quiet time after a foreign frame the read asks for.
};

/// Hub-free host for a DeviceReadingPoller; see the file comment.
class DeviceReadingPollerFixture {
 public:
  static constexpr const char *DEVICE_ID = "ABC123";
  static constexpr uint8_t DEVICE_NODE_ID[NODE_ID_SIZE] = {0xAB, 0xC1, 0x23};

  DeviceReadingPollerFixture() : poller(node_id, &initialized, &radio_pointer, registry, policy, make_hub()) {}

  DeviceReadingPollerFixture(const DeviceReadingPollerFixture &) = delete;
  DeviceReadingPollerFixture &operator=(const DeviceReadingPollerFixture &) = delete;

  /// Register "ABC123" as a roller shutter, a kind that can have the rain, sun and battery readings.
  /// @return The stored record.
  IoDevice *add_cover() {
    DeviceConfig config;
    config.type = DeviceType::ROLLER_SHUTTER;
    registry.add(DEVICE_ID, config);
    return registry.get(DEVICE_ID);
  }

  /// Script the end of the next exchange: each call to `exchange` takes the front of the list.
  void answer_with(RequestResult result, const IoFrame &reply = IoFrame{}) { script.push_back({result, reply}); }

  /// Script a limitation reply of the device to the next exchange.
  void answer_with_limitation(uint16_t value_raw) {
    answer_with(RequestResult::REPLY, test::make_limitation_reply(node_id, DEVICE_NODE_ID, value_raw));
  }

  /// Script an error reply of the device to the next exchange.
  void answer_with_error(uint8_t result_code) {
    IoFrame error{};
    init_frame(error, true, false, true, false);
    set_dst(error, node_id);
    set_src(error, DEVICE_NODE_ID);
    set_cmd(error, CMD_ERROR_RESP, &result_code, 1);
    answer_with(RequestResult::ERROR_REPLY, error);
  }

  uint8_t node_id[NODE_ID_SIZE] = {0xC0, 0xFF, 0xEE};
  bool initialized{true};
  MockRadio radio;
  RadioDriver *radio_pointer{&radio};
  DeviceRegistry registry;
  PeriodicPollPolicy policy;
  DeviceReadingPoller poller;

  /// What `exchange` answers once `script` is empty.
  RequestResult default_result{RequestResult::FAILED};
  std::deque<ScriptedExchange> script;
  std::vector<RecordedExchange> exchanges;
  std::vector<std::string> status_requests;  ///< The `queue_status_request` calls: the device.
  std::vector<RecordedTransferRead> transfer_reads;
  TransferReadDone transfer_done;  ///< The completion of the last `queue_transfer_read`.

 private:
  DeviceReadingPollerHub make_hub() {
    DeviceReadingPollerHub hub;
    hub.exchange = [this](const std::string &device_id, const IoFrame &request, IoFrame &response, uint8_t max_tries) {
      exchanges.push_back({device_id, request, max_tries});
      if (script.empty())
        return default_result;
      const ScriptedExchange scripted = script.front();
      script.pop_front();
      response = scripted.reply;
      return scripted.result;
    };
    hub.queue_status_request = [this](const std::string &device_id) { status_requests.push_back(device_id); };
    hub.queue_transfer_read = [this](const std::string &device_id, size_t recipe_index, uint16_t offset,
                                     TransferReadDone done, uint32_t quiet_ms) {
      transfer_reads.push_back({device_id, recipe_index, offset, quiet_ms});
      transfer_done = std::move(done);
    };
    return hub;
  }
};

}  // namespace device_reading_poller_test
