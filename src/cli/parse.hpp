#pragma once


#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <variant>

#include "domain/monitor_options.hpp"

namespace vt {

struct OptionsCmd {
  MonitorOptions options;
};
struct HelpCmd {
  bool json{false};
};
struct VersionCmd {
  bool json{false};
};
struct ParseError {
  std::string message;
};

struct Parsed {
  std::variant<OptionsCmd, HelpCmd, VersionCmd, ParseError> command;
};

[[nodiscard]] Parsed parse_args(int argc, char** argv, bool stdout_is_tty);



[[nodiscard]] std::optional<std::int64_t> parse_interval_ms(std::string_view text);

[[nodiscard]] std::string usage_text();

}
