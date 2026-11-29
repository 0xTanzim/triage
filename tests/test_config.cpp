// The configuration file: the pure grammar (records, structural errors, line
// numbers) and the resolver (semantic validation, precedence, file errors).
// The resolver tests point --config at temp files, so they never depend on a
// real ~/.config/vitals/config on this machine.
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>

#include "cli/config.hpp"
#include "cli/options.hpp"
#include "harness.hpp"
#include "parsers/config.hpp"

using namespace vt;

namespace {

std::string temp_file(const std::string& name, const std::string& text) {
  const auto path = std::filesystem::temp_directory_path() / name;
  std::ofstream out(path, std::ios::binary | std::ios::trunc);
  out << text;
  return path.string();
}

std::string join_names(const std::vector<std::string>& names) {
  std::string out;
  for (const auto& name : names) {
    if (!out.empty()) out += ",";
    out += name;
  }
  return out;
}

}  // namespace

// --- the pure grammar -------------------------------------------------------

VT_TEST(config_grammar_accepts_base_and_presets) {
  const auto parsed = parse_config(
      "# preferred look\n"
      "theme = light\n"
      "interval = 500ms\n"
      "\n"
      "[preset net]\n"
      "only = network, processes\n"
      "theme = default\n"
      "\n"
      "[preset tiny]\n"
      "interval = 2s\n");
  VT_CHECK(parsed.errors.empty());
  VT_CHECK_EQ(parsed.records.size(), std::size_t{5});
  VT_CHECK_EQ(parsed.records[0].key, std::string{"theme"});
  VT_CHECK_EQ(parsed.records[0].value, std::string{"light"});
  VT_CHECK(!parsed.records[0].preset.has_value());
  VT_CHECK_EQ(parsed.records[0].line, std::size_t{2});
  VT_CHECK_EQ(parsed.records[2].preset.value(), std::string{"net"});
  VT_CHECK_EQ(parsed.records[2].key, std::string{"only"});
  VT_CHECK_EQ(parsed.records[2].line, std::size_t{6});
  VT_CHECK_EQ(parsed.records[3].preset.value(), std::string{"net"});
  VT_CHECK_EQ(parsed.records[3].line, std::size_t{7});
  VT_CHECK_EQ(parsed.presets.size(), std::size_t{2});
  VT_CHECK_EQ(parsed.presets[0], std::string{"net"});
  VT_CHECK_EQ(parsed.presets[1], std::string{"tiny"});
}

VT_TEST(config_grammar_reports_line_numbered_errors) {
  const auto unknown = parse_config("theme = light\nwat = 1\n");
  VT_CHECK_EQ(unknown.errors.size(), std::size_t{1});
  VT_CHECK_EQ(unknown.errors[0].line, std::size_t{2});
  VT_CHECK(unknown.errors[0].message.find("wat") != std::string::npos);

  const auto duplicate = parse_config("theme = light\ntheme = dark\n");
  VT_CHECK_EQ(duplicate.errors.size(), std::size_t{1});
  VT_CHECK(duplicate.errors[0].message.find("duplicate key") != std::string::npos);

  const auto empty = parse_config("theme =\n");
  VT_CHECK_EQ(empty.errors.size(), std::size_t{1});
  VT_CHECK(empty.errors[0].message.find("no value") != std::string::npos);

  const auto no_equals = parse_config("just text\n");
  VT_CHECK_EQ(no_equals.errors.size(), std::size_t{1});
  VT_CHECK(no_equals.errors[0].message.find("key = value") != std::string::npos);
}

VT_TEST(config_grammar_validates_preset_headers) {
  const auto malformed = parse_config("[section]\n");
  VT_CHECK_EQ(malformed.errors.size(), std::size_t{1});
  VT_CHECK(malformed.errors[0].message.find("[preset") != std::string::npos);

  const auto bad_name = parse_config("[preset Net]\n");
  VT_CHECK_EQ(bad_name.errors.size(), std::size_t{1});
  VT_CHECK(bad_name.errors[0].message.find("preset name") != std::string::npos);

  const auto duplicate = parse_config("[preset net]\ntheme = light\n[preset net]\n");
  VT_CHECK_EQ(duplicate.errors.size(), std::size_t{1});
  VT_CHECK(duplicate.errors[0].message.find("duplicate preset") != std::string::npos);
}

VT_TEST(config_grammar_same_key_in_different_scopes_is_not_a_duplicate) {
  const auto parsed = parse_config("theme = light\n[preset p]\ntheme = dark\n");
  VT_CHECK(parsed.errors.empty());
  VT_CHECK_EQ(parsed.records.size(), std::size_t{2});
}

VT_TEST(interval_grammar_is_shared_with_the_flag) {
  // Named locals, not .value() on the temporary: binding the member of a
  // temporary optional trips the dangling-reference warning, and warnings
  // are errors in the strict build.
  const auto half_second = parse_interval_ms("500ms");
  const auto two_seconds = parse_interval_ms("2s");
  const auto bare = parse_interval_ms("500");
  VT_CHECK_EQ(half_second.value(), std::int64_t{500});
  VT_CHECK_EQ(two_seconds.value(), std::int64_t{2000});
  VT_CHECK_EQ(bare.value(), std::int64_t{500});
  VT_CHECK(!parse_interval_ms("100ms").has_value());   // below the floor
  VT_CHECK(!parse_interval_ms("20s").has_value());     // above the ceiling
  VT_CHECK(!parse_interval_ms("abc").has_value());
  VT_CHECK(!parse_interval_ms("").has_value());
}

// --- the resolver -----------------------------------------------------------

VT_TEST(resolver_missing_explicit_config_is_an_error) {
  MonitorCmd cmd;
  cmd.config = "/tmp/does-not-exist-vitals-config";
  const auto resolved = resolve_monitor(cmd);
  VT_CHECK(!resolved.error.empty());
  VT_CHECK(resolved.error.find("not found") != std::string::npos);
  VT_CHECK(resolved.error.find("/tmp/does-not-exist-vitals-config") != std::string::npos);
}

VT_TEST(resolver_missing_default_file_is_silently_defaults) {
  // An empty XDG dir with no config: defaults apply, no error.
  const auto dir = std::filesystem::temp_directory_path() / "vitals-no-config-test";
  std::filesystem::create_directories(dir);
  setenv("XDG_CONFIG_HOME", dir.c_str(), 1);
  MonitorCmd cmd;
  const auto resolved = resolve_monitor(cmd);
  unsetenv("XDG_CONFIG_HOME");
  VT_CHECK(resolved.error.empty());
  VT_CHECK_EQ(resolved.options.interval_ms, std::int64_t{1000});
  VT_CHECK_EQ(resolved.options.theme, std::string{"default"});
  VT_CHECK(resolved.options.only.empty());
}

VT_TEST(resolver_reports_file_and_line_for_bad_values) {
  const auto path = temp_file("vitals-bad-value.conf", "theme = light\ninterval = 5x\n");
  MonitorCmd cmd;
  cmd.config = path;
  const auto resolved = resolve_monitor(cmd);
  VT_CHECK(!resolved.error.empty());
  VT_CHECK(resolved.error.find(path) != std::string::npos);
  VT_CHECK(resolved.error.find("2: ") != std::string::npos);  // the offending line
  VT_CHECK(resolved.error.find("invalid interval") != std::string::npos);
}

VT_TEST(resolver_rejects_unknown_keys_and_bad_selections) {
  const auto unknown = temp_file("vitals-unknown-key.conf", "colour = light\n");
  MonitorCmd cmd;
  cmd.config = unknown;
  const auto resolved = resolve_monitor(cmd);
  VT_CHECK(resolved.error.find("unknown key 'colour'") != std::string::npos);
  VT_CHECK(resolved.error.find("1: ") != std::string::npos);

  const auto panels = temp_file("vitals-bad-only.conf", "only = cpu, system\n");
  MonitorCmd cmd2;
  cmd2.config = panels;
  const auto resolved2 = resolve_monitor(cmd2);
  VT_CHECK(resolved2.error.find("header is always shown") != std::string::npos);
}

VT_TEST(resolver_applies_base_keys) {
  const auto path = temp_file("vitals-base.conf",
                              "theme = light\ninterval = 500ms\nmouse = off\nonly = cpu, network\n");
  MonitorCmd cmd;
  cmd.config = path;
  const auto resolved = resolve_monitor(cmd);
  VT_CHECK(resolved.error.empty());
  VT_CHECK_EQ(resolved.options.theme, std::string{"light"});
  VT_CHECK_EQ(resolved.options.interval_ms, std::int64_t{500});
  VT_CHECK(!resolved.options.mouse);
  VT_CHECK_EQ(join_names(resolved.options.only), std::string{"cpu,network"});
}

VT_TEST(resolver_precedence_flags_beat_preset_beats_config) {
  const auto path = temp_file("vitals-precedence.conf",
                              "theme = light\n"
                              "interval = 1s\n"
                              "mouse = on\n"
                              "[preset p]\n"
                              "interval = 2s\n"
                              "mouse = off\n"
                              "only = network\n");
  MonitorCmd cmd;
  cmd.config = path;
  cmd.preset = "p";             // select the preset block
  cmd.theme = "high-contrast";  // flag beats the config's theme
  cmd.interval_ms = 500;        // flag beats the preset's interval
  const auto resolved = resolve_monitor(cmd);
  VT_CHECK(resolved.error.empty());
  VT_CHECK_EQ(resolved.options.theme, std::string{"high-contrast"});
  VT_CHECK_EQ(resolved.options.interval_ms, std::int64_t{500});
  // The preset's mouse wins over the config because the flag said nothing.
  VT_CHECK(!resolved.options.mouse);
  VT_CHECK_EQ(join_names(resolved.options.only), std::string{"network"});
}

VT_TEST(resolver_without_preset_leaves_blocks_inert) {
  const auto path = temp_file("vitals-inert.conf", "theme = light\n[preset p]\ninterval = 2s\n");
  MonitorCmd cmd;
  cmd.config = path;
  const auto resolved = resolve_monitor(cmd);
  VT_CHECK(resolved.error.empty());
  VT_CHECK_EQ(resolved.options.theme, std::string{"light"});
  VT_CHECK_EQ(resolved.options.interval_ms, std::int64_t{1000});  // preset did not apply
}

VT_TEST(resolver_unknown_preset_lists_defined_names) {
  const auto path = temp_file("vitals-presets.conf", "[preset a]\ntheme = light\n[preset b]\n");
  MonitorCmd cmd;
  cmd.config = path;
  cmd.preset = "nope";
  const auto resolved = resolve_monitor(cmd);
  VT_CHECK(resolved.error.find("unknown preset 'nope'") != std::string::npos);
  VT_CHECK(resolved.error.find("a, b") != std::string::npos);
}

VT_TEST(resolver_applies_flags_directly) {
  MonitorCmd cmd;
  cmd.interval_ms = 250;
  cmd.mouse = false;
  cmd.count = 7;
  const auto resolved = resolve_monitor(cmd);
  VT_CHECK(resolved.error.empty());
  VT_CHECK_EQ(resolved.options.interval_ms, std::int64_t{250});
  VT_CHECK(!resolved.options.mouse);
  VT_CHECK_EQ(resolved.options.count, std::int64_t{7});
}
