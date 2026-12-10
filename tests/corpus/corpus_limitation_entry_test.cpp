/// @file corpus_limitation_entry_test.cpp
/// @brief The longer limitation read and its 7-byte answer, decoded from the frames a VELUX KLR 200 remote and its
/// window exchanged (issue #272).
///
/// The remote reads the window's limitation with four selectors. The two the hub also sends draw the 5-byte answer, the
/// other two a 7-byte one whose last two bytes read as originator and remaining time. The 7-byte answer of the remote's
/// override on 2026-12-08 (in the issue's log attachment of that day, with replaced node addresses) and the all-zero
/// answer and selector `01` of the reporter's 2026-12-03 account (quoted as value bytes only) are test vectors in the
/// unit tests, not captures here.

#include "corpus_generated.h"
#include "entity_helpers.h"
#include "proto_codecs.h"
#include "proto_frame.h"

#include <gtest/gtest.h>

using namespace esphome::home_io_control;

namespace {

/// Parse a capture frame (no CRC on the wire in these captures).
template<size_t N> IoFrame parsed(const uint8_t (&bytes)[N]) {
  IoFrame frame;
  EXPECT_TRUE(parse(bytes, static_cast<uint8_t>(N), frame));
  return frame;
}

}  // namespace

TEST(CorpusLimitationEntry, RainLockAnswerReadsOriginatorRainAndAThirtySecondStep) {
  using namespace corpus;
  LimitationEntry entry;
  ASSERT_TRUE(
      decode_limitation_entry(parsed(velux_klr200_probe_limitation_entry_rain_lock_sx1262_frame6_bytes), entry));
  EXPECT_EQ(entry.status_byte, 0x00);
  EXPECT_EQ(entry.value_raw, 0xC800);
  EXPECT_EQ(entry.unknown_raw, 0x0000);
  EXPECT_EQ(entry.originator, ORIGINATOR_RAIN_SENSOR);
  EXPECT_EQ(limitation_time_seconds(entry.time_raw), 30u);
}

TEST(CorpusLimitationEntry, RemoteOverrideAnswerReadsOriginatorUserAndTheTimeLeft) {
  using namespace corpus;
  LimitationEntry entry;
  ASSERT_TRUE(
      decode_limitation_entry(parsed(velux_klr200_probe_limitation_entry_remote_override_sx1262_frame6_bytes), entry));
  EXPECT_EQ(entry.value_raw, 0xC800);
  EXPECT_EQ(entry.originator, ORIGINATOR_USER_REMOTE);
  EXPECT_EQ(limitation_time_seconds(entry.time_raw), 840u) << "time byte 1B, (27 + 1) * 30 s";
}

TEST(CorpusLimitationEntry, TheFiveByteAnswersOfTheSameReadSeriesStayFiveByteAnswers) {
  using namespace corpus;
  // The minimum answer shows the override's 50 % where the 7-byte answer of the same series reads C8.
  const IoFrame minimum = parsed(velux_klr200_probe_limitation_entry_remote_override_sx1262_frame1_bytes);
  LimitationEntry entry;
  EXPECT_FALSE(decode_limitation_entry(minimum, entry));
  LimitationStatus status;
  ASSERT_TRUE(decode_limitation_status(minimum, status));
  EXPECT_EQ(status.value_raw, 0x6400);
  EXPECT_FALSE(decode_limitation_status(parsed(velux_klr200_probe_limitation_entry_remote_override_sx1262_frame6_bytes),
                                        status));
}

TEST(CorpusLimitationEntry, EverySelectorTheRemoteSentDecodesAsARequestOfOneKindOrTheOther) {
  using namespace corpus;
  LimitationType type;
  uint8_t selector = 0;
  uint8_t parameter = 0xFF;
  // Frames 0 and 2 carry the two selectors of the 5-byte read, 4 and 5 the two of the longer read.
  EXPECT_TRUE(decode_limitation_request(parsed(velux_klr200_probe_limitation_entry_rain_lock_sx1262_frame0_bytes), type,
                                        parameter));
  EXPECT_FALSE(decode_limitation_entry_request(
      parsed(velux_klr200_probe_limitation_entry_rain_lock_sx1262_frame0_bytes), selector, parameter));
  ASSERT_TRUE(decode_limitation_entry_request(parsed(velux_klr200_probe_limitation_entry_rain_lock_sx1262_frame4_bytes),
                                              selector, parameter));
  EXPECT_EQ(selector, LIMITATION_ENTRY_SELECTOR_HEARD_00);
  EXPECT_EQ(parameter, LIMITATION_PARAM_MP);
  ASSERT_TRUE(decode_limitation_entry_request(parsed(velux_klr200_probe_limitation_entry_rain_lock_sx1262_frame5_bytes),
                                              selector, parameter));
  EXPECT_EQ(selector, LIMITATION_ENTRY_SELECTOR_HEARD_40);
}

TEST(CorpusLimitationEntry, TheFrameLogNoLongerCallsTheCapturedFramesUnexpected) {
  using namespace corpus;
  EXPECT_EQ(
      detail::describe_limitation_request(parsed(velux_klr200_probe_limitation_entry_rain_lock_sx1262_frame5_bytes)),
      "limitation request (assumed layout): entry selector=0x40 param=MP");
  EXPECT_EQ(
      detail::describe_limitation_reply(parsed(velux_klr200_probe_limitation_entry_rain_lock_sx1262_frame6_bytes)),
      "limitation entry (assumed layout): status=0x00 (code 0, state 0) value=100% (C8 00) unknown=00 00 "
      "originator=rain_sensor(0x02) time=0x00 (30 s)");
  EXPECT_EQ(detail::describe_limitation_reply(
                parsed(velux_klr200_probe_limitation_entry_remote_override_sx1262_frame6_bytes)),
            "limitation entry (assumed layout): status=0x00 (code 0, state 0) value=100% (C8 00) unknown=00 00 "
            "originator=user_remote(0x01) time=0x1B (840 s)");
}
