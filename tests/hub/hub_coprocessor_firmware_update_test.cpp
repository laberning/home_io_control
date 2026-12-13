/// @file
/// @brief The hub's co-processor update: the button's two presses reach the radio, and the result leaves through
///        HubEvents.

#include <gtest/gtest.h>

#include "hub_core.h"
#include "hub_event_fields.h"
#include "recording_event_listener.h"
#include "stubs/radio_test_common.h"
#include "test_helpers.h"

using namespace esphome::home_io_control;
using test::TestableHubComponent;

namespace {

/// A radio that can be updated and says how the update went.
class UpdatableMockRadio : public MockRadio {
 public:
  [[nodiscard]] RadioFirmwareInfo firmware_info() const override {
    RadioFirmwareInfo info;
    info.updatable = true;
    std::snprintf(info.version, sizeof(info.version), "%s", version);
    return info;
  }
  FirmwareUpdateResult update_firmware(const uint8_t *, size_t) override {
    updates++;
    if (result.done())
      version = "0.0.2";
    return result;
  }
  FirmwareUpdateResult result{FirmwareUpdateStatus::DONE};
  const char *version{"0.0.1"};
  int updates{0};
};

}  // namespace

TEST(HubCoprocessorFirmwareUpdate, TwoPressesUpdateAndTheResultIsAnActionResult) {
  UpdatableMockRadio radio;
  TestableHubComponent hub;
  hub.radio_ = &radio;
  test::RecordingEventListener listener;
  hub.add_event_listener(listener);

  hub.trigger_coprocessor_firmware_update();
  EXPECT_EQ(radio.updates, 0) << "the first press only arms";
  hub.trigger_coprocessor_firmware_update();

  EXPECT_EQ(radio.updates, 1);
  ASSERT_EQ(listener.count(HubEventKind::ACTION_RESULT), 1u);
  const HubEventFields &fields = listener.received.back().fields;
  EXPECT_EQ(fields.at(detail::EVENT_FIELD_ACTION), "update_coprocessor_firmware");
  EXPECT_EQ(fields.at(detail::EVENT_FIELD_SUCCESS), "true");
  EXPECT_EQ(fields.at(detail::EVENT_FIELD_MESSAGE), "the co-processor now runs 0.0.2")
      << "the version the co-processor states";
  hub.radio_ = nullptr;  // the stack radio goes away first
}

TEST(HubCoprocessorFirmwareUpdate, AFailedUpdateIsAFailedActionResultThatNamesTheCause) {
  UpdatableMockRadio radio;
  radio.result.status = FirmwareUpdateStatus::VERIFY_FAILED;
  TestableHubComponent hub;
  hub.radio_ = &radio;
  test::RecordingEventListener listener;
  hub.add_event_listener(listener);

  hub.trigger_coprocessor_firmware_update();
  hub.trigger_coprocessor_firmware_update();

  ASSERT_EQ(listener.count(HubEventKind::ACTION_RESULT), 1u);
  const HubEventFields &fields = listener.received.back().fields;
  EXPECT_EQ(fields.at(detail::EVENT_FIELD_SUCCESS), "false");
  EXPECT_EQ(fields.at(detail::EVENT_FIELD_MESSAGE), firmware_update_status_name(FirmwareUpdateStatus::VERIFY_FAILED));
  hub.radio_ = nullptr;
}
