/// @file stored_position_reply_test.cpp
/// @brief Tests for decode_stored_position_reply() (proto_codecs.h), the answer to a stored-position read or write.

#include "corpus_generated.h"
#include "corpus_test_helpers.h"
#include "payload_frame.h"
#include "proto_codecs.h"
#include "proto_constants.h"
#include "proto_device_model.h"
#include "proto_frame.h"

#include <gtest/gtest.h>

#include <cstdint>
#include <string>

using namespace esphome::home_io_control;

// ============================================================================
// StoredPositionReply test suite
// ============================================================================
// The 0x0D answers of the corpus as cases, each naming its capture, plus the inputs a decoder must refuse.

namespace {
IoFrame reply_of(std::initializer_list<uint8_t> data) { return test::make_payload_frame(CMD_PRIVATE2_RESP, data); }
}  // namespace

TEST(StoredPositionReply, DecodesTheShortReadsStoredPosition) {
  // somfy_awning_probe_private2_short_favorite_sx1262: 05 48 78 00 00
  StoredPositionReply r;
  ASSERT_TRUE(decode_stored_position_reply(reply_of({0x05, 0x48, 0x78, 0x00, 0x00}), r));
  EXPECT_EQ(r.result_code, 0);
  EXPECT_EQ(r.state, ExecutionState::DONE);
  ASSERT_TRUE(r.main_parameter.has_value());
  EXPECT_EQ(*r.main_parameter, 0x4878);
  EXPECT_FALSE(r.functional_parameter(1).has_value());
  EXPECT_EQ(r.fpi2, 0x00);
}

TEST(StoredPositionReply, DecodesTheAnswerWithNoStoredValueAsCode13) {
  // somfy_awning_probe_private2_short_index7_sx1262: 6D D4 00 00 00
  StoredPositionReply r;
  ASSERT_TRUE(decode_stored_position_reply(reply_of({0x6D, 0xD4, 0x00, 0x00, 0x00}), r));
  EXPECT_EQ(r.result_code, 13);
  EXPECT_EQ(r.result_code << 3 | static_cast<uint8_t>(r.state), 0x6D);
  EXPECT_STREQ(result_code_name(r.result_code), "ALIAS_INCOHERENCE");
  EXPECT_EQ(r.state, ExecutionState::DONE);
  EXPECT_FALSE(r.main_parameter.has_value());
}

TEST(StoredPositionReply, DecodesAnUnsetPositionWithCodeZeroAsNone) {
  // multi_somfy_probe_private2_short_form: 05 D4 00 00 00
  StoredPositionReply r;
  ASSERT_TRUE(decode_stored_position_reply(reply_of({0x05, 0xD4, 0x00, 0x00, 0x00}), r));
  EXPECT_EQ(r.result_code, 0);
  EXPECT_FALSE(r.main_parameter.has_value());
}

TEST(StoredPositionReply, DecodesTheLongReadsFunctionalParameterOne) {
  // multi_somfy_probe_private2_long_form: 05 D4 00 80 C8 00 00
  StoredPositionReply r;
  ASSERT_TRUE(decode_stored_position_reply(reply_of({0x05, 0xD4, 0x00, 0x80, 0xC8, 0x00, 0x00}), r));
  EXPECT_FALSE(r.main_parameter.has_value());
  ASSERT_TRUE(r.functional_parameter(1).has_value());
  EXPECT_EQ(*r.functional_parameter(1), 0xC800);
  EXPECT_FALSE(r.functional_parameter(2).has_value());
}

TEST(StoredPositionReply, DecodesTheWritesAcknowledgement) {
  // somfy_rs100_exchange_set_favorite_position_sx1276: 05 66 00 00 00
  StoredPositionReply r;
  ASSERT_TRUE(decode_stored_position_reply(reply_of({0x05, 0x66, 0x00, 0x00, 0x00}), r));
  ASSERT_TRUE(r.main_parameter.has_value());
  EXPECT_EQ(*r.main_parameter, 0x6600);
}

TEST(StoredPositionReply, DecodesTheClearedFavoriteAsTheClearValue) {
  // somfy_awning_exchange_clear_favorite_position_sx1262 and
  // somfy_awning_probe_private2_short_favorite_after_clear_sx1262: 05 D1 00 00 00, the acknowledgement of the clear and
  // the read after it.
  StoredPositionReply r;
  ASSERT_TRUE(decode_stored_position_reply(reply_of({0x05, 0xD1, 0x00, 0x00, 0x00}), r));
  EXPECT_EQ(r.result_code, 0);
  EXPECT_EQ(r.state, ExecutionState::DONE);
  EXPECT_EQ(r.main_parameter, std::optional<uint16_t>(STORED_POSITION_CLEARED));
  EXPECT_TRUE(r.favorite_cleared());
}

TEST(StoredPositionReply, OnlyTheClearValueCountsAsClearedAndNoStoredValueDoesNot) {
  StoredPositionReply r;
  ASSERT_TRUE(decode_stored_position_reply(reply_of({0x05, 0x48, 0x00, 0x00, 0x00}), r));
  EXPECT_FALSE(r.favorite_cleared()) << "a stored 36 % is a favorite";
  ASSERT_TRUE(decode_stored_position_reply(reply_of({0x05, 0xD4, 0x00, 0x00, 0x00}), r));
  EXPECT_FALSE(r.favorite_cleared()) << "D4 00 is no stored value, not a cleared one";
  ASSERT_TRUE(decode_stored_position_reply(reply_of({0x05, 0xD1, 0x01, 0x00, 0x00}), r));
  EXPECT_FALSE(r.favorite_cleared()) << "D1 01 is another value";
}

TEST(StoredPositionReply, DecodesEveryAnswerOfTheCorpus) {
  // Every CMD_PRIVATE2_RESP the corpus holds, so a new capture that does not fit the layout fails here.
  size_t answers = 0;
  for (const auto *capture : corpus_test::all_captures()) {
    for (size_t i = 0; i < capture->frame_count; i++) {
      const auto &cf = capture->frames[i];
      IoFrame frame{};
      if (!parse(cf.bytes, corpus_test::wire_len(cf), frame) || frame.cmd != CMD_PRIVATE2_RESP)
        continue;
      answers++;
      StoredPositionReply r;
      EXPECT_TRUE(decode_stored_position_reply(frame, r)) << capture->id << " frame " << i;
      // The Somfy devices answer state 5 (done), the VELUX window state 0 (velux_window_probe_metadata_replies).
      EXPECT_TRUE(r.state == ExecutionState::DONE || r.state == ExecutionState::NON_EXECUTING)
          << capture->id << " frame " << i;
      EXPECT_TRUE(r.result_code == 0 || r.result_code == 13) << capture->id << " frame " << i;
    }
  }
  EXPECT_GE(answers, 29u) << "the corpus held 29 stored-position answers when this test was written";
}

TEST(StoredPositionReply, DecodesTheVeluxWindowsAnswersWithState0) {
  // velux_window_probe_metadata_replies: 68 D4 00 00 00 (no value) and 00 BA 00 00 00 (vent position).
  StoredPositionReply r;
  ASSERT_TRUE(decode_stored_position_reply(reply_of({0x68, 0xD4, 0x00, 0x00, 0x00}), r));
  EXPECT_EQ(r.result_code, 13);
  EXPECT_EQ(r.state, ExecutionState::NON_EXECUTING);
  EXPECT_FALSE(r.main_parameter.has_value());
  ASSERT_TRUE(decode_stored_position_reply(reply_of({0x00, 0xBA, 0x00, 0x00, 0x00}), r));
  EXPECT_EQ(r.result_code, 0);
  EXPECT_EQ(r.state, ExecutionState::NON_EXECUTING);
  EXPECT_EQ(r.main_parameter, std::optional<uint16_t>(0xBA00));
}

TEST(StoredPositionReply, ReadsValuesInBitmapOrderAndKeepsTheSecondBitmap) {
  // Constructed: FP1 and FP3 announced, so two values in that order.
  StoredPositionReply r;
  ASSERT_TRUE(decode_stored_position_reply(reply_of({0x05, 0x10, 0x00, 0xA0, 0x11, 0x22, 0x33, 0x44, 0x00}), r));
  EXPECT_EQ(r.functional_parameter(1), std::optional<uint16_t>(0x1122));
  EXPECT_FALSE(r.functional_parameter(2).has_value());
  EXPECT_EQ(r.functional_parameter(3), std::optional<uint16_t>(0x3344));
  EXPECT_FALSE(r.functional_parameter(9).has_value()) << "a number outside FP1-FP8 has no value";
}

TEST(StoredPositionReply, RefusesAnotherCommand) {
  StoredPositionReply r;
  EXPECT_FALSE(
      decode_stored_position_reply(test::make_payload_frame(CMD_PRIVATE_RESP, {0x05, 0x48, 0x78, 0x00, 0x00}), r));
}

TEST(StoredPositionReply, RefusesATruncatedAnswer) {
  StoredPositionReply r;
  EXPECT_FALSE(decode_stored_position_reply(reply_of({}), r));
  EXPECT_FALSE(decode_stored_position_reply(reply_of({0x05, 0x48, 0x78, 0x00}), r)) << "no second bitmap";
}

TEST(StoredPositionReply, RefusesABitmapThatAnnouncesMoreValuesThanFollow) {
  StoredPositionReply r;
  EXPECT_FALSE(decode_stored_position_reply(reply_of({0x05, 0xD4, 0x00, 0x80, 0xC8}), r));
  EXPECT_FALSE(decode_stored_position_reply(reply_of({0x05, 0xD4, 0x00, 0x80, 0xC8, 0x00}), r))
      << "the value fits but the second bitmap is missing";
  EXPECT_FALSE(decode_stored_position_reply(reply_of({0x05, 0xD4, 0x00, 0xC0, 0xC8, 0x00, 0x00}), r))
      << "two values announced, one present";
}

TEST(StoredPositionReply, RefusesBytesAfterTheSecondBitmap) {
  StoredPositionReply r;
  EXPECT_FALSE(decode_stored_position_reply(reply_of({0x05, 0x48, 0x78, 0x00, 0x00, 0x00}), r));
}

TEST(StoredPositionReply, LeavesTheOutputUntouchedOnFailure) {
  StoredPositionReply r;
  r.result_code = 9;
  EXPECT_FALSE(decode_stored_position_reply(reply_of({0x05, 0xD4, 0x00, 0x80, 0xC8}), r));
  EXPECT_EQ(r.result_code, 9);
}
