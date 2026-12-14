/// @file device_yaml_identity_test.cpp
/// @brief Tests for the parts of a suggested YAML block that the identity step fills (ADR 0167): the suggested model
///        and its options, and the device's name written as a quoted scalar.

#include "device_features.h"
#include "device_optional_keys.h"
#include "device_types.h"
#include "device_yaml_snippet.h"
#include "proto_device_kinds.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <string>
#include <vector>

using namespace esphome::home_io_control;

namespace {

constexpr auto AWNING = DeviceType::VERTICAL_EXTERIOR_AWNING;

std::vector<std::string> block_of(DeviceYamlSource source, YamlDetail detail) {
  std::vector<std::string> lines;
  emit_device_yaml(source, detail, [&lines](const std::string &line) { lines.push_back(line); });
  return lines;
}

DeviceYamlSource awning(DeviceModel model = DeviceModel::NONE, const std::string &name = std::string()) {
  DeviceYamlSource source{AWNING, 0, "24635F", true, true, {}};
  source.model = model;
  source.name = name;
  return source;
}

bool has_line(const std::vector<std::string> &lines, const std::string &line) {
  return std::find(lines.begin(), lines.end(), line) != lines.end();
}

}  // namespace

// === A suggested model ===

TEST(YamlIdentity, ARecognisedModelIsAnActiveLineBelowTheSubtype) {
  const auto lines = block_of(awning(DeviceModel::RS100_SOLAR), YamlDetail::SHORT);
  const auto subtype = std::find(lines.begin(), lines.end(), "    io_subtype: 0");
  ASSERT_NE(subtype, lines.end());
  ASSERT_NE(subtype + 1, lines.end());
  EXPECT_EQ(*(subtype + 1), "    io_model: rs100_solar");
}

TEST(YamlIdentity, TheBlockOfARecognisedModelOffersTheOptionsOfThatModelAndNoOthers) {
  const auto lines = block_of(awning(DeviceModel::RS100_SOLAR), YamlDetail::FULL);
  EXPECT_TRUE(has_line(lines, "    # sun_level_poll_interval: 1h"));
  EXPECT_TRUE(has_line(lines, "    # battery_level_poll_interval: 1h"));
  EXPECT_TRUE(has_line(lines, "    # travel_speed: silent")) << "an option every awning has";
  for (const std::string &line : lines) {
    EXPECT_EQ(line.find("The hub cannot tell the model"), std::string::npos) << line;
    EXPECT_EQ(line.find("Only with"), std::string::npos) << "one variant needs no heading: " << line;
    EXPECT_EQ(line.find("# io_model:"), std::string::npos) << "the model is declared, not offered: " << line;
  }
}

// An awning motor the hub did not recognise: its model would unlock no option, so the block names neither the model nor
// the two readings.
TEST(YamlIdentity, TheBlockOfAnUnrecognisedAwningIsTheBlockOfAnAwningLineForLine) {
  const std::vector<std::string> active = {
      "  cover:",
      "  - platform: home_io_control",
      "    name: \"My Device\"",
      "    io_device_id: \"24635F\"",
      "    io_device_type: \"vertical_exterior_awning\"",
      "    io_subtype: 0",
      "    low_power: true",
      "    battery: true",
  };
  std::vector<std::string> full = active;
  full.insert(full.end(), {
                              "    # travel_speed: silent",
                              "    # status_refresh_interval: 1h",
                              "    # automation_lock: true",
                              "    # optimistic_state: false",
                          });
  EXPECT_EQ(block_of(awning(), YamlDetail::SHORT), active);
  EXPECT_EQ(block_of(awning(), YamlDetail::FULL), full);
}

TEST(YamlIdentity, AModelTheKindDoesNotOfferIsLeftOut) {
  DeviceYamlSource source{DeviceType::ROLLER_SHUTTER, 0, "24635F", true, false, {}};
  const auto plain = block_of(source, YamlDetail::FULL);
  source.model = DeviceModel::RS100_SOLAR;  // a model of the awning, not of a shutter
  EXPECT_EQ(block_of(source, YamlDetail::FULL), plain);
}

TEST(YamlIdentity, ASuggestedModelDoesNotTouchTheShapeOfABlockWithoutTypeMetadata) {
  DeviceYamlSource source{DeviceType::UNKNOWN, 0, "24635F", false, false, {}};
  const auto plain = block_of(source, YamlDetail::FULL);
  source.model = DeviceModel::RS100_SOLAR;
  EXPECT_EQ(block_of(source, YamlDetail::FULL), plain);
}

TEST(YamlIdentity, TheActiveLinesOfAModelAreTheOnesItsCapabilitiesGive) {
  // The towel dryer has no window companions; its block carries the active lines of its own model.
  DeviceYamlSource source{DeviceType::ELECTRICAL_HEATER, 1, "24635F", true, false, {}};
  source.model = DeviceModel::TOWEL_DRYER;
  const auto lines = block_of(source, YamlDetail::SHORT);
  EXPECT_TRUE(has_line(lines, "    io_model: towel_dryer"));
}

// === The name ===

TEST(YamlIdentity, TheNameOfTheDeviceIsTheNameOfTheEntry) {
  const auto lines = block_of(awning(DeviceModel::NONE, "Terrace awning"), YamlDetail::SHORT);
  EXPECT_TRUE(has_line(lines, "    name: \"Terrace awning\""));
  EXPECT_FALSE(has_line(lines, "    name: \"My Device\""));
}

TEST(YamlIdentity, TheNameOfADeviceThatWithheldItsTypeIsWrittenToo) {
  DeviceYamlSource source{DeviceType::UNKNOWN, 0, "24635F", false, false, {}};
  source.name = "Garage";
  EXPECT_TRUE(has_line(block_of(source, YamlDetail::SHORT), "    name: \"Garage\""));
}

TEST(YamlIdentity, QuotesAndBackslashesInANameAreEscaped) {
  EXPECT_EQ(yaml_double_quoted("say \"hi\""), "\"say \\\"hi\\\"\"");
  EXPECT_EQ(yaml_double_quoted("a\\b"), "\"a\\\\b\"");
  EXPECT_EQ(yaml_double_quoted("\\\""), "\"\\\\\\\"\"");
}

TEST(YamlIdentity, ALineBreakOrAnyOtherControlCharacterCannotStartANewLine) {
  const std::string quoted = yaml_double_quoted(std::string("a\nb\rc\td\0e\x7F", 10));
  EXPECT_EQ(quoted, "\"a\\x0Ab\\x0Dc\\x09d\\x00e\\x7F\"");
  EXPECT_EQ(quoted.find('\n'), std::string::npos);
}

TEST(YamlIdentity, CharactersOutsideAsciiAreWrittenAsEscapes) {
  EXPECT_EQ(yaml_double_quoted("Caf\xC3\xA9"), "\"Caf\\xE9\"");          // U+00E9
  EXPECT_EQ(yaml_double_quoted("\xE2\x82\xAC"), "\"\\u20AC\"");          // U+20AC
  EXPECT_EQ(yaml_double_quoted("\xF0\x9F\x8C\x9E"), "\"\\U0001F31E\"");  // U+1F31E
}

TEST(YamlIdentity, BytesThatAreNotUtf8BecomeTheReplacementCharacter) {
  EXPECT_EQ(yaml_double_quoted("a\x80z"), "\"a\\uFFFDz\"") << "a continuation byte with no lead";
  EXPECT_EQ(yaml_double_quoted("a\xC3"), "\"a\\uFFFD\"") << "a sequence cut short";
  EXPECT_EQ(yaml_double_quoted("\xC0\x80"), "\"\\uFFFD\"") << "an overlong form";
  EXPECT_EQ(yaml_double_quoted("\xED\xA0\x80"), "\"\\uFFFD\"") << "a surrogate";
  EXPECT_EQ(yaml_double_quoted("\xFF"), "\"\\uFFFD\"");
}

TEST(YamlIdentity, ADollarIsLeftOutSoEsphomeSubstitutesNothing) {
  EXPECT_EQ(yaml_double_quoted("${name}"), "\"{name}\"");
  const auto lines = block_of(awning(DeviceModel::NONE, "Shop $name ${1+1}"), YamlDetail::SHORT);
  const auto entry =
      std::find_if(lines.begin(), lines.end(), [](const std::string &l) { return l.rfind("    name: ", 0) == 0; });
  ASSERT_NE(entry, lines.end());
  EXPECT_EQ(entry->find('$'), std::string::npos) << *entry;
  EXPECT_EQ(*entry, "    name: \"Shop name {1+1}\"");
}

TEST(YamlIdentity, ATemplateBlockInANameLosesItsOpeningSoEsphomeRunsNothing) {
  EXPECT_EQ(yaml_double_quoted("<% x %>"), "\"< x %>\"");
  EXPECT_EQ(yaml_double_quoted("<%% x %>"), "\"< x %>\"");
  EXPECT_EQ(yaml_double_quoted("<$% x %>"), "\"< x %>\"") << "what is left out cannot hide the opening";
  EXPECT_EQ(yaml_double_quoted("50 % < 60"), "\"50 % < 60\"") << "elsewhere both stay";
}

TEST(YamlIdentity, ANameOfOnlyDollarsOrOnlySpacesFallsBackToMyDevice) {
  EXPECT_TRUE(has_line(block_of(awning(DeviceModel::NONE, "$$ ${}"), YamlDetail::SHORT), "    name: \" {}\""));
  EXPECT_TRUE(has_line(block_of(awning(DeviceModel::NONE, "$$$"), YamlDetail::SHORT), "    name: \"My Device\""));
  EXPECT_TRUE(has_line(block_of(awning(DeviceModel::NONE, "   "), YamlDetail::SHORT), "    name: \"My Device\""));
  EXPECT_TRUE(has_line(block_of(awning(DeviceModel::NONE, " $ \t"), YamlDetail::SHORT), "    name: \"My Device\""));
}

TEST(YamlIdentity, AnEmptyNameFallsBackToMyDevice) {
  EXPECT_TRUE(has_line(block_of(awning(DeviceModel::NONE, ""), YamlDetail::SHORT), "    name: \"My Device\""));
}

TEST(YamlIdentity, AHostileNameStaysOnOneLineOfPrintableAscii) {
  const std::string name = "x\"\n    io_device_id: \"000000\"\n  - platform: evil #\xE2\x80\xA8\xC3";
  const auto lines = block_of(awning(DeviceModel::NONE, name), YamlDetail::FULL);
  const std::string head = "    name: ";
  const auto entry =
      std::find_if(lines.begin(), lines.end(), [&](const std::string &l) { return l.rfind(head, 0) == 0; });
  ASSERT_NE(entry, lines.end());
  for (const char c : *entry)
    EXPECT_TRUE(c >= 0x20 && c < 0x7F) << "a character that is not printable ASCII";
  EXPECT_EQ(std::count_if(lines.begin(), lines.end(),
                          [](const std::string &l) { return l.rfind("    io_device_id:", 0) == 0; }),
            1)
      << "the name wrote no line of its own";
  EXPECT_FALSE(has_line(lines, "  - platform: evil #"));
}
