#pragma once
// Display text: sanitising untrusted names and measuring cell width.
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace vt {

struct Utf8Unit {
  char32_t cp{0};
  std::size_t bytes{1};
  bool valid{false};
};

Utf8Unit decode_at(std::string_view s, std::size_t i);

// 0 for combining/zero-width, 2 for East Asian wide and emoji, 1 otherwise.
int cp_width(char32_t cp);

int display_width(std::string_view s);

// Replaces control characters, ESC and invalid UTF-8 with '?' so that a
// hostile process name cannot move the cursor or recolour the terminal.
std::string sanitize_for_display(std::string_view s);

std::string truncate_to_width(std::string_view s, int width,
                              std::string_view ellipsis = "\u2026");

// Locale-free ASCII case-insensitive substring match without heap allocation.
bool contains_icase(std::string_view haystack, std::string_view needle);

}  // namespace vt
