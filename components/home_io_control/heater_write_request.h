#pragma once

/// @file heater_write_request.h
/// @brief What a heater entity asks the hub to write, and what the hub reports back (ADR 0141).
/// @ingroup hioc_hub
///
/// A heater entity does not run a radio exchange. It describes the write as data, HubHeatingPort::queue_heater_write()
/// hands it to the hub's operation queue, and HeaterController::run_write() performs it when the radio is free and
/// reports step by step, by the ticket the queue gave. Pure data: no hub, no radio, no ESPHome.

#include "proto_device_readings.h"
#include "proto_heating.h"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <variant>
#include <vector>

namespace esphome {
namespace home_io_control {

/// @brief One thing a heater write sets: a register of a heater, or a value of a water heater.
struct HeaterWriteStep {
  /// What is written. A register goes through HeaterController::send_heating_command() and, with @ref read_back,
  /// is read again through HeaterController::read_heating_register(). A reading goes through
  /// HeaterController::write_value(), the one door for a water heater's values (ADR 0110), which judges the row's
  /// guard, may send a duration register and an EXECUTE, and reads the row back itself.
  std::variant<DeviceRegister, DeviceReading> target;
  float value{0.0F};  ///< The value, in the units of the register or the reading.
  /// Read the register back once every step has been written, so the entity shows what the heater holds. Applies to a
  /// register step only; a reading step reads back by its row. A write the heater did not acknowledge is not read back.
  bool read_back{false};

  /// @return true when @p other writes the same register or the same reading.
  [[nodiscard]] bool same_target(const HeaterWriteStep &other) const { return this->target == other.target; }
};

/// @brief The steps one entity call asks of one heater, in the order they are written.
struct HeaterWriteRequest {
  std::string device_id;               ///< The heater, as the hexadecimal node ID string.
  std::vector<HeaterWriteStep> steps;  ///< Written in this order; the read-backs follow the last, newest first.
};

/// @brief How one step ended.
enum class HeaterWriteStepResult : uint8_t {
  ACCEPTED,          ///< The heater acknowledged the write.
  NOT_ACKNOWLEDGED,  ///< The write went out (or was refused by a rule of its row) and the heater did not acknowledge
                     ///< it.
  NOT_SENT,          ///< Nothing was sent: the device is not known to the hub, or the hub is not set up.
};

/// @brief What a HeaterWriteReport tells.
enum class HeaterWriteReportKind : uint8_t {
  STEP,     ///< One step ended; HeaterWriteReport::step and ::result say which and how.
  DONE,     ///< Every step ended and every read-back is done: the last report of a request that ran.
  DROPPED,  ///< The request never ran: a newer request for the same registers or readings replaced it in the queue.
            ///< The last report of that request.
};

/// @brief One report of a queued write, delivered to every subscriber; a subscriber keeps the reports of its ticket.
struct HeaterWriteReport {
  uint32_t ticket{0};  ///< The ticket queue_heater_write() returned for the request (never 0 once the hub sets it).
  HeaterWriteReportKind kind{HeaterWriteReportKind::DONE};
  size_t step{0};                                                 ///< STEP only: index into HeaterWriteRequest::steps.
  HeaterWriteStepResult result{HeaterWriteStepResult::ACCEPTED};  ///< STEP only.
};

/// @brief Receives the reports of queued heater writes, from the main loop.
using HeaterWriteReportFn = std::function<void(const HeaterWriteReport &report)>;

}  // namespace home_io_control
}  // namespace esphome
