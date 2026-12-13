/// @file
/// @brief CoprocessorFirmwareUpdateController: the verdict and its text, the two-press confirmation, the refusal while
///        radio work runs, and how an update's end is reported.

#include <cstdio>
#include <string>
#include <vector>

#include <gtest/gtest.h>

#include "coprocessor_firmware_update_controller.h"
#include "stubs/radio_test_common.h"

using namespace esphome::home_io_control;

namespace {

/// A radio that answers the firmware questions from a script.
class UpdatableRadio : public MockRadio {
 public:
  [[nodiscard]] RadioFirmwareInfo firmware_info() const override { return info; }
  FirmwareUpdateResult update_firmware(const uint8_t *, size_t) override {
    updates++;
    if (on_update)
      on_update();
    return result;
  }
  RadioFirmwareInfo info{};
  FirmwareUpdateResult result{};
  int updates{0};
  std::function<void()> on_update;  ///< Runs inside update_firmware(), to see the hub's state there.
};

struct Rig {
  UpdatableRadio radio;
  std::vector<uint8_t> image{'B', 'R', 'I', 'M'};  // the controller passes the image on and never reads it
  bool work_running{false};
  bool timeout_armed{false};
  std::function<void()> expire;
  int busy_depth_during_update{-1};
  int busy_depth{0};
  std::vector<std::pair<bool, std::string>> reports;
  CoprocessorFirmwareUpdateController controller;

  Rig() : controller(make_hub(), image.data(), image.size(), "2.0.0") {
    radio.on_update = [this] { busy_depth_during_update = busy_depth; };
    set_version("1.0.0");
    radio.info.updatable = true;
    radio.result.status = FirmwareUpdateStatus::DONE;
  }
  void set_version(const char *v) { std::snprintf(radio.info.version, sizeof(radio.info.version), "%s", v); }
  CoprocessorFirmwareUpdateHub make_hub() {
    CoprocessorFirmwareUpdateHub hub;
    hub.radio = [this] { return &radio; };
    hub.radio_work_running = [this] { return work_running; };
    hub.with_busy = [this](const std::function<void()> &work) {
      busy_depth++;
      work();
      busy_depth--;
    };
    hub.arm_timeout = [this](uint32_t, std::function<void()> cb) {
      timeout_armed = true;
      expire = std::move(cb);
    };
    hub.report = [this](bool ok, const std::string &m) { reports.emplace_back(ok, m); };
    return hub;
  }
};

}  // namespace

TEST(CoprocessorFirmwareUpdateController, ShowsWhetherTheCoprocessorRunsTheCarriedVersion) {
  Rig rig;
  EXPECT_EQ(rig.controller.verdict(), CoprocessorFirmwareUpdateController::Verdict::DIFFERS);
  EXPECT_NE(rig.controller.status_text().find("1.0.0 (update to 2.0.0 available)"), std::string::npos);
  rig.set_version("2.0.0");
  EXPECT_EQ(rig.controller.verdict(), CoprocessorFirmwareUpdateController::Verdict::UP_TO_DATE);
}

TEST(CoprocessorFirmwareUpdateController, NamesACoprocessorWithoutFirmwareAndOneWhoseVersionIsRefused) {
  Rig rig;
  rig.radio.info.in_loader = true;
  rig.radio.info.firmware_valid = false;
  EXPECT_EQ(rig.controller.verdict(), CoprocessorFirmwareUpdateController::Verdict::NO_FIRMWARE);
  rig.radio.info = {};
  rig.radio.info.updatable = true;
  rig.radio.info.version_refused = true;
  EXPECT_EQ(rig.controller.verdict(), CoprocessorFirmwareUpdateController::Verdict::VERSION_REFUSED);
}

TEST(CoprocessorFirmwareUpdateController, ACoprocessorWithoutALoaderIsNotUpdatedAndSaysWhy) {
  Rig rig;
  rig.radio.info.updatable = false;
  EXPECT_EQ(rig.controller.verdict(), CoprocessorFirmwareUpdateController::Verdict::NOT_UPDATABLE);
  EXPECT_NE(rig.controller.status_text().find("USB"), std::string::npos);
  rig.controller.press();
  EXPECT_FALSE(rig.controller.armed());
}

TEST(CoprocessorFirmwareUpdateController, TheFirstPressOnlyArmsAndTheSecondUpdates) {
  Rig rig;
  rig.controller.press();
  EXPECT_TRUE(rig.controller.armed());
  EXPECT_EQ(rig.radio.updates, 0);
  rig.controller.press();
  EXPECT_EQ(rig.radio.updates, 1);
  EXPECT_FALSE(rig.controller.armed());
  ASSERT_EQ(rig.reports.size(), 1u);
  EXPECT_TRUE(rig.reports[0].first);
}

TEST(CoprocessorFirmwareUpdateController, TheWindowExpiresWithoutASecondPress) {
  Rig rig;
  rig.controller.press();
  rig.expire();
  EXPECT_FALSE(rig.controller.armed());
  rig.controller.press();  // a new first press, not a second
  EXPECT_EQ(rig.radio.updates, 0);
}

TEST(CoprocessorFirmwareUpdateController, AStaleTimeoutDoesNotCloseANewWindow) {
  Rig rig;
  rig.controller.press();
  auto stale = rig.expire;
  rig.controller.press();  // second press: updates
  rig.controller.press();  // a fresh window
  stale();
  EXPECT_TRUE(rig.controller.armed());
}

TEST(CoprocessorFirmwareUpdateController, APressWhileRadioWorkRunsIsIgnored) {
  Rig rig;
  rig.work_running = true;
  rig.controller.press();
  EXPECT_FALSE(rig.controller.armed());
  EXPECT_EQ(rig.radio.updates, 0);
}

TEST(CoprocessorFirmwareUpdateController, TheUpdateRunsUnderTheBusyStateAndAFailureIsReported) {
  Rig rig;
  rig.radio.result.status = FirmwareUpdateStatus::VERIFY_FAILED;
  rig.controller.press();
  rig.controller.press();
  ASSERT_EQ(rig.reports.size(), 1u);
  EXPECT_FALSE(rig.reports[0].first);
  EXPECT_EQ(rig.reports[0].second, firmware_update_status_name(FirmwareUpdateStatus::VERIFY_FAILED));
  EXPECT_EQ(rig.busy_depth_during_update, 1) << "the update runs with the hub's busy state held";
  EXPECT_EQ(rig.busy_depth, 0);
}

TEST(CoprocessorFirmwareUpdateController, WithoutACarriedImageNothingIsArmed) {
  UpdatableRadio radio;
  radio.info.updatable = true;
  CoprocessorFirmwareUpdateHub hub;
  hub.radio = [&] { return &radio; };
  hub.arm_timeout = [](uint32_t, std::function<void()>) {};
  CoprocessorFirmwareUpdateController controller(hub, nullptr, 0, nullptr);
  controller.press();
  EXPECT_FALSE(controller.armed());
}
