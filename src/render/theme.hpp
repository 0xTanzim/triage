#pragma once
// Colour roles, not raw colours. Renderers ask for a role; the theme and the
// terminal capability decide what that becomes.
//
// The v2 cockpit palette follows the blueprint's four-tier luminance model:
// Ghost (chrome/zero values) -> Muted (labels) -> Ink (values) -> Bright
// (headlines), plus semantic signal roles. The heat ramp is part of the theme
// so the CPU matrix never hardcodes RGB values in the widget layer.
#include <array>
#include <cstdint>
#include <string_view>

namespace vt {

enum class ColorRole : std::uint8_t {
  Default = 0,  // Ink: primary values
  Canvas,       // terminal background
  Dim,          // Muted: column headers and secondary metadata
  Ghost,        // chrome, zero values, unit suffixes
  Bright,       // brand, top-level title, alert headlines
  Accent,       // focus ring, selection, active lens
  Good,         // nominal / running / UP
  Warn,         // warning thresholds, order lock, replay
  Critical,     // critical thresholds, D state, thermal alerts
  Header,       // panel titles (Muted unless focused)
  Bar,          // gauge fill
  BarEmpty,     // gauge track
  Border,       // unfocused panel border
  Focus,        // focused panel border
  Panel,        // panel background
  Elevated,     // topbar/footer/overlay background
  Selected,     // selected row background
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

// Dark Cockpit is the product default. Light and TTY-16 are the other two
// faces of the same design system, not ad-hoc recolours.
const Theme& dark_theme();
const Theme& light_theme();
const Theme& tty16_theme();
// Compatibility names kept while the v1 surface is removed.
const Theme& default_theme();
const Theme& high_contrast_theme();
const Theme* theme_by_name(std::string_view name);

inline constexpr int kThemeCount = 3;
inline constexpr std::string_view kThemeNames[kThemeCount] = {"dark", "light", "tty-16"};
const Theme& theme_at_index(int index);
int theme_index_by_name(std::string_view name);

// The heat ramp index for a core percentage. Exposed for the CPU widget and
// its tests so the bucket boundaries live in one place.
[[nodiscard]] int heat_bucket(double percent);

}  // namespace vt
