/// @file device_registry_test.cpp
/// @brief Unit tests for DeviceRegistry.
///
/// Covers: add/get round-trip, duplicate-add ignored, invalid-hex rejected,
/// callback fan-out on notify, put upsert, and linked-remote lookup.

#include "device_registry.h"

#include "device_readings.h"
#include "device_types.h"
#include "device_heating_profiles.h"

#include "esphome/core/hal.h"

#include "reading_store.h"

#include <gtest/gtest.h>

#include <string>
#include <vector>

using namespace esphome::home_io_control;

// --- add / get ---

TEST(DeviceRegistry, AddAndGetReturnsDevice) {
  DeviceRegistry reg;
  reg.add("ABC123");
  IoDevice *dev = reg.get("ABC123");
  ASSERT_NE(dev, nullptr);
  EXPECT_EQ(dev->type, DeviceType::UNKNOWN);
  EXPECT_EQ(dev->subtype, 0);
  EXPECT_FALSE(dev->inverted);
}

TEST(DeviceRegistry, AddWithMetadataStoresFields) {
  DeviceRegistry reg;
  reg.add("AABBCC", {.type = DeviceType::VERTICAL_EXTERIOR_AWNING, .subtype = 2, .invert_override = true});
  IoDevice *dev = reg.get("AABBCC");
  ASSERT_NE(dev, nullptr);
  EXPECT_EQ(dev->type, DeviceType::VERTICAL_EXTERIOR_AWNING);
  EXPECT_EQ(dev->subtype, 2);
  EXPECT_TRUE(dev->inverted);
}

TEST(DeviceRegistry, AddStoresAPerDeviceSystemKey) {
  DeviceRegistry reg;
  DeviceConfig cfg;
  cfg.has_system_key = true;
  for (uint8_t i = 0; i < AES_KEY_SIZE; i++)
    cfg.system_key[i] = static_cast<uint8_t>(0xA0 + i);
  reg.add("AABBCC", cfg);
  reg.add("DDEEFF");
  const IoDevice *keyed = reg.get("AABBCC");
  ASSERT_NE(keyed, nullptr);
  EXPECT_TRUE(keyed->has_system_key);
  EXPECT_EQ(0, memcmp(keyed->system_key, cfg.system_key, AES_KEY_SIZE));
  EXPECT_FALSE(reg.get("DDEEFF")->has_system_key) << "a device without system_key: stays on the hub key";
}

TEST(DeviceRegistry, AddStoresLowPowerFlag) {
  DeviceRegistry reg;
  DeviceConfig cfg;
  cfg.low_power = true;
  reg.add("AABBCC", cfg);
  IoDevice *dev = reg.get("AABBCC");
  ASSERT_NE(dev, nullptr);
  EXPECT_TRUE(dev->low_power) << "low_power must survive add(id, cfg)";
}

TEST(DeviceRegistry, AddDefaultsLowPowerToFalse) {
  DeviceRegistry reg;
  reg.add("ABC123");
  IoDevice *dev = reg.get("ABC123");
  ASSERT_NE(dev, nullptr);
  EXPECT_FALSE(dev->low_power) << "an undeclared device is not low-power";
}

TEST(DeviceRegistry, AddStoresBatteryEntitiesFlag) {
  DeviceRegistry reg;
  DeviceConfig cfg;
  cfg.battery_entities = true;
  reg.add("AABBCC", cfg);
  reg.add("ABC123");
  ASSERT_NE(reg.get("AABBCC"), nullptr);
  EXPECT_TRUE(reading_asked(*reg.get("AABBCC"), DeviceReading::BATTERY_STATE))
      << "battery_entities must survive add(id, cfg)";
  EXPECT_FALSE(reading_asked(*reg.get("ABC123"), DeviceReading::BATTERY_STATE))
      << "an undeclared device has no battery entities";

  IoDevice paired{};
  reg.put("AABBCC", paired);
  EXPECT_TRUE(reading_asked(*reg.get("AABBCC"), DeviceReading::BATTERY_STATE))
      << "a re-pair keeps the declared battery entities with the rest of the store";
}

TEST(DeviceRegistry, AddStoresNodeIdBytes) {
  DeviceRegistry reg;
  reg.add("ABC123");
  IoDevice *dev = reg.get("ABC123");
  ASSERT_NE(dev, nullptr);
  EXPECT_EQ(dev->node_id[0], 0xAB);
  EXPECT_EQ(dev->node_id[1], 0xC1);
  EXPECT_EQ(dev->node_id[2], 0x23);
}

TEST(DeviceRegistry, DuplicateAddIsIgnored) {
  DeviceRegistry reg;
  reg.add("ABC123");
  reg.add("ABC123", {.type = DeviceType::VERTICAL_EXTERIOR_AWNING, .subtype = 5, .invert_override = true});
  IoDevice *dev = reg.get("ABC123");
  ASSERT_NE(dev, nullptr);
  EXPECT_EQ(dev->type, DeviceType::UNKNOWN);  // first registration wins
}

TEST(DeviceRegistry, InvalidHexIsRejected) {
  DeviceRegistry reg;
  reg.add("GGGGGG");
  EXPECT_EQ(reg.get("GGGGGG"), nullptr);
  EXPECT_EQ(reg.size(), 0u);
}

TEST(DeviceRegistry, GetReturnsNullptrForUnknownId) {
  DeviceRegistry reg;
  EXPECT_EQ(reg.get("FFFFFF"), nullptr);
}

TEST(DeviceRegistry, AddResolvesTheDeclaredKindsFeatures) {
  DeviceRegistry reg;
  reg.add("AABBCC", {DeviceType::INTERIOR_VENETIAN_BLIND, 0});
  const IoDevice *dev = reg.get("AABBCC");
  ASSERT_NE(dev, nullptr);
  EXPECT_EQ(dev->features, device_features(DeviceType::INTERIOR_VENETIAN_BLIND, 0, DeviceModel::NONE));
  EXPECT_TRUE(has_feature(dev->features, device_feature::TILT));
}

TEST(DeviceRegistry, ADimmableLightDeclaredInTheConfigHasLevels) {
  DeviceRegistry reg;
  reg.add("AABBCC", {.type = DeviceType::LIGHT, .subtype = 0, .entity_class = DeviceCapabilityClass::LIGHT});
  reg.add("DDEEFF",
          {.type = DeviceType::LIGHT, .subtype = 0, .entity_class = DeviceCapabilityClass::LIGHT, .dimmable = true});
  EXPECT_FALSE(has_feature(reg.get("AABBCC")->features, device_feature::LEVELS)) << "dimmable defaults to false";
  EXPECT_TRUE(has_feature(reg.get("DDEEFF")->features, device_feature::LEVELS));
}

TEST(DeviceRegistry, AnExplicitInversionOverridesTheKindsDefault) {
  DeviceRegistry reg;
  reg.add("AABBCC", {DeviceType::HORIZONTAL_AWNING, 0});
  reg.add("DDEEFF", {.type = DeviceType::HORIZONTAL_AWNING, .subtype = 0, .invert_override = false});
  reg.add("112233", {.type = DeviceType::ROLLER_SHUTTER, .subtype = 0, .invert_override = true});
  EXPECT_TRUE(reg.get("AABBCC")->inverted) << "a horizontal awning is inverted by default";
  EXPECT_FALSE(reg.get("DDEEFF")->inverted) << "`invert_position: false` wins over the default";
  EXPECT_TRUE(reg.get("112233")->inverted);
}

TEST(DeviceRegistry, PutResolvesTheStoredRecordsFeatures) {
  DeviceRegistry reg;
  IoDevice paired{};
  paired.type = DeviceType::HORIZONTAL_AWNING;
  paired.subtype = 0;
  reg.put("AABBCC", paired);
  EXPECT_TRUE(reg.get("AABBCC")->inverted);
  EXPECT_EQ(reg.get("AABBCC")->features, device_features(DeviceType::HORIZONTAL_AWNING, 0, DeviceModel::NONE));
}

TEST(DeviceRegistry, PutKeepsTheYamlOverridesOfTheRecordItReplaces) {
  DeviceRegistry reg;
  reg.add("AABBCC", {.type = DeviceType::UNKNOWN,
                     .subtype = 0,
                     .entity_class = DeviceCapabilityClass::LIGHT,
                     .invert_override = true,
                     .dimmable = true});
  IoDevice paired{};
  paired.type = DeviceType::LIGHT;
  paired.subtype = 0;
  reg.put("AABBCC", paired);
  const IoDevice *dev = reg.get("AABBCC");
  EXPECT_TRUE(dev->inverted);
  EXPECT_TRUE(dev->dimmable);
  EXPECT_EQ(dev->entity_class, DeviceCapabilityClass::LIGHT);
  EXPECT_TRUE(has_feature(dev->features, device_feature::LEVELS));
}

TEST(DeviceRegistry, PutKeepsTheCoverPreferencesOfTheRecordItReplaces) {
  // A cover hands `optimistic_state:` and its travel speed over once at setup (the speed may change later from its
  // switch or select); a re-pair builds a fresh record, which must not fall back to the defaults until the next boot.
  DeviceRegistry reg;
  reg.add("AABBCC", {.type = DeviceType::ROLLER_SHUTTER,
                     .subtype = 0,
                     .optimistic_state = false,
                     .travel_speed = TravelSpeed::SILENT});
  IoDevice paired{};
  paired.type = DeviceType::ROLLER_SHUTTER;
  paired.subtype = 0;
  reg.put("AABBCC", paired);
  const IoDevice *dev = reg.get("AABBCC");
  ASSERT_NE(dev, nullptr);
  EXPECT_FALSE(dev->optimistic_state);
  EXPECT_EQ(dev->travel_speed, TravelSpeed::SILENT);
}

TEST(DeviceRegistry, AnOptedInCoverKeepsItsLockReadThroughAPut) {
  // `automation_lock: true` is handed over once at setup; a re-pair builds a fresh record that must not lose it.
  DeviceRegistry reg;
  reg.add("AABBCC", {.type = DeviceType::ROLLER_SHUTTER, .automation_lock_read = true});
  reg.add("DDEEFF", {.type = DeviceType::ROLLER_SHUTTER});
  ASSERT_TRUE(reg.get("AABBCC")->automation_lock_read);
  EXPECT_FALSE(reg.get("DDEEFF")->automation_lock_read) << "no opt-in, no read";

  IoDevice paired{};
  paired.type = DeviceType::ROLLER_SHUTTER;
  reg.put("AABBCC", paired);
  reg.put("DDEEFF", paired);

  EXPECT_TRUE(reg.get("AABBCC")->automation_lock_read);
  EXPECT_FALSE(reg.get("DDEEFF")->automation_lock_read);
}

TEST(DeviceRegistry, PutKeepsLowPowerWhenEitherRecordSaysSo) {
  // `low_power: true` from the YAML must survive a re-pair, whose fresh record leaves it false; a re-pair whose
  // discovery reported a low-power device keeps that too. Neither side can switch the other's true off.
  DeviceRegistry reg;
  reg.add("AABBCC", {.type = DeviceType::ROLLER_SHUTTER, .subtype = 0, .low_power = true});
  IoDevice paired{};
  paired.type = DeviceType::ROLLER_SHUTTER;
  reg.put("AABBCC", paired);
  ASSERT_NE(reg.get("AABBCC"), nullptr);
  EXPECT_TRUE(reg.get("AABBCC")->low_power) << "the YAML declaration survives the re-pair";

  reg.add("DDEEFF", {.type = DeviceType::ROLLER_SHUTTER, .subtype = 0});
  IoDevice discovered{};
  discovered.type = DeviceType::ROLLER_SHUTTER;
  discovered.low_power = true;
  reg.put("DDEEFF", discovered);
  ASSERT_NE(reg.get("DDEEFF"), nullptr);
  EXPECT_TRUE(reg.get("DDEEFF")->low_power) << "a low-power device found by discovery stays low-power";

  reg.add("112233", {.type = DeviceType::ROLLER_SHUTTER, .subtype = 0});
  reg.put("112233", paired);
  ASSERT_NE(reg.get("112233"), nullptr);
  EXPECT_FALSE(reg.get("112233")->low_power) << "neither side says low power";
}

// The band's low-power default (ADR 0132): a device that declares no `low_power:` takes it, a declared value stands.

TEST(DeviceRegistry, ADeviceThatDeclaresNoLowPowerTakesTheBandsDefault) {
  DeviceRegistry reg;
  reg.set_low_power_default(true);
  reg.add("AABBCC", {.type = DeviceType::ROLLER_SHUTTER, .subtype = 0});
  ASSERT_NE(reg.get("AABBCC"), nullptr);
  EXPECT_TRUE(reg.get("AABBCC")->low_power);
  EXPECT_EQ(reg.low_power_source("AABBCC"), LowPowerSource::BAND_DEFAULT);

  DeviceRegistry mains_band;  // the 868 MHz default: not low-power
  mains_band.add("AABBCC", {.type = DeviceType::ROLLER_SHUTTER, .subtype = 0});
  EXPECT_FALSE(mains_band.get("AABBCC")->low_power);
  EXPECT_EQ(mains_band.low_power_source("AABBCC"), LowPowerSource::BAND_DEFAULT);
}

TEST(DeviceRegistry, ADeclaredLowPowerFalseStandsAgainstABandThatDefaultsToLowPower) {
  DeviceRegistry reg;
  reg.set_low_power_default(true);
  reg.add("AABBCC", {.type = DeviceType::ROLLER_SHUTTER, .subtype = 0, .low_power = false});
  EXPECT_FALSE(reg.get("AABBCC")->low_power);
  EXPECT_EQ(reg.low_power_source("AABBCC"), LowPowerSource::DECLARED);
}

TEST(DeviceRegistry, ADeclaredLowPowerTrueStandsOnABandThatDoesNotDefaultToIt) {
  DeviceRegistry reg;
  reg.add("AABBCC", {.type = DeviceType::ROLLER_SHUTTER, .subtype = 0, .low_power = true});
  EXPECT_TRUE(reg.get("AABBCC")->low_power);
  EXPECT_EQ(reg.low_power_source("AABBCC"), LowPowerSource::DECLARED);
}

TEST(DeviceRegistry, ADeviceRegisteredBeforeTheDefaultWasSetKeepsItsValue) {
  DeviceRegistry reg;
  reg.add("AABBCC", {.type = DeviceType::ROLLER_SHUTTER, .subtype = 0});
  reg.set_low_power_default(true);
  EXPECT_FALSE(reg.get("AABBCC")->low_power);
}

TEST(DeviceRegistry, APairedDeviceWithoutAStoredRecordTakesTheBandsDefaultAndDiscoveryStillSetsIt) {
  DeviceRegistry reg;
  reg.set_low_power_default(true);
  IoDevice paired{};
  paired.type = DeviceType::ROLLER_SHUTTER;
  reg.put("AABBCC", paired);
  EXPECT_TRUE(reg.get("AABBCC")->low_power) << "no record: the band's default is added";

  DeviceRegistry mains_band;
  mains_band.put("AABBCC", paired);
  EXPECT_FALSE(mains_band.get("AABBCC")->low_power) << "a default of false adds nothing";
  IoDevice discovered = paired;
  discovered.low_power = true;
  mains_band.put("DDEEFF", discovered);
  EXPECT_TRUE(mains_band.get("DDEEFF")->low_power) << "a discovery that reports a low-power device still sets it";
}

TEST(DeviceRegistry, AnUndeclaredDeviceThatDiscoveryReportsLowPowerIsNoLongerOnTheBandsDefault) {
  DeviceRegistry reg;
  reg.add("AABBCC", {.type = DeviceType::ROLLER_SHUTTER, .subtype = 0});
  IoDevice discovered{};
  discovered.type = DeviceType::ROLLER_SHUTTER;
  discovered.low_power = true;
  reg.put("AABBCC", discovered);
  EXPECT_TRUE(reg.get("AABBCC")->low_power);
  EXPECT_EQ(reg.low_power_source("AABBCC"), LowPowerSource::DECLARED);
}

TEST(DeviceRegistry, ARePairKeepsADeclaredFalseOnABandThatDefaultsToLowPower) {
  DeviceRegistry reg;
  reg.set_low_power_default(true);
  reg.add("AABBCC", {.type = DeviceType::ROLLER_SHUTTER, .subtype = 0, .low_power = false});
  IoDevice paired{};
  paired.type = DeviceType::ROLLER_SHUTTER;
  reg.put("AABBCC", paired);
  EXPECT_FALSE(reg.get("AABBCC")->low_power)
      << "the declaration is the record's: the default is added only without one";
}

TEST(DeviceRegistry, PutKeepsTheTemperatureRangeOfTheRecordItReplaces) {
  // The climate entity hands the YAML `min_temperature:` / `max_temperature:` over once at setup; a re-pair builds a
  // fresh record, which must not fall back to the default range until the next boot.
  DeviceRegistry reg;
  reg.add("AABBCC", {.type = DeviceType::HEATING_TEMPERATURE_INTERFACE, .subtype = 0});
  IoDevice *declared = reg.get("AABBCC");
  ASSERT_NE(declared, nullptr);
  declared->temperature_range_min_c = 5.0F;
  declared->temperature_range_max_c = 30.0F;
  IoDevice paired{};
  paired.type = DeviceType::HEATING_TEMPERATURE_INTERFACE;
  paired.subtype = 0;
  reg.put("AABBCC", paired);
  const IoDevice *dev = reg.get("AABBCC");
  ASSERT_NE(dev, nullptr);
  EXPECT_FLOAT_EQ(dev->temperature_range_min_c, 5.0F);
  EXPECT_FLOAT_EQ(dev->temperature_range_max_c, 30.0F);
}

TEST(DeviceRegistry, PutKeepsTheRunLengthsTheUserSetOnTheRecordItReplaces) {
  // The entity that shows a run length hands it over once at setup; a re-pair must not make the next run last the
  // maximum until the next boot.
  DeviceRegistry reg;
  reg.add("AABBCC", {.type = DeviceType::ELECTRICAL_HEATER, .subtype = 1, .model = DeviceModel::TOWEL_DRYER});
  set_run_length_setting(*reg.get("AABBCC"), DeviceReading::BOOST_DURATION, 20.0F);
  IoDevice paired{};
  paired.type = DeviceType::ELECTRICAL_HEATER;
  paired.subtype = 1;

  reg.put("AABBCC", paired);

  EXPECT_EQ(run_length_setting(*reg.get("AABBCC"), DeviceReading::BOOST_DURATION), std::optional<float>(20.0F));
}

TEST(DeviceRegistry, PutKeepsTheWholeReadingStoreOfTheRecordItReplaces) {
  DeviceRegistry reg;
  reg.add("AABBCC", {.type = DeviceType::ELECTRICAL_HEATER, .subtype = 1, .model = DeviceModel::TOWEL_DRYER});
  IoDevice *held = reg.get("AABBCC");
  // Values from every kind of source, and both flags: a pairing that replaces the record resets none of them.
  test::store_reading(*held, DeviceRegister::ROOM_TEMPERATURE, 20.5F);
  test::store_reading(*held, DeviceReading::HEATING_LEVEL, heating_level::ECO);
  held->reading_values.store(reading_slot(DeviceReading::ENERGY_TOTAL), 3262.0F);
  ask_register_reading(*held, DeviceRegister::CENTRAL_HEATING_MODE);
  ask_register_reading(*held, DeviceRegister::OCCUPANCY_DETECTION);
  mark_register_reading_absent(*held, DeviceRegister::OCCUPANCY_DETECTION);
  esphome::home_io_control::store_reading(*held, {DeviceReading::ATLANTIC_ZONE_TEMPERATURE, 2}, 18.5F);
  IoDevice paired{};
  paired.type = DeviceType::ELECTRICAL_HEATER;
  paired.subtype = 1;
  reg.put("AABBCC", paired);
  const IoDevice &kept = *reg.get("AABBCC");
  EXPECT_FLOAT_EQ(test::number_read(kept, DeviceReading::ROOM_TEMPERATURE), 20.5F)
      << "a register value stays, so the card does not go blank after a re-pair";
  EXPECT_EQ(test::wire_read(kept, DeviceReading::HEATING_LEVEL), heating_level::ECO) << "a status value stays";
  EXPECT_EQ(reading_value(kept, DeviceReading::ENERGY_TOTAL), 3262.0F) << "and so does a data-object value";
  EXPECT_EQ(test::read_state(kept, DeviceRegister::CENTRAL_HEATING_MODE), test::ReadState::ASKED)
      << "the YAML's sensor still asks for the read after pairing replaces the record";
  EXPECT_EQ(test::read_state(kept, DeviceRegister::OCCUPANCY_DETECTION), test::ReadState::ABSENT)
      << "and a register the heater lacks stays unasked";
  EXPECT_EQ(reading_value(kept, {DeviceReading::ATLANTIC_ZONE_TEMPERATURE, 2}), 18.5F) << "a further zone's value too";
}

TEST(DeviceRegistry, SizeReflectsRegistrationCount) {
  DeviceRegistry reg;
  EXPECT_EQ(reg.size(), 0u);
  reg.add("AA1122");
  EXPECT_EQ(reg.size(), 1u);
  reg.add("BB3344");
  EXPECT_EQ(reg.size(), 2u);
}

// --- put (upsert) ---

TEST(DeviceRegistry, PutInsertsDevice) {
  DeviceRegistry reg;
  IoDevice dev{};
  dev.type = DeviceType::WINDOW_OPENER;
  reg.put("CC5566", dev);
  IoDevice *stored = reg.get("CC5566");
  ASSERT_NE(stored, nullptr);
  EXPECT_EQ(stored->type, DeviceType::WINDOW_OPENER);
}

TEST(DeviceRegistry, PutOverwritesExistingEntry) {
  DeviceRegistry reg;
  reg.add("DD7788");
  IoDevice replacement{};
  replacement.type = DeviceType::VERTICAL_EXTERIOR_AWNING;
  reg.put("DD7788", replacement);
  IoDevice *stored = reg.get("DD7788");
  ASSERT_NE(stored, nullptr);
  EXPECT_EQ(stored->type, DeviceType::VERTICAL_EXTERIOR_AWNING);
}

// --- callback fan-out (notify) ---

TEST(DeviceRegistry, NotifyFiresRegisteredCallback) {
  DeviceRegistry reg;
  reg.add("EE9900");

  std::string notified_id;
  int call_count = 0;
  reg.subscribe([&](const std::string &id, const IoDevice &) {
    notified_id = id;
    ++call_count;
  });

  reg.notify("EE9900");
  EXPECT_EQ(call_count, 1);
  EXPECT_EQ(notified_id, "EE9900");
}

TEST(DeviceRegistry, NotifyFiresMultipleCallbacks) {
  DeviceRegistry reg;
  reg.add("FF1122");

  int count_a = 0;
  int count_b = 0;
  reg.subscribe([&](const std::string &, const IoDevice &) { ++count_a; });
  reg.subscribe([&](const std::string &, const IoDevice &) { ++count_b; });

  reg.notify("FF1122");
  EXPECT_EQ(count_a, 1);
  EXPECT_EQ(count_b, 1);
}

TEST(DeviceRegistry, NotifyPassesCurrentDeviceState) {
  DeviceRegistry reg;
  reg.add("AA0011");
  IoDevice *dev = reg.get("AA0011");
  ASSERT_NE(dev, nullptr);
  dev->position = 75;

  uint8_t seen_pos = 0;
  reg.subscribe([&](const std::string &, const IoDevice &d) { seen_pos = d.position; });

  reg.notify("AA0011");
  EXPECT_EQ(seen_pos, 75);
}

TEST(DeviceRegistry, NotifyOnUnknownIdIsNoop) {
  DeviceRegistry reg;
  int call_count = 0;
  reg.subscribe([&](const std::string &, const IoDevice &) { ++call_count; });
  reg.notify("ZZZZZZ");  // not registered — must not crash or fire callback
  EXPECT_EQ(call_count, 0);
}

// --- linked remote lookup ---

TEST(DeviceRegistry, LinkedDevicesReturnsList) {
  DeviceRegistry reg;
  reg.add_linked_remote("REMOTE1", "DEVICE1");
  reg.add_linked_remote("REMOTE1", "DEVICE2");

  const std::vector<std::string> *linked = reg.linked_devices("REMOTE1");
  ASSERT_NE(linked, nullptr);
  ASSERT_EQ(linked->size(), 2u);
  EXPECT_EQ((*linked)[0], "DEVICE1");
  EXPECT_EQ((*linked)[1], "DEVICE2");
}

TEST(DeviceRegistry, LinkedDevicesReturnsNullptrForUnknownRemote) {
  DeviceRegistry reg;
  EXPECT_EQ(reg.linked_devices("UNKNOWN_REMOTE"), nullptr);
}

TEST(DeviceRegistry, LinkedRemoteCountReflectsEntries) {
  DeviceRegistry reg;
  EXPECT_EQ(reg.linked_remote_count(), 0u);
  reg.add_linked_remote("R1", "D1");
  EXPECT_EQ(reg.linked_remote_count(), 1u);
  reg.add_linked_remote("R2", "D2");
  EXPECT_EQ(reg.linked_remote_count(), 2u);
}

TEST(DeviceRegistry, ForEachLinkedRemoteVisitsAllEntries) {
  DeviceRegistry reg;
  reg.add_linked_remote("RA", "DA");
  reg.add_linked_remote("RB", "DB1");
  reg.add_linked_remote("RB", "DB2");

  std::map<std::string, std::vector<std::string>> collected;
  reg.for_each_linked_remote(
      [&](const std::string &remote, const std::vector<std::string> &devices) { collected[remote] = devices; });

  ASSERT_EQ(collected.size(), 2u);
  ASSERT_EQ(collected["RA"].size(), 1u);
  EXPECT_EQ(collected["RA"][0], "DA");
  ASSERT_EQ(collected["RB"].size(), 2u);
  EXPECT_EQ(collected["RB"][0], "DB1");
  EXPECT_EQ(collected["RB"][1], "DB2");
}

// --- optimistic overlay: writers keep predictions off the observed fields ---

// §7.1 — apply_optimistic_target() writes only the overlay.
TEST(DeviceRegistry, ApplyOptimisticTargetSetsOverlayAndLeavesObservationUntouched) {
  DeviceRegistry reg;
  reg.add("ABC123", {DeviceType::ROLLER_SHUTTER, 0});

  EXPECT_TRUE(reg.apply_optimistic_target("ABC123", 75.0f));

  const IoDevice *dev = reg.get("ABC123");
  ASSERT_NE(dev, nullptr);
  EXPECT_FLOAT_EQ(dev->optimistic.target, 75.0f);
  EXPECT_EQ(dev->optimistic.motion, OptimisticState::Motion::MOVING);
  EXPECT_FLOAT_EQ(effective_target(*dev), 75.0f);
  EXPECT_FALSE(effective_is_stopped(*dev));
  EXPECT_EQ(dev->target, UNKNOWN_POSITION) << "a prediction must not be written into the observed target";
  EXPECT_TRUE(dev->is_stopped) << "a prediction must not be written into the observed is_stopped";
}

// The hub's own prediction is NOT moving evidence: it is applied before the command is even sent
// (IOHomeCover::control()), so stamping it would make a resting low-power receiver look awake to
// the command that starts it (see note_moving_evidence()).
TEST(DeviceRegistry, OptimisticPredictionsDoNotStampMovingEvidence) {
  esphome::test_clock::ManualClock clock(5000);
  DeviceRegistry reg;
  reg.add("ABC123", {DeviceType::ROLLER_SHUTTER, 0});

  ASSERT_TRUE(reg.apply_optimistic_target("ABC123", 75.0f));
  EXPECT_EQ(reg.get("ABC123")->last_moving_evidence_ms, 0u) << "a prediction is not evidence of movement";

  ASSERT_TRUE(reg.apply_optimistic_stop("ABC123"));
  EXPECT_EQ(reg.get("ABC123")->last_moving_evidence_ms, 0u);
}

// §7.2 — apply_optimistic_stop() predicts STOPPED without touching observations, and in
// particular without discarding a wire-reported target that happens to be present.
TEST(DeviceRegistry, ApplyOptimisticStopPredictsStoppedAndLeavesObservationUntouched) {
  DeviceRegistry reg;
  reg.add("ABC123", {DeviceType::ROLLER_SHUTTER, 0});

  IoDevice *dev = reg.get("ABC123");
  ASSERT_NE(dev, nullptr);
  dev->target = 60.0f;                           // a genuine wire-reported target...
  dev->position = 55.0f;                         // ...and position...
  dev->is_stopped = false;                       // ...and movement state
  reg.apply_optimistic_target("ABC123", 75.0f);  // a standing target prediction to withdraw

  EXPECT_TRUE(reg.apply_optimistic_stop("ABC123"));

  EXPECT_EQ(dev->optimistic.motion, OptimisticState::Motion::STOPPED);
  EXPECT_EQ(dev->optimistic.target, UNKNOWN_POSITION) << "the standing target prediction is withdrawn by the stop";
  EXPECT_TRUE(effective_is_stopped(*dev)) << "a predicted stop must read as stopped, or the HA cover UI keeps "
                                             "animating movement";
  EXPECT_FLOAT_EQ(dev->target, 60.0f) << "a wire-reported target must survive a predicted stop";
  EXPECT_FLOAT_EQ(dev->position, 55.0f) << "observed position untouched";
  EXPECT_FALSE(dev->is_stopped) << "the prediction must not be written into the observed is_stopped";
}

// §7.3 — apply_optimistic_tilt() writes only the overlay, leaving a wire-reported slat angle intact.
TEST(DeviceRegistry, ApplyOptimisticTiltSetsOverlayAndLeavesObservationUntouched) {
  DeviceRegistry reg;
  reg.add("ABC123", {DeviceType::INTERIOR_VENETIAN_BLIND, 0});

  IoDevice *dev = reg.get("ABC123");
  ASSERT_NE(dev, nullptr);
  dev->tilt = 15.0f;  // a genuine wire-reported slat angle the prediction must not overwrite

  EXPECT_TRUE(reg.apply_optimistic_tilt("ABC123", 83.0f));

  EXPECT_FLOAT_EQ(dev->optimistic.tilt, 83.0f);
  EXPECT_FLOAT_EQ(effective_tilt(*dev), 83.0f);
  EXPECT_EQ(dev->optimistic.motion, OptimisticState::Motion::NONE)
      << "a tilt-only command does not move the main position, so it must not predict motion";
  EXPECT_EQ(dev->optimistic.target, UNKNOWN_POSITION) << "optimistic tilt must not invent a position target";
  EXPECT_FLOAT_EQ(dev->tilt, 15.0f) << "a prediction must not be written into the observed tilt";
  EXPECT_EQ(dev->position, UNKNOWN_POSITION) << "optimistic tilt must not touch the reported position";
  EXPECT_TRUE(dev->is_stopped) << "optimistic tilt must not touch the observed is_stopped";
}

TEST(DeviceRegistry, ApplyOptimisticTargetOnUnknownDeviceReturnsFalseWithoutCrashing) {
  DeviceRegistry reg;
  EXPECT_FALSE(reg.apply_optimistic_target("UNKNOWN1", 50.0f));
}

TEST(DeviceRegistry, ApplyOptimisticStopOnUnknownDeviceReturnsFalseWithoutCrashing) {
  DeviceRegistry reg;
  EXPECT_FALSE(reg.apply_optimistic_stop("UNKNOWN1"));
}

TEST(DeviceRegistry, ApplyOptimisticTiltNoOpForNonTiltDevice) {
  DeviceRegistry reg;
  reg.add("ABC123", {DeviceType::ROLLER_SHUTTER, 0});

  EXPECT_FALSE(reg.apply_optimistic_tilt("ABC123", 83.0f)) << "a roller shutter rejects the tilt command anyway; "
                                                              "showing an angle no poll will ever confirm is worse "
                                                              "than showing none";

  const IoDevice *dev = reg.get("ABC123");
  ASSERT_NE(dev, nullptr);
  EXPECT_EQ(dev->optimistic.tilt, UNKNOWN_POSITION);
  EXPECT_EQ(dev->tilt, UNKNOWN_POSITION);
}

TEST(DeviceRegistry, ApplyOptimisticTiltOnUnknownDeviceReturnsFalseWithoutCrashing) {
  DeviceRegistry reg;
  EXPECT_FALSE(reg.apply_optimistic_tilt("UNKNOWN1", 50.0f));
}

TEST(DeviceRegistry, OptimisticNoOpWhenOptimisticStateDisabled) {
  DeviceRegistry reg;
  reg.add("ABC123", {.type = DeviceType::INTERIOR_VENETIAN_BLIND, .subtype = 0, .optimistic_state = false});

  EXPECT_FALSE(reg.apply_optimistic_target("ABC123", 75.0f));
  EXPECT_FALSE(reg.apply_optimistic_stop("ABC123"));
  EXPECT_FALSE(reg.apply_optimistic_tilt("ABC123", 83.0f));

  const IoDevice *dev = reg.get("ABC123");
  ASSERT_NE(dev, nullptr);
  EXPECT_TRUE(dev->optimistic.empty()) << "optimistic_state=false must leave the overlay empty";
  EXPECT_EQ(dev->target, UNKNOWN_POSITION) << "optimistic_state=false must leave observed target untouched";
  EXPECT_EQ(dev->tilt, UNKNOWN_POSITION) << "optimistic_state=false must leave observed tilt untouched";
}

// --- optimistic overlay: rollback lifecycle ---

// §7.4 — rollback_optimistic() withdraws every axis and is idempotent.
TEST(DeviceRegistry, RollbackOptimisticWithdrawsBothAxesThenNoOps) {
  DeviceRegistry reg;
  reg.add("ABC123", {DeviceType::INTERIOR_VENETIAN_BLIND, 0});
  reg.apply_optimistic_target("ABC123", 75.0f);
  reg.apply_optimistic_tilt("ABC123", 83.0f);

  EXPECT_TRUE(reg.rollback_optimistic("ABC123"));

  const IoDevice *dev = reg.get("ABC123");
  ASSERT_NE(dev, nullptr);
  EXPECT_TRUE(dev->optimistic.empty());
  EXPECT_EQ(effective_target(*dev), UNKNOWN_POSITION);
  EXPECT_EQ(effective_tilt(*dev), UNKNOWN_POSITION);
  EXPECT_TRUE(effective_is_stopped(*dev)) << "with no prediction, the effective value falls back to the observation";

  EXPECT_FALSE(reg.rollback_optimistic("ABC123")) << "a second rollback has nothing to withdraw";
}

// §7.5 — rollback on an optimistic_state:false device is a no-op (overlay never filled).
TEST(DeviceRegistry, RollbackOptimisticOnOptimisticDisabledDeviceReturnsFalse) {
  DeviceRegistry reg;
  reg.add("ABC123", {.type = DeviceType::ROLLER_SHUTTER, .subtype = 0, .optimistic_state = false});
  reg.apply_optimistic_target("ABC123", 75.0f);  // no-op

  EXPECT_FALSE(reg.rollback_optimistic("ABC123"));
}

// A failed restorable STOP brings back the movement prediction it replaced: the device keeps
// travelling, and one that reports nothing mid-travel has no observation that carries the direction.
TEST(DeviceRegistry, RollbackOfRestorableStopRestoresReplacedMovement) {
  DeviceRegistry reg;
  reg.add("ABC123", {DeviceType::ROLLER_SHUTTER, 0});
  ASSERT_TRUE(reg.apply_optimistic_target("ABC123", 100.0f));
  ASSERT_TRUE(reg.apply_optimistic_stop("ABC123", /*restorable=*/true));
  ASSERT_TRUE(reg.apply_optimistic_stop("ABC123", /*restorable=*/true))
      << "a repeated STOP keeps the first one's stash";

  EXPECT_TRUE(reg.rollback_optimistic("ABC123", /*failed_stop=*/true));

  const IoDevice *dev = reg.get("ABC123");
  ASSERT_NE(dev, nullptr);
  EXPECT_EQ(dev->optimistic.motion, OptimisticState::Motion::MOVING);
  EXPECT_FLOAT_EQ(dev->optimistic.target, 100.0f);
  EXPECT_FALSE(dev->optimistic.stop_replaced_movement) << "the stash is spent by the restore";
  EXPECT_FALSE(effective_is_stopped(*dev));

  EXPECT_TRUE(reg.rollback_optimistic("ABC123")) << "the restored movement belongs to the earlier command";
  EXPECT_TRUE(dev->optimistic.empty()) << "a second rollback withdraws it like any other prediction";
}

// Every path that makes a rollback of the STOP impossible or meaningless drops the stash, so a later
// unrelated rollback can never resurrect the old movement.
TEST(DeviceRegistry, ReplacedMovementIsForgottenWhenNoLongerRestorable) {
  DeviceRegistry reg;
  reg.add("ABC123", {DeviceType::ROLLER_SHUTTER, 0});
  IoDevice *dev = reg.get("ABC123");
  ASSERT_NE(dev, nullptr);

  // Not restorable: an overheard remote's STOP cannot fail from the hub's side.
  reg.apply_optimistic_target("ABC123", 100.0f);
  reg.apply_optimistic_stop("ABC123");
  EXPECT_FALSE(dev->optimistic.stop_replaced_movement);

  // Nothing to replace: a STOP with no movement prediction stashes nothing.
  dev->optimistic.clear();
  reg.apply_optimistic_stop("ABC123", /*restorable=*/true);
  EXPECT_FALSE(dev->optimistic.stop_replaced_movement);

  // Confirmed: the device accepted the STOP.
  reg.apply_optimistic_target("ABC123", 100.0f);
  reg.apply_optimistic_stop("ABC123", /*restorable=*/true);
  ASSERT_TRUE(dev->optimistic.stop_replaced_movement);
  reg.confirm_optimistic_stop("ABC123");
  EXPECT_FALSE(dev->optimistic.stop_replaced_movement);
  EXPECT_EQ(dev->optimistic.motion, OptimisticState::Motion::STOPPED) << "confirming keeps the stop prediction";

  // Superseded by a new command's prediction.
  reg.apply_optimistic_target("ABC123", 100.0f);
  reg.apply_optimistic_stop("ABC123", /*restorable=*/true);
  reg.apply_optimistic_target("ABC123", 20.0f);
  EXPECT_FALSE(dev->optimistic.stop_replaced_movement);

  // Superseded by an observation.
  reg.apply_optimistic_stop("ABC123", /*restorable=*/true);
  ASSERT_TRUE(dev->optimistic.stop_replaced_movement);
  dev->optimistic.clear_position();
  EXPECT_FALSE(dev->optimistic.stop_replaced_movement);
  EXPECT_TRUE(dev->optimistic.empty());

  reg.confirm_optimistic_stop("UNKNOWN1");  // no-op, must not crash
}

// A different command failing while a STOP is still queued (e.g. a tilt dispatched first) must not
// resurrect the movement: that belongs to the STOP's own outcome. It withdraws everything, as any
// failed command does.
TEST(DeviceRegistry, NonStopFailureDoesNotRestoreMovementAStopReplaced) {
  DeviceRegistry reg;
  reg.add("ABC123", {DeviceType::INTERIOR_VENETIAN_BLIND, 0});
  reg.apply_optimistic_target("ABC123", 100.0f);
  reg.apply_optimistic_stop("ABC123", /*restorable=*/true);
  reg.apply_optimistic_tilt("ABC123", 50.0f);

  EXPECT_TRUE(reg.rollback_optimistic("ABC123"));

  const IoDevice *dev = reg.get("ABC123");
  ASSERT_NE(dev, nullptr);
  EXPECT_TRUE(dev->optimistic.empty()) << "no movement comes back, and the failed tilt's prediction is gone";
}

TEST(DeviceRegistry, RollbackOptimisticOnUnknownDeviceReturnsFalseWithoutCrashing) {
  DeviceRegistry reg;
  EXPECT_FALSE(reg.rollback_optimistic("UNKNOWN1"));
}

// §7.6 — effective_*() prefer the prediction, fall back to the observation.
TEST(DeviceRegistry, EffectiveAccessorsPreferPredictionOtherwiseObservation) {
  IoDevice dev{};
  dev.target = 10.0f;
  dev.tilt = 20.0f;
  dev.is_stopped = false;

  // Empty overlay: the observation shows through.
  EXPECT_FLOAT_EQ(effective_target(dev), 10.0f);
  EXPECT_FLOAT_EQ(effective_tilt(dev), 20.0f);
  EXPECT_FALSE(effective_is_stopped(dev));

  // Predictions override, per axis.
  dev.optimistic.target = 90.0f;
  dev.optimistic.tilt = 5.0f;
  dev.optimistic.motion = OptimisticState::Motion::STOPPED;
  EXPECT_FLOAT_EQ(effective_target(dev), 90.0f);
  EXPECT_FLOAT_EQ(effective_tilt(dev), 5.0f);
  EXPECT_TRUE(effective_is_stopped(dev)) << "Motion::STOPPED overrides an observed is_stopped == false";

  // Motion::MOVING overrides an observed is_stopped == true.
  dev.is_stopped = true;
  dev.optimistic.motion = OptimisticState::Motion::MOVING;
  EXPECT_FALSE(effective_is_stopped(dev));
}

// --- linked remote class lookup ---

TEST(DeviceRegistry, LinkedDevicesForClassReturnsAllSameTypeDevices) {
  DeviceRegistry reg;
  reg.add_linked_remote_class(DeviceType::VERTICAL_EXTERIOR_AWNING, "DEVICE1");
  reg.add_linked_remote_class(DeviceType::VERTICAL_EXTERIOR_AWNING, "DEVICE2");

  const std::vector<std::string> *linked = reg.linked_devices_for_class(DeviceType::VERTICAL_EXTERIOR_AWNING);
  ASSERT_NE(linked, nullptr);
  ASSERT_EQ(linked->size(), 2u);
  EXPECT_EQ((*linked)[0], "DEVICE1");
  EXPECT_EQ((*linked)[1], "DEVICE2");
}

TEST(DeviceRegistry, LinkedDevicesForClassReturnsNullptrForUnknownClass) {
  DeviceRegistry reg;
  reg.add_linked_remote_class(DeviceType::VERTICAL_EXTERIOR_AWNING, "DEVICE1");
  EXPECT_EQ(reg.linked_devices_for_class(DeviceType::ROLLER_SHUTTER), nullptr)
      << "a class with no linked devices must not be confused with a different registered class";
}

TEST(DeviceRegistry, IdLinkingAndClassLinkingAreIndependentMaps) {
  DeviceRegistry reg;
  reg.add_linked_remote("REMOTE1", "DEVICE1");
  reg.add_linked_remote_class(DeviceType::VERTICAL_EXTERIOR_AWNING, "DEVICE1");

  const std::vector<std::string> *by_id = reg.linked_devices("REMOTE1");
  const std::vector<std::string> *by_class = reg.linked_devices_for_class(DeviceType::VERTICAL_EXTERIOR_AWNING);
  ASSERT_NE(by_id, nullptr);
  ASSERT_NE(by_class, nullptr);
  EXPECT_EQ((*by_id)[0], "DEVICE1");
  EXPECT_EQ((*by_class)[0], "DEVICE1")
      << "the same device may be linked both by remote id and by class; the two maps are independent";
}

// --- mutable iteration (begin/end) ---

TEST(DeviceRegistry, RangeForIterationAllowsMutation) {
  DeviceRegistry reg;
  reg.add("111AAA");
  reg.add("222BBB");

  for (auto &pair : reg)
    pair.second.position = 42;

  EXPECT_EQ(reg.get("111AAA")->position, 42);
  EXPECT_EQ(reg.get("222BBB")->position, 42);
}

TEST(DeviceRegistry, APairingKeepsAHeatersInForceStateTogetherWithItsOtherReadings) {
  DeviceRegistry reg;
  reg.add("AABBCC", {.type = DeviceType::ELECTRICAL_HEATER, .subtype = 1});
  test::set_in_force_support(*reg.get("AABBCC"), InForceSupport::ABSENT);
  IoDevice paired{};
  paired.type = DeviceType::ELECTRICAL_HEATER;
  paired.subtype = 1;
  reg.put("AABBCC", paired);
  EXPECT_EQ(test::in_force_of(*reg.get("AABBCC")), InForceSupport::ABSENT)
      << "the same rule as every other reading: a re-pair keeps what the boot learned";
}
