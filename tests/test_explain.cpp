// The explain overlay's content: what the sampler actually managed to read,
// stated from the model's honesty fields alone. The reason vocabulary and the
// down-since shape are shared with `info --explain`, so the tests assert the
// exact strings rather than a paraphrase.
#include <string>

#include "cli/info.hpp"
#include "fake_snapshot.hpp"
#include "harness.hpp"
#include "render/dashboard.hpp"
#include "render/theme.hpp"
#include "terminal/capabilities.hpp"

using namespace vt;

namespace {

// Per-section absent(), local to this file: every section has its own type.
Snapshot absent(Snapshot s, std::string_view section,
                Availability why = Availability::NotExposed,
                const char* source = "/test/source") {
  const SourceId id{source};
  if (section == kSectionSystem) s.system = Metric<SystemInfo>::absent(why, id);
  if (section == kSectionCpu) s.cpu = Metric<CpuSample>::absent(why, id);
  if (section == kSectionMemory) s.mem = Metric<MemSample>::absent(why, id);
  if (section == kSectionDisks) s.disks = Metric<std::vector<DiskSample>>::absent(why, id);
  if (section == kSectionNetwork) s.net = Metric<std::vector<NetSample>>::absent(why, id);
  if (section == kSectionProcesses) s.processes = Metric<ProcessSummary>::absent(why, id);
  if (section == kSectionSensors) s.sensors = Metric<SensorSet>::absent(why, id);
  if (section == kSectionGpu) s.gpus = Metric<std::vector<GpuInfo>>::absent(why, id);
  if (section == kSectionEnvironment) s.environment = Metric<EnvironmentInfo>::absent(why, id);
  return s;
}

Snapshot failing(Snapshot s, std::string_view section) {
  s = absent(std::move(s), section, Availability::TransientFailure);
  s.failing.push_back(FailingSection{std::string(section), Availability::TransientFailure, s.wall});
  return s;
}

bool contains(const std::string& text, std::string_view needle) {
  return text.find(needle) != std::string::npos;
}

}  // namespace

VT_TEST(explain_healthy_snapshot_states_current_and_window) {
  const auto text = explain_text(fake_snapshot(), false);
  VT_CHECK(contains(text, "sampling window 1s"));
  VT_CHECK(contains(text, "cpu \u2014 current"));
  VT_CHECK(contains(text, "memory \u2014 current"));
  VT_CHECK(contains(text, "processes \u2014 current"));
  // The source each reading came from is part of the story — including the
  // source an absent section attempted (the fixture's absent sensors point at
  // /sys/class/hwmon, and the overlay says so).
  VT_CHECK(contains(text, "source /sys/class/hwmon"));
  VT_CHECK(contains(text, "source /proc/stat") || contains(text, "source test"));
}

VT_TEST(explain_absent_section_names_reason_and_source) {
  const auto text = explain_text(absent(fake_snapshot(), kSectionSensors), false);
  VT_CHECK(contains(text, "sensors \u2014 absent (not exposed)"));
  VT_CHECK(contains(text, "  source /test/source"));
  // The vocabulary is the info --explain dictionary, not a new dialect.
  InfoRenderOptions info_options;
  info_options.plain = true;
  info_options.explain = true;
  Capabilities caps;
  caps.is_tty = false;
  caps.color = ColorDepth::None;
  caps.utf8 = true;
  const auto info = render_info(absent(fake_snapshot(), kSectionSensors), info_options, caps);
  VT_CHECK(contains(info, "not exposed"));
  VT_CHECK(contains(text, "not exposed"));
}

VT_TEST(explain_absent_reasons_use_the_shared_vocabulary) {
  for (const Availability why : {Availability::NeedsRoot, Availability::PermissionDenied,
                                 Availability::UnsupportedPlatform, Availability::ParseFailure}) {
    const auto text = explain_text(absent(fake_snapshot(), kSectionGpu, why), false);
    VT_CHECK(contains(text, to_string(why)));
    VT_CHECK(contains(text, "gpu \u2014 absent"));
  }
}

VT_TEST(explain_down_section_names_since_and_why) {
  const auto text = explain_text(failing(fake_snapshot(), kSectionCpu), false);
  VT_CHECK(contains(text, "cpu \u2014 down since "));
  VT_CHECK(contains(text, "(unavailable now)"));
  VT_CHECK(contains(text, "  source /test/source"));
}

VT_TEST(explain_slow_tiers_state_their_age) {
  Snapshot stale = fake_snapshot();
  stale.processes_age = std::chrono::milliseconds{5000};
  SensorSet sensors;
  sensors.temps.push_back({"Package id 0", 60.0});
  stale.sensors = Metric<SensorSet>::ok(std::move(sensors), SourceId{"/sys/class/hwmon"});
  stale.sensors_age = std::chrono::milliseconds{8000};
  const auto text = explain_text(stale, false);
  VT_CHECK(contains(text, "  age 5s"));
  VT_CHECK(contains(text, "  age 8s"));
  // Fresh tiers say nothing about age: the absence of the line is the claim.
  const auto fresh = explain_text(fake_snapshot(), false);
  VT_CHECK(!contains(fresh, "  age "));
}

VT_TEST(explain_names_missing_rate_windows) {
  Snapshot snapshot = fake_snapshot();
  auto disks = *snapshot.disks;
  DiskSample windowless = disks[0];
  windowless.mount_point = "/windowless";
  disks.push_back(windowless);
  snapshot.disks = Metric<std::vector<DiskSample>>::ok(std::move(disks), SourceId{"test"});
  auto ifaces = *snapshot.net;
  NetSample norate = ifaces[0];
  norate.name = "eth9";
  norate.rx_bps = std::nullopt;
  norate.tx_bps = std::nullopt;
  ifaces.push_back(norate);
  snapshot.net = Metric<std::vector<NetSample>>::ok(std::move(ifaces), SourceId{"test"});
  const auto text = explain_text(snapshot, false);
  VT_CHECK(contains(text, "/windowless: no rate window yet"));
  VT_CHECK(contains(text, "eth9: no rate window yet"));
}

VT_TEST(explain_names_cpuset_and_unreadable_cores) {
  const auto outside =
      explain_text(fake_machine(FakeMachine{.cores = 4, .cpuset_known = true,
                                            .allowed_cpus = {0, 1}}),
                   false);
  VT_CHECK(contains(outside, "2 of 4 cores outside the cpuset"));
  const auto unread =
      explain_text(fake_machine(FakeMachine{.cores = 8, .unread_percent_every = 3}), false);
  VT_CHECK(contains(unread, "core rates unreadable"));
}

VT_TEST(explain_names_frequency_source_and_dropped_processes) {
  const auto text = explain_text(fake_snapshot(), false);
  VT_CHECK(contains(text, "frequency from cpuinfo"));

  Snapshot dropped = fake_snapshot();
  auto procs = *dropped.processes;
  procs.dropped = 12;
  dropped.processes = Metric<ProcessSummary>::ok(std::move(procs), SourceId{"test"});
  dropped.processes_age = std::chrono::milliseconds{5000};
  const auto dropped_text = explain_text(dropped, false);
  VT_CHECK(contains(dropped_text, "12 processes dropped by the scan cap"));
  VT_CHECK(contains(dropped_text, "  age 5s"));
}

VT_TEST(explain_survives_ascii_mode) {
  const auto text = explain_text(absent(fake_snapshot(), kSectionSensors), true);
  VT_CHECK(contains(text, "sensors - absent (not exposed)"));
  for (const char c : text) {
    VT_CHECK(static_cast<unsigned char>(c) < 0x80);
  }
}

VT_TEST(explain_absent_gpu_section_has_no_value_line) {
  // An absent section states why it is absent and nothing that looks like a
  // value — the same never-invent rule as every other face.
  const auto text = explain_text(absent(fake_snapshot(), kSectionGpu), false);
  VT_CHECK(contains(text, "gpu \u2014 absent"));
  VT_CHECK(!contains(text, "adapters"));
}
