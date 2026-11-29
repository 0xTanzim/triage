#include "cli/config.hpp"

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <vector>

#include "parsers/config.hpp"
#include "render/dashboard.hpp"
#include "render/theme.hpp"

namespace vt {
namespace {

// The recognised config vocabulary is the flags' vocabulary, so a value that
// works as a flag works as a config value. Every failure carries the record's
// line; the caller prefixes file and line.
bool apply_key(MonitorOptions& options, const ConfigRecord& record, std::string& problem) {
  if (record.key == "theme") {
    if (theme_by_name(record.value) == nullptr) {
      std::string names;
      for (const std::string_view name : kThemeNames) {
        if (!names.empty()) names += ", ";
        names += name;
      }
      problem = std::format("invalid theme '{}'; use {}", record.value, names);
      return false;
    }
    options.theme = record.value;
    return true;
  }
  if (record.key == "interval") {
    const auto ms = parse_interval_ms(record.value);
    if (!ms) {
      problem = std::format("invalid interval '{}'; use 250ms..10s (e.g. 500ms, 2s)",
                            record.value);
      return false;
    }
    options.interval_ms = *ms;
    return true;
  }
  if (record.key == "mouse") {
    if (record.value == "on") {
      options.mouse = true;
      return true;
    }
    if (record.value == "off") {
      options.mouse = false;
      return true;
    }
    problem = std::format("invalid mouse value '{}'; use on or off", record.value);
    return false;
  }
  if (record.key == "only") {
    std::vector<std::string> names;
    std::size_t start = 0;
    while (start <= record.value.size()) {
      const auto comma = record.value.find(',', start);
      const auto piece = record.value.substr(
          start, comma == std::string::npos ? record.value.size() - start : comma - start);
      if (!piece.empty()) {
        // The grammar trims the whole value, but not the pieces between
        // commas: "cpu, network" must mean the same as "cpu,network".
        const auto first = piece.find_first_not_of(" \t");
        if (first != std::string::npos) {
          const auto last = piece.find_last_not_of(" \t");
          names.push_back(piece.substr(first, last - first + 1));
        }
      }
      if (comma == std::string::npos) break;
      start = comma + 1;
    }
    if (auto error = validate_panel_selection(names)) {
      problem = *error;
      return false;
    }
    options.only = std::move(names);
    return true;
  }
  problem = std::format("unknown key '{}'", record.key);
  return false;  // unreachable: the grammar rejects unknown keys
}

}  // namespace

std::optional<std::string> default_config_path() {
  if (const char* xdg = std::getenv("XDG_CONFIG_HOME"); xdg != nullptr && *xdg != '\0') {
    return (std::filesystem::path{xdg} / "vitals" / "config").string();
  }
  if (const char* home = std::getenv("HOME"); home != nullptr && *home != '\0') {
    return (std::filesystem::path{home} / ".config" / "vitals" / "config").string();
  }
  return std::nullopt;
}

ResolvedMonitor resolve_monitor(const MonitorCmd& cmd) {
  ResolvedMonitor resolved;
  MonitorOptions options;  // built-in defaults

  // --config is explicit: a missing file is an error. The default path is
  // opt-in by existence: no file means defaults, never a diagnostic.
  std::optional<std::string> path;
  if (cmd.config) {
    path = *cmd.config;
    if (!std::filesystem::exists(*path)) {
      resolved.error = std::format("config file not found: {}", *path);
      return resolved;
    }
  } else {
    path = default_config_path();
  }

  ConfigParse parsed;
  if (path) {
    std::ifstream in(*path, std::ios::binary);
    if (!in) {
      if (cmd.config) {
        resolved.error = std::format("config file not found: {}", *path);
        return resolved;
      }
    } else {
      std::stringstream buffer;
      buffer << in.rdbuf();
      parsed = parse_config(buffer.str());
      if (!parsed.errors.empty()) {
        const auto& first = parsed.errors.front();
        resolved.error = std::format("config {}: {}: {}", *path, first.line, first.message);
        return resolved;
      }
      for (const auto& record : parsed.records) {
        if (record.preset.has_value()) continue;  // base scope first
        std::string problem;
        if (!apply_key(options, record, problem)) {
          resolved.error = std::format("config {}: {}: {}", *path, record.line, problem);
          return resolved;
        }
      }
    }
  }

  if (cmd.preset) {
    const bool known =
        std::find(parsed.presets.begin(), parsed.presets.end(), *cmd.preset) != parsed.presets.end();
    if (!known) {
      if (parsed.presets.empty()) {
        resolved.error = path ? std::format("unknown preset '{}'; {} defines no presets",
                                            *cmd.preset, *path)
                              : std::format("unknown preset '{}'; no config file was read, so no "
                                            "presets exist",
                                            *cmd.preset);
      } else {
        std::string names;
        for (const auto& name : parsed.presets) {
          if (!names.empty()) names += ", ";
          names += name;
        }
        resolved.error =
            std::format("unknown preset '{}'; presets defined in {}: {}", *cmd.preset, *path,
                        names);
      }
      return resolved;
    }
    for (const auto& record : parsed.records) {
      if (!record.preset.has_value() || *record.preset != *cmd.preset) continue;
      std::string problem;
      if (!apply_key(options, record, problem)) {
        resolved.error = std::format("config {}: {}: {}", *path, record.line, problem);
        return resolved;
      }
    }
  }

  // Flags last: each overrides only the option it sets.
  if (cmd.interval_ms) options.interval_ms = *cmd.interval_ms;
  if (cmd.theme) options.theme = *cmd.theme;
  if (cmd.mouse) options.mouse = *cmd.mouse;
  if (cmd.only) options.only = *cmd.only;
  options.no_color = cmd.no_color;
  options.batch = cmd.batch;
  options.json = cmd.json;
  if (cmd.count) options.count = *cmd.count;

  resolved.options = std::move(options);
  return resolved;
}

}  // namespace vt
