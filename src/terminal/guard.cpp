#include "terminal/guard.hpp"

#include <termios.h>
#include <unistd.h>

#include <cstring>

#include "terminal/driver.hpp"

namespace vt {

std::string enable_sequences(const Capabilities& caps, bool mouse) {
  std::string out;
  if (!caps.is_tty) return out;
  if (caps.alternate_screen) out.append("\x1b[?1049h");
  out.append("\x1b[?25l");                    // hide cursor
  if (caps.bracketed_paste) out.append("\x1b[?2004h");
  if (mouse) out.append("\x1b[?1000h\x1b[?1006h");
  return out;
}

std::string restore_sequences(const Capabilities& caps) {
  std::string out;
  if (!caps.is_tty) return out;
  out.append("\x1b[?1006l\x1b[?1000l");      // mouse off (harmless if never on)
  if (caps.bracketed_paste) out.append("\x1b[?2004l");
  out.append("\x1b[0m");                      // attributes off
  out.append("\x1b[?25h");                    // cursor visible
  if (caps.alternate_screen) out.append("\x1b[?1049l");
  return out;
}

TerminalGuard::TerminalGuard(int in_fd, int out_fd, Capabilities caps, bool mouse)
    : in_fd_(in_fd), out_fd_(out_fd) {
  if (!caps.is_tty) return;
  struct termios original {};
  if (::tcgetattr(in_fd_, &original) != 0) return;
  static_assert(sizeof(struct termios) <= sizeof(original_));
  std::memcpy(original_.data(), &original, sizeof original);

  struct termios raw = original;
  ::cfmakeraw(&raw);
  if (::tcsetattr(in_fd_, TCSAFLUSH, &raw) != 0) return;
  raw_enabled_ = true;
  active_ = true;

  restore_ = restore_sequences(caps);
  write_all(out_fd_, enable_sequences(caps, mouse));
}

void TerminalGuard::enable_mouse() {
  if (!active_) return;
  write_all(out_fd_, "\x1b[?1000h\x1b[?1006h");
}

TerminalGuard::~TerminalGuard() {
  if (!active_) return;
  write_all(out_fd_, restore_);
  if (raw_enabled_) {
    struct termios original {};
    std::memcpy(&original, original_.data(), sizeof original);
    ::tcsetattr(in_fd_, TCSAFLUSH, &original);
  }
}

}  // namespace vt
