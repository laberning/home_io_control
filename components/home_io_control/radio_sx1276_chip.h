#pragma once

/// @file radio_sx1276_chip.h
/// @brief What belongs to the SX1276 itself, shared by both of its drivers.
/// @ingroup hioc_radio
///
/// The SX1276 has two drivers (ADR 0170): RadioSX1276 lets the chip's IoHomeOn mode frame the
/// characters, RadioSX1276Software frames them in software on the shared software-PHY base. This
/// header holds what neither of them decides: the register map, SPI access, calibration, mode
/// changes, frequency, receive bandwidth, output power and the signal level. A driver owns one
/// Sx1276Chip and holds only how it frames; neither inherits from the other.

#include "radio_interface.h"
#include "tuning_config.h"

#include <cstdint>
#include <optional>

namespace esphome {
namespace home_io_control {

/// `pa_pin` value that routes the output through the PA_BOOST pin; any other value selects the RFO
/// pin. Doubles as the PaSelect bit of REG_PA_CONFIG.
static constexpr uint8_t SX1276_PA_SELECT_PA_BOOST = 0x80;

/// Wait after retuning to the TX channel before the clear-channel RSSI reading. The fast-hop PLL
/// relocks in tens of µs, and with RssiSmoothing = 8 samples at the 50 kHz RX bandwidth one RSSI
/// update takes about 40 µs; 250 µs covers both with margin and costs nothing next to a preamble.
/// \todo Confirm on the bench (Heltec V2): time the retune and compare the reading against one
/// taken after a long dwell on the same channel.
static constexpr uint32_t SX1276_CCA_SETTLE_US = 250;

/// Longest channel check before a request, in ms: the hub's own readings with their gaps
/// (`RadioDriver::channel_check_ms()`). Bench maximum 15.47 ms over 270 attempts to a silent mains target (median
/// 10.59 ms), rounded up; measured over the native API log stream at INFO, which adds load to the loop, so the maximum
/// is a conservative one. Measured with the driver in the chip's own mode; the software driver reuses it.
static constexpr uint32_t SX1276_CHANNEL_CHECK_MS = 16;
/// Longest setup around a transmit beyond its air time, in ms (`RadioDriver::tx_setup_ms()`): hop, bus traffic and
/// the radio's own last reading inside `send_packet()`. Bench maximum 6.70 ms (median 2.17 ms) over the same
/// attempts, rounded up. Measured with the driver in the chip's own mode; the software driver reuses it.
static constexpr uint32_t SX1276_TX_SETUP_MS = 7;

// ============================================================================
// SX1276 Register Addresses (subset needed for IO-Homecontrol)
// Full register map: see Semtech SX1276 datasheet or sx1276Regs-Fsk.h
// ============================================================================

static constexpr uint8_t REG_FIFO = 0x00;         ///< FIFO read/write access
static constexpr uint8_t REG_OP_MODE = 0x01;      ///< Operating mode (sleep/standby/tx/rx)
static constexpr uint8_t REG_BITRATE_MSB = 0x02;  ///< Bit rate MSB = FXOSC / bitrate
static constexpr uint8_t REG_BITRATE_LSB = 0x03;
static constexpr uint8_t REG_FDEV_MSB = 0x04;  ///< Frequency deviation MSB
static constexpr uint8_t REG_FDEV_LSB = 0x05;
static constexpr uint8_t REG_FRF_MSB = 0x06;  ///< Carrier frequency MSB (freq = FRF * FXOSC / 2^19)
static constexpr uint8_t REG_FRF_MID = 0x07;
static constexpr uint8_t REG_FRF_LSB = 0x08;
static constexpr uint8_t REG_PA_CONFIG = 0x09;        ///< Power amplifier config (pin select + power level)
static constexpr uint8_t REG_PA_RAMP = 0x0A;          ///< PA ramp time and modulation shaping
static constexpr uint8_t REG_OCP = 0x0B;              ///< Over-current protection of the PA
static constexpr uint8_t REG_LNA = 0x0C;              ///< Low noise amplifier gain and boost
static constexpr uint8_t REG_RX_CONFIG = 0x0D;        ///< Receiver configuration (AFC, AGC, trigger)
static constexpr uint8_t REG_RSSI_CONFIG = 0x0E;      ///< RSSI smoothing
static constexpr uint8_t REG_RX_BW = 0x12;            ///< Receiver bandwidth
static constexpr uint8_t REG_AFC_BW = 0x13;           ///< AFC bandwidth
static constexpr uint8_t REG_AFC_FEI = 0x1A;          ///< AFC auto clear
static constexpr uint8_t REG_PREAMBLE_DETECT = 0x1F;  ///< Preamble detector config
static constexpr uint8_t REG_OSC = 0x24;              ///< Oscillator / clock output
static constexpr uint8_t REG_RSSI_VALUE = 0x11;       ///< Instant RSSI value in FSK mode
static constexpr uint8_t REG_PREAMBLE_MSB = 0x25;     ///< TX preamble length MSB
static constexpr uint8_t REG_PREAMBLE_LSB = 0x26;
static constexpr uint8_t REG_SYNC_CONFIG = 0x27;     ///< Sync word config (size, polarity, enable)
static constexpr uint8_t REG_SYNC_VALUE1 = 0x28;     ///< Sync word byte 1 (registers 0x28-0x2F for bytes 1-8)
static constexpr uint8_t REG_PACKET_CONFIG1 = 0x30;  ///< Packet format, CRC, encoding
static constexpr uint8_t REG_PACKET_CONFIG2 = 0x31;  ///< Packet mode, IoHomeOn, PowerFrame
static constexpr uint8_t REG_PAYLOAD_LENGTH = 0x32;  ///< Max payload length
static constexpr uint8_t REG_FIFO_THRESH = 0x35;     ///< FIFO threshold for TX start condition
static constexpr uint8_t REG_IRQ_FLAGS1 = 0x3E;      ///< IRQ flags: mode ready, preamble detect, etc.
static constexpr uint8_t REG_IRQ_FLAGS2 = 0x3F;      ///< IRQ flags: FIFO full/empty, payload ready, CRC ok
/// RegIrqFlags1 SyncAddressMatch bit: the sync word was seen. Read-only in packet mode; it clears when the
/// receiver leaves Rx or the FIFO is emptied.
static constexpr uint8_t IRQ1_SYNC_ADDRESS_MATCH = 0x01;
/// RegIrqFlags1 PreambleDetect bit.
static constexpr uint8_t IRQ1_PREAMBLE_DETECT = 0x02;
/// RegIrqFlags2 PayloadReady bit.
static constexpr uint8_t IRQ2_PAYLOAD_READY = 0x04;
/// RegIrqFlags2 PacketSent bit.
static constexpr uint8_t IRQ2_PACKET_SENT = 0x08;
/// RegIrqFlags2 FifoOverrun bit. Writing it clears the flag and empties the FIFO (datasheet,
/// RegIrqFlags2).
static constexpr uint8_t IRQ2_FIFO_OVERRUN = 0x10;
/// RegOpMode LowFrequencyModeOn bit. It is 1 after a reset (RegOpMode resets to 0x09) and
/// configure_radio_() clears it, so the driver never runs with it set.
static constexpr uint8_t OP_MODE_LOW_FREQUENCY_MODE_ON = 0x08;

/// @brief Whether RegOpMode read after a timed-out transmission shows a chip that reset.
/// @param op_mode The RegOpMode value.
/// @return true when LowFrequencyModeOn is set again: the chip lost what configure_radio_() wrote.
constexpr bool sx1276_chip_was_reset(uint8_t op_mode) { return (op_mode & OP_MODE_LOW_FREQUENCY_MODE_ON) != 0; }
static constexpr uint8_t REG_DIO_MAPPING1 = 0x40;  ///< DIO0-DIO3 pin mapping
static constexpr uint8_t REG_DIO_MAPPING2 = 0x41;  ///< DIO4-DIO5 pin mapping
static constexpr uint8_t REG_VERSION = 0x42;       ///< Chip version (should read 0x12 for SX1276)
static constexpr uint8_t REG_PLLHOP = 0x44;        ///< PLL hop: fast frequency change without standby
static constexpr uint8_t REG_IMAGE_CAL = 0x3B;     ///< Image calibration

// SX1276 operating modes (bits [2:0] of REG_OP_MODE)
static constexpr uint8_t MODE_SLEEP = 0x00;
static constexpr uint8_t MODE_STDBY = 0x01;
static constexpr uint8_t MODE_TX = 0x03;
static constexpr uint8_t MODE_RX = 0x05;
static constexpr uint8_t MODE_MASK = 0x07;

/// REG_RX_CONFIG as configured: RestartRxOnCollision | AfcAutoOn | AgcAutoOn | RxTrigger=PreambleDetect.
static constexpr uint8_t RX_CONFIG_VALUE = 0x9E;
/// REG_RX_CONFIG bit 5, RestartRxWithPllLock: restarts the receiver chain after a frequency change,
/// which also clears PreambleDetect and re-arms AGC/AFC for the new channel.
static constexpr uint8_t RX_CONFIG_RESTART_RX_WITH_PLL_LOCK = 0x20;

/// How long one idle preamble hold lasts from the first sighting of PreambleDetect, in milliseconds.
///
/// It has to cover the rest of a start preamble: PreambleDetect sets within the first bytes of the
/// preamble and the idle hop sights it at most one dwell (2.7 ms) later, so what is left is the
/// preamble-to-sync of the shortest start frames that need it. 30 ms is the soft-PHY chips' figure
/// (one 9 ms dwell plus the longest preamble-to-sync measured on air, 21 ms, see
/// SOFT_PHY_PREAMBLE_HOLD_MS) and covers the same frames here. Longer preambles are covered by
/// renewing the hold (see @ref IDLE_PREAMBLE_HOLD_CHAIN_MS), not by a long first slice: with the
/// continuous idle loop the hop checks every 2.7 ms, and a 250 ms slice parked the receiver on the
/// wrong channel for that long whenever a strong transmitter on the adjacent channel, or noise,
/// set PreambleDetect, losing whole short bursts on the channel it should have been listening to.
static constexpr uint32_t SX1276_IDLE_PREAMBLE_HOLD_MS = 30;

/// After a renewed idle hold restarts the receiver on the held channel, how long the idle hop
/// waits for PreambleDetect to set again before it moves on, in milliseconds. Same value as the
/// soft-PHY chips' (SOFT_PHY_IDLE_RENEW_REDETECT_MS, ~1 ms measured there).
/// \todo Measure the SX1276's re-detection time after RestartRxWithPllLock on the bench.
static constexpr uint32_t SX1276_IDLE_RENEW_REDETECT_MS = 4;

/// SX1276 crystal oscillator frequency (32 MHz). Used to calculate register values
/// for bitrate, frequency deviation, and carrier frequency.
static constexpr uint32_t FXOSC = 32000000U;

/// Reason a driver latches when the chip never reaches the operating mode it was asked for.
static constexpr const char *SX1276_FAIL_MODE = "SX1276 never reached the requested operating mode";
/// Reason a driver latches when the image calibration never completes.
static constexpr const char *SX1276_FAIL_IMAGE_CAL = "SX1276 image calibration never completed";
/// Reason a driver latches when the version register does not read back as an SX1276.
static constexpr const char *SX1276_FAIL_NOT_FOUND =
    "SX1276 not found (version register is not 0x12) -- check SPI wiring and radio_type";

// ============================================================================
// SX1276 chip access
// ============================================================================

/// @brief The SX1276 as a chip: register access and the settings both drivers program the same way.
/// @ingroup hioc_radio
///
/// Methods report a timeout by their return value and never log or latch a failure: the driver that
/// owns the chip does, because the failed state belongs to the RadioDriver. Nothing here knows how a
/// frame is framed; the registers that decide it (RegPacketConfig1/2, RegSyncConfig, the sync word,
/// RegPayloadLength) are written by the drivers.
class Sx1276Chip {
 public:
  /// @param spi Register transport, implemented by the hub.
  /// @param tx_power Requested output power in dBm; clamped to what the selected output pin allows.
  /// @param pa_pin `SX1276_PA_SELECT_PA_BOOST` for the PA_BOOST pin, anything else for RFO.
  Sx1276Chip(SpiAccess *spi, uint8_t tx_power, uint8_t pa_pin) : spi_(spi), tx_power_(tx_power), pa_pin_(pa_pin) {}

  // --- SPI register access ---
  /// Read an SX1276 register over SPI.
  /// @param reg Register address (7 bits, MSB clear for read).
  /// @return Register value.
  uint8_t read_register(uint8_t reg);
  /// Write an SX1276 register over SPI.
  /// @param reg Register address (7 bits, MSB set for write).
  /// @param value Byte to write.
  void write_register(uint8_t reg, uint8_t value);
  /// Read RegIrqFlags1 and RegIrqFlags2 in one transaction (the registers are adjacent).
  /// @return RegIrqFlags1 in the low byte, RegIrqFlags2 in the high byte.
  uint16_t read_irq_flags();
  /// Burst-write bytes into the FIFO, one transaction.
  void write_fifo(const uint8_t *data, uint8_t len);
  /// Burst-read bytes from the FIFO, one transaction. The FIFO gives each byte out once.
  void read_fifo(uint8_t *data, uint8_t len);
  /// Empty the FIFO and clear FifoOverrun (writing the flag does both). The receiver and the
  /// transmitter share one FIFO and neither mode switch clears it.
  void empty_fifo() { this->write_register(REG_IRQ_FLAGS2, IRQ2_FIFO_OVERRUN); }

  // --- Mode, calibration, frequency ---
  /// Set the operating mode and wait for the chip to report it. A mode change ends the reception the
  /// latched RSSI belonged to, so it drops that too.
  /// @param mode One of MODE_SLEEP, MODE_STDBY, MODE_TX, or MODE_RX.
  /// @return false when the chip did not report the mode within 50 ms.
  [[nodiscard]] bool set_mode(uint8_t mode);
  /// Run the image calibration (the chip has to be in standby).
  /// @return false when the calibration did not finish within 20 ms.
  [[nodiscard]] bool calibrate_image();
  /// Whether RegOpMode says the chip is receiving.
  bool is_receiving() { return (this->read_register(REG_OP_MODE) & MODE_MASK) == MODE_RX; }
  /// Retune with the fast hop (no standby). In Rx the receiver chain restarts: PreambleDetect stays
  /// latched and AGC/AFC stay where a preamble, or noise, left them, and a restart clears both, so the
  /// next channel's preamble detection is its own. A level latched on the old channel is dropped.
  /// @param freq_hz New carrier frequency in Hz.
  void retune(uint32_t freq_hz);
  /// Restart the receiver chain on the current channel (RestartRxWithPllLock), which clears PreambleDetect.
  void restart_receiver() { this->write_register(REG_RX_CONFIG, RX_CONFIG_VALUE | RX_CONFIG_RESTART_RX_WITH_PLL_LOCK); }

  // --- Settings both drivers program alike ---
  /// Store the RX bandwidth and write it to REG_RX_BW and REG_AFC_BW (the enum value is the register byte).
  void set_rx_bandwidth(SX1276RxBandwidth bandwidth);
  /// The RX bandwidth last set (or its default before the first set).
  [[nodiscard]] SX1276RxBandwidth rx_bandwidth() const { return this->rx_bandwidth_; }
  /// Fast hop on and the PA ramp: REG_PLLHOP then REG_PA_RAMP.
  void configure_hop_and_ramp();
  /// Receiver, modem and output settings, in the order the chip was validated with: RSSI smoothing, receiver
  /// trigger, AFC, LNA, preamble detector, RX bandwidth, 38400 bps, 19200 Hz deviation, PA config and over-current
  /// protection, then the default long TX preamble (a driver writes the preamble per packet).
  void configure_receiver_and_output();
  /// True when TX goes out through PA_BOOST rather than RFO.
  [[nodiscard]] bool uses_pa_boost() const { return this->pa_pin_ == SX1276_PA_SELECT_PA_BOOST; }

  // --- Signal level ---
  /// Raw RegRssiValue (dBm = -raw / 2).
  uint8_t read_rssi_raw() { return this->read_register(REG_RSSI_VALUE); }
  /// Take the level of the frame whose sync word was just noticed, once per reception. RegRssiValue is
  /// live and follows the channel, so a read after the frame has ended gives the noise floor.
  void latch_rssi();
  /// Forget the latched level: the reception it belonged to ended (frame consumed, receiver restarted,
  /// mode or channel changed, sync flag gone).
  void clear_rssi_latch() { this->rssi_latched_ = false; }
  /// The raw level latched at sync, or nothing when the sync word was never seen in flight.
  [[nodiscard]] std::optional<uint8_t> latched_rssi() const {
    return this->rssi_latched_ ? std::optional<uint8_t>(this->rssi_at_sync_raw_) : std::nullopt;
  }

 private:
  SpiAccess *spi_;
  uint8_t tx_power_;
  uint8_t pa_pin_;
  SX1276RxBandwidth rx_bandwidth_{SX1276RxBandwidth::BW_41_7_KHZ};  ///< Runtime-tunable RX bandwidth.
  bool rssi_latched_{false};     ///< True once latch_rssi() took this reception's level.
  uint8_t rssi_at_sync_raw_{0};  ///< Raw REG_RSSI_VALUE latched at the first sync sighting.
};

}  // namespace home_io_control
}  // namespace esphome
