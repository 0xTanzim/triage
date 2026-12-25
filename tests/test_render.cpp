#include <algorithm>
#include <cmath>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "harness.hpp"
#include "render/frame.hpp"
#include "render/theme.hpp"
#include "terminal/capabilities.hpp"
#include "terminal/driver.hpp"

using namespace vt;

VT_TEST(frame_dimensions_and_text) {
  Frame frame(10, 3);
  frame.fill(Style{});
  frame.put_text(0, 0, "hello", Style{});
  VT_CHECK_EQ(frame.width(), 10);
  VT_CHECK_EQ(frame.height(), 3);
  const auto text = frame.to_text();
  VT_CHECK_EQ(text.substr(0, 5), std::string{"hello"});
  VT_CHECK_EQ(text.substr(5, 1), std::string{" "});
}

VT_TEST(frame_truncates_at_the_edge) {
  Frame frame(4, 1);
  frame.fill(Style{});
  frame.put_text(0, 0, "abcdef", Style{});
  VT_CHECK_EQ(frame.to_text(), std::string{"abcd\n"});
}

VT_TEST(frame_wide_glyph_occupies_two_cells) {
  Frame frame(4, 1);
  frame.fill(Style{});
  frame.put_text(0, 0, "\u6f22x", Style{});
  VT_CHECK(frame.at(0, 0).width == 2);
  VT_CHECK(frame.at(1, 0).continuation);
  VT_CHECK_EQ(frame.at(2, 0).text_view(), std::string_view{"x"});
  VT_CHECK_EQ(frame.at(3, 0).text_view(), std::string_view{" "});
}

VT_TEST(frame_does_not_split_a_wide_glyph) {
  Frame frame(3, 1);
  frame.fill(Style{});
  frame.put_text(2, 0, "\u6f22", Style{});
  VT_CHECK(frame.at(2, 0).continuation || frame.at(2, 0).text_view() == " ");
}

VT_TEST(frame_sparkline_maps_levels) {
  Frame frame(4, 1);
  frame.fill(Style{});
  const std::vector<double> values{0.0, 0.5, 1.0};
  frame.sparkline(0, 0, 4, values, Style{}, false);
  VT_CHECK_EQ(frame.at(1, 0).text_view(), std::string_view{"\u2581"});
  VT_CHECK_EQ(frame.at(2, 0).text_view(), std::string_view{"\u2585"});
  VT_CHECK_EQ(frame.at(3, 0).text_view(), std::string_view{"\u2588"});
}

namespace {

double wcag_channel(std::uint8_t v) {
  const double c = static_cast<double>(v) / 255.0;
  return c <= 0.03928 ? c / 12.92 : std::pow((c + 0.055) / 1.055, 2.4);
}

double wcag_luminance(Rgb c) {
  return 0.2126 * wcag_channel(c.r) + 0.7152 * wcag_channel(c.g) + 0.0722 * wcag_channel(c.b);
}

double wcag_contrast(Rgb a, Rgb b) {
  const double la = wcag_luminance(a);
  const double lb = wcag_luminance(b);
  return (std::max(la, lb) + 0.05) / (std::min(la, lb) + 0.05);
}

}

VT_TEST(theme_contrast_meets_targets) {

  static constexpr ColorRole kTextRoles[] = {
      ColorRole::Default, ColorRole::Dim,  ColorRole::Accent, ColorRole::Good,
      ColorRole::Warn,    ColorRole::Critical, ColorRole::Header, ColorRole::Focus};
  const Theme* themes[] = {&dark_theme(), &light_theme(), &tty16_theme()};
  for (const Theme* theme : themes) {
    for (const ColorRole role : kTextRoles) {
      const double ratio = wcag_contrast(theme->rgb(role), theme->background);
      VT_CHECK(ratio >= 4.5);
    }
    VT_CHECK(wcag_contrast(theme->rgb(ColorRole::Border), theme->background) >= 1.8);
    VT_CHECK_EQ(theme->rgb(ColorRole::Canvas).r, theme->background.r);
    VT_CHECK_EQ(theme->rgb(ColorRole::Canvas).g, theme->background.g);
    VT_CHECK_EQ(theme->rgb(ColorRole::Canvas).b, theme->background.b);
  }
}

VT_TEST(style_encoding_paints_the_canvas_not_the_text_role) {

  const EnvView env{[](std::string_view key) -> std::optional<std::string> {
    if (key == "COLORTERM") return std::string{"truecolor"};
    if (key == "TERM") return std::string{"xterm"};
    return std::nullopt;
  }};
  const auto caps = detect_capabilities(env, true, 80, 24);
  const std::string body = encode_style(dark_theme(), caps, Style{ColorRole::Default});
  const std::string canvas =
      encode_style(dark_theme(), caps, Style{ColorRole::Default, ColorRole::Canvas});
  VT_CHECK(body.find("48;2;13;16;21") != std::string::npos);
  VT_CHECK(body.find("38;2;221;228;238") != std::string::npos);
  VT_CHECK_EQ(body, canvas);
  const auto& light = light_theme();
  const std::string light_body = encode_style(light, caps, Style{ColorRole::Default});
  VT_CHECK(light_body.find("48;2;247;249;251") != std::string::npos);
  VT_CHECK(light_body.find("38;2;27;34;44") != std::string::npos);
}

VT_TEST(theme_cycle_helpers) {
  VT_CHECK_EQ(kThemeCount, 3);
  VT_CHECK(&theme_at_index(0) == &dark_theme());
  VT_CHECK(&theme_at_index(1) == &light_theme());
  VT_CHECK(&theme_at_index(2) == &tty16_theme());
  VT_CHECK(&theme_at_index(7) == &dark_theme());
  VT_CHECK(&theme_at_index(-3) == &dark_theme());
  VT_CHECK_EQ(theme_index_by_name("light"), 1);
  VT_CHECK_EQ(theme_index_by_name("bogus"), 0);
}

VT_TEST(theme_ansi_palette_is_in_range) {
  const auto& theme = dark_theme();
  for (int i = 0; i < static_cast<int>(ColorRole::Count); ++i) {
    const auto role = static_cast<ColorRole>(i);
    VT_CHECK(theme.ansi256(role) >= 16);
    VT_CHECK(theme.ansi256(role) <= 255);
    VT_CHECK(theme.ansi16(role) >= 0);
    VT_CHECK(theme.ansi16(role) <= 15);
  }
}

VT_TEST(frame_sanitizes_control_bytes_from_untrusted_text) {
  Frame frame(24, 1);
  frame.fill(Style{});
  frame.put_text(0, 0, "safe\x1b[2J\x07name", Style{});
  const std::string text = frame.to_text();
  VT_CHECK(text.find('\x1b') == std::string::npos);
  VT_CHECK(text.find('\x07') == std::string::npos);
  VT_CHECK(text.starts_with("safe?[2J?name"));
}

VT_TEST(frame_sanitizes_bidi_controls_from_untrusted_text) {
  Frame frame(24, 1);
  frame.fill(Style{});
  frame.put_text(0, 0, "a\u202eb\u2066c", Style{});
  const std::string text = frame.to_text();
  VT_CHECK(text.find("\u202e") == std::string::npos);
  VT_CHECK(text.find("\u2066") == std::string::npos);
  VT_CHECK(text.starts_with("a?b?c"));
}
