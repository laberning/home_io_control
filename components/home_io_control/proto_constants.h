#pragma once

/// @file proto_constants.h
/// @brief IO-Homecontrol command IDs, result codes and protocol enumerations.
/// @ingroup hioc_protocol
///
/// Command bytes, CMD_ERROR_RESP result codes, wire position/status flags,
/// cryptographic constants, and the manufacturer/originator/ACEI/discovery
/// lookups. These describe *what* travels on the wire, independent of the
/// frame container (proto_frame.h) and the device model (proto_device_model.h).

#include "proto_sizes.h"
#include "proto_timing.h"
#include "proto_value_codecs.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <span>

namespace esphome {
namespace home_io_control {

// ============================================================================
// Command IDs
// ============================================================================

// Normal operation commands
static constexpr uint8_t CMD_EXECUTE = 0x00;        ///< Set position/open/close/stop — requires authentication
static constexpr uint8_t CMD_ACTIVATE_MODE = 0x01;  ///< Activate device mode (scene, ventilation) — requires auth
static constexpr uint8_t CMD_PRIVATE = 0x03;        ///< Get device status — no authentication needed
static constexpr uint8_t CMD_PRIVATE_RESP = 0x04;   ///< Response to 0x00 and 0x03 (contains position data)
static constexpr uint8_t CMD_SET_STORED_POSITION =
    0x0A;  ///< Writes the favorite position that POS_FAVORITE recalls, called "My" on a Somfy motor. Eight payload
           ///< bytes `<originator> <ACEI> D8 <modifier> <MP hi> <MP lo> 00 00`: CMD_EXECUTE's
           ///< stored-position selector, then the position to store. Requires authentication.
           ///< Answered with CMD_PRIVATE2_RESP (0x0D), decoded by decode_stored_position_reply(): its main
           ///< parameter is the one the request carried (`05 66 00 00 00` for a write of 0x6600), so only
           ///< a CMD_PRIVATE2 read says what the device kept, which it may round onto a grid of its own.
           ///< Built by create_set_stored_position(), confirmed on a mains Somfy RS100 IO, corpus
           ///< `somfy_rs100_exchange_set_favorite_position_sx1276`.
static constexpr uint8_t CMD_PRIVATE2 =
    0x0C;  ///< Reads the stored position that CMD_EXECUTE's POS_FAVORITE/POS_VENT_MODIFIER selector
           ///< recalls. The request carries that selector with the execution prefix stripped. Two
           ///< request shapes are captured (create_private2_read()) and are not interchangeable:
           ///< only the short one draws a position from every device tried. Sent by the `private2`
           ///< and `private2_short` diagnostic probes, which render the answer through
           ///< decode_stored_position_reply().
static constexpr uint8_t CMD_PRIVATE2_RESP =
    0x0D;  ///< Answers CMD_PRIVATE2 and CMD_SET_STORED_POSITION. Data `[status][MP hi][MP lo][FPI1]
           ///< [one 2-byte value per FPI1 bit][FPI2]`, see StoredPositionReply. Byte 0 splits like the first
           ///< byte of an error answer: result code in bits 7 to 3, execution state in bits 2 to 0. A Somfy
           ///< device's `05` is code 0, state 5 (done), and the `6D` that only answers without a position
           ///< carry is code 13 (RESULT_ALIAS_INCOHERENCE), state 5; a VELUX window answers the same codes
           ///< with state 0, `00` and `68` (corpus `velux_window_probe_metadata_replies`). The main parameter
           ///< is the stored position; POS_UNKNOWN (0xD4) in its high byte means none is stored. The short
           ///< read's `D8 <modifier> 00 00` comes back as `05 <MP hi> <MP lo> 00 00`; the long read's
           ///< `D4 00 80 D8 <modifier> 00` as `05 D4 00 80 <value> 00`, the position then a functional
           ///< parameter 1 value (corpus `multi_somfy_probe_private2_long_form`).

// Priority-level and private register commands
static constexpr uint8_t CMD_PRIORITY_LEVEL_REQ =
    0x19;  ///< Priority-level (lock) query, read as such: a one-byte priority level in; what a
           ///< CMD_PRIORITY_LEVEL_RESP carries is not known. io-homecontrol arbitrates control by
           ///< priority level (0-7), and protective functions such as wind protection hold an
           ///< actuator by locking it at a level. The only capture is
           ///< tests/corpus/captures/exchange/somfy_awning_exchange_priority_level_sx1276.yaml
           ///< (issue #27): a real Somfy TaHoma Switch sends 0x02 and then 0x04 to a Sunea io
           ///< screen it owns, ~212 ms apart. That level-by-level walk fits a lock query and fits
           ///< it better than the "inject sensor value" reading this opcode was once filed under.
           ///< Still a working interpretation. Two Somfy devices with no lock active (a Sunea
           ///< awning and an Izymo dimmer, corpus `somfy_awning_probe_priority_level_sx1262` and
           ///< `somfy_izymo_dimmer_probe_priority_level_sx1262`) answered every level tried (2 to 7
           ///< on the awning, 7 and 2 on the dimmer) with `FE 05` and no CMD_PRIORITY_LEVEL_RESP.
           ///< Two Somfy motors locked by their A/M switch on M answered level 7, the level they
           ///< refuse commands at, with a CMD_PRIORITY_LEVEL_RESP and level 2 with `FE 05`, and took
           ///< commands as before afterwards (PR #268). create_priority_level_request() builds it for
           ///< the `priority_level` diagnostic probe, and the hub sends it at level 7 to a cover with
           ///< `automation_lock: true` (ADR 0156). Nothing decodes the answer's data bytes.
static constexpr uint8_t CMD_PRIORITY_LEVEL_RESP =
    0x1A;  ///< Reply to CMD_PRIORITY_LEVEL_REQ from a device that holds a lock at the level asked:
           ///< two Somfy motors behind an A/M switch on M answered level 7 with it, three data
           ///< bytes each (PR #268). A device with no lock at that level answers with an error reply
           ///< instead. What the data bytes mean is not known; the `priority_level` probe reports
           ///< them raw and nothing decodes them. The hub reads only that the answer carries at least one
           ///< (decisions::priority_lock_answer()).

// Device identification
static constexpr uint8_t CMD_IDENTIFY = 0x1E;  ///< Device physical identification / jog — requires authentication

static constexpr uint8_t CMD_WRITE_PRIVATE = 0x20;      ///< Write private register (climate/heating devices)
static constexpr uint8_t CMD_WRITE_PRIVATE_ACK = 0x21;  ///< Acknowledgment to CMD_WRITE_PRIVATE

// Limitation read
static constexpr uint8_t CMD_LIMITATION_STATUS_REQ =
    0x25;  ///< Limitation read: asks a device for its resulting minimum or maximum position limit,
           ///< the value a protective function such as rain protection imposes (CMD_LIMITATION_STATUS_RESP).
           ///< Heard from a VELUX KLF 200 gateway to VELUX windows (issue #98) every five minutes,
           ///< minimum first, then maximum; its purpose follows the KLF 200 API specification v3.18,
           ///< section 10.5 (get limitation / limitation status). The three data bytes are assumed to be
           ///< `[selector] [parameter id] [00]` (see LimitationType); the layout is not yet confirmed
           ///< under an active limitation. Build it with create_limitation_status_read().
static constexpr uint8_t CMD_LIMITATION_STATUS_RESP =
    0x26;  ///< Reply to CMD_LIMITATION_STATUS_REQ. Five data bytes (seven for the remote's longer read, see
           ///< LimitationEntry), the five assumed to be
           ///< `[status] [value hi] [value lo] [originator] [time]` (ADR 0125);
           ///< decode_limitation_status() documents the layout. Captured: the unlimited case (0 % and 100 %) and a
           ///< rain-limited window (minimum 93 %, with originator and remaining time both 00).

// Discovery and pairing commands
static constexpr uint8_t CMD_DISCOVER_REQ = 0x28;   ///< Broadcast discovery request
static constexpr uint8_t CMD_DISCOVER_RESP = 0x29;  ///< Device responds with its ID and type
static constexpr uint8_t CMD_DISCOVER_SPE_REQ =
    0x2A;  ///< Broadcast roll-call answered by every device that already holds this controller's
           ///< system key, regardless of device type. A device that holds no key yet — one in
           ///< learning mode, mid-pairing — has nothing to authenticate the request against and
           ///< stays silent, so this enumerates already-managed devices and cannot discover new
           ///< ones. Do not offer it as a pairing-discovery command: it can only ever add replies
           ///< from devices already paired, never help reach an unpaired one.
           ///< The 12-byte payload authenticates itself in a single frame — 6 random challenge
           ///< bytes followed by a 6-byte HMAC over the command byte alone — instead of the usual
           ///< 0x3C/0x3D round trip, which is what lets it be broadcast;
           ///< create_discovery_request() (proto_commands.cpp) builds it to match. Real captured
           ///< bytes: tests/corpus/captures/pairing/velux_kux100_pairing_full.yaml (request shape, HMAC
           ///< recomputed under that installation's key before the capture was re-keyed) and
           ///< tests/corpus/captures/discovery/somfy_awning_discovery_spe_paired_rollcall.yaml plus
           ///< tests/corpus/captures/discovery/somfy_izymo_dimmer_discovery_spe_paired_rollcall.yaml (two awnings
           ///< and a dimmer answering one broadcast). No dispatch path consumes the reply yet;
           ///< classify_pairing_discovery_response() accepts only 0x29 and must not be extended to
           ///< accept 0x2B, because a roll-call reply from an already-paired device is not a
           ///< newly-discovered one and must never enter the pairing flow. See
           ///< CMD_DISCOVER_SPE_RESP.
static constexpr uint8_t CMD_DISCOVER_SPE_RESP =
    0x2B;  ///< Roll-call reply to CMD_DISCOVER_SPE_REQ, sent only by devices that already hold the
           ///< requesting controller's system key. The payload is the same DISCOVERY_RESP_FULL_SIZE
           ///< layout as a CMD_DISCOVER_RESP (0x29), so every DISCOVERY_RESP_*_OFFSET constant
           ///< below applies unchanged — packed type/subtype at data[0..1], backbone address at
           ///< DISCOVERY_RESP_BACKBONE_OFFSET, manufacturer at DISCOVERY_RESP_MANUFACTURER_OFFSET,
           ///< Multi Information Byte at DISCOVERY_RESP_FLAGS_OFFSET, timestamp at
           ///< DISCOVERY_RESP_TIMESTAMP_OFFSET — and PairingEngine::parse_device_from_discovery()
           ///< decodes a 0x2B correctly with no special-casing. Real captured replies (two awnings
           ///< and a dimmer) are in tests/corpus/captures/discovery/somfy_awning_discovery_spe_paired_rollcall.yaml
           ///< and tests/corpus/captures/discovery/somfy_izymo_dimmer_discovery_spe_paired_rollcall.yaml. The
           ///< timestamp is the field that advances between
           ///< successive replies from one device; it is not a response to the request's random
           ///< challenge, since that HMAC covers only the constant command byte. Treat a reply as
           ///< self-description, not proof of identity: nothing in it is bound to the request, so
           ///< report it, never act on it. No dispatch path consumes a 0x2B yet.
static constexpr uint8_t CMD_DISCOVER_CONFIRM = 0x2C;      ///< Confirm discovery to device
static constexpr uint8_t CMD_DISCOVER_CONFIRM_ACK = 0x2D;  ///< Device acknowledges confirmation
static constexpr uint8_t CMD_DISCOVER_ALT_REQ =
    0x2E;  ///< Alternate discovery. Broadcast (to 0x00003F) draws no response at all on every
           ///< device this project has real evidence for — a Somfy Izymo dimmer
           ///< (tests/corpus/captures/discovery/somfy_izymo_dimmer_discovery_alt_no_response.yaml) and a Velux
           ///< KLR200/KUX100 pair
           ///< (tests/corpus/captures/discovery/velux_kux100_discovery_alt_broadcast_no_response.yaml) both went
           ///< unanswered; the older "response is 0x29" guess never had real evidence and appears to have been wrong.
           ///< Directly *addressed* to a known device instead of broadcast, it does draw a
           ///< response, but a 0x3C/0x3D challenge-response followed by CMD_DISCOVER_ALT_RESP
           ///< (0x2F), not 0x29 — see
           ///< tests/corpus/captures/discovery/velux_kux100_discovery_alt_addressed_challenge_response.yaml.
static constexpr uint8_t CMD_DISCOVER_ALT_RESP =
    0x2F;  ///< Reply to an addressed (non-broadcast) CMD_DISCOVER_ALT_REQ, following a
           ///< 0x3C/0x3D challenge-response. See CMD_DISCOVER_ALT_REQ's comment and
           ///< tests/corpus/captures/discovery/velux_kux100_discovery_alt_addressed_challenge_response.yaml
           ///< — the only capture this project has of it. Not otherwise used anywhere in this
           ///< codebase (no dispatch logic added).
static constexpr uint8_t CMD_ONEWAY_ADD_CONTROLLER =
    0x30;  ///< 1W "add controller" — a 1W device broadcasts this while its key-copy gesture is
           ///< active, handing its network's wrapped system key to whichever controller is
           ///< listening. Its 20-byte declared payload is enc_key[16] + man_id[1] + data[1] +
           ///< sequence[2]; real remotes send it without a MAC (29 bytes). The published vector
           ///< adds a 6-byte MAC, which does not fit inside CTRL0's 5-bit length field together
           ///< with the payload (29 + 6 = 35, unrepresentable in 5 bits), so it rides after the
           ///< declared length, still under the CRC — see IoFrame::has_mac and
           ///< frame_carries_mac_trailer() (proto_frame.h). Reference:
           ///< tests/corpus/captures/enrollment/reference_1w_enrollment_add_controller_kat.yaml.
static constexpr uint8_t CMD_ONEWAY_REMOVE = 0x39;  ///< 1W "remove controller" (un-pair a 1W remote from a device);
                                                    ///< same payload shape as 0x2E.

// Key exchange commands (used during pairing)
static constexpr uint8_t CMD_KEY_INIT = 0x31;      ///< Initiate key transfer to device
static constexpr uint8_t CMD_KEY_TRANSFER = 0x32;  ///< Send encrypted system key to device
static constexpr uint8_t CMD_KEY_CONFIRM = 0x33;   ///< Device confirms key was received

// Node verification and device-initiated key exchange
static constexpr uint8_t CMD_NODE_VERIFY_REQ =
    0x36;  ///< Node verification request: a controller checks that a node belongs to its system.
           ///< The node answers with its address (CMD_NODE_VERIFY_RESP) and the controller then
           ///< challenges that answer, so only a node holding the system key passes. It is what
           ///< closes a key transfer (tests/corpus/captures/pairing/velux_kux100_pairing_full.yaml,
           ///< a Velux KLR200) and what a controller sends to nodes it already knows, with no
           ///< pairing in progress (a Velux KIG300 probing a Somfy dimmer in
           ///< tests/corpus/captures/probe/velux_kig300_probe_capability_burst.yaml; a KLR300
           ///< checking each node after a roll-call in
           ///< tests/corpus/captures/discovery/velux_klr300_discovery_rollcall_node_verification.yaml).
           ///< Answered by the key-extraction responder's create_node_verify_resp_device_role()
           ///< (handle_node_verify_req_() in key_extraction_responder.cpp).
static constexpr uint8_t CMD_NODE_VERIFY_RESP =
    0x37;  ///< Node verification response: the device returns its own 3-byte backbone address,
           ///< byte-identical to the one it reported at data[2..4]
           ///< (DISCOVERY_RESP_BACKBONE_OFFSET) of its CMD_DISCOVER_RESP earlier in the same
           ///< session — an independent confirmation of that offset. In
           ///< tests/corpus/captures/pairing/velux_kux100_pairing_full.yaml a Velux KLR200 closes
           ///< pairing with 0x36 and then challenges the 0x37 it gets back (see
           ///< CMD_CHALLENGE_REQ). Sent by create_node_verify_resp_device_role()
           ///< (proto_commands.h/.cpp), the key-extraction responder's answer to CMD_NODE_VERIFY_REQ.
static constexpr uint8_t CMD_LAUNCH_KEY_TRANSFER =
    0x38;  ///< Key transfer request ("pull"): a controller asks a device for its system key. Payload
           ///< is 6 random bytes; the device answers with a CMD_KEY_TRANSFER (0x32) holding its key
           ///< under the transfer key, the IV built from {0x38} and those 6 bytes. Sent only by
           ///< `pairing_key_transfer: pull` (create_launch_key_transfer()); not yet seen on air in
           ///< this project's corpus.

// Authentication commands (challenge-response for secured commands)
static constexpr uint8_t CMD_CHALLENGE_REQ =
    0x3C;  ///< 6-byte random challenge. Usually a device challenging a controller's command, but
           ///< the protocol is symmetric and controllers challenge devices too: in
           ///< tests/corpus/captures/pairing/velux_kux100_pairing_full.yaml a KLR200 issues 0x3C against
           ///< the device's own CMD_NODE_VERIFY_RESP. The key-extraction responder now answers exactly
           ///< that inbound direction (KeyExtractionResponder::handle_node_verify_challenge_() in
           ///< key_extraction_responder.cpp), so both directions are implemented, not just the outbound
           ///< one.
static constexpr uint8_t CMD_CHALLENGE_RESP =
    0x3D;  ///< HMAC proof answering a 0x3C. Whoever is challenged authenticates *its own*
           ///< preceding frame: the transcript is [cmd, data...] of the challenged party's last
           ///< frame (create_challenge_resp()), never the challenger's. That holds in both
           ///< directions — the device-side 0x3D in velux_kux100_pairing_full.yaml (over its own 0x37) was
           ///< recomputed under that installation's recovered key and confirmed before the
           ///< capture was re-keyed, so it is measured, not assumed by symmetry.

// Data transport block (0x46-0x4B)
static constexpr uint8_t CMD_TRANSFER_OPEN =
    0x46;  ///< Opens a read of one object: nine payload bytes `<originator> <class> 00 <id hi> <id lo>
           ///< <offset hi> <offset lo> 00 00` (offset 0 and length 0 ask for the whole object). A Somfy Izymo
           ///< answered it unauthenticated and challenged the block reads. Sent only by the `read_object`
           ///< diagnostic probe (ADR 0062) and the queued transfer reader (ADR 0099), and only for the objects and
           ///< offsets of TRANSFER_RECIPES; create_transfer_open() refuses every other. The sibling 0x48 opens a
           ///< write and is built only for an entry of TRANSFER_WRITE_ENTRIES (ADR 0152).
static constexpr uint8_t CMD_TRANSFER_OPEN_RESP =
    0x47;  ///< Answer to CMD_TRANSFER_OPEN: `<handle> <status> <length u16 BE>`. Status 0 = accepted,
           ///< 1 = adapted, anything else an error; length 0 means there is nothing to read.
static constexpr uint8_t CMD_TRANSFER_WRITE_OPEN =
    0x48;  ///< Opens a write of one entry of a device object: the nine payload bytes of CMD_TRANSFER_OPEN, with the
           ///< offset of the entry and the length of the value that will follow in the last two bytes. An Atlantic
           ///< Naia gas boiler took it unauthenticated, from the hub's own node ID, with originator
           ///< ORIGINATOR_USER_REMOTE (issue #281). Sent only by HeaterController::write_value() for an entry of
           ///< TRANSFER_WRITE_ENTRIES; create_transfer_write_open() refuses every other (ADR 0152).
static constexpr uint8_t CMD_TRANSFER_WRITE_OPEN_RESP =
    0x49;  ///< Answer to CMD_TRANSFER_WRITE_OPEN: `<handle> <status> <length u16 BE>`, the layout of
           ///< CMD_TRANSFER_OPEN_RESP. Status 0 = accepted, with the length of the value it takes. The boiler
           ///< refused the open of an entry it computes itself with status 4 (issue #281).
static constexpr uint8_t CMD_UNKNOWN4A_REQ =
    0x4A;  ///< Reads chunk `<handle><chunk u16>` of a buffer opened by CMD_TRANSFER_OPEN, counting down
           ///< from ceil(length/18) to 1, then `<handle> 00 00` closes it. Seen on air between two VELUX
           ///< KLR 200 controllers in a copy session. Sent by the `read_object` probe and the transfer reader
           ///< through create_transfer_read(), whose payload is exactly these three bytes. With data after
           ///< `<handle> 00 01` it is the data block of a write opened by CMD_TRANSFER_WRITE_OPEN, built only by
           ///< create_transfer_write_block() (ADR 0152).
static constexpr uint8_t CMD_UNKNOWN4A_RESP =
    0x4B;  ///< Echoes `<handle><chunk>` followed by up to 18 bytes of data (none in the close echo and in the
           ///< acknowledgement of a write block). Also
           ///< seen answering an ON_OFF_SWITCH-type device's traffic
           ///< (tests/corpus/captures/probe/velux_kig300_probe_capability_burst.yaml), where the `01 00 00`
           ///< payload has the shape of a close echo.

/// @name Objects the `read_object` probe can open (CMD_TRANSFER_OPEN)
/// Object class 0 ids. Allowlisted through TRANSFER_RECIPES: create_transfer_open() refuses every other id.
/// @{
/// The actuator capacity record a Somfy controller reads after pairing (protocol version 4 or higher).
/// \todo Byte layout unknown: it names the events the device can report, the sensor types it
/// carries and its radio channels. Read to learn it.
static constexpr uint16_t TRANSFER_OBJECT_ACTUATOR_CAPACITY = 0x8100;
/// The actuator state record read beside the capacity record. \todo Byte layout unknown.
static constexpr uint16_t TRANSFER_OBJECT_ACTUATOR_STATE = 0x8103;
/// A 16-byte name record: on a Somfy Izymo dimmer `00` followed by the ASCII text "MODULE DIMMER" and
/// zero padding, read behind an authenticated block read. Whether it always equals the CMD_GET_NAME text
/// is not established. It is the object that shows the open/read/close flow works on a device before the
/// two records above are read.
static constexpr uint16_t TRANSFER_OBJECT_NAME = 0x8003;
/// Two further class-0 records beside the name record. A Somfy Izymo dimmer returned the same bytes
/// from them as from CMD_GET_INFO1 (0x8001, 14 bytes) and CMD_GET_INFO2 (0x8002, 16 bytes), so they
/// are the object-transport form of those two answers.
/// @{
static constexpr uint16_t TRANSFER_OBJECT_GENERAL_INFO1 = 0x8001;
static constexpr uint16_t TRANSFER_OBJECT_GENERAL_INFO2 = 0x8002;
/// @}
/// @}

/// @name Data transport payload layout (CMD_TRANSFER_OPEN .. CMD_UNKNOWN4A_RESP)
/// @{
static constexpr uint8_t TRANSFER_OPEN_DATA_SIZE = 9;       ///< CMD_TRANSFER_OPEN payload bytes.
static constexpr uint8_t TRANSFER_OBJECT_CLASS_DEVICE = 0;  ///< Object class of the TRANSFER_OBJECT_* ids.
/// Object class of the Somfy manufacturer objects in TRANSFER_PROBE_STEPS.
/// \todo No device has been captured answering an open of this class yet.
static constexpr uint8_t TRANSFER_OBJECT_CLASS_SOMFY = 2;
static constexpr uint8_t TRANSFER_OPEN_RESP_DATA_SIZE = 4;  ///< CMD_TRANSFER_OPEN_RESP payload bytes.
static constexpr uint8_t TRANSFER_READ_REQ_DATA_SIZE = 3;   ///< CMD_UNKNOWN4A_REQ payload bytes: handle + chunk.
/// Chunk number of the one data block of a write: the value of a data-object entry is a few bytes, so a write is a
/// single chunk.
static constexpr uint16_t TRANSFER_WRITE_CHUNK = 1;
static constexpr uint8_t TRANSFER_BLOCK_SIZE = 18;  ///< Data bytes per CMD_UNKNOWN4A_RESP; 18 fills a 32-byte frame.
static constexpr uint8_t TRANSFER_STATUS_ACCEPTED = 0;  ///< CMD_TRANSFER_OPEN_RESP status: request accepted.
static constexpr uint8_t TRANSFER_STATUS_ADAPTED = 1;   ///< CMD_TRANSFER_OPEN_RESP status: accepted with changes.
/// CMD_TRANSFER_OPEN_RESP status 3 with length 0: the device does not keep this object. A Somfy Izymo dimmer
/// refuses its objects 0 and 1 this way.
static constexpr uint8_t TRANSFER_STATUS_NO_SUCH_OBJECT = 3;
/// CMD_TRANSFER_OPEN_RESP status 7 with length 0: nothing to send for this object. An RS100 Solar io
/// answered its object 0x6105 this way twice, with no other transfer open, so it reads as an empty
/// object rather than a refusal (issue #156).
static constexpr uint8_t TRANSFER_STATUS_NOTHING_TO_READ = 7;
static constexpr uint16_t TRANSFER_CHUNK_CLOSE = 0;  ///< Chunk number of the closing CMD_UNKNOWN4A_REQ.
/// @}

/// @brief One object a CMD_TRANSFER_OPEN can name: its class byte and its 16-bit id.
struct TransferObject {
  uint8_t object_class{TRANSFER_OBJECT_CLASS_DEVICE};  ///< TRANSFER_OBJECT_CLASS_DEVICE or TRANSFER_OBJECT_CLASS_SOMFY.
  uint16_t id{0};                                      ///< Object id, sent big-endian.
};

/// @brief One open of a TransferRecipe: the object it names and whether the device is expected to answer it empty.
struct TransferOpenStep {
  TransferObject object{};   ///< The class and id this open names.
  bool expect_empty{false};  ///< True for an open that only prepares the next one: an empty answer, a refusal or
                             ///< silence moves on to the next step instead of ending the read.
};

/// @brief Longest object a one-step probe recipe reads: 24 blocks (432 bytes), the smallest whole-block cap that
/// covers the longest length a real device has announced (431 bytes, issue #156). A device announcing more is
/// closed again unread, so a misreading cannot turn into a long run of transmissions on the shared band. The cost:
/// on a low-power device a 14-block read took 16.4 s, so 24 blocks take about 28 s nominally and, with up to 3
/// tries per block, can pass 60 s.
static constexpr uint16_t TRANSFER_PROBE_MAX_BYTES = 24 * TRANSFER_BLOCK_SIZE;

/// @brief How one object is read: the opens that lead to its data, the offsets it may be opened at and its limits.
///
/// A recipe is the unit of the read allowlist: create_transfer_open() builds an open only for an object that a step
/// of some row of TRANSFER_RECIPES names, at an offset that row allows. A read names a recipe and one of its offsets.
struct TransferRecipe {
  /// The opens, in order. Every step but the last is tried only until one answers with data; the last decides the
  /// outcome. Never empty.
  std::span<const TransferOpenStep> opens;
  /// Offsets a read of this recipe may be opened at (payload bytes 5 and 6 of the open). Empty means offset 0 only.
  std::span<const uint16_t> offsets;
  uint16_t max_bytes{TRANSFER_PROBE_MAX_BYTES};  ///< Most bytes accepted; an object announced longer is closed unread.
  /// True when an open that comes back empty (status accepted or nothing to read, length 0) is tried once more from
  /// the first step, for a device that answers an open empty now and then.
  bool retry_empty_open{false};
  /// Pause before each open after the first, in milliseconds. Blocks and the close wait TRANSFER_STEP_GAP_MS.
  uint32_t open_gap_ms{TRANSFER_STEP_GAP_MS};
};

/// @brief True when a read of @p recipe may be opened at @p offset: any listed offset, or 0 when none is listed.
[[nodiscard]] constexpr bool transfer_recipe_allows_offset(const TransferRecipe &recipe, uint16_t offset) {
  if (recipe.offsets.empty())
    return offset == 0;
  return std::ranges::any_of(recipe.offsets, [offset](uint16_t allowed) { return allowed == offset; });
}

/// @brief The objects the `read_object` probe can open, one per probe index (ADR 0062).
///
/// Indexes 0 to 4 are the five named objects above. Indexes 5 to 9 are the other class-0 ids a Somfy
/// RS100 Solar io lists in its own capacity record (issue #156); they have not been read yet. Indexes
/// 10 to 29 are Somfy manufacturer objects to read on the same motor; a device that does not keep an
/// object refuses the open (status 3, length 0) and nothing more is sent. Every entry is a plain read
/// of a whole object. Appending keeps the existing indexes stable; never reorder.
/// \todo The layouts of entries 5 to 29 are unknown: read them to learn what they hold.
static constexpr TransferOpenStep TRANSFER_PROBE_STEPS[] = {
    // 0-4: the named class-0 objects.
    {{TRANSFER_OBJECT_CLASS_DEVICE, TRANSFER_OBJECT_ACTUATOR_CAPACITY}},
    {{TRANSFER_OBJECT_CLASS_DEVICE, TRANSFER_OBJECT_ACTUATOR_STATE}},
    {{TRANSFER_OBJECT_CLASS_DEVICE, TRANSFER_OBJECT_NAME}},
    {{TRANSFER_OBJECT_CLASS_DEVICE, TRANSFER_OBJECT_GENERAL_INFO1}},
    {{TRANSFER_OBJECT_CLASS_DEVICE, TRANSFER_OBJECT_GENERAL_INFO2}},
    // 5-9: further class-0 ids from the RS100 Solar's capacity record.
    {{TRANSFER_OBJECT_CLASS_DEVICE, 0x8000}},
    {{TRANSFER_OBJECT_CLASS_DEVICE, 0x8005}},
    {{TRANSFER_OBJECT_CLASS_DEVICE, 0x8102}},
    {{TRANSFER_OBJECT_CLASS_DEVICE, 0x8104}},
    {{TRANSFER_OBJECT_CLASS_DEVICE, 0xC001}},
    // 10-29: Somfy manufacturer objects.
    {{TRANSFER_OBJECT_CLASS_SOMFY, 0x6103}},
    {{TRANSFER_OBJECT_CLASS_SOMFY, 0x6104}},
    {{TRANSFER_OBJECT_CLASS_SOMFY, 0x6105}},
    {{TRANSFER_OBJECT_CLASS_SOMFY, 0xA601}},
    {{TRANSFER_OBJECT_CLASS_SOMFY, 0xA602}},
    {{TRANSFER_OBJECT_CLASS_SOMFY, 0xA603}},
    {{TRANSFER_OBJECT_CLASS_SOMFY, 0xA604}},
    {{TRANSFER_OBJECT_CLASS_SOMFY, 0xA606}},
    {{TRANSFER_OBJECT_CLASS_SOMFY, 0xA607}},
    {{TRANSFER_OBJECT_CLASS_SOMFY, 0xA609}},
    {{TRANSFER_OBJECT_CLASS_SOMFY, 0xA60B}},
    {{TRANSFER_OBJECT_CLASS_SOMFY, 0xA60D}},
    {{TRANSFER_OBJECT_CLASS_SOMFY, 0xA610}},
    {{TRANSFER_OBJECT_CLASS_SOMFY, 0xA611}},
    {{TRANSFER_OBJECT_CLASS_SOMFY, 0xA612}},
    {{TRANSFER_OBJECT_CLASS_SOMFY, 0xA613}},
    {{TRANSFER_OBJECT_CLASS_SOMFY, 0xA614}},
    {{TRANSFER_OBJECT_CLASS_SOMFY, 0xA615}},
    {{TRANSFER_OBJECT_CLASS_SOMFY, 0xA617}},
    {{TRANSFER_OBJECT_CLASS_SOMFY, 0xA618}},
};

/// Number of one-step recipes in TRANSFER_RECIPES that TRANSFER_PROBE_STEPS gives rise to.
static constexpr size_t TRANSFER_PROBE_RECIPE_COUNT = std::size(TRANSFER_PROBE_STEPS);

/// @name Atlantic heat pump and boiler data objects (node type 0x16, subtypes 1 and 2)
/// Seen on air between a TaHoma Switch and an Atlantic Alfea Duo Extensa A.I. (issue #244).
/// @{
/// Object class of these data objects. The TaHoma opens both objects below with this class.
static constexpr uint8_t TRANSFER_OBJECT_CLASS_ATLANTIC = 0x0C;
/// Opened first at every offset and answered empty (status accepted, length 0): 91 of the TaHoma's 96 captured
/// opens and every open of the hub's own. It only prepares the open of TRANSFER_OBJECT_ATLANTIC_DATA. What it is for
/// is unknown: the TaHoma sends it, so the recipe does too.
static constexpr uint16_t TRANSFER_OBJECT_ATLANTIC_PREPARE = 0x1001;
/// The appliance's entry table, opened at the offset of one entry; the answer is that entry, for example
/// `80 24 AC` (a marker byte, then 9388 kWh big-endian) at offset 0x0025.
static constexpr uint16_t TRANSFER_OBJECT_ATLANTIC_DATA = 0x1002;
/// @}

/// @brief The opens of an Atlantic entry read: the empty prepare open, then the data open (issue #244).
static constexpr TransferOpenStep TRANSFER_ATLANTIC_STEPS[] = {
    {{TRANSFER_OBJECT_CLASS_ATLANTIC, TRANSFER_OBJECT_ATLANTIC_PREPARE}, /*expect_empty=*/true},
    {{TRANSFER_OBJECT_CLASS_ATLANTIC, TRANSFER_OBJECT_ATLANTIC_DATA}},
};

/// @brief The offsets that an Atlantic heat pump's readings are read from, ascending.
/// Every offset a TaHoma Switch was captured reading from the heat pump (issue #244) is listed. 0x0023 is the heating
/// energy and 0x0025 the hot-water energy, in kWh. 0x00F1 and 0x018A, zone 1's target and room temperature, were not
/// captured as reads: the issue names 0x00F0 the active target of each zone and has the room thermostats write the
/// room temperature to 0x018A and 0x018B, and on the boiler 0x00F0 and 0x0189 are per-zone tables whose first entries
/// 0x00F1 and 0x018A it is read at (TRANSFER_BOILER_OFFSETS). Experimental on a heat pump.
static constexpr uint16_t TRANSFER_ATLANTIC_OFFSETS[] = {
    0x0001, 0x0002, 0x0003, 0x0004, 0x0006, 0x0007, 0x0008, 0x0019, 0x001D, 0x001F, 0x0020, 0x0021, 0x0023,
    0x0025, 0x0027, 0x002A, 0x002E, 0x0041, 0x0045, 0x005C, 0x0062, 0x0073, 0x0084, 0x0088, 0x0099, 0x00BD,
    0x00CE, 0x00F0, 0x00F1, 0x0104, 0x0108, 0x010A, 0x011B, 0x012B, 0x013C, 0x013D, 0x013E, 0x013F, 0x0140,
    0x0141, 0x0142, 0x0143, 0x0154, 0x0171, 0x0172, 0x0173, 0x0175, 0x0177, 0x0178, 0x0189, 0x018A, 0x019B,
    0x019F, 0x01A6, 0x01BB, 0x01CC, 0x01DD, 0x02D8, 0x02DA, 0x02DD, 0x03C2};

/// @brief The offsets that an Atlantic boiler's readings are read from, ascending.
/// The three set values of a zone (the heating mode 0x002F and the comfort and eco targets 0x0089 and 0x009A), the two
/// hot-water targets (0x0101 comfort, 0x0102 eco), the hot-water mode 0x005C, the boost 0x013D, heating on or off
/// 0x01BC and hot water on or off 0x01DD are the entries the hub also writes (TRANSFER_WRITE_ENTRIES).
static constexpr uint16_t TRANSFER_BOILER_OFFSETS[] = {0x002F, 0x005C, 0x0063, 0x0089, 0x009A, 0x00F1, 0x0101,
                                                       0x0102, 0x0104, 0x013D, 0x018A, 0x01BC, 0x01DD, 0x02DA};

/// @brief The offsets that an Atlantic boiler's gas consumption counters are read from, ascending.
static constexpr uint16_t TRANSFER_BOILER_ENERGY_OFFSETS[] = {0x0022, 0x0024, 0x0026};

/// Row of TRANSFER_RECIPES that reads an Atlantic heat pump entry; also its `read_object` probe index.
static constexpr uint8_t TRANSFER_RECIPE_ATLANTIC_HEAT_PUMP = TRANSFER_PROBE_RECIPE_COUNT;
/// Row of TRANSFER_RECIPES that reads an Atlantic boiler entry; also its `read_object` probe index.
static constexpr uint8_t TRANSFER_RECIPE_ATLANTIC_BOILER = TRANSFER_PROBE_RECIPE_COUNT + 1;
/// Row of TRANSFER_RECIPES that reads an Atlantic boiler gas counter entry; also its `read_object` probe index.
static constexpr uint8_t TRANSFER_RECIPE_ATLANTIC_BOILER_ENERGY = TRANSFER_PROBE_RECIPE_COUNT + 2;

namespace transfer_detail {
/// One recipe per step of @p steps: that single open, offset 0, the probe's size cap, no retry.
template<size_t N> consteval std::array<TransferRecipe, N> one_step_recipes(const TransferOpenStep (&steps)[N]) {
  std::array<TransferRecipe, N> recipes{};
  for (size_t i = 0; i < N; i++)
    recipes[i].opens = std::span<const TransferOpenStep>(&steps[i], 1);
  return recipes;
}

/// The probe rows of @p steps, in order, followed by @p appended.
template<size_t N, size_t M>
consteval std::array<TransferRecipe, N + M> probe_rows_then(const TransferOpenStep (&steps)[N],
                                                            const std::array<TransferRecipe, M> &appended) {
  std::array<TransferRecipe, N + M> recipes{};
  const std::array<TransferRecipe, N> probe = one_step_recipes(steps);
  for (size_t i = 0; i < N; i++)
    recipes[i] = probe[i];
  for (size_t i = 0; i < M; i++)
    recipes[N + i] = appended[i];
  return recipes;
}
}  // namespace transfer_detail

/// @brief The recipes for scheduled reads, appended behind the probe rows; append only, never reorder.
static constexpr std::array<TransferRecipe, 3> TRANSFER_APPENDED_RECIPES = {{
    // Row TRANSFER_RECIPE_ATLANTIC_HEAT_PUMP: one entry, 3 bytes in the captures, so a single block is enough.
    // About one in three of the TaHoma's data opens carried no data (94 of 249) on the capturing installation, so
    // an empty answer is tried once more from the prepare open.
    {.opens = TRANSFER_ATLANTIC_STEPS,
     .offsets = TRANSFER_ATLANTIC_OFFSETS,
     .max_bytes = TRANSFER_BLOCK_SIZE,
     .retry_empty_open = true},
    // Row TRANSFER_RECIPE_ATLANTIC_BOILER: the appliance answers a data open sent less than 400 ms after the prepare
    // open with a length of 0xFFFF, which TRANSFER_STEP_GAP_MS (650 ms) avoids. The Atlantic rows name the same
    // objects, so create_transfer_open() accepts any of their offsets on both appliances.
    {.opens = TRANSFER_ATLANTIC_STEPS,
     .offsets = TRANSFER_BOILER_OFFSETS,
     .max_bytes = TRANSFER_BLOCK_SIZE,
     .retry_empty_open = true},
    // Row TRANSFER_RECIPE_ATLANTIC_BOILER_ENERGY: the appliance needs about 2 s after the prepare open before a gas
    // counter entry is ready.
    {.opens = TRANSFER_ATLANTIC_STEPS,
     .offsets = TRANSFER_BOILER_ENERGY_OFFSETS,
     .max_bytes = TRANSFER_BLOCK_SIZE,
     .retry_empty_open = true,
     .open_gap_ms = TRANSFER_BOILER_COUNTER_OPEN_GAP_MS},
}};

/// @brief Every recipe a transfer read can follow, and the read allowlist (ADR 0062, ADR 0099).
///
/// The first TRANSFER_PROBE_RECIPE_COUNT rows are the `read_object` probe's objects as one-step recipes at offset
/// 0, in probe-index order. Recipes for scheduled reads are appended behind them (TRANSFER_APPENDED_RECIPES); the
/// probe index is the row. create_transfer_open() refuses any class, id and offset that no row names.
static constexpr std::array<TransferRecipe, TRANSFER_PROBE_RECIPE_COUNT + TRANSFER_APPENDED_RECIPES.size()>
    TRANSFER_RECIPES = transfer_detail::probe_rows_then(TRANSFER_PROBE_STEPS, TRANSFER_APPENDED_RECIPES);
static_assert(TRANSFER_RECIPES.size() > TRANSFER_RECIPE_ATLANTIC_BOILER_ENERGY);

// === The write table (ADR 0152) ===

/// The object an Atlantic appliance takes a write at: the object a read opens empty first
/// (TRANSFER_OBJECT_ATLANTIC_PREPARE). A write is one open of it at the entry's offset, with originator
/// ORIGINATOR_USER_REMOTE (issue #281).
static constexpr uint16_t TRANSFER_OBJECT_ATLANTIC_WRITE = TRANSFER_OBJECT_ATLANTIC_PREPARE;

/// @brief The offset of an entry of a zone: the entry of zone 1 is at @p zone_one_offset, each further zone one offset
/// on.
/// @details An Atlantic boiler keeps the heating mode, the comfort target and the eco target of its zones side by side:
///          zone 1 at 0x002F, 0x0089 and 0x009A, zone 2 at 0x0030, 0x008A and 0x009B (issue #281). Only zone 1 has been
///          written on a boiler, so only zone 1 is in TRANSFER_WRITE_ENTRIES; a further zone is one more row built with
///          this helper.
/// @param zone_one_offset Offset of the entry of zone 1.
/// @param zone The zone, from 1.
/// @return The offset of the entry of that zone.
[[nodiscard]] constexpr uint16_t transfer_zone_offset(uint16_t zone_one_offset, uint8_t zone) {
  return static_cast<uint16_t>(zone_one_offset + zone - 1);
}

/// @brief One entry of a device's data object that the hub may write: where it is, how long its value is and what
/// values it takes.
///
/// A row of TRANSFER_WRITE_ENTRIES is the unit of the write allowlist, as a TransferRecipe is the read allowlist:
/// create_transfer_write_open() and create_transfer_write_block() build a request only for an entry equal to a row of
/// the table. `form` is the entry's value as a write sends it (no marker byte, unlike a read), and its range is the
/// range a value must meet to be sent: a product fact of the device kind that carries the row.
struct TransferWriteEntry {
  TransferObject object{};      ///< The object a write of the entry opens.
  uint16_t offset{0};           ///< Offset of the entry in the object, sent big-endian.
  uint8_t length{0};            ///< Bytes of the value, the length the open announces and the block carries.
  ValueForm form{};             ///< Codec and range of the value; its encoded length is `length`.
  bool read_back_twice{false};  ///< After a write, the first read of the entry is discarded and read again.
};

/// @brief Do two entries describe the same write: object, offset, length and the form's codec, bound and range?
[[nodiscard]] constexpr bool same_transfer_write_entry(const TransferWriteEntry &a, const TransferWriteEntry &b) {
  const bool same_range = a.form.write_range.has_value() == b.form.write_range.has_value() &&
                          (!a.form.write_range || (a.form.write_range->min == b.form.write_range->min &&
                                                   a.form.write_range->max == b.form.write_range->max));
  return a.object.object_class == b.object.object_class && a.object.id == b.object.id && a.offset == b.offset &&
         a.length == b.length && a.form.codec == b.form.codec && a.form.max_value == b.form.max_value && same_range;
}

/// The heating targets of a boiler zone, in degrees: the comfort and eco targets a write may set and the range a
/// heating target in force is read within (a boiler reports 0.0 while its heating is stopped, which is no target). The
/// boiler keeps its own limits in two entries (5.0 and 35.0 on the reporter's boiler, issue #281); the hub does not
/// read them.
/// @{
static constexpr float BOILER_HEATING_TARGET_MIN_C = 5.0F;
static constexpr float BOILER_HEATING_TARGET_MAX_C = 35.0F;
/// @}
/// The hot-water targets a boiler takes, in whole degrees: the range of its panel (issue #281). The boiler ignores a
/// write outside it without an error.
/// @{
static constexpr float BOILER_HOT_WATER_TARGET_MIN_C = 30.0F;
static constexpr float BOILER_HOT_WATER_TARGET_MAX_C = 65.0F;
/// @}
/// Highest heating mode a boiler zone takes: 7, stop. 1 comfort, 2 eco, 3 internal scheduling and 7 stop were written
/// and read back from the hub (issue #281); the mode row names the four values it offers.
static constexpr uint16_t BOILER_HEATING_MODE_MAX = 7;
/// Highest hot-water mode that a boiler takes: 7, eco. The mode row names the four values it offers.
static constexpr uint16_t BOILER_HOT_WATER_MODE_MAX = 7;

/// The entries of an Atlantic boiler (node type 0x16, subtype 2) that the hub writes, one named row each.
/// Every entry was written from the hub and read back on one Atlantic Naia (issue #281).
/// Three of the hub's writes are in the corpus with their read-backs: the heating mode
/// (`atlantic_naia_exchange_write_heating_mode_sx1276`), heating on (`atlantic_naia_exchange_write_heating_sx1276`) and
/// hot water off (`atlantic_naia_exchange_write_hot_water_sx1276`).
/// \todo Confirm on a second model.
/// @{
static constexpr TransferWriteEntry TRANSFER_WRITE_BOILER_HEATING_MODE = {
    .object = {TRANSFER_OBJECT_CLASS_ATLANTIC, TRANSFER_OBJECT_ATLANTIC_WRITE},
    .offset = transfer_zone_offset(0x002F, 1),
    .length = 1,
    .form = {.codec = ValueCodec::BOUNDED_BYTE,
             .max_value = BOILER_HEATING_MODE_MAX,
             .write_range = ValueRange{1.0F, static_cast<float>(BOILER_HEATING_MODE_MAX)}},
    .read_back_twice = true};
static constexpr TransferWriteEntry TRANSFER_WRITE_BOILER_COMFORT_TARGET = {
    .object = {TRANSFER_OBJECT_CLASS_ATLANTIC, TRANSFER_OBJECT_ATLANTIC_WRITE},
    .offset = transfer_zone_offset(0x0089, 1),
    .length = 2,
    .form = {.codec = ValueCodec::TENTHS_S16_BE,
             .write_range = ValueRange{BOILER_HEATING_TARGET_MIN_C, BOILER_HEATING_TARGET_MAX_C}},
    .read_back_twice = true};
static constexpr TransferWriteEntry TRANSFER_WRITE_BOILER_ECO_TARGET = {
    .object = {TRANSFER_OBJECT_CLASS_ATLANTIC, TRANSFER_OBJECT_ATLANTIC_WRITE},
    .offset = transfer_zone_offset(0x009A, 1),
    .length = 2,
    .form = {.codec = ValueCodec::TENTHS_S16_BE,
             .write_range = ValueRange{BOILER_HEATING_TARGET_MIN_C, BOILER_HEATING_TARGET_MAX_C}},
    .read_back_twice = true};
static constexpr TransferWriteEntry TRANSFER_WRITE_BOILER_HOT_WATER_COMFORT_TARGET = {
    .object = {TRANSFER_OBJECT_CLASS_ATLANTIC, TRANSFER_OBJECT_ATLANTIC_WRITE},
    .offset = 0x0101,
    .length = 1,
    .form = {.codec = ValueCodec::BOUNDED_BYTE,
             .max_value = VALUE_BYTE_MAX,
             .write_range = ValueRange{BOILER_HOT_WATER_TARGET_MIN_C, BOILER_HOT_WATER_TARGET_MAX_C}},
    .read_back_twice = true};
static constexpr TransferWriteEntry TRANSFER_WRITE_BOILER_HOT_WATER_ECO_TARGET = {
    .object = {TRANSFER_OBJECT_CLASS_ATLANTIC, TRANSFER_OBJECT_ATLANTIC_WRITE},
    .offset = 0x0102,
    .length = 1,
    .form = {.codec = ValueCodec::BOUNDED_BYTE,
             .max_value = VALUE_BYTE_MAX,
             .write_range = ValueRange{BOILER_HOT_WATER_TARGET_MIN_C, BOILER_HOT_WATER_TARGET_MAX_C}},
    .read_back_twice = true};
static constexpr TransferWriteEntry TRANSFER_WRITE_BOILER_HOT_WATER_MODE = {
    .object = {TRANSFER_OBJECT_CLASS_ATLANTIC, TRANSFER_OBJECT_ATLANTIC_WRITE},
    .offset = 0x005C,
    .length = 1,
    .form = {.codec = ValueCodec::BOUNDED_BYTE,
             .max_value = BOILER_HOT_WATER_MODE_MAX,
             .write_range = ValueRange{1.0F, static_cast<float>(BOILER_HOT_WATER_MODE_MAX)}},
    .read_back_twice = true};
static constexpr TransferWriteEntry TRANSFER_WRITE_BOILER_HOT_WATER = {
    .object = {TRANSFER_OBJECT_CLASS_ATLANTIC, TRANSFER_OBJECT_ATLANTIC_WRITE},
    .offset = 0x01DD,
    .length = 1,
    .form = {.codec = ValueCodec::BINARY},
    .read_back_twice = true};
static constexpr TransferWriteEntry TRANSFER_WRITE_BOILER_HOT_WATER_BOOST = {
    .object = {TRANSFER_OBJECT_CLASS_ATLANTIC, TRANSFER_OBJECT_ATLANTIC_WRITE},
    .offset = 0x013D,
    .length = 1,
    .form = {.codec = ValueCodec::BINARY},
    .read_back_twice = true};
static constexpr TransferWriteEntry TRANSFER_WRITE_BOILER_HEATING = {
    .object = {TRANSFER_OBJECT_CLASS_ATLANTIC, TRANSFER_OBJECT_ATLANTIC_WRITE},
    .offset = transfer_zone_offset(0x01BC, 1),
    .length = 1,
    .form = {.codec = ValueCodec::BINARY},
    .read_back_twice = true};
/// @}

/// @brief Every entry the hub may write: the write allowlist (ADR 0152), separate from the read recipes.
///
/// create_transfer_write_open() and create_transfer_write_block() build a request only for an entry equal to a row of
/// this table. Append a row and its write side; nothing else changes.
static constexpr std::array<TransferWriteEntry, 9> TRANSFER_WRITE_ENTRIES = {{
    TRANSFER_WRITE_BOILER_HEATING_MODE,
    TRANSFER_WRITE_BOILER_COMFORT_TARGET,
    TRANSFER_WRITE_BOILER_ECO_TARGET,
    TRANSFER_WRITE_BOILER_HOT_WATER_COMFORT_TARGET,
    TRANSFER_WRITE_BOILER_HOT_WATER_ECO_TARGET,
    TRANSFER_WRITE_BOILER_HOT_WATER_MODE,
    TRANSFER_WRITE_BOILER_HOT_WATER,
    TRANSFER_WRITE_BOILER_HOT_WATER_BOOST,
    TRANSFER_WRITE_BOILER_HEATING,
}};

// Device info commands
static constexpr uint8_t CMD_GET_NAME = 0x50;       ///< Request device name
static constexpr uint8_t CMD_GET_NAME_RESP = 0x51;  ///< Device name response
static constexpr uint8_t CMD_SET_NAME = 0x52;       ///< Set device name (authenticated)
static constexpr uint8_t CMD_SET_NAME_RESP = 0x53;  ///< Device-name write response
static constexpr uint8_t CMD_GET_INFO1 =
    0x54;  ///< Request device general info 1. Sent by the `get_info1` diagnostic probe
           ///< (docs/diagnostic-probes.md, ADR 0024); field-observed on air from a real hub.
static constexpr uint8_t CMD_GET_INFO1_RESP =
    0x55;  ///< Device general info 1 response. One capture in the corpus
           ///< (tests/corpus/captures/probe/velux_window_probe_metadata_replies.yaml);
           ///< nothing decodes it. Accepted by the soft-PHY so a probe reply is
           ///< not dropped as an unknown command.
static constexpr uint8_t CMD_GET_INFO2 = 0x56;       ///< Request device type/model info. The only thing that sends
                                                     ///< it is the `get_info2` diagnostic probe; the corpus has no
                                                     ///< fixture for the request itself -- every 0x57 capture on
                                                     ///< hand is a reply to someone else's request. Closing this
                                                     ///< needs a fresh device-add on owned hardware, ingested with
                                                     ///< `--rekey` (tests/corpus/README.md).
static constexpr uint8_t CMD_GET_INFO2_RESP = 0x57;  ///< Device type/model response
static constexpr uint8_t CMD_GET_GENERAL_INFO3 =
    0x58;  ///< Observed on the wire (tests/corpus/captures/probe/velux_kig300_probe_capability_burst.yaml)
           ///< with no payload. Content undecoded. Not sent or handled anywhere in this codebase.
static constexpr uint8_t CMD_GET_GENERAL_INFO3_RESP =
    0x59;  ///< Never captured on our own wire. This constant exists so a received 0x59 frame
           ///< renders by name instead of as UNKNOWN_CMD. Not sent or handled anywhere in this
           ///< codebase.

// Configuration and status update commands
static constexpr uint8_t CMD_SET_CONFIG1 = 0x6F;  ///< Configure device to auto-send status updates
static constexpr uint8_t CMD_SET_CONFIG1_RESP =
    0x70;  ///< Config response; meaning undecoded, never captured. Never applied to device state:
           ///< the device-event recorder (IOHomeControlComponent::record_device_event_()) logs it raw.
           ///< Logged under the name SET_CONFIG1_RESP whatever it carries.
static constexpr uint8_t CMD_SUBSCRIBE_EVENT =
    0x73;  ///< Subscribe a device to one event: payload `<action> <event hi> <event lo>`, action
           ///< EVENT_SUBSCRIPTION_SUBSCRIBE or EVENT_SUBSCRIPTION_UNSUBSCRIBE. Sent by the
           ///< `subscribe_event` / `unsubscribe_event` diagnostic probes (docs/diagnostic-probes.md,
           ///< ADR 0060) and by the opt-in sun level and battery level polls (ADR 0064), which read
           ///< the answer. An RS100 Solar io answered a subscription to EVENT_LOCAL_SENSOR with a
           ///< CMD_STATUS_UPDATE carrying that event
           ///< (tests/corpus/captures/probe/somfy_rs100_probe_subscribe_event_sx1262.yaml).
/// Device status update, sent by the device on its own (authenticated, acknowledged with
/// CMD_STATUS_UPDATE_RESP) or as the answer to a CMD_SUBSCRIBE_EVENT. The payload is a flags byte,
/// a status byte (battery in STATUS_BATTERY_MASK), a big-endian event id, the length of the event
/// data, then the event data: see decode_status_update_event(). Position updates carry
/// EVENT_STATUS_CHANGE.
static constexpr uint8_t CMD_STATUS_UPDATE = 0x71;
static constexpr uint8_t CMD_STATUS_UPDATE_RESP = 0x72;  ///< Acknowledge status update

/// @name Subscription action (first CMD_SUBSCRIBE_EVENT payload byte)
/// @{
static constexpr uint8_t EVENT_SUBSCRIPTION_SUBSCRIBE = 0x01;  ///< Ask the device to report the event.
/// Ask the device to stop reporting the event. \todo A guess from the frame's shape: no device has
/// been seen to act on it. Kept only to test whether a subscription can be undone.
static constexpr uint8_t EVENT_SUBSCRIPTION_UNSUBSCRIBE = 0x00;
/// @}
/// CMD_SUBSCRIBE_EVENT payload size: the action byte and the big-endian event id.
static constexpr uint8_t SUBSCRIBE_EVENT_DATA_SIZE = 3;

/// The event a position-bearing CMD_STATUS_UPDATE carries (every captured one, e.g.
/// tests/corpus/captures/statuspoll/somfy_rs100_statuspoll_kig300_sx1276.yaml). The same two bytes
/// follow the first byte of the CMD_SET_CONFIG1 payload the hub sends at the end of pairing.
/// A CMD_STATUS_UPDATE carrying any other event is a device event report, never a position update.
static constexpr uint16_t EVENT_STATUS_CHANGE = 0x100A;

/// @name Subscribable device events (CMD_SUBSCRIBE_EVENT payload)
/// The only two event ids the `subscribe_event` probe can send; create_subscribe_event() refuses every other id.
/// @{
/// A battery-powered device reports its charge level. An RS100 Solar io answered the subscription
/// with this event and one data byte, 100, while its status byte read full
/// (tests/corpus/captures/probe/somfy_rs100_probe_subscribe_event_battery_sx1262.yaml); see the
/// battery_level reading (proto_device_readings.h).
/// \todo Percent is a reading of that one value: no level below 100 has been captured.
static constexpr uint16_t EVENT_BATTERY_LEVEL_CHANGE = 0x2001;
/// A device reports a sensor built into it (sun, window, ...). An RS100 Solar io accepted the
/// subscription and answered with this event: first data byte LOCAL_SENSOR_TYPE_SUN, then a byte,
/// a big-endian 16-bit value and a byte; the value is 0 at night and rises with sun on the panel
/// (tests/corpus/captures/probe/somfy_rs100_probe_subscribe_event_sx1262.yaml and
/// somfy_rs100_probe_subscribe_event_daylight_sx1262.yaml); see the sun_level reading (proto_device_readings.h).
/// \todo The value's scale is an estimate (ADR 0088); the surrounding two bytes are undecoded.
static constexpr uint16_t EVENT_LOCAL_SENSOR = 0x2005;
/// @}

/// @name Event data of the subscribable events
/// Layouts captured from one RS100 Solar io (issue #156); a report of any other shape is not decoded.
/// @{
static constexpr uint8_t LOCAL_SENSOR_EVENT_DATA_LEN = 5;   ///< EVENT_LOCAL_SENSOR data: `06 xx <hi> <lo> yy`.
static constexpr uint8_t LOCAL_SENSOR_TYPE_SUN = 0x06;      ///< First EVENT_LOCAL_SENSOR data byte on every capture.
static constexpr uint8_t LOCAL_SENSOR_VALUE_OFFSET = 2;     ///< Offset of the big-endian value inside the event data.
static constexpr uint8_t BATTERY_LEVEL_EVENT_DATA_LEN = 1;  ///< EVENT_BATTERY_LEVEL_CHANGE data: one level byte.
static constexpr uint8_t BATTERY_LEVEL_MAX_PERCENT = 100;   ///< Highest level read as a percentage.
/// @}

/// Lux per step of the sun value a device reports (ADR 0088). The scale is an estimate drawn from the
/// data posted in issue #156 against common daylight figures, not a measured constant: in direct sun
/// the value read about 600 to 750, which at x100 is 60 000 to 75 000 lx, within the 50 000 to
/// 100 000 lx usually given for direct sunlight; on dull days the daily maximum was about 35 to 61,
/// which at x100 is 3 500 to 6 100 lx, within overcast daylight. 100 is a round factor that puts both
/// ends in their usual ranges. An outdoor light sensor near the panel read about 10 times the value,
/// so the two estimates disagree by a factor of ten. The sun_level reading stores the value in lux, this
/// factor applied when it is decoded (proto_device_readings.h).
/// \todo Confirm the scale with a lux meter reading next to the panel (issue #156).
static constexpr uint16_t SUN_VALUE_LUX_PER_STEP = 100;

static constexpr uint8_t CMD_SEND_RAW_MESSAGE =
    0xF0;  ///< Named "Send Raw Message" / "Find Hardware" — two candidate names, neither settled.
           ///< Never observed in our corpus or in any field log, and not sent or handled
           ///< anywhere in this codebase.
static constexpr uint8_t CMD_READ_GROUPS =
    0xF1;  ///< Named "Actuator: Read Groups" / "ActuatorAnyConfigIsLocal" (uncertain) / "Service
           ///< ACK" — three candidate names, one itself flagged uncertain. Never observed in our
           ///< corpus or in any field log, and not sent or handled anywhere in this codebase.
static constexpr uint8_t CMD_REBOOT =
    0xF2;  ///< Named "Reboot" / "Service Status" — two candidate names, one of them
           ///< destructive-sounding, on no field evidence at all. Never observed in our corpus or
           ///< in any field log, and not sent or handled anywhere in this codebase; treat the
           ///< "reboot" reading with particular caution — it is a guess.
static constexpr uint8_t CMD_SERVICE_STATUS_ACK = 0xF3;  ///< No description available at all for this opcode, not even
                                                         ///< a hedge. Never observed in our corpus or in any field log,
                                                         ///< and not sent or handled anywhere in this codebase.

static constexpr uint8_t CMD_ERROR_RESP = 0xFE;  ///< Error response to any command

// === CMD_ERROR_RESP result byte ===
//
// DATA[0] of a CMD_ERROR_RESP packs a result code into bits [7:3] and an execution state into
// bits [2:0]: byte = (code << 3) | state. Our captures fit this layout: every corpus 0xFE byte
// but one has state 0, a device answers a command it does not implement with 0x08 = code 1
// "command unknown" (tests/corpus/captures/probe/somfy_awning_probe_general_info3_lr1121.yaml,
// velux_window_probe_metadata_replies.yaml, velux_kig300_probe_capability_burst.yaml), and a
// priority lock comes back as 0x38 = code 7 (tests/corpus/captures/exchange/
// tilt_cover_exchange_priority_locked_error.yaml). The RESULT_* values below that are multiples
// of 8 (RESULT_COMMAND_UNKNOWN .. RESULT_ALREADY_CONFIGURED) are those codes already shifted into
// place. The run-status values with state bits set (0x01-0x24) and the limitation values
// (0xDF-0xEE) stay as a fallback. The byte 0x05 splits as code 0, state 5 (done): a Somfy awning answers an
// identify with it, and a Somfy awning and a Somfy dimmer, both holding the hub's key, answer a priority-level
// request with it at every level (tests/corpus/captures/identify/somfy_awning_identify_wrong_systemkey_sx1276.yaml,
// tests/corpus/captures/probe/somfy_awning_probe_priority_level_sx1262.yaml,
// tests/corpus/captures/probe/somfy_izymo_dimmer_probe_priority_level_sx1262.yaml). Each of these devices took
// authenticated commands with the hub's key in the same session, so the byte is no key error there; what code 0 with
// state done means to these devices is not known, so RESULT_CODE_0_STATE_DONE names the split and no more.
static constexpr uint8_t ERROR_RESP_CODE_SHIFT = 3;     ///< Result code sits in bits [7:3] of the 0xFE byte.
static constexpr uint8_t ERROR_RESP_STATE_MASK = 0x07;  ///< Execution state sits in bits [2:0] of the 0xFE byte.
static constexpr uint8_t ERROR_RESP_CODE_MAX = 0x11;    ///< Highest named result code (17, "already configured").

// Command-result / limitation codes carried in CMD_ERROR_RESP DATA[0].
static constexpr uint8_t RESULT_UNKNOWN_STATUS_REPLY = 0x00;        ///< Device returned an unknown status reply.
static constexpr uint8_t RESULT_COMMAND_COMPLETED_OK = 0x01;        ///< No errors detected.
static constexpr uint8_t RESULT_NO_CONTACT = 0x02;                  ///< No communication to node.
static constexpr uint8_t RESULT_MANUALLY_OPERATED = 0x03;           ///< Manually operated by a user.
static constexpr uint8_t RESULT_BLOCKED = 0x04;                     ///< Node blocked by an object.
static constexpr uint8_t RESULT_CODE_0_STATE_DONE = 0x05;           ///< Result code 0, execution state 5 (done).
static constexpr uint8_t RESULT_PRIORITY_LEVEL_LOCKED = 0x06;       ///< Node is locked on this priority level.
static constexpr uint8_t RESULT_REACHED_WRONG_POSITION = 0x07;      ///< Node stopped in another position than expected.
static constexpr uint8_t RESULT_NO_EXECUTION = 0x09;                ///< Node did not move.
static constexpr uint8_t RESULT_CALIBRATING = 0x0A;                 ///< Node is calibrating.
static constexpr uint8_t RESULT_POWER_CONSUMPTION_TOO_HIGH = 0x0B;  ///< Node power consumption is too high.
static constexpr uint8_t RESULT_POWER_CONSUMPTION_TOO_LOW = 0x0C;   ///< Node power consumption is too low.
static constexpr uint8_t RESULT_LOCK_POSITION_OPEN = 0x0D;          ///< Lock command failed because the door is open.
static constexpr uint8_t RESULT_MOTION_TIME_TOO_LONG = 0x0E;        ///< Target was not reached in time.
static constexpr uint8_t RESULT_THERMAL_PROTECTION = 0x0F;          ///< Node entered thermal protection mode.
static constexpr uint8_t RESULT_FILTER_MAINTENANCE_NEEDED = 0x11;   ///< Filter needs maintenance.
static constexpr uint8_t RESULT_BATTERY_LEVEL = 0x12;               ///< Battery level is low.
static constexpr uint8_t RESULT_TARGET_MODIFIED = 0x13;             ///< Node modified the requested target value.
static constexpr uint8_t RESULT_MODE_NOT_IMPLEMENTED = 0x14;        ///< Mode is not supported by the node.
static constexpr uint8_t RESULT_COMMAND_INCOMPATIBLE_TO_MOVEMENT = 0x15;  ///< Command cannot move the node that way.
static constexpr uint8_t RESULT_USER_ACTION = 0x16;                       ///< User action overrode the command.
static constexpr uint8_t RESULT_DEAD_BOLT_ERROR = 0x17;                   ///< Dead bolt error.
static constexpr uint8_t RESULT_WRONG_LOAD_CONNECTED = 0x19;              ///< Wrong load connected to node.
static constexpr uint8_t RESULT_COLOUR_NOT_REACHABLE = 0x1A;              ///< Requested colour not reachable.
static constexpr uint8_t RESULT_TARGET_NOT_REACHABLE = 0x1B;              ///< Requested target not reachable.
static constexpr uint8_t RESULT_BAD_INDEX_RECEIVED = 0x1C;                ///< Invalid index received.
static constexpr uint8_t RESULT_COMMAND_OVERRULED = 0x1D;                 ///< Command was overruled by a newer command.
static constexpr uint8_t RESULT_NODE_WAITING_FOR_POWER = 0x1E;            ///< Node is waiting for power.
static constexpr uint8_t RESULT_WRONG_POSITION = 0x21;                    ///< Node reports wrong position.
static constexpr uint8_t RESULT_LIMITS_NOT_SET = 0x22;                    ///< Device limits are not set.
static constexpr uint8_t RESULT_IP_NOT_SET = 0x23;                        ///< Intermediate position is not set.
static constexpr uint8_t RESULT_OUT_OF_RANGE = 0x24;                      ///< Requested value is out of range.
// Packed result codes (code << 3, state 0 = "non executing"); see the block comment above.
static constexpr uint8_t RESULT_COMMAND_UNKNOWN = 0x08;  ///< Code 1: the device does not offer this command in its
                                                         ///< current state or class.
static constexpr uint8_t RESULT_MODE_OR_STATE_UNKNOWN = 0x10;  ///< Code 2: mode or state number unknown.
static constexpr uint8_t RESULT_BAD_MAC = 0x18;                ///< Code 3: challenge answer (MAC) did not verify.
static constexpr uint8_t RESULT_SETUP_REQUIRED = 0x20;         ///< Code 4: the device needs setting up first.
static constexpr uint8_t RESULT_PARAMETER_UNKNOWN = 0x28;      ///< Code 5: parameter, alias, access method or scenario
                                                               ///< unknown. The Somfy Izymo answers our SetConfig1
                                                               ///< (0x6F) with it during pairing.
static constexpr uint8_t RESULT_ORIGINATOR_DISABLED = 0x30;    ///< Code 6: command originator disabled.
static constexpr uint8_t RESULT_PRIORITY_LOCKED = 0x38;        ///< Code 7: priority locked; the command's priority
                                                               ///< level is too low to run.
static constexpr uint8_t RESULT_PRIORITY_SERVICE_NOT_SUPPORTED = 0x40;   ///< Code 8: priority service not supported.
static constexpr uint8_t RESULT_PARAMETER_LIMITATION_ADJUSTMENT = 0x48;  ///< Code 9: parameter limitation adjustment.
static constexpr uint8_t RESULT_PARAMETER_INCOHERENCE_ADJUSTMENT =
    0x50;                                                    ///< Code 10: parameter incoherence adjustment.
static constexpr uint8_t RESULT_TOTAL_INCOHERENCE = 0x58;    ///< Code 11: the request does not fit what the device
                                                             ///< implements. Seen cross-vendor (Somfy Sunea awning +
                                                             ///< dimmer, Velux window) when a diagnostic probe walks
                                                             ///< past the last supported function index or block.
static constexpr uint8_t RESULT_SERVICE_FULL = 0x60;         ///< Code 12: service full.
static constexpr uint8_t RESULT_ALIAS_INCOHERENCE = 0x68;    ///< Code 13: alias incoherence.
static constexpr uint8_t RESULT_SESSION_INTERRUPTED = 0x70;  ///< Code 14: session interrupted.
static constexpr uint8_t RESULT_NOT_IMPLEMENTED = 0x78;      ///< Code 15: not implemented.
static constexpr uint8_t RESULT_COMMAND_REJECTED = 0x80;     ///< Code 16: command rejected. A Somfy Sunilus and a
                                                             ///< Somfy J406io answered a key transfer (0x32) with it.
static constexpr uint8_t RESULT_ALREADY_CONFIGURED = 0x88;   ///< Code 17: already configured.
static constexpr uint8_t RESULT_INFORMATION_CODE = 0xDF;     ///< Information-only code with unknown semantics.
static constexpr uint8_t RESULT_PARAMETER_LIMITED = 0xE0;    ///< Parameter limited by an unknown device.
static constexpr uint8_t RESULT_LIMITATION_BY_LOCAL_USER = 0xE1;      ///< Parameter limited by local button.
static constexpr uint8_t RESULT_LIMITATION_BY_USER = 0xE2;            ///< Parameter limited by a remote control.
static constexpr uint8_t RESULT_LIMITATION_BY_RAIN = 0xE3;            ///< Parameter limited by a rain sensor.
static constexpr uint8_t RESULT_LIMITATION_BY_TIMER = 0xE4;           ///< Parameter limited by a timer.
static constexpr uint8_t RESULT_LIMITATION_BY_SCD = 0xE5;             ///< Parameter limited by a security actuator.
static constexpr uint8_t RESULT_LIMITATION_BY_UPS = 0xE6;             ///< Parameter limited by a power supply.
static constexpr uint8_t RESULT_LIMITATION_BY_UNKNOWN_DEVICE = 0xE7;  ///< Parameter limited by an unknown device.
static constexpr uint8_t RESULT_LIMITATION_BY_SAAC = 0xEA;  ///< Parameter limited by a standalone automatic controller.
static constexpr uint8_t RESULT_LIMITATION_BY_WIND = 0xEB;  ///< Parameter limited by a wind sensor.
static constexpr uint8_t RESULT_LIMITATION_BY_MYSELF = 0xEC;           ///< Parameter limited by the node itself.
static constexpr uint8_t RESULT_LIMITATION_BY_AUTOMATIC_CYCLE = 0xED;  ///< Parameter limited by an automatic cycle.
static constexpr uint8_t RESULT_LIMITATION_BY_EMERGENCY = 0xEE;        ///< Parameter limited by an emergency.

/// @brief Is this result byte a refusal because the command's priority is too low? The packed form
/// (RESULT_PRIORITY_LOCKED, `FE 38`: what a Somfy motor behind a wired Smoove Uno io on M answered the hub's level-7
/// command with, tests/corpus/captures/exchange/somfy_smoove_am_exchange_priority_lock_sx1262.yaml) or the
/// run-status form (RESULT_PRIORITY_LEVEL_LOCKED). It does not say what holds the lock: an A/M switch, a wind or rain
/// sensor, or another controller.
/// @param result Byte 0 of a CMD_ERROR_RESP payload.
constexpr bool is_priority_lock_result(uint8_t result) {
  return result == RESULT_PRIORITY_LOCKED || result == RESULT_PRIORITY_LEVEL_LOCKED;
}

// ============================================================================
// Position and Status Wire Constants
// ============================================================================

/// Position values in the IO protocol.
/// Normal positions are 0-100 (0=fully open, 100=fully closed).
/// Special values above 100 are control commands encoded as the "main" parameter
/// byte in CMD_EXECUTE payloads. These are internal wire constants — callers should
/// prefer CoverCommand for type-safe command dispatch.
static constexpr uint8_t POS_STOP = 0xD2;      ///< Wire value: stop movement.
static constexpr uint8_t POS_UNKNOWN = 0xD4;   ///< Wire value: position unknown / keep current.
static constexpr uint8_t POS_FAVORITE = 0xD8;  ///< Wire value: move to favorite/"My" position.
/// In status responses, position is encoded as a 16-bit value where
/// 0x0000 = fully open (0%) and 0xC800 = fully closed (100%).
static constexpr uint16_t STATUS_POS_MAX = 0xC800;
/// 16-bit main parameter `D400` (POS_UNKNOWN in the high byte): keep the current value. Sent with a
/// functional parameter that carries the actual change (a heat pump's off, a water heater's operating mode).
static constexpr uint16_t MAIN_PARAMETER_KEEP = static_cast<uint16_t>(POS_UNKNOWN) << BITS_PER_BYTE;

/// Offset of the main position/command byte in a CMD_EXECUTE payload — after the originator (first
/// byte) and the ACEI (second byte). Holds a 0-100 position scale value or one of the POS_* codes.
static constexpr uint8_t EXECUTE_MAIN_BYTE_OFFSET = 2;

/// @brief Wire value for the secured target position command.
///
/// Moves the actuator to its pre-programmed secured/safety position from the
/// Execution Parameter Buffer. Typically sent by environmental sensors (wind, rain)
/// to retract an awning or close a shutter to a wind-safe state.
static constexpr uint8_t POS_SECURED_TARGET = 0xD1;

/// @brief The stored value `D1 00` that a CMD_SET_STORED_POSITION write takes in place of a position to clear the
/// favorite position.
///
/// A Somfy Sunea io awning acknowledged the write, answered a stored-position read with the same `D1 00`, and a
/// favorite EXECUTE then moved nothing, with the awning retracted and at 10 %
/// (`somfy_awning_exchange_clear_favorite_position_sx1262`,
/// `somfy_awning_probe_private2_short_favorite_after_clear_sx1262`,
/// `somfy_awning_exchange_favorite_cleared_at_0_percent_sx1262`,
/// `somfy_awning_exchange_favorite_cleared_at_10_percent_sx1262`). The high byte is the one POS_SECURED_TARGET names
/// in a CMD_EXECUTE; the captures show no more than that the two share it, so the value is not derived from it.
/// \todo Experimental on every device but that awning: no other motor is known to take or keep this value.
static constexpr uint16_t STORED_POSITION_CLEARED = 0xD100;

/// @brief Wire value for the default position command.
///
/// Moves the actuator to its factory or user-configured default position.
static constexpr uint8_t POS_DEFAULT = 0xD3;

/// @brief Ambiguous wire value used only for passive 1W-traffic intent decoding
/// (decode_1w_main_intent() / oneway_intent_to_target() in proto_codecs.cpp).
///
/// 0x64 (100) is simultaneously the ordinary doubled-position wire value for 50% and a value
/// some physical 1W remotes send for their "force open" button — the protocol has no dedicated
/// override code, so the two are indistinguishable on the wire. For passively decoding someone
/// else's remote traffic, "FORCE_OPEN" is the more useful diagnostic label (physical remotes
/// rarely send a numeric 50%). This is NOT used by any outbound builder in this codebase:
/// real-hardware testing confirmed that sending main=0x64 as an outbound 2W
/// CMD_EXECUTE command makes a real device move to 50% open, not bypass anything — see
/// create_force_open() in proto_commands.cpp for the actual (ACEI-priority-based) force-open
/// implementation.
static constexpr uint8_t POS_FORCE_OPEN = 0x64;

/// @brief Modifier byte for the ventilation command.
///
/// Both favorite and ventilation use POS_FAVORITE (0xD8) as the main parameter byte,
/// but ventilation sets the secondary byte (main[1]) to 0x03 while favorite leaves it 0x00.
static constexpr uint8_t POS_VENT_MODIFIER = 0x03;

/// @brief Modifier byte for the pedestrian-position command (POS_FAVORITE main byte, as for ventilation).
/// Sent by the Pedestrian Position button on gate openers.
/// \todo Confirm on a real gate opener that main=0xD8, modifier=0x07 opens it to a pedestrian position
///       (experimental).
static constexpr uint8_t POS_PEDESTRIAN_MODIFIER = 0x07;

/// @brief Modifier byte for the partial-position command (POS_FAVORITE main byte, as for ventilation).
/// Sent by the Partial Position button on garage openers, which run their stored partial position
/// (issue #163).
static constexpr uint8_t POS_PARTIAL_MODIFIER = 0x09;

/// @brief Scale factor between a 0-100 percent position and its CMD_EXECUTE main-byte wire value.
///
/// Percent 0-100 maps to wire 0-200 (wire = percent * POSITION_WIRE_SCALE), leaving 201-255 free
/// for the POS_* special codes above. Builders multiply by this to encode a position; decoders
/// divide by it to recover one — both directions belong on this one constant so they cannot
/// silently drift apart into two different bare "2"s.
static constexpr uint8_t POSITION_WIRE_SCALE = 2;
/// @brief Highest doubled-position wire value: 100% * POSITION_WIRE_SCALE. A main byte at or
/// below this is an ordinary position; above it, one of the POS_* special codes.
static constexpr uint8_t POSITION_WIRE_MAX = 200;
/// Highest percent position the IO scale takes, the fully-closed end.
static constexpr uint8_t POSITION_PERCENT_MAX = POSITION_WIRE_MAX / POSITION_WIRE_SCALE;

/// Status byte flags in CMD_PRIVATE_RESP and CMD_STATUS_UPDATE.
static constexpr uint8_t STATUS_STOPPED = 0x01;   ///< Byte 0 bit 0: device is not moving
static constexpr uint8_t STATUS_EXPECTED = 0x80;  ///< Byte 1 bit 7: device will send auto status update
/// Byte 1 bits 5-6: the device's coarse battery level (BatteryState). Every solar Somfy actuator
/// captured reports 3 here and every mains one 0 (tests/corpus/captures/statuspoll/
/// somfy_rs100_statuspoll_kig300_sx1276.yaml, somfy_oximo40_statuspoll_sx1262.yaml,
/// somfy_awning_statuspoll_success_sx1262.yaml).
static constexpr uint8_t STATUS_BATTERY_MASK = 0x60;
static constexpr uint8_t STATUS_BATTERY_SHIFT = 5;  ///< Right shift that brings STATUS_BATTERY_MASK down to 0-3.
static constexpr uint8_t STATUS_TILT_SELECTOR =
    0x20;  ///< Extended status payload marker for tilt-capable devices: FPI1 with bit 5 set = functional parameter
           ///< FP3 (FPI1 bit 7 = FP1 ... bit 0 = FP8). The actuator echoes FPI1/FPI2 in its ack (VELUX KLF 200 API
           ///< v3.18 §10.1.1.5). The 0x80 form of the extended 0x03 request selects FP1.

/// @brief CMD_PRIVATE (0x03) function ID for a position-status request — data[0] of the payload.
///
/// The only function ID this codebase has ever captured on its own wire: it is what
/// create_get_status() freezes create_private_function() at, and the default `function_id` of
/// create_get_status_extended(). Lives here rather than in proto_commands.cpp because that
/// default argument is spelled in proto_commands.h.
static constexpr uint8_t PRIVATE_GET_POSITION_STATUS = 0x03;

/// @name CMD_PRIVATE status read of the main parameter plus functional parameters (MP + FP1-FP7)
/// The payload create_status_mp_fp_read() sends is a replay of the status read a VELUX KLF 200
/// gateway sends to its devices (KLF 200 API specification v3.18 §10.3.1.4: status type 1 =
/// current position, FPI1 selecting FP1-FP7). The bytes are on-air evidence, not a decoded
/// request: the reply layout is not interpreted by this codebase.
/// @{
static constexpr uint8_t PRIVATE_STATUS_MP_FP = 0x01;     ///< CMD_PRIVATE function ID at data[0].
static constexpr uint8_t STATUS_MP_FP_FPI1_MASK = 0xFE;   ///< FPI1: FP1..FP7 requested (bit 7 = FP1 ... bit 1 = FP7).
static constexpr uint8_t STATUS_MP_FP_PARAM_TYPE = 0x01;  ///< Status type per requested parameter: current value.
static constexpr uint8_t STATUS_MP_FP_PARAM_COUNT =
    7;  ///< Largest selection seen on air (FP1-FP7), kept as a conservative cap across both bitmaps.
static constexpr uint8_t STATUS_MP_FP_FPI2 =
    0x00;  ///< FPI2: no FP9-FP16 requested (bit 7 = FP9 ... bit 0 = FP16 otherwise).
static constexpr uint8_t STATUS_MP_FP_MAIN_PARAMETER_OFFSET =
    2;  ///< Offset of the main parameter (MSB) in the data of the reply (CMD_PRIVATE_RESP): the target slot of a
        ///< cover's reply. The two bytes after it read `00 00` in the replies of a towel dryer and a water heater.
static constexpr uint8_t STATUS_MAIN_PARAMETER_SIZE = 2;  ///< Bytes of a main parameter in a status reply, MSB first.
static constexpr uint8_t STATUS_FPI1_ECHO_OFFSET =
    4;  ///< Offset of the FPI1 echo in the data of the reply (a status
        ///< read that asked for FP1-FP8 and FP9-FP16 echoes both bitmaps).
static constexpr uint8_t STATUS_FPI2_ECHO_OFFSET = 5;  ///< Offset of the FPI2 echo, the bitmap of FP9-FP16.
static constexpr uint8_t STATUS_FP_VALUES_OFFSET =
    6;                                              ///< Offset of the first functional parameter value: one
                                                    ///< value per bit of the echoes, FPI1's first, lowest number first.
static constexpr uint8_t STATUS_FP_VALUE_SIZE = 2;  ///< Bytes of an FP9-FP16 value in a status reply, MSB first.
/// @}

/// @brief Bit of functional parameter `fp` (1-16) in its bitmap: FPI1 holds FP1-FP8 and FPI2 FP9-FP16,
/// each with the lowest-numbered parameter in bit 7. One rule for EXECUTE and status bitmaps alike.
/// @param fp Functional parameter number, 1-16.
/// @return The single bit of `fp` in its bitmap.
constexpr uint8_t fp_bitmap_bit(uint8_t fp) {
  constexpr unsigned first_parameter_bit = 1U << (BITS_PER_BYTE - 1U);
  return static_cast<uint8_t>(first_parameter_bit >> ((fp - 1U) % BITS_PER_BYTE));
}

/// @name Answer to a stored-position read or write (CMD_PRIVATE2_RESP)
/// Layout of the data: `[status][MP hi][MP lo][FPI1][one 2-byte value per FPI1 bit, FP1 first][FPI2]`. Not the
/// layout of a status reply (CMD_PRIVATE_RESP), whose bitmaps sit further in.
/// @{
static constexpr size_t STORED_POSITION_REPLY_MAIN_PARAMETER_OFFSET = 1;  ///< Main parameter, MSB first.
static constexpr size_t STORED_POSITION_REPLY_FPI1_OFFSET = 3;            ///< Bitmap of the values that follow it.
static constexpr size_t STORED_POSITION_REPLY_VALUES_OFFSET = 4;          ///< First value, if FPI1 has a bit set.
static constexpr size_t STORED_POSITION_REPLY_MIN_SIZE = 5;               ///< Status, main parameter, FPI1, FPI2.
static constexpr size_t STORED_POSITION_REPLY_FP_COUNT = 8;               ///< Parameters FPI1 can announce (FP1-FP8).
/// @}

/// @name Limitation read (CMD_LIMITATION_STATUS_REQ / CMD_LIMITATION_STATUS_RESP)
/// The layout is a hypothesis built from frames a VELUX KLF 200 was heard sending (issue #98) and
/// the KLF 200 API specification v3.18, section 10.5 (get limitation: parameter id and limitation
/// type, 0 = resulting minimum, 1 = resulting maximum). Confirm it against a reply captured under
/// an active limitation before building on it.
/// @{

/// On-air selector byte (request data[0]) choosing which resulting limit to read. Exactly two
/// values exist on purpose: the same opcode probably also carries the limitation write of section
/// 10.5.2, so no other selector may be constructible. The minimum/maximum assignment rests on
/// request order only (the minimum read always came first, with 0x80).
enum class LimitationType : uint8_t {
  MINIMUM = 0x80,  ///< Resulting minimum limit; rain protection raises it (a floor on the position value).
  MAXIMUM = 0xC0,  ///< Resulting maximum limit.
};

static constexpr uint8_t LIMITATION_PARAM_MP = 0x00;     ///< Parameter id of the main parameter.
static constexpr uint8_t LIMITATION_PARAM_FP_FIRST = 1;  ///< Parameter id of FP1.
static constexpr uint8_t LIMITATION_PARAM_FP_LAST = 16;  ///< Parameter id of FP16.
static constexpr uint8_t LIMITATION_REQ_DATA_SIZE = 3;   ///< Request data: selector, parameter id, 0x00.
static constexpr uint8_t LIMITATION_RESP_DATA_SIZE = 5;  ///< Reply data: parameter id, value (2), originator, time.

/// Selector bytes (request data[0]) of the longer limitation read a VELUX KLR 200 remote sends to its window
/// (issue #272), named by where they were heard, not by what they ask: the window answers them with
/// LIMITATION_ENTRY_RESP_DATA_SIZE bytes (see LimitationEntry). They are the only selectors besides LimitationType
/// that the hub may send, and only through the `limitation_entry` diagnostic probe.
/// @{
static constexpr uint8_t LIMITATION_ENTRY_SELECTOR_HEARD_00 = 0x00;  ///< Sent by the remote in every read series.
static constexpr uint8_t LIMITATION_ENTRY_SELECTOR_HEARD_01 = 0x01;  ///< Sent by the remote once.
static constexpr uint8_t LIMITATION_ENTRY_SELECTOR_HEARD_40 = 0x40;  ///< Sent by the remote in every read series.
/// @}
static constexpr uint8_t LIMITATION_ENTRY_RESP_DATA_SIZE =
    7;  ///< Longer reply: status, value (2), two bytes of unknown meaning, originator, time.

/// @brief True for the three selector bytes the remote was heard sending with the longer limitation read.
[[nodiscard]] constexpr bool is_limitation_entry_selector(uint8_t selector) {
  return selector == LIMITATION_ENTRY_SELECTOR_HEARD_00 || selector == LIMITATION_ENTRY_SELECTOR_HEARD_01 ||
         selector == LIMITATION_ENTRY_SELECTOR_HEARD_40;
}

/// Remaining-time codes of a limitation reply's last byte (KLF 200 API specification v3.18, table
/// 200): codes 0-252 count `(n + 1) * 30` seconds, 253 means no time limit, and 254/255 are the
/// timer values the set command uses to delete an entry (never a duration).
static constexpr uint8_t LIMITATION_TIME_MAX_COUNTED = 252;  ///< Highest code that encodes a duration.
static constexpr uint8_t LIMITATION_TIME_UNLIMITED = 253;    ///< Limitation without a time limit.
static constexpr uint32_t LIMITATION_TIME_STEP_S = 30;       ///< Seconds per time-code step.
/// @}

// ============================================================================
// Cryptographic Constants
// ============================================================================

/// The transfer key is a hardcoded key used ONLY during pairing to obfuscate
/// the system key during over-the-air transfer. It is NOT the system key.
/// This is the same across all IO-Homecontrol devices worldwide.
static constexpr uint8_t TRANSFER_KEY[AES_KEY_SIZE] = {0x34, 0xC3, 0x46, 0x6E, 0xD8, 0x8F, 0x4E, 0x8E,
                                                       0x16, 0xAA, 0x47, 0x39, 0x49, 0x88, 0x43, 0x73};
static constexpr uint16_t CRC_POLYNOMIAL_REVERSED = 0x8408;  ///< Reversed CRC-CCITT polynomial used by IO-homecontrol
static constexpr uint16_t CRC_LSB_MASK = 0x0001;             ///< Least-significant-bit mask for reflected CRC update

/// Broadcast address for device discovery (0x00003B).
/// Used as destination in CMD_DISCOVER_REQ frames to trigger all pairable devices to respond.
static constexpr uint8_t BROADCAST_DISCOVER[NODE_ID_SIZE] = {0x00, 0x00, 0x3B};

/// Alternate discovery / 1W broadcast address (0x00003F).
/// Used as destination for CMD_DISCOVER_ALT_REQ (0x2E) alternate discovery, and the address
/// on which devices in 1W-triggered pairing mode listen. Distinct from the 2W discovery
/// broadcast BROADCAST_DISCOVER (0x00003B).
static constexpr uint8_t BROADCAST_DISCOVER_ALT[NODE_ID_SIZE] = {0x00, 0x00, 0x3F};

// ============================================================================
// Command Name Lookup
// ============================================================================

/// @brief Get a human-readable name for any IO-Homecontrol command ID.
///
/// Returns a short uppercase identifier suitable for log lines (e.g., "EXECUTE",
/// "DISCOVER_REQ", "CHALLENGE_RESP"). Unknown commands return "UNKNOWN_CMD".
/// @param cmd Command byte from the frame header.
/// @return Null-terminated string.
const char *command_name(uint8_t cmd);

// ============================================================================
// Manufacturer ID Lookup
// ============================================================================

/// @brief Maximum manufacturer ID with a known name in the lookup table.
static constexpr uint8_t MANUFACTURER_ID_MAX = 12;

/// @brief IO-Homecontrol manufacturer ID constants.
///
/// These 1-based identifiers are assigned by the IO-Homecontrol alliance and
/// appear in the discovery response payload at DISCOVERY_RESP_MANUFACTURER_OFFSET.
/// @{
static constexpr uint8_t MANUFACTURER_VELUX = 1;            ///< VELUX (roof windows, skylights).
static constexpr uint8_t MANUFACTURER_SOMFY = 2;            ///< Somfy (shutters, awnings, blinds).
static constexpr uint8_t MANUFACTURER_HONEYWELL = 3;        ///< Honeywell.
static constexpr uint8_t MANUFACTURER_HORMANN = 4;          ///< Hörmann (garage doors, gates).
static constexpr uint8_t MANUFACTURER_ASSA_ABLOY = 5;       ///< ASSA ABLOY (locks, access).
static constexpr uint8_t MANUFACTURER_NIKO = 6;             ///< Niko (switches, home automation).
static constexpr uint8_t MANUFACTURER_WINDOW_MASTER = 7;    ///< WINDOW MASTER (ventilation).
static constexpr uint8_t MANUFACTURER_RENSON = 8;           ///< Renson (ventilation, sun protection).
static constexpr uint8_t MANUFACTURER_CIAT = 9;             ///< CIAT (HVAC).
static constexpr uint8_t MANUFACTURER_SECUYOU = 10;         ///< Secuyou (security).
static constexpr uint8_t MANUFACTURER_OVERKIZ = 11;         ///< OVERKIZ (Somfy connectivity platform).
static constexpr uint8_t MANUFACTURER_ATLANTIC_GROUP = 12;  ///< Atlantic Group (heating, hot water).
/// @}

/// @brief Get a human-readable manufacturer name from the protocol manufacturer byte.
///
/// The manufacturer ID is a 1-based index assigned by the IO-Homecontrol alliance.
/// IDs outside the known range return "unknown". When an unknown ID appears at runtime,
/// the pairing flow logs a warning suggesting the user file a GitHub issue.
/// @warning **Display-only — do not use this for YAML.** Four of the twelve names do not
/// round-trip through `.strip().lower()` to their `manufacturer:` YAML token
/// (`MANUFACTURER_OPTIONS`, `hub_validators.py`): `"Hörmann"` has an umlaut the YAML token
/// (`hormann`) drops, and `"ASSA ABLOY"`/`"WINDOW MASTER"`/`"Atlantic Group"` use a space
/// where the YAML token uses `_`. There is currently no YAML-token accessor for
/// manufacturers — see `yaml_device_type_name()` (proto_device_kinds.h) for the pattern this
/// would follow if one is ever added.
/// @param id Manufacturer ID byte (1–12 for known manufacturers).
/// @return Null-terminated lowercase string such as "unknown", or mixed-case name like "Somfy".
const char *manufacturer_name(uint8_t id);

// ============================================================================
// Command Originator Codes
// ============================================================================

/// @brief Command originator codes indicating what or who triggered a command.
///
/// The originator byte is the first byte of the CMD_EXECUTE payload. It tells
/// the actuator (and any eavesdropping controller) who initiated the movement.
/// This is useful for understanding device-initiated status updates.
///
/// ORIGINATOR_WIND_SENSOR and ORIGINATOR_RAIN_SENSOR are both field-confirmed on real hardware —
/// a single combined wind/rain protection station (issue #27, community capture) broadcasting
/// both values minutes apart:
/// tests/corpus/captures/oneway/wind_sensor_oneway_favorite_wind_originator_sx1276.yaml and
/// tests/corpus/captures/oneway/wind_sensor_oneway_favorite_rain_originator_sx1276.yaml. The
/// latter is this project's first real-hardware confirmation of ORIGINATOR_RAIN_SENSOR at all —
/// every prior wind/rain-station capture used ORIGINATOR_WIND_SENSOR only.
/// @{
static constexpr uint8_t ORIGINATOR_LOCAL_USER = 0x00;        ///< User pressed a button on the actuator.
static constexpr uint8_t ORIGINATOR_USER_REMOTE = 0x01;       ///< User sent command from a remote control.
static constexpr uint8_t ORIGINATOR_RAIN_SENSOR = 0x02;       ///< Rain sensor triggered the movement.
static constexpr uint8_t ORIGINATOR_TIMER = 0x03;             ///< Timer or schedule triggered the movement.
static constexpr uint8_t ORIGINATOR_SECURITY = 0x04;          ///< Security controlling device (SCD) action.
static constexpr uint8_t ORIGINATOR_UPS = 0x05;               ///< Uninterruptible power supply action.
static constexpr uint8_t ORIGINATOR_SMART_CONTROLLER = 0x06;  ///< Smart function controller.
static constexpr uint8_t ORIGINATOR_LIFESTYLE = 0x07;         ///< Lifestyle scenario controller.
static constexpr uint8_t ORIGINATOR_SAAC = 0x08;              ///< Stand-alone automatic controller (SAAC).
static constexpr uint8_t ORIGINATOR_WIND_SENSOR = 0x09;       ///< Wind sensor triggered the movement.
static constexpr uint8_t ORIGINATOR_LOAD_SHEDDING = 0x0B;     ///< Load-shedding manager.
static constexpr uint8_t ORIGINATOR_LOCAL_LIGHT = 0x0C;       ///< Local light sensor.
static constexpr uint8_t ORIGINATOR_ENVIRONMENT = 0x0D;       ///< Unspecified environment sensor.
static constexpr uint8_t ORIGINATOR_MYSELF = 0x10;            ///< Actuator decided to move by itself.
static constexpr uint8_t ORIGINATOR_AUTOMATIC_CYCLE = 0xFE;   ///< Automatic cycle / external access.
static constexpr uint8_t ORIGINATOR_EMERGENCY = 0xFF;         ///< Emergency command (never disabled).
/// @}

/// @brief Get a human-readable name for a command originator byte.
///
/// @param originator Originator code from the first data byte of CMD_EXECUTE.
/// @return Null-terminated string such as "rain_sensor" or "user_remote".
const char *originator_name(uint8_t originator);

// ============================================================================
// ACEI (Application Command Execution Interface)
// ============================================================================

/// @brief ACEI byte bit-field definitions.
///
/// The ACEI byte is the second byte of the CMD_EXECUTE payload. It encodes the
/// priority level and service class of the command, controlling which commands
/// can override others. Devices reject commands with lower priority than their
/// current locked level (resulting in RESULT_PRIORITY_LEVEL_LOCKED).
/// @{
static constexpr uint8_t ACEI_VALID_BIT = 0x01;      ///< Bit 0: command validity flag.
static constexpr uint8_t ACEI_EXTENDED_MASK = 0x06;  ///< Bits [2:1]: extended field.
static constexpr uint8_t ACEI_EXTENDED_SHIFT = 1;    ///< Shift for extended field extraction.
static constexpr uint8_t ACEI_SERVICE_MASK = 0x18;   ///< Bits [4:3]: service type.
static constexpr uint8_t ACEI_SERVICE_SHIFT = 3;     ///< Shift for service field extraction.
static constexpr uint8_t ACEI_LEVEL_MASK = 0xE0;     ///< Bits [7:5]: priority level (0–7).
static constexpr uint8_t ACEI_LEVEL_SHIFT = 5;       ///< Shift for priority level extraction.
/// @}

/// @brief ACEI priority level values (0–7).
///
/// These values are extracted from the ACEI byte via (acei & ACEI_LEVEL_MASK) >> ACEI_LEVEL_SHIFT.
/// @{
static constexpr uint8_t ACEI_LEVEL_PROTECTION_HUMAN = 0;   ///< Personal safety (highest, overrides all).
static constexpr uint8_t ACEI_LEVEL_PROTECTION_SENSOR = 1;  ///< Goods/environment protection via sensors.
static constexpr uint8_t ACEI_LEVEL_USER_HIGH = 2;          ///< High-priority user controller.
static constexpr uint8_t ACEI_LEVEL_USER_DEFAULT = 3;       ///< Default remote controller priority.
static constexpr uint8_t ACEI_LEVEL_COMFORT_1 = 4;          ///< Comfort automation level 1.
static constexpr uint8_t ACEI_LEVEL_COMFORT_2 = 5;          ///< Comfort automation level 2.
static constexpr uint8_t ACEI_LEVEL_AUTO_SAAC = 6;          ///< Stand-alone automatic controller.
static constexpr uint8_t ACEI_LEVEL_AUTO_DEFAULT = 7;       ///< Default automatic level (lowest).
/// @}

/// @brief Get a human-readable name for an ACEI priority level (0–7).
///
/// Priority levels form a hierarchy: level 0 (human protection) is highest
/// and overrides all others. Level 3 is the default for remote controllers.
/// @param level Priority level value (0–7).
/// @return Null-terminated string such as "user_default" or "protection_sensor".
const char *acei_level_name(uint8_t level);

/// Rolling sequence width of a signed 1W frame; big-endian on the wire, never part of the signed span.
/// The sequence sits directly in front of the HMAC_SIZE-byte MAC that ends the payload, so a decoder finds
/// it from the payload's end (`data_len - ONEWAY_TRAILER_SIZE`), however many parameter bytes the sender put
/// in front.
static constexpr uint8_t ONEWAY_SEQUENCE_SIZE = 2;

/// Bytes that follow the parameter block of a signed 1W frame: the rolling sequence and the MAC.
static constexpr uint8_t ONEWAY_TRAILER_SIZE = ONEWAY_SEQUENCE_SIZE + HMAC_SIZE;

/// Parameter block of a VELUX 3UR B01 UP press, sent as a 1W CMD_WRITE_PRIVATE to all devices where its DOWN
/// and STOP are EXECUTE frames (tests/corpus/captures/oneway/velux_3ur_b01_oneway_up_write_private_sx1262.yaml).
///
/// The first byte is read as the manufacturer, by analogy: every captured Somfy block of this command starts
/// with 02 and every Atlantic one with 0C, their manufacturer ids. What 0E 03 asks of a VELUX product is not
/// known. That the press means OPEN rests on the button, which completes DOWN and STOP, shares their rolling
/// sequence and, held, ends with the same STOP; the captured remote was not paired with a product.
static constexpr uint8_t ONEWAY_VELUX_PRIVATE_OPEN_PARAMS[] = {MANUFACTURER_VELUX, 0x0E, 0x03};

/// @name 1W auto/manual (A/M) switch report
/// A Somfy Smoove 1 A/M io wall switch reports a flip of its A/M slider as a 1W EXECUTE STOP to all
/// devices whose ACEI carries service type 3 and whose parameter block ends in a 3-byte trailer
/// `FF <state> FF` behind an empty FPI1/FPI2: `01 5B D2 00 00 00 FF 55 FF` (to auto) and
/// `01 5B D2 00 00 00 FF 00 FF` (to manual). Two switches and four flips agree, and the switch's
/// ordinary up/down presses carry neither the trailer nor the state
/// (tests/corpus/captures/oneway/somfy_smoove_am_oneway_switch_to_auto_sx1262.yaml,
/// tests/corpus/captures/oneway/somfy_smoove_am_oneway_switch_to_manual_sx1262.yaml,
/// tests/corpus/captures/oneway/somfy_smoove_am_oneway_open_in_both_modes_sx1262.yaml). A motor behind a wired
/// Smoove Uno io answers a command it takes with the same status in both modes; on M it refuses a level-7 command with
/// RESULT_PRIORITY_LOCKED (see AUTOMATIC_EXECUTE_ACEI in proto_commands.h).
/// @{
static constexpr uint8_t ONEWAY_MODE_SWITCH_ACEI_SERVICE = 3;  ///< ACEI service type of an A/M report.
static constexpr uint8_t ONEWAY_MODE_SWITCH_PARAM_LEN = 9;     ///< originator, ACEI, MP(2), FPI1, FPI2, FF, state, FF.
static constexpr uint8_t ONEWAY_MODE_SWITCH_MARKER = 0xFF;     ///< The byte on each side of the state byte.
static constexpr uint8_t ONEWAY_MODE_SWITCH_STATE_OFFSET = 7;  ///< Data offset of the state byte.
static constexpr uint8_t ONEWAY_MODE_SWITCH_AUTO = 0x55;       ///< State byte: the slider is on A (automatic).
static constexpr uint8_t ONEWAY_MODE_SWITCH_MANUAL = 0x00;     ///< State byte: the slider is on M (manual).
/// @}

/// @name 1W dim step
/// A Somfy Situo 5 Variation A/M io Pure II sends each turn of its wheel on a light channel as a 1W ACTIVATE_MODE to
/// all devices: `01 43 <direction> <step> <counter>` (originator, ACEI, direction, step, counter), then the
/// 2-byte rolling sequence and the MAC. The direction byte is 0x11 for up and 0x10 for down, the counter rises by
/// one per wheel frame, and every copy of a step (an LPM copy, then a normal one) carries the same sequence. The
/// step byte counts detents: a Somfy LIGHT VAR io dimmer read back 5 % after step 00, 20 % after 03 and 45 % after
/// 08, so a frame moves the light by `step + 1` detents of 5 % in its direction. The frame names no position, and its
/// main bytes must not be read as one (0x11 would read as 8 %). Captured from a real remote
/// (tests/corpus/captures/oneway/somfy_situo_5_variation_oneway_light_wheel_sx1276.yaml, GitHub issue #304).
/// @{
static constexpr uint8_t ONEWAY_DIM_STEP_PARAM_LEN = 5;         ///< originator, ACEI, direction, step, counter.
static constexpr uint8_t ONEWAY_DIM_STEP_DIRECTION_OFFSET = 2;  ///< Data offset of the direction byte.
static constexpr uint8_t ONEWAY_DIM_STEP_OFFSET = 3;            ///< Data offset of the step byte.
static constexpr uint8_t ONEWAY_DIM_STEP_UP = 0x11;             ///< Direction byte: brighter.
static constexpr uint8_t ONEWAY_DIM_STEP_DOWN = 0x10;           ///< Direction byte: dimmer.
/// @}

/// @name 1W temperature report
/// A Somfy Amy 1 Modes io wall switch with temperature feedback switched on broadcasts the room temperature by itself,
/// without any press, as a 1W frame with command 0x80 to all devices: the data bytes `D1 7F 01 0F tt tt`, the 2-byte
/// rolling sequence and the 6-byte MAC (14 bytes in all). The first four bytes were the same in all 25 reports from
/// four switches in about 9 hours that a user logged (GitHub issue #282); the two `tt` bytes carry the measured value
/// and are not decoded. The report asks nothing of a receiver.
/// The command has no name in the opcode table: what else it can carry is not known.
/// \todo Add a corpus capture of a temperature report with real node ids; the layout rests on the issue's log lines.
/// @{
static constexpr uint8_t ONEWAY_TEMPERATURE_REPORT_CMD = 0x80;  ///< Command byte of the report.
/// The four fixed leading data bytes of the report.
static constexpr uint8_t ONEWAY_TEMPERATURE_REPORT_FIXED[] = {0xD1, 0x7F, 0x01, 0x0F};
/// Bytes of the measured value behind the fixed ones.
static constexpr uint8_t ONEWAY_TEMPERATURE_REPORT_VALUE_LEN = 2;
/// @}

/// @brief ACEI byte for a 1W CMD_EXECUTE frame — the Somfy-shaped default.
///
/// Level 2 (user_high), extended-info bit set. The 2W EXECUTE_ACEI (proto_commands.cpp) pins
/// level 3 to a real captured 2W hub; this level-2 value is what the published 1W reference
/// vector (tests/corpus/captures/oneway/reference_1w_oneway_execute_iv_vector.yaml) and every
/// Somfy 1W remote frame in the corpus (7+ frames across several nodes) carry.
/// Lives here (not proto_commands.cpp) so oneway_controller.h's resolve_oneway_wire_profile() can
/// name it without the protocol layer depending on the controller layer.
/// Composition: (ACEI_LEVEL_USER_HIGH << 5) | (1 << 1) | 1 = 0x43.
static constexpr uint8_t ONEWAY_EXECUTE_ACEI =
    (ACEI_LEVEL_USER_HIGH << ACEI_LEVEL_SHIFT) | (1 << ACEI_EXTENDED_SHIFT) | ACEI_VALID_BIT;

/// @brief ACEI byte for a 1W CMD_EXECUTE frame from a VELUX KLI-class remote.
///
/// Level 3 (user_default), extended-info bits clear. **Confidence: n=1** — one corpus frame
/// (tests/corpus/captures/oneway/velux_kli313_oneway_stop.yaml).
/// An unidentified remote's frames also carry 0x61
/// (tests/corpus/captures/oneway/unidentified_1w_remote_oneway_execute_open_and_stop_acei_61_sx1276.yaml),
/// but its manufacturer is unknown, so they can't corroborate the VELUX attribution.
/// `execute_acei:` on the identity is the escape hatch.
/// Composition: (ACEI_LEVEL_USER_DEFAULT << 5) | ACEI_VALID_BIT = 0x61.
static constexpr uint8_t ONEWAY_EXECUTE_ACEI_VELUX = (ACEI_LEVEL_USER_DEFAULT << ACEI_LEVEL_SHIFT) | ACEI_VALID_BIT;

// ============================================================================
// Discovery Response Extended Fields
// ============================================================================

/// @brief Byte offsets within CMD_DISCOVER_RESP (0x29) payload data.
///
/// The full discovery response carries up to 9 bytes of device metadata:
/// bytes 0–1 hold the packed device type/subtype (already parsed by
/// decode_packed_device_type()), and bytes 2–8 hold additional fields.
/// @{
static constexpr uint8_t DISCOVERY_RESP_BACKBONE_OFFSET = 2;      ///< Backbone address starts at data[2] (3 bytes);
                                                                  ///< cross-confirmed by CMD_NODE_VERIFY_RESP (0x37),
                                                                  ///< which returns the same 3 bytes for the same
                                                                  ///< device (see that constant's comment).
static constexpr uint8_t DISCOVERY_RESP_MANUFACTURER_OFFSET = 5;  ///< Manufacturer ID at data[5].
static constexpr uint8_t DISCOVERY_RESP_FLAGS_OFFSET = 6;         ///< Flags byte at data[6].
static constexpr uint8_t DISCOVERY_RESP_TIMESTAMP_OFFSET = 7;     ///< Timestamp starts at data[7] (2 bytes).
static constexpr uint8_t DISCOVERY_RESP_FULL_SIZE = 9;            ///< Full discovery response payload size.
/// @}

// === Multi Information Byte (Discovery Response data[6]) ===
// The flags byte in the discovery response encodes device capabilities and timing
// characteristics that help a controller tune its interaction with the actuator.

/// @brief Bit masks and shifts for the Multi Information Byte fields.
/// @{
static constexpr uint8_t DISCOVERY_FLAGS_ATT_MASK = 0xC0;       ///< Bits [7:6]: actuator turnaround time class.
static constexpr uint8_t DISCOVERY_FLAGS_ATT_SHIFT = 6;         ///< Shift for ATT field extraction.
static constexpr uint8_t DISCOVERY_FLAGS_SYNC_CTRL_GRP = 0x20;  ///< Bit 5: supports sync control group.
static constexpr uint8_t DISCOVERY_FLAGS_RF_SUPPORT =
    0x08;  ///< Bit 3: 1 = the node has its own RF, 0 = it sits on a wired backbone only (VELUX KLF 200 API
           ///< v3.18 §7.4.1.2.4-7, Table 52).
static constexpr uint8_t DISCOVERY_FLAGS_IO_MEMBERSHIP =
    0x04;  ///< Bit 2: io-homecontrol membership; always 1 (same table).
static constexpr uint8_t DISCOVERY_FLAGS_POWER_SAVE_MASK = 0x03;  ///< Bits [1:0]: power save mode.
/// @}

/// @brief Actuator Turnaround Time (ATT) class values.
///
/// The time within which each node must respond after receiving a command (VELUX KLF 200 API
/// v3.18 §7.4.1.2.4-7, Table 51: "Actuator Turnaround time"). The unit is milliseconds.
/// Extracted from the Multi Information Byte via
/// `(flags & DISCOVERY_FLAGS_ATT_MASK) >> DISCOVERY_FLAGS_ATT_SHIFT`.
/// @{
static constexpr uint8_t ATT_CLASS_5MS = 0;   ///< Response within 5 ms.
static constexpr uint8_t ATT_CLASS_10MS = 1;  ///< Response within 10 ms.
static constexpr uint8_t ATT_CLASS_20MS = 2;  ///< Response within 20 ms.
static constexpr uint8_t ATT_CLASS_40MS = 3;  ///< Response within 40 ms.
/// @}

/// Turnaround time of ATT_CLASS_5MS, the shortest class; att_class_ms() doubles it per class.
static constexpr uint32_t ATT_CLASS_5MS_TURNAROUND_MS = 5;

/// @brief Power save mode values from the Multi Information Byte.
///
/// Extracted from `flags & DISCOVERY_FLAGS_POWER_SAVE_MASK`.
/// Devices in low-power mode require the long wake-up preamble (`low_power_wake_ms`) to wake their receiver.
/// @{
static constexpr uint8_t POWER_SAVE_ALWAYS_ALIVE = 0;  ///< Device is always listening — short preamble works.
static constexpr uint8_t POWER_SAVE_LOW_POWER = 1;     ///< Device sleeps — needs long preamble to wake.
/// @}

/// Default Multi Information Byte for our device-role CMD_DISCOVER_RESP (0x29): the turnaround-time
/// class and power-save mode the key-extraction responder advertises to a foreign hub. The
/// `key_extraction_multi_info` tuning option replaces it.
///
/// 0xDD = 1101_1101: bits [7:6] ATT_CLASS_40MS, bit [3] DISCOVERY_FLAGS_RF_SUPPORT, bit [2]
/// DISCOVERY_FLAGS_IO_MEMBERSHIP (always 1), bit [4] with no named constant (not in the VELUX KLF 200
/// API table), power-save bits [1:0] POWER_SAVE_LOW_POWER. All but the power-save bits copy the byte
/// a real Somfy Izymo dimmer sends, 0xDC
/// (tests/corpus/captures/pairing/somfy_izymo_dimmer_pairing_full_sx1276.yaml): copying a real
/// device's whole byte is safer than guessing at bits with no documented meaning.
///
/// ATT_CLASS_40MS is the honest class for this responder: it scans channels on the ESPHome loop
/// cadence and is deaf while it transmits, so it cannot promise a 5 ms turnaround. Low power for the
/// same reason: a controller wakes a low-power device with a long preamble, which the scanning
/// responder catches reliably. A VELUX KLR 200, a KLF 200 and a Somfy TaHoma have handed over their
/// key to this byte.
///
/// A controller that reads the power-save bit may skip a sleeping device: a Freebox Delta confirmed
/// only answers with the Izymo's always-alive byte 0xDC (issue #215). Such a hub needs the tuning
/// option set to 0xDC.
static constexpr uint8_t KEY_EXTRACTION_DISCOVER_RESP_FLAGS = 0xDD;

/// Default packed device type word (type in bits [15:6], subtype in bits [5:0]) the key-extraction
/// responder advertises in its 0x29 to an open discovery: 0x0080, roller shutter subtype 0, the same
/// word a real Somfy RS100 io sends
/// (tests/corpus/captures/pairing/somfy_rs100_pairing_key_transfer_timeout.yaml). The
/// `key_extraction_type_word` tuning option replaces it; a typed discovery is always answered with
/// the type it asks for.
static constexpr uint16_t KEY_EXTRACTION_DISCOVER_RESP_TYPE_WORD = 0x0080;

/// @brief Extract the ATT class field from a discovery response's Multi Information Byte.
/// @param flags Multi Information Byte (data[DISCOVERY_RESP_FLAGS_OFFSET]).
/// @return ATT class value (0–3); pass to att_class_name() for a human-readable string.
constexpr uint8_t discovery_att_class(uint8_t flags) {
  return (flags & DISCOVERY_FLAGS_ATT_MASK) >> DISCOVERY_FLAGS_ATT_SHIFT;
}

/// @brief Turnaround time of an ATT class in milliseconds: 5, 10, 20 or 40 (each class doubles it).
/// @param att_class ATT class (0–3), e.g. from discovery_att_class().
/// @return The class's turnaround time in milliseconds.
constexpr uint32_t att_class_ms(uint8_t att_class) {
  return static_cast<uint32_t>(ATT_CLASS_5MS_TURNAROUND_MS) << att_class;
}

/// @brief Extract the power save mode field from a discovery response's Multi Information Byte.
/// @param flags Multi Information Byte (data[DISCOVERY_RESP_FLAGS_OFFSET]).
/// @return Power save mode value (0–1); pass to power_save_mode_name() for a human-readable string.
inline uint8_t discovery_power_save_mode(uint8_t flags) { return flags & DISCOVERY_FLAGS_POWER_SAVE_MASK; }

/// @brief Get a human-readable turnaround time string for an ATT class value.
/// @param att_class ATT class (0–3) extracted from the Multi Information Byte.
/// @return Null-terminated string such as "5ms", "10ms", "20ms", or "40ms".
const char *att_class_name(uint8_t att_class);

/// @brief Get a human-readable power save mode name.
/// @param mode Power save value (0–1) extracted from the Multi Information Byte.
/// @return Null-terminated string such as "always_alive" or "low_power".
const char *power_save_mode_name(uint8_t mode);

// ============================================================================
// Command Result Codes
// ============================================================================

/// @brief Result code (bits [7:3]) of a CMD_ERROR_RESP byte.
/// @param result Result byte from CMD_ERROR_RESP data[0].
/// @return Code 0..31; codes 1..ERROR_RESP_CODE_MAX are named (see the RESULT_* block).
constexpr uint8_t error_resp_code(uint8_t result) { return result >> ERROR_RESP_CODE_SHIFT; }

/// @brief Execution state (bits [2:0]) of a CMD_ERROR_RESP byte.
/// @param result Result byte from CMD_ERROR_RESP data[0].
/// @return State 0..7; 0 means the command was not executed.
constexpr uint8_t error_resp_state(uint8_t result) { return result & ERROR_RESP_STATE_MASK; }

/// @brief Return a stable symbolic name for a CMD_ERROR_RESP result code.
///
/// A byte with state 0 and a named code reads as a packed result code (RESULT_COMMAND_UNKNOWN ..
/// RESULT_ALREADY_CONFIGURED); every other byte is looked up in the run-status / limitation table.
/// @param result Result byte from CMD_ERROR_RESP data[0].
/// @return Uppercase symbolic name, or "UNKNOWN_RESULT_CODE" when unmapped.
const char *command_result_name(uint8_t result);
/// @brief Return the symbolic name of a result code of the split byte (error_resp_code()).
///
/// The numbers here are the codes of bits [7:3], not whole-byte RESULT_* values: code 5 is
/// RESULT_PARAMETER_UNKNOWN, 9 RESULT_PARAMETER_LIMITATION_ADJUSTMENT and 10
/// RESULT_PARAMETER_INCOHERENCE_ADJUSTMENT.
/// @param code Result code 1..ERROR_RESP_CODE_MAX.
/// @return Uppercase symbolic name, or "UNKNOWN_RESULT_CODE" for 0 and codes above ERROR_RESP_CODE_MAX.
const char *result_code_name(uint8_t code);
/// @brief Return a human-readable explanation for a CMD_ERROR_RESP result code.
/// @param result Result byte from CMD_ERROR_RESP data[0].
/// @return Short description suitable for warn-level logs.
const char *command_result_description(uint8_t result);
/// @brief Check whether a result code describes one exchange rather than the device's state.
///
/// SESSION_INTERRUPTED is the one such code: a garage drive answered three status reads with it
/// right after a command it did not confirm, and the following exchanges worked normally (issue
/// #163). It is logged and returned to an action like any other result, but a lasting view of the
/// device (the Active Issue sensor) treats it as no result.
/// @param result Result byte from CMD_ERROR_RESP data[0].
/// @return true for a result that says nothing about the device once the exchange is over.
constexpr bool command_result_is_transient(uint8_t result) { return result == RESULT_SESSION_INTERRUPTED; }
/// @brief Check whether a result code represents an environmental or control limitation.
/// @param result Result byte from CMD_ERROR_RESP data[0].
/// @return true when the response reports a limitation rather than a generic execution error.
bool is_limitation_result(uint8_t result);

}  // namespace home_io_control
}  // namespace esphome
