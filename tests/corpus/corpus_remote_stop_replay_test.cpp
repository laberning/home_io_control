/// @file corpus_remote_stop_replay_test.cpp
/// @brief A remote's STOP of a travelling low-power blind, replayed through the hub on the captures' timeline.
///
/// A VELUX skylight blind that a two-way remote stops rests at 30 % and no longer hears the short start
/// preamble. The hub overhears the remote's STOP and its follow-up reads (the first capture); the blind
/// then answers a status read of the hub only when it is sent with the wake-up preamble (the second
/// capture holds that reply). What the test measures is how long after the heard STOP the cover shows
/// the stop. ADR 0145 ends the remaining-time hold on a heard STOP, so the first poll leads short and
/// then wakes the blind.
/// @ingroup hioc_hub

#include "corpus_generated.h"
#include "hub_core.h"
#include "hub_internal.h"
#include "proto_frame.h"

#include "corpus_test_helpers.h"
#include "test_helpers.h"
#include "timed_replay.h"

#include <gtest/gtest.h>

#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

using namespace esphome::home_io_control;
using test::TestableHubComponent;

namespace {

constexpr const char *REMOTE_STOP_CAPTURE = "velux_klr200_exchange_stop_while_moving_2g4";
constexpr const char *REWAKE_CAPTURE = "velux_skylight_blind_statuspoll_rewake_after_remote_stop_2g4";
constexpr const char *BLIND_ID = "516B10";
constexpr uint32_t STOP_AT_MS = 100000;    ///< The manual clock when the remote's STOP is heard.
constexpr uint32_t REPORTED_COUNT_S = 20;  ///< Remaining time of the moving report the hub holds before the STOP.
constexpr uint32_t GIVE_UP_AFTER_MS = 40000;
constexpr uint32_t TICK_MS = 20;
constexpr uint32_t LAST_REPLY_OFFSET_FRAME = 4;  ///< Index of the blind's reply in the re-wake capture.

/// How the replay of the heard STOP ended.
struct StopRun {
  bool stopped{false};
  uint32_t shown_after_ms{0};  ///< Clock when the cover showed the stop, from the STOP being heard.
  float position_pct{0};
  size_t polls_sent{0};       ///< Status reads the hub sent.
  size_t wake_polls_sent{0};  ///< Of them, those sent with the wake-up preamble.
};

/// Hub with the blind registered as a low-power cover that was last reported closing.
void register_travelling_blind(TestableHubComponent &comp, MockRadio &radio) {
  comp.initialized_ = true;
  comp.radio_ = &radio;
  const IoFrame reply = corpus_test::parse_capture_frame(corpus_test::capture_by_id(REWAKE_CAPTURE)->frames[5]);
  std::memcpy(comp.node_id_, reply.dst, NODE_ID_SIZE);
  std::memcpy(comp.system_key_, test::TEST_SYSTEM_KEY, AES_KEY_SIZE);
  comp.add_device(BLIND_ID, {.type = DeviceType::ROLLER_SHUTTER, .low_power = true});

  // The report the hub last read before the STOP: closing, a remaining time still to run.
  IoFrame moving{};
  init_frame(moving, /*is_2w=*/true, /*start=*/false, /*end=*/true, /*low_power=*/false);
  set_src(moving, reply.src);
  set_dst(moving, comp.node_id_);
  const uint8_t payload[8] = {test::STATUS_BYTE_MOVING, 0x00, 0xC8, 0x00, 0x60, 0x00, 0x00, REPORTED_COUNT_S};
  ASSERT_TRUE(set_cmd(moving, CMD_PRIVATE_RESP, payload, sizeof(payload)));
  comp.update_device_status_(moving);
}

/// Answers a status read with the captured reply, only when it went out with the wake-up preamble.
void answer_only_the_wake_up(MockRadio &radio) {
  const corpus::CorpusCapture &rewake = *corpus_test::capture_by_id(REWAKE_CAPTURE);
  const corpus::CorpusFrame &answer = rewake.frames[LAST_REPLY_OFFSET_FRAME + 1];
  const uint64_t gap_us = corpus_test::stamp_us(answer) - corpus_test::stamp_us(rewake.frames[LAST_REPLY_OFFSET_FRAME]);
  radio.set_on_send([&radio, &answer, gap_us]() {
    if (radio.get_tx_configs().back().preamble_len == MOCK_WAKE_PREAMBLE)
      radio.queue_rx_timed_after_send(corpus_test::to_rx_packet(answer), radio.get_send_count(), gap_us);
  });
}

/// Plays the first capture's overheard frames from the STOP on, then lets the hub run until its cover shows the stop.
StopRun replay_remote_stop() {
  const corpus::CorpusCapture &remote = *corpus_test::capture_by_id(REMOTE_STOP_CAPTURE);
  esphome::test_clock::ManualClock clock(STOP_AT_MS - 5000);
  MockRadioSX1262 radio;
  radio.set_model_tx_airtime(true);
  TestableHubComponent comp;
  register_travelling_blind(comp, radio);
  answer_only_the_wake_up(radio);
  esphome::test_clock::set_ms(STOP_AT_MS);

  StopRun run;
  uint8_t next_frame = 0;
  while (esphome::millis() - STOP_AT_MS < GIVE_UP_AFTER_MS) {
    // The remote's frames reach the hub at their captured offsets from the STOP.
    while (next_frame < remote.frame_count &&
           (esphome::millis() - STOP_AT_MS) * 1000ull >= corpus_test::stamp_us(remote.frames[next_frame])) {
      RadioRxPacket packet = corpus_test::to_rx_packet(remote.frames[next_frame++]);
      comp.process_received_packet_(packet);
    }
    esphome::test_scheduler::run_until(esphome::millis());
    comp.loop();
    const IoDevice *dev = comp.get_device(BLIND_ID);
    if (dev->is_stopped && dev->position != UNKNOWN_POSITION) {
      run.stopped = true;
      run.shown_after_ms = esphome::millis() - STOP_AT_MS;
      run.position_pct = dev->position;
      break;
    }
    esphome::test_clock::advance_ms(TICK_MS);
  }
  run.polls_sent = radio.get_tx_configs().size();
  for (const auto &config : radio.get_tx_configs())
    run.wake_polls_sent += config.preamble_len == MOCK_WAKE_PREAMBLE ? 1u : 0u;
  return run;
}

}  // namespace

TEST(CorpusRemoteStopReplay, TheCoverShowsTheRemotesStopAtThirtyPercentWithinSixSeconds) {
  const StopRun run = replay_remote_stop();

  ASSERT_TRUE(run.stopped) << "the cover never showed the stop";
  EXPECT_NEAR(run.position_pct, 30.0f, 0.5f) << "the blind's own reply carries 30.2 %";
  EXPECT_LE(run.shown_after_ms, 6000u);
  EXPECT_EQ(run.polls_sent, 2u) << "a short try the resting blind does not hear, then the wake-up read it answers";
  EXPECT_EQ(run.wake_polls_sent, 1u);
}
