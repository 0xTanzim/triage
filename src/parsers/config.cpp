#include "parsers/config.hpp"

#include <algorithm>
#include <charconv>
#include <format>

namespace vt {
namespace {

// The key set is grammar, not vocabulary: it is fixed by this file, so the
// pure parser can reject a typo without reaching into render or cli.
constexpr std::string_view kKeys[] = {"theme", "interval", "mouse", "only"};

bool is_key(std::string_view key) {
  for (const std::string_view k : kKeys) {
    if (k == key) return true;
  }
  return false;
}

bool is_preset_name_char(char c) {
  return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-';
}

std::string_view trim(std::string_view text) {
  const auto first = text.find_first_not_of(" \t");
  if (first == std::string_view::npos) return {};
  const auto last = text.find_last_not_of(" \t");
  return text.substr(first, last - first + 1);
}

bool preset_name_ok(std::string_view name) {
  if (name.empty()) return false;
  return std::all_of(name.begin(), name.end(), is_preset_name_char);
}

}  // namespace

std::optional<std::int64_t> parse_interval_ms(std::string_view text) {
  std::int64_t multiplier = 1;
  if (text.size() > 2 && text.substr(text.size() - 2) == "ms") {
    text.remove_suffix(2);
  } else if (text.size() > 1 && text.back() == 's') {
    multiplier = 1000;
    text.remove_suffix(1);
  }
  std::int64_t value = 0;
  const auto result = std::from_chars(text.data(), text.data() + text.size(), value);
  if (result.ec != std::errc{} || result.ptr != text.data() + text.size()) {
    return std::nullopt;
  }
  value *= multiplier;
  if (value < 250 || value > 10'000) return std::nullopt;
  return value;
}

ConfigParse parse_config(std::string_view text) {
  ConfigParse out;
  std::optional<std::string> scope;  // nullopt = base settings

  std::size_t line_no = 0;
  std::size_t start = 0;
  while (start <= text.size()) {
    const auto eol = text.find('\n', start);
    const std::string_view line =
        trim(text.substr(start, eol == std::string_view::npos ? text.size() - start
                                                              : eol - start));
    if (eol == std::string_view::npos) {
      line_no += 1;
      start = text.size() + 1;  // exit after handling the final line
    } else {
      line_no += 1;
      start = eol + 1;
    }
    if (line.empty() || line.front() == '#') continue;

    if (line.front() == '[') {
      // [preset <name>] opens a named scope; the header line itself records
      // nothing.
      if (line.back() != ']' || line.size() < 3) {
        out.errors.push_back({line_no, "malformed section header; use [preset <name>]"});
        continue;
      }
      const std::string_view inner = trim(line.substr(1, line.size() - 2));
      constexpr std::string_view kPrefix = "preset ";
      if (!inner.starts_with(kPrefix)) {
        out.errors.push_back({line_no, "unknown section; only [preset <name>] is valid"});
        continue;
      }
      const std::string_view name = trim(inner.substr(kPrefix.size()));
      if (!preset_name_ok(name)) {
        out.errors.push_back(
            {line_no, "invalid preset name; use lowercase letters, digits and dashes"});
        continue;
      }
      const std::string owned(name);
      if (std::find(out.presets.begin(), out.presets.end(), owned) != out.presets.end()) {
        out.errors.push_back({line_no, std::format("duplicate preset '{}'", name)});
        continue;
      }
      out.presets.push_back(owned);
      scope = owned;
      continue;
    }

    const auto eq = line.find('=');
    if (eq == std::string_view::npos) {
      out.errors.push_back({line_no, "expected 'key = value'"});
      continue;
    }
    const std::string key(trim(line.substr(0, eq)));
    const std::string value(trim(line.substr(eq + 1)));
    if (key.empty()) {
      out.errors.push_back({line_no, "empty key"});
      continue;
    }
    if (value.empty()) {
      out.errors.push_back({line_no, std::format("key '{}' has no value", key)});
      continue;
    }
    if (!is_key(key)) {
      out.errors.push_back({line_no, std::format("unknown key '{}'", key)});
      continue;
    }
    bool duplicate = false;
    for (const auto& record : out.records) {
      if (record.key == key && record.preset == scope) {
        duplicate = true;
        break;
      }
    }
    if (duplicate) {
      out.errors.push_back({line_no, std::format("duplicate key '{}'", key)});
      continue;
    }
    out.records.push_back({scope, key, value, line_no});
  }
  return out;
}

}  // namespace vt
