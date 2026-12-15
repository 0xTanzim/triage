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

void Frame::reset(int width, int height, Style fill_style) {
  if (width <= 0 || height <= 0) throw std::invalid_argument("frame must be non-empty");
  if (width != width_ || height != height_) {
    width_ = width;
    height_ = height;
    cells_.resize(static_cast<std::size_t>(width) * static_cast<std::size_t>(height));
  }
  fill(fill_style);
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
  Cell blank{};
  blank.style = style;
  std::fill(cells_.begin(), cells_.end(), blank);
}

void Frame::fill_rect(int x, int y, int width, int height, Style style) {
  const int y0 = std::max(0, y);
  const int y1 = std::min(height_, y + height);
  const int x0 = std::max(0, x);
  const int x1 = std::min(width_, x + width);
  if (x0 >= x1 || y0 >= y1) return;
  Cell blank{};
  blank.style = style;
  const std::size_t span = static_cast<std::size_t>(x1 - x0);
  for (int row = y0; row < y1; ++row) {
    std::fill_n(row_data(row) + x0, span, blank);
  }
}

void Frame::put_text(int x, int y, std::string_view text, Style style) {
  if (y < 0 || y >= height_) return;
  // Fast path: most dashboard text is ASCII. Writing one character per cell
  // avoids a UTF-8 decode and a substring allocation for every glyph. The
  // scan and the write share one pass: the first non-ASCII byte abandons the
  // partial write and the UTF-8 path below rewrites from x. Bytes past the
  // right edge are still scanned so a combining mark there keeps the UTF-8
  // path (and its attach-to-previous-cell behaviour).
  bool plain = true;
  int cursor = x;
  for (const char raw : text) {
    const unsigned char byte = static_cast<unsigned char>(raw);
    if (byte >= 0x80) {
      plain = false;
      break;
    }
    if (cursor >= 0 && cursor < width_) {
      // Untrusted data (process comm, mount names, command lines) must never
      // reach the terminal as a control byte. Defense in depth: even a caller
      // that forgot to sanitize cannot move the cursor or change colours.
      const char c = byte < 0x20 || byte == 0x7f ? '?' : raw;
      Cell& cell = at(cursor, y);
      cell.set_char(c);
      cell.style = style;
      cell.width = 1;
      cell.continuation = false;
    }
    ++cursor;
  }
  if (plain) return;
  std::size_t i = 0;
  cursor = x;
  while (i < text.size()) {
    const Utf8Unit unit = decode_at(text, i);
    const std::size_t bytes = unit.valid ? unit.bytes : 1;
    const bool control = unit.valid && (unit.cp < 0x20 || (unit.cp >= 0x7f && unit.cp < 0xa0));
    const int cell_width = control ? 1 : (unit.valid ? cp_width(unit.cp) : 1);

    if (cell_width == 0) {  // combining marks attach to the previous cell
      if (cursor > 0 && cursor - 1 < width_ && at(cursor - 1, y).len < Cell::kMaxUtf8) {
        at(cursor - 1, y).append_sv(text.substr(i, bytes));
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
    if (unit.valid && !control) {
      cell.set_sv(text.substr(i, bytes));
    } else {
      cell.set_char('?');
    }
    cell.style = style;
    cell.width = static_cast<std::uint8_t>(cell_width);
    cell.continuation = false;

    if (cell_width == 2 && cursor + 1 < width_) {
      Cell& next = at(cursor + 1, y);
      next.utf8 = {};
      next.len = 0;
      next.style = style;
      next.width = 0;
      next.continuation = true;
    }
    cursor += cell_width;
    i += bytes;
  }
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
    cell.set_sv(ascii ? (on ? "#" : "-") : (on ? "\u2588" : " "));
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
    if (ascii) cell.set_char(kAscii[level]);
    else cell.set_sv(kBlocks[level]);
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
      out.append(cell.text_view());
    }
    out.push_back('\n');
  }
  return out;
}

}  // namespace vt
