#include "terminal/driver.hpp"

#include <unistd.h>

#include <cerrno>
#include <cstddef>
#include <format>
#include <iterator>
#include <string>
#include <string_view>

namespace vt {
namespace {

// OSC 52 requires the payload in base64. The alphabet and padding are fixed by
// RFC 4648; keeping the encoder here avoids a dependency for the one explicit
// copy action in the product.
std::string base64_encode(std::string_view text) {
  static constexpr std::string_view kAlphabet =
      "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  std::string out;
  out.reserve((text.size() + 2) / 3 * 4);
  std::size_t i = 0;
  while (i + 3 <= text.size()) {
    const std::size_t a = static_cast<unsigned char>(text[i]);
    const std::size_t b = static_cast<unsigned char>(text[i + 1]);
    const std::size_t c = static_cast<unsigned char>(text[i + 2]);
    out.push_back(kAlphabet[a >> 2]);
    out.push_back(kAlphabet[((a & 0x03U) << 4) | (b >> 4)]);
    out.push_back(kAlphabet[((b & 0x0FU) << 2) | (c >> 6)]);
    out.push_back(kAlphabet[c & 0x3FU]);
    i += 3;
  }
  const std::size_t remaining = text.size() - i;
  if (remaining == 1) {
    const std::size_t a = static_cast<unsigned char>(text[i]);
    out.push_back(kAlphabet[a >> 2]);
    out.push_back(kAlphabet[(a & 0x03U) << 4]);
    out.append("==");
  } else if (remaining == 2) {
    const std::size_t a = static_cast<unsigned char>(text[i]);
    const std::size_t b = static_cast<unsigned char>(text[i + 1]);
    out.push_back(kAlphabet[a >> 2]);
    out.push_back(kAlphabet[((a & 0x03U) << 4) | (b >> 4)]);
    out.push_back(kAlphabet[(b & 0x0FU) << 2]);
    out.push_back('=');
  }
  return out;
}

void append_cup(std::string& out, int x, int y) {
  std::format_to(std::back_inserter(out), "\x1b[{};{}H", y + 1, x + 1);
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
      std::format_to(std::back_inserter(out), "\x1b[{};{}m", foreground ? 38 : 48,
                     theme.ansi16(role));
      break;
    case ColorDepth::Ansi256:
      std::format_to(std::back_inserter(out), "\x1b[{};5;{}m", foreground ? 38 : 48,
                     theme.ansi256(role));
      break;
    case ColorDepth::TrueColor: {
      const Rgb c = theme.rgb(role);
      std::format_to(std::back_inserter(out), "\x1b[{};2;{};{};{}m", foreground ? 38 : 48, c.r,
                     c.g, c.b);
      break;
    }
  }
}

void append_style(std::string& out, const Theme& theme, const Capabilities& caps, Style style) {
  if (caps.color == ColorDepth::None) return;
  out.append("\x1b[0m");
  if (style.bold) out.append("\x1b[1m");
  append_color(out, theme, caps, style.fg, true);
  append_color(out, theme, caps, style.bg, false);
}

bool is_bottom_right(const Frame& frame, int x, int y) {
  return x == frame.width() - 1 && y == frame.height() - 1;
}

}  // namespace

std::string encode_style(const Theme& theme, const Capabilities& caps, Style style) {
  std::string out;
  append_style(out, theme, caps, style);
  return out;
}

std::string synchronized_output(std::string_view frame_bytes) {
  std::string out;
  out.reserve(frame_bytes.size() + 16);
  out.append("\x1b[?2026h");
  out.append(frame_bytes);
  out.append("\x1b[?2026l");
  return out;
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
          append_style(out, theme, caps, cell.style);
          current = cell.style;
          style_set = true;
        }
        out.append(cell.text_view());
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

bool copy_to_clipboard(int fd, std::string_view text) {
  if (text.empty()) return true;
  if (text.size() > 4096) return false;
  for (const char ch : text) {
    const auto c = static_cast<unsigned char>(ch);
    if (c < 0x20 || c == 0x7f) return false;
  }
  std::string sequence;
  sequence.reserve(text.size() * 4 / 3 + 8);
  sequence.append("\x1b]52;c;");
  sequence.append(base64_encode(text));
  sequence.push_back('\a');  // BEL terminates the OSC string; terminals accept it
  return write_all(fd, sequence);
}

}  // namespace vt
