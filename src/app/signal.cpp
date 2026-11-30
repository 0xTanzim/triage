#include "app/signal.hpp"

#include <signal.h>
#include <sys/syscall.h>
#include <unistd.h>

#include <cerrno>
#include <cstring>
#include <string>

#include "platform/linux/sources.hpp"

namespace vt {
namespace {

int pidfd_open_syscall(pid_t pid) {
#if defined(SYS_pidfd_open)
  return static_cast<int>(::syscall(SYS_pidfd_open, pid, 0));
#else
  errno = ENOSYS;
  return -1;
#endif
}

int pidfd_send_signal_syscall(int fd, int sig) {
#if defined(SYS_pidfd_send_signal)
  return static_cast<int>(::syscall(SYS_pidfd_send_signal, fd, sig, nullptr, 0));
#else
  (void)fd;
  (void)sig;
  errno = ENOSYS;
  return -1;
#endif
}

int signal_number(SignalKind kind) {
  switch (kind) {
    case SignalKind::Stop: return SIGSTOP;
    case SignalKind::Continue: return SIGCONT;
    case SignalKind::Terminate: return SIGTERM;
    case SignalKind::Kill: return SIGKILL;
  }
  return SIGTERM;
}

std::string reason_from_errno(int code) {
  return std::string(std::strerror(code));
}

}  // namespace

std::expected<void, std::string> send_process_signal(Pid pid,
                                                     std::uint64_t expected_starttime,
                                                     SignalKind kind) {
  if (pid.v <= 2) return std::unexpected(std::string("refusing to signal PID 1 or 2"));
  if (pid.v == ::getpid()) {
    return std::unexpected(std::string("refusing to signal this monitor"));
  }
  // The selection carries the start time from the snapshot. Verify it again
  // immediately before signalling: the PID may have been recycled while the
  // confirmation dialog was open.
  const auto starttime = linux_sources::process_starttime(pid);
  if (!starttime.available()) {
    return std::unexpected(
        std::string("cannot verify the process identity: ") +
        std::string(to_string(starttime.why())));
  }
  if (*starttime != expected_starttime) {
    return std::unexpected(std::string("process identity changed; reselect the target"));
  }

  const int sig = signal_number(kind);
  const int fd = pidfd_open_syscall(pid.v);
  if (fd < 0) {
    if (errno == ENOSYS) {
      // Extremely old kernel: fall back to kill after the identity check
      // above. The check narrows, but does not eliminate, the reuse race.
      if (::kill(pid.v, sig) != 0) return std::unexpected(reason_from_errno(errno));
      return {};
    }
    return std::unexpected(reason_from_errno(errno));
  }
  const int rc = pidfd_send_signal_syscall(fd, sig);
  const int saved = errno;
  ::close(fd);
  if (rc < 0) return std::unexpected(reason_from_errno(saved));
  return {};
}

}  // namespace vt
