// The safe-signal contract, exercised against a real child process. These are
// the only tests allowed to signal anything, and they only signal a child this
// test created.
#include <signal.h>
#include <sys/wait.h>
#include <unistd.h>

#include <fstream>
#include <string>

#include "app/signal.hpp"
#include "harness.hpp"
#include "parsers/linux.hpp"

using namespace vt;

namespace {

std::uint64_t child_starttime(pid_t pid) {
  std::ifstream stat("/proc/" + std::to_string(pid) + "/stat");
  const std::string text((std::istreambuf_iterator<char>(stat)),
                         std::istreambuf_iterator<char>());
  const auto parsed = parsers::parse_proc_pid_stat(Pid{pid}, text);
  return parsed.has_value() ? parsed->starttime : 0;
}

bool alive(pid_t pid) {
  int status = 0;
  return ::waitpid(pid, &status, WNOHANG) == 0;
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
