#pragma once
// A frame is a grid of cells. Building it is pure; presenting it is separate.
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>

#include "compat/attributes.hpp"
#include "compat/features.hpp"
#include "render/theme.hpp"

namespace vt {

struct Style {
  ColorRole fg{ColorRole::Default};
  ColorRole bg{ColorRole::Default};
  bool bold{false};

  friend bool operator==(const Style&, const Style&) = default;
};

struct alignas(16) Cell {
  static constexpr std::size_t kMaxUtf8 = 10;
  std::array<char, kMaxUtf8> utf8{' '};
  std::uint8_t len{1};
  std::uint8_t width{1};
  bool continuation{false};
  Style style{};

  [[nodiscard]] std::string_view text_view() const noexcept TRIAGE_LIFETIMEBOUND {
    return {utf8.data(), len};
  }
  void set_char(char c) noexcept {
    utf8 = {};
    utf8[0] = c;
    len = 1;
  }
  void set_sv(std::string_view sv) noexcept {
    const std::size_t n = std::min<std::size_t>(sv.size(), utf8.size());
    utf8 = {};
    if (n > 0) std::memcpy(utf8.data(), sv.data(), n);
    len = static_cast<std::uint8_t>(n);
  }
  void append_sv(std::string_view sv) noexcept {
    const std::size_t n = std::min<std::size_t>(sv.size(), utf8.size() - len);
    if (n > 0) std::memcpy(utf8.data() + len, sv.data(), n);
    len = static_cast<std::uint8_t>(len + n);
  }

  friend bool operator==(const Cell& a, const Cell& b) noexcept {
    return std::memcmp(&a, &b, sizeof(Cell)) == 0;
  }
};
static_assert(sizeof(Cell) == 16);
static_assert(std::is_nothrow_move_constructible_v<Cell>);

class Frame {
 public:
  Frame(int width, int height);

  [[nodiscard]] int width() const noexcept { return width_; }
  [[nodiscard]] int height() const noexcept { return height_; }

  [[nodiscard]] Cell& at(int x, int y) TRIAGE_LIFETIMEBOUND;
  [[nodiscard]] const Cell& at(int x, int y) const TRIAGE_LIFETIMEBOUND;
  [[nodiscard]] Cell* row_data(int y) noexcept TRIAGE_LIFETIMEBOUND {
    return cells_.data() + static_cast<std::size_t>(y) * static_cast<std::size_t>(width_);
  }
  [[nodiscard]] const Cell* row_data(int y) const noexcept TRIAGE_LIFETIMEBOUND {
    return cells_.data() + static_cast<std::size_t>(y) * static_cast<std::size_t>(width_);
  }

  void reset(int width, int height, Style fill_style);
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
