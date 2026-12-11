/// @file proto_commands.cpp
/// @brief Command builders for the IO-Homecontrol protocol.
/// @ingroup hioc_protocol

#include "proto_commands.h"

#include "proto_device_kinds.h"
#include "proto_heating_profiles.h"

#include "proto_constants.h"
#include "proto_crypto.h"
#include "proto_device_types.h"
#include "proto_value_codecs.h"

#include <algorithm>
#include <array>
#include <cstring>
#include <span>

namespace esphome {
namespace home_io_control {

namespace {

// === Two-way frame start ===

/// Where a two-way frame stands in its exchange; sets the START and END flags.
enum class FramePart : uint8_t {
  START,         ///< START set, END clear: opens an exchange that continues (a request).
  SINGLE,        ///< START and END set: a frame that is a whole exchange by itself.
  CONTINUATION,  ///< Neither set: a frame in the middle of an exchange.
  FINAL,         ///< END set, START clear: closes an exchange (an answer).
};

/// @brief Start a two-way frame: flags for its place in the exchange, LOW_POWER, and both addresses.
/// CTRL1_ACK and CTRL1_PRIORITY stay with the builders that need them (see init_frame()).
/// @param f Frame to reset and fill.
/// @param part The frame's place in the exchange.
/// @param src Sender node ID.
/// @param dst Destination node ID or broadcast address.
/// @param low_power LOW_POWER flag for the frame.
void init_two_way(IoFrame &f, FramePart part, const uint8_t *src, const uint8_t *dst, bool low_power) {
  const bool start = part == FramePart::START || part == FramePart::SINGLE;
  const bool end = part == FramePart::FINAL || part == FramePart::SINGLE;
  init_frame(f, /*is_2w=*/true, start, end, low_power);
  set_dst(f, dst);
  set_src(f, src);
}

/// @brief Start a controller request: START set, END clear, from `own` to `dst`.
/// @param low_power LOW_POWER flag, the target's per-device class for controller commands.
void init_request(IoFrame &f, const uint8_t *own, const uint8_t *dst, bool low_power) {
  init_two_way(f, FramePart::START, own, dst, low_power);
}

// === Command payload templates ===

/// Byte 0 in execute-family payloads identifies a user-originated remote action.
/// Uses the public ORIGINATOR_USER_REMOTE constant from proto_frame.h.
constexpr uint8_t EXECUTE_ORIGINATOR = ORIGINATOR_USER_REMOTE;
/// ACEI byte for execute commands — composed from priority and validity bits.
///
/// Level=3 (user_default), matching what a real 2W hub puts on the air: a third-party capture of a
/// Velux KIG300 commanding a Somfy RS100 shows its EXECUTE payload as `01 63 C8 00 80 32 00 00` —
/// ACEI 0x63, level 3. The 0x43 (user_high) alternative comes from a 1W remote's published vector
/// (tests/corpus/captures/oneway/reference_1w_oneway_execute_iv_vector.yaml), not a 2W hub, and a
/// handheld remote claiming a higher priority than a home-automation hub is unsurprising.
///
/// A device locked at level 3 rejects this with RESULT_PRIORITY_LOCKED (0x38) rather than
/// silence. Watch command results for 0x38 after touching this value; if it appears, level=2
/// (0x43) is the fallback and the priority/reliability tradeoff is real.
///
/// Composition: (ACEI_LEVEL_USER_DEFAULT << 5) | (0 << 3) | (1 << 1) | 1 = 0x63.
constexpr uint8_t EXECUTE_ACEI =
    (ACEI_LEVEL_USER_DEFAULT << ACEI_LEVEL_SHIFT) | (1 << ACEI_EXTENDED_SHIFT) | ACEI_VALID_BIT;
/// @brief ACEI byte for the force-open command — same bit layout as EXECUTE_ACEI but at the
/// highest priority level instead of user_high.
///
/// The protocol's only documented override mechanism for an environmental soft lock (e.g. a
/// wind/rain sensor holding a device at its secured position) is ACEI priority elevation: a node
/// locked at some priority level rejects any command at that level or below (result codes
/// RESULT_PRIORITY_LEVEL_LOCKED / RESULT_PRIORITY_LOCKED) and only a strictly
/// higher-priority command gets through. Real captures of this repo's own wind/rain sensor
/// traffic show it locks at ACEI_LEVEL_PROTECTION_SENSOR (1), so force-open uses level 0
/// (protection_human, the highest level)
/// Composition: (ACEI_LEVEL_PROTECTION_HUMAN << 5) | (1 << 1) | 1 = 0x03.
/// @note Real-hardware testing confirmed this correctly moves a device to fully open (see
///       create_force_open()'s position-inversion note) when nothing is locking it. It does not
///       override the rain protection of a VELUX INTEGRA CVP 060090 window: six authenticated
///       tries in rain were each answered with result code 9 (parameter limitation adjustment)
///       and the window stayed closed (issue #272).
/// \todo Whether level 0 overrides a wind lock, or a lock on a device of another make, is
///       unconfirmed.
constexpr uint8_t EXECUTE_ACEI_FORCE_OPEN =
    (ACEI_LEVEL_PROTECTION_HUMAN << ACEI_LEVEL_SHIFT) | (1 << ACEI_EXTENDED_SHIFT) | ACEI_VALID_BIT;

/// Timestamp for our device-role CMD_DISCOVER_RESP (0x29), alongside KEY_EXTRACTION_DISCOVER_RESP_FLAGS
/// (proto_constants.h). Set
/// to the same Somfy Izymo dimmer capture's value (0x000E) for the same reason: an unverified
/// field is safer matched to a real device's exact bytes than left at the one value no real
/// capture in this project's corpus ever shows (0x0000 — see KEY_EXTRACTION_DISCOVER_RESP_FLAGS
/// in proto_constants.h for the flags half of the same reasoning).
/// TODO(hardware-verify): unconfirmed against a real hub — same caveat as KEY_EXTRACTION_DISCOVER_RESP_FLAGS.
constexpr uint16_t KEY_EXTRACTION_DISCOVER_RESP_TIMESTAMP = 0x000E;

/// Mask for the low byte of a 16-bit field split across 2 wire bytes — same big-endian split
/// proto_codecs.cpp's decode side uses (DISCOVERY_TIMESTAMP_MSB_SHIFT there).
///
/// This is one of several file-local 0xFF low-byte masks in this codebase (see also
/// RANDOM_LOW_BYTE_MASK in key_extraction_responder.cpp and the inline `& 0xFF` uses in
/// proto_crypto.cpp's construct_iv_1w_sequence()) — a recurring pattern with no shared constant.
/// That is consistent with how this codebase treats single-purpose local masks generally (kept
/// file-local rather than centralized), not an oversight specific to this one.
constexpr uint16_t LOW_BYTE_MASK = 0xFF;
/// Standard payload length for full execute-family commands.
constexpr size_t EXECUTE_PAYLOAD_SIZE = 8;
/// Index of the functional-parameter bitmap in an EXECUTE payload (after originator, ACEI, main parameter).
constexpr size_t EXECUTE_BITMAP_INDEX = 4;
/// Bit flag that marks the standard position payload layout after the encoded position byte (the
/// bitmap bit of functional parameter 1, the speed).
constexpr uint8_t EXECUTE_POSITION_LAYOUT_FLAG = 0x80;
/// Travel-profile byte of TravelSpeed::FAST — the last field of the extended execute block, sent
/// only to a cover set to that speed. A Somfy hub sends it for a normal-speed move; a VELUX window
/// takes it as its fast speed and runs faster than its own pad moves it (ADR 0065).
constexpr uint8_t EXECUTE_POSITION_PROFILE = 0x06;
/// Travel-profile byte for a silent (slow) move — same field, selecting reduced motor speed.
///
/// A Somfy hub commanding one RS100, same command and direction, with only the app's "silent
/// operation" toggle flipped, differs by exactly this one byte (`... D8 06 00` normal vs.
/// `... D8 05 00` silent); this hub follows Somfy's encoding rather than Velux's (which uses a
/// different byte, `80 32 00 00`, and omits the extended block entirely for a normal move) because
/// this hub's own hardware matches Somfy byte for byte. A cover set to TravelSpeed::MOTOR_DEFAULT
/// gets that block-less form (create_execute_main_parameter()).
constexpr uint8_t EXECUTE_PROFILE_SILENT = 0x05;
/// Short payload length for special execute commands such as stop/favorite.
constexpr size_t EXECUTE_SPECIAL_PAYLOAD_SIZE = 6;
/// CMD_SET_STORED_POSITION payload length.
constexpr size_t SET_STORED_POSITION_PAYLOAD_SIZE = 8;
/// Names the stored position that a CMD_SET_STORED_POSITION write targets, as the main parameter
/// that recalls it: POS_FAVORITE for the "My" position.
constexpr uint16_t SET_STORED_POSITION_SELECTOR = main_parameter_of(POS_FAVORITE);
/// Mask for the low byte of a 16-bit main parameter.
constexpr uint16_t MAIN_PARAMETER_LOW_BYTE_MASK = 0xFF;
/// Length of an EXECUTE payload with one functional parameter of the second bitmap: originator, ACEI,
/// MP(2), FP1-FP8 bitmap, FP9-FP16 bitmap, the value (two bytes).
constexpr size_t EXECUTE_SECOND_BITMAP_FP_PAYLOAD_SIZE = 8;
/// FP9-FP16 bitmap with only FP9 set.
constexpr uint8_t EXECUTE_FP9_BITMAP = fp_bitmap_bit(9);
/// FP9-FP16 bitmap with only FP16 set (the last bit).
constexpr uint8_t EXECUTE_FP16_BITMAP = fp_bitmap_bit(16);
/// @brief ACEI byte of the heating-level EXECUTE: priority level 7 (auto default), extended bits 11, valid bit.
///
/// The ACEI a vendor bridge puts on every heating level it sends to a pilot-wire interface
/// (corpus `thermor_pilot_wire_interface_exchange_heating_level_execute`, issue #228).
///
/// Composition: (ACEI_LEVEL_AUTO_DEFAULT << 5) | (3 << 1) | 1 = 0xE7.
constexpr uint8_t EXECUTE_ACEI_HEATING_LEVEL =
    (ACEI_LEVEL_AUTO_DEFAULT << ACEI_LEVEL_SHIFT) | (0x3 << ACEI_EXTENDED_SHIFT) | ACEI_VALID_BIT;
/// FP9-FP16 bitmap of the heating-level EXECUTE: only FP11 set (0x20), as the vendor bridge sends it.
constexpr uint8_t EXECUTE_HEATING_LEVEL_FP_BITMAP = fp_bitmap_bit(11);
/// Value of FP11 in the heating-level EXECUTE: 0xFFFF in every captured bridge frame. The captures do
/// not establish what it means; it is sent unchanged because the bridge does.
constexpr uint16_t EXECUTE_HEATING_LEVEL_FP_VALUE = 0xFFFF;
/// Long-form CMD_PRIVATE2 (0x0C) payload length. Coincides numerically with
/// EXECUTE_SPECIAL_PAYLOAD_SIZE but is a distinct command's payload shape — do not merge the two
/// constants; a change to one must not silently change the other.
constexpr size_t PRIVATE2_LONG_PAYLOAD_SIZE = 6;
/// Extended-block flag at data[2] of the long-form CMD_PRIVATE2 payload — the same 0x80 byte
/// value the field-observed extended-CMD_PRIVATE selector uses (create_get_status_extended()),
/// but a distinct field on a distinct command. EXECUTE_POSITION_LAYOUT_FLAG above is CMD_EXECUTE's
/// unrelated data[4] flag and must not be reused here even though it is also 0x80.
constexpr uint8_t PRIVATE2_EXTENDED_BLOCK_FLAG = 0x80;
/// Status-update acknowledgement payload, as another controller sends it to an RS100 Solar's 0x71
/// (tests/corpus/captures/exchange/somfy_rs100_exchange_far_sx1262.yaml, frame `72 05 00`).
/// Only an unsolicited 0x71 is acknowledged; the 0x71 that answers a CMD_SUBSCRIBE_EVENT is the
/// reply to the hub's own request and gets none.
constexpr uint8_t STATUS_UPDATE_ACK_PAYLOAD[] = {0x05, 0x00};
/// Set-config payload that enables automatic status updates from the device.
constexpr uint8_t SET_CONFIG1_STATUS_BROADCAST_PAYLOAD[] = {0xE0, 0x10, 0x0A, 0x08, 0x00};

/// @brief Frame a main-parameter-only EXECUTE: originator, ACEI, the two main-parameter bytes, and
/// both functional-parameter indicator bytes zero. Shared by the position and heating-level builders.
bool build_main_parameter_execute(IoFrame &f, const uint8_t *own, const uint8_t *dst, bool low_power, uint8_t acei,
                                  uint8_t main_high, uint8_t main_low) {
  init_request(f, own, dst, low_power);
  const uint8_t payload[EXECUTE_SPECIAL_PAYLOAD_SIZE] = {EXECUTE_ORIGINATOR, acei, main_high, main_low, 0x00, 0x00};
  return set_cmd(f, CMD_EXECUTE, payload, sizeof(payload));
}

/// Build the CMD_SET_STORED_POSITION frame that stores @p stored, a main-parameter word, under the favorite selector.
/// The one payload layout of create_set_stored_position() and create_clear_stored_position().
bool build_stored_position_write(IoFrame &f, const uint8_t *own, const uint8_t *dst, bool low_power, uint16_t stored) {
  init_request(f, own, dst, low_power);
  const uint8_t payload[SET_STORED_POSITION_PAYLOAD_SIZE] = {
      EXECUTE_ORIGINATOR,
      EXECUTE_ACEI,
      static_cast<uint8_t>(SET_STORED_POSITION_SELECTOR >> BITS_PER_BYTE),
      static_cast<uint8_t>(SET_STORED_POSITION_SELECTOR & MAIN_PARAMETER_LOW_BYTE_MASK),
      static_cast<uint8_t>(stored >> BITS_PER_BYTE),
      static_cast<uint8_t>(stored & MAIN_PARAMETER_LOW_BYTE_MASK),
      0x00,
      0x00};
  return set_cmd(f, CMD_SET_STORED_POSITION, payload, sizeof(payload));
}

/// @brief Build the standard 8-byte position payload shared by create_execute_position() and
/// create_force_open() — identical except for the ACEI byte.
inline std::array<uint8_t, EXECUTE_PAYLOAD_SIZE> make_position_payload(uint8_t acei, uint8_t position,
                                                                       bool silent = false) {
  // Only the profile byte changes; the non-silent form is untouched and is byte-identical to what
  // a Somfy hub sends for a normal-speed move.
  return {EXECUTE_ORIGINATOR,           acei,         static_cast<uint8_t>(POSITION_WIRE_SCALE * position),       0x00,
          EXECUTE_POSITION_LAYOUT_FLAG, POS_FAVORITE, silent ? EXECUTE_PROFILE_SILENT : EXECUTE_POSITION_PROFILE, 0x00};
}

// === 1W execute (CMD 0x00) frame assembly ===

/// 1W execute command parameters: origin(1) + acei(1) + main[2] + fpi1(1) + fpi2(1). This is the
/// 6-byte "special" payload form, which 1W uses even for numeric positions (unlike 2W's 8-byte
/// create_execute_position() layout).
constexpr uint8_t ONEWAY_EXECUTE_PARAMS_SIZE = 6;
/// Size of one functional-parameter value on the wire.
constexpr uint8_t ONEWAY_EXECUTE_FP_VALUE_SIZE = 2;
/// Parameter bytes when FP1 is present: the 6-byte form plus FP1's value, which sits between the
/// FPI1 bitmap and FPI2 (the layout of the light-class EXECUTEs in
/// tests/corpus/captures/oneway/somfy_smoove_oneway_held_press_on_air.yaml).
constexpr uint8_t ONEWAY_EXECUTE_PARAMS_SIZE_WITH_FP1 = ONEWAY_EXECUTE_PARAMS_SIZE + ONEWAY_EXECUTE_FP_VALUE_SIZE;
// ONEWAY_EXECUTE_ACEI (the Somfy-shaped default) and ONEWAY_EXECUTE_ACEI_VELUX live in
// proto_constants.h so oneway_controller.h's resolve_oneway_wire_profile() can name them without
// the protocol layer depending on the controller layer. build_1w_execute() takes the ACEI as a
// parameter, defaulting to ONEWAY_EXECUTE_ACEI.
// ONEWAY_SEQUENCE_SIZE (the rolling sequence's width) lives in proto_constants.h so decode_1w_frame() reads
// the same layout this builder writes.
/// Largest 1W execute declared payload: the FP1 form's parameters + sequence + MAC = 16 bytes.
constexpr uint8_t ONEWAY_EXECUTE_PAYLOAD_SIZE_MAX =
    ONEWAY_EXECUTE_PARAMS_SIZE_WITH_FP1 + ONEWAY_SEQUENCE_SIZE + HMAC_SIZE;
/// Parameter offsets: origin, ACEI and the 2-byte main parameter come first (offsets 0-3), then FPI1. In the
/// FP1 form FP1's two value bytes follow FPI1 and FPI2 comes last; without it FPI2 follows FPI1 directly.
constexpr uint8_t ONEWAY_EXECUTE_FPI1_OFFSET = 4;
constexpr uint8_t ONEWAY_EXECUTE_FP1_OFFSET = ONEWAY_EXECUTE_FPI1_OFFSET + 1;
constexpr uint8_t ONEWAY_EXECUTE_FPI2_OFFSET_PLAIN = ONEWAY_EXECUTE_FPI1_OFFSET + 1;
constexpr uint8_t ONEWAY_EXECUTE_FPI2_OFFSET_WITH_FP1 = ONEWAY_EXECUTE_FP1_OFFSET + ONEWAY_EXECUTE_FP_VALUE_SIZE;
/// FPI1 bit announcing FP1 (FPI1 bit 7 = FP1 ... bit 0 = FP8).
constexpr uint8_t ONEWAY_EXECUTE_FPI1_FP1 = 0x80;
/// FPI1 / FPI2 of the frames without functional parameters: nothing announced.
constexpr uint8_t ONEWAY_EXECUTE_FPI_NONE = 0x00;

/// Shared frame-header setup for every 1W broadcast builder (build_1w_execute(),
/// create_1w_add_controller(), create_1w_remove_controller()): all three address a device-class
/// broadcast rather than an individual node, and none set LOW_POWER here.
///
/// ctrl1 is deliberately left at 0 (LOW_POWER / CTRL1_LOW_POWER NOT set) by every builder in this
/// file, unlike every 2W builder. Real 1W frames in the corpus carry ctrl1=0x00 except on the first
/// copy of a burst: this project's own Somfy awning remote
/// (tests/corpus/captures/oneway/somfy_smoove_oneway_{open,close,stop}_sx1276.yaml) and the
/// published vector (tests/corpus/captures/oneway/reference_1w_oneway_execute_iv_vector.yaml) carry
/// 0x00, while an unidentified 1W remote sets CTRL1_LOW_POWER on copy 1 of its OPEN and clears it
/// on the repeat
/// (tests/corpus/captures/oneway/unidentified_1w_remote_oneway_execute_open_and_stop_acei_61_sx1276.yaml).
/// The wake flag is therefore a per-copy burst concern, not part of the frame a builder signs.
///
/// `OneWayTransmitter::send_burst()` (ADR 0038) is what may later put CTRL1_LOW_POWER on the wire
/// for a `low_power: true` identity — on copy 1 of the burst only, never here: this builder layer
/// stays chip- and burst-agnostic and always hands back a plain ctrl1=0 frame.
void init_1w_broadcast_frame(IoFrame &f, const uint8_t src[NODE_ID_SIZE], DeviceType target_type) {
  init_frame(f, /*is_2w=*/false, /*start=*/true, /*end=*/true, /*low_power=*/false);

  uint8_t dst[NODE_ID_SIZE];
  encode_broadcast_address(target_type, dst);
  set_dst(f, dst);
  set_src(f, src);
}

/// @brief Shared assembly for both 1W execute builders: header, MAC span/HMAC and payload.
/// create_1w_execute_position() and create_1w_execute_command() differ only in how they
/// derive `main0`/`main1`; every other byte on the wire is identical, so this is the one place
/// that wiring lives — a second copy would risk drifting from the published IV vector this
/// span is pinned against. See init_1w_broadcast_frame() above for why ctrl1 always comes out 0
/// here. Without `fp1` the payload is the 14-byte form, with it 16 bytes: FPI1 = FP1 present, the
/// two value bytes, then FPI2 (nothing). The MAC span grows with the parameters.
bool build_1w_execute(IoFrame &f, const uint8_t src[NODE_ID_SIZE], DeviceType target_type, uint8_t main0, uint8_t main1,
                      uint16_t sequence, const uint8_t controller_key[AES_KEY_SIZE], uint8_t acei, bool broadcast_all,
                      std::optional<uint16_t> fp1) {
  uint8_t payload[ONEWAY_EXECUTE_PAYLOAD_SIZE_MAX] = {EXECUTE_ORIGINATOR, acei, main0, main1};
  uint8_t params_size = 0;
  if (fp1.has_value()) {
    payload[ONEWAY_EXECUTE_FPI1_OFFSET] = ONEWAY_EXECUTE_FPI1_FP1;
    payload[ONEWAY_EXECUTE_FP1_OFFSET] = static_cast<uint8_t>(*fp1 >> BITS_PER_BYTE);
    payload[ONEWAY_EXECUTE_FP1_OFFSET + 1] = static_cast<uint8_t>(*fp1 & MAIN_PARAMETER_LOW_BYTE_MASK);
    payload[ONEWAY_EXECUTE_FPI2_OFFSET_WITH_FP1] = ONEWAY_EXECUTE_FPI_NONE;
    params_size = ONEWAY_EXECUTE_PARAMS_SIZE_WITH_FP1;
  } else {
    payload[ONEWAY_EXECUTE_FPI1_OFFSET] = ONEWAY_EXECUTE_FPI_NONE;
    payload[ONEWAY_EXECUTE_FPI2_OFFSET_PLAIN] = ONEWAY_EXECUTE_FPI_NONE;
    params_size = ONEWAY_EXECUTE_PARAMS_SIZE;
  }
  const uint8_t sequence_offset = params_size;
  const uint8_t mac_offset = sequence_offset + ONEWAY_SEQUENCE_SIZE;
  const uint8_t payload_size = mac_offset + HMAC_SIZE;

  // The span is the command byte followed by exactly the parameter bytes that go on air, so it
  // is copied out of `payload` rather than restated — a restatement could drift from the wire
  // and produce a signature that verifies against nothing.
  uint8_t mac_span[1 + ONEWAY_EXECUTE_PARAMS_SIZE_WITH_FP1];
  mac_span[0] = CMD_EXECUTE;
  memcpy(&mac_span[1], payload, params_size);

  // Sign before touching `f`, so a failure leaves the caller's frame exactly as it found it.
  // 1W is fire-and-forget: a caller that ignored the return value and transmitted a half-built
  // frame would get no error back from anywhere — the failure would be silent and on air.
  if (!crypto::create_1w_hmac(mac_span, static_cast<uint8_t>(1 + params_size), sequence, controller_key,
                              &payload[mac_offset]))
    return false;

  payload[sequence_offset] = static_cast<uint8_t>(sequence >> BITS_PER_BYTE);
  payload[sequence_offset + 1] = static_cast<uint8_t>(sequence);

  // A handheld cover remote of either vendor broadcasts open/close/stop to the all-devices
  // address; only a class-bound identity uses the typed one. encode_broadcast_address(UNKNOWN)
  // is already `00 00 3F` (only DeviceType 0 yields it) — do not add a second address path.
  init_1w_broadcast_frame(f, src, broadcast_all ? DeviceType::UNKNOWN : target_type);

  return set_cmd(f, CMD_EXECUTE, payload, payload_size);
}

// === 1W Enrollment (CMD 0x30 add-controller / CMD 0x39 remove-controller) ===

/// CMD 0x30 declared-payload layout: enc_key[16] + man_id[1] + data[1] + sequence[2] = 20 bytes.
/// Offsets mirror decode_1w_add_controller()'s ONEWAY_ADD_CONTROLLER_* constants (proto_codecs.cpp)
/// exactly, since the two must agree on the wire shape by construction.
constexpr uint8_t ONEWAY_ADD_ENC_KEY_OFFSET = 0;
constexpr uint8_t ONEWAY_ADD_MANUFACTURER_OFFSET = AES_KEY_SIZE;  // 16
constexpr uint8_t ONEWAY_ADD_DATA_OFFSET = AES_KEY_SIZE + 1;      // 17
constexpr uint8_t ONEWAY_ADD_SEQUENCE_OFFSET = AES_KEY_SIZE + 2;  // 18
constexpr uint8_t ONEWAY_ADD_PAYLOAD_SIZE = AES_KEY_SIZE + 4;     // 20
/// `data` field of CMD 0x30's payload — every source (the published vector and every real
/// remote capture) shows 0x01 here; its meaning beyond "add" is undocumented.
constexpr uint8_t ONEWAY_ADD_DATA_VALUE = 0x01;

/// CMD 0x39 declared-payload layout, data[1] + sequence[2]
/// + mac[6] = 9 bytes, MAC inside the declared length.
constexpr uint8_t ONEWAY_REMOVE_DATA_OFFSET = 0;
constexpr uint8_t ONEWAY_REMOVE_SEQUENCE_OFFSET = 1;
constexpr uint8_t ONEWAY_REMOVE_MAC_OFFSET = 3;
constexpr uint8_t ONEWAY_REMOVE_PAYLOAD_SIZE = 9;
/// `data` field observed in every source for CMD 0x39.
constexpr uint8_t ONEWAY_REMOVE_DATA_VALUE = 0x00;
/// CMD 0x39's MAC span. No known-answer vector pins this — see create_1w_remove_controller()'s
/// `@warning` (proto_commands.h) for why `cmd + data` was chosen over the alternatives.
constexpr uint8_t ONEWAY_REMOVE_MAC_SPAN_SIZE = 2;

/// Build a no-payload, addressed, authenticated request for `cmd` — the shape every
/// device-info read (CMD_GET_NAME, CMD_GET_INFO1/2, CMD_GET_GENERAL_INFO3) uses.
bool create_no_payload_request(IoFrame &f, const uint8_t *own, const uint8_t *dst, bool low_power, uint8_t cmd) {
  init_request(f, own, dst, low_power);
  return set_cmd(f, cmd);
}

}  // namespace

/// Build a position execute command (0x00) to move a device to a numeric position.
bool create_execute_position(IoFrame &f, const uint8_t *own, const uint8_t *dst, bool low_power, uint8_t position,
                             bool silent) {
  if (position > POSITION_PERCENT_MAX)
    return false;
  init_request(f, own, dst, low_power);
  const auto payload = make_position_payload(EXECUTE_ACEI, position, silent);
  return set_cmd(f, CMD_EXECUTE, payload.data(), payload.size());
}

bool execute_carries_speed_block(const IoFrame &f) {
  return f.cmd == CMD_EXECUTE && f.data_len == EXECUTE_PAYLOAD_SIZE &&
         (f.data[EXECUTE_BITMAP_INDEX] & EXECUTE_POSITION_LAYOUT_FLAG) != 0;
}

/// Build a named-command execute frame (0x00) for STOP or a named position (NAMED_POSITIONS).
///
/// FORCE_OPEN is deliberately not handled here — unlike these, it needs to know the
/// device's wire-scale "fully open" position (0 or 100 depending on IoDevice::inverted, e.g.
/// horizontal awnings), which this builder has no way to know. Use create_force_open() instead;
/// see its comments for why.
bool create_execute_command(IoFrame &f, const uint8_t *own, const uint8_t *dst, bool low_power, CoverCommand cmd,
                            bool silent) {
  uint16_t main_parameter = 0;
  if (!command_main_parameter(cmd, main_parameter))
    return false;
  const auto main_byte = static_cast<uint8_t>(main_parameter >> BITS_PER_BYTE);
  const auto modifier_byte = static_cast<uint8_t>(main_parameter & MAIN_PARAMETER_LOW_BYTE_MASK);
  init_request(f, own, dst, low_power);
  // FAVORITE is the one command here the capture covers: a Somfy hub sends the plain 6-byte form
  // for a normal "My" press and the extended 8-byte form with the silent profile when the toggle
  // is on, which is exactly the pair below. STOP is excluded because stopping has no travel speed,
  // and VENT because nothing has been captured for it — every extended frame observed so far has
  // byte 3 clear, whereas VENT puts its modifier there, so extending it would be a guess.
  if (silent && cmd == CoverCommand::FAVORITE) {
    const uint8_t extended[EXECUTE_PAYLOAD_SIZE] = {
        EXECUTE_ORIGINATOR, EXECUTE_ACEI,           main_byte, modifier_byte, EXECUTE_POSITION_LAYOUT_FLAG,
        POS_FAVORITE,       EXECUTE_PROFILE_SILENT, 0x00};
    return set_cmd(f, CMD_EXECUTE, extended, sizeof(extended));
  }
  const uint8_t payload[EXECUTE_SPECIAL_PAYLOAD_SIZE] = {EXECUTE_ORIGINATOR, EXECUTE_ACEI, main_byte,
                                                         modifier_byte,      0x00,         0x00};
  return set_cmd(f, CMD_EXECUTE, payload, sizeof(payload));
}

bool create_set_stored_position(IoFrame &f, const uint8_t *own, const uint8_t *dst, bool low_power, uint8_t position) {
  // position_main_parameter() maps POS_STOP to the stop main parameter, so an unguarded value of
  // 0xD2 would store "stop" as the device's favorite position.
  if (position > POSITION_PERCENT_MAX)
    return false;
  return build_stored_position_write(f, own, dst, low_power, position_main_parameter(position));
}

bool create_clear_stored_position(IoFrame &f, const uint8_t *own, const uint8_t *dst, bool low_power) {
  return build_stored_position_write(f, own, dst, low_power, STORED_POSITION_CLEARED);
}

/// Build a force-open execute frame (0x00): an ordinary position command to the device's
/// wire-scale "fully open" value, sent at elevated ACEI priority (see EXECUTE_ACEI_FORCE_OPEN).
///
/// Takes the target position explicitly rather than assuming 0, because "fully open" is not
/// always wire-position 0: IoDevice::inverted devices (e.g. horizontal awnings) have open/close
/// swapped, so their fully-open wire position is 100. Hardcoding 0 here would, on a real inverted
/// awning, target its already-*closed* resting position — a confirmed no-op rather than a lock
/// bypass. The caller (ActuatorController::execute_device_command() in actuator_controller.cpp) is responsible for
/// resolving the correct value from the target IoDevice.
bool create_force_open(IoFrame &f, const uint8_t *own, const uint8_t *dst, bool low_power, uint8_t open_position) {
  init_request(f, own, dst, low_power);
  const auto payload = make_position_payload(EXECUTE_ACEI_FORCE_OPEN, open_position);
  return set_cmd(f, CMD_EXECUTE, payload.data(), payload.size());
}

/// Build a main-parameter-only position execute frame (0x00). See proto_commands.h.
bool create_execute_main_parameter(IoFrame &f, const uint8_t *own, const uint8_t *dst, bool low_power, uint8_t position,
                                   bool force_open_priority) {
  if (position > POSITION_PERCENT_MAX)
    return false;
  return build_main_parameter_execute(f, own, dst, low_power,
                                      force_open_priority ? EXECUTE_ACEI_FORCE_OPEN : EXECUTE_ACEI,
                                      static_cast<uint8_t>(POSITION_WIRE_SCALE * position), 0x00);
}

/// Build a STOP execute frame (0x00) at a chosen ACEI priority level. See proto_commands.h.
bool create_execute_stop_at_priority(IoFrame &f, const uint8_t *own, const uint8_t *dst, bool low_power,
                                     uint8_t level) {
  if (level < PRIORITY_PROBE_MIN_LEVEL || level > ACEI_LEVEL_AUTO_DEFAULT)
    return false;
  // The low bits are those of captured commands at level 2 (0x47) and level 7 (0xE7), see
  // PRIORITY_PROBE_ACEI_LOW_BITS, so a probe varies the level and nothing else.
  const auto acei = static_cast<uint8_t>((level << ACEI_LEVEL_SHIFT) | PRIORITY_PROBE_ACEI_LOW_BITS);
  return build_main_parameter_execute(f, own, dst, low_power, acei, POS_STOP, 0x00);
}

/// Build a priority-level request (0x19) with one data byte. See proto_commands.h.
bool create_priority_level_request(IoFrame &f, const uint8_t *own, const uint8_t *dst, bool low_power, uint8_t level) {
  if (level > ACEI_LEVEL_AUTO_DEFAULT)
    return false;
  init_request(f, own, dst, low_power);
  return set_cmd(f, CMD_PRIORITY_LEVEL_REQ, &level, 1);
}

/// Build a position execute frame (0x00) at automation priority. See proto_commands.h.
bool create_execute_position_automatic(IoFrame &f, const uint8_t *own, const uint8_t *dst, bool low_power,
                                       uint8_t position, bool speed_block, bool silent) {
  if (position > POSITION_PERCENT_MAX)
    return false;
  if (!speed_block) {
    return build_main_parameter_execute(f, own, dst, low_power, AUTOMATIC_EXECUTE_ACEI,
                                        static_cast<uint8_t>(POSITION_WIRE_SCALE * position), 0x00);
  }
  init_request(f, own, dst, low_power);
  const auto payload = make_position_payload(AUTOMATIC_EXECUTE_ACEI, position, silent);
  return set_cmd(f, CMD_EXECUTE, payload.data(), payload.size());
}

/// Build a temperature / alias execute frame (0x00), main parameter only. See proto_commands.h.
bool create_execute_heating_main_parameter(IoFrame &f, const uint8_t *own, const uint8_t *dst, bool low_power,
                                           uint16_t main_parameter) {
  return build_main_parameter_execute(f, own, dst, low_power, EXECUTE_ACEI,
                                      static_cast<uint8_t>(main_parameter >> BITS_PER_BYTE),
                                      static_cast<uint8_t>(main_parameter & MAIN_PARAMETER_LOW_BYTE_MASK));
}

/// Build an execute frame (0x00) with a main parameter (a temperature, an alias or a heating level) and one
/// functional parameter of the second bitmap (FP9-FP16). A functional-parameter value is two bytes, high byte first,
/// like the main parameter.
static bool build_execute_with_second_bitmap_fp(IoFrame &f, const uint8_t *own, const uint8_t *dst, bool low_power,
                                                uint8_t acei, uint16_t main_parameter, uint8_t second_bitmap,
                                                uint16_t value) {
  init_request(f, own, dst, low_power);
  // FP1-FP8 bitmap (none), the FP9-FP16 bitmap with the one parameter's bit, then its value.
  const uint8_t payload[EXECUTE_SECOND_BITMAP_FP_PAYLOAD_SIZE] = {
      EXECUTE_ORIGINATOR,
      acei,
      static_cast<uint8_t>(main_parameter >> BITS_PER_BYTE),
      static_cast<uint8_t>(main_parameter & MAIN_PARAMETER_LOW_BYTE_MASK),
      0x00,
      second_bitmap,
      static_cast<uint8_t>(value >> BITS_PER_BYTE),
      static_cast<uint8_t>(value & MAIN_PARAMETER_LOW_BYTE_MASK)};
  return set_cmd(f, CMD_EXECUTE, payload, sizeof(payload));
}

/// Build a temperature / alias execute frame (0x00) carrying functional parameter 9. See proto_commands.h.
bool create_execute_heating_with_mode_flags(IoFrame &f, const uint8_t *own, const uint8_t *dst, bool low_power,
                                            uint16_t main_parameter, uint16_t mode_flags) {
  return build_execute_with_second_bitmap_fp(f, own, dst, low_power, EXECUTE_ACEI, main_parameter, EXECUTE_FP9_BITMAP,
                                             mode_flags);
}

/// Build the rain-override EXECUTE (0x00). See proto_commands.h.
bool create_execute_rain_override(IoFrame &f, const uint8_t *own, const uint8_t *dst, bool low_power) {
  return build_execute_with_second_bitmap_fp(f, own, dst, low_power, EXECUTE_ACEI, MAIN_PARAMETER_KEEP,
                                             EXECUTE_FP9_BITMAP, RAIN_OVERRIDE_DURATION_S);
}

/// Build a temperature / alias execute frame (0x00) carrying functional parameter 16. See proto_commands.h.
bool create_execute_heating_with_fp16(IoFrame &f, const uint8_t *own, const uint8_t *dst, bool low_power,
                                      uint16_t main_parameter, uint16_t fp16) {
  return build_execute_with_second_bitmap_fp(f, own, dst, low_power, EXECUTE_ACEI, main_parameter, EXECUTE_FP16_BITMAP,
                                             fp16);
}

/// Build a heating-level execute frame (0x00). See proto_commands.h.
bool create_execute_heating_level(IoFrame &f, const uint8_t *own, const uint8_t *dst, bool low_power, uint8_t level) {
  if (level > HEATING_LEVEL_MAX)
    return false;
  return build_execute_with_second_bitmap_fp(f, own, dst, low_power, EXECUTE_ACEI_HEATING_LEVEL,
                                             heating_level_main_parameter(level), EXECUTE_HEATING_LEVEL_FP_BITMAP,
                                             EXECUTE_HEATING_LEVEL_FP_VALUE);
}

/// Build a 1W position execute frame (CMD 0x00) targeting a device class. See proto_commands.h
/// for the full contract.
bool create_1w_execute_position(IoFrame &f, const uint8_t src[NODE_ID_SIZE], DeviceType target_type, uint8_t position,
                                uint16_t sequence, const uint8_t controller_key[AES_KEY_SIZE], uint8_t acei,
                                bool broadcast_all, std::optional<uint16_t> fp1) {
  if (position > POSITION_PERCENT_MAX)
    return false;
  return build_1w_execute(f, src, target_type, static_cast<uint8_t>(POSITION_WIRE_SCALE * position), 0x00, sequence,
                          controller_key, acei, broadcast_all, fp1);
}

/// Build a 1W named-command execute frame (CMD 0x00) targeting a device class. See
/// proto_commands.h for the full contract, including why 1W has no FORCE_OPEN: the only known
/// wire encoding for the label (POS_FORCE_OPEN, main=0x64) was hardware-tested as an ordinary
/// move-to-50% command, not a lock bypass — see the POS_FORCE_OPEN doc comment in
/// proto_constants.h. Passing CoverCommand::FORCE_OPEN here falls through to `default` and
/// returns false, matching 2W's create_execute_command().
bool create_1w_execute_command(IoFrame &f, const uint8_t src[NODE_ID_SIZE], DeviceType target_type, CoverCommand cmd,
                               uint16_t sequence, const uint8_t controller_key[AES_KEY_SIZE], uint8_t acei,
                               bool broadcast_all, std::optional<uint16_t> fp1) {
  // 1W has no partial or pedestrian encoding, so only these three commands are sent, whatever
  // NAMED_POSITIONS lists.
  if (cmd != CoverCommand::STOP && cmd != CoverCommand::FAVORITE && cmd != CoverCommand::VENT)
    return false;
  uint16_t main_parameter = 0;
  if (!command_main_parameter(cmd, main_parameter))
    return false;
  const auto main0 = static_cast<uint8_t>(main_parameter >> BITS_PER_BYTE);
  const auto main1 = static_cast<uint8_t>(main_parameter & MAIN_PARAMETER_LOW_BYTE_MASK);
  return build_1w_execute(f, src, target_type, main0, main1, sequence, controller_key, acei, broadcast_all, fp1);
}

/// Build a 1W add-controller frame (CMD 0x30). See proto_commands.h for the full contract,
/// including why the frame carries no MAC.
bool create_1w_add_controller(IoFrame &f, const uint8_t src[NODE_ID_SIZE], DeviceType target_type, uint8_t manufacturer,
                              uint16_t sequence, const uint8_t controller_key[AES_KEY_SIZE]) {
  uint8_t payload[ONEWAY_ADD_PAYLOAD_SIZE] = {0};

  // Self-inverse wrap (crypto::crypt_1w_key()'s doxygen) -- the same call decode_1w_add_controller()
  // uses to unwrap an overheard 0x30 also wraps our own key for transmission here.
  if (!crypto::crypt_1w_key(src, controller_key, &payload[ONEWAY_ADD_ENC_KEY_OFFSET]))
    return false;

  payload[ONEWAY_ADD_MANUFACTURER_OFFSET] = manufacturer;
  payload[ONEWAY_ADD_DATA_OFFSET] = ONEWAY_ADD_DATA_VALUE;
  payload[ONEWAY_ADD_SEQUENCE_OFFSET] = static_cast<uint8_t>(sequence >> BITS_PER_BYTE);
  payload[ONEWAY_ADD_SEQUENCE_OFFSET + 1] = static_cast<uint8_t>(sequence);

  init_1w_broadcast_frame(f, src, target_type);

  return set_cmd(f, CMD_ONEWAY_ADD_CONTROLLER, payload, sizeof(payload));
}

/// Build a 1W remove-controller frame (CMD 0x39). See proto_commands.h for the full contract,
/// including the @warning that no vector pins this command's MAC span.
bool create_1w_remove_controller(IoFrame &f, const uint8_t src[NODE_ID_SIZE], DeviceType target_type, uint16_t sequence,
                                 const uint8_t controller_key[AES_KEY_SIZE]) {
  uint8_t payload[ONEWAY_REMOVE_PAYLOAD_SIZE] = {0};
  payload[ONEWAY_REMOVE_DATA_OFFSET] = ONEWAY_REMOVE_DATA_VALUE;
  payload[ONEWAY_REMOVE_SEQUENCE_OFFSET] = static_cast<uint8_t>(sequence >> BITS_PER_BYTE);
  payload[ONEWAY_REMOVE_SEQUENCE_OFFSET + 1] = static_cast<uint8_t>(sequence);

  // Unpinned span (see the @warning in proto_commands.h): cmd + data, the same "everything before
  // the sequence" shape CMD 0x00's span follows.
  uint8_t mac_span[ONEWAY_REMOVE_MAC_SPAN_SIZE] = {CMD_ONEWAY_REMOVE, payload[ONEWAY_REMOVE_DATA_OFFSET]};

  // Sign before touching `f` -- same rule as every other 1W builder in this file.
  if (!crypto::create_1w_hmac(mac_span, sizeof(mac_span), sequence, controller_key, &payload[ONEWAY_REMOVE_MAC_OFFSET]))
    return false;

  init_1w_broadcast_frame(f, src, target_type);

  return set_cmd(f, CMD_ONEWAY_REMOVE, payload, sizeof(payload));
}

/// Build a CMD_PRIVATE (0x03) request for an arbitrary function ID. function_id = 0x06/0x09
/// reads battery state; create_get_status() below is this builder frozen at function_id =
/// PRIVATE_GET_POSITION_STATUS (0x03), the only function ID this codebase has ever captured on
/// its own wire.
bool create_private_function(IoFrame &f, const uint8_t *own, const uint8_t *dst, bool low_power, uint8_t function_id,
                             uint8_t sub_index) {
  init_request(f, own, dst, low_power);
  uint8_t d[3] = {function_id, sub_index, 0x00};
  return set_cmd(f, CMD_PRIVATE, d, sizeof(d));
}

/// Build a get-status request (0x03). The device responds with its current position.
bool create_get_status(IoFrame &f, const uint8_t *own, const uint8_t *dst, bool low_power) {
  return create_private_function(f, own, dst, low_power, PRIVATE_GET_POSITION_STATUS);
}

bool create_get_name(IoFrame &f, const uint8_t *own, const uint8_t *dst, bool low_power) {
  return create_no_payload_request(f, own, dst, low_power, CMD_GET_NAME);
}

/// Build a CMD_GET_GENERAL_INFO3 (0x58) request. No payload — delegates to the shared
/// create_no_payload_request() helper, the shape every device-info read uses.
bool create_general_info3(IoFrame &f, const uint8_t *own, const uint8_t *dst, bool low_power) {
  return create_no_payload_request(f, own, dst, low_power, CMD_GET_GENERAL_INFO3);
}

/// Build a CMD_GET_INFO1 (0x54) request. No payload. See proto_commands.h for the evidence note.
bool create_get_info1(IoFrame &f, const uint8_t *own, const uint8_t *dst, bool low_power) {
  return create_no_payload_request(f, own, dst, low_power, CMD_GET_INFO1);
}

/// Build a CMD_GET_INFO2 (0x56) request. No payload. See proto_commands.h for the evidence note.
bool create_get_info2(IoFrame &f, const uint8_t *own, const uint8_t *dst, bool low_power) {
  return create_no_payload_request(f, own, dst, low_power, CMD_GET_INFO2);
}

bool create_set_name(IoFrame &f, const uint8_t *own, const uint8_t *dst, bool low_power,
                     const uint8_t payload[DEVICE_NAME_WRITE_PAYLOAD_SIZE]) {
  init_request(f, own, dst, low_power);
  return set_cmd(f, CMD_SET_NAME, payload, DEVICE_NAME_WRITE_PAYLOAD_SIZE);
}

/// Build an authenticated device-identify request (0x1E).
bool create_identify(IoFrame &f, const uint8_t *own, const uint8_t *dst, bool low_power, uint8_t wink_time) {
  init_request(f, own, dst, low_power);
  const uint8_t payload[2] = {ORIGINATOR_USER_REMOTE, wink_time};
  return set_cmd(f, CMD_IDENTIFY, payload, sizeof(payload));
}

/// Build a generic CMD_WRITE_PRIVATE (0x20) frame around a caller-supplied payload — the one
/// builder behind every heating/climate function. Framing (start=1, end=0) matches
/// every real heater write in the corpus (atlantic_agilia_exchange_*.yaml: start, not end).
bool create_write_private(IoFrame &f, const uint8_t *own, const uint8_t *dst, bool low_power, const uint8_t *payload,
                          size_t payload_len) {
  if (payload == nullptr || payload_len == 0 || payload_len > FRAME_MAX_DATA_SIZE)
    return false;
  init_request(f, own, dst, low_power);
  return set_cmd(f, CMD_WRITE_PRIVATE, payload, static_cast<uint8_t>(payload_len));
}

/// Build a tilt execute command (0x00) for devices that support slat angle control.
bool create_execute_tilt(IoFrame &f, const uint8_t *own, const uint8_t *dst, bool low_power, uint8_t tilt_percent) {
  init_request(f, own, dst, low_power);

  auto const tilt_value =
      static_cast<uint16_t>((POSITION_PERCENT_MAX - tilt_percent) * STATUS_POS_MAX / POSITION_PERCENT_MAX);
  uint8_t d[EXECUTE_PAYLOAD_SIZE] = {EXECUTE_ORIGINATOR,
                                     EXECUTE_ACEI,
                                     POS_UNKNOWN,
                                     0x00,
                                     STATUS_TILT_SELECTOR,
                                     static_cast<uint8_t>(tilt_value >> BITS_PER_BYTE),
                                     static_cast<uint8_t>(tilt_value),
                                     0x00};
  return set_cmd(f, CMD_EXECUTE, d, sizeof(d));
}

/// Build a combined position-and-tilt execute command (0x00) — setClosureAndOrientation.
bool create_execute_position_and_tilt(IoFrame &f, const uint8_t *own, const uint8_t *dst, bool low_power,
                                      uint8_t position, uint8_t tilt_percent) {
  if (position > POSITION_PERCENT_MAX)
    return false;
  init_request(f, own, dst, low_power);

  auto const tilt_value =
      static_cast<uint16_t>((POSITION_PERCENT_MAX - tilt_percent) * STATUS_POS_MAX / POSITION_PERCENT_MAX);
  uint8_t d[EXECUTE_PAYLOAD_SIZE] = {EXECUTE_ORIGINATOR,
                                     EXECUTE_ACEI,
                                     static_cast<uint8_t>(2 * position),
                                     0x00,
                                     STATUS_TILT_SELECTOR,
                                     static_cast<uint8_t>(tilt_value >> BITS_PER_BYTE),
                                     static_cast<uint8_t>(tilt_value),
                                     0x00};
  return set_cmd(f, CMD_EXECUTE, d, sizeof(d));
}

/// Build an extended CMD_PRIVATE (0x03) request with a selector/block pair — the shape real
/// hubs use for both the tilt block (selector STATUS_TILT_SELECTOR) and the field-observed
/// selector 0x80 (tests/corpus/captures/probe/multi_somfy_probe_extended_private_both_selectors.yaml),
/// which this codebase has never decoded. `block` is the field-observed name for the byte that
/// varies (0x00/0x01) for selector 0x80; create_get_status_tilt() below is this builder frozen
/// at selector = STATUS_TILT_SELECTOR, block = 0x01. `function_id` defaults to
/// PRIVATE_GET_POSITION_STATUS (0x03) — the only value ever seen on air in this shape; other
/// values are diagnostic probes into an undecoded function ID.
bool create_get_status_extended(IoFrame &f, const uint8_t *own, const uint8_t *dst, bool low_power, uint8_t selector,
                                uint8_t block, uint8_t function_id) {
  init_request(f, own, dst, low_power);
  uint8_t d[4] = {function_id, selector, block, 0x00};
  return set_cmd(f, CMD_PRIVATE, d, sizeof(d));
}

/// Number of set bits in a bitmap byte (the component does not use the C++20 bit header yet).
static uint8_t count_bits(uint8_t v) {
  uint8_t n = 0;
  for (; v != 0; v >>= 1)
    n += v & 1U;
  return n;
}

/// Build the KLF-style status read of the main parameter plus functional parameters (see the header
/// for the evidence). Read-only and unauthenticated.
bool create_status_mp_fp_read(IoFrame &f, const uint8_t *own, const uint8_t *dst, bool low_power, uint8_t fpi1,
                              uint8_t fpi2) {
  const uint8_t n1 = count_bits(fpi1);
  const uint8_t n2 = count_bits(fpi2);
  if (n1 + n2 == 0 || n1 + n2 > STATUS_MP_FP_PARAM_COUNT)
    return false;
  init_request(f, own, dst, low_power);
  // function ID + FPI1 + FPI2 + one status type per requested parameter.
  uint8_t d[3 + STATUS_MP_FP_PARAM_COUNT];
  size_t len = 0;
  d[len++] = PRIVATE_STATUS_MP_FP;
  d[len++] = fpi1;
  for (uint8_t i = 0; i < n1; i++)
    d[len++] = STATUS_MP_FP_PARAM_TYPE;
  d[len++] = fpi2;
  for (uint8_t i = 0; i < n2; i++)
    d[len++] = STATUS_MP_FP_PARAM_TYPE;
  return set_cmd(f, CMD_PRIVATE, d, len);
}

/// Build the limitation read (see the header for the evidence and the read-only guarantee).
bool create_limitation_status_read(IoFrame &f, const uint8_t *own, const uint8_t *dst, LimitationType type,
                                   bool low_power) {
  init_request(f, own, dst, low_power);
  const uint8_t d[LIMITATION_REQ_DATA_SIZE] = {static_cast<uint8_t>(type), LIMITATION_PARAM_MP, 0x00};
  return set_cmd(f, CMD_LIMITATION_STATUS_REQ, d, sizeof(d));
}

/// Build the longer limitation read (see the header for the evidence and the selector allowlist).
bool create_limitation_entry_read(IoFrame &f, const uint8_t *own, const uint8_t *dst, uint8_t selector,
                                  bool low_power) {
  if (!is_limitation_entry_selector(selector))
    return false;
  init_request(f, own, dst, low_power);
  const uint8_t d[LIMITATION_REQ_DATA_SIZE] = {selector, LIMITATION_PARAM_MP, 0x00};
  return set_cmd(f, CMD_LIMITATION_STATUS_REQ, d, sizeof(d));
}

namespace {

/// Shared body of the (un)subscribe builders: `<action> <event hi> <event lo>`, event id allowlisted.
bool create_event_subscription(IoFrame &f, const uint8_t *own, const uint8_t *dst, uint8_t action, uint16_t event_id,
                               bool low_power) {
  if (event_id != EVENT_BATTERY_LEVEL_CHANGE && event_id != EVENT_LOCAL_SENSOR)
    return false;
  init_request(f, own, dst, low_power);
  // The event id follows the action byte, big-endian.
  const uint8_t d[SUBSCRIBE_EVENT_DATA_SIZE] = {action, static_cast<uint8_t>(event_id >> 8),
                                                static_cast<uint8_t>(event_id & 0xFF)};
  return set_cmd(f, CMD_SUBSCRIBE_EVENT, d, sizeof(d));
}

}  // namespace

/// Build the subscribe request (see the header for the allowlist).
bool create_subscribe_event(IoFrame &f, const uint8_t *own, const uint8_t *dst, uint16_t event_id, bool low_power) {
  return create_event_subscription(f, own, dst, EVENT_SUBSCRIPTION_SUBSCRIBE, event_id, low_power);
}

/// Build the unsubscribe request (see the header: the action value is untested).
bool create_unsubscribe_event(IoFrame &f, const uint8_t *own, const uint8_t *dst, uint16_t event_id, bool low_power) {
  return create_event_subscription(f, own, dst, EVENT_SUBSCRIPTION_UNSUBSCRIBE, event_id, low_power);
}

namespace {
/// True when some recipe of @p allowlist has a step that opens @p object and allows reading it at @p offset.
bool transfer_open_allowed(const TransferObject &object, uint16_t offset, std::span<const TransferRecipe> allowlist) {
  for (const TransferRecipe &recipe : allowlist) {
    if (!transfer_recipe_allows_offset(recipe, offset))
      continue;
    for (const TransferOpenStep &step : recipe.opens) {
      if (step.object.object_class == object.object_class && step.object.id == object.id)
        return true;
    }
  }
  return false;
}
}  // namespace

/// Build the transfer-open request (see the header for the allowlist and the byte layout).
bool create_transfer_open(IoFrame &f, const uint8_t *own, const uint8_t *dst, const TransferObject &object,
                          uint16_t offset, bool low_power, std::span<const TransferRecipe> allowlist) {
  if (!transfer_open_allowed(object, offset, allowlist))
    return false;
  const uint16_t object_id = object.id;
  init_request(f, own, dst, low_power);
  // Originator, object class, a zero byte, the object id big-endian, the offset big-endian, then a zero word
  // (length of the part wanted, left zero to ask for everything from the offset on).
  const uint8_t d[TRANSFER_OPEN_DATA_SIZE] = {ORIGINATOR_SAAC,
                                              object.object_class,
                                              0x00,
                                              static_cast<uint8_t>(object_id >> 8),
                                              static_cast<uint8_t>(object_id & 0xFF),
                                              static_cast<uint8_t>(offset >> 8),
                                              static_cast<uint8_t>(offset & 0xFF),
                                              0x00,
                                              0x00};
  return set_cmd(f, CMD_TRANSFER_OPEN, d, sizeof(d));
}

/// Build the transfer-read request (see the header: exactly handle and chunk, no data).
bool create_transfer_read(IoFrame &f, const uint8_t *own, const uint8_t *dst, uint8_t handle, uint16_t chunk,
                          bool low_power) {
  init_request(f, own, dst, low_power);
  const uint8_t d[TRANSFER_READ_REQ_DATA_SIZE] = {handle, static_cast<uint8_t>(chunk >> 8),
                                                  static_cast<uint8_t>(chunk & 0xFF)};
  return set_cmd(f, CMD_UNKNOWN4A_REQ, d, sizeof(d));
}

namespace {

/// True when @p entry equals a row of @p allowlist.
bool transfer_write_allowed(const TransferWriteEntry &entry, std::span<const TransferWriteEntry> allowlist) {
  return std::ranges::any_of(
      allowlist, [&entry](const TransferWriteEntry &allowed) { return same_transfer_write_entry(entry, allowed); });
}

}  // namespace

/// Build the transfer write-open request (see the header for the allowlist and the byte layout).
bool create_transfer_write_open(IoFrame &f, const uint8_t *own, const uint8_t *dst, const TransferWriteEntry &entry,
                                bool low_power, std::span<const TransferWriteEntry> allowlist) {
  if (!transfer_write_allowed(entry, allowlist))
    return false;
  init_request(f, own, dst, low_power);
  // The layout of the read open, with the length of the value to come in the last word instead of zero.
  const uint8_t d[TRANSFER_OPEN_DATA_SIZE] = {ORIGINATOR_USER_REMOTE,
                                              entry.object.object_class,
                                              0x00,
                                              static_cast<uint8_t>(entry.object.id >> 8),
                                              static_cast<uint8_t>(entry.object.id & 0xFF),
                                              static_cast<uint8_t>(entry.offset >> 8),
                                              static_cast<uint8_t>(entry.offset & 0xFF),
                                              0x00,
                                              entry.length};
  return set_cmd(f, CMD_TRANSFER_WRITE_OPEN, d, sizeof(d));
}

/// Build the data block of a write (see the header).
bool create_transfer_write_block(IoFrame &f, const uint8_t *own, const uint8_t *dst, uint8_t handle,
                                 const TransferWriteEntry &entry, float value, bool low_power,
                                 std::span<const TransferWriteEntry> allowlist) {
  if (!transfer_write_allowed(entry, allowlist))
    return false;
  static_assert(TRANSFER_WRITE_CHUNK <= UINT8_MAX, "the chunk number is written as a zero high byte and this low byte");
  uint8_t d[TRANSFER_READ_REQ_DATA_SIZE + TRANSFER_BLOCK_SIZE] = {handle, 0x00, TRANSFER_WRITE_CHUNK};
  const size_t length = encode_value(entry.form, value, std::span<uint8_t>(d).subspan(TRANSFER_READ_REQ_DATA_SIZE));
  if (length == 0 || length != entry.length)
    return false;
  init_request(f, own, dst, low_power);
  return set_cmd(f, CMD_UNKNOWN4A_REQ, d, static_cast<uint8_t>(TRANSFER_READ_REQ_DATA_SIZE + length));
}

/// Build a tilt-aware get-status request (0x03) that returns the extended 16-byte tilt payload.
bool create_get_status_tilt(IoFrame &f, const uint8_t *own, const uint8_t *dst, bool low_power) {
  return create_get_status_extended(f, own, dst, low_power, STATUS_TILT_SELECTOR, 0x01);
}

/// Build a CMD_PRIVATE2 (0x0C) request in either of the two field-observed shapes. The payload
/// is CMD_EXECUTE's POS_FAVORITE/POS_VENT_MODIFIER stored-position selector with the execution
/// prefix stripped — `modifier` is that same selector byte (e.g. POS_VENT_MODIFIER for vent).
///
/// `low_power` is a separate parameter, not derived from `long_form`: the two captured fixtures
/// (tests/corpus/captures/probe/multi_somfy_probe_private2_{long_form,short_form}.yaml)
/// do carry CTRL1_LOW_POWER set on the long-form request and clear on the short-form ones, but
/// that tracks the *target device's* power class in each capture (a solar shutter vs. a
/// mains-powered switch), not the payload shape — the same relationship every other
/// device-addressed builder in this file has to `low_power`. Deriving it from `long_form` would
/// silently clear the flag on a short-form probe sent to a solar device.
bool create_private2_read(IoFrame &f, const uint8_t *own, const uint8_t *dst, uint8_t modifier, bool long_form,
                          bool low_power) {
  init_request(f, own, dst, low_power);
  if (long_form) {
    uint8_t d[PRIVATE2_LONG_PAYLOAD_SIZE] = {POS_UNKNOWN,  0x00,     PRIVATE2_EXTENDED_BLOCK_FLAG,
                                             POS_FAVORITE, modifier, 0x00};
    return set_cmd(f, CMD_PRIVATE2, d, sizeof(d));
  }
  uint8_t d[4] = {POS_FAVORITE, modifier, 0x00, 0x00};
  return set_cmd(f, CMD_PRIVATE2, d, sizeof(d));
}

/// Build a discovery broadcast (0x28). Sent to the broadcast address 0x00003B.
/// Only devices in pairing mode (PROG button pressed) will respond.
bool create_discover(IoFrame &f, const uint8_t *own) {
  // start+end: single broadcast frame.
  init_two_way(f, FramePart::SINGLE, own, BROADCAST_DISCOVER, /*low_power=*/false);
  return set_cmd(f, CMD_DISCOVER_REQ);
}

/// Build a configurable discovery request command (0x28, 0x2A, or 0x2E).
///
/// For 0x2A (Discover SPE), the payload is a 6-byte random nonce followed by a 6-byte
/// HMAC over the command byte alone, using that nonce as the challenge and the supplied
/// system key — one frame carrying a whole challenge-response, which is what lets a
/// broadcast be authenticated. This requires a valid system key; it will not work for a
/// motor that has never been paired with this controller's key.
bool create_discovery_request(IoFrame &f, const uint8_t *own, uint8_t command, const uint8_t *dst, bool low_power,
                              bool ack_capable, bool payload_enabled, uint8_t payload, const uint8_t *system_key) {
  init_two_way(f, FramePart::SINGLE, own, dst, low_power);
  // CTRL1_ACK is deliberately not a parameter of init_frame() itself — see that function's doc for
  // why it must never be set unconditionally. Scoped here to this discovery broadcast only.
  if (ack_capable)
    f.ctrl1 |= CTRL1_ACK;

  switch (command) {
    case CMD_DISCOVER_REQ:
      return set_cmd(f, CMD_DISCOVER_REQ);

    case CMD_DISCOVER_SPE_REQ: {
      if (system_key == nullptr)
        return false;
      uint8_t nonce[HMAC_SIZE];
      crypto::generate_challenge(nonce);
      // The HMAC covers the command byte *alone*, with the nonce as the challenge — not the
      // nonce as transcript data, which is what this built until real bytes settled it (a Velux
      // KLR200's own 0x2A, tests/corpus/captures/pairing/velux_kux100_pairing_full.yaml, recomputed
      // under that installation's key). The old [cmd, nonce] transcript produced an HMAC no
      // device could verify, so every 0x2A we emitted was silently unanswerable.
      uint8_t hmac[HMAC_SIZE];
      if (!crypto::create_hmac(&command, 1, nonce, system_key, hmac))
        return false;
      uint8_t payload_buf[HMAC_SIZE * 2];
      memcpy(payload_buf, nonce, HMAC_SIZE);
      memcpy(payload_buf + HMAC_SIZE, hmac, HMAC_SIZE);
      return set_cmd(f, CMD_DISCOVER_SPE_REQ, payload_buf, sizeof(payload_buf));
    }

    case CMD_DISCOVER_ALT_REQ: {
      // 0x2E may carry an optional single-byte payload (e.g., 0x00) or be sent with no payload.
      if (payload_enabled)
        return set_cmd(f, CMD_DISCOVER_ALT_REQ, &payload, 1);
      return set_cmd(f, CMD_DISCOVER_ALT_REQ);
    }

    default:
      return false;
  }
}

/// Build a discovery response (0x29) — device side, used only by the key-extraction responder.
/// See proto_commands.h for the full contract and the real-capture cross-check.
bool create_discover_resp(IoFrame &f, const uint8_t *own, const uint8_t *dst, DeviceType type, uint8_t subtype,
                          uint8_t manufacturer_id, uint8_t flags) {
  init_two_way(f, FramePart::SINGLE, own, dst, /*low_power=*/false);

  uint8_t payload[DISCOVERY_RESP_FULL_SIZE] = {0};
  encode_packed_device_type(type, subtype, payload[0], payload[1]);
  // Backbone address: the captured real Somfy 0x29 (see proto_commands.h doxygen) reports the
  // device's own node ID here, so we mirror that rather than inventing a separate address.
  memcpy(&payload[DISCOVERY_RESP_BACKBONE_OFFSET], own, NODE_ID_SIZE);
  payload[DISCOVERY_RESP_MANUFACTURER_OFFSET] = manufacturer_id;
  // See KEY_EXTRACTION_DISCOVER_RESP_FLAGS (proto_constants.h) and _TIMESTAMP above for the
  // derivation of these two values.
  payload[DISCOVERY_RESP_FLAGS_OFFSET] = flags;
  payload[DISCOVERY_RESP_TIMESTAMP_OFFSET] =
      static_cast<uint8_t>(KEY_EXTRACTION_DISCOVER_RESP_TIMESTAMP >> BITS_PER_BYTE);
  payload[DISCOVERY_RESP_TIMESTAMP_OFFSET + 1] =
      static_cast<uint8_t>(KEY_EXTRACTION_DISCOVER_RESP_TIMESTAMP & LOW_BYTE_MASK);
  return set_cmd(f, CMD_DISCOVER_RESP, payload, sizeof(payload));
}

/// Build a bare device→hub terminal acknowledgement: no payload, END set, START and LOW_POWER
/// clear. Shared by create_key_confirm() and create_discover_confirm_ack(), which are the same
/// frame shape and differ only in command byte — real captures of both
/// (tests/corpus/captures/pairing/somfy_izymo_dimmer_pairing_full_sx1276.yaml's 0x33 `88 00 …`,
/// velux_kux100_pairing_full.yaml's 0x2D `88 08 …`, and this project's own key-extraction
/// responder against a real hub in
/// tests/corpus/captures/pairing/velux_kig300_pairing_key_extraction_success.yaml, both 0x2D and
/// 0x33 as `88 00 …`) show a device closing its half of a two-frame handshake this way. LOW_POWER
/// stays clear because that bit describes the *target* of a controller-originated frame (see the
/// header's convention note); a device does not flag a frame it sends *to* the hub as low-power.
static bool create_device_terminal_ack(IoFrame &f, const uint8_t *own, const uint8_t *dst, uint8_t cmd) {
  init_two_way(f, FramePart::FINAL, own, dst, /*low_power=*/false);
  return set_cmd(f, cmd);
}

/// Build a key-confirm frame (0x33) — device side, used only by the key-extraction responder.
/// See proto_commands.h for the full contract and the real-capture cross-check.
bool create_key_confirm(IoFrame &f, const uint8_t *own, const uint8_t *dst) {
  return create_device_terminal_ack(f, own, dst, CMD_KEY_CONFIRM);
}

/// Build a bare controller→device start frame: no payload, START set, END clear, LOW_POWER and
/// ACK as the caller decides. Shared by create_discover_confirm() and create_key_init(), which are
/// the same frame shape and differ only in command byte and in which CTRL1 bits they pass — the
/// controller-side counterpart of create_device_terminal_ack() above.
static bool create_controller_start_frame(IoFrame &f, const uint8_t *own, const uint8_t *dst, uint8_t cmd,
                                          bool low_power, bool ack) {
  init_request(f, own, dst, low_power);
  // CTRL1_ACK is deliberately not a parameter of init_frame() itself — see that function's doc
  // for why it must never be set unconditionally. Scoped to the frame each caller builds, same
  // pattern as create_discovery_request()'s ack_capable.
  if (ack)
    f.ctrl1 |= CTRL1_ACK;
  return set_cmd(f, cmd);
}

/// Build a discovery-confirm request (0x2C) — controller side, sent directly to a
/// freshly-discovered device before the key exchange. See proto_commands.h for the full contract
/// and the real-capture cross-check.
bool create_discover_confirm(IoFrame &f, const uint8_t *own, const uint8_t *dst, bool low_power, bool ack) {
  return create_controller_start_frame(f, own, dst, CMD_DISCOVER_CONFIRM, low_power, ack);
}

/// Build a discovery-confirm acknowledgement (0x2D) — device side, used only by the
/// key-extraction responder. See proto_commands.h for the full contract.
bool create_discover_confirm_ack(IoFrame &f, const uint8_t *own, const uint8_t *dst) {
  return create_device_terminal_ack(f, own, dst, CMD_DISCOVER_CONFIRM_ACK);
}

/// Recover the system key from a CMD_KEY_TRANSFER payload. See proto_commands.h for the full
/// contract; this is the single place the IV-`data` convention (`{CMD_KEY_INIT}, len 1`) lives
/// for the decode direction, mirroring create_key_transfer()'s encode side below.
bool recover_system_key_from_transfer(const uint8_t transfer_payload[AES_KEY_SIZE], const uint8_t challenge[HMAC_SIZE],
                                      uint8_t out_key[AES_KEY_SIZE]) {
  const uint8_t key_init_cmd = CMD_KEY_INIT;
  return crypto::crypt_key(&key_init_cmd, 1, challenge, transfer_payload, out_key);
}

/// Build a key transfer request (0x38). See proto_commands.h for the frame shape.
bool create_launch_key_transfer(IoFrame &f, const uint8_t *own, const uint8_t *dst,
                                const uint8_t challenge[HMAC_SIZE]) {
  init_request(f, own, dst, /*low_power=*/false);
  f.ctrl1 |= CTRL1_PRIORITY;
  return set_cmd(f, CMD_LAUNCH_KEY_TRANSFER, challenge, HMAC_SIZE);
}

/// Copy a frame's command byte and payload into `out`: the bytes a challenge response (0x3D)
/// authenticates, and the IV data of a pulled key. Returns the length.
static uint8_t frame_transcript(const IoFrame &frame, uint8_t out[FRAME_MAX_SIZE]) {
  out[0] = frame.cmd;
  memcpy(out + 1, frame.data, frame.data_len);
  return frame.data_len + 1;
}

/// Recover a device's key from its answer to our 0x38. The IV `data` is the whole request,
/// `{CMD_LAUNCH_KEY_TRANSFER, r0..r5}` (7 bytes); a 0x31 has no payload, which is why the push
/// direction's IV is the command byte alone.
bool recover_key_from_pull(const IoFrame &request, const uint8_t transfer_payload[AES_KEY_SIZE],
                           uint8_t out_key[AES_KEY_SIZE]) {
  if (request.data_len < HMAC_SIZE)
    return false;
  uint8_t iv_data[FRAME_MAX_SIZE];
  const uint8_t len = frame_transcript(request, iv_data);
  return crypto::crypt_key(iv_data, len, request.data, transfer_payload, out_key);
}

/// Build a key-init request (0x31) to start the pairing key exchange with a discovered device.
bool create_key_init(IoFrame &f, const uint8_t *own, const uint8_t *dst) {
  // low_power=true, no ACK: the pairing key-init keeps the fixed `48 20` shape it was
  // hardware-validated at (ADR 0029's out-of-scope note).
  return create_controller_start_frame(f, own, dst, CMD_KEY_INIT, /*low_power=*/true, /*ack=*/false);
}

/// Build a key-transfer frame (0x32) containing the system key encrypted with the transfer key.
bool create_key_transfer(IoFrame &f, IoFrame &old_frame, const uint8_t *dst, const uint8_t *src,
                         const uint8_t key[AES_KEY_SIZE], const uint8_t challenge[HMAC_SIZE]) {
  // low_power=true: the pairing key-transfer keeps a fixed frame shape, hardware-validated as-is.
  // It is a non-start continuation frame and stays outside the per-device low_power rule (ADR 0029).
  init_two_way(f, FramePart::CONTINUATION, src, dst, /*low_power=*/true);
  // The pairing capture we matched derives the IV from the previous command byte only. Treating
  // the key-init frame that narrowly keeps our key transfer aligned with real controllers.
  uint8_t enc_key[AES_KEY_SIZE];
  if (!crypto::crypt_key(&old_frame.cmd, 1, challenge, key, enc_key))
    return false;
  return set_cmd(f, CMD_KEY_TRANSFER, enc_key, AES_KEY_SIZE);
}

/// Build a challenge request (0x3C) with caller-chosen framing bits. Shared by the
/// controller-role and device-role builders below, which differ only in those bits.
static bool create_challenge_req_framed(IoFrame &f, const uint8_t *dst, const uint8_t *src,
                                        const uint8_t challenge[HMAC_SIZE], bool start, bool low_power) {
  init_two_way(f, start ? FramePart::START : FramePart::CONTINUATION, src, dst, low_power);
  return set_cmd(f, CMD_CHALLENGE_REQ, challenge, HMAC_SIZE);
}

/// Build a challenge request (0x3C) using a caller-supplied challenge. See proto_commands.h.
///
/// Framed exactly like the device-role builder below (`0E 00`, no START, no LOW_POWER) — matches
/// every 0x3C observed on air across multiple actuators and vendors. Kept as a separate entry
/// point from create_challenge_req_device_role() because the call sites and rationale differ
/// (inbound authentication vs the key-extraction responder). If devices ever stop answering our
/// challenges, START/LOW_POWER framing is the first thing to try restoring here.
bool create_challenge_req(IoFrame &f, const uint8_t *dst, const uint8_t *src, const uint8_t challenge[HMAC_SIZE]) {
  return create_challenge_req_framed(f, dst, src, challenge, /*start=*/false, /*low_power=*/false);
}

/// Build a challenge request (0x3C) containing 6 random bytes.
/// Used when WE need to authenticate an incoming request from a device.
bool create_challenge_req(IoFrame &f, const uint8_t *dst, const uint8_t *src) {
  uint8_t challenge[HMAC_SIZE];
  crypto::generate_challenge(challenge);
  return create_challenge_req(f, dst, src, challenge);
}

/// Build a device-role challenge request (0x3C) — device side, used only by the key-extraction
/// responder. See proto_commands.h for why the framing bits differ from the controller-role
/// builders above.
bool create_challenge_req_device_role(IoFrame &f, const uint8_t *dst, const uint8_t *src,
                                      const uint8_t challenge[HMAC_SIZE]) {
  return create_challenge_req_framed(f, dst, src, challenge, /*start=*/false, /*low_power=*/false);
}

/// Build a challenge response (0x3D) with caller-chosen framing bits. Shared by the
/// controller-role and device-role builders below, which differ only in those bits — see
/// create_challenge_req_framed() above for the identical pattern on the request side.
static bool create_challenge_resp_framed(IoFrame &f, const uint8_t *dst, const uint8_t *src,
                                         const uint8_t challenge[HMAC_SIZE], const IoFrame &origin, const uint8_t *key,
                                         bool end, bool low_power) {
  init_two_way(f, end ? FramePart::FINAL : FramePart::CONTINUATION, src, dst, low_power);
  uint8_t hmac[HMAC_SIZE];
  if (!challenge_resp_hmac(origin, challenge, key, hmac))
    return false;
  return set_cmd(f, CMD_CHALLENGE_RESP, hmac, HMAC_SIZE);
}

/// The 0x3D MAC for `origin`. The transcript is the challenged frame, not the 0x3D wrapper: using the
/// origin command byte and payload was one of the key interoperability findings.
bool challenge_resp_hmac(const IoFrame &origin, const uint8_t challenge[HMAC_SIZE], const uint8_t *key,
                         uint8_t hmac[HMAC_SIZE]) {
  uint8_t transcript[FRAME_MAX_SIZE];
  const uint8_t len = frame_transcript(origin, transcript);
  return crypto::create_hmac(transcript, len, challenge, key, hmac);
}

/// Check a device's 0x3D for `origin`, in constant time (crypto::verify_hmac()).
bool verify_challenge_resp(const IoFrame &origin, const uint8_t challenge[HMAC_SIZE], const uint8_t mac[HMAC_SIZE],
                           const uint8_t *key) {
  uint8_t transcript[FRAME_MAX_SIZE];
  const uint8_t len = frame_transcript(origin, transcript);
  return crypto::verify_hmac(transcript, len, mac, challenge, key);
}

/// Build a challenge response (0x3D) proving we know the system key.
/// The HMAC is computed over [original_command_id + original_data] using the challenge.
bool create_challenge_resp(IoFrame &f, const uint8_t *dst, const uint8_t *src, const uint8_t challenge[HMAC_SIZE],
                           const IoFrame &origin, const uint8_t *key) {
  return create_challenge_resp_framed(f, dst, src, challenge, origin, key, /*end=*/false, /*low_power=*/true);
}

/// Build an address response (0x37) — device side, used only by the key-extraction responder.
/// See proto_commands.h for the full contract, including why the payload (our own node ID, not a
/// separately-tracked backbone identity) is a known simplification rather than a confirmed match
/// to real-device behavior.
///
/// TODO(hardware-verify): ctrl1 is 0x00 here (no CTRL1_PRIORITY), matching every other device-role
/// builder in this file, but the one real capture of this command
/// (tests/corpus/captures/pairing/velux_kux100_pairing_full.yaml line 87) shows CTRL1_PRIORITY set on the
/// KLR200's 0x37. In that same capture the device also mirrors CTRL1_PRIORITY from whatever the
/// hub's preceding request set, and its 0x36 request is the one request in the whole exchange that
/// sets PRIORITY — but every other device-role builder here also emits ctrl1=0 against frames that
/// same capture shows with reserved/other bits set, and those builders are hardware-confirmed
/// working (issue #45's own captures), so this one bit's necessity is unproven rather than known
/// missing. Not mirroring the request's PRIORITY bit until a second real capture settles it either
/// way.
bool create_node_verify_resp_device_role(IoFrame &f, const uint8_t *own, const uint8_t *dst) {
  init_two_way(f, FramePart::CONTINUATION, own, dst, /*low_power=*/false);
  return set_cmd(f, CMD_NODE_VERIFY_RESP, own, NODE_ID_SIZE);
}

/// Build a device-role challenge response (0x3D) — device side, used only by the key-extraction
/// responder answering a hub-issued 0x3C challenging our own 0x37. See proto_commands.h for why
/// the framing bits differ from the controller-role builder above.
bool create_challenge_resp_device_role(IoFrame &f, const uint8_t *dst, const uint8_t *src,
                                       const uint8_t challenge[HMAC_SIZE], const IoFrame &origin, const uint8_t *key) {
  return create_challenge_resp_framed(f, dst, src, challenge, origin, key, /*end=*/true, /*low_power=*/false);
}

/// Build a status-update acknowledgment (0x72). Sent after authenticating a device's status update.
/// The response is sent on all 3 channels to ensure the device receives it.
bool create_status_update_resp(IoFrame &f, const uint8_t *own, const uint8_t *dst) {
  // end=true: final frame. low_power=true: this device-role response keeps a fixed shape,
  // hardware-validated as-is, and stays outside the per-device low_power rule (ADR 0029).
  init_two_way(f, FramePart::FINAL, own, dst, /*low_power=*/true);
  return set_cmd(f, CMD_STATUS_UPDATE_RESP, STATUS_UPDATE_ACK_PAYLOAD, sizeof(STATUS_UPDATE_ACK_PAYLOAD));
}

/// Build a set-config command (0x6F) to tell the device to automatically send status updates
/// when controlled by any remote (not just us). Not all devices support this.
bool create_set_config1(IoFrame &f, const uint8_t *own, const uint8_t *dst) {
  // low_power=true: this pairing phase-3 config write keeps the fixed `4D 20` CTRL bytes it was
  // hardware-validated at; the per-device low_power rule deliberately does not reach pairing
  // frames (ADR 0029). Its preamble is chosen by the pairing engine, not by this flag alone.
  init_request(f, own, dst, /*low_power=*/true);
  // Set-config payload matched from working controller captures.
  return set_cmd(f, CMD_SET_CONFIG1, SET_CONFIG1_STATUS_BROADCAST_PAYLOAD,
                 sizeof(SET_CONFIG1_STATUS_BROADCAST_PAYLOAD));
}

}  // namespace home_io_control
}  // namespace esphome
