/// @file get_info1_reply_test.cpp
/// @brief Tests for decode_get_info1_product_number() (proto_codecs.h), the product number of the answer to
/// CMD_GET_INFO1.

#include "corpus_generated.h"
#include "corpus_test_helpers.h"
#include "payload_frame.h"
#include "proto_codecs.h"
#include "proto_constants.h"
#include "proto_frame.h"

#include <gtest/gtest.h>

#include <cstdint>
#include <string>

using namespace esphome::home_io_control;

namespace {
IoFrame reply_of(std::initializer_list<uint8_t> data) { return test::make_payload_frame(CMD_GET_INFO1_RESP, data); }
}  // namespace

TEST(GetInfo1Reply, ReadsTheProductNumberOfAnRs100SolarFromItsCapture) {
  const IoFrame frame = corpus_test::frame_of(corpus::somfy_rs100_probe_get_info1_sx1262_frame0_bytes);
  std::string number;
  ASSERT_TRUE(decode_get_info1_product_number(frame, number));
  EXPECT_EQ(number, "5163341E02");
}

TEST(GetInfo1Reply, GivesAnEmptyNumberForTheZerosOfAVeluxWindowAndStillAnswers) {
  const IoFrame frame = corpus_test::frame_of(corpus::velux_window_probe_metadata_replies_frame0_bytes);
  std::string number = "left over";
  EXPECT_TRUE(decode_get_info1_product_number(frame, number)) << "an empty number is a normal answer";
  EXPECT_TRUE(number.empty());
}

TEST(GetInfo1Reply, RefusesAFrameThatIsNoGetInfo1Answer) {
  std::string number = "left over";
  EXPECT_FALSE(decode_get_info1_product_number(test::make_payload_frame(CMD_GET_NAME_RESP, {'A', 'B'}), number));
  EXPECT_TRUE(number.empty());
}

TEST(GetInfo1Reply, EndsTheNumberAtTheFirstZeroByte) {
  std::string number;
  ASSERT_TRUE(decode_get_info1_product_number(reply_of({'A', 'B', 0x00, 'C', 'D'}), number));
  EXPECT_EQ(number, "AB");
}

TEST(GetInfo1Reply, DropsTrailingSpacesButKeepsAnInnerOne) {
  std::string number;
  ASSERT_TRUE(decode_get_info1_product_number(reply_of({'A', ' ', 'B', ' ', ' ', 0x00}), number));
  EXPECT_EQ(number, "A B");
}

TEST(GetInfo1Reply, ReadsNoMoreThanTheWidthOfTheField) {
  std::string number;
  ASSERT_TRUE(decode_get_info1_product_number(
      reply_of({'0', '1', '2', '3', '4', '5', '6', '7', '8', '9', 'X', 'Y', 'Z'}), number));
  EXPECT_EQ(number, "0123456789");
}

TEST(GetInfo1Reply, ReadsAShortPayloadAsFarAsItGoes) {
  std::string number;
  ASSERT_TRUE(decode_get_info1_product_number(reply_of({'A', 'B', 'C'}), number));
  EXPECT_EQ(number, "ABC");
  ASSERT_TRUE(decode_get_info1_product_number(reply_of({}), number));
  EXPECT_TRUE(number.empty());
}

TEST(GetInfo1Reply, TakesAnythingThatIsNotPrintableAsciiForNoNumber) {
  std::string number;
  ASSERT_TRUE(decode_get_info1_product_number(reply_of({'A', 0x07, 'B', 0x00}), number));
  EXPECT_TRUE(number.empty()) << "a control character";
  ASSERT_TRUE(decode_get_info1_product_number(reply_of({'A', 0xC3, 0xA9, 0x00}), number));
  EXPECT_TRUE(number.empty()) << "a byte above ASCII";
}

TEST(GetInfo1Reply, ReadsTheReferencesOfTwoAtlanticCalypsoV2WithoutTheirPaddingSpaces) {
  // Replies of issue #313: the 0x55 after the addresses is the command; the ten bytes after it are the field.
  std::string number;
  ASSERT_TRUE(decode_get_info1_product_number(
      reply_of({0x45, 0x37, 0x32, 0x32, 0x38, 0x30, 0x33, 0x20, 0x20, 0x20, 0x03, 0x00, 0xFF, 0xFF}), number));
  EXPECT_EQ(number, "E722803") << "the wall-mounted Calypso";
  ASSERT_TRUE(decode_get_info1_product_number(
      reply_of({0x46, 0x37, 0x32, 0x32, 0x38, 0x30, 0x31, 0x20, 0x20, 0x20, 0x03, 0x00, 0xFF, 0xFF}), number));
  EXPECT_EQ(number, "F722801") << "the Calypso Split";
}
