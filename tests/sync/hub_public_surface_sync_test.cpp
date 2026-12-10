/// @file hub_public_surface_sync_test.cpp
/// @brief Every public member of IOHomeControlComponent (hub_core.h) is classified by what it may do, and a public
///        member that is not in the table below fails the test (ADR 0143).
///
/// Access control keeps the named direct operations out of the public part (hub_public_surface_test.cpp), but it does
/// not notice a new public method that runs an exchange. The table is the one place where a public method is
/// classified: adding one means deciding which of the kinds it is, and a method that runs radio work at once has no
/// kind to be filed under except behind the busy question (BUSY_GATED) or as bench tooling.
///
/// The header is read the way the other sync tests read their sources (see management_actions_sync_test.cpp): the
/// class body is walked by bracket depth, comments and preprocessor lines are dropped, and the member names of the
/// public sections are compared with the table. Both directions fail with the name.

#include <gtest/gtest.h>

#include <cctype>
#include <fstream>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <vector>

namespace {

constexpr const char *HUB_HEADER = "components/home_io_control/hub_core.h";
constexpr const char *HUB_CLASS = "IOHomeControlComponent";

/// What a public member may do. Anything that sends a frame at once is BUSY_GATED or BENCH; everything else
/// reaches the radio only through the operation queue.
enum class Kind {
  LIFECYCLE,   ///< ESPHome component, SPI access and frame-observer interface; loop() drains the operation queue.
  CONFIGURE,   ///< Set up from the YAML configuration, or subscribe a callback or listener; no radio work.
  READ,        ///< Reads what the hub holds; no radio work.
  STATE,       ///< Changes what the hub holds (optimistic state, arming, a recorded event); no radio work.
  QUEUE,       ///< Queues a command or a read for loop(); returns at once.
  BUSY_GATED,  ///< Starts radio work at once, behind the question "is radio work running" (ADR 0141).
  BENCH,       ///< Bench tooling for a hub whose loop is suspended; not a device command.
};

/// Every public member by name. A name with several overloads is listed once.
const std::map<std::string, Kind> PUBLIC_MEMBERS = {
    // --- Lifecycle and framework interfaces ---
    {"IOHomeControlComponent", Kind::LIFECYCLE},
    {"setup", Kind::LIFECYCLE},
    {"loop", Kind::LIFECYCLE},
    {"dump_config", Kind::LIFECYCLE},
    {"get_setup_priority", Kind::LIFECYCLE},
    {"on_overheard_frame", Kind::LIFECYCLE},
    {"on_radio_state_changed", Kind::LIFECYCLE},
    {"spi_enable", Kind::LIFECYCLE},
    {"spi_disable", Kind::LIFECYCLE},
    {"spi_transfer", Kind::LIFECYCLE},
    {"spi_write", Kind::LIFECYCLE},
    {"spi_read", Kind::LIFECYCLE},
    // --- Set up from the configuration, or subscribe ---
    {"set_rst_pin", Kind::CONFIGURE},
    {"set_dio0_pin", Kind::CONFIGURE},
    {"set_dio4_pin", Kind::CONFIGURE},
    {"set_dio1_pin", Kind::CONFIGURE},
    {"set_busy_pin", Kind::CONFIGURE},
    {"set_fem_en_pin", Kind::CONFIGURE},
    {"set_vfem_pin", Kind::CONFIGURE},
    {"set_fem_pa_pin", Kind::CONFIGURE},
    {"set_fem_profile", Kind::CONFIGURE},
    {"set_node_id", Kind::CONFIGURE},
    {"set_system_key", Kind::CONFIGURE},
    {"set_tx_power", Kind::CONFIGURE},
    {"set_pa_pin", Kind::CONFIGURE},
    {"set_uart_parent", Kind::CONFIGURE},
    {"set_time_source", Kind::CONFIGURE},
    {"set_tx_power_dbm", Kind::CONFIGURE},
    {"set_bridle_trace", Kind::CONFIGURE},
    {"set_bridle_band", Kind::CONFIGURE},
    {"set_radio_type", Kind::CONFIGURE},
    {"set_tcxo_voltage", Kind::CONFIGURE},
    {"set_tuning_config", Kind::CONFIGURE},
    {"update_tuning_number", Kind::CONFIGURE},
    {"update_tuning_select", Kind::CONFIGURE},
    {"set_diagnostic_probes_enabled", Kind::CONFIGURE},
    {"add_linked_remote", Kind::CONFIGURE},
    {"add_oneway_driven_device", Kind::CONFIGURE},
    {"add_linked_remote_class", Kind::CONFIGURE},
    {"add_exposed_sender", Kind::CONFIGURE},
    {"add_oneway_controller", Kind::CONFIGURE},
    {"add_oneway_command_report_callback", Kind::CONFIGURE},
    {"add_oneway_press_callback", Kind::CONFIGURE},
    {"set_pairing_result_callback", Kind::CONFIGURE},
    {"set_device_event_callback", Kind::CONFIGURE},
    {"add_radio_state_callback", Kind::CONFIGURE},
    {"set_key_extraction_armed_callback", Kind::CONFIGURE},
    {"set_oneway_key_adoption_armed_callback", Kind::CONFIGURE},
    {"add_device", Kind::CONFIGURE},
    {"register_device_callback", Kind::CONFIGURE},
    {"set_device_travel_speed", Kind::CONFIGURE},
    {"set_device_status_poll_interval", Kind::CONFIGURE},
    {"set_device_status_refresh_interval", Kind::CONFIGURE},
    {"set_device_reading_poll_interval", Kind::CONFIGURE},
    {"set_device_temperature_range", Kind::CONFIGURE},
    {"set_run_length", Kind::CONFIGURE},
    {"enable_device_reading", Kind::CONFIGURE},
    {"enable_clock_sync", Kind::CONFIGURE},
    {"add_heater_write_report_callback", Kind::CONFIGURE},
    {"add_event_listener", Kind::CONFIGURE},
    // --- Read what the hub holds ---
    {"get_tuning_number_value", Kind::READ},
    {"get_tuning_select_value", Kind::READ},
    {"describe_last_commander", Kind::READ},
    {"oneway_controllers", Kind::READ},
    {"oneway_identity_inverted", Kind::READ},
    {"pairing_telemetry", Kind::READ},
    {"pairing_result_text", Kind::READ},
    {"device_event_count", Kind::READ},
    {"last_device_event", Kind::READ},
    {"bridge_firmware_status", Kind::READ},
    {"transfer_open_to", Kind::READ},
    {"oneway_key_adoption_armed", Kind::READ},
    {"diagnostic_probes_enabled", Kind::READ},
    {"radio_work_running", Kind::READ},
    {"radio_stopped_responding", Kind::READ},
    {"get_device", Kind::READ},
    {"water_heater_target_range", Kind::READ},
    {"water_heater_target_step", Kind::READ},
    {"water_heater_mode_name", Kind::READ},
    // --- Change what the hub holds, no radio work ---
    {"apply_optimistic_target", Kind::STATE},
    {"apply_optimistic_stop", Kind::STATE},
    {"apply_optimistic_tilt", Kind::STATE},
    {"record_probe_reply_event", Kind::STATE},
    {"set_key_extraction_armed", Kind::STATE},
    {"set_oneway_key_adoption_armed", Kind::STATE},
    {"set_bootloader_rewrite_allowed", Kind::STATE},
    // --- Queue ---
    {"queue_set_device_position", Kind::QUEUE},
    {"queue_device_command", Kind::QUEUE},
    {"queue_set_device_position_automatic", Kind::QUEUE},
    {"queue_set_favorite_position", Kind::QUEUE},
    {"queue_clear_favorite_position", Kind::QUEUE},
    {"queue_set_device_tilt", Kind::QUEUE},
    {"queue_set_device_position_and_tilt", Kind::QUEUE},
    {"queue_request_device_status", Kind::QUEUE},
    {"queue_request_device_reading", Kind::QUEUE},
    {"queue_request_device_name", Kind::QUEUE},
    {"queue_discover_and_pair", Kind::QUEUE},
    {"queue_set_light_position", Kind::QUEUE},
    {"queue_set_light_state", Kind::QUEUE},
    {"queue_set_fan_position", Kind::QUEUE},
    {"queue_set_switch_state", Kind::QUEUE},
    {"queue_set_lock_state", Kind::QUEUE},
    {"queue_heater_write", Kind::QUEUE},
    {"send_oneway_command", Kind::QUEUE},
    {"send_oneway_position", Kind::QUEUE},
    {"send_oneway_action", Kind::QUEUE},
    {"send_oneway_enroll", Kind::QUEUE},
    {"send_oneway_unenroll", Kind::QUEUE},
    // --- Start radio work at once, behind the busy question ---
    {"run_management_action", Kind::BUSY_GATED},
    {"trigger_scan_paired_devices", Kind::BUSY_GATED},
    {"trigger_lr1121_firmware_update", Kind::BUSY_GATED},
    {"trigger_bridge_firmware_update", Kind::BUSY_GATED},
    // --- Bench tooling ---
    {"set_radio_test_mode", Kind::BENCH},
    {"get_radio", Kind::BENCH},
};

/// The text of @p path; a failure naming the path when it cannot be opened.
std::string read_file(const char *path) {
  std::ifstream file(path);
  EXPECT_TRUE(file.is_open()) << "Cannot open " << path << " -- run tests from the project root.";
  std::ostringstream text;
  text << file.rdbuf();
  return text.str();
}

/// @p source without comments, string and character literals (kept as empty quotes) and preprocessor lines. Both
/// branches of an `#ifdef` stay, so a conditional method counts as public.
std::string strip_to_code(const std::string &source) {
  std::string out;
  bool line_start = true;
  for (size_t i = 0; i < source.size();) {
    const char c = source[i];
    if (line_start && c == '#') {  // a preprocessor line, with its continuations
      while (i < source.size() && source[i] != '\n') {
        i += (source[i] == '\\' && i + 1 < source.size()) ? 2 : 1;
      }
      continue;
    }
    if (c == '/' && i + 1 < source.size() && source[i + 1] == '/') {
      while (i < source.size() && source[i] != '\n')
        i++;
      continue;
    }
    if (c == '/' && i + 1 < source.size() && source[i + 1] == '*') {
      const size_t end = source.find("*/", i + 2);
      i = end == std::string::npos ? source.size() : end + 2;
      continue;
    }
    const bool digit_separator = c == '\'' && i > 0 && std::isalnum(static_cast<unsigned char>(source[i - 1])) != 0;
    if ((c == '"' || c == '\'') && !digit_separator) {
      i++;
      while (i < source.size() && source[i] != c)
        i += source[i] == '\\' ? 2 : 1;
      i++;
      out += std::string(2, c);
      line_start = false;
      continue;
    }
    if (c == '\n')
      line_start = true;
    else if (!std::isspace(static_cast<unsigned char>(c)))
      line_start = false;
    out += c;
    i++;
  }
  return out;
}

/// Whether @p current, the text before a `:`, is exactly an access label; if so, sets @p access to it and clears
/// @p current. A `:` anywhere else (a constructor's initialiser list, a bit field, a base class) is not a label.
bool take_access_label(std::string &current, std::string &access) {
  const size_t begin = current.find_first_not_of(" \t\r\n");
  if (begin == std::string::npos)
    return false;
  const size_t end = current.find_last_not_of(" \t\r\n");
  const std::string label = current.substr(begin, end - begin + 1);
  if (label != "public" && label != "protected" && label != "private")
    return false;
  access = label;
  current.clear();
  return true;
}

/// A declaration of the class body at depth one, with the access it was declared under.
struct Declaration {
  std::string access;
  std::string text;  ///< Bodies and brace initialisers are replaced by `{}`.
};

/// The declarations at depth one of class @p class_name in @p source, in order.
std::vector<Declaration> class_declarations(const std::string &source, const std::string &class_name) {
  const std::string code = strip_to_code(source);
  const size_t head = code.find("class " + class_name);
  EXPECT_NE(head, std::string::npos) << "class " << class_name << " not found";
  if (head == std::string::npos)
    return {};
  size_t pos = code.find('{', head);
  if (pos == std::string::npos)
    return {};
  pos++;

  std::vector<Declaration> found;
  std::string access = "private";
  std::string current;
  int nesting = 0;  // inside ( or [ of the current declaration
  while (pos < code.size()) {
    const char c = code[pos];
    if (nesting == 0 && c == '}')
      break;  // the end of the class
    if (c == '(' || c == '[') {
      nesting++;
    } else if (c == ')' || c == ']') {
      nesting--;
    } else if (c == '{') {
      // A body, a nested type or a brace initialiser: skip to the matching brace.
      int depth = 0;
      size_t end = pos;
      do {
        depth += code[end] == '{' ? 1 : code[end] == '}' ? -1 : 0;
        end++;
      } while (depth > 0 && end < code.size());
      current += "{}";
      pos = end;
      size_t next = pos;
      while (next < code.size() && std::isspace(static_cast<unsigned char>(code[next])))
        next++;
      if (nesting == 0 && (next >= code.size() || code[next] != ';')) {  // a function body ends the declaration
        found.push_back({access, current});
        current.clear();
      }
      continue;
    }
    if (nesting == 0 && c == ';') {
      found.push_back({access, current});
      current.clear();
      pos++;
      continue;
    }
    if (nesting == 0 && c == ':' && code[pos + 1] != ':' && take_access_label(current, access)) {
      pos++;
      continue;
    }
    current += c;
    pos++;
  }
  return found;
}

/// The name a member declaration introduces, or an empty string for a declaration that names no member: a type, an
/// alias, a `friend` or a `static_assert`. A function is named by the identifier before its first parenthesis outside
/// template brackets; a data member by the last identifier before its initialiser.
std::string member_name(const std::string &declaration) {
  std::string text = declaration;
  // Drop a leading template<...> and attributes.
  auto drop_leading = [&text](const std::string &open, char close_char) {
    size_t start = text.find_first_not_of(" \t\r\n");
    if (start == std::string::npos || text.compare(start, open.size(), open) != 0)
      return;
    int depth = 0;
    size_t i = start;
    for (; i < text.size(); i++) {
      if (text[i] == open.back())
        depth++;
      else if (text[i] == close_char && --depth == 0)
        break;
    }
    text.erase(0, i + 1);
  };
  drop_leading("template<", '>');
  while (text.find_first_not_of(" \t\r\n") != std::string::npos &&
         text.compare(text.find_first_not_of(" \t\r\n"), 2, "[[") == 0) {
    const size_t close = text.find("]]");
    text.erase(0, close == std::string::npos ? text.size() : close + 2);
  }

  const size_t first = text.find_first_not_of(" \t\r\n");
  if (first == std::string::npos)
    return "";
  for (const char *skipped : {"using ", "enum ", "struct ", "class ", "friend ", "typedef ", "static_assert"}) {
    if (text.compare(first, std::string(skipped).size(), skipped) == 0)
      return "";
  }

  int angle = 0;
  size_t name_end = std::string::npos;
  for (size_t i = first; i < text.size(); i++) {
    const char c = text[i];
    if (c == '<')
      angle++;
    else if (c == '>' && !(i > 0 && text[i - 1] == '-'))
      angle--;
    else if (angle == 0 && (c == '(' || c == '=' || c == '{')) {
      name_end = i;
      break;
    }
  }
  if (name_end == std::string::npos)
    name_end = text.size();
  size_t end = name_end;
  // An array member's bounds follow its name: step back over each `[...]` group.
  while (true) {
    while (end > first && std::isspace(static_cast<unsigned char>(text[end - 1])))
      end--;
    if (end <= first || text[end - 1] != ']')
      break;
    const size_t open = text.rfind('[', end - 1);
    if (open == std::string::npos || open < first)
      break;
    end = open;
  }
  size_t begin = end;
  while (begin > first && (std::isalnum(static_cast<unsigned char>(text[begin - 1])) != 0 || text[begin - 1] == '_'))
    begin--;
  return text.substr(begin, end - begin);
}

/// The names of the public members in @p source's class @p class_name.
std::set<std::string> public_member_names(const std::string &source, const std::string &class_name) {
  std::set<std::string> names;
  for (const Declaration &declaration : class_declarations(source, class_name)) {
    if (declaration.access != "public")
      continue;
    const std::string name = member_name(declaration.text);
    if (!name.empty())
      names.insert(name);
  }
  return names;
}

/// The table's names.
std::set<std::string> table_names() {
  std::set<std::string> names;
  for (const auto &entry : PUBLIC_MEMBERS)
    names.insert(entry.first);
  return names;
}

}  // namespace

TEST(HubPublicSurfaceSync, EveryPublicMemberOfTheHubIsClassifiedAndEveryClassifiedMemberIsPublic) {
  const std::set<std::string> in_header = public_member_names(read_file(HUB_HEADER), HUB_CLASS);
  ASSERT_GT(in_header.size(), 50U) << "the parser found suspiciously few public members in " << HUB_HEADER;
  const std::set<std::string> in_table = table_names();

  for (const std::string &name : in_header) {
    EXPECT_TRUE(in_table.contains(name)) << "public member `" << name << "` of " << HUB_CLASS
                                         << " is not classified: add it to PUBLIC_MEMBERS with what it may do, or "
                                            "make it non-public (a method that runs an exchange at once must not be "
                                            "public)";
  }
  for (const std::string &name : in_table) {
    EXPECT_TRUE(in_header.contains(name)) << "PUBLIC_MEMBERS lists `" << name << "`, which is not a public member of "
                                          << HUB_CLASS << " any more: remove the row";
  }
}

TEST(HubPublicSurfaceSync, TheDirectOperationsAreNotAmongThePublicMembers) {
  const std::set<std::string> in_header = public_member_names(read_file(HUB_HEADER), HUB_CLASS);
  for (const char *direct : {"set_device_position_",   "set_device_position_automatic_",
                             "set_favorite_position_", "clear_favorite_position_",
                             "set_device_tilt_",       "set_device_position_and_tilt_",
                             "set_light_position_",    "set_fan_position_",
                             "set_switch_state_",      "set_lock_state_",
                             "request_device_status_", "request_device_reading_",
                             "request_device_name_",   "discover_and_pair_",
                             "pair_declared_device_",  "pull_key_from_",
                             "exchange_recorded_",     "oneway_transmitter_",
                             "send_heating_command",   "read_heating_register",
                             "read_priority_lock_"}) {
    EXPECT_FALSE(in_header.contains(direct)) << "`" << direct << "` is public again";
  }
}

TEST(HubPublicSurfaceSync, ABenchToolIsClassifiedAsSuchAndNothingElseIs) {
  std::set<std::string> bench;
  for (const auto &entry : PUBLIC_MEMBERS) {
    if (entry.second == Kind::BENCH)
      bench.insert(entry.first);
  }
  EXPECT_EQ(bench, (std::set<std::string>{"get_radio", "set_radio_test_mode"}));
}

// === The reader itself ===

TEST(HubPublicSurfaceSync, TheReaderFindsAnUnlistedPublicMethodAndSkipsWhatIsNotPublic) {
  const std::string source = R"(
// public: not a section
class Sample : public Base {
 public:
  Sample() : a_(f([] { return 1; })), b_{2} {}
  /// A documented method.
  [[nodiscard]] bool listed_getter() const { return a_; }
  bool extra_direct_operation(const std::string &id, uint8_t position);
  template<typename F> auto templated(F &&f) { return f(); }
  using Alias = int;
  enum class Mode : uint8_t { A, B };
  std::function<void()> callback_{};
  uint8_t table_[4][2];
#ifdef FEATURE
  void conditional() override;
#endif
 protected:
  bool protected_direct_operation(const std::string &id);
 private:
  int a_{0};
 public:
  void after_private();
};
)";
  EXPECT_EQ(public_member_names(source, "Sample"),
            (std::set<std::string>{"Sample", "listed_getter", "extra_direct_operation", "templated", "callback_",
                                   "table_", "conditional", "after_private"}));
}
