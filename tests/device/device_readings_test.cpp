/// @file device_readings_test.cpp
/// @brief Tests for the table of named device readings: its rows, the lookup of a value per source kind, the
/// registers a reading makes the poll read, and the conditional reads of a towel dryer's runs.

#include "proto_commands.h"
#include "device_readings.h"
#include "device_heating_profiles.h"
#include "device_table_walk.h"
#include "reading_store.h"
#include "test_helpers.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <iterator>
#include <map>
#include <optional>
#include <ranges>
#include <set>
#include <string>
#include <utility>
#include <variant>
#include <vector>

using namespace esphome::home_io_control;

namespace {

/// A towel dryer whose temporary state has been read.
IoDevice readings_in_state(HeatingTemporaryState state) {
  IoDevice readings;
  test::store_reading(readings, DeviceRegister::TEMPORARY_STATE, static_cast<float>(state));
  return readings;
}

}  // namespace

// === A data-object reading ===

namespace {

constexpr DataObjectSource COUNTER_SLICE{
    .recipe = 0, .offset = 0x10, .first = 2, .length = 3, .codec = ValueCodec::MARKED_U16_BE, .max_value = 0};
/// A test table of the tests' own, with a slice that does not start at the first byte.
constexpr DeviceReadingRow DATA_TABLE[] = {{.name = "energy_total",
                                            .source = COUNTER_SLICE,
                                            .reading = DeviceReading::ENERGY_TOTAL,
                                            .poll = ReadingPoll::WHEN_ASKED,
                                            .feature = DeviceFeature::ENERGY_METER}};

}  // namespace

TEST(DeviceReadings, ADataObjectSliceIsDecodedFromItsByteRangeOfTheAnswer) {
  const std::vector<uint8_t> data = {0xAA, 0xBB, 0x80, 0x0C, 0xBE, 0xFF};
  EXPECT_EQ(decode_data_object_reading(COUNTER_SLICE, data), 3262.0F) << "the slice starts at byte 2, three long";
}

TEST(DeviceReadings, ADataObjectSliceWithNoValueOrBeyondTheDataIsNoValue) {
  EXPECT_FALSE(decode_data_object_reading(COUNTER_SLICE, std::vector<uint8_t>{0xAA, 0xBB, 0x81, 0xFF, 0xFF}));
  EXPECT_FALSE(decode_data_object_reading(COUNTER_SLICE, std::vector<uint8_t>{0xAA, 0xBB, 0x80, 0x0C}))
      << "a cut-off slice";
  EXPECT_FALSE(decode_data_object_reading(COUNTER_SLICE, std::vector<uint8_t>{0xAA}));
  EXPECT_FALSE(decode_data_object_reading(COUNTER_SLICE, std::vector<uint8_t>{}));
}

TEST(DeviceReadings, TheHeatPumpEnergyRowsReadTheirEntriesOfTheAtlanticRecipe) {
  // Issue #244: heating at offset 0x0023, hot water at 0x0025, the total at 0x0021 and cooling at 0x02D8, three bytes
  // each.
  const struct {
    DeviceReading reading;
    uint16_t offset;
  } cases[] = {{DeviceReading::HEAT_PUMP_HEATING_ENERGY, 0x0023},
               {DeviceReading::HEAT_PUMP_HOT_WATER_ENERGY, 0x0025},
               {DeviceReading::HEAT_PUMP_TOTAL_ENERGY, 0x0021},
               {DeviceReading::HEAT_PUMP_COOLING_ENERGY, 0x02D8}};
  for (const auto &c : cases) {
    const DeviceReadingRow *row = find_device_reading(c.reading);
    ASSERT_NE(row, nullptr);
    SCOPED_TRACE(row->name);
    const auto *source = std::get_if<DataObjectSource>(&row->source);
    ASSERT_NE(source, nullptr);
    EXPECT_EQ(source->recipe, TRANSFER_RECIPE_ATLANTIC_HEAT_PUMP);
    EXPECT_EQ(source->offset, c.offset);
    EXPECT_TRUE(transfer_recipe_allows_offset(TRANSFER_RECIPES[source->recipe], source->offset));
    EXPECT_EQ(row->feature, DeviceFeature::HEAT_PUMP_ENERGY);
    EXPECT_EQ(row->stale, ReadingStale::KEEP) << "a counter only grows";
    EXPECT_TRUE(reading_is_scheduled(*row));
  }
}

TEST(DeviceReadings, AHeatPumpCounterDecodesTheMarkedAnswerAndRefusesItsNoValuePattern) {
  const DeviceReadingRow *row = find_device_reading(DeviceReading::HEAT_PUMP_HOT_WATER_ENERGY);
  ASSERT_NE(row, nullptr);
  const auto &source = std::get<DataObjectSource>(row->source);
  // The TaHoma's read of the hot-water counter in issue #244.
  EXPECT_EQ(decode_data_object_reading(source, std::vector<uint8_t>{0x80, 0x24, 0xAC}), 9388.0F);
  EXPECT_FALSE(decode_data_object_reading(source, std::vector<uint8_t>{0x81, 0xFF, 0xFF})) << "the entry has no value";
}

TEST(DeviceReadings, AHeatPumpsTotalIsTheSumOfItsHeatingHotWaterAndCoolingCounters) {
  // The four counters one owner read in issue #244: 3769 = 2539 + 1135 + 95.
  const auto value_of = [](DeviceReading reading, const std::vector<uint8_t> &data) {
    return decode_data_object_reading(std::get<DataObjectSource>(find_device_reading(reading)->source), data)
        .value_or(-1);
  };
  const float total = value_of(DeviceReading::HEAT_PUMP_TOTAL_ENERGY, {0x80, 0x0E, 0xB9});
  const float cooling = value_of(DeviceReading::HEAT_PUMP_COOLING_ENERGY, {0x80, 0x00, 0x5F});
  EXPECT_EQ(total, 3769.0F);
  EXPECT_EQ(cooling, 95.0F);
  EXPECT_EQ(total - cooling, value_of(DeviceReading::HEAT_PUMP_HEATING_ENERGY, {0x80, 0x09, 0xEB}) +
                                 value_of(DeviceReading::HEAT_PUMP_HOT_WATER_ENERGY, {0x80, 0x04, 0x6F}));
}

TEST(DeviceReadings, TheHeatPumpOutdoorTemperatureRowReadsItsEntryAndDropsAStaleValue) {
  const DeviceReadingRow *row = find_device_reading(DeviceReading::HEAT_PUMP_OUTDOOR_TEMPERATURE);
  ASSERT_NE(row, nullptr);
  const auto *source = std::get_if<DataObjectSource>(&row->source);
  ASSERT_NE(source, nullptr);
  EXPECT_EQ(source->recipe, TRANSFER_RECIPE_ATLANTIC_HEAT_PUMP);
  EXPECT_EQ(source->offset, 0x019B);
  EXPECT_TRUE(transfer_recipe_allows_offset(TRANSFER_RECIPES[source->recipe], source->offset));
  EXPECT_EQ(row->feature, DeviceFeature::HEAT_PUMP_OUTDOOR_TEMPERATURE);
  EXPECT_EQ(row->stale, ReadingStale::DROP) << "a measurement is not shown stale";
  EXPECT_FLOAT_EQ(*decode_data_object_reading(*source, std::vector<uint8_t>{0x80, 0x00, 0x77}), 11.9F);
  EXPECT_FALSE(decode_data_object_reading(*source, std::vector<uint8_t>{0x81, 0xFF, 0xFF})) << "no value";
}

// === The temperatures a heat pump and a boiler share ===

namespace {

/// The three readings the Atlantic heat pump (22/1) and boiler (22/2) show through one row each.
constexpr DeviceReading SHARED_ATLANTIC_READINGS[] = {DeviceReading::ATLANTIC_ZONE_TEMPERATURE,
                                                      DeviceReading::ATLANTIC_HEATING_TARGET,
                                                      DeviceReading::ATLANTIC_HOT_WATER_TARGET};

IoDevice atlantic_appliance(uint8_t subtype) {
  IoDevice dev;
  test::set_kind(dev, DeviceType::HEAT_PUMP, subtype);
  return dev;
}

/// The data of the open at `offset` of the second step of `recipe`, as the hub builds it.
std::vector<uint8_t> second_open_of(uint8_t recipe, uint16_t offset) {
  IoFrame frame{};
  EXPECT_TRUE(create_transfer_open(frame, test::OWN_ID, test::DST_ID, TRANSFER_RECIPES[recipe].opens[1].object, offset,
                                   /*low_power=*/false, TRANSFER_RECIPES));
  return std::vector<uint8_t>(frame.data, frame.data + frame.data_len);
}

}  // namespace

TEST(DeviceReadings, HeatPumpHotWaterPresetsAreReadOnlyEntriesAndDoNotBelongToTheBoiler) {
  const IoDevice pump = atlantic_appliance(1);
  const IoDevice boiler = atlantic_appliance(2);
  struct Preset {
    DeviceReading reading;
    uint16_t offset;
    uint8_t raw;
    float value;
  };
  for (const Preset &preset : {Preset{DeviceReading::HEAT_PUMP_HOT_WATER_COMFORT_TARGET, 0x0101, 0x37, 55.0F},
                               Preset{DeviceReading::HEAT_PUMP_HOT_WATER_ECO_TARGET, 0x0102, 0x28, 40.0F}}) {
    const DeviceReadingRow *row = find_device_reading(preset.reading);
    ASSERT_NE(row, nullptr);
    SCOPED_TRACE(row->name);
    const auto &source = std::get<DataObjectSource>(row->source);
    EXPECT_EQ(source.recipe, TRANSFER_RECIPE_ATLANTIC_HEAT_PUMP);
    EXPECT_EQ(source.offset, preset.offset);
    EXPECT_EQ(source.codec, ValueCodec::MARKED_BYTE);
    EXPECT_TRUE(transfer_recipe_allows_offset(TRANSFER_RECIPES[source.recipe], source.offset));
    EXPECT_EQ(row->feature, DeviceFeature::HEAT_PUMP_HOT_WATER_PRESETS);
    EXPECT_EQ(row->stale, ReadingStale::KEEP);
    EXPECT_FALSE(row->write.has_value()) << "the heat pump's presets are read-only";
    EXPECT_TRUE(device_can_have_reading(pump, *row));
    EXPECT_FALSE(device_can_have_reading(boiler, *row));
    EXPECT_EQ(decode_data_object_reading(source, std::vector<uint8_t>{0x80, preset.raw}), preset.value);
    EXPECT_FALSE(decode_data_object_reading(source, std::vector<uint8_t>{0x81, 0xFF})) << "no value";
  }
  EXPECT_EQ(second_open_of(TRANSFER_RECIPE_ATLANTIC_HEAT_PUMP, 0x0101),
            (std::vector<uint8_t>{0x08, 0x0C, 0x00, 0x10, 0x02, 0x01, 0x01, 0x00, 0x00}));
  EXPECT_EQ(second_open_of(TRANSFER_RECIPE_ATLANTIC_HEAT_PUMP, 0x0102),
            (std::vector<uint8_t>{0x08, 0x0C, 0x00, 0x10, 0x02, 0x01, 0x02, 0x00, 0x00}));
}

TEST(DeviceReadings, TheZoneAndHotWaterTemperaturesAreOneRowEachForTheHeatPumpAndTheBoiler) {
  const IoDevice pump = atlantic_appliance(1);
  const IoDevice boiler = atlantic_appliance(2);
  for (const DeviceReading reading : SHARED_ATLANTIC_READINGS) {
    const DeviceReadingRow *row = find_device_reading(reading);
    ASSERT_NE(row, nullptr);
    EXPECT_EQ(row->feature, DeviceFeature::ATLANTIC_TEMPERATURES) << row->name;
    EXPECT_TRUE(device_can_have_reading(pump, *row)) << row->name;
    EXPECT_TRUE(device_can_have_reading(boiler, *row)) << row->name;
    EXPECT_EQ(device_reading_row(pump, reading), row) << "one row serves both kinds";
    EXPECT_EQ(device_reading_row(boiler, reading), row) << "one row serves both kinds";
  }
}

TEST(DeviceReadings, TheBoilerOnlyReadingsStayOffTheHeatPump) {
  const IoDevice pump = atlantic_appliance(1);
  for (const DeviceReading reading : {DeviceReading::BOILER_HEATING_MODE, DeviceReading::BOILER_ERROR_CODE}) {
    EXPECT_FALSE(device_can_have_reading(pump, *find_device_reading(reading)));
  }
}

TEST(DeviceReadings, BothUnitsReadTheSavedTargetsOfAZoneFromTheSameOffsetsThroughTheirOwnRecipe) {
  const IoDevice pump = atlantic_appliance(1);
  const IoDevice boiler = atlantic_appliance(2);
  for (const auto &[reading, offset] : {std::pair{DeviceReading::ATLANTIC_COMFORT_TARGET, 0x0089},
                                        std::pair{DeviceReading::ATLANTIC_ECO_TARGET, 0x009A}}) {
    const DeviceReadingRow *row = find_device_reading(reading);
    EXPECT_EQ(device_reading_row(pump, reading), row);
    EXPECT_EQ(device_reading_row(boiler, reading), row);
    ASSERT_TRUE(row->write);
    EXPECT_TRUE(row->write->after_read);
    const auto &source = std::get<DataObjectSource>(row->source);
    EXPECT_EQ(data_object_recipe(source, pump), TRANSFER_RECIPE_ATLANTIC_HEAT_PUMP);
    EXPECT_EQ(data_object_recipe(source, boiler), TRANSFER_RECIPE_ATLANTIC_BOILER);
    for (const uint8_t zone : {1, 2}) {
      EXPECT_EQ(data_object_offset(source, zone), offset + zone - 1);
      EXPECT_TRUE(transfer_recipe_allows_offset(TRANSFER_RECIPES[TRANSFER_RECIPE_ATLANTIC_HEAT_PUMP],
                                                data_object_offset(source, zone)))
          << "zone " << int(zone);
    }
  }
}

TEST(DeviceReadings, ASavedTargetOutsideTheHeatingRangeIsNoValueSoItAllowsNoWrite) {
  for (const DeviceReading reading : {DeviceReading::ATLANTIC_COMFORT_TARGET, DeviceReading::ATLANTIC_ECO_TARGET}) {
    const auto &source = std::get<DataObjectSource>(find_device_reading(reading)->source);
    const auto decode = [&source](std::vector<uint8_t> data) { return decode_data_object_reading(source, data); };
    EXPECT_EQ(decode({0x80, 0x00, 0xD7}), std::optional<float>(21.5F));
    EXPECT_EQ(decode({0x80, 0x00, 0x32}), std::optional<float>(5.0F));
    EXPECT_EQ(decode({0x80, 0x01, 0x5E}), std::optional<float>(35.0F));
    EXPECT_EQ(decode({0x80, 0x00, 0x00}), std::nullopt) << "an entry nobody uses";
    EXPECT_EQ(decode({0x80, 0x01, 0x5F}), std::nullopt);
    EXPECT_EQ(decode({0x00, 0x00, 0xD7}), std::nullopt) << "no value marker";
  }
}

TEST(DeviceReadings, EachKindReadsTheSharedTemperaturesThroughItsOwnRecipeAndTheSameTwoStepRequest) {
  const IoDevice pump = atlantic_appliance(1);
  const IoDevice boiler = atlantic_appliance(2);
  for (const DeviceReading reading : SHARED_ATLANTIC_READINGS) {
    const auto &source = std::get<DataObjectSource>(find_device_reading(reading)->source);
    SCOPED_TRACE(find_device_reading(reading)->name);
    const uint8_t pump_recipe = data_object_recipe(source, pump);
    const uint8_t boiler_recipe = data_object_recipe(source, boiler);
    EXPECT_EQ(pump_recipe, TRANSFER_RECIPE_ATLANTIC_HEAT_PUMP);
    EXPECT_EQ(boiler_recipe, TRANSFER_RECIPE_ATLANTIC_BOILER);
    // The heat pump's list allows the offset, as the boiler's does, and both recipes build the same two opens.
    EXPECT_TRUE(transfer_recipe_allows_offset(TRANSFER_RECIPES[pump_recipe], source.offset));
    EXPECT_TRUE(transfer_recipe_allows_offset(TRANSFER_RECIPES[boiler_recipe], source.offset));
    for (const size_t step : {size_t{0}, size_t{1}}) {
      IoFrame pump_open{};
      IoFrame boiler_open{};
      ASSERT_TRUE(create_transfer_open(pump_open, test::OWN_ID, test::DST_ID,
                                       TRANSFER_RECIPES[pump_recipe].opens[step].object, source.offset, false,
                                       TRANSFER_RECIPES));
      ASSERT_TRUE(create_transfer_open(boiler_open, test::OWN_ID, test::DST_ID,
                                       TRANSFER_RECIPES[boiler_recipe].opens[step].object, source.offset, false,
                                       TRANSFER_RECIPES));
      ASSERT_EQ(pump_open.data_len, boiler_open.data_len);
      EXPECT_EQ(0, std::memcmp(pump_open.data, boiler_open.data, pump_open.data_len)) << "open " << step;
    }
  }
  // Zone 1's room temperature as the heat pump's thermostats write it, and its target 0x00F0 + 1 (issue #244).
  EXPECT_EQ(second_open_of(TRANSFER_RECIPE_ATLANTIC_HEAT_PUMP, 0x018A),
            (std::vector<uint8_t>{0x08, 0x0C, 0x00, 0x10, 0x02, 0x01, 0x8A, 0x00, 0x00}));
  EXPECT_EQ(second_open_of(TRANSFER_RECIPE_ATLANTIC_HEAT_PUMP, 0x00F1),
            (std::vector<uint8_t>{0x08, 0x0C, 0x00, 0x10, 0x02, 0x00, 0xF1, 0x00, 0x00}));
}

TEST(DeviceReadings, AHeatPumpsSharedTemperaturesDecodeLikeTheBoilersAndKeepTheTargetRange) {
  const auto source_of = [](DeviceReading reading) {
    return std::get<DataObjectSource>(find_device_reading(reading)->source);
  };
  // Signed tenths after the marker byte: `80 00 B8` is 18.4, `80 FF 9C` is -10.0 (a room below zero).
  EXPECT_FLOAT_EQ(*decode_data_object_reading(source_of(DeviceReading::ATLANTIC_ZONE_TEMPERATURE),
                                              std::vector<uint8_t>{0x80, 0x00, 0xB8}),
                  18.4F);
  EXPECT_FLOAT_EQ(*decode_data_object_reading(source_of(DeviceReading::ATLANTIC_ZONE_TEMPERATURE),
                                              std::vector<uint8_t>{0x80, 0xFF, 0x9C}),
                  -10.0F);
  const DataObjectSource target = source_of(DeviceReading::ATLANTIC_HEATING_TARGET);
  EXPECT_FLOAT_EQ(*decode_data_object_reading(target, std::vector<uint8_t>{0x80, 0x00, 0xD7}), 21.5F);
  EXPECT_FALSE(decode_data_object_reading(target, std::vector<uint8_t>{0x80, 0x01, 0x5F})) << "above 35 degrees";
  EXPECT_FALSE(decode_data_object_reading(target, std::vector<uint8_t>{0x81, 0xFF, 0xFF})) << "no value";
  EXPECT_EQ(*decode_data_object_reading(source_of(DeviceReading::ATLANTIC_HOT_WATER_TARGET),
                                        std::vector<uint8_t>{0x80, 0x37}),
            55.0F);
}

TEST(DeviceReadings, ASecondZoneReadsTheNextEntryOfTheZoneTables) {
  struct Zone2 {
    DeviceReading reading;
    uint16_t offset;
    uint8_t answer_low;  // The low byte of the answer `80 00 xx`.
    float value;
  };
  // The reads of issue #244: `80 00 D5` is 21.3 at 0x018B, `80 00 C8` is 20.0 at 0x00F2.
  for (const Zone2 &zone : {Zone2{DeviceReading::ATLANTIC_ZONE_TEMPERATURE, 0x018B, 0xD5, 21.3F},
                            Zone2{DeviceReading::ATLANTIC_HEATING_TARGET, 0x00F2, 0xC8, 20.0F}}) {
    const DeviceReadingRow *row = find_device_reading(zone.reading);
    ASSERT_NE(row, nullptr);
    SCOPED_TRACE(row->name);
    const auto &source = std::get<DataObjectSource>(row->source);
    EXPECT_EQ(row->scope, ReadingScope::ZONE);
    EXPECT_TRUE(reading_row_serves_zone(*row, 2));
    EXPECT_EQ(data_object_offset(source, 1) + 1, data_object_offset(source, 2));
    EXPECT_EQ(data_object_offset(source, 2), zone.offset);
    EXPECT_TRUE(transfer_recipe_allows_offset(TRANSFER_RECIPES[source.recipe], data_object_offset(source, 2)));
    EXPECT_FLOAT_EQ(*decode_data_object_reading(source, std::vector<uint8_t>{0x80, 0x00, zone.answer_low}), zone.value);
  }
  EXPECT_EQ(second_open_of(TRANSFER_RECIPE_ATLANTIC_HEAT_PUMP, 0x018B),
            (std::vector<uint8_t>{0x08, 0x0C, 0x00, 0x10, 0x02, 0x01, 0x8B, 0x00, 0x00}));
  EXPECT_EQ(second_open_of(TRANSFER_RECIPE_ATLANTIC_HEAT_PUMP, 0x00F2),
            (std::vector<uint8_t>{0x08, 0x0C, 0x00, 0x10, 0x02, 0x00, 0xF2, 0x00, 0x00}));
}

// A computed entry is still only read or written where its recipe or the write table lists it, and a table reaches
// every zone of the kind within its recipe's limit.
TEST(DeviceReadings, EveryZoneOfEveryKindHasAnAllowedReadEntry) {
  for (const uint8_t subtype : {uint8_t{1}, uint8_t{2}}) {
    const IoDevice unit = atlantic_appliance(subtype);
    const uint8_t max_zone = device_max_zone(unit.type, unit.subtype, unit.model);
    ASSERT_GE(max_zone, 1);
    for (const DeviceReadingRow &row : device_readings()) {
      const auto *source = std::get_if<DataObjectSource>(&row.source);
      if (source == nullptr || row.scope != ReadingScope::ZONE || !device_can_have_reading(unit, row))
        continue;
      for (uint8_t zone = 1; zone <= max_zone; zone++) {
        if (!reading_row_serves_zone(row, zone))
          continue;
        EXPECT_TRUE(transfer_recipe_allows_offset(TRANSFER_RECIPES[data_object_recipe(*source, unit)],
                                                  data_object_offset(*source, zone)))
            << reading_label(row, zone);
        if (source->table) {
          const TransferRecipe &recipe = TRANSFER_RECIPES[data_object_recipe(*source, unit)];
          EXPECT_TRUE(transfer_recipe_allows_offset(recipe, source->table->offset)) << reading_label(row, zone);
          EXPECT_LE(data_object_table_length(*source, zone), recipe.max_bytes) << reading_label(row, zone);
        }
      }
    }
  }
}

TEST(DeviceReadings, TheTypeTableSaysHowManyZonesAKindHas) {
  EXPECT_EQ(device_max_zone(DeviceType::HEAT_PUMP, 1, DeviceModel::NONE), 2);
  EXPECT_EQ(device_max_zone(DeviceType::HEAT_PUMP, 2, DeviceModel::NONE), 1);
  EXPECT_EQ(device_max_zone(DeviceType::HEAT_PUMP, 0, DeviceModel::NONE), 0);
  EXPECT_EQ(device_max_zone(DeviceType::ZONE_CONTROL, 0, DeviceModel::NONE), 0);
  EXPECT_EQ(device_max_zone(DeviceType::ROLLER_SHUTTER, 0, DeviceModel::NONE), 0);
}

TEST(DeviceReadings, AReadingOfTheWholeUnitHasNoFurtherZone) {
  const DeviceReadingRow *energy = find_device_reading(DeviceReading::HEAT_PUMP_TOTAL_ENERGY);
  ASSERT_NE(energy, nullptr);
  EXPECT_EQ(energy->scope, ReadingScope::UNIT);
  EXPECT_TRUE(reading_row_serves_zone(*energy, 1));
  EXPECT_FALSE(reading_row_serves_zone(*energy, 2));
  // Belongs to a zone, but the distance between two zones is not known: zone 1 only.
  const DeviceReadingRow *override_row = find_device_reading(DeviceReading::BOILER_OVERRIDE);
  EXPECT_EQ(override_row->scope, ReadingScope::ZONE);
  EXPECT_FALSE(reading_row_serves_zone(*override_row, 2));
  EXPECT_EQ(reading_in_zone(DeviceReading::BOILER_HEATING_MODE, 2), ReadingRef(DeviceReading::BOILER_HEATING_MODE, 2));
  EXPECT_EQ(reading_in_zone(DeviceReading::BOILER_ZONE_COUNT, 2), ReadingRef(DeviceReading::BOILER_ZONE_COUNT));
}

TEST(DeviceReadings, TwoZonesOfOneReadingAreKeptApart) {
  IoDevice dev = atlantic_appliance(1);
  const ReadingRef first{DeviceReading::ATLANTIC_ZONE_TEMPERATURE};
  const ReadingRef second{DeviceReading::ATLANTIC_ZONE_TEMPERATURE, 2};

  // Reading a zone nothing was kept for takes no memory.
  EXPECT_FALSE(reading_value(dev, second));
  EXPECT_FALSE(reading_asked(dev, second));
  clear_reading(dev, second);
  EXPECT_TRUE(dev.zone_reading_values.empty());

  store_reading(dev, first, 20.5F);
  EXPECT_TRUE(dev.zone_reading_values.empty()) << "zone 1 has its fixed slots";
  ask_reading(dev, second);
  EXPECT_TRUE(reading_asked(dev, second));
  EXPECT_FALSE(reading_asked(dev, first));
  store_reading(dev, second, 18.0F);
  EXPECT_FLOAT_EQ(*reading_value(dev, first), 20.5F);
  EXPECT_FLOAT_EQ(*reading_value(dev, second), 18.0F);

  mark_reading_absent(dev, second);
  EXPECT_TRUE(reading_absent(dev, second));
  EXPECT_FALSE(reading_absent(dev, first));
  EXPECT_TRUE(reading_reported(dev, first));

  clear_reading(dev, first);
  EXPECT_FALSE(reading_value(dev, first));

  set_run_length_setting(dev, first, 3.0F);
  set_run_length_setting(dev, second, 5.0F);
  EXPECT_FLOAT_EQ(*run_length_setting(dev, first), 3.0F);
  EXPECT_FLOAT_EQ(*run_length_setting(dev, second), 5.0F);
}

TEST(DeviceReadings, AWriteFollowsItsZone) {
  const IoDevice boiler = atlantic_appliance(2);
  const DeviceReadingRow *comfort = find_device_reading(DeviceReading::ATLANTIC_COMFORT_TARGET);
  ASSERT_NE(comfort, nullptr);
  const ValueWritePlan first = plan_value_write(boiler, *comfort, 19.5F);
  const ValueWritePlan second = plan_value_write(boiler, *comfort, 19.5F, 2);
  ASSERT_TRUE(first.transfer_entry);
  EXPECT_EQ(first.transfer_entry->offset, TRANSFER_WRITE_ATLANTIC_COMFORT_TARGET.offset);
  ASSERT_TRUE(second.transfer_entry) << "the plan names the entry of zone 2";
  EXPECT_EQ(second.transfer_entry->offset, TRANSFER_WRITE_ATLANTIC_COMFORT_TARGET.offset + 1);
  // The write table lists the entry of zone 2, and none of a third zone.
  const auto listed = [](const TransferWriteEntry &wanted) {
    return std::any_of(TRANSFER_WRITE_ENTRIES.begin(), TRANSFER_WRITE_ENTRIES.end(),
                       [&](const auto &entry) { return same_transfer_write_entry(entry, wanted); });
  };
  EXPECT_TRUE(listed(*second.transfer_entry));
  EXPECT_FALSE(listed(*plan_value_write(boiler, *comfort, 19.5F, 3).transfer_entry));
  EXPECT_EQ(plan_value_write(boiler, *find_device_reading(DeviceReading::BOILER_OVERRIDE), 1.0F, 2).refusal,
            ValueWriteRefusal::NO_WRITE_SIDE);
}

TEST(DeviceReadings, ABoilerHeatingTargetOfZeroIsNoTargetAndTheBoilerSettingsReadTheirMarkedBytes) {
  const DeviceReadingRow *target = find_device_reading(DeviceReading::ATLANTIC_HEATING_TARGET);
  ASSERT_NE(target, nullptr);
  const auto &source = std::get<DataObjectSource>(target->source);
  EXPECT_FLOAT_EQ(*decode_data_object_reading(source, std::vector<uint8_t>{0x80, 0x00, 0xD7}), 21.5F);
  const std::optional<float> stopped = decode_data_object_reading(source, std::vector<uint8_t>{0x80, 0x00, 0x00});
  ASSERT_TRUE(stopped.has_value()) << "the boiler answered";
  EXPECT_TRUE(std::isnan(*stopped)) << "stopped heating is no target";
  EXPECT_FALSE(decode_data_object_reading(source, std::vector<uint8_t>{0x80, 0x01, 0x5F})) << "above 35 degrees";
  // The owner's reads: `80 02` is eco in the mode, `80 41` is 65 and `80 37` is 55 in the hot-water targets.
  const auto read = [](DeviceReading reading, uint8_t value) {
    const DeviceReadingRow *row = find_device_reading(reading);
    return decode_data_object_reading(std::get<DataObjectSource>(row->source), std::vector<uint8_t>{0x80, value});
  };
  EXPECT_EQ(read(DeviceReading::BOILER_HEATING_MODE, 0x02), 2.0F);
  EXPECT_EQ(read(DeviceReading::BOILER_HOT_WATER_COMFORT_TARGET, 0x41), 65.0F);
  EXPECT_EQ(read(DeviceReading::BOILER_HOT_WATER_ECO_TARGET, 0x37), 55.0F);
  const std::optional<float> hot_water_stopped = read(DeviceReading::ATLANTIC_HOT_WATER_TARGET, 0x00);
  ASSERT_TRUE(hot_water_stopped.has_value());
  EXPECT_TRUE(std::isnan(*hot_water_stopped)) << "stopped hot water is no target";
  EXPECT_STREQ(find_device_reading(DeviceReading::BOILER_HEATING_MODE)->value_name(2), "eco");
  const DeviceReadingRow &mode = *find_device_reading(DeviceReading::BOILER_HEATING_MODE);
  for (const uint8_t unnamed : {0, 4, 5, 6})
    EXPECT_STREQ(mode.value_name(unnamed), "other") << int{unnamed};
  EXPECT_FALSE(mode.value_for_name("other").has_value()) << "shown, never written";
  EXPECT_FALSE(named_value_is_writable(mode, 4));
  EXPECT_EQ(plan_value_write(IoDevice{}, mode, 4.0F).refusal, ValueWriteRefusal::UNNAMED);
  EXPECT_EQ(plan_value_write(IoDevice{}, mode, 7.0F).refusal, ValueWriteRefusal::NONE);
}

TEST(DeviceReadings, ABoilerReportsTheHeatingPeriodOfItsZoneByNameAndItsErrorCode) {
  const DeviceReadingRow &period = *find_device_reading(DeviceReading::BOILER_HEATING_PERIOD);
  const auto &period_source = std::get<DataObjectSource>(period.source);
  EXPECT_EQ(period_source.offset, 0x0063);
  EXPECT_EQ(decode_data_object_reading(period_source, std::vector<uint8_t>{0x80, 0x02}), 2.0F);
  EXPECT_STREQ(period.value_name(0), "stop");
  EXPECT_STREQ(period.value_name(1), "comfort");
  EXPECT_STREQ(period.value_name(2), "eco");
  EXPECT_STREQ(period.value_name(7), "derogation");
  EXPECT_STREQ(period.value_name(3), "other");
  EXPECT_FALSE(period.write.has_value()) << "read only";
  const auto &error = std::get<DataObjectSource>(find_device_reading(DeviceReading::BOILER_ERROR_CODE)->source);
  EXPECT_EQ(error.offset, 0x02DA);
  EXPECT_EQ(decode_data_object_reading(error, std::vector<uint8_t>{0x80, 0x00, 0x00}), 0.0F);
  EXPECT_EQ(decode_data_object_reading(error, std::vector<uint8_t>{0x95}), std::nullopt) << "the one-byte nothing";
  for (const uint16_t offset : {period_source.offset, error.offset})
    EXPECT_TRUE(transfer_recipe_allows_offset(TRANSFER_RECIPES[TRANSFER_RECIPE_ATLANTIC_BOILER], offset)) << offset;
}

TEST(DeviceReadings, ABoilersHotWaterSettingsReadTheirMarkedBytesAndAreWrittenAsTheirEntries) {
  const DeviceReadingRow &mode = *find_device_reading(DeviceReading::BOILER_HOT_WATER_MODE);
  EXPECT_EQ(decode_data_object_reading(std::get<DataObjectSource>(mode.source), std::vector<uint8_t>{0x80, 0x03}),
            3.0F);
  EXPECT_EQ(reading_value_kind(mode), ReadingValueKind::NAMED);
  const std::pair<uint8_t, const char *> names[] = {{1, "comfort"}, {3, "scheduling"}, {6, "stop"}, {7, "eco"}};
  for (const auto &[code, name] : names) {
    EXPECT_STREQ(mode.value_name(code), name);
    EXPECT_EQ(mode.value_for_name(name), code) << name;
  }
  for (const uint8_t unnamed : {0, 2, 4, 5})
    EXPECT_STREQ(mode.value_name(unnamed), "other") << int{unnamed};
  EXPECT_EQ(plan_value_write(IoDevice{}, mode, 2.0F).refusal, ValueWriteRefusal::UNNAMED);
  const ValueWritePlan stop = plan_value_write(IoDevice{}, mode, 6.0F);
  ASSERT_EQ(stop.refusal, ValueWriteRefusal::NONE);
  ASSERT_TRUE(stop.transfer_entry.has_value());
  EXPECT_EQ(stop.transfer_entry->offset, 0x005C);
  for (const DeviceReading flag :
       {DeviceReading::BOILER_HOT_WATER, DeviceReading::BOILER_HOT_WATER_BOOST, DeviceReading::BOILER_HEATING}) {
    const DeviceReadingRow &row = *find_device_reading(flag);
    const auto &source = std::get<DataObjectSource>(row.source);
    EXPECT_EQ(reading_value_kind(row), ReadingValueKind::FLAG) << row.name;
    EXPECT_EQ(decode_data_object_reading(source, std::vector<uint8_t>{0x80, 0x01}), 1.0F) << row.name;
    EXPECT_EQ(decode_data_object_reading(source, std::vector<uint8_t>{0x40}), std::nullopt) << row.name;
    const ValueWritePlan off = plan_value_write(IoDevice{}, row, 0.0F);
    ASSERT_EQ(off.refusal, ValueWriteRefusal::NONE) << row.name;
    ASSERT_TRUE(off.transfer_entry.has_value()) << row.name;
    EXPECT_EQ(off.transfer_entry->offset, source.offset) << row.name;
  }
  // Hot water off is the mode stop, so a write of either reads the other back.
  const auto reads_back = [](DeviceReading written, DeviceReading changed) {
    const auto &changes = find_device_reading(written)->write->changes;
    return std::ranges::find(changes, changed) != changes.end();
  };
  EXPECT_TRUE(reads_back(DeviceReading::BOILER_HOT_WATER, DeviceReading::BOILER_HOT_WATER_MODE));
  EXPECT_TRUE(reads_back(DeviceReading::BOILER_HOT_WATER_MODE, DeviceReading::BOILER_HOT_WATER));
  // Heating off is the heating mode stop in the same way.
  EXPECT_TRUE(reads_back(DeviceReading::BOILER_HEATING, DeviceReading::BOILER_HEATING_MODE));
  EXPECT_TRUE(reads_back(DeviceReading::BOILER_HEATING_MODE, DeviceReading::BOILER_HEATING));
}

TEST(DeviceReadings, ABoilersOverrideTimeLeftIsReadInMinutes) {
  const auto &left = std::get<DataObjectSource>(find_device_reading(DeviceReading::BOILER_OVERRIDE_TIME_LEFT)->source);
  EXPECT_EQ(decode_data_object_reading(left, std::vector<uint8_t>{0x80, 0x00, 0x00, 0x00, 0x3C}), 60.0F);
}

TEST(DeviceReadings, ABoilersOverrideLengthIsTheOneTheHubKeeps) {
  // The boiler answers a read of 0x011B with one byte and no value, so the row reads nothing of the boiler.
  const DeviceReadingRow &length = *find_device_reading(DeviceReading::BOILER_OVERRIDE_DURATION);
  EXPECT_TRUE(reading_polled_registers(length).empty());
  IoDevice boiler{};
  test::set_kind(boiler, DeviceType::HEAT_PUMP, 2);
  EXPECT_EQ(reading_value(boiler, DeviceReading::BOILER_OVERRIDE_DURATION), std::nullopt) << "none set yet";
  set_run_length_setting(boiler, DeviceReading::BOILER_OVERRIDE_DURATION, 3.0F);
  EXPECT_EQ(reading_value(boiler, DeviceReading::BOILER_OVERRIDE_DURATION), 3.0F);
  EXPECT_TRUE(reading_is_run_length_of_write(boiler, DeviceReading::BOILER_OVERRIDE_DURATION));
  IoDevice heat_pump{};
  test::set_kind(heat_pump, DeviceType::HEAT_PUMP, 1);
  EXPECT_FALSE(reading_is_run_length_of_write(heat_pump, DeviceReading::BOILER_OVERRIDE_DURATION));
  EXPECT_EQ(plan_value_write(IoDevice{}, length, 25.0F).refusal, ValueWriteRefusal::OUT_OF_RANGE);
}

TEST(DeviceReadings, AnAnyNonZeroSliceTheDataCutsOffIsNoValue) {
  // The any-non-zero form would decode the one byte that is there as a value; a cut-off slice is not read at all.
  constexpr DataObjectSource TWO_BYTE_FLAG{
      .recipe = 0, .offset = 0, .first = 1, .length = 2, .codec = ValueCodec::ANY_NONZERO, .max_value = 0};
  EXPECT_EQ(decode_data_object_reading(TWO_BYTE_FLAG, std::vector<uint8_t>{0x00, 0x00, 0x01}), 1.0F);
  EXPECT_FALSE(decode_data_object_reading(TWO_BYTE_FLAG, std::vector<uint8_t>{0x00, 0x01}));
}

TEST(DeviceReadings, ADataObjectReadingIsLookedUpInTheDevicesStoreAndPollsNoRegister) {
  IoDevice dev;
  EXPECT_FALSE(reading_value(dev, DeviceReading::ENERGY_TOTAL, DATA_TABLE)) << "never read";
  dev.reading_values.store(reading_slot(DeviceReading::ENERGY_TOTAL), 3262.0F);
  EXPECT_EQ(reading_value(dev, DeviceReading::ENERGY_TOTAL, DATA_TABLE), 3262.0F);
  dev.reading_values.mark_absent(reading_slot(DeviceReading::ENERGY_TOTAL));
  EXPECT_FALSE(reading_value(dev, DeviceReading::ENERGY_TOTAL, DATA_TABLE)) << "absent";
  EXPECT_TRUE(reading_polled_registers(DATA_TABLE[0]).empty());
}

// === The reading store ===

TEST(DeviceReadingStore, AValueStoredAgainAfterBeingAbsentIsHeld) {
  DeviceReadingValues values;
  values.mark_absent(3);
  values.store(3, 7.0F);
  EXPECT_FALSE(values.absent(3));
  EXPECT_EQ(values.value(3), 7.0F);
  EXPECT_FALSE(values.value(DeviceReadingValues::SLOTS)) << "out of range reads as nothing";
}

TEST(DeviceReadingStore, ANaNIsAValueTheDeviceAnswered) {
  // A room-temperature sensor fault decodes as NaN: the heater did answer, so the store holds it.
  DeviceReadingValues values;
  EXPECT_FALSE(values.value(0).has_value());
  values.store(0, NAN);
  ASSERT_TRUE(values.value(0).has_value());
  EXPECT_TRUE(std::isnan(*values.value(0)));

  IoDevice dev;
  test::store_reading(dev, DeviceReading::ROOM_TEMPERATURE, NAN);
  EXPECT_EQ(reading_wire(dev, DeviceReading::ROOM_TEMPERATURE), -1) << "a NaN has no whole number";
}

TEST(DeviceReadingStore, ClearForgetsTheValueAndLeavesTheFlagsAlone) {
  DeviceReadingValues values;
  values.ask(5);
  values.store(5, 1.0F);
  values.clear(5);
  EXPECT_FALSE(values.value(5).has_value());
  EXPECT_TRUE(values.asked(5)) << "an entity still wants it";
  EXPECT_FALSE(values.absent(5)) << "a cleared reading is not an absent one";
  values.clear(DeviceReadingValues::SLOTS);  // out of range: nothing happens
}

TEST(DeviceReadingStore, AbsentDropsTheValueAndAskedSurvivesIt) {
  DeviceReadingValues values;
  values.ask(9);
  values.store(9, 4.0F);
  values.mark_absent(9);
  EXPECT_TRUE(values.absent(9));
  EXPECT_FALSE(values.value(9).has_value());
  EXPECT_TRUE(values.asked(9));
  EXPECT_FALSE(values.asked(10)) << "another slot is untouched";
}

TEST(DeviceReadingStore, HoldsEveryReadingOfTheTable) {
  // A reading past the store's last slot would silently keep nothing.
  for (const DeviceReadingRow &row : device_readings())
    EXPECT_LT(reading_slot(row.reading), DeviceReadingValues::SLOTS) << row.name;
}

TEST(DeviceReadingStore, ARegisterIsKeptAskedAndAbsentThroughItsReading) {
  IoDevice dev;
  EXPECT_FALSE(register_reading_wanted(dev, DeviceRegister::ENERGY_TOTAL));
  ask_register_reading(dev, DeviceRegister::ENERGY_TOTAL);
  EXPECT_TRUE(register_reading_wanted(dev, DeviceRegister::ENERGY_TOTAL));
  store_reading(dev, DeviceReading::ENERGY_TOTAL, 3422.0F);
  EXPECT_EQ(register_value(dev, DeviceRegister::ENERGY_TOTAL), 3422.0F);
  EXPECT_EQ(reading_value(dev, DeviceReading::ENERGY_TOTAL), 3422.0F) << "the register is the reading";

  mark_register_reading_absent(dev, DeviceRegister::ENERGY_TOTAL);
  EXPECT_FALSE(register_reading_wanted(dev, DeviceRegister::ENERGY_TOTAL)) << "no longer read";
  EXPECT_FALSE(register_value(dev, DeviceRegister::ENERGY_TOTAL).has_value());

  EXPECT_FALSE(find_register_reading(DeviceRegister::PAIRED_DEVICES)) << "a logged register is no reading";
  EXPECT_FALSE(clear_register_reading(dev, DeviceRegister::SETPOINT_BLOCK));
  EXPECT_FALSE(register_value(dev, DeviceRegister::PAIRED_DEVICES).has_value());
  EXPECT_EQ(register_wire(dev, DeviceRegister::PAIRED_DEVICES), -1);
}

// === The table ===

TEST(DeviceReadings, EveryReadingHasARowAndEveryRowAUniqueName) {
  // A reading may have several rows, one per member of a capability group (ADR 0110); the group tests in
  // device_value_write_test.cpp check that exactly one applies to a device.
  for (unsigned i = 0; i < static_cast<unsigned>(DeviceReading::COUNT); i++) {
    const auto reading = static_cast<DeviceReading>(i);
    const DeviceReadingRow *row = find_device_reading(reading);
    ASSERT_NE(row, nullptr) << i;
    EXPECT_EQ(row->reading, reading);
  }
  std::set<std::string> names;
  for (const DeviceReadingRow &row : device_readings())
    EXPECT_TRUE(names.insert(row.name).second) << row.name << " is named twice";
  EXPECT_EQ(find_device_reading(DeviceReading::COUNT), nullptr);
}

TEST(DeviceReadings, ARegisterIsOneReadingOrAllPartsAndThePartsDoNotOverlap) {
  // A register with one value of its own is one reading; a register that holds several facts is only ever read by
  // parts, each of its own bytes. Two models may read the same register for the same reading, each under a row of its
  // own (a water heater's mode, ADR 0110): the value lands in the reading's one slot either way.
  std::map<DeviceRegister, DeviceReading> whole;
  std::map<DeviceRegister, std::vector<RegisterPart>> parts;
  for (const DeviceReadingRow &row : device_readings()) {
    const auto *source = std::get_if<RegisterSource>(&row.source);
    if (source == nullptr)
      continue;
    if (source->part) {
      EXPECT_GT(source->part->length, 0) << row.name;
      parts[source->fn].push_back(*source->part);
    } else {
      const auto [it, inserted] = whole.emplace(source->fn, row.reading);
      EXPECT_TRUE(inserted || it->second == row.reading) << row.name << ": the register's value is two readings";
    }
  }
  for (const auto &[fn, slices] : parts) {
    // The one register read whole and by parts is a pair of a value and its limit (FIRST_BYTE_OF_PAIR): the whole
    // reading is the first byte and every part lies after it, so no byte is two readings.
    const bool pair = device_register_codec(fn) == ValueCodec::FIRST_BYTE_OF_PAIR;
    EXPECT_TRUE(pair || !whole.count(fn)) << device_register_name(fn) << " is read whole and by parts";
    EXPECT_TRUE(pair || device_register_codec(fn) == ValueCodec::NONE)
        << device_register_name(fn) << ": a part has its own codec";
    if (pair) {
      for (const RegisterPart &slice : slices)
        EXPECT_GE(slice.first, 1) << device_register_name(fn) << ": the first byte is the value";
    }
    for (size_t i = 0; i < slices.size(); i++) {
      for (size_t j = i + 1; j < slices.size(); j++) {
        const bool overlap = slices[i].first < slices[j].first + slices[j].length &&
                             slices[j].first < slices[i].first + slices[i].length;
        EXPECT_FALSE(overlap) << device_register_name(fn);
      }
    }
  }
}

TEST(DeviceReadings, EveryRegisterOfAReadingIsReadable) {
  for (const DeviceReadingRow &row : device_readings()) {
    // A status reading answers the status read, a data-object, event or limitation reading is read on a schedule of its
    // own, and the battery flag is derived from a status reading: none has a register. Every other kind of the table
    // names registers.
    if (std::holds_alternative<DataObjectSource>(row.source) ||
        std::holds_alternative<StatusMainParameterSource>(row.source) ||
        std::holds_alternative<StatusFunctionalParameterSource>(row.source) ||
        std::holds_alternative<StatusBatterySource>(row.source) || std::holds_alternative<EventSource>(row.source) ||
        std::holds_alternative<LimitationSource>(row.source) || row.reading == DeviceReading::BATTERY_LOW ||
        row.reading == DeviceReading::BOILER_OVERRIDE_DURATION) {
      EXPECT_TRUE(reading_polled_registers(row).empty()) << row.name;
      continue;
    }
    EXPECT_FALSE(reading_polled_registers(row).empty()) << row.name;
    for (const DeviceRegister fn : reading_polled_registers(row))
      EXPECT_TRUE(device_register_is_readable(fn)) << row.name;
  }
}

TEST(DeviceReadings, TheRunTimersNeedTheRunTimersCapability) {
  for (const DeviceReading reading :
       {DeviceReading::BOOST_REMAINING, DeviceReading::BOOST_DURATION, DeviceReading::DRYING_REMAINING,
        DeviceReading::DRYING_DURATION, DeviceReading::REMAINING_TIME}) {
    EXPECT_EQ(find_device_reading(reading)->feature, std::optional(DeviceFeature::RUN_TIMERS))
        << static_cast<int>(reading);
  }
}

TEST(DeviceReadings, ADeviceHoldsARegisterWhenAnyRowOfTheRegisterAppliesToIt) {
  IoDevice guelma;
  test::set_kind(guelma, DeviceType::DOMESTIC_HOT_WATER, 0, DeviceModel::ELECTRIC_WATER_HEATER);
  IoDevice radiator;
  test::set_kind(radiator, DeviceType::ELECTRICAL_HEATER, 1);
  IoDevice dryer;
  test::set_kind(dryer, DeviceType::ELECTRICAL_HEATER, 1, DeviceModel::TOWEL_DRYER);

  EXPECT_TRUE(device_can_have_register(guelma, DeviceRegister::DHW_MODE))
      << "the mode register's first row is another model's; the electric water heater's own row applies";
  EXPECT_FALSE(device_can_have_register(radiator, DeviceRegister::CENTRAL_HEATING_MODE));
  EXPECT_TRUE(device_can_have_register(dryer, DeviceRegister::CENTRAL_HEATING_MODE));
  EXPECT_FALSE(device_can_have_register(dryer, DeviceRegister::OPEN_WINDOW_DETECTION));
  EXPECT_TRUE(device_can_have_register(dryer, DeviceRegister::DEROGATED_SETPOINT)) << "a row without a capability";
  EXPECT_TRUE(device_can_have_register(radiator, DeviceRegister::PAIRED_DEVICES)) << "no reading is the register";
}

namespace {

/// A reply to a read of `fn` that carries the value 1 in the register's own byte layout.
IoFrame reply_with_one(DeviceRegister fn) {
  uint8_t high = 0;
  uint8_t low = 0;
  EXPECT_TRUE(device_register_bytes(fn, high, low));
  IoFrame reply{};
  reply.cmd = CMD_WRITE_PRIVATE_ACK;
  // Four value bytes: the widest value of a codec that is read in one piece.
  const uint8_t data[] = {0x0C, 0x60, high, low, 0x01, 0x00, 0x00, 0x00};
  std::copy(std::begin(data), std::end(data), reply.data);
  reply.data_len = sizeof(data);
  return reply;
}

}  // namespace

TEST(DeviceReadings, EveryKeptRegisterIsTheSourceOfExactlyOneRowOrOnlyOfParts) {
  // A register that decodes to a value is one the hub keeps, so it has a row; the registers that are logged, never
  // decoded, have none. ECO_SETBACK decodes but nothing reads it, so it is not kept. A register with no value of its
  // own that several readings are slices of (the water heater's heating state) has only rows with a part.
  constexpr auto COUNT = static_cast<unsigned>(DeviceRegister::COUNT);
  for (unsigned i = 0; i < COUNT; i++) {
    const auto fn = static_cast<DeviceRegister>(i);
    ASSERT_STRNE(device_register_name(fn), "unknown") << i << " has no descriptor row";
    float value = 0.0F;
    const bool decodes = device_register_is_readable(fn) && decode_heating_reply(reply_with_one(fn), fn, value);
    // The rows of several models may read one register for the same reading; it is still one reading.
    std::set<DeviceReading> whole_readings;
    size_t part_rows = 0;
    for (const DeviceReadingRow &row : device_readings()) {
      const auto *source = std::get_if<RegisterSource>(&row.source);
      if (source == nullptr || source->fn != fn)
        continue;
      if (source->part)
        part_rows++;
      else
        whole_readings.insert(row.reading);
    }
    const bool kept = decodes && fn != DeviceRegister::ECO_SETBACK;
    EXPECT_EQ(whole_readings.size(), kept ? 1u : 0u) << device_register_name(fn);
    // A pair of a value and its limit is the one register that has a value of its own and slices after it.
    if (part_rows > 0 && device_register_codec(fn) != ValueCodec::FIRST_BYTE_OF_PAIR) {
      EXPECT_FALSE(decodes) << device_register_name(fn) << ": a register with parts has no value of its own";
    }
  }
}

namespace {

/// The phases of a heater's poll, in the order the controller runs them (HeaterController::poll_registers_()).
constexpr ReadingPoll POLL_PHASES[] = {ReadingPoll::EVERY_POLL, ReadingPoll::EVERY_POLL_MAY_MISS,
                                       ReadingPoll::WHEN_ASKED, ReadingPoll::ONCE_AFTER_BOOT};

/// @return The position of a register's row in the poll: its phase, then its row.
std::pair<size_t, size_t> poll_position(const DeviceReadingRow &row) {
  const size_t phase = static_cast<size_t>(std::ranges::find(POLL_PHASES, row.poll) - std::begin(POLL_PHASES));
  return {phase, static_cast<size_t>(&row - device_readings().data())};
}

}  // namespace

TEST(DeviceReadings, ARegisterReadOnlyWhileAnotherHoldsAValueIsPolledAfterThatRegister) {
  // A condition is judged on the value read earlier in the same poll.
  for (const DeviceReadingRow &row : device_readings()) {
    const auto *source = std::get_if<RegisterSource>(&row.source);
    if (source == nullptr || !source->only_while)
      continue;
    const DeviceReadingRow *condition = find_register_reading(source->only_while->fn);
    ASSERT_NE(condition, nullptr) << row.name;
    EXPECT_LT(poll_position(*condition), poll_position(row)) << row.name;
  }
}

TEST(DeviceReadings, TheAskedRowsAreInTheOrderOfTheRegisters) {
  // The asked registers go by the registers' enumeration so the wire order of an optional read does not depend on how
  // the YAML lists its entities. The other policies read in the order of the rows, which a row may choose freely;
  // the poll pins (HeaterPollPin) state that order register by register.
  const DeviceReadingRow *previous_row = nullptr;
  unsigned previous = 0;
  for (const DeviceReadingRow &row : device_readings()) {
    const auto *source = std::get_if<RegisterSource>(&row.source);
    if (source == nullptr || row.poll != ReadingPoll::WHEN_ASKED)
      continue;
    // The rows of one register are neighbours: only a slice of the value, or the row of the same reading for another
    // kind of heater, may repeat the register of the row before it.
    const bool same_reading_of_another_kind =
        previous_row != nullptr && row.reading == previous_row->reading && row.feature != previous_row->feature;
    if (source->part || same_reading_of_another_kind)
      EXPECT_GE(static_cast<unsigned>(source->fn), previous) << row.name;
    else
      EXPECT_GT(static_cast<unsigned>(source->fn), previous) << row.name;
    previous = static_cast<unsigned>(source->fn);
    previous_row = &row;
  }
}

TEST(DeviceReadings, TheHubKeepsEveryRegisterItReadsAndTheRowsThatReadThem) {
  // Literal counts, so a register the hub keeps or a row that reads one is dropped or added only as a decision and not
  // as a side effect. A register is kept when a row of the table reads it, whatever its codec decodes; the water
  // heater's heating-state register is read by three rows, one per part of its value, and a towel dryer's room sensors
  // by three more.
  size_t rows = 0;
  std::set<DeviceRegister> kept;
  for (const DeviceReadingRow &row : device_readings()) {
    if (const auto *source = std::get_if<RegisterSource>(&row.source)) {
      rows++;
      kept.insert(source->fn);
    }
  }
  EXPECT_EQ(kept.size(), 52u) << "registers the hub keeps";
  EXPECT_EQ(rows, 64u) << "rows with a register source";
  EXPECT_EQ(std::ranges::count_if(device_readings(),
                                  [](const DeviceReadingRow &row) {
                                    const auto *source = std::get_if<RegisterSource>(&row.source);
                                    return source != nullptr && source->fn == DeviceRegister::DHW_HEATING;
                                  }),
            3)
      << "the heating-state register is behind three rows";
}

TEST(DeviceReadings, ADerivedReadingPollsOnlyRegistersThatAreRowsOfTheirOwnWithItsPolicyAndCapability) {
  for (const DeviceReadingRow &row : device_readings()) {
    if (!std::holds_alternative<DerivedSource>(row.source))
      continue;
    for (const DeviceRegister fn : reading_polled_registers(row)) {
      const DeviceReadingRow *own = find_register_reading(fn);
      ASSERT_NE(own, nullptr) << row.name << " needs " << device_register_name(fn) << " as a row";
      EXPECT_EQ(own->poll, row.poll) << row.name;
      EXPECT_EQ(own->feature, row.feature) << row.name;
    }
  }
}

TEST(DeviceReadings, AStatusReadingIsNeverPolledAndNoHeaterSelectsAReadingOfNotPolled) {
  for (const DeviceReadingRow &row : device_readings()) {
    if (std::holds_alternative<StatusMainParameterSource>(row.source)) {
      EXPECT_EQ(row.poll, ReadingPoll::NOT_POLLED) << row.name;
    }
  }
  // No heater poll selects a row of NOT_POLLED, whatever the heater is.
  for (const HeatingProfile &profile : heating_profiles()) {
    IoDevice dev;
    dev.type = profile.type;
    dev.subtype = profile.subtype;
    dev.model = profile.model;
    dev.features = device_features(profile.type, profile.subtype, profile.model);
    for (unsigned i = 0; i < static_cast<unsigned>(DeviceRegister::COUNT); i++)
      ask_register_reading(dev, static_cast<DeviceRegister>(i));
    EXPECT_TRUE(device_poll_reads(dev, ReadingPoll::NOT_POLLED).empty());
  }
}

TEST(DeviceReadings, EveryRegisterRowThatIsPolledIsPolledForSomeHeaterOrWaterHeater) {
  // A polled row no device applies to would be a read nothing makes: the capability and the profile rules must meet.
  std::set<DeviceRegister> polled;
  const auto collect = [&polled](DeviceType type, uint8_t subtype, DeviceModel model) {
    IoDevice dev;
    dev.type = type;
    dev.subtype = subtype;
    dev.model = model;
    dev.features = device_features(type, subtype, model);
    for (unsigned i = 0; i < static_cast<unsigned>(DeviceRegister::COUNT); i++)
      ask_register_reading(dev, static_cast<DeviceRegister>(i));
    for (const ReadingPoll policy : POLL_PHASES) {
      for (const DeviceRegister fn : device_poll_reads(dev, policy))
        polled.insert(fn);
    }
  };
  test::for_each_table_row([&](const DeviceTypeInfo &row) { collect(row.type, row.subtype, DeviceModel::NONE); });
  test::for_each_model_row([&](const DeviceTypeInfo &row) { collect(row.type, row.subtype, row.model); });
  for (const DeviceReadingRow &row : device_readings()) {
    const auto *source = std::get_if<RegisterSource>(&row.source);
    if (source != nullptr && row.poll != ReadingPoll::NOT_POLLED) {
      EXPECT_TRUE(polled.count(source->fn)) << row.name << " is read by no device";
    }
  }
}

TEST(DeviceReadings, AReadingNotPolledIsNotSelectedForAnyHeaterEvenWhenAskedFor) {
  IoDevice dev;
  test::set_kind(dev, DeviceType::ELECTRICAL_HEATER, 1, DeviceModel::TOWEL_DRYER);
  ask_register_reading(dev, DeviceRegister::TOWEL_TEMPERATURE_IN_FORCE);
  for (const ReadingPoll policy : POLL_PHASES) {
    const HeaterPollList list = device_poll_reads(dev, policy);
    EXPECT_EQ(std::count(list.begin(), list.end(), DeviceRegister::TOWEL_TEMPERATURE_IN_FORCE), 0);
  }
}

TEST(DeviceReadings, TheStatusReadingsHaveNoRegisterAndReadThroughTheStore) {
  for (const DeviceReading reading : {DeviceReading::HEATING_LEVEL, DeviceReading::STATUS_SETPOINT}) {
    const DeviceReadingRow *row = find_device_reading(reading);
    ASSERT_NE(row, nullptr);
    EXPECT_TRUE(std::holds_alternative<StatusMainParameterSource>(row->source)) << row->name;
    // The heating level is declared by a key of the YAML and needs the capability of the heaters that report it.
    EXPECT_EQ(row->feature.has_value(), reading == DeviceReading::HEATING_LEVEL) << row->name;
    IoDevice dev;
    EXPECT_FALSE(reading_value(dev, reading).has_value()) << "unread";
    test::store_reading(dev, reading, 5.0F);
    EXPECT_EQ(reading_value(dev, reading), 5.0F);
  }
  EXPECT_FALSE(find_register_reading(DeviceRegister::COMFORT_SETPOINT) == nullptr);
  EXPECT_EQ(find_register_reading(DeviceRegister::COMFORT_SETPOINT)->reading, DeviceReading::SETPOINT)
      << "the comfort-setpoint register is a reading of its own, apart from the status setpoint";
}

TEST(DeviceReadings, AStatusMainParameterIsDecodedByItsForm) {
  const auto decode = [](DeviceReading reading, uint8_t high, uint8_t low) {
    const std::array<uint8_t, 2> bytes = {high, low};
    return decode_status_reading(reading, bytes, 0xFC, -40.0F, 80.0F);
  };
  EXPECT_EQ(decode(DeviceReading::HEATING_LEVEL, 0xFC, 0x02), 2.0F) << "the low byte under the prefix";
  EXPECT_FALSE(decode(DeviceReading::HEATING_LEVEL, 0xC8, 0x00)) << "another prefix is no level";
  // Half way over -40..80 is 20 degrees.
  const auto half = decode(DeviceReading::STATUS_SETPOINT, 0x64, 0x00);
  ASSERT_TRUE(half.has_value());
  EXPECT_NEAR(*half, 20.0F, 0.01F);
  EXPECT_FALSE(decode(DeviceReading::STATUS_SETPOINT, 0xD8, 0x00)) << "an alias is no temperature";
  EXPECT_FALSE(decode(DeviceReading::ROOM_TEMPERATURE, 0xFC, 0x02)) << "a register reading has no status form";
  const std::array<uint8_t, 1> short_bytes = {0xFC};
  EXPECT_FALSE(decode_status_reading(DeviceReading::HEATING_LEVEL, short_bytes, 0xFC, -40.0F, 80.0F));
}

TEST(DeviceReadings, AMainParameterThatEqualsTheRowsValueIsAFlag) {
  const DeviceReadingRow row{.name = "hot_water_away",
                             .source = StatusMainParameterSource{.form = StatusValueForm::EQUALS, .equals = 0x0000},
                             .reading = DeviceReading::HOT_WATER_AWAY,
                             .poll = ReadingPoll::NOT_POLLED};
  const auto decode = [&row](uint8_t high, uint8_t low) {
    const std::array<uint8_t, 2> bytes = {high, low};
    return decode_status_reading(row, bytes, 0, 20.0F, 70.0F);
  };
  EXPECT_EQ(decode(0x00, 0x00), 1.0F);
  EXPECT_EQ(decode(0x88, 0x00), 0.0F) << "a target is not the value";
  EXPECT_EQ(decode(0x00, 0x01), 0.0F) << "the whole word must match";
  const std::array<uint8_t, 1> short_bytes = {0x00};
  EXPECT_FALSE(decode_status_reading(row, short_bytes, 0, 20.0F, 70.0F));
  EXPECT_EQ(reading_value_kind(row), ReadingValueKind::FLAG);
}

TEST(DeviceReadings, ARowNamesItsCapabilityWhereAnEntityAsksForItAndElseTheProfileReadsIt) {
  // WHEN_ASKED needs an entity to ask, and an entity asks through a capability.
  for (const DeviceReadingRow &row : device_readings()) {
    if (row.poll == ReadingPoll::WHEN_ASKED) {
      EXPECT_TRUE(row.feature.has_value()) << row.name << ": an entity asks for it through a capability";
    }
  }
}

// === What kind of value a reading is ===

TEST(DeviceReadings, OnlyAFlagReadingLogsNoUnchangedLine) {
  // Rain is polled often and rarely changes; sun level and battery say something even when they repeat.
  const auto logs = [](DeviceReading reading) { return reading_logs_unchanged(*find_device_reading(reading)); };
  EXPECT_FALSE(logs(DeviceReading::RAIN));
  EXPECT_FALSE(logs(DeviceReading::BATTERY_LOW)) << "a derived flag";
  EXPECT_TRUE(logs(DeviceReading::SUN_LEVEL));
  EXPECT_TRUE(logs(DeviceReading::BATTERY_LEVEL));
  EXPECT_TRUE(logs(DeviceReading::BATTERY_STATE)) << "a named value";
}

TEST(DeviceReadings, OnlyALimitationReadingCanMoveTheDeviceWhenItChanges) {
  for (const DeviceReadingRow &row : device_readings()) {
    EXPECT_EQ(reading_change_may_move_device(row), std::holds_alternative<LimitationSource>(row.source)) << row.name;
  }
  EXPECT_TRUE(reading_change_may_move_device(*find_device_reading(DeviceReading::RAIN)));
  EXPECT_FALSE(reading_change_may_move_device(*find_device_reading(DeviceReading::SUN_LEVEL)));
  EXPECT_FALSE(reading_change_may_move_device(*find_device_reading(DeviceReading::BATTERY_LEVEL)));
}

TEST(DeviceReadings, AReadingsValueKindFollowsItsCodecOrNames) {
  for (const DeviceReadingRow &row : device_readings()) {
    if (row.value_name != nullptr) {
      EXPECT_EQ(reading_value_kind(row), ReadingValueKind::NAMED) << row.name;
      continue;
    }
    const auto *source = std::get_if<RegisterSource>(&row.source);
    const auto *parameter = std::get_if<StatusFunctionalParameterSource>(&row.source);
    const auto *main = std::get_if<StatusMainParameterSource>(&row.source);
    const auto *derived = std::get_if<DerivedSource>(&row.source);
    const auto *object = std::get_if<DataObjectSource>(&row.source);
    // A flag is a register read as a flag, a part of a register read as one, a field of a status parameter, a main
    // parameter that equals a value, a derived reading that says so, or the answer to a limitation read (the rain
    // flag).
    const ValueCodec codec = source == nullptr ? ValueCodec::NONE
                             : source->part    ? source->part->codec
                                               : device_register_codec(source->fn);
    const bool flag = codec == ValueCodec::BINARY || codec == ValueCodec::ANY_NONZERO ||
                      codec == ValueCodec::FLAG_FIRST_OF_PAIR ||
                      (parameter != nullptr && parameter->form == StatusParameterForm::FIELD_EQUALS) ||
                      (main != nullptr && main->form == StatusValueForm::EQUALS) ||
                      (derived != nullptr && derived->codec == ValueCodec::BINARY) ||
                      (object != nullptr &&
                       (object->codec == ValueCodec::MARKED_BINARY || object->codec == ValueCodec::BINARY_U16_BE)) ||
                      std::holds_alternative<LimitationSource>(row.source);
    EXPECT_EQ(reading_value_kind(row), flag ? ReadingValueKind::FLAG : ReadingValueKind::NUMBER) << row.name;
  }
  // The values the entities rely on, by name.
  const auto kind = [](DeviceReading reading) { return reading_value_kind(*find_device_reading(reading)); };
  EXPECT_EQ(kind(DeviceReading::WINDOW_OPEN), ReadingValueKind::FLAG);
  EXPECT_EQ(kind(DeviceReading::OPEN_WINDOW_DETECTION), ReadingValueKind::FLAG);
  EXPECT_EQ(kind(DeviceReading::HEATING_LEVEL), ReadingValueKind::NAMED);
  EXPECT_EQ(kind(DeviceReading::ENERGY_TOTAL), ReadingValueKind::NUMBER);
  EXPECT_EQ(kind(DeviceReading::REMAINING_TIME), ReadingValueKind::NUMBER);
  EXPECT_EQ(kind(DeviceReading::HOT_WATER_TEMPERATURE), ReadingValueKind::NUMBER);
  EXPECT_EQ(kind(DeviceReading::HOT_WATER_MODE), ReadingValueKind::NAMED);
  EXPECT_EQ(kind(DeviceReading::HOT_WATER_HEAT_PUMP_BYTES), ReadingValueKind::FLAG) << "a part read as a flag";
  EXPECT_EQ(kind(DeviceReading::HOT_WATER_HEAT_PUMP), ReadingValueKind::FLAG) << "a flag derived from parts";
  EXPECT_EQ(kind(DeviceReading::HOT_WATER_BOOST), ReadingValueKind::FLAG) << "a field of a status parameter";
  EXPECT_EQ(kind(DeviceReading::HOT_WATER_CAPABILITIES), ReadingValueKind::NUMBER) << "the whole word";
  EXPECT_EQ(kind(DeviceReading::RAIN), ReadingValueKind::FLAG) << "the answer to a limitation read";
  EXPECT_EQ(kind(DeviceReading::SUN_LEVEL), ReadingValueKind::NUMBER) << "an event's value";
  EXPECT_EQ(kind(DeviceReading::BATTERY_LEVEL), ReadingValueKind::NUMBER);
  EXPECT_EQ(kind(DeviceReading::BATTERY_STATE), ReadingValueKind::NAMED);
  EXPECT_EQ(kind(DeviceReading::BATTERY_LOW), ReadingValueKind::FLAG) << "a derived flag";
}

TEST(DeviceReadings, ADataObjectReadingOfAFlagCodecIsAFlag) {
  const DeviceReadingRow row = {
      .name = "flag",
      .source =
          DataObjectSource{
              .recipe = 0, .offset = 0, .first = 0, .length = 1, .codec = ValueCodec::BINARY, .max_value = 0},
      .reading = DeviceReading::COUNT,
      .poll = ReadingPoll::NOT_POLLED};
  EXPECT_EQ(reading_value_kind(row), ReadingValueKind::FLAG);
}

TEST(DeviceReadings, OnlyTheHeatingLevelTheWaterHeaterModeTheBatteryStateAndTheWeatherIconHaveValueNames) {
  for (const DeviceReadingRow &row : device_readings()) {
    EXPECT_EQ(
        row.value_name != nullptr,
        row.reading == DeviceReading::HEATING_LEVEL || row.reading == DeviceReading::HOT_WATER_MODE ||
            row.reading == DeviceReading::HOT_WATER_OPERATING_RANGE || row.reading == DeviceReading::BATTERY_STATE ||
            row.reading == DeviceReading::WEATHER_CONDITION || row.reading == DeviceReading::BOILER_HEATING_MODE ||
            row.reading == DeviceReading::BOILER_HEATING_PERIOD || row.reading == DeviceReading::BOILER_HOT_WATER_MODE)
        << row.name;
    // The name of a value is written by name only where an entity asks for it: the weather icon is the one.
    EXPECT_EQ(row.value_for_name != nullptr, row.reading == DeviceReading::WEATHER_CONDITION ||
                                                 row.reading == DeviceReading::HOT_WATER_OPERATING_RANGE ||
                                                 row.reading == DeviceReading::BOILER_HEATING_MODE ||
                                                 row.reading == DeviceReading::BOILER_HOT_WATER_MODE)
        << row.name;
  }
  const DeviceReadingRow *battery = find_device_reading(DeviceReading::BATTERY_STATE);
  ASSERT_NE(battery, nullptr);
  EXPECT_STREQ(battery->value_name(static_cast<uint8_t>(BatteryState::LOW_CHARGE)), "low");
  EXPECT_STREQ(battery->value_name(static_cast<uint8_t>(BatteryState::NORMAL_CHARGE)), "normal");
  EXPECT_STREQ(battery->value_name(static_cast<uint8_t>(BatteryState::FULL_CHARGE)), "full");
  EXPECT_EQ(battery->value_name(static_cast<uint8_t>(BatteryState::NOT_REPORTED)), nullptr)
      << "no battery is an absent reading, never a stored name";
  EXPECT_EQ(battery->value_name(4), nullptr);
  EXPECT_STREQ(find_device_reading(DeviceReading::HOT_WATER_MODE)->value_name(0), "auto");
  const DeviceReadingRow *level = find_device_reading(DeviceReading::HEATING_LEVEL);
  ASSERT_NE(level, nullptr);
  EXPECT_STREQ(level->value_name(heating_level::COMFORT), "comfort");
  EXPECT_EQ(level->value_name(0x40), nullptr) << "a value of no level has no name";
  EXPECT_EQ(level->feature, DeviceFeature::REPORTS_HEATING_LEVEL);
}

// === The registers a reading makes the poll read ===

TEST(DeviceReadings, ARegisterReadingPollsItsRegisterAndADerivedOneThoseItNames) {
  const auto polled = [](DeviceReading reading) {
    const auto registers = reading_polled_registers(*find_device_reading(reading));
    return std::vector<DeviceRegister>(registers.begin(), registers.end());
  };
  EXPECT_EQ(polled(DeviceReading::ENERGY_TOTAL), std::vector<DeviceRegister>{DeviceRegister::ENERGY_TOTAL});
  EXPECT_EQ(polled(DeviceReading::OCCUPANCY), std::vector<DeviceRegister>{DeviceRegister::PRESENCE})
      << "the reading's name is not its register's";
  EXPECT_EQ(polled(DeviceReading::REMAINING_TIME),
            (std::vector<DeviceRegister>{DeviceRegister::BOOST_REMAINING, DeviceRegister::DRYING_REMAINING}));
}

TEST(DeviceReadings, TheDryersPresenceReadingIsItsOwnRowOnItsOwnRegisterAndCapability) {
  const DeviceReadingRow *row = find_device_reading(DeviceReading::ROOM_OCCUPANCY);
  ASSERT_NE(row, nullptr);
  EXPECT_EQ(row->poll, ReadingPoll::WHEN_ASKED) << "an opt-in reading";
  EXPECT_EQ(row->feature, std::optional(DeviceFeature::ROOM_OCCUPANCY));
  EXPECT_EQ(reading_register(DeviceReading::ROOM_OCCUPANCY), DeviceRegister::ROOM_OCCUPANCY);
  EXPECT_EQ(reading_value_kind(*row), ReadingValueKind::FLAG) << "a binary sensor";
  // The radiator's presence reading is another row, of the register it had before.
  EXPECT_EQ(reading_register(DeviceReading::OCCUPANCY), DeviceRegister::PRESENCE);
  EXPECT_EQ(find_device_reading(DeviceReading::OCCUPANCY)->feature, std::optional(DeviceFeature::OCCUPANCY));
}

TEST(DeviceReadings, TheDryersPresenceIsPolledOnlyWhereAskedAndOnlyForTheCapability) {
  IoDevice towel_dryer;
  test::set_kind(towel_dryer, DeviceType::ELECTRICAL_HEATER, 1, DeviceModel::TOWEL_DRYER);
  IoDevice radiator;
  test::set_kind(radiator, DeviceType::ELECTRICAL_HEATER, 1, DeviceModel::NONE);
  const auto polled = [](const IoDevice &dev, ReadingPoll policy) {
    const HeaterPollList reads = device_poll_reads(dev, policy);
    return std::count(reads.begin(), reads.end(), DeviceRegister::ROOM_OCCUPANCY);
  };

  EXPECT_EQ(polled(towel_dryer, ReadingPoll::WHEN_ASKED), 0) << "nothing asked for it";
  ask_register_reading(towel_dryer, DeviceRegister::ROOM_OCCUPANCY);
  ask_register_reading(radiator, DeviceRegister::ROOM_OCCUPANCY);
  EXPECT_EQ(polled(towel_dryer, ReadingPoll::WHEN_ASKED), 1);
  EXPECT_EQ(polled(radiator, ReadingPoll::WHEN_ASKED), 0) << "a radiator has no such sensor, asked or not";
  for (const ReadingPoll policy :
       {ReadingPoll::EVERY_POLL, ReadingPoll::EVERY_POLL_MAY_MISS, ReadingPoll::ONCE_AFTER_BOOT}) {
    EXPECT_EQ(polled(towel_dryer, policy), 0);
  }
}

TEST(DeviceReadings, TheDryersPresenceIsTheFirstByteOfItsAnswerAndAShortAnswerIsNoState) {
  IoDevice dev;
  const auto answer = [&dev](std::vector<uint8_t> bytes) {
    return store_register_reply(dev, DeviceRegister::ROOM_OCCUPANCY, bytes);
  };

  EXPECT_TRUE(answer({0x00, 0x00}));
  EXPECT_FLOAT_EQ(*reading_value(dev, DeviceReading::ROOM_OCCUPANCY), 0.0F) << "an empty room";
  EXPECT_TRUE(answer({0x01, 0x00}));
  EXPECT_FLOAT_EQ(*reading_value(dev, DeviceReading::ROOM_OCCUPANCY), 1.0F) << "someone in the room";
  EXPECT_TRUE(answer({0x00, 0x00}));
  EXPECT_FLOAT_EQ(*reading_value(dev, DeviceReading::ROOM_OCCUPANCY), 0.0F);

  EXPECT_FALSE(answer({0x01})) << "a cut-off answer";
  EXPECT_FALSE(answer({})) << "an empty answer";
  EXPECT_FALSE(answer({0x02, 0x00})) << "not a flag";
  EXPECT_FLOAT_EQ(*reading_value(dev, DeviceReading::ROOM_OCCUPANCY), 0.0F) << "nothing but a value replaces a state";
  EXPECT_FALSE(reading_value(dev, DeviceReading::OCCUPANCY).has_value()) << "the radiator's reading is another one";
}

// === A towel dryer's room sensors ===

namespace {

/// Store a room sensors answer of a dryer, as a poll does; true when a reading now holds a value from it.
bool store_room_sensors(IoDevice &dev, const std::vector<uint8_t> &value_bytes) {
  return store_register_reply(dev, DeviceRegister::ROOM_SENSORS, value_bytes);
}

}  // namespace

TEST(DeviceReadings, TheDryersRoomSensorsAreThreeSlicesOfOneRegisterOnOneCapability) {
  for (const DeviceReading reading :
       {DeviceReading::ROOM_HUMIDITY, DeviceReading::ROOM_SENSOR_TEMPERATURE, DeviceReading::ROOM_LIGHT_LEVEL}) {
    const DeviceReadingRow *row = find_device_reading(reading);
    ASSERT_NE(row, nullptr);
    EXPECT_EQ(row->poll, ReadingPoll::WHEN_ASKED) << row->name << ": opt-in";
    EXPECT_EQ(row->feature, std::optional(DeviceFeature::ROOM_SENSORS)) << row->name;
    EXPECT_EQ(reading_register(reading), DeviceRegister::ROOM_SENSORS) << row->name;
    EXPECT_EQ(reading_value_kind(*row), ReadingValueKind::NUMBER) << row->name;
  }
  EXPECT_NE(DeviceReading::ROOM_SENSOR_TEMPERATURE, DeviceReading::ROOM_TEMPERATURE) << "not the heater's own";
}

TEST(DeviceReadings, TheRoomSensorsOfTheSymphoniksPushedFrameDecodeToLightHumidityAndTemperature) {
  IoDevice dev;
  // `00 0A 00 79 01 DD 00` (issue #263): nobody, light 10, 37.7 %, 22.1 degrees.
  EXPECT_TRUE(store_room_sensors(dev, {0x00, 0x0A, 0x00, 0x79, 0x01, 0xDD, 0x00}));
  EXPECT_FLOAT_EQ(*reading_value(dev, DeviceReading::ROOM_LIGHT_LEVEL), 10.0F);
  EXPECT_FLOAT_EQ(*reading_value(dev, DeviceReading::ROOM_HUMIDITY), 37.7F);
  EXPECT_FLOAT_EQ(*reading_value(dev, DeviceReading::ROOM_SENSOR_TEMPERATURE), 22.1F);
  EXPECT_FALSE(reading_value(dev, DeviceReading::ROOM_OCCUPANCY).has_value()) << "the presence byte is not read here";
}

TEST(DeviceReadings, EveryRoomSensorsValueTheSymphonikPushedIsARoomsValue) {
  // The eleven value bytes of register 0x0140 that a Thermor Symphonik pushed in two tests of about an hour (issue
  // #263, which gives the value bytes and not the frames). Over that hour the humidity ran 37.7 to 38.2 % and the
  // temperature 22.1 to 21.8 degrees, while the light level fell from 10 to 0.
  const std::vector<std::vector<uint8_t>> pushed = {
      {0x00, 0x0A, 0x00, 0x79, 0x01, 0xDD, 0x00}, {0x01, 0x01, 0x00, 0x79, 0x01, 0xDC, 0x00},
      {0x00, 0x09, 0x00, 0x7A, 0x01, 0xDC, 0x00}, {0x00, 0x08, 0x00, 0x7B, 0x01, 0xDC, 0x00},
      {0x00, 0x08, 0x00, 0x7C, 0x01, 0xDB, 0x00}, {0x00, 0x07, 0x00, 0x7C, 0x01, 0xDA, 0x00},
      {0x01, 0x01, 0x00, 0x7C, 0x01, 0xDA, 0x00}, {0x00, 0x06, 0x00, 0x7C, 0x01, 0xDA, 0x00},
      {0x01, 0x01, 0x00, 0x7C, 0x01, 0xDA, 0x00}, {0x01, 0x04, 0x00, 0x7C, 0x01, 0xDA, 0x00},
      {0x00, 0x00, 0x00, 0x7E, 0x01, 0xDA, 0x00},
  };
  for (const std::vector<uint8_t> &value : pushed) {
    EXPECT_FALSE(register_reply_is_no_value(DeviceRegister::ROOM_SENSORS, value));
    IoDevice dev;
    ASSERT_TRUE(store_room_sensors(dev, value));
    EXPECT_NEAR(*reading_value(dev, DeviceReading::ROOM_HUMIDITY), 37.95F, 0.26F);
    EXPECT_NEAR(*reading_value(dev, DeviceReading::ROOM_SENSOR_TEMPERATURE), 21.95F, 0.16F);
    EXPECT_LE(*reading_value(dev, DeviceReading::ROOM_LIGHT_LEVEL), 10.0F);
  }

  IoDevice last;
  ASSERT_TRUE(store_room_sensors(last, pushed.back()));
  EXPECT_FLOAT_EQ(*reading_value(last, DeviceReading::ROOM_LIGHT_LEVEL), 0.0F) << "a light level of 0 is a value";
  EXPECT_FLOAT_EQ(*reading_value(last, DeviceReading::ROOM_HUMIDITY), 38.2F);
  EXPECT_FLOAT_EQ(*reading_value(last, DeviceReading::ROOM_SENSOR_TEMPERATURE), 21.8F);
}

TEST(DeviceReadings, TheRoomTemperatureIsSignedAndTheLightLevelUsesTheWholeWord) {
  IoDevice dev;
  EXPECT_TRUE(store_room_sensors(dev, {0x01, 0x34, 0x12, 0xE8, 0x01, 0x9C, 0xFF}));
  EXPECT_FLOAT_EQ(*reading_value(dev, DeviceReading::ROOM_LIGHT_LEVEL), 4660.0F) << "0x1234";
  EXPECT_FLOAT_EQ(*reading_value(dev, DeviceReading::ROOM_HUMIDITY), 48.8F);
  EXPECT_FLOAT_EQ(*reading_value(dev, DeviceReading::ROOM_SENSOR_TEMPERATURE), -10.0F) << "a cold room";
}

TEST(DeviceReadings, ADryerWithoutRoomSensorsAnswersAPatternThatGivesNoReadingAValue) {
  IoDevice dev;
  ASSERT_TRUE(store_room_sensors(dev, {0x00, 0x0A, 0x00, 0x79, 0x01, 0xDD, 0x00}));

  // The Allure's answer (issue #285): light 0, humidity 100.0 % and temperature 0 together. Nothing is stored, and the
  // readings keep what they held until the poll marks them absent.
  const std::vector<uint8_t> absent = {0x00, 0x00, 0x00, 0xE8, 0x03, 0x00, 0x00};
  EXPECT_TRUE(register_reply_is_no_value(DeviceRegister::ROOM_SENSORS, absent));
  EXPECT_FALSE(store_room_sensors(dev, absent));
  EXPECT_FLOAT_EQ(*reading_value(dev, DeviceReading::ROOM_HUMIDITY), 37.7F);

  IoDevice fresh;
  EXPECT_FALSE(store_room_sensors(fresh, absent));
  for (const DeviceReading reading :
       {DeviceReading::ROOM_HUMIDITY, DeviceReading::ROOM_SENSOR_TEMPERATURE, DeviceReading::ROOM_LIGHT_LEVEL})
    EXPECT_FALSE(reading_value(fresh, reading).has_value());
}

TEST(DeviceReadings, OnlyTheWholePatternMeansNoSensorsAndTheRoomsEachValueIsAValueOnItsOwn) {
  const auto no_value = [](std::vector<uint8_t> bytes) {
    return register_reply_is_no_value(DeviceRegister::ROOM_SENSORS, bytes);
  };
  EXPECT_TRUE(no_value({0x01, 0x00, 0x00, 0xE8, 0x03, 0x00, 0x00})) << "the presence byte is not part of the rule";
  EXPECT_FALSE(no_value({0x00, 0x01, 0x00, 0xE8, 0x03, 0x00, 0x00})) << "light 1";
  EXPECT_FALSE(no_value({0x00, 0x00, 0x00, 0xE7, 0x03, 0x00, 0x00})) << "99.9 %";
  EXPECT_FALSE(no_value({0x00, 0x00, 0x00, 0xE8, 0x03, 0x01, 0x00})) << "0.1 degrees";
  EXPECT_FALSE(no_value({0x00, 0x00, 0x00, 0xE8, 0x03, 0x00})) << "a cut-off answer is not the pattern";
  EXPECT_FALSE(no_value({})) << "an empty answer is another case: no bytes at all";
  EXPECT_FALSE(register_reply_is_no_value(DeviceRegister::ROOM_OCCUPANCY, std::vector<uint8_t>{0x00, 0x00}))
      << "another register has no such pattern";
}

TEST(DeviceReadings, ACutOffRoomSensorsAnswerKeepsOnlyTheValuesItCarries) {
  IoDevice dev;
  EXPECT_TRUE(store_room_sensors(dev, {0x00, 0x0A, 0x00, 0x79, 0x01}));
  EXPECT_FLOAT_EQ(*reading_value(dev, DeviceReading::ROOM_LIGHT_LEVEL), 10.0F);
  EXPECT_FLOAT_EQ(*reading_value(dev, DeviceReading::ROOM_HUMIDITY), 37.7F);
  EXPECT_FALSE(reading_value(dev, DeviceReading::ROOM_SENSOR_TEMPERATURE).has_value()) << "the word is cut off";
}

TEST(DeviceReadings, TheRoomSensorsRegisterIsOneReadHoweverManyOfTheThreeAreAsked) {
  IoDevice towel_dryer;
  test::set_kind(towel_dryer, DeviceType::ELECTRICAL_HEATER, 1, DeviceModel::TOWEL_DRYER);
  IoDevice radiator;
  test::set_kind(radiator, DeviceType::ELECTRICAL_HEATER, 1, DeviceModel::NONE);
  const auto reads = [](const IoDevice &dev) {
    const HeaterPollList list = device_poll_reads(dev, ReadingPoll::WHEN_ASKED);
    return std::count(list.begin(), list.end(), DeviceRegister::ROOM_SENSORS);
  };

  EXPECT_EQ(reads(towel_dryer), 0) << "nothing asked for it";
  ask_register_reading(towel_dryer, DeviceRegister::ROOM_SENSORS);
  EXPECT_EQ(reads(towel_dryer), 1) << "three slices, one read";
  ask_register_reading(radiator, DeviceRegister::ROOM_SENSORS);
  EXPECT_EQ(reads(radiator), 0) << "a radiator has no room sensors, asked or not";
}

TEST(DeviceReadings, ASettingIsTheRegisterItWrites) {
  EXPECT_EQ(reading_register(DeviceReading::OCCUPANCY_DETECTION), DeviceRegister::OCCUPANCY_DETECTION);
  EXPECT_EQ(reading_register(DeviceReading::OPEN_WINDOW_DETECTION), DeviceRegister::OPEN_WINDOW_DETECTION);
  EXPECT_FALSE(reading_register(DeviceReading::REMAINING_TIME).has_value()) << "a derived value is no register";
  EXPECT_FALSE(reading_register(DeviceReading::COUNT).has_value());
}

// === Reading a value, per source kind ===

TEST(DeviceReadings, ARegisterReadingHasNoValueUntilTheRegisterIsRead) {
  IoDevice dev;
  EXPECT_FALSE(reading_value(dev, DeviceReading::ENERGY_TOTAL).has_value());
  EXPECT_FALSE(reading_value(dev, DeviceReading::CENTRAL_HEATING_MODE).has_value());
  EXPECT_FALSE(reading_value(dev, DeviceReading::COUNT).has_value());
}

TEST(DeviceReadings, ANumberAndAFlagBothComeBackAsTheirValue) {
  IoDevice dev;
  test::store_reading(dev, DeviceRegister::ENERGY_TOTAL, 40000.0F);
  test::store_reading(dev, DeviceRegister::CENTRAL_HEATING_MODE, 0.0F);
  test::store_reading(dev, DeviceRegister::PRESENCE, 1.0F);
  EXPECT_FLOAT_EQ(*reading_value(dev, DeviceReading::ENERGY_TOTAL), 40000.0F) << "past what a flag byte holds";
  EXPECT_FLOAT_EQ(*reading_value(dev, DeviceReading::CENTRAL_HEATING_MODE), 0.0F) << "off, because the device said so";
  EXPECT_FLOAT_EQ(*reading_value(dev, DeviceReading::OCCUPANCY), 1.0F);
}

TEST(DeviceReadings, ADroppedReadingHasNoValueAgain) {
  IoDevice dev;
  test::store_reading(dev, DeviceRegister::ENERGY_TOTAL, 100.0F);
  test::clear_reading(dev, DeviceRegister::ENERGY_TOTAL);
  EXPECT_FALSE(reading_value(dev, DeviceReading::ENERGY_TOTAL).has_value());
}

TEST(DeviceReadings, TheRemainingTimeFollowsTheTemporaryState) {
  IoDevice readings = readings_in_state(HeatingTemporaryState::BOOST);
  test::store_reading(readings, DeviceRegister::BOOST_REMAINING, 55.0F);
  test::store_reading(readings, DeviceRegister::DRYING_REMAINING,
                      28.0F);  // an older drying run's value stays out of it
  EXPECT_FLOAT_EQ(*reading_value(readings, DeviceReading::REMAINING_TIME), 55.0F);

  test::store_reading(readings, DeviceRegister::TEMPORARY_STATE, static_cast<float>(HeatingTemporaryState::DRYING));
  EXPECT_FLOAT_EQ(*reading_value(readings, DeviceReading::REMAINING_TIME), 28.0F);

  test::store_reading(readings, DeviceRegister::TEMPORARY_STATE, static_cast<float>(HeatingTemporaryState::NONE));
  EXPECT_FLOAT_EQ(*reading_value(readings, DeviceReading::REMAINING_TIME), 0.0F)
      << "no run: 0, whatever an earlier run left";
}

TEST(DeviceReadings, TheRemainingTimeHasNoValueUntilItIsKnown) {
  const auto remaining = [](const IoDevice &readings) {
    return reading_value(readings, DeviceReading::REMAINING_TIME);
  };
  EXPECT_FALSE(remaining(IoDevice{}).has_value()) << "state not read";

  IoDevice boosting = readings_in_state(HeatingTemporaryState::BOOST);
  EXPECT_FALSE(remaining(boosting).has_value()) << "the run's register not read yet";
  test::store_reading(boosting, DeviceRegister::BOOST_REMAINING, 60.0F);
  EXPECT_FLOAT_EQ(*remaining(boosting), 60.0F);
  test::clear_reading(boosting, DeviceRegister::BOOST_REMAINING);
  EXPECT_FALSE(remaining(boosting).has_value()) << "a dropped reading is no value";
}

// === Registers read only while another holds a value ===

TEST(DeviceReadings, TheTimeLeftOfARunIsDueOnlyWhileThatRunIsOn) {
  const IoDevice idle = readings_in_state(HeatingTemporaryState::NONE);
  EXPECT_FALSE(heating_register_due(DeviceRegister::BOOST_REMAINING, idle));
  EXPECT_FALSE(heating_register_due(DeviceRegister::DRYING_REMAINING, idle));

  const IoDevice boosting = readings_in_state(HeatingTemporaryState::BOOST);
  EXPECT_TRUE(heating_register_due(DeviceRegister::BOOST_REMAINING, boosting));
  EXPECT_FALSE(heating_register_due(DeviceRegister::DRYING_REMAINING, boosting));

  const IoDevice drying_run = readings_in_state(HeatingTemporaryState::DRYING);
  EXPECT_FALSE(heating_register_due(DeviceRegister::BOOST_REMAINING, drying_run));
  EXPECT_TRUE(heating_register_due(DeviceRegister::DRYING_REMAINING, drying_run));

  const IoDevice unread;
  EXPECT_FALSE(heating_register_due(DeviceRegister::BOOST_REMAINING, unread)) << "an unread state is no run";
  EXPECT_FALSE(heating_register_due(DeviceRegister::DRYING_REMAINING, unread));
}

TEST(DeviceReadings, ARegisterWithoutAConditionIsAlwaysDue) {
  for (const DeviceRegister fn : {DeviceRegister::ENERGY_TOTAL, DeviceRegister::BOOST_DURATION,
                                  DeviceRegister::DRYING_DURATION, DeviceRegister::CENTRAL_HEATING_MODE}) {
    EXPECT_TRUE(heating_register_due(fn, IoDevice{})) << device_register_name(fn);
  }
  EXPECT_TRUE(heating_register_due(DeviceRegister::ROOM_TEMPERATURE, IoDevice{})) << "a row without a condition";
}

TEST(DeviceReadings, ARegisterWithoutAReadingRowIsAlwaysDue) {
  // The registers the heater poll reads for their own sake (a model name, the heating level) carry no reading row.
  std::optional<DeviceRegister> without_row;
  for (unsigned i = 0; i < static_cast<unsigned>(DeviceRegister::COUNT); ++i) {
    if (find_register_reading(static_cast<DeviceRegister>(i)) == nullptr)
      without_row = static_cast<DeviceRegister>(i);
  }
  ASSERT_TRUE(without_row.has_value()) << "some register is no reading";
  EXPECT_TRUE(heating_register_due(*without_row, IoDevice{})) << device_register_name(*without_row);
}

TEST(DeviceReadings, AWrittenTemporaryStateForgetsTheTimeLeftOfBothRunsAndNothingElse) {
  IoDevice readings = readings_in_state(HeatingTemporaryState::BOOST);
  test::store_reading(readings, DeviceRegister::BOOST_REMAINING, 40.0F);
  test::store_reading(readings, DeviceRegister::DRYING_REMAINING, 12.0F);
  test::store_reading(readings, DeviceRegister::BOOST_DURATION, 60.0F);

  EXPECT_TRUE(clear_readings_read_only_while(DeviceRegister::TEMPORARY_STATE, readings));
  EXPECT_FALSE(test::has_reading(readings, DeviceRegister::BOOST_REMAINING));
  EXPECT_FALSE(test::has_reading(readings, DeviceRegister::DRYING_REMAINING));
  EXPECT_FLOAT_EQ(test::number_read(readings, DeviceRegister::BOOST_DURATION), 60.0F);
  EXPECT_EQ(test::wire_read(readings, DeviceRegister::TEMPORARY_STATE),
            static_cast<int16_t>(HeatingTemporaryState::BOOST));

  EXPECT_FALSE(clear_readings_read_only_while(DeviceRegister::TEMPORARY_STATE, readings)) << "nothing left to clear";
  test::store_reading(readings, DeviceRegister::BOOST_REMAINING, 40.0F);
  EXPECT_FALSE(clear_readings_read_only_while(DeviceRegister::TOWEL_MODE, readings)) << "no row depends on the mode";
  EXPECT_TRUE(test::has_reading(readings, DeviceRegister::BOOST_REMAINING));
}

// === The water heater's rows, selected by capability ===

TEST(DeviceReadings, AWaterHeaterIsPolledByItsRowsInTableOrderWithTheHeatingRegisterOnce) {
  const IoDevice dev = test::water_heater_record();
  ASSERT_TRUE(has_feature(dev.features, device_feature::WATER_HEATER));
  EXPECT_EQ(test::polled_registers(dev, ReadingPoll::EVERY_POLL),
            (std::vector<DeviceRegister>{DeviceRegister::DHW_WATER_TEMPERATURE, DeviceRegister::DHW_MODE,
                                         DeviceRegister::DHW_HEATING, DeviceRegister::DHW_BOOST_DURATION,
                                         DeviceRegister::DHW_AWAY_DURATION, DeviceRegister::DHW_ENERGY}))
      << "three readings are slices of the heating register: one read";
  EXPECT_EQ(test::polled_registers(dev, ReadingPoll::ONCE_AFTER_BOOT),
            (std::vector<DeviceRegister>{DeviceRegister::DHW_BRAND}));
  EXPECT_TRUE(test::polled_registers(dev, ReadingPoll::EVERY_POLL_MAY_MISS).empty());
  EXPECT_TRUE(test::polled_registers(dev, ReadingPoll::WHEN_ASKED).empty());
  EXPECT_TRUE(test::polled_registers(dev, ReadingPoll::NOT_POLLED).empty())
      << "the status readings answer the status read";
}

TEST(DeviceReadings, TheBrandIsReadUntilItHoldsAValueAndNoLonger) {
  IoDevice dev = test::water_heater_record();
  ASSERT_EQ(test::polled_registers(dev, ReadingPoll::ONCE_AFTER_BOOT).size(), 1u);
  test::store_reading(dev, DeviceRegister::DHW_BRAND, 65);
  EXPECT_TRUE(test::polled_registers(dev, ReadingPoll::ONCE_AFTER_BOOT).empty());
}

TEST(DeviceReadings, ADeviceWithoutAHeatingProfileOrTheWaterHeaterCapabilityIsPolledForNoRegister) {
  for (const DeviceType type : {DeviceType::ROLLER_SHUTTER, DeviceType::LIGHT, DeviceType::DOMESTIC_HOT_WATER}) {
    IoDevice dev;
    // The water heater's kind declared on another platform has no capability: it is not a water heater.
    dev.entity_class = DeviceCapabilityClass::SWITCH;
    test::set_kind(dev, type);
    for (const ReadingPoll policy : {ReadingPoll::EVERY_POLL, ReadingPoll::EVERY_POLL_MAY_MISS, ReadingPoll::WHEN_ASKED,
                                     ReadingPoll::ONCE_AFTER_BOOT})
      EXPECT_TRUE(test::polled_registers(dev, policy).empty()) << static_cast<int>(type);
  }
}

TEST(DeviceReadings, AWaterHeaterReplyStoresItsReadingsAndAnEmptyOrWrongOneNone) {
  IoDevice dev = test::water_heater_record();
  EXPECT_TRUE(store_register_reply(dev, DeviceRegister::DHW_MODE, std::vector<uint8_t>{0x02}));
  EXPECT_EQ(reading_wire(dev, DeviceReading::HOT_WATER_MODE), 2);
  EXPECT_FALSE(store_register_reply(dev, DeviceRegister::DHW_MODE, std::vector<uint8_t>{0x07}))
      << "a mode the register does not define";
  EXPECT_EQ(reading_wire(dev, DeviceReading::HOT_WATER_MODE), 2) << "the reading keeps its value";
  EXPECT_FALSE(store_register_reply(dev, DeviceRegister::DHW_MODE, std::vector<uint8_t>{}));
  EXPECT_FALSE(store_register_reply(dev, DeviceRegister::PAIRED_DEVICES, std::vector<uint8_t>{0x01}))
      << "a logged register";
}

TEST(DeviceReadings, ARegisterThatIsReadByPartsIsAskedClearedAndMarkedAbsentAsAWhole) {
  IoDevice dev = test::water_heater_record();
  ASSERT_TRUE(store_register_reply(dev, DeviceRegister::DHW_HEATING,
                                   std::vector<uint8_t>{0x01, 0xFF, 0x01, 0x01, 0x01, 0x00, 0x00, 0x00}));
  EXPECT_EQ(reading_wire(dev, DeviceReading::HOT_WATER_HEAT_PUMP), 1);
  EXPECT_TRUE(clear_register_reading(dev, DeviceRegister::DHW_HEATING));
  for (const DeviceReading reading :
       {DeviceReading::HOT_WATER_HEATING, DeviceReading::HOT_WATER_ELECTRIC_BACKUP, DeviceReading::HOT_WATER_HEAT_PUMP})
    EXPECT_EQ(reading_wire(dev, reading), -1);
  ask_register_reading(dev, DeviceRegister::DHW_HEATING);
  EXPECT_TRUE(register_reading_wanted(dev, DeviceRegister::DHW_HEATING));
  mark_register_reading_absent(dev, DeviceRegister::DHW_HEATING);
  EXPECT_FALSE(register_reading_wanted(dev, DeviceRegister::DHW_HEATING));
  // The register's own readings are its bytes; whether it heats and whether its heat pump runs are worked out from
  // them.
  EXPECT_TRUE(dev.reading_values.absent(reading_slot(DeviceReading::HOT_WATER_HEAT_PUMP_BYTES)));
  EXPECT_TRUE(dev.reading_values.absent(reading_slot(DeviceReading::HOT_WATER_HEATING_FIRST_BYTE)));
}

TEST(DeviceReadings, EveryStatusSetpointIsRoundedToTenthsOfADegree) {
  // 26027 steps of the 51200-step scale over -40..80 is 21.00078 degrees: the scale resolves finer than a tenth, and
  // the reading shows the tenth.
  const uint8_t bytes[] = {0x65, 0xAB};
  ASSERT_EQ((bytes[0] << 8) | bytes[1], 26027);
  const auto setpoint = decode_status_reading(DeviceReading::STATUS_SETPOINT, bytes, 0, -40.0F, 80.0F);
  ASSERT_TRUE(setpoint.has_value());
  EXPECT_EQ(*setpoint, 21.0F);
  // A main parameter beyond the scale is no temperature, and the level reading is not rounded: it is not a temperature.
  const uint8_t alias[] = {0xD8, 0x12};
  EXPECT_FALSE(decode_status_reading(DeviceReading::STATUS_SETPOINT, alias, 0, -40.0F, 80.0F).has_value());
}

// === A cover's readings ===

TEST(DeviceReadings, ACoversReadingsNeedNoCapabilityAndTheScheduledOnesDropTheirValueWhenStale) {
  IoDevice cover{};
  cover.type = DeviceType::ROLLER_SHUTTER;
  resolve_device_features(cover);
  for (const DeviceReading reading : {DeviceReading::RAIN, DeviceReading::SUN_LEVEL, DeviceReading::BATTERY_LEVEL,
                                      DeviceReading::BATTERY_STATE, DeviceReading::BATTERY_LOW}) {
    const DeviceReadingRow *row = find_device_reading(reading);
    ASSERT_NE(row, nullptr);
    EXPECT_FALSE(row->feature.has_value()) << row->name << ": a YAML key of the cover declares it";
    EXPECT_TRUE(device_can_have_reading(cover, *row)) << row->name;
    EXPECT_EQ(row->poll, ReadingPoll::NOT_POLLED) << row->name << ": no heater poll reads it";
  }
  for (const DeviceReading reading : {DeviceReading::RAIN, DeviceReading::SUN_LEVEL, DeviceReading::BATTERY_LEVEL}) {
    const DeviceReadingRow *row = find_device_reading(reading);
    EXPECT_TRUE(reading_is_scheduled(*row)) << row->name;
    EXPECT_EQ(row->stale, ReadingStale::DROP) << row->name << ": a state that changes is not kept past the misses";
  }
  for (const DeviceReading reading : {DeviceReading::BATTERY_STATE, DeviceReading::BATTERY_LOW})
    EXPECT_FALSE(reading_is_scheduled(*find_device_reading(reading))) << "a status reply answers it";
}

TEST(DeviceReadings, AStatusReplyAnswersItsMainParameterItsFunctionalParametersAndItsBatteryByte) {
  for (const DeviceReading reading : {DeviceReading::HOT_WATER_TARGET, DeviceReading::HOT_WATER_CAPABILITIES,
                                      DeviceReading::HOT_WATER_BOOST, DeviceReading::BATTERY_STATE})
    EXPECT_TRUE(reading_is_from_status_reply(*find_device_reading(reading))) << find_device_reading(reading)->name;
  for (const DeviceReading reading :
       {DeviceReading::HOT_WATER_MODE, DeviceReading::BATTERY_LEVEL, DeviceReading::BATTERY_LOW, DeviceReading::RAIN})
    EXPECT_FALSE(reading_is_from_status_reply(*find_device_reading(reading))) << find_device_reading(reading)->name;
}

TEST(DeviceReadings, OnlyAnEventOrLimitationReadingIsScheduledWithoutACapability) {
  // device_can_have_reading() lets a row without a capability onto any device: that is right only for a cover's
  // readings, which a cover's own YAML key declares. A data-object reading needs its capability, so a row that forgot
  // it would be read on every device that asks.
  for (const DeviceReadingRow &row : device_readings()) {
    if (reading_is_scheduled(row) && !row.feature.has_value()) {
      EXPECT_TRUE(std::holds_alternative<EventSource>(row.source) ||
                  std::holds_alternative<LimitationSource>(row.source))
          << row.name;
    }
  }
}

TEST(DeviceReadings, ARowThatNamesACapabilityStaysOutOfADeviceThatLacksIt) {
  IoDevice cover{};
  cover.type = DeviceType::ROLLER_SHUTTER;
  resolve_device_features(cover);
  const DeviceReadingRow *energy = find_device_reading(DeviceReading::ENERGY_TOTAL);
  ASSERT_NE(energy, nullptr);
  EXPECT_FALSE(device_can_have_reading(cover, *energy));
}

TEST(DeviceReadings, TheBatteryFlagIsOnForALowBatteryOffForOtherLevelsAndNoneWithoutALevel) {
  IoDevice dev{};
  const size_t slot = reading_slot(DeviceReading::BATTERY_STATE);
  EXPECT_FALSE(reading_value(dev, DeviceReading::BATTERY_LOW).has_value()) << "nothing read yet";
  EXPECT_EQ(battery_state_of(dev), BatteryState::NOT_REPORTED);

  dev.reading_values.store(slot, static_cast<float>(BatteryState::LOW_CHARGE));
  EXPECT_EQ(reading_value(dev, DeviceReading::BATTERY_LOW), std::optional<float>(1.0F));
  EXPECT_EQ(battery_state_of(dev), BatteryState::LOW_CHARGE);
  dev.reading_values.store(slot, static_cast<float>(BatteryState::NORMAL_CHARGE));
  EXPECT_EQ(reading_value(dev, DeviceReading::BATTERY_LOW), std::optional<float>(0.0F));
  dev.reading_values.store(slot, static_cast<float>(BatteryState::FULL_CHARGE));
  EXPECT_EQ(reading_value(dev, DeviceReading::BATTERY_LOW), std::optional<float>(0.0F));

  dev.reading_values.mark_absent(slot);
  EXPECT_FALSE(reading_value(dev, DeviceReading::BATTERY_LOW).has_value()) << "off must mean a device said so";
  EXPECT_EQ(battery_state_of(dev), BatteryState::NOT_REPORTED);
}

TEST(DeviceReadings, TheSunLevelRowAppliesTheEstimatedLuxFactorWhenItDecodes) {
  const DeviceReadingRow *row = find_device_reading(DeviceReading::SUN_LEVEL);
  ASSERT_NE(row, nullptr);
  const auto *source = std::get_if<EventSource>(&row->source);
  ASSERT_NE(source, nullptr);
  EXPECT_EQ(source->event, EVENT_LOCAL_SENSOR);
  EXPECT_EQ(source->factor, 100) << "one step of the device's value is 100 lux";
  EXPECT_EQ(source->type_byte, std::optional<uint8_t>(LOCAL_SENSOR_TYPE_SUN));
}

// === The store door ===

TEST(DeviceReadingStore, TheDoorStoresClearsAndMarksAbsentByReading) {
  IoDevice dev;
  mark_reading_absent(dev, DeviceReading::ENERGY_TOTAL);
  EXPECT_TRUE(reading_absent(dev, DeviceReading::ENERGY_TOTAL));
  store_reading(dev, DeviceReading::ENERGY_TOTAL, 12.0F);
  EXPECT_FALSE(reading_absent(dev, DeviceReading::ENERGY_TOTAL)) << "a stored value lifts the absent mark";
  EXPECT_EQ(reading_value(dev, DeviceReading::ENERGY_TOTAL), 12.0F);
  clear_reading(dev, DeviceReading::ENERGY_TOTAL);
  EXPECT_FALSE(reading_value(dev, DeviceReading::ENERGY_TOTAL).has_value());
  mark_reading_absent(dev, DeviceReading::ENERGY_TOTAL);
  EXPECT_TRUE(reading_absent(dev, DeviceReading::ENERGY_TOTAL));
  EXPECT_FALSE(reading_asked(dev, DeviceReading::BATTERY_STATE));
  ask_reading(dev, DeviceReading::BATTERY_STATE);
  EXPECT_TRUE(reading_asked(dev, DeviceReading::BATTERY_STATE));
}

TEST(DeviceReadingStore, AValueStaysReportedThroughAClearAndAnAbsentMarkUntilTheNextBoot) {
  IoDevice dev;
  EXPECT_FALSE(reading_reported(dev, DeviceReading::ENERGY_TOTAL));
  store_reading(dev, DeviceReading::ENERGY_TOTAL, 1.0F);
  EXPECT_TRUE(reading_reported(dev, DeviceReading::ENERGY_TOTAL));
  clear_reading(dev, DeviceReading::ENERGY_TOTAL);
  EXPECT_TRUE(reading_reported(dev, DeviceReading::ENERGY_TOTAL)) << "a clear drops the value, not the fact";
  mark_reading_absent(dev, DeviceReading::ENERGY_TOTAL);
  EXPECT_TRUE(reading_reported(dev, DeviceReading::ENERGY_TOTAL));
  EXPECT_FALSE(reading_reported(dev, DeviceReading::OCCUPANCY)) << "per reading";
  DeviceReadingValues values;
  EXPECT_FALSE(values.reported(DeviceReadingValues::SLOTS)) << "out of range reads as nothing";
}

TEST(DeviceReadingValues, EveryAnswerIsCountedAndForgettingAValueIsNone) {
  DeviceReadingValues values;
  values.store(3, 1.0F);
  values.store(3, 1.0F);
  EXPECT_EQ(values.answers(3), 2) << "the same value again is an answer";
  values.clear(3);
  EXPECT_EQ(values.answers(3), 2) << "the hub dropped it, the device said nothing";
  values.store_no_value(3);
  EXPECT_EQ(values.answers(3), 3);
  EXPECT_FALSE(values.value(3));
  values.mark_absent(3);
  EXPECT_EQ(values.answers(3), 4);
  values.store(3, 2.0F);
  values.count_answer(3);
  EXPECT_EQ(values.answers(3), 6) << "an answer that is no value of the reading";
  EXPECT_EQ(values.value(3), 2.0F) << "the value held before stays";
  EXPECT_EQ(values.answers(4), 0);
  EXPECT_EQ(values.answers(DeviceReadingValues::SLOTS), 0) << "out of range reads as nothing";
}

TEST(DeviceReadingStore, AMainParameterIsStoredOnlyWhenItIsAValueOfTheReading) {
  IoDevice dev;
  const std::vector<uint8_t> level{HEATING_LEVEL_MP_PREFIX, heating_level::ECO};
  const StatusStore first =
      store_status_main_parameter(dev, DeviceReading::HEATING_LEVEL, level, HEATING_LEVEL_MP_PREFIX);
  ASSERT_TRUE(first.value.has_value());
  EXPECT_TRUE(first.changed);
  EXPECT_EQ(test::wire_read(dev, DeviceReading::HEATING_LEVEL), heating_level::ECO);
  EXPECT_FALSE(store_status_main_parameter(dev, DeviceReading::HEATING_LEVEL, level, HEATING_LEVEL_MP_PREFIX).changed)
      << "the same value again is no change";
  const std::vector<uint8_t> other_prefix{0x12, 0x34};
  const StatusStore none =
      store_status_main_parameter(dev, DeviceReading::HEATING_LEVEL, other_prefix, HEATING_LEVEL_MP_PREFIX);
  EXPECT_FALSE(none.value.has_value());
  EXPECT_EQ(test::wire_read(dev, DeviceReading::HEATING_LEVEL), heating_level::ECO)
      << "a main parameter that is none of the reading leaves it to the caller";
}

// === The card role of a reading ===

TEST(DeviceReadings, OnlyTheRoomTemperatureAndTheSetpointsServeTheCard) {
  for (const DeviceReadingRow &row : device_readings()) {
    const bool serves_card = row.reading == DeviceReading::ROOM_TEMPERATURE || row.reading == DeviceReading::SETPOINT ||
                             row.reading == DeviceReading::MAX_SETPOINT;
    EXPECT_EQ(row.card != CardUse::NONE, serves_card) << row.name;
  }
  EXPECT_EQ(find_device_reading(DeviceReading::ROOM_TEMPERATURE)->card, CardUse::CURRENT_TEMPERATURE);
  EXPECT_EQ(find_device_reading(DeviceReading::SETPOINT)->card, CardUse::TARGET_TEMPERATURE);
  EXPECT_EQ(find_device_reading(DeviceReading::MAX_SETPOINT)->card, CardUse::TARGET_TEMPERATURE);
}

// === A table of all zones (ADR 0177) ===

namespace {

/// The room temperatures of a unit as a table at 0x0189, beside the single entry of zone 1 at 0x018A.
constexpr DataObjectSource ZONE_TEMPERATURE_TABLE{
    .recipe = TRANSFER_RECIPE_ATLANTIC_HEAT_PUMP,
    .offset = 0x018A,
    .first = 0,
    .length = 3,
    .codec = ValueCodec::MARKED_TENTHS_S16_BE,
    .max_value = 0,
    .zone_distance = TRANSFER_ZONE_DISTANCE,
    .table = DataObjectTable{.offset = 0x0189, .first = 1, .zone_bytes = 2}};

/// The table a heat pump with two zones answered (issue #244).
const std::vector<uint8_t> HEAT_PUMP_TABLE = {0x80, 0x00, 0xBE, 0x00, 0xD5};

}  // namespace

TEST(DeviceReadingTable, EachZoneReadsItsOwnBytesOfThePublicHeatPumpTable) {
  EXPECT_EQ(decode_data_object_table(ZONE_TEMPERATURE_TABLE, 1, HEAT_PUMP_TABLE), std::optional<float>(19.0F));
  EXPECT_EQ(decode_data_object_table(ZONE_TEMPERATURE_TABLE, 2, HEAT_PUMP_TABLE), std::optional<float>(21.3F));
  EXPECT_EQ(decode_data_object_table(ZONE_TEMPERATURE_TABLE, 2, HEAT_PUMP_TABLE),
            decode_data_object_reading(ZONE_TEMPERATURE_TABLE, std::vector<uint8_t>{0x80, 0x00, 0xD5}))
      << "a table and the single entry give the same value";
}

TEST(DeviceReadingTable, AZoneWhoseBytesHoldNoValueHasNone) {
  EXPECT_FALSE(decode_data_object_table(ZONE_TEMPERATURE_TABLE, 3, HEAT_PUMP_TABLE)) << "beyond the data";
  EXPECT_FALSE(decode_data_object_table(ZONE_TEMPERATURE_TABLE, 2, std::vector<uint8_t>{0x80, 0x00, 0xBE, 0x00}))
      << "half of the value";
  EXPECT_FALSE(decode_data_object_table(ZONE_TEMPERATURE_TABLE, 1, std::vector<uint8_t>{}));
  EXPECT_FALSE(decode_data_object_table(ZONE_TEMPERATURE_TABLE, 1, std::vector<uint8_t>{0x81, 0x00, 0xBE}))
      << "the table's marker stands for every zone";

  DataObjectSource ranged = ZONE_TEMPERATURE_TABLE;
  ranged.range = ValueRange{5.0F, 20.0F};
  EXPECT_TRUE(decode_data_object_table(ranged, 1, HEAT_PUMP_TABLE));
  EXPECT_FALSE(decode_data_object_table(ranged, 2, HEAT_PUMP_TABLE)) << "outside the row's range";

  DataObjectSource stopped = ZONE_TEMPERATURE_TABLE;
  stopped.none_value = 19.0F;
  EXPECT_TRUE(std::isnan(decode_data_object_table(stopped, 1, HEAT_PUMP_TABLE).value_or(0.0F)));
}

TEST(DeviceReadingTable, TheBytesAheadOfZoneOneAreSharedAndTheRowsSliceApplies) {
  DataObjectSource unmarked = ZONE_TEMPERATURE_TABLE;
  unmarked.codec = ValueCodec::BOUNDED_BYTE;
  unmarked.length = 1;
  unmarked.max_value = 100;
  unmarked.table = DataObjectTable{.offset = 0x0189, .first = 0, .zone_bytes = 1};
  EXPECT_EQ(decode_data_object_table(unmarked, 2, std::vector<uint8_t>{10, 20}), std::optional<float>(20.0F))
      << "a table without shared bytes";

  unmarked.first = 1;
  unmarked.table = DataObjectTable{.offset = 0x0189, .first = 1, .zone_bytes = 1};
  EXPECT_EQ(decode_data_object_table(unmarked, 2, std::vector<uint8_t>{0x80, 10, 20}), std::optional<float>(20.0F))
      << "a row that skips the marker of its single entry skips the shared one too";

  unmarked.table.reset();
  EXPECT_FALSE(decode_data_object_table(unmarked, 1, std::vector<uint8_t>{0x80, 10, 20})) << "a row without a table";
  EXPECT_EQ(data_object_table_length(unmarked, 1), 0u);
}

TEST(DeviceReadingTable, TheLengthOfATableReachesTheLastByteOfTheZone) {
  EXPECT_EQ(data_object_table_length(ZONE_TEMPERATURE_TABLE, 1), 3u);
  ASSERT_EQ(data_object_table_length(ZONE_TEMPERATURE_TABLE, 16), 33u) << "sixteen zones are two blocks";

  std::vector<uint8_t> data(33, 0);
  data.front() = 0x80;
  data.back() = 0xD5;
  EXPECT_EQ(decode_data_object_table(ZONE_TEMPERATURE_TABLE, 16, data), std::optional<float>(21.3F));
  data.pop_back();
  EXPECT_FALSE(decode_data_object_table(ZONE_TEMPERATURE_TABLE, 16, data));
}
