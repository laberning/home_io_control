#pragma once

/// @file decisions_transport.h
/// @brief Pure rules for a user's command to a unit whose data transport other controllers use (ADR 0178).
/// @ingroup hioc_hub
///
/// The dispatcher asks command_wait() whether a queued write runs, waits or is given up; the hub asks
/// transport_quiet_ms() how long after a foreign frame the transport counts as free for a unit. Inline and stateless,
/// testable without radio hardware or timing.

#include "device_features.h"
#include "proto_timing.h"

#include <cstdint>
#include <optional>

namespace esphome {
namespace home_io_control {
namespace decisions {

/// Who uses the data transport of a unit right now.
enum class TransportUse : uint8_t {
  FREE,      ///< Nobody the hub knows of.
  OWN_READ,  ///< A read of the hub is open; it ends by itself.
  FOREIGN,   ///< Another controller's transfer frame is too recent.
};

/// What a queued write to a unit whose commands wait does now.
enum class CommandWait : uint8_t {
  RUN,      ///< Send it.
  WAIT,     ///< Leave it queued.
  GIVE_UP,  ///< It has waited TRANSFER_COMMAND_WAIT_MS and the unit is still busy: it is not sent.
};

/// @brief Whether a command of a device waits for the shared data transport at all.
/// @param features The device's capabilities.
[[nodiscard]] constexpr bool commands_wait(DeviceFeatures features) {
  return has_feature(features, device_feature::COMMANDS_WAIT_FOR_TRANSPORT);
}

/// @brief How long after another controller's transfer frame the data transport of a device counts as free for the
/// hub's commands and their read-backs.
/// @param features The device's capabilities.
[[nodiscard]] constexpr uint32_t transport_quiet_ms(DeviceFeatures features) {
  return commands_wait(features) ? TRANSFER_COMMAND_QUIET_MS : TRANSFER_FOREIGN_QUIET_MS;
}

/// @brief Run, wait or give up, for a write to a unit whose commands wait.
/// @details The write waits while the transport is in use, and for TRANSFER_COMMAND_QUIET_MS after it was last turned
///          away, so a unit whose other controller the hub does not hear is not asked on every loop pass. Once
///          TRANSFER_COMMAND_WAIT_MS have passed since @p since_ms it no longer waits for either: it runs once more if
///          the transport is free, and is given up if not. So a write whose time ran out behind the hub's own work
///          still gets its try, and one more busy answer ends it, however late the next question comes. A read of the
///          hub never ends the wait: it is over soon, and several settings changed together would otherwise fail on the
///          read-backs of the first ones. The elapsed times are unsigned differences, so they hold across a millis()
///          wrap.
/// @param use Who uses the transport.
/// @param tried_ms When the write was last turned away; empty if it never was.
/// @param since_ms When the write first had to wait; empty if it never had to.
/// @param now millis().
[[nodiscard]] constexpr CommandWait command_wait(TransportUse use, std::optional<uint32_t> tried_ms,
                                                 std::optional<uint32_t> since_ms, uint32_t now) {
  if (use == TransportUse::OWN_READ)
    return CommandWait::WAIT;
  const bool just_tried = tried_ms && now - *tried_ms < TRANSFER_COMMAND_QUIET_MS;
  const bool had_last_try = tried_ms && since_ms && *tried_ms - *since_ms >= TRANSFER_COMMAND_WAIT_MS;
  if (use == TransportUse::FREE && !just_tried && !had_last_try)
    return CommandWait::RUN;
  const bool time_over = since_ms && now - *since_ms >= TRANSFER_COMMAND_WAIT_MS;
  return time_over ? CommandWait::GIVE_UP : CommandWait::WAIT;
}

}  // namespace decisions
}  // namespace home_io_control
}  // namespace esphome
