#pragma once

/// @file radio_interface.h
/// @brief Radio abstraction layer for IO-Homecontrol.
/// @ingroup hioc_radio
///
/// Defines the SpiAccess interface for SPI bus access and the RadioDriver abstract
/// class that encapsulates all chip-specific radio operations. This allows the
/// protocol layer to work with different radio chips (SX1276, SX1262, etc.)
/// without knowing the hardware details.

#include "proto_band.h"
#include "proto_frame.h"
#include "proto_rssi.h"
#include "proto_timing.h"
#include "tuning_config.h"
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <iterator>
#include <optional>
#include "esphome/core/hal.h"

namespace esphome {
namespace home_io_control {

/// Protocol line rate. The same 38400 bps every driver programs into its own bitrate register.
static constexpr uint32_t IO868_LINE_RATE_BPS = 38400;
/// Milliseconds per second, for converting a preamble duration to bit periods at the line rate.
static constexpr double IO868_MS_PER_SECOND = 1000.0;

inline constexpr uint8_t RADIO_PACKET_BUFFER_SIZE =
    64;  ///< Scratch buffer size for raw radio packets and recovered frames.

/// @brief Longest a frame arriving on the current channel may hold off an idle-path channel hop,
/// in microseconds.
///
/// Sized to outlast the slowest thing a hop could destroy. On the software-PHY chips that is the
/// fixed-length RX_DONE, which lands 48 raw bytes = 10.0 ms after the sync word
/// (SOFT_PHY_RX_PROBE_PACKET_LEN at 38400 bps; a static_assert in radio_soft_phy_driver_base.h
/// ties this constant to that arithmetic, since neither header can see the other's constants).
/// On the SX1276 in its own IoHomeOn mode it is the frame's own air time, at most ~9.4 ms for the longest possible
/// frame. 12 ms covers both with margin for poll granularity.
///
/// It is a *bound*, not a target: every mechanism that sets the holdoff is expected to clear it
/// early, and the bound exists only so that a sync detection with no frame behind it — noise, a
/// truncated burst, a peer that gave up — cannot wedge channel hopping permanently.
inline constexpr uint32_t RX_HOP_HOLDOFF_US = 12000;

/// Sentinel `tcxo_voltage` code (YAML `none`) for a board with a bare crystal and no TCXO. The
/// SX1262 and LR1121 drivers skip all DIO3/TCXO programming when they see it and calibrate off
/// the plain crystal. Cannot collide with the real 0-based voltage codes (0x00-0x07).
inline constexpr uint8_t TCXO_VOLTAGE_NONE = 0xFF;

/// @brief Human-readable voltage for a `tcxo_voltage` code, for the config dump.
/// @param code 0-based chip voltage code (0x00 = 1.6 V .. 0x07 = 3.3 V) or @ref TCXO_VOLTAGE_NONE.
/// @return A static string; `"unknown"` for a code outside the table.
///
/// Mirrors TCXO_VOLTAGE_OPTIONS in `hub_validators.py`, the YAML-side source of truth for the codes.
[[nodiscard]] inline const char *tcxo_voltage_label(uint8_t code) {
  // Index = the 0-based chip voltage code.
  static constexpr const char *LABELS[] = {"1.6 V", "1.7 V", "1.8 V", "2.2 V", "2.4 V", "2.7 V", "3.0 V", "3.3 V"};
  if (code == TCXO_VOLTAGE_NONE)
    return "none (bare crystal)";
  return code < std::size(LABELS) ? LABELS[code] : "unknown";
}

/// @brief Which RF front-end module (if any) sits between the SX1262 and the antenna.
///
/// Selects two things: which of vfem_pin/fem_en_pin/fem_pa_pin the SX1262 driver's config-time
/// validation requires present (see FEM_REQUIRED_PINS, components/home_io_control/hub_validators.py),
/// and which level fem_pa_pin is driven to for the duration of a transmission
/// (fem_tx_active_level_(), radio_sx1262.cpp). It never supplies a GPIO number -- every board
/// package spells its own pins out explicitly, the same as every other radio pin in this schema.
/// GC1109 and KCT8103L share one control polarity and one code path with nothing distinguishing
/// them but their TX-gain estimate; XY16P35's LNA-control pin is active-HIGH-on-*receive*
/// (the inverse sense), the one place this enum's value actually changes what gets written to a
/// pin, via a single polarity flip rather than a structural branch. `NONE` is the default: no
/// FEM behaviour is applied, and a configured fem_pa_pin (if any) is simply strapped HIGH once at
/// init and never touched again -- the shape every raw-pin config on a non-FEM board already
/// used before this enum existed.
enum class FemProfile : uint8_t {
  NONE = 0,  ///< No FEM, or a board with the FEM pins wired but no behaviour profile set --
             ///< see the NONE-specific note in fem_set_tx_mode_()'s doc comment.
  GC1109,    ///< Heltec WiFi LoRa 32 V4.2 -- Geo-chip GC1109. Mode pin active-HIGH during TX.
  KCT8103L,  ///< Heltec WiFi LoRa 32 V4.3 / V4 R8 -- Kangxi KCT8103L. Mode pin active-HIGH during TX.
  XY16P35,   ///< LilyGO T-Beam 1W SX1262 (868 MHz). Names the RF module, not a bare FEM IC --
             ///< no single chip inside it is independently identifiable as "the FEM chip" from
             ///< anything published. Mode pin active-LOW during TX -- the one profile with
             ///< inverted polarity; see fem_tx_active_level_().
};

/// Interface for SPI bus access.
/// The ESPHome component implements this by delegating to its SPIDevice methods,
/// allowing radio drivers to perform SPI transactions without depending on the
/// ESPHome SPI framework directly.
/// @ingroup hioc_radio
class SpiAccess {
 public:
  virtual ~SpiAccess() = default;
  /// Enable the SPI bus (assert CS low).
  virtual void spi_enable() = 0;
  /// Disable the SPI bus (deassert CS).
  virtual void spi_disable() = 0;
  /// Transfer one byte full‑duplex (MOSI→MISO).
  /// @param data Byte to send.
  /// @return Byte received from MISO.
  virtual uint8_t spi_transfer(uint8_t data) = 0;
  /// Write one byte (MOSI only, MISO ignored).
  /// @param data Byte to send.
  virtual void spi_write(uint8_t data) = 0;
  /// Read one byte (MISO only, MOSI driven with 0).
  /// @return Byte received.
  virtual uint8_t spi_read() = 0;
};

/// @brief Abstract byte-stream interface for radios reached over a serial link.
///
/// The counterpart of @ref SpiAccess for a radio behind a UART (or any reliable, in-order byte
/// stream): the driver reads and writes bytes without depending on the ESPHome UART framework,
/// and host tests replace the link with a scripted double. The component that owns the link
/// implements it.
/// @ingroup hioc_radio
class ByteStreamAccess {
 public:
  /// The line rate of the Bridle UART the spec fixes (§2.1), in baud.
  static constexpr uint32_t DEFAULT_BAUD_RATE = 1000000;

  virtual ~ByteStreamAccess() = default;
  /// Bytes that can be read now without waiting.
  [[nodiscard]] virtual size_t available() = 0;
  /// Read up to `max` of the bytes that are available; never waits.
  /// @return Bytes copied into `buf` (0 when none are available).
  virtual size_t read(uint8_t *buf, size_t max) = 0;
  /// Queue `n` bytes for sending. May return before they have left the link; see @ref flush.
  virtual void write(const uint8_t *buf, size_t n) = 0;
  /// Block until every queued byte has left the link.
  virtual void flush() = 0;
  /// The link's line rate in baud (8N1: ten bit times a byte). A driver derives the UART time of
  /// its commands from it. @ref DEFAULT_BAUD_RATE unless the stream knows better.
  [[nodiscard]] virtual uint32_t baud_rate() const { return DEFAULT_BAUD_RATE; }
};

/// Configuration for transmitting a packet: carrier frequency, preamble length, wake-up level and
/// clear-channel check.
struct RadioTxConfig {
  uint32_t freq_hz{FREQ_CH2};             ///< Carrier frequency in Hz.
  uint16_t preamble_len{SHORT_PREAMBLE};  ///< Preamble length in symbol periods (bytes).
  /// Wake-up level the receiver needs (tx_wake_for()). A driver whose receivers are woken by the
  /// preamble length alone may ignore it: `preamble_len` already carries the same decision.
  TxWake wake{TxWake::NONE};
  /// If set, send only if the energy on `freq_hz`, measured right before the first transmitted
  /// symbol, is below this level (dBm); otherwise send_packet() reports CHANNEL_BUSY and sends
  /// nothing. Unset: send without a check.
  std::optional<int16_t> cca_threshold_dbm;
};

/// A signal a bench can ask a radio for that is no io frame (RadioDriver::transmit_test_signal()).
enum class TestSignal : uint8_t {
  CARRIER,   ///< An unmodulated carrier.
  PREAMBLE,  ///< The modulated preamble alone, with no sync word and no payload.
};

/// What send_packet() did with a frame.
struct TxResult {
  enum class Status : uint8_t {
    SENT,          ///< The frame went out.
    CHANNEL_BUSY,  ///< The clear-channel check found the channel busy; nothing was sent.
    FAILED,        ///< The radio could not send (invalid frame, TX timeout).
    NO_READING,    ///< The clear-channel check got no reading; nothing was sent, and it says nothing about the
                   ///< channel (ADR 0135).
  };
  Status status{Status::FAILED};
  int16_t cca_level_dbm{0};  ///< The level the clear-channel check measured; set with CHANNEL_BUSY.

  [[nodiscard]] bool sent() const { return this->status == Status::SENT; }
  [[nodiscard]] static TxResult ok() { return {Status::SENT, 0}; }
  [[nodiscard]] static TxResult failed() { return {Status::FAILED, 0}; }
  [[nodiscard]] static TxResult channel_busy(int16_t level_dbm) { return {Status::CHANNEL_BUSY, level_dbm}; }
  [[nodiscard]] static TxResult no_reading() { return {Status::NO_READING, 0}; }
};

/// Bytes of a firmware version or board name in RadioFirmwareInfo, terminator included.
inline constexpr size_t RADIO_FIRMWARE_TEXT_BYTES = 40;

/// What a radio that can replace its own firmware reports about it (RadioDriver::firmware_info()).
///
/// Chip-neutral: the hub compares these fields with the firmware it carries and never asks which protocol the radio
/// speaks. Text fields are terminated and cut to the driver's own limit.
struct RadioFirmwareInfo {
  /// The radio has a firmware this hub can replace: the driver knows how, and the link to the radio reaches the part
  /// that takes a new one.
  bool updatable{false};
  /// The radio runs the small stage that takes a new firmware, not the firmware itself (it is not a radio now).
  bool in_loader{false};
  /// The radio's firmware speaks a protocol version this hub refuses: nothing else of it is known (version and board
  /// stay empty), and an update through the loader is the one way out; whether a loader exists the update finds out.
  bool version_refused{false};
  /// The firmware stored on the radio is valid and would start. False only in the loader after an update that did not
  /// finish.
  bool firmware_valid{true};
  /// Version of the running firmware (stored firmware while in the loader); empty when there is none.
  char version[RADIO_FIRMWARE_TEXT_BYTES]{};
  /// The board's name as the radio states it; empty when the radio states none.
  char board[RADIO_FIRMWARE_TEXT_BYTES]{};

  /// Two reports are equal when every flag and both texts are (the texts up to their terminator).
  [[nodiscard]] bool operator==(const RadioFirmwareInfo &other) const {
    return this->updatable == other.updatable && this->in_loader == other.in_loader &&
           this->version_refused == other.version_refused && this->firmware_valid == other.firmware_valid &&
           std::strncmp(this->version, other.version, RADIO_FIRMWARE_TEXT_BYTES) == 0 &&
           std::strncmp(this->board, other.board, RADIO_FIRMWARE_TEXT_BYTES) == 0;
  }
};

/// The one party a RadioDriver tells when its state changes (RadioDriver::set_state_listener()).
///
/// Chip-neutral: "the state" is the answer of RadioDriver::is_failed() and of RadioDriver::firmware_info(), and any
/// state a later driver adds. The call carries no payload; the listener reads what it needs from the driver.
class RadioStateListener {
 public:
  virtual ~RadioStateListener() = default;

  /// @brief The driver's state is not what it was at the previous call (or, for the first call, at construction).
  ///
  /// Called from inside the driver's own methods, in the middle of radio work (a send that times out, an update
  /// step). An implementation records that the state changed and returns: it starts no radio work, publishes nothing
  /// and does not call back into the driver for anything but a read.
  virtual void on_radio_state_changed() = 0;
};

/// How RadioDriver::update_firmware() ended.
enum class FirmwareUpdateStatus : uint8_t {
  DONE,             ///< The new firmware runs and the radio is configured again.
  UNSUPPORTED,      ///< The radio cannot update itself (the default of a driver without the capability).
  NOT_UPDATABLE,    ///< The link does not reach the update stage, or the radio is not in a state to start one.
  IMAGE_REFUSED,    ///< The hub's own check of the image failed: no header, another board, a protocol this
                    ///< hub would not accept afterwards.
  NO_LOADER,        ///< The radio's firmware says it has no update stage that serves this link: the radio needs one
                    ///< install by other means (its own USB port, for example) before the hub can update it.
  ENTER_FAILED,     ///< The radio did not go into its update stage; it still runs its firmware.
  BEGIN_FAILED,     ///< The update stage did not take the image header.
  TRANSFER_FAILED,  ///< A chunk was refused or never answered; the radio stays in its update stage.
  VERIFY_FAILED,    ///< The radio's own check of the stored firmware failed; it stays in its update stage.
  START_FAILED,     ///< The firmware was accepted, but the radio did not come back as a radio.
};

/// The result of RadioDriver::update_firmware().
struct FirmwareUpdateResult {
  FirmwareUpdateStatus status{FirmwareUpdateStatus::UNSUPPORTED};
  uint32_t bytes_sent{0};   ///< Bytes of the firmware the radio acknowledged before the update ended.
  uint32_t bytes_total{0};  ///< Bytes of the firmware.
  uint32_t resends{0};      ///< Chunks that had to be sent again because their answer was lost.
  [[nodiscard]] bool done() const { return this->status == FirmwareUpdateStatus::DONE; }
};

/// A short name of @p status for log lines and event messages.
[[nodiscard]] const char *firmware_update_status_name(FirmwareUpdateStatus status);

/// @brief RadioRxPacket::corrected_bit of a frame no bit was changed in.
static constexpr int16_t RX_NOT_CORRECTED = -1;

/// Raw packet received from the radio.
struct RadioRxPacket {
  uint32_t freq_hz{0};                       ///< Frequency the packet was received on (Hz).
  uint8_t len{0};                            ///< Length of packet in bytes.
  uint8_t data[RADIO_PACKET_BUFFER_SIZE]{};  ///< Raw packet data buffer.
  /// True when the driver saw a frame arrive whose CRC did not match (shaped like a frame, see
  /// is_damaged_decode()); `data` then holds raw bytes that parse() rejects. Only drivers that see damaged
  /// frames set it (the software PHYs and the 868 MHz co-processor path); a driver that drops them in the chip
  /// leaves it false. A driver sets it on every packet it hands over, so a reused packet carries no stale mark.
  bool damaged{false};
  /// Where the driver changed one bit to make the CRC match (ADR 0171), or RX_NOT_CORRECTED. The number is
  /// `byte * 8 + bit` over the frame's bytes followed by its two CRC bytes, `bit` 0 being the one that arrived first
  /// in its byte. Only a driver that was armed with RadioDriver::arm_rx_bit_correction() sets it, and only on a
  /// blocking wait. A driver sets it on every packet it hands over, so a reused packet carries no stale mark.
  int16_t corrected_bit{RX_NOT_CORRECTED};

  /// @brief Whether the driver corrected one bit of this frame to make its CRC match.
  [[nodiscard]] bool corrected() const { return corrected_bit != RX_NOT_CORRECTED; }
};

/// Diagnostic capture from a radio operation.
///
/// Populated after every wait_for_packet / check_for_packet. Contains both the
/// raw bytes reported by the chip (before any protocol-specific recovery) and
/// the parsed frame handed to the protocol layer.
struct RadioCaptureInfo {
  bool valid{false};          ///< True if capture is valid.
  bool blocking_wait{false};  ///< True if captured during a blocking wait.
  bool rx_done{false};        ///< True if RxDone IRQ fired.
  bool crc_error{false};      ///< True if a CRC error was detected. Chip-dependent: some drivers cannot report
                              ///< CRC failures — see the concrete driver's capture documentation.
  uint32_t timestamp_ms{0};   ///< Timestamp of capture (millis).
  uint32_t freq_hz{0};        ///< RF frequency of capture (Hz).
  int16_t rssi_dbm{0};        ///< Received signal strength (dBm) of this frame; meaningful only when rssi_known.
  bool rssi_known{true};      ///< False when the driver could not take this frame's own level (see rssi_or_unknown()).
  uint16_t irq_status{0};     ///< Raw IRQ status register value.
  uint8_t irq_flags1{0};      ///< IRQ flags group 1 (chip-specific).
  uint8_t irq_flags2{0};      ///< IRQ flags group 2 (chip-specific, includes CRC flag).
  uint8_t packet_status{0};   ///< Packet status byte (chip-specific).
  uint8_t rx_offset{0};       ///< RX buffer offset where the frame starts (0 for chips without offset reporting).
  uint8_t reported_len{0};    ///< Length reported by the radio chip.
                              // raw[] preserves the chip-reported bytes before any driver-specific recovery, while
                              // frame[] stores the bytes handed to parse(). Keeping both makes it possible to compare
                              // one driver's recovery output against reference captures from another.
  uint8_t raw_len{0};         ///< Number of valid bytes in raw[].
  uint8_t frame_len{0};       ///< Number of valid bytes in frame[].
  uint8_t raw[RADIO_PACKET_BUFFER_SIZE]{};    ///< Raw radio buffer bytes.
  uint8_t frame[RADIO_PACKET_BUFFER_SIZE]{};  ///< Parsed protocol frame bytes.

  /// The frame's signal strength for a consumer that stores or prints it: the level of the frame
  /// itself, taken while it was on air, or `RSSI_UNKNOWN_DBM`. A reading that belongs to another
  /// reception or to the channel's noise floor is never reported as the frame's level, so a value
  /// from here can be trusted and an unknown one is skipped or shown as "n/a".
  [[nodiscard]] int16_t rssi_or_unknown() const { return this->rssi_known ? this->rssi_dbm : RSSI_UNKNOWN_DBM; }
};

/// Abstract radio driver for IO-Homecontrol.
///
/// Encapsulates all chip-specific operations: initialization, packet TX/RX,
/// frequency control, and mode switching. Concrete implementations (RadioSX1276,
/// RadioSX1262, RadioLR1121) handle the register-level details for each chip.
/// @ingroup hioc_radio
class RadioDriver {
 public:
  explicit RadioDriver(InternalGPIOPin *rst_pin = nullptr) : rst_pin_(rst_pin) {}
  virtual ~RadioDriver() = default;

  /// Initialize the radio hardware. Returns true on success.
  virtual bool init() = 0;

  /// Send a packet using the specified carrier frequency and preamble settings.
  /// The driver is responsible for appending the protocol CRC on the air
  /// (in hardware or software, depending on the chip). With `tx_config.cca_threshold_dbm` set, the
  /// driver first measures the energy on `tx_config.freq_hz` itself — retuning there if the
  /// receiver is elsewhere — and reports CHANNEL_BUSY instead of sending when it is at or above
  /// the threshold.
  ///
  /// Whatever the result, the receiver is running when it returns: the hub keeps listening and its
  /// next clear-channel check needs a live level. A transmission that failed must not leave the
  /// chip in standby or transmit. A radio that refuses a command without changing anything (a
  /// co-processor, ADR 0135) keeps the state it had before the send: the receiver runs when it ran
  /// before, and the hub's next wait or idle pass restores it otherwise.
  /// @return SENT, CHANNEL_BUSY (with the measured level) or FAILED.
  virtual TxResult send_packet(const uint8_t *data, uint8_t len, const RadioTxConfig &tx_config) = 0;

  /// Wait (blocking) for a packet with timeout. Returns true if a packet was received.
  /// Contract:
  /// - Clears last_capture_ and output packet before waiting.
  /// - On success: populates packet and last_capture_, returns true.
  /// - On timeout/failure: may populate last_capture_ for diagnostics, returns false.
  /// - Radio remains in RX mode on return (regardless of outcome).
  virtual bool wait_for_packet(RadioRxPacket &packet, uint32_t timeout_ms) = 0;

  /// Non-blocking check for a received packet. Called from loop().
  /// Returns true if a packet was read into packet.
  /// Contract:
  /// - Returns false immediately if no DIO interrupt has fired.
  /// - On success: populates packet and last_capture_, returns true.
  /// - On failure: may populate last_capture_ for diagnostics, returns false.
  virtual bool check_for_packet(RadioRxPacket &packet) = 0;

  /// Level on @p freq_hz right now, for a clear-channel check that takes several readings before a
  /// send (ExchangeEngine): retunes the receiver (retune_for_reading()) to the channel when reading_needs_retune(),
  /// waits cca_settle_us() for the reading to describe it, then reads read_rssi(). The radio stays in RX on that
  /// channel.
  /// @param freq_hz Channel to measure.
  /// @return RSSI in dBm, or nothing when the radio has no reading (see read_rssi()).
  std::optional<int16_t> measure_channel_level(uint32_t freq_hz);

  /// Wait after a retune before an RSSI reading describes the new channel (a per-chip constant; zero
  /// for a radio that holds the reply until the reading is taken).
  [[nodiscard]] virtual uint32_t cca_settle_us() const = 0;

  /// Read instantaneous RSSI (in dBm) on the current channel, while in RX mode. Drivers take their
  /// clear-channel reading inside send_packet() with it, and the idle hop feeds it to the board's
  /// quiet level (ADR 0096), so both sit on the same scale.
  /// @return RSSI in dBm (negative value), or nothing when the radio could not take a reading (a
  ///         co-processor that is busy, faulted or silent; ADR 0135). A chip read over SPI always has
  ///         one. The caller never reads a missing reading as a quiet or a busy channel.
  virtual std::optional<int16_t> read_rssi() = 0;

  /// Whether measure_channel_level() sends retune_for_reading() before a reading of @p freq_hz. The default is
  /// whether the recorded frequency is another: a receiver the host last tuned to @p freq_hz is on it. A radio that
  /// retunes through a co-processor cannot know that (a scan hides the channel it is on, and an earlier retune may
  /// still wait behind a frame), so it overrides this and asks for the retune unless its newest command already is that
  /// retune.
  [[nodiscard]] virtual bool reading_needs_retune(uint32_t freq_hz) const { return this->current_freq_ != freq_hz; }

  /// @brief Check if sync word has been detected (while in RX).
  /// Used to gate frequency hopping — prevents hopping away mid-frame.
  virtual bool is_sync_detected() = 0;

  /// @brief Check if preamble has been detected (while in RX).
  /// Used together with sync detection to gate frequency hopping.
  virtual bool is_preamble_detected() = 0;

  /// @brief Return the preamble length for response/continuation frames.
  ///
  /// Callers use this instead of hardcoding SHORT_PREAMBLE for any frame sent as
  /// an immediate reply within an exchange (challenge responses, key transfers,
  /// and any future non-START continuation frames — i.e. tight RX→TX turnaround).
  ///
  /// The default is the protocol's standard SHORT_PREAMBLE. A driver that applies the
  /// `response_preamble_ms` tuning (see @ref apply_tuning) returns that duration converted by
  /// @ref preamble_bytes_for_ms.
  ///
  /// @return Preamble length in bytes.
  [[nodiscard]] virtual uint16_t response_preamble() const { return SHORT_PREAMBLE; }

  /// @brief The band this radio is on.
  ///
  /// Describes where the protocol's three channels lie on air, which of them may wake a low-power
  /// receiver and the busy limit before the board's quiet level is known. The hub reads it and
  /// tests no band itself. The default is the 868 MHz band.
  /// @return The band; the reference stays valid for the driver's lifetime.
  [[nodiscard]] virtual const IoBand &band() const { return IO_868_BAND; }

  /// @brief Bit periods one programmed preamble byte occupies on air.
  ///
  /// The one chip fact every preamble duration is converted with: a coder that frames each
  /// preamble byte like a data byte sends more bit periods per byte than a raw byte stream. Every
  /// preamble is set as a duration and reaches the radio as `preamble_bytes_for_ms()` of this.
  /// @return Bit periods per programmed preamble byte (8 for a raw stream).
  [[nodiscard]] virtual uint8_t preamble_bits_per_byte() const = 0;

  /// @brief Programmed preamble bytes that last @p ms milliseconds on air on this radio.
  ///
  /// Every preamble the hub sends is set as a duration (ADR 0097) and converted here, at the
  /// protocol line rate and this driver's @ref preamble_bits_per_byte, so one setting gives the
  /// same time on air on every radio. Rounded to the nearest byte and clamped to 1..65535.
  /// @param ms Duration in milliseconds.
  /// @return Preamble length in programmed bytes, as `RadioTxConfig::preamble_len` takes it.
  [[nodiscard]] uint16_t preamble_bytes_for_ms(float ms) const;

  /// @brief Duration in milliseconds of @p bytes programmed preamble bytes on this radio.
  ///
  /// The inverse of @ref preamble_bytes_for_ms, used to turn a legacy byte-denominated setting
  /// into the duration it has always given on this radio.
  /// @param bytes Preamble length in programmed bytes.
  /// @return Duration in milliseconds.
  [[nodiscard]] float preamble_ms_for_bytes(uint16_t bytes) const;

  /// @brief Apply runtime tuning parameters to the driver.
  ///
  /// Each driver consumes only the fields it understands; the default is a no-op for
  /// chips with no runtime-tunable radio parameters. This keeps the hub free of
  /// chip-specific tuning knowledge — it hands over the whole config and lets the
  /// driver pick what it needs.
  /// @param tuning Current tuning configuration.
  virtual void apply_tuning(const TuningConfig &tuning) {}

  /// @brief Allow the next blocking waits to hand over a frame with one corrected bit (ADR 0171), or stop that.
  ///
  /// While armed, a reception whose CRC fails may be returned as the frame it would be with one bit flipped, marked
  /// by RadioRxPacket::corrected_bit. A radio that never sees a damaged frame ignores it; only blocking waits ever
  /// correct, never the idle `check_for_packet()`. The default does nothing.
  /// @param armed true to allow the correction, false to end it.
  virtual void arm_rx_bit_correction(bool armed) {}

  /// @brief Whether this radio can carry @p tuning.
  ///
  /// The hub asks before it keeps a tuning value that the radio's own limits could make useless, at setup (after
  /// @ref init) and again whenever a numeric value changes at runtime (no select option is a value a radio limits).
  /// A radio that refuses logs why, naming the value and the limit; the
  /// hub then fails setup, or at runtime restores the previous value and does not apply the new one. A radio whose
  /// limits it cannot know before @ref init, or that has none, accepts. The default accepts everything.
  /// @param tuning The tuning as it would be after the change.
  /// @return true when the radio can carry it.
  [[nodiscard]] virtual bool accepts_tuning(const TuningConfig &tuning) const { return true; }

  /// @brief Per-channel dwell for a rotating listen that does not name its own dwell.
  ///
  /// Every @ref ListenPolicy::ROTATE_ALL_CHANNELS or @ref ListenPolicy::ROTATE_SKIPPING_REQUEST
  /// listen falls back to this when @ref ListenSpec::dwell_ms is left at 0 — which is every call
  /// site today: pairing discovery and the broadcast roll-call both rotate, and neither has a
  /// measured reason to dwell differently from the other. The right dwell is inherently
  /// chip-specific — it depends on how fast the chip can retune (fast hop vs. a
  /// standby→retune→RX cycle) — so there is no generic default: each driver must return its
  /// value, normally from its user-facing tuning field. This answers a chip question ("how long
  /// must this radio sit on a channel before it can hear anything at all"), never a protocol one
  /// — a loop with a measured reason to dwell differently sets @ref ListenSpec::dwell_ms instead
  /// of asking for a second driver virtual.
  /// @param tuning Current tuning configuration.
  /// @return Dwell length in milliseconds.
  [[nodiscard]] virtual uint16_t hop_dwell_ms(const TuningConfig &tuning) const = 0;

  /// @brief Whether the chip re-enters RX fast enough after a TX to catch an
  /// immediate reply through the standard exchange wait.
  ///
  /// Some chips need a standby/settle cycle between TX and RX, so a device's
  /// immediate response (e.g. the pairing key-confirm 0x33) can arrive while the
  /// receiver is still settling and be lost. Callers choose between the standard
  /// exchange wait and a dedicated wait-and-retrigger strategy based on this.
  /// There is no safe generic default — each driver must declare it.
  /// @return true if an immediate reply after TX is reliably received.
  [[nodiscard]] virtual bool has_fast_tx_rx_turnaround() const = 0;

  /// @brief How long send_packet() with this length and config keeps the radio transmitting,
  /// wake-up included.
  ///
  /// The exchange engine counts it against the exchange budget before it starts a try, so a try
  /// whose transmission would end past the budget is not started. There is no generic default:
  /// the estimate depends on the chip's line coding and wake-up mechanism, so each driver declares
  /// it.
  /// @param len Frame length in bytes, as handed to send_packet().
  /// @param cfg The transmission's config.
  /// @return Transmit time in microseconds.
  [[nodiscard]] virtual uint32_t tx_air_time_us(uint8_t len, const RadioTxConfig &cfg) const = 0;

  /// @brief The longest the hub's own readings of a request's channel check take on this radio, in
  /// whole milliseconds.
  ///
  /// The check is CHANNEL_CHECK_READINGS minus one readings with their gaps, taken before
  /// send_packet() (ADR 0096); how long one reading takes depends on the radio and on how the hub
  /// reaches it. The exchange engine counts it against the exchange budget through attempt_cost(),
  /// so the plan and the guard see the time a check really takes. There is no generic default: a
  /// radio states what its own bench measurement gave.
  /// @return Upper bound of the check in milliseconds.
  [[nodiscard]] virtual uint32_t channel_check_ms() const = 0;

  /// @brief The longest the setup around a transmit takes on this radio, in whole milliseconds,
  /// beyond tx_air_time_us(): frequency hop, bus or link traffic and the radio's own last reading
  /// inside send_packet().
  ///
  /// Counted against the exchange budget through attempt_cost(); a frame sent without a channel
  /// check (the 0x3D answer to a challenge) pays this part only. There is no generic default.
  /// @return Upper bound of the setup in milliseconds.
  [[nodiscard]] virtual uint32_t tx_setup_ms() const = 0;

  /// @brief The two times above as the value the attempt plan and the budget guard add to every
  /// attempt (decisions::attempt_fits()).
  [[nodiscard]] AttemptCost attempt_cost() const {
    return AttemptCost{.channel_check_ms = this->channel_check_ms(), .setup_ms = this->tx_setup_ms()};
  }

  /// @brief Let the radio scan the hop channels by itself while the hub is idle.
  ///
  /// Called on every idle `loop()` pass. A driver whose radio can scan the hop channels by itself
  /// starts or keeps that scan and returns true; the hub then does no host-side hopping for that
  /// pass. Any explicit retune (`change_frequency()`, a transmission, a listen) ends the scan, and
  /// the next idle pass starts it again. The default returns false: the hub hops from the host.
  /// @return true if the radio is scanning by itself.
  virtual bool run_idle_scan() { return false; }

  /// Change the carrier frequency using fast hop (no standby transition needed).
  virtual void change_frequency(uint32_t freq_hz) = 0;

  /// Retune to @p freq_hz so that measure_channel_level() can read it. Contract: the receiver is on
  /// @p freq_hz when this returns or, for a radio that retunes through a co-processor, as soon as the
  /// command is processed; a frame in progress on the old channel may be dropped, because the reading
  /// must not wait for it. The default is change_frequency(): the SPI radios retune at once.
  virtual void retune_for_reading(uint32_t freq_hz) { this->change_frequency(freq_hz); }

  /// Transmit a bench test signal for `duration_ms` and return to standby. For measurements a frame cannot
  /// give (a bare carrier, a preamble of a known length): never called by the hub itself, only by a
  /// bench configuration that has set `set_radio_test_mode(true)`. Blocks for the duration. When it returns
  /// the radio is in standby and the next frame is modulated as before: a driver restores whatever the test
  /// signal changed. The default offers nothing.
  /// @param signal What to transmit.
  /// @param freq_hz Carrier frequency in Hz.
  /// @param duration_ms How long the signal is on air, in ms.
  /// @return true if the signal was sent; false if this driver cannot send it or the radio refused.
  virtual bool transmit_test_signal(TestSignal signal, uint32_t freq_hz, uint32_t duration_ms) {
    (void) signal;
    (void) freq_hz;
    (void) duration_ms;
    return false;
  }

  /// Switch to continuous receive mode.
  virtual void set_mode_rx() = 0;

  /// Switch to standby mode.
  virtual void set_mode_standby() = 0;

  /// Returns true if the radio failed to initialize or encountered a fatal error.
  /// @return true once a driver has latched a failure with @ref fail_; the state is sticky.
  [[nodiscard]] virtual bool is_failed() const { return this->failed_; }

  /// @brief Get a human‑readable chip name.
  /// @return Short lowercase identifier (e.g. "sx1276").
  [[nodiscard]] virtual const char *chip_name() const = 0;

  /// @brief Short, human-readable reason the driver latched @ref is_failed, or `nullptr` if it has not.
  ///
  /// The first recorded reason wins, so it names the root cause rather than a later cascade (a dead
  /// chip makes every later transaction fail too). Always a string literal: it outlives the driver,
  /// which the hub deletes when init() fails. The hub prints it from dump_config, so it reaches log
  /// clients that connect after boot and never saw the driver's own ESP_LOGE at the failure site.
  [[nodiscard]] const char *failure_reason() const { return this->failure_reason_; }

  // === State changes ===

  /// @brief Register the party that is told when the driver's state changes (one slot; null removes it).
  ///
  /// The listener is called whenever the answer of @ref is_failed or of @ref firmware_info differs from what it was at
  /// the previous call, and at no other time: a call that leaves both as they were stays silent, and several
  /// changes made inside one driver step arrive as one call. Setting a listener does not call it.
  /// @param listener Must outlive the driver; the hub, which owns both, is the only caller.
  void set_state_listener(RadioStateListener *listener) { this->state_listener_ = listener; }

  // === Firmware update (a radio that carries a loader) ===

  /// @brief What the radio says about its own firmware, for a decision whether to offer an update.
  /// @return The default (`updatable` false) for every radio that cannot replace its own firmware.
  [[nodiscard]] virtual RadioFirmwareInfo firmware_info() const { return {}; }

  /// @brief Replace the radio's firmware with @p image over the link the radio is on.
  ///
  /// One blocking operation that feeds the watchdog and may take half a minute. The driver reads the image, checks it
  /// against the radio and refuses what the radio would refuse. A failure that leaves the radio in its update stage
  /// leaves the driver there too: it is not a radio until the next call succeeds. The hub holds its busy state around
  /// the call, and no exchange runs meanwhile.
  /// @param image The image file as the firmware release names it, header first.
  /// @param size Its length in bytes.
  virtual FirmwareUpdateResult update_firmware(const uint8_t *image, size_t size) { return {}; }

  /// Optional board front-end-module (external PA/LNA) summary emitted from dump_config, as its own
  /// section ahead of dump_debug(). The front end belongs to the board rather than to the radio
  /// chip, so it gets its own section instead of sharing the chip's diagnostic block.
  virtual void dump_front_end() {}

  /// Optional chip-specific diagnostics emitted from dump_config.
  virtual void dump_debug() {}

  /// @brief Get the current RF frequency.
  /// @return Frequency in Hz.
  [[nodiscard]] uint32_t get_current_freq() const { return this->current_freq_; }
  /// @brief Get the most recent radio capture info.
  /// @return const reference to RadioCaptureInfo.
  [[nodiscard]] const RadioCaptureInfo &get_last_capture() const { return this->last_capture_; }

  /// @brief Reset the diagnostic capture buffer.
  ///
  /// Public because ExchangeEngine blanks it at the start of every exchange: the radio only clears
  /// this buffer when it actually begins a listen, so without an explicit reset a fully-silent
  /// exchange's failure report would inherit the *previous* exchange's capture (frame length, RSSI,
  /// IRQ bits) and claim "we heard something" when nothing was on air.
  void clear_last_capture() { this->last_capture_ = RadioCaptureInfo{}; }

  /// @brief True while a frame, or the start preamble ahead of one, is arriving on the current channel
  /// and retuning would lose it.
  ///
  /// Consulted by ExchangeEngine::maybe_hop() — the idle-path hop — which is purely time-gated and
  /// otherwise fires on essentially every loop() pass (issue #81). Not consulted by
  /// hop_frequency() itself: the blocking listen() loop does its own, differently-shaped gating
  /// through preamble_or_sync_incoming(), and a caller that asked for a hop explicitly must get one.
  ///
  /// The default implementation is the recorded-state one: a driver reports a reception by calling
  /// note_reception_in_progress_() from wherever it can actually observe one, and the holdoff
  /// expires by itself after RX_HOP_HOLDOFF_US. That default is correct for any driver whose RX
  /// path passes through check_for_packet() while the frame is still arriving. A start preamble
  /// whose sync word is still to come counts as a reception too, for a bounded time so that a
  /// detection on noise cannot park the receiver: a driver that can see one overrides this and
  /// reads the chip at hop time — see RadioSX1276, SoftPhyDriverBase and RadioSX1276Software.
  ///
  /// Non-const because it expires its own latch, and because an override may do SPI.
  [[nodiscard]] virtual bool reception_in_progress() {
    if (!this->rx_hold_armed_)
      return false;
    if (micros() - this->rx_hold_since_us_ >= RX_HOP_HOLDOFF_US) {
      this->rx_hold_armed_ = false;
      return false;
    }
    return true;
  }

  /// Set by the ISR when DIO fires. Using access helpers instead of touching the flag directly
  /// keeps the ISR/main-loop handoff explicit and lets ESP32 builds use atomic storage.
  [[nodiscard]] bool is_dio_fired() const {
#if defined(ESP32) || defined(ARDUINO_ARCH_ESP32)
    return this->dio_fired_.load(std::memory_order_acquire);
#else
    return this->dio_fired_;
#endif
  }

  void clear_dio_fired() {
    // The wait/check loops clear the latch only after they have observed it. That avoids losing
    // an edge when TX completion and the next RX event happen close together.
#if defined(ESP32) || defined(ARDUINO_ARCH_ESP32)
    this->dio_fired_.store(false, std::memory_order_release);
#else
    this->dio_fired_ = false;
#endif
  }

  void mark_dio_fired_from_isr() {
    // Keep the ISR work to a single flag store so the interrupt path remains deterministic.
#if defined(ESP32) || defined(ARDUINO_ARCH_ESP32)
    this->dio_fired_.store(true, std::memory_order_release);
#else
    this->dio_fired_ = true;
#endif
  }

 protected:
  /// Common preamble for blocking receive: clear diagnostics and output packet.
  /// @param packet Output packet buffer to zero and prepare.
  void prepare_blocking_receive_(RadioRxPacket &packet) {
    this->clear_last_capture();
    packet = RadioRxPacket{};
  }

  /// Common preamble for non‑blocking receive: clear diagnostics, output packet, and DIO latch.
  /// @param packet Output packet buffer to zero and prepare.
  void prepare_nonblocking_receive_(RadioRxPacket &packet) {
    this->clear_last_capture();
    packet = RadioRxPacket{};
    this->clear_dio_fired();
  }

  /// Record that a frame is arriving right now. Re-arming refreshes the deadline, so a driver may
  /// call this on every poll that still sees the reception.
  void note_reception_in_progress_() {
    this->rx_hold_armed_ = true;
    this->rx_hold_since_us_ = micros();
  }
  /// Drop the holdoff: the reception ended, was delivered, or was torn down deliberately.
  void clear_reception_in_progress_() { this->rx_hold_armed_ = false; }

  /// The clear-channel check a driver runs at the top of send_packet(). Without a threshold in
  /// @p tx_config it does nothing. Otherwise it measures `tx_config.freq_hz` with
  /// measure_channel_level(). A radio without a reading never reaches this check: the SPI drivers
  /// that call it always have one.
  /// @param tx_config The transmission about to be sent.
  /// @return The measured level if it is at or above the threshold (the channel is busy), else
  ///         nothing.
  std::optional<int16_t> channel_busy_level_(const RadioTxConfig &tx_config);

  /// Shared hardware reset sequence for chips with an active-low RST pin.
  /// Drives RST pin low → 10 ms → high → 10 ms. Called from derived driver init().
  void reset_hardware_();

  /// Populate the common fields of RadioCaptureInfo from raw telemetry.
  /// Chip‑specific fields (rx_done, crc_error, irq_flags*, irq_status, packet_status, etc.)
  /// must be set by the derived driver after calling this helper.
  /// @param blocking_wait if this was a blocking receive.
  /// @param freq_hz RF frequency of the capture.
  /// @param rssi_dbm Received signal strength of this frame, or ignored when `rssi_known` is false.
  /// @param raw Pointer to raw bytes (may be nullptr).
  /// @param raw_len Length of raw buffer.
  /// @param frame Pointer to parsed frame bytes (may be nullptr).
  /// @param frame_len Length of parsed frame.
  /// @param rssi_known False when the driver has no level of the frame's own (the capture then reports unknown).
  void populate_capture_base_(bool blocking_wait, uint32_t freq_hz, int16_t rssi_dbm, const uint8_t *raw,
                              uint8_t raw_len, const uint8_t *frame, uint8_t frame_len, bool rssi_known = true) {
    this->last_capture_ = RadioCaptureInfo{};
    this->last_capture_.valid = true;
    this->last_capture_.blocking_wait = blocking_wait;
    this->last_capture_.timestamp_ms = millis();
    this->last_capture_.freq_hz = freq_hz;
    this->last_capture_.rssi_dbm = rssi_dbm;
    this->last_capture_.rssi_known = rssi_known;
    if (raw != nullptr && raw_len > 0) {
      this->last_capture_.raw_len = std::min(raw_len, (uint8_t) sizeof(this->last_capture_.raw));
      memcpy(this->last_capture_.raw, raw, this->last_capture_.raw_len);
    }
    if (frame != nullptr && frame_len > 0) {
      this->last_capture_.frame_len = std::min(frame_len, (uint8_t) sizeof(this->last_capture_.frame));
      memcpy(this->last_capture_.frame, frame, this->last_capture_.frame_len);
    }
  }

  /// Latch the failed state and record why, so @ref is_failed and @ref failure_reason can never
  /// disagree. Only the first reason sticks; see @ref failure_reason.
  /// @param reason String literal (stored by pointer, not copied).
  void fail_(const char *reason) {
    if (this->failure_reason_ == nullptr)
      this->failure_reason_ = reason;
    this->failed_ = true;
    this->notify_state_changed_();
  }

  /// Take the failed state back: the cause is gone (a driver that is usable again after a firmware update). A driver
  /// calls it only for a failure it latched for that cause, never for a hardware fault.
  void clear_failed_() {
    this->failed_ = false;
    this->failure_reason_ = nullptr;
    this->notify_state_changed_();
  }

  /// Tell the listener if @ref is_failed or @ref firmware_info differs from what it was at the last notification.
  /// A driver calls it after it changed any state that firmware_info() reads; @ref fail_ and @ref clear_failed_ call
  /// it themselves. Silent while a @ref StateChangeScope is open and when nothing changed.
  void notify_state_changed_() {
    if (this->state_scope_depth_ != 0)
      return;
    bool const failed = this->is_failed();
    RadioFirmwareInfo const info = this->firmware_info();
    if (failed == this->notified_failed_ && info == this->notified_firmware_)
      return;
    this->notified_failed_ = failed;
    this->notified_firmware_ = info;
    if (this->state_listener_ != nullptr)
      this->state_listener_->on_radio_state_changed();
  }

  /// Holds back notifications while a driver moves through several states in one step (a latch cleared and set again
  /// with another reason), and makes the one notification for the net change when it ends.
  class StateChangeScope {
   public:
    explicit StateChangeScope(RadioDriver &driver) : driver_(driver) { driver_.state_scope_depth_++; }
    ~StateChangeScope() {
      driver_.state_scope_depth_--;
      driver_.notify_state_changed_();
    }
    StateChangeScope(const StateChangeScope &) = delete;
    StateChangeScope &operator=(const StateChangeScope &) = delete;

   private:
    RadioDriver &driver_;
  };

  uint32_t current_freq_{FREQ_CH2};
  RadioCaptureInfo last_capture_{};
  InternalGPIOPin *rst_pin_{nullptr};

  bool failed_{false};                   ///< Latched by @ref fail_; see @ref is_failed.
  const char *failure_reason_{nullptr};  ///< First failure cause, see @ref failure_reason.

  RadioStateListener *state_listener_{nullptr};  ///< See @ref set_state_listener.
  bool notified_failed_{false};                  ///< is_failed() as of the last notification (the start state: no).
  RadioFirmwareInfo notified_firmware_{};        ///< firmware_info() as of the last notification (start: empty).
  uint8_t state_scope_depth_{0};                 ///< Open StateChangeScope objects.

  bool cca_retune_logged_{false};  ///< The first clear-channel retune's cost has been logged.

  bool rx_hold_armed_{false};     ///< Idle-hop holdoff latch — see reception_in_progress().
  uint32_t rx_hold_since_us_{0};  ///< micros() timestamp the holdoff was last (re-)armed at.

#if defined(ESP32) || defined(ARDUINO_ARCH_ESP32)
  std::atomic<bool> dio_fired_{false};
#else
  volatile bool dio_fired_{false};
#endif
};

inline uint16_t RadioDriver::preamble_bytes_for_ms(float ms) const {
  // bits on air = ms * line rate / 1000; one programmed byte is preamble_bits_per_byte() of them.
  const double bytes =
      static_cast<double>(ms) * IO868_LINE_RATE_BPS / IO868_MS_PER_SECOND / this->preamble_bits_per_byte();
  if (!(bytes >= 1.0))  // also catches a NaN: a preamble is never empty
    return 1;
  return static_cast<uint16_t>(std::min(std::round(bytes), static_cast<double>(UINT16_MAX)));
}

inline float RadioDriver::preamble_ms_for_bytes(uint16_t bytes) const {
  return static_cast<float>(static_cast<double>(bytes) * this->preamble_bits_per_byte() * IO868_MS_PER_SECOND /
                            IO868_LINE_RATE_BPS);
}

}  // namespace home_io_control
}  // namespace esphome
