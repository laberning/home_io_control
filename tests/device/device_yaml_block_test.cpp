/// @file device_yaml_block_test.cpp
/// @brief Tests for the block of YAML a pairing or a scan prints (device_yaml_snippet.h): the active lines, the option
///        comments of the full block, kinds with models, and the generated table of optional keys it reads.

#include "device_features.h"
#include "device_model.h"
#include "device_optional_keys.h"
#include "device_types.h"
#include "device_yaml_snippet.h"
#include "log_helpers.h"
#include "proto_device_kinds.h"

#include <algorithm>
#include <fstream>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

#include "device_table_walk.h"
#include "test_helpers.h"

using namespace esphome::home_io_control;

namespace {

/// The lines of the block of a device, at `detail`.
std::vector<std::string> block_of(DeviceType type, uint8_t subtype, YamlDetail detail, bool low_power = false,
                                  const std::string &system_key = std::string(),
                                  RecognisedModel recognised = std::nullopt) {
  std::vector<std::string> lines;
  DeviceYamlSource source{type, subtype, "AABBCC", true, low_power, system_key};
  source.model = recognised;
  emit_device_yaml(source, detail, [&lines](const std::string &line) { lines.push_back(line); });
  return lines;
}

bool has_line(const std::vector<std::string> &lines, const std::string &line) {
  return std::find(lines.begin(), lines.end(), line) != lines.end();
}

/// The index of the first line equal to `line`, or the number of lines when there is none.
size_t index_of(const std::vector<std::string> &lines, const std::string &line) {
  return static_cast<size_t>(std::find(lines.begin(), lines.end(), line) - lines.begin());
}

/// The lines that are not comments: the short block's content.
std::vector<std::string> active_lines(const std::vector<std::string> &lines) {
  std::vector<std::string> active;
  std::copy_if(lines.begin(), lines.end(), std::back_inserter(active),
               [](const std::string &line) { return line.find('#') == std::string::npos; });
  return active;
}

/// True for a line that is an option: a comment of the form `key: value`. A heading or a note starts with a capital;
/// `zones:` opens the list the options of the zones stand in.
bool is_option_line(const std::string &line) {
  return line.size() > 6 && line.rfind("    # ", 0) == 0 && line[6] >= 'a' && line[6] <= 'z' && line != "    # zones:";
}

/// True for an option of an item of `zones:`, indented below its `- zone:` line.
bool is_zone_option_line(const std::string &line) {
  return line.size() > 10 && line.rfind("    #     ", 0) == 0 && line[10] >= 'a' && line[10] <= 'z';
}

/// Does the heading of a group ("Only with no io_model or io_model: towel_dryer") name this variant?
bool heading_names(const std::string &heading, const char *model) {
  const std::string wanted = model == nullptr ? "no io_model" : std::string("io_model: ") + model;
  const size_t start = heading.find(wanted);
  if (start == std::string::npos)
    return false;
  const size_t end = start + wanted.size();
  return end == heading.size() || heading[end] == ',' || heading[end] == ' ';
}

/// The key of a line `key: value` (with its indent and an optional `# ` removed).
std::string key_of(std::string line) {
  const size_t first = line.find_first_not_of(' ');
  line = line.substr(first);
  if (line.rfind("# ", 0) == 0)
    line = line.substr(line.find_first_not_of(' ', 2));
  return line.substr(0, line.find(':'));
}

}  // namespace

// === The generated table ===

TEST(OptionalKeyTable, EveryRowNamesAKnownPlatformAndWritesAKeyLine) {
  const std::set<std::string_view> platforms{"climate", "water_heater", "cover", "light", "sensor"};
  for (const OptionalKeyRow &row : OPTIONAL_KEY_ROWS) {
    EXPECT_TRUE(platforms.count(row.platform)) << row.line;
    const std::string line = row.line;
    EXPECT_NE(line.find(": "), std::string::npos) << line;
    EXPECT_EQ(line.find('\n'), std::string::npos) << line;
    EXPECT_LT(line.size(), 100U) << "a line must fit one log call with room to spare: " << line;
    EXPECT_FALSE(row.active && row.offered_never) << line << ": an active line that is never offered";
  }
}

TEST(OptionalKeyTable, EachKeyIsOnTheTableOncePerPlatform) {
  std::set<std::string> seen;
  for (const OptionalKeyRow &row : OPTIONAL_KEY_ROWS)
    EXPECT_TRUE(seen.insert(std::string(row.platform) + "/" + key_of(row.line)).second) << row.line;
}

TEST(OptionalKeyTable, OnlyTheLinesThatRestateWhatTheHubKnowsAreActive) {
  std::set<std::string> active;
  for (const OptionalKeyRow &row : OPTIONAL_KEY_ROWS) {
    if (row.active)
      active.insert(std::string(row.platform) + "/" + key_of(row.line));
  }
  EXPECT_EQ(active, (std::set<std::string>{"cover/battery", "cover/invert_position", "light/dimmable"}));
}

// What each kind of the type table is offered is recorded in a file the generator writes from the Python table, so the
// two languages are held to one answer: a kind the firmware offers a key the table does not, or the other way round,
// fails here.
TEST(OptionalKeyTable, EachKindIsOfferedWhatTheRecordOfTheTableSays) {
  std::ifstream record("tests/device/offered_keys.txt");
  ASSERT_TRUE(record.is_open()) << "run the tests from the repository root";
  std::map<std::string, std::set<std::string>> expected;
  for (std::string line; std::getline(record, line);) {
    if (line.empty() || line[0] == '#')
      continue;
    const size_t colon = line.find(": ");
    ASSERT_NE(colon, std::string::npos) << line;
    std::istringstream tokens(line.substr(colon + 2));
    for (std::string token; tokens >> token;)
      expected[line.substr(0, colon)].insert(token);
  }

  size_t kinds = 0;
  const auto check = [&](const DeviceTypeInfo &row, DeviceModel model) {
    const char *platform = device_platform_name(row.type, row.subtype);
    if (platform == nullptr)
      return;
    ASSERT_TRUE(row.subtype == 0 || row.subtype == 1 || row.subtype == 2 || row.subtype == 58)
        << "the record covers the subtypes 0, 1, 2 and 58; add the subtype " << +row.subtype;
    const char *type_name = yaml_device_type_name(row.type);
    ASSERT_NE(type_name, nullptr) << static_cast<unsigned>(row.type);
    std::string label = type_name;
    if (row.subtype != 0)
      label += "/" + std::to_string(row.subtype);
    if (model != DeviceModel::NONE)
      label += std::string("/") + find_device_model_info(row.type, row.subtype, model)->name;

    const DeviceFeatures features = device_features(row.type, row.subtype, model);
    std::set<std::string> actual;
    for (const OptionalKeyRow &key : OPTIONAL_KEY_ROWS) {
      const bool depends_on_kind = !key.needs_any.empty() || !key.forbids.empty() || !key.offered_needs_any.empty();
      if (key.platform == platform && depends_on_kind && optional_key_offered(key, features, /*low_power=*/true))
        actual.insert(std::string(platform) + "/" + key_of(key.line));
    }
    // The record also lists the keys of the platforms the kind is not bound to (it does not know the platform).
    std::set<std::string> recorded;
    for (const std::string &token : expected[label]) {
      if (token.rfind(std::string(platform) + "/", 0) == 0)
        recorded.insert(token);
    }
    EXPECT_EQ(actual, recorded) << label << " on " << platform;
    kinds++;
  };
  test::for_each_table_row([&check](const DeviceTypeInfo &row) { check(row, DeviceModel::NONE); });
  test::for_each_model_row([&check](const DeviceTypeInfo &row) { check(row, row.model); });
  EXPECT_GT(kinds, 30U);
}

TEST(OptionalKeyTable, AKeyIsNeverOfferedWhereItIsNotAllowed) {
  test::for_each_table_row([](const DeviceTypeInfo &row) {
    for (const OptionalKeyRow &key : OPTIONAL_KEY_ROWS) {
      for (const bool low_power : {false, true}) {
        if (optional_key_offered(key, row.features, low_power)) {
          EXPECT_TRUE(optional_key_allowed(key, row.features)) << key.line;
        }
      }
    }
  });
}

// === The short block ===

TEST(DeviceYamlBlock, TheShortBlockHoldsActiveLinesOnly) {
  for (const DeviceType type : {DeviceType::ROLLER_SHUTTER, DeviceType::HORIZONTAL_AWNING, DeviceType::LIGHT,
                                DeviceType::ELECTRICAL_HEATER, DeviceType::DOMESTIC_HOT_WATER}) {
    for (const std::string &line : block_of(type, 1, YamlDetail::SHORT))
      EXPECT_EQ(line.find('#'), std::string::npos) << line;
  }
}

TEST(DeviceYamlBlock, TheActiveLinesAreTheSameInTheShortAndTheFullBlock) {
  struct Case {
    DeviceType type;
    uint8_t subtype;
    bool low_power;
  };
  for (const Case c : {Case{DeviceType::HORIZONTAL_AWNING, 0, false}, Case{DeviceType::LIGHT, 1, false},
                       Case{DeviceType::ROLLER_SHUTTER, 0, true}, Case{DeviceType::ELECTRICAL_HEATER, 1, true},
                       Case{DeviceType::HEAT_PUMP, 1, false}}) {
    EXPECT_EQ(block_of(c.type, c.subtype, YamlDetail::SHORT, c.low_power),
              active_lines(block_of(c.type, c.subtype, YamlDetail::FULL, c.low_power)))
        << static_cast<unsigned>(c.type) << "/" << +c.subtype;
  }
}

TEST(DeviceYamlBlock, TheActiveLinesStateWhatTheHubKnowsAboutTheDevice) {
  EXPECT_TRUE(has_line(block_of(DeviceType::HORIZONTAL_AWNING, 0, YamlDetail::FULL), "    invert_position: true"));
  EXPECT_FALSE(has_line(block_of(DeviceType::ROLLER_SHUTTER, 0, YamlDetail::FULL), "    invert_position: true"));
  EXPECT_TRUE(has_line(block_of(DeviceType::LIGHT, 1, YamlDetail::FULL), "    dimmable: true"));
  EXPECT_FALSE(has_line(block_of(DeviceType::LIGHT, 58, YamlDetail::FULL), "    dimmable: true"));
  EXPECT_FALSE(has_line(block_of(DeviceType::LIGHT, 0, YamlDetail::FULL), "    dimmable: true"));
  const auto solar = block_of(DeviceType::ROLLER_SHUTTER, 0, YamlDetail::FULL, /*low_power=*/true);
  EXPECT_TRUE(has_line(solar, "    low_power: true"));
  EXPECT_TRUE(has_line(solar, "    battery: true"));
  EXPECT_FALSE(has_line(block_of(DeviceType::ROLLER_SHUTTER, 0, YamlDetail::FULL), "    battery: true"));
  EXPECT_FALSE(has_line(block_of(DeviceType::LIGHT, 1, YamlDetail::FULL, true), "    battery: true"))
      << "battery is a cover key";
}

// === The full block ===

TEST(DeviceYamlBlock, AnOptionIsAnIndentedCommentThatIsYamlOnceTheSignIsRemoved) {
  const auto lines = block_of(DeviceType::ELECTRICAL_HEATER, 1, YamlDetail::FULL);
  size_t options = 0;
  for (const std::string &line : lines) {
    if (!is_option_line(line))
      continue;
    options++;
    EXPECT_NE(line.find(": "), std::string::npos) << line << " (every comment line is a key and its value)";
    EXPECT_LT(line.size(), 100U) << line;
  }
  EXPECT_GT(options, 5U);
  EXPECT_TRUE(has_line(lines, "    # energy: {name: \"Energy\"}"));
}

// The rule behind the block: a user who keeps one variant's lines (those above the first heading and those under a
// heading that names the variant) may switch on every one of them, and misses none.
TEST(DeviceYamlBlock, EachVariantIsOfferedExactlyItsOwnOptionsAndEachOptionIsWrittenOnce) {
  size_t variants = 0;
  test::for_each_table_row([&variants](const DeviceTypeInfo &row) {
    const char *platform = device_platform_name(row.type, row.subtype);
    if (platform == nullptr)
      return;
    for (const bool low_power : {false, true}) {
      const auto lines = block_of(row.type, row.subtype, YamlDetail::FULL, low_power);
      // The options of zone 1 stand for the keys of a zone: a further zone repeats some of them.
      std::multiset<std::string> written;
      size_t zone_items = 0;
      for (const std::string &line : lines) {
        if (line.rfind("    #   - zone: ", 0) == 0)
          zone_items++;
        if ((is_option_line(line) || (zone_items == 1 && is_zone_option_line(line))) && key_of(line) != "io_model")
          written.insert(key_of(line));
      }
      for (const std::string &key : written)
        EXPECT_EQ(written.count(key), 1U) << key << " of " << row.name;

      std::vector<DeviceModel> models = device_models_of(row.type, row.subtype);
      models.insert(models.begin(), DeviceModel::NONE);
      // A model the block does not list is offered its options only in the block of a recognised device
      // (device_yaml_identity_test.cpp).
      std::erase_if(models, [&](DeviceModel model) {
        return model != DeviceModel::NONE &&
               !has_line(lines,
                         std::string("    # io_model: ") + find_device_model_info(row.type, row.subtype, model)->name);
      });
      for (const DeviceModel model : models) {
        const char *model_name =
            model == DeviceModel::NONE ? nullptr : find_device_model_info(row.type, row.subtype, model)->name;
        std::set<std::string> offered;
        for (const OptionalKeyRow &key : OPTIONAL_KEY_ROWS) {
          if (key.platform == platform && !has_line(lines, std::string("    ") + key.line) &&
              optional_key_offered(key, device_features(row.type, row.subtype, model), low_power))
            offered.insert(key_of(key.line));
        }
        std::set<std::string> listed;
        bool applies = true;
        size_t zones = 0;
        for (const std::string &line : lines) {
          if (line.rfind("    #   - zone: ", 0) == 0)
            zones++;
          if (line.rfind("    # Only with ", 0) == 0) {
            applies = heading_names(line, model_name);
          } else if (applies && (is_option_line(line) || (zones == 1 && is_zone_option_line(line))) &&
                     key_of(line) != "io_model") {
            listed.insert(key_of(line));
          }
        }
        EXPECT_EQ(listed, offered) << row.name << " " << (model_name == nullptr ? "(no model)" : model_name);
        variants++;
      }
    }
  });
  EXPECT_GT(variants, 60U);
}

TEST(DeviceYamlBlock, ExclusiveKeysAreNotBothOffered) {
  const auto lines = block_of(DeviceType::ROLLER_SHUTTER, 0, YamlDetail::FULL);
  EXPECT_TRUE(has_line(lines, "    # travel_speed: silent"));
  for (const std::string &line : lines)
    EXPECT_NE(key_of(line), "silent") << "silent: is deprecated and excludes travel_speed:";
}

TEST(DeviceYamlBlock, ARainPollIsOfferedOnAWindowWithARainSensorOnly) {
  EXPECT_TRUE(
      has_line(block_of(DeviceType::WINDOW_OPENER, 1, YamlDetail::FULL), "    # rain_sensor_poll_interval: 1h"));
  EXPECT_FALSE(
      has_line(block_of(DeviceType::WINDOW_OPENER, 0, YamlDetail::FULL), "    # rain_sensor_poll_interval: 1h"));
  EXPECT_FALSE(
      has_line(block_of(DeviceType::ROLLER_SHUTTER, 0, YamlDetail::FULL), "    # rain_sensor_poll_interval: 1h"));
}

TEST(DeviceYamlBlock, ThePollOfTheSunAndBatteryLevelIsNotOfferedToADeviceTheHubDidNotRecognise) {
  for (const DeviceType type :
       {DeviceType::ROLLER_SHUTTER, DeviceType::VERTICAL_EXTERIOR_AWNING, DeviceType::WINDOW_OPENER}) {
    for (const std::string &line : block_of(type, 0, YamlDetail::FULL, /*low_power=*/true)) {
      EXPECT_NE(key_of(line), "sun_level_poll_interval");
      EXPECT_NE(key_of(line), "battery_level_poll_interval");
    }
  }
}

TEST(DeviceYamlBlock, AKeyThatNeedsATimeSourceSaysSoAtTheEndOfItsLine) {
  const auto lines = block_of(DeviceType::ELECTRICAL_HEATER, 1, YamlDetail::FULL);
  EXPECT_TRUE(has_line(lines, "    # sync_clock: true  # needs time_id: on the hub"));
}

TEST(DeviceYamlBlock, AKindWithNoOptionsHasNoComments) {
  for (const std::string &line : block_of(DeviceType::LOCK, 0, YamlDetail::FULL))
    EXPECT_EQ(line.find('#'), std::string::npos) << line;
  EXPECT_EQ(block_of(DeviceType::LOCK, 0, YamlDetail::FULL), block_of(DeviceType::LOCK, 0, YamlDetail::SHORT));
}

TEST(DeviceYamlBlock, AnExperimentalKindSaysSoOnOneLine) {
  size_t notes = 0;
  for (const std::string &line : block_of(DeviceType::LIGHT, 1, YamlDetail::FULL)) {
    if (line.find("This kind is experimental") != std::string::npos)
      notes++;
  }
  EXPECT_EQ(notes, 1U);
  for (const std::string &line : block_of(DeviceType::LIGHT, 1, YamlDetail::SHORT))
    EXPECT_EQ(line.find("This kind is experimental"), std::string::npos) << "the short block has no comments";
  for (const std::string &line : block_of(DeviceType::ELECTRICAL_HEATER, 1, YamlDetail::FULL))
    EXPECT_EQ(line.find("This kind is experimental"), std::string::npos) << "the radiator row is confirmed";
}

TEST(DeviceYamlBlock, ASensorEntryForAHeatPumpAndABoiler) {
  const auto pump = block_of(DeviceType::HEAT_PUMP, 1, YamlDetail::FULL);
  EXPECT_EQ(pump.front(), "  sensor:");
  EXPECT_TRUE(has_line(pump, "    io_device_type: \"heat_pump\""));
  EXPECT_TRUE(has_line(pump, "    io_subtype: 1"));
  EXPECT_TRUE(has_line(pump, "    # heating_energy: {name: \"Heating energy\"}"));
  EXPECT_TRUE(has_line(pump, "    # update_interval: 1h"));
  EXPECT_FALSE(has_line(pump, "    # comfort_target: {name: \"Comfort target\"}")) << "that is the boiler's";

  const auto boiler = block_of(DeviceType::HEAT_PUMP, 2, YamlDetail::FULL);
  EXPECT_EQ(boiler.front(), "  sensor:");
  EXPECT_TRUE(has_line(boiler, "    #     comfort_target: {name: \"Comfort target\"}"));
  EXPECT_FALSE(has_line(boiler, "    # heating_energy: {name: \"Heating energy\"}"));

  EXPECT_EQ(block_of(DeviceType::HEAT_PUMP, 1, YamlDetail::SHORT).size(), 6U) << "the short block has no options";
}

// === Kinds with zones ===

// A heat pump's two zones: each with its own item, the entities of the second named after it. Removing the comment sign
// of these lines leaves the `zones:` list of the entry.
TEST(DeviceYamlBlock, AHeatPumpIsOfferedTheZonesOfItsKindAsAList) {
  const auto lines = block_of(DeviceType::HEAT_PUMP, 1, YamlDetail::FULL);
  const size_t start = index_of(lines, "    # zones:");
  ASSERT_LT(start, lines.size());
  EXPECT_EQ(std::vector<std::string>(lines.begin() + static_cast<std::ptrdiff_t>(start), lines.end()),
            (std::vector<std::string>{
                "    # zones:",
                "    #   - zone: 1",
                "    #     temperature: {name: \"Zone temperature\"}",
                "    #     heating_target: {name: \"Heating target\"}",
                "    #     comfort_target: {name: \"Comfort target\"}",
                "    #     comfort_target_setting: {name: \"Comfort target setting\"}",
                "    #     eco_target: {name: \"Eco target\"}",
                "    #     eco_target_setting: {name: \"Eco target setting\"}",
                "    #   - zone: 2",
                "    #     temperature: {name: \"Zone 2 temperature\"}",
                "    #     heating_target: {name: \"Zone 2 heating target\"}",
                "    #     comfort_target: {name: \"Zone 2 comfort target\"}",
                "    #     comfort_target_setting: {name: \"Zone 2 comfort target setting\"}",
                "    #     eco_target: {name: \"Zone 2 eco target\"}",
                "    #     eco_target_setting: {name: \"Zone 2 eco target setting\"}",
            }));
}

TEST(DeviceYamlBlock, ABoilerIsOfferedOneZoneWithItsCard) {
  const auto lines = block_of(DeviceType::HEAT_PUMP, 2, YamlDetail::FULL);
  EXPECT_TRUE(has_line(lines, "    #   - zone: 1"));
  EXPECT_FALSE(has_line(lines, "    #   - zone: 2"));
  EXPECT_TRUE(has_line(lines, "    #     climate: {name: \"Zone\"}"));
  EXPECT_FALSE(has_line(lines, "    # climate: {name: \"Zone\"}")) << "the card belongs to a zone";
}

// The list is written after the options without a heading, which would otherwise claim it for one model.
TEST(DeviceYamlBlock, AKindWithZonesHasNoModelVariant) {
  test::for_each_table_row([](const DeviceTypeInfo &row) {
    if (row.max_zone > 0) {
      EXPECT_TRUE(device_models_of(row.type, row.subtype).empty()) << row.name;
    }
  });
}

// === Kinds with models ===

TEST(DeviceYamlBlock, ATowelDryerAndARadiatorShareTheirOptionsAndThenSplitByModel) {
  const auto lines = block_of(DeviceType::ELECTRICAL_HEATER, 1, YamlDetail::FULL);
  EXPECT_TRUE(has_line(lines, "    # io_model: towel_dryer"));
  EXPECT_TRUE(has_line(lines, "    # io_model: heater_with_light"));

  const size_t shared_energy = index_of(lines, "    # energy: {name: \"Energy\"}");
  const size_t dryer = index_of(lines, "    # Only with io_model: towel_dryer");
  const size_t light = index_of(lines, "    # Only with io_model: heater_with_light");
  const size_t both = index_of(lines, "    # Only with no io_model or io_model: heater_with_light");
  ASSERT_LT(shared_energy, lines.size()) << "energy is on every variant";
  ASSERT_LT(dryer, lines.size());
  ASSERT_LT(light, lines.size());
  ASSERT_LT(both, lines.size()) << "the radiator and the heater with a light share what the towel dryer lacks";
  EXPECT_LT(shared_energy, std::min({dryer, light, both})) << "what all share comes first";
  EXPECT_LT(index_of(lines, "    # The hub cannot tell the model. Uncomment one of these if it is yours:"),
            index_of(lines, "    # io_model: towel_dryer"));

  const size_t central = index_of(lines, "    # central_heating_mode: {name: \"Central heating mode\"}");
  const size_t night = index_of(lines, "    # night_light: {name: \"Night light\"}");
  EXPECT_GT(central, dryer) << "only the towel dryer has it";
  EXPECT_TRUE(night > light && night < lines.size()) << "only the heater with a light has it";
  EXPECT_EQ(std::count(lines.begin(), lines.end(), "    # central_heating_mode: {name: \"Central heating mode\"}"), 1);
}

TEST(DeviceYamlBlock, ACalypsoWithoutAModelOffersTheProbesOfEachVariantInItsOwnGroup) {
  const auto lines = block_of(DeviceType::DOMESTIC_HOT_WATER, 0, YamlDetail::FULL);
  for (const char *model : {"explorer_v4", "calypso_split", "electric_water_heater"})
    EXPECT_TRUE(has_line(lines, std::string("    # io_model: ") + model)) << model;

  // The line after a heading belongs to the group it opens.
  const auto follows = [&lines](const std::string &heading, const std::string &option) {
    const size_t at = index_of(lines, "    # " + heading);
    return at + 1 < lines.size() && lines[at + 1] == "    # " + option;
  };
  EXPECT_TRUE(follows("Only with no io_model", "evaporator_temperature: {name: \"Evaporator temperature\"}"))
      << "the plain Calypso has an evaporator probe the Split lacks";
  EXPECT_TRUE(follows("Only with io_model: calypso_split", "top_temperature: {name: \"Top temperature\"}"));
  EXPECT_TRUE(follows("Only with no io_model, io_model: explorer_v4 or io_model: calypso_split",
                      "heating: {name: \"Heating\"}"));
  EXPECT_TRUE(has_line(lines, "    # water_temperature: {name: \"Water temperature\"}"))
      << "the water temperature is on every variant but the electric water heater's own register map";
}

TEST(DeviceYamlBlock, AKindWithOneVariantListsNoGroups) {
  for (const std::string &line : block_of(DeviceType::HEAT_PUMP, 2, YamlDetail::FULL))
    EXPECT_EQ(line.find("Only with"), std::string::npos) << line;
  for (const std::string &line : block_of(DeviceType::ROLLER_SHUTTER, 0, YamlDetail::FULL))
    EXPECT_EQ(line.find("io_model"), std::string::npos) << line;
}

// A device the hub recognised gets one variant's block: the models are not offered whether the recognition names a
// model or the plain product.
TEST(DeviceYamlBlock, ACalypsoRecognisedAsThePlainProductGetsItsOwnOptionsOnceAndNoModelList) {
  const auto lines = block_of(DeviceType::DOMESTIC_HOT_WATER, 0, YamlDetail::FULL, false, {}, DeviceModel::NONE);
  EXPECT_TRUE(has_line(lines, "    # The hub recognised this product. It takes no io_model."));
  EXPECT_TRUE(has_line(lines, "    # evaporator_temperature: {name: \"Evaporator temperature\"}"));
  EXPECT_EQ(std::count(lines.begin(), lines.end(), "    # evaporator_temperature: {name: \"Evaporator temperature\"}"),
            1);
  for (const std::string &line : lines) {
    EXPECT_EQ(line.find("io_model:"), std::string::npos) << line;
    EXPECT_EQ(line.find("Only with"), std::string::npos) << line;
    EXPECT_EQ(line.find("The hub cannot tell the model"), std::string::npos) << line;
  }
  EXPECT_FALSE(has_line(lines, "    # top_temperature: {name: \"Top temperature\"}")) << "an option of the Split only";
}

TEST(DeviceYamlBlock, ACalypsoRecognisedAsTheSplitIsTheSplitBlockWithoutTheModelList) {
  const auto lines =
      block_of(DeviceType::DOMESTIC_HOT_WATER, 0, YamlDetail::FULL, false, {}, DeviceModel::CALYPSO_SPLIT);
  EXPECT_TRUE(has_line(lines, "    io_model: calypso_split"));
  EXPECT_TRUE(has_line(lines, "    # top_temperature: {name: \"Top temperature\"}"));
  for (const std::string &line : lines) {
    EXPECT_EQ(line.find("# io_model:"), std::string::npos) << line;
    EXPECT_EQ(line.find("Only with"), std::string::npos) << line;
    EXPECT_EQ(line.find("recognised this product"), std::string::npos) << line;
  }
}

TEST(DeviceYamlBlock, ACalypsoNotRecognisedKeepsTheModelListAndTheVariantHeadings) {
  const auto lines = block_of(DeviceType::DOMESTIC_HOT_WATER, 0, YamlDetail::FULL);
  EXPECT_TRUE(has_line(lines, "    # The hub cannot tell the model. Uncomment one of these if it is yours:"));
  EXPECT_TRUE(has_line(lines, "    # Only with io_model: calypso_split"));
  EXPECT_FALSE(has_line(lines, "    # The hub recognised this product. It takes no io_model."));
}

TEST(DeviceYamlBlock, ARecognisedPlainProductWritesNoNoteAtTheShortDetail) {
  const auto lines = block_of(DeviceType::DOMESTIC_HOT_WATER, 0, YamlDetail::SHORT, false, {}, DeviceModel::NONE);
  EXPECT_EQ(lines, block_of(DeviceType::DOMESTIC_HOT_WATER, 0, YamlDetail::SHORT));
}

// === Where the lines go ===

TEST(DeviceYamlBlock, NoLineEndsInABreakAndTheBlockIsHandedOutLineByLine) {
  size_t calls = 0;
  const DeviceYamlSource source{DeviceType::ELECTRICAL_HEATER, 1, "AABBCC", true, false, {}};
  EXPECT_TRUE(emit_device_yaml(source, YamlDetail::FULL, [&calls](const std::string &line) {
    calls++;
    EXPECT_EQ(line.find('\n'), std::string::npos) << line;
    EXPECT_LT(line.size(), 200U);
  }));
  EXPECT_GT(calls, 25U) << "a towel dryer's block is long: it must never be one log call";
}

TEST(DeviceYamlBlock, AKindNoPlatformDrivesWritesNothing) {
  size_t calls = 0;
  const DeviceYamlSource source{DeviceType::INTRUSION_ALARM, 0, "AABBCC", true, false, {}};
  EXPECT_FALSE(emit_device_yaml(source, YamlDetail::FULL, [&calls](const std::string &) { calls++; }));
  EXPECT_EQ(calls, 0U);
}

TEST(DeviceYamlBlock, ADeviceThatWithheldItsTypeGetsTheSameBlockAtEveryDetail) {
  const DeviceYamlSource source{DeviceType::UNKNOWN, 0, "AABBCC", false, true, "00112233445566778899AABBCCDDEEFF"};
  std::vector<std::string> full;
  std::vector<std::string> shorter;
  emit_device_yaml(source, YamlDetail::FULL, [&full](const std::string &line) { full.push_back(line); });
  emit_device_yaml(source, YamlDetail::SHORT, [&shorter](const std::string &line) { shorter.push_back(line); });
  EXPECT_EQ(full, shorter);
  EXPECT_TRUE(has_line(full, "    low_power: true"));
  EXPECT_TRUE(has_line(full, "    system_key: \"00112233445566778899AABBCCDDEEFF\""));
}

TEST(DeviceYamlBlock, TheKeyOfADeviceIsAnActiveLineOfTheFullBlock) {
  const std::string key = "00112233445566778899AABBCCDDEEFF";
  const auto lines = block_of(DeviceType::ELECTRICAL_HEATER, 1, YamlDetail::FULL, false, key);
  EXPECT_TRUE(has_line(lines, "    system_key: \"" + key + "\""));
}

TEST(LogLineSink, PausesAndFeedsTheWatchdogAfterEachLine) {
  const uint32_t before = esphome::App.feed_wdt_calls;
  esphome::test_hal::recorded_delays().clear();
  const LineSink sink = detail::make_log_line_sink("test", /*is_warning=*/false, "prefix: ");
  for (const char *line : {"first", "second", "third"})
    sink(line);
  EXPECT_EQ(esphome::App.feed_wdt_calls - before, 3U);
  EXPECT_EQ(esphome::test_hal::recorded_delays().size(), 3U)
      << "without the pause the API connection's send buffer fills and ESPHome drops lines of the block";
}

TEST(LogLineSink, EmitLinesSplitsATextWithoutAnExtraLineForTheLastBreak) {
  const auto split = [](const std::string &text) {
    std::vector<std::string> lines;
    detail::emit_lines([&lines](const std::string &line) { lines.push_back(line); }, text);
    return lines;
  };
  using Lines = std::vector<std::string>;
  EXPECT_EQ(split("one\ntwo\n"), (Lines{"one", "two"}));
  EXPECT_EQ(split("one\n\ntwo"), (Lines{"one", "", "two"}));
  EXPECT_EQ(split(""), (Lines{""})) << "a result without a message still logs its prefix";
}
