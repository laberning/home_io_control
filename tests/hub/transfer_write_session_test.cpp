/// @file transfer_write_session_test.cpp
/// @brief TransferWriteSession and the write builders: the three requests of a data-object write replay frame for frame
/// from the exchange issue #281's owner captured, and every value or entry outside the write table sends nothing.

#include "proto_codecs.h"
#include "proto_commands.h"
#include "proto_constants.h"
#include "proto_frame.h"
#include "device_transfer_tables.h"
#include "transfer_write_session.h"

#include "corpus_test_helpers.h"

#include <gtest/gtest.h>

#include <array>
#include <cmath>
#include <vector>

using namespace esphome::home_io_control;

namespace {

const uint8_t OWN[NODE_ID_SIZE] = {0xC0, 0xFF, 0xEE};
const uint8_t DEVICE[NODE_ID_SIZE] = {0xC4, 0xD0, 0x38};

IoFrame reply(uint8_t cmd, const std::vector<uint8_t> &payload) {
  IoFrame f{};
  init_frame(f, true, false, true, false);
  EXPECT_TRUE(set_cmd(f, cmd, payload.data(), static_cast<uint8_t>(payload.size())));
  return f;
}

/// Next request as a payload (command byte first), empty when the write is over.
std::vector<uint8_t> next(TransferWriteSession &session) {
  IoFrame request{};
  if (!session.next_request(OWN, DEVICE, false, request))
    return {};
  std::vector<uint8_t> out = {request.cmd};
  out.insert(out.end(), request.data, request.data + request.data_len);
  return out;
}

/// Runs the whole write against a boiler that answers as the owner's did; returns the requests it sent.
std::vector<std::vector<uint8_t>> run_accepted(TransferWriteSession &session, uint8_t length = 1) {
  std::vector<std::vector<uint8_t>> sent;
  const std::vector<IoFrame> answers = {reply(CMD_TRANSFER_WRITE_OPEN_RESP, {0x7C, 0x00, 0x00, length}),
                                        reply(CMD_UNKNOWN4A_RESP, {0x7C, 0x00, 0x01}),
                                        reply(CMD_UNKNOWN4A_RESP, {0x7C, 0x00, 0x00})};
  for (const IoFrame &answer : answers) {
    sent.push_back(next(session));
    session.on_answer(&answer);
  }
  return sent;
}

/// Replays the write in the six frames of capture @p id from frame @p first through a session of @p entry writing
/// @p value.
void replay_write(const char *id, const TransferWriteEntry &entry, float value, size_t first = 0) {
  const corpus::CorpusCapture *capture = corpus_test::capture_by_id(id);
  ASSERT_NE(capture, nullptr) << id;
  TransferWriteSession session(entry, value);
  for (size_t i = first; i < first + 6; i++) {
    SCOPED_TRACE(i);
    const IoFrame parsed = corpus_test::parse_capture_frame(capture->frames[i]);
    if (capture->frames[i].tx) {
      std::vector<uint8_t> captured = {parsed.cmd};
      captured.insert(captured.end(), parsed.data, parsed.data + parsed.data_len);
      EXPECT_EQ(next(session), captured);
    } else {
      session.on_answer(&parsed);
    }
  }
  EXPECT_TRUE(session.done());
  EXPECT_EQ(session.outcome(), TransferWriteOutcome::WRITTEN);
}

}  // namespace

TEST(TransferWriteSession, TheCapturedHeatingModeWriteReplaysFrameForFrame) {
  // Issue #281: `48 01 0C 00 10 01 00 2F 00 01`, `4A 7C 00 01 01`, `4A 7C 00 00` answered `49 7C 00 00 01`,
  // `4B 7C 00 01`, `4B 7C 00 00`.
  TransferWriteSession session(TRANSFER_WRITE_BOILER_HEATING_MODE, 1.0F);
  const auto sent = run_accepted(session);
  ASSERT_EQ(sent.size(), 3u);
  EXPECT_EQ(sent[0],
            (std::vector<uint8_t>{CMD_TRANSFER_WRITE_OPEN, 0x01, 0x0C, 0x00, 0x10, 0x01, 0x00, 0x2F, 0x00, 0x01}));
  EXPECT_EQ(sent[1], (std::vector<uint8_t>{CMD_UNKNOWN4A_REQ, 0x7C, 0x00, 0x01, 0x01}));
  EXPECT_EQ(sent[2], (std::vector<uint8_t>{CMD_UNKNOWN4A_REQ, 0x7C, 0x00, 0x00}));
  EXPECT_TRUE(next(session).empty());
  EXPECT_TRUE(session.done());
  EXPECT_EQ(session.outcome(), TransferWriteOutcome::WRITTEN);
}

TEST(TransferWriteSession, AnOnOffEntryIsWrittenAsOneByteWithoutAMarker) {
  TransferWriteSession session(TRANSFER_WRITE_BOILER_HOT_WATER, 0.0F);
  const auto sent = run_accepted(session);
  ASSERT_EQ(sent.size(), 3u);
  EXPECT_EQ(sent[0],
            (std::vector<uint8_t>{CMD_TRANSFER_WRITE_OPEN, 0x01, 0x0C, 0x00, 0x10, 0x01, 0x01, 0xDD, 0x00, 0x01}));
  EXPECT_EQ(sent[1], (std::vector<uint8_t>{CMD_UNKNOWN4A_REQ, 0x7C, 0x00, 0x01, 0x00}));
  TransferWriteSession boost(TRANSFER_WRITE_BOILER_HOT_WATER_BOOST, 2.0F);
  EXPECT_TRUE(next(boost).empty()) << "a flag is 0 or 1";
}

TEST(TransferWriteSession, TheCapturedHotWaterOffWriteReplaysFrameForFrame) {
  // Issue #281: the write is the first six frames of the capture, the reads of what it changed follow.
  replay_write("atlantic_naia_exchange_write_hot_water_sx1276", TRANSFER_WRITE_BOILER_HOT_WATER, 0.0F);
}

TEST(TransferWriteSession, TheCapturedHeatingOnWriteReplaysFrameForFrame) {
  replay_write("atlantic_naia_exchange_write_heating_sx1276", TRANSFER_WRITE_BOILER_HEATING, 1.0F);
}

TEST(TransferWriteSession, TheCapturedHeatingModeStopWriteReplaysFrameForFrame) {
  // Issue #281: heating mode 7, stop, written as one byte without the marker.
  replay_write("atlantic_naia_exchange_write_heating_mode_sx1276", TRANSFER_WRITE_BOILER_HEATING_MODE, 7.0F);
}

TEST(TransferWriteSession, TheCapturedOverrideStartReplaysFrameForFrame) {
  replay_write("atlantic_naia_exchange_write_override_sx1276", TRANSFER_WRITE_BOILER_OVERRIDE, 1.0F);
}

TEST(TransferWriteSession, TheCapturedOverrideLengthAndStartReplayFrameForFrame) {
  // Issue #281: the length the user set, 24 hours, then the start, each a session of its own.
  constexpr const char *ID = "atlantic_naia_exchange_write_override_length_sx1276";
  replay_write(ID, TRANSFER_WRITE_BOILER_OVERRIDE_DURATION, 24.0F);
  replay_write(ID, TRANSFER_WRITE_BOILER_OVERRIDE, 1.0F, 6);
}

TEST(TransferWriteSession, ATargetIsWrittenAsBigEndianTenths) {
  TransferWriteSession session(TRANSFER_WRITE_ATLANTIC_COMFORT_TARGET, 21.5F);
  const auto sent = run_accepted(session, 2);
  ASSERT_EQ(sent.size(), 3u);
  EXPECT_EQ(sent[0][6], 0x00);
  EXPECT_EQ(sent[0][7], 0x89);
  EXPECT_EQ(sent[0][9], 0x02) << "two bytes";
  EXPECT_EQ(sent[1], (std::vector<uint8_t>{CMD_UNKNOWN4A_REQ, 0x7C, 0x00, 0x01, 0x00, 0xD7}));
}

TEST(TransferWriteSession, AValueTheEntryDoesNotTakeSendsNothing) {
  for (const float value : {0.0F, 8.0F, 1.5F, -1.0F, NAN}) {
    TransferWriteSession mode(TRANSFER_WRITE_BOILER_HEATING_MODE, value);
    EXPECT_TRUE(next(mode).empty()) << value;
    EXPECT_TRUE(mode.done());
    EXPECT_EQ(mode.outcome(), TransferWriteOutcome::REFUSED) << value;
  }
  for (const float value : {4.9F, 35.1F, NAN}) {
    TransferWriteSession target(TRANSFER_WRITE_ATLANTIC_ECO_TARGET, value);
    EXPECT_TRUE(next(target).empty()) << value;
    EXPECT_EQ(target.outcome(), TransferWriteOutcome::REFUSED) << value;
  }
  for (const float value : {29.0F, 66.0F, 50.5F}) {
    TransferWriteSession water(TRANSFER_WRITE_BOILER_HOT_WATER_COMFORT_TARGET, value);
    EXPECT_TRUE(next(water).empty()) << value;
    EXPECT_EQ(water.outcome(), TransferWriteOutcome::REFUSED) << value;
  }
}

TEST(TransferWriteSession, AnEntryOutsideTheWriteTableSendsNothing) {
  // The offset the boiler refuses (status 4), an offset of the read recipe, a wrong length and a widened range.
  const TransferWriteEntry computed{.object = TRANSFER_WRITE_BOILER_HEATING_MODE.object,
                                    .offset = 0x0104,
                                    .length = 1,
                                    .form = TRANSFER_WRITE_BOILER_HEATING_MODE.form};
  TransferWriteEntry wrong_length = TRANSFER_WRITE_ATLANTIC_COMFORT_TARGET;
  wrong_length.length = 1;
  TransferWriteEntry widened = TRANSFER_WRITE_ATLANTIC_COMFORT_TARGET;
  widened.form.write_range = ValueRange{0.0F, 100.0F};
  for (const TransferWriteEntry &entry : {computed, wrong_length, widened}) {
    TransferWriteSession session(entry, 20.0F);
    EXPECT_TRUE(next(session).empty());
    EXPECT_EQ(session.outcome(), TransferWriteOutcome::REFUSED);
  }
}

TEST(TransferWriteSession, ADeclinedOpenIsNotFollowedByABlock) {
  // The boiler refuses a write open of an entry it computes itself with status 4, and the handle is not open.
  TransferWriteSession session(TRANSFER_WRITE_BOILER_HEATING_MODE, 1.0F);
  ASSERT_FALSE(next(session).empty());
  const IoFrame declined = reply(CMD_TRANSFER_WRITE_OPEN_RESP, {0x00, 0x04, 0x00, 0x00});
  session.on_answer(&declined);
  EXPECT_TRUE(next(session).empty());
  EXPECT_EQ(session.outcome(), TransferWriteOutcome::DECLINED);
}

TEST(TransferWriteSession, AnOpenForAnotherLengthIsClosedNotWritten) {
  TransferWriteSession session(TRANSFER_WRITE_BOILER_HEATING_MODE, 1.0F);
  ASSERT_FALSE(next(session).empty());
  const IoFrame other = reply(CMD_TRANSFER_WRITE_OPEN_RESP, {0x7C, 0x00, 0x00, 0x02});
  session.on_answer(&other);
  EXPECT_EQ(next(session), (std::vector<uint8_t>{CMD_UNKNOWN4A_REQ, 0x7C, 0x00, 0x00})) << "only the close";
  session.on_answer(nullptr);
  EXPECT_TRUE(next(session).empty());
  EXPECT_EQ(session.outcome(), TransferWriteOutcome::DECLINED);
}

TEST(TransferWriteSession, SilenceToTheOpenIsNoAnswer) {
  TransferWriteSession session(TRANSFER_WRITE_BOILER_HEATING_MODE, 2.0F);
  ASSERT_FALSE(next(session).empty());
  session.on_answer(nullptr);
  EXPECT_TRUE(next(session).empty());
  EXPECT_EQ(session.outcome(), TransferWriteOutcome::NO_ANSWER);
}

TEST(TransferWriteSession, ABlockThatIsNotAcknowledgedStillEndsWithTheClose) {
  TransferWriteSession session(TRANSFER_WRITE_BOILER_HEATING_MODE, 2.0F);
  ASSERT_FALSE(next(session).empty());
  const IoFrame accepted = reply(CMD_TRANSFER_WRITE_OPEN_RESP, {0x7C, 0x00, 0x00, 0x01});
  session.on_answer(&accepted);
  ASSERT_FALSE(next(session).empty());
  session.on_answer(nullptr);
  EXPECT_EQ(next(session), (std::vector<uint8_t>{CMD_UNKNOWN4A_REQ, 0x7C, 0x00, 0x00}));
  session.on_answer(nullptr);
  EXPECT_TRUE(session.done());
  EXPECT_EQ(session.outcome(), TransferWriteOutcome::NOT_ACKNOWLEDGED);
}

TEST(TransferWriteSession, AnAcknowledgementOfAnotherHandleIsNoAcknowledgement) {
  TransferWriteSession session(TRANSFER_WRITE_BOILER_HEATING_MODE, 2.0F);
  ASSERT_FALSE(next(session).empty());
  const IoFrame accepted = reply(CMD_TRANSFER_WRITE_OPEN_RESP, {0x7C, 0x00, 0x00, 0x01});
  session.on_answer(&accepted);
  ASSERT_FALSE(next(session).empty());
  const IoFrame other = reply(CMD_UNKNOWN4A_RESP, {0x7D, 0x00, 0x01});
  session.on_answer(&other);
  EXPECT_FALSE(next(session).empty()) << "the close";
  EXPECT_EQ(session.outcome(), TransferWriteOutcome::NOT_ACKNOWLEDGED);
}

TEST(TransferWriteBuilders, OnlyAnEntryOfTheTableBuildsAndEveryOtherOffsetOfTheBoilerDoesNot) {
  IoFrame f{};
  EXPECT_TRUE(
      create_transfer_write_open(f, OWN, DEVICE, TRANSFER_WRITE_ATLANTIC_ECO_TARGET, false, TRANSFER_WRITE_ENTRIES));
  for (const uint16_t offset : TRANSFER_BOILER_OFFSETS) {
    bool listed = false;
    for (const TransferWriteEntry &entry : TRANSFER_WRITE_ENTRIES)
      listed |= entry.offset == offset;
    const TransferWriteEntry probe{.object = TRANSFER_WRITE_BOILER_HEATING_MODE.object,
                                   .offset = offset,
                                   .length = 1,
                                   .form = TRANSFER_WRITE_BOILER_HEATING_MODE.form};
    // The hot-water mode takes the heating mode's form, so the probe is its entry too.
    EXPECT_EQ(create_transfer_write_open(f, OWN, DEVICE, probe, false, TRANSFER_WRITE_ENTRIES),
              listed && (offset == 0x002F || offset == 0x005C))
        << offset;
  }
}

TEST(TransferWriteBuilders, TheOpenReplyIsDecodedOnlyForTheWriteOpenReply) {
  TransferOpenReply out{};
  EXPECT_TRUE(decode_transfer_write_open_reply(reply(CMD_TRANSFER_WRITE_OPEN_RESP, {0x7C, 0x00, 0x00, 0x01}), out));
  EXPECT_EQ(out.handle, 0x7C);
  EXPECT_EQ(out.length, 1u);
  EXPECT_FALSE(decode_transfer_write_open_reply(reply(CMD_TRANSFER_OPEN_RESP, {0x7C, 0x00, 0x00, 0x01}), out));
  EXPECT_FALSE(decode_transfer_write_open_reply(reply(CMD_TRANSFER_WRITE_OPEN_RESP, {0x7C, 0x00, 0x00}), out));
}

TEST(TransferWriteSession, AnErrorReplyKeepsItsResultByte) {
  const IoFrame refusal = reply(CMD_ERROR_RESP, {RESULT_BAD_MAC});
  TransferWriteSession session(TRANSFER_WRITE_ATLANTIC_COMFORT_TARGET, 21.0F);
  EXPECT_FALSE(session.error_result().has_value());
  next(session);
  session.on_answer(&refusal);
  EXPECT_TRUE(session.done());
  EXPECT_EQ(session.outcome(), TransferWriteOutcome::DECLINED);
  EXPECT_EQ(session.error_result(), RESULT_BAD_MAC);
}

TEST(TransferWriteSession, AnErrorReplyWithoutAResultByteOrSilenceNamesNone) {
  const IoFrame empty = reply(CMD_ERROR_RESP, {});
  for (const IoFrame *answer : {&empty, static_cast<const IoFrame *>(nullptr)}) {
    TransferWriteSession session(TRANSFER_WRITE_ATLANTIC_COMFORT_TARGET, 21.0F);
    next(session);
    session.on_answer(answer);
    EXPECT_TRUE(session.done());
    EXPECT_FALSE(session.error_result().has_value());
  }
}

TEST(TransferWriteSession, TheWriteTableListsTheComfortAndEcoTargetsOfTwoZonesAndNoThird) {
  for (const TransferWriteEntry &zone_one :
       {TRANSFER_WRITE_ATLANTIC_COMFORT_TARGET, TRANSFER_WRITE_ATLANTIC_ECO_TARGET}) {
    IoFrame frame{};
    for (const uint8_t zone : {1, 2})
      EXPECT_TRUE(create_transfer_write_open(frame, OWN, DEVICE, transfer_write_of_zone(zone_one, zone), false,
                                             TRANSFER_WRITE_ENTRIES))
          << int(zone);
    EXPECT_FALSE(create_transfer_write_open(frame, OWN, DEVICE, transfer_write_of_zone(zone_one, 3), false,
                                            TRANSFER_WRITE_ENTRIES));
  }
}
