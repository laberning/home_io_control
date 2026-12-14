/// @file device_dhw.cpp
/// @brief Wire facts of a domestic hot water heater that are not registers: its operating-mode word and the names of
/// its modes and heating sources.
/// @ingroup hioc_devices

#include "device_dhw.h"

namespace esphome {
namespace home_io_control {

const char *dhw_heating_source_name(int heat_pump, int element) {
  if (heat_pump < 0 || element < 0)
    return nullptr;
  if (heat_pump != 0)
    return element != 0 ? "heat pump and electric backup" : "heat pump";
  return element != 0 ? "electric backup" : "idle";
}

const char *dhw_mode_name(uint8_t value) {
  switch (static_cast<DhwMode>(value)) {
    case DhwMode::AUTO:
      return "auto";
    case DhwMode::MANUAL_ECO_ON:
      return "manual eco on";
    case DhwMode::MANUAL_ECO_OFF:
      return "manual eco off";
  }
  return nullptr;
}

const char *dhw_electric_mode_name(uint8_t value) {
  switch (static_cast<DhwMode>(value)) {
    case DhwMode::AUTO:
      return "auto";
    case DhwMode::MANUAL_ECO_OFF:
      return "manual electric";
    case DhwMode::MANUAL_ECO_ON:
      break;
  }
  return nullptr;
}

const char *dhw_operating_range_name(uint8_t value) {
  switch (static_cast<DhwOperatingRange>(value)) {
    case DhwOperatingRange::OFF_PEAK:
      return "off_peak";
    case DhwOperatingRange::TIME_SLOTS:
      return "time_slots";
    case DhwOperatingRange::ELEMENT_OFF_PEAK:
      return "element_off_peak";
    case DhwOperatingRange::ELEMENT_TIME_SLOTS:
      return "element_time_slots";
    case DhwOperatingRange::AROUND_THE_CLOCK:
      return "around_the_clock";
  }
  return nullptr;
}

std::optional<uint8_t> dhw_operating_range_code(std::string_view name) {
  for (uint8_t code = 0; code <= DHW_OPERATING_RANGE_MAX; code++) {
    if (name == dhw_operating_range_name(code))
      return code;
  }
  return std::nullopt;
}

}  // namespace home_io_control
}  // namespace esphome
