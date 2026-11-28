#pragma once
// A frame is a grid of cells. Building it is pure; presenting it is separate.
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "compat/features.hpp"
#include "render/theme.hpp"

namespace vt {

struct Style {
  ColorRole fg{ColorRole::Default};
  ColorRole bg{ColorRole::Default};
  bool bold{false};

  friend bool operator==(const Style&, const Style&) = default;
};

struct Cell {
  std::string text{" "};
  Style style{};
  std::uint8_t width{1};
  bool continuation{false};

  friend bool operator==(const Cell&, const Cell&) = default;
};

class Frame {
 public:
  Frame(int width, int height);

  [[nodiscard]] int width() const { return width_; }
  [[nodiscard]] int height() const { return height_; }

  [[nodiscard]] Cell& at(int x, int y);
  [[nodiscard]] const Cell& at(int x, int y) const;

  void fill(Style style);
  void fill_rect(int x, int y, int width, int height, Style style);
  void put_text(int x, int y, std::string_view text, Style style);
  void hline(int x, int y, int length, Style style, bool ascii, char ascii_char = '-');
  void box(int x, int y, int width, int height, Style style, bool ascii);
  void bar(int x, int y, int length, double fraction, Style filled, Style empty, bool ascii);
  void sparkline(int x, int y, int length, std::span<const double> values, Style style,
                 bool ascii);

  [[nodiscard]] std::string to_text() const;
  [[nodiscard]] bool operator==(const Frame&) const = default;

 private:
  int width_{0};
  int height_{0};
  std::vector<Cell> cells_;
};

}  // namespace vt
