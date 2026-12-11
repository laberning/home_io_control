/// @file proto_commands_probe_builders_test.cpp
/// @brief Byte-exact replay of the Step 2 diagnostic-probe builders against real captured
/// requests — the strongest available check that create_get_status_extended() and
/// create_private2_read() reproduce exactly what a real Somfy hub transmits.

#include "proto_commands.h"
#include "proto_constants.h"
#include "proto_frame.h"
#include "device_transfer_tables.h"

#include "corpus_test_helpers.h"
#include "test_helpers.h"

#include <algorithm>
#include <cstring>
#include <functional>
#include <gtest/gtest.h>
#include <iterator>
#include <span>
#include <vector>

using namespace esphome::home_io_control;

namespace {

const corpus::CorpusCapture *find_capture(const char *id) {
  auto matches =
      corpus_test::captures_where([&](const corpus::CorpusCapture *c) { return std::strcmp(c->id, id) == 0; });
  if (matches.empty())
    return nullptr;
  return matches.front();
}

/// Builds `frame` via `builder`, serializes it, and asserts the result is byte-identical to the
/// captured frame at `capture_id`/`frame_index` (CRC-stripped — all these fixtures are
/// `crc: absent`).
void expect_builder_matches_capture(const char *capture_id, uint8_t frame_index,
                                    const std::function<bool(IoFrame &, const uint8_t *, const uint8_t *)> &builder) {
  const corpus::CorpusCapture *capture = find_capture(capture_id);
  ASSERT_NE(capture, nullptr) << "capture not found: " << capture_id;
  ASSERT_LT(frame_index, capture->frame_count);
  const corpus::CorpusFrame &cf = capture->frames[frame_index];
  IoFrame captured = corpus_test::parse_capture_frame(cf);

  IoFrame built{};
  ASSERT_TRUE(builder(built, captured.src, captured.dst)) << "builder should succeed for " << capture_id;

  uint8_t built_bytes[64] = {0};
  uint8_t built_len = serialize(built, built_bytes, sizeof(built_bytes));
  uint8_t expected_len = corpus_test::wire_len(cf);

  ASSERT_EQ(built_len, expected_len) << "wire length mismatch for " << capture_id;
  EXPECT_EQ(0, std::memcmp(built_bytes, cf.bytes, expected_len)) << "wire bytes mismatch for " << capture_id;
}

}  // namespace

TEST(ProtoCommandsProbeBuilders, PrivateFunctionMatchesGetStatusShape) {
  // create_get_status() is create_private_function() frozen at PRIVATE_GET_POSITION_STATUS —
  // the existing CreateGetStatus test already pins this byte-for-byte; this just confirms the
  // generalized entry point produces the identical frame for the same function_id.
  IoFrame via_status{}, via_function{};
  ASSERT_TRUE(create_get_status(via_status, test::OWN_ID, test::DST_ID, /*low_power=*/true));
  ASSERT_TRUE(create_private_function(via_function, test::OWN_ID, test::DST_ID, /*low_power=*/true, 0x03));

  uint8_t status_bytes[64] = {0}, function_bytes[64] = {0};
  uint8_t status_len = serialize(via_status, status_bytes, sizeof(status_bytes));
  uint8_t function_len = serialize(via_function, function_bytes, sizeof(function_bytes));
  ASSERT_EQ(status_len, function_len);
  EXPECT_EQ(0, std::memcmp(status_bytes, function_bytes, status_len));
}

TEST(ProtoCommandsProbeBuilders, GetStatusExtendedMatchesFixture11SelectorN0) {
  expect_builder_matches_capture("multi_somfy_probe_extended_private_both_selectors", 0,
                                 [](IoFrame &f, const uint8_t *own, const uint8_t *dst) {
                                   return create_get_status_extended(f, own, dst, /*low_power=*/true, 0x80, 0x00);
                                 });
}

TEST(ProtoCommandsProbeBuilders, GetStatusExtendedMatchesFixture11SelectorN1) {
  expect_builder_matches_capture("multi_somfy_probe_extended_private_both_selectors", 1,
                                 [](IoFrame &f, const uint8_t *own, const uint8_t *dst) {
                                   return create_get_status_extended(f, own, dst, /*low_power=*/true, 0x80, 0x01);
                                 });
}

TEST(ProtoCommandsProbeBuilders, Private2ReadMatchesFixture9LongForm) {
  // Fixture 9's request carries CTRL1_LOW_POWER set (target: a solar shutter).
  expect_builder_matches_capture("multi_somfy_probe_private2_long_form", 0,
                                 [](IoFrame &f, const uint8_t *own, const uint8_t *dst) {
                                   return create_private2_read(f, own, dst, 0x06, true, /*low_power=*/true);
                                 });
}

TEST(ProtoCommandsProbeBuilders, Private2ReadMatchesFixture10ShortFormModifier09) {
  // Fixture 10's requests carry CTRL1_LOW_POWER clear (target: 586E37, a mains switch) —
  // deliberately the opposite of fixture 9, so these two tests together would catch a
  // low_power/long_form mixup (see create_private2_read()'s doxygen for why they are not the
  // same parameter).
  expect_builder_matches_capture("multi_somfy_probe_private2_short_form", 0,
                                 [](IoFrame &f, const uint8_t *own, const uint8_t *dst) {
                                   return create_private2_read(f, own, dst, 0x09, false, /*low_power=*/false);
                                 });
}

TEST(ProtoCommandsProbeBuilders, Private2ReadMatchesFixture10ShortFormModifier03) {
  expect_builder_matches_capture("multi_somfy_probe_private2_short_form", 1,
                                 [](IoFrame &f, const uint8_t *own, const uint8_t *dst) {
                                   return create_private2_read(f, own, dst, POS_VENT_MODIFIER, false,
                                                               /*low_power=*/false);
                                 });
}

TEST(ProtoCommandsProbeBuilders, Private2ReadLowPowerIsIndependentOfLongForm) {
  // Neither corpus fixture exercises "short form to a solar device" or "long form to a mains
  // device" -- both combinations are unreachable by capture but reachable by probe. This pins
  // that low_power is a real, independent parameter rather than silently following long_form.
  IoFrame short_form_low_power{};
  ASSERT_TRUE(create_private2_read(short_form_low_power, test::OWN_ID, test::DST_ID, 0x06, false, true));
  EXPECT_TRUE((short_form_low_power.ctrl1 & CTRL1_LOW_POWER) != 0);

  IoFrame long_form_mains{};
  ASSERT_TRUE(create_private2_read(long_form_mains, test::OWN_ID, test::DST_ID, 0x06, true, false));
  EXPECT_TRUE((long_form_mains.ctrl1 & CTRL1_LOW_POWER) == 0);
}

namespace {

/// Serializes create_status_mp_fp_read() and compares it with `expected` byte for byte.
void expect_status_mp_fp_bytes(const uint8_t (&own)[3], const uint8_t (&dst)[3], bool low_power,
                               const std::vector<uint8_t> &expected) {
  IoFrame frame{};
  ASSERT_TRUE(create_status_mp_fp_read(frame, own, dst, low_power));
  uint8_t bytes[64] = {0};
  const uint8_t len = serialize(frame, bytes, sizeof(bytes));
  ASSERT_EQ(len, expected.size());
  EXPECT_EQ(0, std::memcmp(bytes, expected.data(), expected.size()));
}

}  // namespace

TEST(ProtoCommandsProbeBuilders, StatusMpFpReadMatchesLowPowerRequestFromALiveKlf200) {
  // A KLF 200 request to a low-power device (CTRL1 20), heard on air.
  expect_status_mp_fp_bytes({0x82, 0xE9, 0x00}, {0x05, 0x65, 0xE7}, /*low_power=*/true,
                            {0x52, 0x20, 0x05, 0x65, 0xE7, 0x82, 0xE9, 0x00, 0x03, 0x01, 0xFE, 0x01, 0x01, 0x01, 0x01,
                             0x01, 0x01, 0x01, 0x00});
}

TEST(ProtoCommandsProbeBuilders, StatusMpFpReadMatchesMainsRequestFromALiveKlf200) {
  // The 868 MHz request (CTRL1 00 = mains-class target): 176 identical copies in 24 minutes.
  expect_status_mp_fp_bytes({0x97, 0xDE, 0x1A}, {0x87, 0xDD, 0xE2}, /*low_power=*/false,
                            {0x52, 0x00, 0x87, 0xDD, 0xE2, 0x97, 0xDE, 0x1A, 0x03, 0x01, 0xFE, 0x01, 0x01, 0x01, 0x01,
                             0x01, 0x01, 0x01, 0x00});
}

TEST(ProtoCommandsProbeBuilders, StatusMpFpReadWithSecondBitmapListsOneTypePerFpBit) {
  IoFrame frame{};
  ASSERT_TRUE(create_status_mp_fp_read(frame, test::OWN_ID, test::DST_ID, false, 0x00, 0x43));
  const uint8_t expected43[] = {0x01, 0x00, 0x43, 0x01, 0x01, 0x01};
  ASSERT_EQ(frame.data_len, sizeof(expected43));
  EXPECT_EQ(0, std::memcmp(frame.data, expected43, sizeof(expected43)));

  ASSERT_TRUE(create_status_mp_fp_read(frame, test::OWN_ID, test::DST_ID, false, 0x00, 0x78));
  const uint8_t expected78[] = {0x01, 0x00, 0x78, 0x01, 0x01, 0x01, 0x01};
  ASSERT_EQ(frame.data_len, sizeof(expected78));
  EXPECT_EQ(0, std::memcmp(frame.data, expected78, sizeof(expected78)));
}

TEST(ProtoCommandsProbeBuilders, StatusMpFpReadRejectsEmptyAndOversizedSelections) {
  IoFrame frame{};
  EXPECT_FALSE(create_status_mp_fp_read(frame, test::OWN_ID, test::DST_ID, false, 0x00, 0x00));
  EXPECT_FALSE(create_status_mp_fp_read(frame, test::OWN_ID, test::DST_ID, false, 0x00, 0xFF));
  EXPECT_FALSE(create_status_mp_fp_read(frame, test::OWN_ID, test::DST_ID, false, 0xFE, 0x01));
}

TEST(ProtoCommandsProbeBuilders, LimitationStatusReadMinimumMatchesKlf200Request) {
  IoFrame frame{};
  const uint8_t own[3] = {0x97, 0xDE, 0x1A};
  const uint8_t dst[3] = {0x51, 0xE3, 0x03};
  ASSERT_TRUE(create_limitation_status_read(frame, own, dst, LimitationType::MINIMUM, /*low_power=*/false));
  uint8_t bytes[64] = {0};
  const uint8_t len = serialize(frame, bytes, sizeof(bytes));
  const std::vector<uint8_t> expected = {0x4B, 0x00, 0x51, 0xE3, 0x03, 0x97, 0xDE, 0x1A, 0x25, 0x80, 0x00, 0x00};
  ASSERT_EQ(len, expected.size());
  EXPECT_EQ(0, std::memcmp(bytes, expected.data(), expected.size()));
}

TEST(ProtoCommandsProbeBuilders, LimitationStatusReadMaximumMatchesKlf200Request) {
  IoFrame frame{};
  const uint8_t own[3] = {0x97, 0xDE, 0x1A};
  const uint8_t dst[3] = {0x51, 0xE3, 0x03};
  ASSERT_TRUE(create_limitation_status_read(frame, own, dst, LimitationType::MAXIMUM, /*low_power=*/false));
  uint8_t bytes[64] = {0};
  const uint8_t len = serialize(frame, bytes, sizeof(bytes));
  const std::vector<uint8_t> expected = {0x4B, 0x00, 0x51, 0xE3, 0x03, 0x97, 0xDE, 0x1A, 0x25, 0xC0, 0x00, 0x00};
  ASSERT_EQ(len, expected.size());
  EXPECT_EQ(0, std::memcmp(bytes, expected.data(), expected.size()));
}

TEST(ProtoCommandsProbeBuilders, LimitationStatusReadSetsLowPowerFlagOnRequest) {
  IoFrame frame{};
  ASSERT_TRUE(create_limitation_status_read(frame, test::OWN_ID, test::DST_ID, LimitationType::MINIMUM, true));
  EXPECT_TRUE((frame.ctrl1 & CTRL1_LOW_POWER) != 0);
  ASSERT_TRUE(create_limitation_status_read(frame, test::OWN_ID, test::DST_ID, LimitationType::MINIMUM, false));
  EXPECT_TRUE((frame.ctrl1 & CTRL1_LOW_POWER) == 0);
}

TEST(ProtoCommandsProbeBuilders, SubscribeEventBuildsBothAllowlistedEvents) {
  IoFrame frame{};
  const uint8_t own[3] = {0x97, 0xDE, 0x1A};
  const uint8_t dst[3] = {0x51, 0xE3, 0x03};
  struct Case {
    uint16_t event;
    uint8_t hi;
    uint8_t lo;
  };
  for (const Case &c : {Case{EVENT_BATTERY_LEVEL_CHANGE, 0x20, 0x01}, Case{EVENT_LOCAL_SENSOR, 0x20, 0x05}}) {
    ASSERT_TRUE(create_subscribe_event(frame, own, dst, c.event, /*low_power=*/false));
    uint8_t bytes[64] = {0};
    const uint8_t len = serialize(frame, bytes, sizeof(bytes));
    // CTRL0 0x4B = start+end, 2W, 3 data bytes; CTRL1 0x00 = mains class.
    const std::vector<uint8_t> expected = {0x4B, 0x00, 0x51, 0xE3, 0x03, 0x97, 0xDE, 0x1A, 0x73, 0x01, c.hi, c.lo};
    ASSERT_EQ(len, expected.size());
    EXPECT_EQ(0, std::memcmp(bytes, expected.data(), expected.size()));
  }
}

TEST(ProtoCommandsProbeBuilders, SubscribeEventSetsLowPowerFlag) {
  IoFrame frame{};
  ASSERT_TRUE(create_subscribe_event(frame, test::OWN_ID, test::DST_ID, EVENT_LOCAL_SENSOR, true));
  EXPECT_TRUE((frame.ctrl1 & CTRL1_LOW_POWER) != 0);
  ASSERT_TRUE(create_subscribe_event(frame, test::OWN_ID, test::DST_ID, EVENT_LOCAL_SENSOR, false));
  EXPECT_TRUE((frame.ctrl1 & CTRL1_LOW_POWER) == 0);
}

TEST(ProtoCommandsProbeBuilders, SubscribeEventRefusesEveryIdOutsideTheAllowlist) {
  IoFrame frame{};
  for (const uint16_t event : {0x0000, 0x2000, 0x2002, 0x2004, 0x2006, 0x1001, 0xFFFF}) {
    EXPECT_FALSE(create_subscribe_event(frame, test::OWN_ID, test::DST_ID, event, false))
        << "event 0x" << std::hex << event;
  }
}

TEST(ProtoCommandsProbeBuilders, UnsubscribeEventClearsTheActionByte) {
  IoFrame frame{};
  const uint8_t own[3] = {0x97, 0xDE, 0x1A};
  const uint8_t dst[3] = {0x51, 0xE3, 0x03};
  ASSERT_TRUE(create_unsubscribe_event(frame, own, dst, EVENT_LOCAL_SENSOR, /*low_power=*/true));
  uint8_t bytes[64] = {0};
  const uint8_t len = serialize(frame, bytes, sizeof(bytes));
  ASSERT_EQ(len, 12);
  EXPECT_EQ(bytes[8], CMD_SUBSCRIBE_EVENT);
  EXPECT_EQ(bytes[9], 0x00) << "the unsubscribe action";
  EXPECT_EQ(bytes[10], 0x20);
  EXPECT_EQ(bytes[11], 0x05);
  EXPECT_TRUE((frame.ctrl1 & CTRL1_LOW_POWER) != 0);
}

TEST(ProtoCommandsProbeBuilders, UnsubscribeEventRefusesEveryIdOutsideTheAllowlist) {
  IoFrame frame{};
  for (const uint16_t event : {0x0000, 0x2002, 0x2006, 0xFFFF}) {
    EXPECT_FALSE(create_unsubscribe_event(frame, test::OWN_ID, test::DST_ID, event, false))
        << "event 0x" << std::hex << event;
  }
}

TEST(ProtoCommandsProbeBuilders, GeneralInfo3NoPayload) {
  IoFrame frame{};
  ASSERT_TRUE(create_general_info3(frame, test::OWN_ID, test::DST_ID, true));
  EXPECT_EQ(frame.cmd, CMD_GET_GENERAL_INFO3);
  EXPECT_EQ(frame.data_len, 0);
  EXPECT_TRUE((frame.ctrl1 & CTRL1_LOW_POWER) != 0);
}

TEST(ProtoCommandsProbeBuilders, GeneralInfo3RespectsLowPowerFalse) {
  IoFrame frame{};
  ASSERT_TRUE(create_general_info3(frame, test::OWN_ID, test::DST_ID, false));
  EXPECT_TRUE((frame.ctrl1 & CTRL1_LOW_POWER) == 0);
}

TEST(ProtoCommandsProbeBuilders, GetInfo1NoPayload) {
  IoFrame frame{};
  ASSERT_TRUE(create_get_info1(frame, test::OWN_ID, test::DST_ID, /*low_power=*/true));
  EXPECT_EQ(frame.cmd, CMD_GET_INFO1);
  EXPECT_EQ(frame.data_len, 0);
  EXPECT_TRUE((frame.ctrl1 & CTRL1_LOW_POWER) != 0);

  IoFrame mains{};
  ASSERT_TRUE(create_get_info1(mains, test::OWN_ID, test::DST_ID, /*low_power=*/false));
  EXPECT_TRUE((mains.ctrl1 & CTRL1_LOW_POWER) == 0);
}

TEST(ProtoCommandsProbeBuilders, GetInfo2NoPayload) {
  IoFrame frame{};
  ASSERT_TRUE(create_get_info2(frame, test::OWN_ID, test::DST_ID, /*low_power=*/true));
  EXPECT_EQ(frame.cmd, CMD_GET_INFO2);
  EXPECT_EQ(frame.data_len, 0);
  EXPECT_TRUE((frame.ctrl1 & CTRL1_LOW_POWER) != 0);

  IoFrame mains{};
  ASSERT_TRUE(create_get_info2(mains, test::OWN_ID, test::DST_ID, /*low_power=*/false));
  EXPECT_TRUE((mains.ctrl1 & CTRL1_LOW_POWER) == 0);
}

TEST(ProtoCommandsProbeBuilders, NoPayloadRequestsShareOneShape) {
  // Pins the shared no-payload builder: create_get_name / create_general_info3 / create_get_info1
  // / create_get_info2 all route through one helper, so with the same arguments their serialized
  // frames differ *only* in the command byte -- and that byte is the one each builder names.
  struct NoPayloadBuilder {
    const char *name;
    uint8_t cmd;
    std::function<bool(IoFrame &)> build;
  };
  const NoPayloadBuilder builders[] = {
      {"get_name", CMD_GET_NAME, [](IoFrame &f) { return create_get_name(f, test::OWN_ID, test::DST_ID, true); }},
      {"general_info3", CMD_GET_GENERAL_INFO3,
       [](IoFrame &f) { return create_general_info3(f, test::OWN_ID, test::DST_ID, true); }},
      {"get_info1", CMD_GET_INFO1, [](IoFrame &f) { return create_get_info1(f, test::OWN_ID, test::DST_ID, true); }},
      {"get_info2", CMD_GET_INFO2, [](IoFrame &f) { return create_get_info2(f, test::OWN_ID, test::DST_ID, true); }},
  };

  uint8_t ref_bytes[64] = {0};
  uint8_t ref_len = 0;
  for (size_t i = 0; i < std::size(builders); i++) {
    SCOPED_TRACE(builders[i].name);
    IoFrame f{};
    ASSERT_TRUE(builders[i].build(f));
    uint8_t bytes[64] = {0};
    const uint8_t len = serialize(f, bytes, sizeof(bytes));
    ASSERT_GT(len, 0u);
    if (i == 0) {
      ref_len = len;
      std::memcpy(ref_bytes, bytes, len);
      continue;
    }
    ASSERT_EQ(len, ref_len) << "wire length differs from get_name";
    // Exactly one byte may differ from the reference frame, and it must be the command byte this
    // builder claims to send -- a same-length frame differing somewhere else would pass a bare
    // "one byte differs" count.
    int diffs = 0;
    int diff_offset = -1;
    for (uint8_t b = 0; b < len; b++) {
      if (bytes[b] != ref_bytes[b]) {
        diffs++;
        diff_offset = b;
      }
    }
    ASSERT_EQ(diffs, 1) << "differs from get_name in more than just the command byte";
    EXPECT_EQ(bytes[diff_offset], builders[i].cmd) << "the differing byte is not this builder's command byte";
    EXPECT_EQ(ref_bytes[diff_offset], CMD_GET_NAME) << "the differing byte is not get_name's command byte";
  }
}

TEST(ProtoCommandsProbeBuilders, GeneralInfo3MatchesFixture12CapturedRequest) {
  // Frame 2 of velux_kig300_probe_capability_burst: "48 00 58 6E 36 CA 0A 18 58", a real captured
  // CMD_GET_GENERAL_INFO3 request with CTRL1_LOW_POWER clear.
  expect_builder_matches_capture("velux_kig300_probe_capability_burst", 2,
                                 [](IoFrame &f, const uint8_t *own, const uint8_t *dst) {
                                   return create_general_info3(f, own, dst, /*low_power=*/false);
                                 });
}

// The community fixtures above pin the builders against a capture of *another* hub's output.
// The own-hardware captures below pin them against a capture of *our own* builders' output
// through the probe_device() action -- the difference between "the builder can reproduce a real
// hub's bytes" and "the builder reproduces what we actually put on air".

TEST(ProtoCommandsProbeBuilders, PrivateFunctionMatchesOwnHardwareFn06Probe) {
  expect_builder_matches_capture("somfy_awning_probe_private_fn_lr1121", 0,
                                 [](IoFrame &f, const uint8_t *own, const uint8_t *dst) {
                                   return create_private_function(f, own, dst, /*low_power=*/true, 0x06);
                                 });
}

TEST(ProtoCommandsProbeBuilders, PrivateFunctionMatchesOwnHardwareFn09Probe) {
  expect_builder_matches_capture("somfy_izymo_dimmer_probe_private_fn_lr1121", 2,
                                 [](IoFrame &f, const uint8_t *own, const uint8_t *dst) {
                                   return create_private_function(f, own, dst, /*low_power=*/true, 0x09);
                                 });
}

TEST(ProtoCommandsProbeBuilders, GetStatusExtendedMatchesOwnHardwareBlock00Probe) {
  expect_builder_matches_capture("somfy_awning_probe_status_ext_lr1121", 0,
                                 [](IoFrame &f, const uint8_t *own, const uint8_t *dst) {
                                   return create_get_status_extended(f, own, dst, /*low_power=*/true, 0x80, 0x00);
                                 });
}

TEST(ProtoCommandsProbeBuilders, GetStatusExtendedMatchesOwnHardwareBlock01Probe) {
  expect_builder_matches_capture("somfy_awning_probe_status_ext_lr1121", 2,
                                 [](IoFrame &f, const uint8_t *own, const uint8_t *dst) {
                                   return create_get_status_extended(f, own, dst, /*low_power=*/true, 0x80, 0x01);
                                 });
}

TEST(ProtoCommandsProbeBuilders, GeneralInfo3MatchesOwnHardwareProbe) {
  // low_power=true, unlike GeneralInfo3MatchesFixture12CapturedRequest above -- every probe
  // builder call sends low_power=true (see build_probe_general_info3() in diagnostic_probes.cpp).
  expect_builder_matches_capture("somfy_awning_probe_general_info3_lr1121", 0,
                                 [](IoFrame &f, const uint8_t *own, const uint8_t *dst) {
                                   return create_general_info3(f, own, dst, /*low_power=*/true);
                                 });
}

TEST(ProtoCommandsProbeBuilders, Private2ReadMatchesOwnHardwareFavoriteProbe) {
  expect_builder_matches_capture("somfy_awning_probe_private2_favorite_lr1121", 0,
                                 [](IoFrame &f, const uint8_t *own, const uint8_t *dst) {
                                   return create_private2_read(f, own, dst, 0x00, /*long_form=*/true,
                                                               /*low_power=*/true);
                                 });
}

TEST(ProtoCommandsProbeBuilders, Private2ReadMatchesOwnHardwareVentProbe) {
  expect_builder_matches_capture("somfy_awning_probe_private2_vent_lr1121", 0,
                                 [](IoFrame &f, const uint8_t *own, const uint8_t *dst) {
                                   return create_private2_read(f, own, dst, POS_VENT_MODIFIER, /*long_form=*/true,
                                                               /*low_power=*/true);
                                 });
}

// --- Trailing DEFAULTED parameters on the two CMD_PRIVATE builders ---------------------------
// The point of the default is that every existing call site and corpus fixture stays
// byte-identical. The fixture replays above (GetStatusExtendedMatchesFixture11SelectorN0/N1,
// GetStatusExtendedMatchesOwnHardwareBlock00/01Probe, PrivateFunctionMatchesOwnHardwareFn06/09Probe)
// are the stronger half of that guarantee; these two pin the defaulted-vs-explicit equivalence
// directly.

TEST(ProtoCommandsProbeBuilders, GetStatusExtendedDefaultFunctionIdIsByteIdenticalToPreChange) {
  IoFrame implicit_default{}, explicit_default{};
  ASSERT_TRUE(create_get_status_extended(implicit_default, test::OWN_ID, test::DST_ID, /*low_power=*/true, 0x80, 0x01));
  ASSERT_TRUE(create_get_status_extended(explicit_default, test::OWN_ID, test::DST_ID, /*low_power=*/true, 0x80, 0x01,
                                         PRIVATE_GET_POSITION_STATUS));

  uint8_t a[64] = {0}, b[64] = {0};
  uint8_t a_len = serialize(implicit_default, a, sizeof(a));
  uint8_t b_len = serialize(explicit_default, b, sizeof(b));
  ASSERT_EQ(a_len, b_len);
  EXPECT_EQ(0, std::memcmp(a, b, a_len));
}

TEST(ProtoCommandsProbeBuilders, PrivateFunctionDefaultSubIndexIsByteIdenticalToPreChange) {
  IoFrame implicit_default{}, explicit_default{};
  ASSERT_TRUE(create_private_function(implicit_default, test::OWN_ID, test::DST_ID, /*low_power=*/true, 0x09));
  ASSERT_TRUE(create_private_function(explicit_default, test::OWN_ID, test::DST_ID, /*low_power=*/true, 0x09, 0x00));

  uint8_t a[64] = {0}, b[64] = {0};
  uint8_t a_len = serialize(implicit_default, a, sizeof(a));
  uint8_t b_len = serialize(explicit_default, b, sizeof(b));
  ASSERT_EQ(a_len, b_len);
  EXPECT_EQ(0, std::memcmp(a, b, a_len));
}

TEST(ProtoCommandsProbeBuilders, GetStatusExtendedCarriesChosenFunctionId) {
  IoFrame f{};
  ASSERT_TRUE(create_get_status_extended(f, test::OWN_ID, test::DST_ID, /*low_power=*/true, 0x80, 0x00, 0x09));
  EXPECT_EQ(f.cmd, CMD_PRIVATE);
  EXPECT_EQ(f.data_len, 4);
  const uint8_t want_09_00[4] = {0x09, 0x80, 0x00, 0x00};
  EXPECT_EQ(0, std::memcmp(f.data, want_09_00, 4));
  EXPECT_TRUE((f.ctrl1 & CTRL1_LOW_POWER) != 0);

  IoFrame f2{};
  ASSERT_TRUE(create_get_status_extended(f2, test::OWN_ID, test::DST_ID, /*low_power=*/false, 0x80, 0x01, 0x09));
  const uint8_t want_09_01[4] = {0x09, 0x80, 0x01, 0x00};
  EXPECT_EQ(0, std::memcmp(f2.data, want_09_01, 4));
  EXPECT_TRUE((f2.ctrl1 & CTRL1_LOW_POWER) == 0);

  IoFrame f3{};
  ASSERT_TRUE(create_get_status_extended(f3, test::OWN_ID, test::DST_ID, /*low_power=*/true, 0x80, 0x00, 0x06));
  const uint8_t want_06_00[4] = {0x06, 0x80, 0x00, 0x00};
  EXPECT_EQ(0, std::memcmp(f3.data, want_06_00, 4));

  IoFrame f4{};
  ASSERT_TRUE(create_get_status_extended(f4, test::OWN_ID, test::DST_ID, /*low_power=*/true, 0x80, 0x80, 0x06));
  const uint8_t want_06_80[4] = {0x06, 0x80, 0x80, 0x00};
  EXPECT_EQ(0, std::memcmp(f4.data, want_06_80, 4));
}

TEST(ProtoCommandsProbeBuilders, PrivateFunctionCarriesChosenSubIndex) {
  IoFrame f{};
  ASSERT_TRUE(create_private_function(f, test::OWN_ID, test::DST_ID, /*low_power=*/true, 0x09, 0x01));
  EXPECT_EQ(f.cmd, CMD_PRIVATE);
  EXPECT_EQ(f.data_len, 3);
  const uint8_t want[3] = {0x09, 0x01, 0x00};
  EXPECT_EQ(0, std::memcmp(f.data, want, 3));
}

// --- Data transport read (ADR 0062) --------------------------------------------------------------

namespace {
/// The object the probe row @p index opens (every probe row is a one-step recipe).
const TransferObject &probe_object(size_t index) { return TRANSFER_RECIPES[index].opens.front().object; }

/// The bytes a transfer-open frame to DST_ID carries from its CTRL0 on, for the given object and offset.
std::vector<uint8_t> expected_open_bytes(const uint8_t own[3], const uint8_t dst[3], const TransferObject &object,
                                         uint16_t offset) {
  // CTRL0 0x51 = start+end, 2W, 9 data bytes (18 bytes on the wire). Payload: SAAC originator, class, 00, object
  // id, offset (big-endian), a zero length word.
  return {0x51,
          0x00,
          dst[0],
          dst[1],
          dst[2],
          own[0],
          own[1],
          own[2],
          0x46,
          0x08,
          object.object_class,
          0x00,
          static_cast<uint8_t>(object.id >> 8),
          static_cast<uint8_t>(object.id & 0xFF),
          static_cast<uint8_t>(offset >> 8),
          static_cast<uint8_t>(offset & 0xFF),
          0x00,
          0x00};
}
}  // namespace

TEST(ProtoCommandsProbeBuilders, TransferOpenBuildsTheReadBytesForEveryAllowlistedObject) {
  IoFrame frame{};
  const uint8_t own[3] = {0x97, 0xDE, 0x1A};
  const uint8_t dst[3] = {0x51, 0xE3, 0x03};
  for (const TransferRecipe &recipe : TRANSFER_RECIPES) {
    // A probe row reads at offset 0 only; a row with listed offsets is opened at its first one.
    const uint16_t offset = recipe.offsets.empty() ? 0 : recipe.offsets.front();
    for (const TransferOpenStep &step : recipe.opens) {
      SCOPED_TRACE(step.object.id);
      ASSERT_TRUE(create_transfer_open(frame, own, dst, step.object, offset, /*low_power=*/false, TRANSFER_RECIPES));
      uint8_t bytes[64] = {0};
      const uint8_t len = serialize(frame, bytes, sizeof(bytes));
      const std::vector<uint8_t> expected = expected_open_bytes(own, dst, step.object, offset);
      ASSERT_EQ(len, expected.size());
      EXPECT_EQ(0, std::memcmp(bytes, expected.data(), expected.size()));
    }
  }
}

TEST(ProtoCommandsProbeBuilders, AtlanticHeatPumpRecipeOpensThePrepareObjectThenTheDataObject) {
  ASSERT_EQ(TRANSFER_RECIPE_ATLANTIC_HEAT_PUMP, 30u) << "first row behind the 30 probe rows";
  const TransferRecipe &recipe = TRANSFER_RECIPES[TRANSFER_RECIPE_ATLANTIC_HEAT_PUMP];
  ASSERT_EQ(recipe.opens.size(), 2u);
  EXPECT_EQ(recipe.opens[0].object.object_class, 0x0C);
  EXPECT_EQ(recipe.opens[0].object.id, 0x1001);
  EXPECT_TRUE(recipe.opens[0].expect_empty) << "0x1001 answers empty: it only prepares";
  EXPECT_EQ(recipe.opens[1].object.object_class, 0x0C);
  EXPECT_EQ(recipe.opens[1].object.id, 0x1002);
  EXPECT_FALSE(recipe.opens[1].expect_empty);
  EXPECT_EQ(recipe.max_bytes, TRANSFER_BLOCK_SIZE);
  EXPECT_TRUE(transfer_recipe_allows_offset(recipe, 0x0023)) << "heating energy";
  EXPECT_TRUE(transfer_recipe_allows_offset(recipe, 0x0025)) << "hot-water energy";
  EXPECT_TRUE(std::ranges::is_sorted(recipe.offsets));
  EXPECT_EQ(std::ranges::adjacent_find(recipe.offsets), recipe.offsets.end()) << "no offset twice";
}

TEST(ProtoCommandsProbeBuilders, AtlanticHeatPumpOpensMatchTheCapturedTahomaPayload) {
  // Issue #244: a TaHoma opening the hot-water energy entry sent `46 08 0C 00 10 01 00 25 00 00`, then the same
  // open on object 0x1002.
  const TransferRecipe &recipe = TRANSFER_RECIPES[TRANSFER_RECIPE_ATLANTIC_HEAT_PUMP];
  const uint8_t prepare[TRANSFER_OPEN_DATA_SIZE] = {0x08, 0x0C, 0x00, 0x10, 0x01, 0x00, 0x25, 0x00, 0x00};
  const uint8_t data[TRANSFER_OPEN_DATA_SIZE] = {0x08, 0x0C, 0x00, 0x10, 0x02, 0x00, 0x25, 0x00, 0x00};
  IoFrame frame{};
  ASSERT_TRUE(
      create_transfer_open(frame, test::OWN_ID, test::DST_ID, recipe.opens[0].object, 0x0025, false, TRANSFER_RECIPES));
  EXPECT_EQ(frame.cmd, CMD_TRANSFER_OPEN);
  ASSERT_EQ(frame.data_len, TRANSFER_OPEN_DATA_SIZE);
  EXPECT_EQ(0, std::memcmp(frame.data, prepare, sizeof(prepare)));
  ASSERT_TRUE(
      create_transfer_open(frame, test::OWN_ID, test::DST_ID, recipe.opens[1].object, 0x0025, false, TRANSFER_RECIPES));
  ASSERT_EQ(frame.data_len, TRANSFER_OPEN_DATA_SIZE);
  EXPECT_EQ(0, std::memcmp(frame.data, data, sizeof(data)));
}

TEST(ProtoCommandsProbeBuilders, AtlanticBoilerRecipeOpensTheSameObjectsAtItsOwnOffsets) {
  ASSERT_EQ(TRANSFER_RECIPE_ATLANTIC_BOILER, 31u) << "the row behind the heat pump's";
  const TransferRecipe &recipe = TRANSFER_RECIPES[TRANSFER_RECIPE_ATLANTIC_BOILER];
  EXPECT_EQ(recipe.opens.data(), TRANSFER_RECIPES[TRANSFER_RECIPE_ATLANTIC_HEAT_PUMP].opens.data())
      << "the same two opens as the heat pump's";
  EXPECT_EQ(recipe.max_bytes, TRANSFER_BLOCK_SIZE) << "a table entry is 2 or 3 bytes";
  EXPECT_TRUE(transfer_recipe_allows_offset(recipe, 0x018A)) << "zone temperature";
  EXPECT_TRUE(transfer_recipe_allows_offset(recipe, 0x0104)) << "hot-water target";
  EXPECT_FALSE(transfer_recipe_allows_offset(recipe, 0x0189)) << "the table, not its entry";
  EXPECT_FALSE(transfer_recipe_allows_offset(recipe, 0x0023)) << "a heat pump offset";
  EXPECT_TRUE(std::ranges::is_sorted(recipe.offsets));
  EXPECT_EQ(std::ranges::adjacent_find(recipe.offsets), recipe.offsets.end()) << "no offset twice";
}

TEST(ProtoCommandsProbeBuilders, AtlanticBoilerOpensMatchTheCapturedPayload) {
  const TransferRecipe &recipe = TRANSFER_RECIPES[TRANSFER_RECIPE_ATLANTIC_BOILER];
  const uint8_t prepare[TRANSFER_OPEN_DATA_SIZE] = {0x08, 0x0C, 0x00, 0x10, 0x01, 0x01, 0x8A, 0x00, 0x00};
  const uint8_t data[TRANSFER_OPEN_DATA_SIZE] = {0x08, 0x0C, 0x00, 0x10, 0x02, 0x01, 0x8A, 0x00, 0x00};
  IoFrame frame{};
  ASSERT_TRUE(
      create_transfer_open(frame, test::OWN_ID, test::DST_ID, recipe.opens[0].object, 0x018A, false, TRANSFER_RECIPES));
  ASSERT_EQ(frame.data_len, TRANSFER_OPEN_DATA_SIZE);
  EXPECT_EQ(0, std::memcmp(frame.data, prepare, sizeof(prepare)));
  ASSERT_TRUE(
      create_transfer_open(frame, test::OWN_ID, test::DST_ID, recipe.opens[1].object, 0x018A, false, TRANSFER_RECIPES));
  ASSERT_EQ(frame.data_len, TRANSFER_OPEN_DATA_SIZE);
  EXPECT_EQ(0, std::memcmp(frame.data, data, sizeof(data)));
}

TEST(ProtoCommandsProbeBuilders, AtlanticBoilerEnergyRecipeOpensTheSameObjectsWithALongerOpenGap) {
  ASSERT_EQ(TRANSFER_RECIPE_ATLANTIC_BOILER_ENERGY, 32u) << "the row behind the boiler's temperatures";
  const TransferRecipe &recipe = TRANSFER_RECIPES[TRANSFER_RECIPE_ATLANTIC_BOILER_ENERGY];
  EXPECT_EQ(recipe.opens.data(), TRANSFER_RECIPES[TRANSFER_RECIPE_ATLANTIC_HEAT_PUMP].opens.data())
      << "the same two opens as the heat pump's";
  EXPECT_EQ(recipe.max_bytes, TRANSFER_BLOCK_SIZE) << "each counter entry is 3 bytes";
  EXPECT_EQ(recipe.open_gap_ms, TRANSFER_BOILER_COUNTER_OPEN_GAP_MS);
  EXPECT_EQ(TRANSFER_RECIPES[TRANSFER_RECIPE_ATLANTIC_BOILER].open_gap_ms, TRANSFER_STEP_GAP_MS);
  EXPECT_TRUE(transfer_recipe_allows_offset(recipe, 0x0022)) << "total gas energy";
  EXPECT_TRUE(transfer_recipe_allows_offset(recipe, 0x0024)) << "heating gas energy";
  EXPECT_TRUE(transfer_recipe_allows_offset(recipe, 0x0026)) << "hot-water gas energy";
  EXPECT_FALSE(transfer_recipe_allows_offset(recipe, 0x018A)) << "a boiler temperature offset";
  EXPECT_FALSE(transfer_recipe_allows_offset(recipe, 0x0023)) << "a heat pump offset";
  EXPECT_TRUE(std::ranges::is_sorted(recipe.offsets));
  EXPECT_EQ(std::ranges::adjacent_find(recipe.offsets), recipe.offsets.end()) << "no offset twice";
}

TEST(ProtoCommandsProbeBuilders, AtlanticOpenRefusesAnOffsetNotSeenOnAir) {
  IoFrame frame{};
  const TransferRecipe &recipe = TRANSFER_RECIPES[TRANSFER_RECIPE_ATLANTIC_HEAT_PUMP];
  for (const TransferOpenStep &step : recipe.opens)
    for (uint16_t offset : {0x0000, 0x0005, 0x0028, 0x0090, 0xFFFF}) {
      EXPECT_FALSE(
          create_transfer_open(frame, test::OWN_ID, test::DST_ID, step.object, offset, false, TRANSFER_RECIPES))
          << std::hex << step.object.id << " @" << offset;
    }
  // Another object of the same class is refused at an allowed offset.
  EXPECT_FALSE(
      create_transfer_open(frame, test::OWN_ID, test::DST_ID, {0x0C, 0x1003}, 0x0025, false, TRANSFER_RECIPES));
}

TEST(ProtoCommandsProbeBuilders, TransferOpenTableKeepsItsFirstIndexesAndClasses) {
  // The probe index is a row of this table and is published, so existing rows never move.
  EXPECT_EQ(probe_object(0).id, TRANSFER_OBJECT_ACTUATOR_CAPACITY);
  EXPECT_EQ(probe_object(1).id, TRANSFER_OBJECT_ACTUATOR_STATE);
  EXPECT_EQ(probe_object(2).id, TRANSFER_OBJECT_NAME);
  EXPECT_EQ(probe_object(3).id, TRANSFER_OBJECT_GENERAL_INFO1);
  EXPECT_EQ(probe_object(4).id, TRANSFER_OBJECT_GENERAL_INFO2);
  for (uint8_t i = 0; i < 10; i++)
    EXPECT_EQ(probe_object(i).object_class, TRANSFER_OBJECT_CLASS_DEVICE) << int(i);
  ASSERT_EQ(TRANSFER_PROBE_RECIPE_COUNT, 30u) << "indexes are public: append rows, never remove one";
  ASSERT_GE(TRANSFER_RECIPES.size(), TRANSFER_PROBE_RECIPE_COUNT);
  for (uint8_t i = 10; i < TRANSFER_PROBE_RECIPE_COUNT; i++)
    EXPECT_EQ(probe_object(i).object_class, TRANSFER_OBJECT_CLASS_SOMFY) << int(i);
  EXPECT_EQ(probe_object(13).id, 0xA601);
  EXPECT_EQ(probe_object(29).id, 0xA618);
  // No pair appears twice.
  for (size_t i = 0; i < TRANSFER_PROBE_RECIPE_COUNT; i++)
    for (size_t j = i + 1; j < TRANSFER_PROBE_RECIPE_COUNT; j++)
      EXPECT_FALSE(probe_object(i).object_class == probe_object(j).object_class &&
                   probe_object(i).id == probe_object(j).id)
          << i << " " << j;
}

TEST(ProtoCommandsProbeBuilders, EveryProbeRowIsAOneStepRecipeAtOffsetZeroWithTheProbeSizeCap) {
  for (size_t i = 0; i < TRANSFER_PROBE_RECIPE_COUNT; i++) {
    const TransferRecipe &recipe = TRANSFER_RECIPES[i];
    SCOPED_TRACE(i);
    EXPECT_EQ(recipe.opens.size(), 1u);
    EXPECT_FALSE(recipe.opens.front().expect_empty);
    EXPECT_TRUE(recipe.offsets.empty());
    EXPECT_TRUE(transfer_recipe_allows_offset(recipe, 0));
    EXPECT_FALSE(transfer_recipe_allows_offset(recipe, 1));
    EXPECT_EQ(recipe.max_bytes, 432);
    EXPECT_FALSE(recipe.retry_empty_open);
  }
}

TEST(ProtoCommandsProbeBuilders, TransferOpenRefusesEveryObjectOutsideTheAllowlist) {
  IoFrame frame{};
  // Ids outside the table, in either class.
  for (uint16_t object : {0x0000, 0x8004, 0x8101, 0xA60C, 0xA60E, 0xA60F, 0xFFFF}) {
    EXPECT_FALSE(create_transfer_open(frame, test::OWN_ID, test::DST_ID, {TRANSFER_OBJECT_CLASS_DEVICE, object}, 0,
                                      false, TRANSFER_RECIPES))
        << std::hex << object;
    EXPECT_FALSE(create_transfer_open(frame, test::OWN_ID, test::DST_ID, {TRANSFER_OBJECT_CLASS_SOMFY, object}, 0,
                                      false, TRANSFER_RECIPES))
        << std::hex << object;
  }
  // A listed id in the wrong class, and a class nothing uses.
  EXPECT_FALSE(create_transfer_open(frame, test::OWN_ID, test::DST_ID, {TRANSFER_OBJECT_CLASS_SOMFY, 0x8100}, 0, false,
                                    TRANSFER_RECIPES));
  EXPECT_FALSE(create_transfer_open(frame, test::OWN_ID, test::DST_ID, {TRANSFER_OBJECT_CLASS_DEVICE, 0xA601}, 0, false,
                                    TRANSFER_RECIPES));
  EXPECT_FALSE(create_transfer_open(frame, test::OWN_ID, test::DST_ID, {0x0C, 0x8100}, 0, false, TRANSFER_RECIPES));
}

TEST(ProtoCommandsProbeBuilders, TransferOpenRefusesAnOffsetNoRecipeAllows) {
  IoFrame frame{};
  // Every existing row reads at offset 0 only: a listed object at any other offset is refused.
  for (uint16_t offset : {0x0001, 0x0010, 0x0100, 0x8100, 0xFFFF}) {
    EXPECT_FALSE(create_transfer_open(frame, test::OWN_ID, test::DST_ID,
                                      {TRANSFER_OBJECT_CLASS_DEVICE, TRANSFER_OBJECT_NAME}, offset, false,
                                      TRANSFER_RECIPES))
        << std::hex << offset;
  }
}

TEST(ProtoCommandsProbeBuilders, TransferOpenPutsTheOffsetInPayloadBytesFiveAndSixBigEndian) {
  // A recipe with listed offsets, as a table passed in: no probe row reads at another offset than 0.
  static constexpr TransferOpenStep STEPS[] = {{{0x0C, 0x1002}}};
  static constexpr uint16_t OFFSETS[] = {0x0000, 0x0123, 0xFFFE};
  static constexpr TransferRecipe TABLE[] = {{.opens = STEPS, .offsets = OFFSETS}};
  const uint8_t own[3] = {0x97, 0xDE, 0x1A};
  const uint8_t dst[3] = {0x51, 0xE3, 0x03};
  for (const uint16_t offset : OFFSETS) {
    SCOPED_TRACE(offset);
    IoFrame frame{};
    ASSERT_TRUE(create_transfer_open(frame, own, dst, STEPS[0].object, offset, false, TABLE));
    uint8_t bytes[64] = {0};
    const uint8_t len = serialize(frame, bytes, sizeof(bytes));
    const std::vector<uint8_t> expected = expected_open_bytes(own, dst, STEPS[0].object, offset);
    ASSERT_EQ(len, expected.size());
    EXPECT_EQ(0, std::memcmp(bytes, expected.data(), expected.size()));
  }
  // An offset the row does not list is refused, and so is an object of no row.
  IoFrame frame{};
  EXPECT_FALSE(create_transfer_open(frame, own, dst, STEPS[0].object, 0x0124, false, TABLE));
  EXPECT_FALSE(create_transfer_open(frame, own, dst, {0x0C, 0x1003}, 0x0123, false, TABLE));
}

TEST(ProtoCommandsProbeBuilders, TransferOpenSetsLowPowerFlag) {
  IoFrame frame{};
  ASSERT_TRUE(create_transfer_open(frame, test::OWN_ID, test::DST_ID,
                                   {TRANSFER_OBJECT_CLASS_DEVICE, TRANSFER_OBJECT_NAME}, 0, true, TRANSFER_RECIPES));
  EXPECT_TRUE((frame.ctrl1 & CTRL1_LOW_POWER) != 0);
}

TEST(ProtoCommandsProbeBuilders, TransferReadCarriesExactlyHandleAndChunk) {
  IoFrame frame{};
  const uint8_t own[3] = {0x97, 0xDE, 0x1A};
  const uint8_t dst[3] = {0x51, 0xE3, 0x03};
  ASSERT_TRUE(create_transfer_read(frame, own, dst, 0x10, 0x0102, false));
  uint8_t bytes[64] = {0};
  const uint8_t len = serialize(frame, bytes, sizeof(bytes));
  // CTRL0 0x4B = start+end, 2W, 3 data bytes. No room for a data block: a write cannot be built here.
  const std::vector<uint8_t> expected = {0x4B, 0x00, 0x51, 0xE3, 0x03, 0x97, 0xDE, 0x1A, 0x4A, 0x10, 0x01, 0x02};
  ASSERT_EQ(len, expected.size());
  EXPECT_EQ(0, std::memcmp(bytes, expected.data(), expected.size()));
  ASSERT_TRUE(create_transfer_read(frame, own, dst, 0x10, TRANSFER_CHUNK_CLOSE, false));
  EXPECT_EQ(frame.data_len, TRANSFER_READ_REQ_DATA_SIZE);
  EXPECT_EQ(frame.data[1], 0x00);
  EXPECT_EQ(frame.data[2], 0x00);
}

// --- create_priority_level_request(): the request a real gateway sent (issue #27) ---

TEST(ProtoCommandsProbeBuilders, PriorityLevelRequestMatchesCapturedRequestAtLevelFour) {
  // The capture holds the level 4 request (the level 2 one is not kept, same shape), from a gateway to an
  // always-alive screen: ctrl1 clear, one data byte.
  expect_builder_matches_capture("somfy_awning_exchange_priority_level_sx1276", 0,
                                 [](IoFrame &f, const uint8_t *own, const uint8_t *dst) {
                                   return create_priority_level_request(f, own, dst, /*low_power=*/false, 4);
                                 });
}

TEST(ProtoCommandsProbeBuilders, PriorityLevelRequestLevelTwoDiffersFromTheCapturedOnlyInTheDataByte) {
  IoFrame level_two{};
  IoFrame level_four{};
  ASSERT_TRUE(create_priority_level_request(level_two, test::OWN_ID, test::DST_ID, false, 2));
  ASSERT_TRUE(create_priority_level_request(level_four, test::OWN_ID, test::DST_ID, false, 4));
  EXPECT_EQ(level_two.cmd, CMD_PRIORITY_LEVEL_REQ);
  ASSERT_EQ(level_two.data_len, 1);
  EXPECT_EQ(level_two.data[0], 2);

  // On the wire the two frames differ only in their last byte, the data byte the capture shows as 04.
  uint8_t two_bytes[64] = {0};
  uint8_t four_bytes[64] = {0};
  const uint8_t two_len = serialize(level_two, two_bytes, sizeof(two_bytes));
  const uint8_t four_len = serialize(level_four, four_bytes, sizeof(four_bytes));
  ASSERT_EQ(two_len, four_len);
  ASSERT_GE(two_len, 2U);
  EXPECT_EQ(0, std::memcmp(two_bytes, four_bytes, two_len - 1U));
  EXPECT_EQ(two_bytes[two_len - 1U], 0x02);
  EXPECT_EQ(four_bytes[four_len - 1U], 0x04);
}

TEST(ProtoCommandsProbeBuilders, PriorityLevelRequestLowPowerFlagFollowsTheArgumentAndLevelEightIsRefused) {
  IoFrame mains{};
  IoFrame low_power{};
  ASSERT_TRUE(create_priority_level_request(mains, test::OWN_ID, test::DST_ID, false, 7));
  ASSERT_TRUE(create_priority_level_request(low_power, test::OWN_ID, test::DST_ID, true, 7));
  EXPECT_EQ(mains.ctrl1 & CTRL1_LOW_POWER, 0);
  EXPECT_NE(low_power.ctrl1 & CTRL1_LOW_POWER, 0);
  IoFrame refused{};
  EXPECT_FALSE(create_priority_level_request(refused, test::OWN_ID, test::DST_ID, false, 8));
}

// --- create_limitation_entry_read(): the longer limitation read a KLR 200 remote sends (issue #272) ---

TEST(ProtoCommandsProbeBuilders, LimitationEntryReadMatchesTheCapturedRequestsOfSelectorZeroAndForty) {
  // Frames 4 and 5 of the rain-lock capture are the remote's `00 00 00` and `40 00 00` reads.
  expect_builder_matches_capture("velux_klr200_probe_limitation_entry_rain_lock_sx1262", 4,
                                 [](IoFrame &f, const uint8_t *own, const uint8_t *dst) {
                                   return create_limitation_entry_read(f, own, dst, LIMITATION_ENTRY_SELECTOR_HEARD_00,
                                                                       /*low_power=*/false);
                                 });
  expect_builder_matches_capture("velux_klr200_probe_limitation_entry_rain_lock_sx1262", 5,
                                 [](IoFrame &f, const uint8_t *own, const uint8_t *dst) {
                                   return create_limitation_entry_read(f, own, dst, LIMITATION_ENTRY_SELECTOR_HEARD_40,
                                                                       /*low_power=*/false);
                                 });
}

TEST(ProtoCommandsProbeBuilders, LimitationEntryReadSelectorOneIsTheSameFrameWithItsOwnSelectorByte) {
  // Selector 01 is quoted in issue #272 as value bytes only; on the wire it differs from the captured reads in the
  // selector byte.
  IoFrame zero{};
  IoFrame one{};
  ASSERT_TRUE(
      create_limitation_entry_read(zero, test::OWN_ID, test::DST_ID, LIMITATION_ENTRY_SELECTOR_HEARD_00, false));
  ASSERT_TRUE(create_limitation_entry_read(one, test::OWN_ID, test::DST_ID, LIMITATION_ENTRY_SELECTOR_HEARD_01, false));
  EXPECT_EQ(one.cmd, CMD_LIMITATION_STATUS_REQ);
  ASSERT_EQ(one.data_len, LIMITATION_REQ_DATA_SIZE);
  EXPECT_EQ(one.data[0], 0x01);
  EXPECT_EQ(one.data[1], 0x00);
  EXPECT_EQ(one.data[2], 0x00);
  EXPECT_EQ(zero.data[0], 0x00);
}

TEST(ProtoCommandsProbeBuilders, LimitationEntryReadRefusesEverySelectorTheRemoteWasNotHeardUsing) {
  // The two selectors of the 5-byte read are not accepted either: the builder is the longer read's allowlist.
  for (const uint8_t selector : {0x02, 0x3F, 0x41, 0x80, 0xC0, 0xFF}) {
    IoFrame refused{};
    EXPECT_FALSE(create_limitation_entry_read(refused, test::OWN_ID, test::DST_ID, selector, false))
        << "selector " << static_cast<int>(selector);
  }
}

TEST(ProtoCommandsProbeBuilders, LimitationEntryReadSetsLowPowerFlagOnRequest) {
  IoFrame mains{};
  IoFrame low_power{};
  ASSERT_TRUE(
      create_limitation_entry_read(mains, test::OWN_ID, test::DST_ID, LIMITATION_ENTRY_SELECTOR_HEARD_40, false));
  ASSERT_TRUE(
      create_limitation_entry_read(low_power, test::OWN_ID, test::DST_ID, LIMITATION_ENTRY_SELECTOR_HEARD_40, true));
  EXPECT_NE(mains.ctrl1 & CTRL1_LOW_POWER, low_power.ctrl1 & CTRL1_LOW_POWER);
}
