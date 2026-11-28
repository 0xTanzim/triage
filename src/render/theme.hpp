#pragma once
// Colour roles, not raw colours. Renderers ask for a role; the theme and the
// terminal capability decide what that becomes.
#include <array>
#include <cstdint>
#include <string_view>

namespace vt {

enum class ColorRole : std::uint8_t {
  Default = 0,
  Canvas,
  Dim,
  Accent,
  Good,
  Warn,
  Critical,
  Header,
  Bar,
  BarEmpty,
  Border,
  Focus,
  Count,
};

struct Rgb {
  std::uint8_t r{0}, g{0}, b{0};
};

[[nodiscard]] double relative_luminance(Rgb c);
[[nodiscard]] double contrast_ratio(Rgb a, Rgb b);

enum class ColorDepth : std::uint8_t { None, Ansi16, Ansi256, TrueColor };

struct Theme {
  std::string_view name;
  Rgb background{};
  bool dark{true};
  std::array<Rgb, static_cast<std::size_t>(ColorRole::Count)> roles{};

  [[nodiscard]] Rgb rgb(ColorRole role) const;
  [[nodiscard]] int ansi256(ColorRole role) const;
  [[nodiscard]] int ansi16(ColorRole role) const;
};

const Theme& default_theme();
const Theme& light_theme();
const Theme& high_contrast_theme();
const Theme* theme_by_name(std::string_view name);

// The dashboard's `t` key cycles through these in order. The monitor accepts a
// starting theme by name; an unknown name keeps the default. One list feeds
// the names, the CLI validation and the index helpers.
inline constexpr int kThemeCount = 3;
inline constexpr std::string_view kThemeNames[kThemeCount] = {"default", "light",
                                                              "high-contrast"};
const Theme& theme_at_index(int index);
int theme_index_by_name(std::string_view name);

}  // namespace vt
