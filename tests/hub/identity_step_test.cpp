/// @file identity_step_test.cpp
/// @brief The identity step (identity_step.h) on its own: what it asks of a device, what it takes from the answers, and
///        what it does when the device is silent, answers empty or answers a number no row knows (ADR 0167).

#include "decisions_identity.h"
#include "identity_step.h"
#include "log_capture.h"
#include "pairing_test_support.h"
#include "roll_call.h"
#include "proto_codecs.h"
#include "proto_commands.h"
#include "proto_frame.h"

#include "corpus_generated.h"
#include "corpus_test_helpers.h"
#include "test_helpers.h"
#include "stubs/radio_test_common.h"

#include <algorithm>
#include <cstring>
#include <string>
#include <vector>

using namespace esphome::home_io_control;
using namespace pairing_test;

namespace {

constexpr auto AWNING = DeviceType::VERTICAL_EXTERIOR_AWNING;

/// The answer of the RS100 Solar io of the corpus capture (somfy_rs100_probe_get_info1_sx1262), readdressed.
IoFrame rs100_info1_reply(const uint8_t dst[NODE_ID_SIZE]) {
  const IoFrame captured = corpus_test::frame_of(corpus::somfy_rs100_probe_get_info1_sx1262_frame0_bytes);
  return device_frame(dst, CMD_GET_INFO1_RESP, captured.data, captured.data_len);
}

/// The answer of the VELUX window of the corpus capture (velux_window_probe_metadata_replies): zeros.
IoFrame zeros_info1_reply(const uint8_t dst[NODE_ID_SIZE]) {
  const IoFrame captured = corpus_test::frame_of(corpus::velux_window_probe_metadata_replies_frame0_bytes);
  return device_frame(dst, CMD_GET_INFO1_RESP, captured.data, captured.data_len);
}

IoFrame text_info1_reply(const uint8_t dst[NODE_ID_SIZE], const char *number) {
  return device_frame(dst, CMD_GET_INFO1_RESP, reinterpret_cast<const uint8_t *>(number),
                      static_cast<uint8_t>(strlen(number)));
}

IoFrame name_reply(const uint8_t dst[NODE_ID_SIZE], const char *name) {
  uint8_t payload[DEVICE_NAME_WRITE_PAYLOAD_SIZE]{};
  std::string normalized;
  EXPECT_EQ(encode_device_name_payload(name, payload, normalized), DeviceNameValidationError::NONE);
  return device_frame(dst, CMD_GET_NAME_RESP, payload, sizeof(payload));
}

/// A rig for the step: a mock radio, the pairing parts it stands on, and the step.
struct StepRig {
  explicit StepRig(uint32_t budget_ms = 0) : parts(radio), step(parts.engine, parts.node_id, budget_ms) {}

  /// Queue `reply` to arrive once `sends` frames have gone out.
  void answer_after(int sends, const IoFrame &reply) {
    radio.queue_rx_hold_until_sent(sends);
    radio.queue_rx(to_packet(reply));
  }

  IdentityTarget target(DeviceType type, uint8_t subtype, bool metadata_complete = true) const {
    return {.node_id = DEVICE_ID,
            .type = type,
            .subtype = subtype,
            .metadata_complete = metadata_complete,
            .low_power = false};
  }

  size_t sent(uint8_t cmd) const { return sent_frames_of(radio, cmd).size(); }

  esphome::test_clock::ManualClock clock;
  MockRadio radio;
  PairingPartsRig parts;
  IdentityStep step;
};

bool logged(const test::LogCapture &log, const std::string &needle) {
  for (const auto &line : log.lines()) {
    if (line.text.find(needle) != std::string::npos)
      return true;
  }
  return false;
}

}  // namespace

TEST(IdentityStep, AnRs100SolarIsRecognisedByItsProductNumberAndNamedByItsStoredName) {
  StepRig rig;
  rig.answer_after(1, name_reply(rig.parts.node_id, "Terrace"));
  rig.answer_after(2, rs100_info1_reply(rig.parts.node_id));

  const DeviceIdentity identity = rig.step.identify(rig.target(AWNING, 0));

  EXPECT_EQ(identity.model, DeviceModel::RS100_SOLAR);
  EXPECT_EQ(identity.name, "Terrace");
  EXPECT_EQ(rig.sent(CMD_GET_NAME), 1u);
  EXPECT_EQ(rig.sent(CMD_GET_INFO1), 1u);
  EXPECT_EQ(sent_commands(rig.radio).front(), CMD_GET_NAME) << "the name is asked first";
}

TEST(IdentityStep, AnEmptyNumberIsAnAnswerThatGivesNoModelAndNoLogLine) {
  StepRig rig;
  test::LogCapture log(/*with_text=*/true);
  rig.answer_after(1, name_reply(rig.parts.node_id, "Garage"));
  rig.answer_after(2, zeros_info1_reply(rig.parts.node_id));

  const DeviceIdentity identity = rig.step.identify(rig.target(AWNING, 0));

  EXPECT_EQ(identity.model, std::nullopt);
  EXPECT_EQ(identity.name, "Garage");
  EXPECT_FALSE(logged(log, "does not know")) << "an empty number is nothing to report";
}

TEST(IdentityStep, ANumberWithoutARowGivesNoModelAndIsLoggedWithTheRequestToReportIt) {
  StepRig rig;
  test::LogCapture log(/*with_text=*/true);
  rig.answer_after(1, name_reply(rig.parts.node_id, "Garage"));
  rig.answer_after(2, text_info1_reply(rig.parts.node_id, "9999999X"));

  const DeviceIdentity identity = rig.step.identify(rig.target(AWNING, 0));

  EXPECT_EQ(identity.model, std::nullopt);
  EXPECT_TRUE(logged(log, "\"9999999X\", which this hub does not know. Please report it"));
}

TEST(IdentityStep, ANumberOfThePlainProductGivesNoModelAndIsNotAskedToBeReported) {
  StepRig rig;
  test::LogCapture log(/*with_text=*/true);
  rig.answer_after(1, name_reply(rig.parts.node_id, "Boiler"));
  rig.answer_after(2, text_info1_reply(rig.parts.node_id, "E722803   "));

  const DeviceIdentity identity = rig.step.identify(rig.target(DeviceType::DOMESTIC_HOT_WATER, 0));

  EXPECT_EQ(identity.model, DeviceModel::NONE)
      << "recognised as the plain product: the suggested YAML gains no io_model";
  EXPECT_FALSE(logged(log, "Please report it"));
  EXPECT_FALSE(logged(log, "io_model:"));
}

TEST(IdentityStep, TheCheckAfterBootCarriesTheSlotMinimumOfTheMatchedRow) {
  StepRig rig;
  rig.answer_after(1, text_info1_reply(rig.parts.node_id, "E722803   "));
  EXPECT_EQ(rig.step.check_model_by_number(rig.target(DeviceType::DOMESTIC_HOT_WATER, 0)).heating_slots_total_min_h,
            12U);
}

TEST(IdentityStep, TheCheckAfterBootCarriesNoSlotMinimumForARowThatNamesNone) {
  StepRig rig;
  rig.answer_after(1, text_info1_reply(rig.parts.node_id, "F722801   "));
  const IdentityStep::ModelCheck check = rig.step.check_model_by_number(rig.target(DeviceType::DOMESTIC_HOT_WATER, 0));
  EXPECT_EQ(check.model, DeviceModel::CALYPSO_SPLIT);
  EXPECT_EQ(check.heating_slots_total_min_h, 0U);
}

TEST(IdentityStep, TheCheckAfterBootCarriesNoSlotMinimumForANumberWithoutARow) {
  StepRig rig;
  rig.answer_after(1, text_info1_reply(rig.parts.node_id, "Z999999   "));
  const IdentityStep::ModelCheck check = rig.step.check_model_by_number(rig.target(DeviceType::DOMESTIC_HOT_WATER, 0));
  EXPECT_TRUE(check.answered);
  EXPECT_EQ(check.heating_slots_total_min_h, 0U);
}

TEST(IdentityStep, TheNumberOfACalypsoSplitLeadsToItsModel) {
  StepRig rig;
  rig.answer_after(1, name_reply(rig.parts.node_id, "Boiler"));
  rig.answer_after(2, text_info1_reply(rig.parts.node_id, "F722801   "));

  EXPECT_EQ(rig.step.identify(rig.target(DeviceType::DOMESTIC_HOT_WATER, 0)).model, DeviceModel::CALYPSO_SPLIT);
}

TEST(IdentityStep, TheCheckAfterBootReportsTheMatchOfThePlainProductApartFromNoMatch) {
  StepRig rig;
  rig.answer_after(1, text_info1_reply(rig.parts.node_id, "E722803   "));
  const IdentityStep::ModelCheck plain = rig.step.check_model_by_number(rig.target(DeviceType::DOMESTIC_HOT_WATER, 0));
  EXPECT_TRUE(plain.answered);
  EXPECT_EQ(plain.model, DeviceModel::NONE);
  EXPECT_TRUE(plain.model.has_value());
}

TEST(IdentityStep, ARecognisedNumberIsNotAskedToBeReported) {
  StepRig rig;
  test::LogCapture log(/*with_text=*/true);
  rig.answer_after(1, name_reply(rig.parts.node_id, "Garage"));
  rig.answer_after(2, rs100_info1_reply(rig.parts.node_id));

  EXPECT_EQ(rig.step.identify(rig.target(AWNING, 0)).model, DeviceModel::RS100_SOLAR);

  EXPECT_FALSE(logged(log, "Please report it"));
}

TEST(IdentityStep, APairingAsksEveryQuestionOfASilentDeviceWithTheTriesOfEach) {
  StepRig rig;  // no budget: one device

  const DeviceIdentity identity = rig.step.identify(rig.target(AWNING, 0));

  EXPECT_EQ(identity.model, std::nullopt);
  EXPECT_TRUE(identity.name.empty());
  EXPECT_EQ(rig.sent(CMD_GET_NAME), static_cast<size_t>(decisions::IDENTITY_MAX_TRIES));
  EXPECT_EQ(rig.sent(CMD_GET_INFO1), static_cast<size_t>(decisions::IDENTITY_MAX_TRIES));
}

TEST(IdentityStep, AScanAsksNothingMoreOfADeviceThatIsSilentOnItsName) {
  StepRig rig(decisions::IDENTITY_SCAN_BUDGET_MS);

  const DeviceIdentity identity = rig.step.identify(rig.target(AWNING, 0));

  EXPECT_EQ(identity.model, std::nullopt);
  EXPECT_TRUE(identity.name.empty());
  EXPECT_EQ(rig.sent(CMD_GET_NAME), static_cast<size_t>(decisions::IDENTITY_MAX_TRIES));
  EXPECT_EQ(rig.sent(CMD_GET_INFO1), 0u);
}

TEST(IdentityStep, ADeviceThatAnswersTheNameButNotTheNumberStillGivesItsName) {
  StepRig rig(decisions::IDENTITY_SCAN_BUDGET_MS);
  rig.answer_after(1, name_reply(rig.parts.node_id, "Terrace"));

  const DeviceIdentity identity = rig.step.identify(rig.target(AWNING, 0));

  EXPECT_EQ(identity.name, "Terrace");
  EXPECT_EQ(identity.model, std::nullopt);
  EXPECT_EQ(rig.sent(CMD_GET_INFO1), static_cast<size_t>(decisions::IDENTITY_MAX_TRIES));
}

TEST(IdentityStep, ADeviceThatAnswersTheNumberButNotTheNameStillGivesItsModelAtAPairing) {
  StepRig rig;
  rig.answer_after(decisions::IDENTITY_MAX_TRIES + 1, rs100_info1_reply(rig.parts.node_id));

  const DeviceIdentity identity = rig.step.identify(rig.target(AWNING, 0));

  EXPECT_EQ(identity.model, DeviceModel::RS100_SOLAR);
  EXPECT_TRUE(identity.name.empty());
}

// Any frame from the device ends the exchange, so an error reply comes back where a name was asked for.
TEST(IdentityStep, AnErrorReplyToTheNameIsNoNameAndAScanStillAsksTheNumber) {
  StepRig rig(decisions::IDENTITY_SCAN_BUDGET_MS);
  const uint8_t unknown_command[] = {RESULT_COMMAND_UNKNOWN};
  rig.answer_after(1, device_frame(rig.parts.node_id, CMD_ERROR_RESP, unknown_command, sizeof(unknown_command)));
  rig.answer_after(2, rs100_info1_reply(rig.parts.node_id));

  const DeviceIdentity identity = rig.step.identify(rig.target(AWNING, 0));

  EXPECT_TRUE(identity.name.empty());
  EXPECT_EQ(identity.model, DeviceModel::RS100_SOLAR) << "the device is awake and answers";
}

TEST(IdentityStep, TheCheckAfterBootTakesCommandUnknownForAnAnswerAndAnotherErrorForNone) {
  StepRig rig;
  const uint8_t unknown_command[] = {RESULT_COMMAND_UNKNOWN};
  rig.answer_after(1, device_frame(rig.parts.node_id, CMD_ERROR_RESP, unknown_command, sizeof(unknown_command)));
  const IdentityStep::ModelCheck refused = rig.step.check_model_by_number(rig.target(AWNING, 0));
  EXPECT_TRUE(refused.answered) << "a device without the command is not asked again";
  EXPECT_EQ(refused.model, std::nullopt);

  const uint8_t busy[] = {RESULT_BLOCKED};
  rig.answer_after(2, device_frame(rig.parts.node_id, CMD_ERROR_RESP, busy, sizeof(busy)));
  EXPECT_FALSE(rig.step.check_model_by_number(rig.target(AWNING, 0)).answered);
}

TEST(IdentityStep, ANameOfOnlySpacesIsNoName) {
  StepRig rig;
  rig.answer_after(1, device_frame(rig.parts.node_id, CMD_GET_NAME_RESP, std::vector<uint8_t>(16, ' ').data(), 16));

  EXPECT_TRUE(rig.step.identify(rig.target(DeviceType::ROLLER_SHUTTER, 0)).name.empty());
}

// === The kind whose product is told by a register (the towel dryer) ===

namespace {

constexpr auto HEATER = DeviceType::ELECTRICAL_HEATER;

/// The answer of a heater to a read of its towel-dryer mode register (family 0x01, register 0x36): the register echoed
/// with `value` after it, none for a register the device does not hold.
IoFrame towel_mode_reply(const uint8_t dst[NODE_ID_SIZE], const std::vector<uint8_t> &value) {
  std::vector<uint8_t> data{0x0C, 0x60, 0x01, 0x36};
  data.insert(data.end(), value.begin(), value.end());
  return device_frame(dst, CMD_WRITE_PRIVATE_ACK, data.data(), static_cast<uint8_t>(data.size()));
}

}  // namespace

TEST(IdentityStep, ATowelDryerIsRecognisedByAModeRegisterThatCarriesAValue) {
  StepRig rig;
  rig.answer_after(1, name_reply(rig.parts.node_id, "Bathroom"));
  // The number request of a heater kind with models goes unanswered (two tries), then the register is read.
  rig.answer_after(2 + decisions::IDENTITY_MAX_TRIES + 1, towel_mode_reply(rig.parts.node_id, {0x02}));

  const DeviceIdentity identity = rig.step.identify(rig.target(HEATER, 1));

  EXPECT_EQ(identity.model, DeviceModel::TOWEL_DRYER);
  EXPECT_EQ(identity.name, "Bathroom");
}

TEST(IdentityStep, TheNumberOfARiviera2NamesTheTowelDryerWithoutReadingTheRegister) {
  StepRig rig;
  rig.answer_after(1, name_reply(rig.parts.node_id, "Bathroom"));
  rig.answer_after(2, text_info1_reply(rig.parts.node_id, "E725008   "));

  const DeviceIdentity identity = rig.step.identify(rig.target(HEATER, 1));

  EXPECT_EQ(identity.model, DeviceModel::TOWEL_DRYER);
  EXPECT_EQ(rig.sent(CMD_WRITE_PRIVATE), 0U) << "the number was evidence enough";
}

TEST(IdentityStep, AnUnknownNumberOfAHeaterFallsBackToTheTowelModeRegister) {
  StepRig rig;
  rig.answer_after(1, name_reply(rig.parts.node_id, "Bathroom"));
  rig.answer_after(2, text_info1_reply(rig.parts.node_id, "A111111   "));
  rig.answer_after(3, towel_mode_reply(rig.parts.node_id, {0x02}));

  EXPECT_EQ(rig.step.identify(rig.target(HEATER, 1)).model, DeviceModel::TOWEL_DRYER);
}

TEST(IdentityStep, TheCheckAfterBootAsksAHeaterNothing) {
  StepRig rig;

  const IdentityStep::ModelCheck check = rig.step.check_model_by_number(rig.target(HEATER, 1));

  EXPECT_FALSE(check.answered);
  EXPECT_EQ(rig.sent(CMD_GET_INFO1), 0U);
}

TEST(IdentityStep, AModeRegisterThatCarriesNoValueIsNoEvidenceAndNothingIsLogged) {
  StepRig rig;
  test::LogCapture log(/*with_text=*/true);
  rig.answer_after(1, name_reply(rig.parts.node_id, "Hall"));
  rig.answer_after(2 + decisions::IDENTITY_MAX_TRIES + 1, towel_mode_reply(rig.parts.node_id, {}));

  const DeviceIdentity identity = rig.step.identify(rig.target(HEATER, 1));

  EXPECT_EQ(identity.model, std::nullopt);
  EXPECT_EQ(log.count('W'), 0u);
  EXPECT_EQ(log.count('E'), 0u);
}

TEST(IdentityStep, ASilentModeRegisterGivesNoModelAndNoWarning) {
  StepRig rig;
  test::LogCapture log(/*with_text=*/true);
  rig.answer_after(1, name_reply(rig.parts.node_id, "Hall"));

  const DeviceIdentity identity = rig.step.identify(rig.target(HEATER, 1));

  EXPECT_EQ(identity.model, std::nullopt);
  EXPECT_EQ(rig.sent(CMD_WRITE_PRIVATE), static_cast<size_t>(decisions::IDENTITY_MAX_TRIES));
  EXPECT_EQ(log.count('W'), 0u);
  EXPECT_EQ(log.count('E'), 0u);
}

TEST(IdentityStep, AKindWithoutARegisterRowSendsNoRegisterRead) {
  StepRig rig;
  rig.answer_after(1, name_reply(rig.parts.node_id, "Hall"));

  (void) rig.step.identify(rig.target(DeviceType::ROLLER_SHUTTER, 0));

  EXPECT_EQ(rig.sent(CMD_WRITE_PRIVATE), 0u);
}

// === The check of a declared device after boot ===

TEST(IdentityStep, TheCheckAfterBootAsksTheNumberAndNothingElse) {
  StepRig rig;
  rig.answer_after(1, rs100_info1_reply(rig.parts.node_id));

  const IdentityStep::ModelCheck check = rig.step.check_model_by_number(rig.target(AWNING, 0));

  EXPECT_TRUE(check.answered);
  EXPECT_EQ(check.model, DeviceModel::RS100_SOLAR);
  EXPECT_EQ(rig.radio.get_sent_data().size(), 1u);
  EXPECT_EQ(rig.sent(CMD_GET_INFO1), 1u);
}

TEST(IdentityStep, TheCheckAfterBootAsksNoKindWithoutAProductNumberRow) {
  StepRig rig;

  const IdentityStep::ModelCheck check = rig.step.check_model_by_number(rig.target(HEATER, 1));

  EXPECT_FALSE(check.answered);
  EXPECT_TRUE(rig.radio.get_sent_data().empty()) << "a heater sends no extra frame after boot";
}

TEST(IdentityStep, TheCheckAfterBootCountsAnEmptyNumberAsAnAnswerAndASilenceAsNone) {
  StepRig rig;
  rig.answer_after(1, zeros_info1_reply(rig.parts.node_id));
  const IdentityStep::ModelCheck empty = rig.step.check_model_by_number(rig.target(AWNING, 0));
  EXPECT_TRUE(empty.answered);
  EXPECT_EQ(empty.model, std::nullopt);

  const IdentityStep::ModelCheck silent = rig.step.check_model_by_number(rig.target(AWNING, 0));
  EXPECT_FALSE(silent.answered);
}

TEST(IdentityStep, AKindThatHasNoModelAndNoRowIsAskedForItsNameOnly) {
  StepRig rig;
  rig.answer_after(1, name_reply(rig.parts.node_id, "Living room"));

  const DeviceIdentity identity = rig.step.identify(rig.target(DeviceType::ROLLER_SHUTTER, 0));

  EXPECT_EQ(rig.sent(CMD_GET_INFO1), 0u);
  EXPECT_EQ(identity.name, "Living room");
  EXPECT_EQ(identity.model, std::nullopt);
}

TEST(IdentityStep, ADeviceThatWithheldItsTypeIsAskedForItsNameOnly) {
  StepRig rig;
  rig.answer_after(1, name_reply(rig.parts.node_id, "Mystery"));

  const DeviceIdentity identity = rig.step.identify(rig.target(AWNING, 0, /*metadata_complete=*/false));

  EXPECT_EQ(rig.sent(CMD_GET_INFO1), 0u) << "its type is not known, so neither is whether a number helps";
  EXPECT_EQ(identity.name, "Mystery");
}

TEST(IdentityStep, ANameWithCharactersOutsideAsciiComesBackAsUtf8) {
  StepRig rig;
  rig.answer_after(1, name_reply(rig.parts.node_id, "Caf\xC3\xA9"));

  EXPECT_EQ(rig.step.identify(rig.target(DeviceType::ROLLER_SHUTTER, 0)).name, "Caf\xC3\xA9");
}

TEST(IdentityStep, AStepWhoseTimeIsUsedUpAsksNoFurtherDevice) {
  StepRig rig(/*budget_ms=*/100);
  // The first device is silent: its tries wait longer than the budget.
  (void) rig.step.identify(rig.target(AWNING, 0));
  const size_t sends_after_first = rig.radio.get_sent_data().size();
  ASSERT_GT(sends_after_first, 0u);

  rig.answer_after(static_cast<int>(sends_after_first) + 1, rs100_info1_reply(rig.parts.node_id));
  const DeviceIdentity second = rig.step.identify(rig.target(AWNING, 0));

  EXPECT_EQ(rig.radio.get_sent_data().size(), sends_after_first) << "nothing was sent for the second device";
  EXPECT_EQ(second.model, std::nullopt);
  EXPECT_TRUE(second.name.empty());
}

TEST(IdentityStep, AStepWithNoBudgetNeverRunsOut) {
  StepRig rig(/*budget_ms=*/0);
  for (int i = 0; i < 3; i++)
    (void) rig.step.identify(rig.target(AWNING, 0));
  EXPECT_EQ(rig.sent(CMD_GET_INFO1), 3u * decisions::IDENTITY_MAX_TRIES);
}

TEST(IdentityStep, TheTriesOfASilentDeviceAreFewEnoughToBoundAScan) {
  // A scan lists up to 24 devices and spends at most this many transmissions on silent ones.
  EXPECT_LE(decisions::IDENTITY_MAX_TRIES, 2u);
  EXPECT_TRUE(decisions::identity_may_start(0, decisions::IDENTITY_SCAN_BUDGET_MS));
  EXPECT_TRUE(
      decisions::identity_may_start(decisions::IDENTITY_SCAN_BUDGET_MS - 1, decisions::IDENTITY_SCAN_BUDGET_MS));
  EXPECT_FALSE(decisions::identity_may_start(decisions::IDENTITY_SCAN_BUDGET_MS, decisions::IDENTITY_SCAN_BUDGET_MS));
  EXPECT_TRUE(decisions::identity_may_start(1000000, 0)) << "no budget never runs out";
}

TEST(IdentityDecisions, OnlyANonEmptyNumberWithoutAMatchIsWorthReporting) {
  EXPECT_TRUE(decisions::identity_number_is_worth_reporting("ABC", false));
  EXPECT_FALSE(decisions::identity_number_is_worth_reporting("ABC", true));
  EXPECT_FALSE(decisions::identity_number_is_worth_reporting("", false));
}

// === Which responders of a scan are asked ===

namespace {

/// A responder of a scan: a node, its type and subtype, and whether its type was in the answer.
ScanResponder responder_of(uint8_t last_byte, DeviceType type, uint8_t subtype, bool metadata_complete = true) {
  ScanResponder responder{};
  responder.src[0] = 0xB6;
  responder.src[1] = 0xBD;
  responder.src[2] = last_byte;
  responder.type = type;
  responder.subtype = subtype;
  responder.metadata_complete = metadata_complete;
  return responder;
}

}  // namespace

TEST(IdentifyUnknownResponders, AsksTheDevicesThatGetABlockAndNoOtherAndFillsOneIdentityForEach) {
  esphome::test_clock::ManualClock clock;
  MockRadio radio;
  PairingPartsRig parts(radio);
  IdentityStep step(parts.engine, parts.node_id);
  ScanState state{};
  state.responders[0] = responder_of(0xFB, DeviceType::ROLLER_SHUTTER, 0);
  state.responders[1] = responder_of(0xFC, DeviceType::ROLLER_SHUTTER, 0);   // the YAML declares it
  state.responders[2] = responder_of(0xFD, DeviceType::INTRUSION_ALARM, 0);  // no platform drives it
  state.responders[3] = responder_of(0xFE, DeviceType::UNKNOWN, 0, /*metadata_complete=*/false);
  state.count = 4;
  IoDevice declared{};
  memcpy(declared.node_id, state.responders[1].src, NODE_ID_SIZE);
  parts.registry.put(node_id_to_string(state.responders[1].src), declared);

  identify_unknown_responders(state, parts.registry, step, [](uint8_t) { return test::TEST_SYSTEM_KEY; });

  ASSERT_EQ(state.identities.size(), 4u);
  std::vector<std::string> asked;
  for (const IoFrame &frame : sent_frames_of(radio, CMD_GET_NAME))
    asked.push_back(node_id_to_string(frame.dst));
  const std::string first = node_id_to_string(state.responders[0].src);
  const std::string last = node_id_to_string(state.responders[3].src);
  EXPECT_EQ(std::count(asked.begin(), asked.end(), first), static_cast<long>(decisions::IDENTITY_MAX_TRIES));
  EXPECT_EQ(std::count(asked.begin(), asked.end(), last), static_cast<long>(decisions::IDENTITY_MAX_TRIES));
  EXPECT_EQ(asked.size(), 2u * decisions::IDENTITY_MAX_TRIES)
      << "the declared device and the unsupported kind are not asked";
}

TEST(IdentifyUnknownResponders, TakesTheKeyOfTheSlotEachResponderAnsweredUnder) {
  esphome::test_clock::ManualClock clock;
  MockRadio radio;
  PairingPartsRig parts(radio);
  IdentityStep step(parts.engine, parts.node_id);
  ScanState state{};
  state.responders[0] = responder_of(0xFB, DeviceType::ROLLER_SHUTTER, 0);
  state.responders[0].key_slot = 2;
  state.count = 1;
  std::vector<uint8_t> slots;

  identify_unknown_responders(state, parts.registry, step, [&slots](uint8_t slot) {
    slots.push_back(slot);
    return test::TEST_SYSTEM_KEY;
  });

  EXPECT_EQ(slots, std::vector<uint8_t>{2});
}
