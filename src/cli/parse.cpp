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
  // Accepted aliases are documented in the theme lookup.
  return name == "default" || name == "ansi" || name == "high" || name == "high-contrast";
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
  for (int i = 1; i < argc; ++i) {
    const std::string_view arg = argv[i];
    if (arg == "--help" || arg == "-h") return Parsed{HelpCmd{}};
    if (arg == "--version" || arg == "-V") return Parsed{VersionCmd{}};
    if (arg == "--ascii") { options.ascii = true; continue; }
    if (arg == "--no-color") { options.no_color = true; continue; }
    if (arg == "--no-mouse") { options.mouse = false; continue; }
    if (arg == "--rate" || arg == "--interval") {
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
  return Parsed{OptionsCmd{options}};
}

std::string usage_text() {
  return std::format(
      "triage — diagnostic-first terminal system monitor\n"
      "\n"
      "Usage:\n"
      "  triage [--rate <250ms..10s>] [--theme <{}>]\n"
      "         [--ascii] [--no-color] [--no-mouse]\n"
      "  triage --version | --help\n"
      "\n"
      "Keys:\n"
      "  1-4 workspaces   Tab focus   j/k move   Enter zoom/inspect\n"
      "  / filter         : palette   e explain  i inspect\n"
      "  p replay         b baseline  t theme    ? help\n"
      "  x signal         q quit\n",
      theme_list());
}

}  // namespace vt
