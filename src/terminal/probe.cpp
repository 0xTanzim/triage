#include "terminal/probe.hpp"

#include <poll.h>
#include <unistd.h>

#include <array>
#include <cstring>

#include "terminal/driver.hpp"

namespace vt {

bool probe_mouse(int in_fd, int out_fd, int timeout_ms) {
  if (!write_all(out_fd, "\x1b[?1006$p")) return false;

  struct pollfd pfd {};
  pfd.fd = in_fd;
  pfd.events = POLLIN;
  const int ready = ::poll(&pfd, 1, timeout_ms);
  if (ready <= 0) return false;

  std::array<char, 64> buffer{};
  const ssize_t n = ::read(in_fd, buffer.data(), buffer.size());
  if (n <= 0) return false;
  return std::string_view(buffer.data(), static_cast<std::size_t>(n)).find("\x1b[?1006;") !=
         std::string_view::npos;
}

}  // namespace vt
