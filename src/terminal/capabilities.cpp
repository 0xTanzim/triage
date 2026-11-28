#include "terminal/capabilities.hpp"

#include <sys/ioctl.h>
#include <unistd.h>

#include <algorithm>
#include <cstdlib>

namespace vt {
namespace {

bool contains_ci(std::string_view haystack, std::string_view needle) {
  if (needle.empty()) return false;
  auto lower = [](char c) {
    return static_cast<char>((c >= 'A' && c <= 'Z') ? c - 'A' + 'a' : c);
  };
  for (std::size_t i = 0; i + needle.size() <= haystack.size(); ++i) {
    bool match = true;
    for (std::size_t j = 0; j < needle.size(); ++j) {
      if (lower(haystack[i + j]) != lower(needle[j])) {
        match = false;
        break;
      }
    }
    if (match) return true;
  }
  return false;
}

std::optional<std::string> env_value(const EnvView& env, std::string_view key) {
  return env.get(key);
}

bool env_present(const EnvView& env, std::string_view key) {
  const auto v = env_value(env, key);
  return v.has_value() && !v->empty();
}

}  // namespace

Capabilities detect_capabilities(const EnvView& env, bool is_tty, int width, int height) {
  Capabilities caps;
  caps.is_tty = is_tty;
  caps.width = width > 0 ? width : 80;
  caps.height = height > 0 ? height : 24;

  const auto term = env_value(env, "TERM").value_or("");
  const auto colorterm = env_value(env, "COLORTERM").value_or("");
  const bool forced = env_present(env, "CLICOLOR_FORCE") &&
                      env_value(env, "CLICOLOR_FORCE").value_or("0") != "0";
  const bool no_color = env_present(env, "NO_COLOR") && !forced;

  if (no_color || term == "dumb" || (!is_tty && !forced)) {
    caps.color = ColorDepth::None;
  } else if (contains_ci(colorterm, "truecolor") || contains_ci(colorterm, "24bit")) {
    caps.color = ColorDepth::TrueColor;
  } else if (contains_ci(term, "256color")) {
    caps.color = ColorDepth::Ansi256;
  } else if (!term.empty()) {
    caps.color = ColorDepth::Ansi16;
  } else {
    caps.color = ColorDepth::None;
  }

  const auto locale = env_value(env, "LC_ALL")
                          .value_or(env_value(env, "LC_CTYPE")
                                        .value_or(env_value(env, "LANG").value_or("")));
  caps.utf8 = contains_ci(locale, "utf-8") || contains_ci(locale, "utf8");

  // Mouse and bracketed paste require an interactive terminal and a successful
  // probe; the caller enables them after probing.
  caps.mouse = false;
  caps.bracketed_paste = is_tty;
  caps.alternate_screen = is_tty;
  return caps;
}

Capabilities detect_terminal(int fd) {
  EnvView env{[](std::string_view key) -> std::optional<std::string> {
    const std::string name(key);
    if (const char* value = std::getenv(name.c_str())) return std::string(value);
    return std::nullopt;
  }};
  const bool is_tty = ::isatty(fd) != 0;
  int width = 80;
  int height = 24;
  struct winsize ws {};
  if (is_tty && ::ioctl(fd, TIOCGWINSZ, &ws) == 0) {
    width = ws.ws_col;
    height = ws.ws_row;
  }
  return detect_capabilities(env, is_tty, width, height);
}

}  // namespace vt
