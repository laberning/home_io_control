#pragma once

/// @file heater_write_request.h
/// @brief What a heater entity asks the hub to write, and what the hub reports back (ADR 0141).
/// @ingroup hioc_hub
///
/// A heater entity does not run a radio exchange (ADR 0143). It describes the write as data,
/// HubHeatingPort::queue_heater_write() hands it to the hub's operation queue, and HeaterController::run_write()
/// performs it when the radio is free and reports step by step, with the ticket the queue gave and the origin the
/// entity passed. Pure data: no hub, no radio, no ESPHome.

#include "device_readings.h"
#include "device_heating.h"
#include "device_heating_profiles.h"
#include "device_heating_slots.h"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <variant>
#include <vector>

namespace esphome {
namespace home_io_control {

/// @brief When a step is sent.
enum class HeaterWriteCondition : uint8_t {
  ALWAYS,                     ///< Always.
  WATER_HEATER_TAKES_TARGET,  ///< Only if the water heater takes a target when the step comes up (see
                              ///< water_heater_takes_target()); judged by HeaterController::run_write() right before
                              ///< the step, so on what the earlier steps and their read-backs stored.
  PREVIOUS_STEP_ACCEPTED,     ///< Only if the device acknowledged the step before it, so a step that completes another
                              ///< (a boiler override's start after its target) never acts on a value that was lost.
};

/// @brief Whether two climate requests ask for the same field of the card.
/// @details A climate call has four fields: the mode, a custom preset, a standard preset and the target. Two requests
///          that ask for the same field write the same thing, whatever value they carry, so a newer one can take the
///          place of the device's last waiting write (OperationQueue::enqueue_heater_write()).
/// @param a One request.
/// @param b Another.
/// @return true when both are the same field.
[[nodiscard]] inline bool same_climate_field(const HeatingWriteRequest &a, const HeatingWriteRequest &b) {
  return a.kind == b.kind && (a.kind != HeatingWriteKind::PRESET ||
                              (a.preset == HeatingPresetId::CUSTOM) == (b.preset == HeatingPresetId::CUSTOM));
}

/// @brief One thing a heater write sets: a register of a heater, a value of a water heater, a field of a climate card,
/// or the two heating slots of a heat-pump water heater.
struct HeaterWriteStep {
  /// A register, a reading (of a zone), or what a climate entity's user asked for.
  using Target = std::variant<DeviceRegister, ReadingRef, HeatingWriteRequest, HeatingSlots>;
  /// What is written. A register goes through HeaterController::send_heating_command() and, with @ref read_back,
  /// is read again through HeaterController::read_heating_register(). A reading goes through
  /// HeaterController::write_value(), the one door for the values of a row with a write side (a water heater's, a towel
  /// dryer's durations; ADR 0110), which judges the row's guard, may send a duration register and an EXECUTE, and reads
  /// the row back itself. A climate request goes through HeaterController::run_write(): the controller reads what the
  /// heater runs where the request needs it, plans the write on what it then knows and sends it (ADR 0143); the step
  /// carries what the user asked for, never a plan. A custom preset's name is the profile's own entry, which lives as
  /// long as the firmware. Heating slots go through HeaterController::write_heating_slots(): eight bytes in one frame,
  /// read back with @ref read_back (ADR 0168); the step carries the slots, never a value.
  Target target;
  float value{0.0F};  ///< The value, in the units of the register or the reading; unused by a climate request.
  /// Read the register back once every step has been written, so the entity shows what the heater holds. Applies to a
  /// register step and to heating slots only; a reading step reads back by its row and a climate request by its plan. A
  /// write the heater did not acknowledge is not read back.
  bool read_back{false};
  /// When the step is sent. A step whose condition fails is not sent and is reported as
  /// HeaterWriteStepResult::NOT_SENT, and the steps after it go on.
  HeaterWriteCondition condition{HeaterWriteCondition::ALWAYS};

  /// @return true when @p other writes the same register, the same reading or the same field of a climate card.
  [[nodiscard]] bool same_target(const HeaterWriteStep &other) const {
    if (const auto *request = std::get_if<HeatingWriteRequest>(&this->target)) {
      const auto *other_request = std::get_if<HeatingWriteRequest>(&other.target);
      return other_request != nullptr && same_climate_field(*request, *other_request);
    }
    if (const auto *fn = std::get_if<DeviceRegister>(&this->target)) {
      const auto *other_fn = std::get_if<DeviceRegister>(&other.target);
      return other_fn != nullptr && *fn == *other_fn;
    }
    // Any two writes of the slots write the same register, whatever times they carry.
    if (std::holds_alternative<HeatingSlots>(this->target))
      return std::holds_alternative<HeatingSlots>(other.target);
    const auto *reading = std::get_if<ReadingRef>(&this->target);
    const auto *other_reading = std::get_if<ReadingRef>(&other.target);
    return reading != nullptr && other_reading != nullptr && *reading == *other_reading;
  }
};

/// @brief Who queued a heater write: an opaque token the queue and the controller carry and never look into.
/// @details The entity that queues a request passes an address of its own (HeaterWriteFollower uses its own); every
///          report of the request carries it back, so an entity takes the reports that are its own. It is only ever
///          compared, never dereferenced, and it needs no registration: nothing hands out or frees it, so a request
///          stays plain data. null names no one.
using HeaterWriteOrigin = const void *;

/// @brief The steps one entity call asks of one heater, in the order they are written.
struct HeaterWriteRequest {
  std::string device_id;               ///< The heater, as the hexadecimal node ID string.
  std::vector<HeaterWriteStep> steps;  ///< Written in this order; the read-backs follow the last, newest first.
  HeaterWriteOrigin origin{nullptr};   ///< Who queued the request; every report of it carries this back.

  /// @param reading A reading of a water heater written as a flag (away, boost).
  /// @return Whether the request sets the flag on (true) or off (false), by its last step that writes @p reading;
  ///         nullopt when no step writes it.
  [[nodiscard]] std::optional<bool> flag_written(DeviceReading reading) const {
    std::optional<bool> flag;
    for (const HeaterWriteStep &step : this->steps) {
      if (const auto *written = std::get_if<ReadingRef>(&step.target);
          written != nullptr && *written == ReadingRef(reading))
        flag = step.value != 0.0F;
    }
    return flag;
  }
};

/// @brief How one step ended.
enum class HeaterWriteStepResult : uint8_t {
  ACCEPTED,          ///< The heater acknowledged the write.
  NOT_ACKNOWLEDGED,  ///< The write went out and the heater did not acknowledge it. An entity that logs its writes names
                     ///< the value here.
  NOT_SENT,          ///< Nothing was sent: the device is not known to the hub, or the hub is not set up, or the step's
                     ///< condition failed, or a climate request planned no write, or the step's register or row
                     ///< refused the value (or the device does not take it), or the hub sent nothing (its guard
                     ///< rejected the device or the frame could not be built).
                     ///< The controller or the hub has logged why, once, so an entity logs nothing for it.
};

/// @brief How far a queued request has come, kept by the queue between the runs of a request that waits for the data
/// transport of its unit (ADR 0178).
struct HeaterWriteProgress {
  /// The results of the steps that are over, in order: the next run starts at the step after them. A request with a
  /// result here has run a step, so no newer request replaces it.
  std::vector<HeaterWriteStepResult> results;
  bool give_up{false};  ///< The wait is over: the next step is not sent, and nothing is asked again.
};

/// @brief How a run of a queued request ended.
enum class HeaterWriteRunEnd : uint8_t {
  DONE,       ///< Every step is over and HeaterWriteReportKind::DONE was reported.
  ASK_AGAIN,  ///< The unit's data transport was busy at a step that sent nothing: run again from that step later.
};

/// @brief What a HeaterWriteReport tells.
/// @details Every step is reported at two moments, whatever its kind: STEP when its write was accepted or not, and
///          STEP_OVER when nothing more happens for it, after its read-back. An entity uses the moments it needs.
enum class HeaterWriteReportKind : uint8_t {
  STEP,       ///< A step's write was accepted or not; HeaterWriteReport::step and ::result say which and how. Sent
              ///< at the moment of the acknowledgement, before any read-back of it, so a reading that arrives from then
              ///< on was taken after the acceptance (ADR 0179).
  STEP_OVER,  ///< A step is over: its read-back (a register's, a reading row's, a climate plan's) is done, or it has
              ///< none, or it was not sent. HeaterWriteReport::step and ::result are the same as in its STEP.
  DONE,       ///< Every step is over: the last report of a request that ran.
  DROPPED,    ///< The request never ran: a newer request that writes everything it writes replaced it in the queue. The
              ///< last report of that request.
};

/// @brief One report of a queued write, delivered to every subscriber; a subscriber keeps the reports of its origin.
struct HeaterWriteReport {
  uint32_t ticket{0};  ///< The ticket queue_heater_write() returned for the request (never 0 once the hub sets it).
  HeaterWriteOrigin origin{nullptr};  ///< The origin of the request (HeaterWriteRequest::origin).
  HeaterWriteReportKind kind{HeaterWriteReportKind::DONE};
  /// STEP and STEP_OVER only: the step this report is about, as the request had it: what was written
  /// (HeaterWriteStep::target) and its value, so a subscriber needs no copy of what it asked for.
  HeaterWriteStep step{};
  HeaterWriteStepResult result{HeaterWriteStepResult::ACCEPTED};  ///< STEP and STEP_OVER only.
  /// STEP and STEP_OVER of a climate step only: the plan the controller made for the request. It writes nothing
  /// (HeatingWritePlan::is_write()) for a step that was not sent.
  HeatingWritePlan plan{};
  /// STEP and STEP_OVER of a climate step only: the profile the plan was made with, the device record's
  /// (find_heating_profile()); a table that lives as long as the firmware. The plan's preset index points into its
  /// presets, so a card takes the command with this profile, never with another one.
  const HeatingProfile *profile{nullptr};
};

/// @brief Receives the reports of queued heater writes, from the main loop.
using HeaterWriteReportFn = std::function<void(const HeaterWriteReport &report)>;

}  // namespace home_io_control
}  // namespace esphome
