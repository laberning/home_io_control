#pragma once

/// @file cover_operation_report.h
/// @brief How a queued cover operation ended (CoverOperationReport), reported by ticket.
/// @ingroup hioc_hub
///
/// The queue gives the cover operations that a caller may wait for (DEVICE_COMMAND, SET_POSITION_AUTOMATIC,
/// SET_FAVORITE_POSITION, CLEAR_FAVORITE_POSITION) a ticket, and the hub reports each one when it has finished
/// (ADR 0155). The caller that queued an operation recognises the report by its ticket; nobody else has to listen.
/// Plain data, no ESPHome dependencies.

#include <cstdint>
#include <functional>

namespace esphome {
namespace home_io_control {

/// @brief Which way an open in rain went (ADR 0165), for the one command that has more than one: the normal open or
/// the rain override.
enum class RainOpeningWay : uint8_t {
  NONE,            ///< Not an open in rain, or nothing was sent.
  NORMAL_OPEN,     ///< The normal open ended the command: taken, or refused or unanswered with no override after it.
  OVERRIDE,        ///< The window kept to its rain limit, so the override's two commands decided the end.
  OVERRIDE_AGAIN,  ///< The hub's own override still ran, so no normal open was sent and the override's two commands
                   ///< decided the end.
};

/// @brief How a queued cover operation ended.
enum class CoverOperationOutcome : uint8_t {
  TAKEN,        ///< The device closed the exchange with a reply.
  UNCONFIRMED,  ///< The device challenged the command and never closed the exchange; the command counts as delivered.
  LIMITED,      ///< The device closed the exchange with a reply that says it kept to a limit of its own and did not
                ///< do what the command asked; CoverOperationReport::result_code names the code.
  REFUSED,      ///< The device refused with an error reply; CoverOperationReport::result_code says why.
  NO_ANSWER,    ///< The command went out (or the hub tried to send it) and the device did not answer.
  NOT_SENT,     ///< The hub sent nothing: the device is unknown, the hub is not set up, a guard rejected the device or
                ///< the frame could not be built.
  DROPPED,      ///< The operation was removed from the queue before it ran. No removal path exists today; a path that
                ///< removes a ticketed operation reports it so, so that nobody waits for it.
};

/// @brief The end of one queued cover operation.
struct CoverOperationReport {
  uint32_t ticket{0};  ///< The ticket the queue returned when the operation was queued (never 0).
  CoverOperationOutcome outcome{CoverOperationOutcome::NO_ANSWER};
  uint8_t result_code{0};  ///< REFUSED: the result byte of the refusal (0 for a refusal without one). LIMITED: the
                           ///< reply's result code in the same form. 0 for every other outcome.
  RainOpeningWay way{RainOpeningWay::NONE};  ///< Which way an open in rain went; NONE for every other operation.
};

/// @brief Receives the reports of queued cover operations, from the main loop.
using CoverOperationReportFn = std::function<void(const CoverOperationReport &report)>;

}  // namespace home_io_control
}  // namespace esphome
