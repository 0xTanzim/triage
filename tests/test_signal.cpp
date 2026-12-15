// The safe-signal contract, exercised against a real child process. These are
// the only tests allowed to signal anything, and they only signal a child this
// test created.
#include <signal.h>
#include <sys/wait.h>
#include <unistd.h>

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <fstream>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include "app/signal.hpp"
#include "harness.hpp"
#include "parsers/linux.hpp"
#include "platform/linux/sources.hpp"

using namespace vt;

namespace {

std::uint64_t child_starttime(pid_t pid) {
  std::ifstream stat("/proc/" + std::to_string(pid) + "/stat");
  const std::string text((std::istreambuf_iterator<char>(stat)),
                         std::istreambuf_iterator<char>());
  const auto parsed = parsers::parse_proc_pid_stat(Pid{pid}, text);
  return parsed.has_value() ? parsed->starttime : 0;
}

std::uint64_t starttime_of(pid_t pid) {
  const Metric<std::uint64_t> starttime = linux_sources::process_starttime(Pid{pid});
  if (!starttime.available()) return 0;
  return *starttime;
}

bool alive(pid_t pid) {
  int status = 0;
  return ::waitpid(pid, &status, WNOHANG) == 0;
}

// A signalled child becomes a zombie promptly, but not synchronously: the
// signal is queued before the delivering syscall returns, the exit is not.
// waitpid() here both polls and reaps, so the exit status is returned instead
// of being discarded by a second wait.
std::optional<int> reap_with_timeout(pid_t pid) {
  for (int attempt = 0; attempt < 500; ++attempt) {
    int status = 0;
    const pid_t reaped = ::waitpid(pid, &status, WNOHANG);
    if (reaped == pid) return status;
    if (reaped < 0) return std::nullopt;  // already reaped: no status left
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
  return std::nullopt;
}

void expect_sigterm_exit(pid_t pid) {
  const std::optional<int> status = reap_with_timeout(pid);
  VT_CHECK(status.has_value());
  VT_CHECK(WIFSIGNALED(*status));
  VT_CHECK_EQ(WTERMSIG(*status), SIGTERM);
}

std::size_t count_occurrences(std::string_view haystack, std::string_view needle) {
  if (needle.empty()) return 0;
  std::size_t count = 0;
  std::size_t pos = haystack.find(needle);
  while (pos != std::string_view::npos) {
    ++count;
    pos = haystack.find(needle, pos + needle.size());
  }
  return count;
}

struct Child {
  pid_t pid{-1};
  ~Child() {
    if (pid > 0) {
      ::kill(pid, SIGKILL);
      int status = 0;
      ::waitpid(pid, &status, 0);
    }
  }
};

Child spawn_paused() {
  const pid_t pid = ::fork();
  if (pid == 0) {
    for (;;) ::pause();
  }
  return Child{pid};
}

}  // namespace

VT_TEST(signal_refuses_init_and_the_monitor_itself) {
  const auto init = send_process_signal(Pid{1}, 0, SignalKind::Terminate);
  VT_CHECK(!init.has_value());
  VT_CHECK(init.error().find("PID 1 or 2") != std::string::npos);
  const auto self = send_process_signal(Pid{::getpid()}, 0, SignalKind::Terminate);
  VT_CHECK(!self.has_value());
  VT_CHECK(self.error().find("this monitor") != std::string::npos);
}

VT_TEST(signal_refuses_a_changed_starttime) {
  Child child = spawn_paused();
  VT_CHECK(child.pid > 0);
  VT_CHECK(alive(child.pid));
  const std::uint64_t starttime = child_starttime(child.pid);
  VT_CHECK(starttime != 0);
  const auto result =
      send_process_signal(Pid{child.pid}, starttime + 1, SignalKind::Terminate);
  VT_CHECK(!result.has_value());
  VT_CHECK(result.error().find("identity changed") != std::string::npos);
  VT_CHECK(alive(child.pid));  // no signal was delivered
}

VT_TEST(signal_delivers_sigterm_to_the_verified_child) {
  Child child = spawn_paused();
  VT_CHECK(child.pid > 0);
  const std::uint64_t starttime = child_starttime(child.pid);
  VT_CHECK(starttime != 0);
  const auto result =
      send_process_signal(Pid{child.pid}, starttime, SignalKind::Terminate);
  VT_CHECK(result.has_value());
  int status = 0;
  VT_CHECK(::waitpid(child.pid, &status, 0) == child.pid);
  VT_CHECK(WIFSIGNALED(status));
  VT_CHECK_EQ(WTERMSIG(status), SIGTERM);
  child.pid = -1;  // reaped
}

VT_TEST(signal_after_reap_is_an_error_not_a_delivery) {
  Child child = spawn_paused();
  VT_CHECK(child.pid > 0);
  const pid_t pid = child.pid;
  const std::uint64_t starttime = child_starttime(pid);
  VT_CHECK(starttime != 0);
  // Reap the child without signalling it, then try the stale identity.
  ::kill(pid, SIGKILL);
  int status = 0;
  VT_CHECK(::waitpid(pid, &status, 0) == pid);
  child.pid = -1;
  const auto result =
      send_process_signal(Pid{pid}, starttime, SignalKind::Terminate);
  VT_CHECK(!result.has_value());
}

VT_TEST(signal_multi_delivers_to_every_verified_child) {
  Child first = spawn_paused();
  Child second = spawn_paused();
  VT_CHECK(first.pid > 0);
  VT_CHECK(second.pid > 0);
  const std::uint64_t first_start = starttime_of(first.pid);
  const std::uint64_t second_start = starttime_of(second.pid);
  VT_CHECK(first_start != 0);
  VT_CHECK(second_start != 0);
  const std::vector<ProcTarget> targets = {
      ProcTarget{Pid{first.pid}, first_start, "first"},
      ProcTarget{Pid{second.pid}, second_start, "second"},
  };
  const auto result = send_process_signals(targets, SignalKind::Terminate);
  VT_CHECK(result.has_value());
  expect_sigterm_exit(first.pid);
  expect_sigterm_exit(second.pid);
  first.pid = -1;  // reaped
  second.pid = -1;
}

VT_TEST(signal_multi_reports_a_stale_target_and_still_delivers) {
  Child stale = spawn_paused();
  Child valid = spawn_paused();
  VT_CHECK(stale.pid > 0);
  VT_CHECK(valid.pid > 0);
  const std::uint64_t stale_start = starttime_of(stale.pid);
  const std::uint64_t valid_start = starttime_of(valid.pid);
  VT_CHECK(stale_start != 0);
  VT_CHECK(valid_start != 0);
  const std::vector<ProcTarget> targets = {
      // The captured identity no longer matches the live process.
      ProcTarget{Pid{stale.pid}, stale_start + 1, "stale-child"},
      ProcTarget{Pid{valid.pid}, valid_start, "valid-child"},
  };
  const auto result = send_process_signals(targets, SignalKind::Terminate);
  VT_CHECK(!result.has_value());
  VT_CHECK(result.error().find("stale-child (PID " + std::to_string(stale.pid) +
                               "): process identity changed") != std::string::npos);
  VT_CHECK(alive(stale.pid));  // the stale target was never signalled
  expect_sigterm_exit(valid.pid);
  valid.pid = -1;  // reaped
}

VT_TEST(signal_multi_refuses_init_and_the_monitor_itself) {
  const Pid self{::getpid()};
  const std::vector<ProcTarget> targets = {
      ProcTarget{Pid{1}, 0, "init"},
      ProcTarget{Pid{2}, 0, "kthreadd"},
      ProcTarget{self, 0, "monitor"},
  };
  const auto result = send_process_signals(targets, SignalKind::Terminate);
  VT_CHECK(!result.has_value());
  const std::string& error = result.error();
  VT_CHECK(error.find("init (PID 1): refusing to signal PID 1 or 2") != std::string::npos);
  VT_CHECK(error.find("kthreadd (PID 2): refusing to signal PID 1 or 2") !=
           std::string::npos);
  VT_CHECK(error.find("monitor (PID " + std::to_string(self.v) +
                      "): refusing to signal this monitor") != std::string::npos);
}

VT_TEST(signal_multi_reports_a_duplicate_target_once) {
  Child child = spawn_paused();
  VT_CHECK(child.pid > 0);
  const std::uint64_t start = starttime_of(child.pid);
  VT_CHECK(start != 0);
  const std::string label = "ghost (PID " + std::to_string(child.pid) + ")";
  const std::vector<ProcTarget> targets = {
      ProcTarget{Pid{child.pid}, start + 1, "ghost"},
      ProcTarget{Pid{child.pid}, start + 1, "ghost"},
  };
  const auto result = send_process_signals(targets, SignalKind::Terminate);
  VT_CHECK(!result.has_value());
  VT_CHECK_EQ(count_occurrences(result.error(), label), std::size_t{1});
  VT_CHECK(alive(child.pid));  // deduplicated, and the identity never verified
}

VT_TEST(signal_multi_rejects_an_empty_target_list) {
  const auto result = send_process_signals({}, SignalKind::Terminate);
  VT_CHECK(!result.has_value());
  VT_CHECK(result.error().find("no signal targets") != std::string::npos);
}

VT_TEST(signal_refuses_zero_starttime_and_nonpositive_pid) {
  Child child = spawn_paused();
  VT_CHECK(child.pid > 0);
  const auto zero_start = send_process_signal(Pid{child.pid}, 0, SignalKind::Terminate);
  VT_CHECK(!zero_start.has_value());
  VT_CHECK(zero_start.error().find("starttime 0") != std::string::npos);
  VT_CHECK(alive(child.pid));
  const auto zero_pid = send_process_signal(Pid{0}, 1, SignalKind::Terminate);
  VT_CHECK(!zero_pid.has_value());
  const auto negative_pid = send_process_signal(Pid{-1}, 1, SignalKind::Terminate);
  VT_CHECK(!negative_pid.has_value());
}

VT_TEST(signal_multi_same_pid_different_starttime_both_verified) {
  Child child = spawn_paused();
  VT_CHECK(child.pid > 0);
  const std::uint64_t start = starttime_of(child.pid);
  VT_CHECK(start != 0);
  const std::string label = "ghost (PID " + std::to_string(child.pid) + ")";
  const std::vector<ProcTarget> targets = {
      ProcTarget{Pid{child.pid}, start + 1, "ghost"},
      ProcTarget{Pid{child.pid}, start, "ghost"},
  };
  const auto result = send_process_signals(targets, SignalKind::Terminate);
  VT_CHECK(!result.has_value());
  VT_CHECK_EQ(count_occurrences(result.error(), label), std::size_t{1});
  expect_sigterm_exit(child.pid);
  child.pid = -1;
}

VT_TEST(free_watch_never_claims_freed_without_fresh_table) {
  using namespace std::chrono_literals;
  VT_CHECK(free_watch_verdict(0ms, false, true) == FreeWatchVerdict::Wait);
  VT_CHECK(free_watch_verdict(499ms, false, true) == FreeWatchVerdict::Wait);
  VT_CHECK(free_watch_verdict(500ms, false, true) == FreeWatchVerdict::Freed);
  VT_CHECK(free_watch_verdict(1499ms, false, false) == FreeWatchVerdict::Wait);
  VT_CHECK(free_watch_verdict(1500ms, false, false) == FreeWatchVerdict::Unavailable);
  VT_CHECK(free_watch_verdict(60000ms, false, false) == FreeWatchVerdict::Unavailable);
  VT_CHECK(free_watch_verdict(1499ms, true, true) == FreeWatchVerdict::Wait);
  VT_CHECK(free_watch_verdict(1500ms, true, true) == FreeWatchVerdict::StillHeld);
  VT_CHECK(free_watch_verdict(1500ms, true, false) == FreeWatchVerdict::StillHeld);
  VT_CHECK(free_watch_verdict(60000ms, true, true) == FreeWatchVerdict::StillHeld);
}
