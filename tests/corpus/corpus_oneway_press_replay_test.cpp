/// @file corpus_oneway_press_replay_test.cpp
/// @brief Real one-way remote captures replayed through the press filter and the decoder.
///
/// A remote counts one rolling sequence across all of its frames: the copies of a short press share
/// it, the next press and every frame of a held press carry the following values. The captures pin
/// how many presses the hub counts, on the timeline the remote used.
/// @ingroup hioc_hub

#include "decisions_oneway.h"
#include "oneway_receiver.h"
#include "proto_codecs.h"
#include "proto_frame.h"

#include "corpus_generated.h"
#include "corpus_test_helpers.h"
#include "test_helpers.h"

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

using namespace esphome::home_io_control;

namespace {

constexpr uint32_t REPLAY_START_MS = 100000;

/// Counts the frames of a capture that the filter lets through as a new press and that carry a command
/// (the frames that fire a sender event).
struct ReplayResult {
  std::vector<uint16_t> command_sequences;   ///< Sequence of each command press, in order.
  std::vector<std::string> command_intents;  ///< Decoded intent of each command press, in order.
  int command_presses{0};
};

ReplayResult replay_presses(const char *id, uint32_t frame_spacing_ms = 0) {
  ReplayResult result;
  const auto *capture = corpus_test::capture_by_id(id);
  EXPECT_NE(capture, nullptr) << id << " is missing from the corpus";
  if (capture == nullptr)
    return result;
  OneWayReceiver rx;
  for (uint8_t i = 0; i < capture->frame_count; i++) {
    const auto &cf = capture->frames[i];
    const IoFrame frame = corpus_test::parse_capture_frame(cf);
    const OneWayFrameInfo info = decode_1w_frame(frame);
    const uint32_t at_ms = frame_spacing_ms == 0 ? cf.t_ms : static_cast<uint32_t>(i) * frame_spacing_ms;
    if (rx.is_new_press(frame, info, REPLAY_START_MS + at_ms) && info.has_intent) {
      result.command_presses++;
      result.command_sequences.push_back(info.sequence);
      result.command_intents.push_back(info.intent);
    }
  }
  return result;
}

}  // namespace

TEST(CorpusOneWayPress, AHeldButtonIsTwoCommandPresses) {
  // The capture holds OPEN (sequence 0x5E73), seven WRITE_PRIVATE beacons (0x5E74..0x5E7E, no command)
  // and the STOP sent at release (0x5E7F): two command presses.
  constexpr int EXPECTED_COMMAND_PRESSES = 2;
  const ReplayResult result = replay_presses("somfy_smoove_oneway_hold_to_dim_sx1276");

  EXPECT_EQ(result.command_presses, EXPECTED_COMMAND_PRESSES);
  ASSERT_EQ(result.command_sequences.size(), 2u);
  EXPECT_EQ(result.command_sequences[0], 0x5E73);
  EXPECT_EQ(result.command_sequences[1], 0x5E7F);
}

TEST(CorpusOneWayPress, TheRepeatsOfAShortPressAreOnePress) {
  // OPEN (0x1F44, twice) and STOP of the next press (0x1F47): the copies share a sequence, the next
  // press counts up.
  const ReplayResult result = replay_presses("unidentified_1w_remote_oneway_execute_open_and_stop_acei_61_sx1276");

  EXPECT_EQ(result.command_sequences, (std::vector<uint16_t>{0x1F44, 0x1F47}));
}

TEST(CorpusOneWayPress, TheCopiesOfAWheelStepAreOnePress) {
  // Seven wheel steps, each heard as an LPM copy and one or two normal copies with one sequence (the down step 08
  // was heard as one copy): one press per step, and the intent names the detents (step byte + 1).
  const ReplayResult result = replay_presses("somfy_situo_5_variation_oneway_light_wheel_sx1276");

  EXPECT_EQ(result.command_sequences, (std::vector<uint16_t>{0x0831, 0x0839, 0x083B, 0x083D, 0x0843, 0x0889, 0x0891}));
  EXPECT_EQ(result.command_intents, (std::vector<std::string>{"DIM UP 1", "DIM UP 3", "DIM DOWN 1", "DIM DOWN 1",
                                                              "DIM DOWN 4", "DIM DOWN 9", "DIM UP 5"}));
}

TEST(CorpusOneWayPress, DistinctWheelStepsAreDistinctPressesInsideTheFilterWindow) {
  // A wheel step has no main bytes of its own: every step decodes to the same keep-position EXECUTE bytes, so
  // only the sequence tells two steps apart. Replayed 50 ms apart (the whole capture inside the dedup window),
  // the steps still count one press each, and the copies of a step, which share a sequence, still count once.
  // Without the sequence read the seven steps would collapse into one press.
  constexpr uint32_t FRAME_SPACING_MS = 50;
  const ReplayResult result = replay_presses("somfy_situo_5_variation_oneway_light_wheel_sx1276", FRAME_SPACING_MS);

  EXPECT_EQ(result.command_sequences, (std::vector<uint16_t>{0x0831, 0x0839, 0x083B, 0x083D, 0x0843, 0x0889, 0x0891}));
}

// The corpus guard: a later row of the report table that swallows a captured press fails here.
TEST(CorpusOneWayPress, NoCapturedFrameIsLeftWithoutARead) {
  size_t oneway_frames = 0;
  for (const corpus::CorpusCapture *capture : corpus_test::all_captures()) {
    for (uint8_t i = 0; i < capture->frame_count; i++) {
      const IoFrame frame = corpus_test::parse_capture_frame(capture->frames[i]);
      if ((frame.ctrl0 & CTRL0_PROTOCOL_1W) == 0)
        continue;
      oneway_frames++;
      EXPECT_EQ(decisions::follow_for_linked_remote_frame(decode_1w_frame(frame)), decisions::LinkedRemoteFollow::READ)
          << capture->id << " frame " << static_cast<unsigned>(i);
    }
  }
  EXPECT_GT(oneway_frames, 0u) << "the guard must see one-way captures";
}

// The wheel of a Situo Variation on a venetian blind (the capture's frames: UP, STOP, DOWN and four wheel steps).
TEST(CorpusOneWayPress, TheWheelStepsOfAVenetianBlindAreNamedAsTiltOnTheUserScale) {
  const ReplayResult result = replay_presses("somfy_situo_5_variation_oneway_venetian_blind_wheel_sx1262");

  EXPECT_EQ(result.command_sequences, (std::vector<uint16_t>{0x3AA1, 0x3AA4, 0x3AA7, 0x3AAE, 0x3AB0, 0x3AB4, 0x3AB6}));
  EXPECT_EQ(result.command_intents,
            (std::vector<std::string>{"OPEN", "STOP", "CLOSE", "TILT +7%", "TILT +28%", "TILT -7%", "TILT -56%"}));
}

TEST(CorpusOneWayPress, TheFourWheelStepsAreFourPressesInsideTheFilterWindow) {
  // The steps carry the same main bytes, so only the sequence tells them apart; no dedup rule knows tilt.
  constexpr uint32_t FRAME_SPACING_MS = 50;
  const ReplayResult result =
      replay_presses("somfy_situo_5_variation_oneway_venetian_blind_wheel_sx1262", FRAME_SPACING_MS);

  EXPECT_EQ(result.command_presses, 7);
  EXPECT_EQ(result.command_intents.size(), 7u);
}

TEST(CorpusOneWayPress, TheWheelStepOfAnotherRemoteReadsTheSame) {
  // The frame of a remote paired to a J406 blind (a statuspoll capture: its first frame): FP3 = 0xCC98, minus 8.0.
  const auto *capture = corpus_test::capture_by_id("tilt_cover_statuspoll_linked_remote_triggers");
  ASSERT_NE(capture, nullptr);
  const OneWayFrameInfo info = decode_1w_frame(corpus_test::parse_capture_frame(capture->frames[0]));

  EXPECT_STREQ(info.intent, "TILT +8%");
  EXPECT_EQ(info.functional_parameter(3), std::optional<uint16_t>(0xCC98));
  const auto tilt = decisions::oneway_tilt_intent_from_frame(info);
  ASSERT_TRUE(tilt.has_value());
  EXPECT_EQ(tilt->kind, decisions::OneWayTiltIntent::Kind::STEP);
  EXPECT_FLOAT_EQ(tilt->percent, 8.0F);
}

TEST(CorpusOneWayPress, EveryCapturedFrameOfALightKeepsItsIntent) {
  // FP1 frames of a light: the parameter is read by number and the intent text stays that of the main bytes.
  const auto *capture = corpus_test::capture_by_id("somfy_smoove_oneway_dim_close_extended_fp");
  ASSERT_NE(capture, nullptr);
  size_t with_fp1 = 0;
  for (uint8_t i = 0; i < capture->frame_count; i++) {
    const OneWayFrameInfo info = decode_1w_frame(corpus_test::parse_capture_frame(capture->frames[i]));
    if (!info.functional_parameter(1).has_value())
      continue;
    ++with_fp1;
    EXPECT_FALSE(info.functional_parameter(3).has_value());
    EXPECT_EQ(std::string(info.intent).find("TILT"), std::string::npos) << info.intent;
  }
  EXPECT_GT(with_fp1, 0u) << "the capture carries FP1 frames";
}
