// Process-level contract tests: the real binary, real exit codes, real pipes.
#include <sys/wait.h>
#include <unistd.h>

#include <cstdio>
#include <string>

#include "harness.hpp"

#ifndef VT_BINARY_PATH
#define VT_BINARY_PATH "vitals"
#endif

namespace {

struct Run {
  int status{0};
  std::string output;
};

Run run_command(const std::string& shell_command) {
  Run result;
  FILE* pipe = popen(shell_command.c_str(), "r");
  if (pipe == nullptr) return result;
  char buffer[4096];
  while (std::fgets(buffer, sizeof buffer, pipe) != nullptr) result.output.append(buffer);
  const int raw = pclose(pipe);
  result.status = WIFEXITED(raw) ? WEXITSTATUS(raw) : raw;
  return result;
}

Run run_vitals(const std::string& args) {
  return run_command(std::string(VT_BINARY_PATH) + " " + args + " 2>/dev/null");
}

}  // namespace

VT_TEST(cli_help_exits_zero) {
  const auto r = run_vitals("--help");
  VT_CHECK_EQ(r.status, 0);
  VT_CHECK(r.output.find("Usage") != std::string::npos);
}

VT_TEST(cli_version_exits_zero_and_reports_target) {
  const auto r = run_vitals("--version");
  VT_CHECK_EQ(r.status, 0);
  VT_CHECK(r.output.find("vitals 0.1.0") != std::string::npos);
  VT_CHECK(r.output.find("target:") != std::string::npos);
  VT_CHECK(r.output.find("features:") != std::string::npos);
}

VT_TEST(cli_info_json_exits_zero) {
  const auto r = run_vitals("info --json");
  VT_CHECK_EQ(r.status, 0);
  VT_CHECK(!r.output.empty());
  VT_CHECK_EQ(r.output.front(), '{');
  VT_CHECK(r.output.find("\"schema_version\":1") != std::string::npos);
}

VT_TEST(cli_info_only_filters_sections) {
  const auto r = run_vitals("info --only cpu --json");
  VT_CHECK_EQ(r.status, 0);
  VT_CHECK(r.output.find("\"cpu\"") != std::string::npos);
  VT_CHECK(r.output.find("\"memory\"") == std::string::npos);
}

VT_TEST(cli_exit_status_matches_the_rendered_sections) {
  // Exit 3 means "no data for what you asked for". The availability check used
  // to omit sensors/gpu, so `--only sensors` printed values and still exited 3.
  // The assertion stays host-independent: a dash in the output means exit 3;
  // a rendered value means exit 0.
  for (const std::string section : {"sensors", "gpu"}) {
    const auto r = run_vitals("info --only " + section + " --plain");
    const bool rendered_dash = r.output.find(" -") != std::string::npos;
    if (r.status == 3) {
      VT_CHECK(rendered_dash);
    } else {
      VT_CHECK_EQ(r.status, 0);
      VT_CHECK(!rendered_dash);
    }
  }
}

VT_TEST(cli_unknown_flag_exits_two) {
  VT_CHECK_EQ(run_vitals("info --nope").status, 2);
  VT_CHECK_EQ(run_vitals("monitor --nope").status, 2);
}

VT_TEST(cli_unknown_subcommand_exits_two) {
  VT_CHECK_EQ(run_vitals("nope").status, 2);
}

VT_TEST(cli_monitor_without_tty_exits_two) {
  const auto r = run_vitals("monitor");
  VT_CHECK_EQ(r.status, 2);
}

VT_TEST(cli_conflicting_formats_exit_two) {
  VT_CHECK_EQ(run_vitals("info --json --plain").status, 2);
}

VT_TEST(cli_closed_pipe_is_quiet_success) {
  // No shell: fork the binary with stdout on a pipe, read 20 bytes, close the
  // read end while it is still writing, and check that it exits 0 without a
  // diagnostic on stderr. This works on any POSIX system, with or without bash.
  int out_pipe[2];
  int err_pipe[2];
  VT_CHECK(::pipe(out_pipe) == 0);
  VT_CHECK(::pipe(err_pipe) == 0);
  const pid_t pid = ::fork();
  VT_CHECK(pid >= 0);
  if (pid == 0) {
    ::dup2(out_pipe[1], STDOUT_FILENO);
    ::dup2(err_pipe[1], STDERR_FILENO);
    for (const int fd : {out_pipe[0], out_pipe[1], err_pipe[0], err_pipe[1]}) ::close(fd);
    ::execl(VT_BINARY_PATH, "vitals", "info", "--json", static_cast<char*>(nullptr));
    ::_exit(127);
  }
  ::close(out_pipe[1]);
  ::close(err_pipe[1]);
  char buffer[20];
  const ssize_t got = ::read(out_pipe[0], buffer, sizeof buffer);
  VT_CHECK(got > 0);
  ::close(out_pipe[0]);  // the reader goes away while the writer still has data
  std::string errors;
  while (true) {
    char chunk[256];
    const ssize_t n = ::read(err_pipe[0], chunk, sizeof chunk);
    if (n <= 0) break;
    errors.append(chunk, static_cast<std::size_t>(n));
  }
  ::close(err_pipe[0]);
  int raw = 0;
  ::waitpid(pid, &raw, 0);
  VT_CHECK(WIFEXITED(raw));
  VT_CHECK_EQ(WEXITSTATUS(raw), 0);
  VT_CHECK(errors.empty());
}
