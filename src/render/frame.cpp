#include "render/frame.hpp"

#include <algorithm>
#include <cmath>
#include <stdexcept>

#include "domain/text.hpp"

namespace vt {

Frame::Frame(int width, int height) : width_(width), height_(height) {
  if (width <= 0 || height <= 0) throw std::invalid_argument("frame must be non-empty");
  cells_.resize(static_cast<std::size_t>(width) * static_cast<std::size_t>(height));
}

Cell& Frame::at(int x, int y) {
  return cells_[static_cast<std::size_t>(y) * static_cast<std::size_t>(width_) +
                static_cast<std::size_t>(x)];
}

const Cell& Frame::at(int x, int y) const {
  return cells_[static_cast<std::size_t>(y) * static_cast<std::size_t>(width_) +
                static_cast<std::size_t>(x)];
}

void Frame::fill(Style style) {
  for (auto& cell : cells_) {
    cell.text = " ";
    cell.style = style;
    cell.width = 1;
    cell.continuation = false;
  }
}

void Frame::fill_rect(int x, int y, int width, int height, Style style) {
  for (int row = y; row < y + height; ++row) {
    if (row < 0 || row >= height_) continue;
    for (int col = x; col < x + width; ++col) {
      if (col < 0 || col >= width_) continue;
      Cell& cell = at(col, row);
      cell.text = " ";
      cell.style = style;
      cell.width = 1;
      cell.continuation = false;
    }
  }
}

void Frame::put_text(int x, int y, std::string_view text, Style style) {
  if (y < 0 || y >= height_) return;
  // Fast path: most dashboard text is ASCII. Writing one character per cell
  // avoids a UTF-8 decode and a substring allocation for every glyph.
  bool plain = true;
  for (const char raw : text) {
    if (static_cast<unsigned char>(raw) >= 0x80) {
      plain = false;
      break;
    }
  }
  if (plain) {
    int cursor = x;
    for (const char c : text) {
      if (cursor >= width_) break;
      if (cursor >= 0) {
        Cell& cell = at(cursor, y);
        cell.text.assign(1, c);
        cell.style = style;
        cell.width = 1;
        cell.continuation = false;
      }
      ++cursor;
    }
    return;
  }
  std::size_t i = 0;
  int cursor = x;
  while (i < text.size()) {
    const Utf8Unit unit = decode_at(text, i);
    const std::size_t bytes = unit.valid ? unit.bytes : 1;
    const int cell_width = unit.valid ? cp_width(unit.cp) : 1;

    if (cell_width == 0) {  // combining marks attach to the previous cell
      if (cursor > 0 && cursor - 1 < width_) {
        at(cursor - 1, y).text.append(text.substr(i, bytes));
      }
      i += bytes;
      continue;
    }
    if (cursor >= width_) break;
    if (cursor < 0) {
      cursor += cell_width;
      i += bytes;
      continue;
    }
    if (cursor + cell_width > width_) break;

    Cell& cell = at(cursor, y);
    cell.text = unit.valid ? std::string(text.substr(i, bytes)) : "?";
    cell.style = style;
    cell.width = static_cast<std::uint8_t>(cell_width);
    cell.continuation = false;

    if (cell_width == 2 && cursor + 1 < width_) {
      Cell& next = at(cursor + 1, y);
      next.text.clear();
      next.style = style;
      next.width = 0;
      next.continuation = true;
    }
    cursor += cell_width;
    i += bytes;
  }
}

void Frame::hline(int x, int y, int length, Style style, bool ascii, char ascii_char) {
  const std::string_view glyph = ascii ? std::string_view{} : "\u2500";
  for (int i = 0; i < length; ++i) {
    if (x + i < 0 || x + i >= width_ || y < 0 || y >= height_) continue;
    Cell& cell = at(x + i, y);
    cell.text = ascii ? std::string(1, ascii_char) : std::string(glyph);
    cell.style = style;
    cell.width = 1;
    cell.continuation = false;
  }
}

void Frame::box(int x, int y, int w, int h, Style style, bool ascii) {
  if (w < 2 || h < 2) return;
  const std::string tl = ascii ? "+" : "\u250c";
  const std::string tr = ascii ? "+" : "\u2510";
  const std::string bl = ascii ? "+" : "\u2514";
  const std::string br = ascii ? "+" : "\u2518";
  const std::string hz = ascii ? "-" : "\u2500";
  const std::string vt = ascii ? "|" : "\u2502";

  for (int i = 1; i < w - 1; ++i) {
    if (x + i >= 0 && x + i < width_) {
      if (y >= 0 && y < height_) { at(x + i, y).text = hz; at(x + i, y).style = style; }
      if (y + h - 1 >= 0 && y + h - 1 < height_) {
        at(x + i, y + h - 1).text = hz;
        at(x + i, y + h - 1).style = style;
      }
    }
  }
  for (int j = 1; j < h - 1; ++j) {
    if (y + j < 0 || y + j >= height_) continue;
    if (x >= 0 && x < width_) { at(x, y + j).text = vt; at(x, y + j).style = style; }
    if (x + w - 1 >= 0 && x + w - 1 < width_) {
      at(x + w - 1, y + j).text = vt;
      at(x + w - 1, y + j).style = style;
    }
  }
  put_text(x, y, tl, style);
  put_text(x + w - 1, y, tr, style);
  put_text(x, y + h - 1, bl, style);
  put_text(x + w - 1, y + h - 1, br, style);
}

void Frame::bar(int x, int y, int length, double fraction, Style filled, Style empty,
                bool ascii) {
  if (length <= 0) return;
  const double clamped = std::clamp(fraction, 0.0, 1.0);
  // A nonzero value always lights at least one cell: at 8% on a four-cell track
  // rounding gives zero, and a blank bar next to "8%" contradicts the number.
  // Exact zero stays empty — the honesty rule is about zero, not about small
  // values. NaN compares false here and also yields an empty bar.
  const int filled_cells =
      clamped > 0.0
          ? std::clamp(
                static_cast<int>(std::lround(clamped * static_cast<double>(length))), 1, length)
          : 0;
  // The unfilled part is a solid strip painted in the empty colour's own
  // background, not a faint shade glyph: the gauge keeps a visible track, so a
  // short bar reads as a short bar rather than as a floating stub. In a
  // terminal with no colour support the strip disappears and the numeric
  // value stays authoritative.
  Style track = empty;
  if (track.bg == ColorRole::Default) track.bg = track.fg;
  for (int i = 0; i < length; ++i) {
    if (x + i < 0 || x + i >= width_ || y < 0 || y >= height_) continue;
    Cell& cell = at(x + i, y);
    const bool on = i < filled_cells;
    cell.text = ascii ? (on ? "#" : "-") : (on ? "\u2588" : " ");
    cell.style = on ? filled : (ascii ? empty : track);
    cell.width = 1;
    cell.continuation = false;
  }
}

void Frame::sparkline(int x, int y, int length, std::span<const double> values, Style style,
                      bool ascii) {
  static constexpr std::string_view kBlocks[] = {"\u2581", "\u2582", "\u2583", "\u2584",
                                                 "\u2585", "\u2586", "\u2587", "\u2588"};
  static constexpr std::string_view kAscii = "._-~=*#@";
  const std::size_t count = std::min<std::size_t>(values.size(), static_cast<std::size_t>(length));
  const std::size_t offset = static_cast<std::size_t>(length) - count;
  for (std::size_t i = 0; i < count; ++i) {
    const double v = std::clamp(values[i], 0.0, 1.0);
    const auto level = static_cast<std::size_t>(std::lround(v * 7.0));
    if (x + static_cast<int>(offset + i) >= width_) break;
    if (y < 0 || y >= height_) break;
    Cell& cell = at(x + static_cast<int>(offset + i), y);
    cell.text = ascii ? std::string(1, kAscii[level]) : std::string(kBlocks[level]);
    cell.style = style;
    cell.width = 1;
    cell.continuation = false;
  }
}

std::string Frame::to_text() const {
  std::string out;
  out.reserve(static_cast<std::size_t>(width_ + 1) * static_cast<std::size_t>(height_));
  for (int y = 0; y < height_; ++y) {
    for (int x = 0; x < width_; ++x) {
      const Cell& cell = at(x, y);
      if (cell.continuation) continue;
      out.append(cell.text);
    }
    out.push_back('\n');
  }
  return out;
}

}  // namespace vt
