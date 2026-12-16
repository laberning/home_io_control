#pragma once

/// @file proto_codecs.h
/// @brief Device-name, address-classification and 1W-frame codecs.
/// @ingroup hioc_protocol
///
/// Higher-level decode/encode helpers layered on the frame container:
/// Latin-1 device-name round-tripping, broadcast address classification and
/// structured decoding of overheard 1W remote frames.

#include "proto_constants.h"
#include "proto_device_kinds.h"
#include "proto_sizes.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>

namespace esphome {
namespace home_io_control {

struct IoFrame;  // Defined in proto_frame.h; decode_1w_frame takes it by reference.

/// @brief The 16-bit big-endian word at `bytes` (the protocol's multi-byte fields, most significant byte first).
/// @param bytes Pointer to two readable bytes.
/// @return The word.
[[nodiscard]] constexpr uint16_t read_u16_be(const uint8_t *bytes) {
  return static_cast<uint16_t>((bytes[0] << BITS_PER_BYTE) | bytes[1]);
}

// ============================================================================
// Device Name Codec
// ============================================================================

static constexpr uint8_t DEVICE_NAME_WRITE_CHAR_LIMIT = 15;  ///< Reference write limit before the trailing null.
static constexpr uint8_t DEVICE_NAME_WRITE_PAYLOAD_SIZE =
    DEVICE_NAME_WRITE_CHAR_LIMIT + 1;  ///< Fixed write payload: 15 visible chars plus trailing null/padding.
static constexpr uint16_t LATIN1_CODEPOINT_MAX = 0x00FF;  ///< Highest Unicode code point representable in Latin-1.

/// @brief Validation result for outbound device-name writes.
enum class DeviceNameValidationError : uint8_t {
  NONE = 0x00,              ///< Name is valid and encodable.
  EMPTY = 0x01,             ///< Name is empty after normalization.
  TOO_LONG = 0x02,          ///< Name exceeds the 15-character write limit.
  INVALID_UTF8 = 0x03,      ///< Name contains malformed UTF-8 bytes.
  UNSUPPORTED_CHAR = 0x04,  ///< Name contains characters outside Latin-1.
};

/// @brief Decode a device-name payload from IO-Homecontrol's Latin-1 wire format into UTF-8.
/// Some devices prepend an extra byte before the first character and many pad the payload with
/// trailing 0x00 or 0x20 bytes. This helper normalizes those quirks and truncates the result to
/// fit DEVICE_NAME_BUFFER_SIZE - 1 bytes when copied into IoDevice::name.
/// @param data Raw payload pointer from CMD_GET_NAME_RESP.
/// @param len Raw payload length in bytes.
/// @return Normalized UTF-8 name, or an empty string when the payload carries no usable characters.
std::string decode_device_name_payload(const uint8_t *data, uint8_t len);

/// Width of the product number at the start of a CMD_GET_INFO1_RESP payload: the ten ASCII characters of the RS100
/// Solar io's answer (corpus somfy_rs100_probe_get_info1_sx1262). The window of the other capture
/// (velux_window_probe_metadata_replies) starts with nine zeros.
static constexpr uint8_t GET_INFO1_PRODUCT_NUMBER_SIZE = 10;

/// @brief Decode the product number of a CMD_GET_INFO1_RESP (0x55).
/// @details The payload starts with the number as ASCII text, ended by a zero byte or by the width of the field
///          (GET_INFO1_PRODUCT_NUMBER_SIZE). A device with no number answers zeros there, which is a normal answer and
///          gives an empty number. Anything that is not printable ASCII before the end of the text (a number that
///          would need a guess to read) gives an empty number too; trailing spaces are dropped. The rest of the payload
///          is not decoded.
/// @param frame A received frame.
/// @param number Receives the number; empty when the answer carries none.
/// @return false when `frame` is not a CMD_GET_INFO1_RESP; true otherwise, also with an empty number.
bool decode_get_info1_product_number(const IoFrame &frame, std::string &number);

/// @brief Trim leading and trailing ASCII whitespace from a string.
/// This is shared by device-name validation and management actions so both paths normalize input
/// consistently before comparing or writing device metadata.
/// @param value Input string.
/// @return Copy of the string with leading and trailing ASCII whitespace removed.
std::string trim_ascii_whitespace(const std::string &value);
/// @brief Validate and encode a user-supplied UTF-8 device name into the fixed Latin-1 write payload.
/// The outbound payload is a fixed 16-byte field: up to 15 Latin-1 characters followed by trailing
/// zero padding. Leading and trailing ASCII whitespace are trimmed before validation so write-back
/// verification against the device's padded storage is deterministic.
/// @param name User-supplied UTF-8 device name.
/// @param payload Output buffer for the fixed write payload (16 bytes, zero-padded on success).
/// @param normalized_name Output normalized UTF-8 name used for later verification/logging.
/// @return Validation status indicating success or the reason the name cannot be written.
DeviceNameValidationError encode_device_name_payload(const std::string &name,
                                                     uint8_t payload[DEVICE_NAME_WRITE_PAYLOAD_SIZE],
                                                     std::string &normalized_name);
/// @brief Return a stable symbolic name for a device-name validation result.
/// @param error Validation result.
/// @return Uppercase symbolic name.
const char *device_name_validation_error_name(DeviceNameValidationError error);
/// @brief Return a human-readable explanation for a device-name validation result.
/// @param error Validation result.
/// @return Short message suitable for logs and Home Assistant action events.
const char *device_name_validation_error_description(DeviceNameValidationError error);

// ============================================================================
// Address Classification
// ============================================================================

/// @brief Well-known address suffix values in the broadcast address space.
///
/// When the first byte of a 3-byte IO-Homecontrol address is 0x00, the low 6 bits
/// of the third byte carry a suffix that identifies the broadcast category.
/// @{
static constexpr uint8_t ADDRESS_SUFFIX_MASK = 0x3F;       ///< Mask to extract the 6-bit suffix from addr[2].
static constexpr uint8_t ADDRESS_SUFFIX_BROADCAST = 0x3F;  ///< Suffix for "all devices of this type" broadcast.
static constexpr uint8_t ADDRESS_SUFFIX_DISCOVERY = 0x3B;  ///< Suffix for discovery-related broadcasts.
/// @}

/// @brief Address classification categories for diagnostic purposes.
///
/// IO-Homecontrol uses the target address field to encode both unicast
/// device addresses and broadcast targets. The first byte being 0x00
/// indicates a broadcast; the remaining bytes encode the target device type.
enum class AddressClass : uint8_t {
  UNICAST = 0,        ///< Normal device-to-device unicast address (first byte != 0x00).
  BROADCAST_ALL,      ///< Broadcast to all devices of a type (address suffix 0x3F).
  BROADCAST_TYPE,     ///< Broadcast to specific device type with non-standard suffix.
  DISCOVERY,          ///< Discovery-related broadcast (address suffix 0x3B).
  UNKNOWN_BROADCAST,  ///< Broadcast pattern that does not match known suffixes.
};

/// @brief Classify an IO-Homecontrol 3-byte address.
///
/// Determines whether an address is unicast, a typed broadcast, or a
/// discovery-related broadcast based on protocol addressing rules.
/// @param addr Three-byte node address to classify.
/// @return Classification indicating the address type.
AddressClass classify_address(const uint8_t addr[NODE_ID_SIZE]);

/// @brief Get a human-readable name for an address classification.
/// @param address_class Classification returned by classify_address().
/// @return Null-terminated string such as "broadcast_all" or "unicast".
const char *address_class_name(AddressClass address_class);

/// @brief Extract the target device type from a typed broadcast address.
///
/// Broadcast addresses encode the device type in bits [9:2] of the combined
/// address bytes 1–2. This function extracts that type. Returns UNKNOWN
/// if the address is not a broadcast (first byte != 0x00).
/// @param addr Three-byte broadcast address.
/// @return DeviceType encoded in the address, or DeviceType::UNKNOWN for unicast.
DeviceType broadcast_target_type(const uint8_t addr[NODE_ID_SIZE]);

/// @brief Extract the device type a discovery request is restricted to.
///
/// A discovery address (suffix `0x3B`, see classify_address()) carries the same ten type bits as a
/// typed broadcast: `00 00 3B` is the open 32-slot window and `00 FF FB` asks only type-1023 nodes
/// to answer.
/// @param addr Three-byte destination of a discovery request.
/// @return The requested DeviceType, or DeviceType::UNKNOWN when the address is not a discovery
///         address, carries no type bits, or names an undefined type.
DeviceType discovery_target_type(const uint8_t addr[NODE_ID_SIZE]);

// Discovery answer windows, selected by the discovery address's suffix (discovery_slot_count()).
static constexpr uint8_t ADDRESS_SUFFIX_DISCOVERY_64 = 0x3C;   ///< Discovery suffix opening 64 slots.
static constexpr uint8_t ADDRESS_SUFFIX_DISCOVERY_128 = 0x3D;  ///< Discovery suffix opening 128 slots.
static constexpr uint8_t ADDRESS_SUFFIX_DISCOVERY_255 = 0x3E;  ///< Discovery suffix opening 255 slots.
static constexpr uint8_t DISCOVERY_SLOTS_32 = 32;    ///< Window of ADDRESS_SUFFIX_DISCOVERY, and the fallback.
static constexpr uint8_t DISCOVERY_SLOTS_64 = 64;    ///< Window of ADDRESS_SUFFIX_DISCOVERY_64.
static constexpr uint8_t DISCOVERY_SLOTS_128 = 128;  ///< Window of ADDRESS_SUFFIX_DISCOVERY_128.
static constexpr uint8_t DISCOVERY_SLOTS_255 = 255;  ///< Window of ADDRESS_SUFFIX_DISCOVERY_255.

/// @brief Number of answer slots a discovery request opens.
///
/// The low bits of a discovery address's last byte select the window: `3B` = 32 slots, `3C` = 64,
/// `3D` = 128, `3E` = 255 (the type bits above them do not matter). Any other suffix is read as the
/// smallest window. `3B` and `3D` are seen on air (corpus discovery captures; issue #215's
/// Freebox searches `3D` with a ~5.3 s repeat).
/// \todo `3C` = 64 and `3E` = 255 slots are unconfirmed: no capture of a search to either suffix yet.
/// @param addr Three-byte destination of a discovery request.
/// @return Slot count, 32 to 255.
uint8_t discovery_slot_count(const uint8_t addr[NODE_ID_SIZE]);

/// @brief Encode a device type into its typed-broadcast destination address — the exact inverse
/// of broadcast_target_type(), kept immediately beside it so the pair cannot drift apart.
///
/// The class occupies bits [9:2] and therefore **spans two bytes**: `out[0]` is always 0,
/// `out[1] = raw >> DEVICE_TYPE_LOW_BITS_SHIFT` carries the high bits, and
/// `out[2] = (raw << DEVICE_TYPE_HIGH_BITS_SHIFT) | DEVICE_SUBTYPE_MASK` carries the low bits
/// plus the all-ones subtype field that makes the address a broadcast ("any subtype of this
/// class"). A single-byte encoding looks right for classes 0–3 and silently produces the wrong
/// class from 4 upward — e.g. the light class (0x06) encodes to `00 01 BF`, not `00 00 BF`.
/// This is the addressing primitive 1W execute frames use: 1W commands a device *class*, never
/// an individual node, so this is the only destination a 1W builder ever needs.
/// @param type Device class to address.
/// @param out Output: 3-byte typed-broadcast destination address.
void encode_broadcast_address(DeviceType type, uint8_t out[NODE_ID_SIZE]);

/// @brief Encode a device type into its typed discovery address, the inverse of
/// discovery_target_type().
///
/// The same ten type bits as encode_broadcast_address(), with the discovery suffix
/// (ADDRESS_SUFFIX_DISCOVERY) in place of the all-subtypes mask: light (0x06) gives `00 01 BB`,
/// remote controller (1023) gives `00 FF FB`.
/// @param type Device class the discovery asks to answer.
/// @param out Output: 3-byte discovery destination address.
void encode_discovery_address(DeviceType type, uint8_t out[NODE_ID_SIZE]);

// ============================================================================
// 1W Remote Frame Decode
// ============================================================================

/// @brief Decode the "main" position/command bytes from a 1W execute payload.
///
/// 1W remotes encode their command intent in a 2-byte main field:
/// - main[0]: position (0–200 mapped to 0–100%), or a special command code.
/// - main[1]: modifier byte (0x03 = ventilation for POS_FAVORITE).
///
/// @param main0 First main byte (position or special code).
/// @param main1 Second main byte (modifier).
/// @param out Buffer to write the decoded string into (e.g., "CLOSE", "position 75%").
/// @param out_size Size of the output buffer.
void decode_1w_main_intent(uint8_t main0, uint8_t main1, char *out, size_t out_size);

/// @brief Resolve a 1W main-byte pair to an optimistic IO target position, if unambiguous.
///
/// Shares decode_1w_main_intent()'s special-code checks so the two never disagree. Returns
/// empty for POS_STOP (the caller must clear any optimistic target instead — stop is not a
/// target) and for codes with no settled position (FAVORITE/VENT/FORCE_OPEN/SECURED_TARGET/
/// DEFAULT/UNKNOWN) — those cases still get a confirmation poll, just no optimistic claim.
/// This is the reading of a heard frame; whatever follows a decoded frame reads it through oneway_frame_target(),
/// which also knows the hub's own 50 %.
/// @param main0 First main byte (position or special code).
/// @param main1 Second main byte (modifier); unused by every branch that resolves a target.
/// @return IO target position (0=open, 100=closed) if resolvable; empty otherwise.
std::optional<float> oneway_intent_to_target(uint8_t main0, uint8_t main1);

/// Functional parameter number a 1W frame carries the slat orientation of an exterior venetian blind in (VELUX KLF 200
/// API v3.18, Appendix 2, Table 276). Only the intent text assumes it: FP3 means the travel speed of an interior
/// venetian blind and other things for other kinds, and decode_1w_frame() keeps every parameter by its number.
static constexpr uint8_t ONEWAY_ORIENTATION_FP = 3;

/// @brief Write the intent text of a frame whose functional parameter ONEWAY_ORIENTATION_FP is read as a slat tilt.
///
/// A Relative value is an absolute tilt on the user scale (100 = open): `TILT 40%`. A Percent+- value is a step in
/// the same scale: `TILT +7%` turns the slats 7 points toward open, `TILT -7%` toward closed (the wire value of a
/// step is the other way round, see tilt_step_tenths_of()). A tenth shows only when it is not zero. The main
/// parameter "current" (MAIN_PARAMETER_STOP), which a wheel step carries, gives way to the tilt text; any other main
/// parameter keeps its text and the tilt follows it (`CLOSE TILT +7%`).
/// @param main0 First main byte.
/// @param main1 Second main byte.
/// @param fp Value of the functional parameter.
/// @param out Receives the text, ONEWAY_INTENT_BUFFER_SIZE bytes at most.
/// @param out_size Size of `out`.
/// @return true when `fp` is a tilt and `out` is written; false for the Current and Ignore values and for every value
///         outside the two methods, which leave the intent of the main parameter alone.
bool format_1w_tilt_intent(uint8_t main0, uint8_t main1, uint16_t fp, char *out, size_t out_size);

/// @brief Buffer size for the decoded 1W main-intent string.
static constexpr size_t ONEWAY_INTENT_BUFFER_SIZE = 32;

/// @brief The auto/manual state an A/M wall switch reports when its slider is flipped.
///
/// NONE for every frame that is not an A/M report (the layout is described with
/// ONEWAY_MODE_SWITCH_ACEI_SERVICE in proto_constants.h); UNKNOWN for a report whose state byte is
/// neither of the two values seen on air, so a new value shows up instead of being guessed.
enum class OneWayModeSwitch : uint8_t { NONE, AUTO, MANUAL, UNKNOWN };

/// @brief The name of an A/M report state as the log and the sender event render it.
/// @param state A decoded state.
/// @return `"auto"`, `"manual"`, `"unknown"`, or `""` for NONE.
const char *oneway_mode_switch_name(OneWayModeSwitch state);

/// @brief A 1W frame a remote sends by itself that carries a measured value and asks nothing of a receiver.
///
/// NONE for every frame that is not a known report. A frame is a report only when its layout matches a row of the
/// report table in decode_1w_frame()'s implementation exactly; a frame that is merely similar stays NONE, so
/// anything the hub does not know is treated as the press it might be.
enum class OneWayReport : uint8_t {
  NONE,         ///< Not a known report.
  TEMPERATURE,  ///< A room-temperature report (layout at ONEWAY_TEMPERATURE_REPORT_FIXED in proto_constants.h).
};

/// @brief One functional parameter of a 1W EXECUTE, as the frame carries it.
struct OneWayFunctionalParameter {
  uint8_t number{0};  ///< Functional parameter number, 1-8 (FPI1 bit 7 = FP1 ... bit 0 = FP8).
  uint16_t value{0};  ///< The 16-bit value, most significant byte first on the wire.
};

/// @brief Decoded representation of a 1W remote frame.
///
/// Captures all fields extractable from a 1W broadcast frame in a structured form
/// that can be used for logging, events, or future sensor exposure.
struct OneWayFrameInfo {
  uint8_t src[NODE_ID_SIZE]{};                                  ///< Remote source node ID (3 bytes).
  AddressClass address_class{AddressClass::UNKNOWN_BROADCAST};  ///< Classification of the broadcast address.
  DeviceType target_type{DeviceType::UNKNOWN};                  ///< Target device class from broadcast address.
  uint8_t cmd{0};                                               ///< Command ID (e.g., CMD_EXECUTE, CMD_ACTIVATE_MODE).
  bool has_intent{false};           ///< True if a command intent was decoded (intent, main0, main1).
  bool has_originator_acei{false};  ///< True if the frame carried originator and ACEI.
  uint8_t originator{0};            ///< Originator byte (has_originator_acei only), e.g. ORIGINATOR_USER_REMOTE.
  uint8_t acei_level{0};            ///< ACEI priority level 0–7 (has_originator_acei only).
  char intent[ONEWAY_INTENT_BUFFER_SIZE]{};  ///< Human-readable command intent (e.g., "CLOSE").
  /// First main byte (has_intent only); feeds oneway_frame_target(). A frame without main bytes gets those of the
  /// EXECUTE with the same intent.
  uint8_t main0{0};
  uint8_t main1{0};  ///< Second main byte, likewise (has_intent only).
  /// True when the sender is known to mean a numeric position by its main bytes. decode_1w_frame() never sets it: a
  /// heard frame cannot say whether `0x64` is 50 % or a remote's force-open button (POS_FORCE_OPEN). The hub sets it
  /// on the report of a position frame it built itself, so its own 50 % is followed as a position
  /// (oneway_frame_target()).
  bool main_is_position{false};
  uint8_t data_len{0};       ///< Raw data length (for commands without decoded intent).
  bool has_sequence{false};  ///< True if the rolling sequence was read (see decode_1w_frame()).
  uint16_t sequence{0};      ///< The sender's rolling sequence; every copy of one press carries the same value.
  OneWayModeSwitch mode_switch{OneWayModeSwitch::NONE};  ///< An A/M switch's reported state, NONE otherwise.
  uint8_t mode_switch_raw{0};                            ///< The raw state byte when mode_switch is not NONE.
  OneWayReport report{OneWayReport::NONE};               ///< A known report that moves nothing, NONE otherwise.
  /// The functional parameters of an EXECUTE (see decode_1w_execute_fps() in the implementation), lowest number first.
  OneWayFunctionalParameter functional_parameters[ONEWAY_EXECUTE_FP_MAX]{};
  uint8_t functional_parameter_count{0};  ///< Entries of `functional_parameters` in use.

  /// @brief The value of one functional parameter.
  /// @param number Functional parameter number, 1-8.
  /// @return Its value, or empty when the frame carries none by that number.
  [[nodiscard]] std::optional<uint16_t> functional_parameter(uint8_t number) const {
    for (uint8_t i = 0; i < functional_parameter_count; i++) {
      if (functional_parameters[i].number == number)
        return functional_parameters[i].value;
    }
    return std::nullopt;
  }
};

/// @brief The position a decoded one-way frame asks for, on the wire scale, or nothing.
///
/// The one reading of a frame's main bytes as a position, for everything that follows a frame (a cover, a driven
/// or linked device). A heard frame is read by oneway_intent_to_target(), which takes `0x64` as the force-open
/// alias and resolves no position. A frame whose sender is known to mean a position (`main_is_position`, the hub's
/// own position frames) is read as its number, 50 % included.
/// @param info The frame, from decode_1w_frame() or the hub's own report.
/// @return 0-100 on the wire scale (0 = open for a kind that is not inverted), or empty when the frame names no
///         position.
[[nodiscard]] std::optional<float> oneway_frame_target(const OneWayFrameInfo &info);

/// @brief Decode a parsed 1W frame into a structured OneWayFrameInfo.
///
/// Extracts target device type from the broadcast address. For execute/activate-mode
/// commands, also decodes originator, ACEI priority, and position/command intent. An execute frame
/// also yields its rolling sequence, read from the two bytes in front of the 6-byte MAC at the end of
/// the payload (a remote's frame carries 6 or 8 parameter bytes, so the end, not a fixed offset, locates it).
/// One write-private frame is read too: the UP press of a VELUX remote (ONEWAY_VELUX_PRIVATE_OPEN_PARAMS) is an
/// OPEN with a rolling sequence, without originator and ACEI. A Situo Variation wheel step (an ACTIVATE_MODE of
/// the ONEWAY_DIM_STEP_PARAM_LEN layout) keeps its originator and ACEI, names its direction and its detents in
/// `intent` ("DIM UP 1"), carries the main bytes of a keep-position EXECUTE (POS_UNKNOWN) and yields its rolling
/// sequence. An EXECUTE whose parameter block is complete also yields its functional parameters by number (FP1 of a
/// light's frames, FP3 of a blind's), and a wheel step's or an absolute tilt's FP3 changes the intent text
/// (format_1w_tilt_intent()). A frame whose command, length and fixed bytes match a known report layout (OneWayReport)
/// is marked in `report`; it never carries a decoded command.
/// @param frame Parsed IoFrame with CTRL0_PROTOCOL_1W set.
/// @return Populated OneWayFrameInfo.
OneWayFrameInfo decode_1w_frame(const IoFrame &frame);

// ============================================================================
// Packed Device Metadata
// ============================================================================

/// Packed device metadata uses two bytes where the high 8 bits carry the upper type bits and the
/// low byte carries both the remaining type bits and the 6-bit manufacturer subtype.
static constexpr uint8_t DEVICE_METADATA_SIZE = 2;
static constexpr uint8_t DEVICE_TYPE_LOW_BITS_SHIFT = 2;
static constexpr uint8_t DEVICE_TYPE_HIGH_BITS_SHIFT = 6;
static constexpr uint16_t DEVICE_TYPE_WIRE_MASK = 0x3FF;  ///< The node-type wire field is ten bits wide.
static constexpr uint8_t DEVICE_SUBTYPE_MASK = 0x3F;

/// @brief Decode the 10-bit node type from two packed metadata bytes.
/// @param type_msb First metadata byte.
/// @param type_subtype Second metadata byte containing the remaining type bits and subtype.
/// @return Decoded node type; a value the enum has no enumerator for is returned as is.
DeviceType decode_packed_device_type(uint8_t type_msb, uint8_t type_subtype);

/// @brief Decode a protocol-packed device subtype from the second metadata byte.
/// @param type_subtype Second metadata byte containing subtype in bits [5:0].
/// @return Manufacturer-specific subtype.
uint8_t decode_packed_device_subtype(uint8_t type_subtype);

/// @brief Encode a DeviceType/subtype pair into the two-byte packed metadata format used by
/// discovery responses — the inverse of decode_packed_device_type()/decode_packed_device_subtype().
/// @param type Device type to encode.
/// @param subtype Manufacturer-specific subtype; only bits [5:0] are used.
/// @param type_msb Output: first metadata byte. Only the low ten bits of `type` fit the wire field;
///        higher bits are dropped.
/// @param type_subtype Output: second metadata byte (top 2 type bits + 6-bit subtype).
void encode_packed_device_type(DeviceType type, uint8_t subtype, uint8_t &type_msb, uint8_t &type_subtype);

// ============================================================================
// 1W Add-Controller Key Adoption (CMD 0x30)
// ============================================================================

/// @brief Outcome of checking the out-of-length MAC trailer (`IoFrame::has_mac`) on a decoded
/// CMD_ONEWAY_ADD_CONTROLLER frame.
///
/// Kept distinct from a bare bool because a caller-facing report needs to tell these three
/// situations apart: no MAC was ever present to check (real remotes send the 29-byte form without a
/// trailer, so this is a normal, non-error outcome — not every 0x30 on the wire carries one), a MAC was present and
/// matched, or a MAC was present and did not match (evidence the decrypted key is wrong, or the frame was
/// corrupted/forged).
enum class OneWayMacStatus : uint8_t {
  NOT_PRESENT = 0,  ///< `frame.has_mac` was false; nothing to verify.
  VERIFIED = 1,     ///< `frame.has_mac` was true and the MAC verified under the recovered key.
  FAILED = 2,       ///< `frame.has_mac` was true and the MAC did NOT verify under the recovered key.
};

/// @brief Recovered controller identity from a decoded CMD_ONEWAY_ADD_CONTROLLER (0x30) frame.
///
/// Fixed-size, no heap, no `std::string`, no vectors. Deliberately carries no logging or
/// `to_string()` helper: `system_key` is a real 1W installation's system key, and the surest
/// way to leak a key is to make it convenient to print. Route `system_key` through the single
/// intentional user-facing "adopted key" emission (a later step) and nowhere else — see
/// `crypto::crypt_1w_key()`'s `@warning` in proto_crypto.h.
/// @warning Carries real key material (`system_key`). Never log, print, or otherwise let this
///          struct's contents reach any path other than the one intentional emission.
struct OneWayAdoptedKey {
  uint8_t system_key[AES_KEY_SIZE]{};   ///< Recovered network system key (crypto::crypt_1w_key() output).
  uint8_t manufacturer{0};              ///< Manufacturer ID byte from the payload (`man_id`).
  uint8_t sender_node[NODE_ID_SIZE]{};  ///< Sender's node address (`frame.src`) — the new identity's node.
  uint16_t sequence{0};                 ///< 2-byte rolling sequence from the payload (big-endian on wire).
  OneWayMacStatus mac_status{OneWayMacStatus::NOT_PRESENT};  ///< MAC-verification outcome; see OneWayMacStatus.
};

/// @brief Decoding outcome for decode_1w_add_controller().
enum class OneWayAddControllerDecodeError : uint8_t {
  NONE = 0,               ///< Decode succeeded; `out` is populated.
  NOT_ONEWAY = 1,         ///< `CTRL0_PROTOCOL_1W` is not set — not a 1W frame at all.
  WRONG_COMMAND = 2,      ///< `frame.cmd` is not CMD_ONEWAY_ADD_CONTROLLER.
  BAD_LENGTH = 3,         ///< Declared payload is not exactly the expected 20 bytes.
  KEY_UNWRAP_FAILED = 4,  ///< crypto::crypt_1w_key() itself reported failure.
};

/// @brief Decode a CMD_ONEWAY_ADD_CONTROLLER (0x30) frame into a recovered controller identity.
///
/// A 1W device broadcasts this frame while its key-copy gesture is active, handing its network's
/// wrapped system key to whichever controller is listening (see CMD_ONEWAY_ADD_CONTROLLER's
/// Doxygen in proto_constants.h). Three facts a future reader cannot re-derive from the code
/// alone:
///   - The AES key that wraps the payload is the public TRANSFER_KEY (proto_constants.h), not
///     the recovered system key — the system key is the *output* of unwrapping, not an input.
///   - The unwrap IV is derived only from the sender's own node address (`frame.src`), which is
///     plaintext in the frame header — no secret or challenge is needed to begin unwrapping.
///   - The wrap is self-inverse (crypto::crypt_1w_key()'s XOR-with-AES-keystream construction),
///     so the same call that would encrypt a plaintext key for transmission also decrypts an
///     overheard ciphertext; there is no direction flag to get wrong.
///
/// Validates before decrypting rather than decrypting garbage: the 1W protocol bit must be set,
/// the command must be CMD_ONEWAY_ADD_CONTROLLER, and the declared payload must be exactly the
/// expected 20 bytes (`enc_key[16] + man_id[1] + data[1] + sequence[2]`) — any mismatch is
/// rejected before `crypto::crypt_1w_key()` is ever called.
///
/// When `frame.has_mac` is true (the out-of-length MAC trailer modeled by `IoFrame::mac`, see
/// proto_frame.h), the MAC is verified under the *recovered* key with span `cmd + enc_key` (17
/// bytes) — the only span CMD_ONEWAY_ADD_CONTROLLER authenticates (see
/// `crypto::create_1w_hmac()`'s `@warning`). A verifying MAC is strong evidence the decryption
/// recovered the correct key: it is the decisive self-check available at adoption time, before
/// any device is ever commanded. A frame with no MAC is not an error — real remotes send the
/// 29-byte form without one — so decoding still
/// succeeds and `out.mac_status` simply reports `NOT_PRESENT`.
///
/// Pure function of the frame: no logging, no timers, no I/O (ADR 0005). Never transmits.
/// @param frame Parsed IoFrame, expected to be a CMD_ONEWAY_ADD_CONTROLLER 1W frame.
/// @param out Output: recovered controller identity. Only meaningfully populated when the return
///            value is NONE; left default-constructed (zeroed) otherwise.
/// @return NONE on success; otherwise the specific validation/decode failure.
/// @warning `out` carries real key material once populated. See OneWayAdoptedKey's warning.
OneWayAddControllerDecodeError decode_1w_add_controller(const IoFrame &frame, OneWayAdoptedKey &out);

// ============================================================================
// Last-command record (CMD_PRIVATE_RESP / CMD_STATUS_UPDATE)
// ============================================================================

/// @brief Offset of the last-command record within each status-bearing payload.
///
/// Both status-bearing frame types carry the same 4-byte record — three bytes of node ID for the
/// controller that last commanded the device, then that command's Command Originator byte — and
/// 0x71's whole payload is shifted +3 relative to 0x04's, exactly as its target/current position
/// fields are. Confirmed on one device in one session across both frame types:
/// tests/corpus/captures/statuspoll/somfy_rs100_statuspoll_kig300_sx1276.yaml, device E461E9,
/// which names controller BE FE DB at 0x04 data[8..10] and 0x71 data[11..13] in the same capture —
/// including in a 0x71 addressed to a *different* controller, which is what rules out "this is
/// just the destination echoed back".
inline constexpr uint8_t PRIVATE_RESPONSE_LAST_COMMAND_OFFSET = 8;
inline constexpr uint8_t STATUS_UPDATE_LAST_COMMAND_OFFSET = 11;

/// @brief Offset of the Command Originator byte in a CMD_STATUS_UPDATE (0x71) payload.
///
/// Deliberately not offset 1: `data[1]` on a 0x71 is the status byte (0x60/0x61, bit 0 = current
/// position unknown), which matches no ORIGINATOR_* value, so reading it as an originator rendered
/// "unknown" on every frame this project has ever captured. Every captured 0x71 carries 0x01
/// (ORIGINATOR_USER_REMOTE) here.
inline constexpr uint8_t STATUS_UPDATE_ORIGINATOR_OFFSET = 14;
static_assert(STATUS_UPDATE_LAST_COMMAND_OFFSET + NODE_ID_SIZE == STATUS_UPDATE_ORIGINATOR_OFFSET,
              "the Command Originator byte is the fourth byte of the last-command record; if one "
              "offset moves the other must move with it");

/// @brief One decoded last-command record.
struct LastCommandRecord {
  uint8_t commander[NODE_ID_SIZE]{};  ///< Controller that last commanded the device.
  uint8_t originator{0};              ///< That command's Command Originator (ORIGINATOR_*).
  bool valid{false};                  ///< False when the payload was too short, or the record was unpopulated.
};

/// @brief Decode the last-command record at `base` from a status-bearing payload.
///
/// Pure, so it is testable against corpus bytes directly. An all-zero commander is reported as invalid: 00 00 00 is not
/// a node ID any observed controller uses, so a device that pads this field rather than implementing it publishes
/// nothing instead of a fabricated address.
/// @param frame A CMD_PRIVATE_RESP or CMD_STATUS_UPDATE frame.
/// @param base PRIVATE_RESPONSE_LAST_COMMAND_OFFSET or STATUS_UPDATE_LAST_COMMAND_OFFSET.
/// @return The decoded record, or `valid == false`.
LastCommandRecord decode_last_command_record(const IoFrame &frame, uint8_t base);

// ============================================================================
// Status-update event header (CMD_STATUS_UPDATE)
// ============================================================================

/// @name CMD_STATUS_UPDATE (0x71) payload header
/// A 0x71 payload is `<flags> <status> <event hi> <event lo> <length> <event data...>`. Every captured
/// position update carries EVENT_STATUS_CHANGE with 11 data bytes (the target/current/record offsets
/// above sit inside them), and the one other report captured carries EVENT_LOCAL_SENSOR with 5
/// (tests/corpus/captures/probe/somfy_rs100_probe_subscribe_event_sx1262.yaml). The length byte
/// matches the frame exactly in all of them.
/// @{
inline constexpr uint8_t STATUS_UPDATE_EVENT_ID_OFFSET = 2;      ///< Event id, big-endian, 2 bytes.
inline constexpr uint8_t STATUS_UPDATE_EVENT_LENGTH_OFFSET = 4;  ///< Number of event-data bytes that follow.
inline constexpr uint8_t STATUS_UPDATE_EVENT_DATA_OFFSET = 5;    ///< First event-data byte.
/// @}

/// @brief The event header of a well-formed CMD_STATUS_UPDATE payload.
struct StatusUpdateEvent {
  uint16_t event_id{0};    ///< EVENT_STATUS_CHANGE for a position update, any other id for a device event report.
  uint8_t data_offset{0};  ///< Payload offset of the first event-data byte (STATUS_UPDATE_EVENT_DATA_OFFSET).
  uint8_t data_len{0};     ///< Number of event-data bytes; equals the payload length minus the header.
};

/// @brief Decode the event header of a CMD_STATUS_UPDATE.
///
/// Well formed means: long enough for the header, and its length byte names exactly the bytes that
/// follow. A payload that is not well formed is left to the caller's older fixed-offset handling, so
/// a 0x71 of a shape never captured is not reinterpreted.
/// @param frame A parsed frame.
/// @param out Receives the header on success.
/// @return false unless `frame` is a well-formed CMD_STATUS_UPDATE.
bool decode_status_update_event(const IoFrame &frame, StatusUpdateEvent &out);

// ============================================================================
// Data transport read (0x46 / 0x47 / 0x4A / 0x4B)
// ============================================================================

/// @brief One decoded CMD_TRANSFER_OPEN_RESP payload.
struct TransferOpenReply {
  uint8_t handle{0};   ///< data[0]; the first byte of every CMD_UNKNOWN4A_REQ that follows.
  uint8_t status{0};   ///< data[1]; TRANSFER_STATUS_ACCEPTED / _ADAPTED, anything else is an error.
  uint16_t length{0};  ///< data[2..3] big-endian: bytes available to read; 0 means nothing to read.
  [[nodiscard]] bool ok() const { return status == TRANSFER_STATUS_ACCEPTED || status == TRANSFER_STATUS_ADAPTED; }
};

/// @brief Decode a transfer-open reply (layout verified against a VELUX KLR 200 copy session).
/// @return false unless `f` is a CMD_TRANSFER_OPEN_RESP of exactly TRANSFER_OPEN_RESP_DATA_SIZE bytes.
bool decode_transfer_open_reply(const IoFrame &f, TransferOpenReply &out);

/// @brief Decode the answer to a write open (CMD_TRANSFER_WRITE_OPEN_RESP): the same `<handle> <status> <length>`
/// layout as the answer to a read open (issue #281). Status 0 accepts the open and the length is the bytes the device
/// takes; a device refuses an entry it computes itself with status 4.
/// @return false unless `f` is a CMD_TRANSFER_WRITE_OPEN_RESP of exactly TRANSFER_OPEN_RESP_DATA_SIZE bytes.
bool decode_transfer_write_open_reply(const IoFrame &f, TransferOpenReply &out);

/// @brief Number of CMD_UNKNOWN4A_REQ chunks that cover `length` bytes: ceil(length / TRANSFER_BLOCK_SIZE).
uint16_t transfer_chunk_count(uint16_t length);

/// @brief Decode one CMD_UNKNOWN4A_RESP data block.
///
/// The reply echoes `<handle> <chunk>` and appends up to TRANSFER_BLOCK_SIZE data bytes; it is
/// accepted only when the echo equals what was asked for, so a late reply to an earlier chunk is never
/// taken for the current one.
/// @param f A parsed frame.
/// @param handle Handle the request carried.
/// @param chunk Chunk number the request carried.
/// @param out Receives a pointer into `f.data` (valid while `f` lives); may be empty for the close echo.
/// @param out_len Receives the data byte count.
/// @return false unless `f` is a CMD_UNKNOWN4A_RESP echoing exactly `handle` and `chunk`.
bool decode_transfer_block(const IoFrame &f, uint8_t handle, uint16_t chunk, const uint8_t *&out, uint8_t &out_len);

// ============================================================================
// Limitation read (0x25 / 0x26)
// ============================================================================

/// @brief One decoded CMD_LIMITATION_STATUS_RESP payload.
///
/// The value layout is confirmed: it fits the replies of a VELUX window dry (0 % minimum, 100 %
/// maximum) and under rain (93 % minimum), and the limitation status of the KLF 200 API
/// specification v3.18, section 10.5.4 (issue #98). The originator and remaining-time bytes read
/// 00 in every reply captured so far, rain included, so their meaning is still an assumption.
///
/// Byte 0 is a status byte, not a parameter id (ADR 0125): the request already names the
/// parameter. It is split like the first byte of an EXECUTE answer (result_code_of(),
/// execution_state_of()). A VELUX window answers 00 and a Somfy awning 05 (code 0, state 5, the
/// byte it also sends in its status answers at rest); the result code is 0 in every captured
/// reply. A non-zero code means the device gave no value.
struct LimitationStatus {
  uint8_t status_byte{0};  ///< data[0], raw; split with result_code_of() and execution_state_of().
  uint16_t value_raw{0};   ///< data[1..2], big-endian, position coding (STATUS_POS_MAX = 100 %).
  uint8_t originator{0};   ///< data[3], Command Originator that imposed the limit (ORIGINATOR_*).
  uint8_t time_raw{0};     ///< data[4], remaining-time code; see limitation_time_seconds().
};

/// @brief Decode a limitation reply (assumed layout, see LimitationStatus).
/// @param f A parsed frame.
/// @param out Receives the decoded fields on success.
/// @return false unless `f` is a CMD_LIMITATION_STATUS_RESP carrying exactly LIMITATION_RESP_DATA_SIZE bytes.
bool decode_limitation_status(const IoFrame &f, LimitationStatus &out);

/// @brief One decoded 7-byte CMD_LIMITATION_STATUS_RESP, the answer to the remote's longer limitation read.
///
/// Heard from a VELUX CVP 060090 window answering its KLR 200 remote (issue #272): `00 C8 00 00 00 02 00` in a rain
/// lock, `00 C8 00 00 00 01 1B` and `00 64 00 00 00 01 12` during the remote's rain override. The last two bytes read
/// as the originator and the remaining time of the public KLF 200 API (specification v3.18, section 10.5.4 and table
/// 200: originator 1 = user, 2 = rain; time `(n + 1) * 30` s), as in LimitationStatus. The first three bytes follow
/// LimitationStatus. The two bytes between value and originator read 00 in every sample, so their meaning is open.
/// The layout rests on a handful of samples of one window and is an assumption.
struct LimitationEntry {
  uint8_t status_byte{0};   ///< data[0], raw; split like LimitationStatus::status_byte.
  uint16_t value_raw{0};    ///< data[1..2], big-endian, position coding; the override's 50 % reads `64 00`.
  uint16_t unknown_raw{0};  ///< data[3..4], big-endian; `00 00` in every sample, meaning unknown.
  uint8_t originator{0};    ///< data[5], Command Originator that imposed the limit (ORIGINATOR_*).
  uint8_t time_raw{0};      ///< data[6], remaining-time code; see limitation_time_seconds().
};

/// @brief Decode the longer limitation answer (assumed layout, see LimitationEntry).
/// @param f A parsed frame.
/// @param out Receives the decoded fields on success.
/// @return false unless `f` is a CMD_LIMITATION_STATUS_RESP carrying exactly LIMITATION_ENTRY_RESP_DATA_SIZE bytes.
bool decode_limitation_entry(const IoFrame &f, LimitationEntry &out);

/// @brief Decode a request of the longer limitation read: `[selector] [parameter id] [00]` with a selector for which
/// is_limitation_entry_selector() holds.
/// @param f A parsed frame.
/// @param selector Receives the selector byte (data[0]).
/// @param parameter_id Receives the parameter id (data[1]).
/// @return false unless `f` is a CMD_LIMITATION_STATUS_REQ of LIMITATION_REQ_DATA_SIZE bytes with such a selector.
bool decode_limitation_entry_request(const IoFrame &f, uint8_t &selector, uint8_t &parameter_id);

/// @brief Decode a limitation request (assumed layout `[selector] [parameter id] [00]`).
/// @param f A parsed frame.
/// @param type Receives the limit the request asks for.
/// @param parameter_id Receives the parameter id (data[1]).
/// @return false unless `f` is a CMD_LIMITATION_STATUS_REQ carrying exactly LIMITATION_REQ_DATA_SIZE
///         bytes with one of the two known selectors.
bool decode_limitation_request(const IoFrame &f, LimitationType &type, uint8_t &parameter_id);

/// @brief Remaining time of a limitation in seconds.
/// @param time_raw Time code (LimitationStatus::time_raw).
/// @return `(n + 1) * 30` for codes 0..252, UINT32_MAX for LIMITATION_TIME_UNLIMITED, and 0 for the
///         timer-delete codes 254/255, which are not durations.
uint32_t limitation_time_seconds(uint8_t time_raw);

// ============================================================================
// Stored-position answer (0x0D)
// ============================================================================

/// @brief One decoded CMD_PRIVATE2_RESP: the answer to a stored-position read (CMD_PRIVATE2) or write
/// (CMD_SET_STORED_POSITION).
///
/// Layout of the data: `[status][MP hi][MP lo][FPI1][one 2-byte value per FPI1 bit, FP1 first][FPI2]`. Byte 0 is
/// split like the first byte of an error answer (result_code_of(), execution_state_of()). A value whose high byte is
/// POS_UNKNOWN reads as "none stored". Captured: the short read's `05 <position> 00 00`
/// (`somfy_awning_probe_private2_short_favorite_sx1262`), its `6D D4 00 00 00` and `05 D4 00 00 00` with no stored
/// value (`somfy_awning_probe_private2_short_index7_sx1262`, `multi_somfy_probe_private2_short_form`), the write's
/// `05 66 00 00 00` (`somfy_rs100_exchange_set_favorite_position_sx1276`) and the long read's
/// `05 D4 00 80 <value> 00` (`multi_somfy_probe_private2_long_form`). A VELUX window answers both forms with byte 0
/// `00` or `68` (`velux_window_probe_metadata_replies`). A Somfy Sunea io awning whose favorite position was cleared
/// answers `05 D1 00 00 00` (`somfy_awning_probe_private2_short_favorite_after_clear_sx1262`), the value of
/// STORED_POSITION_CLEARED, which favorite_cleared() names.
/// \todo Experimental: no capture has a bit set in FPI2 or a functional parameter other than FP1; those parts of
/// the layout are unconfirmed, and an answer with bytes after FPI2 is refused.
struct StoredPositionReply {
  uint8_t result_code{0};  ///< Bits 7 to 3 of data[0], see result_code_of(); 0 for no complaint.
  ExecutionState state{ExecutionState::UNDEFINED};  ///< Bits 2 to 0 of data[0], see execution_state_of().
  std::optional<uint16_t> main_parameter;  ///< The stored position, main-parameter scale; empty for none stored.
  std::array<std::optional<uint16_t>, STORED_POSITION_REPLY_FP_COUNT>
      functional_parameters{};  ///< FP1-FP8, by number - 1.
  uint8_t fpi2{0};              ///< The second bitmap, raw (no value follows it in any capture).

  /// @return True when the stored position is STORED_POSITION_CLEARED, the value that clears the favorite position:
  ///         the answer to the clearing write and to a read after it.
  [[nodiscard]] bool favorite_cleared() const { return main_parameter == STORED_POSITION_CLEARED; }

  /// @param fp Functional parameter number, 1-8.
  /// @return Its value, or nothing when the answer has none (also for a number outside 1-8).
  [[nodiscard]] std::optional<uint16_t> functional_parameter(uint8_t fp) const {
    return fp >= 1 && fp <= functional_parameters.size() ? functional_parameters[fp - 1] : std::nullopt;
  }
};

/// @brief Decode a CMD_PRIVATE2_RESP (see StoredPositionReply).
/// @param f A parsed frame.
/// @param out Receives the decoded fields on success; untouched on failure.
/// @return false for another command, an answer shorter than the layout's minimum or than its FPI1 announces, or one
///         with bytes left over after FPI2.
bool decode_stored_position_reply(const IoFrame &f, StoredPositionReply &out);

// ============================================================================
// Temperature main parameter
// ============================================================================

/// @brief Number of main-parameter steps across the encoding range (the full position scale, 0xC800).
static constexpr uint16_t TEMPERATURE_MP_SPAN = 51200;

/// @brief Encode a temperature as a main parameter over an encoding range.
/// @details `round((celsius - min) / (max - min) * TEMPERATURE_MP_SPAN)`. A temperature outside the range is
///          refused, never clamped to its end: the device would heat to a temperature nobody asked for.
/// @param celsius Temperature in degrees Celsius; must be finite and inside [min_c, max_c].
/// @param min_c Lower end of the device's encoding range.
/// @param max_c Upper end of the device's encoding range; must exceed `min_c`.
/// @param[out] main_parameter The encoded value.
/// @return false for a non-finite temperature, a temperature outside the range or an empty range;
///         `main_parameter` is then untouched.
bool encode_temperature_main_parameter(float celsius, float min_c, float max_c, uint16_t &main_parameter);

/// @brief Decode a main parameter as a temperature over an encoding range (the inverse of
/// encode_temperature_main_parameter()).
/// @param main_parameter The 16-bit value from a status reply.
/// @param min_c Lower end of the device's encoding range.
/// @param max_c Upper end of the device's encoding range; must exceed `min_c`.
/// @param[out] celsius The temperature.
/// @return false when the value is above the span (an alias or a marker, not a temperature) or the
///         range is empty.
bool decode_temperature_main_parameter(uint16_t main_parameter, float min_c, float max_c, float &celsius);

/// @brief The value of one of FP9-FP16 in the reply to a status read that asked for it.
/// @details Layout of the data: `[status][b1][MP 2][FPI1][FPI2][one 2-byte value per FPI2 bit, bit 7 first]`. The FPI1
///          echo must be `00` (no FP1-FP8 values come first) and the FPI2 echo must hold the bit of `fp`; the other
///          bits are skipped. The main parameter is left to the caller.
/// @param reply The device's reply to the status read.
/// @param fp Functional parameter, 9-16.
/// @param[out] word The parameter's value, most significant byte first; untouched when false is returned.
/// @return false for another command, a reply too short for the values its echo announces, an FPI1 echo other than
///         `00`, an FPI2 echo without the parameter or a parameter outside 9-16.
bool decode_status_functional_parameter(const IoFrame &reply, uint8_t fp, uint16_t &word);

}  // namespace home_io_control
}  // namespace esphome
