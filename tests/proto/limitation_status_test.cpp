/// @file limitation_status_test.cpp
/// @brief Tests for the limitation read decoders (proto_codecs.h).

#include "proto_codecs.h"
#include "proto_frame.h"
#include "payload_frame.h"

#include <gtest/gtest.h>

#include <cstdint>

using namespace esphome::home_io_control;

// ============================================================================
// LimitationStatus test suite
// ============================================================================
// decode_limitation_status() / decode_limitation_request() / limitation_time_seconds() against the
// two replies and two requests heard from a VELUX KLF 200 and a window (issue #98), plus the
// layout's boundaries. The rain-limited reply is a prediction from the KLF 200 API specification,
// not a capture, and its test names say so.

TEST(LimitationStatus, DecodesHeardReplyForUnlimitedMinimum) {
  LimitationStatus s;
  ASSERT_TRUE(decode_limitation_status(
      test::make_payload_frame(CMD_LIMITATION_STATUS_RESP, {0x00, 0x00, 0x00, 0x00, 0x00}), s));
  EXPECT_EQ(s.status_byte, 0x00);
  EXPECT_EQ(s.value_raw, 0x0000);
  EXPECT_EQ(s.originator, ORIGINATOR_LOCAL_USER);
  EXPECT_EQ(s.time_raw, 0x00);
}

TEST(LimitationStatus, KeepsTheBasicInfoByteRawAndSplitsIt) {
  // The Somfy awning's answer carries 05 in byte 0: result code 0, execution state 5 (ADR 0125).
  LimitationStatus s;
  ASSERT_TRUE(decode_limitation_status(
      test::make_payload_frame(CMD_LIMITATION_STATUS_RESP, {0x05, 0x00, 0x00, 0x00, 0x00}), s));
  EXPECT_EQ(s.status_byte, 0x05);
  EXPECT_EQ(result_code_of(s.status_byte), 0);
  EXPECT_EQ(execution_state_of(s.status_byte), ExecutionState::DONE);
  ASSERT_TRUE(decode_limitation_status(
      test::make_payload_frame(CMD_LIMITATION_STATUS_RESP, {0x2D, 0x00, 0x00, 0x00, 0x00}), s));
  EXPECT_EQ(result_code_of(s.status_byte), 5);
}

TEST(LimitationStatus, DecodesHeardReplyForUnlimitedMaximum) {
  LimitationStatus s;
  ASSERT_TRUE(decode_limitation_status(
      test::make_payload_frame(CMD_LIMITATION_STATUS_RESP, {0x00, 0xC8, 0x00, 0x00, 0x00}), s));
  EXPECT_EQ(s.value_raw, STATUS_POS_MAX);
}

TEST(LimitationStatus, DecodesOriginatorAndTimeWhenSet) {
  // Constructed, not captured: the value is what a rain-limited window reports, but the real reply
  // carries originator and time 00; this pins the decode of those two bytes when they are set.
  LimitationStatus s;
  ASSERT_TRUE(decode_limitation_status(
      test::make_payload_frame(CMD_LIMITATION_STATUS_RESP, {0x00, 0xBA, 0x00, 0x02, 0x1D}), s));
  EXPECT_EQ(s.value_raw, 0xBA00);
  EXPECT_EQ(s.originator, ORIGINATOR_RAIN_SENSOR);
  EXPECT_EQ(s.time_raw, 0x1D);
}

TEST(LimitationStatus, ReplyRejectsWrongLength) {
  LimitationStatus s;
  EXPECT_FALSE(
      decode_limitation_status(test::make_payload_frame(CMD_LIMITATION_STATUS_RESP, {0x00, 0xC8, 0x00, 0x00}), s));
  EXPECT_FALSE(decode_limitation_status(
      test::make_payload_frame(CMD_LIMITATION_STATUS_RESP, {0x00, 0xC8, 0x00, 0x00, 0x00, 0x00}), s));
  EXPECT_FALSE(decode_limitation_status(test::make_payload_frame(CMD_LIMITATION_STATUS_RESP, {}), s));
}

TEST(LimitationStatus, ReplyRejectsOtherCommand) {
  LimitationStatus s;
  EXPECT_FALSE(
      decode_limitation_status(test::make_payload_frame(CMD_LIMITATION_STATUS_REQ, {0x00, 0xC8, 0x00, 0x00, 0x00}), s));
}

TEST(LimitationStatus, DecodesHeardRequests) {
  LimitationType type = LimitationType::MAXIMUM;
  uint8_t param = 0xFF;
  ASSERT_TRUE(
      decode_limitation_request(test::make_payload_frame(CMD_LIMITATION_STATUS_REQ, {0x80, 0x00, 0x00}), type, param));
  EXPECT_EQ(type, LimitationType::MINIMUM);
  EXPECT_EQ(param, LIMITATION_PARAM_MP);
  ASSERT_TRUE(
      decode_limitation_request(test::make_payload_frame(CMD_LIMITATION_STATUS_REQ, {0xC0, 0x00, 0x00}), type, param));
  EXPECT_EQ(type, LimitationType::MAXIMUM);
}

TEST(LimitationStatus, RequestRejectsUnknownSelectorWrongLengthAndOtherCommand) {
  LimitationType type;
  uint8_t param = 0;
  EXPECT_FALSE(
      decode_limitation_request(test::make_payload_frame(CMD_LIMITATION_STATUS_REQ, {0x40, 0x00, 0x00}), type, param));
  EXPECT_FALSE(
      decode_limitation_request(test::make_payload_frame(CMD_LIMITATION_STATUS_REQ, {0x80, 0x00}), type, param));
  EXPECT_FALSE(
      decode_limitation_request(test::make_payload_frame(CMD_LIMITATION_STATUS_RESP, {0x80, 0x00, 0x00}), type, param));
}

TEST(LimitationStatus, TimeCodesCountThirtySecondSteps) {
  EXPECT_EQ(limitation_time_seconds(0), 30u);
  EXPECT_EQ(limitation_time_seconds(0x1D), 900u);
  EXPECT_EQ(limitation_time_seconds(LIMITATION_TIME_MAX_COUNTED), 253u * 30u);
}

TEST(LimitationStatus, TimeCodesAboveTheCountedRangeAreNotDurations) {
  EXPECT_EQ(limitation_time_seconds(LIMITATION_TIME_UNLIMITED), UINT32_MAX);
  EXPECT_EQ(limitation_time_seconds(254), 0u);
  EXPECT_EQ(limitation_time_seconds(255), 0u);
}

// ============================================================================
// LimitationEntry: the 7-byte answer to the remote's longer read (issue #272)
// ============================================================================
// The three answers below are from the issue: the rain-lock answer is also in the corpus (see
// corpus_limitation_entry_test.cpp), the second is in the issue's 2026-12-08 log attachment with replaced node
// addresses, and the all-zero one is quoted as value bytes only. They are vectors, not captures.

TEST(LimitationEntry, DecodesTheRainLockAnswer) {
  LimitationEntry e;
  ASSERT_TRUE(decode_limitation_entry(
      test::make_payload_frame(CMD_LIMITATION_STATUS_RESP, {0x00, 0xC8, 0x00, 0x00, 0x00, 0x02, 0x00}), e));
  EXPECT_EQ(e.status_byte, 0x00);
  EXPECT_EQ(e.value_raw, 0xC800);
  EXPECT_EQ(e.unknown_raw, 0x0000);
  EXPECT_EQ(e.originator, ORIGINATOR_RAIN_SENSOR);
  EXPECT_EQ(e.time_raw, 0x00);
}

TEST(LimitationEntry, DecodesTheOverrideAnswerOfTheSecondOverride) {
  // Issue #272, 326 s into the remote's override: the value byte reads the current 50 % limit, originator 1, time 18.
  LimitationEntry e;
  ASSERT_TRUE(decode_limitation_entry(
      test::make_payload_frame(CMD_LIMITATION_STATUS_RESP, {0x00, 0x64, 0x00, 0x00, 0x00, 0x01, 0x12}), e));
  EXPECT_EQ(e.value_raw, 0x6400);
  EXPECT_EQ(e.originator, ORIGINATOR_USER_REMOTE);
  EXPECT_EQ(limitation_time_seconds(e.time_raw), 570u);
}

TEST(LimitationEntry, DecodesTheAllZeroAnswerWithoutInventingAnOriginator) {
  // Issue #272 quotes one all-zero answer to selector 00; the decode keeps every byte as it is.
  LimitationEntry e;
  ASSERT_TRUE(decode_limitation_entry(
      test::make_payload_frame(CMD_LIMITATION_STATUS_RESP, {0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00}), e));
  EXPECT_EQ(e.value_raw, 0x0000);
  EXPECT_EQ(e.originator, ORIGINATOR_LOCAL_USER);
  EXPECT_EQ(e.time_raw, 0x00);
}

TEST(LimitationEntry, AnswerRejectsOtherLengthsAndOtherCommands) {
  LimitationEntry e;
  EXPECT_FALSE(
      decode_limitation_entry(test::make_payload_frame(CMD_LIMITATION_STATUS_RESP, {0x00, 0xC8, 0x00, 0x00, 0x00}), e));
  EXPECT_FALSE(decode_limitation_entry(
      test::make_payload_frame(CMD_LIMITATION_STATUS_RESP, {0x00, 0xC8, 0x00, 0x00, 0x00, 0x02, 0x00, 0x00}), e));
  EXPECT_FALSE(decode_limitation_entry(
      test::make_payload_frame(CMD_LIMITATION_STATUS_REQ, {0x00, 0xC8, 0x00, 0x00, 0x00, 0x02, 0x00}), e));
}

TEST(LimitationEntry, TheFiveByteDecoderStillRefusesTheSevenByteAnswer) {
  LimitationStatus s;
  EXPECT_FALSE(decode_limitation_status(
      test::make_payload_frame(CMD_LIMITATION_STATUS_RESP, {0x00, 0xC8, 0x00, 0x00, 0x00, 0x02, 0x00}), s))
      << "the rain rule reads 5-byte answers only";
}

TEST(LimitationEntry, RequestDecodesTheThreeHeardSelectorsOnly) {
  uint8_t selector = 0xFF;
  uint8_t param = 0xFF;
  for (const uint8_t heard : {0x00, 0x01, 0x40}) {
    ASSERT_TRUE(decode_limitation_entry_request(
        test::make_payload_frame(CMD_LIMITATION_STATUS_REQ, {heard, 0x00, 0x00}), selector, param));
    EXPECT_EQ(selector, heard);
    EXPECT_EQ(param, LIMITATION_PARAM_MP);
  }
  for (const uint8_t other : {0x02, 0x41, 0x80, 0xC0, 0xFF}) {
    EXPECT_FALSE(decode_limitation_entry_request(
        test::make_payload_frame(CMD_LIMITATION_STATUS_REQ, {other, 0x00, 0x00}), selector, param))
        << "selector " << static_cast<int>(other);
  }
  EXPECT_FALSE(decode_limitation_entry_request(test::make_payload_frame(CMD_LIMITATION_STATUS_REQ, {0x40, 0x00}),
                                               selector, param));
  EXPECT_FALSE(decode_limitation_entry_request(test::make_payload_frame(CMD_LIMITATION_STATUS_RESP, {0x40, 0x00, 0x00}),
                                               selector, param));
}
