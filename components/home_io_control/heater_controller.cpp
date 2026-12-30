/// @file heater_controller.cpp
/// @brief Heating and hot water: the register heater's writes and reads, the water heater's reads and writes.
/// @ingroup hioc_hub
///
/// See heater_controller.h. The decoding of a heater's status answer is in heater_controller_status.cpp.

#include "heater_controller.h"

#include "entity_helpers.h"
#include "decisions_attempts.h"
#include "decisions_clock.h"
#include "decisions_registers.h"
#include "decisions_status.h"
#include "decisions_transport.h"
#include "device_products.h"
#include "log_frame.h"
#include "proto_commands.h"
#include "proto_constants.h"
#include "proto_device_kinds.h"
#include "device_readings.h"
#include "device_types.h"
#include "device_dhw.h"
#include "device_heater_clock.h"
#include "device_heating.h"
#include "device_heating_profiles.h"
#include "device_heating_slots.h"
#include "proto_private_registers.h"
#include "proto_timing.h"
#include "status_poll_policy.h"
#include "transfer_write_session.h"

#include "esphome/core/application.h"
#include "esphome/core/hal.h"
#include "esphome/core/log.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <iterator>
#include <optional>
#include <ranges>
#include <span>
#include <tuple>
#include <string>
#include <utility>
#include <variant>
#include <vector>

namespace esphome {
namespace home_io_control {

namespace {

/// Log what a water heater register read stored: the duration registers at DEBUG, the brand letter once.
/// @param first_value True when no reading of the register held a value before this read.
void log_dhw_reading(const std::string &device_id, DeviceRegister fn, float value, bool first_value) {
  switch (fn) {
    case DeviceRegister::DHW_BOOST_DURATION:
    case DeviceRegister::DHW_AWAY_DURATION:
      // Kept and logged; the state is FP16 (ADR 0081).
      ESP_LOGD(detail::TAG, "Device %s: hot water %s duration %u", device_id.c_str(),
               fn == DeviceRegister::DHW_BOOST_DURATION ? "boost" : "away", static_cast<unsigned>(value));
      break;
    case DeviceRegister::DHW_BRAND:
      if (first_value) {
        // One letter per brand; logged once so a field report says which make answered.
        const auto byte = static_cast<uint8_t>(value);
        const char letter = (byte >= ' ' && byte <= '~') ? static_cast<char>(byte) : '?';
        ESP_LOGI(detail::TAG, "Device %s reports hot water brand '%c' (0x%02X)", device_id.c_str(), letter,
                 static_cast<unsigned>(byte));
      }
      break;
    default:
      break;
  }
}

/// @brief Log why a climate request became no write, where the reason is the user's to fix (no setpoint, no target
/// temperature for heat, a target outside the range) or the heater's silence caused it (an unanswered read of the
/// programme state, the temperature in force or the period); the other refusals are silent.
/// @param device_id Target device ID.
/// @param refusal The plan's refusal.
/// @param facts What the plan was made from; its range is the one a target outside of it is reported against.
void log_unwritten_heating_request(const std::string &device_id, HeatingRefusal refusal,
                                   const HeatingDeviceFacts &facts) {
  switch (refusal) {
    case HeatingRefusal::NO_SETPOINT:
      ESP_LOGW(detail::TAG, "Device %s has no adjustable setpoint; the request is ignored", device_id.c_str());
      break;
    case HeatingRefusal::NO_TARGET:
      ESP_LOGW(detail::TAG, "Device %s: no target temperature known yet, set one before selecting heat",
               device_id.c_str());
      break;
    case HeatingRefusal::PROGRAMME_STATE_UNANSWERED:
      ESP_LOGW(detail::TAG,
               "Device %s did not answer the read of its mode or timed run: the target is not written (a write "
               "now could change the programme's comfort temperature)",
               device_id.c_str());
      break;
    case HeatingRefusal::IN_FORCE_UNKNOWN:
      ESP_LOGW(detail::TAG,
               "Device %s did not answer the read of its temperature in force: the target is not written (a write "
               "now could change the programme's comfort temperature)",
               device_id.c_str());
      break;
    case HeatingRefusal::PERIOD_UNKNOWN:
      ESP_LOGW(detail::TAG,
               "Device %s did not report whether its program is in a comfort or an eco period: the target is not "
               "written (the override would be ignored in a comfort period, a comfort write would change the "
               "program in an eco period)",
               device_id.c_str());
      break;
    case HeatingRefusal::OUT_OF_RANGE:
      ESP_LOGW(detail::TAG,
               "Device %s: the target is outside the heater's temperature range (%.1f to %.1f C); it is not sent",
               device_id.c_str(), static_cast<double>(facts.range_min_c), static_cast<double>(facts.range_max_c));
      break;
    case HeatingRefusal::NO_MATCH:     // the request names nothing this profile offers: nothing to say
    case HeatingRefusal::UNENCODABLE:  // the setpoint is dropped silently, as the card keeps its value
    case HeatingRefusal::NONE:
      break;
  }
}

/// Log the one WARN of a clock write that did not hold (ADR 0144).
/// @param device_id Target device ID.
/// @param before The heater's clock as it was read before the write.
/// @param wrote The time the write carried.
/// @param reason What went wrong, for the log.
void log_clock_write_failed(const std::string &device_id, const DecodedHeaterClock &before, const HeaterClock &wrote,
                            const char *reason) {
  ESP_LOGW(detail::TAG,
           "Device %s: setting its clock did not hold (%s): it read %s and the hub wrote %s. No further clock write "
           "to this device until the next boot",
           device_id.c_str(), reason, format_heater_clock(before.clock).c_str(), format_heater_clock(wrote).c_str());
}

/// @brief Whether a step is over only after a read-back that run_write() does at the end: a register step or a heating
/// slots step marked for one, whose write the heater acknowledged.
bool step_is_read_back(const HeaterWriteStep &step, HeaterWriteStepResult result) {
  return (std::holds_alternative<DeviceRegister>(step.target) || std::holds_alternative<HeatingSlots>(step.target)) &&
         step.read_back && result == HeaterWriteStepResult::ACCEPTED;
}

/// @brief The one warning of a step that is given up after TRANSFER_COMMAND_WAIT_MS.
void log_write_given_up(const std::string &device_id, const HeaterWriteStep &step) {
  std::string what = "a write";
  if (const auto *reading = std::get_if<ReadingRef>(&step.target)) {
    if (const DeviceReadingRow *row = find_device_reading(reading->reading))
      what = reading_label(*row, reading->zone);
  }
  ESP_LOGW(detail::TAG, "Device %s: %s not sent: its data transport stayed busy for %" PRIu32 " s", device_id.c_str(),
           what.c_str(), TRANSFER_COMMAND_WAIT_MS / 1000);
}

}  // namespace

HeaterController::HeaterController(const uint8_t *node_id, const bool *initialized, RadioDriver *const *radio,
                                   DeviceRegistry &registry, StatusPollPolicy &poll_policy, ExchangeEngine &engine,
                                   HeaterControllerHub hub)
    : node_id_(node_id),
      initialized_(initialized),
      radio_(radio),
      registry_(registry),
      policy_(poll_policy),
      engine_(engine),
      hub_(std::move(hub)) {}

// === Register heater ===

HeaterWriteStepResult HeaterController::set_heating_level(const std::string &device_id, uint8_t level) {
  // The same funnel as the other execute-family operations: gate, frame, exchange, and a settle poll
  // that reads the level back.
  return this->hub_.execute(
      device_id, "heating level", [](const IoDevice &d) { return device_uses_heating_levels(d.type, d.subtype); },
      "heating-level climate device",
      [this, level](IoFrame &request, const IoDevice &d) {
        return create_execute_heating_level(request, this->node_id_, d.node_id, d.low_power, level);
      },
      HeaterExecuteKind::WITH_ROLLBACK);
}

HeaterWriteStepResult HeaterController::set_heating_temperature(const std::string &device_id, uint16_t main_parameter,
                                                                const HeatingFp &fp) {
  return this->hub_.execute(
      device_id, "heating temperature",
      [](const IoDevice &d) { return device_uses_heating_temperature(d.type, d.subtype); },
      "temperature-controlled climate device",
      [this, main_parameter, fp](IoFrame &request, const IoDevice &d) {
        switch (fp.kind) {
          case HeatingFpKind::FP9:
            return create_execute_heating_with_mode_flags(request, this->node_id_, d.node_id, d.low_power,
                                                          main_parameter, fp.value);
          case HeatingFpKind::FP16:
            return create_execute_heating_with_fp16(request, this->node_id_, d.node_id, d.low_power, main_parameter,
                                                    fp.value);
          case HeatingFpKind::NONE:
            break;
        }
        return create_execute_heating_main_parameter(request, this->node_id_, d.node_id, d.low_power, main_parameter);
      },
      HeaterExecuteKind::WITH_ROLLBACK);
}

HeaterWriteStepResult HeaterController::execute_heating_plan(const std::string &device_id, const HeatingWritePlan &plan,
                                                             const std::function<void()> &on_accepted) {
  HeaterWriteStepResult result = HeaterWriteStepResult::NOT_SENT;
  switch (plan.kind) {
    case HeatingPlanKind::REGISTER:
      // The planner always names the register of a register plan; a plan without one is a programming error.
      if (!plan.register_fn) {
        ESP_LOGE(detail::TAG, "Device %s: a register write was planned without a register, nothing sent",
                 device_id.c_str());
        return HeaterWriteStepResult::NOT_SENT;
      }
      result = this->send_heating_command(device_id, *plan.register_fn, plan.register_value);
      break;
    case HeatingPlanKind::LEVEL:
      result = this->set_heating_level(device_id, plan.level);
      break;
    case HeatingPlanKind::TEMPERATURE:
      result = this->set_heating_temperature(device_id, plan.main_parameter, plan.fp);
      break;
    case HeatingPlanKind::NONE:
      ESP_LOGW(detail::TAG, "Device %s: the plan holds no write, nothing sent", device_id.c_str());
      break;
  }
  if (result != HeaterWriteStepResult::ACCEPTED)
    return result;
  if (on_accepted)
    on_accepted();
  // Only a register plan reads a register back (a plan that sets read_back without one cannot be planned).
  if (plan.read_back && plan.register_fn) {
    float read_back_c = NAN;
    const HeatingRead read_back = this->read_back_heating_register_(device_id, *plan.register_fn, &read_back_c);
    // A refused override changes nothing else: the comfort setpoint stays, and the next poll shows what the
    // heater holds. A read-back with no reply is already logged by the exchange and proves no refusal.
    if (plan.temporary_override && read_back == HeatingRead::EMPTY) {
      ESP_LOGW(detail::TAG, "Device %s did not take the temporary override of %.1f C: its register reads empty",
               device_id.c_str(), static_cast<double>(plan.register_value));
    } else if (plan.temporary_override && read_back == HeatingRead::VALUE &&
               !heating_override_taken(plan.register_value, read_back_c)) {
      ESP_LOGW(detail::TAG, "Device %s did not take the temporary override of %.1f C: its register reads %.1f C",
               device_id.c_str(), static_cast<double>(plan.register_value), static_cast<double>(read_back_c));
    }
    if (read_back == HeatingRead::VALUE)
      this->show_temperature_in_force_after_write_(device_id, plan);
  }
  return HeaterWriteStepResult::ACCEPTED;
}

void HeaterController::show_temperature_in_force_after_write_(const std::string &device_id,
                                                              const HeatingWritePlan &plan) {
  const IoDevice *dev = this->registry_.get(device_id);
  const HeatingProfile *profile = dev != nullptr ? find_heating_profile(*dev) : nullptr;
  // Only a write of the mode or of the timed run can start the programme; the read-back of an override already
  // carries the value in force, and a comfort-setpoint write is made where the programme does not run.
  if (profile == nullptr || profile->programme_period == nullptr || !plan.register_fn ||
      (plan.register_fn != profile->mode_fn && plan.register_fn != profile->preset_fn))
    return;
  // EXCHANGE_RETRY_COUNT, as the read before a target: the user waits for the card. The poll's own try band
  // applies to its reads only. poll_temperature_in_force_() sends nothing unless the programme runs on the
  // stored readings and the heater has not answered without a value, and handles a silent answer; the next poll
  // asks again. On a dryer the register this write did not touch is an older reading, so an answer without a
  // value may come from a heater that runs something else: it marks nothing, and the target's own read decides.
  this->poll_temperature_in_force_(device_id, *profile, EXCHANGE_RETRY_COUNT, InForceEmptyAnswer::CHANGES_NOTHING);
}

bool HeaterController::read_programme_state(const std::string &device_id, ProgrammeRegisterReads *registers) {
  const IoDevice *dev = this->registry_.get(device_id);
  const HeatingProfile *profile = dev != nullptr ? find_heating_profile(*dev) : nullptr;
  if (profile == nullptr || profile->programme_period == nullptr || !profile->mode_fn)
    return false;
  // The mode first, then (while it shows the programme) the timed run on top of it. A heater that does not
  // answer, or answers without a value, is asked nothing more: the caller writes nothing.
  if (this->read_and_store_heating_register_(device_id, *profile->mode_fn, nullptr, EXCHANGE_RETRY_COUNT,
                                             /*follow_override=*/false) != HeatingRead::VALUE)
    return false;
  // The exchange blocks; a record removed meanwhile has nothing left to write to.
  dev = this->registry_.get(device_id);
  if (dev == nullptr)
    return false;
  const std::optional<DeviceRegister> timed_run = timed_run_register(*profile, *dev);
  if (timed_run && this->read_and_store_heating_register_(device_id, *timed_run, nullptr, EXCHANGE_RETRY_COUNT,
                                                          /*follow_override=*/false) != HeatingRead::VALUE)
    return false;
  // The temperature in force is asked only while the heater has not answered it yet (the poll refreshes it
  // otherwise). poll_temperature_in_force_() reads it only while the programme runs; a silent heater stays
  // UNKNOWN, which the plan refuses.
  dev = this->registry_.get(device_id);
  if (dev != nullptr && in_force_support(*profile, *dev) == InForceSupport::UNKNOWN)
    this->poll_temperature_in_force_(device_id, *profile, EXCHANGE_RETRY_COUNT, InForceEmptyAnswer::MARKS_ABSENT);
  this->read_period_for_target_(device_id, *profile, registers);
  return true;
}

void HeaterController::read_period_for_target_(const std::string &device_id, const HeatingProfile &profile,
                                               ProgrammeRegisterReads *registers) {
  IoDevice *dev = this->registry_.get(device_id);
  // The period decides only where a target goes while the programme runs on a heater that takes the override in
  // an eco period only; every other target needs no period.
  if (dev == nullptr || !profile.programme_period->override_in_eco_only ||
      in_force_support(profile, *dev) != InForceSupport::REPORTED || !programme_period_active(profile, *dev))
    return;
  switch (profile.programme_period->period_source) {
    case PeriodSource::STATUS_LEVEL:
      // The stored level may be one or two polls old, and an unanswered read leaves it as it was, so forget it
      // first: a level that is there afterwards came from this read.
      clear_reading(*dev, DeviceReading::HEATING_LEVEL);
      this->read_heating_level_(device_id, EXCHANGE_RETRY_COUNT);
      break;
    case PeriodSource::REGISTERS:
      if (registers != nullptr)
        this->read_period_registers_(device_id, profile, *registers);
      break;
    case PeriodSource::NONE:
      break;
  }
}

void HeaterController::read_period_registers_(const std::string &device_id, const HeatingProfile &profile,
                                              ProgrammeRegisterReads &registers) {
  // Each register is read for this request and judged like every register value (ADR 0104): in a comfort period the
  // temperature in force and the comfort setpoint carry the same bytes, which may be taken for a repeat until the
  // control read has settled it. A read that gives no value leaves its field empty, and the period unknown, so the
  // reads after it are not made (like the mode read of read_programme_state()).
  const auto read = [&](DeviceRegister fn, std::optional<float> &out) {
    float value = NAN;
    if (this->read_and_store_heating_register_(device_id, fn, &value, EXCHANGE_RETRY_COUNT,
                                               /*follow_override=*/false) == HeatingRead::VALUE)
      out = value;
    return out.has_value();
  };
  if (read(profile.programme_period->derogation_fn, registers.override_c) &&
      read(profile.programme_period->in_force_fn, registers.in_force_c))
    read(DeviceRegister::COMFORT_SETPOINT, registers.comfort_c);
}

void HeaterController::set_device_temperature_range(const std::string &device_id, float min_c, float max_c) {
  IoDevice *dev = this->registry_.get(device_id);
  if (dev == nullptr)
    return;
  dev->temperature_range_min_c = min_c;
  dev->temperature_range_max_c = max_c;
}

void HeaterController::set_run_length(const std::string &device_id, ReadingRef reading, float length) {
  IoDevice *dev = this->registry_.get(device_id);
  if (dev == nullptr)
    return;
  const HeatingProfile *profile = find_heating_profile(*dev);
  if ((profile != nullptr && reading.zone == 1 && find_run_length_preset(*profile, reading.reading) != nullptr) ||
      reading_is_run_length_of_write(*dev, reading))
    set_run_length_setting(*dev, reading, length);
}

void HeaterController::enable_device_reading(const std::string &device_id, DeviceReading reading) {
  IoDevice *dev = this->registry_.get(device_id);
  if (dev == nullptr)
    return;
  // The device's own row: the reading's first row can be another kind's (the anti-legionella setting).
  const DeviceReadingRow *row = device_reading_row(*dev, reading);
  if (row == nullptr || !device_has_reading_capability(*dev, *row))
    return;
  // Only a reading that is read when asked has an asked flag to set. A derived reading is asked through the registers
  // it needs, which are such rows themselves; every other policy reads without an entity asking.
  if (row->poll != ReadingPoll::WHEN_ASKED && !std::holds_alternative<DerivedSource>(row->source))
    return;
  for (const DeviceRegister fn : reading_polled_registers(*row))
    ask_register_reading(*dev, fn);
}

HeatingExchangeEnd HeaterController::exchange_heating_(const std::string &device_id, const char *label,
                                                       const IoFrame &request, IoFrame &response, uint8_t max_tries,
                                                       AckNotify notify, MissLog miss_log) {
  // A read and a write of the same register share the label, so the log names which one it was: a
  // read-back that fails after an acknowledged write must not read as a refused write.
  const bool is_read = request.data_len > 1 && request.data[1] == PRIVATE_REGISTER_DIRECTION_GET;
  const char *direction = is_read ? "read" : "write";
  ESP_LOGI(detail::TAG, "Sending heating %s %s to device %s", direction, label, device_id.c_str());

  // The shared bookkeeping (exchange counters, link health of a failed or unconfirmed ending, the
  // result code of an error reply, device event reports) runs inside the hub's exchange. The heater
  // poll keeps its own backoff ladder, so the exchange schedules none.
  const HeaterExchangeResult result = this->hub_.exchange(device_id, request, response, max_tries);
  const bool replied = result == HeaterExchangeResult::REPLY;
  IoDevice *dev = this->registry_.get(device_id);
  if (replied && dev != nullptr) {
    // A plain reply is not stamped by the exchange (covers get it from the status decoder, which a
    // heater reply never reaches), so a heater that answers still counts as heard.
    detail::update_link_health(*dev, *this->radio_);
    if (response.cmd == CMD_WRITE_PRIVATE_ACK)
      detail::clear_command_result(*dev);
    // A register read that stores the reply notifies once, after the store (AckNotify::BY_CALLER).
    if (response.cmd != CMD_WRITE_PRIVATE_ACK || notify == AckNotify::NOW)
      this->registry_.notify(device_id);
  }
  const bool acknowledged = replied && response.cmd == CMD_WRITE_PRIVATE_ACK;

  if (!acknowledged) {
    // The hub's exchange already logs the snapshot of an exchange that got no reply or ended unconfirmed, and records
    // the result code of an error reply: only a reply that is not the acknowledgement would leave no snapshot.
    if (replied)
      this->engine_.log_debug(device_id.c_str());
    if (miss_log == MissLog::WARN) {
      ESP_LOGW(detail::TAG, "Heating %s %s: no CMD_WRITE_PRIVATE_ACK from device %s", direction, label,
               device_id.c_str());
    } else {
      ESP_LOGD(detail::TAG, "Heating %s %s: no CMD_WRITE_PRIVATE_ACK from device %s", direction, label,
               device_id.c_str());
    }
    return HeatingExchangeEnd::NOT_ACKNOWLEDGED;
  }

  // Logging the ack payload lets a field tester read back what the heater reports even for the
  // registers nothing decodes (PAIRED_DEVICES, SETPOINT_BLOCK).
  char ack_payload_hex[FRAME_LOG_HEX_BUFFER_SIZE];
  bytes_to_hex(response.data, response.data_len, ack_payload_hex, sizeof(ack_payload_hex));
  ESP_LOGD(detail::TAG, "heating %s %s ACK payload: %s", direction, label, ack_payload_hex);
  return HeatingExchangeEnd::ACKNOWLEDGED;
}

HeaterWriteStepResult HeaterController::send_heating_command(const std::string &device_id, DeviceRegister fn,
                                                             float value) {
  const IoDevice *dev = this->registry_.get(device_id);
  if (dev == nullptr || !*this->initialized_) {
    ESP_LOGW(detail::TAG,
             "Heating command %s for device %s not sent: the device is not known to the hub, or the hub is "
             "not set up",
             device_register_name(fn), device_id.c_str());
    return HeaterWriteStepResult::NOT_SENT;
  }

  // Capability gate: only via the predicate, never an inline device-type or vendor list.
  if (!device_takes_register(*dev, fn)) {
    detail::log_rejected_operation(device_id, *dev, "heating command", device_register_owner(fn));
    return HeaterWriteStepResult::NOT_SENT;
  }

  // A register bounded by the maximum the device reported is refused above it, and while the device has reported none;
  // so is one whose steps the device counts on a range of its own.
  switch (register_limit_refusal(*dev, fn, value)) {
    case ValueWriteRefusal::LIMIT_UNKNOWN:
      ESP_LOGW(detail::TAG,
               "Heating command %s for device %s not sent: the device has not reported its limit or range yet, or a "
               "range the hub does not know",
               device_register_name(fn), device_id.c_str());
      return HeaterWriteStepResult::NOT_SENT;
    case ValueWriteRefusal::NONE:
      break;
    default:
      ESP_LOGW(detail::TAG,
               "Heating command %s for device %s rejected: value %.2f is above the maximum the device reports",
               device_register_name(fn), device_id.c_str(), static_cast<double>(value));
      return HeaterWriteStepResult::NOT_SENT;
  }
  uint8_t payload[PRIVATE_REGISTER_PAYLOAD_MAX_SIZE];
  // The encoder puts a step on the device's own range of the register, which the check above found to be known.
  const size_t payload_len = encode_heating_payload(fn, value, payload, register_scale_shift(*dev, fn).value_or(0));
  if (payload_len == 0) {
    ESP_LOGW(detail::TAG, "Heating command %s for device %s rejected: value %.2f out of range",
             device_register_name(fn), device_id.c_str(), value);
    return HeaterWriteStepResult::NOT_SENT;
  }

  IoFrame request;
  if (!create_write_private(request, this->node_id_, dev->node_id, dev->low_power, payload, payload_len)) {
    ESP_LOGW(detail::TAG, "Heating command %s for device %s: failed to build frame", device_register_name(fn),
             device_id.c_str());
    return HeaterWriteStepResult::NOT_SENT;
  }

  IoFrame response;
  // A write is something the user waits on: the full retry budget.
  if (this->exchange_heating_(device_id, device_register_name(fn), request, response, EXCHANGE_RETRY_COUNT) !=
      HeatingExchangeEnd::ACKNOWLEDGED)
    return HeaterWriteStepResult::NOT_ACKNOWLEDGED;
  // A device that takes the value usually echoes it in the ack; one that ignores the write acks something else (issue
  // #198), so the ack is logged for a field report. An ack that carries another value than the one sent is a warning,
  // but it does not say what the device holds: some heaters take the value and ack `00` (issue #310). The read-back
  // (or the next poll) shows what it holds.
  if (const auto ack_value = register_reply_value(response, fn)) {
    char ack_hex[FRAME_LOG_HEX_BUFFER_SIZE];
    bytes_to_hex(ack_value->data(), ack_value->size(), ack_hex, sizeof(ack_hex));
    // A read (the action's read functions) is the header alone: no value bytes, nothing to compare.
    const std::span<const uint8_t> sent_value(payload + PRIVATE_REGISTER_VALUE_OFFSET,
                                              payload_len - PRIVATE_REGISTER_VALUE_OFFSET);
    if (decisions::ack_echoes_written_value(sent_value, *ack_value)) {
      ESP_LOGI(detail::TAG, "Device %s: %s write acknowledged with value [%s]", device_id.c_str(),
               device_register_name(fn), ack_hex);
    } else {
      char sent_hex[FRAME_LOG_HEX_BUFFER_SIZE];
      bytes_to_hex(sent_value.data(), sent_value.size(), sent_hex, sizeof(sent_hex));
      ESP_LOGW(
          detail::TAG,
          "Device %s: %s write acknowledged with [%s], not the value sent [%s]: the next read shows what the device "
          "holds",
          device_id.c_str(), device_register_name(fn), ack_hex, sent_hex);
    }
  }
  // A written temporary state starts or ends a run: the minutes left of an earlier run must not show as the new
  // run's until the next poll reads them. The exchange blocks, so the record is looked up again.
  IoDevice *written = this->registry_.get(device_id);
  if (written != nullptr && clear_readings_read_only_while(fn, *written))
    this->registry_.notify(device_id);
  if (fn == DeviceRegister::DHW_AWAY_FLAG)
    this->note_away_flag_written_(device_id, value);
  // The regulator answers the new setpoint or mode only after a while: poll the heater again soon, so
  // heating / idle catches up without waiting a whole poll interval.
  this->schedule_poll(device_id, HEATING_POST_WRITE_POLL_DELAY_MS);
  return HeaterWriteStepResult::ACCEPTED;
}

bool HeaterController::read_private_register(const std::string &device_id, uint8_t reg_hi, uint8_t reg_lo,
                                             const char *label, IoFrame &response, uint8_t max_tries,
                                             AckNotify notify) {
  const IoDevice *dev = this->registry_.get(device_id);
  if (dev == nullptr || !*this->initialized_)
    return false;

  // A read only ever goes to a device that takes register reads at all.
  if (!device_accepts_register_probe(dev->type, dev->subtype)) {
    detail::log_rejected_operation(device_id, *dev, "register read", "heater with private registers");
    return false;
  }

  uint8_t payload[PRIVATE_REGISTER_PAYLOAD_MAX_SIZE];
  const size_t payload_len = encode_private_register_read(reg_hi, reg_lo, payload);
  IoFrame request;
  if (!create_write_private(request, this->node_id_, dev->node_id, dev->low_power, payload, payload_len)) {
    ESP_LOGW(detail::TAG, "Heating read %s for device %s: failed to build frame", label, device_id.c_str());
    return false;
  }

  if (this->exchange_heating_(device_id, label, request, response, max_tries, notify) !=
      HeatingExchangeEnd::ACKNOWLEDGED)
    return false;
  if (!private_reply_echoes_register(response, reg_hi, reg_lo)) {
    // The caller stores nothing from a reply for another register, so the reply's link health is notified here.
    if (notify == AckNotify::BY_CALLER)
      this->registry_.notify(device_id);
    char payload_hex[FRAME_LOG_HEX_BUFFER_SIZE];
    bytes_to_hex(response.data, response.data_len, payload_hex, sizeof(payload_hex));
    ESP_LOGD(detail::TAG, "heating %s reply from device %s is not for register 0x%02X%02X: %s", label,
             device_id.c_str(), reg_hi, reg_lo, payload_hex);
    return false;
  }
  this->note_register_reply_(device_id, reg_hi, reg_lo,
                             std::span<const uint8_t>(response.data + PRIVATE_REGISTER_VALUE_OFFSET,
                                                      response.data_len - PRIVATE_REGISTER_VALUE_OFFSET));
  return true;
}

bool HeaterController::read_heating_register(const std::string &device_id, DeviceRegister fn, float *value_out,
                                             uint8_t max_tries, ReadJudging judging) {
  return this->read_and_store_heating_register_(device_id, fn, value_out, max_tries, /*follow_override=*/false,
                                                judging) == HeatingRead::VALUE;
}

HeaterController::HeatingRead HeaterController::read_back_heating_register_(const std::string &device_id,
                                                                            DeviceRegister fn, float *value_out) {
  return this->read_and_store_heating_register_(device_id, fn, value_out, EXCHANGE_RETRY_COUNT,
                                                /*follow_override=*/true, ReadJudging::READ_BACK);
}

HeaterController::HeatingRead HeaterController::read_and_store_heating_register_(const std::string &device_id,
                                                                                 DeviceRegister fn, float *value_out,
                                                                                 uint8_t max_tries,
                                                                                 bool follow_override,
                                                                                 ReadJudging judging) {
  const IoDevice *gate = this->registry_.get(device_id);
  if (gate == nullptr || !*this->initialized_)
    return HeatingRead::NO_ANSWER;

  if (!device_takes_register(*gate, fn)) {
    detail::log_rejected_operation(device_id, *gate, "heating read", device_register_owner(fn));
    return HeatingRead::NO_ANSWER;
  }

  uint8_t register_high = 0;
  uint8_t register_low = 0;
  if (!device_register_is_readable(fn) || !device_register_bytes(fn, register_high, register_low)) {
    ESP_LOGW(detail::TAG, "Heating read %s for device %s rejected: not a readable register", device_register_name(fn),
             device_id.c_str());
    return HeatingRead::NO_ANSWER;
  }

  IoFrame response;
  // The reply is notified once, below, after what it holds is stored.
  if (!this->read_private_register(device_id, register_high, register_low, device_register_name(fn), response,
                                   max_tries, AckNotify::BY_CALLER))
    return HeatingRead::NO_ANSWER;

  // A value passes the one rule before anything is stored or counted: it is the register's own, not a repeat of the
  // heater's previous answer (ADR 0104). The judge may run a control read, so it comes before the record is looked up.
  const auto value_bytes = register_reply_value(response, fn);
  if (judging == ReadJudging::JUDGED && value_bytes && !value_bytes->empty()) {
    const HeatingRead verdict = this->judge_register_answer_(device_id, register_high, register_low,
                                                             device_register_name(fn), *value_bytes, max_tries);
    if (verdict != HeatingRead::VALUE) {
      this->registry_.notify(device_id);  // the reply's link health
      return verdict;
    }
  }
  // The exchange blocks and the registry may have been touched by a callback meanwhile, so the record
  // is looked up again.
  IoDevice *dev = this->registry_.get(device_id);
  if (dev == nullptr)
    return HeatingRead::NO_ANSWER;
  // Every reading that is the register stores its value (or its slice) once; the value this read gives is the one the
  // store now holds. A register no reading is (the eco setback an action reads) has no store: it decodes on the spot.
  const bool stored = value_bytes && store_register_reply(*dev, fn, *value_bytes);
  std::optional<float> read_value;
  if (stored) {
    read_value = register_value(*dev, fn);
  } else if (value_bytes) {
    read_value = decode_register_value(fn, *value_bytes);
  }
  const float value = read_value.value_or(NAN);
  const bool has_value = read_value.has_value();
  if (!has_value && !stored) {
    char payload_hex[FRAME_LOG_HEX_BUFFER_SIZE];
    bytes_to_hex(response.data, response.data_len, payload_hex, sizeof(payload_hex));
    ESP_LOGD(detail::TAG, "heating %s reply from device %s carries no value: %s", device_register_name(fn),
             device_id.c_str(), payload_hex);
    this->registry_.notify(device_id);  // the reply's link health
    return HeatingRead::EMPTY;
  }

  const HeatingProfile *profile = find_heating_profile(*dev);
  // The read-back of an override carries the temperature in force along, so the card shows the new target
  // now instead of after the next poll of that register.
  const std::optional<float> in_force = follow_override && profile != nullptr && has_value
                                            ? in_force_from_override_read(*profile, fn, value)
                                            : std::nullopt;
  // The register of a heater that has no temperature in force (reading absent) stays unstored: the store would lift it.
  if (in_force.has_value()) {
    if (const DeviceReadingRow *in_force_row = find_register_reading(profile->programme_period->in_force_fn);
        in_force_row != nullptr && !reading_absent(*dev, in_force_row->reading))
      store_reading(*dev, in_force_row->reading, *in_force);
  }
  // A reading that left the programme drops the temperature in force before anything shows it.
  if (profile != nullptr)
    clear_inactive_programme_reading(*profile, *dev);
  this->registry_.notify(device_id);
  if (value_out != nullptr)
    *value_out = value;
  return HeatingRead::VALUE;
}

void HeaterController::schedule_poll(const std::string &device_id, uint32_t delay_ms) {
  uint8_t node_id[NODE_ID_SIZE];
  if (!hex_to_bytes(device_id, node_id, NODE_ID_SIZE))
    return;  // malformed device_id: the caller passes one already validated by the registry
  this->hub_.set_timeout_by_id(decisions::heating_poll_timer_id(node_id), delay_ms,
                               [this, device_id]() { this->hub_.queue_status_request(device_id); });
}

// === Queued writes ===

HeaterWriteStepResult HeaterController::write_step_(const std::string &device_id, const HeaterWriteStep &step,
                                                    const std::function<void()> &accepted) {
  if (const auto *fn = std::get_if<DeviceRegister>(&step.target)) {
    return this->send_heating_command(device_id, *fn, step.value);
  }
  if (const auto *slots = std::get_if<HeatingSlots>(&step.target))
    return this->write_heating_slots(device_id, *slots);
  return this->write_value(device_id, std::get<ReadingRef>(step.target), step.value, accepted);
}

bool HeaterController::step_may_be_sent_(const HeaterWriteRequest &request, size_t index,
                                         std::span<const HeaterWriteStepResult> results) const {
  const HeaterWriteStep &step = request.steps[index];
  if (step.condition != HeaterWriteCondition::PREVIOUS_STEP_ACCEPTED)
    return this->step_refusal_(request, step) == WaterHeaterTargetRefusal::NONE;
  if (index > 0 && results[index - 1] == HeaterWriteStepResult::ACCEPTED)
    return true;
  ESP_LOGW(detail::TAG, "Device %s: a step is not sent, the step before it was not acknowledged",
           request.device_id.c_str());
  return false;
}

WaterHeaterTargetRefusal HeaterController::step_refusal_(const HeaterWriteRequest &request,
                                                         const HeaterWriteStep &step) const {
  if (step.condition != HeaterWriteCondition::WATER_HEATER_TAKES_TARGET)
    return WaterHeaterTargetRefusal::NONE;
  const IoDevice *dev = this->registry_.get(request.device_id);
  const WaterHeaterTargetRefusal refusal =
      dev != nullptr ? water_heater_takes_target(request.flag_written(DeviceReading::HOT_WATER_AWAY), *dev)
                     : WaterHeaterTargetRefusal::NONE;
  switch (refusal) {
    case WaterHeaterTargetRefusal::NONE:
      break;
    case WaterHeaterTargetRefusal::AWAY:
      ESP_LOGW(detail::TAG, "Device %s: target ignored while away, the heater holds no target then",
               request.device_id.c_str());
      break;
    case WaterHeaterTargetRefusal::AUTOMATIC_MODE:
      ESP_LOGW(detail::TAG, "Device %s: target ignored in automatic mode, the heater chooses its own",
               request.device_id.c_str());
      break;
  }
  return refusal;
}

void HeaterController::write_run_length_after_start_(const std::string &device_id, const HeatingWritePlan &plan) {
  const IoDevice *dev = this->registry_.get(device_id);
  const HeatingProfile *profile = dev != nullptr ? find_heating_profile(*dev) : nullptr;
  if (profile == nullptr || plan.preset_index < 0 || !plan.register_fn || plan.register_fn != profile->preset_fn)
    return;
  const HeatingPresetEntry &preset = profile->presets[plan.preset_index];
  if (!preset.run_length)
    return;
  const std::optional<float> minutes = run_length_setting(*dev, *preset.run_length);
  if (!minutes || !timed_run_is_on(*dev, *preset.run_length))
    return;
  // The read-back of the start is what says the run is on; a heater that did not start it is left alone.
  if (this->write_value(device_id, *preset.run_length, *minutes) != HeaterWriteStepResult::ACCEPTED) {
    ESP_LOGW(detail::TAG, "Device %s: the set run length of %g minutes was not written, the run lasts the maximum",
             device_id.c_str(), static_cast<double>(*minutes));
  }
}

HeaterWriteStepResult HeaterController::run_climate_step_(const std::string &device_id, const HeaterWriteStep &step,
                                                          const HeatingWriteRequest &request,
                                                          const HeaterWriteReportFn &report) {
  const IoDevice *dev = this->registry_.get(device_id);
  const HeatingProfile *profile = dev != nullptr ? find_heating_profile(*dev) : nullptr;
  HeatingWritePlan plan;
  const auto say = [&](HeaterWriteReportKind kind, HeaterWriteStepResult result) {
    if (report)
      report({.kind = kind, .step = step, .result = result, .plan = plan, .profile = profile});
  };
  if (profile == nullptr) {
    ESP_LOGW(detail::TAG, "Device %s has no heating profile, so the request is ignored", device_id.c_str());
  } else {
    // A target on a heater with a programme asks the heater what it runs first: the heater may have changed since the
    // last poll (its panel, a boost that ended), and the card's state is no input. Every other request is planned
    // without a read.
    ProgrammeRegisterReads registers;
    const bool state_answered =
        heating_request_reads_programme_state(*profile, request) && this->read_programme_state(device_id, &registers);
    const HeatingDeviceFacts facts = heating_device_facts(this->registry_.get(device_id), state_answered, registers);
    plan = plan_heating_write(*profile, request, facts);
    if (plan.is_write()) {
      // The step is reported as accepted at the moment the heater acknowledged the write, before the read-back, so an
      // entity that shows the command has applied it by the time the read-back notifies.
      const HeaterWriteStepResult result = this->execute_heating_plan(
          device_id, plan, [&] { say(HeaterWriteReportKind::STEP, HeaterWriteStepResult::ACCEPTED); });
      if (result != HeaterWriteStepResult::ACCEPTED)
        say(HeaterWriteReportKind::STEP, result);
      say(HeaterWriteReportKind::STEP_OVER, result);
      // After the step is over, so the card shows the start without waiting for the second write.
      if (result == HeaterWriteStepResult::ACCEPTED)
        this->write_run_length_after_start_(device_id, plan);
      return result;
    }
    log_unwritten_heating_request(device_id, plan.refusal, facts);
  }
  say(HeaterWriteReportKind::STEP, HeaterWriteStepResult::NOT_SENT);
  say(HeaterWriteReportKind::STEP_OVER, HeaterWriteStepResult::NOT_SENT);
  return HeaterWriteStepResult::NOT_SENT;
}

HeaterWriteRunEnd HeaterController::run_write(const HeaterWriteRequest &request, const HeaterWriteReportFn &report,
                                              HeaterWriteProgress *progress) {
  const auto say = [&report](const HeaterWriteReport &message) {
    if (report)
      report(message);
  };
  HeaterWriteProgress once;  // a request that cannot run again keeps its results only for this call
  HeaterWriteProgress &state = progress != nullptr ? *progress : once;
  std::vector<HeaterWriteStepResult> &results = state.results;
  const IoDevice *dev = this->registry_.get(request.device_id);
  const bool can_run = dev != nullptr && *this->initialized_;
  if (!can_run) {
    ESP_LOGW(detail::TAG, "Device %s is not known to the hub, or the hub is not set up: the write is not sent",
             request.device_id.c_str());
  }
  const bool may_ask_again =
      can_run && progress != nullptr && !state.give_up && decisions::commands_wait(dev->features);
  const size_t first = results.size();
  for (size_t i = first; i < request.steps.size(); i++) {
    const HeaterWriteStep &step = request.steps[i];
    const bool given_up = state.give_up && i == first && can_run;
    if (given_up)
      log_write_given_up(request.device_id, step);
    const bool send = can_run && !given_up;
    const auto *climate = std::get_if<HeatingWriteRequest>(&step.target);
    if (climate != nullptr && send) {
      // A climate step runs as one sequence and reports both of its moments itself; it is over before the next is
      // planned, so that one sees what this one stored.
      results.push_back(this->run_climate_step_(request.device_id, step, *climate, report));
      continue;
    }
    HeaterWriteStepResult result = HeaterWriteStepResult::NOT_SENT;
    bool reported = false;
    // Reported at the moment the device acknowledged the write, before any read-back of it, so a reading that arrives
    // from then on counts as taken after the acceptance (ADR 0179).
    const std::function<void()> accepted = [&] {
      reported = true;
      say({.kind = HeaterWriteReportKind::STEP, .step = step, .result = HeaterWriteStepResult::ACCEPTED});
    };
    // Judged right before the step, so a condition sees what the steps before it and their read-backs stored.
    if (send && this->step_may_be_sent_(request, i, results)) {
      this->step_transport_ = {.may_ask_again = may_ask_again, .busy_is_logged = state.give_up};
      result = this->write_step_(request.device_id, step, accepted);
      const bool ask_again = this->step_transport_.ask_again;
      this->step_transport_ = {};
      if (ask_again)
        return HeaterWriteRunEnd::ASK_AGAIN;
    }
    results.push_back(result);
    if (!reported)
      say({.kind = HeaterWriteReportKind::STEP, .step = step, .result = result});
    if (!step_is_read_back(step, result))
      say({.kind = HeaterWriteReportKind::STEP_OVER, .step = step, .result = result});
  }
  this->read_back_steps_(request, results, report);
  say({.kind = HeaterWriteReportKind::DONE});
  return HeaterWriteRunEnd::DONE;
}

void HeaterController::read_back_steps_(const HeaterWriteRequest &request,
                                        std::span<const HeaterWriteStepResult> results,
                                        const HeaterWriteReportFn &report) {
  // The register written last is read first: that is the one the user waits on (a light's on/off before its level).
  for (size_t i = request.steps.size(); i-- > 0;) {
    const HeaterWriteStep &step = request.steps[i];
    if (!step_is_read_back(step, results[i]))
      continue;
    if (const auto *fn = std::get_if<DeviceRegister>(&step.target)) {
      this->read_heating_register(request.device_id, *fn, nullptr, EXCHANGE_RETRY_COUNT, ReadJudging::READ_BACK);
    } else {
      this->read_heating_slots_(request.device_id, EXCHANGE_RETRY_COUNT, ReadJudging::READ_BACK);
    }
    if (report)
      report({.kind = HeaterWriteReportKind::STEP_OVER, .step = step, .result = results[i]});
  }
}

// === Telling a value from a repeat (ADR 0104) ===

void HeaterController::note_register_reply_(const std::string &device_id, uint8_t reg_hi, uint8_t reg_lo,
                                            std::span<const uint8_t> value) {
  RegisterReadState &state = this->register_reads_[device_id];
  state.previous = std::move(state.last);
  state.last = {reg_hi, reg_lo, std::vector<uint8_t>(value.begin(), value.end())};
  // A control read takes the bytes a proven register gave last, so they are refreshed here and never go stale.
  if (value.empty())
    return;
  for (RegisterReply &proven : state.proven) {
    if (proven.reg_hi == reg_hi && proven.reg_lo == reg_lo)
      proven.value = state.last.value;
  }
}

namespace {

/// The value bytes of a register reply the exchange has accepted as the register's echo.
std::span<const uint8_t> reply_value_bytes(const IoFrame &reply) {
  return std::span<const uint8_t>(reply.data + PRIVATE_REGISTER_VALUE_OFFSET,
                                  reply.data_len - PRIVATE_REGISTER_VALUE_OFFSET);
}

}  // namespace

void HeaterController::mark_register_proven_(const std::string &device_id, uint8_t reg_hi, uint8_t reg_lo,
                                             std::span<const uint8_t> value) {
  std::vector<RegisterReply> &proven = this->register_reads_[device_id].proven;
  std::erase_if(proven, [reg_hi, reg_lo](const RegisterReply &r) { return r.reg_hi == reg_hi && r.reg_lo == reg_lo; });
  proven.push_back({reg_hi, reg_lo, std::vector<uint8_t>(value.begin(), value.end())});
}

HeaterController::HeatingRead HeaterController::judge_register_answer_(const std::string &device_id, uint8_t reg_hi,
                                                                       uint8_t reg_lo, const char *label,
                                                                       std::span<const uint8_t> answer,
                                                                       uint8_t max_tries) {
  RegisterReadState &state = this->register_reads_[device_id];
  const bool is_proven = std::ranges::any_of(
      state.proven, [reg_hi, reg_lo](const RegisterReply &r) { return r.reg_hi == reg_hi && r.reg_lo == reg_lo; });
  if (is_proven)
    return HeatingRead::VALUE;
  if (decisions::classify_register_answer(state.previous.value, answer) == decisions::RegisterAnswerKind::DISTINCT) {
    this->mark_register_proven_(device_id, reg_hi, reg_lo, answer);
    return HeatingRead::VALUE;
  }
  return this->settle_equal_answer_(device_id, reg_hi, reg_lo, label, answer, max_tries);
}

HeaterController::HeatingRead HeaterController::settle_equal_answer_(const std::string &device_id, uint8_t reg_hi,
                                                                     uint8_t reg_lo, const char *label,
                                                                     std::span<const uint8_t> answer,
                                                                     uint8_t max_tries) {
  // A copy of the control's bytes is what separates a repeat from a real value, so a register with the suspect
  // answer's bytes cannot serve. The control is the register proven most recently whose answer has another length:
  // no value of the register asked can take that length, so a reading that changes between the two asks is never
  // taken for a copy. Where the heater has proven none, the most recent one with other bytes serves.
  std::optional<RegisterReply> control;
  const RegisterReadState &state = this->register_reads_[device_id];
  for (const RegisterReply &proven : state.proven | std::views::reverse) {
    const decisions::ControlFit fit = decisions::classify_control_fit(answer, proven.value);
    if (fit == decisions::ControlFit::OTHER_LENGTH) {
      control = proven;
      break;
    }
    if (fit == decisions::ControlFit::OTHER_BYTES && !control)
      control = proven;
  }
  if (!control) {
    ESP_LOGD(detail::TAG,
             "Device %s: %s answered with the bytes of the reply before it, and no proven register with "
             "other bytes can control it yet: asked again at the next poll",
             device_id.c_str(), label);
    return HeatingRead::UNSETTLED;
  }
  ESP_LOGD(detail::TAG,
           "Device %s: %s answered with the bytes of the reply before it: reading register 0x%02X%02X as "
           "control, then asking again",
           device_id.c_str(), label, control->reg_hi, control->reg_lo);
  IoFrame control_reply;
  char control_label[sizeof("control 0x0000")];
  snprintf(control_label, sizeof(control_label), "control 0x%02X%02X", control->reg_hi, control->reg_lo);
  if (!this->read_private_register(device_id, control->reg_hi, control->reg_lo, control_label, control_reply,
                                   max_tries))
    return HeatingRead::UNSETTLED;
  IoFrame second_reply;
  if (!this->read_private_register(device_id, reg_hi, reg_lo, label, second_reply, max_tries))
    return HeatingRead::UNSETTLED;
  switch (
      decisions::classify_control_outcome(answer, reply_value_bytes(control_reply), reply_value_bytes(second_reply))) {
    case decisions::ControlOutcome::REPEATED:
      // Logged here for every caller: a core register of the poll fails the poll on a repeat without a line of its
      // own, so this is where the reason shows.
      ESP_LOGD(detail::TAG, "Device %s: %s answered the bytes of control register 0x%02X%02X when asked again: a copy",
               device_id.c_str(), label, control->reg_hi, control->reg_lo);
      return HeatingRead::REPEATED;
    case decisions::ControlOutcome::REAL:
      this->mark_register_proven_(device_id, reg_hi, reg_lo, answer);
      return HeatingRead::VALUE;
    case decisions::ControlOutcome::UNSETTLED:
      break;
  }
  return HeatingRead::UNSETTLED;
}

// === Water heater (device_feature::WATER_HEATER) ===

bool HeaterController::read_dhw_reading(const std::string &device_id, DeviceRegister fn, uint8_t max_tries,
                                        ReadJudging judging) {
  const IoDevice *before = this->registry_.get(device_id);
  const bool first_value = before != nullptr && !register_value(*before, fn).has_value();
  float value = NAN;
  const HeatingRead read = this->read_and_store_heating_register_(device_id, fn, &value, max_tries,
                                                                  /*follow_override=*/false, judging);
  if (read == HeatingRead::VALUE)
    log_dhw_reading(device_id, fn, value, first_value);
  // A reply that holds no value this register's codec takes (or repeats the previous answer, or equals it where a
  // control read could not tell) is an answer, and the poll goes on: only a heater that does not answer at all ends it.
  return read != HeatingRead::NO_ANSWER;
}

bool HeaterController::read_dhw_status(const std::string &device_id, uint8_t max_tries) {
  const IoDevice *dev = this->registry_.get(device_id);
  if (dev == nullptr)
    return false;
  // The main parameter plus FP15 and FP16 in one exchange. The default FP1-FP7 read is not used: the heater
  // holds none of them and answers it with result code 5. The reply goes through the hub's status decoder,
  // whose water heater branch stores the target, the capabilities and the boost and away state.
  IoFrame request;
  return create_status_mp_fp_read(request, this->node_id_, dev->node_id, dev->low_power, DHW_STATUS_FPI1,
                                  DHW_STATUS_FPI2) &&
         this->hub_.status_read(device_id, request, 0, max_tries);
}

namespace {

/// Room for one step of a target as text ("70").
constexpr size_t STEP_TEXT_SIZE = 16;

/// The label of a write in the logs and the execute operation: the row's name in words ("hot water target"), and
/// " off" when a flag is switched off.
std::string write_action_label(const char *row_name, bool flag_off) {
  std::string action(row_name);
  std::ranges::replace(action, '_', ' ');
  return flag_off ? action + " off" : action;
}

/// Whether a setting whose row asks to be read first (ValueWrite::after_read, ADR 0168) holds a valid value, read since
/// the hub started. A device that answered without a value holds none, so it is never written; a code a named
/// setting has no name for is no valid value either, so the hub does not write over what it does not know.
bool setting_was_read(const IoDevice &dev, ReadingRef reading, const DeviceReadingRow &row) {
  if (!row.write.has_value() || !row.write->after_read)
    return true;
  const std::optional<float> held = reading_value(dev, reading);
  return held && (row.value_name == nullptr || (value_is_bounded_integer(*held, UINT8_MAX) &&
                                                row.value_name(static_cast<uint8_t>(*held)) != nullptr));
}

/// Whether the unit has the zone a row's reading is written in: the row knows the zone's entry and the kind has the
/// zone (ADR 0176), so an entry of the write table for a further zone is not written on a unit without it.
bool unit_serves_zone(const IoDevice &dev, const DeviceReadingRow &row, uint8_t zone) {
  return reading_row_serves_zone(row, zone) && (zone <= 1 || zone <= device_max_zone(dev.type, dev.subtype, dev.model));
}

/// The one warning of a data-object write that the device did not take: the result its error reply names, else how the
/// session ended.
void log_transfer_write_not_taken(const std::string &device_id, const std::string &label, float value,
                                  const TransferWriteSession &session) {
  const std::optional<uint8_t> error = session.error_result();
  if (!error) {
    ESP_LOGW(detail::TAG, "Device %s: %s %g was not written (%s, status %u)", device_id.c_str(), label.c_str(),
             static_cast<double>(value), transfer_write_outcome_name(session.outcome()),
             static_cast<unsigned>(session.open().status));
    return;
  }
  // A unit that judges the sender refuses a controller it does not know this way (an Atlantic heat pump, issue #244).
  const char *hint = *error == RESULT_BAD_MAC ? ". The unit does not know the hub's node_id: give the hub the "
                                                "node_id and key of your vendor hub by key extraction"
                                              : "";
  ESP_LOGW(detail::TAG, "Device %s: %s %g was not written: it answered with error 0x%02X %s%s", device_id.c_str(),
           label.c_str(), static_cast<double>(value), *error, command_result_name(*error), hint);
}

}  // namespace

HeaterWriteStepResult HeaterController::write_value(const std::string &device_id, ReadingRef reading, float value,
                                                    const std::function<void()> &accepted) {
  const DeviceReadingRow *first = find_device_reading(reading.reading);
  if (first == nullptr) {
    // Not a reading of the table: nothing says how to write it.
    ESP_LOGE(detail::TAG, "Device %s: reading %u is not in the table, so nothing says how to write it",
             device_id.c_str(), static_cast<unsigned>(reading.reading));
    return HeaterWriteStepResult::NOT_SENT;
  }
  const std::string label = reading_label(*first, reading.zone);
  const char *name = label.c_str();
  const IoDevice *dev = this->device_for_write_(device_id);
  if (dev == nullptr) {
    ESP_LOGW(detail::TAG, "%s not written: device %s is not known to the hub, or the hub is not set up", name,
             device_id.c_str());
    return HeaterWriteStepResult::NOT_SENT;
  }
  const DeviceReadingRow *row = device_reading_row(*dev, reading.reading);
  if (row == nullptr || !device_can_have_reading(*dev, *row) || !row->write ||
      !unit_serves_zone(*dev, *row, reading.zone)) {
    ESP_LOGW(detail::TAG, "Device %s has no way to write %s", device_id.c_str(), name);
    return HeaterWriteStepResult::NOT_SENT;
  }
  // A setting the hub has not seen is not replaced (ADR 0168).
  if (!setting_was_read(*dev, reading, *row))
    return this->refuse_unread_setting_(device_id, *row, reading.zone);
  // A value the row refuses is never sent: the guard, the range, the steps and the register's rule are the row's.
  const ValueWritePlan plan = plan_value_write(*dev, *row, value, reading.zone);
  if (plan.refusal == ValueWriteRefusal::GUARD && row->write->guard) {
    const DeviceReadingRow *guarded = find_device_reading(row->write->guard->reading);
    ESP_LOGW(detail::TAG, "%s for device %s refused: the heater's %s (0x%04X) does not allow it", name,
             device_id.c_str(), guarded != nullptr ? guarded->name : "reading",
             static_cast<unsigned>(
                 std::max(0, reading_wire(*dev, reading_in_zone(row->write->guard->reading, reading.zone)))));
    return HeaterWriteStepResult::NOT_SENT;
  }
  if (plan.refusal == ValueWriteRefusal::OFF_STEP) {
    std::string accepted_steps;
    for (const float step : value_write_steps(*row)) {
      char text[STEP_TEXT_SIZE];
      snprintf(text, sizeof(text), "%.0f", static_cast<double>(step));
      accepted_steps += (accepted_steps.empty() ? "" : ", ") + std::string(text);
    }
    ESP_LOGW(detail::TAG, "Device %s: %s %.1f rejected (the heater accepts %s C)", device_id.c_str(), name,
             static_cast<double>(value), accepted_steps.c_str());
    return HeaterWriteStepResult::NOT_SENT;
  }
  if (plan.refusal == ValueWriteRefusal::LIMIT_UNKNOWN) {
    ESP_LOGW(detail::TAG,
             "Device %s: %s %.1f not sent: the device has not reported its limit or range for it yet, or a "
             "range the hub does not know",
             device_id.c_str(), name, static_cast<double>(value));
    return HeaterWriteStepResult::NOT_SENT;
  }
  if (plan.refusal != ValueWriteRefusal::NONE) {
    ESP_LOGW(detail::TAG, "Device %s: %s %.1f rejected (the value is outside what the device takes)", device_id.c_str(),
             name, static_cast<double>(value));
    return HeaterWriteStepResult::NOT_SENT;
  }
  const HeaterWriteStepResult length = this->write_run_length_before_start_(device_id, *row, value, reading.zone);
  if (length != HeaterWriteStepResult::ACCEPTED)
    return length;
  if (plan.transfer_entry)
    return this->write_transfer_entry_(device_id, *row, plan, reading.zone, accepted);
  // Only FP16 has a frame builder; a row that names another parameter is a table fault, refused before the
  // before-write so nothing of it goes out.
  if (plan.functional_parameter && *plan.functional_parameter != DHW_FP_OPERATING_MODE) {
    ESP_LOGE(detail::TAG, "Device %s: %s names functional parameter %u, which the hub cannot send", device_id.c_str(),
             name, static_cast<unsigned>(*plan.functional_parameter));
    return HeaterWriteStepResult::NOT_SENT;
  }
  // The before-write goes first. The heater has been seen to ignore it, and a missed ack is not fatal either: the
  // target below is what changes the state (ADR 0081).
  if (plan.before)
    this->write_before_target_(device_id, *plan.before, name);
  HeaterWriteStepResult sent = HeaterWriteStepResult::NOT_SENT;
  if (plan.register_fn) {
    sent = this->send_heating_command(device_id, *plan.register_fn, plan.register_value);
  } else if (plan.functional_parameter) {
    sent = this->execute_functional_parameter_(device_id, write_action_label(name, value == 0.0F).c_str(),
                                               plan.functional_word);
  } else {
    const uint16_t main_parameter = plan.main_parameter;
    sent = this->execute_dhw_(device_id, write_action_label(name, false).c_str(),
                              [this, main_parameter](IoFrame &request, const IoDevice &d) {
                                return create_execute_heating_main_parameter(request, this->node_id_, d.node_id,
                                                                             d.low_power, main_parameter);
                              });
  }
  if (sent != HeaterWriteStepResult::ACCEPTED)
    return sent;
  if (accepted)
    accepted();
  this->read_back_(device_id, *row, reading.zone);
  this->read_back_changes_(device_id, *row, reading.zone);
  return HeaterWriteStepResult::ACCEPTED;
}

HeaterWriteStepResult HeaterController::refuse_unread_setting_(const std::string &device_id,
                                                               const DeviceReadingRow &row, uint8_t zone) {
  ESP_LOGW(detail::TAG,
           "Device %s: %s not written: the device has not answered it with a value the hub knows (a device without "
           "the setting never does)",
           device_id.c_str(), reading_label(row, zone).c_str());
  // After a missed first read the schedule may ask only an hour later. A register is read at every poll anyway.
  if (std::holds_alternative<DataObjectSource>(row.source))
    this->read_back_(device_id, row, zone);
  return HeaterWriteStepResult::NOT_SENT;
}

HeaterWriteStepResult HeaterController::write_run_length_before_start_(const std::string &device_id,
                                                                       const DeviceReadingRow &row, float value,
                                                                       uint8_t zone) {
  if (!row.write || !row.write->run_length || value == 0.0F)
    return HeaterWriteStepResult::ACCEPTED;
  const IoDevice *dev = this->registry_.get(device_id);
  const ReadingRef length_ref = reading_in_zone(*row.write->run_length, zone);
  const std::optional<float> length = dev != nullptr ? run_length_setting(*dev, length_ref) : std::nullopt;
  if (!length)
    return HeaterWriteStepResult::ACCEPTED;
  const HeaterWriteStepResult written = this->write_value(device_id, length_ref, *length);
  const bool will_run_again = this->step_transport_.ask_again;
  if (written != HeaterWriteStepResult::ACCEPTED && !will_run_again && !this->step_transport_.busy_is_logged) {
    ESP_LOGW(detail::TAG, "Device %s: %s not started: its length of %g was not written", device_id.c_str(),
             reading_label(row, zone).c_str(), static_cast<double>(*length));
  }
  return written;
}

HeaterWriteStepResult HeaterController::write_transfer_entry_(const std::string &device_id, const DeviceReadingRow &row,
                                                              const ValueWritePlan &plan, uint8_t zone,
                                                              const std::function<void()> &accepted) {
  const std::string label = reading_label(row, zone);
  const IoDevice *dev = this->registry_.get(device_id);
  if (dev == nullptr || !plan.transfer_entry || !this->hub_.transfer_exchange) {
    ESP_LOGW(detail::TAG, "%s not written: device %s is not known to the hub, or the hub has no data transport",
             label.c_str(), device_id.c_str());
    return HeaterWriteStepResult::NOT_SENT;
  }
  // A device serves one transfer at a time: a write opened beside a gateway's session or the hub's own read would cut
  // it, so it is refused and the user tries again (ADR 0152).
  if (this->hub_.transfer_device_in_use && this->hub_.transfer_device_in_use(device_id)) {
    if (!this->ask_again_() && !this->step_transport_.busy_is_logged) {
      ESP_LOGW(detail::TAG,
               "Device %s: %s %g not sent: another controller is using the data transport, or a read of it is open",
               device_id.c_str(), label.c_str(), static_cast<double>(plan.transfer_value));
    }
    return HeaterWriteStepResult::NOT_SENT;
  }
  ESP_LOGI(detail::TAG, "Device %s: writing %s %g", device_id.c_str(), label.c_str(),
           static_cast<double>(plan.transfer_value));
  TransferWriteSession session(*plan.transfer_entry, plan.transfer_value);
  IoFrame request;
  IoFrame reply;
  bool first_request = true;
  while (session.next_request(this->node_id_, dev->node_id, dev->low_power, request)) {
    // Every request after the first waits the transfer gap after the device's last answer; a blocking sequence, as a
    // register write's is.
    if (!first_request) {
      App.feed_wdt();
      delay(TRANSFER_STEP_GAP_MS);
    }
    first_request = false;
    const RecordedAnswer answer = this->hub_.transfer_exchange(device_id, request, reply);
    session.on_answer(answer == RecordedAnswer::REPLY ? &reply : nullptr);
  }
  const TransferWriteOutcome outcome = session.outcome();
  // Past the open, the block went out: acknowledged or not, this step is never sent again.
  if (outcome == TransferWriteOutcome::WRITTEN || outcome == TransferWriteOutcome::NOT_ACKNOWLEDGED)
    this->step_transport_.value_sent = true;
  // A unit whose commands wait turns an open away while it serves another controller: nothing of the value went out
  // (ADR 0178). The record is looked up again, the exchanges ran in between.
  const IoDevice *after = this->registry_.get(device_id);
  if (outcome == TransferWriteOutcome::DECLINED && session.open().status == TRANSFER_STATUS_BUSY && after != nullptr &&
      decisions::commands_wait(after->features)) {
    if (!this->ask_again_() && !this->step_transport_.busy_is_logged) {
      ESP_LOGW(detail::TAG, "Device %s: %s %g not sent: the device's data transport is busy", device_id.c_str(),
               label.c_str(), static_cast<double>(plan.transfer_value));
    }
    return HeaterWriteStepResult::NOT_SENT;
  }
  if (outcome == TransferWriteOutcome::WRITTEN) {
    if (accepted)
      accepted();
    this->read_back_(device_id, row, zone, plan.transfer_entry->read_back_twice);
    this->read_back_changes_(device_id, row, zone);
    return HeaterWriteStepResult::ACCEPTED;
  }
  if (outcome == TransferWriteOutcome::REFUSED) {
    // The plan took the value, so this is a table fault: nothing was sent.
    ESP_LOGE(detail::TAG, "Device %s: %s refused by the write table, so nothing was sent", device_id.c_str(),
             label.c_str());
    return HeaterWriteStepResult::NOT_SENT;
  }
  log_transfer_write_not_taken(device_id, label, plan.transfer_value, session);
  return HeaterWriteStepResult::NOT_ACKNOWLEDGED;
}

bool HeaterController::ask_again_() {
  if (!this->step_transport_.may_ask_again || this->step_transport_.value_sent)
    return false;
  this->step_transport_.ask_again = true;
  return true;
}

void HeaterController::write_before_target_(const std::string &device_id, const FixedRegisterWrite &before,
                                            const char *target_name) {
  // A write that was not sent has been logged with its reason by send_heating_command(); only a write that went out
  // unanswered needs this line, which also says the target follows.
  if (this->write_dhw_register_(device_id, before.fn, before.value) == HeaterWriteStepResult::NOT_ACKNOWLEDGED) {
    ESP_LOGW(detail::TAG, "Device %s: %s write not acknowledged, sending %s anyway", device_id.c_str(),
             device_register_name(before.fn), target_name);
  }
}

HeaterWriteStepResult HeaterController::execute_functional_parameter_(const std::string &device_id, const char *action,
                                                                      uint16_t word) {
  return this->execute_dhw_(device_id, action, [this, word](IoFrame &request, const IoDevice &d) {
    return create_execute_heating_with_fp16(request, this->node_id_, d.node_id, d.low_power, MAIN_PARAMETER_KEEP, word);
  });
}

void HeaterController::read_back_changes_(const std::string &device_id, const DeviceReadingRow &row, uint8_t zone) {
  if (!row.write)
    return;
  // Each reading is read the way its own row says, so what a later step's condition judges (the target after a mode
  // write) is what the heater holds now. The record is looked up again: the exchanges of the write ran in between.
  for (const DeviceReading changed : row.write->changes) {
    const IoDevice *dev = this->registry_.get(device_id);
    const DeviceReadingRow *changed_row = dev != nullptr ? device_reading_row(*dev, changed) : nullptr;
    if (changed_row != nullptr)
      this->read_back_(device_id, *changed_row, reading_in_zone(changed, zone).zone);
  }
}

void HeaterController::read_back_(const std::string &device_id, const DeviceReadingRow &row, uint8_t zone, bool twice) {
  // The entity shows what the heater holds, not what was sent: the row's read side is read again. A miss does not
  // undo the write.
  if (const auto *source = std::get_if<RegisterSource>(&row.source)) {
    this->read_dhw_reading(device_id, source->fn, EXCHANGE_RETRY_COUNT, ReadJudging::READ_BACK);
  } else if (reading_is_from_status_reply(row)) {
    this->read_dhw_status(device_id, EXCHANGE_RETRY_COUNT);
  } else if (std::holds_alternative<DataObjectSource>(row.source) && this->hub_.read_data_object) {
    // Queued, not run here: the transfer reader walks the read between loop passes and the entity shows its answer.
    this->hub_.read_data_object(device_id, {row.reading, zone}, twice);
  }
}

HeatingCardRange HeaterController::water_heater_target_range(const std::string &device_id) const {
  const IoDevice *dev = this->registry_.get(device_id);
  return dev != nullptr ? device_temperature_range(*dev) : HeatingCardRange{NAN, NAN};
}

std::optional<float> HeaterController::water_heater_target_step(const std::string &device_id) const {
  const IoDevice *dev = this->registry_.get(device_id);
  const DeviceReadingRow *row = dev != nullptr ? device_reading_row(*dev, DeviceReading::HOT_WATER_TARGET) : nullptr;
  return row != nullptr ? value_write_step(*row) : std::nullopt;
}

const char *HeaterController::water_heater_mode_name(const std::string &device_id, DhwMode mode) const {
  const IoDevice *dev = this->registry_.get(device_id);
  const DeviceReadingRow *row = dev != nullptr ? device_reading_row(*dev, DeviceReading::HOT_WATER_MODE) : nullptr;
  return row != nullptr && row->value_name != nullptr ? row->value_name(static_cast<uint8_t>(mode)) : nullptr;
}

HeaterWriteStepResult HeaterController::execute_dhw_(const std::string &device_id, const char *action,
                                                     const HeaterExecuteBuildFn &build) {
  // The bare execute operation and not the cover-shaped funnel: a water heater never moves, so the
  // optimistic-overlay rollback and the moving evidence of a cover command do not apply.
  const HeaterWriteStepResult result = this->hub_.execute(
      device_id, action, [](const IoDevice &d) { return has_feature(d.features, device_feature::WATER_HEATER); },
      "water heater", build, HeaterExecuteKind::TRY);
  // The heating state follows a change only after a while, as on a heater after a write.
  if (result == HeaterWriteStepResult::ACCEPTED)
    this->schedule_poll(device_id, HEATING_POST_WRITE_POLL_DELAY_MS);
  return result;
}

const IoDevice *HeaterController::device_for_write_(const std::string &device_id) const {
  const IoDevice *dev = this->registry_.get(device_id);
  return dev != nullptr && *this->initialized_ ? dev : nullptr;
}

HeaterWriteStepResult HeaterController::write_dhw_register_(const std::string &device_id, DeviceRegister fn,
                                                            float value) {
  // The shared register write: the family gate, the value judged by the row, the exchange, the ack log and the poll
  // that follows.
  const HeaterWriteStepResult result = this->send_heating_command(device_id, fn, value);
  if (result != HeaterWriteStepResult::ACCEPTED)
    return result;
  // The entity shows what the heater holds, not what was sent; the heating state follows later.
  this->read_dhw_reading(device_id, fn, EXCHANGE_RETRY_COUNT, ReadJudging::READ_BACK);
  return result;
}

// === Regular polls ===

bool HeaterController::polls(const IoDevice &dev) {
  return find_heating_profile(dev) != nullptr || has_feature(dev.features, device_feature::WATER_HEATER);
}

bool HeaterController::poll(const std::string &device_id) {
  const IoDevice *dev = this->registry_.get(device_id);
  if (dev == nullptr)
    return false;
  // A heater with private registers has no 0x03 status: its state is a handful of registers.
  const HeatingProfile *heating = find_heating_profile(*dev);
  if (heating != nullptr && heating->path == HeatingControlPath::PRIVATE_REGISTERS)
    return this->poll_registers_(device_id);
  // A water heater answers a status read for its target, and keeps the rest in family-0x00 registers.
  if (has_feature(dev->features, device_feature::WATER_HEATER))
    return this->poll_dhw_(device_id);
  // A heating-level or temperature heater is polled with the ordinary status read.
  if (heating != nullptr)
    return this->poll_status_read_(device_id);
  return false;
}

// === Model name ===

namespace {

/// Start one run of the bounded model name read: false once it has completed or used up its runs. The one place that
/// counts the runs of every kind of heater.
bool begin_model_name_run(IoDevice &dev) {
  if (dev.model_checked || dev.model_check_attempts >= decisions::HEATER_MODEL_CHECK_MAX_RUNS)
    return false;
  dev.model_check_attempts++;
  return true;
}

}  // namespace

std::optional<std::string> HeaterController::read_model_name_register_(const std::string &device_id, uint8_t reg_hi,
                                                                       uint8_t reg_lo, const char *label,
                                                                       uint8_t max_tries) {
  IoFrame reply;
  if (!this->read_private_register(device_id, reg_hi, reg_lo, label, reply, max_tries))
    return std::nullopt;
  if (reply.data_len <= PRIVATE_REGISTER_VALUE_OFFSET)
    return std::string();  // answered without a value: an empty name
  return decisions::format_heater_model_name(reply.data + PRIVATE_REGISTER_VALUE_OFFSET,
                                             reply.data_len - PRIVATE_REGISTER_VALUE_OFFSET);
}

void HeaterController::read_model_name_(const std::string &device_id, uint8_t max_tries) {
  IoDevice *dev = this->registry_.get(device_id);
  if (dev == nullptr || !dev->model_name_wanted || !begin_model_name_run(*dev))
    return;
  const std::optional<std::string> name = this->read_model_name_register_(
      device_id, DHW_REGISTER_HIGH_BYTE, DHW_MODEL_NAME_REGISTER, "model_name", max_tries);
  if (!name.has_value())
    return;                              // tried again at the next poll
  dev = this->registry_.get(device_id);  // the exchange blocks; the record is looked up again
  if (dev == nullptr)
    return;
  dev->model_checked = true;
  dev->reported_model_name = *name;
  ESP_LOGI(detail::TAG, "Device %s reports model name \"%s\"", device_id.c_str(),
           name->empty() ? "(none)" : name->c_str());
  this->registry_.notify(device_id);
}

void HeaterController::check_heater_model(const std::string &device_id, uint8_t max_tries) {
  IoDevice *dev = this->registry_.get(device_id);
  if (dev == nullptr || !device_offers_models(dev->type, dev->subtype) || !begin_model_name_run(*dev))
    return;

  const std::optional<std::string> name = this->read_model_name_register_(
      device_id, HEATING_REGISTER_HIGH_BYTE, HEATING_REGISTER_MODEL_NAME, "model_name", max_tries);

  // A towel dryer's poll has already read its mode register; any other heater is asked once here.
  dev = this->registry_.get(device_id);
  if (dev == nullptr)
    return;
  bool mode_answered = register_value(*dev, DeviceRegister::TOWEL_MODE).has_value();
  bool mode_has_value = mode_answered;
  bool mode_unsettled = false;
  uint8_t mode_family = 0;
  uint8_t mode_register = 0;
  const bool mode_has_bytes = device_register_bytes(DeviceRegister::TOWEL_MODE, mode_family, mode_register);
  if (!mode_answered && mode_has_bytes) {
    IoFrame mode_reply;
    mode_answered =
        this->read_private_register(device_id, mode_family, mode_register, "towel_mode", mode_reply, max_tries);
    // An answer that carries the mode byte counts as a value, also one the codec refuses (a byte above 3): the heater
    // has the register, which is what tells a towel dryer from a radiator. It passes the rule of every register value
    // first: a copy of the reply before it is no mode, and an answer the control read cannot settle decides nothing.
    mode_has_value = mode_answered && heating_reply_carries_value(mode_reply, DeviceRegister::TOWEL_MODE);
    if (mode_has_value) {
      const auto mode_bytes = register_reply_value(mode_reply, DeviceRegister::TOWEL_MODE);
      const HeatingRead verdict =
          this->judge_register_answer_(device_id, mode_family, mode_register, "towel_mode", *mode_bytes, max_tries);
      mode_has_value = verdict == HeatingRead::VALUE;
      mode_unsettled = verdict == HeatingRead::UNSETTLED;
    }
  }
  // Report only from a run in which both reads were answered and the mode is settled; otherwise the next poll tries
  // again.
  if (!name.has_value() || !mode_answered || mode_unsettled)
    return;
  dev = this->registry_.get(device_id);
  if (dev == nullptr)
    return;
  dev->model_checked = true;

  ESP_LOGI(detail::TAG, "Device %s reports model name \"%s\"", device_id.c_str(),
           name->empty() ? "(none)" : name->c_str());

  // The model whose evidence is a value in the mode register is a row of the product table (ADR 0167).
  const DeviceTypeInfo *towel = find_device_model_info(
      dev->type, dev->subtype, find_product_model_by_register(dev->type, dev->subtype, DeviceRegister::TOWEL_MODE));
  const char *towel_name = towel != nullptr ? towel->name : "towel_dryer";
  char mode_register_text[sizeof("0x0000")];
  snprintf(mode_register_text, sizeof(mode_register_text), "0x%02X%02X", mode_family, mode_register);
  switch (decisions::classify_heater_model_hint(dev->model, mode_has_value)) {
    case decisions::HeaterModelHint::LOOKS_LIKE_RADIATOR:
      ESP_LOGW(detail::TAG,
               "Device %s is declared with io_model: %s, but it holds no towel-dryer mode (register %s has "
               "no value of its own): it looks like a radiator. Remove io_model: from its climate entry",
               device_id.c_str(), towel_name, mode_register_text);
      break;
    case decisions::HeaterModelHint::LOOKS_LIKE_TOWEL_DRYER:
      ESP_LOGW(detail::TAG,
               "Device %s holds a towel-dryer mode (register %s): it looks like a towel dryer. Set "
               "io_model: %s on its climate entry for its modes, Boost and Drying",
               device_id.c_str(), mode_register_text, towel_name);
      break;
    case decisions::HeaterModelHint::NONE:
      break;
  }
}

// === Heater clock (ADR 0144) ===

void HeaterController::enable_clock_sync(const std::string &device_id) {
  const IoDevice *dev = this->registry_.get(device_id);
  if (dev == nullptr ||
      (!readable_clock_kind(dev->features) && !has_feature(dev->features, device_feature::HOT_WATER_CLOCK)))
    return;
  this->clock_sync_[device_id].set = true;
}

void HeaterController::enable_clock_difference(const std::string &device_id) {
  const IoDevice *dev = this->registry_.get(device_id);
  if (dev == nullptr || !readable_clock_kind(dev->features))
    return;
  this->clock_sync_[device_id].show = true;
}

void HeaterController::enable_model_name(const std::string &device_id) {
  IoDevice *dev = this->registry_.get(device_id);
  if (dev != nullptr && has_feature(dev->features, device_feature::HOT_WATER_REGISTERS_GUELMA))
    dev->model_name_wanted = true;
}

void HeaterController::enable_heating_slots(const std::string &device_id) {
  const IoDevice *dev = this->registry_.get(device_id);
  if (dev == nullptr || !has_feature(dev->features, device_feature::HOT_WATER_HEATING_PROGRAM))
    return;
  this->heating_slots_[device_id];  // an entry is the asking
}

void HeaterController::note_clock_difference_(const std::string &device_id, std::optional<int64_t> difference_s) {
  IoDevice *dev = this->registry_.get(device_id);
  if (dev == nullptr || dev->clock_difference_s == difference_s)
    return;
  dev->clock_difference_s = difference_s;
  this->registry_.notify(device_id);
}

std::optional<HeaterClock> HeaterController::hub_time_() const {
  if (!this->hub_.wall_clock)
    return std::nullopt;
  std::optional<HeaterClock> now = this->hub_.wall_clock();
  if (now && !heater_clock_is_valid(*now))
    return std::nullopt;
  return now;
}

HeaterController::ClockRead HeaterController::read_heater_clock_(const std::string &device_id,
                                                                 const ReadableClockKind &kind, uint8_t max_tries,
                                                                 ReadJudging judging, DecodedHeaterClock &clock) {
  std::vector<uint8_t> bytes;
  switch (this->read_register_bytes_(device_id, kind.register_high, kind.register_low, "clock", HEATER_CLOCK_VALUE_SIZE,
                                     max_tries, judging, bytes)) {
    case RegisterBytesRead::BYTES:
      break;
    case RegisterBytesRead::NOT_HELD:
      return ClockRead::NO_CLOCK;
    case RegisterBytesRead::NO_ANSWER:
      return ClockRead::NO_ANSWER;
  }
  const std::optional<DecodedHeaterClock> decoded = decode_heater_clock(bytes);
  if (!decoded)
    return ClockRead::NO_CLOCK;
  clock = *decoded;
  return ClockRead::DECODED;
}

HeaterController::RegisterBytesRead HeaterController::read_register_bytes_(const std::string &device_id, uint8_t reg_hi,
                                                                           uint8_t reg_lo, const char *label,
                                                                           size_t value_size, uint8_t max_tries,
                                                                           ReadJudging judging,
                                                                           std::vector<uint8_t> &bytes) {
  IoFrame reply;
  if (!this->read_private_register(device_id, reg_hi, reg_lo, label, reply, max_tries))
    return RegisterBytesRead::NO_ANSWER;
  const std::span<const uint8_t> value = reply_value_bytes(reply);
  if (value.size() != value_size)
    return RegisterBytesRead::NOT_HELD;  // no value bytes at all, or another length: not this register
  bytes.assign(value.begin(), value.end());
  if (judging == ReadJudging::JUDGED) {
    // The right number of bytes may still be the previous register's reply repeated (ADR 0104); the control read
    // settles it.
    switch (this->judge_register_answer_(device_id, reg_hi, reg_lo, label, bytes, max_tries)) {
      case HeatingRead::VALUE:
        break;
      case HeatingRead::REPEATED:
        return RegisterBytesRead::NOT_HELD;
      case HeatingRead::UNSETTLED:
      case HeatingRead::EMPTY:
      case HeatingRead::NO_ANSWER:
        return RegisterBytesRead::NO_ANSWER;
    }
  }
  return RegisterBytesRead::BYTES;
}

void HeaterController::check_heater_clock(const std::string &device_id, uint8_t max_tries) {
  const auto entry = this->clock_sync_.find(device_id);
  if (entry == this->clock_sync_.end() || !this->hub_.wall_clock)
    return;
  ClockSyncState &state = entry->second;
  if (state.no_clock)
    return;
  const IoDevice *dev = this->registry_.get(device_id);
  if (dev == nullptr)
    return;
  const std::optional<ReadableClockKind> kind = readable_clock_kind(dev->features);
  const bool blind_write = !kind && has_feature(dev->features, device_feature::HOT_WATER_CLOCK);
  // Writes end after a write that did not hold and after a clock that does not stay set; reading goes on where the
  // difference is shown (ADR 0164).
  const bool may_write = state.set && !state.write_failed && !state.does_not_stay;
  if (!kind && !blind_write)
    return;
  if (!(may_write || (kind && state.show)))
    return;
  // Before the hourly wait: a difference to a time the hub no longer has must not stay shown.
  if (!this->hub_time_()) {
    this->note_clock_difference_(device_id, std::nullopt);
    return;  // the time source has no valid time yet: asked again at the next poll
  }
  if (state.next_check_ms && !decisions::clock_check_due(millis(), *state.next_check_ms))
    return;
  if (blind_write) {
    this->write_dhw_clock_(device_id, state);  // its clock reads back empty: written, never read (ADR 0162)
    return;
  }

  DecodedHeaterClock heater;
  switch (this->read_heater_clock_(device_id, *kind, max_tries, ReadJudging::JUDGED, heater)) {
    case ClockRead::NO_ANSWER:
      return;
    case ClockRead::NO_CLOCK:
      state.no_clock = true;
      this->note_clock_difference_(device_id, std::nullopt);  // not read again: an earlier value would stay for good
      ESP_LOGI(detail::TAG,
               "Device %s has no clock: it does not hold register 0x%02X%02X with its own value, so its clock is not "
               "set and the heater is left alone",
               device_id.c_str(), kind->register_high, kind->register_low);
      return;
    case ClockRead::DECODED:
      break;
  }

  // The hub's time is taken again now, right after the reply, so the comparison is not stale by the length of the read.
  const std::optional<HeaterClock> hub_now = this->hub_time_();
  if (!hub_now)
    return;
  if (state.show)
    this->note_clock_difference_(device_id, decisions::heater_clock_difference_s(heater, *hub_now));
  if (decisions::classify_heater_clock(heater, *hub_now, decisions::HEATER_CLOCK_TOLERANCE_S,
                                       kind->weekday_may_be_unreported) == decisions::HeaterClockVerdict::IN_STEP) {
    ESP_LOGD(detail::TAG, "Device %s: clock %s is in step with the hub's %s", device_id.c_str(),
             format_heater_clock(heater.clock).c_str(), format_heater_clock(*hub_now).c_str());
    state.next_check_ms = millis() + decisions::HEATER_CLOCK_CHECK_INTERVAL_MS;
    state.sets_in_a_row = 0;
    return;
  }
  if (!may_write) {
    // Shown only, or writes ended earlier: the clock is looked at again in an hour.
    state.next_check_ms = millis() + decisions::HEATER_CLOCK_CHECK_INTERVAL_MS;
    return;
  }
  if (!decisions::clock_set_allowed(state.sets_in_a_row)) {
    // Every write held and the clock is off again each time: writing once an hour for the whole boot helps nobody.
    state.does_not_stay = true;
    state.next_check_ms = millis() + decisions::HEATER_CLOCK_CHECK_INTERVAL_MS;
    ESP_LOGW(detail::TAG,
             "Device %s: its clock does not stay set: the hub set it at each of the last %u checks and it is off "
             "again (it reads %s, the hub's time is %s). No further clock write to this device until the next boot",
             device_id.c_str(), decisions::HEATER_CLOCK_MAX_SETS_IN_A_ROW, format_heater_clock(heater.clock).c_str(),
             format_heater_clock(*hub_now).c_str());
    return;
  }
  this->set_heater_clock_(device_id, *kind, state, heater);
}

void HeaterController::write_dhw_clock_(const std::string &device_id, ClockSyncState &state) {
  const IoDevice *dev = this->registry_.get(device_id);
  const std::optional<HeaterClock> now = this->hub_time_();
  if (dev == nullptr || !now)
    return;  // nothing was sent; the next poll tries again
  uint8_t payload[HEATER_CLOCK_PAYLOAD_SIZE];
  const size_t payload_len = encode_clock_register_write(DHW_REGISTER_HIGH_BYTE, DHW_CLOCK_REGISTER, *now, payload);
  IoFrame request;
  if (payload_len == 0 ||
      !create_write_private(request, this->node_id_, dev->node_id, dev->low_power, payload, payload_len)) {
    ESP_LOGW(detail::TAG, "Device %s: the clock write could not be built from the hub's time %s", device_id.c_str(),
             format_heater_clock(*now).c_str());
    return;
  }
  // A write the heater did not take is warned about once per run of misses; what is left of a later one is the
  // exchange's own line, hourly at most.
  const auto missed = [&](const std::string &reason) {
    if (state.misses_in_a_row < UINT8_MAX)
      state.misses_in_a_row++;
    if (state.misses_in_a_row == 1) {
      ESP_LOGW(detail::TAG,
               "Device %s: %s (%s); sent again at the next polls, then hourly. This warning is not repeated",
               device_id.c_str(), reason.c_str(), format_heater_clock(*now).c_str());
    } else {
      ESP_LOGD(detail::TAG, "Device %s: %s, %u times in a row", device_id.c_str(), reason.c_str(),
               static_cast<unsigned>(state.misses_in_a_row));
    }
    if (!decisions::clock_write_retries_at_next_poll(state.misses_in_a_row))
      state.next_check_ms = millis() + decisions::HEATER_CLOCK_CHECK_INTERVAL_MS;
  };

  // Not send_heating_command(): that arms the post-write poll of a setting, which a clock has no use for.
  IoFrame response;
  if (this->exchange_heating_(device_id, "clock", request, response, EXCHANGE_RETRY_COUNT, AckNotify::NOW,
                              MissLog::DEBUG) != HeatingExchangeEnd::ACKNOWLEDGED) {
    missed("the heater did not acknowledge its clock write");
    return;
  }
  if (!private_reply_echoes_register(response, DHW_REGISTER_HIGH_BYTE, DHW_CLOCK_REGISTER)) {
    missed("the heater answered its clock write for another register");
    return;
  }
  // The register reads back empty, so the acknowledgement may be empty too, which says nothing against the write. Only
  // one that carries another time counts as a miss (ADR 0162): nothing reads the clock back, so the hub takes it as the
  // heater having kept its own and writes again; its clock may have run on since the write.
  const std::span<const uint8_t> answered = reply_value_bytes(response);
  const std::optional<DecodedHeaterClock> kept = decode_heater_clock(answered);
  if (!answered.empty() &&
      (!kept || decisions::classify_heater_clock(*kept, *now, decisions::HEATER_CLOCK_CONFIRM_TOLERANCE_S) !=
                    decisions::HeaterClockVerdict::IN_STEP)) {
    char answered_hex[FRAME_LOG_HEX_BUFFER_SIZE];
    bytes_to_hex(answered.data(), answered.size(), answered_hex, sizeof(answered_hex));
    missed(std::string("the heater acknowledged its clock write with another value [") + answered_hex + "]");
    return;
  }
  state.misses_in_a_row = 0;
  if (state.written) {
    ESP_LOGD(detail::TAG, "Device %s: clock written: %s", device_id.c_str(), format_heater_clock(*now).c_str());
  } else {
    ESP_LOGI(detail::TAG, "Device %s: clock set to %s (written each hour; this heater's clock cannot be read back)",
             device_id.c_str(), format_heater_clock(*now).c_str());
  }
  state.written = true;
  state.next_check_ms = millis() + decisions::HEATER_CLOCK_CHECK_INTERVAL_MS;
}

void HeaterController::set_heater_clock_(const std::string &device_id, const ReadableClockKind &kind,
                                         ClockSyncState &state, const DecodedHeaterClock &before) {
  const IoDevice *dev = this->registry_.get(device_id);
  const std::optional<HeaterClock> hub_at_write = this->hub_time_();
  if (dev == nullptr || !hub_at_write)
    return;  // nothing was sent; the next poll checks again
  const HeaterClock to_write = kind.set_to_whole_minute ? heater_clock_nearest_minute(*hub_at_write) : *hub_at_write;
  // The read-back may be off by what the rounding moved the clock, on top of the usual tolerance.
  const uint32_t confirm_tolerance_s =
      decisions::HEATER_CLOCK_CONFIRM_TOLERANCE_S + heater_clock_seconds_apart(to_write, *hub_at_write);
  uint8_t payload[HEATER_CLOCK_PAYLOAD_SIZE];
  const size_t payload_len = encode_clock_register_write(kind.register_high, kind.register_low, to_write, payload);
  IoFrame request;
  if (payload_len == 0 ||
      !create_write_private(request, this->node_id_, dev->node_id, dev->low_power, payload, payload_len)) {
    ESP_LOGW(detail::TAG, "Device %s: the clock write could not be built from the hub's time %s", device_id.c_str(),
             format_heater_clock(*hub_at_write).c_str());
    return;
  }

  // A write that did not hold stops the clock writes to this heater for the boot, with one warning.
  const auto not_held = [&](const char *reason) {
    state.write_failed = true;
    state.next_check_ms =
        millis() + decisions::HEATER_CLOCK_CHECK_INTERVAL_MS;  // read on, where the difference is shown
    log_clock_write_failed(device_id, before, to_write, reason);
  };

  // Not send_heating_command(): that arms the post-write poll of a setting, which a clock has no use for.
  IoFrame response;
  if (this->exchange_heating_(device_id, "clock", request, response, EXCHANGE_RETRY_COUNT) !=
      HeatingExchangeEnd::ACKNOWLEDGED) {
    not_held("the heater did not acknowledge the write");
    return;
  }

  DecodedHeaterClock after;
  if (this->read_heater_clock_(device_id, kind, EXCHANGE_RETRY_COUNT, ReadJudging::READ_BACK, after) !=
      ClockRead::DECODED) {
    not_held("the read-back got no clock");
    return;
  }
  const std::optional<HeaterClock> hub_now = this->hub_time_();
  if (!hub_now)
    return;  // cannot judge the read-back; the next check compares again
  if (state.show)
    this->note_clock_difference_(device_id, decisions::heater_clock_difference_s(after, *hub_now));
  if (decisions::classify_heater_clock(after, *hub_now, confirm_tolerance_s, kind.weekday_may_be_unreported) !=
      decisions::HeaterClockVerdict::IN_STEP) {
    const std::string reason = "the read-back shows " + format_heater_clock(after.clock);
    not_held(reason.c_str());
    return;
  }
  ESP_LOGI(detail::TAG, "Device %s: clock set from %s to %s", device_id.c_str(),
           format_heater_clock(before.clock).c_str(), format_heater_clock(after.clock).c_str());
  state.next_check_ms = millis() + decisions::HEATER_CLOCK_CHECK_INTERVAL_MS;
  state.sets_in_a_row++;
}

// === Heating slots (ADR 0168) ===

HeaterController::HeatingSlotsRead HeaterController::read_heating_slots_(const std::string &device_id,
                                                                         uint8_t max_tries, ReadJudging judging) {
  std::vector<uint8_t> bytes;
  switch (this->read_register_bytes_(device_id, DHW_REGISTER_HIGH_BYTE, DHW_HEATING_SLOTS_REGISTER, "heating slots",
                                     HEATING_SLOTS_VALUE_SIZE, max_tries, judging, bytes)) {
    case RegisterBytesRead::BYTES:
      break;
    case RegisterBytesRead::NOT_HELD:
      return HeatingSlotsRead::NO_SLOTS;
    case RegisterBytesRead::NO_ANSWER:
      return HeatingSlotsRead::NO_ANSWER;
  }
  const std::optional<HeatingSlots> slots = decode_heating_slots(bytes);
  IoDevice *dev = this->registry_.get(device_id);  // the exchanges block; the record is looked up again
  if (dev == nullptr)
    return HeatingSlotsRead::NO_ANSWER;
  // A value that is no slots clears what was held: the heater is then not written until it answers valid slots.
  // The read is counted for an entity that waits for it (ADR 0179), so where one may, an unchanged value is notified
  // too.
  const bool changed = dev->heating_slots != slots;
  dev->heating_slots = slots;
  dev->heating_slots_reads++;
  if (changed || dev->optimistic_state)
    this->registry_.notify(device_id);
  return slots ? HeatingSlotsRead::STORED : HeatingSlotsRead::INVALID;
}

void HeaterController::poll_heating_slots(const std::string &device_id, uint8_t max_tries) {
  const auto entry = this->heating_slots_.find(device_id);
  if (entry == this->heating_slots_.end() || entry->second.no_register)
    return;
  HeatingSlotsState &state = entry->second;
  switch (this->read_heating_slots_(device_id, max_tries, ReadJudging::JUDGED)) {
    case HeatingSlotsRead::STORED:
      state.invalid_logged = false;
      break;
    case HeatingSlotsRead::INVALID:
      if (!state.invalid_logged) {
        ESP_LOGW(detail::TAG,
                 "Device %s: its heating slots (register 0x%02X%02X) hold a time that is no time of day, so they are "
                 "not shown and not written; asked again at each poll. This warning is not repeated",
                 device_id.c_str(), DHW_REGISTER_HIGH_BYTE, DHW_HEATING_SLOTS_REGISTER);
      }
      state.invalid_logged = true;
      break;
    case HeatingSlotsRead::NO_SLOTS:
      state.no_register = true;
      if (IoDevice *dev = this->registry_.get(device_id); dev != nullptr && dev->heating_slots) {
        dev->heating_slots.reset();
        dev->heating_slots_reads++;  // an answer too, and the last one: the register is not asked again
        this->registry_.notify(device_id);
      }
      ESP_LOGI(detail::TAG,
               "Device %s has no heating slots: it does not hold register 0x%02X%02X with its own value, so they are "
               "not shown, not written and not asked for again in this boot",
               device_id.c_str(), DHW_REGISTER_HIGH_BYTE, DHW_HEATING_SLOTS_REGISTER);
      break;
    case HeatingSlotsRead::NO_ANSWER:
      break;
  }
}

HeaterWriteStepResult HeaterController::write_heating_slots(const std::string &device_id, const HeatingSlots &slots) {
  const auto not_sent = [&](const char *reason) {
    ESP_LOGW(detail::TAG, "Device %s: heating slots %s not written: %s", device_id.c_str(),
             format_heating_slots(slots).c_str(), reason);
    return HeaterWriteStepResult::NOT_SENT;
  };
  const IoDevice *dev = this->device_for_write_(device_id);
  if (dev == nullptr)
    return not_sent("the device is not known to the hub, or the hub is not set up");
  if (!has_feature(dev->features, device_feature::HOT_WATER_HEATING_PROGRAM))
    return not_sent("the device has no heating slots");
  // The hub never replaces slots it has not seen; a heater that answered the register empty never has been seen.
  if (!dev->heating_slots) {
    return not_sent(
        "the heater has not answered its heating slots with valid times since the hub started (a heater without the "
        "register never does)");
  }
  const HeatingSlotLimits limits = heating_slot_limits(dev->features, dev->product_slots_total_min_h);
  if (const HeatingSlotsRefusal refusal = heating_slots_write_refusal(slots, limits);
      refusal != HeatingSlotsRefusal::NONE)
    return not_sent(heating_slots_refusal_text(refusal, limits).c_str());
  uint8_t payload[HEATING_SLOTS_PAYLOAD_SIZE];
  IoFrame request;
  if (encode_heating_slots_write(slots, payload) == 0 ||
      !create_write_private(request, this->node_id_, dev->node_id, dev->low_power, payload, sizeof(payload))) {
    return not_sent("the frame could not be built");
  }
  // A write is something the user waits on: the full retry budget. Not send_heating_command(): the slots are no row of
  // the register table (ADR 0168), and the read-back of the caller says what the heater holds.
  IoFrame response;
  if (this->exchange_heating_(device_id, "heating slots", request, response, EXCHANGE_RETRY_COUNT) !=
      HeatingExchangeEnd::ACKNOWLEDGED)
    return HeaterWriteStepResult::NOT_ACKNOWLEDGED;
  if (!private_reply_echoes_register(response, DHW_REGISTER_HIGH_BYTE, DHW_HEATING_SLOTS_REGISTER)) {
    ESP_LOGW(detail::TAG, "Device %s: the heater answered its heating slots write for another register",
             device_id.c_str());
    return HeaterWriteStepResult::NOT_ACKNOWLEDGED;
  }
  // A heater that keeps the slots echoes them in the acknowledgement; one that keeps its own acknowledges with those.
  // The read-back tells what it holds.
  const std::span<const uint8_t> sent_value(payload + PRIVATE_REGISTER_VALUE_OFFSET, HEATING_SLOTS_VALUE_SIZE);
  if (!decisions::ack_echoes_written_value(sent_value, reply_value_bytes(response))) {
    ESP_LOGW(detail::TAG, "Device %s: heating slots %s acknowledged with other times: the heater may have kept its own",
             device_id.c_str(), format_heating_slots(slots).c_str());
  } else {
    ESP_LOGI(detail::TAG, "Device %s: heating slots %s acknowledged", device_id.c_str(),
             format_heating_slots(slots).c_str());
  }
  return HeaterWriteStepResult::ACCEPTED;
}

HeaterWriteStepResult HeaterController::set_dhw_away(const std::string &device_id,
                                                     const std::optional<HeaterClock> &from, const HeaterClock &until,
                                                     std::string *why) {
  const auto refuse = [&](HeaterWriteStepResult result, const std::string &reason) {
    ESP_LOGW(detail::TAG, "Absence until %s for device %s: %s", format_heater_clock(until).c_str(), device_id.c_str(),
             reason.c_str());
    if (why != nullptr)
      *why = reason;
    return result;
  };
  const IoDevice *dev = this->registry_.get(device_id);
  if (dev == nullptr || !*this->initialized_)
    return refuse(HeaterWriteStepResult::NOT_SENT, "the device is not known to the hub, or the hub is not set up");
  if (!has_feature(dev->features, device_feature::HOT_WATER_AWAY_FLAG)) {
    return refuse(HeaterWriteStepResult::NOT_SENT,
                  "the device is no water heater whose absence is a register (io_model: electric_water_heater)");
  }
  if (!heater_clock_is_valid(until) || (from && !heater_clock_is_valid(*from)))
    return refuse(HeaterWriteStepResult::NOT_SENT, "the start or the end is not a date and time");
  const std::optional<HeaterClock> now = this->hub_time_();
  if (!from && !now) {
    return refuse(HeaterWriteStepResult::NOT_SENT,
                  "the hub has no time to start the absence from (give a start, or set time_id: on home_io_control: "
                  "to a time source that has the time)");
  }
  const HeaterClock start = from.value_or(now.value_or(HeaterClock{}));
  if (!heater_clock_before(start, until))
    return refuse(HeaterWriteStepResult::NOT_SENT, "the end is not after the start " + format_heater_clock(start));
  if (now && !heater_clock_before(*now, until))
    return refuse(HeaterWriteStepResult::NOT_SENT, "the end is not after the hub's time " + format_heater_clock(*now));

  std::string failure;
  const HeaterWriteStepResult written = this->write_absence_(device_id, start, until, failure);
  if (written != HeaterWriteStepResult::ACCEPTED)
    return refuse(written, failure);
  ESP_LOGI(detail::TAG, "Device %s: absence from %s until %s", device_id.c_str(), format_heater_clock(start).c_str(),
           format_heater_clock(until).c_str());
  // The dates are the ones the heater acknowledged; its registers may answer them without the minutes.
  if (IoDevice *held = this->registry_.get(device_id); held != nullptr)
    held->dhw_absence = DhwAbsenceWindow{.start = start, .end = until};
  // The entity shows what the heater holds: the flag is read back (a missed read-back does not undo the writes; the
  // next poll reads it). The read-back notifies the entities. It reads 2, or 1 once the absence runs.
  float read_back = 0.0F;
  if (this->read_back_heating_register_(device_id, DeviceRegister::DHW_AWAY_FLAG, &read_back) == HeatingRead::VALUE &&
      read_back == 0.0F) {
    return refuse(HeaterWriteStepResult::NOT_ACKNOWLEDGED,
                  "the heater acknowledged the absence but does not hold it: its away flag reads 0");
  }
  return HeaterWriteStepResult::ACCEPTED;
}

HeaterWriteStepResult HeaterController::write_absence_(const std::string &device_id, const HeaterClock &start,
                                                       const HeaterClock &until, std::string &failure) {
  const auto fail = [&failure](HeaterWriteStepResult result, const std::string &reason) {
    failure = reason;
    return result;
  };
  // A heater in absence acknowledges the dated flag and keeps the absence it has, which may have no end. The absence is
  // ended first, whatever the last poll read: the heater's own display may have started one since.
  const HeaterWriteStepResult ended = this->send_heating_command(device_id, DeviceRegister::DHW_AWAY_FLAG, 0.0F);
  if (ended != HeaterWriteStepResult::ACCEPTED) {
    return fail(ended, ended == HeaterWriteStepResult::NOT_SENT
                           ? "the away flag was not sent; the log says why"
                           : "the heater did not acknowledge the end of the absence before it");
  }

  // The two dates, start then end, each acknowledged before the next frame goes out; the flag is written last, as the
  // bridge does, so the heater has its dates when the absence is programmed.
  struct DateWrite {
    uint8_t register_low;
    const HeaterClock *clock;
    const char *label;
  };
  const DateWrite dates[] = {{DHW_ABSENCE_START_REGISTER, &start, "absence start"},
                             {DHW_ABSENCE_END_REGISTER, &until, "absence end"}};
  for (const DateWrite &date : dates) {
    const HeaterWriteStepResult written =
        this->write_absence_date_(device_id, date.register_low, *date.clock, date.label);
    if (written != HeaterWriteStepResult::ACCEPTED) {
      return fail(written, written == HeaterWriteStepResult::NOT_SENT
                               ? std::string("the ") + date.label + " write could not be built"
                               : std::string("the heater did not acknowledge the ") + date.label + " write");
    }
  }

  const HeaterWriteStepResult flag =
      this->send_heating_command(device_id, DeviceRegister::DHW_AWAY_FLAG, DHW_AWAY_FLAG_DATED);
  if (flag != HeaterWriteStepResult::ACCEPTED) {
    return fail(flag, flag == HeaterWriteStepResult::NOT_SENT
                          ? "the away flag was not sent; the log says why"
                          : "the heater took the dates but did not acknowledge the away flag");
  }
  return HeaterWriteStepResult::ACCEPTED;
}

HeaterWriteStepResult HeaterController::write_absence_date_(const std::string &device_id, uint8_t register_low,
                                                            const HeaterClock &clock, const char *label) {
  uint8_t payload[HEATER_CLOCK_PAYLOAD_SIZE];
  const size_t payload_len = encode_clock_register_write(DHW_REGISTER_HIGH_BYTE, register_low, clock, payload);
  const IoDevice *target = this->registry_.get(device_id);
  IoFrame request;
  if (target == nullptr || payload_len == 0 ||
      !create_write_private(request, this->node_id_, target->node_id, target->low_power, payload, payload_len))
    return HeaterWriteStepResult::NOT_SENT;
  IoFrame response;
  return this->exchange_heating_(device_id, label, request, response, EXCHANGE_RETRY_COUNT) ==
                 HeatingExchangeEnd::ACKNOWLEDGED
             ? HeaterWriteStepResult::ACCEPTED
             : HeaterWriteStepResult::NOT_ACKNOWLEDGED;
}

void HeaterController::note_away_flag_written_(const std::string &device_id, float flag) {
  IoDevice *dev = this->registry_.get(device_id);
  if (dev == nullptr)
    return;
  const bool on = static_cast<uint8_t>(flag) == DHW_AWAY_FLAG_ON;
  if (on && dev->dhw_absence && reading_wire(*dev, DeviceReading::HOT_WATER_AWAY) == DHW_AWAY_FLAG_ON)
    return;
  dev->dhw_absence_without_end = on;
  if (dev->dhw_absence) {
    dev->dhw_absence.reset();
    this->registry_.notify(device_id);
  }
}

void HeaterController::read_dhw_absence_(const std::string &device_id, uint8_t max_tries) {
  IoDevice *dev = this->registry_.get(device_id);
  if (dev == nullptr || !has_feature(dev->features, device_feature::HOT_WATER_AWAY_FLAG))
    return;
  const auto forget_dates = [&] {
    if (dev->dhw_absence) {
      dev->dhw_absence.reset();
      this->registry_.notify(device_id);
    }
  };
  // The flag reads 2 until a dated absence starts and 1 while it runs; 1 is also an absence with no end.
  const int away = reading_wire(*dev, DeviceReading::HOT_WATER_AWAY);
  const bool programmed = std::cmp_equal(away, DHW_AWAY_FLAG_DATED);
  if (std::cmp_not_equal(away, DHW_AWAY_FLAG_ON))
    dev->dhw_absence_without_end = false;
  if (away <= 0 || dev->dhw_absence_without_end) {
    // No dated absence held: the registers may still hold the dates of an earlier one, which nothing shows.
    forget_dates();
    return;
  }
  DhwAbsenceWindow window;
  for (const auto &[register_low, clock, label] :
       {std::tuple{DHW_ABSENCE_START_REGISTER, &window.start, "absence start"},
        std::tuple{DHW_ABSENCE_END_REGISTER, &window.end, "absence end"}}) {
    IoFrame reply;
    if (!this->read_private_register(device_id, DHW_REGISTER_HIGH_BYTE, register_low, label, reply, max_tries))
      return;  // a miss keeps the dates already known; the next poll reads them again
    const std::optional<DecodedHeaterClock> decoded = decode_heater_clock(std::span<const uint8_t>(
        reply.data + PRIVATE_REGISTER_VALUE_OFFSET, reply.data_len - PRIVATE_REGISTER_VALUE_OFFSET));
    if (!decoded || !decoded->fields_valid) {
      // An absence with no end may never have had dates, so only a programmed one is worth a warning.
      if (programmed) {
        ESP_LOGW(detail::TAG, "Device %s: register 0x%02X%02X (%s) answered no date and time; the dates are not shown",
                 device_id.c_str(), DHW_REGISTER_HIGH_BYTE, register_low, label);
      }
      return;
    }
    *clock = decoded->clock;
  }
  dev = this->registry_.get(device_id);  // the exchanges block; the record is looked up again
  if (dev == nullptr)
    return;
  if (dev->dhw_absence) {
    window.start = decisions::absence_date_from_answer(window.start, dev->dhw_absence->start);
    window.end = decisions::absence_date_from_answer(window.end, dev->dhw_absence->end);
  }
  const bool known = dev->dhw_absence == window;
  if (!programmed && decisions::absence_dates_are_of_an_earlier_one(window, known, this->hub_time_())) {
    forget_dates();
    return;
  }
  if (known)
    return;
  ESP_LOGI(detail::TAG, "Device %s: dated absence from %s until %s", device_id.c_str(),
           format_heater_clock(window.start).c_str(), format_heater_clock(window.end).c_str());
  dev->dhw_absence = window;
  this->registry_.notify(device_id);
}

void HeaterController::poll_temperature_in_force_(const std::string &device_id, const HeatingProfile &profile,
                                                  uint8_t max_tries, InForceEmptyAnswer empty_answer) {
  const IoDevice *dev = this->registry_.get(device_id);
  if (dev == nullptr || in_force_support(profile, *dev) == InForceSupport::ABSENT ||
      !programme_period_active(profile, *dev))
    return;
  const DeviceRegister fn = profile.programme_period->in_force_fn;
  const HeatingRead read =
      this->read_and_store_heating_register_(device_id, fn, nullptr, max_tries, /*follow_override=*/false);
  // A missed read (no reply) says nothing about the register and leaves what the heater has shown before, and neither
  // does an answer that equals the one before it where the control read could not tell.
  if (read == HeatingRead::NO_ANSWER || read == HeatingRead::UNSETTLED)
    return;
  IoDevice *current = this->registry_.get(device_id);
  if (current == nullptr)
    return;
  // A read with a value stored it, which is what reports the register (DeviceReadingValues).
  if (read == HeatingRead::VALUE)
    return;
  // A heater that has answered with a value has the register: a later answer without one is a reading without
  // a value, like a missed read, and the next poll asks again. A read that went partly by older readings
  // (CHANGES_NOTHING) cannot tell a missing register from a heater outside its programme.
  if (in_force_support(profile, *current) == InForceSupport::REPORTED ||
      empty_answer == InForceEmptyAnswer::CHANGES_NOTHING)
    return;
  // The heater answered without a value, or with the previous answer again: it has no such register. The read is not
  // repeated until the next boot, and its targets keep writing the comfort setpoint.
  mark_register_reading_absent(*current, fn);
  ESP_LOGI(detail::TAG, "Device %s reports no temperature in force (%s %s): its target stays the comfort setpoint",
           device_id.c_str(), device_register_name(fn),
           read == HeatingRead::REPEATED ? "repeats the previous answer" : "has no value");
}

void HeaterController::poll_asked_registers_(const std::string &device_id, uint8_t max_tries) {
  const IoDevice *start = this->registry_.get(device_id);
  if (start == nullptr)
    return;
  for (const DeviceRegister fn : device_poll_reads(*start, ReadingPoll::WHEN_ASKED)) {
    // Looked up again for every register: a read exchange may have changed the registry.
    IoDevice *dev = this->registry_.get(device_id);
    if (dev == nullptr)
      return;
    // A register that is read only while a condition holds (the minutes left of a run) is not asked while it does
    // not, and its reading of an earlier run goes, so it never shows as the current one.
    if (!heating_register_due(fn, *dev)) {
      clear_register_reading(*dev, fn);
      continue;
    }
    const HeatingRead read =
        this->read_and_store_heating_register_(device_id, fn, nullptr, max_tries, /*follow_override=*/false);
    // A value is stored; a missed read or an answer the control read could not settle changes nothing and is asked
    // again.
    if (read != HeatingRead::EMPTY && read != HeatingRead::REPEATED)
      continue;
    IoDevice *current = this->registry_.get(device_id);
    if (current == nullptr)
      return;
    mark_register_reading_absent(*current, fn);
    if (read == HeatingRead::REPEATED) {
      ESP_LOGI(detail::TAG,
               "Device %s: %s repeats the previous answer, not a value of its own: its entity stays without a state",
               device_id.c_str(), device_register_name(fn));
    } else {
      ESP_LOGI(detail::TAG, "Device %s reports no value for %s: its entity stays without a state", device_id.c_str(),
               device_register_name(fn));
    }
  }
}

void HeaterController::read_heating_level_(const std::string &device_id, uint8_t max_tries) {
  const IoDevice *dev = this->registry_.get(device_id);
  IoFrame request;
  // The status read of the main parameter; the reply's main parameter is the heating level. The failure is
  // not a poll failure: the registers answered, and the next poll asks again.
  if (dev == nullptr || !create_status_mp_fp_read(request, this->node_id_, dev->node_id, dev->low_power))
    return;
  this->hub_.status_read(device_id, request, 0, max_tries);
}

bool HeaterController::poll_registers_(const std::string &device_id) {
  const IoDevice *dev = this->registry_.get(device_id);
  if (dev == nullptr)
    return false;
  // The registers one poll reads come from the device's profile, so there is no per-device list here.
  const HeatingProfile *profile = find_heating_profile(*dev);
  if (profile == nullptr || profile->path != HeatingControlPath::PRIVATE_REGISTERS)
    return false;

  return this->run_poll_(device_id, PollLadder::RUN_BY_POLL, [this, &device_id, profile](uint8_t max_tries) {
    return this->read_poll_registers_(device_id, *profile, max_tries);
  });
}

bool HeaterController::read_poll_registers_(const std::string &device_id, const HeatingProfile &profile,
                                            uint8_t max_tries) {
  // Each phase asks the reading table for its registers when it starts: what an earlier phase read (the mode, a
  // timed run's state) and what an entity asked for are then current.
  const auto reads_of = [this, &device_id](ReadingPoll policy) {
    const IoDevice *dev = this->registry_.get(device_id);
    return dev != nullptr ? device_poll_reads(*dev, policy) : HeaterPollList{};
  };

  bool ok = true;
  size_t answered = 0;
  for (const DeviceRegister fn : reads_of(ReadingPoll::EVERY_POLL)) {
    const HeatingRead read =
        this->read_and_store_heating_register_(device_id, fn, nullptr, max_tries, /*follow_override=*/false);
    // An answer that equals the one before it, which no proven register can control yet, stores nothing and is asked
    // again at the next poll; it is no failure of the link, so it does not stop the poll.
    if (read != HeatingRead::VALUE && read != HeatingRead::UNSETTLED) {
      ok = false;
      break;
    }
    answered++;
  }

  // The temperature in force is read only while the heater's own programme runs: outside it the register
  // holds no temperature, and the card needs no read.
  if (ok && profile.programme_period != nullptr)
    this->poll_temperature_in_force_(device_id, profile, max_tries, InForceEmptyAnswer::MARKS_ABSENT);

  // A setting the heater's own controller changes, or a part the heater may not have (a night light): read
  // every poll once the core registers answered, and a miss is not a poll failure (the next poll asks again).
  if (ok) {
    for (const DeviceRegister fn : reads_of(ReadingPoll::EVERY_POLL_MAY_MISS))
      this->read_heating_register(device_id, fn, nullptr, max_tries);
  }

  // The registers an entity of the YAML asks for (the central-heating mode, the occupancy detection and
  // presence, the energy total, a towel dryer's run timers) are read only where it is declared; a miss is not a
  // poll failure.
  if (ok)
    this->poll_asked_registers_(device_id, max_tries);

  // Properties and settings that rarely change are read until they hold a value. A miss here is not a poll
  // failure; the next poll asks again.
  if (ok) {
    for (const DeviceRegister fn : reads_of(ReadingPoll::ONCE_AFTER_BOOT))
      this->read_heating_register(device_id, fn, nullptr, max_tries);
  }

  // The heating level of a heater with a programme comes from its status read, in every mode: what a heater is
  // polled for depends on its profile alone, never on which entities the YAML declares.
  if (ok && profile.programme_period != nullptr && profile.programme_period->reports_level)
    this->read_heating_level_(device_id, max_tries);

  // Once the device has answered a read: the one-off model check. It runs even when a later register of
  // the poll failed, because a towel dryer declared on a radiator fails exactly there (its mode register
  // holds no value) and is what the check exists to point out.
  if (answered > 0)
    this->check_heater_model(device_id, max_tries);

  // A heater that asked for its clock is read and, when off, set once its registers answered (ADR 0144). The step has
  // no result: whatever it finds, the poll ends as it would without it.
  if (ok)
    this->check_heater_clock(device_id, max_tries);
  return ok;
}

// === Poll cadence ===

bool HeaterController::run_poll_(const std::string &device_id, PollLadder ladder, const PollBody &body) {
  const IoDevice *dev = this->registry_.get(device_id);
  if (dev == nullptr)
    return false;  // no longer registered: no timer either

  bool ok = false;
  if (*this->initialized_) {
    // The failure ladder lives in StatusPollPolicy and only runs inside a tracking window. Open one
    // unless one is already running: begin_tracking() resets the failure counters, which would flatten
    // the ladder to its first step on every retry.
    if (!this->policy_.is_tracking_active(device_id, millis()))
      this->policy_.begin_tracking(device_id, 0, millis());

    // A poll always runs inside a tracking window, so the ladder is its retry mechanism: the heater
    // try band (decisions::scheduled_poll_max_tries()), not a cover's settling plan.
    const uint8_t max_tries = decisions::scheduled_poll_max_tries(this->policy_.get_status_poll_failures(device_id),
                                                                  this->policy_.get_auth_poll_failures(device_id));
    ok = body(max_tries);
    if (ladder == PollLadder::RUN_BY_POLL) {
      if (ok) {
        this->policy_.clear(device_id);
      } else {
        this->hub_.poll_backoff(device_id, this->engine_.get_debug().saw_challenge);
      }
    }
  }
  // The regular cadence continues whatever this poll found, or whether it could run at all; a failed
  // poll is additionally retried sooner by the ladder above.
  this->schedule_poll(device_id, heater_poll_interval_ms(this->policy_.get_interval(device_id)));
  return ok;
}

bool HeaterController::poll_status_read_(const std::string &device_id) {
  // The status read's own failure ladder (execute_request_and_update_()) is the retry, so the poll
  // leaves the ladder to the body.
  return this->run_poll_(device_id, PollLadder::RUN_BY_BODY, [this, &device_id](uint8_t max_tries) {
    const IoDevice *current = this->registry_.get(device_id);
    IoFrame request;
    // The generic status request: no heater row carries TILT, so the cover's tilt variant never applies.
    if (current == nullptr || !create_get_status(request, this->node_id_, current->node_id, current->low_power))
      return false;
    return this->hub_.status_read(device_id, request, STATUS_RETRY_AFTER_FAIL_MS, max_tries);
  });
}

// === Water heater poll ===

bool HeaterController::poll_dhw_(const std::string &device_id) {
  const IoDevice *dev = this->registry_.get(device_id);
  if (dev == nullptr || !has_feature(dev->features, device_feature::WATER_HEATER))
    return false;

  return this->run_poll_(device_id, PollLadder::RUN_BY_POLL, [this, &device_id](uint8_t max_tries) {
    // The registers come from the reading table, asked for each phase when it starts: what an earlier read stored is
    // then current.
    const auto reads_of = [this, &device_id](ReadingPoll policy) {
      const IoDevice *current = this->registry_.get(device_id);
      return current != nullptr ? device_poll_reads(*current, policy) : HeaterPollList{};
    };

    // The status read answers the readings that are a status reply's parameters; a heater whose readings are all
    // registers has none to ask for.
    const IoDevice *polled = this->registry_.get(device_id);
    bool ok = polled != nullptr && (!device_has_status_reading(*polled) || this->read_dhw_status(device_id, max_tries));
    for (const DeviceRegister fn : reads_of(ReadingPoll::EVERY_POLL)) {
      if (!ok)
        break;
      ok = this->read_dhw_reading(device_id, fn, max_tries);
    }

    // The registers an entity of the YAML asks for (the hours, the air and the evaporator temperature, the tank's top)
    // are read only where it is declared; a heater under a kind that has the capability may still lack one, so a miss
    // is not a poll failure and an empty answer ends the asking until the next boot.
    if (ok)
      this->poll_asked_registers_(device_id, max_tries);

    // The brand and the shower range never change: read until they have been read once. A miss is not a poll failure.
    if (ok) {
      for (const DeviceRegister fn : reads_of(ReadingPoll::ONCE_AFTER_BOOT))
        this->read_dhw_reading(device_id, fn, max_tries);
    }

    // The name the heater reports, which never changes either: once after the hub starts, for a heater whose text
    // sensor shows it.
    if (ok)
      this->read_model_name_(device_id, max_tries);

    // The dates of a dated absence, while the away flag just read says one is held (ADR 0161), then the clock the
    // absence or the time slots run on, for a heater that asked (ADR 0162, ADR 0164), then the heating slots of a
    // heater whose entity shows them (ADR 0168). None has a result.
    if (ok) {
      this->read_dhw_absence_(device_id, max_tries);
      this->check_heater_clock(device_id, max_tries);
      this->poll_heating_slots(device_id, max_tries);
    }
    return ok;
  });
}

}  // namespace home_io_control
}  // namespace esphome
