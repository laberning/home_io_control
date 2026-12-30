/// @file heater_write_sequences_test.cpp
/// @brief The frames and the shown states of every heater entity write, through the real hub (ADR 0141).
///
/// Each of the ten entities that write to a heater (the climate entity, the water heater entity, its boost switch, a
/// heater setting switch, a towel dryer's central-heating-mode switch and boost length number, the weather display's
/// two temperature numbers and its icon select, and the night light) is driven through a real hub on a scripted
/// MockRadio: one table row per case holds the entity call, the frames the hub is expected to send in order (command,
/// register, value, channel), the heater's answer to each, and the states the entity shows afterwards. Every case ends
/// with one helper that lets the hub finish its queued work, so the suite holds however the hub runs a write: the same
/// frames in the same order, and the same states, whether the entity's call runs the exchange itself or the hub runs it
/// from its queue.
///
/// The answers are the shapes the controller and hub tests script from captures of real heaters (an Atlantic radiator,
/// a Sauter Hekla and an Atlantic Calypso water heater); the values written are the ones their encoders produce.

#include "platform_climate.h"
#include "platform_climate_controls.h"
#include "platform_water_heater.h"
#include "proto_commands.h"
#include "device_dhw.h"
#include "device_heating.h"
#include "proto_private_registers.h"

#include "management_test_fixture.h"
#include "reading_store.h"
#include "water_heater_values.h"

#include <gtest/gtest.h>

#include <cmath>
#include <cstdio>
#include <functional>
#include <memory>
#include <ostream>
#include <optional>
#include <string>
#include <tuple>
#include <vector>

using namespace esphome::home_io_control;
using namespace management_test;

namespace {

using Bytes = std::vector<uint8_t>;

// === The script: what the hub sends and what the heater answers ===

/// A frame the heater sends back.
struct Reply {
  uint8_t cmd;
  Bytes payload;
};

/// One frame the hub is expected to send, and the heater's answer to it.
struct Frame {
  Bytes wire;  ///< Command byte, then the frame's data (register and value, or the EXECUTE's parameters).
  std::optional<Reply> reply;  ///< The answer; none leaves the frame unanswered.
  unsigned times{1};           ///< How often the frame is sent: an unanswered exchange sends it once per try.
  uint32_t channel{FREQ_CH2};  ///< The channel it goes out on.
};

constexpr uint8_t FAMILY_HEATER = 0x01;  ///< Third byte of a register frame of a heater.
constexpr uint8_t FAMILY_DHW = 0x00;     ///< Third byte of a register frame of a water heater.
constexpr uint8_t DIR_GET = 0x60;
constexpr uint8_t DIR_SET = 0x61;
/// Sends of a register exchange nobody answers; each try goes out on the next channel of the hop, so an unanswered
/// frame alternates between its own channel and CH1.
constexpr unsigned REGISTER_TRIES = EXCHANGE_RETRY_COUNT;
/// Sends of an EXECUTE nobody answers: the command plan's three tries, repeated for a command that is safe to repeat.
constexpr unsigned EXECUTE_TRIES = 9;

Bytes register_wire(uint8_t dir, uint8_t family, uint8_t reg, const Bytes &value) {
  Bytes wire = {CMD_WRITE_PRIVATE, 0x0C, dir, family, reg};
  wire.insert(wire.end(), value.begin(), value.end());
  return wire;
}

Reply ack(const Bytes &payload) { return {CMD_WRITE_PRIVATE_ACK, payload}; }
Reply private_answer(const Bytes &payload) { return {CMD_PRIVATE_RESP, payload}; }
/// The heater refuses (a result code in an error reply): the exchange ends at once, nothing is sent again.
Reply refusal() { return {CMD_ERROR_RESP, {RESULT_LIMITATION_BY_WIND}}; }

/// A register of a heater written, and the acknowledgement that echoes register and value.
Frame heater_write_acked(uint8_t reg, const Bytes &value) {
  Bytes echo = {0x0C, DIR_SET, FAMILY_HEATER, reg};
  echo.insert(echo.end(), value.begin(), value.end());
  return {register_wire(DIR_SET, FAMILY_HEATER, reg, value), ack(echo), 1};
}
Frame heater_write_refused(uint8_t reg, const Bytes &value) {
  return {register_wire(DIR_SET, FAMILY_HEATER, reg, value), refusal(), 1};
}
Frame heater_write_unanswered(uint8_t reg, const Bytes &value) {
  return {register_wire(DIR_SET, FAMILY_HEATER, reg, value), std::nullopt, REGISTER_TRIES};
}
/// A register of a heater read, and the answer carrying @p value.
Frame heater_read_answered(uint8_t reg, const Bytes &value) {
  Bytes echo = {0x0C, DIR_GET, FAMILY_HEATER, reg};
  echo.insert(echo.end(), value.begin(), value.end());
  return {register_wire(DIR_GET, FAMILY_HEATER, reg, {}), ack(echo), 1};
}
Frame heater_read_unanswered(uint8_t reg) {
  return {register_wire(DIR_GET, FAMILY_HEATER, reg, {}), std::nullopt, REGISTER_TRIES};
}

/// The same for the registers of a water heater (family 0).
Frame dhw_write_acked(uint8_t reg, const Bytes &value) {
  Bytes echo = {0x0C, DIR_SET, FAMILY_DHW, reg};
  echo.insert(echo.end(), value.begin(), value.end());
  return {register_wire(DIR_SET, FAMILY_DHW, reg, value), ack(echo), 1};
}
/// A water heater that acknowledges a write without keeping its value, as the Calypso does a duration (it acks 00).
Frame dhw_write_acked_with_zero(uint8_t reg, const Bytes &value) {
  return {register_wire(DIR_SET, FAMILY_DHW, reg, value), ack({0x0C, DIR_SET, FAMILY_DHW, reg, 0x00}), 1};
}
Frame dhw_write_refused(uint8_t reg, const Bytes &value) {
  return {register_wire(DIR_SET, FAMILY_DHW, reg, value), refusal(), 1};
}
Frame dhw_write_unanswered(uint8_t reg, const Bytes &value) {
  return {register_wire(DIR_SET, FAMILY_DHW, reg, value), std::nullopt, REGISTER_TRIES};
}
Frame dhw_read_answered(uint8_t reg, const Bytes &value) {
  Bytes echo = {0x0C, DIR_GET, FAMILY_DHW, reg};
  echo.insert(echo.end(), value.begin(), value.end());
  return {register_wire(DIR_GET, FAMILY_DHW, reg, {}), ack(echo), 1};
}
Frame dhw_read_unanswered(uint8_t reg) {
  return {register_wire(DIR_GET, FAMILY_DHW, reg, {}), std::nullopt, REGISTER_TRIES};
}

/// The status reply of a water heater that carries a main parameter only (the answer to a target EXECUTE).
Reply plain_status(uint16_t mp) {
  return private_answer({0x2D, 0x00, static_cast<uint8_t>(mp >> 8U), static_cast<uint8_t>(mp & 0xFFU), 0x00, 0x00});
}
/// The reply to the status read that asks for the operating words: the main parameter, the capabilities and the word.
Reply status_with_words(uint16_t mp, uint16_t fp16) {
  const uint16_t fp15 = DHW_CAPABILITY_AWAY | DHW_CAPABILITY_BOOST;
  return private_answer({0x05, 0x00, static_cast<uint8_t>(mp >> 8U), static_cast<uint8_t>(mp & 0xFFU), DHW_STATUS_FPI1,
                         DHW_STATUS_FPI2, 0x00, 0x00, static_cast<uint8_t>(fp15 >> 8U),
                         static_cast<uint8_t>(fp15 & 0xFFU), static_cast<uint8_t>(fp16 >> 8U),
                         static_cast<uint8_t>(fp16 & 0xFFU)});
}

/// The EXECUTE that sets a water heater's target to @p mp (main parameter only).
Frame dhw_target_execute(uint16_t mp, std::optional<Reply> reply, unsigned times = 1) {
  const Bytes wire = {CMD_EXECUTE, 0x01, 0x63, static_cast<uint8_t>(mp >> 8U), static_cast<uint8_t>(mp & 0xFFU),
                      0x00,        0x00};
  return {wire, reply, times};
}
/// The EXECUTE that sets a heating level (corpus thermor_pilot_wire_interface_exchange_heating_level_execute: main
/// parameter 0xFC00 plus the level, FP11 = 0xFFFF).
Frame level_execute(uint8_t level, std::optional<Reply> reply, unsigned times = 1) {
  const Bytes wire = {CMD_EXECUTE, 0x01, 0xE7, 0xFC, level, 0x00, 0x20, 0xFF, 0xFF};
  return {wire, reply, times};
}
/// The EXECUTE that sets the operating-mode word of a water heater (boost and away), the main parameter kept.
Frame dhw_word_execute(uint16_t word, std::optional<Reply> reply, unsigned times = 1) {
  const Bytes wire = {CMD_EXECUTE,
                      0x01,
                      0x63,
                      0xD4,
                      0x00,
                      0x00,
                      0x01,
                      static_cast<uint8_t>(word >> 8U),
                      static_cast<uint8_t>(word & 0xFFU)};
  return {wire, reply, times};
}
/// The status read of a water heater: the main parameter and the three functional parameters FPI2 selects (the
/// capabilities, the operating-mode word and one more), one status type each.
Frame dhw_status_read(std::optional<Reply> reply, unsigned times = 1) {
  const Bytes wire = {CMD_PRIVATE,
                      PRIVATE_STATUS_MP_FP,
                      DHW_STATUS_FPI1,
                      DHW_STATUS_FPI2,
                      STATUS_MP_FP_PARAM_TYPE,
                      STATUS_MP_FP_PARAM_TYPE,
                      STATUS_MP_FP_PARAM_TYPE};
  return {wire, reply, times};
}

/// The command byte and the data of a frame the codec builds, the way a case lists a frame it expects.
Bytes wire_of(const IoFrame &frame) {
  Bytes wire = {frame.cmd};
  wire.insert(wire.end(), frame.data, frame.data + frame.data_len);
  return wire;
}

/// The EXECUTE of a heater that carries a temperature or an alias in its main parameter, with functional parameter 9
/// (the mode flags). The bytes come from the codec the controller sends with, whose layout
/// tests/device/heating_main_parameter_test.cpp pins byte by byte.
Frame temperature_execute_with_mode_flags(uint16_t main_parameter, uint16_t mode_flags, std::optional<Reply> reply,
                                          unsigned times = 1) {
  const uint8_t own[NODE_ID_SIZE] = {};
  const uint8_t dst[NODE_ID_SIZE] = {};
  IoFrame frame{};
  create_execute_heating_with_mode_flags(frame, own, dst, false, main_parameter, mode_flags);
  return {wire_of(frame), reply, times};
}
/// The EXECUTE of a heater that carries a temperature or an alias in its main parameter alone, with no functional
/// parameter (a thermostat's preset).
Frame temperature_execute_main_parameter_only(uint16_t main_parameter, std::optional<Reply> reply, unsigned times = 1) {
  const uint8_t own[NODE_ID_SIZE] = {};
  const uint8_t dst[NODE_ID_SIZE] = {};
  IoFrame frame{};
  create_execute_heating_main_parameter(frame, own, dst, false, main_parameter);
  return {wire_of(frame), reply, times};
}
/// The same with functional parameter 16 (the heat pump's operating state).
Frame temperature_execute_with_fp16(uint16_t main_parameter, uint16_t fp16, std::optional<Reply> reply,
                                    unsigned times = 1) {
  const uint8_t own[NODE_ID_SIZE] = {};
  const uint8_t dst[NODE_ID_SIZE] = {};
  IoFrame frame{};
  create_execute_heating_with_fp16(frame, own, dst, false, main_parameter, fp16);
  return {wire_of(frame), reply, times};
}
/// The status read of the main parameter a register heater is asked for its heating level with (the period of its
/// programme).
Frame heating_level_status_read(std::optional<Reply> reply, unsigned times = 1) {
  const uint8_t own[NODE_ID_SIZE] = {};
  const uint8_t dst[NODE_ID_SIZE] = {};
  IoFrame frame{};
  create_status_mp_fp_read(frame, own, dst, false);
  return {wire_of(frame), reply, times};
}
/// A register of a heater read, and the answer that echoes it without a value: the heater does not hold it.
Frame heater_read_answered_empty(uint8_t reg) {
  return {register_wire(DIR_GET, FAMILY_HEATER, reg, {}), ack({0x0C, DIR_GET, FAMILY_HEATER, reg}), 1};
}

// === The rig: a real hub, a MockRadio and one entity ===

/// The entity a case drives. The climate entity comes in five profiles: the setpoint radiator (registers), the towel
/// dryer (registers of its own, with standard presets), the heating-level heater (an EXECUTE of a level), and the
/// two that carry a temperature or an alias in the EXECUTE's main parameter: the heating temperature interface and the
/// heat pump.
enum class Entity : uint8_t {
  CLIMATE,
  TOWEL_DRYER_CLIMATE,
  LEVEL_HEATER_CLIMATE,
  THERMOSTAT_CLIMATE,
  HEAT_PUMP_CLIMATE,
  WATER_HEATER,
  BOOST_SWITCH,
  SETTING_SWITCH,
  DURATION_NUMBER,
  WEATHER_MIN_NUMBER,
  WEATHER_MAX_NUMBER,
  WEATHER_SELECT,
  NIGHT_LIGHT
};

class SuiteHub : public TestableManagementComponent {
 public:
  using IOHomeControlComponent::process_pending_operation_;
};

struct TestableSettingSwitch : IOHomeHeaterSettingSwitch {
  explicit TestableSettingSwitch(DeviceReading reading) { this->set_reading(reading); }
  using IOHomeHeaterSettingSwitch::write_state;
};
struct TestableDurationNumber : IOHomeHeaterSettingNumber {
  explicit TestableDurationNumber(DeviceReading reading) { this->set_reading(reading); }
  using IOHomeHeaterSettingNumber::control;
};
struct TestableRunLengthNumber : IOHomeRunLengthNumber {
  explicit TestableRunLengthNumber(DeviceReading reading) { this->set_reading(reading); }
  using IOHomeRunLengthNumber::control;
};
struct TestableWeatherSelect : IOHomeHeaterSettingSelect {
  TestableWeatherSelect() { this->set_reading(DeviceReading::WEATHER_CONDITION); }
  using IOHomeHeaterSettingSelect::control;
};
struct TestableBoostSwitch : IOHomeDhwBoostSwitch {
  using IOHomeDhwBoostSwitch::write_state;
};

const char *climate_mode_name(esphome::climate::ClimateMode mode) {
  switch (mode) {
    case esphome::climate::CLIMATE_MODE_OFF:
      return "off";
    case esphome::climate::CLIMATE_MODE_HEAT:
      return "heat";
    case esphome::climate::CLIMATE_MODE_AUTO:
      return "auto";
    default:
      return "other";
  }
}

const char *water_heater_mode_label(esphome::water_heater::WaterHeaterMode mode) {
  switch (mode) {
    case esphome::water_heater::WATER_HEATER_MODE_OFF:
      return "off";
    case esphome::water_heater::WATER_HEATER_MODE_ECO:
      return "eco";
    case esphome::water_heater::WATER_HEATER_MODE_HEAT_PUMP:
      return "heat pump";
    case esphome::water_heater::WATER_HEATER_MODE_PERFORMANCE:
      return "performance";
    default:
      return "other";
  }
}

/// The preset a climate card shows: its custom preset, else its standard preset other than none, else "-".
std::string climate_preset_text(const IOHomeClimate &entity) {
  if (entity.has_custom_preset())
    return entity.get_custom_preset().c_str();
  if (!entity.preset.has_value() || *entity.preset == esphome::climate::CLIMATE_PRESET_NONE)
    return "-";
  switch (*entity.preset) {
    case esphome::climate::CLIMATE_PRESET_ECO:
      return "eco";
    case esphome::climate::CLIMATE_PRESET_BOOST:
      return "boost";
    case esphome::climate::CLIMATE_PRESET_COMFORT:
      return "comfort";
    case esphome::climate::CLIMATE_PRESET_AWAY:
      return "away";
    default:
      return "other";
  }
}

std::string number_text(float value) {
  if (std::isnan(value))
    return "?";
  char text[16];
  std::snprintf(text, sizeof(text), "%.1f", static_cast<double>(value));
  return text;
}

/// One entity on a real hub, with the radio scripted from a case.
class Rig {
 public:
  explicit Rig(Entity entity) : entity_(entity) {
    esphome::test_preferences::wipe();  // a board whose flash holds no saved setting
    setup_component(this->hub, this->radio);
    switch (entity) {
      case Entity::CLIMATE:
        this->climate = std::make_shared<IOHomeClimate>();
        this->bind_heater_(*this->climate);
        break;
      case Entity::TOWEL_DRYER_CLIMATE:
        this->climate = std::make_shared<IOHomeClimate>();
        this->climate->set_device_model(DeviceModel::TOWEL_DRYER);
        this->bind_heater_(*this->climate, DeviceModel::TOWEL_DRYER);
        break;
      case Entity::LEVEL_HEATER_CLIMATE:
        this->climate = std::make_shared<IOHomeClimate>();
        this->bind_heater_(*this->climate, DeviceModel::NONE, 0);
        break;
      case Entity::THERMOSTAT_CLIMATE:
        this->climate = std::make_shared<IOHomeClimate>();
        this->bind_heater_(*this->climate, DeviceModel::NONE, 0, DeviceType::HEATING_TEMPERATURE_INTERFACE);
        break;
      case Entity::HEAT_PUMP_CLIMATE:
        this->climate = std::make_shared<IOHomeClimate>();
        this->bind_heater_(*this->climate, DeviceModel::NONE, 0, DeviceType::HEAT_PUMP);
        break;
      case Entity::SETTING_SWITCH:
        this->heater = std::make_shared<IOHomeClimate>();
        this->bind_heater_(*this->heater);
        this->setting = std::make_shared<TestableSettingSwitch>(DeviceReading::OPEN_WINDOW_DETECTION);
        this->setting->set_parent(&this->hub);
        this->setting->set_device_id("ABC123");
        this->setting->setup();
        break;
      case Entity::DURATION_NUMBER:
        this->heater = std::make_shared<IOHomeClimate>();
        this->bind_heater_(*this->heater, DeviceModel::TOWEL_DRYER);
        this->duration = std::make_shared<TestableRunLengthNumber>(DeviceReading::BOOST_DURATION);
        this->duration->set_parent(&this->hub);
        this->duration->set_device_id("ABC123");
        this->duration->setup();
        break;
      case Entity::WEATHER_MIN_NUMBER:
      case Entity::WEATHER_MAX_NUMBER:
        this->heater = std::make_shared<IOHomeClimate>();
        this->bind_heater_(*this->heater, DeviceModel::TOWEL_DRYER);
        this->weather_number = std::make_shared<TestableDurationNumber>(entity == Entity::WEATHER_MIN_NUMBER
                                                                            ? DeviceReading::WEATHER_MIN_TEMPERATURE
                                                                            : DeviceReading::WEATHER_MAX_TEMPERATURE);
        this->weather_number->set_parent(&this->hub);
        this->weather_number->set_device_id("ABC123");
        this->weather_number->setup();
        break;
      case Entity::WEATHER_SELECT:
        this->heater = std::make_shared<IOHomeClimate>();
        this->bind_heater_(*this->heater, DeviceModel::TOWEL_DRYER);
        this->weather_select = std::make_shared<TestableWeatherSelect>();
        this->weather_select->set_parent(&this->hub);
        this->weather_select->set_device_id("ABC123");
        this->weather_select->setup();
        break;
      case Entity::NIGHT_LIGHT:
        this->heater = std::make_shared<IOHomeClimate>();
        this->bind_heater_(*this->heater, DeviceModel::HEATER_WITH_LIGHT);
        this->light = std::make_shared<IOHomeHeaterNightLight>();
        this->light_state = std::make_shared<esphome::light::LightState>();
        this->light->set_parent(&this->hub);
        this->light->set_device_id("ABC123");
        this->light->setup_state(this->light_state.get());
        this->light->setup();
        this->light->write_state(this->light_state.get());  // LightState's restore_mode at boot, swallowed
        break;
      case Entity::WATER_HEATER:
      case Entity::BOOST_SWITCH:
        this->water_heater = std::make_shared<IOHomeWaterHeater>();
        this->water_heater->set_parent(&this->hub);
        this->water_heater->set_device_id("ABC123");
        this->water_heater->set_device_type(DeviceType::DOMESTIC_HOT_WATER);
        this->water_heater->setup();
        test::set_kind(*this->hub.registry_.get("ABC123"), DeviceType::DOMESTIC_HOT_WATER);
        if (entity == Entity::BOOST_SWITCH) {
          this->boost = std::make_shared<TestableBoostSwitch>();
          this->boost->set_parent(&this->hub);
          this->boost->set_device_id("ABC123");
          this->boost->setup();
        }
        break;
    }
  }

  /// Edit the stored record of the device and notify, as a decoded reply does.
  void deliver(const std::function<void(IoDevice &)> &edit) {
    edit(*this->hub.registry_.get("ABC123"));
    this->hub.registry_.notify("ABC123");
  }

  /// What the entity shows, as one line.
  [[nodiscard]] std::string shown() const {
    char text[160];
    switch (this->entity_) {
      case Entity::CLIMATE:
      case Entity::TOWEL_DRYER_CLIMATE:
      case Entity::LEVEL_HEATER_CLIMATE:
      case Entity::THERMOSTAT_CLIMATE:
      case Entity::HEAT_PUMP_CLIMATE:
        std::snprintf(text, sizeof(text), "mode=%s preset=%s target=%s", climate_mode_name(this->climate->mode),
                      climate_preset_text(*this->climate).c_str(),
                      number_text(this->climate->target_temperature).c_str());
        break;
      case Entity::WATER_HEATER:
        std::snprintf(
            text, sizeof(text), "mode=%s target=%s away=%d", water_heater_mode_label(this->water_heater->get_mode()),
            number_text(this->water_heater->get_target_temperature()).c_str(), this->water_heater->is_away() ? 1 : 0);
        break;
      case Entity::BOOST_SWITCH:
        return this->boost->get_state() ? "boost on" : "boost off";
      case Entity::SETTING_SWITCH:
        return this->setting->get_state() ? "detection on" : "detection off";
      case Entity::DURATION_NUMBER:
        std::snprintf(text, sizeof(text), "boost duration %s",
                      this->duration->has_state() ? number_text(this->duration->state).c_str() : "-");
        break;
      case Entity::WEATHER_MIN_NUMBER:
      case Entity::WEATHER_MAX_NUMBER:
        std::snprintf(text, sizeof(text), "weather %s %s", this->entity_ == Entity::WEATHER_MIN_NUMBER ? "min" : "max",
                      this->weather_number->has_state() ? number_text(this->weather_number->state).c_str() : "-");
        break;
      case Entity::WEATHER_SELECT:
        std::snprintf(text, sizeof(text), "weather icon %s",
                      this->weather_select->get_state().empty() ? "-" : this->weather_select->get_state().c_str());
        break;
      case Entity::NIGHT_LIGHT:
        std::snprintf(text, sizeof(text), "%s %.0f%%", this->light_state->current_values.is_on() ? "on" : "off",
                      static_cast<double>(this->light_state->current_values.get_brightness()) * 100.0);
        break;
    }
    return text;
  }

  /// Let the hub finish what it holds: run its queued work, as its loop does, until the queue is empty and no radio
  /// work is running.
  void let_hub_finish() {
    for (int pass = 0; pass < 64 && (!this->hub.op_queue_.empty() || this->hub.radio_work_running()); ++pass)
      this->hub.process_pending_operation_();
  }

  /// Queue the heater's answers: each one is held until the frame it answers has been sent.
  void script(const std::vector<Frame> &frames) {
    int sent = 0;
    for (const Frame &frame : frames) {
      sent += static_cast<int>(frame.times);
      if (!frame.reply)
        continue;
      const int answered_after = sent - static_cast<int>(frame.times) + 1;
      this->radio.queue_rx_hold_until_sent(answered_after);
      this->radio.queue_rx(test::make_rx_packet(
          test::make_device_reply(this->hub.node_id_, frame.reply->cmd, frame.reply->payload, test::DEVICE_ABC123_ID)));
    }
  }

  SuiteHub hub;
  MockRadio radio;
  std::shared_ptr<IOHomeClimate> climate;  ///< The entity under test (CLIMATE).
  std::shared_ptr<IOHomeClimate> heater;   ///< The heater a companion belongs to.
  std::shared_ptr<TestableSettingSwitch> setting;
  std::shared_ptr<TestableRunLengthNumber> duration;       ///< The boost length number (DURATION_NUMBER).
  std::shared_ptr<TestableDurationNumber> weather_number;  ///< The weather display's minimum or maximum.
  std::shared_ptr<TestableWeatherSelect> weather_select;
  std::shared_ptr<IOHomeHeaterNightLight> light;
  std::shared_ptr<esphome::light::LightState> light_state;
  std::shared_ptr<IOHomeWaterHeater> water_heater;
  std::shared_ptr<TestableBoostSwitch> boost;

 private:
  void bind_heater_(IOHomeClimate &entity, DeviceModel model = DeviceModel::NONE, uint8_t subtype = 1,
                    DeviceType type = DeviceType::ELECTRICAL_HEATER) {
    entity.set_parent(&this->hub);
    entity.set_device_id("ABC123");
    entity.set_device_type(type);
    entity.set_subtype(subtype);
    entity.setup();
    // The hub holds the device since setup_component(): the declaration only names its kind.
    test::set_kind(*this->hub.registry_.get("ABC123"), type, subtype, model);
  }

  Entity entity_;
};

/// One row: an entity call, what the hub sends, and what the entity shows afterwards.
struct Case {
  const char *name;
  Entity entity;
  std::function<void(Rig &)> seed;  ///< What the hub holds of the device before the call; may be empty.
  std::function<void(Rig &)> call;  ///< The entity call.
  std::vector<Frame> frames;        ///< Every frame sent, in order, with the heater's answer.
  std::vector<std::string> shown;   ///< Every state the entity shows after the call, in order of change.
  /// The same with `optimistic_state: true`, where it differs from shown.
  std::optional<std::vector<std::string>> optimistic{};
  /// The frames with `optimistic_state: true` where they differ from frames: only a mode that sends the target the card
  /// shows, chosen while a newer target still waits.
  std::optional<std::vector<Frame>> optimistic_frames{};
};

/// The case's name in a failure message, in place of the bytes of its table row.
void PrintTo(const Case &c, std::ostream *os) { *os << c.name; }

// === Seeds and calls ===

void climate_call(Rig &rig, const std::function<void(esphome::climate::ClimateCall &)> &fill) {
  auto call = rig.climate->make_call();
  fill(call);
  call.perform();
}

void light_request(Rig &rig, bool on, float brightness) {
  rig.light_state->remote_values.set(on);
  rig.light_state->set_current_on(on);
  rig.light_state->set_current_brightness(brightness);
  rig.light->write_state(rig.light_state.get());
}

void seed_night_light(Rig &rig, int16_t on, float percent) {
  rig.deliver([on, percent](IoDevice &dev) {
    test::store_reading(dev, DeviceReading::NIGHT_LIGHT, on);
    test::store_reading(dev, DeviceReading::NIGHT_LIGHT_BRIGHTNESS, percent);
  });
}

void water_heater_call(Rig &rig, const std::function<void(esphome::water_heater::WaterHeaterCall &)> &fill) {
  auto call = rig.water_heater->make_call();
  fill(call);
  call.perform();
}

}  // namespace

// === The runner ===

namespace {

/// The frames of a script as text, one per line, each repeated as often as it is sent.
std::string describe_frames(const std::vector<Frame> &frames) {
  std::string text;
  for (const Frame &frame : frames) {
    for (unsigned i = 0; i < frame.times; ++i) {
      char channel[16];
      std::snprintf(channel, sizeof(channel), "@%u", static_cast<unsigned>(i % 2 == 0 ? frame.channel : FREQ_CH1));
      text += channel;
      for (const uint8_t byte : frame.wire) {
        char hex[8];
        std::snprintf(hex, sizeof(hex), " %02X", byte);
        text += hex;
      }
      text += "\n";
    }
  }
  return text;
}

std::vector<Frame> sent_frames(const Rig &rig) {
  std::vector<Frame> frames;
  const auto &sent = rig.radio.get_sent_data();
  const auto &configs = rig.radio.get_tx_configs();
  for (size_t i = 0; i < sent.size(); ++i)
    frames.push_back({Bytes(sent[i].begin() + 8, sent[i].end()), std::nullopt, 1, configs[i].freq_hz});
  return frames;
}

std::string lines(const std::vector<std::string> &values) {
  std::string text;
  for (const std::string &value : values)
    text += value + "\n";
  return text;
}

}  // namespace

/// A case, run with `optimistic_state:` off (shown states: Case::shown) and on (Case::optimistic).
class HeaterWriteSequence : public ::testing::TestWithParam<std::tuple<Case, bool>> {};

TEST_P(HeaterWriteSequence, SendsTheFramesInOrderAndShowsTheStatesInOrder) {
  const Case &c = std::get<0>(GetParam());
  const bool optimistic = std::get<1>(GetParam());
  Rig rig(c.entity);
  rig.hub.registry_.get("ABC123")->optimistic_state = optimistic;
  if (c.seed)
    c.seed(rig);
  const std::vector<Frame> &frames = optimistic && c.optimistic_frames ? *c.optimistic_frames : c.frames;
  rig.script(frames);
  std::vector<std::string> shown;
  std::string last = rig.shown();
  const auto note = [&] {
    const std::string now = rig.shown();
    if (now != last)
      shown.push_back(now);
    last = now;
  };
  rig.hub.register_device_callback([&](const std::string &, const IoDevice &) { note(); });

  c.call(rig);
  // A requested value shows with the call; without one, what the call itself shows is noted with the hub's first state.
  if (optimistic)
    note();
  rig.let_hub_finish();
  note();

  EXPECT_EQ(describe_frames(sent_frames(rig)), describe_frames(frames));
  EXPECT_EQ(lines(shown), lines(optimistic && c.optimistic ? *c.optimistic : c.shown));
  EXPECT_TRUE(rig.hub.op_queue_.empty()) << "the hub has nothing left to send";
  EXPECT_FALSE(rig.hub.radio_work_running());
}

// === The cases ===

namespace {

namespace cl = esphome::climate;
namespace wh = esphome::water_heater;

constexpr uint8_t REG_MODE = 0x00;
constexpr uint8_t REG_COMFORT = 0x03;
constexpr uint8_t REG_OVERRIDE = 0x1D;
constexpr uint8_t REG_TEMPORARY_STATE = 0x3E;
constexpr uint8_t REG_WINDOW_DETECTION = 0x06;
constexpr uint8_t REG_BOOST_DURATION = 0x3B;   ///< The last run's duration: read back, never written.
constexpr uint8_t REG_BOOST_REMAINING = 0x3A;  ///< The register a duration is written to.
constexpr uint8_t REG_DRYING_DURATION = 0x3D;
constexpr uint8_t REG_DRYING_REMAINING = 0x3C;
constexpr uint8_t REG_WEATHER_CONDITION = 0x49;
constexpr uint8_t REG_WEATHER_MINIMUM = 0x50;
constexpr uint8_t REG_WEATHER_MAXIMUM = 0x51;
constexpr uint8_t REG_NIGHT_LIGHT = 0x44;
constexpr uint8_t REG_NIGHT_LIGHT_BRIGHTNESS = 0x42;
constexpr uint8_t REG_DHW_MODE = 0x06;
constexpr uint8_t REG_DHW_BOOST_DURATION = 0x00;
constexpr uint8_t REG_DHW_AWAY_DURATION = 0x05;
constexpr uint16_t DHW_54_C = 0xA1E8;  ///< 54 C on the relative scale of the Calypso's target.

constexpr uint8_t REG_IN_FORCE = 0x2A;         ///< The radiator's temperature in force.
constexpr uint8_t REG_DRYER_MODE = 0x36;       ///< The towel dryer's mode.
constexpr uint8_t REG_DRYER_TIMED_RUN = 0x3E;  ///< The towel dryer's timed run (boost, drying).
constexpr uint8_t REG_DRYER_IN_FORCE = 0x37;   ///< The towel dryer's temperature in force.
constexpr uint16_t THERMOSTAT_20_C =
    25600;  ///< 20 C over the default encoding range (tests/device/heating_main_parameter_test.cpp).
constexpr uint16_t THERMOSTAT_18_C = 24747;  ///< 18 C over the same range (-40 C to 80 C over 0xC800 steps).
constexpr uint16_t THERMOSTAT_ECO_MP =
    heating_prefixed_main_parameter(HEATING_ALIAS_MP_PREFIX, heating_alias::THERMOSTAT_ECO);
constexpr uint16_t HEAT_PUMP_ECO_MP = 0xD812;      ///< The heat pump's eco alias.
constexpr uint16_t HEAT_PUMP_SETBACK_MP = 0xD80E;  ///< The heat pump's "Setback" alias.
/// The comfort alias a thermostat's auto and a heat pump's heat send.
constexpr uint16_t COMFORT_ALIAS_MP = heating_prefixed_main_parameter(HEATING_ALIAS_MP_PREFIX, heating_alias::COMFORT);
constexpr uint16_t THERMOSTAT_AUTO_MP = COMFORT_ALIAS_MP;
constexpr uint16_t HEAT_PUMP_COMFORT_MP = COMFORT_ALIAS_MP;

constexpr uint8_t MODE_AUTO = static_cast<uint8_t>(HeatingMode::AUTO);
constexpr uint8_t MODE_MANUAL = static_cast<uint8_t>(HeatingMode::MANUAL);
constexpr uint8_t MODE_PROG = static_cast<uint8_t>(HeatingMode::PROG);

/// A radiator that reports its mode and a comfort setpoint of 19 C; no temperature in force (the radiator has none).
void seed_radiator(Rig &rig, HeatingMode mode, InForceSupport in_force = InForceSupport::ABSENT) {
  rig.deliver([mode, in_force](IoDevice &dev) {
    test::set_in_force_support(dev, in_force);
    test::store_reading(dev, DeviceReading::MODE, static_cast<int16_t>(mode));
    test::store_reading(dev, DeviceReading::SETPOINT, 19.0F);
  });
}

constexpr uint8_t DRYER_PROG = static_cast<uint8_t>(TowelDryerMode::PROG);
constexpr uint8_t DRYER_HEAT = static_cast<uint8_t>(TowelDryerMode::MANUAL);
constexpr uint8_t DRYER_NO_TIMED_RUN = static_cast<uint8_t>(HeatingTemporaryState::NONE);

/// A radiator whose programme runs and that has reported a temperature in force of 17.5 C.
void seed_programme_radiator(Rig &rig) {
  seed_radiator(rig, HeatingMode::PROG, InForceSupport::REPORTED);
  rig.deliver([](IoDevice &dev) { test::store_reading(dev, DeviceReading::TEMPERATURE_IN_FORCE, 17.5F); });
}

/// A towel dryer in its programme with no timed run, in an eco period, with a temperature in force of 16.5 C.
void seed_programme_dryer(Rig &rig) {
  rig.deliver([](IoDevice &dev) {
    test::store_programme_readings(dev, TowelDryerMode::PROG, HeatingTemporaryState::NONE, 16.5F, heating_level::ECO);
    test::set_in_force_support(dev, InForceSupport::REPORTED);
  });
}

/// The device's temperature encoding range, as the hub stores the YAML `min_temperature:` and `max_temperature:`.
void narrow_range(Rig &rig, float min_c, float max_c) {
  rig.deliver([min_c, max_c](IoDevice &dev) {
    dev.temperature_range_min_c = min_c;
    dev.temperature_range_max_c = max_c;
  });
}

/// A heating temperature interface that reports a setpoint of @p setpoint_c.
void seed_thermostat(Rig &rig, float setpoint_c) {
  rig.deliver([setpoint_c](IoDevice &dev) { test::store_reading(dev, DeviceReading::STATUS_SETPOINT, setpoint_c); });
}

/// The reads a radiator's target makes for its period: no override, 17.5 C in force against the comfort setpoint of
/// 19.0 C, which is an eco period.
std::vector<Frame> radiator_eco_period_reads() {
  return {heater_read_answered(REG_OVERRIDE, {0x00, 0x00}), heater_read_answered(REG_IN_FORCE, {0xAF, 0x00}),
          heater_read_answered(REG_COMFORT, {0xBE, 0x00})};
}

/// The frames of @p parts, one after the other.
std::vector<Frame> in_sequence(std::initializer_list<std::vector<Frame>> parts) {
  std::vector<Frame> all;
  for (const std::vector<Frame> &part : parts)
    all.insert(all.end(), part.begin(), part.end());
  return all;
}

std::function<void(Rig &)> radiator_in(HeatingMode mode) {
  return [mode](Rig &rig) { seed_radiator(rig, mode); };
}

std::function<void(Rig &)> set_mode(cl::ClimateMode mode) {
  return [mode](Rig &rig) { climate_call(rig, [mode](auto &call) { call.set_mode(mode); }); };
}

std::function<void(Rig &)> set_preset(cl::ClimatePreset preset) {
  return [preset](Rig &rig) { climate_call(rig, [preset](auto &call) { call.set_preset(preset); }); };
}

std::function<void(Rig &)> set_target(float target_c) {
  return [target_c](Rig &rig) { climate_call(rig, [target_c](auto &call) { call.set_target_temperature(target_c); }); };
}

std::function<void(Rig &)> set_water_heater_mode(wh::WaterHeaterMode mode) {
  return [mode](Rig &rig) { water_heater_call(rig, [mode](auto &call) { call.set_mode(mode); }); };
}

std::function<void(Rig &)> set_boost(bool on) {
  return [on](Rig &rig) { rig.boost->write_state(on); };
}

void seed_water_heater(Rig &rig, const test::WaterHeaterValues &values) {
  rig.deliver([&values](IoDevice &dev) { test::seed_water_heater(dev, values); });
}

std::function<void(Rig &)> night_light_holds(int16_t on, float percent) {
  return [on, percent](Rig &rig) { seed_night_light(rig, on, percent); };
}

std::vector<Case> all_cases() {
  std::vector<Case> cases;

  // --- Heater setting switch: one write, one read-back ---
  cases.push_back(
      {.name = "SettingSwitchOnAccepted",
       .entity = Entity::SETTING_SWITCH,
       .seed = nullptr,
       .call = [](Rig &rig) { rig.setting->write_state(true); },
       .frames = {heater_write_acked(REG_WINDOW_DETECTION, {0x01}), heater_read_answered(REG_WINDOW_DETECTION, {0x01})},
       .shown = {"detection on"}});
  cases.push_back(
      {.name = "SettingSwitchOffAccepted",
       .entity = Entity::SETTING_SWITCH,
       .seed =
           [](Rig &rig) {
             rig.deliver([](IoDevice &dev) { test::store_reading(dev, DeviceReading::OPEN_WINDOW_DETECTION, 1); });
           },
       .call = [](Rig &rig) { rig.setting->write_state(false); },
       .frames = {heater_write_acked(REG_WINDOW_DETECTION, {0x00}), heater_read_answered(REG_WINDOW_DETECTION, {0x00})},
       .shown = {"detection off"}});
  cases.push_back({.name = "SettingSwitchOnRefused",
                   .entity = Entity::SETTING_SWITCH,
                   .seed = nullptr,
                   .call = [](Rig &rig) { rig.setting->write_state(true); },
                   .frames = {heater_write_refused(REG_WINDOW_DETECTION, {0x01})},
                   .shown = {}});
  cases.push_back({.name = "SettingSwitchOnUnanswered",
                   .entity = Entity::SETTING_SWITCH,
                   .seed = nullptr,
                   .call = [](Rig &rig) { rig.setting->write_state(true); },
                   .frames = {heater_write_unanswered(REG_WINDOW_DETECTION, {0x01})},
                   .shown = {}});
  cases.push_back(
      {.name = "SettingSwitchOnReadBackUnanswered",
       .entity = Entity::SETTING_SWITCH,
       .seed = nullptr,
       .call = [](Rig &rig) { rig.setting->write_state(true); },
       .frames = {heater_write_acked(REG_WINDOW_DETECTION, {0x01}), heater_read_unanswered(REG_WINDOW_DETECTION)},
       .shown = {}});

  // --- A towel dryer's boost length number (ADR 0153): the number shows the value the user set, at once. While the
  // dryer reports a boost on, the value is also written as one byte of minutes to the register that counts the run down
  // (experimental), then the duration register is read back, which the sensor shows; the maximum the dryer reported
  // only bounds it. With no run on nothing is sent. ---
  const auto dryer_runs_boost = [](float minutes, float maximum) {
    return [minutes, maximum](Rig &rig) {
      rig.deliver([minutes, maximum](IoDevice &dev) {
        test::store_reading(dev, DeviceReading::BOOST_DURATION, minutes);
        test::store_reading(dev, DeviceReading::BOOST_DURATION_LIMIT, maximum);
        test::store_reading(dev, DeviceReading::TEMPORARY_STATE, static_cast<int16_t>(HeatingTemporaryState::BOOST));
      });
    };
  };
  cases.push_back({.name = "DurationNumberDuringABoostWritesTheTimeLeft",
                   .entity = Entity::DURATION_NUMBER,
                   .seed = dryer_runs_boost(60.0F, 60.0F),
                   .call = [](Rig &rig) { rig.duration->control(20.0F); },
                   .frames = {heater_write_acked(REG_BOOST_REMAINING, {0x14}),
                              heater_read_answered(REG_BOOST_DURATION, {0x14, 0x3C})},
                   .shown = {"boost duration 20.0"}});
  cases.push_back({.name = "DurationNumberDuringABoostTheDryerKeepsAnotherValueAndTheSettingStays",
                   .entity = Entity::DURATION_NUMBER,
                   .seed = dryer_runs_boost(60.0F, 60.0F),
                   .call = [](Rig &rig) { rig.duration->control(20.0F); },
                   .frames = {heater_write_acked(REG_BOOST_REMAINING, {0x14}),
                              heater_read_answered(REG_BOOST_DURATION, {0x3C, 0x3C})},
                   .shown = {"boost duration 20.0"}});
  cases.push_back({.name = "DurationNumberDuringABoostRefused",
                   .entity = Entity::DURATION_NUMBER,
                   .seed = dryer_runs_boost(60.0F, 60.0F),
                   .call = [](Rig &rig) { rig.duration->control(20.0F); },
                   .frames = {heater_write_refused(REG_BOOST_REMAINING, {0x14})},
                   .shown = {"boost duration 20.0"}});
  cases.push_back({.name = "DurationNumberDuringABoostUnanswered",
                   .entity = Entity::DURATION_NUMBER,
                   .seed = dryer_runs_boost(60.0F, 60.0F),
                   .call = [](Rig &rig) { rig.duration->control(20.0F); },
                   .frames = {heater_write_unanswered(REG_BOOST_REMAINING, {0x14})},
                   .shown = {"boost duration 20.0"}});
  cases.push_back(
      {.name = "DurationNumberDuringABoostReadBackUnanswered",
       .entity = Entity::DURATION_NUMBER,
       .seed = dryer_runs_boost(60.0F, 60.0F),
       .call = [](Rig &rig) { rig.duration->control(20.0F); },
       .frames = {heater_write_acked(REG_BOOST_REMAINING, {0x14}), heater_read_unanswered(REG_BOOST_DURATION)},
       .shown = {"boost duration 20.0"}});
  cases.push_back({.name = "DurationNumberDuringABoostWithoutAReportedMaximumSendsNothing",
                   .entity = Entity::DURATION_NUMBER,
                   .seed =
                       [](Rig &rig) {
                         rig.deliver([](IoDevice &dev) {
                           test::store_reading(dev, DeviceReading::TEMPORARY_STATE,
                                               static_cast<int16_t>(HeatingTemporaryState::BOOST));
                         });
                       },
                   .call = [](Rig &rig) { rig.duration->control(20.0F); },
                   .frames = {},
                   .shown = {"boost duration 20.0"}});
  cases.push_back({.name = "DurationNumberDuringABoostAboveTheReportedMaximumSendsNothing",
                   .entity = Entity::DURATION_NUMBER,
                   .seed = dryer_runs_boost(15.0F, 35.0F),
                   .call = [](Rig &rig) { rig.duration->control(36.0F); },
                   .frames = {},
                   .shown = {"boost duration 36.0"}});
  cases.push_back({.name = "DurationNumberWhileNoRunIsOnSendsNothingAndKeepsTheValue",
                   .entity = Entity::DURATION_NUMBER,
                   .seed =
                       [](Rig &rig) {
                         rig.deliver([](IoDevice &dev) {
                           test::store_reading(dev, DeviceReading::BOOST_DURATION_LIMIT, 60);
                           test::store_reading(dev, DeviceReading::TEMPORARY_STATE,
                                               static_cast<int16_t>(HeatingTemporaryState::NONE));
                         });
                       },
                   .call = [](Rig &rig) { rig.duration->control(20.0F); },
                   .frames = {},
                   .shown = {"boost duration 20.0"}});
  cases.push_back({.name = "DurationNumberWhileADryingRunIsOnSendsNothing",
                   .entity = Entity::DURATION_NUMBER,
                   .seed =
                       [](Rig &rig) {
                         rig.deliver([](IoDevice &dev) {
                           test::store_reading(dev, DeviceReading::BOOST_DURATION_LIMIT, 60);
                           test::store_reading(dev, DeviceReading::TEMPORARY_STATE,
                                               static_cast<int16_t>(HeatingTemporaryState::DRYING));
                         });
                       },
                   .call = [](Rig &rig) { rig.duration->control(20.0F); },
                   .frames = {},
                   .shown = {"boost duration 20.0"}});

  // --- A run started from the card lasts the set length (ADR 0153, experimental): after the start is acknowledged and
  // its read-back shows the run on, the length goes to the run's time-left register and the duration register is read
  // back. Without a set length, or when the start is not confirmed, nothing more is sent. ---
  const auto length_set = [](float boost_min, float drying_min) {
    return [boost_min, drying_min](Rig &rig) {
      rig.deliver([](IoDevice &dev) {
        test::store_reading(dev, DeviceReading::BOOST_DURATION_LIMIT, 60);
        test::store_reading(dev, DeviceReading::DRYING_DURATION_LIMIT, 120);
      });
      if (boost_min > 0.0F)
        rig.hub.set_run_length("ABC123", DeviceReading::BOOST_DURATION, boost_min);
      if (drying_min > 0.0F)
        rig.hub.set_run_length("ABC123", DeviceReading::DRYING_DURATION, drying_min);
    };
  };
  cases.push_back(
      {.name = "ClimateTowelDryerBoostPresetWithASetLengthWritesTheTimeLeft",
       .entity = Entity::TOWEL_DRYER_CLIMATE,
       .seed = length_set(20.0F, 0.0F),
       .call = set_preset(cl::CLIMATE_PRESET_BOOST),
       .frames = {heater_write_acked(REG_TEMPORARY_STATE, {0x01}), heater_read_answered(REG_TEMPORARY_STATE, {0x01}),
                  heater_write_acked(REG_BOOST_REMAINING, {0x14}),
                  heater_read_answered(REG_BOOST_DURATION, {0x14, 0x3C})},
       .shown = {"mode=off preset=boost target=?"}});
  cases.push_back(
      {.name = "ClimateTowelDryerDryingPresetWithASetLengthWritesTheTimeLeft",
       .entity = Entity::TOWEL_DRYER_CLIMATE,
       .seed = length_set(20.0F, 90.0F),
       .call = [](Rig &rig) { climate_call(rig, [](auto &call) { call.set_preset(std::string("Drying")); }); },
       .frames = {heater_write_acked(REG_TEMPORARY_STATE, {0x02}), heater_read_answered(REG_TEMPORARY_STATE, {0x02}),
                  heater_write_acked(REG_DRYING_REMAINING, {0x5A}),
                  heater_read_answered(REG_DRYING_DURATION, {0x5A, 0x78})},
       .shown = {"mode=off preset=Drying target=?"}});
  cases.push_back(
      {.name = "ClimateTowelDryerBoostPresetWithOnlyTheDryingLengthSetWritesNothingMore",
       .entity = Entity::TOWEL_DRYER_CLIMATE,
       .seed = length_set(0.0F, 90.0F),
       .call = set_preset(cl::CLIMATE_PRESET_BOOST),
       .frames = {heater_write_acked(REG_TEMPORARY_STATE, {0x01}), heater_read_answered(REG_TEMPORARY_STATE, {0x01})},
       .shown = {"mode=off preset=boost target=?"}});
  cases.push_back(
      {.name = "ClimateTowelDryerBoostPresetUnansweredWritesNoLength",
       .entity = Entity::TOWEL_DRYER_CLIMATE,
       .seed = length_set(20.0F, 0.0F),
       .call = set_preset(cl::CLIMATE_PRESET_BOOST),
       .frames = {heater_write_unanswered(REG_TEMPORARY_STATE, {0x01})},
       .shown = {},
       .optimistic = std::vector<std::string>{"mode=off preset=boost target=?", "mode=off preset=- target=?"}});
  cases.push_back(
      {.name = "ClimateTowelDryerBoostPresetReadBackNotOnWritesNoLength",
       .entity = Entity::TOWEL_DRYER_CLIMATE,
       .seed = length_set(20.0F, 0.0F),
       .call = set_preset(cl::CLIMATE_PRESET_BOOST),
       .frames = {heater_write_acked(REG_TEMPORARY_STATE, {0x01}), heater_read_answered(REG_TEMPORARY_STATE, {0x00})},
       .shown = {},
       .optimistic = std::vector<std::string>{"mode=off preset=boost target=?", "mode=off preset=- target=?"}});
  cases.push_back(
      {.name = "ClimateTowelDryerBoostPresetWithALengthAboveTheMaximumWritesNoLength",
       .entity = Entity::TOWEL_DRYER_CLIMATE,
       .seed =
           [](Rig &rig) {
             rig.deliver([](IoDevice &dev) { test::store_reading(dev, DeviceReading::BOOST_DURATION_LIMIT, 35); });
             rig.hub.set_run_length("ABC123", DeviceReading::BOOST_DURATION, 40.0F);
           },
       .call = set_preset(cl::CLIMATE_PRESET_BOOST),
       .frames = {heater_write_acked(REG_TEMPORARY_STATE, {0x01}), heater_read_answered(REG_TEMPORARY_STATE, {0x01})},
       .shown = {"mode=off preset=boost target=?"}});
  cases.push_back(
      {.name = "ClimateTowelDryerBoostPresetWhoseLengthWriteIsRefusedStaysAStartedBoost",
       .entity = Entity::TOWEL_DRYER_CLIMATE,
       .seed = length_set(20.0F, 0.0F),
       .call = set_preset(cl::CLIMATE_PRESET_BOOST),
       .frames = {heater_write_acked(REG_TEMPORARY_STATE, {0x01}), heater_read_answered(REG_TEMPORARY_STATE, {0x01}),
                  heater_write_refused(REG_BOOST_REMAINING, {0x14})},
       .shown = {"mode=off preset=boost target=?"}});

  // --- A towel dryer's weather display (issue #285): each register is written on its own, as the vendor bridge writes
  // it, and read back. The frames are the bridge's: -3 is FD, 14 is 0E, the icon `cloud` is code 6. ---
  const auto dryer_shows_forecast = [](DeviceReading reading, float value) {
    return [reading, value](Rig &rig) {
      rig.deliver([reading, value](IoDevice &dev) { test::store_reading(dev, reading, value); });
    };
  };
  cases.push_back(
      {.name = "WeatherMinimumBelowZeroAccepted",
       .entity = Entity::WEATHER_MIN_NUMBER,
       .seed = dryer_shows_forecast(DeviceReading::WEATHER_MIN_TEMPERATURE, 2.0F),
       .call = [](Rig &rig) { rig.weather_number->control(-3.0F); },
       .frames = {heater_write_acked(REG_WEATHER_MINIMUM, {0xFD}), heater_read_answered(REG_WEATHER_MINIMUM, {0xFD})},
       .shown = {"weather min -3.0"}});
  cases.push_back(
      {.name = "WeatherMinimumOfMinusOneIsTheByteFFAndShownAsMinusOne",
       .entity = Entity::WEATHER_MIN_NUMBER,
       .seed = dryer_shows_forecast(DeviceReading::WEATHER_MIN_TEMPERATURE, 2.0F),
       .call = [](Rig &rig) { rig.weather_number->control(-1.0F); },
       .frames = {heater_write_acked(REG_WEATHER_MINIMUM, {0xFF}), heater_read_answered(REG_WEATHER_MINIMUM, {0xFF})},
       .shown = {"weather min -1.0"}});
  cases.push_back(
      {.name = "WeatherMaximumAccepted",
       .entity = Entity::WEATHER_MAX_NUMBER,
       .seed = nullptr,
       .call = [](Rig &rig) { rig.weather_number->control(14.0F); },
       .frames = {heater_write_acked(REG_WEATHER_MAXIMUM, {0x0E}), heater_read_answered(REG_WEATHER_MAXIMUM, {0x0E})},
       .shown = {"weather max 14.0"}});
  cases.push_back(
      {.name = "WeatherMaximumTheDryerKeepsAnotherValueAndShowsIt",
       .entity = Entity::WEATHER_MAX_NUMBER,
       .seed = dryer_shows_forecast(DeviceReading::WEATHER_MAX_TEMPERATURE, 8.0F),
       .call = [](Rig &rig) { rig.weather_number->control(14.0F); },
       .frames = {heater_write_acked(REG_WEATHER_MAXIMUM, {0x0E}), heater_read_answered(REG_WEATHER_MAXIMUM, {0x09})},
       .shown = {"weather max 9.0"},
       .optimistic = std::vector<std::string>{"weather max 14.0", "weather max 9.0"}});
  cases.push_back({.name = "WeatherMaximumRefused",
                   .entity = Entity::WEATHER_MAX_NUMBER,
                   .seed = dryer_shows_forecast(DeviceReading::WEATHER_MAX_TEMPERATURE, 8.0F),
                   .call = [](Rig &rig) { rig.weather_number->control(14.0F); },
                   .frames = {heater_write_refused(REG_WEATHER_MAXIMUM, {0x0E})},
                   .shown = {},
                   .optimistic = std::vector<std::string>{"weather max 14.0", "weather max 8.0"}});
  cases.push_back({.name = "WeatherMaximumUnanswered",
                   .entity = Entity::WEATHER_MAX_NUMBER,
                   .seed = dryer_shows_forecast(DeviceReading::WEATHER_MAX_TEMPERATURE, 8.0F),
                   .call = [](Rig &rig) { rig.weather_number->control(14.0F); },
                   .frames = {heater_write_unanswered(REG_WEATHER_MAXIMUM, {0x0E})},
                   .shown = {},
                   .optimistic = std::vector<std::string>{"weather max 14.0", "weather max 8.0"}});
  cases.push_back(
      {.name = "WeatherMaximumReadBackUnanswered",
       .entity = Entity::WEATHER_MAX_NUMBER,
       .seed = dryer_shows_forecast(DeviceReading::WEATHER_MAX_TEMPERATURE, 8.0F),
       .call = [](Rig &rig) { rig.weather_number->control(14.0F); },
       .frames = {heater_write_acked(REG_WEATHER_MAXIMUM, {0x0E}), heater_read_unanswered(REG_WEATHER_MAXIMUM)},
       .shown = {},
       .optimistic = std::vector<std::string>{"weather max 14.0"}});
  cases.push_back({.name = "WeatherMinimumWithAFractionSendsNothing",
                   .entity = Entity::WEATHER_MIN_NUMBER,
                   .seed = nullptr,
                   .call = [](Rig &rig) { rig.weather_number->control(-2.5F); },
                   .frames = {},
                   .shown = {},
                   .optimistic = std::vector<std::string>{"weather min -2.5", "weather min ?"}});
  cases.push_back({.name = "WeatherMaximumOutsideTheByteSendsNothing",
                   .entity = Entity::WEATHER_MAX_NUMBER,
                   .seed = nullptr,
                   .call = [](Rig &rig) { rig.weather_number->control(128.0F); },
                   .frames = {},
                   .shown = {},
                   .optimistic = std::vector<std::string>{"weather max 128.0", "weather max ?"}});
  cases.push_back({.name = "WeatherIconCloudSendsTheCodeTheBridgeSendsAndShowsTheName",
                   .entity = Entity::WEATHER_SELECT,
                   .seed = dryer_shows_forecast(DeviceReading::WEATHER_CONDITION, 1.0F),
                   .call = [](Rig &rig) { rig.weather_select->control("cloud"); },
                   .frames = {heater_write_acked(REG_WEATHER_CONDITION, {0x06}),
                              heater_read_answered(REG_WEATHER_CONDITION, {0x06})},
                   .shown = {"weather icon cloud"}});
  cases.push_back({.name = "WeatherIconWithoutAnIconSendsCodeZero",
                   .entity = Entity::WEATHER_SELECT,
                   .seed = dryer_shows_forecast(DeviceReading::WEATHER_CONDITION, 6.0F),
                   .call = [](Rig &rig) { rig.weather_select->control("none"); },
                   .frames = {heater_write_acked(REG_WEATHER_CONDITION, {0x00}),
                              heater_read_answered(REG_WEATHER_CONDITION, {0x00})},
                   .shown = {"weather icon none"}});
  cases.push_back({.name = "WeatherIconAnIconOfAPairSendsItsFirstCodeAndShowsTheSecondOneAsTheSameName",
                   .entity = Entity::WEATHER_SELECT,
                   .seed = nullptr,
                   .call = [](Rig &rig) { rig.weather_select->control("cloud_storm"); },
                   .frames = {heater_write_acked(REG_WEATHER_CONDITION, {0x0F}),
                              heater_read_answered(REG_WEATHER_CONDITION, {0x10})},
                   .shown = {"weather icon cloud_storm"}});
  cases.push_back({.name = "WeatherIconReadBackWithACodeAboveTwentyKeepsTheStateShown",
                   .entity = Entity::WEATHER_SELECT,
                   .seed = dryer_shows_forecast(DeviceReading::WEATHER_CONDITION, 1.0F),
                   .call = [](Rig &rig) { rig.weather_select->control("cloud"); },
                   .frames = {heater_write_acked(REG_WEATHER_CONDITION, {0x06}),
                              heater_read_answered(REG_WEATHER_CONDITION, {0x15})},
                   .shown = {},
                   .optimistic = std::vector<std::string>{"weather icon cloud", "weather icon sun"}});
  cases.push_back({.name = "WeatherIconRefused",
                   .entity = Entity::WEATHER_SELECT,
                   .seed = dryer_shows_forecast(DeviceReading::WEATHER_CONDITION, 1.0F),
                   .call = [](Rig &rig) { rig.weather_select->control("cloud"); },
                   .frames = {heater_write_refused(REG_WEATHER_CONDITION, {0x06})},
                   .shown = {},
                   .optimistic = std::vector<std::string>{"weather icon cloud", "weather icon sun"}});
  cases.push_back({.name = "WeatherIconUnanswered",
                   .entity = Entity::WEATHER_SELECT,
                   .seed = dryer_shows_forecast(DeviceReading::WEATHER_CONDITION, 1.0F),
                   .call = [](Rig &rig) { rig.weather_select->control("cloud"); },
                   .frames = {heater_write_unanswered(REG_WEATHER_CONDITION, {0x06})},
                   .shown = {},
                   .optimistic = std::vector<std::string>{"weather icon cloud", "weather icon sun"}});
  cases.push_back({.name = "WeatherIconAnOptionTheRowDoesNotKnowSendsNothing",
                   .entity = Entity::WEATHER_SELECT,
                   .seed = dryer_shows_forecast(DeviceReading::WEATHER_CONDITION, 1.0F),
                   .call = [](Rig &rig) { rig.weather_select->control("hail"); },
                   .frames = {},
                   .shown = {}});

  // --- Night light: brightness when it differs, then on or off, then both read back ---
  cases.push_back(
      {.name = "NightLightOnAtANewBrightnessAccepted",
       .entity = Entity::NIGHT_LIGHT,
       .seed = night_light_holds(0, 100.0F),
       .call = [](Rig &rig) { light_request(rig, true, 0.66F); },
       .frames = {heater_write_acked(REG_NIGHT_LIGHT_BRIGHTNESS, {0xD0, 0x07}),
                  heater_write_acked(REG_NIGHT_LIGHT, {0x01}), heater_read_answered(REG_NIGHT_LIGHT, {0x01}),
                  heater_read_answered(REG_NIGHT_LIGHT_BRIGHTNESS, {0xD0, 0x07})},
       .shown = {"on 66%"}});
  cases.push_back(
      {.name = "NightLightOnAtTheHeldBrightnessWritesOnlyOnOff",
       .entity = Entity::NIGHT_LIGHT,
       .seed = night_light_holds(0, 66.0F),
       .call = [](Rig &rig) { light_request(rig, true, 0.66F); },
       .frames = {heater_write_acked(REG_NIGHT_LIGHT, {0x01}), heater_read_answered(REG_NIGHT_LIGHT, {0x01})},
       .shown = {"on 66%"}});
  cases.push_back(
      {.name = "NightLightOffAccepted",
       .entity = Entity::NIGHT_LIGHT,
       .seed = night_light_holds(1, 66.0F),
       .call = [](Rig &rig) { light_request(rig, false, 0.66F); },
       .frames = {heater_write_acked(REG_NIGHT_LIGHT, {0x00}), heater_read_answered(REG_NIGHT_LIGHT, {0x00})},
       .shown = {"off 66%"}});
  cases.push_back(
      {.name = "NightLightBrightnessRefusedStillSwitchesOnAndIsNotReadBack",
       .entity = Entity::NIGHT_LIGHT,
       .seed = night_light_holds(0, 100.0F),
       .call = [](Rig &rig) { light_request(rig, true, 0.66F); },
       .frames = {heater_write_refused(REG_NIGHT_LIGHT_BRIGHTNESS, {0xD0, 0x07}),
                  heater_write_acked(REG_NIGHT_LIGHT, {0x01}), heater_read_answered(REG_NIGHT_LIGHT, {0x01})},
       .shown = {"on 66%", "on 100%"}});
  cases.push_back({.name = "NightLightOnUnanswered",
                   .entity = Entity::NIGHT_LIGHT,
                   .seed = night_light_holds(0, 100.0F),
                   .call = [](Rig &rig) { light_request(rig, true, 1.0F); },
                   .frames = {heater_write_unanswered(REG_NIGHT_LIGHT, {0x01})},
                   .shown = {"on 100%", "off 100%"}});
  cases.push_back({.name = "NightLightOnReadBackUnanswered",
                   .entity = Entity::NIGHT_LIGHT,
                   .seed = night_light_holds(0, 100.0F),
                   .call = [](Rig &rig) { light_request(rig, true, 1.0F); },
                   .frames = {heater_write_acked(REG_NIGHT_LIGHT, {0x01}), heater_read_unanswered(REG_NIGHT_LIGHT)},
                   .shown = {"on 100%", "off 100%"}});
  cases.push_back(
      {.name = "NightLightBackToTheHeldLevelBeforeANewBrightnessWentOutWritesThatLevel",
       .entity = Entity::NIGHT_LIGHT,
       .seed = night_light_holds(1, 3.3F),  // register value 100, a panel level; a whole 3 % would be 91
       .call =
           [](Rig &rig) {
             const float held = rig.light_state->current_values.get_brightness();
             light_request(rig, true, 0.5F);
             light_request(rig, true, held);
           },
       .frames = {heater_write_acked(REG_NIGHT_LIGHT_BRIGHTNESS, {0x64, 0x00}),
                  heater_write_acked(REG_NIGHT_LIGHT, {0x01}), heater_read_answered(REG_NIGHT_LIGHT, {0x01}),
                  heater_read_answered(REG_NIGHT_LIGHT_BRIGHTNESS, {0x64, 0x00})},
       .shown = {}});
  cases.push_back(
      {.name = "NightLightBackToTheLevelReadLastAfterALostBrightnessReadBackWritesThatLevelOnce",
       .entity = Entity::NIGHT_LIGHT,
       .seed = night_light_holds(1, 100.0F),
       .call =
           [](Rig &rig) {
             light_request(rig, true, 0.66F);
             rig.let_hub_finish();
             rig.light->write_state(rig.light_state.get());  // LightState's write for the 100 % shown again, never sent
             light_request(rig, true, 1.0F);                 // the heater may hold 66 %
             rig.let_hub_finish();
             light_request(rig, true, 1.0F);  // read back by now: only on or off
           },
       .frames = {heater_write_acked(REG_NIGHT_LIGHT_BRIGHTNESS, {0xD0, 0x07}),
                  heater_write_acked(REG_NIGHT_LIGHT, {0x01}), heater_read_answered(REG_NIGHT_LIGHT, {0x01}),
                  heater_read_unanswered(REG_NIGHT_LIGHT_BRIGHTNESS),
                  heater_write_acked(REG_NIGHT_LIGHT_BRIGHTNESS, {0x10, 0x27}),
                  heater_write_acked(REG_NIGHT_LIGHT, {0x01}), heater_read_answered(REG_NIGHT_LIGHT, {0x01}),
                  heater_read_answered(REG_NIGHT_LIGHT_BRIGHTNESS, {0x10, 0x27}),
                  heater_write_acked(REG_NIGHT_LIGHT, {0x01}), heater_read_answered(REG_NIGHT_LIGHT, {0x01})},
       .shown = {"on 66%", "on 100%"}});

  // --- Water heater boost switch: duration write and read-back, the word, the status ---
  cases.push_back({.name = "BoostOnAccepted",
                   .entity = Entity::BOOST_SWITCH,
                   .seed = nullptr,
                   .call = set_boost(true),
                   .frames = {dhw_write_acked_with_zero(REG_DHW_BOOST_DURATION, {0x01}),
                              dhw_read_answered(REG_DHW_BOOST_DURATION, {0x01}),
                              dhw_word_execute(DHW_OPERATING_MODE_BOOST_ON, plain_status(0x0000)),
                              dhw_status_read(status_with_words(DHW_54_C, DHW_OPERATING_MODE_BOOST_ON))},
                   .shown = {"boost on"}});
  cases.push_back({.name = "BoostOffAccepted",
                   .entity = Entity::BOOST_SWITCH,
                   .seed = [](Rig &rig) { seed_water_heater(rig, {.capabilities = 12, .boost = 1, .away = 0}); },
                   .call = set_boost(false),
                   .frames = {dhw_word_execute(DHW_OPERATING_MODE_OFF, plain_status(0x0000)),
                              dhw_status_read(status_with_words(DHW_54_C, DHW_OPERATING_MODE_OFF))},
                   .shown = {"boost off"}});
  cases.push_back({.name = "BoostOnRefused",
                   .entity = Entity::BOOST_SWITCH,
                   .seed = nullptr,
                   .call = set_boost(true),
                   .frames = {dhw_write_acked_with_zero(REG_DHW_BOOST_DURATION, {0x01}),
                              dhw_read_answered(REG_DHW_BOOST_DURATION, {0x01}),
                              dhw_word_execute(DHW_OPERATING_MODE_BOOST_ON, refusal())},
                   .shown = {}});
  cases.push_back({.name = "BoostOnUnanswered",
                   .entity = Entity::BOOST_SWITCH,
                   .seed = nullptr,
                   .call = set_boost(true),
                   .frames = {dhw_write_unanswered(REG_DHW_BOOST_DURATION, {0x01}),
                              dhw_word_execute(DHW_OPERATING_MODE_BOOST_ON, std::nullopt, EXECUTE_TRIES)},
                   .shown = {}});
  cases.push_back({.name = "BoostOnReadBackUnanswered",
                   .entity = Entity::BOOST_SWITCH,
                   .seed = nullptr,
                   .call = set_boost(true),
                   .frames = {dhw_write_acked_with_zero(REG_DHW_BOOST_DURATION, {0x01}),
                              dhw_read_answered(REG_DHW_BOOST_DURATION, {0x01}),
                              dhw_word_execute(DHW_OPERATING_MODE_BOOST_ON, plain_status(0x0000)),
                              dhw_status_read(std::nullopt, REGISTER_TRIES)},
                   .shown = {}});

  // --- Water heater entity: mode, away, target in that order ---
  cases.push_back({.name = "WaterHeaterModeAccepted",
                   .entity = Entity::WATER_HEATER,
                   .seed = nullptr,
                   .call = set_water_heater_mode(wh::WATER_HEATER_MODE_PERFORMANCE),
                   .frames = {dhw_write_acked(REG_DHW_MODE, {0x02}), dhw_read_answered(REG_DHW_MODE, {0x02}),
                              dhw_status_read(plain_status(DHW_54_C))},
                   .shown = {"mode=performance target=? away=0", "mode=performance target=54.0 away=0"}});
  cases.push_back(
      {.name = "WaterHeaterModeRefused",
       .entity = Entity::WATER_HEATER,
       .seed = nullptr,
       .call = set_water_heater_mode(wh::WATER_HEATER_MODE_PERFORMANCE),
       .frames = {dhw_write_refused(REG_DHW_MODE, {0x02})},
       .shown = {},
       .optimistic = std::vector<std::string>{"mode=performance target=? away=0", "mode=off target=? away=0"}});
  cases.push_back(
      {.name = "WaterHeaterModeUnanswered",
       .entity = Entity::WATER_HEATER,
       .seed = nullptr,
       .call = set_water_heater_mode(wh::WATER_HEATER_MODE_PERFORMANCE),
       .frames = {dhw_write_unanswered(REG_DHW_MODE, {0x02})},
       .shown = {},
       .optimistic = std::vector<std::string>{"mode=performance target=? away=0", "mode=off target=? away=0"}});
  cases.push_back({.name = "WaterHeaterModeReadBackUnanswered",
                   .entity = Entity::WATER_HEATER,
                   .seed = nullptr,
                   .call = set_water_heater_mode(wh::WATER_HEATER_MODE_PERFORMANCE),
                   .frames = {dhw_write_acked(REG_DHW_MODE, {0x02}), dhw_read_unanswered(REG_DHW_MODE),
                              dhw_status_read(std::nullopt, REGISTER_TRIES)},
                   .shown = {"mode=performance target=? away=0"}});
  cases.push_back({.name = "WaterHeaterAwayAccepted",
                   .entity = Entity::WATER_HEATER,
                   .seed = nullptr,
                   .call = [](Rig &rig) { water_heater_call(rig, [](auto &call) { call.set_away(true); }); },
                   .frames = {dhw_write_acked_with_zero(REG_DHW_AWAY_DURATION, {0xFF}),
                              dhw_read_answered(REG_DHW_AWAY_DURATION, {0xFF}),
                              dhw_word_execute(DHW_OPERATING_MODE_AWAY_ON, plain_status(0x0000)),
                              dhw_status_read(status_with_words(DHW_54_C, DHW_OPERATING_MODE_AWAY_ON))},
                   .shown = {"mode=off target=? away=1"}});
  cases.push_back({.name = "WaterHeaterAwayRefused",
                   .entity = Entity::WATER_HEATER,
                   .seed = nullptr,
                   .call = [](Rig &rig) { water_heater_call(rig, [](auto &call) { call.set_away(true); }); },
                   .frames = {dhw_write_acked_with_zero(REG_DHW_AWAY_DURATION, {0xFF}),
                              dhw_read_answered(REG_DHW_AWAY_DURATION, {0xFF}),
                              dhw_word_execute(DHW_OPERATING_MODE_AWAY_ON, refusal())},
                   .shown = {},
                   .optimistic = std::vector<std::string>{"mode=off target=? away=1", "mode=off target=? away=0"}});
  cases.push_back({.name = "WaterHeaterAwayUnanswered",
                   .entity = Entity::WATER_HEATER,
                   .seed = nullptr,
                   .call = [](Rig &rig) { water_heater_call(rig, [](auto &call) { call.set_away(true); }); },
                   .frames = {dhw_write_unanswered(REG_DHW_AWAY_DURATION, {0xFF}),
                              dhw_word_execute(DHW_OPERATING_MODE_AWAY_ON, std::nullopt, EXECUTE_TRIES)},
                   .shown = {},
                   .optimistic = std::vector<std::string>{"mode=off target=? away=1", "mode=off target=? away=0"}});
  cases.push_back({.name = "WaterHeaterAwayReadBackUnanswered",
                   .entity = Entity::WATER_HEATER,
                   .seed = nullptr,
                   .call = [](Rig &rig) { water_heater_call(rig, [](auto &call) { call.set_away(true); }); },
                   .frames = {dhw_write_acked_with_zero(REG_DHW_AWAY_DURATION, {0xFF}),
                              dhw_read_answered(REG_DHW_AWAY_DURATION, {0xFF}),
                              dhw_word_execute(DHW_OPERATING_MODE_AWAY_ON, plain_status(0x0000)),
                              dhw_status_read(std::nullopt, REGISTER_TRIES)},
                   .shown = {},
                   .optimistic = std::vector<std::string>{"mode=off target=? away=1"}});
  cases.push_back(
      {.name = "WaterHeaterTargetAccepted",
       .entity = Entity::WATER_HEATER,
       .seed = nullptr,
       .call = [](Rig &rig) { water_heater_call(rig, [](auto &call) { call.set_target_temperature(54.0F); }); },
       .frames = {dhw_target_execute(DHW_54_C, plain_status(0x0000)),
                  dhw_status_read(status_with_words(DHW_54_C, DHW_OPERATING_MODE_OFF))},
       .shown = {"mode=off target=54.0 away=0"}});
  cases.push_back(
      {.name = "WaterHeaterTargetRefused",
       .entity = Entity::WATER_HEATER,
       .seed = nullptr,
       .call = [](Rig &rig) { water_heater_call(rig, [](auto &call) { call.set_target_temperature(54.0F); }); },
       .frames = {dhw_target_execute(DHW_54_C, refusal())},
       .shown = {},
       .optimistic = std::vector<std::string>{"mode=off target=54.0 away=0", "mode=off target=? away=0"}});
  cases.push_back(
      {.name = "WaterHeaterTargetUnanswered",
       .entity = Entity::WATER_HEATER,
       .seed = nullptr,
       .call = [](Rig &rig) { water_heater_call(rig, [](auto &call) { call.set_target_temperature(54.0F); }); },
       .frames = {dhw_target_execute(DHW_54_C, std::nullopt, EXECUTE_TRIES)},
       .shown = {},
       .optimistic = std::vector<std::string>{"mode=off target=54.0 away=0", "mode=off target=? away=0"}});
  cases.push_back(
      {.name = "WaterHeaterTargetReadBackUnanswered",
       .entity = Entity::WATER_HEATER,
       .seed = nullptr,
       .call = [](Rig &rig) { water_heater_call(rig, [](auto &call) { call.set_target_temperature(54.0F); }); },
       .frames = {dhw_target_execute(DHW_54_C, plain_status(0x0000)), dhw_status_read(std::nullopt, REGISTER_TRIES)},
       .shown = {"mode=off target=54.0 away=0"}});
  cases.push_back({.name = "WaterHeaterTargetDroppedAfterAModeChangeToAutomatic",
                   .entity = Entity::WATER_HEATER,
                   .seed = nullptr,
                   .call =
                       [](Rig &rig) {
                         water_heater_call(rig, [](auto &call) {
                           call.set_mode(wh::WATER_HEATER_MODE_ECO);
                           call.set_target_temperature(50.0F);
                         });
                       },
                   .frames = {dhw_write_acked(REG_DHW_MODE, {0x00}), dhw_read_answered(REG_DHW_MODE, {0x00}),
                              dhw_status_read(plain_status(DHW_54_C))},
                   .shown = {"mode=eco target=? away=0"},
                   .optimistic = std::vector<std::string>{"mode=eco target=50.0 away=0", "mode=eco target=? away=0"}});
  cases.push_back({.name = "WaterHeaterTargetDroppedWhileAwayIsStarted",
                   .entity = Entity::WATER_HEATER,
                   .seed = nullptr,
                   .call =
                       [](Rig &rig) {
                         water_heater_call(rig, [](auto &call) {
                           call.set_away(true);
                           call.set_target_temperature(50.0F);
                         });
                       },
                   .frames = {dhw_write_acked_with_zero(REG_DHW_AWAY_DURATION, {0xFF}),
                              dhw_read_answered(REG_DHW_AWAY_DURATION, {0xFF}),
                              dhw_word_execute(DHW_OPERATING_MODE_AWAY_ON, plain_status(0x0000)),
                              dhw_status_read(status_with_words(DHW_54_C, DHW_OPERATING_MODE_AWAY_ON))},
                   .shown = {"mode=off target=? away=1"},
                   .optimistic = std::vector<std::string>{"mode=off target=50.0 away=1", "mode=off target=? away=1"}});
  cases.push_back(
      {.name = "WaterHeaterModeThenTargetInOneCall",
       .entity = Entity::WATER_HEATER,
       .seed = nullptr,
       .call =
           [](Rig &rig) {
             water_heater_call(rig, [](auto &call) {
               call.set_mode(wh::WATER_HEATER_MODE_PERFORMANCE);
               call.set_target_temperature(54.0F);
             });
           },
       .frames = {dhw_write_acked(REG_DHW_MODE, {0x02}), dhw_read_answered(REG_DHW_MODE, {0x02}),
                  dhw_status_read(plain_status(DHW_54_C)), dhw_target_execute(DHW_54_C, plain_status(0x0000)),
                  dhw_status_read(status_with_words(DHW_54_C, DHW_OPERATING_MODE_OFF))},
       .shown = {"mode=performance target=? away=0", "mode=performance target=54.0 away=0"},
       .optimistic = std::vector<std::string>{"mode=performance target=54.0 away=0"}});

  // --- Climate entity: one case per field, then the call that carries them all ---
  cases.push_back(
      {.name = "ClimateModeHeatAccepted",
       .entity = Entity::CLIMATE,
       .seed = radiator_in(HeatingMode::AUTO),
       .call = set_mode(cl::CLIMATE_MODE_HEAT),
       .frames = {heater_write_acked(REG_MODE, {MODE_MANUAL}), heater_read_answered(REG_MODE, {MODE_MANUAL})},
       .shown = {"mode=heat preset=- target=19.0"},
       .optimistic = std::vector<std::string>{"mode=heat preset=Auto target=19.0", "mode=heat preset=- target=19.0"}});
  cases.push_back({.name = "ClimateModeHeatRefused",
                   .entity = Entity::CLIMATE,
                   .seed = radiator_in(HeatingMode::AUTO),
                   .call = set_mode(cl::CLIMATE_MODE_HEAT),
                   .frames = {heater_write_refused(REG_MODE, {MODE_MANUAL})},
                   .shown = {},
                   .optimistic = std::vector<std::string>{"mode=heat preset=Auto target=19.0",
                                                          "mode=auto preset=Auto target=19.0"}});
  cases.push_back({.name = "ClimateModeHeatUnanswered",
                   .entity = Entity::CLIMATE,
                   .seed = radiator_in(HeatingMode::AUTO),
                   .call = set_mode(cl::CLIMATE_MODE_HEAT),
                   .frames = {heater_write_unanswered(REG_MODE, {MODE_MANUAL})},
                   .shown = {},
                   .optimistic = std::vector<std::string>{"mode=heat preset=Auto target=19.0",
                                                          "mode=auto preset=Auto target=19.0"}});
  cases.push_back({.name = "ClimateModeHeatReadBackUnanswered",
                   .entity = Entity::CLIMATE,
                   .seed = radiator_in(HeatingMode::AUTO),
                   .call = set_mode(cl::CLIMATE_MODE_HEAT),
                   .frames = {heater_write_acked(REG_MODE, {MODE_MANUAL}), heater_read_unanswered(REG_MODE)},
                   .shown = {},
                   .optimistic = std::vector<std::string>{"mode=heat preset=Auto target=19.0"}});
  cases.push_back(
      {.name = "ClimateCustomPresetProgramAccepted",
       .entity = Entity::CLIMATE,
       .seed = radiator_in(HeatingMode::MANUAL),
       .call = [](Rig &rig) { climate_call(rig, [](auto &call) { call.set_preset(std::string("Program")); }); },
       .frames = {heater_write_acked(REG_MODE, {MODE_PROG}), heater_read_answered(REG_MODE, {MODE_PROG})},
       .shown = {"mode=auto preset=Program target=19.0"},
       .optimistic =
           std::vector<std::string>{"mode=heat preset=Program target=19.0", "mode=auto preset=Program target=19.0"}});
  cases.push_back(
      {.name = "ClimateCustomPresetProgramUnanswered",
       .entity = Entity::CLIMATE,
       .seed = radiator_in(HeatingMode::MANUAL),
       .call = [](Rig &rig) { climate_call(rig, [](auto &call) { call.set_preset(std::string("Program")); }); },
       .frames = {heater_write_unanswered(REG_MODE, {MODE_PROG})},
       .shown = {},
       .optimistic =
           std::vector<std::string>{"mode=heat preset=Program target=19.0", "mode=heat preset=- target=19.0"}});
  cases.push_back(
      {.name = "ClimateTargetInHeatAccepted",
       .entity = Entity::CLIMATE,
       .seed = radiator_in(HeatingMode::MANUAL),
       .call = set_target(21.0F),
       .frames = {heater_read_answered(REG_MODE, {MODE_MANUAL}), heater_write_acked(REG_COMFORT, {0xD2, 0x00}),
                  heater_read_answered(REG_COMFORT, {0xD2, 0x00})},
       .shown = {"mode=heat preset=- target=21.0"}});
  cases.push_back(
      {.name = "ClimateTargetWhenTheModeIsNotAnswered",
       .entity = Entity::CLIMATE,
       .seed = radiator_in(HeatingMode::MANUAL),
       .call = set_target(21.0F),
       .frames = {heater_read_unanswered(REG_MODE)},
       .shown = {},
       .optimistic = std::vector<std::string>{"mode=heat preset=- target=21.0", "mode=heat preset=- target=19.0"}});
  cases.push_back(
      {.name = "ClimateTargetRefused",
       .entity = Entity::CLIMATE,
       .seed = radiator_in(HeatingMode::MANUAL),
       .call = set_target(21.0F),
       .frames = {heater_read_answered(REG_MODE, {MODE_MANUAL}), heater_write_refused(REG_COMFORT, {0xD2, 0x00})},
       .shown = {},
       .optimistic = std::vector<std::string>{"mode=heat preset=- target=21.0", "mode=heat preset=- target=19.0"}});
  cases.push_back(
      {.name = "ClimateTargetUnanswered",
       .entity = Entity::CLIMATE,
       .seed = radiator_in(HeatingMode::MANUAL),
       .call = set_target(21.0F),
       .frames = {heater_read_answered(REG_MODE, {MODE_MANUAL}), heater_write_unanswered(REG_COMFORT, {0xD2, 0x00})},
       .shown = {},
       .optimistic = std::vector<std::string>{"mode=heat preset=- target=21.0", "mode=heat preset=- target=19.0"}});
  cases.push_back({.name = "ClimateTargetReadBackUnanswered",
                   .entity = Entity::CLIMATE,
                   .seed = radiator_in(HeatingMode::MANUAL),
                   .call = set_target(21.0F),
                   .frames = {heater_read_answered(REG_MODE, {MODE_MANUAL}),
                              heater_write_acked(REG_COMFORT, {0xD2, 0x00}), heater_read_unanswered(REG_COMFORT)},
                   .shown = {},
                   .optimistic = std::vector<std::string>{"mode=heat preset=- target=21.0"}});
  cases.push_back(
      {.name = "ClimateTargetWhileTheProgrammeRunsWritesTheOverride",
       .entity = Entity::CLIMATE,
       .seed =
           [](Rig &rig) {
             seed_radiator(rig, HeatingMode::PROG, InForceSupport::REPORTED);
             rig.deliver([](IoDevice &dev) { test::store_reading(dev, DeviceReading::TEMPERATURE_IN_FORCE, 17.5F); });
           },
       .call = set_target(20.0F),
       .frames = in_sequence(
           {{heater_read_answered(REG_MODE, {MODE_PROG})},
            radiator_eco_period_reads(),
            {heater_write_acked(REG_OVERRIDE, {0xC8, 0x00}), heater_read_answered(REG_OVERRIDE, {0xC8, 0x00})}}),
       .shown = {"mode=auto preset=Program target=20.0"}});
  cases.push_back(
      {.name = "ClimateTowelDryerBoostPresetAccepted",
       .entity = Entity::TOWEL_DRYER_CLIMATE,
       .seed = nullptr,
       .call = set_preset(cl::CLIMATE_PRESET_BOOST),
       .frames = {heater_write_acked(REG_TEMPORARY_STATE, {0x01}), heater_read_answered(REG_TEMPORARY_STATE, {0x01})},
       .shown = {"mode=off preset=boost target=?"}});
  cases.push_back(
      {.name = "ClimateTowelDryerBoostPresetUnanswered",
       .entity = Entity::TOWEL_DRYER_CLIMATE,
       .seed = nullptr,
       .call = set_preset(cl::CLIMATE_PRESET_BOOST),
       .frames = {heater_write_unanswered(REG_TEMPORARY_STATE, {0x01})},
       .shown = {},
       .optimistic = std::vector<std::string>{"mode=off preset=boost target=?", "mode=off preset=- target=?"}});
  cases.push_back(
      {.name = "ClimateLevelHeaterEcoPresetAccepted",
       .entity = Entity::LEVEL_HEATER_CLIMATE,
       .seed = nullptr,
       .call = set_preset(cl::CLIMATE_PRESET_ECO),
       .frames = {level_execute(heating_level::ECO, plain_status(0xFC02))},
       .shown = {"mode=heat preset=eco target=?"},
       .optimistic = std::vector<std::string>{"mode=off preset=eco target=?", "mode=heat preset=eco target=?"}});
  cases.push_back(
      {.name = "ClimateLevelHeaterEcoPresetUnanswered",
       .entity = Entity::LEVEL_HEATER_CLIMATE,
       .seed = nullptr,
       .call = set_preset(cl::CLIMATE_PRESET_ECO),
       .frames = {level_execute(heating_level::ECO, std::nullopt, EXECUTE_TRIES)},
       .shown = {},
       .optimistic = std::vector<std::string>{"mode=off preset=eco target=?", "mode=off preset=- target=?"}});
  cases.push_back(
      {.name = "ClimateModePresetAndTargetInOneCall",
       .entity = Entity::CLIMATE,
       .seed = radiator_in(HeatingMode::AUTO),
       .call =
           [](Rig &rig) {
             climate_call(rig, [](auto &call) {
               call.set_mode(cl::CLIMATE_MODE_HEAT);
               call.set_preset(std::string("Auto"));
               call.set_preset(cl::CLIMATE_PRESET_ECO);
               call.set_target_temperature(21.0F);
             });
           },
       .frames = {heater_write_acked(REG_MODE, {MODE_MANUAL}), heater_read_answered(REG_MODE, {MODE_MANUAL}),
                  heater_write_acked(REG_MODE, {MODE_AUTO}), heater_read_answered(REG_MODE, {MODE_AUTO}),
                  heater_read_answered(REG_MODE, {MODE_MANUAL}), heater_write_acked(REG_COMFORT, {0xD2, 0x00}),
                  heater_read_answered(REG_COMFORT, {0xD2, 0x00})},
       .shown = {"mode=heat preset=- target=19.0", "mode=auto preset=Auto target=19.0",
                 "mode=heat preset=- target=19.0", "mode=heat preset=- target=21.0"},
       .optimistic = std::vector<std::string>{"mode=heat preset=Auto target=21.0", "mode=auto preset=Auto target=21.0",
                                              "mode=heat preset=- target=21.0"}});

  // --- Climate entity, closing the gaps of the branches above: what the plan refuses, an override the heater did not
  //     take, the temperature profiles, and a card with no reading against one that has a reading ---
  cases.push_back(
      {.name = "ClimateModeHeatOnACardWithNoReadingShowsTheCommandThenTheReadBack",
       .entity = Entity::CLIMATE,
       .seed = nullptr,
       .call = set_mode(cl::CLIMATE_MODE_HEAT),
       .frames = {heater_write_acked(REG_MODE, {MODE_MANUAL}), heater_read_answered(REG_MODE, {MODE_MANUAL})},
       .shown = {"mode=heat preset=- target=?"}});
  cases.push_back(
      {.name = "ClimateTargetOnACardWithNoReadingShowsTheCommandThenTheReadBack",
       .entity = Entity::CLIMATE,
       .seed = nullptr,
       .call = set_target(21.0F),
       .frames = {heater_read_answered(REG_MODE, {MODE_MANUAL}), heater_write_acked(REG_COMFORT, {0xD2, 0x00}),
                  heater_read_answered(REG_COMFORT, {0xD2, 0x00})},
       .shown = {"mode=heat preset=- target=?", "mode=heat preset=- target=21.0"},
       .optimistic = std::vector<std::string>{"mode=off preset=- target=21.0", "mode=heat preset=- target=21.0"}});
  cases.push_back(
      {.name = "ClimateTargetOutsideTheRegistersRangeIsNotSent",
       .entity = Entity::CLIMATE,
       .seed = radiator_in(HeatingMode::MANUAL),
       .call = set_target(60.0F),
       .frames = {heater_read_answered(REG_MODE, {MODE_MANUAL})},
       .shown = {},
       .optimistic = std::vector<std::string>{"mode=heat preset=- target=60.0", "mode=heat preset=- target=19.0"}});
  cases.push_back(
      {.name = "ClimateTargetInTheProgrammeBeforeTheTemperatureInForceIsKnownAsksForIt",
       .entity = Entity::CLIMATE,
       .seed = [](Rig &rig) { seed_radiator(rig, HeatingMode::PROG, InForceSupport::UNKNOWN); },
       .call = set_target(20.0F),
       .frames = in_sequence(
           {{heater_read_answered(REG_MODE, {MODE_PROG}), heater_read_answered(REG_IN_FORCE, {0xAF, 0x00})},
            radiator_eco_period_reads(),
            {heater_write_acked(REG_OVERRIDE, {0xC8, 0x00}), heater_read_answered(REG_OVERRIDE, {0xC8, 0x00})}}),
       .shown = {"mode=auto preset=Program target=17.5", "mode=auto preset=Program target=20.0"},
       .optimistic = std::vector<std::string>{"mode=auto preset=Program target=20.0"}});
  cases.push_back(
      {.name = "ClimateTargetInTheProgrammeWhoseTemperatureInForceIsAnsweredEmptyWritesTheComfortSetpoint",
       .entity = Entity::CLIMATE,
       .seed = [](Rig &rig) { seed_radiator(rig, HeatingMode::PROG, InForceSupport::UNKNOWN); },
       .call = set_target(20.0F),
       .frames = {heater_read_answered(REG_MODE, {MODE_PROG}), heater_read_answered_empty(REG_IN_FORCE),
                  heater_write_acked(REG_COMFORT, {0xC8, 0x00}), heater_read_answered(REG_COMFORT, {0xC8, 0x00})},
       .shown = {"mode=auto preset=Program target=20.0"}});
  cases.push_back({.name = "ClimateTargetInTheProgrammeWhoseTemperatureInForceIsNotAnsweredIsNotSent",
                   .entity = Entity::CLIMATE,
                   .seed = [](Rig &rig) { seed_radiator(rig, HeatingMode::PROG, InForceSupport::UNKNOWN); },
                   .call = set_target(20.0F),
                   .frames = {heater_read_answered(REG_MODE, {MODE_PROG}), heater_read_unanswered(REG_IN_FORCE)},
                   .shown = {},
                   .optimistic = std::vector<std::string>{"mode=auto preset=Program target=20.0",
                                                          "mode=auto preset=Program target=19.0"}});
  cases.push_back({.name = "ClimateOverrideTheHeaterDidNotTakeShowsTheValueItHolds",
                   .entity = Entity::CLIMATE,
                   .seed = seed_programme_radiator,
                   .call = set_target(20.0F),
                   .frames = in_sequence({{heater_read_answered(REG_MODE, {MODE_PROG})},
                                          radiator_eco_period_reads(),
                                          {heater_write_acked(REG_OVERRIDE, {0xC8, 0x00}),
                                           heater_read_answered(REG_OVERRIDE, {0xB9, 0x00})}}),
                   .shown = {"mode=auto preset=Program target=18.5"},
                   .optimistic = std::vector<std::string>{"mode=auto preset=Program target=20.0",
                                                          "mode=auto preset=Program target=18.5"}});
  cases.push_back({.name = "ClimateOverrideWhoseReadBackIsEmptyShowsTheValueTheHeaterHeld",
                   .entity = Entity::CLIMATE,
                   .seed = seed_programme_radiator,
                   .call = set_target(20.0F),
                   .frames = in_sequence(
                       {{heater_read_answered(REG_MODE, {MODE_PROG})},
                        radiator_eco_period_reads(),
                        {heater_write_acked(REG_OVERRIDE, {0xC8, 0x00}), heater_read_answered_empty(REG_OVERRIDE)}}),
                   .shown = {},
                   .optimistic = std::vector<std::string>{"mode=auto preset=Program target=20.0"}});
  cases.push_back(
      {.name = "ClimateOverrideWhoseReadBackIsNotAnsweredShowsTheValueTheHeaterHeld",
       .entity = Entity::CLIMATE,
       .seed = seed_programme_radiator,
       .call = set_target(20.0F),
       .frames = in_sequence({{heater_read_answered(REG_MODE, {MODE_PROG})},
                              radiator_eco_period_reads(),
                              {heater_write_acked(REG_OVERRIDE, {0xC8, 0x00}), heater_read_unanswered(REG_OVERRIDE)}}),
       .shown = {},
       .optimistic = std::vector<std::string>{"mode=auto preset=Program target=20.0"}});
  cases.push_back(
      {.name = "ClimateTowelDryerTargetWhoseTimedRunIsNotAnsweredIsNotSent",
       .entity = Entity::TOWEL_DRYER_CLIMATE,
       .seed = seed_programme_dryer,
       .call = set_target(21.0F),
       .frames = {heater_read_answered(REG_DRYER_MODE, {DRYER_PROG}), heater_read_unanswered(REG_DRYER_TIMED_RUN)},
       .shown = {},
       .optimistic = std::vector<std::string>{"mode=auto preset=- target=21.0", "mode=auto preset=- target=16.5"}});
  cases.push_back(
      {.name = "ClimateTowelDryerTargetWhoseProgrammePeriodIsNotAnsweredIsNotSent",
       .entity = Entity::TOWEL_DRYER_CLIMATE,
       .seed = seed_programme_dryer,
       .call = set_target(21.0F),
       .frames = {heater_read_answered(REG_DRYER_MODE, {DRYER_PROG}),
                  heater_read_answered(REG_DRYER_TIMED_RUN, {DRYER_NO_TIMED_RUN}),
                  heating_level_status_read(std::nullopt, REGISTER_TRIES)},
       .shown = {},
       .optimistic = std::vector<std::string>{"mode=auto preset=- target=21.0", "mode=auto preset=- target=16.5"}});
  cases.push_back(
      {.name = "ClimateLevelHeaterTargetHasNoSetpointAndIsNotSent",
       .entity = Entity::LEVEL_HEATER_CLIMATE,
       .seed = nullptr,
       .call = set_target(21.0F),
       .frames = {},
       .shown = {},
       .optimistic = std::vector<std::string>{"mode=off preset=- target=21.0", "mode=off preset=- target=?"}});
  cases.push_back(
      {.name = "ClimateCustomPresetTheProfileDoesNotOfferIsNotSent",
       .entity = Entity::CLIMATE,
       .seed = radiator_in(HeatingMode::MANUAL),
       .call = [](Rig &rig) { climate_call(rig, [](auto &call) { call.set_preset(std::string("Not offered")); }); },
       .frames = {},
       .shown = {}});
  cases.push_back({.name = "ClimatePresetTheProfileDoesNotOfferIsNotSent",
                   .entity = Entity::CLIMATE,
                   .seed = radiator_in(HeatingMode::MANUAL),
                   .call = set_preset(cl::CLIMATE_PRESET_ECO),
                   .frames = {},
                   .shown = {}});
  cases.push_back({.name = "ClimateModeNoProfileOffersIsNotSent",
                   .entity = Entity::CLIMATE,
                   .seed = radiator_in(HeatingMode::MANUAL),
                   .call = set_mode(cl::CLIMATE_MODE_COOL),
                   .frames = {},
                   .shown = {}});

  cases.push_back(
      {.name = "ClimateTowelDryerBoostPresetOnACardWithAReadingIsReadBack",
       .entity = Entity::TOWEL_DRYER_CLIMATE,
       .seed = seed_programme_dryer,
       .call = set_preset(cl::CLIMATE_PRESET_BOOST),
       .frames = {heater_write_acked(REG_TEMPORARY_STATE, {0x01}), heater_read_answered(REG_TEMPORARY_STATE, {0x01})},
       .shown = {"mode=auto preset=boost target=20.0"},
       .optimistic =
           std::vector<std::string>{"mode=auto preset=boost target=16.5", "mode=auto preset=boost target=20.0"}});
  cases.push_back(
      {.name = "ClimateTowelDryerPresetNoneEndsTheBoost",
       .entity = Entity::TOWEL_DRYER_CLIMATE,
       .seed =
           [](Rig &rig) {
             seed_programme_dryer(rig);
             rig.deliver([](IoDevice &dev) {
               test::store_reading(dev, DeviceReading::TEMPORARY_STATE,
                                   static_cast<int16_t>(HeatingTemporaryState::BOOST));
             });
           },
       .call = set_preset(cl::CLIMATE_PRESET_NONE),
       .frames = {heater_write_acked(REG_TEMPORARY_STATE, {DRYER_NO_TIMED_RUN}),
                  heater_read_answered(REG_TEMPORARY_STATE, {DRYER_NO_TIMED_RUN}),
                  heater_read_unanswered(REG_DRYER_IN_FORCE)},
       .shown = {"mode=auto preset=- target=16.5"},
       .optimistic = std::vector<std::string>{"mode=auto preset=- target=20.0", "mode=auto preset=- target=16.5"}});

  // --- Climate entity on the profiles that carry a temperature or an alias in the EXECUTE's main parameter ---
  cases.push_back(
      {.name = "ClimateThermostatTargetOnACardWithNoReadingShowsTheCommand",
       .entity = Entity::THERMOSTAT_CLIMATE,
       .seed = nullptr,
       .call = set_target(20.0F),
       .frames = {temperature_execute_with_mode_flags(THERMOSTAT_20_C, heating_mode_flags::MANUAL,
                                                      plain_status(THERMOSTAT_20_C))},
       .shown = {"mode=heat preset=- target=20.0"},
       .optimistic = std::vector<std::string>{"mode=off preset=- target=20.0", "mode=heat preset=- target=20.0"}});
  cases.push_back({.name = "ClimateThermostatTargetOnACardWithAReadingKeepsWhatTheHeaterReported",
                   .entity = Entity::THERMOSTAT_CLIMATE,
                   .seed = [](Rig &rig) { seed_thermostat(rig, 18.0F); },
                   .call = set_target(20.0F),
                   .frames = {temperature_execute_with_mode_flags(THERMOSTAT_20_C, heating_mode_flags::MANUAL,
                                                                  plain_status(THERMOSTAT_20_C))},
                   .shown = {},
                   .optimistic = std::vector<std::string>{"mode=heat preset=- target=20.0"}});
  cases.push_back(
      {.name = "ClimateThermostatTargetUnanswered",
       .entity = Entity::THERMOSTAT_CLIMATE,
       .seed = nullptr,
       .call = set_target(20.0F),
       .frames = {temperature_execute_with_mode_flags(THERMOSTAT_20_C, heating_mode_flags::MANUAL, std::nullopt,
                                                      EXECUTE_TRIES)},
       .shown = {},
       .optimistic = std::vector<std::string>{"mode=off preset=- target=20.0", "mode=off preset=- target=?"}});
  cases.push_back(
      {.name = "ClimateThermostatTargetOutsideTheEncodingRangeIsNotSent",
       .entity = Entity::THERMOSTAT_CLIMATE,
       .seed = [](Rig &rig) { narrow_range(rig, 10.0F, 25.0F); },
       .call = set_target(28.0F),
       .frames = {},
       .shown = {},
       .optimistic = std::vector<std::string>{"mode=off preset=- target=28.0", "mode=off preset=- target=?"}});
  cases.push_back({.name = "ClimateThermostatModeHeatWithATargetOutsideTheRangeIsNotSent",
                   .entity = Entity::THERMOSTAT_CLIMATE,
                   .seed =
                       [](Rig &rig) {
                         narrow_range(rig, 10.0F, 25.0F);
                         seed_thermostat(rig, 28.0F);
                       },
                   .call = set_mode(cl::CLIMATE_MODE_HEAT),
                   .frames = {},
                   .shown = {}});
  cases.push_back({.name = "ClimateThermostatTargetThatIsNotANumberIsNotSent",
                   .entity = Entity::THERMOSTAT_CLIMATE,
                   .seed = nullptr,
                   .call = set_target(NAN),
                   .frames = {},
                   .shown = {}});
  cases.push_back({.name = "ClimateThermostatModeHeatSendsTheTargetTheCardReports",
                   .entity = Entity::THERMOSTAT_CLIMATE,
                   .seed = [](Rig &rig) { seed_thermostat(rig, 20.0F); },
                   .call = set_mode(cl::CLIMATE_MODE_HEAT),
                   .frames = {temperature_execute_with_mode_flags(THERMOSTAT_20_C, heating_mode_flags::MANUAL,
                                                                  plain_status(THERMOSTAT_20_C))},
                   .shown = {}});
  cases.push_back(
      {.name = "ClimateThermostatModeHeatWithNoTargetKnownIsNotSent",
       .entity = Entity::THERMOSTAT_CLIMATE,
       .seed = nullptr,
       .call = set_mode(cl::CLIMATE_MODE_HEAT),
       .frames = {},
       .shown = {},
       .optimistic = std::vector<std::string>{"mode=heat preset=- target=?", "mode=off preset=- target=?"}});
  cases.push_back(
      {.name = "ClimateThermostatModeHeatSendsTheTargetTheCardShowsFromACommand",
       .entity = Entity::THERMOSTAT_CLIMATE,
       .seed = nullptr,
       .call =
           [](Rig &rig) {
             set_target(20.0F)(rig);
             rig.let_hub_finish();
             set_mode(cl::CLIMATE_MODE_HEAT)(rig);
           },
       .frames = {temperature_execute_with_mode_flags(THERMOSTAT_20_C, heating_mode_flags::MANUAL,
                                                      plain_status(THERMOSTAT_20_C)),
                  temperature_execute_with_mode_flags(THERMOSTAT_20_C, heating_mode_flags::MANUAL,
                                                      plain_status(THERMOSTAT_20_C))},
       .shown = {"mode=heat preset=- target=20.0"},
       .optimistic = std::vector<std::string>{"mode=off preset=- target=20.0", "mode=heat preset=- target=20.0"}});
  cases.push_back(
      {.name = "ClimateThermostatModeHeatRightAfterATargetSendsTheTargetTheCardShows",
       .entity = Entity::THERMOSTAT_CLIMATE,
       .seed = [](Rig &rig) { seed_thermostat(rig, 18.0F); },
       .call =
           [](Rig &rig) {
             set_target(20.0F)(rig);
             set_mode(cl::CLIMATE_MODE_HEAT)(rig);
           },
       .frames = {temperature_execute_with_mode_flags(THERMOSTAT_20_C, heating_mode_flags::MANUAL,
                                                      plain_status(THERMOSTAT_20_C)),
                  temperature_execute_with_mode_flags(THERMOSTAT_18_C, heating_mode_flags::MANUAL,
                                                      plain_status(THERMOSTAT_18_C))},
       .shown = {},
       .optimistic = std::vector<std::string>{"mode=heat preset=- target=20.0"},
       .optimistic_frames =
           std::vector<Frame>{temperature_execute_with_mode_flags(THERMOSTAT_20_C, heating_mode_flags::MANUAL,
                                                                  plain_status(THERMOSTAT_20_C)),
                              temperature_execute_with_mode_flags(THERMOSTAT_20_C, heating_mode_flags::MANUAL,
                                                                  plain_status(THERMOSTAT_20_C))}});
  cases.push_back({.name = "ClimateThermostatModeOffAccepted",
                   .entity = Entity::THERMOSTAT_CLIMATE,
                   .seed = nullptr,
                   .call = set_mode(cl::CLIMATE_MODE_OFF),
                   .frames = {temperature_execute_with_mode_flags(HEATING_OFF_MP, heating_mode_flags::OFF,
                                                                  plain_status(HEATING_OFF_MP))},
                   .shown = {}});
  cases.push_back(
      {.name = "ClimateThermostatTargetAfterOffOnACardWithAReadingShowsHeat",
       .entity = Entity::THERMOSTAT_CLIMATE,
       .seed = [](Rig &rig) { seed_thermostat(rig, 18.0F); },
       .call =
           [](Rig &rig) {
             set_mode(cl::CLIMATE_MODE_OFF)(rig);
             rig.let_hub_finish();
             set_target(20.0F)(rig);
           },
       .frames = {temperature_execute_with_mode_flags(HEATING_OFF_MP, heating_mode_flags::OFF,
                                                      plain_status(HEATING_OFF_MP)),
                  temperature_execute_with_mode_flags(THERMOSTAT_20_C, heating_mode_flags::MANUAL,
                                                      plain_status(THERMOSTAT_20_C))},
       .shown = {"mode=off preset=- target=18.0", "mode=heat preset=- target=18.0"},
       .optimistic = std::vector<std::string>{"mode=off preset=- target=18.0", "mode=off preset=- target=20.0",
                                              "mode=heat preset=- target=20.0"}});
  cases.push_back(
      {.name = "ClimateThermostatEcoPresetOnAFreshCardShowsHeat",
       .entity = Entity::THERMOSTAT_CLIMATE,
       .seed = nullptr,
       .call = set_preset(cl::CLIMATE_PRESET_ECO),
       .frames = {temperature_execute_main_parameter_only(THERMOSTAT_ECO_MP, plain_status(THERMOSTAT_ECO_MP))},
       .shown = {"mode=heat preset=eco target=?"},
       .optimistic = std::vector<std::string>{"mode=off preset=eco target=?", "mode=heat preset=eco target=?"}});
  cases.push_back(
      {.name = "ClimateHeatPumpEcoPresetAccepted",
       .entity = Entity::HEAT_PUMP_CLIMATE,
       .seed = nullptr,
       .call = set_preset(cl::CLIMATE_PRESET_ECO),
       .frames = {temperature_execute_with_fp16(HEAT_PUMP_ECO_MP, heating_fp16::ON, plain_status(HEAT_PUMP_ECO_MP))},
       .shown = {"mode=heat preset=eco target=?"},
       .optimistic = std::vector<std::string>{"mode=off preset=eco target=?", "mode=heat preset=eco target=?"}});
  cases.push_back(
      {.name = "ClimateHeatPumpCustomPresetSetbackAccepted",
       .entity = Entity::HEAT_PUMP_CLIMATE,
       .seed = nullptr,
       .call = [](Rig &rig) { climate_call(rig, [](auto &call) { call.set_preset(std::string("Setback")); }); },
       .frames = {temperature_execute_with_fp16(HEAT_PUMP_SETBACK_MP, heating_fp16::ON,
                                                plain_status(HEAT_PUMP_SETBACK_MP))},
       .shown = {"mode=heat preset=Setback target=?"},
       .optimistic =
           std::vector<std::string>{"mode=off preset=Setback target=?", "mode=heat preset=Setback target=?"}});

  // --- Climate entity: the modes of the profiles without a mode case above, and a preset no profile maps ---
  cases.push_back(
      {.name = "ClimateTowelDryerModeHeatAccepted",
       .entity = Entity::TOWEL_DRYER_CLIMATE,
       .seed = nullptr,
       .call = set_mode(cl::CLIMATE_MODE_HEAT),
       .frames = {heater_write_acked(REG_DRYER_MODE, {DRYER_HEAT}), heater_read_answered(REG_DRYER_MODE, {DRYER_HEAT})},
       .shown = {"mode=heat preset=- target=?"}});
  cases.push_back({.name = "ClimateLevelHeaterModeHeatAccepted",
                   .entity = Entity::LEVEL_HEATER_CLIMATE,
                   .seed = nullptr,
                   .call = set_mode(cl::CLIMATE_MODE_HEAT),
                   .frames = {level_execute(heating_level::COMFORT, plain_status(0xFC00U | heating_level::COMFORT))},
                   .shown = {"mode=heat preset=- target=?"}});
  cases.push_back({.name = "ClimateThermostatModeAutoAccepted",
                   .entity = Entity::THERMOSTAT_CLIMATE,
                   .seed = nullptr,
                   .call = set_mode(cl::CLIMATE_MODE_AUTO),
                   .frames = {temperature_execute_with_mode_flags(THERMOSTAT_AUTO_MP, heating_mode_flags::AUTO,
                                                                  plain_status(THERMOSTAT_AUTO_MP))},
                   .shown = {"mode=auto preset=- target=?"}});
  cases.push_back({.name = "ClimateHeatPumpModeHeatAccepted",
                   .entity = Entity::HEAT_PUMP_CLIMATE,
                   .seed = nullptr,
                   .call = set_mode(cl::CLIMATE_MODE_HEAT),
                   .frames = {temperature_execute_with_fp16(HEAT_PUMP_COMFORT_MP, heating_fp16::ON,
                                                            plain_status(HEAT_PUMP_COMFORT_MP))},
                   .shown = {"mode=heat preset=- target=?"}});
  cases.push_back(
      {.name = "ClimateHeatPumpModeOffAccepted",
       .entity = Entity::HEAT_PUMP_CLIMATE,
       .seed = nullptr,
       .call = set_mode(cl::CLIMATE_MODE_OFF),
       .frames = {temperature_execute_with_fp16(HEATING_OFF_MP, heating_fp16::OFF, plain_status(HEATING_OFF_MP))},
       .shown = {}});
  cases.push_back({.name = "ClimatePresetNoProfileMapsIsNotSent",
                   .entity = Entity::CLIMATE,
                   .seed = radiator_in(HeatingMode::MANUAL),
                   .call = set_preset(cl::CLIMATE_PRESET_HOME),
                   .frames = {},
                   .shown = {}});

  return cases;
}

}  // namespace

INSTANTIATE_TEST_SUITE_P(Cases, HeaterWriteSequence,
                         ::testing::Combine(::testing::ValuesIn(all_cases()), ::testing::Bool()),
                         [](const ::testing::TestParamInfo<std::tuple<Case, bool>> &info) {
                           return std::string(std::get<0>(info.param).name) +
                                  (std::get<1>(info.param) ? "Optimistic" : "Confirmed");
                         });
