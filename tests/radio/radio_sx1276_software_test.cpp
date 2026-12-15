#include "radio_sx1276.h"
#include "radio_sx1276_software.h"
#include "radio_interface.h"
#include "proto_frame.h"

#include "esphome/core/application.h"

#include "test_helpers.h"
#include "stubs/radio_test_common.h"
#include "support/uart_idle_bits.h"

#include <algorithm>
#include <cstdint>
#include <deque>
#include <functional>
#include <gtest/gtest.h>
#include <type_traits>
#include <utility>
#include <vector>

using namespace esphome::home_io_control;

// ============================================================================
// The SX1276 with software framing (ADR 0170).
//
// The chip's register file and FIFO are modelled, with every SPI transaction recorded, so a test can
// say what the driver did while a frame was arriving: the acceptance rule is that it reads the FIFO
// twice at most and does nothing else between the sync word and the end of the frame.
// ============================================================================

namespace {

/// One SPI transaction: a register write or read, how many bytes it moved and when it began.
struct Transaction {
  bool write;
  uint8_t reg;
  uint8_t bytes;
  uint32_t at_us;
};

/// Register-model SX1276 behind SpiAccess, with a FIFO and the flag behaviour the driver relies on:
/// SyncAddressMatch and PayloadReady are set by a reception and cleared when the FIFO is emptied or the
/// receiver leaves Rx; RegIrqFlags1 and 2 are adjacent and the address advances in a burst; the FIFO gives
/// each byte out once.
class Sx1276ModelSpi : public SpiAccess {
 public:
  Sx1276ModelSpi() { this->regs_[REG_VERSION] = 0x12; }

  void spi_enable() override { this->have_addr_ = false; }
  void spi_disable() override {
    if (this->have_addr_ && !this->write_dir_ && this->addr_ == REG_FIFO && this->on_fifo_read)
      this->on_fifo_read();
  }
  uint8_t spi_transfer(uint8_t data) override {
    if (!this->have_addr_) {
      this->begin_(data);
      return 0;
    }
    if (this->write_dir_) {
      this->write_byte_(data);
      return 0;
    }
    return this->read_byte_();
  }
  void spi_write(uint8_t data) override { static_cast<void>(this->spi_transfer(data)); }
  uint8_t spi_read() override { return this->have_addr_ && !this->write_dir_ ? this->read_byte_() : 0; }

  // --- Test setup ---
  void set_reg(uint8_t reg, uint8_t value) { this->regs_[reg & 0x7F] = value; }
  uint8_t get_reg(uint8_t reg) const { return this->regs_[reg & 0x7F]; }
  /// A frame arrives: the sync word has been seen and the receiver holds `window` (the fixed raw length) in its
  /// FIFO. PayloadReady shows after `ready_after_flag_reads` reads of RegIrqFlags2 (0: at once), which lets a
  /// test keep the end of the fixed-length reception away from a path that must not need it.
  void begin_reception(const std::vector<uint8_t> &window, unsigned ready_after_flag_reads = 0) {
    this->rx_fifo_.assign(window.begin(), window.end());
    this->flags1_ |= IRQ1_SYNC_ADDRESS_MATCH;
    this->ready_polls_left_ = ready_after_flag_reads;
    this->sync_seen_at_ = kNotSeen;
    if (ready_after_flag_reads == 0)
      this->flags2_ |= IRQ2_PAYLOAD_READY;
  }
  /// The frame's sync word was seen, and the chip then gave the reception up: no PayloadReady ever follows.
  void begin_abandoned_reception(const std::vector<uint8_t> &window) { this->begin_reception(window, 1000000); }
  /// The fixed length of the reception that is running is complete.
  void complete_reception() { this->flags2_ |= IRQ2_PAYLOAD_READY; }
  /// The chip drops the running reception by itself: the sync flag goes, the bytes stay in the FIFO.
  void drop_sync_flag() { this->flags1_ &= static_cast<uint8_t>(~IRQ1_SYNC_ADDRESS_MATCH); }
  /// Only a preamble is on air.
  void begin_preamble() { this->flags1_ |= IRQ1_PREAMBLE_DETECT; }
  /// The next switch to Tx resets the chip, as a supply dip under the transmit current does.
  void reset_chip_on_next_tx() { this->reset_on_tx_ = true; }
  /// Run when the chip is switched to Tx (and the transmission, in this model, ends at once).
  std::function<void()> on_tx_start;
  /// Run at the end of every SPI transaction that read the FIFO.
  std::function<void()> on_fifo_read;

  // --- What the driver did ---
  const std::vector<Transaction> &transactions() const { return this->transactions_; }
  const std::vector<std::pair<uint8_t, uint8_t>> &write_log() const { return this->write_log_; }
  /// The bytes the FIFO held when the chip was last switched to Tx: the frame as it went on air.
  const std::vector<uint8_t> &sent_frame() const { return this->sent_frame_; }
  size_t rx_fifo_left() const { return this->rx_fifo_.size(); }
  unsigned fifo_bytes_read() const { return this->fifo_bytes_read_; }
  /// The transactions after the one that first showed the sync flag: what the driver did while the frame was
  /// arriving and after.
  std::vector<Transaction> after_sync_sighting() const {
    if (this->sync_seen_at_ == kNotSeen)
      return {};
    return {this->transactions_.begin() + static_cast<std::ptrdiff_t>(this->sync_seen_at_), this->transactions_.end()};
  }
  /// How many writes of `reg` the driver made.
  size_t writes_of(uint8_t reg) const {
    return static_cast<size_t>(std::count_if(this->write_log_.begin(), this->write_log_.end(),
                                             [reg](const auto &entry) { return entry.first == reg; }));
  }

 private:
  static constexpr size_t kNotSeen = static_cast<size_t>(-1);

  void begin_(uint8_t first) {
    this->have_addr_ = true;
    this->write_dir_ = (first & 0x80) != 0;
    this->addr_ = first & 0x7F;
    this->transactions_.push_back({this->write_dir_, this->addr_, 0, esphome::micros()});
  }

  void advance_() {
    if (this->addr_ != REG_FIFO)
      this->addr_++;
  }

  void write_byte_(uint8_t value) {
    this->transactions_.back().bytes++;
    if (this->addr_ == REG_FIFO) {
      this->tx_fifo_.push_back(value);
      return;
    }
    this->write_log_.emplace_back(this->addr_, value);
    if (this->addr_ == REG_IRQ_FLAGS2) {
      if ((value & IRQ2_FIFO_OVERRUN) != 0)
        this->empty_fifo_();
    } else if (this->addr_ == REG_OP_MODE) {
      this->write_op_mode_(value);
    } else {
      this->regs_[this->addr_] = value;
    }
    this->advance_();
  }

  void empty_fifo_() {
    this->rx_fifo_.clear();
    this->tx_fifo_.clear();
    this->flags1_ &= static_cast<uint8_t>(~IRQ1_SYNC_ADDRESS_MATCH);
    this->flags2_ &= static_cast<uint8_t>(~(IRQ2_PAYLOAD_READY | IRQ2_FIFO_OVERRUN));
    this->ready_polls_left_ = 0;
  }

  void write_op_mode_(uint8_t value) {
    uint8_t const mode = value & MODE_MASK;
    if (mode != MODE_RX) {  // leaving Rx clears what the receiver saw
      this->flags1_ = 0;
      this->flags2_ &= static_cast<uint8_t>(~IRQ2_PAYLOAD_READY);
    }
    if (mode == MODE_TX && this->reset_on_tx_) {
      this->reset_on_tx_ = false;
      std::fill(std::begin(this->regs_), std::end(this->regs_), 0);
      this->regs_[REG_VERSION] = 0x12;
      this->regs_[REG_OP_MODE] = 0x09;  // reset value: FSK, LowFrequencyModeOn, standby
      return;
    }
    this->regs_[REG_OP_MODE] = value;
    if (mode == MODE_TX) {
      this->sent_frame_ = this->tx_fifo_;
      this->flags2_ |= IRQ2_PACKET_SENT;
      if (this->on_tx_start)
        this->on_tx_start();
    } else {
      this->flags2_ &= static_cast<uint8_t>(~IRQ2_PACKET_SENT);
    }
  }

  uint8_t read_byte_() {
    this->transactions_.back().bytes++;
    uint8_t const reg = this->addr_;
    if (reg == REG_FIFO) {
      this->fifo_bytes_read_++;
      if (this->rx_fifo_.empty())
        return 0;
      uint8_t const value = this->rx_fifo_.front();
      this->rx_fifo_.pop_front();
      return value;
    }
    this->advance_();
    if (reg == REG_IRQ_FLAGS1) {
      if ((this->flags1_ & IRQ1_SYNC_ADDRESS_MATCH) != 0 && this->sync_seen_at_ == kNotSeen)
        this->sync_seen_at_ = this->transactions_.size();
      return this->flags1_;
    }
    if (reg == REG_IRQ_FLAGS2) {
      if (this->ready_polls_left_ > 0 && --this->ready_polls_left_ == 0)
        this->flags2_ |= IRQ2_PAYLOAD_READY;
      return this->flags2_ | (this->rx_fifo_.empty() ? 0x40 : 0x00);  // FifoEmpty is a live view of the FIFO
    }
    if (reg == REG_IMAGE_CAL)
      return this->regs_[reg] & static_cast<uint8_t>(~0x20);  // calibration done at once
    return this->regs_[reg];
  }

  uint8_t regs_[0x80]{};
  uint8_t flags1_{0};
  uint8_t flags2_{0};
  unsigned ready_polls_left_{0};
  std::deque<uint8_t> rx_fifo_;
  std::vector<uint8_t> tx_fifo_;
  std::vector<uint8_t> sent_frame_;
  std::vector<Transaction> transactions_;
  std::vector<std::pair<uint8_t, uint8_t>> write_log_;
  size_t sync_seen_at_{kNotSeen};
  unsigned fifo_bytes_read_{0};
  bool have_addr_{false};
  bool write_dir_{false};
  uint8_t addr_{0};
  bool reset_on_tx_{false};
};

/// The driver as the shared flow's tests drive it: the TX-done interrupt is raised from the test, and the
/// idle-path budget is widened because the host clock stub advances per call.
class TestSoft : public RadioSX1276Software {
 public:
  using RadioSX1276Software::RadioSX1276Software;
  void fire_dio() { this->mark_dio_fired_from_isr(); }

 protected:
  uint32_t idle_rx_completion_budget_ms() const override { return 20000; }
};

struct Rig {
  Sx1276ModelSpi spi;
  MockPin rst, dio0, dio4{false};
  TestSoft radio{&spi, &rst, &dio0, &dio4, 17, 0x80};

  Rig() {
    EXPECT_TRUE(radio.init());
    radio.clear_dio_fired();
    spi.on_tx_start = [this] { radio.fire_dio(); };
  }
};

// The two frames a pilot-wire interface answers an order with, as received from an Atlantic interface
// (ref. 602 251) set to Comfort: the 15-byte challenge (0x3C) and the 23-byte closing reply (0x04) of
// tests/corpus/captures/exchange/thermor_pilot_wire_interface_exchange_comfort_challenge.yaml.
const std::vector<uint8_t> kChallenge = {0x0E, 0x00, 0xC0, 0xFF, 0xEE, 0xB1, 0xC2, 0xD3,
                                         0x3C, 0xAA, 0xEC, 0x2F, 0x34, 0x51, 0x77};
const std::vector<uint8_t> kClosingReply = {0x96, 0x00, 0xC0, 0xFF, 0xEE, 0xB1, 0xC2, 0xD3, 0x04, 0x05, 0x00, 0xFC,
                                            0x05, 0xC8, 0x00, 0x00, 0x00, 0xC0, 0xFF, 0xEE, 0x01, 0x00, 0x00};

/// A pause of `idle` bit times before each of the listed cells.
struct Pauses {
  std::vector<size_t> cells;
  unsigned idle;
};

/// What the chip's FIFO holds after a frame: the frame UART-packed with its pauses, then the line at rest, up
/// to the fixed raw length.
std::vector<uint8_t> raw_window(const std::vector<uint8_t> &frame, const Pauses &pauses = {{}, 0}) {
  std::vector<uint8_t> raw = test::uart_packed_on_air_bytes(frame);
  // From the last cell to the first: an insertion moves every later cell.
  std::vector<size_t> cells = pauses.cells;
  std::sort(cells.rbegin(), cells.rend());
  for (size_t const cell : cells)
    raw = test::with_idle_bits(raw, cell, pauses.idle);
  EXPECT_LE(raw.size(), SOFT_PHY_RX_PROBE_PACKET_LEN);
  raw.resize(SOFT_PHY_RX_PROBE_PACKET_LEN, 0xFF);
  return raw;
}

/// The 1W add-controller frame with its six-byte trailer, the longest frame there is: 35 bytes before the CRC.
std::vector<uint8_t> add_controller_with_trailer() {
  IoFrame frame{};
  init_frame(frame, /*is_2w=*/false, /*start=*/true, /*end=*/true, /*low_power=*/false);
  const uint8_t src[NODE_ID_SIZE] = {0xAB, 0xCD, 0xEF};
  const uint8_t dst[NODE_ID_SIZE] = {0x00, 0x00, 0x3F};
  set_src(frame, src);
  set_dst(frame, dst);
  const uint8_t payload[20] = {0x7E, 0x60, 0x49, 0x1F, 0x97, 0x6A, 0xDF, 0x65, 0x3D, 0xB0,
                               0xED, 0x78, 0x5E, 0x49, 0xA2, 0x01, 0x02, 0x01, 0x12, 0x34};
  EXPECT_TRUE(set_cmd(frame, CMD_ONEWAY_ADD_CONTROLLER, payload, sizeof(payload)));
  frame.has_mac = true;
  const uint8_t mac[HMAC_SIZE] = {0x19, 0xE8, 0x1E, 0xC4, 0x3D, 0x5E};
  memcpy(frame.mac, mac, HMAC_SIZE);
  uint8_t body[FRAME_MAX_WIRE_SIZE] = {0};
  uint8_t const body_len = serialize(frame, body, sizeof(body));
  return {body, body + body_len};
}

std::vector<uint8_t> received(const RadioRxPacket &packet) { return {packet.data, packet.data + packet.len}; }

}  // namespace

// ============================================================================
// Configuration
// ============================================================================

/// The registers that make the chip a fixed-length raw receiver, each of which the software framing depends on.
TEST(RadioSX1276Software, InitLeavesTheChipFramingToTheDriver) {
  Rig rig;

  EXPECT_EQ(rig.spi.get_reg(REG_PACKET_CONFIG1), 0x00) << "fixed length, no CRC, no whitening";
  EXPECT_EQ(rig.spi.get_reg(REG_PACKET_CONFIG2), 0x40) << "packet mode with IoHomeOn and PowerFrame off";
  EXPECT_EQ(rig.spi.get_reg(REG_SYNC_CONFIG), 0x72) << "preamble polarity 0x55, three sync bytes";
  EXPECT_EQ(rig.spi.get_reg(REG_SYNC_VALUE1), 0x57);
  EXPECT_EQ(rig.spi.get_reg(REG_SYNC_VALUE1 + 1), 0xFD);
  EXPECT_EQ(rig.spi.get_reg(REG_SYNC_VALUE1 + 2), 0x99);
  EXPECT_EQ(rig.spi.get_reg(REG_PAYLOAD_LENGTH), SOFT_PHY_RX_PROBE_PACKET_LEN) << "the fixed raw receive length";
  EXPECT_EQ(rig.spi.get_reg(REG_OP_MODE) & MODE_MASK, MODE_RX);
  EXPECT_FALSE(rig.radio.is_failed());
}

/// What belongs to the chip is programmed by one piece of code: both drivers leave the same values behind in every
/// register that does not decide the framing, for either output pin.
TEST(RadioSX1276Software, TheChipSettingsAreTheOnesTheOtherDriverProgrammed) {
  for (uint8_t const pa_pin : {SX1276_PA_SELECT_PA_BOOST, static_cast<uint8_t>(0x00)}) {
    Sx1276ModelSpi chip_mode_spi;
    Sx1276ModelSpi software_spi;
    MockPin rst, dio0, dio4(false);
    RadioSX1276 chip_mode(&chip_mode_spi, &rst, &dio0, &dio4, 17, pa_pin);
    RadioSX1276Software software(&software_spi, &rst, &dio0, &dio4, 17, pa_pin);
    ASSERT_TRUE(chip_mode.init());
    ASSERT_TRUE(software.init());

    for (uint8_t const reg :
         {REG_OSC,         REG_DIO_MAPPING1, REG_DIO_MAPPING2, REG_PLLHOP,   REG_PA_RAMP,         REG_FIFO_THRESH,
          REG_RSSI_CONFIG, REG_RX_CONFIG,    REG_AFC_FEI,      REG_LNA,      REG_PREAMBLE_DETECT, REG_RX_BW,
          REG_AFC_BW,      REG_BITRATE_MSB,  REG_BITRATE_LSB,  REG_FDEV_MSB, REG_FDEV_LSB,        REG_PA_CONFIG,
          REG_OCP,         REG_PREAMBLE_MSB, REG_PREAMBLE_LSB, REG_FRF_MSB,  REG_FRF_MID,         REG_FRF_LSB}) {
      EXPECT_EQ(software_spi.get_reg(reg), chip_mode_spi.get_reg(reg)) << "register 0x" << std::hex << int(reg);
    }
  }
}

/// Same pins and limits: the software driver is built from the arguments of the other.
TEST(RadioSX1276Software, TakesTheSameConstructorArgumentsAsTheChipModeDriver) {
  static_assert(std::is_constructible_v<RadioSX1276Software, SpiAccess *, esphome::InternalGPIOPin *,
                                        esphome::InternalGPIOPin *, esphome::InternalGPIOPin *, uint8_t, uint8_t>);
  static_assert(std::is_constructible_v<RadioSX1276, SpiAccess *, esphome::InternalGPIOPin *,
                                        esphome::InternalGPIOPin *, esphome::InternalGPIOPin *, uint8_t, uint8_t>);
}

/// The tuning options both read are the same ones, and set the same registers and times.
TEST(RadioSX1276Software, ReadsTheSameTuningAsTheChipModeDriver) {
  TuningConfig tuning;
  tuning.sx1276_rx_bandwidth = SX1276RxBandwidth::BW_83_3_KHZ;
  tuning.sx1276_discovery_hop_slice_ms = 17;
  Sx1276ModelSpi chip_mode_spi;
  Sx1276ModelSpi software_spi;
  MockPin rst, dio0, dio4(false);
  RadioSX1276 chip_mode(&chip_mode_spi, &rst, &dio0, &dio4, 17, 0x80);
  RadioSX1276Software software(&software_spi, &rst, &dio0, &dio4, 17, 0x80);

  chip_mode.apply_tuning(tuning);
  software.apply_tuning(tuning);

  EXPECT_EQ(software_spi.get_reg(REG_RX_BW), static_cast<uint8_t>(SX1276RxBandwidth::BW_83_3_KHZ));
  EXPECT_EQ(software_spi.get_reg(REG_RX_BW), chip_mode_spi.get_reg(REG_RX_BW));
  EXPECT_EQ(software_spi.get_reg(REG_AFC_BW), chip_mode_spi.get_reg(REG_AFC_BW));
  EXPECT_EQ(software.hop_dwell_ms(tuning), 17);
  EXPECT_EQ(software.hop_dwell_ms(tuning), chip_mode.hop_dwell_ms(tuning));
  EXPECT_NEAR(software.preamble_ms_for_bytes(software.response_preamble()),
              chip_mode.preamble_ms_for_bytes(chip_mode.response_preamble()), 0.5)
      << "the response preamble lasts as long on either";
}

/// A duration asked of either driver is the same time on the air: the chip's own mode sends ten bit times per
/// preamble byte and software framing eight, and each driver reports its own number.
TEST(RadioSX1276Software, AnAskedPreambleDurationTakesTheSameTimeOnAirAsInTheChipsOwnMode) {
  Sx1276ModelSpi spi_a;
  Sx1276ModelSpi spi_b;
  MockPin rst, dio0, dio4(false);
  RadioSX1276 chip_mode(&spi_a, &rst, &dio0, &dio4, 17, 0x80);
  RadioSX1276Software software(&spi_b, &rst, &dio0, &dio4, 17, 0x80);

  for (float const ms : {10.0F, 213.0F, 430.0F}) {
    RadioTxConfig chip_cfg{};
    chip_cfg.preamble_len = chip_mode.preamble_bytes_for_ms(ms);
    RadioTxConfig soft_cfg{};
    soft_cfg.preamble_len = software.preamble_bytes_for_ms(ms);

    EXPECT_NE(chip_cfg.preamble_len, soft_cfg.preamble_len) << "a different number of bytes for the same time";
    EXPECT_NEAR(software.tx_air_time_us(15, soft_cfg), chip_mode.tx_air_time_us(15, chip_cfg), 300.0) << ms << " ms";
  }
}

TEST(RadioSX1276Software, IsNamedForItsFramingAndSaysItsTurnaroundIsNotMeasured) {
  Rig rig;
  EXPECT_STREQ(rig.radio.chip_name(), "sx1276_software");
  EXPECT_FALSE(rig.radio.has_fast_tx_rx_turnaround());
}

// ============================================================================
// Receiving
// ============================================================================

/// A frame without pauses and frames with pauses of one, two and three bit times (the longest the decoder
/// skips) are received: the chip drops the latter in its own mode.
TEST(RadioSX1276Software, ReceivesFramesWithAndWithoutPausesBetweenCharacters) {
  struct Case {
    const char *name;
    const std::vector<uint8_t> *frame;
    Pauses pauses;
  };
  const Case cases[] = {
      {"no pause", &kChallenge, {{}, 0}},
      {"challenge, one bit", &kChallenge, {{5, 13}, 1}},
      {"challenge, two bits", &kChallenge, {{5, 13}, 2}},
      {"closing reply, one bit", &kClosingReply, {{5}, 1}},
      {"closing reply, three bits at three places", &kClosingReply, {{5, 13, 24}, 3}},
  };
  for (const Case &c : cases) {
    Rig rig;
    rig.spi.begin_reception(raw_window(*c.frame, c.pauses), 3);

    RadioRxPacket packet{};
    ASSERT_TRUE(rig.radio.wait_for_packet(packet, 20000)) << c.name;

    EXPECT_EQ(received(packet), *c.frame) << c.name;
  }
}

/// While a frame arrives the chip is left alone: after the sync word was seen the driver reads the level once,
/// the FIFO twice (the first three bytes, then the rest of the frame) and does nothing else until it is read.
TEST(RadioSX1276Software, ReadsTheFifoTwiceAndNothingElseWhileAFrameArrives) {
  Rig rig;
  // PayloadReady stays away: the frame is finished from its own air time, as the shared flow does.
  rig.spi.begin_reception(raw_window(kChallenge, {{5, 13}, 1}), 1000);

  RadioRxPacket packet{};
  ASSERT_TRUE(rig.radio.wait_for_packet(packet, 20000));
  EXPECT_EQ(received(packet), kChallenge);

  std::vector<Transaction> const after = rig.spi.after_sync_sighting();
  ASSERT_GE(after.size(), 3u);
  EXPECT_EQ(after[0].reg, REG_RSSI_VALUE) << "the frame's level, taken once";
  EXPECT_EQ(after[1].reg, REG_FIFO);
  EXPECT_EQ(after[1].bytes, SOFT_PHY_EARLY_HEADER_RAW_BYTES) << "the first read takes the length";
  EXPECT_EQ(after[2].reg, REG_FIFO);
  EXPECT_FALSE(after[2].write);
  EXPECT_EQ(rig.spi.fifo_bytes_read(), after[1].bytes + after[2].bytes) << "no byte read twice, none read late";
  for (size_t i = 3; i < after.size(); i++)
    EXPECT_NE(after[i].reg, REG_FIFO) << "no third read of the FIFO, transaction " << i;
  EXPECT_LT(rig.spi.fifo_bytes_read(), SOFT_PHY_RX_PROBE_PACKET_LEN)
      << "the end of the fixed length was not waited for";
}

/// The first read waits until the shortest frame can be complete and the second until this frame can be, so the
/// chip is not read while either is on air.
TEST(RadioSX1276Software, EachFifoReadWaitsForTheAirTimeOfWhatItTakes) {
  Rig rig;
  rig.spi.begin_reception(raw_window(kClosingReply), 1000);

  RadioRxPacket packet{};
  ASSERT_TRUE(rig.radio.wait_for_packet(packet, 20000));

  std::vector<Transaction> const after = rig.spi.after_sync_sighting();
  ASSERT_GE(after.size(), 3u);
  uint32_t const sync_us = after[0].at_us;  // the level, read as soon as the sync word is seen
  EXPECT_GE(after[1].at_us - sync_us, soft_phy_air_time_us(soft_phy_raw_bytes_for_frame(FRAME_MIN_SIZE)));
  EXPECT_GE(after[2].at_us - sync_us, soft_phy_air_time_us(soft_phy_raw_bytes_for_frame(kClosingReply.size())));
}

/// A frame that outlasts the second read is still on air when that read fails: nothing touches the chip again until
/// the whole fixed length has had its air time.
TEST(RadioSX1276Software, AFrameThatOutlastsTheSecondReadIsLeftAloneUntilTheFixedLengthHasArrived) {
  Rig rig;
  rig.spi.begin_reception(raw_window(kClosingReply, {{2, 5, 8, 11, 14, 17, 20, 23}, 3}), 3);

  RadioRxPacket packet{};
  ASSERT_TRUE(rig.radio.wait_for_packet(packet, 20000));
  EXPECT_EQ(received(packet), kClosingReply);

  std::vector<Transaction> const after = rig.spi.after_sync_sighting();
  ASSERT_GE(after.size(), 4u);
  EXPECT_EQ(after[2].reg, REG_FIFO) << "the second read, which holds no whole frame";
  EXPECT_GE(after[3].at_us - after[0].at_us, soft_phy_air_time_us(SOFT_PHY_RX_PROBE_PACKET_LEN));
}

/// A slice of a scan that hears nothing leaves the receiver running: a restart through standby would leave it deaf
/// for part of every slice. A frame that arrives in the next slice is read.
TEST(RadioSX1276Software, ASliceThatHearsNothingDoesNotRestartTheReceiverAndTheNextOneReadsAFrame) {
  Rig rig;
  size_t const mode_writes = rig.spi.writes_of(REG_OP_MODE);
  size_t const restarts = rig.spi.writes_of(REG_RX_CONFIG);

  RadioRxPacket nothing{};
  for (int slice = 0; slice < 3; slice++)
    EXPECT_FALSE(rig.radio.wait_for_packet(nothing, 5));
  EXPECT_EQ(rig.spi.writes_of(REG_OP_MODE), mode_writes) << "no standby, no new receive mode";
  EXPECT_EQ(rig.spi.writes_of(REG_RX_CONFIG), restarts) << "the receiver chain is not restarted";

  rig.spi.begin_reception(raw_window(kChallenge), 1000);
  RadioRxPacket packet{};
  ASSERT_TRUE(rig.radio.wait_for_packet(packet, 20000));
  EXPECT_EQ(received(packet), kChallenge);
}

/// A reception the chip gave up leaves its sync flag and its first bytes behind; the next frame is not read as the
/// rest of it.
TEST(RadioSX1276Software, AReceptionThatNeverCompletesDoesNotSpoilTheNextFrame) {
  Rig rig;
  rig.spi.begin_abandoned_reception(std::vector<uint8_t>(SOFT_PHY_RX_PROBE_PACKET_LEN, 0x00));
  RadioRxPacket nothing{};
  EXPECT_FALSE(rig.radio.wait_for_packet(nothing, 20000));
  EXPECT_FALSE(rig.radio.is_sync_detected());

  rig.spi.begin_reception(raw_window(kChallenge), 1000);
  RadioRxPacket packet{};
  ASSERT_TRUE(rig.radio.wait_for_packet(packet, 20000));

  EXPECT_EQ(received(packet), kChallenge);
}

/// A reply that arrives with a wrong data bit is handed up as an unparsable packet marked damaged, so the exchange
/// waiting for it can ask again at once; noise and an intact frame carry no mark.
TEST(RadioSX1276Software, AFrameWithAWrongDataBitIsDeliveredMarkedDamaged) {
  Rig rig;
  std::vector<uint8_t> window = raw_window(kChallenge);
  window[4] ^= 0x04;  // a data bit of the fourth cell
  rig.spi.begin_reception(window, 3);
  RadioRxPacket packet{};
  packet.damaged = false;
  ASSERT_TRUE(rig.radio.wait_for_packet(packet, 20000));
  EXPECT_TRUE(packet.damaged);
  IoFrame frame{};
  EXPECT_FALSE(parse(packet.data, packet.len, frame)) << "what is handed up is not a frame";
}

TEST(RadioSX1276Software, NoiseAndIntactFramesAreNotMarkedDamaged) {
  Rig rig;
  rig.spi.begin_reception(std::vector<uint8_t>(SOFT_PHY_RX_PROBE_PACKET_LEN, 0x00), 3);
  RadioRxPacket noise{};
  noise.damaged = true;  // a stale mark of an earlier reception must not survive
  (void) rig.radio.wait_for_packet(noise, 20000);
  EXPECT_FALSE(noise.damaged);

  rig.spi.begin_reception(raw_window(kChallenge), 3);
  RadioRxPacket frame{};
  frame.damaged = true;
  ASSERT_TRUE(rig.radio.wait_for_packet(frame, 20000));
  EXPECT_FALSE(frame.damaged);
}

/// With the wait armed (ADR 0171), a reply with one wrong data bit is handed up as the frame it was, marked with the
/// bit; unarmed, it is the damaged packet it always was.
TEST(RadioSX1276Software, AFrameWithOneWrongBitIsCorrectedOnlyInAnArmedWait) {
  std::vector<uint8_t> window = raw_window(kChallenge);
  window[4] ^= 0x04;  // one data bit of the fourth cell: cell 3, bit 0 reads 0x04 as bit 5 of the 4th byte window

  for (bool armed : {true, false}) {
    Rig rig;
    rig.radio.arm_rx_bit_correction(armed);
    rig.spi.begin_reception(window, 3);
    RadioRxPacket packet{};
    packet.corrected_bit = 77;  // a stale mark must not survive
    ASSERT_TRUE(rig.radio.wait_for_packet(packet, 20000)) << "armed " << armed;
    if (armed) {
      EXPECT_EQ(received(packet), kChallenge);
      EXPECT_TRUE(packet.corrected());
      EXPECT_FALSE(packet.damaged);
    } else {
      EXPECT_FALSE(packet.corrected()) << "armed " << armed;
      EXPECT_TRUE(packet.damaged) << "armed " << armed;
    }
  }
}

/// Idle reception never corrects, whatever the arming says: a corrected frame in an idle wait would
/// invent a device or a remote press.
TEST(RadioSX1276Software, IdleReceptionNeverCorrectsAFrame) {
  Rig rig;
  rig.radio.arm_rx_bit_correction(true);
  std::vector<uint8_t> window = raw_window(kChallenge);
  window[4] ^= 0x04;
  rig.spi.begin_reception(window);
  rig.radio.fire_dio();

  RadioRxPacket packet{};
  packet.corrected_bit = 77;
  const bool got = rig.radio.check_for_packet(packet);

  EXPECT_FALSE(packet.corrected());
  if (got) {
    IoFrame frame{};
    EXPECT_FALSE(parse(packet.data, packet.len, frame)) << "nothing but a raw damaged packet may come out";
  }
}

/// A task preempted past the deadline after the second read finds the payload complete and its wait over. The frame is
/// left for the next wait, which reads the rest behind the bytes kept.
TEST(RadioSX1276Software, AFrameThatCompletedWhileItsWaitRanOutIsDeliveredByTheNextWait) {
  Rig rig;
  esphome::test_clock::ManualClock const clock;
  rig.spi.begin_abandoned_reception(raw_window(kClosingReply, {{2, 5, 8, 11, 14, 17, 20, 23}, 3}));
  unsigned fifo_reads = 0;
  rig.spi.on_fifo_read = [&] {
    if (++fifo_reads != 2)
      return;
    esphome::test_clock::advance_ms(SOFT_PHY_POST_SYNC_GRACE_MS);
    rig.spi.complete_reception();
    rig.radio.fire_dio();
  };

  RadioRxPacket packet{};
  EXPECT_FALSE(rig.radio.wait_for_packet(packet, 5));
  ASSERT_TRUE(rig.radio.wait_for_packet(packet, 5));

  EXPECT_EQ(received(packet), kClosingReply);
  EXPECT_EQ(rig.spi.fifo_bytes_read(), SOFT_PHY_RX_PROBE_PACKET_LEN);
}

/// A frame whose pauses carry it past the length of the second read is fetched in full at the end of the fixed
/// length. Every byte of the reception is read once, from the kept copy or from the FIFO, never twice.
TEST(RadioSX1276Software, AFrameLongerThanItsSecondReadIsReadWholeWithoutReadingAnyByteTwice) {
  Rig rig;
  // Eight pauses of three bits push the closing reply past the 34 bytes the second read covers.
  rig.spi.begin_reception(raw_window(kClosingReply, {{2, 5, 8, 11, 14, 17, 20, 23}, 3}), 3);

  RadioRxPacket packet{};
  ASSERT_TRUE(rig.radio.wait_for_packet(packet, 20000));

  EXPECT_EQ(received(packet), kClosingReply);
  EXPECT_EQ(rig.spi.fifo_bytes_read(), SOFT_PHY_RX_PROBE_PACKET_LEN) << "the window once, in two or three reads";
}

/// The longest frame, a 1W add-controller with its trailer, packs into 47 of the 48 raw bytes: the second read
/// stops short of its end and the fixed length completes it.
TEST(RadioSX1276Software, ReceivesTheLongestFrameWithItsMacTrailer) {
  Rig rig;
  std::vector<uint8_t> const frame = add_controller_with_trailer();
  rig.spi.begin_reception(raw_window(frame), 3);

  RadioRxPacket packet{};
  ASSERT_TRUE(rig.radio.wait_for_packet(packet, 20000));

  EXPECT_EQ(received(packet), frame);
  EXPECT_EQ(rig.spi.fifo_bytes_read(), SOFT_PHY_RX_PROBE_PACKET_LEN);
}

/// Bytes of one reception never reach the next: after a frame is delivered with part of its window unread, the
/// next frame is read from an empty FIFO and an empty copy.
TEST(RadioSX1276Software, TheNextReceptionStartsFromAnEmptyFifoAndNoKeptBytes) {
  Rig rig;
  rig.spi.begin_reception(raw_window(kClosingReply), 1000);
  RadioRxPacket first{};
  ASSERT_TRUE(rig.radio.wait_for_packet(first, 20000));
  ASSERT_EQ(received(first), kClosingReply);
  EXPECT_EQ(rig.spi.rx_fifo_left(), 0u) << "the unread rest of the window left with the reception";

  rig.spi.begin_reception(raw_window(kChallenge, {{5, 13}, 2}), 1000);
  RadioRxPacket second{};
  ASSERT_TRUE(rig.radio.wait_for_packet(second, 20000));

  EXPECT_EQ(received(second), kChallenge);
}

/// An unreadable reception still ends clean: noise after a sync match is not decoded, and the frame after it is.
TEST(RadioSX1276Software, NoiseAfterASyncMatchDoesNotSpoilTheNextFrame) {
  Rig rig;
  std::vector<uint8_t> noise(SOFT_PHY_RX_PROBE_PACKET_LEN, 0x00);
  rig.spi.begin_reception(noise, 3);
  RadioRxPacket garbage{};
  rig.radio.wait_for_packet(garbage, 20000);
  EXPECT_EQ(rig.spi.rx_fifo_left(), 0u);

  rig.spi.begin_reception(raw_window(kChallenge), 3);
  RadioRxPacket packet{};
  ASSERT_TRUE(rig.radio.wait_for_packet(packet, 20000));

  EXPECT_EQ(received(packet), kChallenge);
}

/// The frame's level is the one taken when its sync word was seen, not the floor read after it.
TEST(RadioSX1276Software, ReportsTheLevelTakenAtTheSyncWord) {
  Rig rig;
  rig.spi.set_reg(REG_RSSI_VALUE, 100);
  rig.spi.begin_reception(raw_window(kChallenge), 1000);

  RadioRxPacket packet{};
  ASSERT_TRUE(rig.radio.wait_for_packet(packet, 20000));

  EXPECT_TRUE(rig.radio.get_last_capture().rssi_known);
  EXPECT_EQ(rig.radio.get_last_capture().rssi_dbm, -50);
}

// ============================================================================
// Idle reception
// ============================================================================

/// With no interrupt on the sync word, an idle frame is read once, when the chip reports its fixed-length
/// payload: one FIFO read of the whole window and no register read in front of it.
TEST(RadioSX1276Software, AnIdleFrameIsReadInOneBurstWhenItsPayloadIsReady) {
  Rig rig;
  rig.spi.begin_reception(raw_window(kChallenge, {{5, 13}, 2}));
  rig.radio.fire_dio();

  RadioRxPacket packet{};
  ASSERT_TRUE(rig.radio.check_for_packet(packet));

  EXPECT_EQ(received(packet), kChallenge);
  std::vector<Transaction> const after = rig.spi.after_sync_sighting();
  ASSERT_GE(after.size(), 1u);
  EXPECT_EQ(after[0].reg, REG_FIFO);
  EXPECT_EQ(after[0].bytes, SOFT_PHY_RX_PROBE_PACKET_LEN);
  EXPECT_EQ(rig.spi.fifo_bytes_read(), SOFT_PHY_RX_PROBE_PACKET_LEN);
}

/// The idle hop keeps off a channel that has a frame on it, and while it does the chip is not touched: one
/// read of the sync flag, then a hold that answers without SPI.
TEST(RadioSX1276Software, TheIdleHopHoldsAFrameWithOneSyncReadAndThenNoSpi) {
  Rig rig;
  rig.spi.begin_reception(raw_window(kChallenge), 1000);

  EXPECT_TRUE(rig.radio.reception_in_progress());
  size_t const after_first = rig.spi.transactions().size();
  EXPECT_TRUE(rig.radio.reception_in_progress());
  EXPECT_TRUE(rig.radio.reception_in_progress());

  EXPECT_EQ(rig.spi.transactions().size(), after_first) << "a running hold costs no transaction";
}

/// The sync flag is read-only and outlives a reception the chip gave up. It holds the hop for one frame's time, then
/// the receiver is restarted and the hop goes on.
TEST(RadioSX1276Software, ASyncFlagWithNoFrameBehindItHoldsTheIdleHopOnceOnly) {
  Rig rig;
  rig.spi.begin_abandoned_reception(raw_window(kChallenge));

  unsigned held = 0;
  while (rig.radio.reception_in_progress() && held < 3 * RX_HOP_HOLDOFF_US)
    held++;

  EXPECT_GT(held, 0u);
  EXPECT_LE(held, RX_HOP_HOLDOFF_US) << "one holdoff, not renewed by the flag that stays set";
  EXPECT_FALSE(rig.radio.is_sync_detected());
  EXPECT_EQ(rig.spi.get_reg(REG_OP_MODE) & MODE_MASK, MODE_RX);
}

/// When the chip drops a reception by itself and the next frame's preamble holds the channel, nothing of the first one
/// is left for that frame: no bytes in the FIFO, and not its level.
TEST(RadioSX1276Software, AReceptionTheChipDroppedLeavesNothingForTheFrameAfterIt) {
  Rig rig;
  rig.spi.set_reg(REG_RSSI_VALUE, 200);
  rig.spi.begin_abandoned_reception(raw_window(kClosingReply));
  ASSERT_TRUE(rig.radio.reception_in_progress());
  rig.spi.drop_sync_flag();
  rig.spi.begin_preamble();
  for (uint32_t i = 0; i < RX_HOP_HOLDOFF_US; i++)
    static_cast<void>(esphome::micros());

  EXPECT_TRUE(rig.radio.reception_in_progress()) << "held for the preamble now";
  EXPECT_EQ(rig.spi.rx_fifo_left(), 0u);

  rig.spi.set_reg(REG_RSSI_VALUE, 100);
  rig.spi.begin_reception(raw_window(kChallenge), 1000);
  RadioRxPacket packet{};
  ASSERT_TRUE(rig.radio.wait_for_packet(packet, 20000));
  EXPECT_EQ(received(packet), kChallenge);
  EXPECT_EQ(rig.radio.get_last_capture().rssi_dbm, -50);
}

/// A payload that became ready after the loop looked for it is fetched by the next pass, not thrown away.
TEST(RadioSX1276Software, AFrameReadyWhenTheHoldRunsOutIsStillDelivered) {
  Rig rig;
  rig.spi.begin_reception(raw_window(kChallenge));
  ASSERT_TRUE(rig.radio.reception_in_progress());
  for (uint32_t i = 0; i < RX_HOP_HOLDOFF_US; i++)
    static_cast<void>(esphome::micros());
  rig.radio.fire_dio();

  EXPECT_TRUE(rig.radio.reception_in_progress());

  RadioRxPacket packet{};
  ASSERT_TRUE(rig.radio.check_for_packet(packet));
  EXPECT_EQ(received(packet), kChallenge);
}

TEST(RadioSX1276Software, TheIdleHopMovesOnWhenNothingIsOnTheChannelAndStaysForAPreamble) {
  Rig rig;
  EXPECT_FALSE(rig.radio.reception_in_progress());

  rig.spi.begin_preamble();
  EXPECT_TRUE(rig.radio.reception_in_progress()) << "a start preamble whose sync word is still to come";
}

/// A hop is the chip's fast hop: only the frequency registers change, and the receiver chain restarts.
TEST(RadioSX1276Software, ChangesChannelWithTheFastHopAndRestartsTheReceiver) {
  Rig rig;
  size_t const mode_writes = rig.spi.writes_of(REG_OP_MODE);
  size_t const restarts = rig.spi.writes_of(REG_RX_CONFIG);

  rig.radio.change_frequency(FREQ_CH1);

  uint64_t const frf = ((uint64_t) FREQ_CH1 << 19) / FXOSC;
  EXPECT_EQ(rig.spi.get_reg(REG_FRF_MSB), (uint8_t) ((frf >> 16) & 0xFF));
  EXPECT_EQ(rig.spi.get_reg(REG_FRF_LSB), (uint8_t) (frf & 0xFF));
  EXPECT_EQ(rig.spi.writes_of(REG_OP_MODE), mode_writes) << "no standby on the way";
  EXPECT_EQ(rig.spi.writes_of(REG_RX_CONFIG), restarts + 1);
  EXPECT_EQ(rig.radio.get_current_freq(), FREQ_CH1);
}

/// A frame cut short by a hop leaves nothing for the next channel: no bytes, no sync flag, no interrupt.
TEST(RadioSX1276Software, AHopDropsWhatHadArrivedOnTheOldChannel) {
  Rig rig;
  rig.spi.begin_reception(raw_window(kClosingReply), 1000);
  rig.radio.fire_dio();

  rig.radio.change_frequency(FREQ_CH3);

  EXPECT_EQ(rig.spi.rx_fifo_left(), 0u);
  EXPECT_FALSE(rig.radio.is_sync_detected());
  EXPECT_FALSE(rig.radio.is_dio_fired());
}

// ============================================================================
// Sending
// ============================================================================

/// The frame goes out framed in software: its CRC, the UART cells and the length of the encoded frame as the
/// packet length, then the receive length again.
TEST(RadioSX1276Software, SendsTheFrameEncodedInSoftwareAndRestoresTheReceiveLength) {
  Rig rig;
  RadioTxConfig cfg{};
  cfg.freq_hz = FREQ_CH2;
  cfg.preamble_len = 0x0123;

  TxResult const result = rig.radio.send_packet(kClosingReply.data(), kClosingReply.size(), cfg);

  EXPECT_TRUE(result.sent());
  std::vector<uint8_t> const on_air = test::uart_packed_on_air_bytes(kClosingReply);
  EXPECT_EQ(rig.spi.sent_frame(), on_air);
  // Every write of RegPayloadLength, in order: the init value, the encoded length, the receive length again.
  std::vector<uint8_t> lengths;
  for (const auto &entry : rig.spi.write_log()) {
    if (entry.first == REG_PAYLOAD_LENGTH)
      lengths.push_back(entry.second);
  }
  EXPECT_EQ(lengths, (std::vector<uint8_t>{SOFT_PHY_RX_PROBE_PACKET_LEN, static_cast<uint8_t>(on_air.size()),
                                           SOFT_PHY_RX_PROBE_PACKET_LEN}));
  EXPECT_EQ(rig.spi.get_reg(REG_PREAMBLE_MSB), 0x01);
  EXPECT_EQ(rig.spi.get_reg(REG_PREAMBLE_LSB), 0x23);
  EXPECT_EQ(rig.spi.get_reg(REG_OP_MODE) & MODE_MASK, MODE_RX) << "listening again";
}

/// A reception cut short by the switch to Tx leaves bytes in the shared FIFO; the frame is loaded behind an
/// emptied one.
TEST(RadioSX1276Software, SendsBehindAnEmptiedFifoAfterAReceptionWasCutShort) {
  Rig rig;
  rig.spi.begin_reception(raw_window(kChallenge), 1000);
  RadioTxConfig cfg{};
  cfg.freq_hz = FREQ_CH2;
  cfg.preamble_len = 16;

  EXPECT_TRUE(rig.radio.send_packet(kChallenge.data(), kChallenge.size(), cfg).sent());

  EXPECT_EQ(rig.spi.sent_frame(), test::uart_packed_on_air_bytes(kChallenge));
  EXPECT_EQ(rig.spi.rx_fifo_left(), 0u);
}

TEST(RadioSX1276Software, ATransmissionThatNeverEndsLeavesTheReceiverRunning) {
  Rig rig;
  rig.spi.on_tx_start = nullptr;  // PacketSent never reaches the host
  RadioTxConfig cfg{};
  cfg.freq_hz = FREQ_CH2;
  cfg.preamble_len = 16;

  TxResult const result = rig.radio.send_packet(kChallenge.data(), kChallenge.size(), cfg);

  EXPECT_FALSE(result.sent());
  EXPECT_EQ(rig.spi.get_reg(REG_OP_MODE) & MODE_MASK, MODE_RX);
  EXPECT_EQ(rig.spi.get_reg(REG_PAYLOAD_LENGTH), SOFT_PHY_RX_PROBE_PACKET_LEN);
  EXPECT_FALSE(rig.radio.is_failed());
}

/// A chip that reset under the transmit current lost its configuration; the driver programs it again, so the next
/// frame is received with software framing and not by the chip's default.
TEST(RadioSX1276Software, AChipThatResetDuringATransmissionIsConfiguredAgain) {
  Rig rig;
  rig.spi.on_tx_start = nullptr;
  rig.spi.reset_chip_on_next_tx();
  RadioTxConfig cfg{};
  cfg.freq_hz = FREQ_CH2;
  cfg.preamble_len = 16;

  EXPECT_FALSE(rig.radio.send_packet(kChallenge.data(), kChallenge.size(), cfg).sent());

  EXPECT_EQ(rig.spi.get_reg(REG_PACKET_CONFIG2), 0x40);
  EXPECT_EQ(rig.spi.get_reg(REG_SYNC_CONFIG), 0x72);
  EXPECT_EQ(rig.spi.get_reg(REG_PAYLOAD_LENGTH), SOFT_PHY_RX_PROBE_PACKET_LEN);
  EXPECT_EQ(rig.spi.get_reg(REG_OP_MODE) & MODE_MASK, MODE_RX);

  rig.spi.begin_reception(raw_window(kChallenge, {{5}, 1}), 3);
  RadioRxPacket packet{};
  ASSERT_TRUE(rig.radio.wait_for_packet(packet, 20000));
  EXPECT_EQ(received(packet), kChallenge);
}

// ============================================================================
// Failure
// ============================================================================

TEST(RadioSX1276Software, InitFailsOnWrongVersionAndProgramsNothing) {
  Sx1276ModelSpi spi;
  spi.set_reg(REG_VERSION, 0x00);
  MockPin rst, dio0, dio4(false);
  RadioSX1276Software radio(&spi, &rst, &dio0, &dio4, 17, 0x80);

  EXPECT_FALSE(radio.init());

  EXPECT_TRUE(radio.is_failed());
  ASSERT_NE(radio.failure_reason(), nullptr);
  EXPECT_NE(std::string(radio.failure_reason()).find("not found"), std::string::npos);
  EXPECT_EQ(spi.writes_of(REG_PACKET_CONFIG2), 0u);
}
