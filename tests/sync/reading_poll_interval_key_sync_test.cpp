/// @file reading_poll_interval_key_sync_test.cpp
/// @brief Guards the YAML key that the hub names when it stops a refused reading poll against the codegen mirror.
///
/// The warning of `DeviceReadingPoller::stop_refused_()` tells the user which key to remove from the cover. The key is
/// spelled in C++ (`reading_poll_interval_key()`); the schema that accepts it is the `opt_in_key` of the reading in
/// hub_validators.py `DEVICE_READINGS`. The test parses the mirror at runtime (see python_dict_parser.h), so a key
/// renamed on one side only fails here and not in front of a user.

#include "hub_internal.h"
#include "proto_device_readings.h"
#include "support/python_dict_parser.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <cctype>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

using namespace esphome::home_io_control;

namespace {

constexpr const char *VALIDATORS = "components/home_io_control/hub_validators.py";
constexpr const char *POLL_KEY_SUFFIX = "_poll_interval";

/// The quoted value of the `opt_in_key` field of a mirror entry; empty when the entry has none.
std::string opt_in_key_of(const std::string &entry) {
  const std::string head = "\"opt_in_key\": \"";
  const auto start = entry.find(head);
  if (start == std::string::npos)
    return "";
  const auto value_start = start + head.size();
  return entry.substr(value_start, entry.find('"', value_start) - value_start);
}

std::string upper(std::string text) {
  std::transform(text.begin(), text.end(), text.begin(), [](unsigned char c) { return std::toupper(c); });
  return text;
}

}  // namespace

TEST(ReadingPollIntervalKeySync, EveryFrameReadReadingNamesTheKeyItsMirrorEntryDeclares) {
  const auto python = test::parse_python_ordered_dict(VALIDATORS, "DEVICE_READINGS");
  ASSERT_FALSE(python.empty()) << "DEVICE_READINGS not parsed from hub_validators.py";
  const std::map<std::string, std::string> by_name(python.begin(), python.end());

  size_t scheduled = 0;
  for (const DeviceReadingRow &row : device_readings()) {
    if (!std::holds_alternative<EventSource>(row.source) && !std::holds_alternative<LimitationSource>(row.source))
      continue;
    scheduled++;
    const std::string name = upper(row.name);
    ASSERT_TRUE(by_name.count(name)) << name << " is missing from DEVICE_READINGS";
    EXPECT_EQ(detail::reading_poll_interval_key(row), opt_in_key_of(by_name.at(name)))
        << name << ": the warning names a key the YAML schema does not accept";
  }
  EXPECT_GT(scheduled, 0u);
}

TEST(ReadingPollIntervalKeySync, EveryPollIntervalKeyOfTheMirrorBelongsToAFrameReadReading) {
  const auto python = test::parse_python_ordered_dict(VALIDATORS, "DEVICE_READINGS");
  std::set<std::string> cpp_keys;
  for (const DeviceReadingRow &row : device_readings()) {
    if (std::holds_alternative<EventSource>(row.source) || std::holds_alternative<LimitationSource>(row.source))
      cpp_keys.insert(detail::reading_poll_interval_key(row));
  }
  for (const auto &[name, entry] : python) {
    const std::string key = opt_in_key_of(entry);
    if (!std::string_view(key).ends_with(POLL_KEY_SUFFIX))
      continue;
    EXPECT_TRUE(cpp_keys.count(key)) << name << " declares " << key << ", which the hub never names";
  }
}
