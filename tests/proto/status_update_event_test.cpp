/// @file status_update_event_test.cpp
/// @brief decode_status_update_event() and decisions::is_device_event_report() on the edges of the
/// well-formed test; the corpus side lives in corpus_status_update_event_test.cpp.

#include "decisions_exchange.h"
#include "proto_codecs.h"
#include "proto_constants.h"
#include "proto_frame.h"

#include "status_update_frames.h"

#include <gtest/gtest.h>

#include <vector>

using namespace esphome::home_io_control;

using test::frame_with;

TEST(StatusUpdateEvent, DecodesTheHeaderOfAWellFormedReport) {
  const IoFrame f = frame_with(CMD_STATUS_UPDATE, {0x05, 0x60, 0x20, 0x05, 0x02, 0x06, 0x2A});
  StatusUpdateEvent event;
  ASSERT_TRUE(decode_status_update_event(f, event));
  EXPECT_EQ(event.event_id, EVENT_LOCAL_SENSOR);
  EXPECT_EQ(event.data_offset, STATUS_UPDATE_EVENT_DATA_OFFSET);
  EXPECT_EQ(event.data_len, 2);
  EXPECT_TRUE(decisions::is_device_event_report(f));
}

TEST(StatusUpdateEvent, AcceptsAnEmptyEventBody) {
  const IoFrame f = frame_with(CMD_STATUS_UPDATE, {0x05, 0x60, 0x20, 0x01, 0x00});
  StatusUpdateEvent event;
  ASSERT_TRUE(decode_status_update_event(f, event));
  EXPECT_EQ(event.event_id, EVENT_BATTERY_LEVEL_CHANGE);
  EXPECT_EQ(event.data_len, 0);
}

TEST(StatusUpdateEvent, RejectsALengthByteThatDoesNotMatchTheFrame) {
  // One byte short and one byte long: neither is well formed, so both keep the position path.
  for (const uint8_t length : {uint8_t{0x01}, uint8_t{0x03}}) {
    SCOPED_TRACE(static_cast<int>(length));
    const IoFrame f = frame_with(CMD_STATUS_UPDATE, {0x05, 0x60, 0x20, 0x05, length, 0x06, 0x2A});
    StatusUpdateEvent event;
    EXPECT_FALSE(decode_status_update_event(f, event));
    EXPECT_FALSE(decisions::is_device_event_report(f));
  }
}

TEST(StatusUpdateEvent, RejectsAPayloadShorterThanTheHeader) {
  const IoFrame f = frame_with(CMD_STATUS_UPDATE, {0x05, 0x60, 0x20, 0x05});
  StatusUpdateEvent event;
  EXPECT_FALSE(decode_status_update_event(f, event));
}

TEST(StatusUpdateEvent, RejectsAnyOtherCommand) {
  const IoFrame f = frame_with(CMD_PRIVATE_RESP, {0x05, 0x60, 0x20, 0x05, 0x00});
  StatusUpdateEvent event;
  EXPECT_FALSE(decode_status_update_event(f, event));
  EXPECT_FALSE(decisions::is_device_event_report(f));
}
