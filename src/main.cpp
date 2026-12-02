#include <sys/utsname.h>
#include <unistd.h>

#include <csignal>
#include <cstdio>
#include <format>
#include <string>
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

void print_version() {
  struct utsname uts {};
  std::string target = "unknown";
  if (::uname(&uts) == 0) target = std::format("{}-{}", uts.machine, uts.sysname);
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
  if (std::holds_alternative<vt::HelpCmd>(parsed.command)) {
    std::fputs(vt::usage_text().c_str(), stdout);
    return 0;
  }
  if (std::holds_alternative<vt::VersionCmd>(parsed.command)) {
    print_version();
    return 0;
  }
  if (const auto* options = std::get_if<vt::OptionsCmd>(&parsed.command)) {
    return vt::run_monitor(options->options);
  }
  return 2;  // unreachable: the variant is fully handled above
}

}  // namespace

int main(int argc, char** argv) {
  // A closed downstream pipe is normal termination, not a crash: every writer
  // checks write_all and stops quietly. Without this the default SIGPIPE
  // action would kill the process mid-write.
  ::signal(SIGPIPE, SIG_IGN);
  const bool tty = ::isatty(STDOUT_FILENO) != 0;
  try {
    return dispatch(argc, argv, tty);
  } catch (const std::exception& error) {
    std::fprintf(stderr, "triage: internal error: %s\n", error.what());
    return 1;
  } catch (...) {
    std::fputs("triage: internal error\n", stderr);
    return 1;
  }
}
