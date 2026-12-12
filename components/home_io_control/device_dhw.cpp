/// @file device_dhw.cpp
/// @brief Wire facts of a domestic hot water heater that are not registers: its operating-mode word and the names of
/// its modes and heating sources.
/// @ingroup hioc_devices

#include "device_dhw.h"

#include <iterator>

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

std::optional<DhwShowerRange> decode_dhw_shower_range(std::span<const uint8_t> value) {
  if (value.size() != DHW_SHOWER_RANGE_SIZE || value[0] != 0 || value[2] != 0)
    return std::nullopt;  // two big-endian numbers that fit a byte
  const DhwShowerRange range{.lowest = value[1], .highest = value[3]};
  constexpr auto steps = static_cast<int>(std::size(DHW_MANUAL_SHOWER_KNOTS));
  if (range.lowest == 0 || range.highest - range.lowest != steps - 1)
    return std::nullopt;
  return range;
}

int dhw_manual_showers_shift(const DhwShowerRange &range) {
  return static_cast<int>(range.lowest) - static_cast<int>(DHW_MANUAL_SHOWER_KNOTS[0].raw);
}

}  // namespace home_io_control
}  // namespace esphome
