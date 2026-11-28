// Golden-frame tests for the dashboard: pure construction, no terminal.
#include <algorithm>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>

#include "app/bindings.hpp"
#include "domain/text.hpp"
#include "fake_snapshot.hpp"
#include "harness.hpp"
#include "render/dashboard.hpp"
#include "terminal/driver.hpp"

using namespace vt;

// DashboardState::help is a view into static storage. If help_text() ever goes
// back to returning an owning string, `state.help = help_text();` starts
// dangling again; fail the build instead of the sanitizer run.
static_assert(std::is_same_v<decltype(help_text()), std::string_view>);

namespace {

GlyphMode plain_caps(bool utf8 = true) {
  return utf8 ? GlyphMode::Unicode : GlyphMode::Ascii;
}

std::string render(const vt::Frame& frame) { return frame.to_text(); }

int widest_line(const std::string& text) {
  int widest = 0;
  std::size_t start = 0;
  while (start <= text.size()) {
    const auto nl = text.find('\n', start);
    const auto line = text.substr(start, nl == std::string::npos ? text.size() - start
                                                                : nl - start);
    widest = std::max(widest, display_width(line));
    if (nl == std::string::npos) break;
    start = nl + 1;
  }
  return widest;
}

Snapshot with_processes(std::vector<ProcessSample> processes) {
  Snapshot snapshot = fake_snapshot();
  ProcessSummary summary = *snapshot.processes;
  summary.all = std::move(processes);
  summary.total = summary.all.size();
  snapshot.processes = Metric<ProcessSummary>::ok(std::move(summary), SourceId{"test"});
  return snapshot;
}

ProcessSample process(int pid, std::string name, std::string user, double cpu,
                      std::uint64_t rss_mb) {
  ProcessSample sample;
  sample.pid = Pid{pid};
  sample.name = std::move(name);
  sample.user = std::move(user);
  sample.state = "sleeping";
  sample.cpu_percent = cpu;
  sample.rss = Bytes{rss_mb * 1024ULL * 1024ULL};
  sample.threads = 3;
  return sample;
}

}  // namespace

VT_TEST(dashboard_large_frame_has_every_panel) {
  const auto frame = build_dashboard(220, 50, fake_snapshot(), DashboardState{}, plain_caps());
  const auto text = render(frame);
  VT_CHECK(text.find("CPU") != std::string::npos);
  VT_CHECK(text.find("MEMORY") != std::string::npos);
  VT_CHECK(text.find("DISK") != std::string::npos);
  VT_CHECK(text.find("NETWORK") != std::string::npos);
  VT_CHECK(text.find("PROCESSES") != std::string::npos);
  VT_CHECK(text.find("testhost") != std::string::npos);
  VT_CHECK(text.find("testproc") != std::string::npos);
  VT_CHECK_EQ(frame.width(), 220);
  VT_CHECK_EQ(frame.height(), 50);
}

VT_TEST(dashboard_header_shows_host_os_load_uptime_and_interval) {
  DashboardState state;
  state.interval = "1s";
  const auto text = render(build_dashboard(220, 50, fake_snapshot(), state, plain_caps()));
  VT_CHECK(text.find("testhost") != std::string::npos);
  VT_CHECK(text.find("TestOS") != std::string::npos);
  VT_CHECK(text.find("load 0.50 0.60 0.70") != std::string::npos);
  VT_CHECK(text.find("up 1h 01m") != std::string::npos);
  VT_CHECK(text.find("1s") != std::string::npos);
}

VT_TEST(dashboard_shows_every_panel_at_standard_and_narrow_sizes) {
  for (const auto& size : {std::pair{120, 40}, std::pair{80, 24}, std::pair{72, 20}}) {
    const auto frame = build_dashboard(size.first, size.second, fake_snapshot(), DashboardState{},
                                       plain_caps());
    const auto text = render(frame);
    VT_CHECK(text.find("MEMORY") != std::string::npos);
    VT_CHECK(text.find("DISK") != std::string::npos);
    VT_CHECK(text.find("NETWORK") != std::string::npos);
    VT_CHECK(text.find("PROCESSES") != std::string::npos);
    VT_CHECK(text.find("[+") == std::string::npos);  // nothing dropped
    VT_CHECK(widest_line(text) <= size.first);
  }
}

VT_TEST(dashboard_summarises_low_priority_panels_when_short) {
  const auto frame = build_dashboard(80, 14, fake_snapshot(), DashboardState{}, plain_caps());
  const auto text = render(frame);
  VT_CHECK(text.find("CPU") != std::string::npos);
  VT_CHECK(text.find("MEMORY") != std::string::npos);
  VT_CHECK(text.find("PROCESSES") != std::string::npos);
  // Disk and network are still present, as one summary line each.
  VT_CHECK(text.find(" DISK / 40%") != std::string::npos);
  VT_CHECK(text.find(" NET eth0") != std::string::npos);
  VT_CHECK(text.find("[+") == std::string::npos);  // nothing dropped yet
  VT_CHECK(widest_line(text) <= 80);
}

VT_TEST(dashboard_keeps_a_multi_row_process_table_at_eighty_by_twenty_four) {
  // A machine-shaped snapshot: eight cores, four mounts, three interfaces.
  Snapshot snapshot = fake_snapshot();
  CpuSample cpu = *snapshot.cpu;
  cpu.core_percent.assign(8, 12.0);
  snapshot.cpu = Metric<CpuSample>::ok(std::move(cpu), SourceId{"test"});
  std::vector<DiskSample> disks;
  for (const auto mount : {"/", "/home", "/boot", "/boot/efi"}) {
    DiskSample disk = *snapshot.disks->begin();
    disk.mount_point = mount;
    disks.push_back(disk);
  }
  snapshot.disks = Metric<std::vector<DiskSample>>::ok(std::move(disks), SourceId{"test"});
  std::vector<NetSample> ifaces;
  for (const auto name : {"enp3s0", "br-a", "br-b"}) {
    NetSample net = *snapshot.net->begin();
    net.name = name;
    ifaces.push_back(net);
  }
  snapshot.net = Metric<std::vector<NetSample>>::ok(std::move(ifaces), SourceId{"test"});

  const auto text = render(build_dashboard(80, 24, snapshot, DashboardState{}, plain_caps()));
  VT_CHECK(text.find("PROCESSES") != std::string::npos);
  VT_CHECK(text.find("testproc") != std::string::npos);  // a real row, not just a heading
  VT_CHECK(text.find(" DISK / 40%") != std::string::npos);
  VT_CHECK(text.find("enp3s0") != std::string::npos);
  VT_CHECK(widest_line(text) <= 80);
}

VT_TEST(dashboard_at_the_minimum_size_keeps_the_summaries_and_drops_processes) {
  const auto frame = build_dashboard(60, 10, fake_snapshot(), DashboardState{}, plain_caps());
  const auto text = render(frame);
  VT_CHECK(text.find("CPU") != std::string::npos);
  VT_CHECK(text.find("MEMORY") != std::string::npos);
  VT_CHECK(text.find(" DISK / 40%") != std::string::npos);
  VT_CHECK(text.find(" NET eth0") != std::string::npos);
  // The process table is the only thing that cannot be summarised, so it is
  // what gives way at the documented minimum, and the footer says so.
  VT_CHECK(text.find("hidden: processes") != std::string::npos);
  VT_CHECK(widest_line(text) <= 60);
}

VT_TEST(dashboard_below_minimum_shows_a_message) {
  const auto frame = build_dashboard(50, 8, fake_snapshot(), DashboardState{}, plain_caps());
  const auto text = render(frame);
  VT_CHECK(text.find("too small") != std::string::npos);
  VT_CHECK(widest_line(text) <= 50);
}

VT_TEST(dashboard_handles_a_snapshot_with_every_section_absent) {
  Snapshot empty;
  empty.wall = fake_snapshot().wall;
  const auto frame = build_dashboard(80, 24, empty, DashboardState{}, plain_caps());
  const auto text = render(frame);
  VT_CHECK(text.find("\u2014") != std::string::npos);  // em dash for absent values
  VT_CHECK(widest_line(text) <= 80);
}

VT_TEST(dashboard_shows_stale_marker_and_pause_timestamp) {
  DashboardState state;
  state.stale = "3s";
  state.paused = true;
  state.paused_at = "14:03:22";
  const auto text = render(build_dashboard(120, 24, fake_snapshot(), state, plain_caps()));
  VT_CHECK(text.find("[STALE 3s]") != std::string::npos);
  VT_CHECK(text.find("[PAUSED @14:03:22]") != std::string::npos);
}

VT_TEST(dashboard_filter_shows_no_match_state) {
  DashboardState state;
  state.mode = "filter";
  state.filter = "zzzz";
  const auto text = render(build_dashboard(80, 24, fake_snapshot(), state, plain_caps()));
  VT_CHECK(text.find("no match for 'zzzz'") != std::string::npos);
}

VT_TEST(dashboard_filter_matches_name_user_and_pid) {
  auto snapshot = with_processes({process(11, "alpha", "alice", 1.0, 10),
                                  process(22, "beta", "bob", 2.0, 20)});
  DashboardState state;
  state.filter = "bob";
  auto text = render(build_dashboard(120, 30, snapshot, state, plain_caps()));
  VT_CHECK(text.find("beta") != std::string::npos);
  VT_CHECK(text.find("alpha") == std::string::npos);

  state.filter = "11";
  text = render(build_dashboard(120, 30, snapshot, state, plain_caps()));
  VT_CHECK(text.find("alpha") != std::string::npos);
  VT_CHECK(text.find("beta") == std::string::npos);
}

VT_TEST(dashboard_sort_by_memory_uses_rss_order) {
  auto snapshot = with_processes({process(10, "small", "u", 90.0, 1),
                                  process(20, "bigmem", "u", 1.0, 900)});
  DashboardState state;
  state.sort_column = SortColumn::Memory;
  state.descending = true;
  const auto text = render(build_dashboard(100, 30, snapshot, state, plain_caps()));
  VT_CHECK(text.find("bigmem") < text.find("small"));
}

VT_TEST(dashboard_sort_by_user_is_ascending_by_default) {
  auto snapshot = with_processes({process(10, "one", "zed", 1.0, 1),
                                  process(20, "two", "amy", 1.0, 2)});
  DashboardState state;
  state.sort_column = SortColumn::User;
  state.descending = false;
  const auto text = render(build_dashboard(100, 30, snapshot, state, plain_caps()));
  VT_CHECK(text.find("two") < text.find("one"));
}

VT_TEST(dashboard_sort_by_pid_and_command) {
  auto snapshot = with_processes({process(300, "ccc", "u", 1.0, 1),
                                  process(100, "aaa", "u", 1.0, 2)});
  DashboardState by_pid;
  by_pid.sort_column = SortColumn::Pid;
  by_pid.descending = false;
  auto text = render(build_dashboard(100, 30, snapshot, by_pid, plain_caps()));
  VT_CHECK(text.find("aaa") < text.find("ccc"));

  DashboardState by_command;
  by_command.sort_column = SortColumn::Command;
  by_command.descending = true;
  text = render(build_dashboard(100, 30, snapshot, by_command, plain_caps()));
  VT_CHECK(text.find("ccc") < text.find("aaa"));
}

VT_TEST(dashboard_heading_marks_the_active_sort) {
  DashboardState state;
  state.sort_column = SortColumn::Memory;
  state.descending = false;
  const auto text = render(build_dashboard(120, 30, fake_snapshot(), state, plain_caps()));
  VT_CHECK(text.find("MEM\u25b2") != std::string::npos);  // ascending arrow in UTF-8 mode
  const auto ascii_text =
      render(build_dashboard(120, 30, fake_snapshot(), state, plain_caps(false)));
  VT_CHECK(ascii_text.find("MEM^") != std::string::npos);
}

VT_TEST(dashboard_ascii_mode_emits_no_unicode_glyphs) {
  const auto frame = build_dashboard(80, 24, fake_snapshot(), DashboardState{}, plain_caps(false));
  const auto text = render(frame);
  for (const char c : text) VT_CHECK(static_cast<unsigned char>(c) < 0x80);
}

VT_TEST(dashboard_ascii_help_emits_no_unicode_glyphs) {
  DashboardState state;
  state.mode = "help";
  const auto frame = build_dashboard(100, 30, fake_snapshot(), state, plain_caps(false));
  for (const char c : render(frame)) VT_CHECK(static_cast<unsigned char>(c) < 0x80);
}

VT_TEST(dashboard_process_scroll_is_bounded) {
  std::vector<ProcessSample> processes;
  for (int i = 0; i < 200; ++i) {
    processes.push_back(
        process(i + 1, "proc" + std::to_string(i), "u", i / 100.0,
                static_cast<std::uint64_t>(i)));
  }
  const auto snapshot = with_processes(std::move(processes));
  DashboardState state;
  state.scroll = 1000000;  // deliberately far past the end
  const auto frame = build_dashboard(100, 30, snapshot, state, plain_caps());
  VT_CHECK_EQ(frame.width(), 100);
  VT_CHECK_EQ(frame.height(), 30);
  VT_CHECK(render(frame).find("proc") != std::string::npos);
}

VT_TEST(dashboard_marks_the_focused_panel_twice_over) {
  DashboardState state;
  state.focus = 4;
  const auto frame = build_dashboard(100, 30, fake_snapshot(), state, plain_caps());
  const auto text = render(frame);
  VT_CHECK(text.find("focus:processes") != std::string::npos);
  bool found_focus_border = false;
  for (int y = 0; y < frame.height(); ++y) {
    for (int x = 0; x < frame.width(); ++x) {
      if (frame.at(x, y).style.fg == ColorRole::Accent) found_focus_border = true;
    }
  }
  VT_CHECK(found_focus_border);  // the focused panel's border takes the accent
}

VT_TEST(dashboard_with_two_thousand_processes_stays_bounded) {
  std::vector<ProcessSample> processes;
  for (int i = 0; i < 2000; ++i) {
    processes.push_back(
        process(i + 1, "p" + std::to_string(i), "u", i / 1000.0,
                static_cast<std::uint64_t>(i)));
  }
  const auto snapshot = with_processes(std::move(processes));
  DashboardState state;
  state.scroll = 1990;
  const auto frame = build_dashboard(100, 30, snapshot, state, plain_caps());
  VT_CHECK_EQ(frame.width(), 100);
  VT_CHECK_EQ(frame.height(), 30);
  VT_CHECK(render(frame).find("PROCESSES") != std::string::npos);
}

VT_TEST(dashboard_shows_process_tier_age) {
  Snapshot snapshot = fake_snapshot();
  snapshot.processes_age = std::chrono::milliseconds{4000};
  const auto text = render(build_dashboard(120, 30, snapshot, DashboardState{}, plain_caps()));
  VT_CHECK(text.find("4s") != std::string::npos);
}

VT_TEST(dashboard_reports_a_down_section_with_timestamp_and_reason) {
  Snapshot snapshot = fake_snapshot();
  snapshot.mem = Metric<MemSample>::absent(Availability::ParseFailure, SourceId{"/proc/meminfo"});
  snapshot.failing.push_back(
      FailingSection{std::string{kSectionMemory}, Availability::ParseFailure, snapshot.wall});
  const auto text = render(build_dashboard(120, 30, snapshot, DashboardState{}, plain_caps()));
  VT_CHECK(text.find("down since") != std::string::npos);
  VT_CHECK(text.find("unreadable source") != std::string::npos);
}

VT_TEST(dashboard_help_lists_every_binding) {
  DashboardState state;
  state.mode = "help";
  state.help = help_text();
  const auto text = render(build_dashboard(120, 40, fake_snapshot(), state, plain_caps()));
  for (const auto& binding : bindings()) {
    VT_CHECK(text.find(binding.help) != std::string::npos);
  }
  VT_CHECK(text.find("KEYS") != std::string::npos);
}

VT_TEST(dashboard_help_scrolls_on_a_short_terminal) {
  DashboardState state;
  state.mode = "help";
  state.help = help_text();
  const auto first = render(build_dashboard(80, 10, fake_snapshot(), state, plain_caps()));
  VT_CHECK(first.find("KEYS") != std::string::npos);
  VT_CHECK(first.find(" of ") != std::string::npos);  // "1-5 of 33"
  VT_CHECK(widest_line(first) <= 80);

  state.scroll = 1000;  // far past the end; clamped
  const auto last = render(build_dashboard(80, 10, fake_snapshot(), state, plain_caps()));
  VT_CHECK(last.find("Ctrl-C") != std::string::npos);  // the final line
  VT_CHECK(widest_line(last) <= 80);
}

VT_TEST(dashboard_ultrawide_adds_process_columns) {
  auto wide = render(build_dashboard(220, 40, fake_snapshot(), DashboardState{}, plain_caps()));
  VT_CHECK(wide.find("STATE") != std::string::npos);
  VT_CHECK(wide.find("THR") != std::string::npos);
  auto narrow = render(build_dashboard(80, 24, fake_snapshot(), DashboardState{}, plain_caps()));
  VT_CHECK(narrow.find("STATE") == std::string::npos);
  VT_CHECK(narrow.find("THR") == std::string::npos);
}

VT_TEST(dashboard_sparkline_reflects_the_history) {
  DashboardState low;
  const double zeros[] = {0.0, 0.0, 0.0, 0.0};
  low.cpu_history = zeros;
  DashboardState high;
  const double full[] = {1.0, 1.0, 1.0, 1.0};
  high.cpu_history = full;
  const auto a = render(build_dashboard(120, 24, fake_snapshot(), low, plain_caps()));
  const auto b = render(build_dashboard(120, 24, fake_snapshot(), high, plain_caps()));
  VT_CHECK(a != b);
}

VT_TEST(dashboard_wide_layout_moves_processes_into_a_column) {
  Snapshot snapshot = fake_snapshot();
  CpuSample cpu = *snapshot.cpu;
  cpu.logical_cores = 8;
  cpu.core_percent = {10.0, 20.0, 0.0, 20.0, 5.0, 15.0, 8.0, 30.0};
  snapshot.cpu = Metric<CpuSample>::ok(std::move(cpu), SourceId{"test"});

  const auto plan = plan_layout(240, 47, snapshot);
  bool saw_processes_left = false;
  int process_rows = 0;
  for (const auto& region : plan.regions) {
    if (region.panel != PanelId::Processes) continue;
    saw_processes_left = region.box.x > 0;  // the right-hand column
    process_rows = region.box.h;
  }
  VT_CHECK(saw_processes_left);
  VT_CHECK(process_rows >= 20);  // the full interior, not a sliver
  for (const auto& region : plan.regions) {
    if (region.panel == PanelId::Cpu) VT_CHECK_EQ(region.box.h, 3 + 4);  // borders, summary, 4 pair rows
  }

  const auto text = render(build_dashboard(240, 47, snapshot, DashboardState{}, plain_caps()));
  for (int i = 0; i < 8; ++i) {
    VT_CHECK(text.find("c" + std::to_string(i)) != std::string::npos);
  }
  VT_CHECK(text.find("PROCESSES") != std::string::npos);
}

VT_TEST(dashboard_below_the_wide_threshold_keeps_the_stack) {
  Snapshot snapshot = fake_snapshot();
  const auto plan = plan_layout(109, 40, snapshot);  // one column short of wide
  int count = 0;
  for (const auto& region : plan.regions) {
    if (region.panel == PanelId::Processes) {
      VT_CHECK_EQ(region.box.x, 0);  // full-width stacked table
    }
    ++count;
  }
  VT_CHECK(count >= 5);
}

VT_TEST(dashboard_network_orders_live_links_first_and_admits_overflow) {
  Snapshot snapshot = fake_snapshot();
  std::vector<NetSample> ifaces;
  NetSample live;
  live.name = "live0";
  live.state = "up";
  live.ipv4 = "10.0.0.2";
  live.rx_bps = 4096.0;
  live.tx_bps = 1024.0;
  ifaces.push_back(live);
  for (int i = 0; i < 6; ++i) {
    NetSample idle;
    idle.name = "idle" + std::to_string(i);
    idle.state = "down";
    idle.ipv4 = "10.0.1." + std::to_string(i);
    idle.rx_bps = 0.0;
    idle.tx_bps = 0.0;
    ifaces.push_back(idle);
  }
  snapshot.net = Metric<std::vector<NetSample>>::ok(std::move(ifaces), SourceId{"test"});

  const auto text = render(build_dashboard(80, 24, snapshot, DashboardState{}, plain_caps()));
  VT_CHECK(text.find("live0") != std::string::npos);
  VT_CHECK(text.find("idle0") != std::string::npos);
  VT_CHECK(text.find("live0") < text.find("idle0"));  // traffic beats the idle tail
  VT_CHECK(text.find("more interfaces") != std::string::npos);
}

VT_TEST(dashboard_process_cpu_severity_colours_the_cell) {
  // The fixture has no other source of Critical: memory is a quarter full,
  // disks are not critical, sensors are absent. So every Critical cell must
  // come from the 96% process's CPU reading.
  const auto snapshot = with_processes({process(10, "hotproc", "u", 96.0, 10)});
  const auto frame = build_dashboard(120, 30, snapshot, DashboardState{}, plain_caps());
  int critical_cells = 0;
  for (int y = 0; y < frame.height(); ++y) {
    for (int x = 0; x < frame.width(); ++x) {
      if (frame.at(x, y).style.fg == ColorRole::Critical) ++critical_cells;
    }
  }
  VT_CHECK(critical_cells >= 4);  // "96.0" is four cells
}

VT_TEST(dashboard_never_emits_control_bytes_from_system_data) {
  // A mount point, interface name or sensor label containing ESC must not
  // reach the terminal: it would move the cursor or recolour it.
  Snapshot snapshot = fake_snapshot();
  auto disks = *snapshot.disks;
  disks[0].mount_point = "/evil\x1b[31mred";
  snapshot.disks = Metric<std::vector<DiskSample>>::ok(std::move(disks), SourceId{"test"});
  auto ifaces = *snapshot.net;
  ifaces[0].name = "eth\x1b[2J0";
  ifaces[0].ipv4 = "10.0.0.1\x1b[1m";
  snapshot.net = Metric<std::vector<NetSample>>::ok(std::move(ifaces), SourceId{"test"});
  SensorSet sensors;
  sensors.temps.push_back({"pkg\x1b[0m", 90.0});
  sensors.battery = BatteryReading{"BAT0", 50, "Discharging", std::nullopt};
  snapshot.sensors =
      Metric<SensorSet>::ok(std::move(sensors), SourceId{"/sys/class/hwmon"});
  auto processes = std::vector<ProcessSample>{process(9, "safe", "us\x1b[31mer", 1.0, 1)};
  ProcessSummary summary;
  summary.all = std::move(processes);
  summary.total = 1;
  snapshot.processes = Metric<ProcessSummary>::ok(std::move(summary), SourceId{"test"});

  const auto wide = render(build_dashboard(190, 47, snapshot, DashboardState{}, plain_caps()));
  VT_CHECK(wide.find('\x1b') == std::string::npos);
  const auto narrow = render(build_dashboard(80, 24, snapshot, DashboardState{}, plain_caps(false)));
  VT_CHECK(narrow.find('\x1b') == std::string::npos);
}

VT_TEST(dashboard_absent_load_and_battery_are_not_zero) {
  Snapshot snapshot = fake_snapshot();
  CpuSample cpu = *snapshot.cpu;
  cpu.load1 = cpu.load5 = cpu.load15 = std::nullopt;
  snapshot.cpu = Metric<CpuSample>::ok(std::move(cpu), SourceId{"test"});
  SensorSet sensors;
  sensors.battery = BatteryReading{"BAT0", std::nullopt, "Unknown", std::nullopt};
  snapshot.sensors =
      Metric<SensorSet>::ok(std::move(sensors), SourceId{"/sys/class/hwmon"});

  const auto text = render(build_dashboard(190, 47, snapshot, DashboardState{}, plain_caps()));
  VT_CHECK(text.find("load 0.00") == std::string::npos);   // no invented zero
  VT_CHECK(text.find("load ") == std::string::npos);       // the segment is absent
  VT_CHECK(text.find("0% Unknown") == std::string::npos);  // no fabricated charge
  VT_CHECK(text.find("battery") != std::string::npos);
  VT_CHECK(text.find("-- Unknown") != std::string::npos);  // honest placeholder

  // The one-row strip form (stacked layouts keeping sensors as a strip) says
  // the same thing.
  const auto strip = render(build_dashboard(80, 40, snapshot, DashboardState{}, plain_caps()));
  VT_CHECK(strip.find("batt --") != std::string::npos);
}

VT_TEST(dashboard_ascii_mode_has_no_non_ascii_sensors) {
  Snapshot snapshot = fake_snapshot();
  SensorSet sensors;
  sensors.temps.push_back({"Package id 0", 87.0});
  sensors.battery = BatteryReading{"BAT0", 55, "Charging", std::nullopt};
  snapshot.sensors =
      Metric<SensorSet>::ok(std::move(sensors), SourceId{"/sys/class/hwmon"});
  const auto frame = build_dashboard(160, 40, snapshot, DashboardState{}, plain_caps(false));
  for (const char c : render(frame)) {
    VT_CHECK(static_cast<unsigned char>(c) < 0x80);
  }
}

VT_TEST(dashboard_sensor_strip_only_when_source_speaks) {
  Snapshot snapshot = fake_snapshot();
  SensorSet sensors;
  sensors.temps.push_back({"Package id 0", 87.0});
  sensors.temps.push_back({"acpitz temp1", 45.0});
  BatteryReading battery;
  battery.percent = 80;
  battery.state = "Discharging";
  sensors.battery = battery;
  snapshot.sensors = Metric<SensorSet>::ok(std::move(sensors), SourceId{"/sys/class/hwmon"});

  const auto text = render(build_dashboard(240, 47, snapshot, DashboardState{}, plain_caps()));
  VT_CHECK(text.find("SENSORS") != std::string::npos);
  VT_CHECK(text.find("87.0\u00b0C") != std::string::npos);  // the hottest reading wins
  VT_CHECK(text.find("battery") != std::string::npos);
  VT_CHECK(text.find("80% Discharging") != std::string::npos);

  const auto without = render(build_dashboard(240, 47, fake_snapshot(), DashboardState{}, plain_caps()));
  VT_CHECK(without.find("SENSORS") == std::string::npos);  // absent source stays absent
}

VT_TEST(dashboard_regions_cover_the_screen_without_overlap) {
  const auto plan = plan_layout(100, 30, fake_snapshot());
  VT_CHECK(!plan.regions.empty());
  VT_CHECK(plan.hidden.empty());
  int expected_y = 0;
  for (const auto& region : plan.regions) {
    VT_CHECK_EQ(region.box.y, expected_y);
    VT_CHECK_EQ(region.box.w, 100);
    VT_CHECK(region.box.h > 0);
    expected_y += region.box.h;
  }
  VT_CHECK_EQ(expected_y, 30);
}

VT_TEST(dashboard_column_hit_testing_matches_the_rendered_headers) {
  const int content = 116;  // wide table
  const auto columns = process_columns(content);
  int x = 0;
  for (const auto& column : columns) {
    const int width = column.width > 0 ? column.width : content - x;
    const auto hit = process_column_at(content, x + width / 2);
    VT_CHECK(hit.hit);
    VT_CHECK(hit.column == column.sort);
    x += width + 1;
  }
  const auto miss = process_column_at(content, content + 5);
  VT_CHECK(!miss.hit);
}

VT_TEST(diff_emits_the_footer_when_focus_changes) {
  const auto before = build_dashboard(80, 24, fake_snapshot(), DashboardState{}, plain_caps());
  DashboardState focused;
  focused.focus = 4;
  const auto after = build_dashboard(80, 24, fake_snapshot(), focused, plain_caps());
  Capabilities caps;
  caps.is_tty = true;
  caps.color = ColorDepth::None;
  caps.utf8 = true;
  const std::string bytes = render_frame(after, &before, caps, default_theme());
  VT_CHECK(bytes.find("processes") != std::string::npos);
}
