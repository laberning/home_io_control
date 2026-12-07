/// @file corpus_rain_override_test.cpp
/// @brief The rain-override commands of the hub against the two frames a VELUX KLR 200 remote sends (issue #272).
///
/// After the user confirms the rain warning, the remote sends a command with functional parameter 9 set to 900 and, 50
/// ms later, a move to 50 %. The hub's builders must produce the same bytes, byte for byte.

#include "corpus_generated.h"
#include "corpus_test_helpers.h"
#include "proto_commands.h"
#include "proto_frame.h"

#include <gtest/gtest.h>

#include <cstring>

using namespace esphome::home_io_control;

namespace {

/// The remote D3ABA9 and the window 9592D3 of the capture.
constexpr uint8_t REMOTE[NODE_ID_SIZE] = {0xD3, 0xAB, 0xA9};
constexpr uint8_t WINDOW[NODE_ID_SIZE] = {0x95, 0x92, 0xD3};

/// Expect @p built to serialise to the same wire bytes as the captured frame @p captured.
template<size_t N> void expect_same_wire_bytes(const IoFrame &built, const uint8_t (&captured)[N]) {
  uint8_t built_bytes[64];
  const uint8_t built_len = serialize(built, built_bytes, sizeof(built_bytes));
  ASSERT_EQ(built_len, N);
  EXPECT_EQ(0, memcmp(built_bytes, captured, N));
}

}  // namespace

TEST(CorpusRainOverride, TheOverrideFrameIsTheFirstFrameOfTheRemote) {
  IoFrame built{};
  ASSERT_TRUE(create_execute_rain_override(built, REMOTE, WINDOW, false));
  expect_same_wire_bytes(built, corpus::velux_klr200_exchange_rain_override_execute_pair_frame0_bytes);
}

TEST(CorpusRainOverride, TheOpenFrameIsTheSecondFrameOfTheRemote) {
  IoFrame built{};
  ASSERT_TRUE(create_execute_main_parameter(built, REMOTE, WINDOW, false, RAIN_OVERRIDE_OPEN_POSITION_PERCENT));
  expect_same_wire_bytes(built, corpus::velux_klr200_exchange_rain_override_execute_pair_frame1_bytes);
}
