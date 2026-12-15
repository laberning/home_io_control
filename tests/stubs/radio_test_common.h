#pragma once

#include "radio_interface.h"
#include "radio_soft_phy.h"  // io868_tx_air_time_us() for the airtime model
#include "radio_sx1276.h"    // the SX1276 bounds of the generic double
#include "../support/timed_release.h"
#include <esphome/core/gpio.h>
#include <esphome/core/hal.h>

#include <algorithm>
#include <cstdlib>
#include <deque>
#include <functional>
#include <limits>
#include <map>
#include <optional>
#include <utility>
#include <vector>

// ============================================================================
// Common test doubles for radio drivers
// ============================================================================

// --- Preamble durations on a raw-stream radio --------------------------------
// MockRadio, the SX1262 and the LR1121 send 8 bit periods per preamble byte at 38400 bps (the
// SX1276 sends 10, see SX1276_PREAMBLE_BITS_PER_BYTE). These convert like RadioDriver::
// preamble_bytes_for_ms() does for them, so a test can state a duration or a byte count and the
// other side of the conversion without a driver in hand.
constexpr uint16_t mock_preamble_bytes(double ms) {
  return static_cast<uint16_t>(ms * esphome::home_io_control::IO868_LINE_RATE_BPS / 1000.0 / 8.0 + 0.5);
}
/// Function form of mock_preamble_bytes(), the shape OneWayPreambleBytesFn takes.
inline uint16_t mock_preamble_bytes_for_ms(float ms) { return mock_preamble_bytes(ms); }
constexpr float mock_preamble_ms(uint16_t bytes) {
  return static_cast<float>(bytes * 8.0 * 1000.0 / esphome::home_io_control::IO868_LINE_RATE_BPS);
}
/// A long preamble as a programmed byte count, for tests that hand a driver or the engine a length
/// directly (213 ms on a raw-stream radio). The component sets no preamble in bytes (ADR 0119); a
/// test that needs a wake-up label uses MOCK_WAKE_PREAMBLE instead, which lasts the default wake-up.
inline constexpr uint16_t TEST_LONG_PREAMBLE_BYTES = 1024;
/// The default durations as programmed bytes on a raw-stream radio: 2448 / 48 / 17 / 96.
inline constexpr uint16_t MOCK_WAKE_PREAMBLE = mock_preamble_bytes(esphome::home_io_control::LOW_POWER_WAKE_MS);
inline constexpr uint16_t MOCK_START_PREAMBLE = mock_preamble_bytes(esphome::home_io_control::START_PREAMBLE_MS);
inline constexpr uint16_t MOCK_RESPONSE_PREAMBLE = mock_preamble_bytes(esphome::home_io_control::RESPONSE_PREAMBLE_MS);
inline constexpr uint16_t MOCK_COLD_REPLY_PREAMBLE =
    mock_preamble_bytes(esphome::home_io_control::COLD_BROADCAST_REPLY_PREAMBLE_MS);

// --- Mock SPI ---------------------------------------------------------------
class MockSpi : public esphome::home_io_control::SpiAccess {
 public:
  void spi_enable() override {}
  void spi_disable() override {}
  uint8_t spi_transfer(uint8_t data) override { return 0; }
  void spi_write(uint8_t data) override {}
  uint8_t spi_read() override { return 0; }
};

// --- Mock GPIO --------------------------------------------------------------
class MockPin : public esphome::InternalGPIOPin {
 public:
  explicit MockPin(bool initial = false) : value_(initial) {}
  bool digital_read() override { return value_; }
  void set_value(bool v) { value_ = v; }

  // Configured pin flags, as if set once by codegen from YAML (e.g. pullup:/pulldown:) --
  // returned by get_flags() regardless of any pin_mode() calls that happen afterward. This
  // mirrors real ESP32InternalGPIOPin::pin_mode(), which only programs the IDF GPIO driver and
  // never mutates the pin's own flags_ member; get_flags() always reads back the configuration,
  // not the pin's current transient direction. See BusyPinAsResetStrapGuard
  // (radio_lr1121_firmware_updater.cpp) for the fix this distinction is needed to test.
  void set_flags(esphome::gpio::Flags flags) { configured_flags_ = flags; }
  esphome::gpio::Flags get_flags() const override { return configured_flags_; }
  // Records every pin_mode() call (direction flip to OUTPUT, then whatever is restored on the
  // way back) so tests can assert what a RAII guard restored, not just that it restored *something*.
  void pin_mode(esphome::gpio::Flags flags) override { pin_mode_calls_.push_back(flags); }
  const std::vector<esphome::gpio::Flags> &pin_mode_calls() const { return pin_mode_calls_; }

 private:
  bool value_;
  esphome::gpio::Flags configured_flags_{esphome::gpio::FLAG_INPUT};
  std::vector<esphome::gpio::Flags> pin_mode_calls_;
};

// --- Mock radio driver (generic, queue-based) ---------------------------------
class MockRadio : public esphome::home_io_control::RadioDriver {
 public:
  MockRadio() : send_count_(0) {}

  /// One entry per wait_for_packet()/change_frequency() call, in call order. freq_history() and
  /// wait_timeouts() each record only their own calls, so neither can answer "did it hop before
  /// or after its first listen" for a loop that keeps running after a successful reply (e.g.
  /// collect_broadcast_responses(), which collects for its whole window rather than returning on
  /// the first match) — this interleaved log can.
  enum class CallKind { kWait, kHop };

  /// One rx_queue_ entry: a packet (delivered at once, or at `timed`'s release time when set),
  /// plain silence (every field `std::nullopt`), or a "hold until sent" marker
  /// (`hold_until_send_count` set) — see queue_rx_hold_until_sent().
  struct RxQueueEntry {
    std::optional<esphome::home_io_control::RadioRxPacket> packet;
    std::optional<int> hold_until_send_count;
    std::optional<uint16_t> failed_reception_irq;  ///< Set: a reception that started and failed.
    std::optional<TimedRelease> timed;             ///< Set: `packet` arrives at a replayed time (timed_release.h).
  };

  /// Put the mock on another band (the default is the 868 MHz band).
  void set_band(const esphome::home_io_control::IoBand &band) { band_ = band; }
  [[nodiscard]] const esphome::home_io_control::IoBand &band() const override { return band_; }

  /// Make the mock refuse every tuning (RadioDriver::accepts_tuning()), as a radio does for a value it cannot carry.
  void set_refuses_tuning(bool refuses) { refuses_tuning_ = refuses; }
  [[nodiscard]] bool accepts_tuning(const esphome::home_io_control::TuningConfig &tuning) const override {
    checked_wake_ms_ = tuning.low_power_wake_ms;
    return !refuses_tuning_;
  }
  /// The `low_power_wake_ms` of the last tuning accepts_tuning() was asked about; NaN before the first call.
  [[nodiscard]] float checked_wake_ms() const { return checked_wake_ms_; }

  /// Record what the engine asks of the one-bit correction (RadioDriver::arm_rx_bit_correction()): every call in order,
  /// and whether it is armed now. The mock delivers whatever was queued, as a radio armed or not would for a frame it
  /// can decode.
  void arm_rx_bit_correction(bool armed) override {
    rx_bit_correction_armed_ = armed;
    rx_bit_correction_calls_.push_back(armed);
  }
  [[nodiscard]] bool rx_bit_correction_armed() const { return rx_bit_correction_armed_; }
  [[nodiscard]] const std::vector<bool> &rx_bit_correction_calls() const { return rx_bit_correction_calls_; }

  // RadioDriver interface
  bool init() override { return true; }
  esphome::home_io_control::TxResult send_packet(const uint8_t *data, uint8_t len,
                                                 const esphome::home_io_control::RadioTxConfig &tx_config) override {
    using esphome::home_io_control::TxResult;
    // The clear-channel check, as the real drivers make it: on the TX channel, before anything is
    // sent. The retune it implies is assigned directly, so it stays out of freq_history() for the
    // same reason as the post-send retune below. A busy result sends and records nothing.
    if (tx_config.cca_threshold_dbm.has_value()) {
      current_freq_ = tx_config.freq_hz;
      const std::optional<int16_t> level = this->read_rssi();
      if (level.has_value() && *level >= *tx_config.cca_threshold_dbm)
        return TxResult::channel_busy(*level);
    }
    TxResult result = TxResult::ok();
    if (!tx_results_.empty()) {
      result = tx_results_.front() ? TxResult::ok() : TxResult::failed();
      tx_results_.pop_front();
    }
    tx_configs_.push_back(tx_config);
    if (on_send_)
      on_send_();
    timeline_.record(data, len);  // Before the air-time advance: releases count from TX start.
    send_count_++;
    // peek_ms() has no side effect in either clock mode, so this is meaningful under ManualClock
    // and harmless (if not meaningful) under the default legacy clock.
    send_times_ms_.push_back(esphome::test_clock::peek_ms());
    if (model_tx_airtime_ && esphome::test_clock::is_manual())
      esphome::test_clock::advance_us(this->tx_air_time_us(len, tx_config));
    // Real drivers retune the receiver to the TX frequency as a side effect of sending (e.g.
    // RadioSX1276::send_packet() calls change_frequency(); SoftPhyDriverBase::send_packet() calls
    // set_frequency_register(), which assigns current_freq_ the same way). Assigned directly here,
    // not via change_frequency(), so it does not appear in freq_history() — that vector must keep
    // meaning "retunes the engine explicitly asked for while listening", not "every frequency the
    // radio has ever been on".
    current_freq_ = tx_config.freq_hz;
    return result;
  }
  bool wait_for_packet(esphome::home_io_control::RadioRxPacket &packet, uint32_t timeout_ms) override {
    wait_timeouts_.push_back(timeout_ms);
    call_log_.push_back(CallKind::kWait);
    if (emulate_capture_lifecycle_)
      this->clear_last_capture();
    // Loop rather than a single front() check: a "hold" entry (queue_rx_hold_until_sent()) that
    // has just reached its threshold is consumed and falls through to whatever is queued next,
    // in this same call, rather than costing the caller an extra silent wait_for_packet() round
    // trip to discover it.
    while (!rx_queue_.empty()) {
      RxQueueEntry &front = rx_queue_.front();
      if (front.hold_until_send_count.has_value()) {
        if (send_count_ < *front.hold_until_send_count) {
          this->advance_manual_ms_(std::max(timeout_ms, 1u));
          return false;  // Still holding: not consumed, stays at the front for the next call.
        }
        rx_queue_.pop_front();
        continue;
      }
      if (front.timed.has_value()) {
        // Only a replayed timeline uses this, and it is only meaningful when time is real.
        if (!esphome::test_clock::is_manual())
          std::abort();
        const std::optional<uint64_t> release_us = timeline_.release_us(*front.timed);
        const uint64_t now_us = esphome::test_clock::state().now_us;
        const uint64_t window_us = static_cast<uint64_t>(std::max(timeout_ms, 1u)) * 1000u;
        if (!release_us.has_value() || *release_us > now_us + window_us) {
          // Not sent yet, or arriving after this listen ends: a silent wait, entry kept.
          esphome::test_clock::advance_us(window_us);
          return false;
        }
        // A release already in the past (the reply "arrived" while this side was transmitting or
        // not yet listening) is delivered at once. A captured gap is measured from TX start and
        // so includes the capture's own airtime; when this side's preamble is longer than the
        // capture's, the gap can end inside this side's TX. Delivering keeps the replay neutral
        // about that; dropping it would invent a loss the capture never showed.
        if (*release_us > now_us)
          esphome::test_clock::advance_us(*release_us - now_us);
        // Released: delivered below exactly like an untimed packet.
      }
      if (front.failed_reception_irq.has_value()) {
        // A reception the radio started but could not deliver (CRC or length failure): returns
        // early, well before the timeout, with a valid capture describing it — the shape a real
        // driver's failed reception has.
        const uint16_t irq = *front.failed_reception_irq;
        rx_queue_.pop_front();
        this->last_capture_ = esphome::home_io_control::RadioCaptureInfo{};
        this->last_capture_.valid = true;
        this->last_capture_.crc_error = true;
        this->last_capture_.irq_status = irq;
        this->last_capture_.freq_hz = current_freq_;
        this->advance_manual_ms_(1);
        return false;
      }
      std::optional<esphome::home_io_control::RadioRxPacket> entry = front.packet;
      rx_queue_.pop_front();
      if (!entry.has_value()) {
        this->advance_manual_ms_(std::max(timeout_ms, 1u));
        return false;  // Queued silence: a slice that times out with nothing received.
      }
      packet = *entry;
      if (on_deliver_)
        on_deliver_();
      if (emulate_capture_lifecycle_)
        this->populate_capture_base_(true, packet.freq_hz, -55, packet.data, packet.len, packet.data, packet.len);
      this->advance_manual_ms_(rx_latency_ms_);
      return true;
    }
    this->advance_manual_ms_(std::max(timeout_ms, 1u));
    return false;
  }
  bool check_for_packet(esphome::home_io_control::RadioRxPacket &packet) override {
    (void) packet;
    return false;
  }
  void change_frequency(uint32_t freq_hz) override {
    freq_history_.push_back(freq_hz);
    call_log_.push_back(CallKind::kHop);
    current_freq_ = freq_hz;
  }
  std::optional<int16_t> read_rssi() override {
    rssi_read_freqs_.push_back(current_freq_);
    if (!rssi_available_ || rssi_read_freqs_.size() > rssi_available_reads_)
      return std::nullopt;
    if (rssi_queue_.empty()) {
      // A level scripted for this channel wins over the default: a busy channel next to free ones.
      const auto scripted = channel_rssi_.find(current_freq_);
      return scripted != channel_rssi_.end() ? scripted->second : rssi_default_;
    }
    std::optional<int16_t> val = rssi_queue_.front();
    rssi_queue_.pop_front();
    return val;
  }
  /// A mock needs no settle time: a retune is instant.
  uint32_t cca_settle_us() const override { return 0; }
  bool is_sync_detected() override { return false; }
  bool is_preamble_detected() override { return false; }
  /// Arm the hop holdoff the way a real driver's check_for_packet() would — exposed here since
  /// note_reception_in_progress_() is protected on RadioDriver.
  void note_reception_from_test() { this->note_reception_in_progress_(); }
  /// Drop the hop holdoff the way a real driver's reset_rx_state_() would, without waiting out
  /// RX_HOP_HOLDOFF_US's own (much longer) expiry — lets a test isolate "was the reception still
  /// arriving" from "did the holdoff merely time out" when both would otherwise return the same
  /// answer.
  void clear_reception_from_test() { this->clear_reception_in_progress_(); }
  // hop_dwell_ms and has_fast_tx_rx_turnaround are pure virtual in RadioDriver; the
  // generic mock behaves like the fast-hopping, fast-turnaround reference platform so existing
  // discovery-timing and key-exchange flow tests keep exercising the standard paths.
  uint16_t hop_dwell_ms(const esphome::home_io_control::TuningConfig &tuning) const override {
    return tuning.sx1276_discovery_hop_slice_ms;
  }
  bool has_fast_tx_rx_turnaround() const override { return true; }
  /// A raw byte stream, like the software-PHY chips; a double of another coder overrides it.
  uint8_t preamble_bits_per_byte() const override { return esphome::home_io_control::SOFT_PHY_PREAMBLE_BITS_PER_BYTE; }
  /// The 868 MHz production estimate, which set_model_tx_airtime() advances the clock by. A test
  /// double for a radio with a different wake-up overrides it.
  uint32_t tx_air_time_us(uint8_t len, const esphome::home_io_control::RadioTxConfig &cfg) const override {
    return esphome::home_io_control::io868_tx_air_time_us(cfg.preamble_len, len,
                                                          esphome::home_io_control::SOFT_PHY_PREAMBLE_BITS_PER_BYTE);
  }
  /// The SX1276 driver's bounds, like the rest of this reference double; set_attempt_cost_for_test() changes them.
  uint32_t channel_check_ms() const override { return this->channel_check_ms_; }
  /// @copydoc channel_check_ms
  uint32_t tx_setup_ms() const override { return this->tx_setup_ms_; }
  /// Make the radio state another cost around a transmit, as a slower radio or link would.
  void set_attempt_cost_for_test(const esphome::home_io_control::AttemptCost &cost) {
    this->channel_check_ms_ = cost.channel_check_ms;
    this->tx_setup_ms_ = cost.setup_ms;
  }
  void set_mode_rx() override {}
  void set_mode_standby() override {}
  const char *chip_name() const override { return "MockRadio"; }
  // The driver's own failure latch and state notification, driven by the test.
  /// Latch a failure the way a driver latches a runtime BUSY timeout after setup: is_failed() and failure_reason()
  /// then report it through RadioDriver's own bookkeeping, and the listener is told.
  void latch(const char *reason) { this->fail_(reason); }
  /// The driver takes its failure back, as one whose firmware update made it usable again does.
  void unlatch() { this->clear_failed_(); }
  /// Change what firmware_info() reports and tell the listener, as a driver does when the radio reports other firmware.
  void set_firmware_info(const esphome::home_io_control::RadioFirmwareInfo &info) {
    this->firmware_info_ = info;
    this->notify_state_changed_();
  }
  [[nodiscard]] esphome::home_io_control::RadioFirmwareInfo firmware_info() const override {
    return this->firmware_info_;
  }
  void dump_debug() override {}

  // Test helpers
  /// Run `callback` at the moment send_packet() accepts a frame for transmission (after a clear-channel
  /// check that passed), and at the moment wait_for_packet() hands a scripted packet over. A test that
  /// samples a log recorder in both can tell what the code under test logged while the hub waited for a
  /// reply it had just provoked.
  void set_on_send(std::function<void()> callback) { on_send_ = std::move(callback); }
  /// @copydoc set_on_send()
  void set_on_deliver(std::function<void()> callback) { on_deliver_ = std::move(callback); }
  void queue_rx(const esphome::home_io_control::RadioRxPacket &pkt) {
    rx_queue_.push_back({pkt, std::nullopt, std::nullopt, std::nullopt});
  }
  /// Queue `n` empty slices: wait_for_packet() returns false for each, exactly as if nothing had
  /// arrived, without needing to leave the whole queue empty (which a test can't do selectively
  /// mid-sequence). Lets a test express "several genuinely silent waits, then a reply" — distinct
  /// from queuing a frame that gets rejected for an unrelated reason (endpoint mismatch, wrong
  /// command), which consumes a wait_for_packet() call immediately instead of leaving it empty and
  /// so has a different timing profile.
  void queue_rx_silence(uint8_t n = 1) {
    for (uint8_t i = 0; i < n; i++)
      rx_queue_.push_back({std::nullopt, std::nullopt, std::nullopt, std::nullopt});
  }
  /// Queue genuine silence for as long as it takes: wait_for_packet() returns false, without
  /// consuming this entry, until `get_send_count() >= send_count`; the call that finally meets the
  /// threshold consumes it and falls through to whatever is queued next.
  ///
  /// A HOLD_REQUEST_CHANNEL listen spins on wait_for_packet() for its whole window, and the host
  /// `millis()` stub advances by one per call rather than by real elapsed time, so a fixed count
  /// of queue_rx_silence() entries can't stand in for "however many silent polls a 1500 ms window
  /// takes" — and a HOLD listen that outlives its silence entries would otherwise swallow the next
  /// queued frame (the real reply a later phase needs) as an ignored, unrelated packet. Keying the
  /// hold on `send_count` instead of a call count lets a test express "silent through every
  /// discover-confirm try, then answer once 0x31 goes out" without knowing how many
  /// wait_for_packet() calls that silence will actually take.
  /// @param send_count Number of transmitted frames (get_send_count()) to hold silent through.
  void queue_rx_hold_until_sent(int send_count) {
    rx_queue_.push_back({std::nullopt, send_count, std::nullopt, std::nullopt});
  }
  /// Queue one failed reception: wait_for_packet() returns false after 1 ms (not after its
  /// timeout) with a valid capture carrying @p irq and the CRC-error flag. Only meaningful under a
  /// ManualClock, where a genuinely silent wait instead advances time by its whole timeout.
  void queue_rx_failed_reception(uint16_t irq) { rx_queue_.push_back({std::nullopt, std::nullopt, irq, std::nullopt}); }
  /// Queue a packet that arrives @p offset_us after the start of the @p send_index-th send
  /// (0-based), for replaying a captured timeline. Requires a ManualClock. Until that send has
  /// happened, or while the arrival lies beyond a listen's timeout, wait_for_packet() is silent for
  /// the whole timeout and keeps the entry; once a listen's window covers the arrival, time moves
  /// to it and the packet is delivered. Entries are consumed in queue order, so a timed entry at
  /// the front holds back everything queued behind it — correct for a chronological capture.
  void queue_rx_timed_after_send(const esphome::home_io_control::RadioRxPacket &pkt, int send_index,
                                 uint64_t offset_us) {
    rx_queue_.push_back({pkt, std::nullopt, std::nullopt, TimedRelease{send_index, {}, offset_us}});
  }
  /// Same, anchored to the first send whose bytes equal @p anchor_bytes: for a replay whose
  /// engine may send a different number of retries than the capture shows, so send indices don't
  /// line up but frame contents do.
  void queue_rx_timed_after_bytes(const esphome::home_io_control::RadioRxPacket &pkt, std::vector<uint8_t> anchor_bytes,
                                  uint64_t offset_us) {
    rx_queue_.push_back(
        {pkt, std::nullopt, std::nullopt, TimedRelease{std::nullopt, std::move(anchor_bytes), offset_us}});
  }
  /// Under a ManualClock, make send_packet() take the frame's time on air (tx_air_time_us()), so a
  /// listen started after it begins where a real one would. Off by default: existing tests count on
  /// a send taking no time.
  void set_model_tx_airtime(bool on) { model_tx_airtime_ = on; }
  /// Queue the outcome of the next send that passes its clear-channel check: true = SENT,
  /// false = FAILED. A busy channel is scripted through queue_rssi() / set_rssi_default() instead.
  void queue_tx_result(bool success) { tx_results_.push_back(success); }
  /// Queue the next RSSI reading: a send's clear-channel check or a direct read_rssi() pops it.
  void queue_rssi(int16_t rssi) { rssi_queue_.push_back(rssi); }
  /// Queue the next reading as one the radio could not give (a co-processor that answers busy or not at all).
  void queue_no_reading() { rssi_queue_.push_back(std::nullopt); }
  /// Whether the radio gives readings at all: false makes every read_rssi() and clear-channel check come
  /// back without one, whatever is queued or set.
  void set_rssi_available(bool available) { rssi_available_ = available; }
  /// The radio gives its first @p reads readings and none after: a co-processor that stops answering in the
  /// middle of an exchange.
  void set_rssi_available_reads(size_t reads) { rssi_available_reads_ = reads; }
  /// RSSI reading once the queue is empty (default -120 dBm: clear).
  void set_rssi_default(int16_t rssi) { rssi_default_ = rssi; }
  /// RSSI reading on one channel once the queue is empty, taking precedence over the default for
  /// that channel: a busy channel next to free ones. A reading follows the channel the radio is on
  /// when it is taken (a clear-channel check retunes there first).
  void set_channel_rssi(uint32_t freq_hz, int16_t rssi) { channel_rssi_[freq_hz] = rssi; }
  /// Under a ManualClock, how far a delivered packet advances time past when it was requested —
  /// modelling the air time / turnaround between a device starting its reply and this driver
  /// handing it back. 0 (the default) delivers instantly, same as legacy mode always has.
  void set_rx_latency_ms(uint32_t ms) { rx_latency_ms_ = ms; }
  /// peek_ms() at each send_packet() call, in order — recorded in both clock modes (legacy values
  /// are meaningless on their own, same as every other legacy timing field here, but harmless).
  /// Lets a test assert retry cadence in real milliseconds instead of counting wait_timeouts().
  /// Unless set_model_tx_airtime() is on, a send takes no time, so two consecutive sends with
  /// nothing queued in between record the same instant.
  const std::vector<uint32_t> &send_times_ms() const { return send_times_ms_; }
  // Stage a valid get_last_capture() for tests exercising the link-health RSSI path. Real drivers
  // populate this via populate_capture_base_() inside wait_for_packet()/check_for_packet(); this
  // generic mock overrides both fully with queue-based logic and never calls it, so tests that
  // need a capture (rather than just an RX frame) set it directly instead.
  void set_last_capture_rssi(int16_t rssi_dbm) {
    this->populate_capture_base_(false, 0, rssi_dbm, nullptr, 0, nullptr, 0);
  }
  /// Stage a valid capture whose RSSI is unknown (the driver could not take the frame's own level).
  void set_last_capture_rssi_unknown() {
    this->populate_capture_base_(false, 0, 0, nullptr, 0, nullptr, 0, /*rssi_known=*/false);
  }
  /// Emulate the real drivers' capture lifecycle: every wait_for_packet() clears the capture
  /// before listening, and a delivered frame populates it. Off by default because most tests stage
  /// a capture directly via set_last_capture_rssi() and would simply have it wiped; on for tests
  /// that care a later empty wait must not erase an earlier informative one.
  void set_emulate_capture_lifecycle(bool on) { emulate_capture_lifecycle_ = on; }
  int get_send_count() const { return send_count_; }
  /// Every timeout the engine handed to wait_for_packet(), in order. Lets tests observe the
  /// response window an exchange budgeted without depending on the host clock stubs.
  const std::vector<uint32_t> &wait_timeouts() const { return wait_timeouts_; }
  /// Every channel the engine retuned to, in order. Channel policy — which loops hop, which stay
  /// put, and which channels a hopping loop visits — is otherwise invisible to tests: only the
  /// final frequency survives, and every wait loop ends on some frequency. An empty history means
  /// the engine never called change_frequency(), not that it is on no channel: RadioDriver's
  /// current_freq_ starts at FREQ_CH2 without one.
  const std::vector<uint32_t> &freq_history() const { return freq_history_; }
  /// See the `CallKind` doc comment above: interleaved wait/hop call order, for loops where
  /// presence-in-freq_history() alone can't distinguish "hopped before the first listen" from
  /// "hopped after a later one".
  const std::vector<CallKind> &call_log() const { return call_log_; }
  /// The channel the radio was on at each RSSI reading, in order.
  const std::vector<uint32_t> &rssi_read_freqs() const { return rssi_read_freqs_; }
  const std::vector<esphome::home_io_control::RadioTxConfig> &get_tx_configs() const { return tx_configs_; }
  const std::vector<std::vector<uint8_t>> &get_sent_data() const { return timeline_.sent_data(); }
  void clear() {
    rx_queue_.clear();
    tx_results_.clear();
    tx_configs_.clear();
    rssi_queue_.clear();
    timeline_.clear();
    send_count_ = 0;
    freq_history_.clear();
    wait_timeouts_.clear();
    call_log_.clear();
    send_times_ms_.clear();
  }

 private:
  /// A ManualClock does nothing on its own between calls, so wait_for_packet() must move time
  /// forward itself for every outcome or a bounded retry loop driven by this mock would spin
  /// forever: `std::max(timeout_ms, 1u)` on an empty slice (real air time is at least the slice
  /// waited out, and this guarantees progress even for a zero-length one), or set_rx_latency_ms()'s
  /// configured turnaround on a delivered packet. A no-op under the default legacy clock. Mutates
  /// global clock state, so deliberately not const despite every caller being in a const-looking
  /// position.
  void advance_manual_ms_(uint32_t ms) {
    if (esphome::test_clock::is_manual())
      esphome::test_clock::advance_ms(ms);
  }

  std::deque<bool> tx_results_;
  std::deque<RxQueueEntry> rx_queue_;
  std::function<void()> on_send_;     ///< See set_on_send().
  std::function<void()> on_deliver_;  ///< See set_on_deliver().
  std::deque<std::optional<int16_t>> rssi_queue_;
  bool rssi_available_{true};
  size_t rssi_available_reads_{SIZE_MAX};
  std::map<uint32_t, int16_t> channel_rssi_;
  std::vector<esphome::home_io_control::RadioTxConfig> tx_configs_;
  SendTimeline timeline_;  ///< Every send's bytes and start time; owns the timed-release rule.
  std::vector<CallKind> call_log_;
  int16_t rssi_default_{-120};
  int send_count_;
  esphome::home_io_control::IoBand band_;
  bool refuses_tuning_{false};
  bool rx_bit_correction_armed_{false};
  std::vector<bool> rx_bit_correction_calls_;
  esphome::home_io_control::RadioFirmwareInfo firmware_info_{};             ///< What firmware_info() reports.
  mutable float checked_wake_ms_{std::numeric_limits<float>::quiet_NaN()};  // set by the const accepts_tuning()
  std::vector<uint32_t> wait_timeouts_;
  std::vector<uint32_t> freq_history_;
  std::vector<uint32_t> rssi_read_freqs_;
  std::vector<uint32_t> send_times_ms_;
  bool model_tx_airtime_{false};
  uint32_t rx_latency_ms_{0};
  bool emulate_capture_lifecycle_{false};
  uint32_t channel_check_ms_{esphome::home_io_control::SX1276_CHANNEL_CHECK_MS};
  uint32_t tx_setup_ms_{esphome::home_io_control::SX1276_TX_SETUP_MS};
};

/// A MockRadio with the SX1276's coder: 10 bit periods per preamble byte instead of a raw stream's 8,
/// so one duration is fewer programmed bytes than on the software-PHY radios.
class TenBitPreambleRadio : public MockRadio {
 public:
  [[nodiscard]] uint8_t preamble_bits_per_byte() const override { return 10; }
  [[nodiscard]] uint16_t response_preamble() const override {
    return this->preamble_bytes_for_ms(esphome::home_io_control::RESPONSE_PREAMBLE_MS);
  }
  [[nodiscard]] uint32_t tx_air_time_us(uint8_t len,
                                        const esphome::home_io_control::RadioTxConfig &cfg) const override {
    return esphome::home_io_control::io868_tx_air_time_us(cfg.preamble_len, len, 10);
  }
};

/// A MockRadio whose failure the test latches (MockRadio::latch()).
using LatchingRadio = MockRadio;

// --- SX1262 mock — inherits MockRadio but overrides chip-specific behavior ----
/// Simulates SX1262 response_preamble() returning the longer preamble.
class MockRadioSX1262 : public MockRadio {
 public:
  const char *chip_name() const override { return "sx1262"; }
  uint16_t response_preamble() const override {
    return this->preamble_bytes_for_ms(esphome::home_io_control::RESPONSE_PREAMBLE_MS);
  }
  uint16_t hop_dwell_ms(const esphome::home_io_control::TuningConfig &tuning) const override {
    return tuning.sx1262_discovery_hop_slice_ms;
  }
  bool has_fast_tx_rx_turnaround() const override { return false; }
};
