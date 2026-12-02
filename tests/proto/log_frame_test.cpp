/// @file log_frame_test.cpp
/// @brief Tests for log_frame() (log_frame.h): the line a frame on the wire is logged as, with and without its
/// preamble, for a frame too short to carry a command, for the longest frame and for a key transfer whose payload is
/// masked (ADR 0011). The function exists only in a build with `-DIOHOME_FRAME_LOG`, so the tests join the sanitized
/// frame-log binary by naming that switch here.

#include "log_frame.h"
#include "proto_constants.h"

#include "support/log_capture.h"

#include <gtest/gtest.h>

#include <array>
#include <cstdint>
#include <string>

using namespace esphome::home_io_control;

#ifdef IOHOME_FRAME_LOG

namespace {

constexpr uint32_t CHANNEL_HZ = 868950000;

/// The text of the one line @p log holds, which must be an `io_frame` INFO line.
std::string only_line(const test::LogCapture &log) {
  EXPECT_EQ(log.lines().size(), 1u);
  if (log.lines().size() != 1u)
    return {};
  EXPECT_EQ(log.lines()[0].tag, "io_frame");
  EXPECT_EQ(log.lines()[0].level, 'I');
  return log.lines()[0].text;
}

/// A frame of @p len bytes: the 9-byte header with @p ctrl1 and @p cmd, then counting payload bytes from 0xA0.
std::array<uint8_t, FRAME_MAX_WIRE_SIZE> frame_of(uint8_t len, uint8_t ctrl1, uint8_t cmd) {
  std::array<uint8_t, FRAME_MAX_WIRE_SIZE> bytes{};
  for (uint8_t i = 0; i < len; i++)
    bytes[i] = static_cast<uint8_t>(0xA0 + i);
  bytes[0] = 0x00;
  bytes[1] = ctrl1;
  bytes[FRAME_CMD_OFFSET] = cmd;
  return bytes;
}

}  // namespace

TEST(LogFrame, ATransmittedFrameWithAPreambleNamesItsLengthFrequencyPreambleCommandAndFlags) {
  test::LogCapture log(true);
  const auto frame = frame_of(FRAME_MIN_SIZE, CTRL1_ACK | CTRL1_BEACON, CMD_DISCOVER_REQ);

  log_frame("TX", frame.data(), FRAME_MIN_SIZE, CHANNEL_HZ, 320);

  const std::string line = only_line(log);
  EXPECT_EQ(line.rfind("TX [9 bytes] freq=868950000 preamble=320 cmd=", 0), 0u) << line;
  EXPECT_NE(line.find(std::string(" cmd=") + command_name(CMD_DISCOVER_REQ) + " [ACK][B]: 00 "), std::string::npos)
      << line;
  EXPECT_NE(line.find(": 00 "), std::string::npos) << "the bytes follow as spaced hex: " << line;
}

TEST(LogFrame, AReceivedFrameWithoutAPreambleLeavesThePreambleOut) {
  test::LogCapture log(true);
  const auto frame = frame_of(FRAME_MIN_SIZE, 0, CMD_DISCOVER_REQ);

  log_frame("RX", frame.data(), FRAME_MIN_SIZE, CHANNEL_HZ);

  const std::string line = only_line(log);
  EXPECT_EQ(line.rfind("RX [9 bytes] freq=868950000 cmd=", 0), 0u) << line;
  EXPECT_EQ(line.find("preamble="), std::string::npos) << line;
}

TEST(LogFrame, AFrameTooShortToCarryACommandIsLoggedWithItsBytesAndNoCommandName) {
  test::LogCapture log(true);
  const auto frame = frame_of(FRAME_MIN_SIZE, CTRL1_ACK, CMD_DISCOVER_REQ);

  log_frame("RX", frame.data(), FRAME_MIN_SIZE - 1, CHANNEL_HZ);

  const std::string line = only_line(log);
  EXPECT_EQ(line.rfind("RX [8 bytes] freq=868950000 cmd= : 00 10 ", 0), 0u) << "no command name and no flags: " << line;
  EXPECT_EQ(line.find("[ACK]"), std::string::npos) << line;
}

TEST(LogFrame, TheLongestFrameOnTheWireIsLoggedWithEveryByte) {
  test::LogCapture log(true);
  const auto frame = frame_of(FRAME_MAX_WIRE_SIZE, 0, CMD_DISCOVER_REQ);

  log_frame("RX", frame.data(), FRAME_MAX_WIRE_SIZE, CHANNEL_HZ);

  const std::string line = only_line(log);
  EXPECT_EQ(line.rfind("RX [40 bytes] freq=868950000 ", 0), 0u) << line;
  // The last byte of the frame is 0xA0 + 39 = 0xC7 and ends the line: nothing is cut off.
  EXPECT_EQ(line.substr(line.size() - 3), "C7 ") << line;
}

TEST(LogFrame, AKeyTransferLogsItsHeaderAndMasksThePayload) {
  test::LogCapture log(true);
  const uint8_t len = FRAME_MIN_SIZE + AES_KEY_SIZE;
  const auto frame = frame_of(len, 0, CMD_KEY_TRANSFER);

  log_frame("TX", frame.data(), len, CHANNEL_HZ, 320);

  const std::string line = only_line(log);
  // The 9-byte header stays readable: bytes 2 to 7 are 0xA2..0xA7, the masked count follows the command byte.
  EXPECT_NE(line.find(": 00 00 A2 A3 A4 A5 A6 A7 "), std::string::npos) << line;
  EXPECT_NE(line.find("[16 bytes masked]"), std::string::npos) << line;
  // The payload starts with byte 9 = 0xA9; none of its bytes may appear.
  EXPECT_EQ(line.find("A9 "), std::string::npos) << line;
  EXPECT_EQ(line.find("B8 "), std::string::npos) << line;
}

#endif  // IOHOME_FRAME_LOG
