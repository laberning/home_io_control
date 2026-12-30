/// @file device_features_sync_test.cpp
/// @brief Verifies that the Python mirror of the device capabilities (device_tables.py `FEATURES`,
///        `DEVICE_FEATURES`, `EXPERIMENTAL_KINDS`, `LIGHT_KINDS`, `NAMED_POSITION_FEATURES`, `DEVICE_MODEL_OPTIONS`)
///        agrees with the C++ node-type table by capability name and row for row (model rows
///        included), and that the mirror `DEVICE_READINGS` lists every named device reading with the capability,
///        source kind and polled registers of the C++ table (device_readings.cpp), preventing C++/Python
///        drift.
///
/// The C++ table (device_types.cpp) is authoritative; the test parses device_tables.py at
/// runtime, like the other sync tests (see device_type_sync_test.cpp and python_dict_parser.h).

#include "device_features.h"
#include "device_readings.h"
#include "device_types.h"
#include "device_heating.h"
#include "periodic_poll_policy.h"
#include "device_heating_profiles.h"
#include "support/python_dict_parser.h"

#include "device_table_walk.h"
#include "test_helpers.h"

#include <algorithm>
#include <cctype>
#include <fstream>
#include <iterator>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <variant>
#include <vector>

using namespace esphome::home_io_control;

namespace {

constexpr const char *TABLES = "components/home_io_control/device_tables.py";

using NameSet = std::set<std::string>;

/// Every capability by the name the Python mirror writes. Listed by hand: an enumerator added to
/// device_features.h and missing here (and in Python) fails the first test below.
const std::map<std::string, DeviceFeature> CPP_FEATURES = {
    {"MAIN_PARAMETER_ONLY", device_feature::MAIN_PARAMETER_ONLY},
    {"LEVELS", device_feature::LEVELS},
    {"TILT", device_feature::TILT},
    {"FAVORITE", device_feature::FAVORITE},
    {"VENT", device_feature::VENT},
    {"PARTIAL", device_feature::PARTIAL},
    {"PEDESTRIAN", device_feature::PEDESTRIAN},
    {"EXTENDED_POSITION_FRAME", device_feature::EXTENDED_POSITION_FRAME},
    {"WINDOW_COMPANIONS", device_feature::WINDOW_COMPANIONS},
    {"INVERTED", device_feature::INVERTED},
    {"WATER_HEATER", device_feature::WATER_HEATER},
    {"NIGHT_LIGHT", device_feature::NIGHT_LIGHT},
    {"TEMPERATURE_RANGE", device_feature::TEMPERATURE_RANGE},
    {"CENTRAL_HEATING_MODE", device_feature::CENTRAL_HEATING_MODE},
    {"OCCUPANCY", device_feature::OCCUPANCY},
    {"ROOM_OCCUPANCY", device_feature::ROOM_OCCUPANCY},
    {"ROOM_SENSORS", device_feature::ROOM_SENSORS},
    {"WEATHER_DISPLAY", device_feature::WEATHER_DISPLAY},
    {"HEATER_CLOCK", device_feature::HEATER_CLOCK},
    {"ENERGY_METER", device_feature::ENERGY_METER},
    {"RUN_TIMERS", device_feature::RUN_TIMERS},
    {"REPORTS_HEATING_LEVEL", device_feature::REPORTS_HEATING_LEVEL},
    {"NO_STATUS_READ", device_feature::NO_STATUS_READ},
    {"HEAT_PUMP_ENERGY", device_feature::HEAT_PUMP_ENERGY},
    {"HEAT_PUMP_OUTDOOR_TEMPERATURE", device_feature::HEAT_PUMP_OUTDOOR_TEMPERATURE},
    {"HEAT_PUMP_HOT_WATER_PRESETS", device_feature::HEAT_PUMP_HOT_WATER_PRESETS},
    {"ATLANTIC_TEMPERATURES", device_feature::ATLANTIC_TEMPERATURES},
    {"ATLANTIC_HEATING_PRESETS", device_feature::ATLANTIC_HEATING_PRESETS},
    {"BOILER_TEMPERATURES", device_feature::BOILER_TEMPERATURES},
    {"BOILER_ENERGY", device_feature::BOILER_ENERGY},
    {"HOT_WATER_TARGET_20_62", device_feature::HOT_WATER_TARGET_20_62},
    {"HOT_WATER_BOOST_FP16", device_feature::HOT_WATER_BOOST_FP16},
    {"HOT_WATER_AWAY_FP16", device_feature::HOT_WATER_AWAY_FP16},
    {"HOT_WATER_REGISTERS_CALYPSO", device_feature::HOT_WATER_REGISTERS_CALYPSO},
    {"HOT_WATER_OPERATING_MODE_WORD", device_feature::HOT_WATER_OPERATING_MODE_WORD},
    {"HOT_WATER_TARGET_20_70", device_feature::HOT_WATER_TARGET_20_70},
    {"HOT_WATER_BOOST_FP16_INVERTED", device_feature::HOT_WATER_BOOST_FP16_INVERTED},
    {"HOT_WATER_AWAY_MAIN_PARAMETER", device_feature::HOT_WATER_AWAY_MAIN_PARAMETER},
    {"HOT_WATER_REGISTERS_GUELMA", device_feature::HOT_WATER_REGISTERS_GUELMA},
    {"HOT_WATER_TARGET_SHOWER_STEPS", device_feature::HOT_WATER_TARGET_SHOWER_STEPS},
    {"HOT_WATER_BOOST_FLAG", device_feature::HOT_WATER_BOOST_FLAG},
    {"HOT_WATER_AWAY_FLAG", device_feature::HOT_WATER_AWAY_FLAG},
    {"HOT_WATER_REPORTS_HEAT_PUMP", device_feature::HOT_WATER_REPORTS_HEAT_PUMP},
    {"HOT_WATER_HOURS_AND_AIR", device_feature::HOT_WATER_HOURS_AND_AIR},
    {"HOT_WATER_TOP_PROBE", device_feature::HOT_WATER_TOP_PROBE},
    {"HOT_WATER_EVAPORATOR_PROBE", device_feature::HOT_WATER_EVAPORATOR_PROBE},
    {"HOT_WATER_TARGET_STATUS_STEPS", device_feature::HOT_WATER_TARGET_STATUS_STEPS},
    {"RAIN_OVERRIDE", device_feature::RAIN_OVERRIDE},
    {"ONEWAY_TILT", device_feature::ONEWAY_TILT},
    {"HOT_WATER_CLOCK", device_feature::HOT_WATER_CLOCK},
    {"HOT_WATER_READABLE_CLOCK", device_feature::HOT_WATER_READABLE_CLOCK},
    {"HOT_WATER_HEATING_PROGRAM", device_feature::HOT_WATER_HEATING_PROGRAM},
    {"SUN_AND_BATTERY_LEVEL", device_feature::SUN_AND_BATTERY_LEVEL},
    {"HOT_WATER_HEAT_PUMP_FIRST_BYTE", device_feature::HOT_WATER_HEAT_PUMP_FIRST_BYTE},
    {"HOT_WATER_FIRST_SLOT_TO_12_HOURS", device_feature::HOT_WATER_FIRST_SLOT_TO_12_HOURS},
    {"COMMANDS_WAIT_FOR_TRANSPORT", device_feature::COMMANDS_WAIT_FOR_TRANSPORT},
};

/// The names of the capabilities in a set.
NameSet names_of(DeviceFeatures features) {
  NameSet names;
  for (const auto &[name, feature] : CPP_FEATURES) {
    if (has_feature(features, feature))
      names.insert(name);
  }
  return names;
}

/// The set of the capabilities a Python entry names; a name C++ lacks fails the test.
DeviceFeatures features_of(const NameSet &names) {
  DeviceFeatures features;
  for (const std::string &name : names) {
    const auto it = CPP_FEATURES.find(name);
    if (it == CPP_FEATURES.end()) {
      ADD_FAILURE() << name << " is named in device_tables.py but is no C++ capability";
      continue;
    }
    features |= it->second;
  }
  return features;
}

/// The Python name of a node type (its DEVICE_TYPE_OPTIONS key), or "" for one YAML has no name for.
std::string python_type_name(const std::map<std::string, uint8_t> &type_values, DeviceType type) {
  if (static_cast<unsigned>(type) > 0xFF)
    return "";
  for (const auto &[name, value] : type_values) {
    if (value == static_cast<uint8_t>(type))
      return name;
  }
  return "";
}

/// The Python key of an exact row: "<type name>" for subtype 0, else "<type name>/<subtype>".
std::string row_key(const std::string &name, uint8_t subtype) {
  return subtype == 0 ? name : name + "/" + std::to_string(subtype);
}

/// The capabilities C++ answers for a kind: the names the mirror has to list.
NameSet cpp_names(DeviceType type, uint8_t subtype, DeviceModel model = DeviceModel::NONE) {
  return names_of(device_features(type, subtype, model));
}

/// The Python key of a model row: "<type name>/<subtype>/<model name>".
std::string model_key(const std::map<std::string, uint8_t> &type_values, const DeviceTypeInfo &model_row) {
  const std::string name = python_type_name(type_values, model_row.type);
  return name.empty() ? "" : name + "/" + std::to_string(model_row.subtype) + "/" + model_row.name;
}

/// device_tables.device_features() re-implemented over the parsed table, so the test checks the
/// data, not a second copy of the lookup in another language.
NameSet python_features(const std::map<std::string, uint8_t> &type_values, const std::map<std::string, NameSet> &table,
                        DeviceType type, uint8_t subtype) {
  const std::string name = python_type_name(type_values, type);
  if (!name.empty()) {
    const auto exact = table.find(row_key(name, subtype));
    if (exact != table.end())
      return exact->second;
  }
  const auto base_it = name.empty() ? table.end() : table.find(name);
  const NameSet base = base_it == table.end() ? NameSet{} : base_it->second;
  return subtype == SUBTYPE_MAIN_PARAMETER_ONLY ? names_of(main_parameter_only_variant(features_of(base))) : base;
}

}  // namespace

TEST(DeviceFeaturesSync, EveryCapabilityIsNamedInBothLanguagesInTheSameOrder) {
  // C++ side: the hand map covers the whole enumeration, one name per enumerator.
  ASSERT_EQ(CPP_FEATURES.size(), static_cast<size_t>(DeviceFeature::COUNT))
      << "a DeviceFeature enumerator is missing from CPP_FEATURES (or listed twice)";
  std::vector<std::string> cpp_in_enum_order(CPP_FEATURES.size());
  for (const auto &[name, feature] : CPP_FEATURES) {
    ASSERT_LT(static_cast<size_t>(feature), cpp_in_enum_order.size()) << name;
    EXPECT_TRUE(cpp_in_enum_order[static_cast<size_t>(feature)].empty()) << name << " shares an enumerator";
    cpp_in_enum_order[static_cast<size_t>(feature)] = name;
  }
  const auto python = test::parse_python_string_collection(TABLES, "FEATURES");
  ASSERT_FALSE(python.empty()) << "FEATURES not parsed from device_tables.py";
  EXPECT_EQ(python, cpp_in_enum_order) << "FEATURES must list the C++ capabilities in enumeration order";
}

TEST(DeviceFeaturesSync, TheMainParameterOnlySubtypeHasTheSameValueInBothLanguages) {
  const auto python = test::parse_python_uint8_assignments(TABLES, "SUBTYPE_");
  ASSERT_TRUE(python.count("MAIN_PARAMETER_ONLY")) << "SUBTYPE_MAIN_PARAMETER_ONLY not parsed from device_tables.py";
  EXPECT_EQ(python.at("MAIN_PARAMETER_ONLY"), SUBTYPE_MAIN_PARAMETER_ONLY);
}

TEST(DeviceFeaturesSync, TheCapabilitiesOfEveryRowAgree) {
  const auto type_values = test::parse_python_uint8_dict(TABLES, "DEVICE_TYPE_OPTIONS");
  const auto table = test::parse_python_name_set_dict(TABLES, "DEVICE_FEATURES");
  ASSERT_FALSE(table.empty()) << "DEVICE_FEATURES not parsed from device_tables.py";

  // Every (type, subtype) the table knows, plus subtypes 0 and 58 of each type, which the lookup
  // answers without a row of their own.
  std::set<std::pair<DeviceType, uint8_t>> kinds;
  test::for_each_table_row([&kinds](const DeviceTypeInfo &row) {
    kinds.emplace(row.type, row.subtype);
    kinds.emplace(row.type, 0);
    kinds.emplace(row.type, SUBTYPE_MAIN_PARAMETER_ONLY);
  });
  for (const auto &[type, subtype] : kinds) {
    // A type YAML cannot name (a remote controller) has no Python entry at all: nothing declares such
    // a type in a config, so its rows mirror nothing.
    if (python_type_name(type_values, type).empty())
      continue;
    EXPECT_EQ(python_features(type_values, table, type, subtype), cpp_names(type, subtype))
        << format_device_ids(type, subtype);
  }
}

TEST(DeviceFeaturesSync, EveryPythonEntryNamesARealRowOfAYamlType) {
  const auto type_values = test::parse_python_uint8_dict(TABLES, "DEVICE_TYPE_OPTIONS");
  const auto table = test::parse_python_name_set_dict(TABLES, "DEVICE_FEATURES");
  const auto models = test::parse_python_uint8_dict(TABLES, "DEVICE_MODEL_OPTIONS");
  for (const auto &[key, names] : table) {
    const auto model_slash = key.find('/', key.find('/') + 1);
    if (key.find('/') != std::string::npos && model_slash != std::string::npos) {
      // "<name>/<subtype>/<model>": a model row.
      const std::string name = key.substr(0, key.find('/'));
      const auto subtype = static_cast<uint8_t>(std::stoul(key.substr(key.find('/') + 1)));
      const std::string model_name = key.substr(model_slash + 1);
      ASSERT_TRUE(type_values.count(name)) << key;
      ASSERT_TRUE(models.count(model_name)) << key << ": " << model_name << " is not a DEVICE_MODEL_OPTIONS name";
      const auto type = static_cast<DeviceType>(type_values.at(name));
      const auto model = static_cast<DeviceModel>(models.at(model_name));
      const DeviceTypeInfo *row = find_device_model_info(type, subtype, model);
      ASSERT_NE(row, nullptr) << key << " names no C++ model row";
      EXPECT_STREQ(row->name, model_name.c_str()) << key;
      EXPECT_EQ(cpp_names(type, subtype, model), names) << key;
      continue;
    }
    const auto slash = key.find('/');
    const std::string name = key.substr(0, slash);
    const uint8_t subtype = slash == std::string::npos ? 0 : static_cast<uint8_t>(std::stoul(key.substr(slash + 1)));
    ASSERT_TRUE(type_values.count(name)) << key << ": " << name << " is not a DEVICE_TYPE_OPTIONS name";
    const DeviceTypeInfo *row = find_exact_device_type_info(static_cast<DeviceType>(type_values.at(name)), subtype);
    ASSERT_NE(row, nullptr) << key << " names no C++ row";
    EXPECT_EQ(cpp_names(row->type, row->subtype), names) << key;
  }
}

TEST(DeviceFeaturesSync, EveryRowWithCapabilitiesHasAnEntryWhenItsTypeIsYamlNamed) {
  const auto type_values = test::parse_python_uint8_dict(TABLES, "DEVICE_TYPE_OPTIONS");
  const auto table = test::parse_python_name_set_dict(TABLES, "DEVICE_FEATURES");
  test::for_each_table_row([&](const DeviceTypeInfo &row) {
    if (row.features.empty())
      return;
    // A type YAML cannot name (a remote controller) has no entry: nothing declares it in a config.
    const std::string name = python_type_name(type_values, row.type);
    if (name.empty())
      return;
    const std::string key = row_key(name, row.subtype);
    EXPECT_TRUE(table.count(key)) << key << " is missing from DEVICE_FEATURES";
  });
}

TEST(DeviceFeaturesSync, TheExperimentalKindsAreTheCppRowsWithTheExperimentalFlag) {
  const auto type_values = test::parse_python_uint8_dict(TABLES, "DEVICE_TYPE_OPTIONS");
  const auto python_list = test::parse_python_string_collection(TABLES, "EXPERIMENTAL_KINDS");
  const NameSet python(python_list.begin(), python_list.end());
  EXPECT_EQ(python.size(), python_list.size()) << "EXPERIMENTAL_KINDS lists a kind twice";

  // A type YAML cannot name has no kind a config could declare, so it is not mirrored.
  NameSet cpp;
  test::for_each_table_row([&](const DeviceTypeInfo &row) {
    const std::string name = python_type_name(type_values, row.type);
    if (!name.empty() && device_is_experimental(row.type, row.subtype))
      cpp.insert(row_key(name, row.subtype));
  });
  EXPECT_EQ(python, cpp);
}

TEST(DeviceFeaturesSync, TheLightKindsAreTheCppRowsOfTheLightCapabilityClass) {
  const auto type_values = test::parse_python_uint8_dict(TABLES, "DEVICE_TYPE_OPTIONS");
  const auto python_list = test::parse_python_string_collection(TABLES, "LIGHT_KINDS");
  ASSERT_FALSE(python_list.empty()) << "LIGHT_KINDS not parsed from device_tables.py";
  const NameSet python(python_list.begin(), python_list.end());
  EXPECT_EQ(python.size(), python_list.size()) << "LIGHT_KINDS lists a kind twice";

  NameSet cpp;
  test::for_each_table_row([&](const DeviceTypeInfo &row) {
    const std::string name = python_type_name(type_values, row.type);
    if (!name.empty() && device_capability_class(row.type, row.subtype) == DeviceCapabilityClass::LIGHT)
      cpp.insert(row_key(name, row.subtype));
  });
  EXPECT_EQ(python, cpp);
}

TEST(DeviceFeaturesSync, NamedPositionFeaturesAreTheCppNamedPositions) {
  const auto python = test::parse_python_ordered_dict(TABLES, "NAMED_POSITION_FEATURES");
  ASSERT_FALSE(python.empty()) << "NAMED_POSITION_FEATURES not parsed from device_tables.py";
  EXPECT_EQ(python.size(), std::size(NAMED_POSITIONS)) << "a named position is missing on one side";
  std::map<std::string, std::string> by_command(python.begin(), python.end());
  for (const NamedPosition &named : NAMED_POSITIONS) {
    ASSERT_TRUE(by_command.count(named.name)) << named.name << " is missing from NAMED_POSITION_FEATURES";
    const NameSet names = names_of(named.feature);
    ASSERT_EQ(names.size(), 1u) << named.name << " must need exactly one capability";
    EXPECT_EQ(by_command.at(named.name), *names.begin()) << named.name;
  }
}

TEST(DeviceFeaturesSync, EveryModelRowIsMirroredWithItsNameAndCapabilities) {
  const auto type_values = test::parse_python_uint8_dict(TABLES, "DEVICE_TYPE_OPTIONS");
  const auto table = test::parse_python_name_set_dict(TABLES, "DEVICE_FEATURES");
  const auto models = test::parse_python_uint8_dict(TABLES, "DEVICE_MODEL_OPTIONS");
  ASSERT_FALSE(models.empty()) << "DEVICE_MODEL_OPTIONS not parsed from device_tables.py";
  std::set<std::string> cpp_model_names;
  test::for_each_model_row([&](const DeviceTypeInfo &row) {
    cpp_model_names.insert(row.name);
    ASSERT_TRUE(models.count(row.name)) << row.name << " is missing from DEVICE_MODEL_OPTIONS";
    EXPECT_EQ(models.at(row.name), static_cast<uint8_t>(row.model)) << row.name;
    const std::string key = model_key(type_values, row);
    ASSERT_FALSE(key.empty()) << row.name << ": a model row needs a YAML-named type";
    ASSERT_TRUE(table.count(key)) << key << " is missing from DEVICE_FEATURES";
    EXPECT_EQ(table.at(key), cpp_names(row.type, row.subtype, row.model)) << key;
  });
  for (const auto &[name, value] : models)
    EXPECT_TRUE(cpp_model_names.count(name)) << "DEVICE_MODEL_OPTIONS names " << name << ", which no C++ model row has";
}

namespace {

/// The text of one field's value inside an entry of the DEVICE_READINGS mirror, from after `"field": ` to the next
/// top-level `, "` or the end of the entry; empty when the entry has no such field.
std::string field_text(const std::string &entry, const std::string &field) {
  const std::string head = "\"" + field + "\": ";
  const auto start = entry.find(head);
  if (start == std::string::npos)
    return "";
  const auto value_start = start + head.size();
  int depth = 0;
  for (auto i = value_start; i < entry.size(); i++) {
    if (entry[i] == '(')
      depth++;
    else if (entry[i] == ')')
      depth--;
    else if (depth == 0 && (entry[i] == ',' || entry[i] == '}'))
      return entry.substr(value_start, i - value_start);
  }
  return entry.substr(value_start);
}

/// The mirror's name of each source kind, in the order of the ReadingSource alternatives.
constexpr const char *SOURCE_KIND_NAMES[] = {"register",         "derived", "data_object", "status",
                                             "status_parameter", "event",   "limitation",  "status_battery"};
static_assert(std::size(SOURCE_KIND_NAMES) == std::variant_size_v<ReadingSource>,
              "a new reading source kind needs its mirror name here and in device_tables.py DEVICE_READINGS");

/// The readings a cover declares by a YAML key of its own (the poll intervals, `battery:`), which need no capability.
constexpr DeviceReading COVER_READINGS[] = {DeviceReading::RAIN, DeviceReading::SUN_LEVEL, DeviceReading::BATTERY_LEVEL,
                                            DeviceReading::BATTERY_STATE, DeviceReading::BATTERY_LOW};

/// Is a capability the water heater's own: its base capability, one of WATER_HEATER_OWN_FEATURES, or a member of a
/// group built on the base?
bool is_water_heater_feature(std::optional<DeviceFeature> feature) {
  if (!feature)
    return false;
  if (*feature == DeviceFeature::WATER_HEATER ||
      std::ranges::find(WATER_HEATER_OWN_FEATURES, *feature) != std::end(WATER_HEATER_OWN_FEATURES))
    return true;
  return std::ranges::any_of(FEATURE_GROUPS, [feature](const FeatureGroup &group) {
    return group.base == DeviceFeature::WATER_HEATER &&
           std::ranges::find(group.members, *feature) != group.members.end();
  });
}

/// A row that the data transport reads or writes: a data-object reading, or a length the hub keeps for one that it
/// writes there (ADR 0173).
bool data_transport_row(const DeviceReadingRow &row) {
  return std::holds_alternative<DataObjectSource>(row.source) ||
         (row.write && std::holds_alternative<TransferEntryWrite>(row.write->target));
}

/// The upper-case name of a register or reading, as the Python mirror writes it.
std::string upper(std::string name) {
  std::ranges::transform(name, name.begin(), [](unsigned char c) { return static_cast<char>(std::toupper(c)); });
  return name;
}

/// The enumerators of an enum in declaration order, read from the header that declares it (`enum_head` is the start of
/// its declaration line), which is what the Python mirror names a register or reading by. The enumerators carry no
/// explicit values, so the position is the value. COUNT is left out.
std::vector<std::string> enumerator_names(const char *header, const std::string &enum_head) {
  std::ifstream in(header);
  std::vector<std::string> names;
  bool inside = false;
  for (std::string line; std::getline(in, line);) {
    if (!inside) {
      inside = line.rfind(enum_head, 0) == 0;
      continue;
    }
    if (line.rfind("};", 0) == 0)
      break;
    // An enumerator line is indentation, an upper-case identifier and a comma; comment lines start with `///`.
    const size_t start = line.find_first_not_of(' ');
    if (start == std::string::npos || start == 0)
      continue;
    size_t end = start;
    while (end < line.size() && (std::isupper(static_cast<unsigned char>(line[end])) != 0 ||
                                 std::isdigit(static_cast<unsigned char>(line[end])) != 0 || line[end] == '_'))
      end++;
    if (end > start && end < line.size() && line[end] == ',' && line.substr(start, end - start) != "COUNT")
      names.push_back(line.substr(start, end - start));
  }
  return names;
}

std::vector<std::string> register_enumerator_names() {
  return enumerator_names("components/home_io_control/device_heating.h", "enum class DeviceRegister");
}

}  // namespace

TEST(DeviceFeaturesSync, EveryDeviceReadingIsMirroredWithItsCapabilitySourceAndRegisters) {
  // The codegen accepts a reading's key by its capability and the hub reads its registers by the table's; were they
  // to differ, a key would be accepted whose read never runs, or a read run that nothing shows.
  const auto python = test::parse_python_ordered_dict(TABLES, "DEVICE_READINGS");
  ASSERT_FALSE(python.empty()) << "DEVICE_READINGS not parsed from device_tables.py";
  const std::map<std::string, std::string> by_name(python.begin(), python.end());
  const std::vector<std::string> enumerators = register_enumerator_names();
  ASSERT_EQ(enumerators.size(), static_cast<size_t>(DeviceRegister::COUNT))
      << "the DeviceRegister enumerators are not read from device_heating.h";
  for (const DeviceReadingRow &row : device_readings()) {
    // The Python key is the enumerator's name, which is the row's name in capitals.
    const std::string name = upper(row.name);
    ASSERT_TRUE(by_name.count(name)) << name << " is missing from DEVICE_READINGS";
    const std::string &entry = by_name.at(name);

    if (row.feature) {
      const NameSet features = names_of(*row.feature);
      ASSERT_EQ(features.size(), 1u) << name << " must need exactly one capability";
      EXPECT_EQ(test::quoted_strings_of(field_text(entry, "feature")),
                std::vector<std::string>(features.begin(), features.end()))
          << name;
    } else {
      // A reading no key of the YAML declares, and a cover's reading, which any cover's key declares, need no
      // capability.
      EXPECT_EQ(field_text(entry, "feature"), "None") << name;
    }

    EXPECT_EQ(test::quoted_strings_of(field_text(entry, "source")),
              std::vector<std::string>{SOURCE_KIND_NAMES[row.source.index()]})
        << name;

    std::vector<std::string> registers;
    for (const DeviceRegister fn : reading_polled_registers(row))
      registers.push_back(enumerators.at(static_cast<size_t>(fn)));
    EXPECT_EQ(test::quoted_strings_of(field_text(entry, "registers")), registers) << name;

    // The platform that offers the reading's key follows what the row says: a data object is the `sensor:`
    // platform's, the cover's own readings are the cover's, a reading of the water heater's capability is the water
    // heater's, every other the climate entity's.
    const bool data_object = data_transport_row(row);
    const bool cover_reading = std::ranges::find(COVER_READINGS, row.reading) != std::end(COVER_READINGS);
    const std::string platform = data_object     ? "sensor"
                                 : cover_reading ? "cover"
                                                 : (is_water_heater_feature(row.feature) ? "water_heater" : "climate");
    EXPECT_EQ(test::quoted_strings_of(field_text(entry, "platform")), std::vector<std::string>{platform}) << name;
  }
  EXPECT_EQ(python.size(), device_readings().size()) << "DEVICE_READINGS names a reading the C++ table does not have";
}

TEST(DeviceFeaturesSync, EveryReadingsEntityKindFitsItsValue) {
  // The generated code builds the entity the mirror names for a reading; the entity can show only the kind of value
  // the C++ row has: a flag is a binary sensor or a switch, a named value a text sensor, any
  // other number a sensor. A reading with no entity (the card's own readings, the night light) builds nothing.
  const auto python = test::parse_python_ordered_dict(TABLES, "DEVICE_READINGS");
  ASSERT_FALSE(python.empty()) << "DEVICE_READINGS not parsed from device_tables.py";
  const std::map<std::string, std::string> by_name(python.begin(), python.end());
  for (const DeviceReadingRow &row : device_readings()) {
    const std::string name = upper(row.name);
    ASSERT_TRUE(by_name.count(name)) << name << " is missing from DEVICE_READINGS";
    const std::vector<std::string> entity = test::quoted_strings_of(field_text(by_name.at(name), "entity"));
    if (entity.empty()) {
      EXPECT_EQ(field_text(by_name.at(name), "entity"), "None") << name;
      continue;
    }
    ASSERT_EQ(entity.size(), 1u) << name;
    switch (reading_value_kind(row)) {
      case ReadingValueKind::FLAG:
        // The switch shows and writes a setting; whether a flag is one is the platform's choice, not the value's.
        EXPECT_TRUE(entity.front() == "binary_sensor" || entity.front() == "switch") << name << ": " << entity.front();
        break;
      case ReadingValueKind::NAMED:
        EXPECT_EQ(entity.front(), "text_sensor") << name;
        break;
      case ReadingValueKind::NUMBER:
        EXPECT_EQ(entity.front(), "sensor") << name;
        break;
    }
  }
}

TEST(DeviceFeaturesSync, EveryRowIsNamedAfterItsEnumeratorAndTheMirrorKeepsTheRulesOfItsEntity) {
  const auto python = test::parse_python_ordered_dict(TABLES, "DEVICE_READINGS");
  ASSERT_FALSE(python.empty()) << "DEVICE_READINGS not parsed from device_tables.py";
  const std::map<std::string, std::string> by_name(python.begin(), python.end());
  const std::vector<std::string> readings =
      enumerator_names("components/home_io_control/device_readings.h", "enum class DeviceReading ");
  ASSERT_EQ(readings.size(), static_cast<size_t>(DeviceReading::COUNT)) << "the DeviceReading enumerators are not read";
  for (const DeviceReadingRow &row : device_readings()) {
    // The row is found by its enumerator and carries that enumerator's name, so the mirror's key (the name in capitals)
    // is the enumerator's too.
    const DeviceReadingRow *found = find_device_reading(row.reading);
    ASSERT_NE(found, nullptr) << row.name;
    EXPECT_EQ(upper(found->name), readings.at(static_cast<size_t>(row.reading))) << row.name;
    const std::string name = upper(row.name);
    ASSERT_TRUE(by_name.count(name)) << name << " is missing from DEVICE_READINGS";
    const std::string &entry = by_name.at(name);
    const std::vector<std::string> entity = test::quoted_strings_of(field_text(entry, "entity"));
    const bool keyed = field_text(entry, "key") != "None";
    if (keyed) {
      // The codegen binds a key's entity to the enumerator the entry names: its own name, or for a model's row of a
      // reading another row names first (a water heater's energy), the mirror's "reading". Either is the row's.
      const std::vector<std::string> bound = test::quoted_strings_of(field_text(entry, "reading"));
      EXPECT_EQ(bound.empty() ? name : bound.front(), readings.at(static_cast<size_t>(row.reading))) << name;
    }

    if (!entity.empty() && entity.front() == "switch") {
      // A switch writes the setting: a register a write may reach, or a data-object entry of the write table.
      if (const auto *source = std::get_if<RegisterSource>(&row.source); source != nullptr) {
        EXPECT_TRUE(device_register_is_writable(source->fn)) << name;
      } else {
        ASSERT_TRUE(std::holds_alternative<DataObjectSource>(row.source)) << name << ": a switch needs a write";
        ASSERT_TRUE(row.write.has_value()) << name;
        const auto *entry = std::get_if<TransferEntryWrite>(&row.write->target);
        ASSERT_NE(entry, nullptr) << name;
        EXPECT_TRUE(entry->entry.form.codec == ValueCodec::BINARY ||
                    entry->entry.form.codec == ValueCodec::BINARY_U16_BE)
            << name << ": a switch writes 0 or 1";
      }
    }
    if (keyed && test::quoted_strings_of(field_text(entry, "platform")) == std::vector<std::string>{"climate"}) {
      // A key the climate entity takes is read when the YAML asks for it, or arrives with a status reply or is derived
      // from readings that do.
      const bool asked_or_status = row.poll == ReadingPoll::WHEN_ASKED ||
                                   std::holds_alternative<StatusMainParameterSource>(row.source) ||
                                   std::holds_alternative<StatusFunctionalParameterSource>(row.source) ||
                                   std::holds_alternative<DerivedSource>(row.source);
      EXPECT_TRUE(asked_or_status) << name << ": a keyed climate reading is asked for or a status source";
    }
    if (keyed && std::ranges::find(COVER_READINGS, row.reading) == std::end(COVER_READINGS)) {
      EXPECT_TRUE(row.feature.has_value()) << name << ": a key the YAML takes needs a capability to be valid on";
    }
  }
}

TEST(DeviceFeaturesSync, AnEntityThatWritesAReadingNeedsAWayToWriteItAndTakesItsRange) {
  // A reading's mirror entry may name the key of an entity that writes it ("setting_key") and its kind
  // ("setting_entity"). A number can write only a reading whose row says how, and offers the range that row takes; a
  // select writes a named reading by name. No other kind is built (platform_common.py _setting_entity_creator()).
  const auto python = test::parse_python_ordered_dict(TABLES, "DEVICE_READINGS");
  ASSERT_FALSE(python.empty()) << "DEVICE_READINGS not parsed from device_tables.py";
  const std::map<std::string, std::string> by_name(python.begin(), python.end());
  size_t numbers = 0;
  size_t selects = 0;
  for (const DeviceReadingRow &row : device_readings()) {
    const std::string name = upper(row.name);
    ASSERT_TRUE(by_name.count(name)) << name << " is missing from DEVICE_READINGS";
    const std::string &entry = by_name.at(name);
    const std::vector<std::string> setting_key = test::quoted_strings_of(field_text(entry, "setting_key"));
    if (setting_key.empty()) {
      EXPECT_EQ(field_text(entry, "setting_entity"), "") << name << ": an entity kind without a key";
      EXPECT_EQ(field_text(entry, "setting_min"), "") << name << ": a range without a number";
      continue;
    }
    EXPECT_TRUE(row.feature.has_value()) << name << ": the key needs a capability to be valid on";
    // A data object's setting is the `sensor:` platform's (an Atlantic boiler has no climate entity), a water heater's
    // reading is the `water_heater:` platform's; the rest are the climate platform's.
    const std::vector<std::string> platform = test::quoted_strings_of(field_text(entry, "platform"));
    const char *expected_platform = data_transport_row(row)          ? "sensor"
                                    : name.starts_with("HOT_WATER_") ? "water_heater"
                                                                     : "climate";
    EXPECT_EQ(platform, std::vector<std::string>{expected_platform}) << name;
    // A reading that only its setting entity shows has no key of its own ("key": None); one that has a key keeps the
    // two apart.
    const std::vector<std::string> shown_key = test::quoted_strings_of(field_text(entry, "key"));
    if (shown_key.empty())
      EXPECT_EQ(field_text(entry, "key"), "None") << name;
    else
      EXPECT_NE(setting_key.front(), shown_key.front())
          << name << ": the entity has a key of its own, beside the reading's";
    const std::vector<std::string> kind = test::quoted_strings_of(field_text(entry, "setting_entity"));
    ASSERT_EQ(kind.size(), 1u) << name << ": a setting key names the kind of its entity";
    if (kind.front() == "number") {
      numbers++;
      ASSERT_TRUE(row.write.has_value()) << name << ": a number needs a write row";
      EXPECT_EQ(reading_value_kind(row), ReadingValueKind::NUMBER) << name;
      const std::optional<ValueRange> range = value_write_range(row);
      ASSERT_TRUE(range.has_value()) << name;
      EXPECT_EQ(std::stof(field_text(entry, "setting_min")), range->min) << name;
      EXPECT_EQ(std::stof(field_text(entry, "setting_max")), range->max) << name;
      // A number the hub keeps (ADR 0153) is exactly a reading a preset names as the length of the run it starts, so
      // the codegen picks the kept number for every such reading and for no other.
      const bool preset_names_it = std::ranges::any_of(heating_profiles(), [&row](const HeatingProfile &profile) {
        return find_run_length_preset(profile, row.reading) != nullptr;
      });
      const bool write_names_it = std::ranges::any_of(device_readings(), [&row](const DeviceReadingRow &other) {
        return other.write && other.write->run_length == row.reading;
      });
      EXPECT_EQ(field_text(entry, "setting_kept") == "True", preset_names_it || write_names_it)
          << name << ": \"setting_kept\" and the run lengths of the presets and the writes disagree";
    } else if (kind.front() == "select") {
      selects++;
      // A select writes a named reading by name: its row says how it is written, names its values and knows the value
      // each name writes, and the options are exactly the names the row gives, each one writing a value of that name.
      ASSERT_TRUE(row.write.has_value()) << name << ": a select needs a write row";
      EXPECT_EQ(reading_value_kind(row), ReadingValueKind::NAMED) << name;
      EXPECT_EQ(field_text(entry, "setting_min"), "") << name << ": a select has no range";
      ASSERT_NE(row.value_name, nullptr) << name;
      ASSERT_NE(row.value_for_name, nullptr) << name << ": a select needs the value a name writes";
      // The names of the row in the order of their values; the ones it reads but does not write (a state the select
      // shows, such as a boiler's "other") come last, as the mirror lists them.
      const std::vector<std::string> read_only =
          test::quoted_strings_of(field_text(entry, "setting_read_only_options"));
      std::vector<std::string> names;
      for (unsigned value = 0; value <= UINT8_MAX; value++) {
        const char *named = row.value_name(static_cast<uint8_t>(value));
        if (named != nullptr && std::ranges::find(names, std::string(named)) == names.end())
          names.emplace_back(named);
      }
      std::ranges::stable_partition(
          names, [&](const std::string &n) { return std::ranges::find(read_only, n) == read_only.end(); });
      EXPECT_EQ(test::quoted_strings_of(field_text(entry, "setting_options")), names)
          << name << ": the options are the names of the row, in the order of their values";
      for (const std::string &option : names) {
        const std::optional<uint8_t> written = row.value_for_name(option);
        if (std::ranges::find(read_only, option) != read_only.end()) {
          EXPECT_FALSE(written.has_value()) << name << ": " << option << " is shown, never written";
          continue;
        }
        ASSERT_TRUE(written.has_value()) << name << ": " << option << " writes nothing";
        ASSERT_NE(row.value_name(*written), nullptr) << name << ": " << option;
        EXPECT_EQ(std::string(row.value_name(*written)), option) << name << ": the value an option writes has its name";
        EXPECT_TRUE(plan_value_write(IoDevice{}, row, static_cast<float>(*written)).refusal == ValueWriteRefusal::NONE)
            << name << ": " << option << " is a value the write row takes";
      }
      EXPECT_FALSE(row.value_for_name("no such option").has_value()) << name;
    } else {
      ADD_FAILURE() << name << ": the kinds are number and select, not " << kind.front();
    }
  }
  EXPECT_EQ(numbers, 10u) << "a towel dryer's two durations and its forecast's two temperatures, and an Atlantic "
                             "boiler's five targets and the length of its override";
  EXPECT_EQ(selects, 4u) << "the icon of a towel dryer's weather display, the heating and hot-water modes of an "
                            "Atlantic boiler and the operating range of a heat-pump water heater";
}

TEST(DeviceFeaturesSync, TheFiveMinuteFloorOfADataObjectReadIsTheSameInBothLanguages) {
  std::ifstream in("components/home_io_control/hub_names.py");
  ASSERT_TRUE(in.good());
  std::optional<unsigned long> python_ms;
  for (std::string line; std::getline(in, line);) {
    const std::string head = "MIN_DEVICE_READING_INTERVAL_MS = ";
    if (line.rfind(head, 0) == 0)
      python_ms = std::stoul(line.substr(head.size()));
  }
  ASSERT_TRUE(python_ms.has_value()) << "MIN_DEVICE_READING_INTERVAL_MS not found in hub_names.py";
  EXPECT_EQ(*python_ms, DEVICE_READING_MIN_INTERVAL_MS);
  EXPECT_EQ(DEVICE_READING_MIN_INTERVAL_MS, 5U * 60U * 1000U) << "five minutes";
}

TEST(DeviceFeaturesSync, TheClockCapabilityIsOnTheThreeRegisterHeaterKindsAndNoOtherKindInBothLanguages) {
  const auto table = test::parse_python_name_set_dict(TABLES, "DEVICE_FEATURES");
  const std::set<std::string> with_clock = {"electrical_heater/1", "electrical_heater/1/towel_dryer",
                                            "electrical_heater/1/heater_with_light"};
  for (const auto &[key, names] : table)
    EXPECT_EQ(names.count("HEATER_CLOCK") == 1, with_clock.count(key) == 1) << key;

  EXPECT_TRUE(
      has_feature(device_features(DeviceType::ELECTRICAL_HEATER, 1, DeviceModel::NONE), device_feature::HEATER_CLOCK))
      << "a radiator";
  EXPECT_TRUE(has_feature(device_features(DeviceType::ELECTRICAL_HEATER, 1, DeviceModel::TOWEL_DRYER),
                          device_feature::HEATER_CLOCK));
  EXPECT_TRUE(has_feature(device_features(DeviceType::ELECTRICAL_HEATER, 1, DeviceModel::HEATER_WITH_LIGHT),
                          device_feature::HEATER_CLOCK));
  EXPECT_FALSE(
      has_feature(device_features(DeviceType::ELECTRICAL_HEATER, 0, DeviceModel::NONE), device_feature::HEATER_CLOCK))
      << "a plain heater";
  EXPECT_FALSE(
      has_feature(device_features(DeviceType::DOMESTIC_HOT_WATER, 0, DeviceModel::NONE), device_feature::HEATER_CLOCK))
      << "a water heater";
}

// The codegen writes a reading inside `zones:` when the mirror calls it zoned and refuses it in a further zone when the
// mirror has no distance; were the table to differ, a key would build an entity the hub never reads.
TEST(DeviceFeaturesSync, AReadingsZonesAreMirrored) {
  const auto python = test::parse_python_ordered_dict(TABLES, "DEVICE_READINGS");
  const std::map<std::string, std::string> by_name(python.begin(), python.end());
  for (const DeviceReadingRow &row : device_readings()) {
    const std::string name = upper(row.name);
    ASSERT_TRUE(by_name.count(name)) << name;
    const std::string &entry = by_name.at(name);
    EXPECT_EQ(field_text(entry, "zoned"), row.scope == ReadingScope::ZONE ? "True" : "") << name;
    const auto *source = std::get_if<DataObjectSource>(&row.source);
    const uint16_t distance = source != nullptr ? source->zone_distance : 0;
    EXPECT_EQ(field_text(entry, "zone_distance"), distance != 0 ? std::to_string(distance) : "") << name;
    // A write reaches the same zones its read side does.
    if (row.write) {
      if (const auto *target = std::get_if<TransferEntryWrite>(&row.write->target)) {
        EXPECT_EQ(target->zone_distance, distance) << name;
      }
    }
    if (distance != 0) {
      EXPECT_EQ(row.scope, ReadingScope::ZONE) << name;
    }
  }
}

TEST(DeviceFeaturesSync, TheZoneLimitsOfTheKindsAreMirrored) {
  const std::map<std::string, uint8_t> python = test::parse_python_uint8_dict(TABLES, "ZONE_LIMITS");
  std::map<std::string, uint8_t> table;
  test::for_each_table_row([&table](const DeviceTypeInfo &row) {
    if (row.max_zone == 0)
      return;
    std::string kind = yaml_device_type_name(row.type);
    if (row.subtype != 0)
      kind += "/" + std::to_string(row.subtype);
    table[kind] = row.max_zone;
  });
  EXPECT_EQ(python, table);
}
