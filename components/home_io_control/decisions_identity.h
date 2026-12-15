#pragma once

/// @file decisions_identity.h
/// @brief Pure decisions of the identity step: its bounds and what is worth a log line (ADR 0167).
/// @ingroup hioc_hub
///
/// Inline, stateless helpers, testable without radio hardware or timing.

#include "proto_device_kinds.h"

#include <cstdint>
#include <optional>
#include <string_view>

namespace esphome {
namespace home_io_control {
namespace decisions {

/// @brief Tries of each request of the identity step (the name, the product number, a register).
/// @details Few on purpose: the step is an extra, and a device that does not answer costs these tries and no more.
///          A device asked for everything costs at most three requests (a heater kind with models: the name, the
///          number, the mode register), so at most 3 * IDENTITY_MAX_TRIES transmissions.
constexpr uint8_t IDENTITY_MAX_TRIES = 2;

/// @brief Runs of the product number check after boot before the hub gives up on it for this boot.
/// @details Each run asks one request with IDENTITY_MAX_TRIES tries and runs only after the device reported a status,
///          the same idea as HEATER_MODEL_CHECK_MAX_RUNS.
constexpr uint8_t IDENTITY_CHECK_MAX_RUNS = 3;

/// @brief Time a scan spends on the identity step in all, whatever number of devices answered it.
/// @details A scan lists up to SCAN_MAX_REPLIES devices. A try costs about 1.3 s for a low-power device (its wake-up
///          preamble, the reply window and the gap) and about 0.7 s for a mains device. A device silent on its name
///          is asked nothing more (2 tries); one that answers is asked up to two more requests (up to 6 tries in all,
///          about 8 s for a low-power device), so the unbounded worst case is minutes. No device is started after the
///          budget is used up; the one running finishes, so the step ends within the budget and the time of one
///          device.
constexpr uint32_t IDENTITY_SCAN_BUDGET_MS = 30000;

/// @brief May the step start on another device?
/// @param elapsed_ms Time since the step began (a difference of `millis()`, so it survives the counter's wrap).
/// @param budget_ms The budget; 0 means none.
/// @return true when there is no budget or it is not used up.
[[nodiscard]] inline bool identity_may_start(uint32_t elapsed_ms, uint32_t budget_ms) {
  return budget_ms == 0 || elapsed_ms < budget_ms;
}

/// @brief Is a product number the log should ask the owner to report?
/// @param number What the device answered.
/// @param matched Whether a row of the product table matched it.
/// @return true for a non-empty number that no row matches. An empty number is a normal answer.
[[nodiscard]] inline bool identity_number_is_worth_reporting(std::string_view number, bool matched) {
  return !number.empty() && !matched;
}

/// @brief What the product number check after boot says about a declared model.
enum class DeclaredModelHint : uint8_t {
  NONE,     ///< The number matches no row, or leads to the declared model: nothing to say.
  SUGGEST,  ///< The number leads to a model and the YAML declares none: say what it can declare.
  DIFFERS,  ///< The number leads to another model than the declared one, the plain product included: warn.
};

/// @brief Compare the model a product number leads to with the declared one.
/// @details Only positive evidence questions a declaration: a number without a row suggests nothing, so it cannot
///          contradict.
/// @param declared The model of the YAML, NONE when it declares none.
/// @param suggested What the number leads to: a model, NONE for a row that says the plain product of the (type,
///        subtype), or nothing for no row.
/// @return The hint to log. A row of the plain product questions a declared model and suggests none.
[[nodiscard]] inline DeclaredModelHint classify_declared_model(DeviceModel declared,
                                                               std::optional<DeviceModel> suggested) {
  if (!suggested.has_value() || *suggested == declared)
    return DeclaredModelHint::NONE;
  return declared == DeviceModel::NONE ? DeclaredModelHint::SUGGEST : DeclaredModelHint::DIFFERS;
}

}  // namespace decisions
}  // namespace home_io_control
}  // namespace esphome
