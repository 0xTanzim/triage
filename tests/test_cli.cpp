#include "cli/parse.hpp"
#include "harness.hpp"

#include <variant>

VT_TEST(cli_parse_interval_rejects_signed_overflow_and_bounds) {
  VT_CHECK(!vt::parse_interval_ms("92233720368547758s").has_value());
  VT_CHECK(!vt::parse_interval_ms("-1s").has_value());
  VT_CHECK(!vt::parse_interval_ms("10ms").has_value());
  const auto two_s = vt::parse_interval_ms("2s");
  VT_CHECK(two_s.has_value());
  VT_CHECK_EQ(*two_s, 2000);
  const auto half_s = vt::parse_interval_ms("500ms");
  VT_CHECK(half_s.has_value());
  VT_CHECK_EQ(*half_s, 500);
}

VT_TEST(cli_usage_documents_all_flags_and_json_metadata) {
  const std::string help = vt::usage_text();
  VT_CHECK(help.find("--no-gpu") != std::string::npos);
  VT_CHECK(help.find("--history") != std::string::npos);
  VT_CHECK(help.find("--json") != std::string::npos);

  char prog[] = "triage";
  char ver[] = "--version";
  char json[] = "--json";
  char* argv_ver[] = {prog, ver, json};
  const auto parsed_ver = vt::parse_args(3, argv_ver, false);
  VT_CHECK(std::holds_alternative<vt::VersionCmd>(parsed_ver.command));
  VT_CHECK(std::get<vt::VersionCmd>(parsed_ver.command).json);

  char* argv_bad[] = {prog, json};
  const auto parsed_bad = vt::parse_args(2, argv_bad, false);
  VT_CHECK(std::holds_alternative<vt::ParseError>(parsed_bad.command));
}
