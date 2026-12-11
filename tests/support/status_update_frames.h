#pragma once

/// @file status_update_frames.h
/// @brief Build a 2W frame with a given command and payload, for tests of status-update decoders and the
/// classification of an event report.

#include "proto_frame.h"

#include <gtest/gtest.h>

#include <cstdint>
#include <vector>

namespace test {

/// A frame with the given command and payload; endpoints are irrelevant to the decode.
inline esphome::home_io_control::IoFrame frame_with(uint8_t cmd, const std::vector<uint8_t> &payload) {
  using namespace esphome::home_io_control;
  IoFrame f{};
  init_frame(f, true, false, true, false);
  EXPECT_TRUE(set_cmd(f, cmd, payload.data(), static_cast<uint8_t>(payload.size())));
  return f;
}

}  // namespace test
