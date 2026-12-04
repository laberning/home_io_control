/// @file corpus_bridle_session_replay_test.cpp
/// @brief Recorded Bridle sessions replayed through the layer that recorded them.
///
/// A fixture (tests/corpus/sessions/) is a conversation between the hub's driver and a co-processor.
/// Here the co-processor is the recording: FakeCoprocessor plays every recorded message at the gap it
/// had after the command it followed, and compares each command the driver sends with the recorded
/// one (type and body, not `seq` or CRC). A replay therefore fails when the driver's command
/// sequence changes, and passes exactly when it is the recorded one.
///
/// The exchange fixtures replay through the exchange engine here; the link and boot fixtures
/// replay through the driver alone (radio_bridle_session_replay_test.cpp). The 868 MHz fixtures replay over the
/// `Io868GfskPhy`, the others over the 2.4 GHz profile.

#include <cstring>
#include <string>

#include <gtest/gtest.h>

#include "bridle_session_playback.h"
#include "bridle_session_runs.h"
#include "exchange_engine.h"

using namespace esphome::home_io_control;
using namespace esphome::home_io_control::bridle;
using bridle_playback::PlaybackRig;
using bridle_playback::session_named;

namespace {

/// An exchange fixture, whether its request goes to a low-power device, and the band's profile.
struct ExchangeFixture {
  const char *name;
  bool low_power;
  const BridlePhy &(*phy)();
  /// Whether the fake's send timeline can decode the recorded `tx` payloads (it reads the 2.4 GHz PSDU, not the
  /// UART-coded gfsk payload).
  bool decodes_sends;
};

const BridlePhy &phy_868() { return io868_gfsk_phy(); }
const BridlePhy &phy_2g4() { return io2g4_phy(); }

}  // namespace

class BridleExchangeSessionReplay : public ::testing::TestWithParam<ExchangeFixture> {};

TEST_P(BridleExchangeSessionReplay, TheEngineSendsExactlyTheRecordedCommands) {
  const Session &session = session_named(GetParam().name);
  SKIP_IF_REFUSED(session);
  PlaybackRig rig(session, GetParam().phy());
  ASSERT_TRUE(rig.radio.init()) << (rig.radio.failure_reason() ? rig.radio.failure_reason() : "");

  RadioDriver *driver = &rig.radio;
  TuningConfig tuning;
  ExchangeEngine engine(&driver, test::OWN_ID, test::TEST_SYSTEM_KEY, &tuning);
  engine.set_random_source([]() -> uint32_t { return 0; });  // the recording's draw (exchange_over_bridle_test.cpp)
  IoFrame response{};
  EXPECT_EQ(engine.send_and_receive(bridle_runs::execute_request(GetParam().low_power), response, FREQ_CH2),
            ExchangeOutcome::SUCCESS_WITH_RESPONSE);

  EXPECT_TRUE(rig.cp.playback_errors().empty()) << rig.errors();
  EXPECT_TRUE(rig.cp.playback_finished()) << "the driver stopped before the recording did";
  if (GetParam().decodes_sends) {
    EXPECT_EQ(rig.cp.send_timeline().sent_data().size(), 2u) << "the request and the answer to the challenge";
  }
}

INSTANTIATE_TEST_SUITE_P(
    BridleSessions, BridleExchangeSessionReplay,
    ::testing::Values(ExchangeFixture{"bridle_exchange_execute_challenge", false, &phy_2g4, true},
                      ExchangeFixture{"bridle_exchange_long_strobe", true, &phy_2g4, true},
                      ExchangeFixture{"bridle_868_exchange_execute_challenge", false, &phy_868, false},
                      ExchangeFixture{"bridle_868_exchange_long_preamble", true, &phy_868, false}),
    [](const ::testing::TestParamInfo<ExchangeFixture> &info) { return std::string(info.param.name); });

/// The recording of the hardware bench: the driver and the exchange engine over a real dual-band
/// co-processor, four exchanges to phantom devices that never answer. The hub's own channel readings
/// precede every request, so a change to the channel check or the attempt plan shows as a playback
/// difference.
TEST(BridleHardwareSessionReplay, TheEngineSendsTheCommandsOfFourExchangesToPhantomDevices) {
  static constexpr uint8_t OWN[3] = {0xC0, 0xFF, 0xEE};
  static constexpr uint8_t ALWAYS_ALIVE[3] = {0xFE, 0xEB, 0x1E};
  static constexpr uint8_t LOW_POWER[3] = {0xFE, 0xEB, 0x2E};
  const Session &session = session_named("bridle_868_hardware_phantom_exchanges");
  SKIP_IF_REFUSED(session);
  PlaybackRig rig(session, io868_gfsk_phy(), 4);  // the 868 board package sets 4 dBm
  ASSERT_TRUE(rig.radio.init()) << (rig.radio.failure_reason() ? rig.radio.failure_reason() : "");
  rig.radio.run_idle_scan();

  RadioDriver *driver = &rig.radio;
  TuningConfig tuning;
  ExchangeEngine engine(&driver, OWN, test::TEST_SYSTEM_KEY, &tuning);
  // The channel of every try is a random draw among the channels the previous try left; these are the draws that give
  // the channels the recording shows (try by try: 869.85, 868.25, 868.95 MHz for the first request, and so on).
  // The wake-up channel set of a low-power request has one channel and draws nothing.
  static constexpr uint32_t DRAWS[] = {2, 1, 0, 0, 1, 1, 0, 0, 1, 1, 1, 1};
  size_t next_draw = 0;
  engine.set_random_source(
      [&next_draw]() -> uint32_t { return next_draw < sizeof(DRAWS) / sizeof(DRAWS[0]) ? DRAWS[next_draw++] : 0; });
  // The hub knows both phantoms from its YAML and has never heard from either: no stamp, no status report, so a status
  // read of the low-power one has no news of it and leads with a short attempt.
  engine.set_target_evidence_provider([](const uint8_t *, decisions::TargetEvidence &evidence) {
    evidence = decisions::TargetEvidence{};
    return true;
  });
  IoFrame request{};
  IoFrame response{};
  // A status read at boot is a settling read of a receiver the hub has no news of.
  ExchangeOptions status_read;
  status_read.attempts = decisions::AttemptRequest::of_kind(decisions::ReadKind::SETTLING).with_state_unknown();
  // The order the hub asked in at boot: the name, then the status, each device in turn.
  create_get_name(request, OWN, ALWAYS_ALIVE, false);
  EXPECT_EQ(engine.send_and_receive(request, response, FREQ_CH2), ExchangeOutcome::FAILED);
  rig.radio.run_idle_scan();  // the hub listens again between its exchanges
  create_get_status(request, OWN, ALWAYS_ALIVE, false);
  EXPECT_EQ(engine.send_and_receive(request, response, FREQ_CH2, status_read), ExchangeOutcome::FAILED);
  rig.radio.run_idle_scan();  // the hub listens again between its exchanges
  create_get_name(request, OWN, LOW_POWER, true);
  EXPECT_EQ(engine.send_and_receive(request, response, FREQ_CH2), ExchangeOutcome::FAILED);
  rig.radio.run_idle_scan();  // the hub listens again between its exchanges
  create_get_status(request, OWN, LOW_POWER, true);
  EXPECT_EQ(engine.send_and_receive(request, response, FREQ_CH2, status_read), ExchangeOutcome::FAILED);
  rig.radio.run_idle_scan();  // the recording ends with the hub's return to its idle scan
  RadioRxPacket packet;
  esphome::test_clock::advance_ms(25);  // the ack came 20 ms after the scan command
  rig.radio.check_for_packet(packet);   // takes the ack of that scan, the last message of the recording

  EXPECT_TRUE(rig.cp.playback_errors().empty()) << rig.errors();
  EXPECT_TRUE(rig.cp.playback_finished()) << "the driver stopped before the recording did";
}

TEST(BridleSessionReplay, EveryFixtureHasAReplayAndTheOriginIsTheOneItWasRecordedWith) {
  const char *replayed[] = {"bridle_868_boot_configure_dual_band", "bridle_868_exchange_execute_challenge",
                            "bridle_868_exchange_long_preamble",   "bridle_868_hardware_phantom_exchanges",
                            "bridle_exchange_execute_challenge",   "bridle_exchange_long_strobe",
                            "bridle_link_unsolicited_ready"};
  ASSERT_EQ(SESSION_COUNT, sizeof(replayed) / sizeof(replayed[0]))
      << "a new fixture needs a replay in this file or in radio_bridle_session_replay_test.cpp (and, if a test records "
         "it, one entry in "
         "scripts/regen-bridle-sessions.py)";
  for (size_t i = 0; i < SESSION_COUNT; i++) {
    EXPECT_STREQ(SESSIONS[i].name, replayed[i]);
    // The hardware recording has its own origin and is kept out of `make bridle-sessions-regen`; every other
    // fixture is a host test's own trace.
    const bool hardware = std::string(SESSIONS[i].name) == "bridle_868_hardware_phantom_exchanges";
    EXPECT_STREQ(SESSIONS[i].origin, hardware ? "own-hardware" : "synthetic-bootstrap") << SESSIONS[i].name;
    EXPECT_STRNE(SESSIONS[i].description, "");
  }
}
