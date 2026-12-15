#pragma once







#include <array>
#include <cstdint>
#include <string_view>

namespace vt {

enum class ColorRole : std::uint8_t {
  Default = 0,
  Canvas,
  Dim,
  Ghost,
  Bright,
  Accent,
  Good,
  Warn,
  Critical,
  Header,
  Bar,
  BarEmpty,
  Border,
  Focus,
  Panel,
  Elevated,
  Selected,
  Heat0,
  Heat1,
  Heat2,
  Heat3,
  Heat4,
  Heat5,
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



const Theme& dark_theme();
const Theme& light_theme();
const Theme& tty16_theme();

inline constexpr int kThemeCount = 3;
inline constexpr std::string_view kThemeNames[kThemeCount] = {"dark", "light", "tty-16"};
const Theme& theme_at_index(int index);
int theme_index_by_name(std::string_view name);



[[nodiscard]] int heat_bucket(double percent);

}
