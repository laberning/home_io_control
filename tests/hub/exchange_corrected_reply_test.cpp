/// @file exchange_corrected_reply_test.cpp
/// @brief A frame whose radio corrected one bit (ADR 0171) is accepted only as the challenge of the device the hub's
/// own unicast request went to, in the first-reply wait that asked for it; every other wait and every other frame drops
/// it unreported, and the first-reply wait ends on a refused one as on the damaged reply it arrived as.

#include "hub_exchange.h"
#include "hub_core.h"
#include "overheard_frame_observer.h"
#include "proto_frame.h"
#include "proto_commands.h"

#include "test_helpers.h"
#include "stubs/radio_test_common.h"

#include <cstring>

#include "exchange_fixture.h"

using namespace esphome::home_io_control;
using namespace exchange_test;

namespace {

/// A packet as a radio hands over a frame it corrected: bit 21 (byte 2, bit 5) was changed.
RadioRxPacket corrected_packet(const IoFrame &frame) {
  RadioRxPacket packet{};
  packet.len = serialize(frame, packet.data, sizeof(packet.data));
  packet.freq_hz = FREQ_CH2;
  packet.corrected_bit = 21;
  return packet;
}

struct CountingObserver : OverheardFrameObserver {
  int heard{0};
  void on_overheard_frame(const IoFrame &, const RadioRxPacket &, int16_t, uint32_t) override { heard++; }
};

/// A status read of a mains target; the exchange these tests run.
struct CorrectedReplyRig : ResendRig {
  IoFrame request{};
  CountingObserver observer;
  ExchangeOptions options = read_of(decisions::ReadKind::SETTLING);

  CorrectedReplyRig() {
    create_get_status(request, test::OWN_ID, test::DST_ID, /*low_power=*/false);
    engine.set_overheard_frame_observer(&observer);
  }

  ExchangeOutcome run() {
    IoFrame response{};
    return engine.send_and_receive(request, response, FREQ_CH2, options);
  }
};

/// A challenge the radio corrected, from @p src to @p dst.
RadioRxPacket corrected_challenge(const uint8_t src[NODE_ID_SIZE], const uint8_t dst[NODE_ID_SIZE]) {
  const uint8_t chal[6] = {0x01, 0x02, 0x03, 0x04, 0x05, 0x06};
  return corrected_packet(build_challenge(src, dst, chal));
}

}  // namespace

TEST(ExchangeCorrectedReply, TheDevicesCorrectedChallengeEndsTheFirstWaitWhenTheExchangeAsksForIt) {
  CorrectedReplyRig rig;
  rig.options.accepts_corrected_reply = true;
  rig.radio.queue_rx(corrected_challenge(test::DST_ID, test::OWN_ID));
  rig.queue_final_reply();

  EXPECT_EQ(rig.run(), ExchangeOutcome::SUCCESS_WITH_RESPONSE);

  EXPECT_EQ(rig.radio.get_send_count(), 2) << "the request, then the answer to the corrected challenge, no resend";
}

TEST(ExchangeCorrectedReply, ACorrectedDirectAnswerEndsTheAttemptAsADamagedReplyAndTheNextOneIsHeard) {
  CorrectedReplyRig rig;
  rig.options.accepts_corrected_reply = true;
  rig.radio.queue_rx(corrected_packet(build_status_response(test::DST_ID, test::OWN_ID)));
  rig.queue_final_reply();

  EXPECT_EQ(rig.run(), ExchangeOutcome::SUCCESS_WITH_RESPONSE);

  EXPECT_EQ(rig.radio.get_send_count(), 2) << "the corrected value never stood: the request went out again at once";
  EXPECT_EQ(rig.engine.counters().damaged_replies, 1u) << "it ended the wait as the damaged reply it arrived as";
  EXPECT_EQ(rig.observer.heard, 0) << "a dropped corrected frame is not reported as overheard";
}

TEST(ExchangeCorrectedReply, TheRadioIsArmedForTheFirstWaitOnlyAndDisarmedAfterIt) {
  CorrectedReplyRig rig;
  rig.options.accepts_corrected_reply = true;
  rig.queue_final_reply();

  ASSERT_EQ(rig.run(), ExchangeOutcome::SUCCESS_WITH_RESPONSE);

  EXPECT_EQ(rig.radio.rx_bit_correction_calls(), (std::vector<bool>{true, false}));
  EXPECT_FALSE(rig.radio.rx_bit_correction_armed());
}

TEST(ExchangeCorrectedReply, AnExchangeThatDoesNotAskNeverArmsTheRadioAndDropsACorrectedChallenge) {
  CorrectedReplyRig rig;  // options.accepts_corrected_reply stays false: pairing, probes, key pulls
  rig.radio.queue_rx(corrected_challenge(test::DST_ID, test::OWN_ID));
  rig.queue_final_reply();

  EXPECT_EQ(rig.run(), ExchangeOutcome::SUCCESS_WITH_RESPONSE);

  EXPECT_TRUE(rig.radio.rx_bit_correction_calls().empty()) << "the radio was never asked to correct";
  EXPECT_EQ(rig.radio.get_send_count(), 1) << "the corrected frame was dropped and the intact one that followed heard";
  EXPECT_EQ(rig.observer.heard, 0) << "a dropped corrected frame is not reported as overheard";
}

TEST(ExchangeCorrectedReply, ACorrectedChallengeFromAnotherDeviceIsDroppedAndNotReportedAsOverheard) {
  CorrectedReplyRig rig;
  rig.options.accepts_corrected_reply = true;
  const uint8_t other[NODE_ID_SIZE] = {0x01, 0x02, 0x03};
  rig.radio.queue_rx(corrected_challenge(other, test::OWN_ID));
  rig.queue_final_reply();

  EXPECT_EQ(rig.run(), ExchangeOutcome::SUCCESS_WITH_RESPONSE);

  EXPECT_EQ(rig.observer.heard, 0);
  EXPECT_EQ(rig.radio.get_send_count(), 2) << "no 0x3D went out; the refused frame ended the attempt as damaged";
}

TEST(ExchangeCorrectedReply, ACorrectedChallengeAddressedToAnotherNodeIsDropped) {
  CorrectedReplyRig rig;
  rig.options.accepts_corrected_reply = true;
  const uint8_t other[NODE_ID_SIZE] = {0x01, 0x02, 0x03};
  rig.radio.queue_rx(corrected_challenge(test::DST_ID, other));
  rig.queue_final_reply();

  EXPECT_EQ(rig.run(), ExchangeOutcome::SUCCESS_WITH_RESPONSE);

  EXPECT_EQ(rig.observer.heard, 0);
  EXPECT_EQ(rig.radio.get_send_count(), 2) << "no 0x3D went out; the refused frame ended the attempt as damaged";
}

TEST(ExchangeCorrectedReply, AnIntactFrameOfAnotherExchangeIsStillReportedAsOverheard) {
  CorrectedReplyRig rig;
  rig.options.accepts_corrected_reply = true;
  const uint8_t other[NODE_ID_SIZE] = {0x01, 0x02, 0x03};
  rig.queue(build_status_response(other, test::OWN_ID));
  rig.queue_final_reply();

  EXPECT_EQ(rig.run(), ExchangeOutcome::SUCCESS_WITH_RESPONSE);

  EXPECT_EQ(rig.observer.heard, 1) << "only a corrected frame is held back; an intact one is reported as before";
}

// === The listen primitive ===

TEST(ExchangeCorrectedReply, AListenThatDoesNotAcceptACorrectedFrameNeverHandsItToItsHandler) {
  CorrectedReplyRig rig;
  rig.radio.queue_rx(corrected_packet(build_status_response(test::DST_ID, test::OWN_ID)));
  ListenSpec spec;
  spec.window_ms = 50;
  RadioRxPacket packet{};
  IoFrame frame{};
  int handled = 0;

  const ListenOutcome outcome = rig.engine.listen(spec, packet, frame, [&](const IoFrame *, const RadioRxPacket &) {
    handled++;
    return ReplyDisposition::ACCEPT;
  });

  EXPECT_EQ(outcome, ListenOutcome::TIMED_OUT);
  EXPECT_EQ(handled, 0);
  EXPECT_TRUE(rig.radio.rx_bit_correction_calls().empty());
}

TEST(ExchangeCorrectedReply, AListenThatAcceptsOneArmsTheRadioForItsLengthAndHandsItToItsHandler) {
  CorrectedReplyRig rig;
  rig.radio.queue_rx(corrected_packet(build_status_response(test::DST_ID, test::OWN_ID)));
  ListenSpec spec;
  spec.window_ms = 50;
  spec.accepts_corrected_frame = true;
  RadioRxPacket packet{};
  IoFrame frame{};

  const ListenOutcome outcome =
      rig.engine.listen(spec, packet, frame, [&](const IoFrame *parsed, const RadioRxPacket &pkt) {
        EXPECT_TRUE(pkt.corrected());
        EXPECT_TRUE(parsed != nullptr);
        return ReplyDisposition::ACCEPT;
      });

  EXPECT_EQ(outcome, ListenOutcome::ACCEPTED);
  EXPECT_EQ(rig.radio.rx_bit_correction_calls(), (std::vector<bool>{true, false}));
}
