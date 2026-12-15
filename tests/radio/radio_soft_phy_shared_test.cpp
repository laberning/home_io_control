#include "radio_lr1121.h"
#include "radio_sx1262.h"
#include "radio_interface.h"

#include "esphome/core/application.h"

#include "test_helpers.h"
#include "stubs/radio_test_common.h"
#include "stubs/scripted_spi.h"
#include "stubs/soft_phy_test_driver.h"
#include "support/log_capture.h"
#include "support/uart_idle_bits.h"

#include <cstdint>
#include <gtest/gtest.h>
#include <cstring>
#include <string>
#include <vector>

using namespace esphome::home_io_control;

// ============================================================================
// Shared SoftPhyDriverBase behavior — one typed suite, run for every software-PHY chip.
//
// SoftPhyDriverBase has one implementation, so it gets one test suite. Before this file, the
// base class's RX race resolution, sync/preamble predicates, wait-busy short-circuit, hop-holdoff
// lifecycle and length-driven ("early completion") receive were each tested twice — once in
// radio_sx1262_rx_test.cpp and once, copy-pasted with the IRQ constants swapped, in
// radio_lr1121_test.cpp — and the two copies had already drifted apart (#81's fix pair added
// 122 lines of SX1262 test in one commit, then 248 largely-parallel LR1121 lines in the next).
// Each TYPED_TEST below runs against both chips through the traits struct, so no shared body ever
// names a chip constant and a base-class behavior can no longer be verified for one chip only.
//
// Genuinely chip-specific tests (LR1121's GetVersion/PA-config/init-order, SX1262's
// sync-word-register/TX-modulation-workaround, the UART codec tests) stay in the per-chip files.
// ============================================================================

namespace {

// TCXO_VOLTAGE_OPTIONS code for "3_3V" (components/home_io_control/hub_validators.py). The enum is
// 0-based and identical to the chip's own SetTcxoMode / SetDIO3AsTCXOCtrl voltage code; both
// driver constructors take it directly. SX1262 ignores this argument's exact value here.
constexpr uint8_t kTcxoYamlCode3_3V = 0x07;

struct Sx1262Traits {
  using Driver = RadioSX1262;
  static constexpr uint8_t kTxPower = 0;
  static constexpr uint8_t kTcxo = 0;

  static uint32_t tx_done() { return SX1262_IRQ_TX_DONE; }
  static uint32_t rx_done() { return SX1262_IRQ_RX_DONE; }
  static uint32_t sync_valid() { return SX1262_IRQ_SYNC_WORD_VALID; }
  static uint32_t preamble() { return SX1262_IRQ_PREAMBLE_DETECTED; }
  static uint32_t crc_err() { return SX1262_IRQ_CRC_ERR; }
  static uint8_t rx_buffer_base() { return SX1262_RX_BUFFER_BASE; }

  // The host millis() stub is a +1-per-call counter, so a full BUSY timeout costs
  // ~SX1262_BUSY_TIMEOUT_MS+1 counts (26) to reach and a short-circuited call costs 0. This slack
  // is safely below "ran the loop" and above "returned immediately"; LR1121's own timeout is longer.
  static uint32_t busy_short_circuit_slack() { return 5; }

  static bool saw_standby(const ScriptedSpi &spi) {
    for (const auto &tx : spi.transactions())
      if (!tx.empty() && tx[0] == SX1262_SET_STANDBY)
        return true;
    return false;
  }
  static bool saw_cleared_irq(const ScriptedSpi &spi) {
    for (const auto &tx : spi.transactions())
      if (!tx.empty() && tx[0] == SX1262_CLEAR_IRQ_STATUS)
        return true;
    return false;
  }

  // GetRssiInst on SX1262 clocks out opcode + NOP status byte before the raw RSSI byte
  // (read_opcode_); LR1121 clocks out Stat1 first (read_command_). The base-class formula under
  // test is the same either way — this trait only frames the chip's own wire read.
  static void queue_rssi_raw(ScriptedSpi &spi, uint8_t raw) { spi.queue_responses({0x00, 0x00, raw}); }
  // GetPacketStatus response after opcode + NOP: [status, rssi_sync, rssi_avg].
  static void queue_packet_rssi_sync(ScriptedSpi &spi, uint8_t raw) {
    spi.queue_responses({0x00, 0x00, 0x00, raw, 0x00});
  }
};

struct Lr1121Traits {
  using Driver = RadioLR1121;
  static constexpr uint8_t kTxPower = 0;
  static constexpr uint8_t kTcxo = kTcxoYamlCode3_3V;

  static uint32_t tx_done() { return LR1121_IRQ_TX_DONE; }
  static uint32_t rx_done() { return LR1121_IRQ_RX_DONE; }
  static uint32_t sync_valid() { return LR1121_IRQ_SYNC_WORD_VALID; }
  static uint32_t preamble() { return LR1121_IRQ_PREAMBLE_DETECTED; }
  static uint32_t crc_err() { return LR1121_IRQ_CRC_ERR; }
  static uint8_t rx_buffer_base() { return LR1121_RX_BUFFER_BASE; }

  static uint32_t busy_short_circuit_slack() { return 100; }

  static bool saw_standby(const ScriptedSpi &spi) { return spi.find_opcode(LR1121_CMD_SET_STANDBY) >= 0; }
  static bool saw_cleared_irq(const ScriptedSpi &spi) { return spi.find_opcode(LR1121_CMD_CLEAR_IRQ) >= 0; }

  static void queue_rssi_raw(ScriptedSpi &spi, uint8_t raw) { spi.queue_responses({0x00, raw}); }
  // GetPktStatus response after Stat1: [rssi_sync, rssi_avg, rx_len, status].
  static void queue_packet_rssi_sync(ScriptedSpi &spi, uint8_t raw) {
    spi.queue_responses({0x00, raw, 0x00, 0x00, 0x00});
  }
};

using ChipTypes = ::testing::Types<Sx1262Traits, Lr1121Traits>;

}  // namespace

template<class Traits> class SoftPhyDriver : public ::testing::Test {
 protected:
  using Traits_ = Traits;
  using Driver = typename Traits::Driver;
  using Testable = test::TestableSoftPhy<Driver>;
  using EarlyRx = test::EarlyRxSoftPhy<Driver>;
};

TYPED_TEST_SUITE(SoftPhyDriver, ChipTypes);

// ---------------------------------------------------------------------------
// wait_for_packet(): DIO / IRQ / timeout / race resolution
// ---------------------------------------------------------------------------

TYPED_TEST(SoftPhyDriver, WaitForPacketSuccess_DioFired) {
  MockSpi spi;
  MockPin rst, dio1, busy(false);
  typename TestFixture::Testable radio(&spi, &rst, &dio1, &busy, TypeParam::kTxPower, TypeParam::kTcxo);
  radio.mark_dio_fired_from_isr();

  RadioRxPacket pkt{};
  pkt.len = 4;
  pkt.data[0] = 0xAA;
  pkt.data[1] = 0xBB;
  pkt.data[2] = 0xCC;
  pkt.data[3] = 0xDD;
  radio.set_expected_packet(pkt);
  radio.set_irq_sequence({TypeParam::rx_done()});

  RadioRxPacket result{};
  EXPECT_TRUE(radio.wait_for_packet(result, 100)) << "a DIO edge with RX_DONE must yield the packet";
  ASSERT_EQ(result.len, 4u);
  EXPECT_EQ(result.data[0], 0xAA);
  EXPECT_EQ(result.data[1], 0xBB);
  EXPECT_EQ(result.data[2], 0xCC);
  EXPECT_EQ(result.data[3], 0xDD);
}

TYPED_TEST(SoftPhyDriver, WaitForPacketSuccess_IrqOnly) {
  MockSpi spi;
  MockPin rst, dio1, busy(false);
  typename TestFixture::Testable radio(&spi, &rst, &dio1, &busy, TypeParam::kTxPower, TypeParam::kTcxo);

  RadioRxPacket pkt{};
  pkt.len = 2;
  pkt.data[0] = 0x11;
  pkt.data[1] = 0x22;
  radio.set_expected_packet(pkt);
  radio.set_irq_sequence({TypeParam::rx_done()});

  RadioRxPacket result{};
  EXPECT_TRUE(radio.wait_for_packet(result, 100)) << "IRQ RX_DONE without a pin edge must still succeed";
  ASSERT_EQ(result.len, 2u);
  EXPECT_EQ(result.data[0], 0x11);
  EXPECT_EQ(result.data[1], 0x22);
}

TYPED_TEST(SoftPhyDriver, WaitForPacketTimeout_NoActivity) {
  MockSpi spi;
  MockPin rst, dio1, busy(false);
  typename TestFixture::Testable radio(&spi, &rst, &dio1, &busy, TypeParam::kTxPower, TypeParam::kTcxo);

  RadioRxPacket result{};
  const uint32_t feeds_before = esphome::App.feed_wdt_calls;
  EXPECT_FALSE(radio.wait_for_packet(result, 5)) << "no radio activity must time out and return false";
  EXPECT_EQ(result.len, 0u);
  EXPECT_GT(esphome::App.feed_wdt_calls, feeds_before) << "a multi-millisecond blocking wait must feed the watchdog";
}

TYPED_TEST(SoftPhyDriver, WaitForPacketIgnoresPreambleOnlyActivity) {
  // poll_until_activity_() must not treat a preamble-only IRQ status as terminal — doing so would
  // make finalize_receive_() see no RX_DONE and call reset_rx_state_(), tearing down RX and losing
  // the frame still arriving. The driver must wait through repeated preamble-only readings and
  // still catch the later RX_DONE.
  MockSpi spi;
  MockPin rst, dio1, busy(false);
  typename TestFixture::Testable radio(&spi, &rst, &dio1, &busy, TypeParam::kTxPower, TypeParam::kTcxo);

  RadioRxPacket pkt{};
  pkt.len = 2;
  pkt.data[0] = 0x11;
  pkt.data[1] = 0x22;
  radio.set_expected_packet(pkt);
  radio.set_irq_sequence({TypeParam::preamble(), TypeParam::preamble(), TypeParam::rx_done()});

  RadioRxPacket result{};
  EXPECT_TRUE(radio.wait_for_packet(result, 100)) << "preamble-only readings must not be treated as terminal";
  EXPECT_EQ(result.len, 2u);
}

TYPED_TEST(SoftPhyDriver, WaitForPacketRaceCondition_Resolved) {
  MockSpi spi;
  MockPin rst, dio1, busy(false);
  typename TestFixture::Testable radio(&spi, &rst, &dio1, &busy, TypeParam::kTxPower, TypeParam::kTcxo);

  RadioRxPacket pkt{};
  pkt.len = 3;
  pkt.data[0] = 0xDE;
  pkt.data[1] = 0xAD;
  pkt.data[2] = 0xBE;
  radio.set_expected_packet(pkt);
  radio.set_irq_sequence({TypeParam::sync_valid(), TypeParam::sync_valid() | TypeParam::rx_done()});

  RadioRxPacket result{};
  // The length-driven receive runs ahead of the race handler and declines on this all-zero mock
  // buffer, but spends real air time getting there. The host hal.h stubs advance millis()/micros()
  // one unit per call, so ~1 ms of air time costs ~1000 fake ms of budget; the window is sized for
  // the stub, not for the protocol.
  EXPECT_TRUE(radio.wait_for_packet(result, 20000))
      << "SYNC_WORD_VALID followed by RX_DONE must be resolved and yield the packet";
  ASSERT_EQ(result.len, 3u);
  EXPECT_EQ(result.data[0], 0xDE);
  EXPECT_EQ(result.data[1], 0xAD);
  EXPECT_EQ(result.data[2], 0xBE);
}

TYPED_TEST(SoftPhyDriver, WaitForPacketRaceCondition_Timeout) {
  MockSpi spi;
  MockPin rst, dio1, busy(false);
  typename TestFixture::Testable radio(&spi, &rst, &dio1, &busy, TypeParam::kTxPower, TypeParam::kTcxo);
  radio.set_irq_sequence({TypeParam::sync_valid(), TypeParam::sync_valid()});

  RadioRxPacket result{};
  const uint32_t feeds_before = esphome::App.feed_wdt_calls;
  EXPECT_FALSE(radio.wait_for_packet(result, 5)) << "SYNC without a following RX_DONE must fail";
  EXPECT_EQ(result.len, 0u);
  EXPECT_GT(esphome::App.feed_wdt_calls, feeds_before)
      << "the sync-race wait loop is a separate blocking path and must feed the watchdog too";
}

TYPED_TEST(SoftPhyDriver, WaitForPacketReadFailure) {
  // RX_DONE arrives but the packet read itself fails (CRC error): wait_for_packet() must return
  // false. The capture path is still exercised on the way through.
  MockSpi spi;
  MockPin rst, dio1, busy(false);
  typename TestFixture::Testable radio(&spi, &rst, &dio1, &busy, TypeParam::kTxPower, TypeParam::kTcxo);
  radio.set_irq_sequence({TypeParam::rx_done()});
  radio.set_read_success(false);

  RadioRxPacket result{};
  EXPECT_FALSE(radio.wait_for_packet(result, 100)) << "a failed packet read (CRC error) must return false";
}

// ---------------------------------------------------------------------------
// is_sync_detected() / is_preamble_detected()
// ---------------------------------------------------------------------------

TYPED_TEST(SoftPhyDriver, IsSyncDetected_True) {
  MockSpi spi;
  MockPin rst, dio1, busy(false);
  typename TestFixture::Testable radio(&spi, &rst, &dio1, &busy, TypeParam::kTxPower, TypeParam::kTcxo);
  radio.set_irq_sequence({TypeParam::sync_valid()});
  EXPECT_TRUE(radio.is_sync_detected());
}

TYPED_TEST(SoftPhyDriver, IsSyncDetected_False) {
  MockSpi spi;
  MockPin rst, dio1, busy(false);
  typename TestFixture::Testable radio(&spi, &rst, &dio1, &busy, TypeParam::kTxPower, TypeParam::kTcxo);
  radio.set_irq_sequence({0x00000000});
  EXPECT_FALSE(radio.is_sync_detected()) << "no IRQ bits set → no sync";
}

TYPED_TEST(SoftPhyDriver, IsSyncDetected_WithOtherBits) {
  MockSpi spi;
  MockPin rst, dio1, busy(false);
  typename TestFixture::Testable radio(&spi, &rst, &dio1, &busy, TypeParam::kTxPower, TypeParam::kTcxo);
  radio.set_irq_sequence({TypeParam::sync_valid() | TypeParam::preamble() | TypeParam::rx_done()});
  EXPECT_TRUE(radio.is_sync_detected()) << "sync must be detected even with other bits also set";
}

TYPED_TEST(SoftPhyDriver, IsPreambleDetected_True) {
  MockSpi spi;
  MockPin rst, dio1, busy(false);
  typename TestFixture::Testable radio(&spi, &rst, &dio1, &busy, TypeParam::kTxPower, TypeParam::kTcxo);
  radio.set_irq_sequence({TypeParam::preamble()});
  EXPECT_TRUE(radio.is_preamble_detected());
}

TYPED_TEST(SoftPhyDriver, IsPreambleDetected_False) {
  MockSpi spi;
  MockPin rst, dio1, busy(false);
  typename TestFixture::Testable radio(&spi, &rst, &dio1, &busy, TypeParam::kTxPower, TypeParam::kTcxo);
  radio.set_irq_sequence({TypeParam::rx_done()});
  EXPECT_FALSE(radio.is_preamble_detected()) << "only other IRQ bits set → no preamble";
}

// ---------------------------------------------------------------------------
// wait_busy_() / failed_ short-circuit — SoftPhyDriverBase hoisted this so both chips share the
// "already failed, don't re-run the full BUSY timeout on every later command" guard that only one
// chip had before the hoist (see radio_soft_phy_driver_base.h's own doc comment).
// ---------------------------------------------------------------------------

// ---------------------------------------------------------------------------
// format_device_error_bits() — the decoder both chips' error words go through
// ---------------------------------------------------------------------------

TEST(DeviceErrorDecoder, TruncatesToTheBufferAndStaysNulTerminated) {
  using namespace esphome::home_io_control;
  const DeviceErrorBit bits[] = {{0x0001, "FIRST_ERR"}, {0x0002, "SECOND_ERR"}};
  char buf[16];  // "FIRST_ERR|SECOND_ERR" needs 21 bytes
  std::memset(buf, 'x', sizeof(buf));
  format_device_error_bits(0x0003 | 0x8000, bits, 2, buf, sizeof(buf));
  EXPECT_EQ(std::strlen(buf), sizeof(buf) - 1) << "the buffer is filled, never overrun";
  EXPECT_EQ(std::string(buf).rfind("FIRST_ERR|SECON", 0), 0u) << buf;
  EXPECT_EQ(std::string(buf).find("UNKNOWN"), std::string::npos) << "nothing is appended once the buffer is full";
}

TEST(DeviceErrorDecoder, IgnoresAnEmptyOrMissingBuffer) {
  using namespace esphome::home_io_control;
  const DeviceErrorBit bits[] = {{0x0001, "ONLY_ERR"}};
  char untouched[4] = {'x', 'y', 'z', '\0'};
  format_device_error_bits(0x0001, bits, 1, untouched, 0);
  EXPECT_STREQ(untouched, "xyz") << "a zero-size buffer must not be written";
  format_device_error_bits(0x0001, bits, 1, nullptr, 8);  // must not crash
}

TEST(DeviceErrorDecoder, TableOrderNotBitOrderDecidesOutput) {
  using namespace esphome::home_io_control;
  const DeviceErrorBit bits[] = {{0x0002, "HIGH_FIRST"}, {0x0001, "LOW_SECOND"}};
  char buf[DEVICE_ERROR_STR_SIZE];
  format_device_error_bits(0x0003, bits, 2, buf, sizeof(buf));
  EXPECT_STREQ(buf, "HIGH_FIRST|LOW_SECOND");
}

TEST(DeviceErrorDecoder, EveryNamedBitOfBothChipsFitsTheSharedBuffer) {
  using namespace esphome::home_io_control;
  char buf[DEVICE_ERROR_STR_SIZE];
  // All eight named bits of each chip plus an unnamed one — the worst case the buffer must hold.
  sx1262_format_device_errors(0x01FF | 0x8000, buf, sizeof(buf));
  EXPECT_NE(std::string(buf).find("UNKNOWN_"), std::string::npos) << "the UNKNOWN tail was cut off: " << buf;
  lr1121_format_device_errors(0x00FF | 0x8000, buf, sizeof(buf));
  EXPECT_NE(std::string(buf).find("UNKNOWN_0x8000"), std::string::npos) << "the UNKNOWN tail was cut off: " << buf;
}

TYPED_TEST(SoftPhyDriver, WaitBusyShortCircuitsAfterFailure) {
  MockSpi spi;
  MockPin rst, dio1, busy(true);  // BUSY held permanently high → a genuinely dead chip
  typename TestFixture::Testable radio(&spi, &rst, &dio1, &busy, TypeParam::kTxPower, TypeParam::kTcxo);

  const uint32_t feeds_before = esphome::App.feed_wdt_calls;
  radio.set_mode_standby();  // First BUSY wait times out and sets failed_.
  ASSERT_TRUE(radio.is_failed());
  ASSERT_NE(radio.failure_reason(), nullptr);
  const char *const first_reason = radio.failure_reason();
  EXPECT_GT(esphome::App.feed_wdt_calls, feeds_before)
      << "the BUSY-pin wait is a distinct blocking path (SPI turnaround, not RX) and must feed too";

  const uint32_t t_before = esphome::millis();
  radio.set_mode_standby();  // Must short-circuit instead of re-running the full timeout.
  const uint32_t t_after = esphome::millis();
  EXPECT_LT(t_after - t_before, TypeParam::busy_short_circuit_slack())
      << "a failed driver must not re-run the BUSY timeout on every subsequent command";
  EXPECT_EQ(radio.failure_reason(), first_reason);
}

namespace {

/// BUSY pin that models a task preempted between the pin sample and the clock sample: the first
/// read reports "still busy" and then the whole system stalls for `stall_ms` (Wi-Fi scan, flash
/// write) before the chip, which went ready during the stall, is sampled again.
class PreemptingBusyPin : public MockPin {
 public:
  explicit PreemptingBusyPin(uint32_t stall_ms) : MockPin(true), stall_ms_(stall_ms) {}
  void set_stall_ms(uint32_t stall_ms) { this->stall_ms_ = stall_ms; }
  bool digital_read() override {
    if (this->reads_++ > 0)
      return false;
    esphome::test_clock::advance_ms(this->stall_ms_);
    return true;
  }

 private:
  uint32_t stall_ms_;
  uint32_t reads_{0};
};

}  // namespace

TYPED_TEST(SoftPhyDriver, PreemptedBusyWaitDoesNotFailAReadyChip) {
  // ManualClock is safe although hal.h advises against it for driver loops: the pin itself moves
  // the clock, and every later read reports ready, so no loop can spin without time advancing.
  esphome::test_clock::ManualClock clock;
  MockSpi spi;
  MockPin rst, dio1;
  // The stall is set after construction because the timeout is per chip (LR1121's is far longer).
  PreemptingBusyPin busy(0);
  typename TestFixture::Testable radio(&spi, &rst, &dio1, &busy, TypeParam::kTxPower, TypeParam::kTcxo);
  busy.set_stall_ms(radio.busy_timeout_ms_for_test() + 10);

  radio.set_mode_standby();

  EXPECT_FALSE(radio.is_failed()) << "a chip that went ready during a preemption longer than the BUSY timeout "
                                     "must not be declared dead on the stale sample";
  EXPECT_EQ(radio.busy_overruns_for_test(), 1u) << "the overrun must be counted for the diagnostic dump";
}

// ---------------------------------------------------------------------------
// Idle-path hop holdoff (issue #81): reset_rx_state_() — the single funnel every "RX torn down and
// re-armed" path goes through — must drop reception_in_progress() so the idle-path hop is not
// blocked by a stale deadline.
// ---------------------------------------------------------------------------

TYPED_TEST(SoftPhyDriver, ResetRxStateClearsHopHoldoff) {
  MockSpi spi;
  MockPin rst, dio1, busy(false);
  typename TestFixture::Testable radio(&spi, &rst, &dio1, &busy, TypeParam::kTxPower, TypeParam::kTcxo);
  radio.note_reception_from_test();
  ASSERT_TRUE(radio.reception_in_progress()) << "sanity: the holdoff must start armed";

  radio.mark_dio_fired_from_isr();
  // An IRQ reading that is activity (CRC_ERR) but neither SYNC_WORD_VALID nor RX_DONE reaches
  // check_for_packet()'s catch-all branch, which funnels through the real reset_rx_state_().
  radio.set_irq_sequence({TypeParam::crc_err()});

  RadioRxPacket result{};
  EXPECT_FALSE(radio.check_for_packet(result));
  EXPECT_FALSE(radio.reception_in_progress())
      << "reset_rx_state_() must drop the holdoff, not leave a stale deadline blocking the next "
         "~12 ms of hopping";
}

TYPED_TEST(SoftPhyDriver, CheckForPacketPreambleOnlyDoesNotResetRx) {
  // A preamble-only IRQ means a frame may still be arriving. check_for_packet() must clear just
  // that bit (so the next real completion can still raise the DIO edge) and must NOT call
  // reset_rx_state_(), which would issue SetStandby and tear down RX mid-reception.
  ScriptedSpi spi;
  MockPin rst, dio1, busy(false);
  typename TestFixture::Testable radio(&spi, &rst, &dio1, &busy, TypeParam::kTxPower, TypeParam::kTcxo);
  radio.mark_dio_fired_from_isr();
  radio.set_irq_sequence({TypeParam::preamble()});

  RadioRxPacket packet{};
  EXPECT_FALSE(radio.check_for_packet(packet)) << "preamble alone is not a complete packet yet";
  EXPECT_TRUE(TypeParam::saw_cleared_irq(spi)) << "the preamble bit must be cleared so it can re-fire";
  EXPECT_FALSE(TypeParam::saw_standby(spi)) << "must not tear down RX via reset_rx_state_()";
}

// ---------------------------------------------------------------------------
// Idle-path early completion (issue #81, Mechanism B): check_for_packet()'s sync-without-RX_DONE
// branch attempts try_early_completion_() itself instead of leaving every sync-only poll to the
// following loop() pass. A wrong guess must never cost the frame — only latency.
// ---------------------------------------------------------------------------

namespace {

// A genuine on-air encoding of `frame` with one byte flipped past the header, so
// soft_phy_peek_frame_length() (which only reads CTRL0's cell) still returns the real length and
// stage 1 proceeds — it is stage 3's CRC check that must reject it.
std::vector<uint8_t> crc_corrupted_on_air_bytes(const std::vector<uint8_t> &frame) {
  std::vector<uint8_t> corrupted = test::uart_packed_on_air_bytes(frame);
  EXPECT_GT(corrupted.size(), 5u);
  corrupted[5] ^= 0xFF;
  return corrupted;
}

// A real 15-byte RS100 challenge (0x3C) — the frame the hub must turn around fastest, from
// tests/corpus/captures/pairing/somfy_rs100_pairing_key_transfer_timeout.yaml.
const std::vector<uint8_t> kRs100Challenge = {0x0E, 0x00, 0xD1, 0xD4, 0xFF, 0x8C, 0x08, 0x3C,
                                              0x3C, 0x45, 0x51, 0x6F, 0xFE, 0x59, 0x80};

}  // namespace

TYPED_TEST(SoftPhyDriver, CheckForPacketSyncWithoutRxDoneCompletesEarlyOnValidCrc) {
  MockSpi spi;
  MockPin rst, dio1, busy(false);
  typename TestFixture::EarlyRx radio(&spi, &rst, &dio1, &busy, TypeParam::kTxPower, TypeParam::kTcxo);

  radio.mark_dio_fired_from_isr();
  radio.set_rx_buffer(test::uart_packed_on_air_bytes(kRs100Challenge));
  // RX_DONE deliberately absent — this is the branch that used to just return false and wait a
  // whole loop() pass (or lose the frame outright, pre-#81) for it.
  radio.set_irq_sequence({TypeParam::sync_valid()});

  RadioRxPacket pkt{};
  EXPECT_TRUE(radio.check_for_packet(pkt)) << "a complete, CRC-valid frame must not need to wait for RX_DONE";
  EXPECT_FALSE(radio.fallback_used()) << "the RX_DONE path must not have been reached";

  ASSERT_EQ(pkt.len, kRs100Challenge.size());
  EXPECT_EQ(std::vector<uint8_t>(pkt.data, pkt.data + pkt.len), kRs100Challenge);

  ASSERT_GE(radio.read_lengths().size(), 2u) << "expected a header read then a whole-frame read";
  for (uint8_t offset : radio.read_offsets())
    EXPECT_EQ(offset, TypeParam::rx_buffer_base());
  EXPECT_FALSE(radio.reception_in_progress())
      << "try_early_completion_()'s success clears the holdoff via reset_rx_state_(); a regression "
         "here would spuriously block hops for up to RX_HOP_HOLDOFF_US after every successful "
         "idle-path receive";
}

// A challenge from a transmitter that pauses between characters (UART_MAX_IDLE_BITS), here two bit
// times after the destination address as the Atlantic pilot-wire interface does. The frame ends later
// than its packed length says, and the early read must still hold all of it: the hub's reply to a
// challenge is the turnaround the early path exists for.
TYPED_TEST(SoftPhyDriver, CheckForPacketSyncWithoutRxDoneCompletesEarlyWithAPauseBetweenCells) {
  MockSpi spi;
  MockPin rst, dio1, busy(false);
  typename TestFixture::EarlyRx radio(&spi, &rst, &dio1, &busy, TypeParam::kTxPower, TypeParam::kTcxo);

  radio.mark_dio_fired_from_isr();
  radio.set_rx_buffer(test::with_idle_bits(test::uart_packed_on_air_bytes(kRs100Challenge), 5, 2));
  radio.set_irq_sequence({TypeParam::sync_valid()});

  RadioRxPacket pkt{};
  EXPECT_TRUE(radio.check_for_packet(pkt)) << "a pause between cells must not cost the frame";
  EXPECT_FALSE(radio.fallback_used()) << "a pause between cells must not push the frame onto the RX_DONE path";

  ASSERT_EQ(pkt.len, kRs100Challenge.size());
  EXPECT_EQ(std::vector<uint8_t>(pkt.data, pkt.data + pkt.len), kRs100Challenge);
}

TYPED_TEST(SoftPhyDriver, CheckForPacketSyncWithoutRxDoneFallsBackWhenCrcInvalid) {
  ScriptedSpi spi;  // the assertion below needs to see whether reset_rx_state_() issued SetStandby
  MockPin rst, dio1, busy(false);
  typename TestFixture::EarlyRx radio(&spi, &rst, &dio1, &busy, TypeParam::kTxPower, TypeParam::kTcxo);

  radio.mark_dio_fired_from_isr();
  radio.set_rx_buffer(crc_corrupted_on_air_bytes(kRs100Challenge));
  radio.set_irq_sequence({TypeParam::sync_valid()});

  RadioRxPacket pkt{};
  EXPECT_FALSE(radio.check_for_packet(pkt));
  EXPECT_FALSE(radio.fallback_used()) << "check_for_packet() must not have gone through read_rx_packet()";
  // A header read followed by a whole-frame read means stage 1 succeeded and stage 2 ran, so the
  // false above can only be stage 3's CRC check — not an earlier length-peek rejection.
  ASSERT_GE(radio.read_lengths().size(), 2u) << "expected a header read then a whole-frame read";
  // Load-bearing: the failure path must leave the chip alone rather than tearing RX down — the
  // basis of the whole "fall-through is benign, not lossy" claim (issue #81 §0.3).
  EXPECT_FALSE(TypeParam::saw_standby(spi)) << "reset_rx_state_() must not have run";
  EXPECT_TRUE(radio.reception_in_progress())
      << "the hop holdoff armed before the early-completion attempt must survive it declining";
}

// ---------------------------------------------------------------------------
// Step 14 — behaviors that had drifted to one chip only. All are SoftPhyDriverBase behavior; the
// difference each depended on (early_rx_read_offset(), the real read_rx_packet() seam, the shared
// RSSI formula, preamble_latched_at_timeout_) is reachable through a virtual or the shared harness,
// so both chips now assert them.
// ---------------------------------------------------------------------------

namespace {
/// A driver that cannot read its buffer mid-reception, so a receive always ends on RX_DONE. Keeps
/// the post-sync grace test about the grace itself: the length-driven path would spend the host
/// clock's per-call ticks on its own air-time wait.
template<class Driver> class NoEarlyRxSoftPhy : public test::TestableSoftPhy<Driver> {
 public:
  using test::TestableSoftPhy<Driver>::TestableSoftPhy;
  [[nodiscard]] int16_t early_rx_read_offset() const override { return -1; }
};

}  // namespace

TYPED_TEST(SoftPhyDriver, WaitForPacketTimeoutOnPreambleKeepsRxAndTheBit) {
  // A dwell that times out while a preamble is on air must not restart RX under it: a restart
  // within a millisecond of the sync loses the frame (traced on a Heltec V3). RX and the sticky
  // PreambleDetected bit stay, so listen()'s linger guard keeps the channel.
  ScriptedSpi spi;
  MockPin rst, dio1, busy(false);
  typename TestFixture::Testable radio(&spi, &rst, &dio1, &busy, TypeParam::kTxPower, TypeParam::kTcxo);
  radio.set_irq_sequence(std::vector<uint32_t>(64, TypeParam::preamble()));

  RadioRxPacket result{};
  EXPECT_FALSE(radio.wait_for_packet(result, 1)) << "a preamble alone is not a frame: the dwell times out";
  EXPECT_FALSE(TypeParam::saw_standby(spi)) << "the timeout must not reset RX while a preamble is held";
  EXPECT_FALSE(TypeParam::saw_cleared_irq(spi)) << "the sticky PreambleDetected bit must survive the timeout";
  EXPECT_TRUE(radio.is_preamble_detected());
  EXPECT_TRUE(radio.is_preamble_detected()) << "the guard reads the live bit, so it stays true while held";
}

TYPED_TEST(SoftPhyDriver, WaitForPacketTimeoutWithoutPreambleResetsRx) {
  ScriptedSpi spi;
  MockPin rst, dio1, busy(false);
  typename TestFixture::Testable radio(&spi, &rst, &dio1, &busy, TypeParam::kTxPower, TypeParam::kTcxo);
  radio.set_irq_sequence({0x0000});

  RadioRxPacket result{};
  EXPECT_FALSE(radio.wait_for_packet(result, 1));
  EXPECT_TRUE(TypeParam::saw_standby(spi)) << "an empty dwell still ends with the usual RX reset";
  EXPECT_FALSE(radio.is_preamble_detected());
}

TYPED_TEST(SoftPhyDriver, PreambleHoldEndsAfterTheCap) {
  // A detection that never becomes a frame (noise) must not pin the receiver: once the hold is
  // SOFT_PHY_PREAMBLE_HOLD_MS old, the next timeout resets RX as before.
  ScriptedSpi spi;
  MockPin rst, dio1, busy(false);
  typename TestFixture::Testable radio(&spi, &rst, &dio1, &busy, TypeParam::kTxPower, TypeParam::kTcxo);
  radio.set_irq_sequence(std::vector<uint32_t>(4096, TypeParam::preamble()));

  RadioRxPacket result{};
  const uint32_t t0 = esphome::millis();
  uint32_t reset_at = 0;
  for (int i = 0; i < 200 && reset_at == 0; i++) {
    EXPECT_FALSE(radio.wait_for_packet(result, 1));
    if (TypeParam::saw_standby(spi))
      reset_at = esphome::millis();
  }
  ASSERT_NE(reset_at, 0u) << "the hold must end";
  EXPECT_GE(reset_at - t0, SOFT_PHY_PREAMBLE_HOLD_MS) << "and not before the cap";
}

TYPED_TEST(SoftPhyDriver, PreambleHoldEndsOnRetune) {
  // A preamble held on one channel says nothing about the next: a retune clears the bit, so the
  // guard sees no preamble until the new channel produces one.
  ScriptedSpi spi;
  MockPin rst, dio1, busy(false);
  typename TestFixture::Testable radio(&spi, &rst, &dio1, &busy, TypeParam::kTxPower, TypeParam::kTcxo);
  radio.set_irq_sequence({TypeParam::preamble(), TypeParam::preamble(), TypeParam::preamble()});

  RadioRxPacket result{};
  EXPECT_FALSE(radio.wait_for_packet(result, 1));
  ASSERT_FALSE(TypeParam::saw_cleared_irq(spi)) << "held";
  radio.change_frequency(FREQ_CH3);
  EXPECT_TRUE(TypeParam::saw_cleared_irq(spi)) << "the retune clears the IRQ word, ending the hold";
  radio.set_irq_sequence({0x0000});
  EXPECT_FALSE(radio.is_preamble_detected());
}

// ---------------------------------------------------------------------------
// Idle-hop preamble hold: the idle hop leaves a channel after a few milliseconds, well inside a start
// preamble, so a preamble on the current channel must hold it until the sync word (or the cap).
// ---------------------------------------------------------------------------

TYPED_TEST(SoftPhyDriver, ReceptionInProgressHoldsTheIdleHopOnAFreshPreambleForTheSlice) {
  ScriptedSpi spi;
  MockPin rst, dio1, busy(false);
  typename TestFixture::Testable radio(&spi, &rst, &dio1, &busy, TypeParam::kTxPower, TypeParam::kTcxo);
  // Manual time only around reception_in_progress(): it reads the scripted IRQ word, never BUSY.
  esphome::test_clock::ManualClock clock;
  radio.set_irq_sequence({TypeParam::preamble()});

  EXPECT_TRUE(radio.reception_in_progress()) << "a preamble on this channel: a frame may follow";
  esphome::test_clock::advance_ms(SOFT_PHY_PREAMBLE_HOLD_MS - 1);
  EXPECT_TRUE(radio.reception_in_progress()) << "the hold runs on without a fresh detection";
  EXPECT_FALSE(TypeParam::saw_standby(spi)) << "and does not restart the receiver inside the slice";
}

TYPED_TEST(SoftPhyDriver, IdleHoldRenewsOnTheSameChannelAtTheSliceEnd) {
  // Leaving at the slice end puts the receiver away for several dwells, and a long preamble's sync
  // word can fall in that gap on every copy. The renew restarts RX here instead.
  ScriptedSpi spi;
  MockPin rst, dio1, busy(false);
  typename TestFixture::Testable radio(&spi, &rst, &dio1, &busy, TypeParam::kTxPower, TypeParam::kTcxo);
  esphome::test_clock::ManualClock clock;
  radio.set_irq_sequence({TypeParam::preamble()});
  const uint32_t freq = radio.get_current_freq();
  ASSERT_TRUE(radio.reception_in_progress());

  esphome::test_clock::advance_ms(SOFT_PHY_PREAMBLE_HOLD_MS);
  EXPECT_TRUE(radio.reception_in_progress()) << "the slice ended: the hold renews instead of letting the hop leave";
  EXPECT_TRUE(TypeParam::saw_standby(spi)) << "RX was restarted";
  EXPECT_TRUE(TypeParam::saw_cleared_irq(spi)) << "the stale detection was discarded";
  EXPECT_EQ(radio.get_current_freq(), freq) << "on the same channel";
}

TYPED_TEST(SoftPhyDriver, RenewedHoldKeepsHoldingWhenThePreambleIsDetectedAgain) {
  ScriptedSpi spi;
  MockPin rst, dio1, busy(false);
  typename TestFixture::Testable radio(&spi, &rst, &dio1, &busy, TypeParam::kTxPower, TypeParam::kTcxo);
  esphome::test_clock::ManualClock clock;
  radio.set_irq_sequence({TypeParam::preamble()});
  ASSERT_TRUE(radio.reception_in_progress());
  esphome::test_clock::advance_ms(SOFT_PHY_PREAMBLE_HOLD_MS);
  ASSERT_TRUE(radio.reception_in_progress());  // renew

  esphome::test_clock::advance_ms(1);  // re-detected about a millisecond after the restart
  radio.set_irq_sequence({TypeParam::preamble()});
  EXPECT_TRUE(radio.reception_in_progress());
  esphome::test_clock::advance_ms(SOFT_PHY_PREAMBLE_HOLD_MS - 1);
  EXPECT_TRUE(radio.reception_in_progress()) << "the new slice runs its full length";
}

TYPED_TEST(SoftPhyDriver, RenewedHoldLetsTheHopGoWhenThePreambleIsNotDetectedAgain) {
  // The preamble ended without a frame (it was a short one, or noise): the renew must not park the
  // receiver beyond the re-detection window.
  ScriptedSpi spi;
  MockPin rst, dio1, busy(false);
  typename TestFixture::Testable radio(&spi, &rst, &dio1, &busy, TypeParam::kTxPower, TypeParam::kTcxo);
  esphome::test_clock::ManualClock clock;
  radio.set_irq_sequence({TypeParam::preamble()});
  ASSERT_TRUE(radio.reception_in_progress());
  esphome::test_clock::advance_ms(SOFT_PHY_PREAMBLE_HOLD_MS);
  ASSERT_TRUE(radio.reception_in_progress());  // renew
  radio.set_irq_sequence({0x0000});

  esphome::test_clock::advance_ms(SOFT_PHY_IDLE_RENEW_REDETECT_MS - 1);
  EXPECT_TRUE(radio.reception_in_progress()) << "still inside the re-detection window";
  esphome::test_clock::advance_ms(1);
  EXPECT_FALSE(radio.reception_in_progress()) << "no preamble again: the hop goes on";
}

TYPED_TEST(SoftPhyDriver, RunOfRenewedHoldsIsBoundedByTheChainLimit) {
  // A detector that fires on noise for as long as it is watched must still release the hop.
  ScriptedSpi spi;
  MockPin rst, dio1, busy(false);
  typename TestFixture::Testable radio(&spi, &rst, &dio1, &busy, TypeParam::kTxPower, TypeParam::kTcxo);
  esphome::test_clock::ManualClock clock;
  radio.set_irq_sequence(std::vector<uint32_t>(4096, TypeParam::preamble()));  // a detector that never stops

  uint32_t held_ms = 0;
  while (radio.reception_in_progress() && held_ms < 10 * IDLE_PREAMBLE_HOLD_CHAIN_MS) {
    esphome::test_clock::advance_ms(1);
    held_ms++;
  }
  EXPECT_GE(held_ms, IDLE_PREAMBLE_HOLD_CHAIN_MS) << "long enough for a wake-up preamble";
  EXPECT_LT(held_ms, IDLE_PREAMBLE_HOLD_CHAIN_MS + SOFT_PHY_PREAMBLE_HOLD_MS) << "and then the hop goes on";
}

TYPED_TEST(SoftPhyDriver, ReceptionInProgressPreambleHoldSurvivesTheMillisWrap) {
  ScriptedSpi spi;
  MockPin rst, dio1, busy(false);
  typename TestFixture::Testable radio(&spi, &rst, &dio1, &busy, TypeParam::kTxPower, TypeParam::kTcxo);
  esphome::test_clock::ManualClock clock(0xFFFFFFFFu - 9);  // the hold starts 10 ms before millis() wraps
  radio.set_irq_sequence({TypeParam::preamble()});

  ASSERT_TRUE(radio.reception_in_progress());
  esphome::test_clock::advance_ms(SOFT_PHY_PREAMBLE_HOLD_MS - 1);
  EXPECT_TRUE(radio.reception_in_progress());
  EXPECT_FALSE(TypeParam::saw_standby(spi)) << "the wrap must not end the slice early (no renew yet)";
  esphome::test_clock::advance_ms(1);
  EXPECT_TRUE(radio.reception_in_progress());
  EXPECT_TRUE(TypeParam::saw_standby(spi)) << "the renew happens at the slice end, across the wrap";
  radio.set_irq_sequence({0x0000});
  esphome::test_clock::advance_ms(SOFT_PHY_IDLE_RENEW_REDETECT_MS);
  EXPECT_FALSE(radio.reception_in_progress()) << "and the re-detection window is not stretched by it";
}

TYPED_TEST(SoftPhyDriver, ReceptionInProgressIsFalseWithoutPreambleOrFrame) {
  ScriptedSpi spi;
  MockPin rst, dio1, busy(false);
  typename TestFixture::Testable radio(&spi, &rst, &dio1, &busy, TypeParam::kTxPower, TypeParam::kTcxo);
  radio.set_irq_sequence({0x0000});

  EXPECT_FALSE(radio.reception_in_progress()) << "an empty channel lets the idle hop go on";
}

TYPED_TEST(SoftPhyDriver, CheckForPacketPreambleOnlyStartsTheIdleHopHold) {
  // On a chip that raises its DIO on a preamble, check_for_packet() clears the bit before the hop
  // looks, so the hold has to start there.
  ScriptedSpi spi;
  MockPin rst, dio1, busy(false);
  typename TestFixture::Testable radio(&spi, &rst, &dio1, &busy, TypeParam::kTxPower, TypeParam::kTcxo);
  radio.mark_dio_fired_from_isr();
  radio.set_irq_sequence({TypeParam::preamble()});

  RadioRxPacket packet{};
  ASSERT_FALSE(radio.check_for_packet(packet));
  radio.set_irq_sequence({0x0000});  // the bit is gone from the chip's IRQ word
  EXPECT_TRUE(radio.reception_in_progress()) << "the preamble check_for_packet() saw holds the hop";
}

TYPED_TEST(SoftPhyDriver, RetuneToAnotherChannelEndsARenewalInProgress) {
  ScriptedSpi spi;
  MockPin rst, dio1, busy(false);
  typename TestFixture::Testable radio(&spi, &rst, &dio1, &busy, TypeParam::kTxPower, TypeParam::kTcxo);
  esphome::test_clock::ManualClock clock;
  radio.set_irq_sequence({TypeParam::preamble()});
  ASSERT_TRUE(radio.reception_in_progress());
  esphome::test_clock::advance_ms(SOFT_PHY_PREAMBLE_HOLD_MS);
  ASSERT_TRUE(radio.reception_in_progress());  // renew: now waiting for the preamble again

  radio.change_frequency(FREQ_CH3);
  radio.set_irq_sequence({0x0000});
  EXPECT_FALSE(radio.reception_in_progress()) << "the wait for the old channel's preamble does not carry over";
}

TYPED_TEST(SoftPhyDriver, BlockingListenKeepsThePlainHoldWhenTheIdleHopStartedIt) {
  // A rotating listen starts on the idle channel without a retune, so it can inherit a hold the
  // idle hop began. Its dwell timeout must end that hold at the slice (ADR 0070), not renew it:
  // the listen resets RX and moves on, leaving no renewal behind for the idle hop to wait out.
  ScriptedSpi spi;
  MockPin rst, dio1, busy(false);
  typename TestFixture::Testable radio(&spi, &rst, &dio1, &busy, TypeParam::kTxPower, TypeParam::kTcxo);
  esphome::test_clock::ManualClock clock;
  radio.set_irq_sequence(std::vector<uint32_t>(64, TypeParam::preamble()));
  ASSERT_TRUE(radio.reception_in_progress());  // the idle hop starts the hold
  esphome::test_clock::advance_ms(SOFT_PHY_PREAMBLE_HOLD_MS);

  RadioRxPacket result{};
  EXPECT_FALSE(radio.wait_for_packet(result, 1));
  EXPECT_TRUE(TypeParam::saw_standby(spi)) << "past the slice the listen resets RX";
  radio.set_irq_sequence({0x0000});
  EXPECT_FALSE(radio.reception_in_progress()) << "no renewal left running after the blocking listen";
}

TYPED_TEST(SoftPhyDriver, RetuneEndsTheIdleHopPreambleHold) {
  ScriptedSpi spi;
  MockPin rst, dio1, busy(false);
  typename TestFixture::Testable radio(&spi, &rst, &dio1, &busy, TypeParam::kTxPower, TypeParam::kTcxo);
  radio.set_irq_sequence({TypeParam::preamble()});
  ASSERT_TRUE(radio.reception_in_progress());

  radio.change_frequency(FREQ_CH3);
  radio.set_irq_sequence({0x0000});
  EXPECT_FALSE(radio.reception_in_progress()) << "a preamble held on one channel says nothing about the next";
}

TYPED_TEST(SoftPhyDriver, SyncNearTheDeadlineStillGetsItsFrame) {
  // The sync lands at the very end of a short window; RX_DONE follows a few polls later. The
  // frame must be delivered (post-sync grace), not abandoned mid-reception.
  ScriptedSpi spi;
  MockPin rst, dio1, busy(false);
  NoEarlyRxSoftPhy<typename TypeParam::Driver> radio(&spi, &rst, &dio1, &busy, TypeParam::kTxPower, TypeParam::kTcxo);
  radio.set_irq_sequence({TypeParam::sync_valid(), 0x0000, 0x0000, 0x0000, TypeParam::rx_done()});
  radio.set_read_success(true);

  RadioRxPacket result{};
  EXPECT_TRUE(radio.wait_for_packet(result, 1)) << "a frame whose sync was seen must be given its air time";
}

TYPED_TEST(SoftPhyDriver, WaitForPacketCompletesOnAirTimeWithoutRxDone) {
  MockSpi spi;
  MockPin rst, dio1, busy(false);
  typename TestFixture::EarlyRx radio(&spi, &rst, &dio1, &busy, TypeParam::kTxPower, TypeParam::kTcxo);

  radio.set_rx_buffer(test::uart_packed_on_air_bytes(kRs100Challenge));
  // SYNC_WORD_VALID only — RX_DONE never arrives. Under the old flow this receive could only time
  // out; the frame is nonetheless entirely on air and recoverable.
  radio.set_irq_sequence({TypeParam::sync_valid()});

  RadioRxPacket pkt{};
  ASSERT_TRUE(radio.wait_for_packet(pkt, 20000)) << "a complete, CRC-valid frame must not need RX_DONE";
  EXPECT_FALSE(radio.fallback_used()) << "the RX_DONE path must not have been reached";

  ASSERT_EQ(pkt.len, kRs100Challenge.size());
  EXPECT_EQ(std::vector<uint8_t>(pkt.data, pkt.data + pkt.len), kRs100Challenge);

  ASSERT_GE(radio.read_lengths().size(), 2u) << "expected a header read then a whole-frame read";
  for (uint8_t offset : radio.read_offsets())
    EXPECT_EQ(offset, TypeParam::rx_buffer_base());
  EXPECT_EQ(radio.read_lengths().front(), SOFT_PHY_EARLY_HEADER_RAW_BYTES);
  EXPECT_EQ(radio.read_lengths().back(),
            soft_phy_raw_bytes_for_frame(kRs100Challenge.size()) + SOFT_PHY_EARLY_READ_MARGIN_BYTES);
  EXPECT_LT(radio.read_lengths().back(), SOFT_PHY_RX_PROBE_PACKET_LEN);
}

// The length-driven early read is a blocking wait's path too: an armed wait corrects there (ADR 0171), the idle
// path never does.
TYPED_TEST(SoftPhyDriver, TheEarlyReadOfAnArmedWaitCorrectsOneWrongBit) {
  MockSpi spi;
  MockPin rst, dio1, busy(false);
  typename TestFixture::EarlyRx radio(&spi, &rst, &dio1, &busy, TypeParam::kTxPower, TypeParam::kTcxo);
  radio.arm_rx_bit_correction(true);
  std::vector<uint8_t> raw = test::uart_packed_on_air_bytes(kRs100Challenge);
  raw[4] ^= 0x04;
  radio.set_rx_buffer(raw);
  radio.set_irq_sequence({TypeParam::sync_valid()});

  RadioRxPacket pkt{};
  ASSERT_TRUE(radio.wait_for_packet(pkt, 20000));

  EXPECT_FALSE(radio.fallback_used());
  EXPECT_TRUE(pkt.corrected());
  EXPECT_EQ(std::vector<uint8_t>(pkt.data, pkt.data + pkt.len), kRs100Challenge);
}

TYPED_TEST(SoftPhyDriver, TheEarlyReadOfIdleReceptionNeverCorrects) {
  MockSpi spi;
  MockPin rst, dio1, busy(false);
  typename TestFixture::EarlyRx radio(&spi, &rst, &dio1, &busy, TypeParam::kTxPower, TypeParam::kTcxo);
  radio.arm_rx_bit_correction(true);  // armed, as a wait that has just ended would not leave it: the path decides
  std::vector<uint8_t> raw = test::uart_packed_on_air_bytes(kRs100Challenge);
  raw[4] ^= 0x04;
  radio.mark_dio_fired_from_isr();
  radio.set_rx_buffer(raw);
  radio.set_irq_sequence({TypeParam::sync_valid()});

  RadioRxPacket pkt{};
  const bool got = radio.check_for_packet(pkt);

  EXPECT_FALSE(pkt.corrected());
  if (got) {
    IoFrame frame{};
    EXPECT_FALSE(parse(pkt.data, pkt.len, frame));
  }
}

TYPED_TEST(SoftPhyDriver, WaitForPacketFallsBackToRxDoneWhenEarlyReadDoesNotValidate) {
  MockSpi spi;
  MockPin rst, dio1, busy(false);
  typename TestFixture::EarlyRx radio(&spi, &rst, &dio1, &busy, TypeParam::kTxPower, TypeParam::kTcxo);

  // A buffer that never yields a CRC-valid frame — a chip that turns out not to expose its buffer
  // mid-reception, or a spurious sync detect.
  radio.set_rx_buffer(std::vector<uint8_t>(SOFT_PHY_RX_PROBE_PACKET_LEN, 0x00));
  radio.set_irq_sequence({TypeParam::sync_valid(), TypeParam::rx_done()});

  RadioRxPacket fallback{};
  fallback.len = 4;
  fallback.data[0] = 0xDE;
  radio.set_fallback_packet(fallback);

  RadioRxPacket pkt{};
  ASSERT_TRUE(radio.wait_for_packet(pkt, 20000));
  EXPECT_TRUE(radio.fallback_used()) << "a failed early read must cost latency, never the frame";
  EXPECT_EQ(pkt.len, 4);
  EXPECT_EQ(pkt.data[0], 0xDE);
}

TYPED_TEST(SoftPhyDriver, EarlyCompletionDeclinesWindowsTooShortToFinishIn) {
  // A window smaller than the longest frame's air time cannot complete a receive either way, so
  // the early path must not spend that whole budget discovering it.
  //
  // Weaker than it reads: with this short a window, stage 1's wait_for_air_time() also bails before
  // any read_rx_buffer(), so read_lengths().empty() cannot on its own distinguish the up-front
  // `timeout_ms < SOFT_PHY_EARLY_MIN_WINDOW_MS` guard from that downstream bail. Telling them apart
  // would need the fixture to record a decline reason (a harness change out of scope here). Treat
  // this as "no buffer read happened", not as proof the up-front guard specifically fired.
  MockSpi spi;
  MockPin rst, dio1, busy(false);
  typename TestFixture::EarlyRx radio(&spi, &rst, &dio1, &busy, TypeParam::kTxPower, TypeParam::kTcxo);

  radio.set_rx_buffer(test::uart_packed_on_air_bytes(kRs100Challenge));
  radio.set_irq_sequence({TypeParam::sync_valid()});

  RadioRxPacket pkt{};
  EXPECT_FALSE(radio.wait_for_packet(pkt, SOFT_PHY_EARLY_MIN_WINDOW_MS - 1));
  EXPECT_TRUE(radio.read_lengths().empty()) << "no buffer read should have been attempted at all";
}

TYPED_TEST(SoftPhyDriver, CheckForPacketSyncWithoutRxDoneKeepsHopHoldoffOnFallBack) {
  MockSpi spi;
  MockPin rst, dio1, busy(false);
  typename TestFixture::EarlyRx radio(&spi, &rst, &dio1, &busy, TypeParam::kTxPower, TypeParam::kTcxo);

  radio.mark_dio_fired_from_isr();
  radio.set_rx_buffer(crc_corrupted_on_air_bytes(kRs100Challenge));
  radio.set_irq_sequence({TypeParam::sync_valid()});

  RadioRxPacket pkt{};
  EXPECT_FALSE(radio.check_for_packet(pkt));
  ASSERT_GE(radio.read_lengths().size(), 2u) << "expected a header read then a whole-frame read";
  // Without the holdoff still standing after early completion declines, nothing would distinguish
  // "fall-through is recoverable next loop() pass" from "fall-through is lossy" (issue #81 §0.3).
  //
  // This pins "still armed", not "re-armed": note_reception_in_progress_() already ran a few lines
  // earlier in check_for_packet(), and the host clock stubs never advance far enough to reach the
  // holdoff deadline, so the fall-through re-arm that refreshes a deadline try_early_completion_()
  // partly consumed is not itself exercised here — that is an elapsed-time property the +1-per-call
  // stubs cannot express.
  EXPECT_TRUE(radio.reception_in_progress())
      << "the hop holdoff armed before the early-completion attempt must survive it declining";
}

TYPED_TEST(SoftPhyDriver, CheckForPacketSyncWithoutRxDoneDeclinesWhenBudgetTooShort) {
  MockSpi spi;
  MockPin rst, dio1, busy(false);
  typename TestFixture::EarlyRx radio(&spi, &rst, &dio1, &busy, TypeParam::kTxPower, TypeParam::kTcxo);
  radio.set_idle_rx_completion_budget_ms(SOFT_PHY_EARLY_MIN_WINDOW_MS - 1);

  radio.mark_dio_fired_from_isr();
  radio.set_rx_buffer(test::uart_packed_on_air_bytes(kRs100Challenge));
  radio.set_irq_sequence({TypeParam::sync_valid()});

  RadioRxPacket pkt{};
  EXPECT_FALSE(radio.check_for_packet(pkt));
  EXPECT_TRUE(radio.read_lengths().empty())
      << "a budget below SOFT_PHY_EARLY_MIN_WINDOW_MS must decline before touching the buffer";
  // Same caveat as EarlyCompletionDeclinesWindowsTooShortToFinishIn: "no buffer read happened" is
  // all this pins. The up-front budget guard and stage 1's air-time bail both leave read_lengths()
  // empty; separating them needs a decline reason the fixture does not record.
}

TYPED_TEST(SoftPhyDriver, RealTwoPassReceiveArmsThenClearsHopHoldoff) {
  // The actual two-pass sequence the whole #81 fix depends on: pass 1 arms the holdoff from the
  // sync-only branch, pass 2 delivers (or tears down) via the real, non-overridden read_rx_packet()
  // — whose every return path funnels through reset_rx_state_() and clears the holdoff. The shared
  // harness's set_use_real_read_rx_packet() seam makes this reachable for both chips now.
  ScriptedSpi spi;
  MockPin rst, dio1, busy(false);
  typename TestFixture::Testable radio(&spi, &rst, &dio1, &busy, TypeParam::kTxPower, TypeParam::kTcxo);
  radio.set_use_real_read_rx_packet(true);
  radio.set_irq_sequence({TypeParam::sync_valid(), TypeParam::rx_done()});

  radio.mark_dio_fired_from_isr();
  RadioRxPacket packet{};
  EXPECT_FALSE(radio.check_for_packet(packet));
  EXPECT_TRUE(radio.reception_in_progress()) << "the sync-only pass must arm the holdoff";

  radio.mark_dio_fired_from_isr();
  (void) radio.check_for_packet(packet);
  EXPECT_FALSE(radio.reception_in_progress())
      << "the real RX_DONE pass must clear the holdoff armed by the sync-only pass";
}

namespace {
/// A driver whose chip buffer holds a scripted reception, read through the real SoftPhyDriverBase::read_rx_packet().
template<class Driver> class BufferedSoftPhy : public test::TestableSoftPhy<Driver> {
 public:
  using test::TestableSoftPhy<Driver>::TestableSoftPhy;
  void set_buffer(std::vector<uint8_t> buffer) { buffer_ = std::move(buffer); }
  bool read_scripted(RadioRxPacket &packet, bool blocking_wait = true) {
    return SoftPhyDriverBase::read_rx_packet(packet, blocking_wait, 0);
  }

 protected:
  void get_rx_buffer_status(uint8_t &reported_len, uint8_t &rx_offset) override {
    reported_len = static_cast<uint8_t>(buffer_.size());
    rx_offset = 0;
  }
  void read_rx_buffer(uint8_t, uint8_t *data, uint8_t len) override {
    for (uint8_t i = 0; i < len; i++)
      data[i] = i < buffer_.size() ? buffer_[i] : 0x00;
  }

 private:
  std::vector<uint8_t> buffer_;
};
}  // namespace

TYPED_TEST(SoftPhyDriver, AReceptionWithAWrongDataBitIsHandedUpMarkedDamaged) {
  MockSpi spi;
  MockPin rst, dio1, busy(false);
  BufferedSoftPhy<typename TypeParam::Driver> radio(&spi, &rst, &dio1, &busy, TypeParam::kTxPower, TypeParam::kTcxo);
  std::vector<uint8_t> raw = test::uart_packed_on_air_bytes(kRs100Challenge);
  raw[4] ^= 0x04;
  raw.resize(SOFT_PHY_RX_PROBE_PACKET_LEN, 0xFF);
  radio.set_buffer(raw);

  RadioRxPacket packet{};
  ASSERT_TRUE(radio.read_scripted(packet));

  EXPECT_TRUE(packet.damaged);
  IoFrame frame{};
  EXPECT_FALSE(parse(packet.data, packet.len, frame));
}

namespace {
/// A reception with one wrong data bit, as a driver's buffer holds it.
std::vector<uint8_t> challenge_with_one_wrong_bit() {
  std::vector<uint8_t> raw = test::uart_packed_on_air_bytes(kRs100Challenge);
  raw[4] ^= 0x04;
  raw.resize(SOFT_PHY_RX_PROBE_PACKET_LEN, 0xFF);
  return raw;
}
}  // namespace

// The correction (ADR 0171) needs both: the wait armed, a blocking wait.
TYPED_TEST(SoftPhyDriver, AReceptionWithOneWrongBitIsCorrectedOnlyWhenTheWaitArmedItAndItBlocks) {
  for (bool armed : {true, false}) {
    for (bool blocking : {true, false}) {
      MockSpi spi;
      MockPin rst, dio1, busy(false);
      BufferedSoftPhy<typename TypeParam::Driver> radio(&spi, &rst, &dio1, &busy, TypeParam::kTxPower,
                                                        TypeParam::kTcxo);
      radio.arm_rx_bit_correction(armed);
      radio.set_buffer(challenge_with_one_wrong_bit());
      RadioRxPacket packet{};
      packet.corrected_bit = 77;  // a stale mark must not survive

      ASSERT_TRUE(radio.read_scripted(packet, blocking));

      const bool corrects = armed && blocking;
      EXPECT_EQ(packet.corrected(), corrects) << "armed " << armed << " blocking " << blocking;
      EXPECT_EQ(packet.damaged, !corrects);
      IoFrame frame{};
      EXPECT_EQ(parse(packet.data, packet.len, frame), corrects);
      if (corrects) {
        EXPECT_EQ(packet.len, kRs100Challenge.size());
        EXPECT_EQ(memcmp(packet.data, kRs100Challenge.data(), packet.len), 0) << "the exact content";
      }
    }
  }
}

TYPED_TEST(SoftPhyDriver, AnIntactFrameIsNotMarkedCorrectedWhateverIsArmed) {
  MockSpi spi;
  MockPin rst, dio1, busy(false);
  BufferedSoftPhy<typename TypeParam::Driver> radio(&spi, &rst, &dio1, &busy, TypeParam::kTxPower, TypeParam::kTcxo);
  radio.arm_rx_bit_correction(true);
  std::vector<uint8_t> raw = test::uart_packed_on_air_bytes(kRs100Challenge);
  raw.resize(SOFT_PHY_RX_PROBE_PACKET_LEN, 0xFF);
  radio.set_buffer(raw);
  RadioRxPacket packet{};
  packet.corrected_bit = 77;

  ASSERT_TRUE(radio.read_scripted(packet));

  EXPECT_FALSE(packet.corrected());
}

TYPED_TEST(SoftPhyDriver, NoiseAndAnIntactFrameAreNotMarkedDamaged) {
  MockSpi spi;
  MockPin rst, dio1, busy(false);
  BufferedSoftPhy<typename TypeParam::Driver> radio(&spi, &rst, &dio1, &busy, TypeParam::kTxPower, TypeParam::kTcxo);
  radio.set_buffer(std::vector<uint8_t>(SOFT_PHY_RX_PROBE_PACKET_LEN, 0x00));
  RadioRxPacket noise{};
  noise.damaged = true;  // a stale mark must not survive
  (void) radio.read_scripted(noise);
  EXPECT_FALSE(noise.damaged);

  std::vector<uint8_t> raw = test::uart_packed_on_air_bytes(kRs100Challenge);
  raw.resize(SOFT_PHY_RX_PROBE_PACKET_LEN, 0xFF);
  radio.set_buffer(raw);
  RadioRxPacket frame{};
  frame.damaged = true;
  ASSERT_TRUE(radio.read_scripted(frame));
  EXPECT_FALSE(frame.damaged);
}

TYPED_TEST(SoftPhyDriver, PacketRssiUsesTheSameFormulaAsTheLiveReading) {
  // A board without a front end must keep the plain -raw/2 dBm scale on both paths, so the
  // antenna-referred conversion changes nothing for V3 / T3-style boards.
  ScriptedSpi spi;
  MockPin rst, dio1, busy(false);
  typename TestFixture::Testable radio(&spi, &rst, &dio1, &busy, TypeParam::kTxPower, TypeParam::kTcxo);
  TypeParam::queue_packet_rssi_sync(spi, 76);

  radio.fill_capture_for_test();

  EXPECT_EQ(radio.get_last_capture().rssi_dbm, -38);
}

TYPED_TEST(SoftPhyDriver, ReadRssiAppliesFormula) {
  // read_rssi()'s -raw/2 dBm formula lives in SoftPhyDriverBase; only the single raw byte's wire
  // read is chip-specific (GetRssiInst on both, framed differently — see queue_rssi_raw()).
  ScriptedSpi spi;
  MockPin rst, dio1, busy(false);
  typename TestFixture::Testable radio(&spi, &rst, &dio1, &busy, TypeParam::kTxPower, TypeParam::kTcxo);
  TypeParam::queue_rssi_raw(spi, 100);

  EXPECT_EQ(radio.read_rssi(), -50);
}

// ---------------------------------------------------------------------------
// send_packet(): the clear-channel check (RadioTxConfig::cca_threshold_dbm)
// ---------------------------------------------------------------------------

namespace {

/// Records where each RSSI reading is taken and how often the driver retunes, and returns a
/// scripted level, so the check's order (retune to the TX channel, then measure) is observable.
template<class Base> class CcaProbe : public Base {
 public:
  using Base::Base;
  int16_t level{-120};
  std::vector<uint32_t> read_freqs;
  int retunes{0};
  std::optional<int16_t> read_rssi() override {
    this->read_freqs.push_back(this->get_current_freq());
    return this->level;
  }
  void change_frequency(uint32_t freq_hz) override {
    this->retunes++;
    Base::change_frequency(freq_hz);
  }
};

RadioTxConfig checked_tx(uint32_t freq_hz, int16_t threshold_dbm) {
  RadioTxConfig cfg{};
  cfg.freq_hz = freq_hz;
  cfg.cca_threshold_dbm = threshold_dbm;
  return cfg;
}

const uint8_t kCcaFrame[] = {0x88, 0x00, 0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x03};

}  // namespace

TYPED_TEST(SoftPhyDriver, CcaRetunesToTheTxChannelBeforeMeasuring) {
  MockSpi spi;
  MockPin rst, dio1, busy(false);
  CcaProbe<typename TestFixture::Testable> radio(&spi, &rst, &dio1, &busy, TypeParam::kTxPower, TypeParam::kTcxo);
  radio.change_frequency(FREQ_CH1);  // where an idle hop left the receiver
  radio.retunes = 0;
  radio.level = -50;

  const TxResult result = radio.send_packet(kCcaFrame, sizeof(kCcaFrame), checked_tx(FREQ_CH2, -90));

  EXPECT_EQ(result.status, TxResult::Status::CHANNEL_BUSY);
  EXPECT_EQ(result.cca_level_dbm, -50);
  EXPECT_EQ(radio.retunes, 1);
  EXPECT_EQ(radio.read_freqs, std::vector<uint32_t>{FREQ_CH2}) << "measured on the TX channel, after the retune";
}

TYPED_TEST(SoftPhyDriver, CcaOnTheTxChannelAlreadyDoesNotRetune) {
  MockSpi spi;
  MockPin rst, dio1, busy(false);
  CcaProbe<typename TestFixture::Testable> radio(&spi, &rst, &dio1, &busy, TypeParam::kTxPower, TypeParam::kTcxo);
  radio.change_frequency(FREQ_CH2);
  radio.retunes = 0;
  radio.level = -90;  // at the threshold counts as busy

  EXPECT_EQ(radio.send_packet(kCcaFrame, sizeof(kCcaFrame), checked_tx(FREQ_CH2, -90)).status,
            TxResult::Status::CHANNEL_BUSY);
  EXPECT_EQ(radio.retunes, 0);
}

TYPED_TEST(SoftPhyDriver, ClearChannelGoesOnToTransmit) {
  MockSpi spi;
  MockPin rst, dio1, busy(false);
  CcaProbe<typename TestFixture::Testable> radio(&spi, &rst, &dio1, &busy, TypeParam::kTxPower, TypeParam::kTcxo);
  radio.level = -91;

  // The host harness never raises TxDone, so a send that got past the check ends FAILED (timeout).
  EXPECT_EQ(radio.send_packet(kCcaFrame, sizeof(kCcaFrame), checked_tx(FREQ_CH2, -90)).status,
            TxResult::Status::FAILED);
  EXPECT_EQ(radio.read_freqs.size(), 1u);
}

TYPED_TEST(SoftPhyDriver, NoThresholdMeansNoMeasurement) {
  MockSpi spi;
  MockPin rst, dio1, busy(false);
  CcaProbe<typename TestFixture::Testable> radio(&spi, &rst, &dio1, &busy, TypeParam::kTxPower, TypeParam::kTcxo);
  RadioTxConfig cfg{};
  cfg.freq_hz = FREQ_CH3;

  radio.send_packet(kCcaFrame, sizeof(kCcaFrame), cfg);
  EXPECT_TRUE(radio.read_freqs.empty());
}

// ---------------------------------------------------------------------------
// send_packet(): the TX-done wait is bounded by the frame's own air time
// ---------------------------------------------------------------------------

TEST(TxDoneTimeout, IsTheAirTimeInWholeMillisecondsPlusTheGuard) {
  EXPECT_EQ(tx_done_timeout_ms(0), TX_DONE_GUARD_MS);
  EXPECT_EQ(tx_done_timeout_ms(1), TX_DONE_GUARD_MS + 1) << "a partial millisecond rounds up";
  EXPECT_EQ(tx_done_timeout_ms(1000), TX_DONE_GUARD_MS + 1);
  EXPECT_EQ(tx_done_timeout_ms(1001), TX_DONE_GUARD_MS + 2);
}

TYPED_TEST(SoftPhyDriver, TxDoneWaitGivesUpOneGuardAfterTheFrameShouldHaveEnded) {
  // ManualClock is safe: the wait loop's delayMicroseconds() step advances it on every pass.
  esphome::test_clock::ManualClock clock;
  for (uint16_t preamble : {SHORT_PREAMBLE, TEST_LONG_PREAMBLE_BYTES}) {
    MockSpi spi;
    MockPin rst, dio1, busy(false);
    typename TestFixture::Testable radio(&spi, &rst, &dio1, &busy, TypeParam::kTxPower, TypeParam::kTcxo);
    RadioTxConfig cfg{};
    cfg.freq_hz = FREQ_CH2;
    cfg.preamble_len = preamble;
    uint32_t const air_ms = (radio.tx_air_time_us(sizeof(kCcaFrame), cfg) + 999) / 1000;

    uint32_t const start = esphome::millis();
    // The host harness never raises TxDone, so every send here ends in the timeout branch.
    EXPECT_EQ(radio.send_packet(kCcaFrame, sizeof(kCcaFrame), cfg).status, TxResult::Status::FAILED);
    uint32_t const elapsed = esphome::millis() - start;

    EXPECT_GT(elapsed, air_ms) << "a frame still on air must not be declared lost (preamble " << preamble << ")";
    EXPECT_LE(elapsed, tx_done_timeout_ms(air_ms * 1000) + 2)
        << "a chip that never reports TX-done costs one guard past the air time (preamble " << preamble << ")";
  }
}

// ============================================================================
// Frame log lines of the software-PHY base (only a build with -DIOHOME_FRAME_LOG writes them; the file then runs in
// the sanitized frame-log binary). Each test asserts the tag, the level and the decisive part of a line, never a
// timing value.
// ============================================================================

#ifdef IOHOME_FRAME_LOG
namespace {

constexpr const char *SOFT_PHY_TAG = "home_io_control.soft_phy";

/// The captured lines of @p tag, as "<level>: <text>", in order.
std::vector<std::string> lines_tagged(const test::LogCapture &log, const std::string &tag) {
  std::vector<std::string> lines;
  for (const auto &line : log.lines()) {
    if (line.tag == tag)
      lines.push_back(std::string(1, line.level) + ": " + line.text);
  }
  return lines;
}

/// Whether some line of @p lines starts with @p prefix.
bool has_line_starting_with(const std::vector<std::string> &lines, const std::string &prefix) {
  for (const auto &line : lines) {
    if (line.rfind(prefix, 0) == 0)
      return true;
  }
  return false;
}

/// A driver that raises TxDone the moment its transmission starts, so send_packet() reaches its success path (the
/// DIO latch is cleared right before arming, so a flag set beforehand would be discarded).
template<class Driver> class TxCompletingSoftPhy : public test::TestableSoftPhy<Driver> {
 public:
  using test::TestableSoftPhy<Driver>::TestableSoftPhy;

 protected:
  void start_tx() override {
    test::TestableSoftPhy<Driver>::start_tx();
    this->mark_dio_fired_from_isr();
  }
};

/// A driver whose receive buffer holds scripted bytes and reports a chosen length, so the real read_rx_packet() runs
/// on them.
template<class Driver> class ScriptedBufferSoftPhy : public test::TestableSoftPhy<Driver> {
 public:
  using test::TestableSoftPhy<Driver>::TestableSoftPhy;

  /// The chip's buffer holds @p bytes and reports their count as the received length.
  void load(std::vector<uint8_t> bytes) {
    reported_len_ = static_cast<uint8_t>(bytes.size());
    buffer_ = std::move(bytes);
  }
  /// The chip reports @p len bytes received although the buffer is empty.
  void report_length_only(uint8_t len) { reported_len_ = len; }
  /// Run the real SoftPhyDriverBase::read_rx_packet().
  bool read_for_test(RadioRxPacket &packet) { return SoftPhyDriverBase::read_rx_packet(packet, true, 0); }

 protected:
  void get_rx_buffer_status(uint8_t &reported_len, uint8_t &rx_offset) override {
    reported_len = reported_len_;
    rx_offset = 0;
  }
  void read_rx_buffer(uint8_t, uint8_t *data, uint8_t len) override {
    for (uint8_t i = 0; i < len; i++)
      data[i] = i < buffer_.size() ? buffer_[i] : 0x00;
  }

 private:
  std::vector<uint8_t> buffer_;
  uint8_t reported_len_{0};
};

/// @p frame with a CRC that is wrong (or right, when @p crc_ok), UART-packed as it arrives off air.
std::vector<uint8_t> uart_packed_with_crc(const std::vector<uint8_t> &frame, bool crc_ok) {
  std::vector<uint8_t> with_crc = frame;
  uint16_t crc = crc_ccitt(frame.data(), static_cast<uint8_t>(frame.size()));
  if (!crc_ok)
    crc ^= 0xFFFF;
  with_crc.push_back(static_cast<uint8_t>(crc & 0xFF));
  with_crc.push_back(static_cast<uint8_t>((crc >> 8) & 0xFF));
  uint8_t encoded[RADIO_PACKET_BUFFER_SIZE] = {0};
  const uint8_t encoded_len =
      uart_encode_packet(with_crc.data(), static_cast<uint8_t>(with_crc.size()), encoded, sizeof(encoded));
  return std::vector<uint8_t>(encoded, encoded + encoded_len);
}

/// A 2W frame of the minimum size whose command no known command matches: the probe's plausibility test rejects it
/// even with a correct CRC.
const std::vector<uint8_t> kUnknownCommandFrame = {0x08, 0x00, 0xD1, 0xD4, 0xFF, 0x8C, 0x08, 0x3C, 0x7E};

}  // namespace

TYPED_TEST(SoftPhyDriver, ATransmittedFrameIsLoggedAndTheRearmAfterItFollows) {
  ScriptedSpi spi;
  MockPin rst, dio1, busy(false);
  TxCompletingSoftPhy<typename TypeParam::Driver> radio(&spi, &rst, &dio1, &busy, TypeParam::kTxPower,
                                                        TypeParam::kTcxo);
  radio.set_irq_sequence({TypeParam::tx_done()});
  const uint8_t frame[] = {0xC8, 0x00, 0xAA, 0xBB, 0xCC, 0xC0, 0xFF, 0xEE, 0x00};
  RadioTxConfig cfg;
  cfg.freq_hz = FREQ_CH2;
  cfg.preamble_len = SHORT_PREAMBLE;
  test::LogCapture log(true);

  ASSERT_TRUE(radio.send_packet(frame, sizeof(frame), cfg).sent());

  const auto frame_lines = lines_tagged(log, "io_frame");
  ASSERT_EQ(frame_lines.size(), 1u);
  EXPECT_EQ(frame_lines[0].rfind("I: TX [9 bytes] freq=", 0), 0u) << frame_lines[0];
  EXPECT_NE(frame_lines[0].find(" preamble=" + std::to_string(SHORT_PREAMBLE) + " cmd="), std::string::npos)
      << frame_lines[0];
  const auto driver_lines = lines_tagged(log, SOFT_PHY_TAG);
  ASSERT_TRUE(has_line_starting_with(driver_lines, "D: TX->RX re-arm: "));
  EXPECT_NE(driver_lines.back().find(" us settle)"), std::string::npos) << driver_lines.back();
}

TYPED_TEST(SoftPhyDriver, AFrameCompletedBeforeRxDoneIsLoggedAsEarlyAndAsReceived) {
  MockSpi spi;
  MockPin rst, dio1, busy(false);
  typename TestFixture::EarlyRx radio(&spi, &rst, &dio1, &busy, TypeParam::kTxPower, TypeParam::kTcxo);
  radio.set_rx_buffer(test::uart_packed_on_air_bytes(kRs100Challenge));
  radio.set_irq_sequence({TypeParam::sync_valid()});
  test::LogCapture log(true);

  RadioRxPacket pkt{};
  ASSERT_TRUE(radio.wait_for_packet(pkt, 20000));

  const auto driver_lines = lines_tagged(log, SOFT_PHY_TAG);
  ASSERT_TRUE(has_line_starting_with(driver_lines, "D: Early RX: frame_len=15 raw_len="));
  const auto frame_lines = lines_tagged(log, "io_frame");
  ASSERT_EQ(frame_lines.size(), 1u);
  EXPECT_EQ(frame_lines[0].rfind("I: RX [15 bytes] freq=", 0), 0u) << frame_lines[0];
  EXPECT_NE(frame_lines[0].find("cmd=" + std::string(command_name(0x3C))), std::string::npos) << frame_lines[0];
}

TYPED_TEST(SoftPhyDriver, AFrameTheProbeAcceptsIsLoggedWithTheProbeResultAndAsReceived) {
  ScriptedSpi spi;
  MockPin rst, dio1, busy(false);
  ScriptedBufferSoftPhy<typename TypeParam::Driver> radio(&spi, &rst, &dio1, &busy, TypeParam::kTxPower,
                                                          TypeParam::kTcxo);
  radio.load(test::uart_packed_on_air_bytes(kRs100Challenge));
  test::LogCapture log(true);

  RadioRxPacket pkt{};
  ASSERT_TRUE(radio.read_for_test(pkt));

  const auto driver_lines = lines_tagged(log, SOFT_PHY_TAG);
  ASSERT_EQ(driver_lines.size(), 1u);
  EXPECT_EQ(driver_lines[0].rfind("D: UART probe: valid=1 bit_offset=", 0), 0u) << driver_lines[0];
  EXPECT_NE(driver_lines[0].find(" frame_start=0 frame_len=15 decoded_len=17 rx_offset=0"), std::string::npos)
      << driver_lines[0];
  const auto frame_lines = lines_tagged(log, "io_frame");
  ASSERT_EQ(frame_lines.size(), 1u);
  EXPECT_EQ(frame_lines[0].rfind("I: RX [15 bytes] freq=", 0), 0u) << frame_lines[0];
}

TYPED_TEST(SoftPhyDriver, AFrameWithAWrongCrcIsLoggedAsRejectedWithItsRawBytesAndBothCrcs) {
  ScriptedSpi spi;
  MockPin rst, dio1, busy(false);
  ScriptedBufferSoftPhy<typename TypeParam::Driver> radio(&spi, &rst, &dio1, &busy, TypeParam::kTxPower,
                                                          TypeParam::kTcxo);
  const auto raw = uart_packed_with_crc(kRs100Challenge, /*crc_ok=*/false);
  radio.load(raw);
  test::LogCapture log(true);

  RadioRxPacket pkt{};
  (void) radio.read_for_test(pkt);

  const auto lines = lines_tagged(log, SOFT_PHY_TAG);
  ASSERT_EQ(lines.size(), 3u);
  EXPECT_EQ(lines[0].rfind("W: UART probe: valid=0 decoded_len=17 raw_probe_len=", 0), 0u) << lines[0];
  // The dump covers the first 32 raw bytes: the packed frame, then the zeros the buffer is padded with.
  char first_byte[4];
  snprintf(first_byte, sizeof(first_byte), "%02X ", raw[0]);
  EXPECT_EQ(lines[1].rfind(std::string("W:   raw[0..31]: ") + first_byte, 0), 0u) << lines[1];
  EXPECT_EQ(lines[2].rfind("W:   CRC check: candidate_len=15 cmd=0x3C crc_computed=0x", 0), 0u) << lines[2];
  EXPECT_NE(lines[2].find(" MISMATCH"), std::string::npos) << lines[2];
}

TYPED_TEST(SoftPhyDriver, AFrameTheProbeRejectsDespiteACorrectCrcIsLoggedAsAMatch) {
  ScriptedSpi spi;
  MockPin rst, dio1, busy(false);
  ScriptedBufferSoftPhy<typename TypeParam::Driver> radio(&spi, &rst, &dio1, &busy, TypeParam::kTxPower,
                                                          TypeParam::kTcxo);
  radio.load(uart_packed_with_crc(kUnknownCommandFrame, /*crc_ok=*/true));
  test::LogCapture log(true);

  RadioRxPacket pkt{};
  (void) radio.read_for_test(pkt);

  const auto lines = lines_tagged(log, SOFT_PHY_TAG);
  ASSERT_EQ(lines.size(), 3u);
  EXPECT_EQ(lines[0].rfind("W: UART probe: valid=0 decoded_len=11 ", 0), 0u) << lines[0];
  EXPECT_EQ(lines[2].rfind("W:   CRC check: candidate_len=9 cmd=0x7E ", 0), 0u) << lines[2];
  EXPECT_NE(lines[2].find(" MATCH"), std::string::npos) << lines[2];
}

TYPED_TEST(SoftPhyDriver, AReceptionOfZeroBytesIsLoggedAsRejectedWithoutARawRange) {
  ScriptedSpi spi;
  MockPin rst, dio1, busy(false);
  ScriptedBufferSoftPhy<typename TypeParam::Driver> radio(&spi, &rst, &dio1, &busy, TypeParam::kTxPower,
                                                          TypeParam::kTcxo);
  radio.report_length_only(0);
  test::LogCapture log(true);

  RadioRxPacket pkt{};
  EXPECT_FALSE(radio.read_for_test(pkt));

  const auto lines = lines_tagged(log, SOFT_PHY_TAG);
  ASSERT_EQ(lines.size(), 1u) << "nothing was read, so there is no raw[0..n] line (and no 4294967295)";
  EXPECT_EQ(lines[0], "W: UART probe: valid=0 decoded_len=0 raw_probe_len=0");
  EXPECT_TRUE(lines_tagged(log, "io_frame").empty());
}
#endif  // IOHOME_FRAME_LOG
