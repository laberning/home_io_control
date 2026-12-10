/// @file radio_sx1262_test.cpp
/// @brief SX1262 init/configure_radio_() coverage: TCXO voltage code, the pre-CALIBRATE
///        device-error clear, the bounded XOSC-start retry ladder, the bare-crystal path, and the
///        device-error bit decoder.
///
/// Mirrors the harness/mocking style of tests/radio/radio_lr1121_test.cpp (ScriptedSpi + a testable
/// subclass); SX1262 opcodes are a single byte, so transactions are matched on transaction[0]
/// rather than ScriptedSpi::find_opcode(), which assumes the LR1121's 16-bit opcodes.

#include "radio_lr1121.h"
#include "radio_sx1262.h"

#include "esphome/core/application.h"

#include "test_helpers.h"
#include "stubs/radio_test_common.h"
#include "stubs/scripted_spi.h"
#include "stubs/soft_phy_test_driver.h"
#include "oneway_wire_frames.h"

#include <gtest/gtest.h>
#include <functional>
#include <string>
#include <vector>

using namespace esphome::home_io_control;

namespace {

using TestableRadioSX1262 = test::TestableSoftPhy<RadioSX1262>;
using TestableRadioLR1121 = test::TestableSoftPhy<RadioLR1121>;

// TCXO_VOLTAGE_OPTIONS code for "1_8V" — the schema default (components/home_io_control/hub_validators.py,
// hub_core.h DEFAULT_TCXO_VOLTAGE_SETTING_1P8V). 0-based: it is the chip's own SetDIO3AsTCXOCtrl /
// SetTcxoMode voltage code with no mapping.
constexpr uint8_t TCXO_CODE_1_8V = 0x02;

// Index of the first recorded transaction whose opcode byte is `opcode`, or -1.
int first_tx_with_opcode(const ScriptedSpi &spi, uint8_t opcode) {
  const auto &txs = spi.transactions();
  for (size_t i = 0; i < txs.size(); i++) {
    if (!txs[i].empty() && txs[i][0] == opcode)
      return static_cast<int>(i);
  }
  return -1;
}

// Number of recorded transactions whose opcode byte is `opcode`.
int count_tx_with_opcode(const ScriptedSpi &spi, uint8_t opcode) {
  int n = 0;
  for (const auto &tx : spi.transactions()) {
    if (!tx.empty() && tx[0] == opcode)
      n++;
  }
  return n;
}

// 24-bit startup-delay field of a SetDIO3AsTCXOCtrl transaction (bytes 2..4, big-endian).
uint32_t tcxo_startup_ticks(const std::vector<uint8_t> &tx) {
  return (static_cast<uint32_t>(tx[2]) << 16) | (static_cast<uint32_t>(tx[3]) << 8) | tx[4];
}

// ScriptedSpi that makes the first `reads_to_fault` GetDeviceErrors reads report `errors` and the
// rest report 0 — so the XOSC-start retry ladder can be driven through its escalation path without
// hand-counting every unrelated SPI byte into the flat response queue. `on_tcxo_write`, when set,
// is invoked once per SetDIO3AsTCXOCtrl transaction; `on_error_read(n)` once per GetDeviceErrors
// read with its 1-based index — hooks a test can use to snapshot driver state or arm a slow BUSY
// pin at a precise point in init(). `on_calibrate` fires once per Calibrate command (a fault found
// while calibrating); with `clear_zeroes_errors` set, ClearDeviceErrors zeroes `errors`, modelling
// the chip's error register so a test can tell "captured before the clear" from "captured after it".
class DeviceErrorSpi : public ScriptedSpi {
 public:
  uint16_t errors{0};
  int reads_to_fault{0};
  bool clear_zeroes_errors{false};
  std::function<void()> on_tcxo_write;
  std::function<void()> on_calibrate;
  std::function<void(int)> on_error_read;

  void spi_enable() override {
    ScriptedSpi::spi_enable();
    txn_idx_ = 0;
    txn_is_err_read_ = false;
  }

  uint8_t spi_transfer(uint8_t data) override {
    const uint8_t recorded = ScriptedSpi::spi_transfer(data);
    const int idx = txn_idx_++;
    if (idx == 0) {
      if (data == esphome::home_io_control::SX1262_GET_DEVICE_ERRORS)
        txn_is_err_read_ = (err_reads_seen_++ < reads_to_fault);
      else if (data == esphome::home_io_control::SX1262_SET_DIO3_AS_TCXO_CTRL && on_tcxo_write)
        on_tcxo_write();
      else if (data == esphome::home_io_control::SX1262_CLEAR_DEVICE_ERRORS && clear_zeroes_errors)
        errors = 0;
      else if (data == esphome::home_io_control::SX1262_CALIBRATE && on_calibrate)
        on_calibrate();
      return recorded;
    }
    if (txn_is_err_read_ && idx == 2)
      return static_cast<uint8_t>(errors >> 8);  // read_opcode_: opcode, NOP, MSB, LSB
    if (txn_is_err_read_ && idx == 3) {
      if (on_error_read)
        on_error_read(err_reads_seen_);  // fired after the read completes, before init()'s next step
      return static_cast<uint8_t>(errors & 0xFF);
    }
    return recorded;
  }

 private:
  int txn_idx_{0};
  bool txn_is_err_read_{false};
  int err_reads_seen_{0};
};

// MockPin that reads BUSY-high for `high_reads` polls once armed, then low. Arming is deferred to a
// precise point in init() (via a DeviceErrorSpi hook) so the wait_busy_() calls before it — which
// run on the default 10 ms budget — are not tripped.
class ArmableBusyPin : public MockPin {
 public:
  ArmableBusyPin() : MockPin(false) {}
  void arm(int high_reads) { remaining_ = high_reads; }
  bool digital_read() override {
    if (remaining_ > 0) {
      remaining_--;
      return true;
    }
    return false;
  }

 private:
  int remaining_{0};
};

}  // namespace

// ============================================================================
// Item 1 — TCXO voltage code is passed through unmapped (0-based enum)
// ============================================================================

TEST(RadioSX1262Init, TcxoSetupParamsCarryVoltageCodeByteVerbatim) {
  ScriptedSpi spi;
  MockPin rst, dio1, busy(false);
  TestableRadioSX1262 radio(&spi, &rst, &dio1, &busy, 0, TCXO_CODE_1_8V);

  ASSERT_TRUE(radio.init());

  int idx = first_tx_with_opcode(spi, SX1262_SET_DIO3_AS_TCXO_CTRL);
  ASSERT_GE(idx, 0) << "SetDIO3AsTCXOCtrl must be issued during init";
  const auto &tx = spi.transactions()[idx];
  ASSERT_EQ(tx.size(), 5u) << "opcode(1) + voltage(1) + 24-bit startup delay(3)";
  EXPECT_EQ(tx[1], TCXO_CODE_1_8V) << "the YAML voltage code is the chip code directly — no mapping on the SX1262 path";
}

TEST(RadioSX1262Init, TcxoVoltageByteMatchesLr1121ForSameYamlCode) {
  // Cross-driver: one TCXO_VOLTAGE_OPTIONS integer must reach the chip as the same voltage byte on
  // both paths. Both are now identity (the LR1121's historical `- 1` is gone).
  for (uint8_t code : {uint8_t{0x00}, TCXO_CODE_1_8V, uint8_t{0x07}}) {
    ScriptedSpi sx_spi;
    MockPin sx_rst, sx_dio1, sx_busy(false);
    TestableRadioSX1262 sx(&sx_spi, &sx_rst, &sx_dio1, &sx_busy, 0, code);
    ASSERT_TRUE(sx.init());
    int sx_idx = first_tx_with_opcode(sx_spi, SX1262_SET_DIO3_AS_TCXO_CTRL);
    ASSERT_GE(sx_idx, 0);
    const uint8_t sx_voltage_byte = sx_spi.transactions()[sx_idx][1];

    ScriptedSpi lr_spi;
    MockPin lr_rst, lr_irq, lr_busy(false);
    TestableRadioLR1121 lr(&lr_spi, &lr_rst, &lr_irq, &lr_busy, 17, code);
    lr_spi.queue_responses({0x00, 0x01, LR1121_DEVICE_TYPE, 0x02, 0x01});  // valid GetVersion
    ASSERT_TRUE(lr.init());
    int lr_idx = lr_spi.find_opcode(LR1121_CMD_SET_TCXO_MODE);
    ASSERT_GE(lr_idx, 0);
    const uint8_t lr_voltage_byte = lr_spi.transactions()[lr_idx][2];  // after the 2-byte opcode

    EXPECT_EQ(sx_voltage_byte, code) << "SX1262 must pass YAML code 0x" << std::hex << (int) code
                                     << " through unmapped";
    EXPECT_EQ(lr_voltage_byte, code) << "LR1121 must pass YAML code 0x" << std::hex << (int) code
                                     << " through unmapped";
    EXPECT_EQ(sx_voltage_byte, lr_voltage_byte) << "both drivers must agree on the chip voltage byte";
  }
}

// ============================================================================
// Item 2 / Item 5 — device errors are cleared between SetDIO3AsTCXOCtrl and CALIBRATE
// ============================================================================

TEST(RadioSX1262Init, ClearsDeviceErrorsBetweenTcxoSetupAndCalibrate) {
  ScriptedSpi spi;
  MockPin rst, dio1, busy(false);
  TestableRadioSX1262 radio(&spi, &rst, &dio1, &busy, 0, TCXO_CODE_1_8V);

  ASSERT_TRUE(radio.init());

  int tcxo_idx = first_tx_with_opcode(spi, SX1262_SET_DIO3_AS_TCXO_CTRL);
  int clear_idx = first_tx_with_opcode(spi, SX1262_CLEAR_DEVICE_ERRORS);
  int calibrate_idx = first_tx_with_opcode(spi, SX1262_CALIBRATE);

  ASSERT_GE(tcxo_idx, 0);
  ASSERT_GE(clear_idx, 0)
      << "the expected POR flags (XOSC_START_ERR/IMG_CALIB_ERR) must be cleared, not just warned about";
  ASSERT_GE(calibrate_idx, 0);
  EXPECT_LT(tcxo_idx, clear_idx) << "the clear belongs after SetDIO3AsTCXOCtrl";
  EXPECT_LT(clear_idx, calibrate_idx) << "and before CALIBRATE, so calibration runs on a clean error latch";
}

// ============================================================================
// Item 5 — happy path issues exactly one TCXO setup + one CALIBRATE, no extra log
// ============================================================================

TEST(RadioSX1262Init, HappyPathIssuesSingleTcxoSetupAndCalibrate) {
  // ScriptedSpi returns 0 for GetDeviceErrors, so XOSC_START_ERR reads clear after the first
  // attempt and the retry ladder breaks immediately — identical wire traffic to the old
  // single-shot bring-up.
  ScriptedSpi spi;
  MockPin rst, dio1, busy(false);
  TestableRadioSX1262 radio(&spi, &rst, &dio1, &busy, 0, TCXO_CODE_1_8V);

  ASSERT_TRUE(radio.init());

  EXPECT_EQ(count_tx_with_opcode(spi, SX1262_SET_DIO3_AS_TCXO_CTRL), 1) << "one attempt on the happy path";
  EXPECT_EQ(count_tx_with_opcode(spi, SX1262_CALIBRATE), 1) << "one all-blocks CALIBRATE on the happy path";

  int idx = first_tx_with_opcode(spi, SX1262_SET_DIO3_AS_TCXO_CTRL);
  ASSERT_GE(idx, 0);
  EXPECT_EQ(spi.transactions()[idx][1], TCXO_CODE_1_8V) << "voltage byte unchanged by the retry rework";
  // First attempt uses the 5 ms rung: 5000 us / 15.625 us = 320 ticks = 0x000140.
  EXPECT_EQ(spi.transactions()[idx][2], 0x00);
  EXPECT_EQ(spi.transactions()[idx][3], 0x01);
  EXPECT_EQ(spi.transactions()[idx][4], 0x40);
}

// ============================================================================
// Item 5 — the retry ladder escalates on a persistent XOSC_START_ERR
// ============================================================================

TEST(RadioSX1262Init, RetryLadderEscalatesWhenXoscStartErrPersists) {
  DeviceErrorSpi spi;
  spi.errors = SX1262_DEV_ERR_XOSC_START;
  spi.reads_to_fault = 100;  // every GetDeviceErrors read reports the TCXO as not started
  MockPin rst, dio1, busy(false);
  TestableRadioSX1262 radio(&spi, &rst, &dio1, &busy, 0, TCXO_CODE_1_8V);

  ASSERT_TRUE(radio.init()) << "a stuck TCXO must log and continue, never brick the component";
  EXPECT_FALSE(radio.is_failed());

  std::vector<uint32_t> ticks;
  for (const auto &tx : spi.transactions()) {
    if (!tx.empty() && tx[0] == SX1262_SET_DIO3_AS_TCXO_CTRL)
      ticks.push_back(tcxo_startup_ticks(tx));
  }
  ASSERT_EQ(ticks.size(), 3u) << "all three rungs are attempted before giving up";
  EXPECT_EQ(count_tx_with_opcode(spi, SX1262_CALIBRATE), 3) << "one CALIBRATE per rung";
  // 15.625 us/tick: 5 ms -> 320, 10 ms -> 640, 50 ms -> 3200. Strictly increasing.
  EXPECT_EQ(ticks[0], 320u);
  EXPECT_EQ(ticks[1], 640u);
  EXPECT_EQ(ticks[2], 3200u);
  EXPECT_LT(ticks[0], ticks[1]);
  EXPECT_LT(ticks[1], ticks[2]);
}

TEST(RadioSX1262Init, KeepsInitDeviceErrorsForDumpAfterTheyAreCleared) {
  // init() clears the chip's error register right after reading it, so dump_debug() can only
  // report what init() kept. The double zeroes its register on ClearDeviceErrors and raises a PLL
  // fault while calibrating (not an XOSC fault, so the TCXO retry ladder stops after one rung);
  // capturing after the clear instead of before it would leave this at zero.
  DeviceErrorSpi spi;
  spi.clear_zeroes_errors = true;
  spi.reads_to_fault = 100;
  spi.on_calibrate = [&] { spi.errors = SX1262_DEV_ERR_PLL_LOCK; };
  MockPin rst, dio1, busy(false);
  TestableRadioSX1262 radio(&spi, &rst, &dio1, &busy, 0, TCXO_CODE_1_8V);

  ASSERT_TRUE(radio.init());
  EXPECT_EQ(radio.init_device_errors_for_test(), SX1262_DEV_ERR_PLL_LOCK);
}

TEST(RadioSX1262Init, RetryLadderStopsAsSoonAsXoscStartErrClears) {
  DeviceErrorSpi spi;
  spi.errors = SX1262_DEV_ERR_XOSC_START;
  spi.reads_to_fault = 1;  // first attempt still faulted, second reads clean
  MockPin rst, dio1, busy(false);
  TestableRadioSX1262 radio(&spi, &rst, &dio1, &busy, 0, TCXO_CODE_1_8V);

  ASSERT_TRUE(radio.init());
  EXPECT_FALSE(radio.is_failed());
  EXPECT_EQ(count_tx_with_opcode(spi, SX1262_SET_DIO3_AS_TCXO_CTRL), 2)
      << "the ladder stops the moment XOSC_START_ERR reads clear — no needless third rung";
}

// ============================================================================
// Item 5 (review r3) — wait_busy_() budget is widened per rung and restored after
// ============================================================================
// The chip holds BUSY through the whole programmed startup window plus calibration before it can
// latch XOSC_START_ERR. If wait_busy_() kept its steady-state 10 ms budget, rung 3's 50 ms window
// would trip a BUSY timeout, latch failed_, and brick the component — the exact case the ladder
// exists to rescue. These pin the widen (per rung) and the restore semantics.

TEST(RadioSX1262Init, BusyTimeoutIsWidenedToEachRungDuringTcxoBringUp) {
  DeviceErrorSpi spi;
  spi.errors = SX1262_DEV_ERR_XOSC_START;
  spi.reads_to_fault = 100;  // force the full 3-rung escalation
  MockPin rst, dio1, busy(false);
  TestableRadioSX1262 radio(&spi, &rst, &dio1, &busy, 0, TCXO_CODE_1_8V);

  std::vector<uint32_t> budget_at_rung;
  spi.on_tcxo_write = [&] { budget_at_rung.push_back(radio.busy_timeout_ms_for_test()); };

  ASSERT_TRUE(radio.init());
  ASSERT_FALSE(radio.is_failed());

  // TCXO_BUSY_MARGIN_MS (25) over each rung's programmed startup window (5 / 10 / 50 ms).
  ASSERT_EQ(budget_at_rung.size(), 3u);
  EXPECT_EQ(budget_at_rung[0], 5u + 25u);
  EXPECT_EQ(budget_at_rung[1], 10u + 25u);
  EXPECT_EQ(budget_at_rung[2], 50u + 25u);
}

TEST(RadioSX1262Init, BusyTimeoutRestoredToDefaultAfterHappyBringUp) {
  ScriptedSpi spi;  // GetDeviceErrors reads 0 — rung 1 succeeds
  MockPin rst, dio1, busy(false);
  TestableRadioSX1262 radio(&spi, &rst, &dio1, &busy, 0, TCXO_CODE_1_8V);

  ASSERT_TRUE(radio.init());
  EXPECT_EQ(radio.busy_timeout_ms_for_test(), SX1262_BUSY_TIMEOUT_MS)
      << "a one-attempt bring-up must leave the steady-state BUSY budget in place";
}

TEST(RadioSX1262Init, BusyTimeoutKeepsRescuedRungCeilingAfterEscalation) {
  // A board that only starts on rung 2/3 re-pays that same startup window at configure_radio_()
  // step 4 (STDBY_XOSC). Restoring the 10 ms default here would then time out step 5 and brick a
  // chip the ladder just rescued, so the widened ceiling for the last rung is kept.
  DeviceErrorSpi spi;
  spi.errors = SX1262_DEV_ERR_XOSC_START;
  spi.reads_to_fault = 100;
  MockPin rst, dio1, busy(false);
  TestableRadioSX1262 radio(&spi, &rst, &dio1, &busy, 0, TCXO_CODE_1_8V);

  ASSERT_TRUE(radio.init());
  EXPECT_EQ(radio.busy_timeout_ms_for_test(), 50u + 25u)
      << "after escalating to the 50 ms rung the BUSY ceiling stays wide for the rest of init";
}

// End-to-end: a slow TCXO that only starts on rung 3, then holds BUSY again for ~40 polls when
// configure_radio_() step 4 re-enters STDBY_XOSC. Under the round-2 code (restore to the 10 ms
// default after the ladder) that step-4 wait_busy_() times out and latches failed_; the kept
// ceiling is what carries it through. Revert either the per-rung widen or the kept ceiling and
// this init() returns false.
TEST(RadioSX1262Init, KeptCeilingCarriesASlowTcxoThroughStandbyXosc) {
  DeviceErrorSpi spi;
  spi.errors = SX1262_DEV_ERR_XOSC_START;
  spi.reads_to_fault = 100;  // full 3-rung escalation
  MockPin rst, dio1;
  ArmableBusyPin busy;
  TestableRadioSX1262 radio(&spi, &rst, &dio1, &busy, 0, TCXO_CODE_1_8V);

  // Arm right after the 3rd (last) GetDeviceErrors read of the ladder — i.e. after that rung's
  // wait_busy_() calls have run on a low pin, and before configure_radio_() step 4's STDBY_XOSC.
  // 40 > the 10 ms default budget, < the 75 ms kept ceiling.
  spi.on_error_read = [&](int n) {
    if (n == 3)
      busy.arm(40);
  };

  ASSERT_TRUE(radio.init()) << "the kept BUSY ceiling must carry a rung-3-rescued TCXO through STDBY_XOSC";
  EXPECT_FALSE(radio.is_failed());
  EXPECT_EQ(count_tx_with_opcode(spi, SX1262_SET_DIO3_AS_TCXO_CTRL), 3);
}

// End-to-end companion to the white-box widen test: rung 3 itself holds BUSY for ~40 polls (past
// the 10 ms default, inside the 75 ms rung-3 budget) during its post-SetDIO3 clear/calibrate. Drop
// the per-rung widen and this wait_busy_() times out -> failed_ -> init() returns false.
TEST(RadioSX1262Init, WidenedRungBudgetCarriesASlowThirdRung) {
  DeviceErrorSpi spi;
  spi.errors = SX1262_DEV_ERR_XOSC_START;
  spi.reads_to_fault = 100;
  MockPin rst, dio1;
  ArmableBusyPin busy;
  TestableRadioSX1262 radio(&spi, &rst, &dio1, &busy, 0, TCXO_CODE_1_8V);

  int tcxo_writes = 0;
  spi.on_tcxo_write = [&] {
    if (++tcxo_writes == 3)
      busy.arm(40);  // consumed by rung 3's own clear-device-errors wait_busy_()
  };

  ASSERT_TRUE(radio.init()) << "rung 3's widened budget must absorb a slow post-SetDIO3 BUSY hold";
  EXPECT_FALSE(radio.is_failed());
  EXPECT_EQ(count_tx_with_opcode(spi, SX1262_SET_DIO3_AS_TCXO_CTRL), 3);
}

// ============================================================================
// Item 6 — tcxo_voltage: none skips all TCXO programming
// ============================================================================

TEST(RadioSX1262Init, BareCrystalSkipsTcxoSetupButStillCalibrates) {
  ScriptedSpi spi;
  MockPin rst, dio1, busy(false);
  TestableRadioSX1262 radio(&spi, &rst, &dio1, &busy, 0, TCXO_VOLTAGE_NONE);

  ASSERT_TRUE(radio.init());

  EXPECT_EQ(count_tx_with_opcode(spi, SX1262_SET_DIO3_AS_TCXO_CTRL), 0)
      << "a bare-crystal board must not drive DIO3 as a TCXO control";
  EXPECT_GE(first_tx_with_opcode(spi, SX1262_CALIBRATE), 0) << "calibration still runs, off the plain crystal";
  // Standby-XOSC is still entered after calibration (SET_STANDBY with param 0x01 appears at least
  // twice: the RC start and the XOSC switch).
  EXPECT_GE(count_tx_with_opcode(spi, SX1262_SET_STANDBY), 2);
}

// ============================================================================
// FEM antenna-port estimate (what the boot warning and the config dump report)
// ============================================================================

TEST(Sx1262FemEstimate, Kct8103lAtTheShippedBoardDefaultIsFourteenDbm) {
  // heltec-v4-3.yaml ships tx_power: 1; this is the estimate its FEM warning prints at boot. It is the
  // driver's own table lookup (gain uncertain by several dB), not a measurement.
  const FemTxEstimate estimate = sx1262_fem_tx_estimate(FemProfile::KCT8103L, 1);
  EXPECT_EQ(estimate.tx_power, 1);
  EXPECT_EQ(estimate.antenna_dbm, 14);
}

TEST(Sx1262FemEstimate, ClampsTxPowerToSetTxParamsRangeBeforeLookup) {
  for (FemProfile profile : {FemProfile::GC1109, FemProfile::KCT8103L, FemProfile::XY16P35}) {
    const FemTxEstimate over = sx1262_fem_tx_estimate(profile, 255);
    const FemTxEstimate top = sx1262_fem_tx_estimate(profile, 22);
    EXPECT_EQ(over.tx_power, 22) << "the reported setting is what is actually programmed";
    EXPECT_EQ(over.antenna_dbm, top.antenna_dbm);
  }
}

TEST(Sx1262FemEstimate, EstimateGrowsWithTxPower) {
  for (FemProfile profile : {FemProfile::GC1109, FemProfile::KCT8103L}) {
    EXPECT_LT(sx1262_fem_tx_estimate(profile, 0).antenna_dbm, sx1262_fem_tx_estimate(profile, 10).antenna_dbm);
    EXPECT_LT(sx1262_fem_tx_estimate(profile, 10).antenna_dbm, sx1262_fem_tx_estimate(profile, 21).antenna_dbm);
  }
}

// ============================================================================
// Item 4 — GetDeviceErrors bit → name decoder
// ============================================================================

TEST(Sx1262DeviceErrorDecoder, ZeroIsNone) {
  char buf[DEVICE_ERROR_STR_SIZE];
  sx1262_format_device_errors(0, buf, sizeof(buf));
  EXPECT_STREQ(buf, "none");
}

TEST(Sx1262DeviceErrorDecoder, SingleBitIsItsName) {
  char buf[DEVICE_ERROR_STR_SIZE];
  sx1262_format_device_errors(SX1262_DEV_ERR_XOSC_START, buf, sizeof(buf));
  EXPECT_STREQ(buf, "XOSC_START_ERR");
}

TEST(Sx1262DeviceErrorDecoder, MultipleBitsAreJoinedInTableOrder) {
  char buf[DEVICE_ERROR_STR_SIZE];
  sx1262_format_device_errors(SX1262_DEV_ERR_PLL_LOCK | SX1262_DEV_ERR_XOSC_START, buf, sizeof(buf));
  EXPECT_STREQ(buf, "XOSC_START_ERR|PLL_LOCK_ERR");
}

TEST(Sx1262DeviceErrorDecoder, UnmappedBitsShowAsUnknown) {
  char buf[DEVICE_ERROR_STR_SIZE];
  sx1262_format_device_errors(0x0080, buf, sizeof(buf));  // 0x0080 has no name in the datasheet
  EXPECT_STREQ(buf, "UNKNOWN_0x0080");
}

TEST(Sx1262DeviceErrorDecoder, KnownAndUnknownBitsCombine) {
  char buf[DEVICE_ERROR_STR_SIZE];
  sx1262_format_device_errors(SX1262_DEV_ERR_IMG_CALIB | 0x8000, buf, sizeof(buf));
  EXPECT_STREQ(buf, "IMG_CALIB_ERR|UNKNOWN_0x8000");
}

TEST(Sx1262DeviceErrorDecoder, EveryNamedBitAppears) {
  const uint16_t all = SX1262_DEV_ERR_RC64K_CALIB | SX1262_DEV_ERR_RC13M_CALIB | SX1262_DEV_ERR_PLL_CALIB |
                       SX1262_DEV_ERR_ADC_CALIB | SX1262_DEV_ERR_IMG_CALIB | SX1262_DEV_ERR_XOSC_START |
                       SX1262_DEV_ERR_PLL_LOCK | SX1262_DEV_ERR_PA_RAMP;
  char buf[DEVICE_ERROR_STR_SIZE];
  sx1262_format_device_errors(all, buf, sizeof(buf));
  const std::string s = buf;
  for (const char *name : {"RC64K_CALIB_ERR", "RC13M_CALIB_ERR", "PLL_CALIB_ERR", "ADC_CALIB_ERR", "IMG_CALIB_ERR",
                           "XOSC_START_ERR", "PLL_LOCK_ERR", "PA_RAMP_ERR"}) {
    EXPECT_NE(s.find(name), std::string::npos) << "missing " << name;
  }
  EXPECT_EQ(s.find("UNKNOWN"), std::string::npos) << "all eight bits are named — no UNKNOWN tail";
}

TEST(Sx1262DeviceErrorDecoder, TinyBufferStaysNulTerminatedWithoutOverflow) {
  char buf[8] = {'x', 'x', 'x', 'x', 'x', 'x', 'x', 'x'};
  sx1262_format_device_errors(SX1262_DEV_ERR_XOSC_START | SX1262_DEV_ERR_PLL_LOCK, buf, sizeof(buf));
  EXPECT_EQ(buf[sizeof(buf) - 1], '\0') << "must never write past the caller's buffer";
  EXPECT_LT(std::string(buf).size(), sizeof(buf));
}

// ============================================================================
// TX timeout: the chip state is read before standby, then the receiver runs again
// ============================================================================

TEST(Sx1262StatusDecoder, NamesTheChipModeAndCommandStatus) {
  // GetStatus: bits 6:4 chip mode, bits 3:1 command status.
  EXPECT_STREQ(sx1262_chip_mode_name(0x2 << 4), "STDBY_RC");
  EXPECT_STREQ(sx1262_chip_mode_name(0x3 << 4), "STDBY_XOSC");
  EXPECT_STREQ(sx1262_chip_mode_name(0x4 << 4), "FS");
  EXPECT_STREQ(sx1262_chip_mode_name(0x5 << 4), "RX");
  EXPECT_STREQ(sx1262_chip_mode_name((0x6 << 4) | (0x6 << 1)), "TX");
  EXPECT_STREQ(sx1262_chip_mode_name(0x0), "?");
  EXPECT_EQ(sx1262_command_status((0x6 << 4) | (0x6 << 1)), 6u);
  EXPECT_EQ(sx1262_command_status(0x2 << 4), 0u);
}

TEST(RadioSX1262Tx, TimeoutReadsChipStateBeforeStandbyThenReceivesAgain) {
  ScriptedSpi spi;
  MockPin rst, dio1, busy(false);
  TestableRadioSX1262 radio(&spi, &rst, &dio1, &busy, 0, TCXO_CODE_1_8V);
  ASSERT_TRUE(radio.init());

  const uint8_t frame[] = {0xC8, 0x00, 0xAA, 0xBB, 0xCC, 0xC0, 0xFF, 0xEE, 0x31};
  RadioTxConfig cfg;
  cfg.freq_hz = FREQ_CH2;
  cfg.preamble_len = SHORT_PREAMBLE;
  const size_t before_tx = spi.transactions().size();
  // The host harness never raises TxDone, so the send ends in the timeout branch.
  EXPECT_FALSE(radio.send_packet(frame, sizeof(frame), cfg).sent());

  // The order after SetTx: GetStatus, GetDeviceErrors, then SetStandby, so the log shows the state
  // the transmission left the chip in rather than the one standby puts it in.
  int set_tx = -1, status = -1, errors = -1, standby = -1, set_rx = -1;
  const auto &txs = spi.transactions();
  for (size_t i = before_tx; i < txs.size(); i++) {
    if (txs[i].empty())
      continue;
    const int idx = static_cast<int>(i);
    if (txs[i][0] == SX1262_SET_TX)
      set_tx = idx;
    else if (set_tx >= 0 && status < 0 && txs[i][0] == SX1262_GET_STATUS)
      status = idx;
    else if (status >= 0 && errors < 0 && txs[i][0] == SX1262_GET_DEVICE_ERRORS)
      errors = idx;
    else if (errors >= 0 && standby < 0 && txs[i][0] == SX1262_SET_STANDBY)
      standby = idx;
    else if (standby >= 0 && txs[i][0] == SX1262_SET_RX)
      set_rx = idx;
  }
  ASSERT_GE(set_tx, 0);
  EXPECT_GT(status, set_tx) << "GetStatus must follow the timed-out SetTx";
  EXPECT_GT(errors, status) << "GetDeviceErrors must follow GetStatus";
  EXPECT_GT(standby, errors) << "standby follows, after the chip state is read";
  EXPECT_GT(set_rx, standby) << "a failed send still ends with the receiver running (send_packet() contract)";
}

TEST(Sx1262StatusDecoder, OnlyStdbyRcCountsAsAReset) {
  EXPECT_TRUE(sx1262_chip_was_reset(0x2 << 4)) << "STDBY_RC: the driver never asks for it, a reset starts there";
  EXPECT_FALSE(sx1262_chip_was_reset(0x3 << 4)) << "STDBY_XOSC is the driver's own standby and TX fallback";
  EXPECT_FALSE(sx1262_chip_was_reset((0x6 << 4) | (0x6 << 1))) << "still in TX";
  EXPECT_FALSE(sx1262_chip_was_reset(0x00)) << "an unanswered read is not a reset";
}

namespace {
/// Index of the first transaction at or after @p from whose opcode is @p opcode, or -1.
int sx1262_find_from(const ScriptedSpi &spi, size_t from, uint8_t opcode) {
  const auto &txs = spi.transactions();
  for (size_t i = from; i < txs.size(); i++) {
    if (!txs[i].empty() && txs[i][0] == opcode)
      return static_cast<int>(i);
  }
  return -1;
}
}  // namespace

TEST(RadioSX1262Tx, TimeoutWithoutAResetDoesNotConfigureTheChipAgain) {
  ScriptedSpi spi;
  MockPin rst, dio1, busy(false);
  TestableRadioSX1262 radio(&spi, &rst, &dio1, &busy, 0, TCXO_CODE_1_8V);
  ASSERT_TRUE(radio.init());
  const uint8_t frame[] = {0xC8, 0x00, 0xAA, 0xBB, 0xCC, 0xC0, 0xFF, 0xEE, 0x31};
  RadioTxConfig cfg;
  cfg.preamble_len = SHORT_PREAMBLE;
  const size_t before_tx = spi.transactions().size();
  EXPECT_FALSE(radio.send_packet(frame, sizeof(frame), cfg).sent());

  const int set_tx = sx1262_find_from(spi, before_tx, SX1262_SET_TX);
  ASSERT_GE(set_tx, 0);
  EXPECT_LT(sx1262_find_from(spi, set_tx, SX1262_SET_PACKET_TYPE), 0) << "a chip that kept its settings is left alone";
}

TEST(RadioSX1262Tx, TimeoutAfterAChipResetConfiguresItAgainBeforeReceiving) {
  // A reset during the transmission (a supply dip, typically) wipes packet type, frequency, sync
  // word and TCXO control; SetRx alone would leave the board deaf until the next boot.
  ScriptedSpi spi;
  MockPin rst, dio1, busy(false);
  TestableRadioSX1262 radio(&spi, &rst, &dio1, &busy, 0, TCXO_CODE_1_8V);
  ASSERT_TRUE(radio.init());
  radio.force_chip_reset_verdict(true);
  const uint8_t frame[] = {0xC8, 0x00, 0xAA, 0xBB, 0xCC, 0xC0, 0xFF, 0xEE, 0x31};
  RadioTxConfig cfg;
  cfg.preamble_len = SHORT_PREAMBLE;
  const size_t before_tx = spi.transactions().size();
  EXPECT_FALSE(radio.send_packet(frame, sizeof(frame), cfg).sent());
  EXPECT_FALSE(radio.is_failed());

  const int set_tx = sx1262_find_from(spi, before_tx, SX1262_SET_TX);
  ASSERT_GE(set_tx, 0);
  const int standby = sx1262_find_from(spi, set_tx, SX1262_SET_STANDBY);
  ASSERT_GE(standby, 0);
  ASSERT_GE(spi.transactions()[standby].size(), 2u);
  EXPECT_EQ(spi.transactions()[standby][1], 0x00) << "the configuration starts from STDBY_RC; STDBY_XOSC needs the "
                                                     "TCXO control the reset wiped";
  const int packet_type = sx1262_find_from(spi, set_tx, SX1262_SET_PACKET_TYPE);
  EXPECT_GT(packet_type, set_tx) << "the chip is configured again";
  EXPECT_GT(sx1262_find_from(spi, packet_type, SX1262_SET_RX), packet_type) << "and receives afterwards";
}

// ============================================================================
// The one-way frame sizes (23 and 29 bytes) at the wake-up and at the start preamble
// ============================================================================

TEST(RadioSX1262Tx, SendsEachOneWayFrameSizeBehindTheWakeUpAndTheStartPreamble) {
  const std::vector<oneway_wire::WireFrame> frames = oneway_wire::frames();
  ASSERT_EQ(frames.size(), 2u);
  EXPECT_EQ(frames[0].bytes.size(), oneway_wire::EXECUTE_WIRE_LEN);
  EXPECT_EQ(frames[1].bytes.size(), oneway_wire::ADD_WIRE_LEN);

  for (const auto &frame : frames) {
    for (const bool wake : {true, false}) {
      ScriptedSpi spi;
      MockPin rst, dio1, busy(false);
      TestableRadioSX1262 radio(&spi, &rst, &dio1, &busy, 0, TCXO_CODE_1_8V);
      ASSERT_TRUE(radio.init());
      const uint16_t preamble = wake ? TEST_LONG_PREAMBLE_BYTES : radio.preamble_bytes_for_ms(START_PREAMBLE_MS);
      SCOPED_TRACE(oneway_wire::case_name(frame, preamble));
      RadioTxConfig cfg;
      cfg.freq_hz = FREQ_CH2;
      cfg.preamble_len = preamble;
      cfg.wake = wake ? TxWake::LONG : TxWake::SHORT;
      const uint8_t len = static_cast<uint8_t>(frame.bytes.size());
      const size_t before_tx = spi.transactions().size();

      (void) radio.send_packet(frame.bytes.data(), len, cfg);  // the host harness never raises TxDone

      const int params_idx = sx1262_find_from(spi, before_tx, SX1262_SET_PACKET_PARAMS);
      const int buffer_idx = sx1262_find_from(spi, before_tx, SX1262_WRITE_BUFFER);
      ASSERT_GE(params_idx, 0);
      ASSERT_GT(buffer_idx, params_idx) << "the packet parameters are set before the frame is loaded";
      const auto &params = spi.transactions()[params_idx];
      ASSERT_EQ(params.size(), 10u) << "opcode and nine parameter bytes";
      const uint16_t preamble_bits = static_cast<uint16_t>((params[1] << 8) | params[2]);
      EXPECT_EQ(preamble_bits, preamble * 8) << "the chip's preamble field counts bits";
      const uint8_t encoded_len = oneway_wire::expected_encoded_len(len);
      EXPECT_EQ(params[7], encoded_len) << "payload length: the frame and its CRC as 10-bit UART cells";
      EXPECT_EQ(spi.transactions()[buffer_idx].size(), 2u + encoded_len) << "opcode, offset, then the encoded frame";
      EXPECT_EQ(radio.tx_air_time_us(len, cfg), oneway_wire::expected_air_time_us(preamble, len, 8))
          << "eight bit periods per preamble byte";
    }
  }
}

// ============================================================================
// Bench test signals (RadioDriver::transmit_test_signal)
// ============================================================================

TEST(RadioSX1262TestSignal, ACarrierIsTunedThenSentThenTheRadioGoesBackToStandby) {
  ScriptedSpi spi;
  MockPin rst, dio1, busy(false);
  TestableRadioSX1262 radio(&spi, &rst, &dio1, &busy, 0, TCXO_CODE_1_8V);
  ASSERT_TRUE(radio.init());
  const size_t before = spi.transactions().size();

  ASSERT_TRUE(radio.transmit_test_signal(TestSignal::CARRIER, FREQ_CH2, 5));

  const auto &txs = spi.transactions();
  int frequency = -1, carrier = -1, last_standby = -1;
  for (size_t i = before; i < txs.size(); i++) {
    if (txs[i].empty())
      continue;
    if (txs[i][0] == SX1262_SET_RF_FREQUENCY && frequency < 0)
      frequency = static_cast<int>(i);
    if (txs[i][0] == SX1262_SET_TX_CONTINUOUS_WAVE)
      carrier = static_cast<int>(i);
    if (txs[i][0] == SX1262_SET_STANDBY)
      last_standby = static_cast<int>(i);
  }
  ASSERT_GE(carrier, 0) << "SetTxContinuousWave was not issued";
  EXPECT_LT(frequency, carrier) << "the carrier is tuned before it is switched on";
  EXPECT_GT(last_standby, carrier) << "the radio is put back into standby afterwards";
  EXPECT_EQ(txs[carrier].size(), 1u) << "the command takes no parameters";
  EXPECT_EQ(count_tx_with_opcode(spi, SX1262_SET_TX_INFINITE_PREAMBLE), 0);
}

TEST(RadioSX1262TestSignal, APreambleUsesTheInfinitePreambleCommandAndWaitsTheDuration) {
  ScriptedSpi spi;
  MockPin rst, dio1, busy(false);
  TestableRadioSX1262 radio(&spi, &rst, &dio1, &busy, 0, TCXO_CODE_1_8V);
  ASSERT_TRUE(radio.init());
  const uint32_t start = esphome::millis();

  ASSERT_TRUE(radio.transmit_test_signal(TestSignal::PREAMBLE, FREQ_CH3, 40));

  EXPECT_GE(esphome::millis() - start, 40u) << "the signal stays on air for the duration";
  EXPECT_EQ(count_tx_with_opcode(spi, SX1262_SET_TX_INFINITE_PREAMBLE), 1);
  EXPECT_EQ(count_tx_with_opcode(spi, SX1262_SET_TX_CONTINUOUS_WAVE), 0);
}

// A carrier leaves the chip sending every later frame as an unmodulated tone until the modulation settings are
// written again (measured on a V3), so each kind of signal must end with that write, after the last standby.
static void expect_modulation_written_after_test_signal(TestSignal signal, uint32_t freq_hz) {
  ScriptedSpi spi;
  MockPin rst, dio1, busy(false);
  TestableRadioSX1262 radio(&spi, &rst, &dio1, &busy, 0, TCXO_CODE_1_8V);
  ASSERT_TRUE(radio.init());
  const size_t before = spi.transactions().size();

  ASSERT_TRUE(radio.transmit_test_signal(signal, freq_hz, 5));

  const auto &txs = spi.transactions();
  int last_standby = -1, signal_cmd = -1, modulation = -1;
  for (size_t i = before; i < txs.size(); i++) {
    if (txs[i].empty())
      continue;
    if (txs[i][0] == SX1262_SET_TX_CONTINUOUS_WAVE || txs[i][0] == SX1262_SET_TX_INFINITE_PREAMBLE)
      signal_cmd = static_cast<int>(i);
    if (txs[i][0] == SX1262_SET_STANDBY)
      last_standby = static_cast<int>(i);
    if (txs[i][0] == SX1262_SET_MODULATION_PARAMS)
      modulation = static_cast<int>(i);
  }
  ASSERT_GE(signal_cmd, 0);
  EXPECT_GT(modulation, last_standby) << "the modulation settings are written after the chip is back in standby";
  EXPECT_GT(last_standby, signal_cmd);
}

TEST(RadioSX1262TestSignal, ACarrierIsFollowedByTheModulationSettings) {
  expect_modulation_written_after_test_signal(TestSignal::CARRIER, FREQ_CH2);
}

TEST(RadioSX1262TestSignal, APreambleIsFollowedByTheModulationSettings) {
  expect_modulation_written_after_test_signal(TestSignal::PREAMBLE, FREQ_CH3);
}

TEST(RadioSX1262TestSignal, AFailedRadioSendsNothing) {
  ScriptedSpi spi;
  MockPin rst, dio1, busy(false);
  TestableRadioSX1262 radio(&spi, &rst, &dio1, &busy, 0, TCXO_CODE_1_8V);
  radio.fail_for_test("test");
  const size_t before = spi.transactions().size();
  EXPECT_FALSE(radio.transmit_test_signal(TestSignal::CARRIER, FREQ_CH2, 1));
  EXPECT_EQ(spi.transactions().size(), before);
}
