#pragma once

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


int cp_width(char32_t cp);

int display_width(std::string_view s);



std::string sanitize_for_display(std::string_view s);

std::string truncate_to_width(std::string_view s, int width,
                              std::string_view ellipsis = "\u2026");


bool contains_icase(std::string_view haystack, std::string_view needle);

}
