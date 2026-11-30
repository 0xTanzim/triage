#include "terminal/driver.hpp"

#include <unistd.h>

#include <cerrno>
#include <format>

namespace vt {
namespace {

void append_cup(std::string& out, int x, int y) {
  out.append(std::format("\x1b[{};{}H", y + 1, x + 1));
}

void append_color(std::string& out, const Theme& theme, const Capabilities& caps,
                  ColorRole role, bool foreground) {
  // The dashboard owns its canvas: a default background means the theme's
  // declared background, not the terminal's. Contrast is therefore a property
  // of the theme alone, and the tests can hold every text role to it. Without
  // this mapping the body text would be written in the theme's light text
  // colour straight onto whatever background the terminal happens to have.
  if (!foreground && role == ColorRole::Default) role = ColorRole::Canvas;
  switch (caps.color) {
    case ColorDepth::None:
      return;
    case ColorDepth::Ansi16:
      out.append(std::format("\x1b[{};{}m", foreground ? 38 : 48, theme.ansi16(role)));
      break;
    case ColorDepth::Ansi256:
      out.append(std::format("\x1b[{};5;{}m", foreground ? 38 : 48, theme.ansi256(role)));
      break;
    case ColorDepth::TrueColor: {
      const Rgb c = theme.rgb(role);
      out.append(std::format("\x1b[{};2;{};{};{}m", foreground ? 38 : 48, c.r, c.g, c.b));
      break;
    }
  }
}

bool is_bottom_right(const Frame& frame, int x, int y) {
  return x == frame.width() - 1 && y == frame.height() - 1;
}

}  // namespace

std::string encode_style(const Theme& theme, const Capabilities& caps, Style style) {
  std::string out;
  if (caps.color == ColorDepth::None) return out;
  out.append("\x1b[0m");
  if (style.bold) out.append("\x1b[1m");
  append_color(out, theme, caps, style.fg, true);
  append_color(out, theme, caps, style.bg, false);
  return out;
}

std::string cursor_home() { return std::string{"\x1b[H"}; }

std::string synchronized_output(std::string_view frame_bytes) {
  std::string out;
  out.reserve(frame_bytes.size() + 16);
  out.append("\x1b[?2026h");
  out.append(frame_bytes);
  out.append("\x1b[?2026l");
  return out;
}

std::string color_sequence(const Theme& theme, const Capabilities& caps, ColorRole role) {
  std::string out;
  append_color(out, theme, caps, role, true);
  return out;
}

std::string reset_sequence(const Capabilities& caps) {
  if (caps.color == ColorDepth::None) return {};
  return std::string{"\x1b[0m"};
}

std::string render_frame(const Frame& frame, const Frame* previous, const Capabilities& caps,
                         const Theme& theme) {
  std::string out;
  out.reserve(static_cast<std::size_t>(frame.width() * frame.height()) * 4);

  if (caps.alternate_screen && (previous == nullptr || previous->width() != frame.width() ||
                                previous->height() != frame.height())) {
    out.append("\x1b[2J");
  }

  Style current{};
  bool style_set = false;
  for (int y = 0; y < frame.height(); ++y) {
    int x = 0;
    while (x < frame.width()) {
      const bool changed =
          previous == nullptr || previous->width() != frame.width() ||
          previous->height() != frame.height() || !(frame.at(x, y) == previous->at(x, y));
      if (!changed) {
        ++x;
        continue;
      }
      const int run_start = x;
      while (x < frame.width()) {
        const bool cell_changed =
            previous == nullptr || previous->width() != frame.width() ||
            previous->height() != frame.height() || !(frame.at(x, y) == previous->at(x, y));
        if (!cell_changed) break;
        if (is_bottom_right(frame, x, y)) break;  // never write the final cell
        ++x;
      }
      if (run_start == x) {
        ++x;  // nothing writable in this run
        continue;
      }
      append_cup(out, run_start, y);
      for (int i = run_start; i < x; ++i) {
        const Cell& cell = frame.at(i, y);
        if (cell.continuation) continue;
        if (!style_set || !(cell.style == current)) {
          out.append(encode_style(theme, caps, cell.style));
          current = cell.style;
          style_set = true;
        }
        out.append(cell.text);
      }
    }
  }
  return out;
}

bool write_all(int fd, std::string_view data) {
  std::size_t written = 0;
  while (written < data.size()) {
    const ssize_t n = ::write(fd, data.data() + written, data.size() - written);
    if (n < 0) {
      if (errno == EINTR) continue;
      return false;
    }
    written += static_cast<std::size_t>(n);
  }
  return true;
}

}  // namespace vt
