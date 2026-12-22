/// @file hub_product_check_test.cpp
/// @brief The product number check of a declared device after boot (ADR 0167): which devices are asked, that it runs
///        once per boot through the operation queue, and what each answer says about the declared model.

#include "decisions_identity.h"
#include "hub_core.h"
#include "proto_commands.h"

#include "corpus_generated.h"
#include "corpus_test_helpers.h"
#include "log_capture.h"
#include "test_helpers.h"
#include "stubs/radio_test_common.h"
#include "hub_rig.h"

#include <algorithm>
#include <cstring>
#include <string>

using namespace esphome::home_io_control;

namespace {

constexpr const char *DEVICE_ID = "ABC123";
constexpr uint8_t DEVICE_NODE_ID[3] = {0xAB, 0xC1, 0x23};

/// One hub with a declared awning "ABC123" (type 3, subtype 0), a mock radio and a manual clock.
class ProductCheckHub : public ::testing::Test {
 protected:
  void SetUp() override {
    comp.node_id_[0] = 0xC0;
    comp.node_id_[1] = 0xFF;
    comp.node_id_[2] = 0xEE;
    static const uint8_t key[] = {0xD1, 0x74, 0x34, 0x93, 0xFA, 0x94, 0x38, 0x45,
                                  0xAC, 0x43, 0x50, 0xEE, 0xFF, 0x34, 0x29, 0x34};
    std::memcpy(comp.system_key_, key, AES_KEY_SIZE);
    comp.initialized_ = true;
    comp.radio_ = &radio;
  }

  void declare(const std::string &id, DeviceType type, uint8_t subtype, DeviceModel model = DeviceModel::NONE) {
    DeviceConfig cfg;
    cfg.type = type;
    cfg.subtype = subtype;
    cfg.model = model;
    comp.add_device(id, cfg);
    ASSERT_NE(comp.get_device(id), nullptr);
  }

  void answer(uint8_t cmd, const std::vector<uint8_t> &payload) {
    radio.queue_rx(test::make_rx_packet(test::make_device_reply(comp.node_id_, cmd, payload, DEVICE_NODE_ID)));
  }
  void answer_rs100_number() {
    const IoFrame captured = corpus_test::frame_of(corpus::somfy_rs100_probe_get_info1_sx1262_frame0_bytes);
    answer(CMD_GET_INFO1_RESP, std::vector<uint8_t>(captured.data, captured.data + captured.data_len));
  }

  /// The status report that queues the check, then the queue run as the main loop does.
  void report_status_and_run() {
    comp.note_status_reported_(DEVICE_ID);
    ASSERT_FALSE(comp.op_queue_.empty());
    ASSERT_EQ(comp.op_queue_.front().type, PendingOperationType::REQUEST_PRODUCT_CHECK);
    comp.process_pending_operation_();
  }

  static bool logged(const test::LogCapture &log, const std::string &fragment) {
    return std::ranges::any_of(log.lines(),
                               [&](const auto &line) { return line.text.find(fragment) != std::string::npos; });
  }

  IoDevice &device() { return *comp.get_device(DEVICE_ID); }

  esphome::test_clock::ManualClock clock;
  test::TestableHub comp;
  MockRadio radio;
};

}  // namespace

TEST_F(ProductCheckHub, AnAwningThatDeclaresNoModelIsToldWhatItsNumberSuggests) {
  declare(DEVICE_ID, DeviceType::VERTICAL_EXTERIOR_AWNING, 0);
  answer_rs100_number();
  test::LogCapture log(/*with_text=*/true);

  report_status_and_run();

  EXPECT_TRUE(device().product_checked);
  EXPECT_TRUE(logged(log, "its YAML can say io_model: rs100_solar"));
  EXPECT_EQ(log.count('W'), 0u);
  EXPECT_EQ(radio.get_sent_data().size(), 1u) << "one request: the number";
}

TEST_F(ProductCheckHub, ADeclaredModelThatFitsTheNumberSaysNothing) {
  declare(DEVICE_ID, DeviceType::VERTICAL_EXTERIOR_AWNING, 0, DeviceModel::RS100_SOLAR);
  answer_rs100_number();
  test::LogCapture log(/*with_text=*/true);

  report_status_and_run();

  EXPECT_TRUE(device().product_checked);
  EXPECT_FALSE(logged(log, "io_model:"));
  EXPECT_EQ(log.count('W'), 0u);
}

TEST_F(ProductCheckHub, AnotherDeclaredModelIsWarnedAboutOnPositiveEvidence) {
  declare(DEVICE_ID, DeviceType::VERTICAL_EXTERIOR_AWNING, 0);
  device().model = DeviceModel::TOWEL_DRYER;  // a model the awning kind does not offer: only the comparison matters
  answer_rs100_number();
  test::LogCapture log(/*with_text=*/true);

  report_status_and_run();

  EXPECT_EQ(log.count('W'), 1u);
  EXPECT_TRUE(logged(log, "answered the product number of the model rs100_solar"));
}

TEST_F(ProductCheckHub, AWaterHeaterThatDeclaresNoModelAndAnswersTheNumberOfASplitIsToldItsModel) {
  declare(DEVICE_ID, DeviceType::DOMESTIC_HOT_WATER, 0);
  answer(CMD_GET_INFO1_RESP, {'F', '7', '2', '2', '8', '0', '1', ' ', ' ', ' ', 0x03, 0x00, 0xFF, 0xFF});
  test::LogCapture log(/*with_text=*/true);

  report_status_and_run();

  EXPECT_TRUE(device().product_checked);
  EXPECT_TRUE(logged(log, "its YAML can say io_model: calypso_split"));
  EXPECT_EQ(log.count('W'), 0u);
}

TEST_F(ProductCheckHub, ASplitDeclaredOnTheNumberOfThePlainCalypsoIsWarnedAbout) {
  declare(DEVICE_ID, DeviceType::DOMESTIC_HOT_WATER, 0, DeviceModel::CALYPSO_SPLIT);
  answer(CMD_GET_INFO1_RESP, {'E', '7', '2', '2', '8', '0', '3', ' ', ' ', ' ', 0x03, 0x00, 0xFF, 0xFF});
  test::LogCapture log(/*with_text=*/true);

  report_status_and_run();

  EXPECT_EQ(log.count('W'), 1u);
  EXPECT_TRUE(logged(log, "plain product: its entry should declare no io_model"));
}

TEST_F(ProductCheckHub, AWaterHeaterWithoutModelThatAnswersTheNumberOfThePlainCalypsoSaysNothing) {
  declare(DEVICE_ID, DeviceType::DOMESTIC_HOT_WATER, 0);
  answer(CMD_GET_INFO1_RESP, {'E', '7', '2', '2', '8', '0', '3', ' ', ' ', ' ', 0x03, 0x00, 0xFF, 0xFF});
  test::LogCapture log(/*with_text=*/true);

  report_status_and_run();

  EXPECT_TRUE(device().product_checked);
  EXPECT_EQ(log.count('W'), 0u);
  EXPECT_FALSE(logged(log, "io_model:"));
  EXPECT_FALSE(logged(log, "Please report it"));
}

TEST_F(ProductCheckHub, TheNumberOfThePlainCalypsoRaisesTheLeastTotalOfItsHeatingSlotsTo12Hours) {
  declare(DEVICE_ID, DeviceType::DOMESTIC_HOT_WATER, 0);
  EXPECT_EQ(device().product_slots_total_min_h, 0U) << "before the answer";
  answer(CMD_GET_INFO1_RESP, {'E', '7', '2', '2', '8', '0', '3', ' ', ' ', ' ', 0x03, 0x00, 0xFF, 0xFF});

  report_status_and_run();

  EXPECT_EQ(device().product_slots_total_min_h, 12U);
}

TEST_F(ProductCheckHub, ANumberWhoseRowNamesNoMinimumLeavesTheGeneralSlotLimit) {
  declare(DEVICE_ID, DeviceType::DOMESTIC_HOT_WATER, 0);
  answer(CMD_GET_INFO1_RESP, {'F', '7', '2', '2', '8', '0', '1', ' ', ' ', ' ', 0x03, 0x00, 0xFF, 0xFF});
  report_status_and_run();
  EXPECT_TRUE(device().product_checked);
  EXPECT_EQ(device().product_slots_total_min_h, 0U) << "the Split's row names no minimum";
}

TEST_F(ProductCheckHub, AHeaterThatDoesNotAnswerTheNumberKeepsTheGeneralSlotLimit) {
  declare(DEVICE_ID, DeviceType::DOMESTIC_HOT_WATER, 0);

  report_status_and_run();  // the radio has nothing to answer

  EXPECT_FALSE(device().product_checked);
  EXPECT_EQ(device().product_slots_total_min_h, 0U);
}

TEST_F(ProductCheckHub, AnEmptyNumberIsAnAnswerAndSaysNothing) {
  declare(DEVICE_ID, DeviceType::VERTICAL_EXTERIOR_AWNING, 0, DeviceModel::RS100_SOLAR);
  const IoFrame zeros = corpus_test::frame_of(corpus::velux_window_probe_metadata_replies_frame0_bytes);
  answer(CMD_GET_INFO1_RESP, std::vector<uint8_t>(zeros.data, zeros.data + zeros.data_len));
  test::LogCapture log(/*with_text=*/true);

  report_status_and_run();

  EXPECT_TRUE(device().product_checked);
  EXPECT_EQ(log.count('W'), 0u);
  EXPECT_FALSE(logged(log, "Please report it"));
}

TEST_F(ProductCheckHub, ANumberWithoutARowIsLoggedForReportingAndNeverWarnedAbout) {
  declare(DEVICE_ID, DeviceType::VERTICAL_EXTERIOR_AWNING, 0, DeviceModel::RS100_SOLAR);
  answer(CMD_GET_INFO1_RESP, {'9', '9', '9', '9', '9', '9', '9', 'X'});
  test::LogCapture log(/*with_text=*/true);

  report_status_and_run();

  EXPECT_TRUE(device().product_checked);
  EXPECT_EQ(log.count('W'), 0u);
  EXPECT_TRUE(logged(log, "which this hub does not know. Please report it"));
}

TEST_F(ProductCheckHub, ASilentDeviceIsAskedAgainOnItsNextStatusUpToTheRunLimitAndNeverWarnedAbout) {
  declare(DEVICE_ID, DeviceType::VERTICAL_EXTERIOR_AWNING, 0, DeviceModel::RS100_SOLAR);
  test::LogCapture log(/*with_text=*/true);

  for (uint8_t run = 1; run <= decisions::IDENTITY_CHECK_MAX_RUNS; run++) {
    report_status_and_run();
    EXPECT_FALSE(device().product_checked);
    EXPECT_EQ(device().product_check_runs, run);
  }
  const size_t sent = radio.get_sent_data().size();
  EXPECT_EQ(sent, static_cast<size_t>(decisions::IDENTITY_CHECK_MAX_RUNS) * decisions::IDENTITY_MAX_TRIES);

  comp.note_status_reported_(DEVICE_ID);
  EXPECT_TRUE(comp.op_queue_.empty()) << "the runs of this boot are used up";
  EXPECT_EQ(log.count('W'), 0u);
}

TEST_F(ProductCheckHub, ACheckedDeviceIsNotAskedAgainThisBoot) {
  declare(DEVICE_ID, DeviceType::VERTICAL_EXTERIOR_AWNING, 0);
  answer_rs100_number();
  report_status_and_run();

  comp.note_status_reported_(DEVICE_ID);

  EXPECT_TRUE(comp.op_queue_.empty());
}

TEST_F(ProductCheckHub, TwoStatusReportsQueueOneCheck) {
  declare(DEVICE_ID, DeviceType::VERTICAL_EXTERIOR_AWNING, 0);

  comp.note_status_reported_(DEVICE_ID);
  comp.note_status_reported_(DEVICE_ID);

  EXPECT_EQ(comp.op_queue_.size(), 1u);
}

TEST_F(ProductCheckHub, NoOtherKindIsAskedAfterBoot) {
  declare("ABC124", DeviceType::ELECTRICAL_HEATER, 1);
  declare("ABC125", DeviceType::ROLLER_SHUTTER, 0);

  comp.note_status_reported_("ABC124");
  comp.note_status_reported_("ABC125");

  EXPECT_TRUE(comp.op_queue_.empty()) << "a heater and a shutter send no extra frame";
  EXPECT_TRUE(radio.get_sent_data().empty());
}

TEST(IdentityDecisions, OnlyAModelThatDiffersFromTheDeclaredOneIsWorthAWarning) {
  using decisions::classify_declared_model;
  using decisions::DeclaredModelHint;
  EXPECT_EQ(classify_declared_model(DeviceModel::NONE, DeviceModel::RS100_SOLAR), DeclaredModelHint::SUGGEST);
  EXPECT_EQ(classify_declared_model(DeviceModel::TOWEL_DRYER, DeviceModel::RS100_SOLAR), DeclaredModelHint::DIFFERS);
  EXPECT_EQ(classify_declared_model(DeviceModel::RS100_SOLAR, DeviceModel::RS100_SOLAR), DeclaredModelHint::NONE);
  EXPECT_EQ(classify_declared_model(DeviceModel::RS100_SOLAR, std::nullopt), DeclaredModelHint::NONE)
      << "silence, an empty number and an unknown one question nothing";
  EXPECT_EQ(classify_declared_model(DeviceModel::NONE, DeviceModel::NONE), DeclaredModelHint::NONE);
  EXPECT_EQ(classify_declared_model(DeviceModel::NONE, std::nullopt), DeclaredModelHint::NONE);
  EXPECT_EQ(classify_declared_model(DeviceModel::CALYPSO_SPLIT, DeviceModel::NONE), DeclaredModelHint::DIFFERS)
      << "a row of the plain product questions a declared model";
  EXPECT_EQ(classify_declared_model(DeviceModel::CALYPSO_SPLIT, std::nullopt), DeclaredModelHint::NONE);
}
