#include "terminal/probe.hpp"

#include <poll.h>
#include <unistd.h>

#include <array>
#include <cerrno>
#include <chrono>
#include <cstring>

#include "terminal/driver.hpp"

namespace vt {

void begin_mouse_probe(int out_fd) { (void)write_all(out_fd, "\x1b[?1006$p"); }

bool probe_mouse(int in_fd, int out_fd, int timeout_ms) {
  if (!write_all(out_fd, "\x1b[?1006$p")) return false;
  return await_mouse_probe(in_fd, timeout_ms);
}

bool await_mouse_probe(int in_fd, int timeout_ms) {

  const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds{timeout_ms};
  while (true) {
    const auto remaining = std::chrono::duration_cast<std::chrono::milliseconds>(
        deadline - std::chrono::steady_clock::now());
    if (remaining.count() <= 0) return false;
    struct pollfd pfd {};
    pfd.fd = in_fd;
    pfd.events = POLLIN;
    const int ready = ::poll(&pfd, 1, static_cast<int>(remaining.count()));
    if (ready < 0) {
      if (errno == EINTR) continue;  // a resize at startup must not disable mouse
      return false;
    }
    if (ready == 0) return false;
    std::array<char, 64> buffer{};
    const ssize_t n = ::read(in_fd, buffer.data(), buffer.size());
    if (n < 0) {
      if (errno == EINTR) continue;
      return false;
    }
    if (n == 0) return false;
    if (std::string_view(buffer.data(), static_cast<std::size_t>(n))
            .find("\x1b[?1006;") != std::string_view::npos) {
      return true;
    }
    // Not the reply (perhaps a keystroke typed during startup); keep waiting for
    // the DECRPM answer instead of failing on the first unrelated byte.
  }
}

}  // namespace vt
