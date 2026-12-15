#pragma once


#include <array>
#include <cstddef>
#include <string>

#include "compat/attributes.hpp"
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
  [[nodiscard]] int out_fd() const { return out_fd_; }




  void enable_mouse();

 private:
  int in_fd_{-1};
  int out_fd_{-1};
  bool active_{false};
  bool raw_enabled_{false};

  std::array<std::byte, 64> original_{};
  std::string restore_;
};

}
