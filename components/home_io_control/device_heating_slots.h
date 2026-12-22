#pragma once

/// @file device_heating_slots.h
/// @brief A heat-pump water heater's two daily heating time slots: register 0x000B, its eight value bytes, the text a
/// person reads and types, and the limits a write keeps (ADR 0168).
/// @ingroup hioc_devices
///
/// An Atlantic heat-pump water heater can limit its heating to two daily slots. Register 0x000B of family 0x00 holds
/// both as eight bytes: for the first slot and then the second, the start hour, the start minute, the end hour and the
/// end minute. An end before its start lies on the next day. An end equal to its start means the slot is off. The
/// eight bytes are two numbers per time and four times, not one number, so the register is not a row of the register
/// table (device_heating.h); this module owns its layout, the text form and the limits. It is pure: no device
/// record, no radio.
///
/// The limits are HeatingSlotLimits, and heating_slot_limits() picks them from the heater's capabilities and from the
/// minimum its product row names once the heater has answered its product number. The general
/// ones are those of the public Explorer V4 manual: the first slot runs 4 to 14 hours and both together 8 to 14 hours.
/// The manual of the Calypso Split allows 12 hours for the first slot (issue #308). A second slot that runs is at least
/// 2 hours long: a Calypso Split V2 refused 22:00 to 23:30 and took 22:00 to 00:00, and its display offers no shorter
/// slot (issue #308). They hold for what the hub writes, never for what the heater reports: a value the heater holds
/// is shown as it is, including a first slot that is off or longer than the limit.
///
/// Evidence: the eight bytes `16 00 0A 00 10 00 12 00` read on an Atlantic Calypso Connecté in every state of its
/// operating range, 22:00 to 10:00 and 16:00 to 18:00 on its display (issue #198, corpus capture
/// `tests/corpus/captures/exchange/atlantic_calypso_exchange_heating_slots_read.yaml`); the register read on a Calypso
/// Split V2 (`0A 00 12 00 16 1E 16 1E`, 10:00 to 18:00 and off, issue #308), which also took writes of it and showed
/// them on its display (issue #308); the limits of the Explorer V4 manual (issue #311).
///
/// \todo Experimental on the Calypso Connecté and the Explorer V4: only a Calypso Split V2 has taken a write, and
///       nobody has read the register on an Explorer V4. Only the Split V2 has been seen to refuse a second slot under
///       2 hours. Which slots a heater takes besides full and half hours is unknown. The display of the wall-mounted
///       Calypso V2 asks for 12 hours in total (issue #313) and its heater refuses less (issue #309); the hub checks
///       that only after the heater has answered its product number, because it is declared like the Connecté, for
///       which nobody has reported such a limit.

#include "device_features.h"
#include "device_heating.h"
#include "proto_private_registers.h"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace esphome {
namespace home_io_control {

/// @brief Low byte of the heating slots register; the high byte is DHW_REGISTER_HIGH_BYTE (family 0x00).
constexpr uint8_t DHW_HEATING_SLOTS_REGISTER = 0x0B;

/// @brief Number of value bytes the register holds: start and end of two slots, each an hour and a minute.
constexpr size_t HEATING_SLOTS_VALUE_SIZE = 8;

/// @brief Length of a slots write payload: the four-byte request header and the eight value bytes.
constexpr size_t HEATING_SLOTS_PAYLOAD_SIZE = PRIVATE_REGISTER_HEADER_SIZE + HEATING_SLOTS_VALUE_SIZE;

// === Limits a write keeps ===

/// @brief The general shortest first slot, in hours.
constexpr uint8_t HEATING_SLOT_FIRST_MIN_HOURS = 4;
/// @brief The general longest first slot, in hours.
constexpr uint8_t HEATING_SLOT_FIRST_MAX_HOURS = 14;
/// @brief The general shortest total of both slots, in hours.
constexpr uint8_t HEATING_SLOTS_TOTAL_MIN_HOURS = 8;
/// @brief The general longest total of both slots, in hours.
constexpr uint8_t HEATING_SLOTS_TOTAL_MAX_HOURS = 14;
/// @brief The general shortest second slot that runs, in hours.
constexpr uint8_t HEATING_SLOT_SECOND_MIN_HOURS = 2;

/// @brief The slot lengths a write to one kind of heater may carry, in whole hours. The defaults are the general ones.
struct HeatingSlotLimits {
  uint8_t first_min_h{HEATING_SLOT_FIRST_MIN_HOURS};   ///< The shortest first slot.
  uint8_t first_max_h{HEATING_SLOT_FIRST_MAX_HOURS};   ///< The longest first slot.
  uint8_t total_min_h{HEATING_SLOTS_TOTAL_MIN_HOURS};  ///< The shortest total of both slots.
  uint8_t total_max_h{HEATING_SLOTS_TOTAL_MAX_HOURS};  ///< The longest total of both slots.
  uint8_t second_min_h{
      HEATING_SLOT_SECOND_MIN_HOURS};  ///< The shortest second slot that runs; a slot that is off is always taken.
};

/// @brief The limits a write to a heater keeps, from its capabilities and the product it answered it is.
/// @param features The heater's capabilities (IoDevice::features).
/// @param product_total_min_h The least total the heater's product row names (IoDevice::product_slots_total_min_h);
///        0 before the heater has answered its product number or when its row names none. The larger minimum wins.
/// @return The general limits, with a first slot of at most 12 hours for a heater with
///         DeviceFeature::HOT_WATER_FIRST_SLOT_TO_12_HOURS and the total raised to `product_total_min_h`.
[[nodiscard]] HeatingSlotLimits heating_slot_limits(DeviceFeatures features, uint8_t product_total_min_h);

/// @brief Minutes in an hour.
constexpr uint16_t HEATING_SLOT_MINUTES_PER_HOUR = 60;
/// @brief The step of a time a write may carry, in minutes: full and half hours, the only minutes seen.
constexpr uint8_t HEATING_SLOT_STEP_MINUTES = 30;

/// @brief A time of day as the register holds it.
struct HeatingSlotTime {
  uint8_t hour{0};    ///< 0 to 23.
  uint8_t minute{0};  ///< 0 to 59.
  /// @return true when every field is the same.
  [[nodiscard]] bool operator==(const HeatingSlotTime &other) const = default;
  /// @return Minutes since midnight.
  [[nodiscard]] uint16_t minutes_of_day() const {
    return static_cast<uint16_t>((hour * HEATING_SLOT_MINUTES_PER_HOUR) + minute);
  }
};

/// @brief One heating slot: from a start to an end, across midnight when the end is before the start.
struct HeatingSlot {
  HeatingSlotTime start;  ///< When the slot begins.
  HeatingSlotTime end;    ///< When it ends; equal to the start for a slot that is off.
  /// @return true when every field is the same.
  [[nodiscard]] bool operator==(const HeatingSlot &other) const = default;
  /// @return true when the slot is off: its end equals its start.
  [[nodiscard]] bool is_off() const { return this->start == this->end; }
  /// @return The length in minutes, across midnight too; 0 for a slot that is off.
  [[nodiscard]] uint16_t length_minutes() const;
};

/// @brief Both heating slots.
struct HeatingSlots {
  HeatingSlot first;   ///< The first slot.
  HeatingSlot second;  ///< The second slot.
  /// @return true when every field is the same.
  [[nodiscard]] bool operator==(const HeatingSlots &other) const = default;
};

/// @brief Why a write of slots is refused.
enum class HeatingSlotsRefusal : uint8_t {
  NONE,           ///< The slots may be written.
  SHAPE,          ///< The text is not `HH:MM-HH:MM, HH:MM-HH:MM`.
  NOT_A_TIME,     ///< A time has an hour above 23 or a minute above 59.
  NOT_A_STEP,     ///< A time is not on a full or half hour.
  FIRST_LENGTH,   ///< The first slot is shorter or longer than its limits.
  OVERLAP,        ///< The two slots overlap.
  TOTAL_LENGTH,   ///< Both slots together are shorter or longer than their limits.
  SECOND_LENGTH,  ///< The second slot runs, but for less than its shortest length.
};

/// @brief The reason a write was refused, in words for a log line.
/// @param refusal A refusal other than NONE.
/// @param limits The limits the slots were judged by; a refused length names them.
/// @return The reason; "" for NONE.
[[nodiscard]] std::string heating_slots_refusal_text(HeatingSlotsRefusal refusal, const HeatingSlotLimits &limits);

/// @brief Decode the value bytes of a read of the heating slots register.
/// @details Any time the heater reports is shown as it is, so a first slot that is off or outside the manual's limits
///          decodes. The whole value is invalid, and nothing is decoded, when an hour is above 23 or a minute above 59.
/// @param value The value bytes of the reply, after the four-byte echo.
/// @return The slots; nullopt when there are not exactly HEATING_SLOTS_VALUE_SIZE bytes or a time is not a time of day.
[[nodiscard]] std::optional<HeatingSlots> decode_heating_slots(std::span<const uint8_t> value);

/// @brief Encode the write of both slots: `0C 61 00 0B` and the eight value bytes.
/// @details Refuses slots whose times are not times of day; the limits of a write are
///          heating_slots_write_refusal()'s, which the caller asks first.
/// @param slots The slots to write.
/// @param out Output buffer of HEATING_SLOTS_PAYLOAD_SIZE bytes.
/// @return HEATING_SLOTS_PAYLOAD_SIZE, or 0 (nothing written) when a time is not a time of day.
size_t encode_heating_slots_write(const HeatingSlots &slots, uint8_t out[HEATING_SLOTS_PAYLOAD_SIZE]);

/// @brief The slots as the text a person reads: `22:00-10:00, 16:00-18:00`, `off` for a slot that is off.
/// @param slots The slots.
/// @return The text.
[[nodiscard]] std::string format_heating_slots(const HeatingSlots &slots);

/// @brief Whether the hub may write these slots.
/// @details The one judgement of a write, for the text entity and the controller alike: every time on a full or half
///          hour, the first slot and the total of both within the heater's limits (so the first is never off), the two
///          slots not overlapping, and the second slot off or at least as long as its limit. A slot that is off adds no
///          time and overlaps nothing.
/// @param slots The slots to write.
/// @param limits The heater's limits (heating_slot_limits()).
/// @return NONE when they may be written, else the first limit they break.
[[nodiscard]] HeatingSlotsRefusal heating_slots_write_refusal(const HeatingSlots &slots,
                                                              const HeatingSlotLimits &limits);

/// @brief What a typed text came to.
struct HeatingSlotsParse {
  std::optional<HeatingSlots> slots;                        ///< The slots to write; nullopt when refused.
  HeatingSlotsRefusal refusal{HeatingSlotsRefusal::SHAPE};  ///< NONE when @ref slots is set.
};

/// @brief Read the text a person typed and judge it by the limits of a write.
/// @details `HH:MM-HH:MM, HH:MM-HH:MM`; each slot may be `off` and the second may be left out, which is the same.
///          A slot that is off writes the start the heater holds for it as start and end, so the heater's own menu
///          shows the slot as it was, only off. The hour may have one digit. A comma with nothing after it is refused.
/// @param text The text.
/// @param held The slots the heater holds now; its starts are kept for a slot that is off.
/// @param limits The heater's limits (heating_slot_limits()).
/// @return The slots, or the reason the text is refused.
[[nodiscard]] HeatingSlotsParse parse_heating_slots(std::string_view text, const HeatingSlots &held,
                                                    const HeatingSlotLimits &limits);

}  // namespace home_io_control
}  // namespace esphome
