#pragma once
// Locates and resolves the monitor's configuration file. The file grammar is
// pure (parsers/config.hpp); this module does the reading and the semantic
// validation — theme names against the theme table, the interval range,
// panel names against the dashboard vocabulary — and applies the precedence:
// built-in defaults, then base config keys, then the selected preset, then
// command-line flags, each later source overriding only the options it sets.
#include <optional>
#include <string>

#include "cli/options.hpp"
#include "domain/monitor_options.hpp"

namespace vt {

// --config wins; else $XDG_CONFIG_HOME/vitals/config; else ~/.config/vitals/
// config. Empty when there is no default file to look for (no HOME either).
std::optional<std::string> default_config_path();

struct ResolvedMonitor {
  MonitorOptions options;
  std::string error;  // empty = resolved; otherwise print it and exit 2
};

ResolvedMonitor resolve_monitor(const MonitorCmd& cmd);

}  // namespace vt
