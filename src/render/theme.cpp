#include "render/theme.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>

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

Theme make_default() {
  Theme t;
  t.name = "default";
  t.background = Rgb{16, 16, 20};
  t.dark = true;
  t.roles[static_cast<std::size_t>(ColorRole::Canvas)] = t.background;
  t.roles[static_cast<std::size_t>(ColorRole::Default)] = Rgb{208, 208, 216};
  t.roles[static_cast<std::size_t>(ColorRole::Dim)] = Rgb{128, 128, 140};
  t.roles[static_cast<std::size_t>(ColorRole::Accent)] = Rgb{86, 197, 255};
  t.roles[static_cast<std::size_t>(ColorRole::Good)] = Rgb{110, 215, 140};
  t.roles[static_cast<std::size_t>(ColorRole::Warn)] = Rgb{235, 190, 90};
  t.roles[static_cast<std::size_t>(ColorRole::Critical)] = Rgb{245, 105, 105};
  t.roles[static_cast<std::size_t>(ColorRole::Header)] = Rgb{235, 235, 245};
  t.roles[static_cast<std::size_t>(ColorRole::Bar)] = Rgb{86, 197, 255};
  t.roles[static_cast<std::size_t>(ColorRole::BarEmpty)] = Rgb{58, 58, 68};
  t.roles[static_cast<std::size_t>(ColorRole::Border)] = Rgb{70, 70, 84};
  t.roles[static_cast<std::size_t>(ColorRole::Focus)] = Rgb{255, 255, 255};
  return t;
}

Theme make_high_contrast() {
  Theme t;
  t.name = "high-contrast";
  t.background = Rgb{0, 0, 0};
  t.dark = true;
  t.roles[static_cast<std::size_t>(ColorRole::Canvas)] = t.background;
  t.roles[static_cast<std::size_t>(ColorRole::Default)] = Rgb{255, 255, 255};
  t.roles[static_cast<std::size_t>(ColorRole::Dim)] = Rgb{190, 190, 190};
  t.roles[static_cast<std::size_t>(ColorRole::Accent)] = Rgb{0, 255, 255};
  t.roles[static_cast<std::size_t>(ColorRole::Good)] = Rgb{0, 255, 0};
  t.roles[static_cast<std::size_t>(ColorRole::Warn)] = Rgb{255, 255, 0};
  t.roles[static_cast<std::size_t>(ColorRole::Critical)] = Rgb{255, 80, 80};
  t.roles[static_cast<std::size_t>(ColorRole::Header)] = Rgb{255, 255, 255};
  t.roles[static_cast<std::size_t>(ColorRole::Bar)] = Rgb{0, 255, 255};
  t.roles[static_cast<std::size_t>(ColorRole::BarEmpty)] = Rgb{90, 90, 90};
  t.roles[static_cast<std::size_t>(ColorRole::Border)] = Rgb{160, 160, 160};
  t.roles[static_cast<std::size_t>(ColorRole::Focus)] = Rgb{255, 255, 255};
  return t;
}

// Dark text on a light canvas. Every text role is held to the same 4.5:1 bar
// the tests enforce for the other themes; the palette is deliberately muted so
// accents still read against an off-white background.
Theme make_light() {
  Theme t;
  t.name = "light";
  t.background = Rgb{241, 242, 246};
  t.dark = false;
  t.roles[static_cast<std::size_t>(ColorRole::Canvas)] = t.background;
  t.roles[static_cast<std::size_t>(ColorRole::Default)] = Rgb{52, 54, 72};
  t.roles[static_cast<std::size_t>(ColorRole::Dim)] = Rgb{96, 98, 112};
  t.roles[static_cast<std::size_t>(ColorRole::Accent)] = Rgb{10, 95, 190};
  t.roles[static_cast<std::size_t>(ColorRole::Good)] = Rgb{21, 120, 60};
  t.roles[static_cast<std::size_t>(ColorRole::Warn)] = Rgb{140, 94, 10};
  t.roles[static_cast<std::size_t>(ColorRole::Critical)] = Rgb{178, 34, 34};
  t.roles[static_cast<std::size_t>(ColorRole::Header)] = Rgb{28, 30, 44};
  t.roles[static_cast<std::size_t>(ColorRole::Bar)] = Rgb{10, 95, 190};
  t.roles[static_cast<std::size_t>(ColorRole::BarEmpty)] = Rgb{198, 200, 208};
  t.roles[static_cast<std::size_t>(ColorRole::Border)] = Rgb{104, 107, 120};
  t.roles[static_cast<std::size_t>(ColorRole::Focus)] = Rgb{0, 0, 0};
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
  const auto idx = static_cast<std::size_t>(role);
  if (idx >= roles.size()) return roles[0];
  return roles[idx];
}

int Theme::ansi256(ColorRole role) const { return to_ansi256(rgb(role)); }
int Theme::ansi16(ColorRole role) const { return to_ansi16(rgb(role)); }

const Theme& default_theme() {
  static const Theme theme = make_default();
  return theme;
}

const Theme& light_theme() {
  static const Theme theme = make_light();
  return theme;
}

const Theme& high_contrast_theme() {
  static const Theme theme = make_high_contrast();
  return theme;
}

const Theme* theme_by_name(std::string_view name) {
  if (name.empty()) return &default_theme();
  for (int index = 0; index < kThemeCount; ++index) {
    if (name == kThemeNames[index]) return &theme_at_index(index);
  }
  if (name == "high") return &high_contrast_theme();
  return nullptr;
}

const Theme& theme_at_index(int index) {
  if (index == 1) return light_theme();
  if (index == 2) return high_contrast_theme();
  return default_theme();  // anything out of range stays on the safe default
}

int theme_index_by_name(std::string_view name) {
  for (int index = 0; index < kThemeCount; ++index) {
    if (name == kThemeNames[index]) return index;
  }
  // The short alias is accepted by the lookup, while the CLI validates the
  // canonical names from kThemeNames only.
  if (name == "high") return 2;
  return 0;
}

}  // namespace vt
