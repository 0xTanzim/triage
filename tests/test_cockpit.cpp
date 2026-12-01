// Cockpit contract: layout tiles the workspace without overlap, overlays
// replace the panels, and the workload table's grouping/filter/sort is a pure
// function of the snapshot and state.
#include <algorithm>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "fake_cockpit.hpp"
#include "harness.hpp"
#include "input/fsm.hpp"
#include "render/cockpit.hpp"

using namespace vt;
using namespace vt::test;

namespace {

const PanelRegion* find_region(const CockpitPlan& plan, PanelId id) {
  for (const auto& region : plan.regions) {
    if (region.panel == id) return &region;
  }
  return nullptr;
}

bool contains(std::string_view haystack, std::string_view needle) {
  return haystack.find(needle) != std::string_view::npos;
}

bool is_ascii(std::string_view text) {
  return std::all_of(text.begin(), text.end(),
                     [](unsigned char c) { return c < 0x80; });
}

bool overlaps(const Box& a, const Box& b) {
  return a.x < b.x + b.w && b.x < a.x + a.w && a.y < b.y + b.h && b.y < a.y + a.h;
}

void check_tiles(const CockpitPlan& plan, const Box& workspace) {
  for (const auto& region : plan.regions) {
    VT_CHECK(region.box.w > 0);
    VT_CHECK(region.box.h > 0);
    VT_CHECK(region.box.x >= workspace.x);
    VT_CHECK(region.box.y >= workspace.y);
    VT_CHECK(region.box.x + region.box.w <= workspace.x + workspace.w);
    VT_CHECK(region.box.y + region.box.h <= workspace.y + workspace.h);
  }
  for (std::size_t i = 0; i < plan.regions.size(); ++i) {
    for (std::size_t j = i + 1; j < plan.regions.size(); ++j) {
      VT_CHECK(!overlaps(plan.regions[i].box, plan.regions[j].box));
    }
  }
}

}  // namespace

VT_TEST(cockpit_breakpoints_match_the_spec) {
  VT_CHECK(breakpoint_for(200, 60) == Breakpoint::XL);
  VT_CHECK(breakpoint_for(160, 24) == Breakpoint::XL);
  VT_CHECK(breakpoint_for(159, 24) == Breakpoint::MD);
  VT_CHECK(breakpoint_for(110, 24) == Breakpoint::MD);
  VT_CHECK(breakpoint_for(109, 24) == Breakpoint::SM);
  VT_CHECK(breakpoint_for(75, 24) == Breakpoint::SM);
  VT_CHECK(breakpoint_for(74, 24) == Breakpoint::XS);
  VT_CHECK(breakpoint_for(120, 19) == Breakpoint::XS);
}

VT_TEST(cockpit_xl_plan_tiles_every_panel_once) {
  const Snapshot s = fake_snapshot();
  const CockpitState state = fake_state();
  const CockpitPlan plan = plan_cockpit(180, 54, s, state);
  VT_CHECK(plan.bp == Breakpoint::XL);
  VT_CHECK(!plan.has_triage);
  VT_CHECK(plan.show_gpu);
  VT_CHECK(plan.show_thermals);
  check_tiles(plan, plan.workspace);
  for (const PanelId id : {PanelId::Cpu, PanelId::Gpu, PanelId::Memory, PanelId::Disk,
                           PanelId::Network, PanelId::Processes, PanelId::Thermals}) {
    VT_CHECK(find_region(plan, id) != nullptr);
  }
  VT_CHECK_EQ(plan.regions.size(), std::size_t{7});
  VT_CHECK_EQ(focus_order(plan).size(), std::size_t{7});
  // The health banner appears only when the engine has a non-nominal verdict.
  VT_CHECK(!plan.has_triage);
  Snapshot thrash = s;
  PressureReading pressure;
  pressure.cpu_some_avg10 = 0.0;
  pressure.memory_full_avg10 = 60.0;
  pressure.io_full_avg10 = 0.0;
  thrash.pressure = Metric<PressureReading>::ok(pressure, kFakeSource);
  VT_CHECK(plan_cockpit(180, 54, thrash, state).has_triage);
}

VT_TEST(cockpit_without_gpu_or_sensors_keeps_the_overview_honest) {
  const Snapshot s = fake_snapshot(8, false);
  Snapshot no_sensors = s;
  no_sensors.sensors = Metric<SensorSet>::absent(Availability::NotExposed, kFakeSource);
  const CockpitState state = fake_state();
  const CockpitPlan plan = plan_cockpit(180, 54, no_sensors, state);
  VT_CHECK(!plan.show_gpu);
  VT_CHECK(!plan.show_thermals);
  VT_CHECK(find_region(plan, PanelId::Gpu) == nullptr);
  VT_CHECK(find_region(plan, PanelId::Thermals) == nullptr);
  check_tiles(plan, plan.workspace);
}

VT_TEST(cockpit_sm_and_xs_shed_panels_in_priority_order) {
  const Snapshot s = fake_snapshot();
  const CockpitState state = fake_state();
  {
    const CockpitPlan plan = plan_cockpit(100, 30, s, state);
    VT_CHECK(plan.bp == Breakpoint::SM);
    check_tiles(plan, plan.workspace);
    VT_CHECK(find_region(plan, PanelId::Processes) != nullptr);
    VT_CHECK(find_region(plan, PanelId::Cpu) != nullptr);
    VT_CHECK(find_region(plan, PanelId::Memory) != nullptr);
    VT_CHECK(find_region(plan, PanelId::Disk) != nullptr);
    // The GPU and the thermals strip are XL/MD luxuries.
    VT_CHECK(find_region(plan, PanelId::Gpu) == nullptr);
    VT_CHECK(find_region(plan, PanelId::Thermals) == nullptr);
  }
  {
    const CockpitPlan plan = plan_cockpit(70, 18, s, state);
    VT_CHECK(plan.bp == Breakpoint::XS);
    check_tiles(plan, plan.workspace);
    VT_CHECK_EQ(plan.regions.size(), std::size_t{1});
    VT_CHECK(plan.regions[0].panel == PanelId::Processes);
    VT_CHECK_EQ(plan.regions[0].box.y, plan.workspace.y + 1);
  }
}

VT_TEST(cockpit_too_small_states_the_minimum) {
  const CockpitState state = fake_state();
  const Frame frame = build_cockpit(40, 8, fake_snapshot(), state, GlyphMode::Unicode);
  const std::string text = frame.to_text();
  VT_CHECK(contains(text, "needs at least 50x10"));
  VT_CHECK(contains(text, "40x8"));
}

VT_TEST(cockpit_zoom_shows_exactly_one_panel) {
  const Snapshot s = fake_snapshot();
  CockpitState state = fake_state();
  state.zoom = PanelId::Cpu;
  const CockpitPlan plan = plan_cockpit(180, 54, s, state);
  VT_CHECK_EQ(plan.regions.size(), std::size_t{1});
  VT_CHECK(plan.regions[0].panel == PanelId::Cpu);
  VT_CHECK_EQ(plan.regions[0].box.w, plan.workspace.w);
  VT_CHECK_EQ(plan.regions[0].box.h, plan.workspace.h);
}

VT_TEST(cockpit_zoom_gpu_falls_back_when_no_gpu_exists) {
  CockpitState state = fake_state();
  state.zoom = PanelId::Gpu;
  const CockpitPlan plan = plan_cockpit(120, 40, fake_snapshot(8, false), state);
  VT_CHECK_EQ(plan.regions.size(), std::size_t{1});
  VT_CHECK(plan.regions[0].panel == PanelId::Cpu);
}

VT_TEST(cockpit_workspaces_have_their_own_geometry) {
  const Snapshot s = fake_snapshot();
  CockpitState state = fake_state();
  {
    state.workspace = 2;
    const CockpitPlan plan = plan_cockpit(140, 40, s, state);
    VT_CHECK_EQ(plan.regions.size(), std::size_t{1});
    VT_CHECK(plan.regions[0].panel == PanelId::Processes);
  }
  {
    state.workspace = 3;
    const CockpitPlan plan = plan_cockpit(140, 40, s, state);
    check_tiles(plan, plan.workspace);
    VT_CHECK(find_region(plan, PanelId::Cpu) != nullptr);
    VT_CHECK(find_region(plan, PanelId::Thermals) != nullptr);
    VT_CHECK(find_region(plan, PanelId::Gpu) != nullptr);
  }
  {
    state.workspace = 4;
    const CockpitPlan plan = plan_cockpit(140, 40, s, state);
    check_tiles(plan, plan.workspace);
    const PanelRegion* disk = find_region(plan, PanelId::Disk);
    const PanelRegion* ports = find_region(plan, PanelId::Ports);
    VT_CHECK(disk != nullptr);
    VT_CHECK(ports != nullptr);
    VT_CHECK_EQ(disk->box.y, ports->box.y);  // side by side on a wide terminal
  }
}

VT_TEST(cockpit_region_hit_testing_is_exact) {
  const CockpitPlan plan = plan_cockpit(180, 54, fake_snapshot(), fake_state());
  for (const auto& region : plan.regions) {
    VT_CHECK(region_at(plan, region.box.y, region.box.x) == &region);
    VT_CHECK(region_at(plan, region.box.y + region.box.h - 1,
                       region.box.x + region.box.w - 1) == &region);
    VT_CHECK(region_at(plan, region.box.y - 1, region.box.x) != &region);
  }
  VT_CHECK(region_at(plan, 0, 0) == nullptr);  // topbar is not a focusable panel
}

VT_TEST(cockpit_rows_group_apps_and_hide_kernel_threads) {
  const Snapshot s = fake_snapshot();
  CockpitState state = fake_state();
  const std::vector<ProcRow> rows = build_process_rows(s, state);
  VT_CHECK_EQ(rows.size(), std::size_t{3});  // alpha, chrome (2), zzsentinel
  // Sorted by CPU descending by default; chrome aggregates 4 + 2.
  VT_CHECK_EQ(rows[0].name, std::string{"alpha"});
  VT_CHECK_EQ(rows[1].name, std::string{"chrome"});
  VT_CHECK_EQ(rows[1].count, 2);
  VT_CHECK(rows[1].cpu.has_value());
  VT_CHECK_NEAR(*rows[1].cpu, 6.0, 1e-9);
  VT_CHECK_EQ(rows[1].mem.v, 800ULL * 1024 * 1024);
  // The kernel thread ("idle") is hidden until show_kernel.
  VT_CHECK(std::none_of(rows.begin(), rows.end(),
                        [](const ProcRow& row) { return row.name == "idle"; }));
  state.show_kernel = true;
  VT_CHECK_EQ(build_process_rows(s, state).size(), std::size_t{4});
}

VT_TEST(cockpit_rows_filter_by_name_pid_user_port_and_container) {
  Snapshot s = fake_snapshot();
  CockpitState state = fake_state();
  state.filter = "CHROME";
  auto rows = build_process_rows(s, state);
  VT_CHECK_EQ(rows.size(), std::size_t{1});
  VT_CHECK_EQ(rows[0].name, std::string{"chrome"});
  state.filter = "8080";
  rows = build_process_rows(s, state);
  VT_CHECK_EQ(rows.size(), std::size_t{1});
  VT_CHECK_EQ(rows[0].name, std::string{"alpha"});
  state.filter = "tester";
  rows = build_process_rows(s, state);
  VT_CHECK_EQ(rows.size(), std::size_t{3});
  state.filter = "no-such-thing";
  VT_CHECK(build_process_rows(s, state).empty());
}

VT_TEST(cockpit_rows_lenses_containers_ports_tree) {
  Snapshot s = fake_snapshot();
  std::vector<ProcessSample> all = (*s.processes)->all;
  all[0].container = "/docker/alpha";
  all[1].container = "/docker/alpha";
  all[1].ppid = 101;
  all[2].ppid = 101;
  auto summary = std::make_shared<ProcessSummary>();
  summary->total = all.size();
  summary->all = std::move(all);
  s.processes = Metric<std::shared_ptr<const ProcessSummary>>::ok(summary, kFakeSource);

  CockpitState state = fake_state();
  state.lens = Lens::Containers;
  VT_CHECK_EQ(build_process_rows(s, state).size(), std::size_t{2});
  state.lens = Lens::Ports;
  auto rows = build_process_rows(s, state);
  VT_CHECK_EQ(rows.size(), std::size_t{1});
  VT_CHECK_EQ(rows[0].name, std::string{"alpha"});

  state.lens = Lens::Tree;
  rows = build_process_rows(s, state);
  VT_CHECK_EQ(rows.size(), std::size_t{4});
  VT_CHECK_EQ(rows[0].name, std::string{"alpha"});
  VT_CHECK_EQ(rows[0].depth, 0);
  VT_CHECK(rows[1].pid.v == 102 || rows[1].pid.v == 103);
  VT_CHECK_EQ(rows[1].depth, 1);
  VT_CHECK_EQ(rows[2].depth, 1);
}

VT_TEST(cockpit_rows_sort_every_column_both_directions) {
  const Snapshot s = fake_snapshot();
  CockpitState state = fake_state();
  state.sort = SortColumn::Memory;
  state.sort_descending = true;
  auto rows = build_process_rows(s, state);
  VT_CHECK_EQ(rows[0].name, std::string{"chrome"});
  state.sort_descending = false;
  rows = build_process_rows(s, state);
  VT_CHECK_EQ(rows[0].name, std::string{"zzsentinel"});
  state.sort = SortColumn::Name;
  state.sort_descending = false;
  rows = build_process_rows(s, state);
  VT_CHECK_EQ(rows[0].name, std::string{"alpha"});
  state.sort = SortColumn::Pid;
  state.sort_descending = false;
  rows = build_process_rows(s, state);
  VT_CHECK_EQ(rows[0].pid.v, 101);
}

VT_TEST(cockpit_shared_sort_hit_testing_matches_the_column_contract) {
  using enum SortColumn;
  const int width = 140;
  VT_CHECK(process_sort_column_at(width, 0) == Pid);
  VT_CHECK(process_sort_column_at(width, 12) == Name);
  const int state_start = 9 + 88 + 2;  // name width at 140 with I/O and FDs
  VT_CHECK(process_sort_column_at(width, state_start) == State);
  VT_CHECK(process_sort_column_at(width, state_start + 4) == Cpu);
  VT_CHECK(process_sort_column_at(width, state_start + 12) == Memory);
  VT_CHECK(process_sort_column_at(width, 139) == Fds);
  VT_CHECK(!process_sort_column_at(width, width).has_value());
}

VT_TEST(cockpit_ascii_mode_is_pure_ascii_at_every_size) {
  const Snapshot s = fake_snapshot();
  CockpitState state = fake_state();
  for (const auto& [w, h] : std::vector<std::pair<int, int>>{{180, 54}, {140, 40},
                                                             {100, 30}, {70, 18}, {50, 10}}) {
    const Frame frame = build_cockpit(w, h, s, state, GlyphMode::Ascii);
    VT_CHECK(is_ascii(frame.to_text()));
  }
}

VT_TEST(cockpit_overlays_replace_the_panels) {
  const Snapshot s = fake_snapshot();
  CockpitState state = fake_state();
  state.help = true;
  std::string text = build_cockpit(180, 54, s, state, GlyphMode::Unicode).to_text();
  VT_CHECK(contains(text, "UNIFIED KEYMAP"));
  VT_CHECK(!contains(text, "zzsentinel"));
  state.help = false;
  state.palette = true;
  text = build_cockpit(180, 54, s, state, GlyphMode::Unicode).to_text();
  VT_CHECK(contains(text, "COMMAND PALETTE"));
  VT_CHECK(!contains(text, "zzsentinel"));
  state.palette = false;
  state.confirm = true;
  state.signal_target = "alpha (101)";
  text = build_cockpit(180, 54, s, state, GlyphMode::Unicode).to_text();
  VT_CHECK(contains(text, "SAFE PROCESS SIGNAL"));
  VT_CHECK(contains(text, "alpha (101)"));
  VT_CHECK(!contains(text, "zzsentinel"));
}

VT_TEST(cockpit_drawers_show_evidence_and_command_line) {
  const Snapshot s = fake_snapshot();
  CockpitState state = fake_state();
  state.drawer = Drawer::Explain;
  std::string text = build_cockpit(180, 54, s, state, GlyphMode::Unicode).to_text();
  VT_CHECK(contains(text, "EXPLAIN"));
  VT_CHECK(contains(text, "EVIDENCE"));
  VT_CHECK(contains(text, "NOMINAL"));
  state.drawer = Drawer::Inspect;
  state.inspect_pid = Pid{101};
  state.inspect_command = "/usr/bin/alpha --flag";
  text = build_cockpit(180, 54, s, state, GlyphMode::Unicode).to_text();
  VT_CHECK(contains(text, "INSPECT"));
  VT_CHECK(contains(text, "/usr/bin/alpha --flag"));
}

VT_TEST(cockpit_baseline_adds_a_delta_column) {
  Snapshot baseline = fake_snapshot();
  auto processes = std::make_shared<ProcessSummary>();
  *processes = *(*baseline.processes);
  // The baseline saw chrome using 400 MiB; live shows 500 MiB.
  for (auto& process : processes->all) {
    if (process.pid.v == 102) process.rss = Bytes{400ULL * 1024 * 1024};
  }
  baseline.processes =
      Metric<std::shared_ptr<const ProcessSummary>>::ok(processes, kFakeSource);
  CockpitState state = fake_state();
  const Frame frame =
      build_cockpit(180, 54, fake_snapshot(), state, GlyphMode::Unicode, &baseline);
  VT_CHECK(contains(frame.to_text(), "DELTA"));
}

VT_TEST(cockpit_selected_row_and_ensure_selection_stay_valid) {
  const Snapshot s = fake_snapshot();
  CockpitState state = fake_state();
  const auto rows = build_process_rows(s, state);
  const auto selected = std::find_if(rows.begin(), rows.end(),
                                     [](const ProcRow& row) { return row.pid.v == 101; });
  VT_CHECK(selected != rows.end());
  VT_CHECK_EQ(selected->name, std::string{"alpha"});
  state.selected_pid = Pid{999};
  ensure_selection(state, s);
  VT_CHECK(state.selected_pid.v == 101);
  ensure_selection(state, s);
  VT_CHECK(state.selected_pid.v == 101);  // a valid selection is not stolen
}

VT_TEST(cockpit_port_rows_share_the_filter_and_hide_kernel_threads) {
  Snapshot s = fake_snapshot();
  std::vector<ProcessSample> all = (*s.processes)->all;
  all[0].port = ":8080";
  all[1].port = ":3000";
  ProcessSample kthread = process(104, "idle", 0.0, 10);
  kthread.kernel_thread = true;
  kthread.port = ":9999";
  all.push_back(kthread);
  auto summary = std::make_shared<ProcessSummary>();
  summary->total = all.size();
  summary->all = std::move(all);
  s.processes = Metric<std::shared_ptr<const ProcessSummary>>::ok(summary, kFakeSource);
  CockpitState state = fake_state();
  auto rows = build_port_rows(s, state);
  VT_CHECK_EQ(rows.size(), std::size_t{2});  // kernel thread hidden
  VT_CHECK_EQ(rows[0].port, std::string{":3000"});  // sorted by port
  state.filter = "8080";
  rows = build_port_rows(s, state);
  VT_CHECK_EQ(rows.size(), std::size_t{1});
  VT_CHECK_EQ(rows[0].name, std::string{"alpha"});
  state.filter.clear();
  state.show_kernel = true;
  VT_CHECK_EQ(build_port_rows(s, state).size(), std::size_t{3});
}

VT_TEST(cockpit_process_cpu_absence_is_not_zero) {
  Snapshot s = fake_snapshot();
  std::vector<ProcessSample> all = (*s.processes)->all;
  all[0].cpu_percent.reset();
  all[2].cpu_percent.reset();  // one member of the chrome group has no window
  auto summary = std::make_shared<ProcessSummary>();
  summary->total = all.size();
  summary->all = std::move(all);
  s.processes = Metric<std::shared_ptr<const ProcessSummary>>::ok(summary, kFakeSource);
  CockpitState state = fake_state();
  const auto rows = build_process_rows(s, state);
  for (const auto& row : rows) {
    if (row.name == "alpha" || row.name == "chrome") {
      VT_CHECK(!row.cpu.has_value());
    }
  }
}

VT_TEST(cockpit_filter_tokens_match_port_and_container_semantics) {
  Snapshot s = fake_snapshot();
  std::vector<ProcessSample> all = (*s.processes)->all;
  all[0].port = ":8080";
  all[0].container = "/docker/alpha";
  auto summary = std::make_shared<ProcessSummary>();
  summary->total = all.size();
  summary->all = std::move(all);
  s.processes = Metric<std::shared_ptr<const ProcessSummary>>::ok(summary, kFakeSource);
  CockpitState state = fake_state();
  state.filter = "@docker";
  auto rows = build_process_rows(s, state);
  VT_CHECK_EQ(rows.size(), std::size_t{1});
  VT_CHECK_EQ(rows[0].name, std::string{"alpha"});
  state.filter = ":8080";
  rows = build_process_rows(s, state);
  VT_CHECK_EQ(rows.size(), std::size_t{1});
  VT_CHECK_EQ(rows[0].name, std::string{"alpha"});
}

VT_TEST(cockpit_workloads_meta_names_the_active_lens) {
  Snapshot s = fake_snapshot();
  CockpitState state = fake_state();
  state.workspace = 2;
  std::string text = build_cockpit(180, 54, s, state, GlyphMode::Unicode).to_text();
  VT_CHECK(text.find("lens Apps") != std::string::npos);
  state.lens = Lens::Containers;
  text = build_cockpit(180, 54, s, state, GlyphMode::Unicode).to_text();
  VT_CHECK(text.find("lens Containers") != std::string::npos);
}

VT_TEST(cockpit_sensor_matrix_sheds_columns_before_clipping) {
  Snapshot s = fake_snapshot();
  CockpitState state = fake_state();
  state.workspace = 3;
  const std::string narrow =
      build_cockpit(100, 30, s, state, GlyphMode::Unicode).to_text();
  VT_CHECK(narrow.find("CURR") != std::string::npos);
  VT_CHECK(narrow.find("STATUS") != std::string::npos);
  VT_CHECK(narrow.find("CRIT") == std::string::npos);
  const std::string wide = build_cockpit(180, 54, s, state, GlyphMode::Unicode).to_text();
  VT_CHECK(wide.find("CRIT") != std::string::npos);
}
