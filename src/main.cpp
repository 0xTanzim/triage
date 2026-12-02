#include <sys/utsname.h>
#include <unistd.h>

#include <array>
#include <csignal>
#include <cstdio>
#include <exception>
#include <format>
#include <iterator>
#include <string>
#include <string_view>
#include <variant>
#include <version>
#if !defined(TRIAGE_FORCE_FALLBACKS) && defined(__cpp_lib_print)
#include <print>
#endif

#include "app/monitor.hpp"
#include "cli/parse.hpp"
#include "compat/features.hpp"

namespace {

void write_line(FILE* stream, std::string_view text) {
#if !defined(TRIAGE_FORCE_FALLBACKS) && defined(__cpp_lib_print)
  std::println(stream, "{}", text);
#else
  std::fwrite(text.data(), 1, text.size(), stream);
  std::fputc('\n', stream);
#endif
}

void print_version(bool as_json) {
  struct utsname uts {};
  std::string target = "unknown";
  if (::uname(&uts) == 0) target = std::format("{}-{}", uts.machine, uts.sysname);
  if (as_json) {
    std::string feats_json;
    for (const auto& feature : vt::feature_report()) {
      if (!feats_json.empty()) feats_json += ',';
      feats_json += std::format("\"{}\":{}", feature.name, feature.enabled ? "true" : "false");
    }
    write_line(
        stdout,
        std::format(
            "{{\"name\":\"triage\",\"version\":\"1.0.0\",\"target\":\"{}\","
            "\"standard\":\"C++{}\",\"cplusplus\":{},\"features\":{{{}}}}}",
            target, TRIAGE_CXX_STANDARD, __cplusplus, feats_json));
    return;
  }
  write_line(stdout, std::format("triage {}", "1.0.0"));
  write_line(stdout, std::format("target: {}", target));
  write_line(stdout, std::format("compiler: {}", __VERSION__));
  // __cplusplus reports the draft value (202400 for C++26 on GCC 16), which is
  // not the language name a user asked for. The requirement comes from CMake.
  write_line(stdout, std::format("standard: C++{} (__cplusplus={})", TRIAGE_CXX_STANDARD,
                                 __cplusplus));
  std::string feats = "features:";
  for (const auto& feature : vt::feature_report()) {
    feats += std::format(" {}={}", feature.name, feature.enabled ? "yes" : "fallback");
  }
  write_line(stdout, feats);
}

int dispatch(int argc, char** argv, bool tty) {
  auto parsed = vt::parse_args(argc, argv, tty);
  if (auto* error = std::get_if<vt::ParseError>(&parsed.command)) {
    write_line(stderr, std::format("triage: {}\n\n{}", error->message, vt::usage_text()));
    return 2;
  }
  if (const auto* help = std::get_if<vt::HelpCmd>(&parsed.command)) {
    if (help->json) {
      write_line(
          stdout,
          "{\"name\":\"triage\",\"flags\":[\"--rate\",\"--theme\",\"--history\","
          "\"--ascii\",\"--no-color\",\"--no-mouse\",\"--no-gpu\",\"--version\",\"--help\",\"--json\"]}");
    } else {
      std::fwrite(vt::usage_text().data(), 1, vt::usage_text().size(), stdout);
    }
    return 0;
  }
  if (const auto* ver = std::get_if<vt::VersionCmd>(&parsed.command)) {
    print_version(ver->json);
    return 0;
  }
  if (const auto* options = std::get_if<vt::OptionsCmd>(&parsed.command)) {
    return vt::run_monitor(options->options);
  }
  return 2;  // unreachable: the variant is fully handled above
}

void write_stderr_noexcept(std::string_view msg) noexcept {
  while (!msg.empty()) {
    const ssize_t n = ::write(STDERR_FILENO, msg.data(), msg.size());
    if (n <= 0) break;
    msg.remove_prefix(static_cast<std::size_t>(n));
  }
}

}  // namespace

int main(int argc, char** argv) {
  // A closed downstream pipe is normal termination, not a crash: every writer
  // checks write_all and stops quietly. Without this the default SIGPIPE
  // action would kill the process mid-write.
  struct sigaction pipe_action {};
  pipe_action.sa_handler = SIG_IGN;
  ::sigemptyset(&pipe_action.sa_mask);
  ::sigaction(SIGPIPE, &pipe_action, nullptr);
  const bool tty = ::isatty(STDOUT_FILENO) != 0;
  try {
    return dispatch(argc, argv, tty);
  } catch (const std::exception& error) {
    std::array<char, 256> buf{};
    const auto res = std::format_to_n(buf.data(), buf.size() - 1,
                                      "triage: internal error: {}\n", error.what());
    *res.out = '\0';
    write_stderr_noexcept(std::string_view(buf.data(), static_cast<std::size_t>(res.out - buf.data())));
    return 1;
  } catch (...) {
    write_stderr_noexcept("triage: internal error\n");
    return 1;
  }
}
