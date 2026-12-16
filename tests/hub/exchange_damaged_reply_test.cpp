/// @file exchange_damaged_reply_test.cpp
/// @brief A damaged reply ends the first-reply wait of a unicast exchange at once: the next attempt follows as the
/// plan says, noise and every other wait are unchanged.

#include "hub_exchange.h"
#include "hub_core.h"
#include "proto_frame.h"
#include "proto_commands.h"
#include "proto_crypto.h"

#include "test_helpers.h"
#include "stubs/radio_test_common.h"

#include <cstring>

#include "exchange_fixture.h"

using namespace esphome::home_io_control;
using namespace exchange_test;

namespace {

/// A reception the driver found shaped like a frame whose CRC failed: bytes parse() rejects, with the mark.
RadioRxPacket damaged_packet() {
  RadioRxPacket packet{};
  packet.len = 12;
  packet.freq_hz = FREQ_CH2;
  memset(packet.data, 0xA5, packet.len);
  packet.damaged = true;
  return packet;
}

/// Noise that matched the sync word: unparsable, and without the mark.
RadioRxPacket noise_packet() {
  RadioRxPacket packet = damaged_packet();
  packet.damaged = false;
  return packet;
}

/// A settling status read of a mains target, the exchange these tests run.
struct DamagedReplyRig : ResendRig {
  IoFrame request{};
  ExchangeOptions options = read_of(decisions::ReadKind::SETTLING);
  uint32_t blocked_ms{0};

  DamagedReplyRig() { create_get_status(request, test::OWN_ID, test::DST_ID, /*low_power=*/false); }

  ExchangeOutcome run() {
    IoFrame response{};
    const uint32_t start = esphome::test_clock::peek_ms();
    const ExchangeOutcome outcome = engine.send_and_receive(request, response, FREQ_CH2, options);
    blocked_ms = esphome::test_clock::peek_ms() - start;
    return outcome;
  }
  uint32_t max_attempts() { return expected_plan(engine, tuning, decisions::ReadKind::SETTLING, request).max_attempts; }
};

}  // namespace

TEST(Exchange, ADamagedReplyOnAnEarlyAttemptStartsTheNextAttemptAtOnceAndTheExchangeSucceedsOnIt) {
  DamagedReplyRig rig;
  rig.radio.queue_rx(damaged_packet());
  rig.queue_final_reply();

  EXPECT_EQ(rig.run(), ExchangeOutcome::SUCCESS_WITH_RESPONSE);

  EXPECT_EQ(rig.radio.get_send_count(), 2) << "the damaged reply cost one attempt, the next one was answered";
  EXPECT_EQ(rig.engine.counters().damaged_replies, 1u);
  EXPECT_EQ(rig.engine.counters().parse_failures, 0u) << "a damaged reply is counted as its own, not as noise";
  EXPECT_LT(rig.blocked_ms, EXCHANGE_EARLY_RESPONSE_WAIT_MS) << "the window was not waited out";
}

TEST(Exchange, ADamagedReplyOnEveryAttemptFailsTheExchangeWithoutWaitingOutAnyWindow) {
  DamagedReplyRig rig;
  const uint32_t attempts = rig.max_attempts();
  ASSERT_GT(attempts, 1u);
  for (uint32_t i = 0; i < attempts + 3; i++)
    rig.radio.queue_rx(damaged_packet());

  EXPECT_EQ(rig.run(), ExchangeOutcome::FAILED);

  EXPECT_EQ(static_cast<uint32_t>(rig.radio.get_send_count()), attempts) << "the plan still bounds the attempts";
  EXPECT_EQ(rig.engine.counters().damaged_replies, attempts);
  EXPECT_LT(rig.blocked_ms, EXCHANGE_EARLY_RESPONSE_WAIT_MS)
      << "no attempt waited its window out, the last one (the longest window) included";
}

TEST(Exchange, ADamagedReplyOnTheLastAttemptEndsItAtOnce) {
  DamagedReplyRig rig;
  const uint32_t attempts = rig.max_attempts();
  rig.radio.queue_rx_hold_until_sent(static_cast<int>(attempts));  // silence through every attempt but the last
  rig.radio.queue_rx(damaged_packet());

  EXPECT_EQ(rig.run(), ExchangeOutcome::FAILED);

  EXPECT_EQ(static_cast<uint32_t>(rig.radio.get_send_count()), attempts);
  EXPECT_EQ(rig.engine.counters().damaged_replies, 1u);
  EXPECT_LT(rig.blocked_ms, (attempts - 1U) * (EXCHANGE_EARLY_RESPONSE_WAIT_MS + 10U) + 100U)
      << "the last attempt did not wait its own, longer window out";
}

TEST(Exchange, NoiseThatOnlyMatchedTheSyncWordDoesNotEndAnAttempt) {
  DamagedReplyRig rig;
  rig.radio.queue_rx(noise_packet());
  rig.queue_final_reply();

  EXPECT_EQ(rig.run(), ExchangeOutcome::SUCCESS_WITH_RESPONSE);

  EXPECT_EQ(rig.radio.get_send_count(), 1) << "the reply that follows the noise is heard by the same attempt";
  EXPECT_EQ(rig.engine.counters().damaged_replies, 0u);
  EXPECT_EQ(rig.engine.counters().parse_failures, 1u);
}

TEST(Exchange, AnIntactFrameOfAnotherExchangeIsIgnoredAsBefore) {
  DamagedReplyRig rig;
  uint8_t other[NODE_ID_SIZE] = {0x01, 0x02, 0x03};
  rig.queue(build_status_response(other, test::OWN_ID));
  rig.queue_final_reply();

  EXPECT_EQ(rig.run(), ExchangeOutcome::SUCCESS_WITH_RESPONSE);

  EXPECT_EQ(rig.radio.get_send_count(), 1);
  EXPECT_EQ(rig.engine.counters().damaged_replies, 0u);
}

TEST(Exchange, ADamagedFrameAfterAChallengeIsIgnoredAsUnparsableAndTheFinalWaitGoesOn) {
  DamagedReplyRig rig;
  rig.queue_challenge();
  rig.radio.queue_rx(damaged_packet());
  rig.queue_final_reply();

  EXPECT_EQ(rig.run(), ExchangeOutcome::SUCCESS_WITH_RESPONSE);

  EXPECT_EQ(rig.radio.get_send_count(), 2) << "the request and the 0x3D, no second attempt";
  EXPECT_EQ(rig.engine.counters().damaged_replies, 0u);
  EXPECT_EQ(rig.engine.counters().parse_failures, 1u);
}

TEST(Exchange, TheDamagedReplyCounterIsResetWithTheOthers) {
  DamagedReplyRig rig;
  rig.radio.queue_rx(damaged_packet());
  rig.queue_final_reply();
  ASSERT_EQ(rig.run(), ExchangeOutcome::SUCCESS_WITH_RESPONSE);
  ASSERT_EQ(rig.engine.counters().damaged_replies, 1u);

  rig.engine.reset_counters();

  EXPECT_EQ(rig.engine.counters().damaged_replies, 0u);
}

TEST(Exchange, AListenOtherThanTheFirstReplyWaitPassesADamagedPacketOnAsUnparsable) {
  DamagedReplyRig rig;
  rig.radio.queue_rx(damaged_packet());
  rig.queue_final_reply();
  ListenSpec spec;
  spec.window_ms = 100;
  spec.policy = ListenPolicy::HOLD_REQUEST_CHANNEL;
  RadioRxPacket packet{};
  IoFrame frame{};
  int unparsable = 0;
  int frames = 0;

  const ListenOutcome outcome =
      rig.engine.listen(spec, packet, frame, [&](const IoFrame *parsed, const RadioRxPacket &pkt) {
        if (parsed == nullptr) {
          EXPECT_TRUE(pkt.damaged);
          unparsable++;
          return ReplyDisposition::IGNORE;
        }
        frames++;
        return ReplyDisposition::ACCEPT;
      });

  EXPECT_EQ(outcome, ListenOutcome::ACCEPTED);
  EXPECT_EQ(unparsable, 1) << "listen() ends nothing on a damaged packet; the caller decides";
  EXPECT_EQ(frames, 1);
}
