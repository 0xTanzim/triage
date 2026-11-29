#include <sys/utsname.h>
#include <unistd.h>

#include <algorithm>
#include <csignal>
#include <cstdio>
#include <format>
#include <string>
#include <variant>
#include <vector>

#include "app/monitor.hpp"
#include "cli/batch.hpp"
#include "cli/config.hpp"
#include "cli/info.hpp"
#include "cli/json.hpp"
#include "cli/options.hpp"
#include "compat/features.hpp"
#include "sampling/snapshot.hpp"
#include "terminal/capabilities.hpp"
#include "terminal/driver.hpp"

namespace {

void print_version() {
  struct utsname uts {};
  std::string target = "unknown";
  if (::uname(&uts) == 0) target = std::format("{}-{}", uts.machine, uts.sysname);
  std::printf("vitals %s\n", "0.1.0");
  std::printf("target: %s\n", target.c_str());
  std::printf("compiler: %s\n", __VERSION__);
  std::printf("features:");
  for (const auto& feature : vt::feature_report()) {
    std::printf(" %s=%s", feature.name.c_str(), feature.enabled ? "yes" : "fallback");
  }
  std::printf("\n");
}

// Exit 3 means "no data": it must reflect the sections that were actually
// asked for and rendered, sensors, gpu and environment included. Checking a
// fixed subset made `--only sensors` print values and still exit 3.
bool any_selected_section_available(const vt::Snapshot& snapshot,
                                    const std::vector<std::string>& sections) {
  const auto wanted = [&](std::string_view name) {
    if (sections.empty()) return true;
    return std::find(sections.begin(), sections.end(), name) != sections.end();
  };
  return (wanted(vt::kSectionSystem) && snapshot.system.available()) ||
         (wanted(vt::kSectionCpu) && snapshot.cpu.available()) ||
         (wanted(vt::kSectionMemory) && snapshot.mem.available()) ||
         (wanted(vt::kSectionDisks) && snapshot.disks.available()) ||
         (wanted(vt::kSectionNetwork) && snapshot.net.available()) ||
         (wanted(vt::kSectionProcesses) && snapshot.processes.available()) ||
         (wanted(vt::kSectionSensors) && snapshot.sensors.available()) ||
         (wanted(vt::kSectionGpu) && snapshot.gpus.available()) ||
         (wanted(vt::kSectionEnvironment) && snapshot.environment.available());
}

}  // namespace

namespace {

int dispatch(int argc, char** argv, bool tty);

}  // namespace

int main(int argc, char** argv) {
  // A closed downstream pipe is normal termination, not a crash: every
  // writer checks write_all and stops quietly (the closed-output-stream
  // contract). Without this the default SIGPIPE action would kill the
  // process mid-write instead.
  ::signal(SIGPIPE, SIG_IGN);
  const bool tty = ::isatty(STDOUT_FILENO) != 0;
  try {
    return dispatch(argc, argv, tty);
  } catch (const std::exception& error) {
    std::fprintf(stderr, "vitals: internal error: %s\n", error.what());
    return 1;
  }
}

namespace {

int dispatch(int argc, char** argv, bool tty) {
  auto parsed = vt::parse_args(argc, argv, tty);

  if (auto* error = std::get_if<vt::ParseError>(&parsed.command)) {
    std::fprintf(stderr, "vitals: %s\n\n%s", error->message.c_str(), vt::usage_text().c_str());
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
  if (const auto* monitor = std::get_if<vt::MonitorCmd>(&parsed.command)) {
    const vt::ResolvedMonitor resolved = vt::resolve_monitor(*monitor);
    if (!resolved.error.empty()) {
      std::fprintf(stderr, "vitals: %s\n\n%s", resolved.error.c_str(), vt::usage_text().c_str());
      return 2;
    }
    if (resolved.options.batch) return vt::run_batch(resolved.options);
    return vt::run_monitor(resolved.options);
  }

  const auto* info = std::get_if<vt::InfoCmd>(&parsed.command);
  if (info == nullptr) return 2;  // unreachable: variant fully handled above

  vt::Baselines baselines;
  const vt::Snapshot snapshot = vt::collect(vt::CollectOptions{}, baselines);
  const vt::Capabilities caps = vt::detect_terminal(STDOUT_FILENO);

  std::string output;
  if (info->json) {
    output = vt::snapshot_to_json(snapshot, info->sections);
  } else {
    vt::InfoRenderOptions render_options;
    render_options.plain = info->plain;
    render_options.explain = info->explain;
    render_options.no_color = info->no_color;
    render_options.sections = info->sections;
    output = vt::render_info(snapshot, render_options, caps);
  }

  if (!vt::write_all(STDOUT_FILENO, output)) {
    return 0;  // closed pipe: quiet, successful termination
  }
  return any_selected_section_available(snapshot, info->sections) ? 0 : 3;
}

}  // namespace
