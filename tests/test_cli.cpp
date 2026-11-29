#include <initializer_list>
#include <string>
#include <vector>

#include "cli/json.hpp"
#include "cli/options.hpp"
#include "fake_snapshot.hpp"
#include "harness.hpp"

using namespace vt;

namespace {

Parsed parse(std::initializer_list<std::string> args, bool tty = true) {
  std::vector<std::string> store(args);
  std::vector<char*> argv;
  argv.reserve(store.size());
  for (auto& s : store) argv.push_back(s.data());
  return parse_args(static_cast<int>(argv.size()), argv.data(), tty);
}

}  // namespace

VT_TEST(bare_invocation_on_tty_is_info) {
  const auto parsed = parse({"vitals"});
  VT_CHECK(std::holds_alternative<InfoCmd>(parsed.command));
}

VT_TEST(bare_invocation_without_tty_is_usage_error) {
  const auto parsed = parse({"vitals"}, false);
  VT_CHECK(std::holds_alternative<ParseError>(parsed.command));
}

VT_TEST(unknown_subcommand_is_usage_error) {
  const auto parsed = parse({"vitals", "wat"});
  VT_CHECK(std::holds_alternative<ParseError>(parsed.command));
  VT_CHECK(std::get<ParseError>(parsed.command).message.find("unknown subcommand") !=
           std::string::npos);
}

VT_TEST(conflicting_formats_are_rejected) {
  const auto parsed = parse({"vitals", "info", "--json", "--plain"});
  VT_CHECK(std::holds_alternative<ParseError>(parsed.command));
  VT_CHECK(std::get<ParseError>(parsed.command).message.find("mutually exclusive") !=
           std::string::npos);
}

VT_TEST(unknown_section_lists_valid_sections) {
  const auto parsed = parse({"vitals", "info", "--only", "cpu,nope"});
  VT_CHECK(std::holds_alternative<ParseError>(parsed.command));
  const auto& message = std::get<ParseError>(parsed.command).message;
  VT_CHECK(message.find("valid sections") != std::string::npos);
  VT_CHECK(message.find("memory") != std::string::npos);
}

VT_TEST(only_deduplicates_and_keeps_order) {
  const auto parsed = parse({"vitals", "info", "--only", "cpu,memory,cpu"});
  const auto& info = std::get<InfoCmd>(parsed.command);
  VT_CHECK_EQ(info.sections.size(), std::size_t{2});
  VT_CHECK_EQ(info.sections[0], std::string{"cpu"});
  VT_CHECK_EQ(info.sections[1], std::string{"memory"});
}

VT_TEST(interval_bounds) {
  VT_CHECK(std::holds_alternative<ParseError>(parse({"vitals", "monitor", "--interval", "100ms"}).command));
  VT_CHECK(std::holds_alternative<ParseError>(parse({"vitals", "monitor", "--interval", "20s"}).command));
  VT_CHECK(std::holds_alternative<ParseError>(parse({"vitals", "monitor", "--interval", "abc"}).command));
  const auto ok = parse({"vitals", "monitor", "--interval", "500ms"});
  VT_CHECK_EQ(std::get<MonitorCmd>(ok.command).interval_ms.value(), std::int64_t{500});
  const auto seconds = parse({"vitals", "monitor", "--interval", "2s"});
  VT_CHECK_EQ(std::get<MonitorCmd>(seconds.command).interval_ms.value(), std::int64_t{2000});
}

VT_TEST(theme_validation) {
  VT_CHECK(std::holds_alternative<ParseError>(parse({"vitals", "monitor", "--theme", "neon"}).command));
  const auto ok = parse({"vitals", "monitor", "--theme", "high-contrast"});
  VT_CHECK_EQ(std::get<MonitorCmd>(ok.command).theme.value(), std::string{"high-contrast"});
}

// --- the new monitor flags -------------------------------------------------

VT_TEST(monitor_only_rejects_system_and_unknown_names) {
  // Named locals: binding a reference to a member of the temporary Parsed
  // would read freed stack (ASan caught exactly that here).
  const auto system = parse({"vitals", "monitor", "--only", "system"});
  VT_CHECK(std::holds_alternative<ParseError>(system.command));
  const auto& system_error = std::get<ParseError>(system.command).message;
  VT_CHECK(system_error.find("header is always shown") != std::string::npos);
  const auto unknown = parse({"vitals", "monitor", "--only", "nope"});
  const auto& unknown_error = std::get<ParseError>(unknown.command).message;
  VT_CHECK(unknown_error.find("valid panels") != std::string::npos);
  VT_CHECK(unknown_error.find("cpu") != std::string::npos);
  const auto ok = parse({"vitals", "monitor", "--only", "cpu,network,cpu"});
  const auto& cmd = std::get<MonitorCmd>(ok.command);
  VT_CHECK_EQ(cmd.only->size(), std::size_t{2});
  VT_CHECK_EQ((*cmd.only)[0], std::string{"cpu"});
  VT_CHECK_EQ((*cmd.only)[1], std::string{"network"});
}

VT_TEST(count_and_json_require_batch) {
  VT_CHECK(std::holds_alternative<ParseError>(parse({"vitals", "monitor", "--count", "3"}).command));
  VT_CHECK(std::holds_alternative<ParseError>(parse({"vitals", "monitor", "--json"}).command));
  const auto ok = parse({"vitals", "monitor", "--batch", "--json", "--count", "5"});
  const auto& cmd = std::get<MonitorCmd>(ok.command);
  VT_CHECK(cmd.batch);
  VT_CHECK(cmd.json);
  VT_CHECK_EQ(cmd.count.value(), std::int64_t{5});
}

VT_TEST(count_rejects_non_positive_values) {
  VT_CHECK(std::holds_alternative<ParseError>(parse({"vitals", "monitor", "--batch", "--count", "0"}).command));
  VT_CHECK(std::holds_alternative<ParseError>(parse({"vitals", "monitor", "--batch", "--count", "-4"}).command));
  VT_CHECK(std::holds_alternative<ParseError>(parse({"vitals", "monitor", "--batch", "--count", "x"}).command));
}

VT_TEST(preset_and_config_take_values) {
  VT_CHECK(std::holds_alternative<ParseError>(parse({"vitals", "monitor", "--preset"}).command));
  VT_CHECK(std::holds_alternative<ParseError>(parse({"vitals", "monitor", "--config"}).command));
  const auto ok = parse({"vitals", "monitor", "--preset", "net", "--config", "/tmp/vitals.conf"});
  const auto& cmd = std::get<MonitorCmd>(ok.command);
  VT_CHECK_EQ(cmd.preset.value(), std::string{"net"});
  VT_CHECK_EQ(cmd.config.value(), std::string{"/tmp/vitals.conf"});
}

VT_TEST(help_and_version_shortcut) {
  VT_CHECK(std::holds_alternative<HelpCmd>(parse({"vitals", "--help"}).command));
  VT_CHECK(std::holds_alternative<VersionCmd>(parse({"vitals", "--version"}).command));
  VT_CHECK(std::holds_alternative<HelpCmd>(parse({"vitals", "info", "--help"}).command));
}

VT_TEST(unknown_flag_is_rejected_for_each_subcommand) {
  VT_CHECK(std::holds_alternative<ParseError>(parse({"vitals", "info", "--wat"}).command));
  VT_CHECK(std::holds_alternative<ParseError>(parse({"vitals", "monitor", "--wat"}).command));
}

VT_TEST(json_document_shape) {
  const auto json = snapshot_to_json(fake_snapshot(), {});
  VT_CHECK(json.find("\"schema_version\":1") != std::string::npos);
  VT_CHECK(json.find("\"available\":true") != std::string::npos);
  VT_CHECK(json.find("\"available\":false") != std::string::npos);
  VT_CHECK(json.find("\"reason\":\"not exposed\"") != std::string::npos);
  VT_CHECK(json.find("\"source\":\"/sys/class/hwmon\"") != std::string::npos);
  // "cpuinfo" contains "inf", so check the number position, not the substring.
  VT_CHECK(json.find(":nan") == std::string::npos);
  VT_CHECK(json.find(":inf") == std::string::npos);
  VT_CHECK(json.find(":-inf") == std::string::npos);
  VT_CHECK_EQ(json.front(), '{');
  VT_CHECK_EQ(json.back(), '}');
}

VT_TEST(json_section_filter) {
  const auto json = snapshot_to_json(fake_snapshot(), {"cpu"});
  VT_CHECK(json.find("\"cpu\"") != std::string::npos);
  VT_CHECK(json.find("\"memory\"") == std::string::npos);
  VT_CHECK(json.find("\"schema_version\"") != std::string::npos);
}

VT_TEST(json_escaping_handles_hostile_names) {
  VT_CHECK_EQ(json_escape("a\"b\\c"), std::string{"a\\\"b\\\\c"});
  VT_CHECK_EQ(json_escape("line\nbreak"), std::string{"line\\nbreak"});
  VT_CHECK_EQ(json_escape(std::string_view{"a\x01" "b", 3}), std::string{"a\\u0001b"});
  VT_CHECK_EQ(json_escape(std::string_view{"a\xFF" "b", 3}), std::string{"a\uFFFDb"});
}
