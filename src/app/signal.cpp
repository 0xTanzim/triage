#include "app/signal.hpp"

#include <sys/syscall.h>
#include <unistd.h>

#include <array>
#include <cerrno>
#include <csignal>
#include <cstdint>
#include <cstring>
#include <format>
#include <set>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>
#include "compat/features.hpp"
#if TRIAGE_HAS_FLAT_MAP
#include <flat_set>
#endif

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

[[maybe_unused]] std::string format_strerror(int rc, const char* buf) {
  return rc == 0 ? std::string(buf) : std::string("unknown error");
}

[[maybe_unused]] std::string format_strerror(const char* msg, const char* /*buf*/) {
  return msg != nullptr ? std::string(msg) : std::string("unknown error");
}

std::string reason_from_errno(int code) {
  std::array<char, 128> buf{};
  return format_strerror(::strerror_r(code, buf.data(), buf.size()), buf.data());
}

}  // namespace

std::expected<void, std::string> send_process_signal(Pid pid,
                                                     std::uint64_t expected_starttime,
                                                     SignalKind kind) {
  if (pid.v <= 2) return std::unexpected(std::string("refusing to signal PID 1 or 2"));
  if (pid.v == ::getpid()) {
    return std::unexpected(std::string("refusing to signal this monitor"));
  }
  if (expected_starttime == 0) {
    return std::unexpected(std::string("cannot verify process identity (starttime 0)"));
  }
  const int sig = signal_number(kind);
  // Open the pidfd first: it pins the current struct pid, so the PID number
  // cannot be recycled between verification and delivery. Reading starttime
  // before opening the descriptor left a reuse window.
  const int fd = pidfd_open_syscall(pid.v);
  if (fd < 0) {
    const int err = errno;
    bool pidfd_blocked = (err == ENOSYS);
    if (err == EPERM) {
      // Some container seccomp profiles return EPERM instead of ENOSYS for
      // SYS_pidfd_open; probing our own PID distinguishes seccomp from target
      // permission denial.
      const int self_fd = pidfd_open_syscall(::getpid());
      if (self_fd >= 0) {
        ::close(self_fd);
      } else if (errno == ENOSYS || errno == EPERM) {
        pidfd_blocked = true;
      }
    }
    if (!pidfd_blocked) return std::unexpected(reason_from_errno(err));
    // Extremely old kernel: kill() is the only path and the identity check
    // below necessarily has a smaller race window.
    const auto starttime = linux_sources::process_starttime(pid);
    if (!starttime.available()) {
      return std::unexpected(std::string("cannot verify the process identity: ") +
                             std::string(to_string(starttime.why())));
    }
    if (*starttime != expected_starttime) {
      return std::unexpected(std::string("process identity changed; reselect the target"));
    }
    if (::kill(pid.v, sig) != 0) return std::unexpected(reason_from_errno(errno));
    return {};
  }
  // The descriptor now pins the process; verify the instance the dialog named.
  const auto starttime = linux_sources::process_starttime(pid);
  if (!starttime.available()) {
    ::close(fd);
    return std::unexpected(std::string("cannot verify the process identity: ") +
                           std::string(to_string(starttime.why())));
  }
  if (*starttime != expected_starttime) {
    ::close(fd);
    return std::unexpected(std::string("process identity changed; reselect the target"));
  }
  const int rc = pidfd_send_signal_syscall(fd, sig);
  const int saved = errno;
  ::close(fd);
  if (rc < 0) return std::unexpected(reason_from_errno(saved));
  return {};
}

std::expected<void, std::string> send_process_signals(const std::vector<ProcTarget>& targets,
                                                      SignalKind kind) {
  if (targets.empty()) return std::unexpected(std::string("no signal targets"));
  // A captured tree can name one process twice (the selected row plus the same
  // PID discovered by the descendant walk). Identity is the (pid, starttime)
  // pair the dialog showed, so that pair is also the deduplication key: two
  // different starttimes are two different candidate processes and both are
  // verified independently.
#if TRIAGE_HAS_FLAT_MAP
  std::flat_set<std::pair<std::int32_t, std::uint64_t>> seen;
#else
  std::set<std::pair<std::int32_t, std::uint64_t>> seen;
#endif
  std::string failures;
  for (const ProcTarget& target : targets) {
    if (!seen.emplace(target.pid.v, target.starttime).second) continue;
    // One vanished child must not abort the rest of the tree: deliver to every
    // target that still verifies and report the ones that did not.
    const auto result = send_process_signal(target.pid, target.starttime, kind);
    if (result.has_value()) continue;
    if (!failures.empty()) failures.append("; ");
    failures.append(std::format("{} (PID {}): {}", target.name, target.pid.v, result.error()));
  }
  if (!failures.empty()) return std::unexpected(std::move(failures));
  return {};
}

FreeWatchVerdict free_watch_verdict(std::chrono::milliseconds elapsed, bool holder_present,
                                    bool ports_available) {
  if (elapsed < std::chrono::milliseconds{500}) return FreeWatchVerdict::Wait;
  if (holder_present) {
    return elapsed >= std::chrono::milliseconds{1500} ? FreeWatchVerdict::StillHeld
                                                     : FreeWatchVerdict::Wait;
  }
  if (!ports_available && elapsed < std::chrono::milliseconds{1500}) {
    return FreeWatchVerdict::Wait;
  }
  return ports_available ? FreeWatchVerdict::Freed : FreeWatchVerdict::Unavailable;
}

}  // namespace vt
