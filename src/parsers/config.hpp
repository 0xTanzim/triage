#pragma once
// Pure config grammar for the monitor's configuration file. No I/O, no
// throwing: text in, records and structural errors out. Semantic validation
// (theme names, interval range, panel names) lives above this layer, which
// maps each problem back to the record's line number.
//
//   # comment
//   theme = light
//   interval = 500ms
//   mouse = off
//   only = cpu, network
//
//   [preset net]
//   only = network, processes
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace vt {

// "500", "500ms", "2s" -> milliseconds. Shared by --interval and the config
// `interval` key so both spellings mean exactly one thing.
std::optional<std::int64_t> parse_interval_ms(std::string_view text);

// One accepted assignment. `preset` is nullopt for the base scope (before any
// section header) and the preset's name afterwards.
struct ConfigRecord {
  std::optional<std::string> preset;
  std::string key;
  std::string value;
  std::size_t line;  // 1-based, for error messages
};

struct ConfigError {
  std::size_t line{0};
  std::string message;
};

struct ConfigParse {
  std::vector<ConfigRecord> records;   // in file order; empty when errors
  std::vector<ConfigError> errors;     // first error is reported by the caller
  std::vector<std::string> presets;    // names in first-appearance order
};

ConfigParse parse_config(std::string_view text);

}  // namespace vt
