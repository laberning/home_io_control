#include "radio_lr1121.h"
#include "radio_interface.h"

#include "esphome/core/application.h"

#include "test_helpers.h"
#include "stubs/radio_test_common.h"
#include "stubs/scripted_spi.h"
#include "stubs/soft_phy_test_driver.h"
#include "oneway_wire_frames.h"
#include "support/log_capture.h"

#include <gtest/gtest.h>
#include <string>
#include <vector>

using namespace esphome::home_io_control;

// ============================================================================
// Testable subclass of RadioLR1121
// ============================================================================
//
// The scriptable test double is shared with the SX1262 suite — see
// tests/stubs/soft_phy_test_driver.h. LR1121 adds one chip-specific hook (exercising the real
// GetStatus SPI transaction), so it subclasses the template rather than aliasing it.
class TestableRadioLR1121 : public test::TestableSoftPhy<RadioLR1121> {
 public:
  using test::TestableSoftPhy<RadioLR1121>::TestableSoftPhy;

  // Bypass the read_irq_status_raw() override to exercise the real GetStatus SPI
  // transaction/parsing against a ScriptedSpi.
  uint32_t call_real_read_irq_status_raw() { return RadioLR1121::read_irq_status_raw(); }
};

namespace {

// TCXO_VOLTAGE_OPTIONS code for "3_3V" (components/home_io_control/hub_validators.py) — the top of the
// 0-based voltage enum, passed through to the chip's SetTcxoMode unmapped.
constexpr uint8_t TCXO_YAML_CODE_3_3V = 0x07;

// Queue a GetVersion response that reports a real LR1121 (device type 0x03) so init()
// proceeds past the identity check. Response layout: [stat1, hw, device_type, fw_major,
// fw_minor] — cross-checked against RadioLib's LR11x0::getVersion() (device type is the
// second data byte, not the first).
void queue_valid_version_response(ScriptedSpi &spi) {
  spi.queue_responses({0x00, 0x01, LR1121_DEVICE_TYPE, 0x02, 0x01});
}

// Append the protocol CRC to `frame` and UART-encode the result — the exact on-air transform
// RadioLR1121::send_packet() performs. Shared by every test that needs a reference "what
// should have been written to the TX buffer / received in the RX buffer" byte sequence.
uint8_t encode_frame_with_crc(const uint8_t *frame, uint8_t frame_len, uint8_t *encoded, uint8_t encoded_max_len) {
  uint16_t const crc = crc_ccitt(frame, frame_len);
  // FRAME_MAX_WIRE_SIZE (not FRAME_MAX_SIZE + 2) to mirror SoftPhyDriverBase::send_packet()'s own
  // buffer exactly — it holds a MAC-trailer-bearing frame's CRC too, see IoFrame::has_mac.
  uint8_t frame_with_crc[FRAME_MAX_WIRE_SIZE];
  memcpy(frame_with_crc, frame, frame_len);
  frame_with_crc[frame_len] = crc & 0xFF;
  frame_with_crc[frame_len + 1] = (crc >> 8) & 0xFF;
  return uart_encode_packet(frame_with_crc, static_cast<uint8_t>(frame_len + 2), encoded, encoded_max_len);
}

}  // namespace

// ============================================================================
// SPI transport / identity tests (Step 2)
// ============================================================================

TEST(RadioLR1121, StatesItsMeasuredCostAroundATransmit) {
  ScriptedSpi spi;
  MockPin rst, irq, busy(false);
  TestableRadioLR1121 radio(&spi, &rst, &irq, &busy, 17, TCXO_YAML_CODE_3_3V);
  EXPECT_EQ(radio.channel_check_ms(), 14u);
  EXPECT_EQ(radio.tx_setup_ms(), 7u);
}

TEST(RadioLR1121, GetVersionTransactionBytes) {
  ScriptedSpi spi;
  MockPin rst, irq, busy(false);
  TestableRadioLR1121 radio(&spi, &rst, &irq, &busy, 17, TCXO_YAML_CODE_3_3V);

  // No response queued -> device type reads back as 0x00, init() must fail cleanly.
  bool ok = radio.init();
  EXPECT_FALSE(ok) << "init() must fail when the reported device type does not match LR1121";
  EXPECT_TRUE(radio.is_failed());
  ASSERT_NE(radio.failure_reason(), nullptr) << "the hub prints this from dump_config, so it must be recorded";
  EXPECT_NE(std::string(radio.failure_reason()).find("LR1121"), std::string::npos);

  // The very first transaction must be the GetVersion opcode (0x0101), no parameters.
  ASSERT_FALSE(spi.transactions().empty());
  const auto &first = spi.transactions()[0];
  ASSERT_EQ(first.size(), 2u) << "GetVersion takes no request parameters";
  EXPECT_EQ(first[0], 0x01) << "opcode MSB";
  EXPECT_EQ(first[1], 0x01) << "opcode LSB";
}

TEST(RadioLR1121, ReadIrqStatusRawParsesGetStatusResponse) {
  // GetStatus wire response is [Stat1, Stat2, IRQ_b3, IRQ_b2, IRQ_b1, IRQ_b0] (cross-checked
  // against RadioLib's LRxxxx::getIrqStatus()). read_command_ consumes Stat1 separately, so
  // this queues Stat1 + Stat2 + the 4 IRQ bytes and checks the word is reassembled correctly.
  // Every other test in this file exercises the overridden read_irq_status_raw(), so this is the
  // only one that actually verifies the real GetStatus response parsing.
  ScriptedSpi spi;
  MockPin rst, irq, busy(false);
  TestableRadioLR1121 radio(&spi, &rst, &irq, &busy, 0, 0x07);

  uint32_t const expected = LR1121_IRQ_RX_DONE | LR1121_IRQ_TIMEOUT;
  spi.queue_responses({0x00, 0x00, (uint8_t) (expected >> 24), (uint8_t) (expected >> 16), (uint8_t) (expected >> 8),
                       (uint8_t) expected});

  EXPECT_EQ(radio.call_real_read_irq_status_raw(), expected);
}

#ifdef IOHOME_FRAME_LOG
// Under -DIOHOME_FRAME_LOG every command's status byte is also logged, whether the chip accepted the command or not;
// this file then runs in the sanitized frame-log binary.
TEST(RadioLR1121FrameLog, EveryCommandLogsItsOpcodeAndStatusByteAtVerboseLevel) {
  ScriptedSpi spi;
  MockPin rst, irq, busy(false);
  TestableRadioLR1121 radio(&spi, &rst, &irq, &busy, 0, 0x07);
  spi.queue_responses({0x04, 0x00, 0x00, 0x00, 0x00, 0x00});  // Stat1 0x04: bits [3:1] = 2, command accepted
  test::LogCapture log(true);

  (void) radio.call_real_read_irq_status_raw();

  ASSERT_EQ(log.lines().size(), 1u) << "an accepted command logs its status line and no rejection";
  EXPECT_EQ(log.lines()[0].level, 'V');
  EXPECT_EQ(log.lines()[0].text, "cmd 0x0100 stat1=0x04");
}

TEST(RadioLR1121FrameLog, ARejectedCommandIsWarnedAboutAndLoggedWithItsStatusByte) {
  ScriptedSpi spi;
  MockPin rst, irq, busy(false);
  TestableRadioLR1121 radio(&spi, &rst, &irq, &busy, 0, 0x07);
  spi.queue_responses({0x00, 0x00, 0x00, 0x00, 0x00, 0x00});  // Stat1 0x00: CMD_FAIL
  test::LogCapture log(true);

  (void) radio.call_real_read_irq_status_raw();

  ASSERT_EQ(log.lines().size(), 2u);
  EXPECT_EQ(log.lines()[0].level, 'W');
  EXPECT_EQ(log.lines()[0].text, "cmd 0x0100 rejected: stat1=0x00 (CMD_FAIL)");
  EXPECT_EQ(log.lines()[1].level, 'V');
  EXPECT_EQ(log.lines()[1].text, "cmd 0x0100 stat1=0x00");
}
#endif  // IOHOME_FRAME_LOG

// ScriptedSpi that models the chip's error register just enough to test init-time capture: a
// Calibrate command raises `errors_after_calibrate` (a fault found while calibrating), ClearErrors
// zeroes the register, and the GetErrors *response* transaction (the one after the opcode write)
// reports whatever the register holds. Every other transaction is left to the base class's queue.
class ErrorRegisterSpi : public ScriptedSpi {
 public:
  uint16_t errors_after_calibrate{0};

  void spi_enable() override {
    ScriptedSpi::spi_enable();
    idx_ = 0;
    first_ = 0;
    responding_ = pending_response_;
    pending_response_ = false;
  }
  // The command phase is spi_write() (MOSI only), so the opcode is spotted there.
  void spi_write(uint8_t data) override {
    ScriptedSpi::spi_write(data);
    if (idx_ == 0) {
      first_ = data;
    } else if (idx_ == 1 && first_ == 0x01) {
      switch (data) {
        case 0x0D:  // GetErrors 0x010D
          opcode_seen_ = true;
          break;
        case 0x0E:  // ClearErrors 0x010E
          register_ = 0;
          break;
        case 0x0F:  // Calibrate 0x010F
          register_ = errors_after_calibrate;
          break;
        default:
          break;
      }
    }
    idx_++;
  }
  uint8_t spi_read() override {
    const uint8_t recorded = ScriptedSpi::spi_read();
    const int i = idx_++;
    if (!responding_)
      return recorded;
    if (i == 1)
      return static_cast<uint8_t>(register_ >> 8);  // response layout: Stat1, MSB, LSB
    return i == 2 ? static_cast<uint8_t>(register_ & 0xFF) : 0;
  }
  void spi_disable() override {
    ScriptedSpi::spi_disable();
    pending_response_ = opcode_seen_;
    opcode_seen_ = false;
  }

 private:
  uint16_t register_{0};
  int idx_{0};
  uint8_t first_{0};
  bool opcode_seen_{false};
  bool pending_response_{false};
  bool responding_{false};
};

TEST(RadioLR1121, KeepsInitDeviceErrorsForDumpAfterTheyAreCleared) {
  // configure_radio_() clears the chip's error register as its last step, so dump_debug() can only
  // report what init() kept. The double zeroes its register on ClearErrors, so capturing after the
  // clear (instead of before it) would leave this at zero.
  ErrorRegisterSpi spi;
  spi.errors_after_calibrate = LR1121_ERR_HF_XOSC_START | LR1121_ERR_PLL_LOCK;
  MockPin rst, irq, busy(false);
  TestableRadioLR1121 radio(&spi, &rst, &irq, &busy, 17, TCXO_YAML_CODE_3_3V);
  queue_valid_version_response(spi);

  ASSERT_TRUE(radio.init());
  EXPECT_EQ(radio.init_device_errors_for_test(), LR1121_ERR_HF_XOSC_START | LR1121_ERR_PLL_LOCK);
}

// ============================================================================
// GetErrors bit → name decoder
// ============================================================================

TEST(RadioLR1121ErrorDecoder, ZeroIsNone) {
  char buf[DEVICE_ERROR_STR_SIZE];
  lr1121_format_device_errors(0, buf, sizeof(buf));
  EXPECT_STREQ(buf, "none");
}

TEST(RadioLR1121ErrorDecoder, MultipleBitsAreJoinedInTableOrder) {
  char buf[DEVICE_ERROR_STR_SIZE];
  lr1121_format_device_errors(LR1121_ERR_PLL_LOCK | LR1121_ERR_HF_XOSC_START, buf, sizeof(buf));
  EXPECT_STREQ(buf, "HF_XOSC_START_ERR|PLL_LOCK_ERR");
}

TEST(RadioLR1121ErrorDecoder, UnmappedBitsShowAsUnknown) {
  char buf[DEVICE_ERROR_STR_SIZE];
  lr1121_format_device_errors(LR1121_ERR_IMG_CALIB | 0x0100, buf, sizeof(buf));
  EXPECT_STREQ(buf, "IMG_CALIB_ERR|UNKNOWN_0x0100");
}

TEST(RadioLR1121ErrorDecoder, EveryNamedBitFitsTheDocumentedBuffer) {
  const uint16_t all = LR1121_ERR_LF_RC_CALIB | LR1121_ERR_HF_RC_CALIB | LR1121_ERR_ADC_CALIB | LR1121_ERR_PLL_CALIB |
                       LR1121_ERR_IMG_CALIB | LR1121_ERR_HF_XOSC_START | LR1121_ERR_LF_XOSC_START | LR1121_ERR_PLL_LOCK;
  char buf[DEVICE_ERROR_STR_SIZE];
  lr1121_format_device_errors(static_cast<uint16_t>(all | 0x8000), buf, sizeof(buf));
  for (const char *name : {"LF_RC_CALIB_ERR", "HF_RC_CALIB_ERR", "ADC_CALIB_ERR", "PLL_CALIB_ERR", "IMG_CALIB_ERR",
                           "HF_XOSC_START_ERR", "LF_XOSC_START_ERR", "PLL_LOCK_ERR", "UNKNOWN_0x8000"}) {
    EXPECT_NE(std::string(buf).find(name), std::string::npos) << name << " missing from: " << buf;
  }
}

TEST(RadioLR1121, InitSucceedsOnCorrectDeviceType) {
  ScriptedSpi spi;
  MockPin rst, irq, busy(false);
  TestableRadioLR1121 radio(&spi, &rst, &irq, &busy, 17, TCXO_YAML_CODE_3_3V);
  queue_valid_version_response(spi);

  bool ok = radio.init();
  EXPECT_TRUE(ok) << "init() should succeed when GetVersion reports device type 0x03 (LR1121)";
  EXPECT_FALSE(radio.is_failed());
}

// ============================================================================
// Firmware-version staleness check — lr1121_firmware_is_outdated() (pure, no I/O)
// ============================================================================

TEST(RadioLR1121, FirmwareOlderMajorIsOutdated) {
  EXPECT_TRUE(lr1121_firmware_is_outdated(LR1121_KNOWN_LATEST_FW_MAJOR - 1, 0xFF))
      << "an older major version is outdated regardless of the minor byte";
}

TEST(RadioLR1121, FirmwareSameMajorOlderMinorIsOutdated) {
  ASSERT_GT(LR1121_KNOWN_LATEST_FW_MINOR, 0) << "precondition: test needs room to go one minor version older";
  EXPECT_TRUE(lr1121_firmware_is_outdated(LR1121_KNOWN_LATEST_FW_MAJOR, LR1121_KNOWN_LATEST_FW_MINOR - 1));
}

TEST(RadioLR1121, EveryReleaseBeforeTheSecurityReleaseIsOutdated) {
  // The boot log's "newer firmware available" line: 1.5 fixes CVE-2026-6232, so a chip on 1.4 (the
  // latest before it) or on the factory 1.1 is told, and one on 1.5 is not.
  EXPECT_TRUE(lr1121_firmware_is_outdated(0x01, 0x04));
  EXPECT_TRUE(lr1121_firmware_is_outdated(0x01, 0x01));
  EXPECT_FALSE(lr1121_firmware_is_outdated(0x01, 0x05));
}

TEST(RadioLR1121, FirmwareExactlyLatestIsNotOutdated) {
  EXPECT_FALSE(lr1121_firmware_is_outdated(LR1121_KNOWN_LATEST_FW_MAJOR, LR1121_KNOWN_LATEST_FW_MINOR));
}

TEST(RadioLR1121, FirmwareNewerMinorIsNotOutdated) {
  EXPECT_FALSE(lr1121_firmware_is_outdated(LR1121_KNOWN_LATEST_FW_MAJOR, LR1121_KNOWN_LATEST_FW_MINOR + 1))
      << "a version newer than what this file knows about must never be flagged outdated";
}

TEST(RadioLR1121, FirmwareNewerMajorIsNotOutdated) {
  EXPECT_FALSE(lr1121_firmware_is_outdated(LR1121_KNOWN_LATEST_FW_MAJOR + 1, 0x00))
      << "a future major version must never be flagged outdated even with minor=0";
}

TEST(RadioLR1121, TcxoCommandEncodesYamlVoltageCode) {
  ScriptedSpi spi;
  MockPin rst, irq, busy(false);
  TestableRadioLR1121 radio(&spi, &rst, &irq, &busy, 17, TCXO_YAML_CODE_3_3V);
  queue_valid_version_response(spi);

  ASSERT_TRUE(radio.init());

  int idx = spi.find_opcode(LR1121_CMD_SET_TCXO_MODE);
  ASSERT_GE(idx, 0) << "SetTcxoMode must be issued during init";
  const auto &tx = spi.transactions()[idx];
  ASSERT_EQ(tx.size(), 6u) << "opcode(2) + voltage code(1) + startup delay(3)";
  // The YAML TCXO_VOLTAGE_OPTIONS enum is 0-based and identical to the LR1121's own SetTcxoMode
  // voltage code (and the SX1262's), so it passes straight through with no mapping (see
  // radio_lr1121.cpp configure_radio_()).
  EXPECT_EQ(tx[2], TCXO_YAML_CODE_3_3V) << "TCXO voltage code must reach the chip unmapped";
}

TEST(RadioLR1121, PaConfigSelectsHpPathAt17dBm) {
  // The default tx_power=17: HP path (paSel=1, regPaSupply=1/VBAT, paHpSel=0x07), power passed
  // through unclamped (HP covers -9..22dBm).
  ScriptedSpi spi;
  MockPin rst, irq, busy(false);
  TestableRadioLR1121 radio(&spi, &rst, &irq, &busy, 17, TCXO_YAML_CODE_3_3V);
  queue_valid_version_response(spi);

  ASSERT_TRUE(radio.init());

  int pa_idx = spi.find_opcode(LR1121_CMD_SET_PA_CONFIG);
  ASSERT_GE(pa_idx, 0);
  const auto &pa_tx = spi.transactions()[pa_idx];
  ASSERT_EQ(pa_tx.size(), 6u) << "opcode(2) + paSel + regPaSupply + paDutyCycle + paHpSel";
  EXPECT_EQ(pa_tx[2], 0x01) << "paSel must select HP for 17dBm";
  EXPECT_EQ(pa_tx[3], 0x01) << "regPaSupply must be VBAT (HP) for 17dBm";
  EXPECT_EQ(pa_tx[5], 0x07) << "paHpSel";

  int tx_params_idx = spi.find_opcode(LR1121_CMD_SET_TX_PARAMS);
  ASSERT_GE(tx_params_idx, 0);
  const auto &tx_params_tx = spi.transactions()[tx_params_idx];
  ASSERT_EQ(tx_params_tx.size(), 4u) << "opcode(2) + power + ramp";
  EXPECT_EQ((int8_t) tx_params_tx[2], 17) << "17dBm is within HP's range, so it must pass through unclamped";
}

/// Asserts that `tx_power` reaches the chip through the HP PA, unclamped.
static void expect_hp_path_with_power(int tx_power) {
  ScriptedSpi spi;
  MockPin rst, irq, busy(false);
  TestableRadioLR1121 radio(&spi, &rst, &irq, &busy, tx_power, TCXO_YAML_CODE_3_3V);
  queue_valid_version_response(spi);

  ASSERT_TRUE(radio.init());

  int pa_idx = spi.find_opcode(LR1121_CMD_SET_PA_CONFIG);
  ASSERT_GE(pa_idx, 0);
  const auto &pa_tx = spi.transactions()[pa_idx];
  EXPECT_EQ(pa_tx[2], 0x01) << "paSel must stay HP at " << tx_power << "dBm";
  EXPECT_EQ(pa_tx[3], 0x01) << "regPaSupply must stay VBAT at " << tx_power << "dBm";

  int tx_params_idx = spi.find_opcode(LR1121_CMD_SET_TX_PARAMS);
  ASSERT_GE(tx_params_idx, 0);
  const auto &tx_params_tx = spi.transactions()[tx_params_idx];
  EXPECT_EQ((int8_t) tx_params_tx[2], tx_power) << "within HP's -9..22dBm, so it must pass through unclamped";
}

TEST(RadioLR1121, PaConfigKeepsHpPathAtLowPower) {
  // On the T3-S3 the LP PA puts nothing on the air (tx_power 10 was silent to an SX1276 and an
  // SDR, 17 was clean), so a low setting must still go through HP rather than switch to LP.
  expect_hp_path_with_power(14);
  expect_hp_path_with_power(10);
}

TEST(RadioLR1121, PaConfigKeepsHpPathAtSchemaMinimum) {
  // The YAML schema's floor (tx_power 0) is inside HP's range too.
  expect_hp_path_with_power(0);
}

TEST(RadioLR1121, PaConfigClampsPowerAboveHpMaximum) {
  // A configured tx_power above HP's 22dBm ceiling (schema allows up to 22 per __init__.py, but
  // guard the driver's own clamp independent of that) must be clamped, not passed through raw.
  ScriptedSpi spi;
  MockPin rst, irq, busy(false);
  TestableRadioLR1121 radio(&spi, &rst, &irq, &busy, 22, TCXO_YAML_CODE_3_3V);
  queue_valid_version_response(spi);

  ASSERT_TRUE(radio.init());

  int tx_params_idx = spi.find_opcode(LR1121_CMD_SET_TX_PARAMS);
  ASSERT_GE(tx_params_idx, 0);
  const auto &tx_params_tx = spi.transactions()[tx_params_idx];
  EXPECT_EQ((int8_t) tx_params_tx[2], 22) << "22dBm is exactly HP's ceiling";
}

TEST(RadioLR1121, InitSequenceOrder) {
  ScriptedSpi spi;
  MockPin rst, irq, busy(false);
  TestableRadioLR1121 radio(&spi, &rst, &irq, &busy, 17, TCXO_YAML_CODE_3_3V);
  queue_valid_version_response(spi);

  ASSERT_TRUE(radio.init());

  int tcxo_idx = spi.find_opcode(LR1121_CMD_SET_TCXO_MODE);
  int clear_errors_idx = spi.find_opcode(LR1121_CMD_CLEAR_ERRORS);
  int calibrate_idx = spi.find_opcode(LR1121_CMD_CALIBRATE);
  int rfswitch_idx = spi.find_opcode(LR1121_CMD_SET_DIO_AS_RF_SWITCH);
  int set_rx_idx = spi.find_opcode(LR1121_CMD_SET_RX);

  ASSERT_GE(tcxo_idx, 0);
  ASSERT_GE(clear_errors_idx, 0);
  ASSERT_GE(calibrate_idx, 0);
  ASSERT_GE(rfswitch_idx, 0);
  ASSERT_GE(set_rx_idx, 0);

  EXPECT_LT(tcxo_idx, clear_errors_idx) << "Errors must be cleared after TCXO is configured";
  EXPECT_LT(clear_errors_idx, calibrate_idx) << "Calibrate must run after errors are cleared";
  EXPECT_LT(rfswitch_idx, set_rx_idx) << "RF-switch config must precede entering RX";
}

TEST(RadioLR1121, InitAppliesImageCalibrationAfterCalibrate) {
  // Calibrate(0x3F) calibrates the IMG block at the chip's default band, not ours; a banded
  // CalibImage must follow it.
  ScriptedSpi spi;
  MockPin rst, irq, busy(false);
  TestableRadioLR1121 radio(&spi, &rst, &irq, &busy, 17, TCXO_YAML_CODE_3_3V);
  queue_valid_version_response(spi);

  ASSERT_TRUE(radio.init());

  int calibrate_idx = spi.find_opcode(LR1121_CMD_CALIBRATE);
  int calibrate_image_idx = spi.find_opcode(LR1121_CMD_CALIBRATE_IMAGE);
  ASSERT_GE(calibrate_idx, 0);
  ASSERT_GE(calibrate_image_idx, 0);
  EXPECT_LT(calibrate_idx, calibrate_image_idx) << "CalibImage must follow the all-blocks Calibrate";

  const auto &tx = spi.transactions()[calibrate_image_idx];
  ASSERT_EQ(tx.size(), 4u) << "opcode(2) + freq1(1) + freq2(1)";
  EXPECT_EQ(tx[2], LR1121_IMAGE_CAL_FREQ1);
  EXPECT_EQ(tx[3], LR1121_IMAGE_CAL_FREQ2);
}

TEST(RadioLR1121, InitAppliesGfskWorkaroundAfterModulationParams) {
  // The GFSK workaround register trio must be written after every modulation-params write.
  ScriptedSpi spi;
  MockPin rst, irq, busy(false);
  TestableRadioLR1121 radio(&spi, &rst, &irq, &busy, 17, TCXO_YAML_CODE_3_3V);
  queue_valid_version_response(spi);

  ASSERT_TRUE(radio.init());

  int mod_params_idx = spi.find_opcode(LR1121_CMD_SET_MODULATION_PARAMS);
  ASSERT_GE(mod_params_idx, 0);

  int found = 0;
  for (size_t i = static_cast<size_t>(mod_params_idx) + 1; i < spi.transactions().size(); i++) {
    const auto &tx = spi.transactions()[i];
    if (tx.size() >= 2 && tx[0] == (uint8_t) (LR1121_CMD_WRITE_REG_MEM_MASK32 >> 8) &&
        tx[1] == (uint8_t) LR1121_CMD_WRITE_REG_MEM_MASK32) {
      found++;
      if (found > 3)
        break;
    } else if (found > 0) {
      break;  // workaround writes must be contiguous, immediately after modulation params
    }
  }
  EXPECT_EQ(found, 3) << "expected exactly 3 WriteRegMemMask32 calls immediately after SetModulationParams";
}

TEST(RadioLR1121, SetModeRxAppliesHighAcpWorkaroundFirst) {
  // The high-ACP TX-quality workaround must be written immediately before every SetRx.
  ScriptedSpi spi;
  MockPin rst, irq, busy(false);
  TestableRadioLR1121 radio(&spi, &rst, &irq, &busy, 17, TCXO_YAML_CODE_3_3V);

  radio.set_mode_rx();

  ASSERT_EQ(spi.transactions().size(), 2u) << "expected exactly [WriteRegMemMask32, SetRx]";
  const auto &workaround_tx = spi.transactions()[0];
  const auto &set_rx_tx = spi.transactions()[1];
  ASSERT_GE(workaround_tx.size(), 2u);
  EXPECT_EQ(workaround_tx[0], (uint8_t) (LR1121_CMD_WRITE_REG_MEM_MASK32 >> 8));
  EXPECT_EQ(workaround_tx[1], (uint8_t) LR1121_CMD_WRITE_REG_MEM_MASK32);
  ASSERT_GE(set_rx_tx.size(), 2u);
  EXPECT_EQ(set_rx_tx[0], (uint8_t) (LR1121_CMD_SET_RX >> 8));
  EXPECT_EQ(set_rx_tx[1], (uint8_t) LR1121_CMD_SET_RX);

  ASSERT_EQ(workaround_tx.size(), 14u) << "opcode(2) + addr(4) + mask(4) + value(4)";
  uint32_t const addr = (static_cast<uint32_t>(workaround_tx[2]) << 24) |
                        (static_cast<uint32_t>(workaround_tx[3]) << 16) |
                        (static_cast<uint32_t>(workaround_tx[4]) << 8) | static_cast<uint32_t>(workaround_tx[5]);
  EXPECT_EQ(addr, LR1121_REG_HIGH_ACP_WORKAROUND_ADDR);
}

TEST(RadioLR1121, ChangeFrequencyWritesPlainHzBytes) {
  for (uint32_t freq : {FREQ_CH1, FREQ_CH2, FREQ_CH3}) {
    ScriptedSpi spi;
    MockPin rst, irq, busy(false);
    TestableRadioLR1121 radio(&spi, &rst, &irq, &busy, 17, TCXO_YAML_CODE_3_3V);

    radio.change_frequency(freq);
    int idx = spi.find_opcode(LR1121_CMD_SET_RF_FREQUENCY);
    ASSERT_GE(idx, 0);
    const auto &tx = spi.transactions()[idx];
    ASSERT_EQ(tx.size(), 6u) << "opcode(2) + frequency(4)";
    uint32_t encoded = (static_cast<uint32_t>(tx[2]) << 24) | (static_cast<uint32_t>(tx[3]) << 16) |
                       (static_cast<uint32_t>(tx[4]) << 8) | static_cast<uint32_t>(tx[5]);
    EXPECT_EQ(encoded, freq) << "SetRfFrequency must carry the plain Hz value, no PLL-step conversion";
  }
}

// ============================================================================
// wait_for_packet tests (Step 3) — mirrors radio_sx1262_rx_test.cpp over the wider IRQ word.
// ============================================================================

TEST(RadioLR1121, ChipNameIsLr1121) {
  ScriptedSpi spi;
  MockPin rst, irq, busy(false);
  TestableRadioLR1121 radio(&spi, &rst, &irq, &busy, 0, 0x07);
  EXPECT_STREQ(radio.chip_name(), "lr1121");
}

// ============================================================================
// check_for_packet (non-blocking RX) branch coverage
// ============================================================================

TEST(RadioLR1121, CheckForPacketReturnsFalseWhenDioNotFired) {
  ScriptedSpi spi;
  MockPin rst, irq, busy(false);
  TestableRadioLR1121 radio(&spi, &rst, &irq, &busy, 0, 0x07);
  // is_dio_fired() defaults to false; check_for_packet must bail out before touching SPI.

  RadioRxPacket packet{};
  EXPECT_FALSE(radio.check_for_packet(packet));
  EXPECT_TRUE(spi.transactions().empty()) << "no SPI transaction should occur when DIO never fired";
}

// Test double whose early_rx_read_offset() stays negative, unlike RadioLR1121's own
// LR1121_RX_BUFFER_BASE default — a stand-in for a chip that must not be read before RX_DONE, so
// CheckForPacketSyncWithoutRxDoneClearsIrqAndReturnsFalse below exercises the RX_DONE-only branch
// regardless of the shared idle-path budget/host-clock trap — see that test's comment.
class LegacyRxTestableRadioLR1121 : public TestableRadioLR1121 {
 public:
  using TestableRadioLR1121::TestableRadioLR1121;

 protected:
  int16_t early_rx_read_offset() const override { return -1; }
};

TEST(RadioLR1121, CheckForPacketSyncWithoutRxDoneClearsIrqAndReturnsFalse) {
  // TestableRadioLR1121 inherits RadioLR1121's real, non-negative early_rx_read_offset(), so it
  // reaches try_early_completion_() from this branch instead of bailing out before touching SPI —
  // that shape is covered by CheckForPacketSyncWithoutRxDoneFallsBackWhenCrcInvalid below. This
  // test targets the RX_DONE-only branch specifically (offset < 0), so it pins that shape
  // explicitly via LegacyRxTestableRadioLR1121 rather than leaning on the fact that the fixture's
  // default idle_rx_completion_budget_ms() (20 ms) also happens to expire before any buffer read on
  // the host clock stubs: that coincidence would make this test's meaning drift silently the next
  // time either budget or clock stub changes.
  ScriptedSpi spi;
  MockPin rst, irq, busy(false);
  LegacyRxTestableRadioLR1121 radio(&spi, &rst, &irq, &busy, 0, 0x07);
  radio.mark_dio_fired_from_isr();
  radio.set_irq_sequence({LR1121_IRQ_SYNC_WORD_VALID});

  RadioRxPacket packet{};
  bool ok = radio.check_for_packet(packet);

  EXPECT_FALSE(ok) << "SYNC_WORD_VALID without RX_DONE is not a complete packet yet";
  int clear_idx = spi.find_opcode(LR1121_CMD_CLEAR_IRQ);
  EXPECT_GE(clear_idx, 0) << "the sticky SYNC flag must be cleared so it doesn't wedge the next poll";
  // issue #81: this branch must also arm the idle-path hop holdoff, so maybe_hop() does not
  // retune under a frame that is still arriving.
  EXPECT_TRUE(radio.reception_in_progress())
      << "the sync-without-RX_DONE branch must record the reception so the idle-path hop holds off";
}

// Exposes the protected early_rx_read_offset() so EarlyCompletionIsOptInWithLr1121BufferBase can
// assert LR1121's own opt-in value. The full scriptable early-RX fixture now lives in the shared
// harness (tests/stubs/soft_phy_test_driver.h, test::EarlyRxSoftPhy) and drives the typed suite.
class OffsetProbeRadioLR1121 : public RadioLR1121 {
 public:
  using RadioLR1121::early_rx_read_offset;
  using RadioLR1121::RadioLR1121;
};

TEST(RadioLR1121, EarlyCompletionIsOptInWithLr1121BufferBase) {
  // Pins the per-chip opt-in judgment itself: unlike the base class's -1 default, RadioLR1121
  // opts in at LR1121_RX_BUFFER_BASE (0x00) — the whole 256-byte buffer, there being no
  // SetBufferBaseAddress equivalent on this chip to program a split with.
  MockSpi spi;
  MockPin rst, irq, busy(false);
  OffsetProbeRadioLR1121 radio(&spi, &rst, &irq, &busy, 0, 0x07);
  EXPECT_EQ(radio.early_rx_read_offset(), LR1121_RX_BUFFER_BASE);
}

// ============================================================================
// Real read_rx_packet path: proves the GetRxBufferStatus/ReadBuffer/UART-probe wiring
// against a scripted chip response, using a genuine UART-encoded, CRC-valid frame.
// ============================================================================

TEST(RadioLR1121, ReadRxPacketRecoversUartEncodedFrame) {
  const uint8_t frame[] = {0xCE, 0x00, 0xC0, 0xFF, 0xEE, 0xAA, 0xBB, 0xCC, 0x3C, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06};
  const uint8_t frame_len = sizeof(frame);

  uint8_t encoded[64] = {0};
  uint8_t encoded_len = encode_frame_with_crc(frame, frame_len, encoded, sizeof(encoded));
  ASSERT_GT(encoded_len, 0u);

  // Pad to the driver's fixed 48-byte raw probe length so GetRxBufferStatus's reported_len
  // takes the "== LR1121_RX_PROBE_PACKET_LEN" branch (radio_lr1121.cpp read_rx_packet).
  constexpr uint8_t kProbeLen = 48;
  uint8_t padded[kProbeLen] = {0};
  ASSERT_LE(encoded_len, kProbeLen);
  memcpy(padded, encoded, encoded_len);

  ScriptedSpi spi;
  MockPin rst, irq, busy(false);
  TestableRadioLR1121 radio(&spi, &rst, &irq, &busy, 0, 0x07);
  radio.set_use_real_read_rx_packet(true);
  radio.set_irq_sequence({LR1121_IRQ_RX_DONE});
  radio.mark_dio_fired_from_isr();

  // GetRxBufferStatus response: [stat1, reported_len, rx_offset].
  spi.queue_responses({0x00, kProbeLen, 0x00});
  // ReadBuffer response: [stat1, <kProbeLen data bytes>].
  spi.queue_response(0x00);
  for (uint8_t b : padded)
    spi.queue_response(b);

  RadioRxPacket packet{};
  bool ok = radio.check_for_packet(packet);

  ASSERT_TRUE(ok) << "a genuine UART-encoded, CRC-valid frame must be recovered end-to-end";
  EXPECT_EQ(packet.len, frame_len);
  EXPECT_EQ(memcmp(packet.data, frame, frame_len), 0) << "recovered frame must match the original bytes exactly";
}

TEST(RadioLR1121, ReadRxPacketReportsRssiFromPktStatusNotLiveRssiInst) {
  // fill_capture_info_() must report RSSI/packet_status from GetPktStatus (0x0204), the opcode
  // atomically tied to the just-received packet — not GetRssiInst (0x0205), a live read
  // unrelated to any specific frame that would reflect the channel's current state rather than
  // the received frame's actual signal level. GetRssiInst must not be called at all during RX.
  const uint8_t frame[] = {0xCE, 0x00, 0xC0, 0xFF, 0xEE, 0xAA, 0xBB, 0xCC, 0x3C, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06};
  const uint8_t frame_len = sizeof(frame);

  uint8_t encoded[64] = {0};
  uint8_t encoded_len = encode_frame_with_crc(frame, frame_len, encoded, sizeof(encoded));
  ASSERT_GT(encoded_len, 0u);

  constexpr uint8_t kProbeLen = 48;
  uint8_t padded[kProbeLen] = {0};
  ASSERT_LE(encoded_len, kProbeLen);
  memcpy(padded, encoded, encoded_len);

  ScriptedSpi spi;
  MockPin rst, irq, busy(false);
  TestableRadioLR1121 radio(&spi, &rst, &irq, &busy, 0, 0x07);
  radio.set_use_real_read_rx_packet(true);
  radio.set_irq_sequence({LR1121_IRQ_RX_DONE});
  radio.mark_dio_fired_from_isr();

  // GetRxBufferStatus response: [stat1, reported_len, rx_offset].
  spi.queue_responses({0x00, kProbeLen, 0x00});
  // ReadBuffer response: [stat1, <kProbeLen data bytes>].
  spi.queue_response(0x00);
  for (uint8_t b : padded)
    spi.queue_response(b);
  // GetPktStatus response: [stat1, rssi_sync=76 (-38 dBm), rssi_avg=90 (-45 dBm), rx_len, status=0x02].
  spi.queue_responses({0x00, 76, 90, kProbeLen, 0x02});

  RadioRxPacket packet{};
  ASSERT_TRUE(radio.check_for_packet(packet));

  EXPECT_EQ(radio.get_last_capture().rssi_dbm, -38)
      << "must report rssi_sync from GetPktStatus, not a live GetRssiInst read";
  EXPECT_TRUE(radio.get_last_capture().rssi_known) << "the RxDone path's packet status is the frame's own";
  EXPECT_EQ(radio.get_last_capture().packet_status, 0x02) << "packet_status must come from GetPktStatus's status byte";
  EXPECT_GE(spi.find_opcode(LR1121_CMD_GET_PKT_STATUS), 0) << "GetPktStatus (0x0204) must be issued for a completed RX";
  EXPECT_LT(spi.find_opcode(LR1121_CMD_GET_RSSI_INST), 0)
      << "GetRssiInst (0x0205) must not be used for packet-capture RSSI — it samples RSSI live, "
         "well after the frame already ended";
}

// ============================================================================
// Early-completion RSSI: the frame is taken before the chip's own end of packet, so GetPktStatus
// still holds the previous reception's status and the level sampled at sync stands in for it.
// ============================================================================

namespace {

/// Everything one early-completed reception puts on the SPI bus, in order: the live level at sync,
/// the floor after the frame, then GetPktStatus (stale on this path).
struct EarlyRssiScenario {
  uint8_t raw_at_sync;
  uint8_t raw_floor;
  uint8_t stale_pkt_status_raw;
};

/// The early-path fixture, recording how many SPI transactions had run when the early path first
/// read the RX buffer, so a test can place the live level read relative to the buffer reads.
class BufferReadOrderLR1121 : public test::EarlyRxSoftPhy<RadioLR1121> {
 public:
  BufferReadOrderLR1121(ScriptedSpi *spi, MockPin *rst, MockPin *irq, MockPin *busy)
      : test::EarlyRxSoftPhy<RadioLR1121>(spi, rst, irq, busy, 0, 0x07), spi_(spi) {}
  /// SPI transactions issued before the first read_rx_buffer() call; SIZE_MAX if none happened.
  size_t spi_transactions_before_first_buffer_read{SIZE_MAX};

 protected:
  void read_rx_buffer(uint8_t offset, uint8_t *data, uint8_t len) override {
    if (this->spi_transactions_before_first_buffer_read == SIZE_MAX)
      this->spi_transactions_before_first_buffer_read = this->spi_->transactions().size();
    test::EarlyRxSoftPhy<RadioLR1121>::read_rx_buffer(offset, data, len);
  }

 private:
  ScriptedSpi *spi_;
};

/// Where the early-completed frame is received: inside a wait (the reply to our own TX) or idle.
enum class EarlyReceive { IN_WAIT, IDLE };

/// Runs one early-completed reception on a scripted LR1121 and returns the capture.
/// @param first_buffer_read Out (optional): SPI transactions issued before the first buffer read.
/// @param receive Whether the frame is taken by wait_for_packet() or check_for_packet(). The floor
///   read after the frame happens only inside a wait, so the idle script has no floor response.
RadioCaptureInfo early_capture(const EarlyRssiScenario &scenario, ScriptedSpi &spi, size_t *first_buffer_read = nullptr,
                               EarlyReceive receive = EarlyReceive::IN_WAIT) {
  const uint8_t frame[] = {0x0E, 0x00, 0xD1, 0xD4, 0xFF, 0x8C, 0x08, 0x3C, 0x3C, 0x45, 0x51, 0x6F, 0xFE, 0x59, 0x80};
  uint8_t encoded[64] = {0};
  uint8_t encoded_len = encode_frame_with_crc(frame, sizeof(frame), encoded, sizeof(encoded));
  EXPECT_GT(encoded_len, 0u);

  MockPin rst, irq, busy(false);
  BufferReadOrderLR1121 radio(&spi, &rst, &irq, &busy);
  radio.set_rx_buffer(std::vector<uint8_t>(encoded, encoded + encoded_len));
  radio.set_irq_sequence({LR1121_IRQ_SYNC_WORD_VALID});
  radio.mark_dio_fired_from_isr();

  spi.queue_responses({0x00, scenario.raw_at_sync});  // GetRssiInst at sync
  if (receive == EarlyReceive::IN_WAIT)
    spi.queue_responses({0x00, scenario.raw_floor});                             // GetRssiInst after the frame
  spi.queue_responses({0x00, scenario.stale_pkt_status_raw, 0x00, 0x00, 0x00});  // GetPktStatus

  RadioRxPacket packet{};
  bool const received =
      receive == EarlyReceive::IN_WAIT ? radio.wait_for_packet(packet, 20000) : radio.check_for_packet(packet);
  EXPECT_TRUE(received) << "the scripted frame must complete on the early path";
  EXPECT_FALSE(radio.fallback_used());
  if (first_buffer_read != nullptr)
    *first_buffer_read = radio.spi_transactions_before_first_buffer_read;
  return radio.get_last_capture();
}

}  // namespace

TEST(RadioLR1121, EarlyPathReportsTheLiveLevelAtSyncNotTheStalePacketStatus) {
  // The previous reception's packet status says -100 dBm (200); the frame itself read -49 dBm (98)
  // at sync against a -105 dBm floor.
  ScriptedSpi spi;
  RadioCaptureInfo const capture = early_capture({98, 210, 200}, spi);

  EXPECT_TRUE(capture.rssi_known);
  EXPECT_EQ(capture.rssi_dbm, -49) << "the early path must report the level read at sync, not GetPktStatus";
  EXPECT_EQ(capture.rssi_or_unknown(), -49);
}

TEST(RadioLR1121, EarlyPathTakesTheLiveLevelBeforeAnyBufferReadAndTheFloorAfterTheFrame) {
  ScriptedSpi spi;
  size_t first_buffer_read = SIZE_MAX;
  (void) early_capture({98, 210, 200}, spi, &first_buffer_read);

  std::vector<size_t> rssi_reads;
  size_t pkt_status_at = spi.transactions().size();
  for (size_t i = 0; i < spi.transactions().size(); i++) {
    const auto &tx = spi.transactions()[i];
    if (tx.size() < 2)
      continue;
    const uint16_t opcode = static_cast<uint16_t>((tx[0] << 8) | tx[1]);
    if (opcode == LR1121_CMD_GET_RSSI_INST)
      rssi_reads.push_back(i);
    else if (opcode == LR1121_CMD_GET_PKT_STATUS)
      pkt_status_at = i;
  }
  ASSERT_EQ(rssi_reads.size(), 2u) << "one live read at sync and one for the floor after the frame";
  ASSERT_NE(first_buffer_read, SIZE_MAX) << "the early path must have read the RX buffer";
  EXPECT_LT(rssi_reads[0], first_buffer_read) << "the level at sync must be taken before the first buffer read";
  EXPECT_GE(rssi_reads[1], first_buffer_read) << "the floor is taken once the frame has been read";
  EXPECT_LT(rssi_reads[0], rssi_reads[1]);
  EXPECT_LT(rssi_reads[1], pkt_status_at);
}

TEST(RadioLR1121, EarlyPathFrameNoticedAfterItsEndHasNoRssi) {
  // Sync noticed after the frame ended: the live read is the noise floor, the same as the floor
  // read after the frame. It must not be reported as the frame's level.
  ScriptedSpi spi;
  RadioCaptureInfo const capture = early_capture({210, 210, 96}, spi);

  EXPECT_FALSE(capture.rssi_known);
  EXPECT_EQ(capture.rssi_or_unknown(), RSSI_UNKNOWN_DBM);
}

TEST(RadioLR1121, IdleEarlyPathFrameKeepsTheLevelAtSyncWhateverTheChannelReadsAfterwards) {
  // Outside a wait the next copy of a one-way burst can already be on air after the frame, so a
  // floor read would equal the frame's own level. No floor is read; the level at sync stands.
  ScriptedSpi spi;
  RadioCaptureInfo const capture = early_capture({98, 98, 200}, spi, nullptr, EarlyReceive::IDLE);

  EXPECT_TRUE(capture.rssi_known);
  EXPECT_EQ(capture.rssi_dbm, -49) << "the idle path reports the level at sync, not the stale packet status";
  size_t rssi_reads = 0;
  for (const auto &tx : spi.transactions())
    if (tx.size() >= 2 && static_cast<uint16_t>((tx[0] << 8) | tx[1]) == LR1121_CMD_GET_RSSI_INST)
      rssi_reads++;
  EXPECT_EQ(rssi_reads, 1u) << "only the read at sync: nothing is read after an idle-path frame";
}

TEST(RadioLR1121, WaitEarlyPathFrameWithTheFloorAsLevelIsUnknownWhereTheIdlePathKeepsIt) {
  ScriptedSpi wait_spi;
  EXPECT_FALSE(early_capture({98, 98, 200}, wait_spi, nullptr, EarlyReceive::IN_WAIT).rssi_known);
  ScriptedSpi idle_spi;
  EXPECT_TRUE(early_capture({98, 98, 200}, idle_spi, nullptr, EarlyReceive::IDLE).rssi_known);
}

TEST(RadioLR1121, EarlyPathRssiNeedsTheLateNoticeMarginAboveTheFloor) {
  static_assert(LR1121_LATE_NOTICE_MARGIN_DB == 6, "the boundary cases below are written for 6 dB");
  ScriptedSpi at_margin_spi;
  // -50 dBm against a -56 dBm floor: exactly the margin.
  RadioCaptureInfo const at_margin = early_capture({100, 112, 0}, at_margin_spi);
  EXPECT_TRUE(at_margin.rssi_known);
  EXPECT_EQ(at_margin.rssi_dbm, -50);

  ScriptedSpi below_margin_spi;
  // -50 dBm against a -55 dBm floor: 1 dB short of the margin.
  RadioCaptureInfo const below_margin = early_capture({100, 110, 0}, below_margin_spi);
  EXPECT_FALSE(below_margin.rssi_known);
}

// ============================================================================
// TX path tests (Step 4)
// ============================================================================

TEST(RadioLR1121, SendPacketWritesUartEncodedBytes) {
  const uint8_t frame[] = {0xC8, 0x00, 0xAA, 0xBB, 0xCC, 0xC0, 0xFF, 0xEE, 0x31};
  const uint8_t frame_len = sizeof(frame);

  // Reference: what the driver is expected to write to the TX buffer — the frame with its
  // CRC appended, then UART-encoded (same contract as RadioSX1262::send_packet).
  uint8_t expected_encoded[32] = {0};
  uint8_t expected_encoded_len = encode_frame_with_crc(frame, frame_len, expected_encoded, sizeof(expected_encoded));
  ASSERT_GT(expected_encoded_len, 0u);

  ScriptedSpi spi;
  MockPin rst, irq, busy(false);
  TestableRadioLR1121 radio(&spi, &rst, &irq, &busy, 17, 0x07);

  RadioTxConfig cfg;
  cfg.freq_hz = FREQ_CH2;
  cfg.preamble_len = SHORT_PREAMBLE;
  // send_packet() clears the dio-fired latch immediately before its TX-done wait loop (by
  // design — it must ignore any stale flag from before the TX started), so a synchronous host
  // test cannot make that loop observe a "fired" edge and the call reliably times out and
  // returns false here. That is fine: WriteBuffer is issued before the wait loop, so the bytes
  // this test cares about are already recorded regardless of the eventual timeout.
  radio.send_packet(frame, frame_len, cfg);

  int write_idx = spi.find_opcode(LR1121_CMD_WRITE_BUFFER);
  ASSERT_GE(write_idx, 0);
  const auto &tx = spi.transactions()[write_idx];
  ASSERT_EQ(tx.size(), 2u + expected_encoded_len) << "WriteBuffer payload must be exactly the UART-encoded frame";
  for (uint8_t i = 0; i < expected_encoded_len; i++)
    EXPECT_EQ(tx[2 + i], expected_encoded[i]) << "encoded byte " << (int) i << " mismatch";
}

// ============================================================================
// The one-way frame sizes (23 and 29 bytes) at the wake-up and at the start preamble
// ============================================================================

TEST(RadioLR1121, SendsEachOneWayFrameSizeBehindTheWakeUpAndTheStartPreamble) {
  const std::vector<oneway_wire::WireFrame> frames = oneway_wire::frames();
  ASSERT_EQ(frames.size(), 2u);
  EXPECT_EQ(frames[0].bytes.size(), oneway_wire::EXECUTE_WIRE_LEN);
  EXPECT_EQ(frames[1].bytes.size(), oneway_wire::ADD_WIRE_LEN);

  for (const auto &frame : frames) {
    for (const bool wake : {true, false}) {
      ScriptedSpi spi;
      MockPin rst, irq, busy(false);
      TestableRadioLR1121 radio(&spi, &rst, &irq, &busy, 17, 0x07);
      const uint16_t preamble = wake ? TEST_LONG_PREAMBLE_BYTES : radio.preamble_bytes_for_ms(START_PREAMBLE_MS);
      SCOPED_TRACE(oneway_wire::case_name(frame, preamble));
      RadioTxConfig cfg;
      cfg.freq_hz = FREQ_CH2;
      cfg.preamble_len = preamble;
      cfg.wake = wake ? TxWake::LONG : TxWake::SHORT;
      const uint8_t len = static_cast<uint8_t>(frame.bytes.size());

      (void) radio.send_packet(frame.bytes.data(), len, cfg);  // times out in a host test, see above

      const int write_idx = spi.find_opcode(LR1121_CMD_WRITE_BUFFER);
      ASSERT_GE(write_idx, 0);
      int params_idx = -1;
      for (int i = write_idx - 1; i >= 0 && params_idx < 0; i--) {
        const auto &t = spi.transactions()[i];
        if (t.size() >= 2 && t[0] == ((LR1121_CMD_SET_PACKET_PARAMS >> 8) & 0xFF) &&
            t[1] == (LR1121_CMD_SET_PACKET_PARAMS & 0xFF))
          params_idx = i;
      }
      ASSERT_GE(params_idx, 0) << "the packet parameters are set before the frame is loaded";
      const auto &params = spi.transactions()[params_idx];
      ASSERT_EQ(params.size(), 11u) << "opcode and nine parameter bytes";
      const uint16_t preamble_bits = static_cast<uint16_t>((params[2] << 8) | params[3]);
      EXPECT_EQ(preamble_bits, preamble * 8) << "the chip's preamble field counts bits";
      const uint8_t encoded_len = oneway_wire::expected_encoded_len(len);
      EXPECT_EQ(params[8], encoded_len) << "payload length: the frame and its CRC as 10-bit UART cells";
      EXPECT_EQ(spi.transactions()[write_idx].size(), 2u + encoded_len) << "opcode, then the encoded frame";
      EXPECT_EQ(radio.tx_air_time_us(len, cfg), oneway_wire::expected_air_time_us(preamble, len, 8))
          << "eight bit periods per preamble byte";
    }
  }
}

TEST(RadioLR1121, SendPacketAppliesHighAcpWorkaroundBeforeSetTx) {
  // The high-ACP TX-quality workaround must be written immediately before SetTx too, not just
  // before SetRx (SetModeRxAppliesHighAcpWorkaroundFirst already covers that call site).
  const uint8_t frame[] = {0xC8, 0x00, 0xAA, 0xBB, 0xCC, 0xC0, 0xFF, 0xEE, 0x31};
  ScriptedSpi spi;
  MockPin rst, irq, busy(false);
  TestableRadioLR1121 radio(&spi, &rst, &irq, &busy, 17, 0x07);

  RadioTxConfig cfg;
  cfg.freq_hz = FREQ_CH2;
  cfg.preamble_len = SHORT_PREAMBLE;
  radio.send_packet(frame, sizeof(frame), cfg);  // Times out waiting for TX_DONE — see the test above.

  int set_tx_idx = spi.find_opcode(LR1121_CMD_SET_TX);
  ASSERT_GE(set_tx_idx, 0);
  ASSERT_GT(set_tx_idx, 0) << "SetTx must not be the very first transaction (a workaround write precedes it)";
  const auto &workaround_tx = spi.transactions()[set_tx_idx - 1];
  ASSERT_GE(workaround_tx.size(), 6u);
  EXPECT_EQ(workaround_tx[0], (uint8_t) (LR1121_CMD_WRITE_REG_MEM_MASK32 >> 8));
  EXPECT_EQ(workaround_tx[1], (uint8_t) LR1121_CMD_WRITE_REG_MEM_MASK32);
  uint32_t const addr = (static_cast<uint32_t>(workaround_tx[2]) << 24) |
                        (static_cast<uint32_t>(workaround_tx[3]) << 16) |
                        (static_cast<uint32_t>(workaround_tx[4]) << 8) | static_cast<uint32_t>(workaround_tx[5]);
  EXPECT_EQ(addr, LR1121_REG_HIGH_ACP_WORKAROUND_ADDR);
}

/// The default reply preamble (3.5 ms, 17 B) must reach the chip as 136 bits = 0x00 0x88; a drop back to 8 B
/// (64 bits) fails here.
TEST(RadioLR1121, DefaultResponsePreambleEncodesAs136Bits) {
  ScriptedSpi spi;
  MockPin rst, irq, busy(false);
  TestableRadioLR1121 radio(&spi, &rst, &irq, &busy, 17, 0x07);

  const uint8_t frame[] = {0xC8, 0x00, 0xAA, 0xBB, 0xCC, 0xC0, 0xFF, 0xEE, 0x31};
  RadioTxConfig cfg;
  cfg.freq_hz = FREQ_CH2;
  cfg.preamble_len = radio.response_preamble();
  radio.send_packet(frame, sizeof(frame), cfg);

  int write_idx = spi.find_opcode(LR1121_CMD_WRITE_BUFFER);
  ASSERT_GE(write_idx, 0);
  int packet_params_idx = -1;
  for (int i = write_idx - 1; i >= 0; i--) {
    const auto &t = spi.transactions()[i];
    if (t.size() >= 2 && t[0] == ((LR1121_CMD_SET_PACKET_PARAMS >> 8) & 0xFF) &&
        t[1] == (LR1121_CMD_SET_PACKET_PARAMS & 0xFF)) {
      packet_params_idx = i;
      break;
    }
  }
  ASSERT_GE(packet_params_idx, 0);
  const auto &pp = spi.transactions()[packet_params_idx];
  ASSERT_EQ(pp.size(), 11u);
  EXPECT_EQ(radio.response_preamble(), 17u) << "the 3.5 ms default at 8 bit periods per byte";
  EXPECT_EQ(pp[2], 0x00);
  EXPECT_EQ(pp[3], 0x88);
}

TEST(RadioLR1121, SendPacketSetsPacketParamsLengthToEncodedLength) {
  const uint8_t frame[] = {0xC8, 0x00, 0xAA, 0xBB, 0xCC, 0xC0, 0xFF, 0xEE, 0x31};
  const uint8_t frame_len = sizeof(frame);

  uint8_t expected_encoded[32] = {0};
  uint8_t expected_encoded_len = encode_frame_with_crc(frame, frame_len, expected_encoded, sizeof(expected_encoded));
  ASSERT_GT(expected_encoded_len, 0u);

  ScriptedSpi spi;
  MockPin rst, irq, busy(false);
  TestableRadioLR1121 radio(&spi, &rst, &irq, &busy, 17, 0x07);

  RadioTxConfig cfg;
  cfg.freq_hz = FREQ_CH2;
  cfg.preamble_len = SHORT_PREAMBLE;
  // See SendPacketWritesUartEncodedBytes above: the call reliably times out in a synchronous
  // host test, but SetPacketParams/WriteBuffer are both issued before the TX-wait loop.
  radio.send_packet(frame, frame_len, cfg);

  // The TX-side SetPacketParams call is the one issued right before WriteBuffer.
  int write_idx = spi.find_opcode(LR1121_CMD_WRITE_BUFFER);
  ASSERT_GE(write_idx, 0);
  int packet_params_idx = -1;
  for (int i = write_idx - 1; i >= 0; i--) {
    const auto &t = spi.transactions()[i];
    if (t.size() >= 2 && t[0] == ((LR1121_CMD_SET_PACKET_PARAMS >> 8) & 0xFF) &&
        t[1] == (LR1121_CMD_SET_PACKET_PARAMS & 0xFF)) {
      packet_params_idx = i;
      break;
    }
  }
  ASSERT_GE(packet_params_idx, 0) << "SetPacketParams must be issued before WriteBuffer for TX";
  const auto &pp = spi.transactions()[packet_params_idx];
  ASSERT_EQ(pp.size(), 11u) << "opcode(2) + 9 packet-param bytes";
  EXPECT_EQ(pp[8], expected_encoded_len) << "payload length field must equal the UART-encoded length";

  // This chip's PreambleLength field is bit-denominated (pbl_len_in_bit), but the caller passed
  // a byte count (SHORT_PREAMBLE). set_packet_params_() must convert.
  const uint16_t preamble_field = (static_cast<uint16_t>(pp[2]) << 8) | pp[3];
  EXPECT_EQ(preamble_field, static_cast<uint16_t>(SHORT_PREAMBLE * 8))
      << "SetPacketParams' PreambleLength is in bits: SHORT_PREAMBLE (" << SHORT_PREAMBLE
      << " bytes) must reach the chip as " << (SHORT_PREAMBLE * 8) << " bits";
}

// Raises the TxDone interrupt the moment SetTx is issued — mirrors
// tests/radio/radio_sx1262_rx_test.cpp's TxCompletingRadioSX1262; this is the only way to reach
// send_packet()'s success path (and hence rearm_rx_after_tx_()) in a synchronous host test.
class TxCompletingRadioLR1121 : public TestableRadioLR1121 {
 public:
  using TestableRadioLR1121::TestableRadioLR1121;

 protected:
  void start_tx() override {
    TestableRadioLR1121::start_tx();
    this->mark_dio_fired_from_isr();
  }
};

TEST(RadioLR1121, PostTxRearmInvalidatesRxBufferBaseContent) {
  // F1 regression (issue #81): LR1121 has one shared 256-byte buffer for both TX and RX (no
  // SetBufferBaseAddress split like SX1262's — see invalidate_stale_rx_content_after_tx()'s doc
  // comment), so after every transmission the bytes this driver just sent sit at exactly the
  // offset a length-driven receive later reads from (LR1121_RX_BUFFER_BASE). Left alone, that
  // residue is a real, CRC-valid, UART-encoded frame, not noise — so rearm_rx_after_tx_() must
  // overwrite it before re-entering RX, or a wrong early_rx_read_offset() guess would hand back
  // the hub's own last transmission as a phantom received packet.
  ScriptedSpi spi;
  MockPin rst, irq, busy(false);
  TxCompletingRadioLR1121 radio(&spi, &rst, &irq, &busy, 0, 0x07);
  radio.set_irq_sequence({LR1121_IRQ_TX_DONE});

  const uint8_t frame[] = {0xC8, 0x00, 0xAA, 0xBB, 0xCC, 0xC0, 0xFF, 0xEE, 0x31};
  RadioTxConfig cfg;
  cfg.freq_hz = FREQ_CH2;
  cfg.preamble_len = SHORT_PREAMBLE;
  ASSERT_TRUE(radio.send_packet(frame, sizeof(frame), cfg).sent()) << "TxDone was driven, so this must succeed";

  int const set_tx_idx = spi.find_opcode(LR1121_CMD_SET_TX);
  ASSERT_GE(set_tx_idx, 0);

  // The invalidating WriteBuffer must come after SetTx — before it is the actual TX payload
  // write, which this test is not about. WriteBuffer always starts from the chip's internal
  // write pointer, which resets to the buffer base for a fresh sequence (write_buffer_()'s own
  // doc comment), the same address early_rx_read_offset() reads from, so there is no separate
  // offset parameter to check here the way ReadBuffer's would need.
  int invalidate_idx = -1;
  for (size_t i = static_cast<size_t>(set_tx_idx) + 1; i < spi.transactions().size(); i++) {
    const auto &tx = spi.transactions()[i];
    if (tx.size() >= 2 && tx[0] == ((LR1121_CMD_WRITE_BUFFER >> 8) & 0xFF) &&
        tx[1] == (LR1121_CMD_WRITE_BUFFER & 0xFF)) {
      invalidate_idx = static_cast<int>(i);
      break;
    }
  }
  ASSERT_GE(invalidate_idx, 0)
      << "rearm_rx_after_tx_() must issue a WriteBuffer targeting the buffer base to invalidate "
         "stale TX residue before re-entering RX";
  const auto &invalidate_tx = spi.transactions()[invalidate_idx];
  ASSERT_EQ(invalidate_tx.size(), 2u + SOFT_PHY_EARLY_HEADER_RAW_BYTES)
      << "must overwrite exactly the header-peek window try_early_completion_()'s stage 1 reads";
  for (size_t i = 2; i < invalidate_tx.size(); i++)
    EXPECT_EQ(invalidate_tx[i], 0x00) << "invalidating content must not itself decode as a UART frame";
}

// ============================================================================
// Tuning application tests (Step 4)
// ============================================================================

TEST(RadioLR1121, ApplyTuningRewritesModulationParamsBandwidth) {
  ScriptedSpi spi;
  MockPin rst, irq, busy(false);
  TestableRadioLR1121 radio(&spi, &rst, &irq, &busy, 17, 0x07);

  TuningConfig tuning;
  tuning.lr1121_rx_bandwidth = LR1121RxBandwidth::BW_187_2_KHZ;
  tuning.response_preamble_ms = 20.0F;  // 96 bytes at 8 bit periods each
  tuning.lr1121_post_tx_settle_us = 750;
  radio.apply_tuning(tuning);

  EXPECT_EQ(radio.response_preamble(), 96u);

  int idx = spi.find_opcode(LR1121_CMD_SET_MODULATION_PARAMS);
  ASSERT_GE(idx, 0);
  const auto &tx = spi.transactions()[idx];
  ASSERT_EQ(tx.size(), 12u) << "opcode(2) + 10 modulation-param bytes";
  EXPECT_EQ(tx[7], static_cast<uint8_t>(LR1121RxBandwidth::BW_187_2_KHZ))
      << "bandwidth byte must reflect the tuned value";

  // write_modulation_params_() must re-apply the GFSK workaround trio on every retune, not just
  // at init — this specifically catches a regression that hoists the workaround call up into
  // configure_radio_() so it only fires once.
  int found = 0;
  for (size_t i = static_cast<size_t>(idx) + 1; i < spi.transactions().size(); i++) {
    const auto &workaround_tx = spi.transactions()[i];
    if (workaround_tx.size() >= 2 && workaround_tx[0] == (uint8_t) (LR1121_CMD_WRITE_REG_MEM_MASK32 >> 8) &&
        workaround_tx[1] == (uint8_t) LR1121_CMD_WRITE_REG_MEM_MASK32) {
      found++;
      if (found > 3)
        break;
    } else if (found > 0) {
      break;
    }
  }
  EXPECT_EQ(found, 3) << "GFSK workaround trio must re-run immediately after every SetModulationParams";
}

/// ADR 0042: the start-preamble default is the driver's to give, and the override lives on
/// SoftPhyDriverBase rather than here — both soft-PHY chips measured the same, so letting them
/// diverge per driver would be inventing a difference the evidence does not show.
TEST(RadioLR1121, TxAirTimeIsTheIo868Model) {
  ScriptedSpi spi;
  MockPin rst, irq, busy(false);
  TestableRadioLR1121 radio(&spi, &rst, &irq, &busy, 17, TCXO_YAML_CODE_3_3V);
  RadioTxConfig cfg{};
  cfg.preamble_len = TEST_LONG_PREAMBLE_BYTES;
  EXPECT_EQ(radio.tx_air_time_us(13, cfg),
            io868_tx_air_time_us(TEST_LONG_PREAMBLE_BYTES, 13, SOFT_PHY_PREAMBLE_BITS_PER_BYTE));
}

TEST(RadioLR1121, PreambleDurationsConvertAtEightBitsPerByte) {
  ScriptedSpi spi;
  MockPin rst, irq, busy(false);
  TestableRadioLR1121 radio(&spi, &rst, &irq, &busy, 17, TCXO_YAML_CODE_3_3V);
  EXPECT_EQ(radio.preamble_bits_per_byte(), 8);
  EXPECT_EQ(radio.preamble_bytes_for_ms(START_PREAMBLE_MS), 48) << "the same 10 ms as every radio";
  EXPECT_EQ(radio.response_preamble(), MOCK_RESPONSE_PREAMBLE);
}

// ============================================================================
// TX timeout: the chip state is read before standby, then the receiver runs again
// ============================================================================

TEST(Lr1121StatusDecoder, NamesTheChipMode) {
  // Stat2: bits 7:4 reset cause, bits 3:1 chip mode, bit 0 running from flash.
  EXPECT_STREQ(lr1121_chip_mode_name(0x1 << 1), "STDBY_RC");
  EXPECT_STREQ(lr1121_chip_mode_name((0x2 << 1) | 0x01), "STDBY_XOSC") << "the flash bit is not part of the mode";
  EXPECT_STREQ(lr1121_chip_mode_name(0x5 << 1), "TX");
  EXPECT_STREQ(lr1121_chip_mode_name(0x7 << 1), "?");
  EXPECT_STREQ(lr1121_chip_mode_name((0x2 << 4) | (0x5 << 1)), "TX") << "the reset-cause bits are not part of the mode";
}

TEST(RadioLR1121, TxTimeoutReadsChipStateBeforeStandbyThenReceivesAgain) {
  const uint8_t frame[] = {0xC8, 0x00, 0xAA, 0xBB, 0xCC, 0xC0, 0xFF, 0xEE, 0x31};
  ScriptedSpi spi;
  MockPin rst, irq, busy(false);
  TestableRadioLR1121 radio(&spi, &rst, &irq, &busy, 17, 0x07);
  RadioTxConfig cfg;
  cfg.freq_hz = FREQ_CH2;
  cfg.preamble_len = SHORT_PREAMBLE;
  // The host harness never raises TxDone, so the send ends in the timeout branch.
  EXPECT_FALSE(radio.send_packet(frame, sizeof(frame), cfg).sent());

  // After SetTx: GetStatus, GetErrors, then SetStandby, so the log shows the state the transmission
  // left the chip in rather than the one standby puts it in.
  const auto opcode_at = [&](size_t i) -> int {
    const auto &tx = spi.transactions()[i];
    return tx.size() >= 2 ? (tx[0] << 8) | tx[1] : -1;
  };
  int set_tx = -1, status = -1, errors = -1, standby = -1, set_rx = -1;
  for (size_t i = 0; i < spi.transactions().size(); i++) {
    const int op = opcode_at(i);
    const int idx = static_cast<int>(i);
    if (op == LR1121_CMD_SET_TX)
      set_tx = idx;
    else if (set_tx >= 0 && status < 0 && op == LR1121_CMD_GET_STATUS)
      status = idx;
    else if (status >= 0 && errors < 0 && op == LR1121_CMD_GET_ERRORS)
      errors = idx;
    else if (errors >= 0 && standby < 0 && op == LR1121_CMD_SET_STANDBY)
      standby = idx;
    else if (standby >= 0 && op == LR1121_CMD_SET_RX)
      set_rx = idx;
  }
  ASSERT_GE(set_tx, 0);
  EXPECT_GT(status, set_tx) << "GetStatus must follow the timed-out SetTx";
  EXPECT_GT(errors, status) << "GetErrors must follow GetStatus";
  EXPECT_GT(standby, errors) << "standby follows, after the chip state is read";
  EXPECT_GT(set_rx, standby) << "a failed send still ends with the receiver running (send_packet() contract)";
}

TEST(Lr1121StatusDecoder, OnlyStdbyRcCountsAsAReset) {
  EXPECT_TRUE(lr1121_chip_was_reset(0x1 << 1)) << "STDBY_RC: the driver never asks for it, a reset starts there";
  EXPECT_TRUE(lr1121_chip_was_reset((0x1 << 1) | 0x01)) << "the flash bit is not part of the mode";
  EXPECT_FALSE(lr1121_chip_was_reset(0x2 << 1)) << "STDBY_XOSC is the driver's own standby and TX fallback";
  EXPECT_FALSE(lr1121_chip_was_reset(0x5 << 1)) << "still in TX";
  EXPECT_FALSE(lr1121_chip_was_reset(0x00)) << "SLEEP, or an unanswered read, is not a reset";
}

namespace {
/// Index of the first transaction at or after @p from whose 16-bit opcode is @p opcode, or -1.
int lr1121_find_from(const ScriptedSpi &spi, size_t from, uint16_t opcode) {
  const auto &txs = spi.transactions();
  for (size_t i = from; i < txs.size(); i++) {
    if (txs[i].size() >= 2 && ((txs[i][0] << 8) | txs[i][1]) == opcode)
      return static_cast<int>(i);
  }
  return -1;
}
}  // namespace

/// Answers every GetVersion (0x0101) as a real LR1121, wherever it falls in the transaction
/// stream: configure_radio_() starts with that identity check, also when it runs again after a
/// chip reset, long after a linear response queue would have been consumed by other reads.
class VersionAnsweringSpi : public ScriptedSpi {
 public:
  void spi_enable() override {
    ScriptedSpi::spi_enable();
    idx_ = 0;
    first_ = 0;
    responding_ = pending_response_;
    pending_response_ = false;
  }
  void spi_write(uint8_t data) override {
    ScriptedSpi::spi_write(data);
    if (idx_ == 0)
      first_ = data;
    else if (idx_ == 1 && first_ == 0x01 && data == 0x01)  // GetVersion 0x0101
      version_seen_ = true;
    idx_++;
  }
  uint8_t spi_read() override {
    const uint8_t recorded = ScriptedSpi::spi_read();
    const int i = idx_++;
    if (!responding_)
      return recorded;
    static constexpr uint8_t VERSION_RESPONSE[] = {0x00, 0x01, LR1121_DEVICE_TYPE, 0x02, 0x01};  // Stat1, version
    return i < static_cast<int>(sizeof(VERSION_RESPONSE)) ? VERSION_RESPONSE[i] : 0;
  }
  void spi_disable() override {
    ScriptedSpi::spi_disable();
    pending_response_ = version_seen_;
    version_seen_ = false;
  }

 private:
  int idx_{0};
  uint8_t first_{0};
  bool version_seen_{false};
  bool pending_response_{false};
  bool responding_{false};
};

TEST(RadioLR1121, TxTimeoutWithoutAResetDoesNotConfigureTheChipAgain) {
  // The SPI answers GetVersion, so a wrongly triggered configuration would run through to
  // SetPacketType instead of stopping at the identity check.
  const uint8_t frame[] = {0xC8, 0x00, 0xAA, 0xBB, 0xCC, 0xC0, 0xFF, 0xEE, 0x31};
  VersionAnsweringSpi spi;
  MockPin rst, irq, busy(false);
  TestableRadioLR1121 radio(&spi, &rst, &irq, &busy, 17, 0x07);
  RadioTxConfig cfg;
  cfg.preamble_len = SHORT_PREAMBLE;
  EXPECT_FALSE(radio.send_packet(frame, sizeof(frame), cfg).sent());

  const int set_tx = lr1121_find_from(spi, 0, LR1121_CMD_SET_TX);
  ASSERT_GE(set_tx, 0);
  EXPECT_LT(lr1121_find_from(spi, set_tx, LR1121_CMD_GET_VERSION), 0) << "a chip that kept its settings is left alone";
}

TEST(RadioLR1121, TxTimeoutAfterAChipResetStopsWhenTheChipNoLongerIdentifies) {
  // The configuration after a reset starts with the identity check; a chip that fails it is
  // reported failed and is not put back into RX.
  const uint8_t frame[] = {0xC8, 0x00, 0xAA, 0xBB, 0xCC, 0xC0, 0xFF, 0xEE, 0x31};
  ScriptedSpi spi;  // answers GetVersion with zeros: device type 0x00
  MockPin rst, irq, busy(false);
  TestableRadioLR1121 radio(&spi, &rst, &irq, &busy, 17, 0x07);
  radio.force_chip_reset_verdict(true);
  RadioTxConfig cfg;
  cfg.preamble_len = SHORT_PREAMBLE;
  EXPECT_FALSE(radio.send_packet(frame, sizeof(frame), cfg).sent());

  EXPECT_TRUE(radio.is_failed());
  const int set_tx = lr1121_find_from(spi, 0, LR1121_CMD_SET_TX);
  ASSERT_GE(set_tx, 0);
  const int version = lr1121_find_from(spi, set_tx, LR1121_CMD_GET_VERSION);
  ASSERT_GT(version, set_tx) << "the configuration runs its identity check";
  EXPECT_LT(lr1121_find_from(spi, version, LR1121_CMD_SET_RX), 0) << "a failed chip is not re-armed";
}

TEST(RadioLR1121, TxTimeoutAfterAChipResetConfiguresItAgainBeforeReceiving) {
  const uint8_t frame[] = {0xC8, 0x00, 0xAA, 0xBB, 0xCC, 0xC0, 0xFF, 0xEE, 0x31};
  VersionAnsweringSpi spi;
  MockPin rst, irq, busy(false);
  TestableRadioLR1121 radio(&spi, &rst, &irq, &busy, 17, 0x07);
  radio.force_chip_reset_verdict(true);
  RadioTxConfig cfg;
  cfg.preamble_len = SHORT_PREAMBLE;
  EXPECT_FALSE(radio.send_packet(frame, sizeof(frame), cfg).sent());
  EXPECT_FALSE(radio.is_failed());

  const int set_tx = lr1121_find_from(spi, 0, LR1121_CMD_SET_TX);
  ASSERT_GE(set_tx, 0);
  const int packet_type = lr1121_find_from(spi, set_tx, LR1121_CMD_SET_PACKET_TYPE);
  EXPECT_GT(packet_type, set_tx) << "the chip is configured again";
  EXPECT_GT(lr1121_find_from(spi, packet_type, LR1121_CMD_SET_RX), packet_type) << "and receives afterwards";
}
