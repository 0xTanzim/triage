#include "render/theme.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <utility>

namespace vt {
namespace {

double channel(std::uint8_t v) {
  const double c = static_cast<double>(v) / 255.0;
  return c <= 0.03928 ? c / 12.92 : std::pow((c + 0.055) / 1.055, 2.4);
}

int quantize(std::uint8_t v) {
  if (v < 48) return 0;
  if (v < 115) return 1;
  return (static_cast<int>(v) - 35) / 40;
}

int to_ansi256(Rgb c) {
  const int r = quantize(c.r);
  const int g = quantize(c.g);
  const int b = quantize(c.b);
  return 16 + 36 * r + 6 * g + b;
}

int to_ansi16(Rgb c) {
  // Nearest of the standard 16-colour palette (xterm values).
  static constexpr Rgb palette[16] = {
      {0, 0, 0},       {205, 0, 0},     {0, 205, 0},     {205, 205, 0},
      {0, 0, 238},     {205, 0, 205},   {0, 205, 205},   {229, 229, 229},
      {127, 127, 127}, {255, 0, 0},     {0, 255, 0},     {255, 255, 0},
      {92, 92, 255},   {255, 0, 255},   {0, 255, 255},   {255, 255, 255}};
  int best = 0;
  double best_distance = 1e18;
  for (int i = 0; i < 16; ++i) {
    const double dr = static_cast<double>(c.r) - palette[i].r;
    const double dg = static_cast<double>(c.g) - palette[i].g;
    const double db = static_cast<double>(c.b) - palette[i].b;
    const double d = dr * dr + dg * dg + db * db;
    if (d < best_distance) {
      best_distance = d;
      best = i;
    }
  }
  return best;
}

void set(Theme& t, ColorRole role, Rgb rgb) {
  t.roles[std::to_underlying(role)] = rgb;
}

Rgb rgb(std::uint8_t r, std::uint8_t g, std::uint8_t b) { return Rgb{r, g, b}; }

// Dark Cockpit: the blueprint prototype's exact tokens (styles.css).
Theme make_dark() {
  Theme t;
  t.name = "dark";
  t.dark = true;
  t.background = rgb(0x0d, 0x10, 0x15);
  set(t, ColorRole::Canvas, t.background);
  set(t, ColorRole::Panel, rgb(0x10, 0x14, 0x1b));
  set(t, ColorRole::Elevated, rgb(0x15, 0x1a, 0x23));
  set(t, ColorRole::Selected, rgb(0x1c, 0x26, 0x35));
  set(t, ColorRole::Ghost, rgb(0x3c, 0x46, 0x57));
  set(t, ColorRole::Dim, rgb(0x78, 0x84, 0x96));
  set(t, ColorRole::Header, rgb(0x78, 0x84, 0x96));
  set(t, ColorRole::Default, rgb(0xdd, 0xe4, 0xee));
  set(t, ColorRole::Bright, rgb(0xf4, 0xf7, 0xfb));
  set(t, ColorRole::Accent, rgb(0x6a, 0xa2, 0xe8));
  set(t, ColorRole::Focus, rgb(0x6a, 0xa2, 0xe8));
  set(t, ColorRole::Good, rgb(0x5b, 0xb9, 0x8c));
  set(t, ColorRole::Warn, rgb(0xe2, 0xa9, 0x4b));
  set(t, ColorRole::Critical, rgb(0xe5, 0x64, 0x64));
  set(t, ColorRole::Bar, rgb(0x6a, 0xa2, 0xe8));
  set(t, ColorRole::BarEmpty, rgb(0x1b, 0x21, 0x2b));
  set(t, ColorRole::Border, rgb(0x3c, 0x46, 0x57));
  set(t, ColorRole::Heat0, rgb(0x19, 0x20, 0x2b));
  set(t, ColorRole::Heat1, rgb(0x26, 0x48, 0x69));
  set(t, ColorRole::Heat2, rgb(0x3b, 0x74, 0xad));
  set(t, ColorRole::Heat3, rgb(0x6a, 0xa2, 0xe8));
  set(t, ColorRole::Heat4, rgb(0xe2, 0xa9, 0x4b));
  set(t, ColorRole::Heat5, rgb(0xe5, 0x64, 0x64));
  return t;
}

// Light: the same architecture inverted, with every text role held to the
// 4.5:1 contrast bar against the light canvas.
Theme make_light() {
  Theme t;
  t.name = "light";
  t.dark = false;
  t.background = rgb(0xf7, 0xf9, 0xfb);
  set(t, ColorRole::Canvas, t.background);
  set(t, ColorRole::Panel, rgb(0xff, 0xff, 0xff));
  set(t, ColorRole::Elevated, rgb(0xee, 0xf2, 0xf6));
  set(t, ColorRole::Selected, rgb(0xdd, 0xe8, 0xf6));
  set(t, ColorRole::Ghost, rgb(0xa0, 0xab, 0xb8));
  set(t, ColorRole::Dim, rgb(0x5c, 0x67, 0x77));
  set(t, ColorRole::Header, rgb(0x5c, 0x67, 0x77));
  set(t, ColorRole::Default, rgb(0x1b, 0x22, 0x2c));
  set(t, ColorRole::Bright, rgb(0x0c, 0x10, 0x16));
  set(t, ColorRole::Accent, rgb(0x24, 0x63, 0xb8));
  set(t, ColorRole::Focus, rgb(0x24, 0x63, 0xb8));
  set(t, ColorRole::Good, rgb(0x1f, 0x7a, 0x4f));
  set(t, ColorRole::Warn, rgb(0x8f, 0x56, 0x00));
  set(t, ColorRole::Critical, rgb(0xc4, 0x2d, 0x2d));
  set(t, ColorRole::Bar, rgb(0x24, 0x63, 0xb8));
  set(t, ColorRole::BarEmpty, rgb(0xe7, 0xeb, 0xf0));
  set(t, ColorRole::Border, rgb(0xa0, 0xab, 0xb8));
  set(t, ColorRole::Heat0, rgb(0xe6, 0xec, 0xf2));
  set(t, ColorRole::Heat1, rgb(0xb8, 0xd2, 0xee));
  set(t, ColorRole::Heat2, rgb(0x6f, 0xa3, 0xdc));
  set(t, ColorRole::Heat3, rgb(0x24, 0x63, 0xb8));
  set(t, ColorRole::Heat4, rgb(0xb3, 0x6b, 0x00));
  set(t, ColorRole::Heat5, rgb(0xc4, 0x2d, 0x2d));
  return t;
}

// TTY-16: the ANSI palette only, for terminals that cannot do more. This is a
// deliberate compatibility face, not a degraded default.
Theme make_tty16() {
  Theme t;
  t.name = "tty-16";
  t.dark = true;
  t.background = rgb(0x00, 0x00, 0x00);
  set(t, ColorRole::Canvas, t.background);
  set(t, ColorRole::Panel, rgb(0x00, 0x00, 0x00));
  set(t, ColorRole::Elevated, rgb(0x11, 0x11, 0x11));
  set(t, ColorRole::Selected, rgb(0x00, 0x2b, 0x55));
  set(t, ColorRole::Ghost, rgb(0x55, 0x55, 0x55));
  set(t, ColorRole::Dim, rgb(0x99, 0x99, 0x99));
  set(t, ColorRole::Header, rgb(0x99, 0x99, 0x99));
  set(t, ColorRole::Default, rgb(0xe5, 0xe5, 0xe5));
  set(t, ColorRole::Bright, rgb(0xff, 0xff, 0xff));
  set(t, ColorRole::Accent, rgb(0x55, 0xaa, 0xff));
  set(t, ColorRole::Focus, rgb(0x55, 0xaa, 0xff));
  set(t, ColorRole::Good, rgb(0x55, 0xcc, 0x55));
  set(t, ColorRole::Warn, rgb(0xff, 0xff, 0x55));
  set(t, ColorRole::Critical, rgb(0xff, 0x55, 0x55));
  set(t, ColorRole::Bar, rgb(0x55, 0xaa, 0xff));
  set(t, ColorRole::BarEmpty, rgb(0x22, 0x22, 0x22));
  set(t, ColorRole::Border, rgb(0x44, 0x44, 0x44));
  set(t, ColorRole::Heat0, rgb(0x11, 0x11, 0x11));
  set(t, ColorRole::Heat1, rgb(0x00, 0x33, 0x66));
  set(t, ColorRole::Heat2, rgb(0x00, 0x55, 0xaa));
  set(t, ColorRole::Heat3, rgb(0x55, 0xaa, 0xff));
  set(t, ColorRole::Heat4, rgb(0xff, 0xff, 0x55));
  set(t, ColorRole::Heat5, rgb(0xff, 0x55, 0x55));
  return t;
}

}  // namespace

double relative_luminance(Rgb c) {
  return 0.2126 * channel(c.r) + 0.7152 * channel(c.g) + 0.0722 * channel(c.b);
}

double contrast_ratio(Rgb a, Rgb b) {
  const double la = relative_luminance(a);
  const double lb = relative_luminance(b);
  const double hi = std::max(la, lb);
  const double lo = std::min(la, lb);
  return (hi + 0.05) / (lo + 0.05);
}

Rgb Theme::rgb(ColorRole role) const {
  const auto idx = std::to_underlying(role);
  if (idx >= roles.size()) return roles[0];
  return roles[idx];
}

int Theme::ansi256(ColorRole role) const { return to_ansi256(rgb(role)); }
int Theme::ansi16(ColorRole role) const { return to_ansi16(rgb(role)); }

const Theme& dark_theme() {
  static const Theme theme = make_dark();
  return theme;
}

const Theme& light_theme() {
  static const Theme theme = make_light();
  return theme;
}

const Theme& tty16_theme() {
  static const Theme theme = make_tty16();
  return theme;
}

const Theme& default_theme() { return dark_theme(); }
const Theme& high_contrast_theme() { return tty16_theme(); }

const Theme* theme_by_name(std::string_view name) {
  if (name.empty() || name == "dark" || name == "default") return &dark_theme();
  if (name == "light") return &light_theme();
  if (name == "tty-16" || name == "ansi" || name == "high" || name == "high-contrast") {
    return &tty16_theme();
  }
  return nullptr;
}

const Theme& theme_at_index(int index) {
  switch (index) {
    case 1: return light_theme();
    case 2: return tty16_theme();
    default: return dark_theme();
  }
}

int theme_index_by_name(std::string_view name) {
  if (name == "light") return 1;
  if (name == "tty-16" || name == "ansi" || name == "high" || name == "high-contrast") return 2;
  return 0;
}

int heat_bucket(double percent) {
  if (!(percent > 0.0)) return 0;
  if (percent < 8.0) return 0;
  if (percent < 25.0) return 1;
  if (percent < 50.0) return 2;
  if (percent < 75.0) return 3;
  if (percent < 90.0) return 4;
  return 5;
}

}  // namespace vt
