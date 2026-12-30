#pragma once

/// @file device_transfer_tables.h
/// @brief The objects, entries and recipes the data transport may read and write: the transfer allowlists.
/// @ingroup hioc_devices
///
/// Device knowledge (ADR 0158): which objects of which device kinds a transfer opens, at which offsets, and
/// which entries a write may set with what values. The wire shapes these tables are made of (TransferObject,
/// TransferOpenStep, TransferRecipe, TransferWriteEntry) and the builders that refuse everything outside a
/// table live with the wire protocol (proto_constants.h, proto_commands.h); a caller passes the table it
/// allows to the builder.

#include "proto_constants.h"
#include "proto_timing.h"
#include "proto_value_codecs.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <span>

namespace esphome {
namespace home_io_control {

// === The read recipes ===

/// @name Objects the `read_object` probe can open (CMD_TRANSFER_OPEN)
/// Object class 0 ids. Allowlisted through TRANSFER_RECIPES: create_transfer_open() refuses every other id.
/// @{
/// The actuator capacity record a Somfy controller reads after pairing (protocol version 4 or higher).
/// \todo Byte layout unknown: it names the events the device can report, the sensor types it
/// carries and its radio channels. Read to learn it.
static constexpr uint16_t TRANSFER_OBJECT_ACTUATOR_CAPACITY = 0x8100;
/// The actuator state record read beside the capacity record. \todo Byte layout unknown.
static constexpr uint16_t TRANSFER_OBJECT_ACTUATOR_STATE = 0x8103;
/// A 16-byte name record: on a Somfy Izymo dimmer `00` followed by the ASCII text "MODULE DIMMER" and
/// zero padding, read behind an authenticated block read. Whether it always equals the CMD_GET_NAME text
/// is not established. It is the object that shows the open/read/close flow works on a device before the
/// two records above are read.
static constexpr uint16_t TRANSFER_OBJECT_NAME = 0x8003;
/// Two further class-0 records beside the name record. A Somfy Izymo dimmer returned the same bytes
/// from them as from CMD_GET_INFO1 (0x8001, 14 bytes) and CMD_GET_INFO2 (0x8002, 16 bytes), so they
/// are the object-transport form of those two answers.
/// @{
static constexpr uint16_t TRANSFER_OBJECT_GENERAL_INFO1 = 0x8001;
static constexpr uint16_t TRANSFER_OBJECT_GENERAL_INFO2 = 0x8002;
/// @}
/// @}

/// @brief The objects the `read_object` probe can open, one per probe index (ADR 0062).
///
/// Indexes 0 to 4 are the five named objects above. Indexes 5 to 9 are the other class-0 ids a Somfy
/// RS100 Solar io lists in its own capacity record (issue #156); they have not been read yet. Indexes
/// 10 to 29 are Somfy manufacturer objects to read on the same motor; a device that does not keep an
/// object refuses the open (status 3, length 0) and nothing more is sent. Every entry is a plain read
/// of a whole object. Appending keeps the existing indexes stable; never reorder.
/// \todo The layouts of entries 5 to 29 are unknown: read them to learn what they hold.
static constexpr TransferOpenStep TRANSFER_PROBE_STEPS[] = {
    // 0-4: the named class-0 objects.
    {{TRANSFER_OBJECT_CLASS_DEVICE, TRANSFER_OBJECT_ACTUATOR_CAPACITY}},
    {{TRANSFER_OBJECT_CLASS_DEVICE, TRANSFER_OBJECT_ACTUATOR_STATE}},
    {{TRANSFER_OBJECT_CLASS_DEVICE, TRANSFER_OBJECT_NAME}},
    {{TRANSFER_OBJECT_CLASS_DEVICE, TRANSFER_OBJECT_GENERAL_INFO1}},
    {{TRANSFER_OBJECT_CLASS_DEVICE, TRANSFER_OBJECT_GENERAL_INFO2}},
    // 5-9: further class-0 ids from the RS100 Solar's capacity record.
    {{TRANSFER_OBJECT_CLASS_DEVICE, 0x8000}},
    {{TRANSFER_OBJECT_CLASS_DEVICE, 0x8005}},
    {{TRANSFER_OBJECT_CLASS_DEVICE, 0x8102}},
    {{TRANSFER_OBJECT_CLASS_DEVICE, 0x8104}},
    {{TRANSFER_OBJECT_CLASS_DEVICE, 0xC001}},
    // 10-29: Somfy manufacturer objects.
    {{TRANSFER_OBJECT_CLASS_SOMFY, 0x6103}},
    {{TRANSFER_OBJECT_CLASS_SOMFY, 0x6104}},
    {{TRANSFER_OBJECT_CLASS_SOMFY, 0x6105}},
    {{TRANSFER_OBJECT_CLASS_SOMFY, 0xA601}},
    {{TRANSFER_OBJECT_CLASS_SOMFY, 0xA602}},
    {{TRANSFER_OBJECT_CLASS_SOMFY, 0xA603}},
    {{TRANSFER_OBJECT_CLASS_SOMFY, 0xA604}},
    {{TRANSFER_OBJECT_CLASS_SOMFY, 0xA606}},
    {{TRANSFER_OBJECT_CLASS_SOMFY, 0xA607}},
    {{TRANSFER_OBJECT_CLASS_SOMFY, 0xA609}},
    {{TRANSFER_OBJECT_CLASS_SOMFY, 0xA60B}},
    {{TRANSFER_OBJECT_CLASS_SOMFY, 0xA60D}},
    {{TRANSFER_OBJECT_CLASS_SOMFY, 0xA610}},
    {{TRANSFER_OBJECT_CLASS_SOMFY, 0xA611}},
    {{TRANSFER_OBJECT_CLASS_SOMFY, 0xA612}},
    {{TRANSFER_OBJECT_CLASS_SOMFY, 0xA613}},
    {{TRANSFER_OBJECT_CLASS_SOMFY, 0xA614}},
    {{TRANSFER_OBJECT_CLASS_SOMFY, 0xA615}},
    {{TRANSFER_OBJECT_CLASS_SOMFY, 0xA617}},
    {{TRANSFER_OBJECT_CLASS_SOMFY, 0xA618}},
};

/// Number of one-step recipes in TRANSFER_RECIPES that TRANSFER_PROBE_STEPS gives rise to.
static constexpr size_t TRANSFER_PROBE_RECIPE_COUNT = std::size(TRANSFER_PROBE_STEPS);

/// @name Atlantic heat pump and boiler data objects (node type 0x16, subtypes 1 and 2)
/// Seen on air between a TaHoma Switch and an Atlantic Alfea Duo Extensa A.I. (issue #244).
/// @{
/// Object class of these data objects. The TaHoma opens both objects below with this class.
static constexpr uint8_t TRANSFER_OBJECT_CLASS_ATLANTIC = 0x0C;
/// Opened first at every offset and answered empty (status accepted, length 0): 91 of the TaHoma's 96 captured
/// opens and every open of the hub's own. It only prepares the open of TRANSFER_OBJECT_ATLANTIC_DATA. What it is for
/// is unknown: the TaHoma sends it, so the recipe does too.
static constexpr uint16_t TRANSFER_OBJECT_ATLANTIC_PREPARE = 0x1001;
/// The appliance's entry table, opened at the offset of one entry; the answer is that entry, for example
/// `80 24 AC` (a marker byte, then 9388 kWh big-endian) at offset 0x0025.
static constexpr uint16_t TRANSFER_OBJECT_ATLANTIC_DATA = 0x1002;
/// @}

/// @brief The opens of an Atlantic entry read: the empty prepare open, then the data open (issue #244).
static constexpr TransferOpenStep TRANSFER_ATLANTIC_STEPS[] = {
    {{TRANSFER_OBJECT_CLASS_ATLANTIC, TRANSFER_OBJECT_ATLANTIC_PREPARE}, /*expect_empty=*/true},
    {{TRANSFER_OBJECT_CLASS_ATLANTIC, TRANSFER_OBJECT_ATLANTIC_DATA}},
};

/// @brief The offsets that an Atlantic heat pump's readings are read from, ascending.
/// Every offset a TaHoma Switch was captured reading from the heat pump (issue #244) is listed. 0x0023 is the heating
/// energy, 0x0025 the hot-water energy, 0x0021 the total and 0x02D8 the cooling energy, in kWh. 0x00F1 and 0x018A, zone
/// 1's target and room temperature, are not among the TaHoma's captured reads: the issue names 0x00F0 the active target
/// of each zone and has the room thermostats write the room temperature to 0x018A and 0x018B, and on the boiler 0x00F0
/// and 0x0189 are per-zone tables whose first entries 0x00F1 and 0x018A it is read at (TRANSFER_BOILER_OFFSETS). The
/// heat pump answers the hub's reads of both with the values its thermostat shows (issue #244). 0x00F2 and 0x018B, the
/// second zone's target and room temperature, are the second entries of the same tables; an Alfea with two zones
/// answered reads of both (issue #244). 0x0101 and 0x0102, the saved hot-water Comfort and Eco targets, are the
/// boiler's entries too; the TaHoma was not captured reading them, and one Alfea answered both (issue #244). 0x0089
/// and 0x009A, zone 1's saved comfort and eco targets, and 0x008A and 0x009B, those of zone 2, are the entries the
/// boiler keeps them at too (issues #244 and #281).
static constexpr uint16_t TRANSFER_ATLANTIC_OFFSETS[] = {
    0x0001, 0x0002, 0x0003, 0x0004, 0x0006, 0x0007, 0x0008, 0x0019, 0x001D, 0x001F, 0x0020, 0x0021, 0x0023, 0x0025,
    0x0027, 0x002A, 0x002E, 0x0041, 0x0045, 0x005C, 0x0062, 0x0073, 0x0084, 0x0088, 0x0089, 0x008A, 0x0099, 0x009A,
    0x009B, 0x00BD, 0x00CE, 0x00F0, 0x00F1, 0x00F2, 0x0101, 0x0102, 0x0104, 0x0108, 0x010A, 0x011B, 0x012B, 0x013C,
    0x013D, 0x013E, 0x013F, 0x0140, 0x0141, 0x0142, 0x0143, 0x0154, 0x0171, 0x0172, 0x0173, 0x0175, 0x0177, 0x0178,
    0x0189, 0x018A, 0x018B, 0x019B, 0x019F, 0x01A6, 0x01BB, 0x01CC, 0x01DD, 0x02D8, 0x02DA, 0x02DD, 0x03C2};

/// @brief The offsets that an Atlantic boiler's readings are read from, ascending.
/// The three set values of a zone (the heating mode 0x002F and the comfort and eco targets 0x0089 and 0x009A), the two
/// hot-water targets (0x0101 comfort, 0x0102 eco), the hot-water mode 0x005C, the boost 0x013D, heating on or off
/// 0x01BC, hot water on or off 0x01DD and the override's target 0x010A and on or off 0x02DD are the entries the hub
/// also writes (TRANSFER_WRITE_ENTRIES).
static constexpr uint16_t TRANSFER_BOILER_OFFSETS[] = {0x0007, 0x002F, 0x005C, 0x0063, 0x0089, 0x009A,
                                                       0x00F1, 0x0101, 0x0102, 0x0104, 0x010A, 0x012C,
                                                       0x013D, 0x018A, 0x01BC, 0x01DD, 0x02DA, 0x02DD};

/// @brief The offsets that an Atlantic boiler's gas consumption counters are read from, ascending.
static constexpr uint16_t TRANSFER_BOILER_ENERGY_OFFSETS[] = {0x0022, 0x0024, 0x0026};

/// Row of TRANSFER_RECIPES that reads an Atlantic heat pump entry; also its `read_object` probe index.
static constexpr uint8_t TRANSFER_RECIPE_ATLANTIC_HEAT_PUMP = TRANSFER_PROBE_RECIPE_COUNT;
/// Row of TRANSFER_RECIPES that reads an Atlantic boiler entry; also its `read_object` probe index.
static constexpr uint8_t TRANSFER_RECIPE_ATLANTIC_BOILER = TRANSFER_PROBE_RECIPE_COUNT + 1;
/// Row of TRANSFER_RECIPES that reads an Atlantic boiler gas counter entry; also its `read_object` probe index.
static constexpr uint8_t TRANSFER_RECIPE_ATLANTIC_BOILER_ENERGY = TRANSFER_PROBE_RECIPE_COUNT + 2;

namespace transfer_detail {
/// One recipe per step of @p steps: that single open, offset 0, the probe's size cap, no retry.
template<size_t N> consteval std::array<TransferRecipe, N> one_step_recipes(const TransferOpenStep (&steps)[N]) {
  std::array<TransferRecipe, N> recipes{};
  for (size_t i = 0; i < N; i++)
    recipes[i].opens = std::span<const TransferOpenStep>(&steps[i], 1);
  return recipes;
}

/// The probe rows of @p steps, in order, followed by @p appended.
template<size_t N, size_t M>
consteval std::array<TransferRecipe, N + M> probe_rows_then(const TransferOpenStep (&steps)[N],
                                                            const std::array<TransferRecipe, M> &appended) {
  std::array<TransferRecipe, N + M> recipes{};
  const std::array<TransferRecipe, N> probe = one_step_recipes(steps);
  for (size_t i = 0; i < N; i++)
    recipes[i] = probe[i];
  for (size_t i = 0; i < M; i++)
    recipes[N + i] = appended[i];
  return recipes;
}
}  // namespace transfer_detail

/// @brief The recipes for scheduled reads, appended behind the probe rows; append only, never reorder.
static constexpr std::array<TransferRecipe, 3> TRANSFER_APPENDED_RECIPES = {{
    // Row TRANSFER_RECIPE_ATLANTIC_HEAT_PUMP: one entry, 3 bytes in the captures, so a single block is enough.
    // About one in three of the TaHoma's data opens carried no data (94 of 249) on the capturing installation, so
    // an empty answer is tried once more from the prepare open.
    {.opens = TRANSFER_ATLANTIC_STEPS,
     .offsets = TRANSFER_ATLANTIC_OFFSETS,
     .max_bytes = TRANSFER_BLOCK_SIZE,
     .retry_empty_open = true},
    // Row TRANSFER_RECIPE_ATLANTIC_BOILER: the appliance answers a data open sent less than 400 ms after the prepare
    // open with a length of 0xFFFF, which TRANSFER_STEP_GAP_MS (650 ms) avoids. The Atlantic rows name the same
    // objects, so create_transfer_open() accepts any of their offsets on both appliances.
    {.opens = TRANSFER_ATLANTIC_STEPS,
     .offsets = TRANSFER_BOILER_OFFSETS,
     .max_bytes = TRANSFER_BLOCK_SIZE,
     .retry_empty_open = true},
    // Row TRANSFER_RECIPE_ATLANTIC_BOILER_ENERGY: the appliance needs about 2 s after the prepare open before a gas
    // counter entry is ready.
    {.opens = TRANSFER_ATLANTIC_STEPS,
     .offsets = TRANSFER_BOILER_ENERGY_OFFSETS,
     .max_bytes = TRANSFER_BLOCK_SIZE,
     .retry_empty_open = true,
     .open_gap_ms = TRANSFER_BOILER_COUNTER_OPEN_GAP_MS},
}};

/// @brief Every recipe a transfer read can follow, and the read allowlist (ADR 0062, ADR 0099).
///
/// The first TRANSFER_PROBE_RECIPE_COUNT rows are the `read_object` probe's objects as one-step recipes at offset
/// 0, in probe-index order. Recipes for scheduled reads are appended behind them (TRANSFER_APPENDED_RECIPES); the
/// probe index is the row. create_transfer_open() refuses any class, id and offset that no row names.
static constexpr std::array<TransferRecipe, TRANSFER_PROBE_RECIPE_COUNT + TRANSFER_APPENDED_RECIPES.size()>
    TRANSFER_RECIPES = transfer_detail::probe_rows_then(TRANSFER_PROBE_STEPS, TRANSFER_APPENDED_RECIPES);
static_assert(TRANSFER_RECIPES.size() > TRANSFER_RECIPE_ATLANTIC_BOILER_ENERGY);

// === The write table (ADR 0152) ===

/// The object an Atlantic appliance takes a write at: the object a read opens empty first
/// (TRANSFER_OBJECT_ATLANTIC_PREPARE). A write is one open of it at the entry's offset, with originator
/// ORIGINATOR_USER_REMOTE (issue #281).
static constexpr uint16_t TRANSFER_OBJECT_ATLANTIC_WRITE = TRANSFER_OBJECT_ATLANTIC_PREPARE;

/// How far apart the entries of two zones of an Atlantic unit are: the next zone's entry is the next offset.
static constexpr uint16_t TRANSFER_ZONE_DISTANCE = 1;

/// @brief The offset of an entry of a zone: the entry of zone 1 is at @p zone_one_offset, each further zone @p distance
/// on.
/// @details An Atlantic boiler keeps the heating mode, the comfort target and the eco target of its zones side by side:
///          zone 1 at 0x002F, 0x0089 and 0x009A, zone 2 at 0x0030, 0x008A and 0x009B (issue #281). The comfort and eco
///          targets of two zones are in TRANSFER_WRITE_ENTRIES (transfer_write_of_zone()); every other entry that is
///          written per zone lists zone 1 only, and a further zone of it is one more row.
/// @param zone_one_offset Offset of the entry of zone 1.
/// @param zone The zone, from 1.
/// @param distance How far apart the entries of two zones are.
/// @return The offset of the entry of that zone.
[[nodiscard]] constexpr uint16_t transfer_zone_offset(uint16_t zone_one_offset, uint8_t zone,
                                                      uint16_t distance = TRANSFER_ZONE_DISTANCE) {
  return static_cast<uint16_t>(zone_one_offset + ((zone - 1) * distance));
}

/// The heating targets of a zone of an Atlantic unit, in degrees: the comfort and eco targets a write may set and the
/// range a heating target in force is read within (a boiler reports 0.0 while its heating is stopped, which is no
/// target). A boiler keeps its own limits in two entries (5.0 and 35.0 on the reporter's boiler, issue #281); the hub
/// does not read them.
/// @{
static constexpr float ATLANTIC_HEATING_TARGET_MIN_C = 5.0F;
static constexpr float ATLANTIC_HEATING_TARGET_MAX_C = 35.0F;
/// @}
/// The hot-water targets a boiler takes, in whole degrees: the range of its panel (issue #281). The boiler ignores a
/// write outside it without an error.
/// @{
static constexpr float BOILER_HOT_WATER_TARGET_MIN_C = 30.0F;
static constexpr float BOILER_HOT_WATER_TARGET_MAX_C = 65.0F;
/// @}
/// Highest heating mode a boiler zone takes: 7, stop. 1 comfort, 2 eco, 3 internal scheduling and 7 stop were written
/// and read back from the hub (issue #281); the mode row names the four values it offers.
static constexpr uint16_t BOILER_HEATING_MODE_MAX = 7;
/// Highest hot-water mode that a boiler takes: 7, eco. The mode row names the four values it offers.
static constexpr uint16_t BOILER_HOT_WATER_MODE_MAX = 7;
/// Longest override of a boiler zone the hub writes, in hours: the length the room thermostat writes (issue #281).
static constexpr uint16_t BOILER_OVERRIDE_DURATION_MAX_H = 24;
/// Reads a boiler's read-back may take: the discarded first answer, the value, and one more for a read that gave way to
/// the room thermostat, which writes the zone temperature every 105 s.
static constexpr uint8_t BOILER_READ_BACK_TRIES = 3;

/// The comfort and eco targets of zone 1 of an Atlantic heat pump or boiler (node type 0x16, subtypes 1 and 2); a
/// further zone's entry is transfer_write_of_zone() of it. A boiler's zone 1 entries were written from the hub and read
/// back on one Atlantic Naia (issue #281). On one Alfea heat pump the hub wrote both targets of both zones, after a key
/// extraction from its TaHoma Switch (issue #244).
/// A thermostat may take the transport between two reads, so the read-back has the most tries.
/// @{
static constexpr TransferWriteEntry TRANSFER_WRITE_ATLANTIC_COMFORT_TARGET = {
    .object = {TRANSFER_OBJECT_CLASS_ATLANTIC, TRANSFER_OBJECT_ATLANTIC_WRITE},
    .offset = transfer_zone_offset(0x0089, 1),
    .length = 2,
    .form = {.codec = ValueCodec::TENTHS_S16_BE,
             .write_range = ValueRange{ATLANTIC_HEATING_TARGET_MIN_C, ATLANTIC_HEATING_TARGET_MAX_C}},
    .read_back_twice = true,
    .read_back_tries = TRANSFER_READ_BACK_MAX_TRIES};
static constexpr TransferWriteEntry TRANSFER_WRITE_ATLANTIC_ECO_TARGET = {
    .object = {TRANSFER_OBJECT_CLASS_ATLANTIC, TRANSFER_OBJECT_ATLANTIC_WRITE},
    .offset = transfer_zone_offset(0x009A, 1),
    .length = 2,
    .form = {.codec = ValueCodec::TENTHS_S16_BE,
             .write_range = ValueRange{ATLANTIC_HEATING_TARGET_MIN_C, ATLANTIC_HEATING_TARGET_MAX_C}},
    .read_back_twice = true,
    .read_back_tries = TRANSFER_READ_BACK_MAX_TRIES};
/// @}

/// @brief The write entry of a further zone: @p zone_one moved by transfer_zone_offset().
/// @param zone_one The entry of zone 1.
/// @param zone The zone, from 1.
[[nodiscard]] constexpr TransferWriteEntry transfer_write_of_zone(TransferWriteEntry zone_one, uint8_t zone) {
  zone_one.offset = transfer_zone_offset(zone_one.offset, zone);
  return zone_one;
}

/// The other entries of an Atlantic boiler that the hub writes, one named row each.
/// Every entry was written from the hub and read back on one Atlantic Naia (issue #281), except the override length
/// 0x011B, which the boiler answers no read of.
/// Three of the hub's writes are in the corpus with their read-backs: the heating mode
/// (`atlantic_naia_exchange_write_heating_mode_sx1276`), heating on (`atlantic_naia_exchange_write_heating_sx1276`) and
/// hot water off (`atlantic_naia_exchange_write_hot_water_sx1276`).
/// \todo Confirm on a second model.
/// @{
static constexpr TransferWriteEntry TRANSFER_WRITE_BOILER_HEATING_MODE = {
    .object = {TRANSFER_OBJECT_CLASS_ATLANTIC, TRANSFER_OBJECT_ATLANTIC_WRITE},
    .offset = transfer_zone_offset(0x002F, 1),
    .length = 1,
    .form = {.codec = ValueCodec::BOUNDED_BYTE,
             .max_value = BOILER_HEATING_MODE_MAX,
             .write_range = ValueRange{1.0F, static_cast<float>(BOILER_HEATING_MODE_MAX)}},
    .read_back_twice = true,
    .read_back_tries = BOILER_READ_BACK_TRIES};
static constexpr TransferWriteEntry TRANSFER_WRITE_BOILER_HOT_WATER_COMFORT_TARGET = {
    .object = {TRANSFER_OBJECT_CLASS_ATLANTIC, TRANSFER_OBJECT_ATLANTIC_WRITE},
    .offset = 0x0101,
    .length = 1,
    .form = {.codec = ValueCodec::BOUNDED_BYTE,
             .max_value = VALUE_BYTE_MAX,
             .write_range = ValueRange{BOILER_HOT_WATER_TARGET_MIN_C, BOILER_HOT_WATER_TARGET_MAX_C}},
    .read_back_twice = true,
    .read_back_tries = BOILER_READ_BACK_TRIES};
static constexpr TransferWriteEntry TRANSFER_WRITE_BOILER_HOT_WATER_ECO_TARGET = {
    .object = {TRANSFER_OBJECT_CLASS_ATLANTIC, TRANSFER_OBJECT_ATLANTIC_WRITE},
    .offset = 0x0102,
    .length = 1,
    .form = {.codec = ValueCodec::BOUNDED_BYTE,
             .max_value = VALUE_BYTE_MAX,
             .write_range = ValueRange{BOILER_HOT_WATER_TARGET_MIN_C, BOILER_HOT_WATER_TARGET_MAX_C}},
    .read_back_twice = true,
    .read_back_tries = BOILER_READ_BACK_TRIES};
static constexpr TransferWriteEntry TRANSFER_WRITE_BOILER_HOT_WATER_MODE = {
    .object = {TRANSFER_OBJECT_CLASS_ATLANTIC, TRANSFER_OBJECT_ATLANTIC_WRITE},
    .offset = 0x005C,
    .length = 1,
    .form = {.codec = ValueCodec::BOUNDED_BYTE,
             .max_value = BOILER_HOT_WATER_MODE_MAX,
             .write_range = ValueRange{1.0F, static_cast<float>(BOILER_HOT_WATER_MODE_MAX)}},
    .read_back_twice = true,
    .read_back_tries = BOILER_READ_BACK_TRIES};
static constexpr TransferWriteEntry TRANSFER_WRITE_BOILER_HOT_WATER = {
    .object = {TRANSFER_OBJECT_CLASS_ATLANTIC, TRANSFER_OBJECT_ATLANTIC_WRITE},
    .offset = 0x01DD,
    .length = 1,
    .form = {.codec = ValueCodec::BINARY},
    .read_back_twice = true,
    .read_back_tries = BOILER_READ_BACK_TRIES};
static constexpr TransferWriteEntry TRANSFER_WRITE_BOILER_HOT_WATER_BOOST = {
    .object = {TRANSFER_OBJECT_CLASS_ATLANTIC, TRANSFER_OBJECT_ATLANTIC_WRITE},
    .offset = 0x013D,
    .length = 1,
    .form = {.codec = ValueCodec::BINARY},
    .read_back_twice = true,
    .read_back_tries = BOILER_READ_BACK_TRIES};
static constexpr TransferWriteEntry TRANSFER_WRITE_BOILER_HEATING = {
    .object = {TRANSFER_OBJECT_CLASS_ATLANTIC, TRANSFER_OBJECT_ATLANTIC_WRITE},
    .offset = transfer_zone_offset(0x01BC, 1),
    .length = 1,
    .form = {.codec = ValueCodec::BINARY},
    .read_back_twice = true,
    .read_back_tries = BOILER_READ_BACK_TRIES};
static constexpr TransferWriteEntry TRANSFER_WRITE_BOILER_OVERRIDE_TARGET = {
    .object = {TRANSFER_OBJECT_CLASS_ATLANTIC, TRANSFER_OBJECT_ATLANTIC_WRITE},
    .offset = transfer_zone_offset(0x010A, 1),
    .length = 2,
    .form = {.codec = ValueCodec::TENTHS_S16_BE,
             .write_range = ValueRange{ATLANTIC_HEATING_TARGET_MIN_C, ATLANTIC_HEATING_TARGET_MAX_C}},
    .read_back_twice = true,
    .read_back_tries = BOILER_READ_BACK_TRIES};
static constexpr TransferWriteEntry TRANSFER_WRITE_BOILER_OVERRIDE = {
    .object = {TRANSFER_OBJECT_CLASS_ATLANTIC, TRANSFER_OBJECT_ATLANTIC_WRITE},
    .offset = 0x02DD,
    .length = 2,
    .form = {.codec = ValueCodec::BINARY_U16_BE},
    .read_back_twice = true,
    .read_back_tries = BOILER_READ_BACK_TRIES};
static constexpr TransferWriteEntry TRANSFER_WRITE_BOILER_OVERRIDE_DURATION = {
    .object = {TRANSFER_OBJECT_CLASS_ATLANTIC, TRANSFER_OBJECT_ATLANTIC_WRITE},
    .offset = transfer_zone_offset(0x011B, 1),
    .length = 2,
    .form = {.codec = ValueCodec::U16_BE,
             .write_range = ValueRange{1.0F, static_cast<float>(BOILER_OVERRIDE_DURATION_MAX_H)}}};
/// @}

/// @brief Every entry the hub may write: the write allowlist (ADR 0152), separate from the read recipes.
///
/// create_transfer_write_open() and create_transfer_write_block() build a request only for an entry equal to a row of
/// this table. Append a row and its write side; nothing else changes.
static constexpr std::array<TransferWriteEntry, 14> TRANSFER_WRITE_ENTRIES = {{
    TRANSFER_WRITE_BOILER_HEATING_MODE,
    TRANSFER_WRITE_ATLANTIC_COMFORT_TARGET,
    TRANSFER_WRITE_ATLANTIC_ECO_TARGET,
    transfer_write_of_zone(TRANSFER_WRITE_ATLANTIC_COMFORT_TARGET, 2),
    transfer_write_of_zone(TRANSFER_WRITE_ATLANTIC_ECO_TARGET, 2),
    TRANSFER_WRITE_BOILER_HOT_WATER_COMFORT_TARGET,
    TRANSFER_WRITE_BOILER_HOT_WATER_ECO_TARGET,
    TRANSFER_WRITE_BOILER_HOT_WATER_MODE,
    TRANSFER_WRITE_BOILER_HOT_WATER,
    TRANSFER_WRITE_BOILER_HOT_WATER_BOOST,
    TRANSFER_WRITE_BOILER_HEATING,
    TRANSFER_WRITE_BOILER_OVERRIDE_TARGET,
    TRANSFER_WRITE_BOILER_OVERRIDE,
    TRANSFER_WRITE_BOILER_OVERRIDE_DURATION,
}};

}  // namespace home_io_control
}  // namespace esphome
