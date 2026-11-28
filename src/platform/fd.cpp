#include "platform/fd.hpp"

#include <cerrno>
#include <fcntl.h>
#include <unistd.h>

#include <array>

#include "domain/samples.hpp"

namespace vt::platform {

UniqueFd::~UniqueFd() {
  if (fd_ >= 0) ::close(fd_);
}

UniqueFd::UniqueFd(UniqueFd&& other) noexcept : fd_(other.release()) {}

UniqueFd& UniqueFd::operator=(UniqueFd&& other) noexcept {
  if (this != &other) {
    if (fd_ >= 0) ::close(fd_);
    fd_ = other.release();
  }
  return *this;
}

int UniqueFd::release() {
  const int fd = fd_;
  fd_ = -1;
  return fd;
}

Result<std::string> read_all(int fd, std::size_t max_bytes, SourceId id) {
  // procfs entries are a few hundred bytes; one 1 KiB read usually completes
  // the file, and a short read is the end of it. This is one syscall instead
  // of two and touches no more memory than the file needs.
  std::string out;
  out.reserve(256);
  std::array<char, 1024> buffer;
  while (true) {
    const ssize_t n = ::read(fd, buffer.data(), buffer.size());
    if (n < 0) {
      if (errno == EINTR) continue;
      return fail(Availability::TransientFailure, id, "read failed", errno);
    }
    if (n == 0) break;
    if (out.size() + static_cast<std::size_t>(n) > max_bytes) {
      return fail(Availability::ParseFailure, id, "input too large");
    }
    out.append(buffer.data(), static_cast<std::size_t>(n));
    // A regular file or procfs entry returns a short read at end of file.
    if (static_cast<std::size_t>(n) < buffer.size()) break;
  }
  return out;
}

Result<std::string> read_file(std::string_view path, SourceId id) {
  const std::string p(path);
  const int fd = ::open(p.c_str(), O_RDONLY | O_CLOEXEC);
  if (fd < 0) {
    const int err = errno;
    Availability why = Availability::TransientFailure;
    if (err == ENOENT) why = Availability::NotExposed;
    else if (err == EACCES || err == EPERM) why = Availability::PermissionDenied;
    return fail(why, id, "open failed", err);
  }
  UniqueFd guard(fd);
  return read_all(guard.get(), kMaxSourceBytes, id);
}

}  // namespace vt::platform
