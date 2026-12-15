#include <string>
#include <string_view>
#include <vector>

#include "harness.hpp"
#include "render/frame.hpp"
#include "terminal/capabilities.hpp"
#include "terminal/driver.hpp"
#include "terminal/guard.hpp"
#include "terminal/probe.hpp"

#include <fcntl.h>
#include <poll.h>
#include <pty.h>
#include <signal.h>
#include <unistd.h>

#include <chrono>

using namespace vt;

namespace {

EnvView env_from(std::vector<std::pair<std::string, std::string>> values) {
  return EnvView{[values = std::move(values)](std::string_view key) -> std::optional<std::string> {
    for (const auto& [k, v] : values) {
      if (k == key) return v;
    }
    return std::nullopt;
  }};
}

Frame sample_frame() {
  Frame frame(6, 3);
  frame.fill(Style{});
  frame.put_text(0, 0, "hello", Style{ColorRole::Accent});
  return frame;
}

std::string drain(int fd) {
  std::string out;
  char buffer[512];
  for (;;) {
    const ssize_t n = ::read(fd, buffer, sizeof buffer);
    if (n <= 0) break;
    out.append(buffer, static_cast<std::size_t>(n));
  }
  return out;
}



std::string clipboard_bytes(std::string_view text) {
  int fds[2];
  VT_CHECK(::pipe(fds) == 0);
  const bool written = copy_to_clipboard(fds[1], text);
  ::close(fds[1]);
  const std::string bytes = drain(fds[0]);
  ::close(fds[0]);
  VT_CHECK(written);
  return bytes;
}

}

VT_TEST(color_detection_truecolor) {
  const auto caps = detect_capabilities(
      env_from({{"TERM", "xterm-256color"}, {"COLORTERM", "truecolor"}, {"LANG", "en_US.UTF-8"}}),
      true, 120, 40);
  VT_CHECK(caps.color == ColorDepth::TrueColor);
  VT_CHECK(caps.utf8);
  VT_CHECK_EQ(caps.width, 120);
}

VT_TEST(color_detection_256_and_16) {
  VT_CHECK(detect_capabilities(env_from({{"TERM", "xterm-256color"}}), true, 80, 24).color ==
           ColorDepth::Ansi256);
  VT_CHECK(detect_capabilities(env_from({{"TERM", "xterm"}}), true, 80, 24).color ==
           ColorDepth::Ansi16);
}

VT_TEST(no_color_wins_over_colorterm) {
  const auto caps = detect_capabilities(
      env_from({{"TERM", "xterm-256color"}, {"COLORTERM", "truecolor"}, {"NO_COLOR", "1"}}), true,
      80, 24);
  VT_CHECK(caps.color == ColorDepth::None);
}

VT_TEST(dumb_and_non_tty_produce_no_colour) {
  VT_CHECK(detect_capabilities(env_from({{"TERM", "dumb"}}), true, 80, 24).color ==
           ColorDepth::None);
  VT_CHECK(detect_capabilities(env_from({{"TERM", "xterm-256color"}}), false, 80, 24).color ==
           ColorDepth::None);
}

VT_TEST(utf8_detection_from_locale) {
  VT_CHECK(detect_capabilities(env_from({{"LANG", "de_DE.UTF-8"}}), true, 80, 24).utf8);
  VT_CHECK(!detect_capabilities(env_from({{"LANG", "C"}}), true, 80, 24).utf8);
}

VT_TEST(zero_size_falls_back_to_80x24) {
  const auto caps = detect_capabilities(env_from({}), true, 0, 0);
  VT_CHECK_EQ(caps.width, 80);
  VT_CHECK_EQ(caps.height, 24);
}

VT_TEST(unchanged_frame_renders_nothing) {
  const Frame frame = sample_frame();
  Frame copy = sample_frame();
  const std::string out = render_frame(frame, &copy, detect_capabilities(env_from({}), true, 6, 3),
                                       dark_theme());
  VT_CHECK_EQ(out, std::string{});
}

VT_TEST(changed_cell_renders_only_that_run) {
  const Frame frame = sample_frame();
  Frame previous = sample_frame();
  previous.put_text(0, 0, "hallo", Style{ColorRole::Accent});
  const auto caps = detect_capabilities(env_from({{"TERM", "xterm-256color"}}), true, 6, 3);
  const std::string out = render_frame(frame, &previous, caps, dark_theme());
  VT_CHECK(out.find("\x1b[1;2H") != std::string::npos);
  VT_CHECK(out.find("\x1b[1;1H") == std::string::npos);
}

VT_TEST(bottom_right_cell_is_never_written) {
  Frame frame(2, 2);
  frame.fill(Style{});
  Frame previous(2, 2);
  previous.fill(Style{});
  frame.put_text(1, 1, "X", Style{});
  const auto caps = detect_capabilities(env_from({{"TERM", "xterm"}}), true, 2, 2);
  const std::string out = render_frame(frame, &previous, caps, dark_theme());
  VT_CHECK_EQ(out, std::string{});
}

VT_TEST(style_encoding_respects_colour_depth) {
  const Style style{ColorRole::Critical};
  const auto none = detect_capabilities(env_from({{"TERM", "dumb"}}), true, 80, 24);
  VT_CHECK_EQ(encode_style(dark_theme(), none, style), std::string{});
  const auto ansi256 = detect_capabilities(env_from({{"TERM", "xterm-256color"}}), true, 80, 24);
  VT_CHECK(encode_style(dark_theme(), ansi256, style).find("38;5;") != std::string::npos);
  const auto truecolor =
      detect_capabilities(env_from({{"COLORTERM", "truecolor"}, {"TERM", "xterm"}}), true, 80, 24);
  VT_CHECK(encode_style(dark_theme(), truecolor, style).find("38;2;") != std::string::npos);
}

VT_TEST(guard_sequences_are_pre_rendered) {
  Capabilities caps = detect_capabilities(env_from({{"TERM", "xterm"}}), true, 80, 24);
  const auto enable = enable_sequences(caps, true);
  VT_CHECK(enable.find("\x1b[?1049h") != std::string::npos);
  VT_CHECK(enable.find("\x1b[?1000h") != std::string::npos);
  VT_CHECK(enable.find("\x1b[?25l") != std::string::npos);
  const auto restore = restore_sequences(caps);
  VT_CHECK(restore.find("\x1b[?1000l") != std::string::npos);
  VT_CHECK(restore.find("\x1b[?25h") != std::string::npos);
  VT_CHECK(restore.find("\x1b[?1049l") != std::string::npos);
}

VT_TEST(terminal_guard_restores_terminal_on_destruction) {
  int master = -1;
  int slave = -1;
  VT_CHECK(::openpty(&master, &slave, nullptr, nullptr, nullptr) == 0);
  Capabilities caps;
  caps.is_tty = true;
  caps.alternate_screen = true;
  caps.bracketed_paste = true;
  {
    TerminalGuard guard(slave, slave, caps, false);
    VT_CHECK(guard.active());
  }
  std::string all;
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds{2};
  while (std::chrono::steady_clock::now() < deadline &&
         all.find("\x1b[?1049l") == std::string::npos) {
    struct pollfd pfd {};
    pfd.fd = master;
    pfd.events = POLLIN;
    if (::poll(&pfd, 1, 100) <= 0) continue;
    char buf[256];
    const ssize_t n = ::read(master, buf, sizeof buf);
    if (n > 0) all.append(buf, static_cast<std::size_t>(n));
  }
  VT_CHECK(all.find("\x1b[?1049h") != std::string::npos);
  VT_CHECK(all.find("\x1b[?1006l") != std::string::npos);
  VT_CHECK(all.find("\x1b[?25h") != std::string::npos);
  VT_CHECK(all.find("\x1b[?1049l") != std::string::npos);
  ::close(slave);
  ::close(master);
}

VT_TEST(capabilities_clamp_hostile_winsize) {
  const auto caps = detect_capabilities(env_from({{"TERM", "xterm-256color"}}), true, 65535, 65535);
  VT_CHECK_EQ(caps.width, 1024);
  VT_CHECK_EQ(caps.height, 512);
  const auto normal = detect_capabilities(env_from({{"TERM", "xterm-256color"}}), true, 180, 54);
  VT_CHECK_EQ(normal.width, 180);
  VT_CHECK_EQ(normal.height, 54);
}

VT_TEST(non_tty_guard_is_inert) {
  Capabilities caps = detect_capabilities(env_from({{"TERM", "xterm"}}), false, 80, 24);
  const auto enable = enable_sequences(caps, true);
  VT_CHECK_EQ(enable, std::string{});
  VT_CHECK_EQ(restore_sequences(caps), std::string{});
}


VT_TEST(mouse_probe_split_begin_and_await) {
  int query_fds[2];
  VT_CHECK(::pipe(query_fds) == 0);
  begin_mouse_probe(query_fds[1]);
  char query[32];
  const ssize_t n = ::read(query_fds[0], query, sizeof query);
  VT_CHECK_EQ(std::string(query, static_cast<std::size_t>(n)), std::string("\x1b[?1006$p"));
  ::close(query_fds[0]);
  ::close(query_fds[1]);

  int fds[2];
  VT_CHECK(::pipe(fds) == 0);
  const char reply[] = "\x1b[?1006;1$y";
  VT_CHECK(::write(fds[1], reply, sizeof reply - 1) == static_cast<ssize_t>(sizeof reply - 1));
  ::close(fds[1]);
  VT_CHECK(await_mouse_probe(fds[0], 50));
  ::close(fds[0]);

  int silent[2];
  VT_CHECK(::pipe(silent) == 0);
  VT_CHECK(!await_mouse_probe(silent[0], 20));
  ::close(silent[0]);
  ::close(silent[1]);
}

VT_TEST(mouse_probe_preserves_non_reply_input_and_split_reply) {
  int fds[2];
  VT_CHECK(::pipe(fds) == 0);
  const std::string quiet_then_reply = std::string("q") + "\x1b[?1006;1$y" + "j";
  const ssize_t written = ::write(fds[1], quiet_then_reply.data(), quiet_then_reply.size());
  VT_CHECK(written >= 0 && static_cast<std::size_t>(written) == quiet_then_reply.size());
  std::string leftover;
  VT_CHECK(await_mouse_probe(fds[0], 50, &leftover));
  VT_CHECK_EQ(leftover, std::string{"qj"});
  ::close(fds[0]);
  ::close(fds[1]);

  int split_fds[2];
  VT_CHECK(::pipe(split_fds) == 0);
  const std::string filler(62, 'x');
  const std::string part1 = filler + "\x1b[?10";
  const std::string part2 = "06;1$y";
  const ssize_t written1 = ::write(split_fds[1], part1.data(), part1.size());
  VT_CHECK(written1 >= 0 && static_cast<std::size_t>(written1) == part1.size());
  const ssize_t written2 = ::write(split_fds[1], part2.data(), part2.size());
  VT_CHECK(written2 >= 0 && static_cast<std::size_t>(written2) == part2.size());
  leftover.clear();
  VT_CHECK(await_mouse_probe(split_fds[0], 50, &leftover));
  VT_CHECK_EQ(leftover, filler);
  ::close(split_fds[0]);
  ::close(split_fds[1]);

  int timeout_fds[2];
  VT_CHECK(::pipe(timeout_fds) == 0);
  VT_CHECK(::write(timeout_fds[1], "abc", 3) == 3);
  leftover.clear();
  VT_CHECK(!await_mouse_probe(timeout_fds[0], 20, &leftover));
  VT_CHECK_EQ(leftover, std::string{"abc"});
  ::close(timeout_fds[0]);
  ::close(timeout_fds[1]);
}


VT_TEST(clipboard_writes_osc52_with_base64_payload) {


  VT_CHECK_EQ(clipboard_bytes("abc"), std::string("\x1b]52;c;YWJj\x07"));
}

VT_TEST(clipboard_base64_pads_partial_groups) {
  VT_CHECK_EQ(clipboard_bytes("a"), std::string("\x1b]52;c;YQ==\x07"));
  VT_CHECK_EQ(clipboard_bytes("ab"), std::string("\x1b]52;c;YWI=\x07"));
  VT_CHECK_EQ(clipboard_bytes("abcd"), std::string("\x1b]52;c;YWJjZA==\x07"));
}

VT_TEST(clipboard_empty_text_writes_nothing) {
  VT_CHECK_EQ(clipboard_bytes(""), std::string{});
}

VT_TEST(clipboard_write_failure_returns_false) {
  int fds[2];
  VT_CHECK(::pipe(fds) == 0);
  ::close(fds[0]);
  struct sigaction ignore {};
  ignore.sa_handler = SIG_IGN;
  VT_CHECK(::sigemptyset(&ignore.sa_mask) == 0);
  struct sigaction previous {};
  VT_CHECK(::sigaction(SIGPIPE, &ignore, &previous) == 0);
  const bool written = copy_to_clipboard(fds[1], "abc");
  VT_CHECK(::sigaction(SIGPIPE, &previous, nullptr) == 0);
  ::close(fds[1]);
  VT_CHECK(!written);
}
