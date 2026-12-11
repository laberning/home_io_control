/// @file status_functional_parameter_test.cpp
/// @brief Tests for decode_status_functional_parameter() (proto_codecs.h): one of FP9-FP16 read from the reply to a
/// status read that announces it in its echo.

#include "proto_codecs.h"
#include "device_dhw.h"

#include "operating_status_reply.h"

#include <gtest/gtest.h>

#include <cstdint>

using namespace esphome::home_io_control;
using test::operating_reply;

TEST(StatusFunctionalParameter, AFunctionalParameterIsReadFromTheEchoItAnnounces) {
  uint16_t word = 0xFFFF;
  EXPECT_TRUE(decode_status_functional_parameter(operating_reply(0x4A00), DHW_FP_CAPABILITIES, word));
  EXPECT_EQ(word, 0x000C);
  EXPECT_TRUE(decode_status_functional_parameter(operating_reply(0x4A00), DHW_FP_OPERATING_MODE, word));
  EXPECT_EQ(word, 0x4A00);
  word = 0x1234;
  EXPECT_FALSE(decode_status_functional_parameter(operating_reply(0x4A00), 10, word)) << "FP10 is not in the echo 03";
  EXPECT_FALSE(decode_status_functional_parameter(operating_reply(0x4A00), 8, word)) << "an FPI1 parameter";
  EXPECT_FALSE(decode_status_functional_parameter(operating_reply(0x4A00), 17, word)) << "beyond FP16";
  EXPECT_EQ(word, 0x1234) << "untouched on failure";
}
