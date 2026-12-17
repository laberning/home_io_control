/// @file hub_dhw_test.cpp
/// @brief The hub's water heater path: the poll (status read plus family-0x00 registers), the status reply's
/// target with no cover side effects, and the target, mode, boost and away writes. Replies are shaped on the Atlantic
/// Calypso Connecte's (issue #198, corpus atlantic_calypso_*).

#include "corpus_generated.h"
#include "device_yaml_snippet.h"
#include "hub_core.h"
#include "decisions_status.h"
#include "hub_internal.h"
#include "proto_commands.h"
#include "device_dhw.h"
#include "proto_frame.h"
#include "proto_private_registers.h"
#include "status_poll_policy.h"

#include "heater_controller_helpers.h"
#include "log_capture.h"
#include "test_helpers.h"
#include "water_heater_values.h"
#include "reading_store.h"
#include "stubs/radio_test_common.h"
#include "hub_rig.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <string>
#include <vector>

using namespace esphome::home_io_control;

namespace {

constexpr uint8_t DEVICE_NODE_ID[3] = {0xAB, 0xC1, 0x23};

/// Initialise the component and register "ABC123" as an entity of `entity_class` declaring `type`.
IoDevice *make_device(test::TestableHub &comp, MockRadio &radio, DeviceType type,
                      DeviceCapabilityClass entity_class = DeviceCapabilityClass::WATER_HEATER, uint8_t subtype = 0) {
  comp.node_id_[0] = 0xC0;
  comp.node_id_[1] = 0xFF;
  comp.node_id_[2] = 0xEE;
  static const uint8_t key[] = {0xD1, 0x74, 0x34, 0x93, 0xFA, 0x94, 0x38, 0x45,
                                0xAC, 0x43, 0x50, 0xEE, 0xFF, 0x34, 0x29, 0x34};
  std::memcpy(comp.system_key_, key, AES_KEY_SIZE);
  comp.initialized_ = true;
  comp.radio_ = &radio;
  DeviceConfig config;
  config.type = type;
  config.subtype = subtype;
  config.entity_class = entity_class;
  comp.add_device("ABC123", config);
  return comp.get_device("ABC123");
}

IoDevice *make_water_heater(test::TestableHub &comp, MockRadio &radio) {
  return make_device(comp, radio, DeviceType::DOMESTIC_HOT_WATER);
}

void queue(test::TestableHub &comp, MockRadio &radio, uint8_t cmd, const std::vector<uint8_t> &payload) {
  radio.queue_rx(test::make_rx_packet(test::make_device_reply(comp.node_id_, cmd, payload, DEVICE_NODE_ID)));
}

/// The status reply the Calypso sends for a target `mp` (corpus atlantic_calypso_probe_status_mp_fp).
void queue_status(test::TestableHub &comp, MockRadio &radio, uint16_t mp, uint8_t flags = 0x2D) {
  queue(comp, radio, CMD_PRIVATE_RESP,
        {flags, 0x00, static_cast<uint8_t>(mp >> 8U), static_cast<uint8_t>(mp & 0xFFU), 0x00, 0x00});
}

/// The reply to the poll's status read (FPI1 00 / FPI2 43): main parameter, FP10, FP15 and FP16, the layout of
/// corpus atlantic_calypso_probe_status_fp_high.
void queue_operating_status(test::TestableHub &comp, MockRadio &radio, uint16_t mp, uint16_t fp16,
                            uint16_t fp15 = DHW_CAPABILITY_AWAY | DHW_CAPABILITY_BOOST, uint8_t flags = 0x05) {
  queue(comp, radio, CMD_PRIVATE_RESP,
        {flags, 0x00, static_cast<uint8_t>(mp >> 8U), static_cast<uint8_t>(mp & 0xFFU), DHW_STATUS_FPI1,
         DHW_STATUS_FPI2, 0x00, 0x00, static_cast<uint8_t>(fp15 >> 8U), static_cast<uint8_t>(fp15 & 0xFFU),
         static_cast<uint8_t>(fp16 >> 8U), static_cast<uint8_t>(fp16 & 0xFFU)});
}

/// The low byte of a register's number on the wire.
uint8_t low_byte(DeviceRegister fn) { return test::dhw_register_byte(fn); }

void queue_register(test::TestableHub &comp, MockRadio &radio, DeviceRegister fn, const std::vector<uint8_t> &value) {
  std::vector<uint8_t> payload = {0x0C, 0x60, 0x00, low_byte(fn)};
  payload.insert(payload.end(), value.begin(), value.end());
  queue(comp, radio, CMD_WRITE_PRIVATE_ACK, payload);
}

/// A register an entity asked for and the reply it is answered with.
struct AskedReply {
  DeviceRegister fn;
  std::vector<uint8_t> value;
};

/// Queue one whole poll's replies with the values of the reporter's boost run (corpus).
/// @param status_flags Flags byte of the status reply; the Calypso's is 0x05.
/// @param fp16 The operating-mode word the status reply carries; at rest by default.
/// @param asked The replies to the registers the YAML's optional entities ask for, which the poll reads after the
///        heater's own registers and before the brand.
void queue_full_poll(test::TestableHub &comp, MockRadio &radio, bool with_brand, uint8_t status_flags = 0x05,
                     uint16_t fp16 = DHW_OPERATING_MODE_OFF, const std::vector<AskedReply> &asked = {}) {
  queue_operating_status(comp, radio, 0xA1E8, fp16, DHW_CAPABILITY_AWAY | DHW_CAPABILITY_BOOST, status_flags);  // 54 C
  queue_register(comp, radio, DeviceRegister::DHW_WATER_TEMPERATURE, {0x02, 0x45, 0x00, 0x5C, 0x02, 0x78});  // 58.1 C
  queue_register(comp, radio, DeviceRegister::DHW_MODE, {0x01});  // manual, ECO on
  queue_register(comp, radio, DeviceRegister::DHW_HEATING, {0x01, 0xFF, 0x01, 0x01, 0x01, 0x00, 0x00, 0x00});
  queue_register(comp, radio, DeviceRegister::DHW_BOOST_DURATION, {0x01});
  queue_register(comp, radio, DeviceRegister::DHW_AWAY_DURATION, {0x00});
  queue_register(comp, radio, DeviceRegister::DHW_ENERGY, {0x00, 0x1B, 0xF3, 0x42});
  for (const AskedReply &reply : asked)
    queue_register(comp, radio, reply.fn, reply.value);
  if (with_brand)
    queue_register(comp, radio, DeviceRegister::DHW_BRAND, {0x41});
}

/// The register a sent CMD_WRITE_PRIVATE frame reads (`0C 60 00 <idx>` starts at offset 9).
uint8_t sent_register(const std::vector<uint8_t> &tx) { return tx.at(12); }

}  // namespace

// === The poll ===

TEST(HubDhw, ThePollReadsTheOperatingStatusThenTheRegistersThenTheBrandOnce) {
  test::TestableHub comp;
  MockRadio radio;
  IoDevice *dev = make_water_heater(comp, radio);
  ASSERT_TRUE(has_feature(dev->features, device_feature::WATER_HEATER));
  queue_full_poll(comp, radio, /*with_brand=*/true);

  EXPECT_TRUE(comp.request_device_status_("ABC123"));

  const auto &sent = radio.get_sent_data();
  ASSERT_EQ(sent.size(), 8u);
  EXPECT_EQ(sent[0][8], CMD_PRIVATE) << "the target comes from the status read";
  EXPECT_EQ(sent[0][9], PRIVATE_STATUS_MP_FP) << "the status read the heater has answered";
  EXPECT_EQ(sent[0][10], DHW_STATUS_FPI1) << "no FP1-FP7: the heater answers them with code 5";
  EXPECT_EQ(sent[0][11], DHW_STATUS_FPI2) << "FP15 and FP16 come with the target";
  const DeviceRegister expected[] = {DeviceRegister::DHW_WATER_TEMPERATURE,
                                     DeviceRegister::DHW_MODE,
                                     DeviceRegister::DHW_HEATING,
                                     DeviceRegister::DHW_BOOST_DURATION,
                                     DeviceRegister::DHW_AWAY_DURATION,
                                     DeviceRegister::DHW_ENERGY,
                                     DeviceRegister::DHW_BRAND};
  for (size_t i = 0; i < std::size(expected); i++) {
    const auto &tx = sent[i + 1];
    EXPECT_EQ(tx[8], CMD_WRITE_PRIVATE) << i;
    EXPECT_EQ(tx[9], PRIVATE_REGISTER_PREFIX) << i;
    EXPECT_EQ(tx[10], PRIVATE_REGISTER_DIRECTION_GET) << "a poll only reads: " << i;
    EXPECT_EQ(tx[11], DHW_REGISTER_HIGH_BYTE) << "family 0x00: " << i;
    EXPECT_EQ(sent_register(tx), low_byte(expected[i])) << i;
  }

  EXPECT_FLOAT_EQ(test::water_heater_values(*dev).target_c, 54.0F);
  EXPECT_FLOAT_EQ(test::water_heater_values(*dev).water_c, 58.1F);
  EXPECT_EQ(test::water_heater_values(*dev).mode, static_cast<int16_t>(DhwMode::MANUAL_ECO_ON));
  EXPECT_EQ(test::water_heater_values(*dev).heating, 1);
  EXPECT_EQ(test::water_heater_values(*dev).element, 1);
  EXPECT_EQ(test::water_heater_values(*dev).heat_pump, 1);
  EXPECT_EQ(test::water_heater_values(*dev).capabilities, DHW_CAPABILITY_AWAY | DHW_CAPABILITY_BOOST);
  EXPECT_EQ(test::water_heater_values(*dev).boost, 0) << "the state is FP16, not the duration register that read 1";
  EXPECT_EQ(test::water_heater_values(*dev).away, 0);
  EXPECT_EQ(test::water_heater_values(*dev).boost_duration, 1);
  EXPECT_EQ(test::water_heater_values(*dev).away_duration, 0);
  EXPECT_FLOAT_EQ(test::water_heater_values(*dev).energy_kwh, 1831.746F);
  EXPECT_EQ(test::water_heater_values(*dev).brand, 'A');
  EXPECT_FALSE(comp.poll_policy_.is_tracking_active("ABC123", esphome::millis())) << "a good poll closes its window";
  EXPECT_EQ(comp.last_timeout_id_, decisions::heating_poll_timer_id(dev->node_id)) << "the cadence is armed";
  EXPECT_EQ(comp.last_timeout_ms_, HEATING_POLL_DEFAULT_INTERVAL_MS);

  // The brand is read once: the next poll asks for the status and the six registers only.
  const size_t before = sent.size();
  queue_full_poll(comp, radio, /*with_brand=*/false);
  EXPECT_TRUE(comp.request_device_status_("ABC123"));
  EXPECT_EQ(radio.get_sent_data().size() - before, 7u);
}

TEST(HubDhw, AStatusReplyChangesOnlyTheWaterHeaterReadings) {
  test::TestableHub comp;
  MockRadio radio;
  IoDevice *dev = make_water_heater(comp, radio);
  // A flags byte without STATUS_STOPPED, which a cover would read as moving, and a main parameter a cover
  // would read as a position: neither may reach the cover state.
  queue_full_poll(comp, radio, /*with_brand=*/true, /*status_flags=*/0x00);

  EXPECT_TRUE(comp.request_device_status_("ABC123"));

  EXPECT_EQ(dev->position, UNKNOWN_POSITION) << "no position is decoded from a water heater";
  EXPECT_EQ(dev->target, UNKNOWN_POSITION);
  EXPECT_TRUE(dev->is_stopped) << "and nothing says it moves";
  EXPECT_EQ(dev->last_moving_evidence_ms, 0u);
  EXPECT_FALSE(dev->stop_candidate.armed());
  EXPECT_EQ(battery_state_of(*dev), BatteryState::NOT_REPORTED);
  EXPECT_TRUE(std::isnan(test::number_read(*dev, DeviceReading::SETPOINT)))
      << "the heater readings are a radiator's, never touched";
  EXPECT_FLOAT_EQ(test::number_read(*dev, DeviceReading::HOT_WATER_TARGET), 54.0F)
      << "a water heater's target is the setpoint its status reply reports";
  EXPECT_FALSE(reading_value(*dev, DeviceReading::HEATING_LEVEL).has_value());
  EXPECT_EQ(comp.poll_policy_.get_next_update("ABC123"), 0u) << "no follow-up poll for a 'moving' report";
}

TEST(HubDhw, AStatusReadAnsweredWithCodeFiveStoresTheTargetAndNotesItOnce) {
  test::TestableHub comp;
  MockRadio radio;
  IoDevice *dev = make_water_heater(comp, radio);
  test::LogCapture log(/*with_text=*/true);
  queue_status(comp, radio, 0xA1E8, /*flags=*/0x2D);  // code 5 over state 5

  comp.request_device_status_("ABC123");  // the registers are not answered; only the status reply matters here

  EXPECT_FLOAT_EQ(test::water_heater_values(*dev).target_c, 54.0F) << "the values of a code-5 answer are applied";
  EXPECT_EQ(dev->last_result_code, 0);
  EXPECT_EQ(dev->reported_status_read_codes, decisions::result_code_bit(5));
  const auto noted = std::count_if(log.lines().begin(), log.lines().end(), [](const auto &line) {
    return line.level == 'I' && line.text.find("PARAMETER_UNKNOWN") != std::string::npos;
  });
  EXPECT_EQ(noted, 1);
}

TEST(HubDhw, AMainParameterThatIsNotATemperatureLeavesTheTargetUnknown) {
  test::TestableHub comp;
  MockRadio radio;
  IoDevice *dev = make_water_heater(comp, radio);
  test::seed_water_heater(*dev, {.target_c = 54.0F});
  queue_status(comp, radio, 0xD812);

  comp.request_device_status_("ABC123");  // the registers are not answered; only the status reply matters here

  EXPECT_TRUE(std::isnan(test::water_heater_values(*dev).target_c));
}

TEST(HubDhw, AnUnansweredStatusReadFailsThePollAndMovesItOntoTheLadder) {
  test::TestableHub comp;
  MockRadio radio;
  IoDevice *dev = make_water_heater(comp, radio);

  EXPECT_FALSE(comp.request_device_status_("ABC123"));

  ASSERT_FALSE(radio.get_sent_data().empty());
  for (const auto &tx : radio.get_sent_data())
    EXPECT_EQ(tx[8], CMD_PRIVATE) << "no register is read after the status read failed";
  EXPECT_LE(radio.get_sent_data().size(), SCHEDULED_POLL_MAX_TRIES) << "the scheduled-poll try band";
  EXPECT_EQ(comp.poll_policy_.get_status_poll_failures("ABC123"), 1u);
  EXPECT_NE(comp.poll_policy_.get_next_update("ABC123"), 0u) << "a retry is scheduled";
  EXPECT_EQ(comp.last_timeout_id_, decisions::heating_poll_timer_id(dev->node_id)) << "the cadence continues";
}

TEST(HubDhw, AMissedRegisterStopsThePollAndKeepsWhatWasRead) {
  test::TestableHub comp;
  MockRadio radio;
  IoDevice *dev = make_water_heater(comp, radio);
  queue_status(comp, radio, 0xC800);
  queue_register(comp, radio, DeviceRegister::DHW_WATER_TEMPERATURE, {0x01, 0xF0});
  // The mode register never answers.

  EXPECT_FALSE(comp.request_device_status_("ABC123"));

  EXPECT_FLOAT_EQ(test::water_heater_values(*dev).target_c, 62.0F);
  EXPECT_FLOAT_EQ(test::water_heater_values(*dev).water_c, 49.6F);
  EXPECT_EQ(test::water_heater_values(*dev).mode, -1);
  for (size_t i = 2; i < radio.get_sent_data().size(); i++)
    EXPECT_EQ(sent_register(radio.get_sent_data()[i]), low_byte(DeviceRegister::DHW_MODE))
        << "only the missed register is retried";
  EXPECT_EQ(comp.poll_policy_.get_status_poll_failures("ABC123"), 1u);
}

// === The registers the YAML's optional entities ask for ===

TEST(HubDhw, ANormalCalypsoThatDeclaresNoOptionalSensorIsSentNoExtraRead) {
  test::TestableHub comp;
  MockRadio radio;
  make_water_heater(comp, radio);
  queue_full_poll(comp, radio, /*with_brand=*/true);

  EXPECT_TRUE(comp.request_device_status_("ABC123"));

  EXPECT_EQ(radio.get_sent_data().size(), 8u) << "the status read, the six registers of the heater itself, the brand";
}

TEST(HubDhw, ADeclaredSensorIsReadAfterTheHeatersOwnRegistersAndBeforeTheBrand) {
  test::TestableHub comp;
  MockRadio radio;
  IoDevice *dev = make_water_heater(comp, radio);
  for (const DeviceReading reading :
       {DeviceReading::HOT_WATER_EVAPORATOR_TEMPERATURE, DeviceReading::HOT_WATER_AIR_TEMPERATURE,
        DeviceReading::HOT_WATER_HEAT_PUMP_HOURS})
    comp.heater_controller_.enable_device_reading("ABC123", reading);
  // The Connecte's answers with the heat pump running (corpus atlantic_calypso_exchange_register_read).
  queue_full_poll(comp, radio, /*with_brand=*/true, 0x05, DHW_OPERATING_MODE_OFF,
                  {{DeviceRegister::DHW_AIR_TEMPERATURE, {0x00, 0x88, 0xFF, 0xF2, 0x01, 0x69}},
                   {DeviceRegister::DHW_EVAPORATOR_TEMPERATURE, {0x00, 0x4E, 0xFF, 0x8C, 0x02, 0x5F}},
                   {DeviceRegister::DHW_OPERATING_HOURS, {0x10, 0x12, 0x00, 0x00}}});

  EXPECT_TRUE(comp.request_device_status_("ABC123"));

  const auto &sent = radio.get_sent_data();
  ASSERT_EQ(sent.size(), 11u);
  const DeviceRegister after_energy[] = {DeviceRegister::DHW_AIR_TEMPERATURE,
                                         DeviceRegister::DHW_EVAPORATOR_TEMPERATURE,
                                         DeviceRegister::DHW_OPERATING_HOURS, DeviceRegister::DHW_BRAND};
  for (size_t i = 0; i < std::size(after_energy); i++)
    EXPECT_EQ(sent_register(sent[7 + i]), low_byte(after_energy[i])) << i;
  EXPECT_FLOAT_EQ(test::number_read(*dev, DeviceReading::HOT_WATER_AIR_TEMPERATURE), 13.6F);
  EXPECT_FLOAT_EQ(test::number_read(*dev, DeviceReading::HOT_WATER_EVAPORATOR_TEMPERATURE), 7.8F);
  EXPECT_FLOAT_EQ(test::number_read(*dev, DeviceReading::HOT_WATER_HEAT_PUMP_HOURS), 4114.0F);
  EXPECT_FLOAT_EQ(test::number_read(*dev, DeviceReading::HOT_WATER_ELECTRIC_BACKUP_HOURS), 0.0F)
      << "the two counts are one read";
  EXPECT_EQ(test::water_heater_values(*dev).brand, 'A');
}

TEST(HubDhw, TheTankSizeAndTheAntiLegionellaSettingAreReadWhereTheyAreDeclared) {
  test::TestableHub comp;
  MockRadio radio;
  IoDevice *dev = make_water_heater(comp, radio);
  for (const DeviceReading reading : {DeviceReading::HOT_WATER_TANK_SIZE, DeviceReading::HOT_WATER_ANTI_LEGIONELLA})
    comp.heater_controller_.enable_device_reading("ABC123", reading);
  // The Connecte's answers (corpus atlantic_calypso_exchange_tank_size_anti_legionella_read).
  queue_full_poll(comp, radio, /*with_brand=*/true, 0x05, DHW_OPERATING_MODE_OFF,
                  {{DeviceRegister::DHW_ANTI_LEGIONELLA, {0x01}}, {DeviceRegister::DHW_TANK_SIZE, {0x00, 0xC8}}});

  EXPECT_TRUE(comp.request_device_status_("ABC123"));

  const auto &sent = radio.get_sent_data();
  ASSERT_EQ(sent.size(), 10u) << "the eight frames of a poll without the keys, and one for each key";
  EXPECT_EQ(sent_register(sent[7]), 0x0C);
  EXPECT_EQ(sent_register(sent[8]), 0x08);
  EXPECT_FLOAT_EQ(test::number_read(*dev, DeviceReading::HOT_WATER_ANTI_LEGIONELLA), 1.0F);
  EXPECT_FLOAT_EQ(test::number_read(*dev, DeviceReading::HOT_WATER_TANK_SIZE), 200.0F);
}

TEST(HubDhw, AMissedReadOfADeclaredSensorDoesNotFailThePollAndIsAskedAgainNextTime) {
  test::TestableHub comp;
  MockRadio radio;
  IoDevice *dev = make_water_heater(comp, radio);
  test::seed_water_heater(*dev, {.brand = 'A'});
  comp.heater_controller_.enable_device_reading("ABC123", DeviceReading::HOT_WATER_EVAPORATOR_TEMPERATURE);
  queue_full_poll(comp, radio, /*with_brand=*/false);  // the evaporator never answers

  EXPECT_TRUE(comp.request_device_status_("ABC123")) << "the poll's own registers all answered";
  EXPECT_EQ(comp.poll_policy_.get_status_poll_failures("ABC123"), 0u);
  EXPECT_FLOAT_EQ(test::water_heater_values(*dev).water_c, 58.1F) << "what the poll read stays";
  EXPECT_TRUE(std::isnan(test::number_read(*dev, DeviceReading::HOT_WATER_EVAPORATOR_TEMPERATURE)));

  const size_t before = radio.get_sent_data().size();
  queue_full_poll(comp, radio, /*with_brand=*/false, 0x05, DHW_OPERATING_MODE_OFF,
                  {{DeviceRegister::DHW_EVAPORATOR_TEMPERATURE, {0x00, 0x6B, 0xFF, 0x8C, 0x02, 0x5F}}});
  EXPECT_TRUE(comp.request_device_status_("ABC123"));
  EXPECT_EQ(radio.get_sent_data().size() - before, 8u) << "asked again";
  EXPECT_FLOAT_EQ(test::number_read(*dev, DeviceReading::HOT_WATER_EVAPORATOR_TEMPERATURE), 10.7F);
}

TEST(HubDhw, ADeclaredSensorTheHeaterAnswersEmptyIsNotAskedAgainAndTheHeaterStillPollsWell) {
  test::TestableHub comp;
  MockRadio radio;
  IoDevice *dev = make_water_heater(comp, radio);
  comp.heater_controller_.enable_device_reading("ABC123", DeviceReading::HOT_WATER_EVAPORATOR_TEMPERATURE);
  queue_full_poll(comp, radio, /*with_brand=*/true, 0x05, DHW_OPERATING_MODE_OFF,
                  {{DeviceRegister::DHW_EVAPORATOR_TEMPERATURE, {}}});

  EXPECT_TRUE(comp.request_device_status_("ABC123"));
  EXPECT_EQ(radio.get_sent_data().size(), 9u);
  EXPECT_TRUE(std::isnan(test::number_read(*dev, DeviceReading::HOT_WATER_EVAPORATOR_TEMPERATURE)));
  EXPECT_TRUE(reading_absent(*dev, DeviceReading::HOT_WATER_EVAPORATOR_TEMPERATURE));

  const size_t before = radio.get_sent_data().size();
  queue_full_poll(comp, radio, /*with_brand=*/false);
  EXPECT_TRUE(comp.request_device_status_("ABC123"));
  EXPECT_EQ(radio.get_sent_data().size() - before, 7u) << "no read of the register the heater lacks";
}

TEST(HubDhw, ThePollReadsTheHeatingSlotsAndTheOperatingRangeOnlyWhereTheyAreDeclared) {
  test::TestableHub comp;
  MockRadio radio;
  IoDevice *dev = make_water_heater(comp, radio);
  comp.heater_controller_.enable_device_reading("ABC123", DeviceReading::HOT_WATER_OPERATING_RANGE);
  comp.enable_heating_slots("ABC123");
  queue_full_poll(comp, radio, /*with_brand=*/true, 0x05, DHW_OPERATING_MODE_OFF,
                  {{DeviceRegister::DHW_OPERATING_RANGE, {0x04}}});
  queue(comp, radio, CMD_WRITE_PRIVATE_ACK,
        {0x0C, 0x60, 0x00, DHW_HEATING_SLOTS_REGISTER, 0x16, 0x00, 0x0A, 0x00, 0x10, 0x00, 0x12, 0x00});

  EXPECT_TRUE(comp.request_device_status_("ABC123"));

  EXPECT_EQ(radio.get_sent_data().size(), 10u) << "the eight frames of a poll without the keys, and one for each key";
  EXPECT_EQ(sent_register(radio.get_sent_data().back()), DHW_HEATING_SLOTS_REGISTER);
  ASSERT_TRUE(dev->heating_slots.has_value());
  EXPECT_EQ(format_heating_slots(*dev->heating_slots), "22:00-10:00, 16:00-18:00");
  EXPECT_EQ(reading_value(*dev, DeviceReading::HOT_WATER_OPERATING_RANGE), std::optional<float>(4.0F));
}

TEST(HubDhw, AModeValueNeverSeenLeavesTheModeAndThePollGoesOn) {
  test::TestableHub comp;
  MockRadio radio;
  IoDevice *dev = make_water_heater(comp, radio);
  test::seed_water_heater(*dev, {.mode = static_cast<int16_t>(DhwMode::AUTO)});
  queue_status(comp, radio, 0xBE7A);
  queue_register(comp, radio, DeviceRegister::DHW_WATER_TEMPERATURE, {0x01, 0xF0});
  queue_register(comp, radio, DeviceRegister::DHW_MODE, {0x03});
  queue_register(comp, radio, DeviceRegister::DHW_HEATING, {0x00, 0xFF, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00});
  queue_register(comp, radio, DeviceRegister::DHW_BOOST_DURATION, {0x00});
  queue_register(comp, radio, DeviceRegister::DHW_AWAY_DURATION, {0x00});  // the bytes of the boost read before it ...
  // ... so the poll controls it with the heating register and asks the away duration again (ADR 0104).
  queue_register(comp, radio, DeviceRegister::DHW_HEATING, {0x00, 0xFF, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00});
  queue_register(comp, radio, DeviceRegister::DHW_AWAY_DURATION, {0x00});
  queue_register(comp, radio, DeviceRegister::DHW_ENERGY, {0x00, 0x1B, 0xF3, 0x97});
  queue_register(comp, radio, DeviceRegister::DHW_BRAND, {});  // an empty answer: still an answer

  EXPECT_TRUE(comp.request_device_status_("ABC123"));

  EXPECT_EQ(test::water_heater_values(*dev).mode, static_cast<int16_t>(DhwMode::AUTO));
  EXPECT_EQ(test::water_heater_values(*dev).heating, 0);
  EXPECT_EQ(test::water_heater_values(*dev).heat_pump, 0);
  EXPECT_FLOAT_EQ(test::water_heater_values(*dev).energy_kwh, 1831.831F);
  EXPECT_EQ(test::water_heater_values(*dev).brand, -1) << "an empty brand is read again next time";
}

// === Who gets the water heater path ===

TEST(HubDhw, AWaterHeaterDeclaredOnAnotherPlatformGetsNoneOfIt) {
  test::TestableHub comp;
  MockRadio radio;
  IoDevice *dev = make_device(comp, radio, DeviceType::DOMESTIC_HOT_WATER, DeviceCapabilityClass::SWITCH);
  EXPECT_FALSE(has_feature(dev->features, device_feature::WATER_HEATER));
  EXPECT_FALSE(has_feature(dev->features, device_feature::HOT_WATER_OPERATING_MODE_WORD));
  EXPECT_FALSE(device_has_status_reading(*dev)) << "the capability word (FP15) is the water heater's status read";

  EXPECT_FALSE(comp.request_device_status_("ABC123"));
  EXPECT_EQ(comp.heater_controller_.write_value("ABC123", DeviceReading::HOT_WATER_TARGET, 54.0F),
            HeaterWriteStepResult::NOT_SENT);
  EXPECT_FALSE(heater_controller_test::write_water_heater_mode(comp.heater_controller_, "ABC123", DhwMode::AUTO));
  EXPECT_EQ(comp.heater_controller_.write_value("ABC123", DeviceReading::HOT_WATER_BOOST, 1.0F),
            HeaterWriteStepResult::NOT_SENT);
  EXPECT_FALSE(comp.heater_controller_.read_dhw_reading("ABC123", DeviceRegister::DHW_MODE, 1));
  EXPECT_TRUE(radio.get_sent_data().empty());
}

TEST(HubDhw, ARadiatorAndACoverAreNeverSentAFamilyZeroFrame) {
  for (const DeviceType type : {DeviceType::ELECTRICAL_HEATER, DeviceType::ROLLER_SHUTTER}) {
    test::TestableHub comp;
    MockRadio radio;
    make_device(comp, radio, type, DeviceCapabilityClass::UNKNOWN, type == DeviceType::ELECTRICAL_HEATER ? 1 : 0);
    EXPECT_EQ(comp.heater_controller_.write_value("ABC123", DeviceReading::HOT_WATER_TARGET, 54.0F),
              HeaterWriteStepResult::NOT_SENT);
    EXPECT_FALSE(heater_controller_test::write_water_heater_mode(comp.heater_controller_, "ABC123", DhwMode::AUTO));
    EXPECT_EQ(comp.heater_controller_.write_value("ABC123", DeviceReading::HOT_WATER_BOOST, 1.0F),
              HeaterWriteStepResult::NOT_SENT);
    EXPECT_FALSE(comp.heater_controller_.read_dhw_reading("ABC123", DeviceRegister::DHW_MODE, 1));
    EXPECT_FALSE(comp.heater_controller_.read_heating_register("ABC123", DeviceRegister::DHW_MODE, nullptr, 1));
    EXPECT_TRUE(radio.get_sent_data().empty()) << static_cast<unsigned>(type);
  }
}

// === Writes ===

TEST(HubDhw, TheTargetIsAMainParameterOnlyExecute) {
  test::TestableHub comp;
  MockRadio radio;
  IoDevice *dev = make_water_heater(comp, radio);
  // The ack of an EXECUTE echoes the request; its bytes are not a report and are not decoded.
  queue_status(comp, radio, 0x0000);

  EXPECT_EQ(comp.heater_controller_.write_value("ABC123", DeviceReading::HOT_WATER_TARGET, 54.0F),
            HeaterWriteStepResult::ACCEPTED);

  ASSERT_GE(radio.get_sent_data().size(), 1u);
  const auto &tx = radio.get_sent_data().front();
  uint8_t expected_raw[64];
  IoFrame expected;
  ASSERT_TRUE(create_execute_heating_main_parameter(expected, comp.node_id_, dev->node_id, false, 0xA1E8));
  const uint8_t expected_len = serialize(expected, expected_raw, sizeof(expected_raw));
  EXPECT_EQ(tx, std::vector<uint8_t>(expected_raw, expected_raw + expected_len));
  EXPECT_EQ(tx[8], CMD_EXECUTE);
  EXPECT_EQ(tx[11], 0xA1);
  EXPECT_EQ(tx[12], 0xE8);
  EXPECT_TRUE(std::isnan(test::water_heater_values(*dev).target_c))
      << "the ack's main parameter is not taken as the target";
  EXPECT_EQ(dev->last_moving_evidence_ms, 0u) << "a water heater never moves";
  EXPECT_EQ(comp.last_timeout_id_, decisions::heating_poll_timer_id(dev->node_id));
  EXPECT_EQ(comp.last_timeout_ms_, HEATING_POST_WRITE_POLL_DELAY_MS) << "the heating state is read again soon";
  EXPECT_NE(comp.poll_policy_.get_next_update("ABC123"), 0u) << "and the settle poll reads the target back";
}

TEST(HubDhw, TheModeIsARegisterWriteReadBackAtOnceWithTheTarget) {
  test::TestableHub comp;
  MockRadio radio;
  IoDevice *dev = make_water_heater(comp, radio);
  queue(comp, radio, CMD_WRITE_PRIVATE_ACK, {0x0C, 0x61, 0x00, 0x06, 0x02});
  queue_register(comp, radio, DeviceRegister::DHW_MODE, {0x02});
  queue_status(comp, radio, 0xA1E8);  // 54 C, the manual target the heater holds

  EXPECT_TRUE(
      heater_controller_test::write_water_heater_mode(comp.heater_controller_, "ABC123", DhwMode::MANUAL_ECO_OFF));

  ASSERT_EQ(radio.get_sent_data().size(), 3u);
  const auto &write = radio.get_sent_data()[0];
  EXPECT_EQ(write[8], CMD_WRITE_PRIVATE);
  EXPECT_EQ(std::vector<uint8_t>(write.begin() + 9, write.begin() + 14),
            (std::vector<uint8_t>{0x0C, 0x61, 0x00, 0x06, 0x02}));
  const auto &read = radio.get_sent_data()[1];
  EXPECT_EQ(std::vector<uint8_t>(read.begin() + 9, read.begin() + 13), (std::vector<uint8_t>{0x0C, 0x60, 0x00, 0x06}));
  const auto &status = radio.get_sent_data()[2];
  EXPECT_EQ(status[8], CMD_PRIVATE) << "the target follows the mode: the poll's status read";
  EXPECT_EQ(status[9], PRIVATE_STATUS_MP_FP);
  EXPECT_EQ(test::water_heater_values(*dev).mode, static_cast<int16_t>(DhwMode::MANUAL_ECO_OFF));
  EXPECT_FLOAT_EQ(test::water_heater_values(*dev).target_c, 54.0F);
  EXPECT_EQ(comp.last_timeout_id_, decisions::heating_poll_timer_id(dev->node_id));
  EXPECT_EQ(comp.last_timeout_ms_, HEATING_POST_WRITE_POLL_DELAY_MS);
}

TEST(HubDhw, AMissedTargetReadAfterAModeWriteDoesNotFailTheWrite) {
  test::TestableHub comp;
  MockRadio radio;
  IoDevice *dev = make_water_heater(comp, radio);
  queue(comp, radio, CMD_WRITE_PRIVATE_ACK, {0x0C, 0x61, 0x00, 0x06, 0x00});
  queue_register(comp, radio, DeviceRegister::DHW_MODE, {0x00});
  // The status read is never answered.

  EXPECT_TRUE(heater_controller_test::write_water_heater_mode(comp.heater_controller_, "ABC123", DhwMode::AUTO));

  EXPECT_EQ(test::water_heater_values(*dev).mode, static_cast<int16_t>(DhwMode::AUTO));
  EXPECT_TRUE(std::isnan(test::water_heater_values(*dev).target_c));
  EXPECT_EQ(comp.last_timeout_ms_, HEATING_POST_WRITE_POLL_DELAY_MS) << "the settle poll still reads it soon";
}

// === Boost and away through the operating-mode word ===

namespace {

/// The data bytes of a sent EXECUTE: ... MP(2) 00 01 FP16(2).
std::vector<uint8_t> execute_tail(const std::vector<uint8_t> &tx) {
  // 9 header bytes before the data; the tail is the last six data bytes (no CRC in the mock's capture).
  return std::vector<uint8_t>(tx.end() - 6, tx.end());
}

/// Queue the replies of a successful switch-on: duration ack, EXECUTE ack, the duration read-back, the status.
void queue_on_sequence(test::TestableHub &comp, MockRadio &radio, DeviceRegister duration_register, uint8_t duration,
                       uint16_t fp16) {
  queue(comp, radio, CMD_WRITE_PRIVATE_ACK, {0x0C, 0x61, 0x00, low_byte(duration_register), 0x00});  // ignored: acks 00
  queue_register(comp, radio, duration_register, {duration});
  queue_status(comp, radio, 0x0000);  // the EXECUTE's ack
  queue_operating_status(comp, radio, 0xA1E8, fp16);
}

}  // namespace

TEST(HubDhw, BoostOnWritesTheDurationThenTheBoostWordThenReadsTheStatus) {
  test::TestableHub comp;
  MockRadio radio;
  IoDevice *dev = make_water_heater(comp, radio);
  queue_on_sequence(comp, radio, DeviceRegister::DHW_BOOST_DURATION, 1, DHW_OPERATING_MODE_BOOST_ON);

  EXPECT_EQ(comp.heater_controller_.write_value("ABC123", DeviceReading::HOT_WATER_BOOST, 1.0F),
            HeaterWriteStepResult::ACCEPTED);

  const auto &sent = radio.get_sent_data();
  ASSERT_EQ(sent.size(), 4u);
  EXPECT_EQ(std::vector<uint8_t>(sent[0].begin() + 9, sent[0].begin() + 14),
            (std::vector<uint8_t>{0x0C, 0x61, 0x00, 0x00, 0x01}))
      << "the duration goes first, although the heater ignores it on its own";
  EXPECT_EQ(sent[1][8], CMD_WRITE_PRIVATE) << "its read-back";
  EXPECT_EQ(sent[2][8], CMD_EXECUTE);
  EXPECT_EQ(execute_tail(sent[2]), (std::vector<uint8_t>{0xD4, 0x00, 0x00, 0x01, 0x49, 0x00}));
  EXPECT_EQ(sent[3][8], CMD_PRIVATE) << "the status is read at once";
  EXPECT_EQ(sent[3][11], DHW_STATUS_FPI2);
  EXPECT_EQ(test::water_heater_values(*dev).boost, 1) << "shown from FP16";
  EXPECT_EQ(test::water_heater_values(*dev).away, 0);
  EXPECT_EQ(comp.last_timeout_id_, decisions::heating_poll_timer_id(dev->node_id));
  EXPECT_EQ(comp.last_timeout_ms_, HEATING_POST_WRITE_POLL_DELAY_MS) << "the poll follows 45 s later";
}

TEST(HubDhw, AwayOnWritesTwoFiftyFiveToTheAwayDurationThenTheAwayWord) {
  test::TestableHub comp;
  MockRadio radio;
  IoDevice *dev = make_water_heater(comp, radio);
  queue_on_sequence(comp, radio, DeviceRegister::DHW_AWAY_DURATION, 0xFF, DHW_OPERATING_MODE_AWAY_ON);

  EXPECT_EQ(comp.heater_controller_.write_value("ABC123", DeviceReading::HOT_WATER_AWAY, 1.0F),
            HeaterWriteStepResult::ACCEPTED);

  const auto &sent = radio.get_sent_data();
  ASSERT_EQ(sent.size(), 4u);
  EXPECT_EQ(std::vector<uint8_t>(sent[0].begin() + 9, sent[0].begin() + 14),
            (std::vector<uint8_t>{0x0C, 0x61, 0x00, 0x05, 0xFF}));
  EXPECT_EQ(execute_tail(sent[2]), (std::vector<uint8_t>{0xD4, 0x00, 0x00, 0x01, 0x46, 0x00}));
  EXPECT_EQ(test::water_heater_values(*dev).away, 1);
  EXPECT_EQ(test::water_heater_values(*dev).boost, 0);
  EXPECT_EQ(test::water_heater_values(*dev).away_duration, 255);
}

TEST(HubDhw, SwitchingOffSendsTheOffWordOnlyAndReadsTheStatus) {
  for (const bool boost : {true, false}) {
    test::TestableHub comp;
    MockRadio radio;
    IoDevice *dev = make_water_heater(comp, radio);
    test::seed_water_heater(*dev, {.boost = 1});
    test::seed_water_heater(*dev, {.away = 1});
    queue_status(comp, radio, 0x0000);  // the EXECUTE's ack
    queue_operating_status(comp, radio, 0xA1E8, DHW_OPERATING_MODE_OFF);

    EXPECT_EQ((boost ? comp.heater_controller_.write_value("ABC123", DeviceReading::HOT_WATER_BOOST, 0.0F)
                     : comp.heater_controller_.write_value("ABC123", DeviceReading::HOT_WATER_AWAY, 0.0F)),
              HeaterWriteStepResult::ACCEPTED);

    const auto &sent = radio.get_sent_data();
    ASSERT_EQ(sent.size(), 2u) << boost << ": no duration write, no read-back of one";
    EXPECT_EQ(sent[0][8], CMD_EXECUTE);
    EXPECT_EQ(execute_tail(sent[0]), (std::vector<uint8_t>{0xD4, 0x00, 0x00, 0x01, 0x4A, 0x00}));
    EXPECT_EQ(test::water_heater_values(*dev).boost, 0) << "off ends both";
    EXPECT_EQ(test::water_heater_values(*dev).away, 0) << "off ends both";
  }
}

TEST(HubDhw, AnUnacknowledgedDurationWriteDoesNotStopTheModeWord) {
  test::TestableHub comp;
  MockRadio radio;
  IoDevice *dev = make_water_heater(comp, radio);
  radio.queue_rx_hold_until_sent(EXCHANGE_RETRY_COUNT + 1);  // silent through every try of the duration write
  queue_status(comp, radio, 0x0000);                         // the EXECUTE's ack
  queue_operating_status(comp, radio, 0xA1E8, DHW_OPERATING_MODE_BOOST_ON);

  EXPECT_EQ(comp.heater_controller_.write_value("ABC123", DeviceReading::HOT_WATER_BOOST, 1.0F),
            HeaterWriteStepResult::ACCEPTED);

  const auto &sent = radio.get_sent_data();
  std::string cmds;
  for (const auto &tx : sent)
    cmds += std::to_string(tx[8]) + " ";
  ASSERT_GT(sent.size(), static_cast<size_t>(EXCHANGE_RETRY_COUNT)) << cmds;
  for (size_t i = 0; i < EXCHANGE_RETRY_COUNT; i++)
    EXPECT_EQ(sent[i][8], CMD_WRITE_PRIVATE) << "every try of the duration write: " << cmds;
  EXPECT_EQ(sent[EXCHANGE_RETRY_COUNT][8], CMD_EXECUTE) << cmds;
  EXPECT_EQ(test::water_heater_values(*dev).boost, 1) << cmds;
}

TEST(HubDhw, BeforeFp15IsReadAWriteIsTried) {
  test::TestableHub comp;
  MockRadio radio;
  IoDevice *dev = make_water_heater(comp, radio);
  ASSERT_EQ(test::water_heater_values(*dev).capabilities, -1);
  EXPECT_EQ(comp.heater_controller_.write_value("ABC123", DeviceReading::HOT_WATER_AWAY, 0.0F),
            HeaterWriteStepResult::NOT_ACKNOWLEDGED)
      << "no answer here, but it was tried";
  EXPECT_FALSE(radio.get_sent_data().empty());
}

TEST(HubDhw, AnUnacknowledgedModeWordIsNotReadBackAndLeavesTheStateAlone) {
  test::TestableHub comp;
  MockRadio radio;
  IoDevice *dev = make_water_heater(comp, radio);
  EXPECT_EQ(comp.heater_controller_.write_value("ABC123", DeviceReading::HOT_WATER_BOOST, 0.0F),
            HeaterWriteStepResult::NOT_ACKNOWLEDGED);
  for (const auto &tx : radio.get_sent_data())
    EXPECT_EQ(tx[8], CMD_EXECUTE) << "only the EXECUTE is tried";
  EXPECT_EQ(test::water_heater_values(*dev).boost, -1);
}

TEST(HubDhw, AStatusReplyWithoutTheOperatingWordsKeepsBoostAndAway) {
  test::TestableHub comp;
  MockRadio radio;
  IoDevice *dev = make_water_heater(comp, radio);
  test::seed_water_heater(*dev, {.boost = 1});
  test::seed_water_heater(*dev, {.away = 1});
  queue_status(comp, radio, 0xA1E8);  // the plain FP1-FP7-shaped reply

  comp.request_device_status_("ABC123");

  EXPECT_FLOAT_EQ(test::water_heater_values(*dev).target_c, 54.0F);
  EXPECT_EQ(test::water_heater_values(*dev).boost, 1);
  EXPECT_EQ(test::water_heater_values(*dev).away, 1);
}

TEST(HubDhw, ABoostOrHolidayStartedOnTheDisplayShowsWithinOnePoll) {
  test::TestableHub comp;
  MockRadio radio;
  IoDevice *dev = make_water_heater(comp, radio);
  queue_full_poll(comp, radio, /*with_brand=*/false, 0x05, DHW_OPERATING_MODE_AWAY_ON);
  comp.request_device_status_("ABC123");
  EXPECT_EQ(test::water_heater_values(*dev).away, 1);
  EXPECT_EQ(test::water_heater_values(*dev).boost, 0);

  queue_full_poll(comp, radio, /*with_brand=*/false, 0x05, DHW_OPERATING_MODE_BOOST_ON);
  comp.request_device_status_("ABC123");
  EXPECT_EQ(test::water_heater_values(*dev).away, 0);
  EXPECT_EQ(test::water_heater_values(*dev).boost, 1);
}

TEST(HubDhw, AStatusReplyWithFp16AndNoFp15ShowsBoostAndAwayAndLeavesTheCapabilitiesUnknown) {
  test::TestableHub comp;
  MockRadio radio;
  IoDevice *dev = make_water_heater(comp, radio);
  // FPI2 01 asks for FP16 only: the main parameter, then the operating-mode word with boost on.
  queue(comp, radio, CMD_PRIVATE_RESP,
        {0x05, 0x00, 0xA1, 0xE8, 0x00, 0x01, static_cast<uint8_t>(DHW_OPERATING_MODE_BOOST_ON >> 8U),
         static_cast<uint8_t>(DHW_OPERATING_MODE_BOOST_ON & 0xFFU)});

  comp.request_device_status_("ABC123");

  const test::WaterHeaterValues values = test::water_heater_values(*dev);
  EXPECT_EQ(values.boost, 1) << "the boost switch shows the word that came";
  EXPECT_EQ(values.away, 0);
  EXPECT_EQ(values.capabilities, -1) << "FP15 was not in the reply, so what the heater offers stays unknown";
  EXPECT_FLOAT_EQ(values.target_c, 54.0F) << "the water heater still shows its target";
}

TEST(HubDhw, AShortStatusReplyAndAnotherCommandLeaveTheTargetAsItWas) {
  test::TestableHub comp;
  MockRadio radio;
  IoDevice *dev = make_water_heater(comp, radio);
  test::seed_water_heater(*dev, {.target_c = 54.0F});

  queue(comp, radio, CMD_PRIVATE_RESP, {0x2D, 0x00, 0xC8});  // a main parameter cut off after its first byte
  comp.request_device_status_("ABC123");
  EXPECT_FLOAT_EQ(test::water_heater_values(*dev).target_c, 54.0F) << "a short reply carries no target";

  queue(comp, radio, CMD_WRITE_PRIVATE_ACK, {0x2D, 0x00, 0xC8, 0x00});  // the acknowledgement of a write
  comp.request_device_status_("ABC123");
  EXPECT_FLOAT_EQ(test::water_heater_values(*dev).target_c, 54.0F) << "an acknowledgement is no status reply";
}

TEST(HubDhw, AHeaterInAwayModeThatReportsNoTargetShowsItUnknown) {
  test::TestableHub comp;
  MockRadio radio;
  IoDevice *dev = make_water_heater(comp, radio);
  test::seed_water_heater(*dev, {.target_c = 54.0F});
  queue_operating_status(comp, radio, 0xD812, DHW_OPERATING_MODE_AWAY_ON);

  comp.request_device_status_("ABC123");

  EXPECT_TRUE(std::isnan(test::water_heater_values(*dev).target_c));
  EXPECT_EQ(test::water_heater_values(*dev).away, 1);
}

// === What each captured reply is stored as ===

namespace {

/// A capture frame (these carry no CRC) parsed to the frame the heater sent.
template<size_t N> IoFrame captured(const uint8_t (&bytes)[N]) {
  IoFrame frame{};
  EXPECT_TRUE(parse(bytes, static_cast<uint8_t>(N), frame));
  return frame;
}

/// The payload of a captured frame, as the hub's mock radio is fed it.
std::vector<uint8_t> payload_of(const IoFrame &frame) {
  return std::vector<uint8_t>(frame.data, frame.data + frame.data_len);
}

/// A fresh water heater that has been read once with a captured register reply, and what the hub kept.
template<size_t N> test::WaterHeaterValues stored_from_register_reply(const uint8_t (&bytes)[N], DeviceRegister fn) {
  test::TestableHub comp;
  MockRadio radio;
  IoDevice *dev = make_water_heater(comp, radio);
  const IoFrame frame = captured(bytes);
  EXPECT_EQ(frame.cmd, CMD_WRITE_PRIVATE_ACK);
  queue(comp, radio, CMD_WRITE_PRIVATE_ACK, payload_of(frame));
  EXPECT_TRUE(comp.heater_controller_.read_dhw_reading("ABC123", fn, 1));
  return test::water_heater_values(*dev);
}

/// A fresh water heater that has answered the status read with a captured reply, and what the hub kept.
template<size_t N> test::WaterHeaterValues stored_from_status_reply(const uint8_t (&bytes)[N]) {
  test::TestableHub comp;
  MockRadio radio;
  IoDevice *dev = make_water_heater(comp, radio);
  const IoFrame frame = captured(bytes);
  EXPECT_EQ(frame.cmd, CMD_PRIVATE_RESP);
  queue(comp, radio, CMD_PRIVATE_RESP, payload_of(frame));
  EXPECT_TRUE(comp.heater_controller_.read_dhw_status("ABC123", 1));
  return test::water_heater_values(*dev);
}

}  // namespace

TEST(HubDhwCorpus, EveryCapturedRegisterReplyIsStoredAsTheDisplayShowedIt) {
  using test::WaterHeaterValues;
  EXPECT_FLOAT_EQ(stored_from_register_reply(corpus::atlantic_calypso_exchange_register_read_frame0_bytes,
                                             DeviceRegister::DHW_WATER_TEMPERATURE)
                      .water_c,
                  49.6F);
  EXPECT_FLOAT_EQ(stored_from_register_reply(corpus::atlantic_calypso_exchange_register_read_frame12_bytes,
                                             DeviceRegister::DHW_WATER_TEMPERATURE)
                      .water_c,
                  58.1F);

  EXPECT_EQ(
      stored_from_register_reply(corpus::atlantic_calypso_exchange_register_read_frame1_bytes, DeviceRegister::DHW_MODE)
          .mode,
      static_cast<int>(DhwMode::AUTO));
  EXPECT_EQ(
      stored_from_register_reply(corpus::atlantic_calypso_exchange_register_read_frame2_bytes, DeviceRegister::DHW_MODE)
          .mode,
      static_cast<int>(DhwMode::MANUAL_ECO_ON));
  EXPECT_EQ(
      stored_from_register_reply(corpus::atlantic_calypso_exchange_register_read_frame3_bytes, DeviceRegister::DHW_MODE)
          .mode,
      static_cast<int>(DhwMode::MANUAL_ECO_OFF));

  const WaterHeaterValues idle = stored_from_register_reply(
      corpus::atlantic_calypso_exchange_register_read_frame4_bytes, DeviceRegister::DHW_HEATING);
  EXPECT_EQ(idle.heating, 0);
  EXPECT_EQ(idle.element, 0);
  EXPECT_EQ(idle.heat_pump, 0);
  const WaterHeaterValues heat_pump = stored_from_register_reply(
      corpus::atlantic_calypso_exchange_register_read_frame5_bytes, DeviceRegister::DHW_HEATING);
  EXPECT_EQ(heat_pump.heating, 1);
  EXPECT_EQ(heat_pump.element, 0);
  EXPECT_EQ(heat_pump.heat_pump, 1);
  const WaterHeaterValues boost = stored_from_register_reply(
      corpus::atlantic_calypso_exchange_register_read_frame6_bytes, DeviceRegister::DHW_HEATING);
  EXPECT_EQ(boost.heating, 1);
  EXPECT_EQ(boost.element, 1);
  EXPECT_EQ(boost.heat_pump, 1);

  EXPECT_FLOAT_EQ(stored_from_register_reply(corpus::atlantic_calypso_exchange_register_read_frame7_bytes,
                                             DeviceRegister::DHW_ENERGY)
                      .energy_kwh,
                  1831.746F)
      << "display: 1 831 kWh since start";
  EXPECT_FLOAT_EQ(stored_from_register_reply(corpus::atlantic_calypso_exchange_register_read_frame8_bytes,
                                             DeviceRegister::DHW_ENERGY)
                      .energy_kwh,
                  1831.831F)
      << "85 Wh more while the heat pump ran";

  EXPECT_EQ(stored_from_register_reply(corpus::atlantic_calypso_exchange_register_read_frame9_bytes,
                                       DeviceRegister::DHW_BOOST_DURATION)
                .boost_duration,
            1);
  EXPECT_EQ(stored_from_register_reply(corpus::atlantic_calypso_exchange_register_read_frame10_bytes,
                                       DeviceRegister::DHW_BOOST_DURATION)
                .boost_duration,
            0);
  EXPECT_EQ(stored_from_register_reply(corpus::atlantic_calypso_exchange_register_read_frame13_bytes,
                                       DeviceRegister::DHW_AWAY_DURATION)
                .away_duration,
            0);
  EXPECT_EQ(stored_from_register_reply(corpus::atlantic_calypso_exchange_register_read_frame14_bytes,
                                       DeviceRegister::DHW_AWAY_DURATION)
                .away_duration,
            2);
  EXPECT_EQ(stored_from_register_reply(corpus::atlantic_calypso_exchange_register_read_frame16_bytes,
                                       DeviceRegister::DHW_AWAY_DURATION)
                .away_duration,
            4);
  EXPECT_EQ(stored_from_register_reply(corpus::atlantic_calypso_exchange_register_read_frame15_bytes,
                                       DeviceRegister::DHW_AWAY_DURATION)
                .away_duration,
            255);
  EXPECT_EQ(stored_from_register_reply(corpus::atlantic_calypso_exchange_register_read_frame11_bytes,
                                       DeviceRegister::DHW_BRAND)
                .brand,
            'A');
}

TEST(HubDhwCorpus, EveryCapturedStatusReplyIsStoredAsTheDisplayShowedIt) {
  EXPECT_FLOAT_EQ(stored_from_status_reply(corpus::atlantic_calypso_probe_status_mp_fp_frame0_bytes).target_c, 54.0F);
  EXPECT_FLOAT_EQ(stored_from_status_reply(corpus::atlantic_calypso_probe_status_mp_fp_frame1_bytes).target_c, 62.0F);
  EXPECT_FLOAT_EQ(stored_from_status_reply(corpus::atlantic_calypso_probe_status_mp_fp_frame2_bytes).target_c, 60.0F);
  EXPECT_FLOAT_EQ(stored_from_status_reply(corpus::atlantic_calypso_probe_status_mp_fp_frame3_bytes).target_c,
                  DHW_TARGET_MIN_C)
      << "the bottom of the scale, which the entity hides while away";

  const struct {
    test::WaterHeaterValues stored;
    float target_c;
  } with_words[] = {
      {stored_from_status_reply(corpus::atlantic_calypso_probe_status_fp_high_frame0_bytes), 60.0F},
      {stored_from_status_reply(corpus::atlantic_calypso_probe_status_fp_high_frame1_bytes), 54.0F},
      {stored_from_status_reply(corpus::atlantic_calypso_probe_status_fp_high_frame2_bytes), 62.0F},
  };
  for (const auto &c : with_words) {
    EXPECT_FLOAT_EQ(c.stored.target_c, c.target_c);
    EXPECT_EQ(c.stored.capabilities, DHW_CAPABILITY_AWAY | DHW_CAPABILITY_BOOST) << "FP15 000C";
    EXPECT_EQ(c.stored.boost, 0) << "FP16 4A00 reads both fields off";
    EXPECT_EQ(c.stored.away, 0);
  }
}

// === Discovery's YAML block ===

TEST(HubDhw, DiscoveryPrintsAWaterHeaterBlockForTheKind) {
  const std::string yaml = build_device_yaml_snippet(DeviceType::DOMESTIC_HOT_WATER, 0, "F9CF0F", true, false, "");
  EXPECT_NE(yaml.find("water_heater:"), std::string::npos) << yaml;
  EXPECT_NE(yaml.find("io_device_type: \"domestic_hot_water\""), std::string::npos) << yaml;
}
