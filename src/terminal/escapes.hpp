#pragma once
// The single place that knows how escape sequences are spelled. Input parsing
// needs the same knowledge as output, so both live here.
#include <string_view>

namespace vt::esc {

inline constexpr char kEscape = '\x1b';
inline constexpr std::string_view kCsi = "\x1b[";
inline constexpr std::string_view kPasteStart = "\x1b[200~";
inline constexpr std::string_view kPasteEnd = "\x1b[201~";

}  // namespace vt::esc
