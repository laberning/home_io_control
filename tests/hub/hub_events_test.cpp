/// @file hub_events_test.cpp
/// @brief HubEvents (the hub's one exit) and the field maps of the two events it carries.
///
/// The exit delivers each kind to every listener that wants it and to no other; the maps are what the Home
/// Assistant link and any later listener see, so their field names and optional fields are pinned here.

#include "hub_event_fields.h"
#include "hub_events.h"
#include "proto_codecs.h"
#include "proto_constants.h"

#include "recording_event_listener.h"

#include <gtest/gtest.h>

using namespace esphome::home_io_control;
using test::RecordingEventListener;

TEST(HubEvents, EachKindHasItsHomeAssistantEventName) {
  EXPECT_STREQ(hub_event_name(HubEventKind::ACTION_RESULT), "esphome.home_io_control_action_result");
  EXPECT_STREQ(hub_event_name(HubEventKind::SENDER_EVENT), "esphome.home_io_control_sender_event");
}

TEST(HubEvents, EachKindReachesTheListenerWithItsFields) {
  HubEvents events;
  RecordingEventListener listener;
  events.add_listener(listener);

  events.emit(HubEventKind::ACTION_RESULT, {{"action", "rename_device"}});
  events.emit(HubEventKind::SENDER_EVENT, {{"remote_id", "ABC123"}});

  ASSERT_EQ(listener.received.size(), 2u);
  EXPECT_EQ(listener.received[0].kind, HubEventKind::ACTION_RESULT);
  EXPECT_EQ(listener.received[0].fields.at("action"), "rename_device");
  EXPECT_EQ(listener.received[1].kind, HubEventKind::SENDER_EVENT);
  EXPECT_EQ(listener.received[1].fields.at("remote_id"), "ABC123");
}

TEST(HubEvents, EveryWantingListenerReceivesTheEventAndOthersDoNot) {
  HubEvents events;
  RecordingEventListener first;
  RecordingEventListener second;
  RecordingEventListener deaf;
  deaf.accepting = false;
  events.add_listener(first);
  events.add_listener(deaf);
  events.add_listener(second);

  events.emit(HubEventKind::ACTION_RESULT, {{"success", "true"}});

  EXPECT_EQ(first.received.size(), 1u);
  EXPECT_EQ(second.received.size(), 1u);
  EXPECT_TRUE(deaf.received.empty());
}

TEST(HubEvents, WantedIsFalseWithoutListenersAndWhileNoneWantsTheKind) {
  HubEvents events;
  EXPECT_FALSE(events.wanted(HubEventKind::ACTION_RESULT));

  RecordingEventListener listener;
  listener.accepting = false;
  events.add_listener(listener);
  EXPECT_FALSE(events.wanted(HubEventKind::SENDER_EVENT));

  listener.accepting = true;
  EXPECT_TRUE(events.wanted(HubEventKind::SENDER_EVENT));
}

// === The action-result field map ===

TEST(HubEventFields, ActionResultCarriesTheFiveBaseFieldsAndNoOptionalOnes) {
  ManagementActionResult result = make_management_result("identify_device", "ABC123");
  result.success = true;
  result.message = "identify acknowledged by device";

  const auto data = detail::build_action_result_data(result);

  EXPECT_EQ(data.size(), 5u);
  EXPECT_EQ(data.at("action"), "identify_device");
  EXPECT_EQ(data.at("device_id"), "ABC123");
  EXPECT_EQ(data.at("success"), "true");
  EXPECT_EQ(data.at("verified"), "false");
  EXPECT_EQ(data.at("message"), "identify acknowledged by device");
}

TEST(HubEventFields, ActionResultCarriesTheRenameNamesAndTheResultCode) {
  ManagementActionResult result = make_management_result("rename_device", "ABC123");
  result.requested_name = "Patio";
  result.applied_name = "Patio";
  result.has_result_code = true;
  result.result_code = 0x02;

  const auto data = detail::build_action_result_data(result);

  EXPECT_EQ(data.at("requested_name"), "Patio");
  EXPECT_EQ(data.at("applied_name"), "Patio");
  EXPECT_EQ(data.at("result_code"), "02");
  EXPECT_EQ(data.at("result_code_name"), command_result_name(0x02));
}

TEST(HubEventFields, ActionResultCarriesAProbeAndItsReply) {
  ManagementActionResult result = make_management_result("probe_device", "ABC123");
  result.probe_name = "private_fn";
  result.probe_index = "0x06";
  result.has_response_cmd = true;
  result.response_cmd = 0x04;
  result.response_hex = "AABB";

  const auto data = detail::build_action_result_data(result);

  EXPECT_EQ(data.at("probe"), "private_fn");
  EXPECT_EQ(data.at("index"), "0x06");
  EXPECT_EQ(data.at("response_cmd"), "04");
  EXPECT_EQ(data.at("response_cmd_name"), command_name(0x04));
  EXPECT_EQ(data.at("response_hex"), "AABB");
}

TEST(HubEventFields, ActionResultLeavesOutTheIndexOfAProbeWithoutOne) {
  ManagementActionResult result = make_management_result("probe_sweep", "ABC123");
  result.probe_name = "status_mp_fp";

  const auto data = detail::build_action_result_data(result);

  EXPECT_EQ(data.at("probe"), "status_mp_fp");
  EXPECT_EQ(data.count("index"), 0u) << "an absent key means no index applies";
}

TEST(HubEventFields, ActionResultNeverCarriesTheLogOnlyMessage) {
  ManagementActionResult result = make_management_result("scan_paired_devices", "");
  result.message = "report without keys";
  result.log_message = "report with a key";

  const auto data = detail::build_action_result_data(result);

  EXPECT_EQ(data.at("message"), "report without keys");
  for (const auto &entry : data)
    EXPECT_EQ(entry.second.find("with a key"), std::string::npos) << entry.first;
}
