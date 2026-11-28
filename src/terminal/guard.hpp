#pragma once
// Owns every terminal mode change. Sequences are pre-rendered so the signal
// path can write them without allocating.
#include <string>

#include "terminal/capabilities.hpp"

namespace vt {

std::string enable_sequences(const Capabilities& caps, bool mouse);
std::string restore_sequences(const Capabilities& caps);

class TerminalGuard {
 public:
  TerminalGuard(int in_fd, int out_fd, Capabilities caps, bool mouse);
  ~TerminalGuard();

  TerminalGuard(const TerminalGuard&) = delete;
  TerminalGuard& operator=(const TerminalGuard&) = delete;

  [[nodiscard]] bool active() const { return active_; }
  [[nodiscard]] const std::string& restore_sequence() const { return restore_; }
  [[nodiscard]] int out_fd() const { return out_fd_; }

  // Mouse reporting can only be probed once the terminal is in raw mode (a
  // canonical pty withholds an unterminated reply), so the capability is
  // discovered after the guard exists and enabled through this call.
  void enable_mouse();

 private:
  int in_fd_{-1};
  int out_fd_{-1};
  bool active_{false};
  bool raw_enabled_{false};
  // termios is stored opaquely to keep this header free of <termios.h>.
  unsigned char original_[64]{};
  std::string restore_;
};

}  // namespace vt
