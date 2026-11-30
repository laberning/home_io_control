/// @file management_actions_sync_test.cpp
/// @brief Verifies that the Python mirrors of the management action table (hub_validators.py `MANAGEMENT_ACTIONS`) and
///        of the hub's triggers (`HUB_EVENTS`) agree with the C++ tables (ManagementActions::actions(),
///        HUB_TRIGGER_ROWS), that every action has its section in docs/configuration/actions.md and, unless it is a
///        probe action, its block in the example wiring file, and that the actions page and the MQTT page state no
///        count of actions.
///
/// The C++ tables are authoritative; the test parses hub_validators.py at runtime, like the other sync tests (see
/// device_features_sync_test.cpp and python_dict_parser.h). Adding an action in one place only fails here.

#include "automation.h"
#include "management_actions.h"

#include "support/python_dict_parser.h"

#include "management_test_fixture.h"

#include <gtest/gtest.h>

#include <fstream>
#include <algorithm>
#include <cctype>
#include <set>
#include <sstream>
#include <string>
#include <vector>

using namespace esphome::home_io_control;

namespace {

constexpr const char *VALIDATORS = "components/home_io_control/hub_validators.py";
constexpr const char *ACTIONS_PAGE = "docs/configuration/actions.md";
constexpr const char *MQTT_PAGE = "docs/mqtt.md";
constexpr const char *EXAMPLE_FILE = "config/examples/mqtt-actions.yaml";

/// The whole text of a file; a failure naming the path when it cannot be opened.
std::string read_file(const char *path) {
  std::ifstream file(path);
  EXPECT_TRUE(file.is_open()) << "Cannot open " << path << " -- run tests from the project root.";
  std::ostringstream text;
  text << file.rdbuf();
  return text.str();
}

/// The Python name of an event kind (the first element of its HUB_EVENTS value).
std::string kind_name(HubEventKind kind) {
  switch (kind) {
    case HubEventKind::ACTION_RESULT:
      return "ACTION_RESULT";
    case HubEventKind::SENDER_EVENT:
      return "SENDER_EVENT";
  }
  return "";
}

/// The first phrase of `text` that counts actions ("eleven actions", "13 hub-level actions"), or an empty string.
/// A word scan rather than std::regex, whose GCC 15 implementation does not build warning-free under the ASan flags.
std::string first_count_of_actions(const std::string &text) {
  static const std::set<std::string> numbers{"one",   "two",  "three", "four",   "five",   "six",      "seven",
                                             "eight", "nine", "ten",   "eleven", "twelve", "thirteen", "fourteen"};
  static const std::set<std::string> qualifiers{"more", "hub-level", "management", "everyday"};
  std::vector<std::string> words;
  std::string word;
  for (const char c : text + " ") {
    if (std::isalnum(static_cast<unsigned char>(c)) != 0 || c == '-') {
      word += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    } else if (!word.empty()) {
      words.push_back(word);
      word.clear();
    }
  }
  const auto is_number = [](const std::string &w) {
    return numbers.contains(w) ||
           std::ranges::all_of(w, [](char c) { return std::isdigit(static_cast<unsigned char>(c)) != 0; });
  };
  for (size_t i = 0; i + 1 < words.size(); i++) {
    if (!is_number(words[i]))
      continue;
    size_t next = i + 1;
    if (qualifiers.contains(words[next]) && next + 1 < words.size())
      next++;
    if (words[next] == "actions")
      return words[i] + " ... " + words[next];
  }
  return "";
}

}  // namespace

TEST(ManagementActionsSync, ThePythonMirrorListsEveryActionOfTheTableInOrderWithItsArgumentsAndProbeFlag) {
  management_test::TestableManagementComponent component;
  const auto python = test::parse_python_ordered_dict(VALIDATORS, "MANAGEMENT_ACTIONS");
  ASSERT_FALSE(python.empty()) << "MANAGEMENT_ACTIONS not parsed from hub_validators.py";

  const auto &rows = component.management_actions_.actions();
  ASSERT_EQ(python.size(), rows.size()) << "an action is in one table only";
  for (size_t i = 0; i < rows.size(); i++) {
    SCOPED_TRACE(rows[i].name);
    EXPECT_EQ(python[i].first, rows[i].name) << "the mirror lists the actions in table order";
    const std::vector<std::string> arguments(rows[i].arg_names.begin(), rows[i].arg_names.end());
    EXPECT_EQ(test::quoted_strings_of(python[i].second), arguments);
    EXPECT_EQ(python[i].second.find("True") != std::string::npos, rows[i].probe_only);
  }
}

TEST(ManagementActionsSync, ThePythonMirrorListsEveryTriggerOfTheTableWithItsKindAndVariables) {
  const auto python = test::parse_python_ordered_dict(VALIDATORS, "HUB_EVENTS");
  ASSERT_FALSE(python.empty()) << "HUB_EVENTS not parsed from hub_validators.py";

  ASSERT_EQ(python.size(), HUB_TRIGGER_ROWS.size());
  for (size_t i = 0; i < HUB_TRIGGER_ROWS.size(); i++) {
    const HubTriggerRow &row = HUB_TRIGGER_ROWS[i];
    SCOPED_TRACE(row.yaml_key);
    EXPECT_EQ(python[i].first, row.yaml_key);
    std::vector<std::string> expected{kind_name(row.kind)};
    for (const char *variable : row.variable_fields)
      expected.emplace_back(variable);
    EXPECT_EQ(test::quoted_strings_of(python[i].second), expected);
  }
}

TEST(ManagementActionsSync, EveryActionHasASectionInTheActionsPage) {
  management_test::TestableManagementComponent component;
  const std::string page = read_file(ACTIONS_PAGE);
  for (const auto &row : component.management_actions_.actions()) {
    // The heading may carry words after the name: the heading of scan_paired_devices does, because the id doxygen
    // makes from "## `scan_paired_devices`" is the label of the Scan Paired Devices page.
    const std::string heading = std::string("\n## `") + row.name + "`";
    const size_t at = page.find(heading);
    EXPECT_TRUE(at != std::string::npos && (page[at + heading.size()] == '\n' || page[at + heading.size()] == ' '))
        << ACTIONS_PAGE << " has no section \"## `" << row.name << "`\"";
  }
}

TEST(ManagementActionsSync, TheActionsPageAndTheMqttPageStateNoCountOfActions) {
  for (const char *path : {ACTIONS_PAGE, MQTT_PAGE}) {
    const std::string found = first_count_of_actions(read_file(path));
    EXPECT_TRUE(found.empty()) << path << " states a count of actions: " << found;
  }
}

TEST(ManagementActionsSync, EveryActionThatIsNotAProbeHasItsBlockInTheExampleWiringFile) {
  management_test::TestableManagementComponent component;
  const std::string example = read_file(EXAMPLE_FILE);
  for (const auto &row : component.management_actions_.actions()) {
    if (row.probe_only)
      continue;
    EXPECT_NE(example.find(std::string("- home_io_control.") + row.name + ":"), std::string::npos)
        << EXAMPLE_FILE << " has no block for " << row.name;
  }
}

TEST(ManagementActionsSync, TheExampleWiringFileConnectsBothTriggers) {
  const std::string example = read_file(EXAMPLE_FILE);
  for (const HubTriggerRow &row : HUB_TRIGGER_ROWS)
    EXPECT_NE(example.find(std::string("  ") + row.yaml_key + ":"), std::string::npos)
        << EXAMPLE_FILE << " does not use " << row.yaml_key;
}
