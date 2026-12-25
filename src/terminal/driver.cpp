#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include "terminal/driver.hpp"

#include <fcntl.h>
#include <signal.h>
#include <spawn.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include <array>
#include <cerrno>
#include <charconv>
#include <chrono>
#include <cstddef>
#include <cstdlib>
#include <span>
#include <string>
#include <string_view>

namespace vt {
namespace {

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

void append_uint(std::string& out, int value) {
  std::array<char, 16> buf{};
  const auto [end, ec] = std::to_chars(buf.data(), buf.data() + buf.size(), value);
  if (ec == std::errc{}) out.append(buf.data(), static_cast<std::size_t>(end - buf.data()));
}

void append_cup(std::string& out, int x, int y) {
  out.append("\x1b[");
  append_uint(out, y + 1);
  out.push_back(';');
  append_uint(out, x + 1);
  out.push_back('H');
}

void append_color(std::string& out, const Theme& theme, const Capabilities& caps,
                  ColorRole role, bool foreground) {

  if (!foreground && role == ColorRole::Default) role = ColorRole::Canvas;
  switch (caps.color) {
    case ColorDepth::None:
      return;
    case ColorDepth::Ansi16:
      out.append(foreground ? "\x1b[38;" : "\x1b[48;");
      append_uint(out, theme.ansi16(role));
      out.push_back('m');
      break;
    case ColorDepth::Ansi256:
      out.append(foreground ? "\x1b[38;5;" : "\x1b[48;5;");
      append_uint(out, theme.ansi256(role));
      out.push_back('m');
      break;
    case ColorDepth::TrueColor: {
      const Rgb c = theme.rgb(role);
      out.append(foreground ? "\x1b[38;2;" : "\x1b[48;2;");
      append_uint(out, static_cast<int>(c.r));
      out.push_back(';');
      append_uint(out, static_cast<int>(c.g));
      out.push_back(';');
      append_uint(out, static_cast<int>(c.b));
      out.push_back('m');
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

}

std::string encode_style(const Theme& theme, const Capabilities& caps, Style style) {
  std::string out;
  append_style(out, theme, caps, style);
  return out;
}

void synchronized_output_into(std::string_view frame_bytes, std::string& out) {
  out.clear();
  if (out.capacity() < frame_bytes.size() + 16) out.reserve(frame_bytes.size() + 16);
  out.append("\x1b[?2026h");
  out.append(frame_bytes);
  out.append("\x1b[?2026l");
}

void render_frame_into(const Frame& frame, const Frame* previous, const Capabilities& caps,
                       const Theme& theme, std::string& out) {
  out.clear();
  const std::size_t min_cap = static_cast<std::size_t>(frame.width() * frame.height()) * 4;
  if (out.capacity() < min_cap) out.reserve(min_cap);

  const bool has_prev =
      previous != nullptr && previous->width() == frame.width() &&
      previous->height() == frame.height();
  if (caps.alternate_screen && !has_prev) {
    out.append("\x1b[2J");
  }

  Style current{};
  bool style_set = false;
  const int w = frame.width();
  const int h = frame.height();
  for (int y = 0; y < h; ++y) {
    const Cell* cur_row = frame.row_data(y);
    const Cell* prev_row = has_prev ? previous->row_data(y) : nullptr;
    const int row_limit = (y == h - 1) ? (w - 1) : w;
    int x = 0;
    while (x < row_limit) {
      if (prev_row != nullptr && cur_row[x] == prev_row[x]) {
        ++x;
        continue;
      }
      const int run_start = x;
      ++x;
      if (prev_row != nullptr) {
        while (x < row_limit && !(cur_row[x] == prev_row[x])) ++x;
      } else {
        x = row_limit;
      }
      append_cup(out, run_start, y);
      for (int i = run_start; i < x; ++i) {
        const Cell& cell = cur_row[i];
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
}

std::string render_frame(const Frame& frame, const Frame* previous, const Capabilities& caps,
                         const Theme& theme) {
  std::string out;
  render_frame_into(frame, previous, caps, theme, out);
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

namespace {

bool run_clipboard_helper(std::span<char* const> argv, std::string_view text) {
  std::array<int, 2> pipefd{-1, -1};
  if (pipe2(pipefd.data(), O_CLOEXEC) != 0) return false;
  posix_spawn_file_actions_t actions;
  if (posix_spawn_file_actions_init(&actions) != 0) {
    ::close(pipefd[0]);
    ::close(pipefd[1]);
    return false;
  }
  posix_spawn_file_actions_adddup2(&actions, pipefd[0], STDIN_FILENO);
  posix_spawn_file_actions_addopen(&actions, STDOUT_FILENO, "/dev/null", O_WRONLY, 0);
  posix_spawn_file_actions_addopen(&actions, STDERR_FILENO, "/dev/null", O_WRONLY, 0);
  posix_spawn_file_actions_addclose(&actions, pipefd[0]);
  posix_spawn_file_actions_addclose(&actions, pipefd[1]);
  pid_t pid = 0;
  const int spawn_rc = posix_spawnp(&pid, argv[0], &actions, nullptr, argv.data(), environ);
  posix_spawn_file_actions_destroy(&actions);
  ::close(pipefd[0]);
  if (spawn_rc != 0) {
    ::close(pipefd[1]);
    return false;
  }
  const bool wrote = write_all(pipefd[1], text);
  ::close(pipefd[1]);
  int status = 0;
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds{3000};
  while (true) {
    const pid_t waited = ::waitpid(pid, &status, WNOHANG);
    if (waited == pid) break;
    if (waited < 0 && errno != EINTR) return false;
    if (std::chrono::steady_clock::now() >= deadline) {
      ::kill(pid, SIGKILL);
      while (::waitpid(pid, &status, 0) < 0 && errno == EINTR) {
      }
      return false;
    }
    const timespec pause{0, 10'000'000};
    ::nanosleep(&pause, nullptr);
  }
  return wrote && WIFEXITED(status) && WEXITSTATUS(status) == 0;
}

bool try_native_clipboard(std::string_view text) {
  if (const char* wayland = std::getenv("WAYLAND_DISPLAY"); wayland && *wayland != '\0') {
    std::string cmd = "wl-copy";
    std::array<char*, 2> argv{cmd.data(), nullptr};
    if (run_clipboard_helper(argv, text)) return true;
  }
  if (const char* x11 = std::getenv("DISPLAY"); x11 && *x11 != '\0') {
    std::string xclip = "xclip";
    std::string sel = "-selection";
    std::string clip = "clipboard";
    std::array<char*, 4> xclip_argv{xclip.data(), sel.data(), clip.data(), nullptr};
    if (run_clipboard_helper(xclip_argv, text)) return true;

    std::string xsel = "xsel";
    std::string xsel_clip = "--clipboard";
    std::string xsel_in = "--input";
    std::array<char*, 4> xsel_argv{xsel.data(), xsel_clip.data(), xsel_in.data(), nullptr};
    if (run_clipboard_helper(xsel_argv, text)) return true;
  }
  return false;
}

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
  sequence.push_back('\a');
  const bool osc_ok = write_all(fd, sequence);
  const bool native_ok = (::isatty(fd) == 1) && try_native_clipboard(text);
  return native_ok || osc_ok;
}

}
