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

Result<bool> read_all_into(int fd, std::string& out, std::size_t max_bytes, SourceId id) {
  out.clear();
  std::array<char, 4096> buffer;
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
  }
  return true;
}

Result<std::string> read_all(int fd, std::size_t max_bytes, SourceId id) {
  std::string out;
  out.reserve(512);
  const auto status = read_all_into(fd, out, max_bytes, id);
  if (!status.has_value()) {
    return fail(status.error().why, status.error().source, status.error().detail,
                status.error().sys_error);
  }
  return out;
}

Result<bool> read_file_into(std::string_view path, std::string& out, std::size_t max_bytes,
                            SourceId id) {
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
  return read_all_into(guard.get(), out, max_bytes, id);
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
