#include "oneway_transmitter.h"

#include "proto_codecs.h"
#include "proto_commands.h"
#include "proto_crypto.h"
#include "tuning_config.h"

#include "corpus_generated.h"
#include "corpus_test_helpers.h"
#include "test_helpers.h"

#include <esphome/core/preferences.h>

#include <array>
#include <cstring>
#include <functional>
#include <vector>

using namespace esphome::home_io_control;

// ============================================================================
// OneWayTransmitter::send_command / send_position
// ============================================================================
// Where the identity model, the sequence store and the frame builders meet. The properties worth
// pinning are the ones no runtime feedback could ever reveal, because 1W has none: that one press
// consumes exactly one sequence, that consecutive presses never reuse one, and that each identity
// signs with its own key.

namespace {

const uint8_t OWN_NET_NODE[NODE_ID_SIZE] = {0x11, 0x22, 0x33};
const uint8_t ADOPTED_NET_NODE[NODE_ID_SIZE] = {0x44, 0x55, 0x66};

/// Captures the frames a burst puts on air. `transmit_result` is what `fn()` reports back to the
/// transmitter once `results` (below) has run out — set it false to simulate a radio that never accepts a
/// copy. `results[n]` answers the n-th copy offered, so a test can refuse one burst of a gesture and take the
/// rest. Records every copy offered, accepted or not, with the preamble requested for it alongside its frame
/// (ctrl1 -- including CTRL1_LOW_POWER -- is already on the frame itself, so no separate field is needed for that).
class BurstRecorder {
 public:
  OneWayTransmitFn fn() {
    return [this](const IoFrame &frame, uint32_t freq, uint16_t preamble) {
      (void) freq;
      const size_t attempt = this->frames.size();
      this->frames.push_back(frame);
      this->preambles.push_back(preamble);
      return attempt < this->results.size() ? static_cast<bool>(this->results[attempt]) : this->transmit_result;
    };
  }

  /// What the first copies offered report, in order; copy n beyond the list reports `transmit_result`.
  std::vector<bool> results;

  bool transmit_result{true};

  /// Sequences seen, one entry per transmitted frame.
  [[nodiscard]] std::vector<uint16_t> sequences() const {
    std::vector<uint16_t> out;
    out.reserve(this->frames.size());
    for (const auto &frame : this->frames)
      out.push_back(static_cast<uint16_t>((frame.data[6] << 8) | frame.data[7]));
    return out;
  }

  std::vector<IoFrame> frames;
  std::vector<uint16_t> preambles;
};

OneWayControllerIdentity make_identity(const std::string &id, const uint8_t node_id[NODE_ID_SIZE], DeviceType type,
                                       uint8_t key_fill, uint16_t initial_sequence = 0) {
  OneWayControllerIdentity identity{};
  identity.id = id;
  memcpy(identity.node_id, node_id, NODE_ID_SIZE);
  memset(identity.system_key, key_fill, AES_KEY_SIZE);
  identity.io_device_type = type;
  identity.initial_sequence = initial_sequence;
  return identity;
}

/// Shared fixture: one default-constructed TuningConfig, so every test below constructs an
/// OneWayTransmitter with `&this->tuning_` instead of thirty inline copies.
class OneWaySendCommandTest : public ::testing::Test {
 protected:
  void SetUp() override { esphome::test_preferences::wipe(); }
  void TearDown() override { esphome::test_preferences::wipe(); }

  TuningConfig tuning_{};
};

}  // namespace

TEST_F(OneWaySendCommandTest, OneCommandConsumesExactlyOneSequence) {
  // The rule the whole burst design rests on: a device treats one sequence as one command, so
  // four copies bearing four sequences would be four commands, three of them rejected as replays.
  BurstRecorder recorder;
  OneWayTransmitter transmitter(recorder.fn(), &tuning_, mock_preamble_bytes_for_ms);
  transmitter.add_identity(make_identity("awning", OWN_NET_NODE, DeviceType::VERTICAL_EXTERIOR_AWNING, 0x11, 500));
  transmitter.setup();

  ASSERT_TRUE(transmitter.send_command("awning", CoverCommand::STOP));

  const auto sequences = recorder.sequences();
  ASSERT_EQ(sequences.size(), ONEWAY_BURST_REPEATS);
  for (const uint16_t sequence : sequences)
    EXPECT_EQ(sequence, 500) << "every copy of one command must carry the same sequence";
}

TEST_F(OneWaySendCommandTest, ConsecutiveCommandsNeverReuseASequence) {
  BurstRecorder recorder;
  OneWayTransmitter transmitter(recorder.fn(), &tuning_, mock_preamble_bytes_for_ms);
  transmitter.add_identity(make_identity("awning", OWN_NET_NODE, DeviceType::VERTICAL_EXTERIOR_AWNING, 0x11, 500));
  transmitter.setup();

  ASSERT_TRUE(transmitter.send_command("awning", CoverCommand::STOP));
  ASSERT_TRUE(transmitter.send_position("awning", 100));
  ASSERT_TRUE(transmitter.send_command("awning", CoverCommand::FAVORITE));

  const auto sequences = recorder.sequences();
  ASSERT_EQ(sequences.size(), ONEWAY_BURST_REPEATS * 3);
  EXPECT_EQ(sequences[0], 500);
  EXPECT_EQ(sequences[ONEWAY_BURST_REPEATS], 501) << "the counter advances once per command, not once per frame";
  EXPECT_EQ(sequences[ONEWAY_BURST_REPEATS * 2], 502)
      << "and it keeps advancing across command types, matching what a device tracks";
}

TEST_F(OneWaySendCommandTest, InterleavedIdentitiesKeepSeparateSequences) {
  BurstRecorder recorder;
  OneWayTransmitter transmitter(recorder.fn(), &tuning_, mock_preamble_bytes_for_ms);
  transmitter.add_identity(make_identity("own", OWN_NET_NODE, DeviceType::VERTICAL_EXTERIOR_AWNING, 0x11, 100));
  transmitter.add_identity(make_identity("adopted", ADOPTED_NET_NODE, DeviceType::ROLLER_SHUTTER, 0x22, 900));
  transmitter.setup();

  ASSERT_TRUE(transmitter.send_command("own", CoverCommand::STOP));
  ASSERT_TRUE(transmitter.send_command("adopted", CoverCommand::STOP));
  ASSERT_TRUE(transmitter.send_command("own", CoverCommand::STOP));

  const auto sequences = recorder.sequences();
  EXPECT_EQ(sequences[0], 100);
  EXPECT_EQ(sequences[ONEWAY_BURST_REPEATS], 900) << "the second identity has its own counter, not the first's";
  EXPECT_EQ(sequences[ONEWAY_BURST_REPEATS * 2], 101)
      << "and the first identity resumes where it left off, undisturbed";
}

TEST_F(OneWaySendCommandTest, EachIdentitySignsWithItsOwnKey) {
  // The reason per-identity keys exist: an adopted foreign network's key has to coexist with the
  // hub's own. If the transmitter used one key for both, adoption would achieve nothing.
  BurstRecorder recorder;
  OneWayTransmitter transmitter(recorder.fn(), &tuning_, mock_preamble_bytes_for_ms);
  transmitter.add_identity(make_identity("own", OWN_NET_NODE, DeviceType::VERTICAL_EXTERIOR_AWNING, 0x11, 7));
  transmitter.add_identity(make_identity("adopted", ADOPTED_NET_NODE, DeviceType::VERTICAL_EXTERIOR_AWNING, 0x22, 7));
  transmitter.setup();

  ASSERT_TRUE(transmitter.send_command("own", CoverCommand::STOP));
  ASSERT_TRUE(transmitter.send_command("adopted", CoverCommand::STOP));

  const IoFrame &own = recorder.frames[0];
  const IoFrame &adopted = recorder.frames[ONEWAY_BURST_REPEATS];
  ASSERT_EQ(0, memcmp(own.data, adopted.data, 8)) << "same command, same sequence — only the key differs";
  EXPECT_NE(0, memcmp(&own.data[8], &adopted.data[8], HMAC_SIZE)) << "so the signatures must differ";

  // Verified against the key directly, not just against each other: matching two wrong signatures
  // would look identical to this test otherwise.
  const uint8_t span[7] = {CMD_EXECUTE, ORIGINATOR_USER_REMOTE, 0x43, POS_STOP, 0x00, 0x00, 0x00};
  uint8_t expected[HMAC_SIZE] = {0};
  uint8_t own_key[AES_KEY_SIZE];
  memset(own_key, 0x11, AES_KEY_SIZE);
  ASSERT_TRUE(crypto::create_1w_hmac(span, sizeof(span), 7, own_key, expected));
  EXPECT_EQ(0, memcmp(&own.data[8], expected, HMAC_SIZE)) << "the identity's own key must be the one that signed";
}

TEST_F(OneWaySendCommandTest, CommandsAddressTheIdentitysDeviceClass) {
  BurstRecorder recorder;
  OneWayTransmitter transmitter(recorder.fn(), &tuning_, mock_preamble_bytes_for_ms);
  transmitter.add_identity(make_identity("light", OWN_NET_NODE, DeviceType::LIGHT, 0x11));
  transmitter.setup();

  ASSERT_TRUE(transmitter.send_command("light", CoverCommand::STOP));

  const OneWayFrameInfo info = decode_1w_frame(recorder.frames[0]);
  EXPECT_EQ(info.target_type, DeviceType::LIGHT) << "the identity's class is the destination; there is no node to name";
  EXPECT_EQ(0, memcmp(recorder.frames[0].src, OWN_NET_NODE, NODE_ID_SIZE))
      << "and the identity's address is the source";
}

TEST_F(OneWaySendCommandTest, AnUnknownIdentityTransmitsNothing) {
  BurstRecorder recorder;
  OneWayTransmitter transmitter(recorder.fn(), &tuning_, mock_preamble_bytes_for_ms);
  transmitter.add_identity(make_identity("awning", OWN_NET_NODE, DeviceType::VERTICAL_EXTERIOR_AWNING, 0x11));
  transmitter.setup();

  EXPECT_FALSE(transmitter.send_command("typo", CoverCommand::STOP));
  EXPECT_FALSE(transmitter.send_position("typo", 50));
  EXPECT_TRUE(recorder.frames.empty()) << "an unresolvable handle must not put anything on air";
}

TEST_F(OneWaySendCommandTest, AnIdentityRegisteredWithoutSetupTransmitsNothing) {
  // setup() is what opens the counters. Without it there is no reserved sequence, and a frame
  // signed with an unreserved one is exactly the replay risk the store exists to prevent.
  BurstRecorder recorder;
  OneWayTransmitter transmitter(recorder.fn(), &tuning_, mock_preamble_bytes_for_ms);
  transmitter.add_identity(make_identity("awning", OWN_NET_NODE, DeviceType::VERTICAL_EXTERIOR_AWNING, 0x11));

  EXPECT_FALSE(transmitter.send_command("awning", CoverCommand::STOP));
  EXPECT_TRUE(recorder.frames.empty());
}

TEST_F(OneWaySendCommandTest, AFailedFlashWriteTransmitsNothing) {
  // The store refuses a sequence it could not reserve durably; the transmitter must then put nothing on air, for a
  // command and for a position alike, because a frame signed with an unreserved sequence risks a replay.
  BurstRecorder recorder;
  OneWayTransmitter transmitter(recorder.fn(), &tuning_, mock_preamble_bytes_for_ms);
  transmitter.add_identity(make_identity("awning", OWN_NET_NODE, DeviceType::VERTICAL_EXTERIOR_AWNING, 0x11, 500));
  transmitter.setup();
  esphome::test_preferences::faults().fail_sync = true;

  EXPECT_FALSE(transmitter.send_command("awning", CoverCommand::STOP));
  EXPECT_FALSE(transmitter.send_position("awning", 50));
  EXPECT_TRUE(recorder.frames.empty()) << "no copy may be offered to the radio";

  esphome::test_preferences::faults() = {};
  ASSERT_TRUE(transmitter.send_command("awning", CoverCommand::STOP));
  EXPECT_EQ(recorder.sequences()[0], 500) << "the refused attempts consumed no sequence";
}

TEST_F(OneWaySendCommandTest, SequencesSurviveAReboot) {
  BurstRecorder recorder;
  {
    OneWayTransmitter transmitter(recorder.fn(), &tuning_, mock_preamble_bytes_for_ms);
    transmitter.add_identity(make_identity("awning", OWN_NET_NODE, DeviceType::VERTICAL_EXTERIOR_AWNING, 0x11, 300));
    transmitter.setup();
    ASSERT_TRUE(transmitter.send_command("awning", CoverCommand::STOP));
  }

  esphome::test_preferences::simulate_reboot();

  BurstRecorder after_reboot;
  OneWayTransmitter rebooted(after_reboot.fn(), &tuning_, mock_preamble_bytes_for_ms);
  rebooted.add_identity(make_identity("awning", OWN_NET_NODE, DeviceType::VERTICAL_EXTERIOR_AWNING, 0x11, 300));
  rebooted.setup();
  ASSERT_TRUE(rebooted.send_command("awning", CoverCommand::STOP));

  EXPECT_GT(after_reboot.sequences()[0], recorder.sequences()[0])
      << "a reboot must not replay a sequence the device has already accepted";
}

// ============================================================================
// OneWayTransmitter::send_enrollment / send_unenrollment
// ============================================================================
// Same seam as send_command()/send_position() above -- one sequence per burst, per-identity
// keys, unknown-identity refusal -- plus properties specific to enrollment: it is two bursts back
// to back (0x39 self-directed remove, then 0x30 add -- the 1W pairing handshake, see
// ADR 0026), no MAC trailer on the 0x30 half (ADR 0124), and explicit "ENROLL"/"UNENROLL" report labels, since
// decode_1w_frame() cannot read an intent out of a 0x30/0x39.

TEST_F(OneWaySendCommandTest, EnrollmentConsumesTwoSequencesOneEach) {
  BurstRecorder recorder;
  OneWayTransmitter transmitter(recorder.fn(), &tuning_, mock_preamble_bytes_for_ms);
  transmitter.add_identity(make_identity("awning", OWN_NET_NODE, DeviceType::VERTICAL_EXTERIOR_AWNING, 0x11, 500));
  transmitter.setup();

  ASSERT_TRUE(transmitter.send_enrollment("awning"));

  ASSERT_EQ(recorder.frames.size(), 2 * ONEWAY_BURST_REPEATS) << "0x39 burst then 0x30 burst, back to back";
  for (uint8_t i = 0; i < ONEWAY_BURST_REPEATS; i++) {
    const auto &frame = recorder.frames[i];
    EXPECT_EQ(frame.cmd, CMD_ONEWAY_REMOVE);
    const uint16_t sequence = static_cast<uint16_t>((frame.data[1] << 8) | frame.data[2]);
    EXPECT_EQ(sequence, 500) << "every copy of the 0x39 prelude must carry the same sequence";
  }
  for (uint8_t i = ONEWAY_BURST_REPEATS; i < 2 * ONEWAY_BURST_REPEATS; i++) {
    const auto &frame = recorder.frames[i];
    ASSERT_EQ(frame.data_len, 20) << "0x30 declared payload is enc_key(16)+man(1)+data(1)+seq(2)";
    EXPECT_EQ(frame.cmd, CMD_ONEWAY_ADD_CONTROLLER);
    const uint16_t sequence = static_cast<uint16_t>((frame.data[18] << 8) | frame.data[19]);
    EXPECT_EQ(sequence, 501) << "the 0x30 half consumes the next sequence after the 0x39 prelude";
  }
}

TEST_F(OneWaySendCommandTest, EnrollmentAndUnenrollmentShareTheCommandSequenceCounter) {
  BurstRecorder recorder;
  OneWayTransmitter transmitter(recorder.fn(), &tuning_, mock_preamble_bytes_for_ms);
  transmitter.add_identity(make_identity("awning", OWN_NET_NODE, DeviceType::VERTICAL_EXTERIOR_AWNING, 0x11, 500));
  transmitter.setup();

  ASSERT_TRUE(transmitter.send_command("awning", CoverCommand::STOP));
  ASSERT_TRUE(transmitter.send_enrollment("awning"));
  ASSERT_TRUE(transmitter.send_unenrollment("awning"));

  // Layout: [0..3] STOP (seq 500), [4..7] enrollment's 0x39 prelude (seq 501),
  // [8..11] enrollment's 0x30 (seq 502), [12..15] the standalone 0x39 (seq 503).
  const uint16_t enroll_prelude_seq = static_cast<uint16_t>((recorder.frames[ONEWAY_BURST_REPEATS].data[1] << 8) |
                                                            recorder.frames[ONEWAY_BURST_REPEATS].data[2]);
  const uint16_t enroll_seq = static_cast<uint16_t>((recorder.frames[ONEWAY_BURST_REPEATS * 2].data[18] << 8) |
                                                    recorder.frames[ONEWAY_BURST_REPEATS * 2].data[19]);
  const uint16_t unenroll_seq = static_cast<uint16_t>((recorder.frames[ONEWAY_BURST_REPEATS * 3].data[1] << 8) |
                                                      recorder.frames[ONEWAY_BURST_REPEATS * 3].data[2]);
  EXPECT_EQ(enroll_prelude_seq, 501) << "one counter per node, shared across every command type it sends";
  EXPECT_EQ(enroll_seq, 502);
  EXPECT_EQ(unenroll_seq, 503);
}

TEST_F(OneWaySendCommandTest, EnrollmentSendsNoMacTrailerOnTheAddHalf) {
  // Every real hardware capture this project holds carries no MAC trailer, unlike the published
  // documentation vector (ADR 0124).
  BurstRecorder recorder;
  OneWayTransmitter transmitter(recorder.fn(), &tuning_, mock_preamble_bytes_for_ms);
  transmitter.add_identity(make_identity("awning", OWN_NET_NODE, DeviceType::VERTICAL_EXTERIOR_AWNING, 0x11, 1));
  transmitter.setup();

  ASSERT_TRUE(transmitter.send_enrollment("awning"));

  const auto &add_frame = recorder.frames[ONEWAY_BURST_REPEATS];
  EXPECT_FALSE(add_frame.has_mac) << "enrollment sends the no-MAC shape";
  EXPECT_EQ(add_frame.cmd, CMD_ONEWAY_ADD_CONTROLLER);
}

TEST_F(OneWaySendCommandTest, EnrollmentSendsRemoveThenAddBackToBack) {
  // The 1W pairing handshake (ADR 0026): 0x39 then 0x30, both
  // from the same identity, one burst each, no gap beyond the bursts' own airtime.
  BurstRecorder recorder;
  OneWayTransmitter transmitter(recorder.fn(), &tuning_, mock_preamble_bytes_for_ms);
  transmitter.add_identity(make_identity("awning", OWN_NET_NODE, DeviceType::VERTICAL_EXTERIOR_AWNING, 0x11, 1));
  transmitter.setup();

  ASSERT_TRUE(transmitter.send_enrollment("awning"));

  ASSERT_EQ(recorder.frames.size(), 2 * ONEWAY_BURST_REPEATS);
  EXPECT_EQ(recorder.frames[0].cmd, CMD_ONEWAY_REMOVE);
  EXPECT_EQ(recorder.frames[ONEWAY_BURST_REPEATS].cmd, CMD_ONEWAY_ADD_CONTROLLER);
  for (const auto &frame : recorder.frames)
    EXPECT_EQ(0, memcmp(frame.src, OWN_NET_NODE, NODE_ID_SIZE)) << "both halves transmit as the same identity";
}

TEST_F(OneWaySendCommandTest, EnrollmentMatchesTheBuildersDirectly) {
  BurstRecorder recorder;
  OneWayTransmitter transmitter(recorder.fn(), &tuning_, mock_preamble_bytes_for_ms);
  transmitter.add_identity(make_identity("awning", OWN_NET_NODE, DeviceType::VERTICAL_EXTERIOR_AWNING, 0x11, 7));
  transmitter.setup();

  ASSERT_TRUE(transmitter.send_enrollment("awning"));

  uint8_t key[AES_KEY_SIZE];
  memset(key, 0x11, AES_KEY_SIZE);

  IoFrame expected_remove{};
  ASSERT_TRUE(create_1w_remove_controller(expected_remove, OWN_NET_NODE, DeviceType::UNKNOWN, 7, key));
  EXPECT_EQ(0, memcmp(recorder.frames[0].data, expected_remove.data, expected_remove.data_len))
      << "the 0x39 prelude must match create_1w_remove_controller() at the sequence it actually consumed";

  IoFrame expected_add{};
  ASSERT_TRUE(create_1w_add_controller(expected_add, OWN_NET_NODE, DeviceType::UNKNOWN, 0, 8, key));
  EXPECT_EQ(0, memcmp(recorder.frames[ONEWAY_BURST_REPEATS].data, expected_add.data, expected_add.data_len))
      << "the 0x30 half must match create_1w_add_controller() at the sequence it actually consumed";
}

// ============================================================================
// VELUX enrollment gesture (ADR 0032): 0x39 -> class sweep -> STOP + DOWN
// ============================================================================

namespace {
constexpr uint8_t ALL_DEVICES_DST[NODE_ID_SIZE] = {0x00, 0x00, 0x3F};
constexpr uint8_t ROLLER_SHUTTER_DST[NODE_ID_SIZE] = {0x00, 0x00, 0xBF};
constexpr uint8_t AWNING_DST[NODE_ID_SIZE] = {0x00, 0x00, 0xFF};
constexpr uint8_t DUAL_SHUTTER_DST[NODE_ID_SIZE] = {0x00, 0x03, 0x7F};

OneWayControllerIdentity make_velux_identity(uint16_t initial_sequence) {
  OneWayControllerIdentity identity =
      make_identity("velux", OWN_NET_NODE, DeviceType::VERTICAL_INTERIOR_BLIND, 0x22, initial_sequence);
  identity.manufacturer = MANUFACTURER_VELUX;
  return identity;
}

uint16_t execute_seq(const IoFrame &f) { return static_cast<uint16_t>((f.data[6] << 8) | f.data[7]); }
uint16_t add_seq(const IoFrame &f) { return static_cast<uint16_t>((f.data[18] << 8) | f.data[19]); }
uint16_t remove_seq(const IoFrame &f) { return static_cast<uint16_t>((f.data[1] << 8) | f.data[2]); }
}  // namespace

TEST_F(OneWaySendCommandTest, VeluxEnrollmentSweepsThreeClassesThenStopsAndCloses) {
  BurstRecorder recorder;
  OneWayTransmitter transmitter(recorder.fn(), &tuning_, mock_preamble_bytes_for_ms);
  transmitter.add_identity(make_velux_identity(10));
  transmitter.setup();

  ASSERT_TRUE(transmitter.send_enrollment("velux"));

  // 0x39 + (0x30 x3 sweep) + STOP + DOWN = 6 logical bursts.
  ASSERT_EQ(recorder.frames.size(), 6u * ONEWAY_BURST_REPEATS);
  const auto &f = recorder.frames;

  // 0x39 clear -> all-devices, not the identity's typed VERTICAL_INTERIOR_BLIND class.
  EXPECT_EQ(f[0].cmd, CMD_ONEWAY_REMOVE);
  EXPECT_EQ(0, memcmp(f[0].dst, ALL_DEVICES_DST, NODE_ID_SIZE)) << "VELUX broadcasts its 0x39, unlike Somfy";

  // The 0x30 sweep: roller_shutter, vertical_exterior_awning, dual_roller_shutter -- never VERTICAL_INTERIOR_BLIND --
  // all under one sequence.
  EXPECT_EQ(f[1 * ONEWAY_BURST_REPEATS].cmd, CMD_ONEWAY_ADD_CONTROLLER);
  EXPECT_EQ(0, memcmp(f[1 * ONEWAY_BURST_REPEATS].dst, ROLLER_SHUTTER_DST, NODE_ID_SIZE));
  EXPECT_EQ(0, memcmp(f[2 * ONEWAY_BURST_REPEATS].dst, AWNING_DST, NODE_ID_SIZE));
  EXPECT_EQ(0, memcmp(f[3 * ONEWAY_BURST_REPEATS].dst, DUAL_SHUTTER_DST, NODE_ID_SIZE));
  EXPECT_FALSE(f[1 * ONEWAY_BURST_REPEATS].has_mac) << "no-MAC 0x30 form, matching real VELUX (#74)";

  // STOP then DOWN -> all-devices, VELUX ACEI (0x61), main0 POS_STOP then 0xC8 (fully closed).
  const auto &stop = f[4 * ONEWAY_BURST_REPEATS];
  const auto &down = f[5 * ONEWAY_BURST_REPEATS];
  EXPECT_EQ(stop.cmd, CMD_EXECUTE);
  EXPECT_EQ(0, memcmp(stop.dst, ALL_DEVICES_DST, NODE_ID_SIZE));
  EXPECT_EQ(stop.data[1], 0x61) << "STOP follow-up carries the VELUX ACEI";
  EXPECT_EQ(stop.data[2], POS_STOP);
  EXPECT_EQ(down.cmd, CMD_EXECUTE);
  EXPECT_EQ(0, memcmp(down.dst, ALL_DEVICES_DST, NODE_ID_SIZE));
  EXPECT_EQ(down.data[1], 0x61);
  EXPECT_EQ(down.data[2], 0xC8) << "DOWN = position 100, wire value 0xC8";
}

TEST_F(OneWaySendCommandTest, VeluxEnrollmentConsumesFourSequencesOneEachExceptTheSharedSweep) {
  BurstRecorder recorder;
  OneWayTransmitter transmitter(recorder.fn(), &tuning_, mock_preamble_bytes_for_ms);
  transmitter.add_identity(make_velux_identity(10));
  transmitter.setup();

  ASSERT_TRUE(transmitter.send_enrollment("velux"));
  const auto &f = recorder.frames;

  EXPECT_EQ(remove_seq(f[0]), 10) << "0x39 gets the seed";
  EXPECT_EQ(add_seq(f[1 * ONEWAY_BURST_REPEATS]), 11) << "the whole 0x30 sweep shares one sequence";
  EXPECT_EQ(add_seq(f[2 * ONEWAY_BURST_REPEATS]), 11);
  EXPECT_EQ(add_seq(f[3 * ONEWAY_BURST_REPEATS]), 11);
  EXPECT_EQ(execute_seq(f[4 * ONEWAY_BURST_REPEATS]), 12) << "STOP is the next sequence after the sweep";
  EXPECT_EQ(execute_seq(f[5 * ONEWAY_BURST_REPEATS]), 13) << "DOWN the one after that";
}

TEST_F(OneWaySendCommandTest, VeluxEnrollmentClassesOverrideNarrowsTheSweep) {
  BurstRecorder recorder;
  OneWayTransmitter transmitter(recorder.fn(), &tuning_, mock_preamble_bytes_for_ms);
  OneWayControllerIdentity identity = make_velux_identity(1);
  identity.enrollment_classes = {DeviceType::VERTICAL_EXTERIOR_AWNING, DeviceType::UNKNOWN, DeviceType::UNKNOWN};
  transmitter.add_identity(identity);
  transmitter.setup();

  ASSERT_TRUE(transmitter.send_enrollment("velux"));

  // 0x39 + one 0x30 (awning only) + STOP + DOWN = 4 bursts.
  ASSERT_EQ(recorder.frames.size(), 4u * ONEWAY_BURST_REPEATS);
  EXPECT_EQ(recorder.frames[ONEWAY_BURST_REPEATS].cmd, CMD_ONEWAY_ADD_CONTROLLER);
  EXPECT_EQ(0, memcmp(recorder.frames[ONEWAY_BURST_REPEATS].dst, AWNING_DST, NODE_ID_SIZE));
  EXPECT_EQ(recorder.frames[2 * ONEWAY_BURST_REPEATS].cmd, CMD_EXECUTE) << "STOP follows the (single-class) sweep";
}

TEST_F(OneWaySendCommandTest, VeluxEnrollmentReportsLabelEachLeg) {
  BurstRecorder recorder;
  OneWayTransmitter transmitter(recorder.fn(), &tuning_, mock_preamble_bytes_for_ms);
  transmitter.add_identity(make_velux_identity(1));
  transmitter.setup();

  std::vector<OneWayCommandReport> reports;
  transmitter.set_command_report_callback([&](const OneWayCommandReport &r) { reports.push_back(r); });

  ASSERT_TRUE(transmitter.send_enrollment("velux"));

  ASSERT_EQ(reports.size(), 4u) << "0x39, the sweep (one report), STOP, DOWN";
  EXPECT_EQ(reports[0].intent, "UNENROLL");
  EXPECT_EQ(reports[1].intent, "ENROLL");
  EXPECT_EQ(reports[1].target_type, DeviceType::VERTICAL_INTERIOR_BLIND)
      << "the sweep report names the identity's own class";
  EXPECT_EQ(reports[2].intent, "ENROLL STOP");
  EXPECT_EQ(reports[3].intent, "ENROLL DOWN");
}

TEST_F(OneWaySendCommandTest, SomfyManufacturerStillUsesTheUnchangedTwoFrameGesture) {
  BurstRecorder recorder;
  OneWayTransmitter transmitter(recorder.fn(), &tuning_, mock_preamble_bytes_for_ms);
  OneWayControllerIdentity identity =
      make_identity("somfy", OWN_NET_NODE, DeviceType::VERTICAL_EXTERIOR_AWNING, 0x11, 5);
  identity.manufacturer = MANUFACTURER_SOMFY;
  transmitter.add_identity(identity);
  transmitter.setup();

  ASSERT_TRUE(transmitter.send_enrollment("somfy"));

  // Same two-frame shape as before ADR 0032, but both halves go to the all-devices broadcast, as a
  // real Somfy remote sends them (issue #147: a typed 0x39/0x30 never reached a horizontal awning).
  ASSERT_EQ(recorder.frames.size(), 2u * ONEWAY_BURST_REPEATS);
  EXPECT_EQ(recorder.frames[0].cmd, CMD_ONEWAY_REMOVE);
  EXPECT_EQ(recorder.frames[ONEWAY_BURST_REPEATS].cmd, CMD_ONEWAY_ADD_CONTROLLER);
  for (const auto &frame : recorder.frames)
    EXPECT_EQ(0, memcmp(frame.dst, ALL_DEVICES_DST, NODE_ID_SIZE)) << "Somfy 0x39/0x30 broadcast, not the typed class";
}

TEST_F(OneWaySendCommandTest, SomfyEnrollmentIgnoresTheIdentitysDeviceType) {
  // A near-miss io_device_type (horizontal_awning vs awning vs pergola) must not decide whether the
  // receiver is reached, so the destination is the same for every type.
  for (const DeviceType type :
       {DeviceType::VERTICAL_EXTERIOR_AWNING, DeviceType::HORIZONTAL_AWNING, DeviceType::ROLLER_SHUTTER}) {
    BurstRecorder recorder;
    OneWayTransmitter transmitter(recorder.fn(), &tuning_, mock_preamble_bytes_for_ms);
    OneWayControllerIdentity identity = make_identity("somfy", OWN_NET_NODE, type, 0x11, 5);
    identity.manufacturer = MANUFACTURER_SOMFY;
    transmitter.add_identity(identity);
    transmitter.setup();

    ASSERT_TRUE(transmitter.send_enrollment("somfy"));
    for (const auto &frame : recorder.frames)
      EXPECT_EQ(0, memcmp(frame.dst, ALL_DEVICES_DST, NODE_ID_SIZE)) << "type " << static_cast<int>(type);
  }
}

TEST_F(OneWaySendCommandTest, UnenrollmentBroadcastsItsRemove) {
  BurstRecorder recorder;
  OneWayTransmitter transmitter(recorder.fn(), &tuning_, mock_preamble_bytes_for_ms);
  transmitter.add_identity(make_identity("awning", OWN_NET_NODE, DeviceType::VERTICAL_EXTERIOR_AWNING, 0x11, 5));
  transmitter.setup();

  ASSERT_TRUE(transmitter.send_unenrollment("awning"));
  ASSERT_EQ(recorder.frames.size(), static_cast<size_t>(ONEWAY_BURST_REPEATS));
  EXPECT_EQ(recorder.frames[0].cmd, CMD_ONEWAY_REMOVE);
  EXPECT_EQ(0, memcmp(recorder.frames[0].dst, ALL_DEVICES_DST, NODE_ID_SIZE));
}

TEST_F(OneWaySendCommandTest, VeluxEnrollmentReproducesTheSyntheticGoldenGesture) {
  // Byte-for-byte against tests/corpus/captures/enrollment/synthetic_enrollment_velux_kli_prog_sweep.yaml
  // (key: corpus, src AA BB CC, seqs 1/2/2/2/3/4). Pins ctrl0/ctrl1, every destination, man_id,
  // the no-MAC 0x30 form, the shared sweep sequence, the ACEI, and all four 1W MACs in one test --
  // the strongest check available for a path with no hardware confirmation.
  BurstRecorder recorder;
  OneWayTransmitter transmitter(recorder.fn(), &tuning_, mock_preamble_bytes_for_ms);
  OneWayControllerIdentity identity{};
  identity.id = "golden";
  const uint8_t src[NODE_ID_SIZE] = {0xAA, 0xBB, 0xCC};
  memcpy(identity.node_id, src, NODE_ID_SIZE);
  memcpy(identity.system_key, test::TEST_SYSTEM_KEY, AES_KEY_SIZE);
  identity.manufacturer = MANUFACTURER_VELUX;
  identity.io_device_type =
      DeviceType::VERTICAL_EXTERIOR_AWNING;  // irrelevant: sweep uses the profile list, STOP/DOWN broadcast
  identity.initial_sequence = 1;
  transmitter.add_identity(identity);
  transmitter.setup();

  ASSERT_TRUE(transmitter.send_enrollment("golden"));

  const auto *cap = corpus_test::capture_by_id("synthetic_enrollment_velux_kli_prog_sweep");
  ASSERT_NE(cap, nullptr);
  ASSERT_EQ(cap->frame_count, 6u);
  ASSERT_EQ(recorder.frames.size(), 6u * ONEWAY_BURST_REPEATS);
  for (uint8_t i = 0; i < 6; i++) {
    uint8_t wire[FRAME_MAX_WIRE_SIZE] = {0};
    const uint8_t len = serialize(recorder.frames[i * ONEWAY_BURST_REPEATS], wire, sizeof(wire));
    ASSERT_EQ(len, cap->frames[i].len) << "burst " << static_cast<int>(i) << " length";
    EXPECT_EQ(0, memcmp(wire, cap->frames[i].bytes, len))
        << "burst " << static_cast<int>(i) << " does not reproduce the golden capture";
  }
}

TEST_F(OneWaySendCommandTest, VeluxEnrollmentSkipsStopAndDownWhenTheSweepTransmittedNothing) {
  // A failed sweep must NOT be followed by a real DOWN broadcast to every 1W device on the network.
  BurstRecorder recorder;
  recorder.transmit_result = false;  // the radio never accepts a copy
  OneWayTransmitter transmitter(recorder.fn(), &tuning_, mock_preamble_bytes_for_ms);
  transmitter.add_identity(make_velux_identity(1));
  transmitter.setup();

  EXPECT_FALSE(transmitter.send_enrollment("velux"));

  // 0x39 prelude + the 3-class 0x30 sweep were attempted; STOP and DOWN were not.
  EXPECT_EQ(recorder.frames.size(), 4u * ONEWAY_BURST_REPEATS);
  for (const auto &f : recorder.frames)
    EXPECT_NE(f.cmd, CMD_EXECUTE) << "no STOP/DOWN EXECUTE frame should have been built after a dead sweep";
}

// ============================================================================
// Failures inside the enrollment gestures and before a burst
// ============================================================================

namespace {
/// `ONEWAY_BURST_REPEATS` refusals starting at copy `first_copy`, as a per-copy result list.
std::vector<bool> refuse_burst(size_t first_copy) {
  std::vector<bool> results(first_copy + ONEWAY_BURST_REPEATS, true);
  for (size_t copy = first_copy; copy < results.size(); copy++)
    results[copy] = false;
  return results;
}
}  // namespace

TEST_F(OneWaySendCommandTest, SomfyEnrollmentStillAddsTheControllerWhenTheRemovePreludeIsRefused) {
  BurstRecorder recorder;
  recorder.results = refuse_burst(0);  // the whole 0x39 burst; the 0x30 burst after it is taken
  OneWayTransmitter transmitter(recorder.fn(), &tuning_, mock_preamble_bytes_for_ms);
  transmitter.add_identity(make_identity("awning", OWN_NET_NODE, DeviceType::VERTICAL_EXTERIOR_AWNING, 0x11, 5));
  transmitter.setup();
  std::vector<OneWayCommandReport> reports;
  transmitter.set_command_report_callback([&](const OneWayCommandReport &r) { reports.push_back(r); });

  EXPECT_TRUE(transmitter.send_enrollment("awning")) << "the 0x30 is what registers the identity";

  ASSERT_EQ(recorder.frames.size(), 2u * ONEWAY_BURST_REPEATS) << "the 0x30 is sent although the 0x39 was refused";
  EXPECT_EQ(recorder.frames[0].cmd, CMD_ONEWAY_REMOVE);
  EXPECT_EQ(recorder.frames[ONEWAY_BURST_REPEATS].cmd, CMD_ONEWAY_ADD_CONTROLLER);
  ASSERT_EQ(reports.size(), 2u);
  EXPECT_EQ(reports[0].intent, "UNENROLL");
  EXPECT_FALSE(reports[0].transmitted);
  EXPECT_TRUE(reports[0].sequence_reserved);
  EXPECT_EQ(reports[1].intent, "ENROLL");
  EXPECT_TRUE(reports[1].transmitted);
  EXPECT_EQ(reports[1].sequence, reports[0].sequence + 1) << "each half has its own sequence";
}

TEST_F(OneWaySendCommandTest, SomfyEnrollmentReportsFailureWhenTheAddIsRefusedEvenIfTheRemoveWentOut) {
  BurstRecorder recorder;
  recorder.results = std::vector<bool>(ONEWAY_BURST_REPEATS, true);  // the 0x39 burst goes out
  recorder.transmit_result = false;                                  // the 0x30 burst does not
  OneWayTransmitter transmitter(recorder.fn(), &tuning_, mock_preamble_bytes_for_ms);
  transmitter.add_identity(make_identity("awning", OWN_NET_NODE, DeviceType::VERTICAL_EXTERIOR_AWNING, 0x11, 5));
  transmitter.setup();

  EXPECT_FALSE(transmitter.send_enrollment("awning")) << "the identity was removed and never added";
}

TEST_F(OneWaySendCommandTest, VeluxEnrollmentStillSweepsAndCompletesWhenTheRemovePreludeIsRefused) {
  BurstRecorder recorder;
  recorder.results = refuse_burst(0);
  OneWayTransmitter transmitter(recorder.fn(), &tuning_, mock_preamble_bytes_for_ms);
  transmitter.add_identity(make_velux_identity(1));
  transmitter.setup();

  EXPECT_TRUE(transmitter.send_enrollment("velux"));

  // 0x39 (refused) + three 0x30 + STOP + DOWN.
  ASSERT_EQ(recorder.frames.size(), 6u * ONEWAY_BURST_REPEATS);
  EXPECT_EQ(recorder.frames[0].cmd, CMD_ONEWAY_REMOVE);
  for (size_t burst = 1; burst <= 3; burst++)
    EXPECT_EQ(recorder.frames[burst * ONEWAY_BURST_REPEATS].cmd, CMD_ONEWAY_ADD_CONTROLLER) << "sweep burst " << burst;
  EXPECT_EQ(recorder.frames[4 * ONEWAY_BURST_REPEATS].cmd, CMD_EXECUTE);
  EXPECT_EQ(recorder.frames[5 * ONEWAY_BURST_REPEATS].cmd, CMD_EXECUTE);
}

TEST_F(OneWaySendCommandTest, VeluxEnrollmentCountsTheSweepAsSentWhenOnlyOneClassIsRefused) {
  // The sweep's second class (burst 2 of the gesture) never reaches the radio; the others do.
  BurstRecorder recorder;
  recorder.results = refuse_burst(2 * ONEWAY_BURST_REPEATS);
  OneWayTransmitter transmitter(recorder.fn(), &tuning_, mock_preamble_bytes_for_ms);
  transmitter.add_identity(make_velux_identity(1));
  transmitter.setup();
  std::vector<OneWayCommandReport> reports;
  transmitter.set_command_report_callback([&](const OneWayCommandReport &r) { reports.push_back(r); });

  EXPECT_TRUE(transmitter.send_enrollment("velux"));

  EXPECT_EQ(recorder.frames.size(), 6u * ONEWAY_BURST_REPEATS)
      << "the refused class does not stop the sweep or the STOP+DOWN";
  // Reports: 0x39, the sweep as one, STOP, DOWN.
  ASSERT_EQ(reports.size(), 4u);
  EXPECT_EQ(reports[1].intent, "ENROLL");
  EXPECT_TRUE(reports[1].transmitted) << "some class reached the radio";
}

TEST_F(OneWaySendCommandTest, ACommandWithoutAWireEncodingReportsReservedNotSentAndSpendsItsSequence) {
  // FORCE_OPEN has no 1W encoding, so the frame cannot be built once the sequence is reserved.
  BurstRecorder recorder;
  OneWayTransmitter transmitter(recorder.fn(), &tuning_, mock_preamble_bytes_for_ms);
  transmitter.add_identity(make_identity("awning", OWN_NET_NODE, DeviceType::VERTICAL_EXTERIOR_AWNING, 0x11, 40));
  transmitter.setup();
  std::vector<OneWayCommandReport> reports;
  transmitter.set_command_report_callback([&](const OneWayCommandReport &r) { reports.push_back(r); });

  EXPECT_FALSE(transmitter.send_command("awning", CoverCommand::FORCE_OPEN));

  EXPECT_TRUE(recorder.frames.empty());
  ASSERT_EQ(reports.size(), 1u);
  EXPECT_TRUE(reports[0].sequence_reserved) << "the sequence is spent even though nothing was built";
  EXPECT_FALSE(reports[0].transmitted);
  EXPECT_EQ(reports[0].sequence, 40);

  ASSERT_TRUE(transmitter.send_command("awning", CoverCommand::STOP));
  EXPECT_EQ(recorder.sequences().front(), 41) << "the spent sequence is never handed out again";
}

TEST_F(OneWaySendCommandTest, AnOutOfRangePositionReportsReservedNotSent) {
  BurstRecorder recorder;
  OneWayTransmitter transmitter(recorder.fn(), &tuning_, mock_preamble_bytes_for_ms);
  transmitter.add_identity(make_identity("awning", OWN_NET_NODE, DeviceType::VERTICAL_EXTERIOR_AWNING, 0x11, 40));
  transmitter.setup();
  std::vector<OneWayCommandReport> reports;
  transmitter.set_command_report_callback([&](const OneWayCommandReport &r) { reports.push_back(r); });

  EXPECT_FALSE(transmitter.send_position("awning", 101));

  EXPECT_TRUE(recorder.frames.empty());
  ASSERT_EQ(reports.size(), 1u);
  EXPECT_TRUE(reports[0].sequence_reserved);
  EXPECT_FALSE(reports[0].transmitted);
}

TEST_F(OneWaySendCommandTest, UnenrollmentBuildsARemoveControllerFrame) {
  BurstRecorder recorder;
  OneWayTransmitter transmitter(recorder.fn(), &tuning_, mock_preamble_bytes_for_ms);
  transmitter.add_identity(make_identity("awning", OWN_NET_NODE, DeviceType::VERTICAL_EXTERIOR_AWNING, 0x11, 9));
  transmitter.setup();

  ASSERT_TRUE(transmitter.send_unenrollment("awning"));

  EXPECT_EQ(recorder.frames[0].cmd, CMD_ONEWAY_REMOVE);
  EXPECT_FALSE(recorder.frames[0].has_mac) << "0x39's MAC lives inside the declared payload";
}

TEST_F(OneWaySendCommandTest, AnUnknownIdentityEnrollsAndUnenrollsNothing) {
  BurstRecorder recorder;
  OneWayTransmitter transmitter(recorder.fn(), &tuning_, mock_preamble_bytes_for_ms);
  transmitter.add_identity(make_identity("awning", OWN_NET_NODE, DeviceType::VERTICAL_EXTERIOR_AWNING, 0x11));
  transmitter.setup();

  std::vector<OneWayCommandReport> reports;
  transmitter.set_command_report_callback([&](const OneWayCommandReport &r) { reports.push_back(r); });

  EXPECT_FALSE(transmitter.send_enrollment("typo"));
  EXPECT_FALSE(transmitter.send_unenrollment("typo"));
  EXPECT_TRUE(recorder.frames.empty());
  // The dispatcher resolves the identity once up front, so an unknown handle produces exactly one
  // failure report per call -- not one per would-be leg of the gesture.
  EXPECT_EQ(reports.size(), 2u);
}

TEST_F(OneWaySendCommandTest, ReportsCarryExplicitEnrollUnenrollLabels) {
  // decode_1w_frame() has no intent to read out of a 0x30/0x39 (it only understands
  // CMD_EXECUTE/CMD_ACTIVATE_MODE), so without an explicit label the "Last 1W Command" sensor
  // would show a blank intent for the one feature whose whole diagnostic story is that sensor.
  BurstRecorder recorder;
  OneWayTransmitter transmitter(recorder.fn(), &tuning_, mock_preamble_bytes_for_ms);
  transmitter.add_identity(make_identity("awning", OWN_NET_NODE, DeviceType::VERTICAL_EXTERIOR_AWNING, 0x11, 1));
  transmitter.setup();

  std::vector<OneWayCommandReport> reports;
  transmitter.set_command_report_callback([&](const OneWayCommandReport &report) { reports.push_back(report); });

  ASSERT_TRUE(transmitter.send_enrollment("awning"));
  ASSERT_TRUE(transmitter.send_unenrollment("awning"));

  // send_enrollment() itself reports twice -- once for its 0x39 prelude, once for the 0x30 that
  // follows -- then the standalone send_unenrollment() call reports a third time.
  ASSERT_EQ(reports.size(), 3u);
  EXPECT_EQ(reports[0].intent, "UNENROLL");
  EXPECT_EQ(reports[0].target_type, DeviceType::VERTICAL_EXTERIOR_AWNING);
  EXPECT_EQ(reports[1].intent, "ENROLL");
  EXPECT_EQ(reports[1].target_type, DeviceType::VERTICAL_EXTERIOR_AWNING);
  EXPECT_EQ(reports[2].intent, "UNENROLL");
}

TEST_F(OneWaySendCommandTest, PositionsAreEncodedAsTheBuilderWould) {
  BurstRecorder recorder;
  OneWayTransmitter transmitter(recorder.fn(), &tuning_, mock_preamble_bytes_for_ms);
  transmitter.add_identity(make_identity("awning", OWN_NET_NODE, DeviceType::VERTICAL_EXTERIOR_AWNING, 0x11, 1));
  transmitter.setup();

  ASSERT_TRUE(transmitter.send_position("awning", 25));

  IoFrame expected{};
  uint8_t key[AES_KEY_SIZE];
  memset(key, 0x11, AES_KEY_SIZE);
  ASSERT_TRUE(create_1w_execute_position(expected, OWN_NET_NODE, DeviceType::VERTICAL_EXTERIOR_AWNING, 25, 1, key));
  EXPECT_EQ(0, memcmp(recorder.frames[0].data, expected.data, expected.data_len))
      << "send_position() must add nothing to what the builder produces";
}

// ============================================================================
// Inverted kinds: OPEN/CLOSE/position follow the kind's wire polarity (#196)
// ============================================================================

namespace {

/// Sends `user_position` as `identity` and returns the wire main0 byte (position * 2) it carried,
/// along with the report's intent label.
struct InversionProbe {
  uint8_t wire_main0{0xFF};
  std::string intent;
};

InversionProbe send_user_position(OneWayControllerIdentity identity, uint8_t user_position, TuningConfig &tuning) {
  BurstRecorder recorder;
  OneWayTransmitter transmitter(recorder.fn(), &tuning, mock_preamble_bytes_for_ms);
  identity.id = "id";
  transmitter.add_identity(identity);
  transmitter.setup();
  InversionProbe probe;
  transmitter.set_command_report_callback([&](const OneWayCommandReport &r) { probe.intent = r.intent; });
  EXPECT_TRUE(transmitter.send_position("id", user_position));
  probe.wire_main0 = recorder.frames.at(0).data[2];
  return probe;
}

}  // namespace

TEST_F(OneWaySendCommandTest, InvertedKindMirrorsOpenAndCloseOnTheWire) {
  const auto id = make_identity("id", OWN_NET_NODE, DeviceType::HORIZONTAL_AWNING, 0x11, 1);
  EXPECT_EQ(send_user_position(id, 0, tuning_).wire_main0, 200) << "user OPEN is wire 100 on an inverted kind";
  EXPECT_EQ(send_user_position(id, 100, tuning_).wire_main0, 0) << "user CLOSE is wire 0 on an inverted kind";
  EXPECT_EQ(send_user_position(id, 30, tuning_).wire_main0, 140) << "intermediate positions mirror too";
}

TEST_F(OneWaySendCommandTest, InvertedKindStillReportsTheUsersIntent) {
  const auto id = make_identity("id", OWN_NET_NODE, DeviceType::HORIZONTAL_AWNING, 0x11, 1);
  EXPECT_EQ(send_user_position(id, 0, tuning_).intent, "OPEN");
  EXPECT_EQ(send_user_position(id, 100, tuning_).intent, "CLOSE");
  EXPECT_EQ(send_user_position(id, 30, tuning_).intent, "position 30%");
  EXPECT_EQ(send_user_position(id, 50, tuning_).intent, "position 50%") << "a user 50% is not FORCE_OPEN";
}

TEST_F(OneWaySendCommandTest, OnlyAPositionFramesReportIsMarkedAsAPosition) {
  BurstRecorder recorder;
  OneWayTransmitter transmitter(recorder.fn(), &tuning_, mock_preamble_bytes_for_ms);
  transmitter.add_identity(make_identity("id", OWN_NET_NODE, DeviceType::ROLLER_SHUTTER, 0x11, 1));
  transmitter.setup();
  std::vector<OneWayCommandReport> reports;
  transmitter.set_command_report_callback([&](const OneWayCommandReport &r) { reports.push_back(r); });

  ASSERT_TRUE(transmitter.send_position("id", 50));
  ASSERT_TRUE(transmitter.send_command("id", CoverCommand::STOP));

  ASSERT_EQ(reports.size(), 2u);
  EXPECT_EQ(reports[0].wire.main0, POS_FORCE_OPEN) << "50 % doubled is the byte a heard frame reads as force-open";
  EXPECT_TRUE(reports[0].wire.main_is_position) << "the hub built a position, so its report says so";
  const std::optional<float> target = oneway_frame_target(reports[0].wire);
  ASSERT_TRUE(target.has_value());
  EXPECT_FLOAT_EQ(*target, 50.0F);
  EXPECT_FALSE(reports[1].wire.main_is_position) << "a named command is not a position";
}

TEST_F(OneWaySendCommandTest, InvertPositionFalseKeepsAnInvertedKindUnmirrored) {
  auto id = make_identity("id", OWN_NET_NODE, DeviceType::HORIZONTAL_AWNING, 0x11, 1);
  id.invert_override = false;
  EXPECT_EQ(send_user_position(id, 0, tuning_).wire_main0, 0);
  EXPECT_EQ(send_user_position(id, 100, tuning_).wire_main0, 200);
}

TEST_F(OneWaySendCommandTest, InvertPositionTrueMirrorsANonInvertedKind) {
  auto id = make_identity("id", OWN_NET_NODE, DeviceType::VERTICAL_EXTERIOR_AWNING, 0x11, 1);
  id.invert_override = true;
  EXPECT_EQ(send_user_position(id, 0, tuning_).wire_main0, 200);
}

TEST_F(OneWaySendCommandTest, NonInvertedKindIsNotMirrored) {
  const auto id = make_identity("id", OWN_NET_NODE, DeviceType::VERTICAL_EXTERIOR_AWNING, 0x11, 1);
  EXPECT_EQ(send_user_position(id, 0, tuning_).wire_main0, 0);
  EXPECT_EQ(send_user_position(id, 100, tuning_).wire_main0, 200);
}

TEST_F(OneWaySendCommandTest, InvertedKindLeavesNamedCommandsAlone) {
  BurstRecorder recorder;
  OneWayTransmitter transmitter(recorder.fn(), &tuning_, mock_preamble_bytes_for_ms);
  transmitter.add_identity(make_identity("id", OWN_NET_NODE, DeviceType::HORIZONTAL_AWNING, 0x11, 1));
  transmitter.setup();
  ASSERT_TRUE(transmitter.send_command("id", CoverCommand::STOP));
  EXPECT_EQ(recorder.frames.at(0).data[2], POS_STOP);
  ASSERT_TRUE(transmitter.send_command("id", CoverCommand::FAVORITE));
  EXPECT_EQ(recorder.frames.at(ONEWAY_BURST_REPEATS).data[2], POS_FAVORITE);
}

TEST_F(OneWaySendCommandTest, InvertedKindMirrorRefusesOutOfRangeInsteadOfWrapping) {
  BurstRecorder recorder;
  OneWayTransmitter transmitter(recorder.fn(), &tuning_, mock_preamble_bytes_for_ms);
  transmitter.add_identity(make_identity("id", OWN_NET_NODE, DeviceType::HORIZONTAL_AWNING, 0x11, 1));
  transmitter.setup();
  EXPECT_FALSE(transmitter.send_position("id", 101));
  EXPECT_TRUE(recorder.frames.empty());
}

TEST_F(OneWaySendCommandTest, VeluxEnrollmentDownStaysRawOnAnInvertedIdentity) {
  // The STOP+DOWN follow-up is a gesture a real remote produces, not a user position.
  BurstRecorder recorder;
  OneWayTransmitter transmitter(recorder.fn(), &tuning_, mock_preamble_bytes_for_ms);
  auto id = make_velux_identity(1);
  id.io_device_type = DeviceType::HORIZONTAL_AWNING;
  id.invert_override = true;
  transmitter.add_identity(id);
  transmitter.setup();
  ASSERT_TRUE(transmitter.send_enrollment("velux"));
  EXPECT_EQ(recorder.frames.at(5 * ONEWAY_BURST_REPEATS).data[2], 0xC8) << "DOWN stays wire 100";
}

// ============================================================================
// 1W wire profile (ADR 0031): manufacturer: -> CMD_EXECUTE ACEI; execute_broadcast: all -> dst.
// ============================================================================

TEST_F(OneWaySendCommandTest, VeluxIdentityEmitsLevel3Acei) {
  BurstRecorder recorder;
  OneWayTransmitter transmitter(recorder.fn(), &tuning_, mock_preamble_bytes_for_ms);
  OneWayControllerIdentity id = make_identity("velux", OWN_NET_NODE, DeviceType::VERTICAL_EXTERIOR_AWNING, 0x11, 1);
  id.manufacturer = MANUFACTURER_VELUX;
  transmitter.add_identity(id);
  transmitter.setup();

  ASSERT_TRUE(transmitter.send_command("velux", CoverCommand::STOP));
  EXPECT_EQ(recorder.frames[0].data[1], 0x61) << "a VELUX identity's EXECUTE carries ACEI 0x61";
}

TEST_F(OneWaySendCommandTest, IdentityWithoutManufacturerStillEmitsTheSomfyAcei) {
  // The back-compat promise: an identity that never set manufacturer: is byte-for-byte what it
  // was before ADR 0031.
  BurstRecorder recorder;
  OneWayTransmitter transmitter(recorder.fn(), &tuning_, mock_preamble_bytes_for_ms);
  transmitter.add_identity(make_identity("plain", OWN_NET_NODE, DeviceType::VERTICAL_EXTERIOR_AWNING, 0x11, 1));
  transmitter.setup();

  ASSERT_TRUE(transmitter.send_command("plain", CoverCommand::STOP));
  EXPECT_EQ(recorder.frames[0].data[1], 0x43);
}

TEST_F(OneWaySendCommandTest, ExecuteAceiOverrideBeatsTheProfile) {
  BurstRecorder recorder;
  OneWayTransmitter transmitter(recorder.fn(), &tuning_, mock_preamble_bytes_for_ms);
  OneWayControllerIdentity id = make_identity("odd", OWN_NET_NODE, DeviceType::VERTICAL_EXTERIOR_AWNING, 0x11, 1);
  id.manufacturer = MANUFACTURER_VELUX;
  id.execute_acei = 0x55;
  transmitter.add_identity(id);
  transmitter.setup();

  ASSERT_TRUE(transmitter.send_command("odd", CoverCommand::STOP));
  EXPECT_EQ(recorder.frames[0].data[1], 0x55) << "execute_acei: overrides the manufacturer profile";
}

TEST_F(OneWaySendCommandTest, ExecuteFp1LengthensEveryExecuteOfTheIdentityOnly) {
  BurstRecorder recorder;
  OneWayTransmitter transmitter(recorder.fn(), &tuning_, mock_preamble_bytes_for_ms);
  OneWayControllerIdentity with = make_identity("with", OWN_NET_NODE, DeviceType::LIGHT, 0x11, 1);
  with.execute_fp1 = 0xD300;
  transmitter.add_identity(with);
  transmitter.add_identity(make_identity("without", OWN_NET_NODE, DeviceType::LIGHT, 0x22, 1));
  transmitter.setup();

  ASSERT_TRUE(transmitter.send_position("with", 0));    // open
  ASSERT_TRUE(transmitter.send_position("with", 100));  // close
  ASSERT_TRUE(transmitter.send_position("with", 40));   // position
  ASSERT_TRUE(transmitter.send_command("with", CoverCommand::STOP));
  ASSERT_TRUE(transmitter.send_position("without", 0));
  ASSERT_TRUE(transmitter.send_command("without", CoverCommand::STOP));

  // Each send is a burst of copies; look at the first copy of each.
  const size_t copies = recorder.frames.size() / 6;
  ASSERT_GT(copies, 0u);
  for (size_t i = 0; i < 6; ++i) {
    const IoFrame &frame = recorder.frames[i * copies];
    if (i < 4) {
      EXPECT_EQ(frame.data_len, 16) << "send " << i;
      EXPECT_EQ(frame.data[4], 0x80);
      EXPECT_EQ(frame.data[5], 0xD3);
      EXPECT_EQ(frame.data[6], 0x00);
      EXPECT_EQ(frame.data[7], 0x00);
    } else {
      EXPECT_EQ(frame.data_len, 14) << "an identity without execute_fp1 keeps the plain frame, send " << i;
      EXPECT_EQ(frame.data[4], 0x00);
    }
  }
}

TEST_F(OneWaySendCommandTest, ExecuteBroadcastAllTargetsAllDevicesRegardlessOfClass) {
  BurstRecorder recorder;
  OneWayTransmitter transmitter(recorder.fn(), &tuning_, mock_preamble_bytes_for_ms);
  OneWayControllerIdentity id = make_identity("blind", OWN_NET_NODE, DeviceType::VERTICAL_INTERIOR_BLIND, 0x11, 1);
  id.manufacturer = MANUFACTURER_VELUX;
  id.execute_broadcast_all = true;
  transmitter.add_identity(id);
  transmitter.setup();

  ASSERT_TRUE(transmitter.send_command("blind", CoverCommand::STOP));

  const uint8_t all_devices[NODE_ID_SIZE] = {0x00, 0x00, 0x3F};
  EXPECT_EQ(0, memcmp(recorder.frames[0].dst, all_devices, NODE_ID_SIZE))
      << "execute_broadcast: all -> 00 00 3F even though io_device_type is VERTICAL_INTERIOR_BLIND (0x0A)";

  // The frame is still well-formed and self-consistent (MAC over the same assembled payload).
  IoFrame expected{};
  uint8_t key[AES_KEY_SIZE];
  memset(key, 0x11, AES_KEY_SIZE);
  ASSERT_TRUE(create_1w_execute_command(expected, OWN_NET_NODE, DeviceType::VERTICAL_INTERIOR_BLIND, CoverCommand::STOP,
                                        1, key, 0x61,
                                        /*broadcast_all=*/true));
  EXPECT_EQ(0, memcmp(recorder.frames[0].data, expected.data, expected.data_len));
}

TEST_F(OneWaySendCommandTest, ExecuteBroadcastAllDoesNotDegradeTheReportToUnknown) {
  // With `execute_broadcast: all` the wire dst decodes to DeviceType::UNKNOWN. The report must
  // still name the identity's class, or the "Last 1W Command" sensor and the TX log read
  // "STOP -> unknown".
  BurstRecorder recorder;
  OneWayTransmitter transmitter(recorder.fn(), &tuning_, mock_preamble_bytes_for_ms);
  OneWayControllerIdentity id = make_identity("blind", OWN_NET_NODE, DeviceType::VERTICAL_INTERIOR_BLIND, 0x11, 1);
  id.execute_broadcast_all = true;
  transmitter.add_identity(id);
  transmitter.setup();

  std::vector<OneWayCommandReport> reports;
  transmitter.set_command_report_callback([&](const OneWayCommandReport &report) { reports.push_back(report); });

  ASSERT_TRUE(transmitter.send_command("blind", CoverCommand::STOP));
  ASSERT_EQ(reports.size(), 1u);
  EXPECT_EQ(reports[0].target_type, DeviceType::VERTICAL_INTERIOR_BLIND)
      << "the identity's class, not the frame's decoded UNKNOWN";
  EXPECT_EQ(reports[0].intent, "STOP") << "intent still decodes from the built frame";
}

// ============================================================================
// Per-identity power class (ADR 0038): every 1W TX of the identity honours it.
// ============================================================================

namespace {

/// Asserts every burst in `frames`/`preambles` (grouped into ONEWAY_BURST_REPEATS-sized runs)
/// carries the preamble and CTRL1_LOW_POWER shape `power_class` implies, via the same
/// oneway_copy_preamble() send_burst() itself resolves each copy through. One helper reused
/// by every entry point below, so a call site that forgot to thread the identity's power class
/// through to send_burst() shows up as a failure here instead of only in oneway_transmitter_test.cpp.
void expect_bursts_match_power_class(const std::vector<IoFrame> &frames, const std::vector<uint16_t> &preambles,
                                     OneWayPowerClass power_class, const OneWayPreambleRules &rules) {
  ASSERT_EQ(frames.size(), preambles.size());
  ASSERT_GT(frames.size(), 0u);
  ASSERT_EQ(frames.size() % ONEWAY_BURST_REPEATS, 0u) << "every burst is a fixed-size run of copies";
  for (size_t burst = 0; burst < frames.size() / ONEWAY_BURST_REPEATS; burst++) {
    for (uint8_t copy = 0; copy < ONEWAY_BURST_REPEATS; copy++) {
      const size_t i = burst * ONEWAY_BURST_REPEATS + copy;
      const OneWayCopyShape shape = oneway_burst_copy_shape(power_class, copy);
      EXPECT_EQ(preambles[i], oneway_copy_preamble(shape, rules).bytes)
          << "burst " << burst << " copy " << static_cast<int>(copy);
      EXPECT_EQ((frames[i].ctrl1 & CTRL1_LOW_POWER) != 0, shape.low_power_flag)
          << "burst " << burst << " copy " << static_cast<int>(copy);
    }
  }
}

/// One entry point this feature exposes, and how to drive it generically for the table-driven
/// test below.
struct PowerClassEntryPoint {
  std::string name;                                                      ///< Row label for SCOPED_TRACE.
  std::function<void(OneWayControllerIdentity &)> configure_identity;    ///< Vendor/manufacturer setup, if any.
  std::function<bool(OneWayTransmitter &, const std::string &)> action;  ///< The call under test.
  size_t expected_burst_count;  ///< Logical bursts the action must produce, in ONEWAY_BURST_REPEATS units.
};

}  // namespace

TEST_F(OneWaySendCommandTest, EveryEntryPointHonoursTheIdentitysPowerClassOnEveryBurst) {
  // Both classes are driven through every entry point, not only in oneway_transmitter_test.cpp.
  tuning_.start_preamble_ms = mock_preamble_ms(32);

  const std::vector<PowerClassEntryPoint> entry_points = {
      {"send_command", [](OneWayControllerIdentity &) {},
       [](OneWayTransmitter &t, const std::string &id) { return t.send_command(id, CoverCommand::STOP); }, 1},
      {"send_position", [](OneWayControllerIdentity &) {},
       [](OneWayTransmitter &t, const std::string &id) { return t.send_position(id, 50); }, 1},
      {"send_tilt", [](OneWayControllerIdentity &) {},
       [](OneWayTransmitter &t, const std::string &id) { return t.send_tilt(id, 40); }, 1},
      {"send_unenrollment", [](OneWayControllerIdentity &) {},
       [](OneWayTransmitter &t, const std::string &id) { return t.send_unenrollment(id); }, 1},
      {"Somfy enrollment (0x39 prelude + 0x30 add)",
       [](OneWayControllerIdentity &id) { id.manufacturer = MANUFACTURER_SOMFY; },
       [](OneWayTransmitter &t, const std::string &id) { return t.send_enrollment(id); }, 2},
      {"VELUX enrollment (0x39 + 3-class sweep + STOP + DOWN)",
       [](OneWayControllerIdentity &id) { id.manufacturer = MANUFACTURER_VELUX; },
       [](OneWayTransmitter &t, const std::string &id) { return t.send_enrollment(id); }, 6},
  };

  for (const auto &entry : entry_points) {
    for (const OneWayPowerClass power_class : {OneWayPowerClass::ALWAYS_ALIVE, OneWayPowerClass::LOW_POWER}) {
      SCOPED_TRACE(entry.name + " / " + oneway_power_class_name(power_class));

      BurstRecorder recorder;
      OneWayTransmitter transmitter(recorder.fn(), &tuning_, mock_preamble_bytes_for_ms);
      OneWayControllerIdentity id = make_identity("id", OWN_NET_NODE, DeviceType::VERTICAL_EXTERIOR_AWNING, 0x11, 1);
      id.power_class = power_class;
      entry.configure_identity(id);
      transmitter.add_identity(id);
      transmitter.setup();

      ASSERT_TRUE(entry.action(transmitter, "id"));
      ASSERT_EQ(recorder.frames.size(), entry.expected_burst_count * ONEWAY_BURST_REPEATS);
      expect_bursts_match_power_class(
          recorder.frames, recorder.preambles, power_class,
          {tuning_.start_preamble_ms, tuning_.low_power_wake_ms, mock_preamble_bytes_for_ms});
    }
  }
}

// ============================================================================
// The wire intent of a report (ADR 0116): what the hub follows on the devices an identity drives
// ============================================================================

TEST_F(OneWaySendCommandTest, ReportCarriesTheWireValuesOfAStopAndAPositionAsAReceiverDecodesThem) {
  BurstRecorder recorder;
  OneWayTransmitter transmitter(recorder.fn(), &tuning_, mock_preamble_bytes_for_ms);
  transmitter.add_identity(make_identity("awning", OWN_NET_NODE, DeviceType::VERTICAL_EXTERIOR_AWNING, 0x11, 1));
  transmitter.setup();
  std::vector<OneWayCommandReport> reports;
  transmitter.set_command_report_callback([&](const OneWayCommandReport &r) { reports.push_back(r); });

  ASSERT_TRUE(transmitter.send_command("awning", CoverCommand::STOP));
  ASSERT_TRUE(transmitter.send_position("awning", 25));

  ASSERT_EQ(reports.size(), 2u);
  EXPECT_TRUE(reports[0].wire.has_intent);
  EXPECT_EQ(reports[0].wire.main0, POS_STOP);
  EXPECT_EQ(0, memcmp(reports[0].wire.src, OWN_NET_NODE, NODE_ID_SIZE))
      << "the identity's own address names its drives";
  EXPECT_TRUE(reports[1].wire.has_intent);
  EXPECT_EQ(reports[1].wire.main0, 50) << "25 % is wire 50";
}

TEST_F(OneWaySendCommandTest, ReportCarriesTheTicketOfTheCommandAndZeroWithoutOneOrForEnrollment) {
  BurstRecorder recorder;
  OneWayTransmitter transmitter(recorder.fn(), &tuning_, mock_preamble_bytes_for_ms);
  transmitter.add_identity(make_identity("awning", OWN_NET_NODE, DeviceType::VERTICAL_EXTERIOR_AWNING, 0x11, 1));
  transmitter.setup();
  std::vector<OneWayCommandReport> reports;
  transmitter.set_command_report_callback([&](const OneWayCommandReport &r) { reports.push_back(r); });

  ASSERT_TRUE(transmitter.send_command("awning", CoverCommand::STOP, 17));
  ASSERT_TRUE(transmitter.send_position("awning", 25, 18));
  ASSERT_TRUE(transmitter.send_command("awning", CoverCommand::STOP));
  EXPECT_FALSE(transmitter.send_command("typo", CoverCommand::STOP, 19));
  ASSERT_TRUE(transmitter.send_enrollment("awning"));

  ASSERT_GE(reports.size(), 5u);
  EXPECT_EQ(reports[0].ticket, 17u);
  EXPECT_EQ(reports[1].ticket, 18u);
  EXPECT_EQ(reports[2].ticket, 0u);
  EXPECT_EQ(reports[3].ticket, 19u) << "a failed attempt still reports the ticket, so its caller can drop its value";
  for (size_t i = 4; i < reports.size(); ++i)
    EXPECT_EQ(reports[i].ticket, 0u) << "enrollment report " << i;
}

TEST_F(OneWaySendCommandTest, ReportCarriesTheMirroredWireValueOfAnInvertedKindNotTheUsersPosition) {
  BurstRecorder recorder;
  OneWayTransmitter transmitter(recorder.fn(), &tuning_, mock_preamble_bytes_for_ms);
  transmitter.add_identity(make_identity("patio", OWN_NET_NODE, DeviceType::HORIZONTAL_AWNING, 0x11, 1));
  transmitter.setup();
  OneWayCommandReport report{};
  transmitter.set_command_report_callback([&](const OneWayCommandReport &r) { report = r; });

  ASSERT_TRUE(transmitter.send_position("patio", 100));  // user CLOSE

  EXPECT_EQ(report.intent, "CLOSE") << "the label stays the user's";
  EXPECT_EQ(report.wire.main0, 0) << "the wire value is what the device decodes";
}

TEST_F(OneWaySendCommandTest, NoEnrollmentReportCarriesAWireIntentNotEvenTheVeluxStopAndDown) {
  BurstRecorder recorder;
  OneWayTransmitter transmitter(recorder.fn(), &tuning_, mock_preamble_bytes_for_ms);
  transmitter.add_identity(make_velux_identity(1));
  transmitter.setup();
  std::vector<OneWayCommandReport> reports;
  transmitter.set_command_report_callback([&](const OneWayCommandReport &r) { reports.push_back(r); });

  ASSERT_TRUE(transmitter.send_enrollment("velux"));
  ASSERT_TRUE(transmitter.send_unenrollment("velux"));

  ASSERT_EQ(reports.size(), 5u) << "0x39, the sweep, STOP, DOWN, and the standalone 0x39";
  for (const auto &report : reports)
    EXPECT_FALSE(report.wire.has_intent) << report.intent << " must not move any device the hub follows";
}

// ============================================================================
// send_tilt(): one frame with the command "current" and the absolute tilt in functional parameter 3
// ============================================================================

TEST_F(OneWaySendCommandTest, ATiltBurstsOneFrameOfOneSequenceAndReportsTheTiltWithItsTicket) {
  BurstRecorder recorder;
  OneWayTransmitter transmitter(recorder.fn(), &tuning_, mock_preamble_bytes_for_ms);
  transmitter.add_identity(make_identity("blind", OWN_NET_NODE, DeviceType::EXTERIOR_VENETIAN_BLIND, 0x11, 700));
  transmitter.setup();
  std::vector<OneWayCommandReport> reports;
  transmitter.set_command_report_callback([&](const OneWayCommandReport &r) { reports.push_back(r); });

  ASSERT_TRUE(transmitter.send_tilt("blind", 40, 31));

  ASSERT_EQ(recorder.frames.size(), ONEWAY_BURST_REPEATS);
  for (const IoFrame &frame : recorder.frames) {
    ASSERT_EQ(frame.data_len, 16u) << "one functional parameter: 8 parameter bytes, sequence, MAC";
    EXPECT_EQ((frame.data[8] << 8) | frame.data[9], 700) << "one tilt is one sequence";
  }
  uint16_t next = 0;
  ASSERT_TRUE(transmitter.peek_sequence("blind", next));
  EXPECT_EQ(next, 701);
  ASSERT_EQ(reports.size(), 1u) << "one report for the whole burst";
  EXPECT_EQ(reports[0].intent, "TILT 40%");
  EXPECT_EQ(reports[0].ticket, 31u);
  EXPECT_TRUE(reports[0].transmitted);
  EXPECT_TRUE(reports[0].wire.has_intent);
  EXPECT_EQ(reports[0].wire.main0, POS_STOP);
  EXPECT_EQ(reports[0].wire.functional_parameter(3), std::optional<uint16_t>(0x7800));
}

TEST_F(OneWaySendCommandTest, ATiltIsNotMirroredForAnInvertedIdentity) {
  BurstRecorder recorder;
  OneWayTransmitter transmitter(recorder.fn(), &tuning_, mock_preamble_bytes_for_ms);
  OneWayControllerIdentity inverted =
      make_identity("blind", OWN_NET_NODE, DeviceType::EXTERIOR_VENETIAN_BLIND, 0x11, 1);
  inverted.invert_override = true;
  transmitter.add_identity(inverted);
  transmitter.setup();
  OneWayCommandReport report{};
  transmitter.set_command_report_callback([&](const OneWayCommandReport &r) { report = r; });

  ASSERT_TRUE(transmitter.send_tilt("blind", 100));

  EXPECT_EQ(report.wire.functional_parameter(3), std::optional<uint16_t>(0x0000)) << "an angle, not a travel direction";
  EXPECT_EQ(report.intent, "TILT 100%");
}

TEST_F(OneWaySendCommandTest, ATiltAboveOneHundredIsRefusedAndNothingGoesOnAir) {
  BurstRecorder recorder;
  OneWayTransmitter transmitter(recorder.fn(), &tuning_, mock_preamble_bytes_for_ms);
  transmitter.add_identity(make_identity("blind", OWN_NET_NODE, DeviceType::EXTERIOR_VENETIAN_BLIND, 0x11, 40));
  transmitter.setup();
  std::vector<OneWayCommandReport> reports;
  transmitter.set_command_report_callback([&](const OneWayCommandReport &r) { reports.push_back(r); });

  EXPECT_FALSE(transmitter.send_tilt("blind", 101));

  EXPECT_TRUE(recorder.frames.empty());
  ASSERT_EQ(reports.size(), 1u);
  EXPECT_FALSE(reports[0].transmitted);
  EXPECT_FALSE(reports[0].wire.has_intent) << "a refused tilt moves nothing a follower shows";
  EXPECT_TRUE(transmitter.send_tilt("blind", 100)) << "the top of the range is accepted";
}

TEST_F(OneWaySendCommandTest, ATiltOfAnUnknownIdentityOrAFailedRadioReportsNothingTransmitted) {
  BurstRecorder recorder;
  OneWayTransmitter transmitter(recorder.fn(), &tuning_, mock_preamble_bytes_for_ms);
  transmitter.add_identity(make_identity("blind", OWN_NET_NODE, DeviceType::EXTERIOR_VENETIAN_BLIND, 0x11, 1));
  transmitter.setup();
  std::vector<OneWayCommandReport> reports;
  transmitter.set_command_report_callback([&](const OneWayCommandReport &r) { reports.push_back(r); });

  EXPECT_FALSE(transmitter.send_tilt("typo", 50, 5));
  recorder.transmit_result = false;
  EXPECT_FALSE(transmitter.send_tilt("blind", 50, 6));

  ASSERT_EQ(reports.size(), 2u);
  EXPECT_EQ(reports[0].ticket, 5u);
  EXPECT_FALSE(reports[0].transmitted);
  EXPECT_EQ(reports[1].ticket, 6u);
  EXPECT_FALSE(reports[1].transmitted) << "the report tells a follower the tilt never reached the radio";
}

TEST_F(OneWaySendCommandTest, TheFrameOfExecuteFp1IsNotChangedByTheFunctionalParameterForm) {
  // `execute_fp1:` still maps to FP1; the tilt frame carries FP3 and nothing of FP1.
  BurstRecorder recorder;
  OneWayTransmitter transmitter(recorder.fn(), &tuning_, mock_preamble_bytes_for_ms);
  OneWayControllerIdentity with = make_identity("with", OWN_NET_NODE, DeviceType::LIGHT, 0x11, 1);
  with.execute_fp1 = 0xD300;
  transmitter.add_identity(with);
  transmitter.setup();

  ASSERT_TRUE(transmitter.send_position("with", 0));

  EXPECT_EQ(recorder.frames.at(0).data[4], 0x80) << "FPI1 = FP1";
  EXPECT_EQ(recorder.frames.at(0).data[5], 0xD3);
  EXPECT_EQ(recorder.frames.at(0).data[6], 0x00);
}

// ============================================================================
// send_position() with a tilt: one frame, main parameter = position, functional parameter 3 = tilt
// ============================================================================

TEST_F(OneWaySendCommandTest, APositionWithATiltIsTheBuildersFrameWithFunctionalParameterThree) {
  BurstRecorder recorder;
  OneWayTransmitter transmitter(recorder.fn(), &tuning_, mock_preamble_bytes_for_ms);
  transmitter.add_identity(make_identity("blind", OWN_NET_NODE, DeviceType::EXTERIOR_VENETIAN_BLIND, 0x11, 700));
  transmitter.setup();
  std::vector<OneWayCommandReport> reports;
  transmitter.set_command_report_callback([&](const OneWayCommandReport &r) { reports.push_back(r); });

  ASSERT_TRUE(transmitter.send_position("blind", 30, 12, std::optional<uint8_t>(60)));

  IoFrame expected{};
  uint8_t key[AES_KEY_SIZE];
  memset(key, 0x11, AES_KEY_SIZE);
  ASSERT_TRUE(create_1w_execute_position(
      expected, OWN_NET_NODE, DeviceType::EXTERIOR_VENETIAN_BLIND, 30, 700, key, ONEWAY_EXECUTE_ACEI, false,
      OneWayExecuteFp{.number = ONEWAY_ORIENTATION_FP, .value = tilt_parameter(60)}));
  ASSERT_EQ(recorder.frames.size(), ONEWAY_BURST_REPEATS);
  EXPECT_EQ(recorder.frames[0].data_len, 16u) << "one functional parameter: 8 parameter bytes, sequence, MAC";
  EXPECT_EQ(0, memcmp(recorder.frames[0].data, expected.data, expected.data_len));
  uint16_t next = 0;
  ASSERT_TRUE(transmitter.peek_sequence("blind", next));
  EXPECT_EQ(next, 701) << "position and tilt are one sequence";
  ASSERT_EQ(reports.size(), 1u);
  EXPECT_EQ(reports[0].intent, "position 30% TILT 60%");
  EXPECT_EQ(reports[0].ticket, 12u);
  EXPECT_EQ(reports[0].wire.main0, 60) << "the position is the main parameter";
  EXPECT_EQ(reports[0].wire.functional_parameter(3), std::optional<uint16_t>(tilt_parameter(60)));
}

TEST_F(OneWaySendCommandTest, TheEndsNameTheirOwnWordsBeforeTheTilt) {
  BurstRecorder recorder;
  OneWayTransmitter transmitter(recorder.fn(), &tuning_, mock_preamble_bytes_for_ms);
  transmitter.add_identity(make_identity("blind", OWN_NET_NODE, DeviceType::EXTERIOR_VENETIAN_BLIND, 0x11, 1));
  transmitter.setup();
  std::vector<std::string> intents;
  transmitter.set_command_report_callback([&](const OneWayCommandReport &r) { intents.push_back(r.intent); });

  ASSERT_TRUE(transmitter.send_position("blind", 0, 0, std::optional<uint8_t>(40)));
  ASSERT_TRUE(transmitter.send_position("blind", 100, 0, std::optional<uint8_t>(0)));

  ASSERT_EQ(intents.size(), 2u);
  EXPECT_EQ(intents[0], "OPEN TILT 40%");
  EXPECT_EQ(intents[1], "CLOSE TILT 0%");
}

TEST_F(OneWaySendCommandTest, AnInvertedIdentityMirrorsThePositionOfTheCombinedFrameAndNeverTheTilt) {
  BurstRecorder recorder;
  OneWayTransmitter transmitter(recorder.fn(), &tuning_, mock_preamble_bytes_for_ms);
  OneWayControllerIdentity inverted =
      make_identity("blind", OWN_NET_NODE, DeviceType::EXTERIOR_VENETIAN_BLIND, 0x11, 1);
  inverted.invert_override = true;
  transmitter.add_identity(inverted);
  transmitter.setup();
  OneWayCommandReport report{};
  transmitter.set_command_report_callback([&](const OneWayCommandReport &r) { report = r; });

  ASSERT_TRUE(transmitter.send_position("blind", 30, 0, std::optional<uint8_t>(80)));

  EXPECT_EQ(recorder.frames.at(0).data[2], 140) << "user position 30 is wire 70, written as 140";
  EXPECT_EQ(report.wire.functional_parameter(3), std::optional<uint16_t>(tilt_parameter(80))) << "an angle";
  EXPECT_EQ(report.intent, "position 30% TILT 80%") << "the label names the user's intent";
}

TEST_F(OneWaySendCommandTest, ATiltAboveOneHundredRefusesTheCombinedFrameAndNothingGoesOnAir) {
  BurstRecorder recorder;
  OneWayTransmitter transmitter(recorder.fn(), &tuning_, mock_preamble_bytes_for_ms);
  transmitter.add_identity(make_identity("blind", OWN_NET_NODE, DeviceType::EXTERIOR_VENETIAN_BLIND, 0x11, 1));
  transmitter.setup();
  std::vector<OneWayCommandReport> reports;
  transmitter.set_command_report_callback([&](const OneWayCommandReport &r) { reports.push_back(r); });

  EXPECT_FALSE(transmitter.send_position("blind", 30, 0, std::optional<uint8_t>(101)));

  EXPECT_TRUE(recorder.frames.empty());
  ASSERT_EQ(reports.size(), 1u);
  EXPECT_FALSE(reports[0].transmitted);
  EXPECT_FALSE(reports[0].wire.has_intent);
}

TEST_F(OneWaySendCommandTest, APositionWithoutATiltStaysTheFrameOfBefore) {
  BurstRecorder recorder;
  OneWayTransmitter transmitter(recorder.fn(), &tuning_, mock_preamble_bytes_for_ms);
  transmitter.add_identity(make_identity("blind", OWN_NET_NODE, DeviceType::EXTERIOR_VENETIAN_BLIND, 0x11, 1));
  transmitter.setup();

  ASSERT_TRUE(transmitter.send_position("blind", 30, 0, std::nullopt));

  EXPECT_EQ(recorder.frames.at(0).data_len, 14u) << "no functional parameter: 6 parameter bytes, sequence, MAC";
}
