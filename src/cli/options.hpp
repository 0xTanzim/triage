#pragma once
#include <cstdint>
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

struct MonitorCmd {
  std::int64_t interval_ms{1000};
  std::string theme{"default"};
  bool no_mouse{false};
  bool no_color{false};
};

struct HelpCmd {};
struct VersionCmd {};

struct ParseError {
  std::string message;
};

using Command = std::variant<InfoCmd, MonitorCmd, HelpCmd, VersionCmd, ParseError>;

struct Parsed {
  Command command;
};

Parsed parse_args(int argc, char** argv, bool stdout_is_tty);

std::string usage_text();

}  // namespace vt
