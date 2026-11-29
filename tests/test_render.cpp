#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "harness.hpp"
#include "render/frame.hpp"
#include "render/layout.hpp"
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
  VT_CHECK_EQ(frame.at(2, 0).text, std::string{"x"});
  VT_CHECK_EQ(frame.at(3, 0).text, std::string{" "});
}

VT_TEST(frame_does_not_split_a_wide_glyph) {
  Frame frame(3, 1);
  frame.fill(Style{});
  frame.put_text(2, 0, "\u6f22", Style{});
  VT_CHECK(frame.at(2, 0).continuation || frame.at(2, 0).text == " ");
}

VT_TEST(frame_bar_fills_proportionally) {
  Frame frame(10, 1);
  frame.fill(Style{});
  frame.bar(0, 0, 10, 0.5, Style{ColorRole::Bar}, Style{ColorRole::BarEmpty}, false);
  int filled = 0;
  for (int x = 0; x < 10; ++x) {
    if (frame.at(x, 0).style.fg == ColorRole::Bar) ++filled;
  }
  VT_CHECK_EQ(filled, 5);
}

VT_TEST(frame_bar_track_paints_a_solid_background) {
  // The unfilled part of a bar is a filled strip, not a faint glyph: without
  // it a short bar reads as a floating stub with no scale.
  Frame frame(10, 1);
  frame.fill(Style{});
  frame.bar(0, 0, 10, 0.3, Style{ColorRole::Bar}, Style{ColorRole::BarEmpty}, false);
  VT_CHECK_EQ(frame.at(0, 0).text, std::string{"\u2588"});
  VT_CHECK_EQ(frame.at(9, 0).text, std::string{" "});
  VT_CHECK(frame.at(9, 0).style.bg == ColorRole::BarEmpty);
}

VT_TEST(frame_bar_nonzero_always_lights_at_least_one_cell) {
  // A value and its bar must never disagree about whether the value is zero.
  // lround(0.08 * 4) is 0, which used to paint a blank bar beside "8%".
  struct Case {
    double fraction;
    int length;
    int filled;
  };
  const Case cases[] = {
      {0.0, 4, 0}, {0.01, 4, 1}, {0.08, 4, 1}, {0.5, 4, 2}, {1.0, 4, 4},
      {0.0, 11, 0}, {0.01, 11, 1}, {0.08, 11, 1}, {0.5, 11, 6}, {1.0, 11, 11},
  };
  for (const bool ascii : {false, true}) {
    for (const auto& c : cases) {
      Frame frame(c.length, 2);
      frame.fill(Style{});
      frame.bar(0, 0, c.length, c.fraction, Style{ColorRole::Bar}, Style{ColorRole::BarEmpty},
                ascii);
      const std::string on = ascii ? std::string{"#"} : std::string{"\u2588"};
      int filled = 0;
      for (int x = 0; x < c.length; ++x) {
        if (frame.at(x, 0).text == on) ++filled;
      }
      VT_CHECK_EQ(filled, c.filled);
      VT_CHECK((c.fraction == 0.0) == (filled == 0));  // zero and empty agree
    }
  }
}

VT_TEST(frame_bar_clamps_out_of_range_and_nan_fractions) {
  Frame frame(4, 1);
  frame.fill(Style{});
  frame.bar(0, 0, 4, -0.5, Style{ColorRole::Bar}, Style{ColorRole::BarEmpty}, false);
  VT_CHECK_EQ(frame.at(0, 0).text, std::string{" "});  // negative is not a value
  frame.bar(0, 0, 4, 2.0, Style{ColorRole::Bar}, Style{ColorRole::BarEmpty}, false);
  VT_CHECK_EQ(frame.at(3, 0).text, std::string{"\u2588"});  // over 100% saturates
  const double nan = std::numeric_limits<double>::quiet_NaN();
  frame.fill(Style{});
  frame.bar(0, 0, 4, nan, Style{ColorRole::Bar}, Style{ColorRole::BarEmpty}, false);
  VT_CHECK_EQ(frame.at(0, 0).text, std::string{" "});
}

VT_TEST(frame_sparkline_maps_levels) {
  Frame frame(4, 1);
  frame.fill(Style{});
  const std::vector<double> values{0.0, 0.5, 1.0};
  frame.sparkline(0, 0, 4, values, Style{}, false);
  VT_CHECK_EQ(frame.at(1, 0).text, std::string{"\u2581"});
  VT_CHECK_EQ(frame.at(2, 0).text, std::string{"\u2585"});
  VT_CHECK_EQ(frame.at(3, 0).text, std::string{"\u2588"});
}

VT_TEST(frame_ascii_mode_emits_ascii_only) {
  Frame frame(8, 4);
  frame.fill(Style{});
  frame.box(0, 0, 8, 4, Style{}, true);
  const auto text = frame.to_text();
  for (const char c : text) VT_CHECK(static_cast<unsigned char>(c) < 0x80);
}

VT_TEST(layout_splits_weights_and_remainder) {
  const Box area{0, 0, 80, 24};
  const SplitSpec specs[] = {{-1, 1}, {-1, 2}};
  const auto boxes = split_rows(area, specs);
  VT_CHECK_EQ(boxes.size(), std::size_t{2});
  VT_CHECK_EQ(boxes[0].h + boxes[1].h, 24);
  VT_CHECK_EQ(boxes[0].y, 0);
  VT_CHECK_EQ(boxes[1].y, boxes[0].h);
  VT_CHECK(boxes[0].h <= boxes[1].h);
}

VT_TEST(layout_fixed_and_flexible) {
  const Box area{0, 0, 100, 30};
  const SplitSpec specs[] = {{2, 0}, {-1, 1}, {3, 0}};
  const auto boxes = split_rows(area, specs);
  VT_CHECK_EQ(boxes[0].h, 2);
  VT_CHECK_EQ(boxes[1].h, 25);
  VT_CHECK_EQ(boxes[2].h, 3);
}

VT_TEST(layout_handles_tiny_and_zero_areas) {
  const Box area{0, 0, 0, 0};
  const SplitSpec specs[] = {{-1, 1}, {-1, 1}};
  const auto boxes = split_rows(area, specs);
  VT_CHECK_EQ(boxes[0].h, 0);
  VT_CHECK_EQ(boxes[1].h, 0);

  const Box small{0, 0, 3, 2};
  const auto columns = split_cols(small, specs);
  VT_CHECK_EQ(columns[0].w + columns[1].w, 3);
}

VT_TEST(layout_inset_never_goes_negative) {
  const Box b{0, 0, 4, 4};
  const auto inner = inset(b, 5);
  VT_CHECK_EQ(inner.w, 0);
  VT_CHECK_EQ(inner.h, 0);
}

VT_TEST(theme_contrast_meets_targets) {
  // The dashboard paints every theme's declared background as its canvas, so
  // text roles must clear 4.5:1 against it for every theme. Canvas, the bars
  // and the border are paint or structure, not text, and get a visibility bar
  // of their own instead.
  static constexpr ColorRole kTextRoles[] = {
      ColorRole::Default, ColorRole::Dim,  ColorRole::Accent, ColorRole::Good,
      ColorRole::Warn,    ColorRole::Critical, ColorRole::Header, ColorRole::Focus};
  const Theme* themes[] = {&default_theme(), &light_theme(), &high_contrast_theme()};
  for (const Theme* theme : themes) {
    for (const ColorRole role : kTextRoles) {
      const double ratio = contrast_ratio(theme->rgb(role), theme->background);
      VT_CHECK(ratio >= 4.5);
    }
    VT_CHECK(contrast_ratio(theme->rgb(ColorRole::Border), theme->background) >= 1.8);
    VT_CHECK_EQ(theme->rgb(ColorRole::Canvas).r, theme->background.r);
    VT_CHECK_EQ(theme->rgb(ColorRole::Canvas).g, theme->background.g);
    VT_CHECK_EQ(theme->rgb(ColorRole::Canvas).b, theme->background.b);
  }
}

VT_TEST(style_encoding_paints_the_canvas_not_the_text_role) {
  // Regression: the renderer once used the near-white body-text colour as the
  // canvas paint, leaving every Default-fg row the same colour as the panel
  // behind it (contrast 1.0:1). A default background must resolve to the
  // theme's canvas, never to the Default text colour.
  const EnvView env{[](std::string_view key) -> std::optional<std::string> {
    if (key == "COLORTERM") return std::string{"truecolor"};
    if (key == "TERM") return std::string{"xterm"};
    return std::nullopt;
  }};
  const auto caps = detect_capabilities(env, true, 80, 24);
  const std::string body = encode_style(default_theme(), caps, Style{ColorRole::Default});
  const std::string canvas =
      encode_style(default_theme(), caps, Style{ColorRole::Default, ColorRole::Canvas});
  VT_CHECK(body.find("48;2;16;16;20") != std::string::npos);   // canvas, not 208;208;216
  VT_CHECK(body.find("208;208;216") == std::string::npos || body.find("38;2;208;208;216") != std::string::npos);
  VT_CHECK_EQ(body, canvas);  // explicit Canvas bg matches the default mapping
  const auto& light = light_theme();
  const std::string light_body = encode_style(light, caps, Style{ColorRole::Default});
  VT_CHECK(light_body.find("48;2;241;242;246") != std::string::npos);
  VT_CHECK(light_body.find("38;2;52;54;72") != std::string::npos);
}

VT_TEST(theme_cycle_helpers) {
  VT_CHECK_EQ(kThemeCount, 3);
  VT_CHECK(&theme_at_index(0) == &default_theme());
  VT_CHECK(&theme_at_index(1) == &light_theme());
  VT_CHECK(&theme_at_index(2) == &high_contrast_theme());
  VT_CHECK(&theme_at_index(7) == &default_theme());   // clamped, never out of range
  VT_CHECK(&theme_at_index(-3) == &default_theme());
  VT_CHECK_EQ(theme_index_by_name("default"), 0);
  VT_CHECK_EQ(theme_index_by_name("light"), 1);
  VT_CHECK_EQ(theme_index_by_name("high-contrast"), 2);
  VT_CHECK_EQ(theme_index_by_name("high"), 2);
  VT_CHECK_EQ(theme_index_by_name("bogus"), 0);
}

VT_TEST(theme_lookup_by_name) {
  VT_CHECK(theme_by_name("default") == &default_theme());
  VT_CHECK(theme_by_name("high-contrast") == &high_contrast_theme());
  VT_CHECK(theme_by_name("nope") == nullptr);
}

VT_TEST(theme_ansi_palette_is_in_range) {
  const auto& theme = default_theme();
  for (int i = 0; i < static_cast<int>(ColorRole::Count); ++i) {
    const auto role = static_cast<ColorRole>(i);
    VT_CHECK(theme.ansi256(role) >= 16);
    VT_CHECK(theme.ansi256(role) <= 255);
    VT_CHECK(theme.ansi16(role) >= 0);
    VT_CHECK(theme.ansi16(role) <= 15);
  }
}
