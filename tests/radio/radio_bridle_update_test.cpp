/// @file
/// @brief Tests of the pure rules of a Bridle firmware update (radio_bridle_update.h): where it starts, the image
///        check against board and protocol, the meaning of each answer and the chunking.

#include <gtest/gtest.h>

#include "radio_bridle_update.h"

using namespace esphome::home_io_control::bridle;

namespace {

ImageHeader header_for(const char *board, uint8_t major, uint8_t minor) {
  ImageHeader h;
  std::strncpy(h.board, board, IMAGE_STRING_BYTES);
  h.app_proto_major = major;
  h.app_proto_minor = minor;
  return h;
}

}  // namespace

TEST(BridleUpdateRules, StartsInTheLoaderAlreadyThereOrEntersOneTheLinkServes) {
  EXPECT_EQ(update_start(true, false, false, false), UpdateStart::ALREADY_IN_LOADER);
  EXPECT_EQ(update_start(false, false, true, true), UpdateStart::ENTER_LOADER);
  // No loader entry, or a loader that does not serve this link: no update.
  EXPECT_EQ(update_start(false, false, false, true), UpdateStart::NOT_UPDATABLE);
  EXPECT_EQ(update_start(false, false, true, false), UpdateStart::NOT_UPDATABLE);
}

TEST(BridleUpdateRules, AnApplicationTheHostRefusesIsAskedToEnterItsLoaderWithoutReadingItsCaps) {
  // Its caps and loader_link are not frozen, so whatever they say is ignored: only the frozen enter_loader is sent.
  EXPECT_EQ(update_start(false, true, false, false), UpdateStart::TRY_ENTER_LOADER);
  EXPECT_EQ(update_start(false, true, true, true), UpdateStart::TRY_ENTER_LOADER);
}

TEST(BridleUpdateRules, UnknownTypeAndUnsupportedAnswersToEnterLoaderMeanNoLoader) {
  EXPECT_TRUE(means_no_loader(ErrorCode::UNKNOWN_TYPE));
  EXPECT_TRUE(means_no_loader(ErrorCode::UNSUPPORTED));
  EXPECT_FALSE(means_no_loader(ErrorCode::MALFORMED));
}

TEST(BridleUpdateRules, ReplyWaitIsTheLoadersOwnLimitPlusTheMargin) {
  EXPECT_EQ(update_reply_wait_ms(0), UPDATE_REPLY_MARGIN_MS);
  EXPECT_EQ(update_reply_wait_ms(2000), 2000 + UPDATE_REPLY_MARGIN_MS);
  EXPECT_EQ(update_reply_wait_ms(65535), 65535u + UPDATE_REPLY_MARGIN_MS);  // no 16-bit overflow
}

TEST(BridleUpdateRules, AnImageForAnotherBoardIsRefused) {
  EXPECT_EQ(check_image(header_for("kite-a", PROTO_MAJOR, PROTO_MINOR), "kite-b"), ImageCheck::WRONG_BOARD);
  EXPECT_EQ(check_image(header_for("kite-a", PROTO_MAJOR, PROTO_MINOR), "kite-a"), ImageCheck::OK);
  // Byte for byte: a prefix is another board.
  EXPECT_EQ(check_image(header_for("kite-a", PROTO_MAJOR, PROTO_MINOR), "kite-a2"), ImageCheck::WRONG_BOARD);
}

TEST(BridleUpdateRules, AnApplicationThatStatesNoBoardIsNotChecked) {
  EXPECT_EQ(check_image(header_for("kite-a", PROTO_MAJOR, PROTO_MINOR), ""), ImageCheck::OK);
  EXPECT_EQ(check_image(header_for("kite-a", PROTO_MAJOR, PROTO_MINOR), nullptr), ImageCheck::OK);
}

TEST(BridleUpdateRules, AnImageWhoseFirmwareTheHubWouldRefuseIsRefused) {
  EXPECT_EQ(check_image(header_for("kite-a", PROTO_MAJOR, PROTO_MINOR + 1), "kite-a"),
            ImageCheck::PROTOCOL_NOT_ACCEPTED);
  EXPECT_EQ(check_image(header_for("kite-a", PROTO_MAJOR + 1, PROTO_MINOR), "kite-a"),
            ImageCheck::PROTOCOL_NOT_ACCEPTED);
}

TEST(BridleUpdateRules, AnAckAdvancesAndAnUnansweredStepIsSentAgainUpToTheLimit) {
  for (UpdateStep s : {UpdateStep::BEGIN, UpdateStep::DATA, UpdateStep::END})
    EXPECT_EQ(classify_step_reply(s, StepReply::ACK, ErrorCode::UNSUPPORTED, 0), StepAction::NEXT);
  for (UpdateStep s : {UpdateStep::BEGIN, UpdateStep::DATA}) {
    for (uint8_t sent = 0; sent < UPDATE_RESEND_LIMIT; sent++)
      EXPECT_EQ(classify_step_reply(s, StepReply::NO_REPLY, ErrorCode::UNSUPPORTED, sent), StepAction::RESEND);
    EXPECT_EQ(classify_step_reply(s, StepReply::NO_REPLY, ErrorCode::UNSUPPORTED, UPDATE_RESEND_LIMIT),
              StepAction::FAIL_NO_REPLY);
  }
}

TEST(BridleUpdateRules, ALostReplyToFwEndIsLookedForNotResent) {
  // A second fw_end after the application started would reach the application, which does not know it.
  EXPECT_EQ(classify_step_reply(UpdateStep::END, StepReply::NO_REPLY, ErrorCode::UNSUPPORTED, 0),
            StepAction::LOOK_FOR_START);
}

TEST(BridleUpdateRules, ErrorsEndTheUpdateAndOutOfOrderIsNotResumed) {
  EXPECT_EQ(classify_step_reply(UpdateStep::DATA, StepReply::ERROR, ErrorCode::OUT_OF_ORDER, 0),
            StepAction::FAIL_OUT_OF_ORDER);
  EXPECT_EQ(classify_step_reply(UpdateStep::END, StepReply::ERROR, ErrorCode::BAD_HASH, 0), StepAction::FAIL_BAD_HASH);
  for (ErrorCode c : {ErrorCode::WRONG_BOARD, ErrorCode::BAD_IMAGE, ErrorCode::FLASH_FAIL, ErrorCode::NO_APP})
    EXPECT_EQ(classify_step_reply(UpdateStep::BEGIN, StepReply::ERROR, c, 0), StepAction::FAIL_REFUSED);
}

TEST(BridleUpdateRules, ChunksAreFullUntilTheLastOneTakesTheRest) {
  EXPECT_EQ(next_chunk_bytes(0, 1000), FW_DATA_MAX_BYTES);
  EXPECT_EQ(next_chunk_bytes(FW_DATA_MAX_BYTES, FW_DATA_MAX_BYTES + 7), 7u);
  EXPECT_EQ(next_chunk_bytes(0, 5), 5u);
  EXPECT_EQ(next_chunk_bytes(100, 100), 0u);
  EXPECT_EQ(next_chunk_bytes(200, 100), 0u);
}
