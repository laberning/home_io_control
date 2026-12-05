// GENERATED from bridle.ksy by bridle gen-cpp-protocol -- DO NOT EDIT.
#pragma once

#include <cstddef>
#include <cstdint>

namespace bridle {

/// Protocol version this header was generated for (`-protocol-version` 0.11).
static constexpr uint8_t PROTO_MAJOR = 0;
static constexpr uint8_t PROTO_MINOR = 11;

/// The largest decoded message: msg_type, seq, body and CRC.
static constexpr size_t MAX_DECODED_BYTES = 255;

/// A command: host to co-processor (0x01-0x7F).
constexpr bool is_command(uint8_t type) { return type >= 0x01 && type <= 0x7F; }
/// A reply (0x80-0xBF): its body starts with `cmd_seq`.
constexpr bool is_reply(uint8_t type) { return type >= 0x80 && type <= 0xBF; }
/// An event (0xC0-0xFF): no `cmd_seq`.
constexpr bool is_event(uint8_t type) { return type >= 0xC0; }
/// Command types the spec retired: never reused, answered `unknown_type` like any undefined one.
static constexpr uint8_t RETIRED_MSG_TYPES[] = {0x0B};
/// A defined, non-retired command; anything else in the command range is `unknown_type`.
constexpr bool is_known_command(uint8_t type) {
  switch (type) {
    case 0x01:
    case 0x02:
    case 0x03:
    case 0x04:
    case 0x05:
    case 0x06:
    case 0x07:
    case 0x08:
    case 0x09:
    case 0x0A:
    case 0x70:
      return true;
    default:
      return false;
  }
}
/// A command a loader answers (`hello` and the update messages); anything else in the command range is
/// `unknown_type` there (SPECIFICATION.md section 3.3).
constexpr bool is_loader_command(uint8_t type) {
  switch (type) {
    case 0x01:
    case 0x71:
    case 0x72:
    case 0x73:
    case 0x74:
      return true;
    default:
      return false;
  }
}

/// The specific reply a command draws besides `error`; 0 for a type that is not a command.
constexpr uint8_t reply_type_of(uint8_t command) {
  switch (command) {
    case 0x01:  // hello
      return 0x80;
    case 0x02:  // set_params
      return 0x81;
    case 0x03:  // rx_on
      return 0x82;
    case 0x04:  // rx_scan
      return 0x82;
    case 0x05:  // idle
      return 0x82;
    case 0x06:  // tx
      return 0x83;
    case 0x07:  // get_rssi
      return 0x84;
    case 0x08:  // get_stats
      return 0x85;
    case 0x09:  // soft_reset
      return 0x82;
    case 0x0A:  // enter_bootloader
      return 0x82;
    case 0x70:  // enter_loader
      return 0x82;
    case 0x71:  // fw_begin
      return 0x82;
    case 0x72:  // fw_data
      return 0x82;
    case 0x73:  // fw_end
      return 0x82;
    case 0x74:  // loader_exit
      return 0x82;
    default:
      return 0;
  }
}

/// Index of each command field in its .ksy `seq` (0-based, every entry counted): the
/// `out_of_range` detail for a command other than set_params (SPECIFICATION.md section 2.2).
namespace field {
namespace rx_on {
static constexpr uint8_t RADIO = 0;
static constexpr uint8_t FREQ_HZ = 1;
static constexpr uint8_t FORCE = 2;
}  // namespace rx_on
namespace rx_scan {
static constexpr uint8_t RADIO = 0;
static constexpr uint8_t DWELL_US = 1;
static constexpr uint8_t HOLD_US = 2;
static constexpr uint8_t NUM_FREQS_HZ = 3;
static constexpr uint8_t FREQS_HZ = 4;
}  // namespace rx_scan
namespace idle {
static constexpr uint8_t RADIO = 0;
}  // namespace idle
namespace tx {
static constexpr uint8_t RADIO = 0;
static constexpr uint8_t FREQ_HZ = 1;
static constexpr uint8_t THEN_RX = 2;
static constexpr uint8_t HAS_STROBE = 3;
static constexpr uint8_t AT_TIME = 4;
static constexpr uint8_t CCA = 5;
static constexpr uint8_t PREAMBLE_BYTES = 7;
static constexpr uint8_t T_MAIN_START_US = 8;
static constexpr uint8_t CCA_THRESHOLD_DBM = 9;
static constexpr uint8_t STROBE = 10;
static constexpr uint8_t LEN_PAYLOAD = 11;
static constexpr uint8_t PAYLOAD = 12;
}  // namespace tx
namespace get_rssi {
static constexpr uint8_t RADIO = 0;
}  // namespace get_rssi
namespace get_stats {
static constexpr uint8_t RESET_AFTER_READ = 0;
}  // namespace get_stats
namespace enter_bootloader {
static constexpr uint8_t MAGIC = 0;
}  // namespace enter_bootloader
namespace enter_loader {
static constexpr uint8_t MAGIC = 0;
}  // namespace enter_loader
namespace fw_begin {
static constexpr uint8_t MAGIC = 0;
static constexpr uint8_t HEADER_VERSION = 1;
static constexpr uint8_t APP_PROTO_MAJOR = 2;
static constexpr uint8_t APP_PROTO_MINOR = 3;
static constexpr uint8_t BODY_BYTES = 4;
static constexpr uint8_t SHA256 = 5;
static constexpr uint8_t BOARD = 6;
static constexpr uint8_t FW_VERSION = 7;
static constexpr uint8_t SIGNATURE = 8;
}  // namespace fw_begin
namespace fw_data {
static constexpr uint8_t OFFSET = 0;
static constexpr uint8_t DATA = 1;
}  // namespace fw_data
}  // namespace field

/// What every radio with profile `ieee802154_oqpsk_250k` does (the .ksy keys `-then-rx-turnaround-us`, `-preamble`).
namespace profile_ieee802154_oqpsk_250k {
static constexpr uint32_t THEN_RX_TURNAROUND_US = 300;  ///< `then_rx` bound
static constexpr uint32_t RX_ON_LATENCY_US = 1000;  ///< `rx_on` to listening
static constexpr uint32_t TX_LATENCY_US = 1000;  ///< `tx` to main frame
static constexpr uint32_t TX_CCA_LATENCY_US = 1000;  ///< `tx` with `cca`
static constexpr uint32_t GET_RSSI_REPLY_US = 650;  ///< `get_rssi`: command's last byte in to reply queued
static constexpr uint16_t STANDARD_PREAMBLE_BYTES = 4;
static constexpr bool PER_PACKET_PREAMBLE = false;
}  // namespace profile_ieee802154_oqpsk_250k

/// What every radio with profile `gfsk_raw` does (the .ksy keys `-then-rx-turnaround-us`, `-preamble`).
namespace profile_gfsk_raw {
static constexpr uint32_t THEN_RX_TURNAROUND_US = 1000;  ///< `then_rx` bound
static constexpr uint32_t RX_ON_LATENCY_US = 3000;  ///< `rx_on` to listening
static constexpr uint32_t TX_LATENCY_US = 1000;  ///< `tx` to main frame
static constexpr uint32_t TX_CCA_LATENCY_US = 3000;  ///< `tx` with `cca`
static constexpr uint32_t GET_RSSI_REPLY_US = 1100;  ///< `get_rssi`: command's last byte in to reply queued
static constexpr uint16_t STANDARD_PREAMBLE_BYTES = 8;
static constexpr bool PER_PACKET_PREAMBLE = true;
}  // namespace profile_gfsk_raw

// The always-present bytes of each reply and event body (a payload or text follows).
static constexpr size_t READY_BODY_FIXED_BYTES = 3;
static constexpr size_t PARAMS_ACK_BODY_FIXED_BYTES = 2;
static constexpr size_t ACK_BODY_FIXED_BYTES = 1;
static constexpr size_t TX_DONE_BODY_FIXED_BYTES = 14;
static constexpr size_t RSSI_BODY_FIXED_BYTES = 3;
static constexpr size_t STATS_BODY_FIXED_BYTES = 1;
static constexpr size_t ERROR_BODY_FIXED_BYTES = 4;
static constexpr size_t RX_START_BODY_FIXED_BYTES = 10;
static constexpr size_t RX_FRAME_BODY_FIXED_BYTES = 13;
static constexpr size_t RX_ABORT_BODY_FIXED_BYTES = 10;
static constexpr size_t RX_OVERFLOW_BODY_FIXED_BYTES = 2;
static constexpr size_t LOG_BODY_FIXED_BYTES = 1;
/// Bytes of a `radio` info TLV value (.ksy type `radio_descriptor`).
static constexpr size_t RADIO_DESCRIPTOR_BYTES = 26;
/// Bytes of a firmware image header, the body of `fw_begin` (SPECIFICATION.md section 3.3).
static constexpr size_t IMAGE_HEADER_BYTES = 171;
/// Most data bytes one `fw_data` carries.
static constexpr size_t FW_DATA_MAX_BYTES = 240;
/// A loader's `ready` carries this `proto_major`, and `proto_minor` is the loader protocol's revision.
static constexpr uint8_t LOADER_PROTO_MAJOR = 255;
static constexpr uint8_t LOADER_REVISION = 1;
/// Longest `fw_version` info string the spec allows.
static constexpr size_t INFO_FW_VERSION_MAX_BYTES = 32;
/// Longest `board` info string the spec allows.
static constexpr size_t INFO_BOARD_MAX_BYTES = 32;
/// Longest `app_fw_version` info string the spec allows.
static constexpr size_t INFO_APP_FW_VERSION_MAX_BYTES = 32;

/// .ksy enum `msg_type`.
enum class MsgType : uint8_t {
  HELLO = 0x01,  ///< Ask for `ready`. Application and loader answer it alike (§3.3)
  SET_PARAMS = 0x02,  ///< Apply settings to one radio, or in device scope with radio `0xFF`, all or nothing (TLV list, §4)
  RX_ON = 0x03,  ///< Receive on a radio on a frequency in Hz; a different frequency is a retune
  RX_SCAN = 0x04,  ///< Receive on a radio while cycling through a frequency list (radio cap `rx_scan`)
  IDLE = 0x05,  ///< Stop a radio
  TX = 0x06,  ///< Transmit a payload, optionally after a strobe or with a given preamble length (§5)
  GET_RSSI = 0x07,  ///< A fresh reading of the signal level on the frequency a receiving radio listens on, taken after the command arrives (§3.1); `error(not_receiving)` while it is idle, `error(radio_busy)` while it transmits or a command waits behind a frame or a transmission (§2.2)
  GET_STATS = 0x08,  ///< Read the device-scope counters
  SOFT_RESET = 0x09,  ///< Reboot the co-processor; it answers `ack` first, then the boot `ready` follows. A boot `ready` with `reset_cause` `soft` confirms a `soft_reset` whether or not its `ack` was seen
  ENTER_BOOTLOADER = 0x0A,  ///< Reboot into the bootloader (device cap `bootloader`); it answers `ack` first. The body is a fixed 4-byte magic, so a corrupted command can't trigger it.
  ENTER_LOADER = 0x70,  ///< Reboot into the loader (device cap `loader_entry`); it answers `ack` first. The body is a fixed 4-byte magic, so a corrupted command can't trigger it. Only an application answers it, and it refuses it with `unsupported` on a link its loader does not serve (`loader_link`, §3.3).
  FW_BEGIN = 0x71,  ///< Loader only: start a firmware update with the image header (§3.3). It makes the stored application invalid before anything is erased.
  FW_DATA = 0x72,  ///< Loader only: one chunk of the application, at an offset, in order (§3.3)
  FW_END = 0x73,  ///< Loader only: the last chunk has been sent. The loader checks the SHA-256 of what it stored, marks the application valid, answers `ack` and starts it (§3.3)
  LOADER_EXIT = 0x74,  ///< Loader only: start the stored application, if it is valid; it answers `ack` first (§3.3)
  READY = 0x80,  ///< Identity (`mcu`), protocol version, device capabilities, info TLVs including one `radio` descriptor per radio. Sent unsolicited after every boot (`cmd_seq` 0), and in reply to `hello`. `chip` values are registered in the `.ksy` enum, append-only; a new port requests one through a pull request to this package.
  PARAMS_ACK = 0x81,  ///< The settings as applied (e.g. a clamped TX power, a rounded RX bandwidth)
  ACK = 0x82,  ///< The command was accepted and has nothing to report
  TX_DONE = 0x83,  ///< A `tx` finished: main-frame start/end time, strobe frames sent and late. A `tx` whose clear-channel check failed gets `error(channel_busy)` instead.
  RSSI = 0x84,  ///< Reply to `get_rssi`: the level measured for it, in dBm
  STATS = 0x85,  ///< Device-scope counters. They are append-only; a reader takes as many as the body holds.
  ERROR = 0x88,  ///< A command was refused or failed: the command's `seq`, an error code and a detail (error codes, §3.2)
  RX_START = 0xC0,  ///< A frame is arriving: `stage` `sync` (sync word / SFD seen) or `preamble` (preamble detected). Only if enabled in `event_mask`.
  RX_FRAME = 0xC1,  ///< A received frame: radio, frequency, RSSI, LQI, FCS state, payload (§4 per profile). Frames with a bad FCS are sent only if enabled in `event_mask`.
  RX_ABORT = 0xC2,  ///< A reception started but did not complete
  RX_OVERFLOW = 0xC3,  ///< Reception events (`rx_start`, `rx_frame`, `rx_abort`) dropped because the host did not drain the event queue; `dropped` says how many (§6)
  LOG = 0xC4,  ///< Debug text with a level (only if enabled in `event_mask`). Diagnostic only: the host never acts on its content. Lowest priority, dropped first (§6).
};

/// .ksy enum `param_id`.
enum class ParamId : uint8_t {
  SFD = 0x01,  ///< u8: the start-of-frame delimiter the radio sends and matches. Required.
  TX_POWER_DBM = 0x02,  ///< s8: transmit power in dBm; clamped to the radio's range, and the applied value is echoed
  EVENT_MASK = 0x03,  ///< Bits: 0 `rx_start`, 1 `rx_frame` with a bad FCS, 2 `rx_abort`, 3 `log` (release builds send only levels `error` and `warn`, §3.2). After every boot all bits are 0: none of these events is sent until the host enables it.
  PHY_PROFILE = 0x04,  ///< u8, one of the radio's profiles (table below). The first TLV of a `set_params` that carries it: it resets the radio's profile params to their defaults.
  BITRATE_BPS = 0x07,  ///< u32: bit rate in bit/s. Required.
  FDEV_HZ = 0x08,  ///< u32: frequency deviation in Hz. Required.
  RX_BW_HZ = 0x09,  ///< u32: receiver bandwidth in Hz, double-sided; the radio applies the nearest supported bandwidth not below it, and echoes that value. Choose at least `bitrate_bps` + 2 × `fdev_hz` plus the frequency error between the two ends.
  PULSE_SHAPE = 0x0A,  ///< u8, a pulse shape (table below). Default `none`.
  SYNC_WORD = 0x0B,  ///< 1–8 bytes: the sync word, sent and matched as given, first byte first. Required.
  RX_CAPTURE_BYTES = 0x0C,  ///< u8: bytes captured after the sync word, 1…`max_payload_bytes`. Required.
  PREAMBLE_DETECT_BITS = 0x0D,  ///< u8: preamble bits the radio needs before it looks for the sync word (8, 16, 24 or 32), fewer than the sync word has; a radio answers `out_of_range` for a value that is not. Default 8.
  SYNC_TIMEOUT_US = 0x0E,  ///< u32: after a preamble is detected, how long to wait for the sync word before `rx_abort(no_sync_after_preamble)`. 0 = the longest wait the radio supports, at least 1 s, so longer than any preamble it sends (a chip that cannot see a preamble end has no better bound). Default 0.
  RX_MIN_PSDU = 0x0F,  ///< u8, 0…127 (a larger value is `out_of_range`): a received frame whose PHR length (the PSDU length including the FCS) is below this produces no `rx_start`, `rx_frame` or `rx_abort`, whatever `event_mask` says, and is counted in `stats.rx_short`; it still counts as a frame for `rx_scan` (§3.1). Default 0: every frame is reported.
};

/// .ksy enum `info_id`.
enum class InfoId : uint8_t {
  FW_VERSION = 0x01,  ///< ASCII: the firmware's version
  BOARD = 0x02,  ///< ASCII: the name of the board
  RADIO = 0x03,  ///< Radio descriptor, one TLV per radio (layout in the table above)
  EVENT_QUEUE_DEPTH = 0x04,  ///< u8, the largest number of event entries (`rx_start`, `rx_frame`, `rx_abort`, `log` and `rx_overflow`) the co-processor keeps; fewer are kept while replies wait unread, each reply waiting unread taking the place of one event, so that every accepted command has a slot for its reply whatever the host leaves unread (§6)
  RESET_CAUSE = 0x05,  ///< u8, why the co-processor last started or was taken over (reset causes, table below)
  APP_FW_VERSION = 0x06,  ///< ASCII: the firmware version of the application a loader holds. A loader sends it only when the application is valid (§3.3); an application never does
  APP_PROTO = 0x07,  ///< u8 `proto_major`, u8 `proto_minor`: the protocol version the application a loader holds reports in its `ready`. Sent with `app_fw_version`
  APP_VALID = 0x08,  ///< u8, loader only: 1 when the loader holds a valid application, else 0. `app_fw_version` and `app_proto` follow exactly when it is 1 (§3.3)
  MAX_REPLY_MS = 0x09,  ///< u16 LE, loader only: the longest the loader takes to answer any command, in milliseconds, from the last byte of the command, 1 to 30000 (§3.3). A host waits that long for every reply of the loader
  LOADER_LINK = 0x0A,  ///< u8, application only: 1 when the loader serves the link this `ready` goes out on, else 0. An application sends it exactly when it sets device cap `loader_entry`; a loader never does. Each `ready` describes its own link (§3.3)
};

/// .ksy enum `phy_profile`.
enum class PhyProfile : uint8_t {
  IEEE802154_OQPSK_250K = 0x00,  ///< TX: PSDU without FCS (≤ 125 B). RX: PSDU including the received FCS.
  GFSK_RAW = 0x01,  ///< TX: the bytes to send after the sync word, as given. RX: exactly `rx_capture_bytes` bytes after the sync word, whatever their meaning.
};

/// .ksy enum `pulse_shape`.
enum class PulseShape : uint8_t {
  NONE = 0x00,  ///< No pulse shaping: plain FSK
  GAUSSIAN_BT_0_3 = 0x01,  ///< Gaussian filter, BT 0.3
  GAUSSIAN_BT_0_5 = 0x02,  ///< Gaussian filter, BT 0.5
  GAUSSIAN_BT_0_7 = 0x03,  ///< Gaussian filter, BT 0.7
  GAUSSIAN_BT_1_0 = 0x04,  ///< Gaussian filter, BT 1.0
};

/// .ksy enum `rx_stage`.
enum class RxStage : uint8_t {
  SYNC = 0x00,  ///< The sync word or SFD was seen
  PREAMBLE = 0x01,  ///< A preamble was detected and no sync word yet
};

/// .ksy enum `fcs_state`.
enum class FcsState : uint8_t {
  NOT_CHECKED = 0x00,  ///< The profile has no radio FCS; the host checks its own CRC
  OK = 0x01,  ///< The radio's frame check passed
  BAD = 0x02,  ///< The radio's frame check failed
};

/// .ksy enum `chip`.
enum class Chip : uint16_t {
  NRF52840 = 0x01,  ///< Nordic nRF52840
  NRF52833 = 0x02,  ///< Nordic nRF52833
  NRF5340 = 0x03,  ///< Nordic nRF5340
  EFR32MG21 = 0x10,  ///< Silicon Labs EFR32MG21
  EFR32MG24 = 0x11,  ///< Silicon Labs EFR32MG24
  ESP32H2 = 0x20,  ///< Espressif ESP32-H2
  SX1262 = 0x100,  ///< Semtech SX1262
};

/// .ksy enum `rx_abort_reason`.
enum class RxAbortReason : uint8_t {
  NO_END_AFTER_SYNC = 0x01,  ///< A frame whose sync word or SFD was seen but whose end was not, or a frame the radio could not deliver intact
  BAD_PHR = 0x02,  ///< The radio reports a frame whose length field (PHR) is not valid
  TX_STARTED = 0x03,  ///< A `tx` on this radio began while the frame was arriving
  FORCED_RETUNE = 0x04,  ///< An `rx_on` with `force` retuned the radio while the frame was arriving
  NO_SYNC_AFTER_PREAMBLE = 0x05,  ///< A preamble was detected and no sync word followed within `sync_timeout_us`
};

/// .ksy enum `error_code`.
enum class ErrorCode : uint8_t {
  UNKNOWN_TYPE = 0x01,  ///< The `msg_type` is not a command this co-processor knows. `detail`: 0
  MALFORMED = 0x02,  ///< A well-framed command whose body does not match its type's layout (§2.2). `detail`: 0
  OUT_OF_RANGE = 0x03,  ///< A value is outside what the radio or the protocol allows, or `phy_profile` is not the first TLV of a `set_params` or is repeated. `detail`: the TLV id for `set_params`, otherwise the field index (§2.2)
  RADIO_BUSY = 0x04,  ///< The radio is transmitting and the command would change or use it (a second `tx`, a radio-scope `set_params`), or a `get_rssi` arrived during a transmission or while a command waits behind a frame or a transmission (§2.2). `detail`: 0
  NOT_CONFIGURED = 0x05,  ///< `tx`, `rx_on`, `rx_scan` or `get_rssi` before the radio's profile and its required params were set. `detail`: 0
  UNSUPPORTED = 0x06,  ///< The command needs a capability the co-processor or the radio lacks, or a `set_params` TLV is unknown, retired or of another profile than the radio's (§4). `detail`: the TLV id for `set_params`, otherwise the bit of the missing capability
  RADIO_FAULT = 0x07,  ///< The radio chip failed, or it cannot take the reading a `get_rssi` asks for (§3.1). The radio is idle afterwards, whether the error is unsolicited or answers a command. `detail`: a chip-specific code
  PAYLOAD_TOO_LONG = 0x08,  ///< The `tx` payload is longer than the radio's `max_payload_bytes`. `detail`: 0
  NO_SUCH_RADIO = 0x09,  ///< The command names a radio the co-processor does not have. `detail`: the radio index
  LINK_IN_USE = 0x0A,  ///< The command arrived on a link other than the host link (§2.1). `detail`: 0
  CHANNEL_BUSY = 0x0B,  ///< The clear-channel check of a `tx` with `cca` found the channel busy, and nothing was sent. `detail`: the measured level in dBm, as a signed 16-bit value
  NOT_RECEIVING = 0x0C,  ///< `get_rssi` on a configured radio that is neither receiving nor transmitting. `detail`: 0
  WRONG_BOARD = 0x0D,  ///< `fw_begin` with an image for another board than the loader's (§3.3). `detail`: 0
  BAD_IMAGE = 0x0E,  ///< `fw_begin` with a header the loader cannot accept: a header version other than 1, or a length of 0 or one that does not fit (§3.3); a wrong magic is `malformed`. `detail`: 0
  BAD_HASH = 0x0F,  ///< `fw_end` when the SHA-256 of the stored application is not the header's (§3.3); the stored application stays invalid. `detail`: 0
  OUT_OF_ORDER = 0x10,  ///< `fw_data` at an offset other than the next one, or `fw_data` or `fw_end` with no update begun or before the whole application was sent (§3.3). `detail`: 0; the offset the loader expects follows in `expected_offset`
  FLASH_FAIL = 0x11,  ///< The loader could not erase or write its flash (§3.3). The stored application stays invalid. `detail`: a chip-specific code
  NO_APP = 0x12,  ///< `loader_exit` when the loader holds no valid application (§3.3). `detail`: 0
};

/// .ksy enum `reset_cause`.
enum class ResetCause : uint8_t {
  POWER_ON = 0x00,  ///< Power was applied
  PIN = 0x01,  ///< The reset pin was pulled
  WATCHDOG = 0x02,  ///< A watchdog restarted the firmware
  SOFT = 0x03,  ///< A software reset, as after `soft_reset`
  BROWN_OUT = 0x04,  ///< The supply voltage fell too low
  LINK_TAKEOVER = 0x05,  ///< No reboot: a `hello` took over a host link claim that was released or had expired (§2.1). Every `ready` reports it until the next reboot
};

/// .ksy enum `log_level`.
enum class LogLevel : uint8_t {
  ERROR = 0x01,  ///< Something failed
  WARN = 0x02,  ///< Something is wrong and the firmware goes on
  INFO = 0x03,  ///< A normal event worth noting
  DEBUG = 0x04,  ///< Detail for a developer
};

/// Bit masks of .ksy `event_mask` (8 bits; bits not listed are reserved and sent as 0).
namespace event_mask {
static constexpr uint8_t RX_START = uint8_t(1) << 0;  ///< Send `rx_start` events.
static constexpr uint8_t RX_FCS_BAD = uint8_t(1) << 1;  ///< Send `rx_frame` for frames with a bad FCS too.
static constexpr uint8_t RX_ABORT = uint8_t(1) << 2;  ///< Send `rx_abort` events.
static constexpr uint8_t LOG = uint8_t(1) << 3;  ///< Send `log` events.
}  // namespace event_mask

/// Bit masks of .ksy `rx_on_flags` (8 bits; bits not listed are reserved and sent as 0).
namespace rx_on_flags {
static constexpr uint8_t FORCE = uint8_t(1) << 0;  ///< Retune immediately, aborting a reception in progress. Without it a retune waits for the current frame.
}  // namespace rx_on_flags

/// Bit masks of .ksy `tx_flags` (8 bits; bits not listed are reserved and sent as 0).
namespace tx_flags {
static constexpr uint8_t THEN_RX = uint8_t(1) << 0;  ///< After the main frame, return to RX on the same frequency without host involvement.
static constexpr uint8_t HAS_STROBE = uint8_t(1) << 1;  ///< A `strobe` block follows: a strobe is sent before the main frame (radio cap strobe).
static constexpr uint8_t AT_TIME = uint8_t(1) << 2;  ///< Start the main frame at `t_main_start_us` instead of as soon as possible (radio cap at_time).
static constexpr uint8_t CCA = uint8_t(1) << 3;  ///< Check the channel before sending (radio cap cca); `cca_threshold_dbm` follows.
}  // namespace tx_flags

/// Bit masks of .ksy `get_stats` (8 bits; bits not listed are reserved and sent as 0).
namespace get_stats {
static constexpr uint8_t RESET_AFTER_READ = uint8_t(1) << 0;  ///< Set every counter to 0 after the reply is built. `uptime_ms` is a time and is left.
}  // namespace get_stats

/// Bit masks of .ksy `device_caps` (32 bits; bits not listed are reserved and sent as 0).
namespace device_caps {
static constexpr uint32_t BOOTLOADER = uint32_t(1) << 0;  ///< `enter_bootloader` supported
static constexpr uint32_t CONCURRENT_RADIOS = uint32_t(1) << 1;  ///< Radios can receive at the same time; otherwise a command to one radio idles the others
static constexpr uint32_t USB_CDC = uint32_t(1) << 2;  ///< The protocol is also answered on a USB CDC-ACM port (§2.1)
static constexpr uint32_t LOADER_ENTRY = uint32_t(1) << 3;  ///< `enter_loader` supported
}  // namespace device_caps

/// Bit masks of .ksy `radio_caps` (32 bits; bits not listed are reserved and sent as 0).
namespace radio_caps {
static constexpr uint32_t STROBE = uint32_t(1) << 0;  ///< `tx` supports a strobe
static constexpr uint32_t AT_TIME = uint32_t(1) << 1;  ///< `tx.at_time` supported
static constexpr uint32_t RX_SCAN = uint32_t(1) << 2;  ///< `rx_scan` supported
static constexpr uint32_t CCA = uint32_t(1) << 3;  ///< `tx.cca` supported: a clear-channel check on the target frequency right before sending
}  // namespace radio_caps

/// Bit masks of .ksy `phy_profiles` (16 bits; bits not listed are reserved and sent as 0).
namespace phy_profiles {
static constexpr uint16_t IEEE802154_OQPSK_250K = uint16_t(1) << 0;  ///< The radio offers `ieee802154_oqpsk_250k`.
static constexpr uint16_t GFSK_RAW = uint16_t(1) << 1;  ///< The radio offers `gfsk_raw`.
}  // namespace phy_profiles

}  // namespace bridle
