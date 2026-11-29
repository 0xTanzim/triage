#pragma once
#include <cstdint>
#include <optional>
#include <string>
#include <variant>
#include <vector>

#include "domain/samples.hpp"

namespace vt {

const std::vector<std::string_view>& known_sections();

struct InfoCmd {
  bool json{false};
  bool plain{false};
  bool explain{false};
  bool no_color{false};
  std::vector<std::string> sections;  // empty = all
};

// Flags are optional so the config resolver can tell "not given" from "given
// with its default value"; resolved options live in domain/monitor_options.hpp.
struct MonitorCmd {
  std::optional<std::int64_t> interval_ms;
  std::optional<std::string> theme;
  std::optional<bool> mouse;  // --no-mouse sets false
  bool no_color{false};
  std::optional<std::vector<std::string>> only;  // validated panel selection
  std::optional<std::string> preset;
  std::optional<std::string> config;
  bool batch{false};
  bool json{false};  // batch: one JSON document per sample line
  std::optional<std::int64_t> count;
};

struct HelpCmd {};
struct VersionCmd {};

struct ParseError {
  std::string message;
};

// ParsedCommand, not Command: the SortColumn enumerator of the same name
// would shadow this alias wherever a TU includes both headers (-Wshadow).
using ParsedCommand = std::variant<InfoCmd, MonitorCmd, HelpCmd, VersionCmd, ParseError>;

struct Parsed {
  ParsedCommand command;
};

Parsed parse_args(int argc, char** argv, bool stdout_is_tty);

std::string usage_text();

}  // namespace vt
