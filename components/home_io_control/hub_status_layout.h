#pragma once

/// @file hub_status_layout.h
/// @brief Byte offsets and minimum lengths of the status-bearing payloads that hub_status.cpp decodes.
/// @ingroup hioc_hub
///
/// The layout the hub's status decoder reads (0x04 replies, 0x71 updates, 0x57 metadata), kept in one place so the
/// corpus decode test checks captures against these offsets and not a copy of them. The remaining-time fields of a
/// status reply, which a pure rule reads, are in decisions_status.h.

#include "proto_codecs.h"

#include <cstdint>

namespace esphome {
namespace home_io_control {

/// Minimum payload length for 0x04 position-bearing replies: bytes 0-5 (stopped flag, target,
/// current) are mandatory; bytes 6-7 (remaining time) are optional and checked separately.
constexpr uint8_t PRIVATE_RESPONSE_MIN_DATA_LEN = 6;
constexpr uint8_t STATUS_UPDATE_MIN_DATA_LEN = 11;       ///< Minimum payload length for a 0x71 position update.
constexpr uint8_t GET_NAME_RESPONSE_MIN_DATA_LEN = 1;    ///< Minimum payload length for 0x51 name-bearing replies.
constexpr uint8_t GET_INFO2_RESPONSE_MIN_DATA_LEN = 12;  ///< Minimum payload length for 0x57 type/subtype metadata.
constexpr uint8_t ERROR_RESPONSE_MIN_DATA_LEN = 1;       ///< Minimum payload length for 0xFE result-bearing replies.
constexpr uint8_t EXTENDED_TILT_RESPONSE_MIN_DATA_LEN =
    15;  ///< Minimum payload length for tilt-capable extended status replies.
constexpr uint8_t STATUS_STOPPED_FLAGS_OFFSET = 0;  ///< Byte holding the execution state (and STATUS_STOPPED).
constexpr uint8_t STATUS_BATTERY_OFFSET = 1;  ///< Byte holding STATUS_BATTERY_MASK, the same in 0x04 and 0x71 payloads.
// A 0x04 payload does not describe its own layout — which fields these offsets name depends on
// the request that drew the reply, and only the caller knows that. A reply to a tilt EXECUTE puts
// the tilt selector 0x20 at offset 4 and a 16-bit slat angle at 5..6, straddling the bytes a
// reply to a status poll uses for the current position (4..5). Do not try to recover the
// difference by sniffing the payload: 0x20 is also a perfectly legal current-position MSB (raw
// 0x2000-0x20FF is 16.0%-16.5%), and a tilt ack is 8 bytes like a status reply carrying the remaining time,
// so neither a `data[4] == STATUS_TILT_SELECTOR` test nor a length test can separate them — the
// first would blank real readings from any cover resting near 16%. The request-derived
// `trust_position` parameter on update_device_status_() is the discriminator, and the only
// correct one. See tests/corpus/captures/exchange/tilt_cover_exchange_ack_tilt_block*.yaml.
constexpr uint8_t PRIVATE_RESPONSE_TARGET_OFFSET = 2;   ///< Target-position MSB offset in 0x04 replies.
constexpr uint8_t PRIVATE_RESPONSE_CURRENT_OFFSET = 4;  ///< Current-position MSB offset in 0x04 replies.
constexpr uint8_t STATUS_UPDATE_TARGET_OFFSET = 5;      ///< Target-position MSB offset in 0x71 updates.
constexpr uint8_t STATUS_UPDATE_CURRENT_OFFSET = 7;     ///< Current-position MSB offset in 0x71 updates.
// The 0x71 position fields sit inside the EVENT_STATUS_CHANGE event data (decode_status_update_event()).
static_assert(STATUS_UPDATE_TARGET_OFFSET == STATUS_UPDATE_EVENT_DATA_OFFSET,
              "the target position is the first byte of the status-change event data");
static_assert(STATUS_UPDATE_LAST_COMMAND_OFFSET > STATUS_UPDATE_EVENT_DATA_OFFSET,
              "the last-command record is part of the status-change event data");
constexpr uint8_t GET_INFO2_TYPE_OFFSET = 10;          ///< Packed device type byte in 0x57 replies.
constexpr uint8_t GET_INFO2_TYPE_SUBTYPE_OFFSET = 11;  ///< Packed type low bits plus subtype byte in 0x57 replies.
constexpr uint8_t EXTENDED_TILT_SELECTOR_OFFSET = 12;  ///< Selector byte announcing extended tilt payload.
constexpr uint8_t EXTENDED_TILT_MSB_OFFSET = 13;       ///< Tilt-position MSB within extended replies.
constexpr uint8_t EXTENDED_TILT_LSB_OFFSET = 14;       ///< Tilt-position LSB within extended replies.

}  // namespace home_io_control
}  // namespace esphome
