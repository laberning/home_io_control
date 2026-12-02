/// @file exchange_unparsable_frame_test.cpp
/// @brief A frame that arrives and does not parse is reported by the exchange engine: a warning in every build,
/// and under `-DIOHOME_FRAME_LOG` the frame's bytes as a debug line. The second line exists only in the frame-log
/// build, so this file joins the sanitized frame-log binary by naming that switch.

#include "hub_core.h"
#include "proto_commands.h"
#include "proto_frame.h"

#include "test_helpers.h"
#include "stubs/radio_test_common.h"
#include "support/log_capture.h"

#include <cstring>
#include <string>
#include <vector>

#include "exchange_fixture.h"

using namespace esphome::home_io_control;
using namespace exchange_test;

namespace {

/// The lines @p log holds that start with @p prefix, as text.
std::vector<test::LogCapture::Line> lines_starting_with(const test::LogCapture &log, const std::string &prefix) {
  std::vector<test::LogCapture::Line> found;
  for (const auto &line : log.lines()) {
    if (line.text.rfind(prefix, 0) == 0)
      found.push_back(line);
  }
  return found;
}

}  // namespace

TEST(ExchangeUnparsableFrame, AFrameTooShortToParseIsWarnedAboutWithItsLengthAndFrequencyInEveryBuild) {
  TestableComponent comp;
  comp.initialized_ = true;
  MockRadio radio;
  comp.radio_ = &radio;
  memcpy(comp.node_id_, test::OWN_ID, NODE_ID_SIZE);
  memcpy(comp.system_key_, test::TEST_SYSTEM_KEY, AES_KEY_SIZE);
  IoFrame request{};
  create_execute_position(request, comp.node_id_, test::DST_ID, false, 100);
  RadioRxPacket garbage{};
  garbage.len = 4;
  garbage.freq_hz = FREQ_CH2;
  radio.queue_rx(garbage);
  test::LogCapture log(true);

  IoFrame response{};
  comp.send_and_receive_(request, response, FREQ_CH2);

  const auto warnings = lines_starting_with(log, "Unparsable first response try=");
  ASSERT_EQ(warnings.size(), 1u);
  EXPECT_EQ(warnings[0].level, 'W');
  EXPECT_NE(warnings[0].text.find(": 4 bytes did not parse as a frame on "), std::string::npos) << warnings[0].text;
  EXPECT_EQ(warnings[0].text.substr(warnings[0].text.size() - 3), " Hz") << warnings[0].text;
}

#ifdef IOHOME_FRAME_LOG
TEST(ExchangeUnparsableFrame, TheBytesOfAnUnparsableFrameAreLoggedAsHexWhenTheFrameLogIsOn) {
  TestableComponent comp;
  comp.initialized_ = true;
  MockRadio radio;
  comp.radio_ = &radio;
  memcpy(comp.node_id_, test::OWN_ID, NODE_ID_SIZE);
  memcpy(comp.system_key_, test::TEST_SYSTEM_KEY, AES_KEY_SIZE);
  IoFrame request{};
  create_execute_position(request, comp.node_id_, test::DST_ID, false, 100);
  RadioRxPacket garbage{};
  garbage.len = 4;
  garbage.freq_hz = FREQ_CH2;
  const uint8_t bytes[4] = {0xDE, 0xAD, 0xBE, 0xEF};
  memcpy(garbage.data, bytes, sizeof(bytes));
  radio.queue_rx(garbage);
  test::LogCapture log(true);

  IoFrame response{};
  comp.send_and_receive_(request, response, FREQ_CH2);

  const auto raw = lines_starting_with(log, "  raw: ");
  ASSERT_EQ(raw.size(), 1u);
  EXPECT_EQ(raw[0].level, 'D');
  EXPECT_EQ(raw[0].text, "  raw: DE AD BE EF ");
}

TEST(ExchangeUnparsableFrame, AnUnparsableKeyTransferIsLoggedWithItsPayloadMasked) {
  TestableComponent comp;
  comp.initialized_ = true;
  MockRadio radio;
  comp.radio_ = &radio;
  memcpy(comp.node_id_, test::OWN_ID, NODE_ID_SIZE);
  memcpy(comp.system_key_, test::TEST_SYSTEM_KEY, AES_KEY_SIZE);
  IoFrame request{};
  create_execute_position(request, comp.node_id_, test::DST_ID, false, 100);
  // A key transfer whose length byte promises more than arrived does not parse; its payload must not be printed.
  RadioRxPacket garbage{};
  garbage.len = FRAME_MIN_SIZE + 4;
  garbage.freq_hz = FREQ_CH2;
  garbage.data[0] = 0x1F;  // declares 32 bytes
  garbage.data[FRAME_CMD_OFFSET] = CMD_KEY_TRANSFER;
  for (uint8_t i = FRAME_MIN_SIZE; i < garbage.len; i++)
    garbage.data[i] = 0xC5;
  radio.queue_rx(garbage);
  test::LogCapture log(true);

  IoFrame response{};
  comp.send_and_receive_(request, response, FREQ_CH2);

  const auto raw = lines_starting_with(log, "  raw: ");
  ASSERT_EQ(raw.size(), 1u);
  EXPECT_NE(raw[0].text.find("[4 bytes masked]"), std::string::npos) << raw[0].text;
  EXPECT_EQ(raw[0].text.find("C5"), std::string::npos) << raw[0].text;
}
#endif  // IOHOME_FRAME_LOG
