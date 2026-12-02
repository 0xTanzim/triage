#include "cli/parse.hpp"

#include <charconv>
#include <format>
#include <string_view>

#include "render/theme.hpp"

namespace vt {
namespace {

constexpr std::int64_t kMinIntervalMs = 250;
constexpr std::int64_t kMaxIntervalMs = 10'000;

bool theme_known(std::string_view name) {
  for (const auto known : kThemeNames) {
    if (known == name) return true;
  }
  return false;
}

std::string theme_list() {
  std::string out;
  for (const auto name : kThemeNames) {
    if (!out.empty()) out += ", ";
    out += name;
  }
  return out;
}

}  // namespace

std::optional<std::int64_t> parse_interval_ms(std::string_view text) {
  if (text.empty()) return std::nullopt;
  std::int64_t multiplier = 1;
  if (text.size() > 2 && text.substr(text.size() - 2) == "ms") {
    text.remove_suffix(2);
  } else if (!text.empty() && text.back() == 's') {
    multiplier = 1000;
    text.remove_suffix(1);
  }
  if (text.empty()) return std::nullopt;
  std::int64_t value = 0;
  const auto result = std::from_chars(text.data(), text.data() + text.size(), value);
  if (result.ec != std::errc{} || result.ptr != text.data() + text.size()) return std::nullopt;
  if (value < 0 || value > kMaxIntervalMs / multiplier) return std::nullopt;
  value *= multiplier;
  if (value < kMinIntervalMs || value > kMaxIntervalMs) return std::nullopt;
  return value;
}

Parsed parse_args(int argc, char** argv, bool stdout_is_tty) {
  if (argc <= 1) {
    if (!stdout_is_tty) {
      return Parsed{ParseError{"triage is a full-screen monitor and needs a terminal"}};
    }
    return Parsed{OptionsCmd{}};
  }

  MonitorOptions options;
  bool want_help = false;
  bool want_version = false;
  bool want_json = false;
  for (int i = 1; i < argc; ++i) {
    const std::string_view arg = argv[i];
    if (arg == "--help" || arg == "-h") { want_help = true; continue; }
    if (arg == "--version" || arg == "-V") { want_version = true; continue; }
    if (arg == "--json") { want_json = true; continue; }
    if (arg == "--ascii") { options.ascii = true; continue; }
    if (arg == "--no-color") { options.no_color = true; continue; }
    if (arg == "--no-mouse") { options.mouse = false; continue; }
    if (arg == "--no-gpu") { options.no_gpu = true; continue; }
    if (arg == "--history") {
      if (i + 1 >= argc) return Parsed{ParseError{"--history requires a number (1..600)"}};
      std::size_t n = 0;
      const std::string_view v = argv[++i];
      const auto res = std::from_chars(v.data(), v.data() + v.size(), n);
      if (res.ec != std::errc{} || res.ptr != v.data() + v.size() || n < 1 || n > 600) {
        return Parsed{ParseError{"invalid --history; use 1..600"}};
      }
      options.history_cap = n;
      continue;
    }
    if (arg == "--rate") {
      if (i + 1 >= argc) {
        return Parsed{ParseError{std::format("{} requires a value (e.g. 500ms, 2s)", arg)}};
      }
      const auto value = parse_interval_ms(argv[++i]);
      if (!value) {
        return Parsed{ParseError{"invalid interval; use 250ms..10s (e.g. 500ms, 2s)"}};
      }
      options.interval_ms = *value;
      continue;
    }
    if (arg == "--theme") {
      if (i + 1 >= argc) return Parsed{ParseError{"--theme requires a value"}};
      const std::string_view value = argv[++i];
      if (!theme_known(value)) {
        return Parsed{ParseError{std::format("unknown theme '{}'; use {}", value, theme_list())}};
      }
      options.theme = std::string(value);
      continue;
    }
    return Parsed{ParseError{std::format("unknown option '{}'", arg)}};
  }
  if (want_help) return Parsed{HelpCmd{want_json}};
  if (want_version) return Parsed{VersionCmd{want_json}};
  if (want_json) {
    return Parsed{ParseError{"--json is only supported with --version or --help"}};
  }
  return Parsed{OptionsCmd{options}};
}

std::string usage_text() {
  return std::format(
      "triage — diagnostic-first terminal system monitor\n"
      "\n"
      "Usage:\n"
      "  triage [--rate <250ms..10s>] [--theme <{}>] [--history <1..600>]\n"
      "         [--ascii] [--no-color] [--no-mouse] [--no-gpu]\n"
      "  triage (--version | --help) [--json]\n"
      "\n"
      "Keys:\n"
      "  1-4 workspaces   Tab focus   j/k move   Enter zoom/inspect\n"
      "  / filter         : palette   e explain  i inspect\n"
      "  p replay         b baseline  t theme    ? help\n"
      "  x signal         q quit\n",
      theme_list());
}

}  // namespace vt
