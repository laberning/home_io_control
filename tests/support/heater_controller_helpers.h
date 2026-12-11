#pragma once

/// @file heater_controller_helpers.h
/// @brief Builders and readers the HeaterController tests of several files share: devices of each heater kind,
/// register-frame accessors, queued register replies and the register and mode constants of the heater families.
///
/// They work on a HeaterControllerFixture, so a test file names its subject and not the plumbing.

#include "heater_controller.h"
#include "device_dhw.h"
#include "device_heating.h"
#include "device_heating_profiles.h"

#include "heater_controller_fixture.h"
#include "test_helpers.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace heater_controller_test {

using namespace esphome::home_io_control;

inline IoDevice *make_heater(HeaterControllerFixture &fx) {
  IoDevice *dev = fx.add_device_of_kind(DeviceType::ELECTRICAL_HEATER, 1);
  EXPECT_NE(dev, nullptr);
  return dev;
}

inline IoDevice *make_towel_dryer(HeaterControllerFixture &fx) {
  IoDevice *dev = make_heater(fx);
  test::set_kind(*dev, DeviceType::ELECTRICAL_HEATER, 1, DeviceModel::TOWEL_DRYER);
  return dev;
}

inline IoDevice *make_water_heater(HeaterControllerFixture &fx) {
  DeviceConfig config;
  config.type = DeviceType::DOMESTIC_HOT_WATER;
  config.entity_class = DeviceCapabilityClass::WATER_HEATER;
  IoDevice *dev = fx.add_device(config);
  EXPECT_NE(dev, nullptr);
  return dev;
}

/// An Atlantic Calypso Split V2, a water heater model whose target is one of three fixed steps.
inline IoDevice *make_calypso_split(HeaterControllerFixture &fx) {
  DeviceConfig config;
  config.type = DeviceType::DOMESTIC_HOT_WATER;
  config.model = DeviceModel::CALYPSO_SPLIT;
  config.entity_class = DeviceCapabilityClass::WATER_HEATER;
  IoDevice *dev = fx.add_device(config);
  EXPECT_NE(dev, nullptr);
  return dev;
}

/// Write a water heater's mode as the water heater entity's queued request does: one mode step through
/// HeaterController::run_write(), which reads the target after the mode because the mode's row names it.
/// @return true when the heater acknowledged the mode.
inline bool write_water_heater_mode(HeaterController &controller, const std::string &device_id, DhwMode mode) {
  bool accepted = false;
  controller.run_write({device_id, {{.target = DeviceReading::HOT_WATER_MODE, .value = static_cast<float>(mode)}}},
                       [&accepted](const HeaterWriteReport &report) {
                         if (report.kind == HeaterWriteReportKind::STEP)
                           accepted = report.result == HeaterWriteStepResult::ACCEPTED;
                       });
  return accepted;
}

inline IoDevice *make_cover(HeaterControllerFixture &fx) { return fx.add_device_of_kind(DeviceType::ROLLER_SHUTTER); }

/// Register low byte of a sent CMD_WRITE_PRIVATE frame (payload `0C <dir> 01 <reg>` starts at offset 9).
inline uint8_t sent_register(const std::vector<uint8_t> &tx) { return tx.at(12); }

/// The payload bytes (from wire offset 9) of a sent frame.
inline std::vector<uint8_t> sent_payload(const std::vector<uint8_t> &tx, size_t len) {
  return std::vector<uint8_t>(tx.begin() + 9, tx.begin() + 9 + len);
}

/// A plan that writes one register and reads it back.
inline HeatingWritePlan register_plan(DeviceRegister fn, float value) {
  HeatingWritePlan plan;
  plan.kind = HeatingPlanKind::REGISTER;
  plan.register_fn = fn;
  plan.register_value = value;
  plan.read_back = true;
  return plan;
}

/// Queue the acknowledgement of a write of register @p reg and the read-back reply of @p tenths_lo / 0.
inline void queue_register_write_and_read_back(HeaterControllerFixture &fx, uint8_t reg, uint8_t write_lo,
                                               uint8_t back_lo) {
  fx.queue_register_ack({0x0C, 0x61, 0x01, reg, write_lo, 0x00});
  fx.queue_register_ack({0x0C, 0x60, 0x01, reg, back_lo, 0x00});
}

/// The registers a frame list read or wrote, in order.
inline std::vector<uint8_t> sent_registers(const HeaterControllerFixture &fx) {
  std::vector<uint8_t> registers;
  for (const auto &frame : fx.radio.get_sent_data())
    registers.push_back(sent_register(frame));
  return registers;
}

/// Queue the heater's reply to a read of register @p reg with the value bytes @p value.
inline void queue_read_reply(HeaterControllerFixture &fx, uint8_t reg, std::vector<uint8_t> value) {
  std::vector<uint8_t> payload = {0x0C, 0x60, 0x01, reg};
  payload.insert(payload.end(), value.begin(), value.end());
  fx.queue_register_ack(payload);
}

constexpr uint8_t RADIATOR_MODE = 0x00;
constexpr uint8_t RADIATOR_IN_FORCE = 0x2A;
constexpr uint8_t DRYER_MODE = 0x36;
constexpr uint8_t DRYER_TIMED_RUN = 0x3E;
constexpr uint8_t DRYER_IN_FORCE = 0x37;
constexpr uint8_t OVERRIDE_REGISTER = 0x1D;
constexpr uint8_t COMFORT_REGISTER = 0x03;
constexpr uint8_t ROOM_TEMPERATURE_REGISTER = 0x15;
constexpr uint8_t WORKING_RATE_REGISTER = 0x26;

/// How often the sent frames read one register.
inline std::ptrdiff_t reads_of(const HeaterControllerFixture &fx, uint8_t reg) {
  const auto registers = sent_registers(fx);
  return std::count(registers.begin(), registers.end(), reg);
}

/// The answers of a towel dryer's five core registers, each different from the one before it.
inline void queue_core_registers(HeaterControllerFixture &fx) {
  queue_read_reply(fx, ROOM_TEMPERATURE_REGISTER, {0x1B, 0x08});
  queue_read_reply(fx, COMFORT_REGISTER, {0xC3, 0x00});
  queue_read_reply(fx, DRYER_MODE, {0x01});
  queue_read_reply(fx, DRYER_TIMED_RUN, {0x00});
  queue_read_reply(fx, WORKING_RATE_REGISTER, {0x05});
}

constexpr uint8_t RADIATOR_HEAT = static_cast<uint8_t>(HeatingMode::MANUAL);
constexpr uint8_t RADIATOR_PROGRAMME = static_cast<uint8_t>(HeatingMode::PROG);
constexpr uint8_t DRYER_HEAT = static_cast<uint8_t>(TowelDryerMode::MANUAL);
constexpr uint8_t DRYER_PROGRAMME = static_cast<uint8_t>(TowelDryerMode::PROG);
constexpr uint8_t NO_TIMED_RUN = static_cast<uint8_t>(HeatingTemporaryState::NONE);
constexpr uint8_t TIMED_BOOST = static_cast<uint8_t>(HeatingTemporaryState::BOOST);

/// Queue the reads a radiator's target makes for its period, in an eco period: no override (`00 00`), 13.0 C in force,
/// comfort setpoint 19.0 C (value bytes are tenths of a degree, little endian).
inline void queue_radiator_eco_period(HeaterControllerFixture &fx) {
  queue_read_reply(fx, OVERRIDE_REGISTER, {0x00, 0x00});
  queue_read_reply(fx, RADIATOR_IN_FORCE, {0x82, 0x00});
  queue_read_reply(fx, COMFORT_REGISTER, {0xBE, 0x00});
}

/// Queue the reads a radiator's target makes for its period, in a comfort period: no override, and 19.0 C in force
/// equal to the comfort setpoint of 19.0 C. The comfort answer carries the bytes of the reply before it, so a heater
/// whose comfort register is not proven yet gets the control read of ADR 0104 (the mode register, whose answer has
/// another length, then the comfort setpoint again); @p control_mode is the mode that control read answers, and
/// without it neither reply is queued.
inline void queue_radiator_comfort_period(HeaterControllerFixture &fx,
                                          std::optional<uint8_t> control_mode = RADIATOR_PROGRAMME) {
  queue_read_reply(fx, OVERRIDE_REGISTER, {0x00, 0x00});
  queue_read_reply(fx, RADIATOR_IN_FORCE, {0xBE, 0x00});
  queue_read_reply(fx, COMFORT_REGISTER, {0xBE, 0x00});
  if (control_mode) {
    queue_read_reply(fx, RADIATOR_MODE, {*control_mode});
    queue_read_reply(fx, COMFORT_REGISTER, {0xBE, 0x00});
  }
}

/// The registers a radiator's target reads for its period, in order, in an eco period.
inline const std::vector<uint8_t> RADIATOR_ECO_PERIOD_READS = {OVERRIDE_REGISTER, RADIATOR_IN_FORCE, COMFORT_REGISTER};

}  // namespace heater_controller_test
