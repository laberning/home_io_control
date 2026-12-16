/// @file proto_codecs.cpp
/// @brief Device-name, address-classification and 1W-frame codec implementations.
/// @ingroup hioc_protocol

#include "proto_codecs.h"
#include "proto_constants.h"
#include "proto_crypto.h"
#include "proto_device_kinds.h"
#include "proto_frame.h"
#include "proto_main_parameters.h"
#include "proto_sizes.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <optional>
#include <span>
#include <string>

namespace esphome {
namespace home_io_control {

namespace {

constexpr uint8_t UTF8_SINGLE_BYTE_MAX = 0x80;
constexpr uint8_t UTF8_TWO_BYTE_LEAD_BASE = 0xC0;
constexpr uint8_t UTF8_CONTINUATION_BASE = 0x80;
constexpr uint8_t UTF8_CONTINUATION_MASK = 0x3F;
constexpr uint8_t UTF8_TWO_BYTE_SHIFT = 6;
constexpr uint8_t NAME_PADDING_NUL = 0x00;
constexpr uint8_t NAME_PADDING_SPACE = 0x20;
constexpr uint8_t ASCII_NUL = 0x00;
constexpr uint8_t ASCII_PRINTABLE_FIRST = 0x20;  ///< Space.
constexpr uint8_t ASCII_PRINTABLE_LAST = 0x7E;   ///< Tilde.
constexpr uint8_t UTF8_TWO_BYTE_MASK = 0xE0;
constexpr uint8_t UTF8_TWO_BYTE_PREFIX = 0xC0;
constexpr uint8_t UTF8_THREE_BYTE_MASK = 0xF0;
constexpr uint8_t UTF8_THREE_BYTE_PREFIX = 0xE0;
constexpr uint8_t UTF8_FOUR_BYTE_MASK = 0xF8;
constexpr uint8_t UTF8_FOUR_BYTE_PREFIX = 0xF0;
constexpr uint8_t UTF8_CONTINUATION_PREFIX_MASK = 0xC0;
constexpr uint8_t UTF8_CONTINUATION_PREFIX = 0x80;
constexpr uint8_t UTF8_TWO_BYTE_VALUE_MASK = 0x1F;
constexpr uint8_t ASCII_MAX = 0x7F;

// CMD_ONEWAY_ADD_CONTROLLER (0x30) declared-payload layout: enc_key[16] + man_id[1] + data[1] +
// sequence[2] = 20 bytes. Offsets are into `frame.data`, never into the out-of-length MAC trailer
// (`frame.mac`, see IoFrame::has_mac) which decode_1w_add_controller() reads separately.
constexpr uint8_t ONEWAY_ADD_CONTROLLER_ENC_KEY_OFFSET = 0;
constexpr uint8_t ONEWAY_ADD_CONTROLLER_MANUFACTURER_OFFSET = AES_KEY_SIZE;  // 16
constexpr uint8_t ONEWAY_ADD_CONTROLLER_SEQUENCE_OFFSET = AES_KEY_SIZE + 2;  // 18: man_id(1) + data(1) skipped
constexpr uint8_t ONEWAY_ADD_CONTROLLER_PAYLOAD_SIZE = AES_KEY_SIZE + 4;     // 20: enc_key+man_id+data+sequence
constexpr uint8_t ONEWAY_ADD_CONTROLLER_SEQUENCE_MSB_SHIFT = 8;  ///< Shift for the sequence field's big-endian MSB.
// The only span CMD_ONEWAY_ADD_CONTROLLER authenticates (create_1w_hmac()'s @warning): cmd byte
// followed by the 16 encrypted-key bytes, NOT the whole declared payload.
constexpr uint8_t ONEWAY_ADD_CONTROLLER_MAC_SPAN_SIZE = 1 + AES_KEY_SIZE;  // 17

std::string latin1_to_utf8(const uint8_t *data, size_t len) {
  std::string result;
  result.reserve(len * 2);

  for (size_t index = 0; index < len; index++) {
    uint8_t const byte = data[index];
    if (byte < UTF8_SINGLE_BYTE_MAX) {
      if (result.length() + 1 >= DEVICE_NAME_BUFFER_SIZE)
        break;
      result.push_back(static_cast<char>(byte));
      continue;
    }

    if (result.length() + 2 >= DEVICE_NAME_BUFFER_SIZE)
      break;

    result.push_back(static_cast<char>(UTF8_TWO_BYTE_LEAD_BASE | (byte >> UTF8_TWO_BYTE_SHIFT)));
    result.push_back(static_cast<char>(UTF8_CONTINUATION_BASE | (byte & UTF8_CONTINUATION_MASK)));
  }

  return result;
}

}  // namespace

std::string trim_ascii_whitespace(const std::string &value) {
  size_t begin = 0;
  while (begin < value.length() && std::isspace(static_cast<unsigned char>(value[begin])) != 0)
    begin++;

  size_t end = value.length();
  while (end > begin && std::isspace(static_cast<unsigned char>(value[end - 1])) != 0)
    end--;

  return value.substr(begin, end - begin);
}

std::string decode_device_name_payload(const uint8_t *data, uint8_t len) {
  if (data == nullptr || len == 0)
    return {};

  const uint8_t begin = data[0] > NAME_PADDING_SPACE ? 0 : 1;
  if (begin >= len)
    return {};

  size_t raw_len = len - begin;
  while (raw_len > 0 &&
         (data[begin + raw_len - 1] == NAME_PADDING_NUL || data[begin + raw_len - 1] == NAME_PADDING_SPACE))
    raw_len--;

  if (raw_len == 0)
    return {};

  return latin1_to_utf8(data + begin, raw_len);
}

bool decode_get_info1_product_number(const IoFrame &frame, std::string &number) {
  number.clear();
  if (frame.cmd != CMD_GET_INFO1_RESP)
    return false;
  const size_t field = std::min<size_t>(frame.data_len, GET_INFO1_PRODUCT_NUMBER_SIZE);
  size_t length = 0;
  while (length < field && frame.data[length] != ASCII_NUL)
    length++;
  for (size_t i = 0; i < length; i++) {
    if (frame.data[i] < ASCII_PRINTABLE_FIRST || frame.data[i] > ASCII_PRINTABLE_LAST)
      return true;  // not text: no number
  }
  for (size_t i = 0; i < length; i++)
    number += static_cast<char>(frame.data[i]);
  const size_t end = number.find_last_not_of(' ');
  number.resize(end == std::string::npos ? 0 : end + 1);
  return true;
}

DeviceNameValidationError encode_device_name_payload(const std::string &name,
                                                     uint8_t payload[DEVICE_NAME_WRITE_PAYLOAD_SIZE],
                                                     std::string &normalized_name) {
  if (payload == nullptr)
    return DeviceNameValidationError::INVALID_UTF8;

  std::memset(payload, 0, DEVICE_NAME_WRITE_PAYLOAD_SIZE);
  normalized_name.clear();

  const std::string trimmed_name = trim_ascii_whitespace(name);
  if (trimmed_name.empty())
    return DeviceNameValidationError::EMPTY;

  uint8_t latin1_len = 0;
  for (size_t index = 0; index < trimmed_name.length();) {
    const auto byte = static_cast<uint8_t>(trimmed_name[index]);
    uint16_t codepoint = 0;
    size_t advance = 1;

    if (byte <= ASCII_MAX) {
      codepoint = byte;
    } else if ((byte & UTF8_TWO_BYTE_MASK) == UTF8_TWO_BYTE_PREFIX) {
      if (index + 1 >= trimmed_name.length())
        return DeviceNameValidationError::INVALID_UTF8;

      const auto continuation = static_cast<uint8_t>(trimmed_name[index + 1]);
      if ((continuation & UTF8_CONTINUATION_PREFIX_MASK) != UTF8_CONTINUATION_PREFIX)
        return DeviceNameValidationError::INVALID_UTF8;

      codepoint = static_cast<uint16_t>(((byte & UTF8_TWO_BYTE_VALUE_MASK) << UTF8_TWO_BYTE_SHIFT) |
                                        (continuation & UTF8_CONTINUATION_MASK));
      if (codepoint < UTF8_SINGLE_BYTE_MAX)
        return DeviceNameValidationError::INVALID_UTF8;
      advance = 2;
    } else if ((byte & UTF8_THREE_BYTE_MASK) == UTF8_THREE_BYTE_PREFIX ||
               (byte & UTF8_FOUR_BYTE_MASK) == UTF8_FOUR_BYTE_PREFIX) {
      return DeviceNameValidationError::UNSUPPORTED_CHAR;
    } else {
      return DeviceNameValidationError::INVALID_UTF8;
    }

    if (codepoint > LATIN1_CODEPOINT_MAX)
      return DeviceNameValidationError::UNSUPPORTED_CHAR;

    if (latin1_len >= DEVICE_NAME_WRITE_CHAR_LIMIT)
      return DeviceNameValidationError::TOO_LONG;

    payload[latin1_len++] = static_cast<uint8_t>(codepoint);
    index += advance;
  }

  normalized_name = latin1_to_utf8(payload, latin1_len);
  return DeviceNameValidationError::NONE;
}

const char *device_name_validation_error_name(DeviceNameValidationError error) {
  switch (error) {
    case DeviceNameValidationError::NONE:
      return "NONE";
    case DeviceNameValidationError::EMPTY:
      return "EMPTY";
    case DeviceNameValidationError::TOO_LONG:
      return "TOO_LONG";
    case DeviceNameValidationError::INVALID_UTF8:
      return "INVALID_UTF8";
    case DeviceNameValidationError::UNSUPPORTED_CHAR:
      return "UNSUPPORTED_CHAR";
    default:
      return "UNKNOWN_DEVICE_NAME_VALIDATION_ERROR";
  }
}

const char *device_name_validation_error_description(DeviceNameValidationError error) {
  switch (error) {
    case DeviceNameValidationError::NONE:
      return "name accepted";
    case DeviceNameValidationError::EMPTY:
      return "device name must not be empty";
    case DeviceNameValidationError::TOO_LONG:
      return "device name exceeds the 15-character write limit";
    case DeviceNameValidationError::INVALID_UTF8:
      return "device name must be valid UTF-8";
    case DeviceNameValidationError::UNSUPPORTED_CHAR:
      return "device name contains characters outside Latin-1";
    default:
      return "unknown device-name validation error";
  }
}

AddressClass classify_address(const uint8_t addr[NODE_ID_SIZE]) {
  if (addr[0] != 0x00)
    return AddressClass::UNICAST;

  uint8_t const suffix = addr[2] & ADDRESS_SUFFIX_MASK;
  bool const has_type_bits = (addr[1] != 0) || ((addr[2] & 0xC0) != 0);

  // Discovery suffix (0x3B) takes priority — typed discovery (e.g., 00 01 3B) is still DISCOVERY.
  if (suffix == ADDRESS_SUFFIX_DISCOVERY)
    return AddressClass::DISCOVERY;

  // When type bits are present with broadcast suffix (0x3F), this is a typed broadcast
  // addressing all devices of a specific type (e.g., 00 01 BF = "all light devices").
  // Only 00 00 3F (no type bits) is the true "all device types" broadcast.
  if (has_type_bits)
    return AddressClass::BROADCAST_TYPE;
  if (suffix == ADDRESS_SUFFIX_BROADCAST)
    return AddressClass::BROADCAST_ALL;
  if (addr[1] == 0 && addr[2] == 0)
    return AddressClass::BROADCAST_ALL;

  return AddressClass::UNKNOWN_BROADCAST;
}

const char *address_class_name(AddressClass address_class) {
  switch (address_class) {
    case AddressClass::UNICAST:
      return "unicast";
    case AddressClass::BROADCAST_ALL:
      return "broadcast_all";
    case AddressClass::BROADCAST_TYPE:
      return "broadcast_type";
    case AddressClass::DISCOVERY:
      return "discovery";
    case AddressClass::UNKNOWN_BROADCAST:
    default:
      return "unknown_broadcast";
  }
}

DeviceType broadcast_target_type(const uint8_t addr[NODE_ID_SIZE]) {
  if (addr[0] != 0x00)
    return DeviceType::UNKNOWN;

  // Device type is encoded in bits [9:2] of the combined bytes 1–2:
  // type = (addr[1] << 2) | (addr[2] >> 6)
  uint16_t const type_raw =
      (static_cast<uint16_t>(addr[1]) << DEVICE_TYPE_LOW_BITS_SHIFT) | (addr[2] >> DEVICE_TYPE_HIGH_BITS_SHIFT);

  if (!is_known_device_type(type_raw))
    return DeviceType::UNKNOWN;

  return static_cast<DeviceType>(type_raw);
}

DeviceType discovery_target_type(const uint8_t addr[NODE_ID_SIZE]) {
  if (classify_address(addr) != AddressClass::DISCOVERY)
    return DeviceType::UNKNOWN;
  return broadcast_target_type(addr);
}

uint8_t discovery_slot_count(const uint8_t addr[NODE_ID_SIZE]) {
  switch (addr[2] & ADDRESS_SUFFIX_MASK) {
    case ADDRESS_SUFFIX_DISCOVERY_64:
      return DISCOVERY_SLOTS_64;
    case ADDRESS_SUFFIX_DISCOVERY_128:
      return DISCOVERY_SLOTS_128;
    case ADDRESS_SUFFIX_DISCOVERY_255:
      return DISCOVERY_SLOTS_255;
    default:  // ADDRESS_SUFFIX_DISCOVERY and anything unrecognised: the smallest window
      return DISCOVERY_SLOTS_32;
  }
}

void encode_broadcast_address(DeviceType type, uint8_t out[NODE_ID_SIZE]) {
  // Both bytes together carry the ten type bits, so a 16-bit enumerator is encoded exactly; bits
  // above the wire field are dropped explicitly rather than spilling into out[1].
  const auto type_raw = static_cast<uint16_t>(static_cast<uint16_t>(type) & DEVICE_TYPE_WIRE_MASK);
  out[0] = 0;
  out[1] = static_cast<uint8_t>(type_raw >> DEVICE_TYPE_LOW_BITS_SHIFT);
  out[2] = static_cast<uint8_t>((type_raw << DEVICE_TYPE_HIGH_BITS_SHIFT) | DEVICE_SUBTYPE_MASK);
}

void encode_discovery_address(DeviceType type, uint8_t out[NODE_ID_SIZE]) {
  encode_broadcast_address(type, out);
  // Only the subtype field differs from the broadcast form.
  out[2] = static_cast<uint8_t>((out[2] & ~DEVICE_SUBTYPE_MASK) | ADDRESS_SUFFIX_DISCOVERY);
}

/// @brief The whole percent a position main byte carries (0 = open, 100 = closed on the wire scale).
/// @param main0 A main byte at or below POSITION_WIRE_MAX.
static uint8_t wire_position_percent(uint8_t main0) {
  // The wire doubles the percent (0 = open, 200 = closed); whole percent first, as the intent label shows it.
  return static_cast<uint8_t>(main0 / POSITION_WIRE_SCALE);
}

void decode_1w_main_intent(uint8_t main0, uint8_t main1, char *out, size_t out_size) {
  if (out_size == 0)
    return;
  // Special command codes (same wire values as 2W).
  if (main0 == POS_STOP) {
    snprintf(out, out_size, "STOP");
    return;
  }
  if (main0 == POS_FAVORITE) {
    if (main1 == POS_VENT_MODIFIER) {
      snprintf(out, out_size, "VENT");
    } else {
      snprintf(out, out_size, "FAVORITE");
    }
    return;
  }
  if (main0 == POS_UNKNOWN) {
    snprintf(out, out_size, "UNCHANGED");
    return;
  }
  if (main0 == POS_FORCE_OPEN) {
    // Note: 0x64 (100) is also the wire value for position 50% (50*2=100). The protocol
    // uses the same byte value for both. In practice, physical remotes rarely send numeric
    // 50% positions — they use open/close/stop/favorite. FORCE_OPEN is the more likely
    // interpretation for diagnostic decode of overheard 1W traffic.
    snprintf(out, out_size, "FORCE_OPEN");
    return;
  }
  if (main0 == POS_SECURED_TARGET) {
    snprintf(out, out_size, "SECURED_TARGET");
    return;
  }
  if (main0 == POS_DEFAULT) {
    snprintf(out, out_size, "DEFAULT");
    return;
  }
  // Numeric position: wire value is position_percent * POSITION_WIRE_SCALE (0=open, 200=closed).
  if (main0 <= POSITION_WIRE_MAX) {
    uint8_t const percent = wire_position_percent(main0);
    if (percent == 0) {
      snprintf(out, out_size, "OPEN");
      // NOLINTNEXTLINE(cppcoreguidelines-avoid-magic-numbers,readability-magic-numbers)
    } else if (percent == 100) {
      snprintf(out, out_size, "CLOSE");
    } else {
      snprintf(out, out_size, "position %u%%", percent);
    }
    return;
  }
  // Unknown special code.
  snprintf(out, out_size, "0x%02X", main0);
}

std::optional<float> oneway_intent_to_target(uint8_t main0, uint8_t main1) {
  (void) main1;
  // Special codes with no settled position (or explicitly "stop") never resolve to a target;
  // mirrors decode_1w_main_intent()'s branch order so the two stay in agreement.
  if (main0 == POS_STOP || main0 == POS_FAVORITE || main0 == POS_UNKNOWN || main0 == POS_FORCE_OPEN ||
      main0 == POS_SECURED_TARGET || main0 == POS_DEFAULT) {
    return std::nullopt;
  }
  if (main0 <= POSITION_WIRE_MAX)
    return static_cast<float>(wire_position_percent(main0));
  return std::nullopt;
}

std::optional<float> oneway_frame_target(const OneWayFrameInfo &info) {
  // The force-open alias is the one position byte a heard frame is not read as; a sender known to mean a position
  // means 50 % by it.
  if (info.main_is_position && info.main0 == POS_FORCE_OPEN)
    return static_cast<float>(wire_position_percent(info.main0));
  return oneway_intent_to_target(info.main0, info.main1);
}

/// @brief Minimum data bytes for decode of execute/activate‑mode intent fields.
static constexpr uint8_t ONEWAY_EXECUTE_MIN_DATA_LEN = 4;  // originator(1) + ACEI(1) + main[2].

const char *oneway_mode_switch_name(OneWayModeSwitch state) {
  switch (state) {
    case OneWayModeSwitch::AUTO:
      return "auto";
    case OneWayModeSwitch::MANUAL:
      return "manual";
    case OneWayModeSwitch::UNKNOWN:
      return "unknown";
    case OneWayModeSwitch::NONE:
      break;
  }
  return "";
}

/// @brief Read an A/M switch report (see ONEWAY_MODE_SWITCH_ACEI_SERVICE) out of an EXECUTE frame.
///
/// Every part of the captured layout must match: the exact length, ACEI service type 3, STOP, an
/// empty FPI1/FPI2 and the FF markers. Anything else, an ordinary remote press included, is NONE.
static void decode_1w_mode_switch(const IoFrame &frame, OneWayFrameInfo &info) {
  if (frame.cmd != CMD_EXECUTE || frame.data_len != ONEWAY_MODE_SWITCH_PARAM_LEN + ONEWAY_TRAILER_SIZE)
    return;
  const uint8_t *d = frame.data;
  const uint8_t service = (d[1] & ACEI_SERVICE_MASK) >> ACEI_SERVICE_SHIFT;
  // NOLINTBEGIN(cppcoreguidelines-avoid-magic-numbers,readability-magic-numbers) -- payload offsets of the layout.
  const bool layout = service == ONEWAY_MODE_SWITCH_ACEI_SERVICE && d[2] == POS_STOP && d[4] == 0x00 && d[5] == 0x00 &&
                      d[6] == ONEWAY_MODE_SWITCH_MARKER && d[8] == ONEWAY_MODE_SWITCH_MARKER;
  // NOLINTEND(cppcoreguidelines-avoid-magic-numbers,readability-magic-numbers)
  if (!layout)
    return;
  const uint8_t state = d[ONEWAY_MODE_SWITCH_STATE_OFFSET];
  info.mode_switch_raw = state;
  if (state == ONEWAY_MODE_SWITCH_AUTO) {
    info.mode_switch = OneWayModeSwitch::AUTO;
  } else if (state == ONEWAY_MODE_SWITCH_MANUAL) {
    info.mode_switch = OneWayModeSwitch::MANUAL;
  } else {
    info.mode_switch = OneWayModeSwitch::UNKNOWN;
  }
}

/// @brief Read a frame's rolling sequence: the two bytes in front of the MAC that ends the payload.
/// @param frame Frame of at least ONEWAY_TRAILER_SIZE data bytes.
/// @param info Receives the sequence.
static void read_1w_sequence(const IoFrame &frame, OneWayFrameInfo &info) {
  const uint8_t at = frame.data_len - ONEWAY_TRAILER_SIZE;
  info.has_sequence = true;
  info.sequence = static_cast<uint16_t>((frame.data[at] << BITS_PER_BYTE) | frame.data[at + 1]);
}

/// @brief Read the functional parameters of an EXECUTE.
///
/// The parameter block is `[originator][ACEI][main (2)][FPI1][one 2-byte value per FPI1 bit, FP1 first][FPI2]` and
/// the payload ends with the sequence and the MAC (ONEWAY_TRAILER_SIZE). Only a frame whose length fits that layout
/// exactly and whose FPI2 is empty is read: a frame with extra bytes (the A/M switch report) or an FPI2 announcement
/// has a layout this decoder does not know, and its parameters stay undecoded.
static void decode_1w_execute_fps(const IoFrame &frame, OneWayFrameInfo &info) {
  if (frame.cmd != CMD_EXECUTE || frame.data_len < ONEWAY_EXECUTE_PARAMS_SIZE + ONEWAY_TRAILER_SIZE)
    return;
  const uint8_t fpi1 = frame.data[ONEWAY_EXECUTE_FPI1_OFFSET];
  uint8_t value_count = 0;
  for (uint8_t fp = 1; fp <= ONEWAY_EXECUTE_FP_MAX; fp++)
    value_count += (fpi1 & fp_bitmap_bit(fp)) != 0 ? 1 : 0;
  const uint8_t fpi2_offset = ONEWAY_EXECUTE_FP1_OFFSET + (value_count * ONEWAY_EXECUTE_FP_VALUE_SIZE);
  if (frame.data_len != fpi2_offset + 1 + ONEWAY_TRAILER_SIZE || frame.data[fpi2_offset] != ONEWAY_EXECUTE_FPI_NONE)
    return;
  uint8_t offset = ONEWAY_EXECUTE_FP1_OFFSET;
  for (uint8_t fp = 1; fp <= ONEWAY_EXECUTE_FP_MAX; fp++) {
    if ((fpi1 & fp_bitmap_bit(fp)) == 0)
      continue;
    info.functional_parameters[info.functional_parameter_count++] = {.number = fp,
                                                                     .value = read_u16_be(&frame.data[offset])};
    offset += ONEWAY_EXECUTE_FP_VALUE_SIZE;
  }
}

/// @brief Write a percent given in tenths: whole percent, with one decimal only when not zero.
/// @param tenths Tenths of a percent (negative allowed).
/// @param with_sign Whether a positive value (and zero) carries a `+`.
/// @param out Receives the text.
/// @param out_size Size of `out`.
static void format_tenths_percent(int tenths, bool with_sign, char *out, size_t out_size) {
  const int magnitude = tenths < 0 ? -tenths : tenths;
  const char *sign = with_sign ? "+" : "";
  if (tenths < 0)
    sign = "-";
  if (magnitude % ACCESS_PERCENT_UNITS_PER_PERCENT == 0) {
    snprintf(out, out_size, "%s%d%%", sign, magnitude / ACCESS_PERCENT_UNITS_PER_PERCENT);
    return;
  }
  snprintf(out, out_size, "%s%d.%d%%", sign, magnitude / ACCESS_PERCENT_UNITS_PER_PERCENT,
           magnitude % ACCESS_PERCENT_UNITS_PER_PERCENT);
}

bool format_1w_tilt_intent(uint8_t main0, uint8_t main1, uint16_t fp, char *out, size_t out_size) {
  char tilt[ONEWAY_INTENT_BUFFER_SIZE];
  if (const std::optional<float> absolute = tilt_percent_of(fp); absolute.has_value()) {
    format_tenths_percent(static_cast<int>(std::lround(*absolute * ACCESS_PERCENT_UNITS_PER_PERCENT)), false, tilt,
                          sizeof(tilt));
  } else if (const std::optional<int16_t> step = tilt_step_tenths_of(fp); step.has_value()) {
    format_tenths_percent(*step, true, tilt, sizeof(tilt));
  } else {
    return false;
  }
  if (main_parameter_is_current(main0, main1)) {
    snprintf(out, out_size, "TILT %s", tilt);
    return true;
  }
  char main_text[ONEWAY_INTENT_BUFFER_SIZE];
  decode_1w_main_intent(main0, main1, main_text, sizeof(main_text));
  snprintf(out, out_size, "%s TILT %s", main_text, tilt);
  return true;
}

/// @brief Name the slat tilt a frame carries in its intent text.
static void decode_1w_tilt_intent(OneWayFrameInfo &info) {
  if (!info.has_intent)
    return;
  const std::optional<uint16_t> fp = info.functional_parameter(ONEWAY_ORIENTATION_FP);
  if (fp.has_value())
    format_1w_tilt_intent(info.main0, info.main1, *fp, info.intent, sizeof(info.intent));
}

/// @brief Read a VELUX remote's UP press (see ONEWAY_VELUX_PRIVATE_OPEN_PARAMS) out of a WRITE_PRIVATE frame.
///
/// The exact parameter block and length must match; every other WRITE_PRIVATE frame stays undecoded. The frame
/// carries no originator and no ACEI, so has_originator_acei stays false. The intent is OPEN in the main bytes an
/// EXECUTE would use, which is what everything that follows a press reads.
static void decode_1w_velux_private_open(const IoFrame &frame, OneWayFrameInfo &info) {
  constexpr size_t params_size = sizeof(ONEWAY_VELUX_PRIVATE_OPEN_PARAMS);
  if (frame.cmd != CMD_WRITE_PRIVATE || frame.data_len != params_size + ONEWAY_TRAILER_SIZE ||
      memcmp(frame.data, ONEWAY_VELUX_PRIVATE_OPEN_PARAMS, params_size) != 0)
    return;
  info.has_intent = true;
  info.main0 = 0;  // Wire position 0 % closed: fully open.
  info.main1 = 0;
  decode_1w_main_intent(info.main0, info.main1, info.intent, sizeof(info.intent));
  read_1w_sequence(frame, info);
}

/// @brief Read a Situo Variation wheel step (see ONEWAY_DIM_STEP_PARAM_LEN) out of an ACTIVATE_MODE frame.
///
/// Only the captured layout matches: the exact length and a direction byte of ONEWAY_DIM_STEP_UP or
/// ONEWAY_DIM_STEP_DOWN. The step moves a light by a relative amount, so the main bytes become those of an EXECUTE
/// that keeps the current position (POS_UNKNOWN): no target is predicted, and the read after the press shows the
/// new level. The frame carries the rolling sequence of the remote's other frames, which tells two steps apart.
static void decode_1w_dim_step(const IoFrame &frame, OneWayFrameInfo &info) {
  if (frame.cmd != CMD_ACTIVATE_MODE || frame.data_len != ONEWAY_DIM_STEP_PARAM_LEN + ONEWAY_TRAILER_SIZE)
    return;
  const uint8_t direction = frame.data[ONEWAY_DIM_STEP_DIRECTION_OFFSET];
  if (direction != ONEWAY_DIM_STEP_UP && direction != ONEWAY_DIM_STEP_DOWN)
    return;
  info.main0 = POS_UNKNOWN;
  info.main1 = 0;
  // The step byte counts from 0 (one click), so the intent names detents: step 00 reads "DIM UP 1".
  snprintf(info.intent, sizeof(info.intent), "DIM %s %u", direction == ONEWAY_DIM_STEP_UP ? "UP" : "DOWN",
           static_cast<unsigned>(frame.data[ONEWAY_DIM_STEP_OFFSET]) + 1);
  read_1w_sequence(frame, info);
}

/// @brief One layout of a report a remote sends by itself (see OneWayReport).
struct OneWayReportLayout {
  uint8_t cmd;                     ///< Command byte.
  std::span<const uint8_t> fixed;  ///< Leading data bytes every report of this kind carries.
  uint8_t value_len;               ///< Bytes of the measured value behind the fixed ones.
  OneWayReport kind;               ///< What a match is marked as.
};

/// The known reports. A row is added only with public evidence of the exact layout and of the frame moving nothing.
static constexpr OneWayReportLayout ONEWAY_REPORT_LAYOUTS[] = {
    {.cmd = ONEWAY_TEMPERATURE_REPORT_CMD,
     .fixed = ONEWAY_TEMPERATURE_REPORT_FIXED,
     .value_len = ONEWAY_TEMPERATURE_REPORT_VALUE_LEN,
     .kind = OneWayReport::TEMPERATURE},
};

/// @brief Mark a frame that matches a known report layout exactly.
///
/// The command, the exact data length (fixed bytes + value + ONEWAY_TRAILER_SIZE) and every fixed byte must match.
/// A frame whose command was decoded as a press is never a report.
static void decode_1w_report(const IoFrame &frame, OneWayFrameInfo &info) {
  if (info.has_intent)
    return;
  for (const OneWayReportLayout &layout : ONEWAY_REPORT_LAYOUTS) {
    if (frame.cmd != layout.cmd || frame.data_len != layout.fixed.size() + layout.value_len + ONEWAY_TRAILER_SIZE ||
        memcmp(frame.data, layout.fixed.data(), layout.fixed.size()) != 0)
      continue;
    info.report = layout.kind;
    return;
  }
}

OneWayFrameInfo decode_1w_frame(const IoFrame &frame) {
  OneWayFrameInfo info{};
  memcpy(info.src, frame.src, NODE_ID_SIZE);
  info.address_class = classify_address(frame.dst);
  info.target_type = broadcast_target_type(frame.dst);
  info.cmd = frame.cmd;
  info.data_len = frame.data_len;

  // CMD 0x00 (execute) and 0x01 (activate mode) share the same initial payload layout:
  // originator(1) + ACEI(1) + main[2]. CMD 0x20 (write private) has a different layout.
  if ((frame.cmd == CMD_EXECUTE || frame.cmd == CMD_ACTIVATE_MODE) && frame.data_len >= ONEWAY_EXECUTE_MIN_DATA_LEN) {
    info.has_intent = true;
    info.has_originator_acei = true;
    info.originator = frame.data[0];
    info.acei_level = (frame.data[1] & ACEI_LEVEL_MASK) >> ACEI_LEVEL_SHIFT;
    info.main0 = frame.data[2];
    info.main1 = frame.data[3];
    decode_1w_main_intent(frame.data[2], frame.data[3], info.intent, sizeof(info.intent));
  }

  // The execute payload ends with sequence(2) + MAC(6) behind a parameter block whose length varies by
  // sender, so the sequence is located from the end.
  if (frame.cmd == CMD_EXECUTE && frame.data_len >= ONEWAY_EXECUTE_MIN_DATA_LEN + ONEWAY_TRAILER_SIZE)
    read_1w_sequence(frame, info);

  decode_1w_execute_fps(frame, info);
  decode_1w_tilt_intent(info);

  decode_1w_dim_step(frame, info);
  decode_1w_mode_switch(frame, info);
  decode_1w_velux_private_open(frame, info);
  decode_1w_report(frame, info);
  return info;
}

// ============================================================================
// Packed Device Metadata
// ============================================================================

DeviceType decode_packed_device_type(uint8_t type_msb, uint8_t type_subtype) {
  return static_cast<DeviceType>((type_msb << DEVICE_TYPE_LOW_BITS_SHIFT) |
                                 (type_subtype >> DEVICE_TYPE_HIGH_BITS_SHIFT));
}

uint8_t decode_packed_device_subtype(uint8_t type_subtype) { return type_subtype & DEVICE_SUBTYPE_MASK; }

void encode_packed_device_type(DeviceType type, uint8_t subtype, uint8_t &type_msb, uint8_t &type_subtype) {
  // The wire field holds ten type bits; anything above is dropped here rather than aliasing the
  // subtype bits below.
  const auto raw = static_cast<uint16_t>(static_cast<uint16_t>(type) & DEVICE_TYPE_WIRE_MASK);
  type_msb = static_cast<uint8_t>(raw >> DEVICE_TYPE_LOW_BITS_SHIFT);
  type_subtype = static_cast<uint8_t>((raw << DEVICE_TYPE_HIGH_BITS_SHIFT) | (subtype & DEVICE_SUBTYPE_MASK));
}

// ============================================================================
// 1W Add-Controller Key Adoption (CMD 0x30)
// ============================================================================

OneWayAddControllerDecodeError decode_1w_add_controller(const IoFrame &frame, OneWayAdoptedKey &out) {
  out = OneWayAdoptedKey{};

  // Validate before decrypting -- reject rather than decrypt garbage. Order matches how a reader
  // would narrow down "what kind of frame is this" (protocol bit, then command, then shape).
  if ((frame.ctrl0 & CTRL0_PROTOCOL_1W) == 0)
    return OneWayAddControllerDecodeError::NOT_ONEWAY;
  if (frame.cmd != CMD_ONEWAY_ADD_CONTROLLER)
    return OneWayAddControllerDecodeError::WRONG_COMMAND;
  if (frame.data_len != ONEWAY_ADD_CONTROLLER_PAYLOAD_SIZE)
    return OneWayAddControllerDecodeError::BAD_LENGTH;

  const uint8_t *enc_key = &frame.data[ONEWAY_ADD_CONTROLLER_ENC_KEY_OFFSET];
  // Self-inverse wrap (crypto::crypt_1w_key()'s @warning) -- no direction flag: this same call
  // decrypts the overheard ciphertext back to the plaintext system key.
  if (!crypto::crypt_1w_key(frame.src, enc_key, out.system_key))
    return OneWayAddControllerDecodeError::KEY_UNWRAP_FAILED;

  out.manufacturer = frame.data[ONEWAY_ADD_CONTROLLER_MANUFACTURER_OFFSET];
  memcpy(out.sender_node, frame.src, NODE_ID_SIZE);
  out.sequence = static_cast<uint16_t>(
      (frame.data[ONEWAY_ADD_CONTROLLER_SEQUENCE_OFFSET] << ONEWAY_ADD_CONTROLLER_SEQUENCE_MSB_SHIFT) |
      frame.data[ONEWAY_ADD_CONTROLLER_SEQUENCE_OFFSET + 1]);

  // A frame with no MAC is not an error (real remotes send the 29-byte form without it) --
  // report NOT_PRESENT and stop; there is nothing to verify.
  if (!frame.has_mac) {
    out.mac_status = OneWayMacStatus::NOT_PRESENT;
    return OneWayAddControllerDecodeError::NONE;
  }

  // MAC span is command-specific: cmd + enc_key (17 bytes), NOT the whole declared payload --
  // see create_1w_hmac()'s @warning. Verified under the *recovered* key: a match is strong
  // evidence the decryption above landed on the correct key, before any device is ever commanded.
  uint8_t mac_span[ONEWAY_ADD_CONTROLLER_MAC_SPAN_SIZE];
  mac_span[0] = frame.cmd;
  memcpy(&mac_span[1], enc_key, AES_KEY_SIZE);

  uint8_t expected_mac[HMAC_SIZE];
  if (!crypto::create_1w_hmac(mac_span, sizeof(mac_span), out.sequence, out.system_key, expected_mac)) {
    out.mac_status = OneWayMacStatus::FAILED;
    return OneWayAddControllerDecodeError::NONE;
  }

  // Constant-time comparison, matching crypto::verify_hmac()'s convention.
  uint8_t diff = 0;
  for (uint8_t i = 0; i < HMAC_SIZE; i++)
    diff |= static_cast<uint8_t>(frame.mac[i] ^ expected_mac[i]);
  out.mac_status = (diff == 0) ? OneWayMacStatus::VERIFIED : OneWayMacStatus::FAILED;

  return OneWayAddControllerDecodeError::NONE;
}

LastCommandRecord decode_last_command_record(const IoFrame &frame, uint8_t base) {
  LastCommandRecord record;
  if (frame.data_len < base + NODE_ID_SIZE + 1)
    return record;
  memcpy(record.commander, &frame.data[base], NODE_ID_SIZE);
  if (record.commander[0] == 0 && record.commander[1] == 0 && record.commander[2] == 0)
    return record;
  record.originator = frame.data[base + NODE_ID_SIZE];
  record.valid = true;
  return record;
}

bool decode_status_update_event(const IoFrame &frame, StatusUpdateEvent &out) {
  if (frame.cmd != CMD_STATUS_UPDATE || frame.data_len < STATUS_UPDATE_EVENT_DATA_OFFSET)
    return false;
  const uint8_t data_len = frame.data[STATUS_UPDATE_EVENT_LENGTH_OFFSET];
  if (data_len != frame.data_len - STATUS_UPDATE_EVENT_DATA_OFFSET)
    return false;
  out.event_id = read_u16_be(frame.data + STATUS_UPDATE_EVENT_ID_OFFSET);
  out.data_offset = STATUS_UPDATE_EVENT_DATA_OFFSET;
  out.data_len = data_len;
  return true;
}

namespace {

/// Decode the `<handle> <status> <length u16 BE>` payload that answers an open of a read or of a write.
bool decode_open_answer(const IoFrame &f, uint8_t expected_cmd, TransferOpenReply &out) {
  if (f.cmd != expected_cmd || f.data_len != TRANSFER_OPEN_RESP_DATA_SIZE)
    return false;
  out.handle = f.data[0];
  out.status = f.data[1];
  out.length = read_u16_be(f.data + 2);
  return true;
}

}  // namespace

bool decode_transfer_open_reply(const IoFrame &f, TransferOpenReply &out) {
  return decode_open_answer(f, CMD_TRANSFER_OPEN_RESP, out);
}

bool decode_transfer_write_open_reply(const IoFrame &f, TransferOpenReply &out) {
  return decode_open_answer(f, CMD_TRANSFER_WRITE_OPEN_RESP, out);
}

uint16_t transfer_chunk_count(uint16_t length) {
  return static_cast<uint16_t>((length + TRANSFER_BLOCK_SIZE - 1) / TRANSFER_BLOCK_SIZE);
}

bool decode_transfer_block(const IoFrame &f, uint8_t handle, uint16_t chunk, const uint8_t *&out, uint8_t &out_len) {
  if (f.cmd != CMD_UNKNOWN4A_RESP || f.data_len < TRANSFER_READ_REQ_DATA_SIZE ||
      f.data_len > TRANSFER_READ_REQ_DATA_SIZE + TRANSFER_BLOCK_SIZE)
    return false;
  // The first byte is compared on its low seven bits only: the top bit is not part of the handle.
  constexpr uint8_t handle_mask = 0x7F;
  constexpr uint16_t chunk_low_byte_mask = 0x00FF;
  if ((f.data[0] & handle_mask) != (handle & handle_mask) ||
      f.data[1] != static_cast<uint8_t>(chunk >> BITS_PER_BYTE) ||
      f.data[2] != static_cast<uint8_t>(chunk & chunk_low_byte_mask))
    return false;
  out = f.data + TRANSFER_READ_REQ_DATA_SIZE;
  out_len = static_cast<uint8_t>(f.data_len - TRANSFER_READ_REQ_DATA_SIZE);
  return true;
}

bool decode_limitation_status(const IoFrame &f, LimitationStatus &out) {
  if (f.cmd != CMD_LIMITATION_STATUS_RESP || f.data_len != LIMITATION_RESP_DATA_SIZE)
    return false;
  out.status_byte = f.data[0];
  out.value_raw = read_u16_be(f.data + 1);
  out.originator = f.data[3];
  out.time_raw = f.data[4];
  return true;
}

bool decode_limitation_entry(const IoFrame &f, LimitationEntry &out) {
  constexpr uint8_t originator_offset = 5;  // after the status byte and two 2-byte values
  constexpr uint8_t time_offset = 6;
  if (f.cmd != CMD_LIMITATION_STATUS_RESP || f.data_len != LIMITATION_ENTRY_RESP_DATA_SIZE)
    return false;
  out.status_byte = f.data[0];
  out.value_raw = read_u16_be(f.data + 1);
  out.unknown_raw = read_u16_be(f.data + 3);
  out.originator = f.data[originator_offset];
  out.time_raw = f.data[time_offset];
  return true;
}

bool decode_limitation_entry_request(const IoFrame &f, uint8_t &selector, uint8_t &parameter_id) {
  if (f.cmd != CMD_LIMITATION_STATUS_REQ || f.data_len != LIMITATION_REQ_DATA_SIZE ||
      !is_limitation_entry_selector(f.data[0]))
    return false;
  selector = f.data[0];
  parameter_id = f.data[1];
  return true;
}

bool decode_limitation_request(const IoFrame &f, LimitationType &type, uint8_t &parameter_id) {
  if (f.cmd != CMD_LIMITATION_STATUS_REQ || f.data_len != LIMITATION_REQ_DATA_SIZE)
    return false;
  if (f.data[0] == static_cast<uint8_t>(LimitationType::MINIMUM)) {
    type = LimitationType::MINIMUM;
  } else if (f.data[0] == static_cast<uint8_t>(LimitationType::MAXIMUM)) {
    type = LimitationType::MAXIMUM;
  } else {
    return false;
  }
  parameter_id = f.data[1];
  return true;
}

uint32_t limitation_time_seconds(uint8_t time_raw) {
  if (time_raw == LIMITATION_TIME_UNLIMITED)
    return UINT32_MAX;
  if (time_raw > LIMITATION_TIME_MAX_COUNTED)
    return 0;
  return (static_cast<uint32_t>(time_raw) + 1) * LIMITATION_TIME_STEP_S;
}

bool encode_temperature_main_parameter(float celsius, float min_c, float max_c, uint16_t &main_parameter) {
  if (!std::isfinite(celsius) || !std::isfinite(min_c) || !std::isfinite(max_c) || !(max_c > min_c) ||
      celsius < min_c || celsius > max_c)
    return false;
  main_parameter =
      static_cast<uint16_t>(std::round((celsius - min_c) / (max_c - min_c) * static_cast<float>(TEMPERATURE_MP_SPAN)));
  return true;
}

bool decode_temperature_main_parameter(uint16_t main_parameter, float min_c, float max_c, float &celsius) {
  if (main_parameter > TEMPERATURE_MP_SPAN || !std::isfinite(min_c) || !std::isfinite(max_c) || !(max_c > min_c))
    return false;
  celsius = min_c + (static_cast<float>(main_parameter) / static_cast<float>(TEMPERATURE_MP_SPAN) * (max_c - min_c));
  return true;
}

bool decode_status_functional_parameter(const IoFrame &reply, uint8_t fp, uint16_t &word) {
  constexpr uint8_t first_fpi2_parameter = 9;
  constexpr uint8_t last_fpi2_parameter = 16;
  if (reply.cmd != CMD_PRIVATE_RESP || reply.data_len < STATUS_FP_VALUES_OFFSET || fp < first_fpi2_parameter ||
      fp > last_fpi2_parameter || reply.data[STATUS_FPI1_ECHO_OFFSET] != 0)
    return false;
  const uint8_t fpi2 = reply.data[STATUS_FPI2_ECHO_OFFSET];
  const uint8_t wanted = fp_bitmap_bit(fp);
  if ((fpi2 & wanted) == 0)
    return false;

  // One two-byte value per FPI2 bit, bit 7 (FP9) first: walk the bits, keeping the wanted one. A value the echo
  // announces and the reply does not hold fails the whole decode, as a truncated reply is not trusted.
  size_t offset = STATUS_FP_VALUES_OFFSET;
  std::optional<uint16_t> found;
  for (int bit = BITS_PER_BYTE - 1; bit >= 0; bit--) {
    const auto mask = static_cast<uint8_t>(1U << bit);
    if ((fpi2 & mask) == 0)
      continue;
    if (offset + STATUS_FP_VALUE_SIZE > reply.data_len)
      return false;
    if (mask == wanted)
      found = read_u16_be(reply.data + offset);
    offset += STATUS_FP_VALUE_SIZE;
  }
  if (!found)
    return false;
  word = *found;
  return true;
}

bool decode_stored_position_reply(const IoFrame &f, StoredPositionReply &out) {
  if (f.cmd != CMD_PRIVATE2_RESP || f.data_len < STORED_POSITION_REPLY_MIN_SIZE)
    return false;
  // A value whose high byte is POS_UNKNOWN is "none"; the bitmap still counts its bytes.
  const auto value_of = [](const uint8_t *bytes) -> std::optional<uint16_t> {
    return bytes[0] == POS_UNKNOWN ? std::nullopt : std::optional<uint16_t>(read_u16_be(bytes));
  };
  StoredPositionReply reply;
  reply.result_code = result_code_of(f.data[0]);
  reply.state = execution_state_of(f.data[0]);
  reply.main_parameter = value_of(f.data + STORED_POSITION_REPLY_MAIN_PARAMETER_OFFSET);

  // One two-byte value per FPI1 bit, bit 7 (FP1) first; a value the bitmap announces and the answer does not hold
  // fails the whole decode.
  const uint8_t fpi1 = f.data[STORED_POSITION_REPLY_FPI1_OFFSET];
  size_t offset = STORED_POSITION_REPLY_VALUES_OFFSET;
  for (uint8_t fp = 1; fp <= STORED_POSITION_REPLY_FP_COUNT; fp++) {
    if ((fpi1 & fp_bitmap_bit(fp)) == 0)
      continue;
    if (offset + STATUS_FP_VALUE_SIZE > f.data_len)
      return false;
    reply.functional_parameters[fp - 1U] = value_of(f.data + offset);
    offset += STATUS_FP_VALUE_SIZE;
  }
  if (offset + 1 != f.data_len)
    return false;
  reply.fpi2 = f.data[offset];
  out = reply;
  return true;
}

}  // namespace home_io_control
}  // namespace esphome
