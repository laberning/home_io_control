/// @file actuator_command_frames_test.cpp
/// @brief The request frame of every command the hub sends to a cover, light, fan, switch or lock, recorded through
/// the public `queue_*` entries and the queue's dispatch.
/// @ingroup hioc_hub
///
/// Each case queues one command, lets the dispatcher run it against a radio that answers as the case says, and
/// compares the bytes on air with the bytes this table holds. The frames are what the hub sends today; the test
/// reaches the hub only through the queue, so it holds across any change in where the command code lives.

#include "hub_core.h"
#include "proto_commands.h"
#include "proto_device_kinds.h"

#include "test_helpers.h"
#include "hub_operations_fixture.h"
#include "stubs/radio_test_common.h"

#include <cstdio>
#include <functional>
#include <string>
#include <vector>

using namespace esphome::home_io_control;
using namespace hub_operations_test;

namespace {

/// The device a case registers as "ABC123" and how it is declared.
struct Declared {
  DeviceType type{DeviceType::ROLLER_SHUTTER};
  uint8_t subtype{0};
  bool low_power{false};
  bool dimmable{false};
  bool inverted{false};
  TravelSpeed speed{TravelSpeed::MOTOR_DEFAULT};
};

/// One command and the frames it puts on air.
struct Case {
  const char *name;
  Declared device;
  std::function<void(TestableComponent &)> queue;  ///< The public queue entry under test.
  int replies;                                     ///< Plain status replies the radio answers with, in order.
  std::vector<std::string> frames;                 ///< The first frames sent, as space-separated hex.
  /// The radio answers the first frame with a reply that says the device kept to its limit; @ref replies follow it.
  bool first_limited{false};
};

/// One frame as lower-case hex bytes separated by spaces.
std::string hex_of(const std::vector<uint8_t> &frame) {
  std::string text;
  for (const uint8_t byte : frame) {
    char buffer[4];
    std::snprintf(buffer, sizeof(buffer), "%02x ", byte);
    text += buffer;
  }
  if (!text.empty())
    text.pop_back();
  return text;
}

void queue_status_reply(MockRadio &radio, const IoFrame &reply) {
  uint8_t raw[64];
  const uint8_t raw_len = serialize(reply, raw, sizeof(raw));
  RadioRxPacket packet{};
  packet.len = raw_len;
  memcpy(packet.data, raw, raw_len);
  packet.freq_hz = FREQ_CH2;
  radio.queue_rx(packet);
}

/// Run @p c on a fresh hub and return what it sent, as hex frames.
std::vector<std::string> frames_sent_by(const Case &c) {
  TestableComponent comp;
  MockRadio radio;
  static const uint8_t node_id[NODE_ID_SIZE] = {0xC0, 0xFF, 0xEE};
  static const uint8_t key[] = {0xD1, 0x74, 0x34, 0x93, 0xFA, 0x94, 0x38, 0x45,
                                0xAC, 0x43, 0x50, 0xEE, 0xFF, 0x34, 0x29, 0x34};
  test::start_hub(comp, radio, node_id, key);
  DeviceConfig config;
  config.type = c.device.type;
  config.subtype = c.device.subtype;
  config.low_power = c.device.low_power;
  config.dimmable = c.device.dimmable;
  config.travel_speed = c.device.speed;
  comp.add_device("ABC123", config);
  IoDevice *dev = comp.get_device("ABC123");
  EXPECT_NE(dev, nullptr);
  if (dev == nullptr)
    return {};
  dev->inverted = c.device.inverted;

  if (c.first_limited)
    queue_status_reply(radio, build_limited_status_response(comp.node_id_));
  for (int i = 0; i < c.replies; i++)
    queue_status_reply(radio, build_status_response(comp.node_id_));
  c.queue(comp);
  comp.process_pending_operation_();

  std::vector<std::string> frames;
  for (const auto &frame : radio.get_sent_data())
    frames.push_back(hex_of(frame));
  return frames;
}

constexpr const char *ID = "ABC123";

const Declared ROLLER{};
const Declared ROLLER_LOW_POWER{.low_power = true};
const Declared ROLLER_FAST{.speed = TravelSpeed::FAST};
const Declared ROLLER_SILENT{.speed = TravelSpeed::SILENT};
const Declared ROLLER_INVERTED{.inverted = true};
const Declared ROLLER_INVERTED_FAST{.inverted = true, .speed = TravelSpeed::FAST};
const Declared BLIND{.type = DeviceType::INTERIOR_VENETIAN_BLIND};
const Declared WINDOW{.type = DeviceType::WINDOW_OPENER};
const Declared RAIN_WINDOW{.type = DeviceType::WINDOW_OPENER, .subtype = 1};
const Declared GARAGE{.type = DeviceType::GARAGE_OPENER};
const Declared GATE{.type = DeviceType::GATE_OPENER};
const Declared LIGHT_BINARY{.type = DeviceType::LIGHT};
const Declared LIGHT_DIMMABLE{.type = DeviceType::LIGHT, .dimmable = true};
const Declared FAN{.type = DeviceType::EXTERIOR_HEATING};
const Declared SWITCH{.type = DeviceType::ON_OFF_SWITCH};
const Declared LOCK{.type = DeviceType::LOCK};

const std::vector<Case> CASES = {
    // === Position ===
    {"position_mains",
     ROLLER,
     [](auto &c) { c.queue_set_device_position(ID, 50); },
     0,
     {"4e 00 ab c1 23 c0 ff ee 00 01 63 64 00 00 00"}},
    {"position_low_power",
     ROLLER_LOW_POWER,
     [](auto &c) { c.queue_set_device_position(ID, 50); },
     0,
     {"4e 20 ab c1 23 c0 ff ee 00 01 63 64 00 00 00"}},
    {"position_with_speed_block",
     ROLLER_FAST,
     [](auto &c) { c.queue_set_device_position(ID, 50); },
     0,
     {"50 00 ab c1 23 c0 ff ee 00 01 63 64 00 80 d8 06 00"}},
    {"position_silent",
     ROLLER_SILENT,
     [](auto &c) { c.queue_set_device_position(ID, 50); },
     0,
     {"50 00 ab c1 23 c0 ff ee 00 01 63 64 00 80 d8 05 00"}},
    {"position_open",
     ROLLER,
     [](auto &c) { c.queue_set_device_position(ID, 0); },
     0,
     {"4e 00 ab c1 23 c0 ff ee 00 01 63 00 00 00 00"}},
    {"position_closed",
     ROLLER,
     [](auto &c) { c.queue_set_device_position(ID, 100); },
     0,
     {"4e 00 ab c1 23 c0 ff ee 00 01 63 c8 00 00 00"}},
    // === Named commands ===
    {"stop",
     ROLLER,
     [](auto &c) { c.queue_device_command(ID, CoverCommand::STOP); },
     0,
     {"4e 00 ab c1 23 c0 ff ee 00 01 63 d2 00 00 00"}},
    {"stop_low_power",
     ROLLER_LOW_POWER,
     [](auto &c) { c.queue_device_command(ID, CoverCommand::STOP); },
     0,
     {"4e 20 ab c1 23 c0 ff ee 00 01 63 d2 00 00 00"}},
    {"stop_silent",
     ROLLER_SILENT,
     [](auto &c) { c.queue_device_command(ID, CoverCommand::STOP); },
     0,
     {"4e 00 ab c1 23 c0 ff ee 00 01 63 d2 00 00 00"}},
    {"favorite",
     ROLLER,
     [](auto &c) { c.queue_device_command(ID, CoverCommand::FAVORITE); },
     0,
     {"4e 00 ab c1 23 c0 ff ee 00 01 63 d8 00 00 00"}},
    {"vent",
     WINDOW,
     [](auto &c) { c.queue_device_command(ID, CoverCommand::VENT); },
     0,
     {"4e 00 ab c1 23 c0 ff ee 00 01 63 d8 03 00 00"}},
    {"partial",
     GARAGE,
     [](auto &c) { c.queue_device_command(ID, CoverCommand::PARTIAL); },
     0,
     {"4e 00 ab c1 23 c0 ff ee 00 01 63 d8 09 00 00"}},
    {"pedestrian",
     GATE,
     [](auto &c) { c.queue_device_command(ID, CoverCommand::PEDESTRIAN); },
     0,
     {"4e 00 ab c1 23 c0 ff ee 00 01 63 d8 07 00 00"}},
    {"force_open_short_form",
     ROLLER,
     [](auto &c) { c.queue_device_command(ID, CoverCommand::FORCE_OPEN); },
     0,
     {"4e 00 ab c1 23 c0 ff ee 00 01 03 00 00 00 00"}},
    {"force_open_with_speed_block",
     ROLLER_FAST,
     [](auto &c) { c.queue_device_command(ID, CoverCommand::FORCE_OPEN); },
     0,
     {"50 00 ab c1 23 c0 ff ee 00 01 03 00 00 80 d8 06 00"}},
    {"force_open_inverted_short_form",
     ROLLER_INVERTED,
     [](auto &c) { c.queue_device_command(ID, CoverCommand::FORCE_OPEN); },
     0,
     {"4e 00 ab c1 23 c0 ff ee 00 01 03 c8 00 00 00"}},
    {"force_open_inverted_with_speed_block",
     ROLLER_INVERTED_FAST,
     [](auto &c) { c.queue_device_command(ID, CoverCommand::FORCE_OPEN); },
     0,
     {"50 00 ab c1 23 c0 ff ee 00 01 03 c8 00 80 d8 06 00"}},
    // === Open in rain: the normal open, then the override when the window kept to its limit ===
    {"open_in_rain_taken_by_the_normal_open",
     RAIN_WINDOW,
     [](auto &c) { c.queue_device_command(ID, CoverCommand::RAIN_OVERRIDE_OPEN); },
     1,
     {"4e 00 ab c1 23 c0 ff ee 00 01 63 00 00 00 00"}},
    {"rain_override_all_frames",
     RAIN_WINDOW,
     [](auto &c) { c.queue_device_command(ID, CoverCommand::RAIN_OVERRIDE_OPEN); },
     2,
     {"4e 00 ab c1 23 c0 ff ee 00 01 63 00 00 00 00", "50 00 ab c1 23 c0 ff ee 00 01 63 d4 00 00 80 03 84",
      "4e 00 ab c1 23 c0 ff ee 00 01 63 64 00 00 00"},
     true},
    {"rain_override_allowance_unanswered",
     RAIN_WINDOW,
     [](auto &c) { c.queue_device_command(ID, CoverCommand::RAIN_OVERRIDE_OPEN); },
     0,
     {"4e 00 ab c1 23 c0 ff ee 00 01 63 00 00 00 00", "50 00 ab c1 23 c0 ff ee 00 01 63 d4 00 00 80 03 84"},
     true},
    // === Automatic position ===
    {"automatic_position",
     ROLLER,
     [](auto &c) { c.queue_set_device_position_automatic(ID, 40); },
     0,
     {"4e 00 ab c1 23 c0 ff ee 00 01 e7 50 00 00 00"}},
    {"automatic_position_with_speed_block",
     ROLLER_FAST,
     [](auto &c) { c.queue_set_device_position_automatic(ID, 40); },
     0,
     {"50 00 ab c1 23 c0 ff ee 00 01 e7 50 00 80 d8 06 00"}},
    {"automatic_position_silent",
     ROLLER_SILENT,
     [](auto &c) { c.queue_set_device_position_automatic(ID, 40); },
     0,
     {"50 00 ab c1 23 c0 ff ee 00 01 e7 50 00 80 d8 05 00"}},
    // === Favourite position ===
    {"favorite_store",
     ROLLER,
     [](auto &c) { c.queue_set_favorite_position(ID, 30); },
     0,
     {"50 00 ab c1 23 c0 ff ee 0a 01 63 d8 00 3c 00 00 00"}},
    {"favorite_clear",
     ROLLER,
     [](auto &c) { c.queue_clear_favorite_position(ID); },
     0,
     {"50 00 ab c1 23 c0 ff ee 0a 01 63 d8 00 d1 00 00 00"}},
    // === Tilt ===
    {"tilt",
     BLIND,
     [](auto &c) { c.queue_set_device_tilt(ID, 60); },
     0,
     {"50 00 ab c1 23 c0 ff ee 00 01 63 d4 00 20 50 00 00"}},
    {"position_and_tilt",
     BLIND,
     [](auto &c) { c.queue_set_device_position_and_tilt(ID, 20, 60); },
     0,
     {"50 00 ab c1 23 c0 ff ee 00 01 63 28 00 20 50 00 00"}},
    // === Lights, fans, switches, locks ===
    {"light_on",
     LIGHT_BINARY,
     [](auto &c) { c.queue_set_light_state(ID, true); },
     0,
     {"4e 00 ab c1 23 c0 ff ee 00 01 63 00 00 00 00"}},
    {"light_off",
     LIGHT_BINARY,
     [](auto &c) { c.queue_set_light_state(ID, false); },
     0,
     {"4e 00 ab c1 23 c0 ff ee 00 01 63 c8 00 00 00"}},
    {"light_dimmed",
     LIGHT_DIMMABLE,
     [](auto &c) { c.queue_set_light_position(ID, 35); },
     0,
     {"4e 00 ab c1 23 c0 ff ee 00 01 63 46 00 00 00"}},
    {"fan_level",
     FAN,
     [](auto &c) { c.queue_set_fan_position(ID, 0); },
     0,
     {"4e 00 ab c1 23 c0 ff ee 00 01 63 00 00 00 00"}},
    {"switch_on",
     SWITCH,
     [](auto &c) { c.queue_set_switch_state(ID, true); },
     0,
     {"4e 00 ab c1 23 c0 ff ee 00 01 63 00 00 00 00"}},
    {"switch_off",
     SWITCH,
     [](auto &c) { c.queue_set_switch_state(ID, false); },
     0,
     {"4e 00 ab c1 23 c0 ff ee 00 01 63 c8 00 00 00"}},
    {"lock_locked",
     LOCK,
     [](auto &c) { c.queue_set_lock_state(ID, true); },
     0,
     {"4e 00 ab c1 23 c0 ff ee 00 01 63 c8 00 00 00"}},
    {"lock_unlocked",
     LOCK,
     [](auto &c) { c.queue_set_lock_state(ID, false); },
     0,
     {"4e 00 ab c1 23 c0 ff ee 00 01 63 00 00 00 00"}},
    // === Reads ===
    {"status_read",
     ROLLER,
     [](auto &c) { c.queue_request_device_status(ID); },
     0,
     {"4b 00 ab c1 23 c0 ff ee 03 03 00 00"}},
    {"status_read_with_tilt",
     BLIND,
     [](auto &c) { c.queue_request_device_status(ID); },
     0,
     {"4c 00 ab c1 23 c0 ff ee 03 03 20 01 00"}},
    {"name_read", ROLLER, [](auto &c) { c.queue_request_device_name(ID); }, 0, {"48 00 ab c1 23 c0 ff ee 50"}},
};

}  // namespace

TEST(ActuatorCommandFrames, EveryCommandPutsItsRecordedFramesOnAir) {
  for (const Case &c : CASES) {
    SCOPED_TRACE(c.name);
    const std::vector<std::string> sent = frames_sent_by(c);
    if (sent.size() < c.frames.size()) {
      ADD_FAILURE() << "sent " << sent.size() << " frames, expected at least " << c.frames.size();
      continue;
    }
    for (size_t i = 0; i < c.frames.size(); i++)
      EXPECT_EQ(sent[i], c.frames[i]) << "frame " << i;
  }
}
