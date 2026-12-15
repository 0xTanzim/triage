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


bool await_mouse_probe(int in_fd, int timeout_ms, std::string* leftover) {
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds{timeout_ms};
  const std::string_view marker = "\x1b[?1006;";
  std::string all;
  const auto finish = [&](bool ok) {
    if (leftover != nullptr) {
      const std::size_t pos = all.find(marker);
      if (pos == std::string::npos) {
        *leftover = all;
      } else {
        std::string before = all.substr(0, pos);
        const std::size_t tail = all.find('y', pos + marker.size());
        if (tail != std::string::npos) before.append(all.substr(tail + 1));
        *leftover = std::move(before);
      }
      if (leftover->size() > 65536) leftover->erase(0, leftover->size() - 65536);
    }
    return ok;
  };
  while (true) {
    const std::size_t pos = all.find(marker);
    if (pos != std::string::npos && all.find('y', pos + marker.size()) != std::string::npos) {
      return finish(true);
    }
    const auto remaining = std::chrono::duration_cast<std::chrono::milliseconds>(
        deadline - std::chrono::steady_clock::now());
    if (remaining.count() <= 0) return finish(pos != std::string::npos);
    struct pollfd pfd {};
    pfd.fd = in_fd;
    pfd.events = POLLIN;
    const int ready = ::poll(&pfd, 1, static_cast<int>(remaining.count()));
    if (ready < 0) {
      if (errno == EINTR) continue;
      return finish(pos != std::string::npos);
    }
    if (ready == 0) return finish(pos != std::string::npos);
    std::array<char, 64> buffer{};
    const ssize_t n = ::read(in_fd, buffer.data(), buffer.size());
    if (n < 0) {
      if (errno == EINTR) continue;
      return finish(pos != std::string::npos);
    }
    if (n == 0) return finish(pos != std::string::npos);
    if (all.size() <= 1048576) all.append(buffer.data(), static_cast<std::size_t>(n));
  }
}

}
