#pragma once

/// @file binary_entity_positions.h
/// @brief The position values a binary entity (light, switch, lock) writes for on and off.
/// @ingroup hioc_hub
///
/// A light, switch or lock has no position of its own: its on and off states travel as the two ends of the
/// position scale. The queue that stores the operation (operation_queue.h) and the helpers that classify a
/// position (entity_helpers.h) both read the values here, so neither has to include the other.

#include <cstdint>

namespace esphome {
namespace home_io_control {

/// Position value written for binary ON commands (light on, switch on, lock unlock).
static constexpr uint8_t BINARY_ENTITY_ON_POSITION = 0;
/// Position value written for binary OFF commands (light off, switch off, lock lock).
static constexpr uint8_t BINARY_ENTITY_OFF_POSITION = 100;

}  // namespace home_io_control
}  // namespace esphome
