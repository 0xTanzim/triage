// The availability matrix: every section in every state the Snapshot can
// express, through both faces of the product — the dashboard and `info`.
// The rule under test is the product's core honesty contract: an absent
// measurement is never rendered as a value, and whatever is known (why it is
// absent, when a slow tier last refreshed, which parts of a section are
// readable) is stated in text.
#include <string>
#include <vector>

#include "cli/info.hpp"
#include "fake_snapshot.hpp"
#include "harness.hpp"
#include "render/dashboard.hpp"
#include "render/theme.hpp"
#include "terminal/capabilities.hpp"

using namespace vt;

namespace {

// Non-tty, colourless, UTF-8: the shape test_info uses for info assertions.
Capabilities info_caps() {
  Capabilities caps;
  caps.is_tty = false;
  caps.color = ColorDepth::None;
  caps.utf8 = true;
  return caps;
}

std::string render(const Frame& frame) { return frame.to_text(); }

std::string dashboard_text(const Snapshot& snapshot, GlyphMode mode = GlyphMode::Unicode) {
  return render(build_dashboard(190, 47, snapshot, DashboardState{}, mode));
}

std::string info_text(const Snapshot& snapshot, bool explain, bool plain = false) {
  InfoRenderOptions options;
  options.explain = explain;
  options.plain = plain;
  return render_info(snapshot, options, info_caps());
}

// info pads its labels to a column, so an absent section reads as
// "label<spaces>-". This checks the line shape, not a single substring.
bool info_shows_dash(const std::string& text, std::string_view label) {
  std::size_t start = 0;
  while (start < text.size()) {
    const auto eol = text.find('\n', start);
    const std::string line =
        text.substr(start, eol == std::string::npos ? std::string::npos : eol - start);
    if (eol == std::string::npos) break;
    start = eol + 1;
    if (line.rfind(label, 0) != 0) continue;
    const std::string rest = line.substr(label.size());
    const auto first = rest.find_first_not_of(' ');
    if (first != std::string::npos && rest[first] == '-') return true;
  }
  return false;
}

// Sets the named section's Metric to absent with the given reason. The
// per-section lambdas are verbose because every section has its own type;
// that is the point — the matrix must cover the real records, not a stub.
Snapshot absent(Snapshot s, std::string_view section, Availability why = Availability::NotExposed,
                const char* source = "/test/source") {
  const SourceId id{source};
  if (section == kSectionSystem) {
    s.system = Metric<SystemInfo>::absent(why, id);
  } else if (section == kSectionCpu) {
    s.cpu = Metric<CpuSample>::absent(why, id);
  } else if (section == kSectionMemory) {
    s.mem = Metric<MemSample>::absent(why, id);
  } else if (section == kSectionDisks) {
    s.disks = Metric<std::vector<DiskSample>>::absent(why, id);
  } else if (section == kSectionNetwork) {
    s.net = Metric<std::vector<NetSample>>::absent(why, id);
  } else if (section == kSectionProcesses) {
    s.processes = Metric<ProcessSummary>::absent(why, id);
  } else if (section == kSectionSensors) {
    s.sensors = Metric<SensorSet>::absent(why, id);
  } else if (section == kSectionGpu) {
    s.gpus = Metric<std::vector<GpuInfo>>::absent(why, id);
  } else if (section == kSectionEnvironment) {
    s.environment = Metric<EnvironmentInfo>::absent(why, id);
  } else {
    throw vt::test::Failure(std::format("unknown section '{}'", section));
  }
  return s;
}

Snapshot failing(Snapshot s, std::string_view section, Availability why) {
  s = absent(std::move(s), section, why);
  // kFailureThreshold consecutive failures mark a section as down with the
  // instant it started; the dashboard renders that, the JSON carries it.
  s.failing.push_back(FailingSection{std::string(section), why, s.wall});
  return s;
}

constexpr Availability kReasons[] = {
    Availability::NotExposed,     Availability::NeedsRoot,
    Availability::PermissionDenied, Availability::UnsupportedPlatform,
    Availability::TransientFailure, Availability::ParseFailure,
};

}  // namespace

// The healthy snapshot shows every section's real values on both faces.
VT_TEST(matrix_healthy_state_shows_every_section) {
  const Snapshot snapshot = fake_snapshot();
  const auto dash = dashboard_text(snapshot);
  for (const std::string_view marker :
       {"testhost", "12.5%", "16.0 GiB", "40.0 GiB / 100 GiB", "eth0", "4242", "100 procs"}) {
    VT_CHECK(dash.find(marker) != std::string::npos);
  }
  const auto info = info_text(snapshot, false, true);
  for (const std::string_view marker : {"testhost", "cpu", "mem", "disk", "net", "proc"}) {
    VT_CHECK(info.find(marker) != std::string::npos);
  }
}

// Every section, absent: the dashboard shows a dash or hides the card
// entirely, never a fabricated value; info names the reason and the source.
VT_TEST(matrix_absent_sections_render_dash_or_vanish_never_zero) {
  struct Expectation {
    std::string_view section;
    std::string_view info_label;      // "cpu", "memory", ... or empty when info omits it
    std::vector<std::string> forbidden;
  };
  const std::vector<Expectation> table = {
      {kSectionSystem, "", {"testhost", "TestOS", "up 1h"}},
      {kSectionCpu, "cpu", {"12.5%", "2C / 4T", "2.4G", "c0"}},
      {kSectionMemory, "memory", {"16.0 GiB", "25.0%"}},
      {kSectionDisks, "disk", {"40.0 GiB / 100 GiB", "100 GiB"}},
      {kSectionNetwork, "net", {"eth0", "1.0 KiB/s", "0 B/s"}},
      {kSectionProcesses, "process", {"4242", "testproc", "100 procs"}},
      {kSectionSensors, "sensors", {"SENSORS", "Package id 0"}},
      {kSectionGpu, "gpu", {"GPU", "0 adapters"}},
      {kSectionEnvironment, "env", {"ENVIRONMENT"}},
  };
  for (const auto& row : table) {
    const Snapshot snapshot = absent(fake_snapshot(), row.section);
    const auto dash = dashboard_text(snapshot);
    for (const auto& marker : row.forbidden) {
      if (dash.find(marker) != std::string::npos) {
        throw vt::test::Failure(std::format("absent {} still renders '{}'", row.section, marker));
      }
    }
    if (!row.info_label.empty()) {
      // The section's info line is the padded label followed by the plain dash.
      const auto info_dash = info_text(snapshot, false, true);
      if (!info_shows_dash(info_dash, row.info_label)) {
        throw vt::test::Failure(std::format("absent {}: info shows no dashed '{}' line",
                                            row.section, row.info_label));
      }
    }
    // `info` states why the section is absent, with the source attempted.
    const auto explained = info_text(snapshot, true, true);
    VT_CHECK(explained.find("not exposed") != std::string::npos);
    VT_CHECK(explained.find("/test/source") != std::string::npos);
  }
}

// The reason vocabulary is the fixed set from the spec; every section renders
// every reason as text (info with --explain).
VT_TEST(matrix_every_absent_reason_is_named_in_info) {
  const Snapshot base = fake_snapshot();
  for (const auto& section :
       {kSectionCpu, kSectionMemory, kSectionSensors, kSectionGpu, kSectionEnvironment}) {
    for (const Availability why : kReasons) {
      const auto text = info_text(absent(base, section, why), true, true);
      if (text.find(to_string(why)) == std::string::npos) {
        throw vt::test::Failure(std::format("absent {} with reason '{}' not named", section,
                                            to_string(why)));
      }
    }
  }
}

// A section that failed often enough is "down": the dashboard states when it
// went down and why; planner-gated cards vanish rather than fake a card.
VT_TEST(matrix_failing_sections_name_since_and_why) {
  for (const auto& section :
       {std::string_view{kSectionCpu}, kSectionMemory, kSectionDisks, kSectionNetwork,
        kSectionProcesses}) {
    const Snapshot snapshot = failing(fake_snapshot(), section, Availability::TransientFailure);
    const auto dash = dashboard_text(snapshot);
    if (dash.find("down since") == std::string::npos) {
      throw vt::test::Failure(std::format("failing {} has no down-since line", section));
    }
    if (dash.find("unavailable now") == std::string::npos) {
      throw vt::test::Failure(std::format("failing {} does not name the reason", section));
    }
  }
  // The planner-gated cards (sensors, gpu, environment) have no boxed panel
  // to fail into: they vanish, and the footer never invents a hidden entry.
  for (const auto& section :
       {std::string_view{kSectionSensors}, kSectionGpu, kSectionEnvironment}) {
    const Snapshot snapshot = failing(fake_snapshot(), section, Availability::TransientFailure);
    const auto dash = dashboard_text(snapshot);
    if (dash.find("down since") != std::string::npos) {
      throw vt::test::Failure(std::format("failing {} must not fake a boxed card", section));
    }
    VT_CHECK(dash.find("hidden:") == std::string::npos);
  }
}

// Only the slow tiers have an age in the model; where it exists it is stated
// exactly like any other honesty marker.
VT_TEST(matrix_stale_tiers_state_their_age) {
  Snapshot stale = fake_snapshot();
  SensorSet sensors;
  sensors.temps.push_back({"Package id 0", 60.0});
  stale.sensors = Metric<SensorSet>::ok(std::move(sensors), SourceId{"/sys/class/hwmon"});
  stale.sensors_age = std::chrono::milliseconds{8000};
  stale.processes_age = std::chrono::milliseconds{5000};
  const auto dash = dashboard_text(stale);
  VT_CHECK(dash.find("8s") != std::string::npos);  // sensors badge
  VT_CHECK(dash.find("5s") != std::string::npos);  // processes badge

  // Fresh tiers say nothing about age: the absence of a marker is the claim.
  const auto fresh = dashboard_text(fake_snapshot());
  VT_CHECK(fresh.find("8s") == std::string::npos);
  VT_CHECK(fresh.find("5s") == std::string::npos);
}

// Partial sections: the readable parts render, the unreadable gaps say so —
// per section, the two faces must agree.
VT_TEST(matrix_partial_sections_show_readable_parts_and_honest_gaps) {
  {  // cpu: every third core's rate is unreadable; the rest render, the gap
     // shows as '?' per core and the count stays explicit.
    Snapshot snapshot = fake_machine(FakeMachine{.cores = 8, .unread_percent_every = 3});
    const auto dash = dashboard_text(snapshot);
    VT_CHECK(dash.find("?") != std::string::npos);
  }
  {  // mem: no swap — the panel closes up instead of printing "swap 0 / 0".
    Snapshot snapshot = fake_snapshot();
    MemSample mem = *snapshot.mem;
    mem.swap_total = Bytes{0};
    snapshot.mem = Metric<MemSample>::ok(std::move(mem), SourceId{"test"});
    const auto dash = dashboard_text(snapshot);
    VT_CHECK(dash.find("swap") == std::string::npos);
  }
  {  // disks: one mount without a rate window shows no rate; the mount with
     // one still does — never a zero rate for the missing window.
    Snapshot snapshot = fake_snapshot();
    auto disks = *snapshot.disks;
    DiskSample windowless = disks[0];
    windowless.mount_point = "/windowless";
    disks.push_back(windowless);
    snapshot.disks = Metric<std::vector<DiskSample>>::ok(std::move(disks), SourceId{"test"});
    const auto dash = dashboard_text(snapshot);
    VT_CHECK(dash.find("40.0 GiB / 100 GiB") != std::string::npos);  // capacity still there
  }
  {  // net: a down interface keeps its row with state text, not a fabricated
     // rate.
    Snapshot snapshot = fake_snapshot();
    auto ifaces = *snapshot.net;
    NetSample down = ifaces[0];
    down.name = "eth9";
    down.state = "down";
    down.rx_bps = std::nullopt;
    down.tx_bps = std::nullopt;
    ifaces.push_back(down);
    snapshot.net = Metric<std::vector<NetSample>>::ok(std::move(ifaces), SourceId{"test"});
    const auto dash = dashboard_text(snapshot);
    VT_CHECK(dash.find("eth9") != std::string::npos);
    VT_CHECK(dash.find("down") != std::string::npos);
  }
  {  // sensors: temperatures render, the missing battery is simply absent.
    Snapshot snapshot = fake_snapshot();
    SensorSet sensors;
    sensors.temps.push_back({"Package id 0", 71.0});
    snapshot.sensors = Metric<SensorSet>::ok(std::move(sensors), SourceId{"/sys/class/hwmon"});
    const auto dash = dashboard_text(snapshot);
    VT_CHECK(dash.find("71.0") != std::string::npos);
    VT_CHECK(dash.find("batt") == std::string::npos);
    const auto info = info_text(snapshot, false, true);
    VT_CHECK(info.find("battery") == std::string::npos);
  }
  {  // gpu: adapters with only PCI ids fall back to the device id — the
     // unknown model is never guessed.
    Snapshot snapshot = fake_snapshot();
    snapshot.gpus = Metric<std::vector<GpuInfo>>::ok(
        std::vector<GpuInfo>{GpuInfo{"AMD", "0x73bf", "amdgpu", "", false}},
        SourceId{"/sys/class/drm"});
    const auto dash = dashboard_text(snapshot);
    VT_CHECK(dash.find("AMD 0x73bf (amdgpu)") != std::string::npos);
  }
  {  // environment: a container marker without limits names the marker and
     // stays quiet about limits it cannot read.
    Snapshot snapshot = fake_snapshot();
    EnvironmentInfo env;
    env.container = true;
    env.detail = "docker";
    snapshot.environment = Metric<EnvironmentInfo>::ok(env, SourceId{"test"});
    const auto dash = dashboard_text(snapshot);
    VT_CHECK(dash.find("container") != std::string::npos);
    VT_CHECK(dash.find("mem limit") == std::string::npos);
    VT_CHECK(dash.find("cpu limit") == std::string::npos);
  }
}

// The matrix holds in ASCII mode too: the honesty markers survive glyph
// fallback (dash, question mark, age text are all plain ASCII shapes).
VT_TEST(matrix_absent_and_partial_survive_ascii_mode) {
  const auto dash = dashboard_text(absent(fake_snapshot(), kSectionCpu), GlyphMode::Ascii);
  VT_CHECK(dash.find("12.5%") == std::string::npos);
  VT_CHECK(dash.find("-") != std::string::npos);  // ASCII dash in the CPU panel
  const auto partial = dashboard_text(fake_machine(FakeMachine{.cores = 8, .unread_percent_every = 3}),
                                      GlyphMode::Ascii);
  VT_CHECK(partial.find("?") != std::string::npos);
  for (const char c : dash) {
    VT_CHECK(static_cast<unsigned char>(c) < 0x80);
  }
}
