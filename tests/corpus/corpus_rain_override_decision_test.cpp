/// @file corpus_rain_override_decision_test.cpp
/// @brief The rain decision applied to the answers a VELUX window gave in a rain lock, during a remote's rain
/// override, after the hub's own override and in dry weather (issue #272).
///
/// Each scenario takes the minimum-limitation answer (5 bytes) and the window's entry answer (7 bytes) of one
/// situation, as the poll would, and asks decisions::rain_from_limitation_answers().

#include "corpus_generated.h"
#include "decisions_status.h"
#include "proto_codecs.h"
#include "proto_frame.h"

#include <gtest/gtest.h>

#include <optional>

using namespace esphome::home_io_control;

namespace {

template<size_t N> IoFrame parsed(const uint8_t (&bytes)[N]) {
  IoFrame frame;
  EXPECT_TRUE(parse(bytes, static_cast<uint8_t>(N), frame));
  return frame;
}

template<size_t N> LimitationStatus status_of(const uint8_t (&bytes)[N]) {
  LimitationStatus status;
  EXPECT_TRUE(decode_limitation_status(parsed(bytes), status));
  return status;
}

template<size_t N> LimitationEntry entry_of(const uint8_t (&bytes)[N]) {
  LimitationEntry entry;
  EXPECT_TRUE(decode_limitation_entry(parsed(bytes), entry));
  return entry;
}

constexpr std::optional<bool> UNKNOWN_BEFORE = std::nullopt;
constexpr bool NO_OWN_OVERRIDE = false;

}  // namespace

TEST(CorpusRainOverrideDecision, ARainLockIsRainWhateverTheEntrySays) {
  using namespace corpus;
  const LimitationStatus minimum = status_of(velux_klr200_probe_limitation_entry_rain_lock_sx1262_frame1_bytes);
  ASSERT_EQ(minimum.value_raw, 0xC800);
  EXPECT_FALSE(decisions::rain_poll_needs_entry_read(minimum, NO_OWN_OVERRIDE))
      << "a fully limited window is polled as always";
  EXPECT_EQ(decisions::rain_from_limitation_answers(minimum, std::nullopt, false, NO_OWN_OVERRIDE), true);
}

TEST(CorpusRainOverrideDecision, ARemotesOverrideKeepsTheStateTheSensorHad) {
  using namespace corpus;
  // The 5-byte answer of the remote's override reads 50 %; the entry read `00 00 00` names the user.
  const LimitationStatus minimum = status_of(velux_klr200_probe_limitation_entry_remote_override_sx1262_frame1_bytes);
  const LimitationEntry entry = entry_of(velux_window_probe_limitation_entry_remote_override_sx1262_frame3_bytes);
  ASSERT_EQ(minimum.value_raw, 0x6400);
  ASSERT_EQ(entry.originator, ORIGINATOR_USER_REMOTE);
  EXPECT_TRUE(decisions::rain_poll_needs_entry_read(minimum, NO_OWN_OVERRIDE));

  EXPECT_EQ(decisions::rain_from_limitation_answers(minimum, entry, true, NO_OWN_OVERRIDE), true)
      << "it rained before the override: it still rains";
  EXPECT_EQ(decisions::rain_from_limitation_answers(minimum, entry, false, NO_OWN_OVERRIDE), false);
  EXPECT_EQ(decisions::rain_from_limitation_answers(minimum, entry, UNKNOWN_BEFORE, NO_OWN_OVERRIDE), false)
      << "nothing known before: the value rule";
}

TEST(CorpusRainOverrideDecision, TheHubsOwnOverrideReadsDryAndIsRainOnlyWhileTheHubKnowsItRuns) {
  using namespace corpus;
  // Every read after the hub's own override equals the dry one: minimum 0 %, entry all zero. The issue #272 captures
  // hold only the entry answers, so the 0 % minimum answer is the dry one of issue #98, byte for byte the same data.
  const LimitationStatus minimum = status_of(velux_window_probe_limitation_rain_sx1262_frame0_bytes);
  const LimitationEntry entry = entry_of(velux_window_probe_limitation_entry_hub_override_sx1262_frame3_bytes);
  ASSERT_EQ(minimum.value_raw, 0x0000);
  EXPECT_FALSE(decisions::rain_poll_needs_entry_read(minimum, NO_OWN_OVERRIDE));

  EXPECT_EQ(decisions::rain_from_limitation_answers(minimum, entry, true, /*own_override_running=*/true), true);
  EXPECT_EQ(decisions::rain_from_limitation_answers(minimum, entry, true, /*own_override_running=*/false), false)
      << "once the override has ended, the next read decides";
}

TEST(CorpusRainOverrideDecision, DryWeatherIsDry) {
  using namespace corpus;
  // The 0 % minimum answer is the dry one of issue #98, as above.
  const LimitationStatus minimum = status_of(velux_window_probe_limitation_rain_sx1262_frame0_bytes);
  const LimitationEntry entry = entry_of(velux_window_probe_limitation_entry_dry_sx1262_frame3_bytes);
  EXPECT_EQ(decisions::rain_from_limitation_answers(minimum, entry, false, NO_OWN_OVERRIDE), false);
  EXPECT_EQ(decisions::rain_from_limitation_answers(minimum, std::nullopt, true, NO_OWN_OVERRIDE), false)
      << "the previous state does not hold a dry window on";
}

TEST(CorpusRainOverrideDecision, APartialLimitWhoseEntryNamesTheRainSensorIsRain) {
  using namespace corpus;
  // Constructed: no capture has a partial limit set by rain. The 50 % minimum of the remote's override is paired with
  // the entry of a rain lock, whose originator is the rain sensor.
  const LimitationStatus minimum = status_of(velux_klr200_probe_limitation_entry_remote_override_sx1262_frame1_bytes);
  const LimitationEntry entry = entry_of(velux_window_probe_limitation_entry_rain_lock_sx1262_frame3_bytes);
  ASSERT_EQ(entry.originator, ORIGINATOR_RAIN_SENSOR);
  EXPECT_EQ(decisions::rain_from_limitation_answers(minimum, entry, false, NO_OWN_OVERRIDE), true);
}
