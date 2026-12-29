#include "radio_sx1262.h"
#include "radio_interface.h"
#include "proto_constants.h"

#include "esphome/core/application.h"

#include "test_helpers.h"
#include "stubs/radio_test_common.h"
#include "stubs/scripted_spi.h"
#include "stubs/soft_phy_test_driver.h"
#include "support/uart_idle_bits.h"

#include <algorithm>
#include <cstring>
#include <gtest/gtest.h>
#include <utility>
#include <vector>

using namespace esphome::home_io_control;

// ============================================================================
// Testable subclass of RadioSX1262
// ============================================================================
//
// The scriptable test double is shared with the LR1121 suite — see
// tests/stubs/soft_phy_test_driver.h. SX1262 needs no chip-specific test hooks, so it is a plain
// alias of the template.
using TestableRadioSX1262 = test::TestableSoftPhy<RadioSX1262>;

namespace {
// Append the protocol CRC to `frame` and UART-encode the result — the exact on-air transform
// SoftPhyDriverBase::send_packet() performs, so its length is what set_packet_params_() must
// program into SetPacketParams' payload-length field. Mirrors encode_frame_with_crc() in
// radio_lr1121_test.cpp.
uint8_t sx1262_encoded_frame_len(const uint8_t *frame, uint8_t frame_len) {
  const uint16_t crc = crc_ccitt(frame, frame_len);
  uint8_t frame_with_crc[FRAME_MAX_WIRE_SIZE];
  memcpy(frame_with_crc, frame, frame_len);
  frame_with_crc[frame_len] = crc & 0xFF;
  frame_with_crc[frame_len + 1] = (crc >> 8) & 0xFF;
  uint8_t encoded[FRAME_MAX_WIRE_SIZE] = {0};
  return uart_encode_packet(frame_with_crc, static_cast<uint8_t>(frame_len + 2), encoded, sizeof(encoded));
}

// MockPin that records every digital_write() together with the number of SPI transactions issued
// so far, so a FEM test can assert both the level written and its ordering against the SPI
// stream. MockPin's own digital_write() is the ESPHome no-op base (tests/include/esphome/core/
// gpio.h) — every other test in this file, and every test sharing radio_test_common.h, relies on
// writes silently vanishing, so this override stays local to the FEM tests below rather than
// going into the shared stub.
class FemPin : public MockPin {
 public:
  explicit FemPin(const ScriptedSpi *spi) : spi_(spi) {}
  void digital_write(bool value) override {
    this->set_value(value);
    writes_.push_back({value, spi_->transactions().size()});
  }
  /// {level written, number of SPI transactions issued before that write}, oldest first.
  const std::vector<std::pair<bool, size_t>> &writes() const { return writes_; }

 private:
  const ScriptedSpi *spi_;
  std::vector<std::pair<bool, size_t>> writes_;
};

// Index of the last recorded transaction whose opcode byte is `opcode`, or -1.
int last_tx_with_opcode(const ScriptedSpi &spi, uint8_t opcode) {
  const auto &txs = spi.transactions();
  for (int i = static_cast<int>(txs.size()) - 1; i >= 0; i--) {
    if (!txs[i].empty() && txs[i][0] == opcode)
      return i;
  }
  return -1;
}
}  // namespace

// UART encode/decode and CRC validation tests
// ============================================================================

TEST(RadioSX1262, UartEncodeDecodeRoundTrip) {
  // A valid IO-Homecontrol frame with CRC appended should encode and decode cleanly.
  const uint8_t frame[] = {0xCE, 0x00, 0xC0, 0xFF, 0xEE, 0xAA, 0xBB, 0xCC, 0x3C, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06};
  const uint8_t frame_len = sizeof(frame);

  // Append CRC
  uint16_t crc = crc_ccitt(frame, frame_len);
  uint8_t frame_with_crc[32];
  memcpy(frame_with_crc, frame, frame_len);
  frame_with_crc[frame_len] = crc & 0xFF;
  frame_with_crc[frame_len + 1] = (crc >> 8) & 0xFF;

  // UART-encode
  uint8_t encoded[64] = {0};
  uint8_t encoded_len = uart_encode_packet(frame_with_crc, frame_len + 2, encoded, sizeof(encoded));
  ASSERT_GT(encoded_len, 0u);

  // Decode and verify via find_uart_probe (which includes CRC validation)
  UartProbeResult probe = find_uart_probe(encoded, encoded_len);
  ASSERT_TRUE(probe.valid) << "CRC-valid frame should be accepted by find_uart_probe";
  EXPECT_EQ(probe.frame_len, frame_len);
  EXPECT_EQ(memcmp(probe.decoded + probe.frame_start, frame, frame_len), 0)
      << "Decoded frame should match original byte-for-byte";
}

TEST(RadioSX1262, UartProbeAcceptsAnotherControllersDataTransportRequests) {
  // An open for writing, a data block and an open for reading, as a controller sends them to an Atlantic appliance
  // (corpus `atlantic_naia_exchange_write_override_length_sx1276`; the read open with the same addresses). The transfer
  // reader gives way to another controller's transfer (ADR 0099), so its requests must pass the soft PHY.
  const std::vector<std::vector<uint8_t>> frames = {
      {0x51, 0x00, 0xC4, 0xD0, 0x38, 0xBA, 0x11, 0xAD, 0x48, 0x01, 0x0C, 0x00, 0x10, 0x01, 0x01, 0x1B, 0x00, 0x02},
      {0x4D, 0x00, 0xC4, 0xD0, 0x38, 0xBA, 0x11, 0xAD, 0x4A, 0x5A, 0x00, 0x01, 0x00, 0x18},
      {0x51, 0x00, 0xC4, 0xD0, 0x38, 0xBA, 0x11, 0xAD, 0x46, 0x08, 0x0C, 0x00, 0x10, 0x01, 0x01, 0x1B, 0x00, 0x00},
  };
  for (const auto &frame : frames) {
    const std::vector<uint8_t> raw = test::uart_packed_on_air_bytes(frame);
    const UartProbeResult probe = find_uart_probe(raw.data(), static_cast<uint8_t>(raw.size()));
    ASSERT_TRUE(probe.valid) << command_name(frame[FRAME_CMD_OFFSET]);
    ASSERT_EQ(probe.frame_len, frame.size());
    EXPECT_EQ(memcmp(probe.decoded + probe.frame_start, frame.data(), frame.size()), 0);
  }
}

TEST(RadioSX1262, UartProbeAcceptsAPriorityLevelReply) {
  // Two Somfy motors locked by their A/M switch answered the `priority_level` probe at level 7 with these frames
  // (PR #268, an SX1262 hub). The soft PHY passes a CRC-valid frame only when is_known_io_command() knows its
  // command; without CMD_PRIORITY_LEVEL_RESP there the probe would report silence.
  const uint8_t frames[][12] = {
      {0x8B, 0x00, 0x90, 0xDF, 0xDD, 0x7A, 0x38, 0xD1, 0x1A, 0x05, 0xFF, 0x01},
      {0x8B, 0x00, 0x90, 0xDF, 0xDD, 0xDF, 0x14, 0xF3, 0x1A, 0x05, 0xFF, 0x01},
  };
  for (const auto &frame : frames) {
    const uint8_t frame_len = sizeof(frame);
    const uint16_t crc = crc_ccitt(frame, frame_len);
    uint8_t frame_with_crc[32];
    memcpy(frame_with_crc, frame, frame_len);
    frame_with_crc[frame_len] = crc & 0xFF;
    frame_with_crc[frame_len + 1] = (crc >> 8) & 0xFF;
    uint8_t encoded[64] = {0};
    const uint8_t encoded_len = uart_encode_packet(frame_with_crc, frame_len + 2, encoded, sizeof(encoded));
    ASSERT_GT(encoded_len, 0u);

    const UartProbeResult probe = find_uart_probe(encoded, encoded_len);
    ASSERT_TRUE(probe.valid) << "a CRC-valid priority-level reply must reach the hub";
    EXPECT_EQ(probe.frame_len, frame_len);
    EXPECT_EQ(memcmp(probe.decoded + probe.frame_start, frame, frame_len), 0);
    EXPECT_EQ(probe.decoded[probe.frame_start + 8], CMD_PRIORITY_LEVEL_RESP);
  }
}

TEST(RadioSX1262, UartProbeRejectsBitErrors) {
  // Encode a valid frame, then flip a bit — CRC should reject it.
  const uint8_t frame[] = {0xCE, 0x00, 0xC0, 0xFF, 0xEE, 0xAA, 0xBB, 0xCC, 0x3C, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06};
  const uint8_t frame_len = sizeof(frame);

  uint16_t crc = crc_ccitt(frame, frame_len);
  uint8_t frame_with_crc[32];
  memcpy(frame_with_crc, frame, frame_len);
  frame_with_crc[frame_len] = crc & 0xFF;
  frame_with_crc[frame_len + 1] = (crc >> 8) & 0xFF;

  uint8_t encoded[64] = {0};
  uint8_t encoded_len = uart_encode_packet(frame_with_crc, frame_len + 2, encoded, sizeof(encoded));
  ASSERT_GT(encoded_len, 0u);

  // Flip a data bit in the middle of the encoded stream (simulates demodulator error): bit 3 of
  // cell 9. A wrong start or stop bit alone leaves the data intact, and the lenient pass recovers it.
  encoded[11] ^= 0x04;

  UartProbeResult probe = find_uart_probe(encoded, encoded_len);
  // The probe should either not find a valid frame, or find one at a wrong offset
  // that doesn't match our original. In either case, it must NOT return our frame
  // with corrupted bytes.
  if (probe.valid) {
    // If something was found, it should NOT match the original (wrong CRC would reject the real frame)
    bool matches_original =
        (probe.frame_len == frame_len && memcmp(probe.decoded + probe.frame_start, frame, frame_len) == 0);
    EXPECT_FALSE(matches_original) << "Bit-corrupted frame should not pass CRC validation";
  }
  // Either probe.valid==false (rejected entirely) or it found a different candidate — both are acceptable
}

namespace {

// The MAC trailer of the 1W CMD 0x30 frame encoded_add_controller_frame() builds.
constexpr uint8_t kAddControllerMac[HMAC_SIZE] = {0x19, 0xE8, 0x1E, 0xC4, 0x3D, 0x5E};
// That frame without its CRC: declared 29 bytes plus the 6-byte MAC trailer.
constexpr uint8_t kAddControllerBodyLen = 35;

// A 1W CMD 0x30 "add controller" frame (IoFrame::has_mac) with its CRC, UART-packed as it goes on
// air. Same field values as proto_frame_test.cpp's AddControllerMacTrailerRoundTrip /
// tests/corpus/captures/enrollment/reference_1w_enrollment_add_controller_kat.yaml.
std::vector<uint8_t> encoded_add_controller_frame() {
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
  memcpy(frame.mac, kAddControllerMac, HMAC_SIZE);

  uint8_t frame_with_crc[FRAME_MAX_WIRE_SIZE + FRAME_CRC_SIZE] = {0};
  const uint8_t body_len = serialize(frame, frame_with_crc, FRAME_MAX_WIRE_SIZE);
  EXPECT_EQ(body_len, kAddControllerBodyLen);
  const uint16_t crc = crc_ccitt(frame_with_crc, body_len);
  frame_with_crc[body_len] = crc & 0xFF;
  frame_with_crc[body_len + 1] = (crc >> 8) & 0xFF;

  uint8_t encoded[64] = {0};
  const uint8_t encoded_len =
      uart_encode_packet(frame_with_crc, static_cast<uint8_t>(body_len + FRAME_CRC_SIZE), encoded, sizeof(encoded));
  EXPECT_GT(encoded_len, 0u);
  return std::vector<uint8_t>(encoded, encoded + encoded_len);
}

}  // namespace

TEST(RadioSX1262, UartProbeAcceptsMacTrailerFrame) {
  // Full RX path for a 1W CMD 0x30 "add controller" frame (IoFrame::has_mac), not just parse() in
  // isolation: find_uart_probe() runs the CRC search (find_crc_valid_frame, which must reach the
  // wider declared_len + HMAC_SIZE candidate length to recover a trailer-bearing frame) and
  // classifies the candidate as a plausible frame (is_plausible_uart_frame(), which accepts it via
  // the 1W bit) before this test's own parse() call re-derives the same fields from the recovered
  // bytes — mirroring UartEncodeDecodeRoundTrip above, the established pattern for driving this
  // path, extended with the trailer-specific assertions.
  const std::vector<uint8_t> encoded = encoded_add_controller_frame();
  UartProbeResult probe = find_uart_probe(encoded.data(), static_cast<uint8_t>(encoded.size()));
  ASSERT_TRUE(probe.valid) << "CRC-valid MAC-trailer frame should be accepted by find_uart_probe";
  EXPECT_EQ(probe.frame_len, kAddControllerBodyLen)
      << "recovered frame length should include the trailer, not just the declared bytes";

  IoFrame parsed{};
  ASSERT_TRUE(parse(probe.decoded + probe.frame_start, probe.frame_len, parsed))
      << "recovered bytes should re-parse as the same MAC-trailer frame";
  EXPECT_TRUE(parsed.has_mac) << "classification should see the frame as MAC-trailer-bearing after recovery";
  EXPECT_EQ(memcmp(parsed.mac, kAddControllerMac, HMAC_SIZE), 0)
      << "recovered MAC should survive the CRC search + decode path";
  EXPECT_EQ(parsed.cmd, CMD_ONEWAY_ADD_CONTROLLER);
}

// The length the first cell announces covers the MAC trailer and the CRC as well, so a wrong stop
// bit in the trailer and one in the last CRC cell are both inside it and the frame is recovered whole.
TEST(RadioSX1262, UartProbeRecoversMacTrailerFrameWithFramingErrorsInItsTail) {
  std::vector<uint8_t> encoded = encoded_add_controller_frame();
  for (const size_t cell : {size_t{kAddControllerBodyLen - 2}, size_t{kAddControllerBodyLen + FRAME_CRC_SIZE - 1}}) {
    const size_t stop_bit = (cell * UART_CELL_BITS) + 9;
    encoded[stop_bit / 8] = static_cast<uint8_t>(encoded[stop_bit / 8] ^ (0x80U >> (stop_bit % 8)));
  }
  const UartProbeResult probe = find_uart_probe(encoded.data(), static_cast<uint8_t>(encoded.size()));
  ASSERT_TRUE(probe.valid);
  ASSERT_EQ(probe.frame_len, kAddControllerBodyLen);
  IoFrame parsed{};
  ASSERT_TRUE(parse(probe.decoded + probe.frame_start, probe.frame_len, parsed));
  EXPECT_TRUE(parsed.has_mac);
  EXPECT_EQ(memcmp(parsed.mac, kAddControllerMac, HMAC_SIZE), 0);
}

TEST(RadioSX1262, UartProbeAcceptsEveryKnownIoCommand) {
  // Regression for a real hardware failure (2026-08-16): find_uart_probe() only accepts a
  // CRC-valid candidate whose cmd passes is_known_io_command() (radio_soft_phy.cpp/.h).
  // CMD_GET_GENERAL_INFO3_RESP (0x59) was missing from that switch, so a real, CRC-valid probe
  // reply on real hardware was silently dropped on the SX1262/LR1121 software PHY and reported
  // as a timeout; the same audit also found CMD_IDENTIFY and
  // CMD_WRITE_PRIVATE/CMD_WRITE_PRIVATE_ACK missing, affecting the shipped identify_device()
  // action (and climate writes). This test does not hand-maintain its own opcode list -- an
  // earlier version did, and that duplicate list was itself a third hand-maintained table that
  // could (and did) drift from is_known_io_command(). Instead it iterates every possible command
  // byte and calls is_known_io_command() directly, so the two can never disagree by construction;
  // what it verifies is that find_uart_probe() actually honors that answer for every byte value,
  // not a fixed sample of them.
  for (int cmd_int = 0; cmd_int <= 0xFF; cmd_int++) {
    const auto cmd = static_cast<uint8_t>(cmd_int);
    if (!is_known_io_command(cmd))
      continue;
    SCOPED_TRACE(::testing::Message() << "cmd=0x" << std::hex << static_cast<int>(cmd));
    const uint8_t frame[] = {0xCE, 0x00, 0xC0, 0xFF, 0xEE, 0xAA, 0xBB, 0xCC, cmd, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06};
    const uint8_t frame_len = sizeof(frame);

    const uint16_t crc = crc_ccitt(frame, frame_len);
    uint8_t frame_with_crc[32];
    memcpy(frame_with_crc, frame, frame_len);
    frame_with_crc[frame_len] = crc & 0xFF;
    frame_with_crc[frame_len + 1] = (crc >> 8) & 0xFF;

    uint8_t encoded[64] = {0};
    const uint8_t encoded_len = uart_encode_packet(frame_with_crc, frame_len + 2, encoded, sizeof(encoded));
    ASSERT_GT(encoded_len, 0u);

    const UartProbeResult probe = find_uart_probe(encoded, encoded_len);
    ASSERT_TRUE(probe.valid) << "find_uart_probe() rejected a cmd that is_known_io_command() accepts: 0x" << std::hex
                             << static_cast<int>(cmd);
    EXPECT_EQ(probe.frame_len, frame_len);
    EXPECT_EQ(memcmp(probe.decoded + probe.frame_start, frame, frame_len), 0);
  }
}

TEST(RadioSX1262, KnownIoCommandsIncludeTheDeviceEventPair) {
  // The subscribe request and the frame a subscribed device reports with must pass the soft-PHY
  // filter, or a CRC-valid report would be dropped before the device-event recorder sees it.
  EXPECT_TRUE(is_known_io_command(CMD_SUBSCRIBE_EVENT));
  EXPECT_TRUE(is_known_io_command(CMD_SET_CONFIG1_RESP));
}

TEST(RadioSX1262, UartProbeAcceptsLimitationStatusFramesAsHeardOnAir) {
  // The request/reply pair a VELUX KLF 200 exchanges with a window (issue #98): 12-byte request
  // (CTRL0 0x4B) and 14-byte reply (CTRL0 0x8D). The CRC matches, but before the two opcodes
  // were known the soft PHY rejected the candidate and handed the raw chip buffer up as garbage.
  struct Case {
    std::vector<uint8_t> frame;
    uint8_t cmd;
  };
  const std::vector<Case> cases = {
      {{0x4B, 0x00, 0x51, 0xE3, 0x03, 0xAB, 0xC1, 0x24, 0x25, 0x80, 0x00, 0x00}, CMD_LIMITATION_STATUS_REQ},
      {{0x4B, 0x00, 0x51, 0xE3, 0x03, 0xAB, 0xC1, 0x24, 0x25, 0xC0, 0x00, 0x00}, CMD_LIMITATION_STATUS_REQ},
      {{0x8D, 0x00, 0xAB, 0xC1, 0x24, 0x51, 0xE3, 0x03, 0x26, 0x00, 0x00, 0x00, 0x00, 0x00},
       CMD_LIMITATION_STATUS_RESP},
      {{0x8D, 0x00, 0xAB, 0xC1, 0x24, 0x51, 0xE3, 0x03, 0x26, 0x00, 0xC8, 0x00, 0x00, 0x00},
       CMD_LIMITATION_STATUS_RESP},
  };
  for (const Case &c : cases) {
    SCOPED_TRACE(::testing::Message() << "cmd=0x" << std::hex << static_cast<int>(c.cmd) << " len=" << std::dec
                                      << c.frame.size());
    uint8_t frame_with_crc[FRAME_MAX_WIRE_SIZE];
    memcpy(frame_with_crc, c.frame.data(), c.frame.size());
    const uint16_t crc = crc_ccitt(c.frame.data(), static_cast<uint8_t>(c.frame.size()));
    frame_with_crc[c.frame.size()] = crc & 0xFF;
    frame_with_crc[c.frame.size() + 1] = (crc >> 8) & 0xFF;
    uint8_t encoded[64] = {0};
    const uint8_t encoded_len =
        uart_encode_packet(frame_with_crc, static_cast<uint8_t>(c.frame.size() + 2), encoded, sizeof(encoded));
    ASSERT_GT(encoded_len, 0u);

    const UartProbeResult probe = find_uart_probe(encoded, encoded_len);
    ASSERT_TRUE(probe.valid);
    ASSERT_EQ(probe.frame_len, c.frame.size());
    EXPECT_EQ(memcmp(probe.decoded + probe.frame_start, c.frame.data(), c.frame.size()), 0);
  }
}

TEST(RadioSX1262, UartProbeAcceptsAddressedDiscoverAltFromForeignController) {
  // Issue #162: the first 16 raw bytes of a "len=40 parse_fail" line, logged on an SX1262 while a
  // Somfy Nina io added the key-extraction responder as a product. They hold a CRC-valid 2W frame
  // `49 30 C64C3B A994E2 2E 02` at bit offset 0. With 0x2E missing from is_known_io_command() the
  // probe rejected it and the hub logged the raw window (capped at FRAME_MAX_WIRE_SIZE = 40).
  const uint8_t raw[] = {0x49, 0x41, 0x93, 0x1C, 0x65, 0x6E, 0x52, 0xB1,
                         0x4C, 0x8F, 0x3A, 0x48, 0x10, 0xEC, 0x99, 0x78};
  const uint8_t expected[] = {0x49, 0x30, 0xC6, 0x4C, 0x3B, 0xA9, 0x94, 0xE2, 0x2E, 0x02};

  const UartProbeResult probe = find_uart_probe(raw, sizeof(raw));
  ASSERT_TRUE(probe.valid);
  ASSERT_EQ(probe.frame_len, sizeof(expected));
  EXPECT_EQ(memcmp(probe.decoded + probe.frame_start, expected, sizeof(expected)), 0);

  IoFrame frame;
  ASSERT_TRUE(parse(probe.decoded + probe.frame_start, probe.frame_len, frame));
  EXPECT_EQ(frame.cmd, CMD_DISCOVER_ALT_REQ);
  EXPECT_FALSE(is_end(frame));
}

TEST(RadioSX1262, NamedCommandsAreEitherKnownOrDocumentedNeverReceived) {
  // UartProbeAcceptsEveryKnownIoCommand above closes the class of bug where find_uart_probe()
  // disagrees with is_known_io_command() -- but it cannot catch the original bug itself: an
  // opcode that proto_constants.h names (so this codebase knows about it and gives it a symbol)
  // yet is_known_io_command() has never been taught to accept, because that opcode is genuinely
  // never expected to arrive on the soft-PHY receive path this codebase controls. Every such
  // opcode must be *this specific, checked, and reasoned-about list* -- not silence. An opcode
  // that's missing from both this list and is_known_io_command() fails this test, so a newly
  // named constant forces a deliberate choice (teach is_known_io_command() about it, or document
  // here why it's exempt) instead of silently falling through a soft-PHY reception gap.
  //
  // Reasoned exclusions, checked against actual usage in this codebase (not proto_constants.h's
  // doxygen alone) as of 2026-08-16:
  //   - CMD_ACTIVATE_MODE: only decoded by decode_1w_frame() (proto_codecs.cpp), and every 1W
  //     frame carries CTRL0_PROTOCOL_1W, which is_plausible_uart_frame() (radio_soft_phy.cpp)
  //     already accepts unconditionally -- is_known_io_command() is never consulted for it.
  //   - CMD_ONEWAY_ADD_CONTROLLER / CMD_ONEWAY_REMOVE: same 1W bypass as CMD_ACTIVATE_MODE above,
  //     not a gap -- both are actively received and handled (oneway_key_adoption.cpp's
  //     OnewayKeyAdoption::try_adopt(), pairing_advisor.cpp), just never through is_known_io_command().
  //   - CMD_PRIORITY_LEVEL_REQ: only ever sent (the `priority_level` probe); its reply CMD_PRIORITY_LEVEL_RESP is
  //     known to is_known_io_command().
  //   - CMD_SET_STORED_POSITION: a controller-to-device write, answered with CMD_PRIVATE2_RESP,
  //     which is_known_io_command() already knows. No device has been captured sending one, so
  //     nothing this codebase sends would draw it towards this hub.
  //   - CMD_SEND_RAW_MESSAGE / CMD_READ_GROUPS / CMD_REBOOT / CMD_SERVICE_STATUS_ACK: never
  //     observed in corpus or field log, not sent or handled anywhere in this codebase -- named
  //     purely so a future capture of one of them has a symbol to log against.
  static constexpr uint8_t NEVER_RECEIVED_ALLOWLIST[] = {
      CMD_ACTIVATE_MODE,      CMD_SET_STORED_POSITION, CMD_ONEWAY_ADD_CONTROLLER, CMD_ONEWAY_REMOVE,
      CMD_PRIORITY_LEVEL_REQ, CMD_SEND_RAW_MESSAGE,    CMD_READ_GROUPS,           CMD_REBOOT,
      CMD_SERVICE_STATUS_ACK,
  };

  for (int cmd_int = 0; cmd_int <= 0xFF; cmd_int++) {
    const auto cmd = static_cast<uint8_t>(cmd_int);
    if (std::strcmp(command_name(cmd), "UNKNOWN_CMD") == 0)
      continue;  // Not a named opcode at all -- outside this test's scope.
    if (is_known_io_command(cmd))
      continue;
    const bool allowlisted = std::find(std::begin(NEVER_RECEIVED_ALLOWLIST), std::end(NEVER_RECEIVED_ALLOWLIST), cmd) !=
                             std::end(NEVER_RECEIVED_ALLOWLIST);
    EXPECT_TRUE(allowlisted) << "cmd=0x" << std::hex << static_cast<int>(cmd) << " (" << command_name(cmd)
                             << ") is named by command_name() but missing from both "
                                "is_known_io_command() and this test's documented allowlist -- decide "
                                "which one it belongs in";
  }
}

TEST(RadioSX1262, UartDecodeFixedStride) {
  // Verify decode_uart_probe correctly decodes a known UART-encoded byte.
  // UART frame for byte 0xA5: start(0), 1,0,1,0,0,1,0,1, stop(1) = 10 bits
  // LSB first: bit0=1, bit1=0, bit2=1, bit3=0, bit4=0, bit5=1, bit6=0, bit7=1
  // Bitstream MSB-first in bytes: 0_10100101_1 = 0b0101001011... packed into bytes
  // Let's just use uart_encode_packet for a single byte and verify decode.
  uint8_t input[] = {0xA5};
  uint8_t encoded[2] = {0};
  uint8_t elen = uart_encode_packet(input, 1, encoded, sizeof(encoded));
  ASSERT_GT(elen, 0u);

  uint8_t decoded[4] = {0};
  uint8_t dlen = decode_uart_probe(encoded, elen, 0, decoded, sizeof(decoded));
  ASSERT_GE(dlen, 1u);
  EXPECT_EQ(decoded[0], 0xA5);
}

// ============================================================================
// Preamble unit regression: SetPacketParams' PreambleLength field is bit-denominated on this
// chip, but every caller passes a byte count (TEST_LONG_PREAMBLE_BYTES, SHORT_PREAMBLE, response_preamble()).
// set_packet_params_() must convert.
// ============================================================================

/// The default reply preamble (3.5 ms, 17 B) must reach the chip as 136 bits = 0x00 0x88; a drop back to 8 B
/// (64 bits) fails here.
TEST(RadioSX1262, DefaultResponsePreambleEncodesAs136Bits) {
  ScriptedSpi spi;
  MockPin rst, dio1, busy(false);
  TestableRadioSX1262 radio(&spi, &rst, &dio1, &busy, 0, 0);

  const uint8_t frame[] = {0xC8, 0x00, 0xAA, 0xBB, 0xCC, 0xC0, 0xFF, 0xEE, 0x31};
  RadioTxConfig cfg;
  cfg.freq_hz = FREQ_CH2;
  cfg.preamble_len = radio.response_preamble();
  radio.send_packet(frame, sizeof(frame), cfg);

  // The TX's SetPacketParams is the last one issued before WriteBuffer.
  int write_buffer_idx = -1;
  for (size_t i = 0; i < spi.transactions().size(); i++) {
    if (!spi.transactions()[i].empty() && spi.transactions()[i][0] == SX1262_WRITE_BUFFER) {
      write_buffer_idx = static_cast<int>(i);
      break;
    }
  }
  ASSERT_GE(write_buffer_idx, 0);
  int packet_params_idx = -1;
  for (int i = write_buffer_idx - 1; i >= 0; i--) {
    if (!spi.transactions()[i].empty() && spi.transactions()[i][0] == SX1262_SET_PACKET_PARAMS) {
      packet_params_idx = i;
      break;
    }
  }
  ASSERT_GE(packet_params_idx, 0);
  const auto &pp = spi.transactions()[packet_params_idx];
  ASSERT_EQ(pp.size(), 10u);
  EXPECT_EQ(radio.response_preamble(), 17u) << "the 3.5 ms default at 8 bit periods per byte";
  EXPECT_EQ(pp[1], 0x00);
  EXPECT_EQ(pp[2], 0x88);
}

TEST(RadioSX1262, SendPacketSetsPacketParamsPreambleInBits) {
  ScriptedSpi spi;
  MockPin rst, dio1, busy(false);
  TestableRadioSX1262 radio(&spi, &rst, &dio1, &busy, 0, 0);

  const uint8_t frame[] = {0xC8, 0x00, 0xAA, 0xBB, 0xCC, 0xC0, 0xFF, 0xEE, 0x31};

  RadioTxConfig cfg;
  cfg.freq_hz = FREQ_CH2;
  cfg.preamble_len = TEST_LONG_PREAMBLE_BYTES;
  // As in the LR1121 TX test: send_packet reliably times out waiting for TX_DONE in a
  // synchronous host test, but SetPacketParams/WriteBuffer are both issued before that wait.
  radio.send_packet(frame, sizeof(frame), cfg);

  int write_buffer_idx = -1;
  for (size_t i = 0; i < spi.transactions().size(); i++) {
    if (!spi.transactions()[i].empty() && spi.transactions()[i][0] == SX1262_WRITE_BUFFER) {
      write_buffer_idx = static_cast<int>(i);
      break;
    }
  }
  ASSERT_GE(write_buffer_idx, 0);

  int packet_params_idx = -1;
  for (int i = write_buffer_idx - 1; i >= 0; i--) {
    if (!spi.transactions()[i].empty() && spi.transactions()[i][0] == SX1262_SET_PACKET_PARAMS) {
      packet_params_idx = i;
      break;
    }
  }
  ASSERT_GE(packet_params_idx, 0) << "SetPacketParams must be issued before WriteBuffer for TX";

  const auto &pp = spi.transactions()[packet_params_idx];
  ASSERT_EQ(pp.size(), 10u) << "opcode(1) + 9 packet-param bytes";
  const uint16_t preamble_field = (static_cast<uint16_t>(pp[1]) << 8) | pp[2];
  EXPECT_EQ(preamble_field, static_cast<uint16_t>(TEST_LONG_PREAMBLE_BYTES * 8))
      << "SetPacketParams' PreambleLength is in bits: TEST_LONG_PREAMBLE_BYTES (" << TEST_LONG_PREAMBLE_BYTES
      << " bytes) must reach the chip as " << (TEST_LONG_PREAMBLE_BYTES * 8) << " bits, not "
      << TEST_LONG_PREAMBLE_BYTES << " bits (an 8x-too-short on-air preamble)";

  // Pin every one of the nine payload bytes so a zeroed or transposed field in the shared
  // build_gfsk_packet_params fails here instead of silently reaching the radio. pp[0] is the
  // opcode; pp[1..9] are packet-param bytes 0..8.
  EXPECT_EQ(pp[1], static_cast<uint8_t>((TEST_LONG_PREAMBLE_BYTES * 8) >> 8)) << "byte 0: preamble length MSB (bits)";
  EXPECT_EQ(pp[2], static_cast<uint8_t>(TEST_LONG_PREAMBLE_BYTES * 8)) << "byte 1: preamble length LSB (bits)";
  EXPECT_EQ(pp[3], SX1262_PREAMBLE_DETECTOR_16_BIT) << "byte 2: preamble detector = 16 bits (0x05)";
  EXPECT_EQ(SX1262_PREAMBLE_DETECTOR_16_BIT, 0x05) << "the SX126x code for a 16-bit detector";
  EXPECT_EQ(pp[4], 0x18) << "byte 3: sync-word length = 24 bits (SX1262_SYNC_WORD_PARAM_24_BITS)";
  EXPECT_EQ(pp[5], 0x00) << "byte 4: address comparison off";
  EXPECT_EQ(pp[6], SX1262_GFSK_PACKET_TYPE_KNOWN_LENGTH) << "byte 5: known-length packet type";
  EXPECT_EQ(pp[7], sx1262_encoded_frame_len(frame, sizeof(frame)))
      << "byte 6: payload length field must equal the UART-encoded length";
  EXPECT_EQ(pp[8], SX1262_GFSK_CRC_OFF) << "byte 7: CRC mode (off for TX)";
  EXPECT_EQ(pp[9], 0x00) << "byte 8: whitening off";
}

// ============================================================================
// TX modulation-quality erratum (datasheet §15.1): bit 2 of SX1262_REG_TX_MODULATION must be set
// for every (G)FSK transmission. The chip transmits perfectly happily without it, just with
// degraded modulation quality, so nothing but this test catches a regression.
// ============================================================================

TEST(RadioSX1262, SendPacketAppliesTxModulationWorkaroundBeforeSetTx) {
  ScriptedSpi spi;
  MockPin rst, dio1, busy(false);
  TestableRadioSX1262 radio(&spi, &rst, &dio1, &busy, 0, 0);

  const uint8_t frame[] = {0xC8, 0x00, 0xAA, 0xBB, 0xCC, 0xC0, 0xFF, 0xEE, 0x31};

  RadioTxConfig cfg;
  cfg.freq_hz = FREQ_CH2;
  cfg.preamble_len = SHORT_PREAMBLE;
  // As in SendPacketSetsPacketParamsPreambleInBits: send_packet times out waiting for TX_DONE in a
  // synchronous host test, but everything up to and including SetTx has already been issued.
  radio.send_packet(frame, sizeof(frame), cfg);

  int set_tx_idx = -1;
  for (size_t i = 0; i < spi.transactions().size(); i++) {
    if (!spi.transactions()[i].empty() && spi.transactions()[i][0] == SX1262_SET_TX) {
      set_tx_idx = static_cast<int>(i);
      break;
    }
  }
  ASSERT_GE(set_tx_idx, 0);

  int workaround_idx = -1;
  for (int i = set_tx_idx - 1; i >= 0; i--) {
    const auto &tx = spi.transactions()[i];
    if (tx.size() == 4 && tx[0] == SX1262_WRITE_REGISTER &&
        tx[1] == static_cast<uint8_t>(SX1262_REG_TX_MODULATION >> 8) &&
        tx[2] == static_cast<uint8_t>(SX1262_REG_TX_MODULATION)) {
      workaround_idx = i;
      break;
    }
  }
  ASSERT_GE(workaround_idx, 0) << "SX1262_REG_TX_MODULATION must be written before every SetTx "
                                  "(datasheet §15.1 TX modulation-quality erratum)";
  EXPECT_NE(spi.transactions()[workaround_idx][3] & SX1262_TX_MODULATION_GFSK_BIT, 0)
      << "the (G)FSK-correct value for bit 2 of SX1262_REG_TX_MODULATION is 1, not 0";
}

// ============================================================================
// Length-driven receive: RX runs in fixed-length mode at SOFT_PHY_RX_PROBE_PACKET_LEN, so
// RX_DONE lands a fixed ~10 ms after the sync word regardless of how short the frame was. A
// frame's own length is knowable from its first decoded byte, so the shared flow reads it out on
// air time instead. CRC validation is the gate; anything less falls back to the RX_DONE path.
// ============================================================================

namespace {

// Build the raw bytes the chip's data buffer holds mid-reception: the frame, its CRC-CCITT
// trailer, and the whole lot UART-packed exactly as it arrived off air.
std::vector<uint8_t> uart_packed_on_air_bytes(const std::vector<uint8_t> &frame) {
  std::vector<uint8_t> with_crc = frame;
  const uint16_t crc = crc_ccitt(frame.data(), static_cast<uint8_t>(frame.size()));
  with_crc.push_back(static_cast<uint8_t>(crc & 0xFF));
  with_crc.push_back(static_cast<uint8_t>((crc >> 8) & 0xFF));

  uint8_t encoded[RADIO_PACKET_BUFFER_SIZE] = {0};
  const uint8_t encoded_len =
      uart_encode_packet(with_crc.data(), static_cast<uint8_t>(with_crc.size()), encoded, sizeof(encoded));
  return std::vector<uint8_t>(encoded, encoded + encoded_len);
}

// A real 15-byte RS100 challenge (0x3C) — the exact frame the hub must turn around fastest, from
// tests/corpus/captures/pairing/somfy_rs100_pairing_key_transfer_timeout.yaml.
const std::vector<uint8_t> kRs100Challenge = {0x0E, 0x00, 0xD1, 0xD4, 0xFF, 0x8C, 0x08, 0x3C,
                                              0x3C, 0x45, 0x51, 0x6F, 0xFE, 0x59, 0x80};

}  // namespace

// Exposes the protected early_rx_read_offset() so EarlyCompletionIsOptInPerChip can assert
// SX1262's own opt-in value. The full scriptable early-RX fixture now lives in the shared harness
// (tests/stubs/soft_phy_test_driver.h, test::EarlyRxSoftPhy) and drives the typed suite.
class OffsetProbeRadioSX1262 : public RadioSX1262 {
 public:
  using RadioSX1262::early_rx_read_offset;
  using RadioSX1262::RadioSX1262;
};

TEST(RadioSX1262, EarlyPathKeepsThePacketStatusRssiAndTakesNoLiveLevel) {
  // The SX1262 latches its packet status at sync, so the early path needs no live read: its RSSI
  // is the packet status's rssi_sync and is always known.
  ScriptedSpi spi;
  MockPin rst, dio1, busy(false);
  test::EarlyRxSoftPhy<RadioSX1262> radio(&spi, &rst, &dio1, &busy, 0, 0);
  radio.set_rx_buffer(uart_packed_on_air_bytes(kRs100Challenge));
  radio.set_irq_sequence({SX1262_IRQ_SYNC_WORD_VALID});
  radio.mark_dio_fired_from_isr();
  spi.queue_responses({0x00, 0x00, 0x00});            // ClearIrqStatus (opcode + 2 parameter bytes) comes first
  spi.queue_responses({0x00, 0x00, 0x00, 76, 0x00});  // GetPacketStatus: [status, rssi_sync, rssi_avg]

  RadioRxPacket packet{};
  ASSERT_TRUE(radio.check_for_packet(packet));
  ASSERT_FALSE(radio.fallback_used()) << "the frame must complete on the early path";

  EXPECT_TRUE(radio.get_last_capture().rssi_known);
  EXPECT_EQ(radio.get_last_capture().rssi_dbm, -38);
  for (const auto &tx : spi.transactions())
    EXPECT_FALSE(!tx.empty() && tx[0] == SX1262_GET_RSSI_INST) << "no live RSSI read on the SX1262 early path";
}

TEST(SoftPhy, RawBytesForFrameCoversFrameAndCrcCells) {
  // 15 protocol bytes + 2 CRC = 17 UART cells = 170 bits = 22 raw bytes.
  EXPECT_EQ(soft_phy_raw_bytes_for_frame(15), 22);
  EXPECT_EQ(soft_phy_raw_bytes_for_frame(FRAME_MIN_SIZE), 14);
  // Even the longest possible frame stays well inside the raw scratch buffer.
  EXPECT_EQ(soft_phy_raw_bytes_for_frame(FRAME_MAX_SIZE), 43);
  EXPECT_LE(soft_phy_raw_bytes_for_frame(FRAME_MAX_SIZE), RADIO_PACKET_BUFFER_SIZE);
}

TEST(SoftPhy, PeekFrameLengthRecoversLengthFromFirstUartCell) {
  const std::vector<uint8_t> raw = uart_packed_on_air_bytes(kRs100Challenge);
  ASSERT_GE(raw.size(), SOFT_PHY_EARLY_HEADER_RAW_BYTES);

  // Three raw bytes — a quarter of a millisecond of air time — is enough to learn the whole
  // frame's length, because CTRL0 bits [4:0] carry it.
  EXPECT_EQ(soft_phy_peek_frame_length(raw.data(), SOFT_PHY_EARLY_HEADER_RAW_BYTES), kRs100Challenge.size());
}

TEST(SoftPhy, PeekFrameLengthRejectsNoise) {
  const uint8_t zeros[SOFT_PHY_EARLY_HEADER_RAW_BYTES] = {0x00, 0x00, 0x00};
  EXPECT_EQ(soft_phy_peek_frame_length(zeros, sizeof(zeros)), 0) << "no stop bit — not a UART cell at any offset";

  const uint8_t ones[SOFT_PHY_EARLY_HEADER_RAW_BYTES] = {0xFF, 0xFF, 0xFF};
  EXPECT_EQ(soft_phy_peek_frame_length(ones, sizeof(ones)), 0) << "no start bit — not a UART cell at any offset";
}

TEST(SoftPhy, AirTimeIsRoundedUpToWholeBytes) {
  // 38400 bps: one byte is 208.33 µs, and the helper must never round below that.
  EXPECT_GE(soft_phy_air_time_us(1), 208u);
  EXPECT_GE(soft_phy_air_time_us(48), 10000u) << "the fixed-length RX window costs a full 10 ms";
  EXPECT_EQ(soft_phy_air_time_us(1024), 213334u) << "a 1024-byte wake-up preamble must not wrap the arithmetic";
  EXPECT_LT(soft_phy_air_time_us(22 + SOFT_PHY_EARLY_READ_MARGIN_BYTES), soft_phy_air_time_us(48))
      << "a 15-byte frame must complete well before the fixed-length window would";
}

TEST(SoftPhy, Io868AirTimeCountsPreambleSyncAndCodedFrame) {
  // A 13-byte frame plus CRC is 15 UART cells = 150 bits = 19 bytes; plus 3 sync bytes.
  EXPECT_EQ(io868_tx_air_time_us(1024, 13, SOFT_PHY_PREAMBLE_BITS_PER_BYTE), soft_phy_air_time_us(1024 + 3 + 19));
  EXPECT_GT(io868_tx_air_time_us(1024, 13, SOFT_PHY_PREAMBLE_BITS_PER_BYTE), 217000u)
      << "a wake-up try is ~218 ms on air, not ~330";
  EXPECT_LT(io868_tx_air_time_us(1024, 13, SOFT_PHY_PREAMBLE_BITS_PER_BYTE), 219000u);
  EXPECT_LT(io868_tx_air_time_us(MOCK_START_PREAMBLE, 13, SOFT_PHY_PREAMBLE_BITS_PER_BYTE), 16000u)
      << "a start preamble is ~10 ms on air, ~14.6 ms with the sync word and a 13-byte frame";
}

/// The budget estimate a soft-PHY driver reports is the shared 868 model, for its config's preamble.
TEST(RadioSX1262, TxAirTimeIsTheIo868Model) {
  ScriptedSpi spi;
  MockPin rst, dio1, busy(false);
  TestableRadioSX1262 radio(&spi, &rst, &dio1, &busy, 0, 0);
  RadioTxConfig cfg{};
  cfg.preamble_len = TEST_LONG_PREAMBLE_BYTES;
  EXPECT_EQ(radio.tx_air_time_us(13, cfg),
            io868_tx_air_time_us(TEST_LONG_PREAMBLE_BYTES, 13, SOFT_PHY_PREAMBLE_BITS_PER_BYTE));
  cfg.preamble_len = SHORT_PREAMBLE;
  EXPECT_EQ(radio.tx_air_time_us(20, cfg), io868_tx_air_time_us(SHORT_PREAMBLE, 20, SOFT_PHY_PREAMBLE_BITS_PER_BYTE));
}

TEST(RadioSX1262, EarlyCompletionIsOptInPerChip) {
  // The base class default keeps a chip on the RX_DONE path until it declares its buffer
  // readable mid-reception; SX1262 opts in with the RX base it already programs.
  MockSpi spi;
  MockPin rst, dio1, busy(false);
  OffsetProbeRadioSX1262 radio(&spi, &rst, &dio1, &busy, 0, 0);
  EXPECT_EQ(radio.early_rx_read_offset(), SX1262_RX_BUFFER_BASE);
}

// ============================================================================
// Idle-path hop holdoff (issue #81): check_for_packet()'s sync-without-RX_DONE branch must arm
// reception_in_progress() so ExchangeEngine::maybe_hop() does not retune under a frame that is
// still arriving. The drop-the-holdoff-again-on-completion half is now covered for both chips by
// SoftPhyDriver.ResetRxStateClearsHopHoldoff in tests/radio/radio_soft_phy_shared_test.cpp.
// ============================================================================

TEST(RadioSX1262, CheckForPacketSyncWithoutRxDoneArmsHopHoldoff) {
  MockSpi spi;
  MockPin rst, dio1, busy(false);
  TestableRadioSX1262 radio(&spi, &rst, &dio1, &busy, 0, 0);
  radio.mark_dio_fired_from_isr();
  radio.set_irq_sequence({SX1262_IRQ_SYNC_WORD_VALID});

  RadioRxPacket packet{};
  bool ok = radio.check_for_packet(packet);

  EXPECT_FALSE(ok) << "SYNC_WORD_VALID without RX_DONE is not a complete packet yet";
  EXPECT_TRUE(radio.reception_in_progress())
      << "the sync-without-RX_DONE branch must record the reception so the idle-path hop holds off";
}

TEST(SoftPhy, EncodePadsTrailingIdleBitsHigh) {
  // 3 bytes = 30 bits = 4 encoded bytes (32 bits), so 2 bits of the last byte are line-idle time
  // rather than data. They must go out as idle-high, not as a spurious start bit.
  const uint8_t data[3] = {0x00, 0xFF, 0x5A};
  uint8_t encoded[RADIO_PACKET_BUFFER_SIZE] = {0};
  const uint8_t encoded_len = uart_encode_packet(data, sizeof(data), encoded, sizeof(encoded));
  ASSERT_EQ(encoded_len, 4);

  const uint16_t data_bits = sizeof(data) * UART_CELL_BITS;
  for (uint16_t pos = data_bits; pos < static_cast<uint16_t>(encoded_len) * 8; pos++) {
    const uint8_t bit = (encoded[pos / 8] >> (7 - (pos % 8))) & 0x01;
    EXPECT_EQ(bit, 1) << "trailing bit " << pos << " must idle high";
  }

  // Padding must not disturb the cells themselves: the stream still round-trips.
  uint8_t decoded[RADIO_PACKET_BUFFER_SIZE] = {0};
  ASSERT_EQ(decode_uart_probe(encoded, encoded_len, 0, decoded, sizeof(decoded)), sizeof(data));
  EXPECT_EQ(memcmp(decoded, data, sizeof(data)), 0);
}

TEST(SoftPhy, EncodeLeavesNoPaddingWhenCellsFillWholeBytes) {
  // 4 bytes = 40 bits = exactly 5 encoded bytes, so there is nothing to pad and the last bit
  // written is the frame's own stop bit.
  const uint8_t data[4] = {0xC8, 0x00, 0x12, 0x34};
  uint8_t encoded[RADIO_PACKET_BUFFER_SIZE] = {0};
  ASSERT_EQ(uart_encode_packet(data, sizeof(data), encoded, sizeof(encoded)), 5);

  uint8_t decoded[RADIO_PACKET_BUFFER_SIZE] = {0};
  ASSERT_EQ(decode_uart_probe(encoded, 5, 0, decoded, sizeof(decoded)), sizeof(data));
  EXPECT_EQ(memcmp(decoded, data, sizeof(data)), 0);
}

// ============================================================================
// Post-TX re-arm: the peer can answer within a millisecond or two of our carrier dropping, so the
// path back into RX carries only what it must. SetStandby is redundant (SetRxTxFallbackMode puts
// the chip in standby the instant TxDone fires) and the buffer base has not moved since init.
// ============================================================================

// Raises the TxDone interrupt the moment SetTx is issued. send_packet() clears the DIO latch
// immediately before arming, so a flag set beforehand is discarded — the interrupt has to arrive
// after. This is the only way to reach send_packet()'s success path in a synchronous host test,
// and the post-TX re-arm runs nowhere else.
class TxCompletingRadioSX1262 : public TestableRadioSX1262 {
 public:
  using TestableRadioSX1262::TestableRadioSX1262;

 protected:
  void start_tx() override {
    TestableRadioSX1262::start_tx();
    this->mark_dio_fired_from_isr();
  }
};

TEST(RadioSX1262, PostTxRearmSkipsRedundantStandbyAndBufferBase) {
  ScriptedSpi spi;
  MockPin rst, dio1, busy(false);
  TxCompletingRadioSX1262 radio(&spi, &rst, &dio1, &busy, 0, 0);
  radio.set_irq_sequence({SX1262_IRQ_TX_DONE});

  const uint8_t frame[] = {0xC8, 0x00, 0xAA, 0xBB, 0xCC, 0xC0, 0xFF, 0xEE, 0x31};
  RadioTxConfig cfg;
  cfg.freq_hz = FREQ_CH2;
  cfg.preamble_len = SHORT_PREAMBLE;
  ASSERT_TRUE(radio.send_packet(frame, sizeof(frame), cfg).sent()) << "TxDone was driven, so this must succeed";

  int set_tx_idx = -1;
  for (size_t i = 0; i < spi.transactions().size(); i++) {
    if (!spi.transactions()[i].empty() && spi.transactions()[i][0] == SX1262_SET_TX) {
      set_tx_idx = static_cast<int>(i);
      break;
    }
  }
  ASSERT_GE(set_tx_idx, 0);

  // Everything after SetTx is the re-arm path.
  int standby = 0, buffer_base = 0, packet_params = 0, set_rx = 0;
  for (size_t i = static_cast<size_t>(set_tx_idx) + 1; i < spi.transactions().size(); i++) {
    const auto &tx = spi.transactions()[i];
    if (tx.empty())
      continue;
    if (tx[0] == SX1262_SET_STANDBY)
      standby++;
    else if (tx[0] == SX1262_SET_BUFFER_BASE_ADDRESS)
      buffer_base++;
    else if (tx[0] == SX1262_SET_PACKET_PARAMS)
      packet_params++;
    else if (tx[0] == SX1262_SET_RX)
      set_rx++;
  }

  EXPECT_EQ(standby, 0) << "the chip is already in standby via SetRxTxFallbackMode when TxDone fires";
  EXPECT_EQ(buffer_base, 0) << "the RX buffer base was written at init and has not moved";
  EXPECT_EQ(packet_params, 1) << "RX packet params must be restored — the transmission overwrote them";
  EXPECT_EQ(set_rx, 1) << "and the radio must actually re-enter RX";
}

// ============================================================================
// init()/configure_radio_() register-programming tests.
//
// Until now, nothing exercised RadioSX1262::init() end to end (unlike RadioLR1121, which has
// GetVersionTransactionBytes/InitSequenceOrder/etc.) — the 2026-08-22 preamble-unmask fix
// (SX1262_IRQ_ACTIVITY_MASK / irqMask 0x004B -> 0x004F) landed with unit coverage for the
// *consuming* logic (poll_until_activity_ treating a bare preamble as non-terminal) but nothing
// pinning that configure_radio_() actually programs the chip that way. These tests close that gap.
// ============================================================================

TEST(RadioSX1262, InitSucceeds) {
  ScriptedSpi spi;
  MockPin rst, dio1, busy(false);
  TestableRadioSX1262 radio(&spi, &rst, &dio1, &busy, 0, 0);

  EXPECT_TRUE(radio.init());
  EXPECT_FALSE(radio.is_failed());
}

TEST(RadioSX1262, InitFailsOnBusyTimeout) {
  // BUSY pin held permanently high simulates a dead/unresponsive chip: init()'s very first SPI
  // transaction blocks in wait_busy_() until SX1262_BUSY_TIMEOUT_MS elapses, which is the only way
  // init() itself can return false.
  ScriptedSpi spi;
  MockPin rst, dio1, busy(true);
  TestableRadioSX1262 radio(&spi, &rst, &dio1, &busy, 0, 0);

  EXPECT_FALSE(radio.init());
  EXPECT_TRUE(radio.is_failed());
}

TEST(RadioSX1262, InitProgramsIrqMaskWithPreambleDetectedButNotDio1) {
  // PreambleDetected (bit 2, 0x0004) must be unmasked in irqMask so is_preamble_detected() can
  // ever see it on real hardware, but left OUT of dio1Mask so the ISR still only wakes on a
  // terminal event, not on every preamble.
  ScriptedSpi spi;
  MockPin rst, dio1, busy(false);
  TestableRadioSX1262 radio(&spi, &rst, &dio1, &busy, 0, 0);

  ASSERT_TRUE(radio.init());

  int irq_params_idx = -1;
  for (size_t i = 0; i < spi.transactions().size(); i++) {
    if (!spi.transactions()[i].empty() && spi.transactions()[i][0] == SX1262_SET_DIO_IRQ_PARAMS) {
      irq_params_idx = static_cast<int>(i);
      break;
    }
  }
  ASSERT_GE(irq_params_idx, 0) << "SetDioIrqParams must be issued during init()";

  const auto &tx = spi.transactions()[irq_params_idx];
  ASSERT_EQ(tx.size(), 9u) << "opcode(1) + irqMask(2) + dio1Mask(2) + dio2Mask(2) + dio3Mask(2)";
  const uint16_t irq_mask = (static_cast<uint16_t>(tx[1]) << 8) | tx[2];
  const uint16_t dio1_mask = (static_cast<uint16_t>(tx[3]) << 8) | tx[4];

  EXPECT_EQ(irq_mask & 0x0004, 0x0004u) << "irqMask must unmask PreambleDetected (bit 2)";
  EXPECT_EQ(irq_mask, 0x004F) << "irqMask: TxDone|RxDone|PreambleDetected|SyncWordValid|CrcErr";
  EXPECT_EQ(dio1_mask, 0x004B) << "dio1Mask must stay narrower than irqMask — PreambleDetected must not wake the ISR";
}

TEST(RadioSX1262, InitWritesExpectedSyncWordRegister) {
  ScriptedSpi spi;
  MockPin rst, dio1, busy(false);
  TestableRadioSX1262 radio(&spi, &rst, &dio1, &busy, 0, 0);

  ASSERT_TRUE(radio.init());

  int sync_word_idx = -1;
  for (size_t i = 0; i < spi.transactions().size(); i++) {
    const auto &tx = spi.transactions()[i];
    if (tx.size() >= 3 && tx[0] == SX1262_WRITE_REGISTER && tx[1] == ((SX1262_REG_SYNC_WORD >> 8) & 0xFF) &&
        tx[2] == (SX1262_REG_SYNC_WORD & 0xFF)) {
      sync_word_idx = static_cast<int>(i);
      break;
    }
  }
  ASSERT_GE(sync_word_idx, 0) << "the sync-word register must be written during init()";

  // Payload starts after opcode(1) + address(2); see SyncWordDerivation
  // (tests/radio/radio_soft_phy_test.cpp) for where this specific value comes from.
  const auto &tx = spi.transactions()[sync_word_idx];
  ASSERT_GE(tx.size(), 6u);
  EXPECT_EQ(tx[3], 0x57);
  EXPECT_EQ(tx[4], 0xFD);
  EXPECT_EQ(tx[5], 0x99);
}

// ============================================================================
// Front-end module (FEM) mode-pin control (ADR 0035)
// ============================================================================
//
// "Mode pin" is fem_pa_pin_: CPS on GC1109 (V4.2), CTX on KCT8103L (V4.3), the LNA-control pin on
// XY16P35 (T-Beam 1W). The rule is *not* the same for all three profiles: GC1109/KCT8103L share
// one polarity (HIGH for the duration of a transmission, LOW at every other moment), XY16P35
// inverts it. These tests parameterise over all three profiles, asserting each iteration's
// expected level explicitly, rather than assuming a single shared polarity.
// ============================================================================

TEST(RadioSX1262Fem, NoneProfileKeepsLegacyStaticHighModePinBehaviour) {
  // FemProfile::NONE (the default) must keep every configured FEM pin's *level* exactly as before:
  // strap HIGH once at init and never touch fem_pa_pin_ again. This is what protects the general
  // population it exists for: a bare SX1262 with no FEM, or any raw-pin config with no `fem:` set
  // at all, from any behaviour change. The init *order* is not preserved byte-for-byte — it was
  // corrected to vfem -> fem_en -> mode for every FEM config, this one included, per the
  // GC1109/KCT8103L datasheets' power-on sequencing requirement (applied uniformly to every
  // profile, since it is harmless where it isn't strictly needed) — so this test pins that too,
  // rather than only the levels.
  ScriptedSpi spi;
  MockPin rst, dio1, busy(false);
  FemPin fem_en(&spi), vfem(&spi), mode(&spi);
  TestableRadioSX1262 radio(&spi, &rst, &dio1, &busy, 0, 0, &fem_en, &vfem, &mode);

  ASSERT_TRUE(radio.init());
  ASSERT_EQ(fem_en.writes().size(), 1u);
  ASSERT_EQ(vfem.writes().size(), 1u);
  ASSERT_EQ(mode.writes().size(), 1u);
  EXPECT_TRUE(fem_en.writes()[0].first);
  EXPECT_TRUE(vfem.writes()[0].first);
  EXPECT_TRUE(mode.writes()[0].first) << "legacy raw-pin configs must still strap the mode pin HIGH once";
  EXPECT_LE(vfem.writes()[0].second, fem_en.writes()[0].second) << "power-on sequencing: VFEM before CSD";
  EXPECT_LE(fem_en.writes()[0].second, mode.writes()[0].second) << "power-on sequencing: CSD before the mode pin";

  const uint8_t frame[] = {0xC8, 0x00, 0xAA, 0xBB, 0xCC, 0xC0, 0xFF, 0xEE, 0x31};
  RadioTxConfig cfg;
  cfg.freq_hz = FREQ_CH2;
  cfg.preamble_len = SHORT_PREAMBLE;
  radio.send_packet(frame, sizeof(frame), cfg);  // times out waiting for TX_DONE; harmless here
  radio.set_mode_rx();
  radio.set_mode_standby();
  radio.change_frequency(FREQ_CH3);

  EXPECT_EQ(mode.writes().size(), 1u)
      << "FemProfile::NONE must never touch the mode pin again after its single init()-time strap";
}

TEST(RadioSX1262Fem, ProfileSetDrivesModePinAcrossTheFullLifecycle) {
  for (const FemProfile profile : {FemProfile::GC1109, FemProfile::KCT8103L, FemProfile::XY16P35}) {
    const char *name = profile == FemProfile::GC1109     ? "gc1109"
                       : profile == FemProfile::KCT8103L ? "kct8103l"
                                                         : "xy16p35";
    SCOPED_TRACE(name);
    // GC1109/KCT8103L: HIGH is TX-active. XY16P35: LOW is TX-active (inverted "LNA Ctrl" sense).
    const bool tx_active_level = profile != FemProfile::XY16P35;

    ScriptedSpi spi;
    MockPin rst, dio1, busy(false);
    FemPin fem_en(&spi), vfem(&spi), mode(&spi);
    TestableRadioSX1262 radio(&spi, &rst, &dio1, &busy, 0, 0, &fem_en, &vfem, &mode, profile);

    // --- init(): vfem -> fem_en -> mode, mode pin starts at its receive/idle level. ---
    ASSERT_TRUE(radio.init());
    ASSERT_EQ(vfem.writes().size(), 1u);
    ASSERT_EQ(fem_en.writes().size(), 1u);
    ASSERT_EQ(mode.writes().size(), 1u);
    EXPECT_TRUE(vfem.writes()[0].first);
    EXPECT_TRUE(fem_en.writes()[0].first);
    EXPECT_EQ(mode.writes()[0].first, !tx_active_level)
        << "a configured profile must start the mode pin at its receive/idle level";
    EXPECT_LE(vfem.writes()[0].second, fem_en.writes()[0].second) << "power-on sequencing: VFEM before CSD";
    EXPECT_LE(fem_en.writes()[0].second, mode.writes()[0].second) << "power-on sequencing: CSD before the mode pin";

    // --- TX + timeout: before_tx_arm() drives the mode pin to its TX-active level immediately
    // before SetTx. This host harness can never inject a TX_DONE IRQ, so send_packet() also
    // always runs its timeout branch (end_timed_out_tx_(): standby, then back to RX). One call
    // therefore exercises both "TX drives the mode pin to its TX-active level" and "a TX timeout
    // leaves it at the idle level again": without that a timed-out TX would strand a board in its
    // TX-active FEM state indefinitely.
    const uint8_t frame[] = {0xC8, 0x00, 0xAA, 0xBB, 0xCC, 0xC0, 0xFF, 0xEE, 0x31};
    RadioTxConfig cfg;
    cfg.freq_hz = FREQ_CH2;
    cfg.preamble_len = SHORT_PREAMBLE;
    EXPECT_FALSE(radio.send_packet(frame, sizeof(frame), cfg).sent())
        << "no TX_DONE IRQ is ever injected in this harness";

    const int set_tx_idx = last_tx_with_opcode(spi, SX1262_SET_TX);
    ASSERT_GE(set_tx_idx, 0);
    // The most recent mode-pin write at or before SetTx's transaction index must be the
    // before_tx_arm() TX-active transition — <= rather than == so this doesn't hard-code exactly
    // which transaction start_tx() itself issues first, only that nothing after before_tx_arm()
    // undoes it.
    const auto tx_write = std::find_if(mode.writes().rbegin(), mode.writes().rend(),
                                       [&](const auto &w) { return w.second <= static_cast<size_t>(set_tx_idx); });
    ASSERT_NE(tx_write, mode.writes().rend()) << "before_tx_arm() must drive the mode pin before SetTx";
    EXPECT_EQ(tx_write->first, tx_active_level) << "TX must drive the mode pin to its TX-active level";

    bool workaround_seen = false;
    for (const auto &wtx : spi.transactions()) {
      if (wtx.size() == 4 && wtx[0] == SX1262_WRITE_REGISTER &&
          wtx[1] == static_cast<uint8_t>(SX1262_REG_TX_MODULATION >> 8) &&
          wtx[2] == static_cast<uint8_t>(SX1262_REG_TX_MODULATION)) {
        workaround_seen = (wtx[3] & SX1262_TX_MODULATION_GFSK_BIT) != 0;
        break;
      }
    }
    EXPECT_TRUE(workaround_seen) << "the TX modulation-quality erratum workaround must still run";

    EXPECT_EQ(mode.writes().back().first, !tx_active_level) << "a TX timeout must leave the mode pin at its idle level";

    // --- RX: set_mode_rx() drives the mode pin to its idle level before SetRx. ---
    const size_t writes_before_rx = mode.writes().size();
    radio.set_mode_rx();
    const int set_rx_idx = last_tx_with_opcode(spi, SX1262_SET_RX);
    ASSERT_GE(set_rx_idx, 0);
    ASSERT_EQ(mode.writes().size(), writes_before_rx + 1);
    EXPECT_EQ(mode.writes().back().first, !tx_active_level)
        << "set_mode_rx() must drive the mode pin to its idle level";
    EXPECT_LE(mode.writes().back().second, static_cast<size_t>(set_rx_idx)) << "the mode pin must drop before SetRx";

    // --- Standby: set_mode_standby() must also drive the mode pin to its idle level. ---
    radio.set_mode_standby();
    EXPECT_EQ(mode.writes().back().first, !tx_active_level)
        << "set_mode_standby() must also drive the mode pin to its idle level";

    // --- change_frequency(): still at its idle level at the end. ---
    radio.change_frequency(FREQ_CH3);
    EXPECT_EQ(mode.writes().back().first, !tx_active_level)
        << "change_frequency() must leave the mode pin at its idle level";
  }
}

TEST(RadioSX1262Fem, TxActiveLevelMatchesEachProfilesPolarity) {
  // fem_tx_active_level_()'s three-way mapping, asserted directly rather than only observed
  // through pin writes above -- the one place a future profile could get the polarity backwards
  // with nothing else catching it before a bench.
  ScriptedSpi spi;
  MockPin rst, dio1, busy(false);
  FemPin fem_en(&spi), vfem(&spi), mode(&spi);

  TestableRadioSX1262 gc1109(&spi, &rst, &dio1, &busy, 0, 0, &fem_en, &vfem, &mode, FemProfile::GC1109);
  EXPECT_TRUE(gc1109.fem_tx_active_level_for_test());

  TestableRadioSX1262 kct8103l(&spi, &rst, &dio1, &busy, 0, 0, &fem_en, &vfem, &mode, FemProfile::KCT8103L);
  EXPECT_TRUE(kct8103l.fem_tx_active_level_for_test());

  TestableRadioSX1262 xy16p35(&spi, &rst, &dio1, &busy, 0, 0, &fem_en, &vfem, &mode, FemProfile::XY16P35);
  EXPECT_FALSE(xy16p35.fem_tx_active_level_for_test());
}

TEST(RadioSX1262Fem, ConfigurationAfterAChipResetEntersRxWithTheModePinAtItsReceiveLevel) {
  // The configuration ends in a raw SetRx that does not drive the mode pin itself, and after the
  // transmission the pin is still at its TX-active level: the restore must drop it first, or the
  // receiver would listen through a front-end module set to transmit.
  ScriptedSpi spi;
  MockPin rst, dio1, busy(false);
  FemPin fem_en(&spi), vfem(&spi), mode(&spi);
  TestableRadioSX1262 radio(&spi, &rst, &dio1, &busy, 0, 0, &fem_en, &vfem, &mode, FemProfile::GC1109);
  ASSERT_TRUE(radio.init());
  radio.force_chip_reset_verdict(true);
  const uint8_t frame[] = {0xC8, 0x00, 0xAA, 0xBB, 0xCC, 0xC0, 0xFF, 0xEE, 0x31};
  RadioTxConfig cfg;
  cfg.preamble_len = SHORT_PREAMBLE;
  EXPECT_FALSE(radio.send_packet(frame, sizeof(frame), cfg).sent());

  const auto &txs = spi.transactions();
  const int set_tx = last_tx_with_opcode(spi, SX1262_SET_TX);
  ASSERT_GE(set_tx, 0);
  int first_set_rx = -1;
  for (size_t i = static_cast<size_t>(set_tx); i < txs.size(); i++) {
    if (!txs[i].empty() && txs[i][0] == SX1262_SET_RX) {
      first_set_rx = static_cast<int>(i);
      break;
    }
  }
  ASSERT_GT(first_set_rx, set_tx) << "the configuration ends in RX";
  const auto before_rx = std::find_if(mode.writes().rbegin(), mode.writes().rend(),
                                      [&](const auto &w) { return w.second <= static_cast<size_t>(first_set_rx); });
  ASSERT_NE(before_rx, mode.writes().rend());
  EXPECT_FALSE(before_rx->first) << "GC1109: the mode pin is LOW (receive) before the configuration's SetRx";
}

// ============================================================================
// FEM receive gain: RSSI is reported at the antenna, not at the radio's input
// ============================================================================

namespace {
struct FemRxGainCase {
  FemProfile profile;
  int gain_db;
};
// The figures are the documented per-profile gains (see SX1262_FEM_RX_GAIN_* in radio_sx1262.cpp).
constexpr FemRxGainCase kFemRxGainCases[] = {
    {FemProfile::NONE, 0},
    {FemProfile::GC1109, 15},
    {FemProfile::KCT8103L, 25},
    {FemProfile::XY16P35, 0},
};
}  // namespace

TEST(RadioSX1262FemRxGain, ProfileGainsAreTheDocumentedFigures) {
  for (const auto &c : kFemRxGainCases)
    EXPECT_EQ(sx1262_fem_rx_gain(c.profile).db, c.gain_db) << "profile " << static_cast<int>(c.profile);
}

TEST(RadioSX1262FemRxGain, EveryProfileStatesItsBasisForTheDump) {
  for (const auto &c : kFemRxGainCases) {
    ASSERT_NE(sx1262_fem_rx_gain(c.profile).basis, nullptr);
    EXPECT_GT(std::string(sx1262_fem_rx_gain(c.profile).basis).size(), 0u);
  }
}

TEST(RadioSX1262FemRxGain, LiveRssiHasTheFrontEndGainRemoved) {
  for (const auto &c : kFemRxGainCases) {
    ScriptedSpi spi;
    MockPin rst, dio1, busy(false);
    FemPin fem_en(&spi), vfem(&spi), mode(&spi);
    TestableRadioSX1262 radio(&spi, &rst, &dio1, &busy, 0, 0, &fem_en, &vfem, &mode, c.profile);
    spi.queue_responses({0x00, 0x00, 100});  // GetRssiInst: raw 100 = -50 dBm at the radio's input

    EXPECT_EQ(radio.read_rssi(), -50 - c.gain_db) << "profile " << static_cast<int>(c.profile);
  }
}

TEST(RadioSX1262FemRxGain, PacketRssiHasTheFrontEndGainRemovedToo) {
  // Live and per-packet readings must share one scale: the RSSI sensors use the packet value, LBT
  // the live one, and a board's numbers are only comparable if both drop the same gain.
  for (const auto &c : kFemRxGainCases) {
    ScriptedSpi spi;
    MockPin rst, dio1, busy(false);
    FemPin fem_en(&spi), vfem(&spi), mode(&spi);
    TestableRadioSX1262 radio(&spi, &rst, &dio1, &busy, 0, 0, &fem_en, &vfem, &mode, c.profile);
    spi.queue_responses({0x00, 0x00, 0x00, 76, 0x00});  // GetPacketStatus: rssi_sync raw 76 = -38 dBm

    radio.fill_capture_for_test();

    EXPECT_EQ(radio.get_last_capture().rssi_dbm, -38 - c.gain_db) << "profile " << static_cast<int>(c.profile);
  }
}

TEST(RadioSX1262FemRxGain, KctReadingAtTheMeasuredBenchLevelMatchesAFrontEndlessBoard) {
  // The measurement behind the KCT8103L figure: the same dimmer read about -36.5 dBm on a V4.3 and
  // -61 dBm on a V3. After removing the gain the V4.3 lands within the +/-4 dB the figure claims.
  ScriptedSpi spi;
  MockPin rst, dio1, busy(false);
  FemPin fem_en(&spi), vfem(&spi), mode(&spi);
  TestableRadioSX1262 radio(&spi, &rst, &dio1, &busy, 0, 0, &fem_en, &vfem, &mode, FemProfile::KCT8103L);
  spi.queue_responses({0x00, 0x00, 0x00, 73, 0x00});  // raw 73 = -36 dBm (integer division truncates)

  radio.fill_capture_for_test();

  const int reading = radio.get_last_capture().rssi_dbm;
  EXPECT_NEAR(reading, -61, 4) << "gain-corrected V4.3 reading should sit near the V3's -61 dBm";
}

/// ADR 0097: a preamble is set as a duration; the soft PHY sends a raw byte stream, 8 bit periods
/// per programmed byte, so 10 ms is 48 bytes, and the response default is applied from tuning.
TEST(RadioSX1262, PreambleDurationsConvertAtEightBitsPerByte) {
  ScriptedSpi spi;
  MockPin rst, dio1, busy(false);
  TestableRadioSX1262 radio(&spi, &rst, &dio1, &busy, 0, 0);
  EXPECT_EQ(radio.preamble_bits_per_byte(), 8);
  EXPECT_EQ(radio.preamble_bytes_for_ms(START_PREAMBLE_MS), 48);
  EXPECT_EQ(radio.preamble_bytes_for_ms(LOW_POWER_WAKE_MS), 2448);
  EXPECT_EQ(radio.response_preamble(), MOCK_RESPONSE_PREAMBLE) << "the 3.5 ms default before any tuning is applied";
  TuningConfig tuning;
  tuning.response_preamble_ms = 10.0F;
  radio.apply_tuning(tuning);
  EXPECT_EQ(radio.response_preamble(), 48) << "apply_tuning converts response_preamble_ms";
}
