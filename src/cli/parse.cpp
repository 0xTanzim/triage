#include "cli/options.hpp"
#include "parsers/config.hpp"
#include "render/dashboard.hpp"
#include "render/theme.hpp"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <format>
#include <string_view>

namespace vt {
namespace {

std::vector<std::string_view> split_commas(std::string_view text) {
  std::vector<std::string_view> out;
  std::size_t start = 0;
  while (start <= text.size()) {
    const auto comma = text.find(',', start);
    const auto piece = text.substr(start, comma == std::string_view::npos ? text.size() - start
                                                                         : comma - start);
    if (!piece.empty()) out.push_back(piece);
    if (comma == std::string_view::npos) break;
    start = comma + 1;
  }
  return out;
}

bool is_known_section(std::string_view name) {
  for (const auto s : known_sections()) {
    if (s == name) return true;
  }
  return false;
}

std::string join_sections() {
  std::string out;
  for (const auto s : known_sections()) {
    if (!out.empty()) out.append(", ");
    out.append(s);
  }
  return out;
}

std::optional<std::int64_t> parse_count(std::string_view text) {
  std::int64_t value = 0;
  const auto result = std::from_chars(text.data(), text.data() + text.size(), value);
  if (result.ec != std::errc{} || result.ptr != text.data() + text.size()) return std::nullopt;
  if (value < 1 || value > 1'000'000) return std::nullopt;
  return value;
}

}  // namespace

const std::vector<std::string_view>& known_sections() {
  static const std::vector<std::string_view> sections = {
      kSectionSystem, kSectionCpu,         kSectionMemory, kSectionDisks,
      kSectionNetwork, kSectionProcesses,  kSectionGpu,    kSectionSensors,
      kSectionEnvironment};
  return sections;
}

Parsed parse_args(int argc, char** argv, bool stdout_is_tty) {
  if (argc <= 1) {
    if (stdout_is_tty) return Parsed{InfoCmd{}};
    return Parsed{ParseError{"no subcommand and stdout is not a terminal; try 'vitals info'"}};
  }

  const std::string_view first = argv[1];
  if (first == "--help" || first == "-h") return Parsed{HelpCmd{}};
  if (first == "--version" || first == "-V") return Parsed{VersionCmd{}};

  ParsedCommand command;
  if (first == "info") {
    command = InfoCmd{};
  } else if (first == "monitor") {
    command = MonitorCmd{};
  } else {
    return Parsed{ParseError{std::format("unknown subcommand '{}' (expected info or monitor)",
                                         first)}};
  }

  for (int i = 2; i < argc; ++i) {
    const std::string_view arg = argv[i];
    if (arg == "--help" || arg == "-h") return Parsed{HelpCmd{}};
    if (arg == "--version" || arg == "-V") return Parsed{VersionCmd{}};

    if (auto* info = std::get_if<InfoCmd>(&command)) {
      if (arg == "--json") { info->json = true; continue; }
      if (arg == "--plain") { info->plain = true; continue; }
      if (arg == "--explain") { info->explain = true; continue; }
      if (arg == "--no-color") { info->no_color = true; continue; }
      if (arg == "--only") {
        if (i + 1 >= argc) {
          return Parsed{ParseError{"--only requires a comma-separated list of sections"}};
        }
        const std::string_view value = argv[++i];
        const auto parts = split_commas(value);
        if (parts.empty()) {
          return Parsed{ParseError{"--only requires at least one section"}};
        }
        for (const auto part : parts) {
          if (!is_known_section(part)) {
            return Parsed{ParseError{std::format("unknown section '{}'; valid sections: {}",
                                                 part, join_sections())}};
          }
          if (std::find(info->sections.begin(), info->sections.end(), part) ==
              info->sections.end()) {
            info->sections.emplace_back(part);
          }
        }
        continue;
      }
      return Parsed{ParseError{std::format("unknown flag '{}' for info", arg)}};
    }

    if (auto* monitor = std::get_if<MonitorCmd>(&command)) {
      if (arg == "--no-mouse") { monitor->mouse = false; continue; }
      if (arg == "--no-color") { monitor->no_color = true; continue; }
      if (arg == "--batch") { monitor->batch = true; continue; }
      if (arg == "--json") { monitor->json = true; continue; }
      if (arg == "--interval") {
        if (i + 1 >= argc) return Parsed{ParseError{"--interval requires a value"}};
        const auto value = parse_interval_ms(argv[++i]);
        if (!value) {
          return Parsed{ParseError{"invalid --interval; use 250ms..10s (e.g. 500ms, 2s)"}};
        }
        monitor->interval_ms = *value;
        continue;
      }
      if (arg == "--theme") {
        if (i + 1 >= argc) return Parsed{ParseError{"--theme requires a value"}};
        const std::string_view value = argv[++i];
        const bool known = std::any_of(std::begin(kThemeNames), std::end(kThemeNames),
                                       [&](std::string_view name) { return name == value; });
        if (!known) {
          std::string names;
          for (const std::string_view name : kThemeNames) {
            if (!names.empty()) names += ", ";
            names += name;
          }
          return Parsed{ParseError{std::format("unknown theme; use {}", names)}};
        }
        monitor->theme = std::string(value);
        continue;
      }
      if (arg == "--only") {
        if (i + 1 >= argc) {
          return Parsed{ParseError{"--only requires a comma-separated list of panels"}};
        }
        const std::string_view value = argv[++i];
        const auto parts = split_commas(value);
        if (parts.empty()) {
          return Parsed{ParseError{"--only requires at least one panel"}};
        }
        std::vector<std::string> names;
        for (const auto part : parts) {
          if (std::find(names.begin(), names.end(), part) == names.end()) {
            names.emplace_back(part);
          }
        }
        if (auto problem = validate_panel_selection(names)) {
          return Parsed{ParseError{*problem}};
        }
        monitor->only = std::move(names);
        continue;
      }
      if (arg == "--preset") {
        if (i + 1 >= argc) return Parsed{ParseError{"--preset requires a name"}};
        monitor->preset = std::string(argv[++i]);
        continue;
      }
      if (arg == "--config") {
        if (i + 1 >= argc) return Parsed{ParseError{"--config requires a path"}};
        monitor->config = std::string(argv[++i]);
        continue;
      }
      if (arg == "--count") {
        if (i + 1 >= argc) return Parsed{ParseError{"--count requires a number of samples"}};
        const auto value = parse_count(argv[++i]);
        if (!value) {
          return Parsed{ParseError{"invalid --count; use a positive number of samples"}};
        }
        monitor->count = *value;
        continue;
      }
      return Parsed{ParseError{std::format("unknown flag '{}' for monitor", arg)}};
    }
  }

  if (auto* info = std::get_if<InfoCmd>(&command)) {
    if (info->json && info->plain) {
      return Parsed{ParseError{"--json and --plain are mutually exclusive"}};
    }
  }
  if (auto* monitor = std::get_if<MonitorCmd>(&command)) {
    if (monitor->count.has_value() && !monitor->batch) {
      return Parsed{ParseError{"--count requires --batch"}};
    }
    if (monitor->json && !monitor->batch) {
      return Parsed{ParseError{"--json requires --batch; the dashboard is visual output"}};
    }
  }
  return Parsed{std::move(command)};
}

std::string usage_text() {
  return std::format(
      "vitals — cross-platform system information and monitoring\n"
      "\n"
      "Usage:\n"
      "  vitals info [--json | --plain] [--only <sections>] [--explain] [--no-color]\n"
      "  vitals monitor [--interval <250ms..10s>] [--theme default|light|high-contrast]\n"
      "                 [--no-mouse] [--no-color] [--only <panels>]\n"
      "                 [--preset <name>] [--config <path>]\n"
      "                 [--batch [--count N] [--json]]\n"
      "  vitals --version | --help\n"
      "\n"
      "Sections: {}\n"
      "Monitor options resolve from built-in defaults, then the config file\n"
      "(~/.config/vitals/config or --config <path>), then the --preset, then flags.\n"
      "Batch mode runs without a terminal: one plain-text sample per interval\n"
      "(--json for one JSON document per line), --count bounds the run.\n"
      "Exit codes: 0 success, 1 internal failure, 2 usage error, 3 no data available.\n",
      join_sections());
}

}  // namespace vt
