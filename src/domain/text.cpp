#include "domain/text.hpp"

#include <algorithm>

namespace vt {
namespace {

bool in_range(char32_t cp, char32_t lo, char32_t hi) { return cp >= lo && cp <= hi; }

bool is_continuation(unsigned char b) { return (b & 0xC0U) == 0x80U; }

}

Utf8Unit decode_at(std::string_view s, std::size_t i) {
  Utf8Unit out{};
  if (i >= s.size()) return out;
  const auto b0 = static_cast<unsigned char>(s[i]);

  if (b0 < 0x80U) {
    out.cp = b0;
    out.bytes = 1;
    out.valid = true;
    return out;
  }

  auto cont = [&](std::size_t k) {
    return i + k < s.size() && is_continuation(static_cast<unsigned char>(s[i + k]));
  };

  if (b0 >= 0xC2U && b0 <= 0xDFU && cont(1)) {
    out.cp = (static_cast<char32_t>(b0 & 0x1FU) << 6) |
             (static_cast<char32_t>(s[i + 1]) & 0x3FU);
    out.bytes = 2;
    out.valid = true;
    return out;
  }
  if (b0 >= 0xE0U && b0 <= 0xEFU && cont(1) && cont(2)) {
    char32_t cp = (static_cast<char32_t>(b0 & 0x0FU) << 12) |
                  ((static_cast<char32_t>(s[i + 1]) & 0x3FU) << 6) |
                  (static_cast<char32_t>(s[i + 2]) & 0x3FU);
    if (cp >= 0x800 && !in_range(cp, 0xD800, 0xDFFF)) {
      out.cp = cp;
      out.bytes = 3;
      out.valid = true;
      return out;
    }
  }
  if (b0 >= 0xF0U && b0 <= 0xF4U && cont(1) && cont(2) && cont(3)) {
    char32_t cp = (static_cast<char32_t>(b0 & 0x07U) << 18) |
                  ((static_cast<char32_t>(s[i + 1]) & 0x3FU) << 12) |
                  ((static_cast<char32_t>(s[i + 2]) & 0x3FU) << 6) |
                  (static_cast<char32_t>(s[i + 3]) & 0x3FU);
    if (cp >= 0x10000 && cp <= 0x10FFFF) {
      out.cp = cp;
      out.bytes = 4;
      out.valid = true;
      return out;
    }
  }
  out.bytes = 1;
  out.valid = false;
  return out;
}

int cp_width(char32_t cp) {
  if (cp == 0) return 0;

  if (in_range(cp, 0x0300, 0x036F) || in_range(cp, 0x0483, 0x0489) ||
      in_range(cp, 0x0591, 0x05BD) || in_range(cp, 0x0610, 0x061A) ||
      in_range(cp, 0x064B, 0x065F) || cp == 0x0670 ||
      in_range(cp, 0x06D6, 0x06DC) || cp == 0x0E31 ||
      in_range(cp, 0x0E34, 0x0E3A) || in_range(cp, 0x1AB0, 0x1AFF) ||
      in_range(cp, 0x1DC0, 0x1DFF) || in_range(cp, 0x20D0, 0x20FF) ||
      in_range(cp, 0xFE20, 0xFE2F) || in_range(cp, 0x200B, 0x200F) ||
      in_range(cp, 0x2060, 0x2064) || cp == 0xFEFF || cp == 0x200D ||
      cp == 0xFE0E || cp == 0xFE0F) {
    return 0;
  }

  if (in_range(cp, 0x1100, 0x115F) || in_range(cp, 0x2E80, 0x303E) ||
      in_range(cp, 0x3041, 0x33FF) || in_range(cp, 0x3400, 0x4DBF) ||
      in_range(cp, 0x4E00, 0x9FFF) || in_range(cp, 0xA000, 0xA4CF) ||
      in_range(cp, 0xA960, 0xA97F) || in_range(cp, 0xAC00, 0xD7A3) ||
      in_range(cp, 0xF900, 0xFAFF) || in_range(cp, 0xFE10, 0xFE19) ||
      in_range(cp, 0xFE30, 0xFE6F) || in_range(cp, 0xFF00, 0xFF60) ||
      in_range(cp, 0xFFE0, 0xFFE6) || in_range(cp, 0x1F300, 0x1F64F) ||
      in_range(cp, 0x1F680, 0x1F6FF) || in_range(cp, 0x1F900, 0x1F9FF) ||
      in_range(cp, 0x20000, 0x3FFFD)) {
    return 2;
  }
  if (in_range(cp, 0x00A0, 0x00A0)) return 1;
  return 1;
}

int display_width(std::string_view s) {
  int width = 0;
  std::size_t i = 0;
  while (i < s.size()) {
    const auto b = static_cast<unsigned char>(s[i]);
    if (b < 0x80U) {
      if (b >= 0x20U && b != 0x7FU) ++width;
      ++i;
      continue;
    }
    const Utf8Unit u = decode_at(s, i);
    if (!u.valid) {
      ++i;
      continue;
    }
    if (u.cp >= 0x20 && u.cp != 0x7F) width += cp_width(u.cp);
    i += u.bytes;
  }
  return width;
}

std::string sanitize_for_display(std::string_view s) {
  std::string out;
  out.reserve(s.size());
  std::size_t i = 0;
  while (i < s.size()) {
    const Utf8Unit u = decode_at(s, i);
    if (!u.valid) {
      out.push_back('?');
      ++i;
      continue;
    }
    const bool control = u.cp < 0x20 || u.cp == 0x7F || in_range(u.cp, 0x80, 0x9F) ||
                         in_range(u.cp, 0x202A, 0x202E) || in_range(u.cp, 0x2066, 0x2069) ||
                         in_range(u.cp, 0x2060, 0x2064) || u.cp == 0x200E || u.cp == 0x200F ||
                         u.cp == 0x061C || u.cp == 0xFEFF || u.cp == 0x00AD;
    if (control) {
      out.push_back('?');
    } else {
      out.append(s.substr(i, u.bytes));
    }
    i += u.bytes;
  }
  return out;
}

std::string truncate_to_width(std::string_view s, int width,
                              std::string_view ellipsis) {
  if (width <= 0) return {};
  if (display_width(s) <= width) return std::string(s);

  const int ellipsis_width = display_width(ellipsis);
  const int target = width - ellipsis_width;
  if (target <= 0) {

    std::string out;
    int used = 0;
    std::size_t i = 0;
    while (i < s.size()) {
      const Utf8Unit u = decode_at(s, i);
      if (!u.valid) break;
      const int w = cp_width(u.cp);
      if (used + w > width) break;
      out.append(s.substr(i, u.bytes));
      used += w;
      i += u.bytes;
    }
    return out;
  }

  std::string out;
  int used = 0;
  std::size_t i = 0;
  while (i < s.size()) {
    const Utf8Unit u = decode_at(s, i);
    if (!u.valid) break;
    const int w = cp_width(u.cp);
    if (used + w > target) break;
    out.append(s.substr(i, u.bytes));
    used += w;
    i += u.bytes;
  }
  out.append(ellipsis);
  return out;
}

bool contains_icase(std::string_view haystack, std::string_view needle) {
  if (needle.empty()) return true;
  if (needle.size() > haystack.size()) return false;
  const auto lower = [](char ch) -> unsigned char {
    const auto c = static_cast<unsigned char>(ch);
    return (c >= 'A' && c <= 'Z') ? static_cast<unsigned char>(c + ('a' - 'A')) : c;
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

}
