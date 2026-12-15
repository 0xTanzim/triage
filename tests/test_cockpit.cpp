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
#include "terminal/driver.hpp"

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
  all[0].container = "alpha";
  all[1].container = "alpha";
  all[1].ppid = 101;
  all[2].ppid = 101;
  auto summary = std::make_shared<ProcessSummary>();
  summary->total = all.size();
  summary->all = std::move(all);
  s.processes = Metric<std::shared_ptr<const ProcessSummary>>::ok(summary, kFakeSource);

  CockpitState state = fake_state();
  state.lens = Lens::Containers;
  auto rows = build_process_rows(s, state);
  // Processes sharing a cgroup are one container row, not one row each.
  VT_CHECK_EQ(rows.size(), std::size_t{1});
  VT_CHECK_EQ(rows[0].name, std::string{"alpha"});
  VT_CHECK_EQ(rows[0].count, 2);
  VT_CHECK(rows[0].container_row);
  state.lens = Lens::Ports;
  rows = build_process_rows(s, state);
  VT_CHECK_EQ(rows.size(), std::size_t{1});
  VT_CHECK_EQ(rows[0].name, std::string{"alpha"});
  VT_CHECK_EQ(rows[0].port, std::string{":8080"});

  state.lens = Lens::Tree;
  rows = build_process_rows(s, state);
  VT_CHECK_EQ(rows.size(), std::size_t{4});
  VT_CHECK_EQ(rows[0].name, std::string{"alpha"});
  VT_CHECK_EQ(rows[0].depth, 0);
  VT_CHECK(rows[1].pid.v == 102 || rows[1].pid.v == 103);
  VT_CHECK_EQ(rows[1].depth, 1);
  VT_CHECK_EQ(rows[2].depth, 1);
  // The two children of alpha are siblings; the second one closes the branch.
  VT_CHECK(rows[1].last_child != rows[2].last_child);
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

VT_TEST(cockpit_order_lock_puts_locked_group_first_and_prunes_dead_pids) {
  Snapshot s = fake_snapshot();
  CockpitState state = fake_state();
  state.workspace = 2;
  auto rows = build_process_rows(s, state);
  VT_CHECK_EQ(rows.front().pid.v, 101);
  state.order_locked = true;
  state.locked_order = {Pid{102}, Pid{9999}};
  rows = build_process_rows(s, state);
  VT_CHECK_EQ(rows.front().pid.v, 102);
  ensure_selection(state, s);
  VT_CHECK_EQ(state.locked_order.size(), std::size_t{1});
  VT_CHECK_EQ(state.locked_order.front().v, 102);
  VT_CHECK(state.order_locked);
}

VT_TEST(cockpit_port_rows_share_the_filter_and_hide_kernel_threads) {
  Snapshot s = fake_snapshot();
  std::vector<ProcessSample> all = (*s.processes)->all;
  all[0].ports = {":8080"};
  all[1].ports = {":3000"};
  ProcessSample kthread = process(104, "idle", 0.0, 10);
  kthread.kernel_thread = true;
  kthread.ports = {":9999"};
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
    if (row.name == "alpha") {
      VT_CHECK(!row.cpu.has_value());
    } else if (row.name == "chrome") {
      // One member is sampled; the group keeps the sampled member's CPU%
      // instead of wiping the entire group to absent.
      VT_CHECK(row.cpu.has_value());
      VT_CHECK(*row.cpu > 0.0);
    }
  }
}

VT_TEST(cockpit_filter_tokens_match_port_and_container_semantics) {
  Snapshot s = fake_snapshot();
  std::vector<ProcessSample> all = (*s.processes)->all;
  all[0].ports = {":8080"};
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

VT_TEST(cockpit_workloads_title_is_a_lens_tab_bar) {
  Snapshot s = fake_snapshot();
  CockpitState state = fake_state();
  state.workspace = 2;
  std::string text = build_cockpit(180, 54, s, state, GlyphMode::Unicode).to_text();
  VT_CHECK(text.find("WORKLOADS  [\u25c0 Apps \u00b7 Services \u00b7 Containers \u00b7 Ports \u00b7 Tree \u25b6]") !=
           std::string::npos);
  VT_CHECK(text.find("lens Apps") == std::string::npos);
  state.focus = PanelId::Cpu;
  text = build_cockpit(180, 54, s, state, GlyphMode::Unicode).to_text();
  VT_CHECK(text.find("WORKLOADS Apps \u00b7") != std::string::npos);
  VT_CHECK(text.find("[\u25c0") == std::string::npos);  // brackets only while focused
  state.lens = Lens::Containers;
  text = build_cockpit(180, 54, s, state, GlyphMode::Unicode).to_text();
  VT_CHECK(text.find("CONTAINER") != std::string::npos);
}

VT_TEST(cockpit_default_sort_is_cpu_descending) {
  Snapshot s = fake_snapshot();
  CockpitState state = fake_state();
  VT_CHECK(state.sort == SortColumn::Cpu);
  VT_CHECK(state.sort_descending);
  const auto rows = build_process_rows(s, state);
  VT_CHECK_EQ(rows.front().name, std::string{"alpha"});  // 12.5% beats chrome 6.0%
  const std::string text = build_cockpit(180, 54, s, state, GlyphMode::Unicode).to_text();
  VT_CHECK(text.find("CPU%\u25bc") != std::string::npos);
}

VT_TEST(cockpit_apps_expansion_inserts_child_rows) {
  Snapshot s = fake_snapshot();
  CockpitState state = fake_state();
  state.workspace = 2;
  state.expanded_apps = {"chrome"};
  const auto rows = build_process_rows(s, state);
  bool saw_parent = false;
  bool saw_child = false;
  for (std::size_t i = 0; i < rows.size(); ++i) {
    if (rows[i].name != "chrome") continue;
    if (!rows[i].child) {
      saw_parent = true;
      VT_CHECK(rows[i].has_children);
      VT_CHECK(rows[i].expanded);
      VT_CHECK_EQ(rows[i].count, 2);
      VT_CHECK(i + 1 < rows.size());
      if (i + 1 < rows.size()) {
        VT_CHECK(rows[i + 1].child);
        VT_CHECK_EQ(rows[i + 1].pid.v, 103);  // leader 102 stays as the parent row
      }
    } else {
      saw_child = true;
    }
  }
  VT_CHECK(saw_parent);
  VT_CHECK(saw_child);
  const std::string text = build_cockpit(180, 54, s, state, GlyphMode::Unicode).to_text();
  VT_CHECK(text.find("\u25be chrome (2)") != std::string::npos);
  VT_CHECK(text.find("\u2514\u2500") != std::string::npos);
}

VT_TEST(cockpit_apps_group_leader_and_merge_invariants) {
  Snapshot s = fake_snapshot();
  CockpitState state = fake_state();
  state.workspace = 2;

  const auto rebuild = [&s](std::vector<ProcessSample> all) {
    auto summary = std::make_shared<ProcessSummary>();
    summary->total = all.size();
    summary->all = std::move(all);
    s.processes = Metric<std::shared_ptr<const ProcessSummary>>::ok(summary, kFakeSource);
  };
  const auto chrome_group = [&]() {
    const auto rows = build_process_rows(s, state);
    for (const auto& row : rows) {
      if (!row.child && row.name == "chrome") return row;
    }
    return ProcRow{};
  };

  // Defaults: leader is the higher-CPU member; aggregates sum across members.
  auto group = chrome_group();
  VT_CHECK_EQ(group.pid.v, 102);
  VT_CHECK_EQ(group.count, 2);
  VT_CHECK_EQ(group.cpu.value_or(-1.0), 6.0);
  VT_CHECK_EQ(group.mem.v, 800ull * 1024 * 1024);

  // Equal CPU: the larger RSS member leads (Signal/Inspect target the group).
  auto all = (*s.processes)->all;
  all[2].cpu_percent = 4.0;
  all[2].rss = Bytes{900ull * 1024 * 1024};
  rebuild(all);
  VT_CHECK_EQ(chrome_group().pid.v, 103);

  // Equal CPU and RSS: the earlier member in snapshot order stays leader.
  all = (*s.processes)->all;
  all[2].rss = Bytes{500ull * 1024 * 1024};
  rebuild(all);
  VT_CHECK_EQ(chrome_group().pid.v, 102);

  // A sibling without a rate window yet must not erase the group's CPU.
  all = (*s.processes)->all;
  all[2].cpu_percent.reset();
  rebuild(all);
  group = chrome_group();
  VT_CHECK_EQ(group.pid.v, 102);
  VT_CHECK_EQ(group.cpu.value_or(-1.0), 4.0);

  // FD limit follows the tightest member (limits are per-process, never summed);
  // group state is the worst member state.
  all = (*s.processes)->all;
  all[1].cpu_percent = 4.0;
  all[2].cpu_percent = 2.0;
  all[2].fds = 90;
  all[2].fd_limit = 100;
  all[2].state_char = 'D';
  rebuild(all);
  group = chrome_group();
  VT_CHECK_EQ(group.fd_limit.value_or(0), 100);
  VT_CHECK_EQ(group.worst_fd_ratio, 0.9);
  VT_CHECK_EQ(group.state, 'D');
}

VT_TEST(cockpit_tree_renders_branch_connectors) {
  Snapshot s = fake_snapshot();
  auto all = (*s.processes)->all;
  all[1].ppid = 101;
  all[2].ppid = 101;
  auto summary = std::make_shared<ProcessSummary>();
  summary->total = all.size();
  summary->all = std::move(all);
  s.processes = Metric<std::shared_ptr<const ProcessSummary>>::ok(summary, kFakeSource);
  CockpitState state = fake_state();
  state.workspace = 2;
  state.lens = Lens::Tree;
  const std::string text = build_cockpit(180, 54, s, state, GlyphMode::Unicode).to_text();
  VT_CHECK(text.find("\u251c\u2500 chrome") != std::string::npos);
  VT_CHECK(text.find("\u2514\u2500 chrome") != std::string::npos);
}

VT_TEST(cockpit_ports_lens_renders_socket_ownership) {
  Snapshot s = fake_snapshot();
  s.ports = Metric<std::vector<PortSample>>::ok(
      {port_sample(8080, Pid{101}, 1000, "alpha", "tester"),
       port_sample(3000, Pid{}, 0, "root (perm)", "root", false, false)},
      kFakeSource);
  CockpitState state = fake_state();
  state.workspace = 2;
  state.lens = Lens::Ports;
  const auto rows = build_process_rows(s, state);
  VT_CHECK_EQ(rows.size(), std::size_t{2});
  VT_CHECK_EQ(rows[0].port, std::string{":3000"});
  VT_CHECK_EQ(rows[0].pid.v, 0);
  VT_CHECK_EQ(rows[1].name, std::string{"alpha"});
  const std::string text = build_cockpit(180, 54, s, state, GlyphMode::Unicode).to_text();
  VT_CHECK(text.find("BIND") != std::string::npos);
  VT_CHECK(text.find("OWNER / PARENT") != std::string::npos);
  VT_CHECK(text.find("APP / PROJECT") != std::string::npos);
  VT_CHECK(text.find("root (perm)") != std::string::npos);
}

VT_TEST(cockpit_port_table_shows_tcp_and_udp_separately) {
  Snapshot s = fake_snapshot();
  s.ports = Metric<std::vector<PortSample>>::ok(
      {port_sample(53, Pid{}, 0, "root (perm)", "root", false, false),
       port_sample(53, Pid{}, 0, "root (perm)", "root", true, false)},
      kFakeSource);
  CockpitState state = fake_state();
  state.workspace = 2;
  state.lens = Lens::Ports;
  const auto rows = build_process_rows(s, state);
  VT_CHECK_EQ(rows.size(), std::size_t{2});
  VT_CHECK(!rows[0].udp);  // TCP sorts before UDP
  VT_CHECK(rows[1].udp);
  const std::string text = build_cockpit(180, 54, s, state, GlyphMode::Unicode).to_text();
  VT_CHECK(text.find(" tcp ") != std::string::npos);
  VT_CHECK(text.find(" udp ") != std::string::npos);
}

VT_TEST(cockpit_port_lens_dev_exposed_all_and_ifaces) {
  Snapshot s = fake_snapshot();
  PortSample web = port_sample(3000, Pid{101}, 1000, "node", "tester");
  web.app = "node";
  web.cwd = "~/proj/web";
  web.parent = "\u2190 npm run dev (+1)";
  web.bind_address = "0.0.0.0";
  web.bind_any = true;
  web.established = 3;
  PortSample mdns = port_sample(5353, Pid{102}, 1000, "chrome", "tester");
  mdns.app = "chrome";
  mdns.bind_address = "0.0.0.0";
  mdns.bind_any = true;
  mdns.hidden_default = true;
  PortSample local = port_sample(8080, Pid{101}, 1000, "node", "tester");
  local.app = "node";
  local.bind_address = "127.0.0.1";
  local.bind_loopback = true;
  PortSample lan = port_sample(9000, Pid{102}, 1000, "chrome", "tester");
  lan.app = "api";
  lan.bind_address = "192.168.0.101";
  s.ports = Metric<std::vector<PortSample>>::ok({web, mdns, local, lan}, kFakeSource);

  CockpitState state = fake_state();
  state.workspace = 4;
  state.focus = PanelId::Ports;
  state.selected_pid = Pid{101};
  state.selected_port = 3000;
  state.port_lens = PortLens::Dev;

  const auto dev_rows = build_port_rows(s, state);
  VT_CHECK_EQ(dev_rows.size(), std::size_t{3});
  const std::string dev = build_cockpit(200, 54, s, state, GlyphMode::Unicode).to_text();
  VT_CHECK(dev.find("PORTS & NET") != std::string::npos);
  VT_CHECK(dev.find("Dev") != std::string::npos);
  VT_CHECK(dev.find("+1 sys/ipc (:all)") != std::string::npos);
  VT_CHECK(dev.find(":5353") == std::string::npos);
  VT_CHECK(dev.find(":3000") != std::string::npos);
  VT_CHECK(dev.find("0.0.0.0 *") != std::string::npos);
  VT_CHECK(dev.find("APP / PROJECT") != std::string::npos);
  VT_CHECK(dev.find("OWNER / PARENT") != std::string::npos);
  VT_CHECK(dev.find("~/proj/web") != std::string::npos);
  VT_CHECK(dev.find("3 est") != std::string::npos);
  VT_CHECK(dev.find("[x] free") != std::string::npos);

  state.port_lens = PortLens::Exposed;
  const auto exposed_rows = build_port_rows(s, state);
  VT_CHECK_EQ(exposed_rows.size(), std::size_t{2});
  const std::string exposed =
      build_cockpit(200, 54, s, state, GlyphMode::Unicode).to_text();
  VT_CHECK(exposed.find(":9000") != std::string::npos);
  VT_CHECK(exposed.find(":5353") == std::string::npos);
  VT_CHECK(exposed.find(":8080") == std::string::npos);

  state.port_lens = PortLens::All;
  VT_CHECK_EQ(build_port_rows(s, state).size(), std::size_t{4});
  const std::string all = build_cockpit(200, 54, s, state, GlyphMode::Unicode).to_text();
  VT_CHECK(all.find(":8080") != std::string::npos);

  state.port_lens = PortLens::Ifaces;
  state.show_hidden = false;
  NetSample loopback;
  loopback.name = "lo";
  loopback.state = "up";
  loopback.is_virtual = true;
  NetSample dock;
  dock.name = "docker0";
  dock.state = "down";
  dock.is_virtual = true;
  NetSample uplink = s.net->front();
  uplink.speed_mbps = 1000;
  uplink.rx_drop = 3;
  uplink.tx_errs = 1;
  s.net = Metric<std::vector<NetSample>>::ok({uplink, loopback, dock}, kFakeSource);
  const auto ifaces = visible_interfaces(s, state);
  VT_CHECK_EQ(ifaces.size(), std::size_t{1});
  const std::string iface_text =
      build_cockpit(200, 54, s, state, GlyphMode::Unicode).to_text();
  VT_CHECK(iface_text.find("IFACE") != std::string::npos);
  VT_CHECK(iface_text.find("DROPS/ERRS") != std::string::npos);
  VT_CHECK(iface_text.find("enp1s0") != std::string::npos);
  VT_CHECK(iface_text.find("1G") != std::string::npos);
  VT_CHECK(iface_text.find("D3 E1") != std::string::npos);
}

VT_TEST(cockpit_multicast_binds_are_not_exposed_services) {
  Snapshot s = fake_snapshot();
  PortSample ssdp = port_sample(1900, Pid{102}, 1000, "chrome", "tester");
  ssdp.bind_address = "239.255.255.250";
  PortSample ws = port_sample(3702, Pid{102}, 1000, "chrome", "tester");
  ws.bind_address = "ff02::c";
  s.ports = Metric<std::vector<PortSample>>::ok({ssdp, ws}, kFakeSource);
  CockpitState state = fake_state();
  state.workspace = 4;
  state.focus = PanelId::Ports;
  state.port_lens = PortLens::Exposed;
  VT_CHECK(build_port_rows(s, state).empty());
  state.port_lens = PortLens::All;
  VT_CHECK_EQ(build_port_rows(s, state).size(), std::size_t{2});
}

VT_TEST(cockpit_port_lens_all_merges_identical_sockets) {
  Snapshot s = fake_snapshot();
  PortSample first = port_sample(3000, Pid{101}, 1000, "node", "tester");
  first.app = "node";
  PortSample second = first;
  s.ports = Metric<std::vector<PortSample>>::ok({first, second}, kFakeSource);
  CockpitState state = fake_state();
  state.workspace = 4;
  state.focus = PanelId::Ports;
  state.selected_pid = Pid{101};
  state.selected_port = 3000;
  state.port_lens = PortLens::All;
  const auto rows = build_port_rows(s, state);
  VT_CHECK_EQ(rows.size(), std::size_t{1});
  VT_CHECK_EQ(rows.front().sockets, 2);
  const std::string text =
      build_cockpit(200, 54, s, state, GlyphMode::Unicode).to_text();
  VT_CHECK(text.find("\u00d72") != std::string::npos);
}

VT_TEST(cockpit_inspect_port_owner_shows_workbench_context) {
  Snapshot s = fake_snapshot();
  PortSample web = port_sample(3000, Pid{101}, 1000, "node", "tester");
  web.app = "node";
  web.cwd = "~/proj/web";
  web.parent = "\u2190 npm run dev (+2)";
  web.service = "web.service";
  web.stop_command = "systemctl --user stop web.service";
  web.cmdline = "/usr/bin/node server.js --port 3000";
  web.bind_address = "0.0.0.0";
  web.bind_any = true;
  web.sockets = 2;
  web.established = 3;
  web.time_wait = 1;
  web.close_wait = 1;
  s.ports = Metric<std::vector<PortSample>>::ok({web}, kFakeSource);
  auto all = (*s.processes)->all;
  all.push_back(process(120, "worker", 0.0, 10, 'S'));
  all.back().ppid = 101;
  auto summary = std::make_shared<ProcessSummary>();
  summary->total = all.size();
  summary->all = std::move(all);
  s.processes = Metric<std::shared_ptr<const ProcessSummary>>::ok(summary, kFakeSource);
  CockpitState state = fake_state();
  state.workspace = 4;
  state.focus = PanelId::Ports;
  state.selected_pid = Pid{101};
  state.selected_port = 3000;
  state.drawer = Drawer::Inspect;
  const std::string text =
      build_cockpit(200, 54, s, state, GlyphMode::Unicode).to_text();
  VT_CHECK(text.find("INSPECT") != std::string::npos);
  VT_CHECK(text.find(":3000 / tcp") != std::string::npos);
  VT_CHECK(text.find("(2 sockets)") != std::string::npos);
  VT_CHECK(text.find("exposed to the network") != std::string::npos);
  VT_CHECK(text.find("Project") != std::string::npos);
  VT_CHECK(text.find("Parent") != std::string::npos);
  VT_CHECK(text.find("Children") != std::string::npos);
  VT_CHECK(text.find("worker (120)") != std::string::npos);
  VT_CHECK(text.find("Stop") != std::string::npos);
  VT_CHECK(text.find("3 established") != std::string::npos);
  VT_CHECK(text.find("COMMAND") != std::string::npos);
  VT_CHECK(text.find("/usr/bin/node server.js --port 3000") != std::string::npos);
}

VT_TEST(cockpit_smart_free_modal_names_tree_and_managed_stop) {
  Snapshot s = fake_snapshot();
  CockpitState state = fake_state();
  state.confirm = true;
  state.signal_free_port = true;
  state.signal_port = 3000;
  state.signal_target = "Free :3000 \u00b7 ~/proj/web";
  state.signal_project = "~/proj/web";
  state.signal_parent = "\u2190 npm run dev";
  state.signal_owner = "node (PID 101)";
  state.signal_children = 2;
  state.signal_managed = true;
  state.signal_stop_command = "sudo systemctl stop web.service";
  const std::string managed =
      build_cockpit(180, 54, s, state, GlyphMode::Unicode).to_text();
  VT_CHECK(managed.find("SMART FREE PORT") != std::string::npos);
  VT_CHECK(managed.find("Project: ~/proj/web") != std::string::npos);
  VT_CHECK(managed.find("(+2 children)") != std::string::npos);
  VT_CHECK(managed.find("Managed service") != std::string::npos);
  VT_CHECK(managed.find("sudo systemctl stop web.service") != std::string::npos);
  VT_CHECK(managed.find("[y] copy stop command") != std::string::npos);
  VT_CHECK(managed.find("[o] override SIGTERM owner") != std::string::npos);
  VT_CHECK(managed.find("[Shift+K] Force SIGKILL tree") != std::string::npos);

  state.signal_managed = false;
  state.signal_stop_command.clear();
  const std::string plain =
      build_cockpit(180, 54, s, state, GlyphMode::Unicode).to_text();
  VT_CHECK(plain.find("[t] Stop process + children") != std::string::npos);
  VT_CHECK(plain.find("[p] Stop this PID only") != std::string::npos);
  VT_CHECK(plain.find("[Esc] cancel") != std::string::npos);
}

VT_TEST(cockpit_storage_tree_lists_partitions_once_with_io_culprits) {
  Snapshot s = fake_snapshot();
  DeviceSample part;
  part.name = "nvme0n1p1";
  part.parent = "nvme0n1";
  part.type = "part";
  part.size = Bytes{100ULL * 1024 * 1024 * 1024};
  s.devices = Metric<std::vector<DeviceSample>>::ok({s.devices->front(), part}, kFakeSource);
  auto all = (*s.processes)->all;
  for (auto& process : all) {
    if (process.pid.v == 101) {
      process.io_read_bps = 4096.0;
      process.io_write_bps = 8192.0;
    }
  }
  auto summary = std::make_shared<ProcessSummary>();
  summary->total = all.size();
  summary->all = std::move(all);
  s.processes = Metric<std::shared_ptr<const ProcessSummary>>::ok(summary, kFakeSource);
  CockpitState state = fake_state();
  state.workspace = 4;
  state.focus = PanelId::Disk;
  state.selected_io_pid = Pid{101};
  const std::string text =
      build_cockpit(200, 54, s, state, GlyphMode::Unicode).to_text();
  VT_CHECK(text.find("nvme0n1p1") != std::string::npos);
  VT_CHECK(text.find("\u2514\u2500 nvme0n1p1") != std::string::npos);
  VT_CHECK(text.find("ACTIVE DISK I/O") != std::string::npos);
  VT_CHECK(text.find("READ/s") != std::string::npos);
  VT_CHECK(text.find("alpha") != std::string::npos);
}

VT_TEST(cockpit_tree_orders_the_active_subtree_first) {
  Snapshot s = fake_snapshot();
  auto all = (*s.processes)->all;
  all.push_back(process(200, "watcher", 0.0, 20, 'S'));
  all.push_back(process(201, "busy-child", 40.0, 20, 'R'));
  all.back().ppid = 200;
  all.push_back(process(300, "idle-daemon", 0.0, 10, 'S'));
  auto summary = std::make_shared<ProcessSummary>();
  summary->total = all.size();
  summary->all = std::move(all);
  s.processes = Metric<std::shared_ptr<const ProcessSummary>>::ok(summary, kFakeSource);
  CockpitState state = fake_state();
  state.workspace = 2;
  state.lens = Lens::Tree;
  const auto rows = build_process_rows(s, state);
  const auto index_of = [&rows](std::string_view name) {
    for (std::size_t i = 0; i < rows.size(); ++i) {
      if (rows[i].name == name) return i;
    }
    return rows.size();
  };
  VT_CHECK(index_of("watcher") < index_of("idle-daemon"));
  VT_CHECK(index_of("busy-child") != rows.size());
  VT_CHECK(index_of("busy-child") > index_of("watcher"));
  VT_CHECK(rows[index_of("busy-child")].child);
}

VT_TEST(cockpit_container_badge_survives_a_narrow_panel) {
  Snapshot s = fake_snapshot();
  std::vector<ProcessSample> all = (*s.processes)->all;
  all[0].container = "very-long-container-name";
  all[0].cgroup_mem_limit = Bytes{400ULL * 1024 * 1024};
  all[0].cgroup_memory_current = Bytes{380ULL * 1024 * 1024};
  all[0].cgroup_throttle_percent = 12.0;
  auto summary = std::make_shared<ProcessSummary>();
  summary->total = all.size();
  summary->all = std::move(all);
  s.processes = Metric<std::shared_ptr<const ProcessSummary>>::ok(summary, kFakeSource);
  CockpitState state = fake_state();
  state.workspace = 2;
  state.lens = Lens::Containers;
  const std::string text = build_cockpit(80, 24, s, state, GlyphMode::Unicode).to_text();
  VT_CHECK(text.find("95% lim") != std::string::npos);
  VT_CHECK(text.find("thr 12%") != std::string::npos);
}

VT_TEST(cockpit_storage_detail_shows_devices_and_iops) {
  Snapshot s = fake_snapshot();
  CockpitState state = fake_state();
  state.workspace = 4;
  const std::string text = build_cockpit(180, 54, s, state, GlyphMode::Unicode).to_text();
  VT_CHECK(text.find("DEVICE") != std::string::npos);
  VT_CHECK(text.find("IOPS") != std::string::npos);
  VT_CHECK(text.find("TEMP") != std::string::npos);
  VT_CHECK(text.find("nvme0n1") != std::string::npos);
  VT_CHECK(text.find("Test NVMe") != std::string::npos);
  VT_CHECK(text.find("120") != std::string::npos);
  VT_CHECK(text.find("42C") != std::string::npos);
}

VT_TEST(cockpit_thermals_merge_gpu_fan_and_battery) {
  Snapshot s = fake_snapshot();
  CockpitState state = fake_state();
  const std::string text = build_cockpit(180, 54, s, state, GlyphMode::Unicode).to_text();
  VT_CHECK(text.find("GPU Test GPU") != std::string::npos);
  VT_CHECK(text.find("Cooling Chassis") != std::string::npos);
  VT_CHECK(text.find("1200 rpm") != std::string::npos);
  VT_CHECK(text.find("Battery 80%") != std::string::npos);
  VT_CHECK(text.find("12.5W") != std::string::npos);
}

VT_TEST(cockpit_gpu_absent_util_renders_frequency_not_zero) {
  Snapshot s = fake_snapshot();
  GpuInfo gpu;
  gpu.vendor = "Intel";
  gpu.model = "Test iGPU";
  gpu.model_known = true;
  gpu.freq_mhz = 350.0;
  gpu.temp_celsius = 55.0;
  s.gpus = Metric<std::vector<GpuInfo>>::ok({gpu}, kFakeSource);
  CockpitState state = fake_state();
  const std::string text = build_cockpit(180, 54, s, state, GlyphMode::Unicode).to_text();
  VT_CHECK(text.find("FREQ") != std::string::npos);
  VT_CHECK(text.find("350 MHz") != std::string::npos);
  VT_CHECK(text.find("UTIL  0.0%") == std::string::npos);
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

VT_TEST(cockpit_sensor_matrix_shows_session_min_peak_and_silent_fan) {
  Snapshot s = fake_snapshot();
  SensorSet set = *s.sensors;
  set.temps[0].session_min_celsius = 41.0;
  set.temps[0].session_peak_celsius = 93.0;
  set.fans.push_back(FanReading{"cpu_fan", 0, "Cooling"});
  set.cpu_policy = CpuPolicyInfo{"powersave", "balance_power", 800.0, 4000.0, 2100.0};
  s.sensors = Metric<SensorSet>::ok(std::move(set), kFakeSource);
  CockpitState state = fake_state();
  state.workspace = 3;
  const std::string text = build_cockpit(180, 54, s, state, GlyphMode::Unicode).to_text();
  VT_CHECK(text.find("MIN") != std::string::npos);
  VT_CHECK(text.find("PEAK") != std::string::npos);
  VT_CHECK(text.find("93.0") != std::string::npos);
  VT_CHECK(text.find("0 (silent)") != std::string::npos);
  VT_CHECK(text.find("powersave") != std::string::npos);
}

VT_TEST(cockpit_gpu_workbench_shows_processes_and_power_state) {
  Snapshot s = fake_snapshot();
  GpuInfo gpu;
  gpu.vendor = "NVIDIA";
  gpu.model = "GeForce GTX 1060";
  gpu.model_known = true;
  gpu.driver = "nvidia";
  gpu.power_state = "D0";
  gpu.pstate = 8;
  gpu.pcie_gen = 3;
  gpu.pcie_width = 16;
  gpu.util_percent = 12.0;
  gpu.power_watts = 11.0;
  gpu.power_limit_watts = 78.0;
  gpu.temp_celsius = 55.0;
  s.gpus = Metric<std::vector<GpuInfo>>::ok({gpu}, kFakeSource);
  GpuProcessSample gp;
  gp.pid = Pid{102};
  gp.name = "chrome";
  gp.gpu_name = "GTX";
  gp.type = "Gfx";
  gp.engine_percent = 15.0;
  gp.vram_bytes = 256ULL * 1024ULL * 1024ULL;
  s.gpu_processes = Metric<std::vector<GpuProcessSample>>::ok({gp}, kFakeSource);
  CockpitState state = fake_state();
  state.workspace = 3;
  state.focus = PanelId::Gpu;
  state.selected_gpu_pid = Pid{102};
  const std::string text = build_cockpit(180, 54, s, state, GlyphMode::Unicode).to_text();
  VT_CHECK(text.find("GPU PROCESSES") != std::string::npos);
  VT_CHECK(text.find("chrome") != std::string::npos);
  VT_CHECK(text.find("P8") != std::string::npos);
  VT_CHECK(text.find("Gen3x16") != std::string::npos);
}

VT_TEST(cockpit_storage_detail_shows_session_io_and_partition_usage) {
  Snapshot s = fake_snapshot();
  auto all = (*s.processes)->all;
  all[0].session_io_read = 10ULL * 1024ULL * 1024ULL;
  all[0].session_io_write = 5ULL * 1024ULL * 1024ULL;
  auto summary = std::make_shared<ProcessSummary>();
  summary->total = all.size();
  summary->all = std::move(all);
  s.processes = Metric<std::shared_ptr<const ProcessSummary>>::ok(summary, kFakeSource);
  CockpitState state = fake_state();
  state.workspace = 4;
  const std::string text = build_cockpit(180, 54, s, state, GlyphMode::Unicode).to_text();
  VT_CHECK(text.find("TOT R") != std::string::npos);
  VT_CHECK(text.find("TOT W") != std::string::npos);
  VT_CHECK(text.find("10M") != std::string::npos);
}

VT_TEST(cockpit_ports_show_close_wait_badge) {
  Snapshot s = fake_snapshot();
  PortSample p;
  p.port = 8080;
  p.pid = Pid{101};
  p.process = "node";
  p.app = "node";
  p.user = "user";
  p.mapped = true;
  p.bind_address = "127.0.0.1";
  p.bind_loopback = true;
  p.established = 2;
  p.close_wait = 3;
  s.ports = Metric<std::vector<PortSample>>::ok({p}, kFakeSource);
  CockpitState state = fake_state();
  state.workspace = 4;
  const std::string text = build_cockpit(180, 54, s, state, GlyphMode::Unicode).to_text();
  VT_CHECK(text.find("2+3cw") != std::string::npos);
}

VT_TEST(cockpit_ascii_policy_has_no_question_mark_on_freq_range) {
  Snapshot s = fake_snapshot();
  SensorSet set = *s.sensors;
  set.cpu_policy = CpuPolicyInfo{"powersave", "balance_power", 800.0, 4000.0, 2100.0};
  s.sensors = Metric<SensorSet>::ok(std::move(set), kFakeSource);
  CockpitState state = fake_state();
  state.workspace = 3;
  const std::string text = build_cockpit(180, 54, s, state, GlyphMode::Ascii).to_text();
  VT_CHECK(text.find("[800-4000]") != std::string::npos);
  VT_CHECK(text.find("[800?4000]") == std::string::npos);
}

VT_TEST(frame_put_text_rejects_embedded_nul_after_utf8) {
  Frame frame(10, 1);
  frame.put_text(0, 0, std::string_view("\xc3\xa9\0x", 4), Style{});
  VT_CHECK(frame.at(0, 0).text_view().find('\0') == std::string_view::npos);
}

VT_TEST(cockpit_rlimit_nofile_int_max_does_not_overflow_signed_int) {
  Snapshot s = fake_snapshot();
  auto all = (*s.processes)->all;
  all[0].fds = 10;
  all[0].fd_limit = std::numeric_limits<int>::max();
  auto summary = std::make_shared<ProcessSummary>();
  summary->total = all.size();
  summary->all = std::move(all);
  s.processes = Metric<std::shared_ptr<const ProcessSummary>>::ok(summary, kFakeSource);
  CockpitState state = fake_state();
  state.workspace = 2;
  const std::string text = build_cockpit(180, 54, s, state, GlyphMode::Unicode).to_text();
  VT_CHECK(!text.empty());
}

VT_TEST(cockpit_build_into_and_render_into_match_allocating_paths) {
  Snapshot s1 = fake_snapshot();
  Snapshot s2 = fake_snapshot();
  s2.at += std::chrono::seconds{1};
  CockpitState state = fake_state();
  state.clock = "12:00:00";
  Capabilities caps;
  caps.width = 180;
  caps.height = 54;
  const Theme& theme = theme_at_index(state.theme_index);

  const CockpitPlan plan1 = plan_cockpit(caps.width, caps.height, s1, state);
  const Frame expected1 = build_cockpit(caps.width, caps.height, s1, state, GlyphMode::Unicode, plan1);
  const std::string expected_bytes1 =
      synchronized_output(render_frame(expected1, nullptr, caps, theme));

  Frame actual1(1, 1);
  CockpitModelCache cache;
  build_cockpit_into(actual1, caps.width, caps.height, s1, state, GlyphMode::Unicode, plan1, nullptr,
                     &cache);
  std::string render_buf;
  std::string sync_buf;
  render_frame_into(actual1, nullptr, caps, theme, render_buf);
  synchronized_output_into(render_buf, sync_buf);
  VT_CHECK_EQ(sync_buf, expected_bytes1);

  state.clock = "12:00:01";
  const CockpitPlan plan2 = plan_cockpit(caps.width, caps.height, s2, state);
  const Frame expected2 = build_cockpit(caps.width, caps.height, s2, state, GlyphMode::Unicode, plan2);
  const std::string expected_bytes2 =
      synchronized_output(render_frame(expected2, &expected1, caps, theme));

  Frame actual2(1, 1);
  build_cockpit_into(actual2, caps.width, caps.height, s2, state, GlyphMode::Unicode, plan2, nullptr,
                     &cache);
  render_frame_into(actual2, &actual1, caps, theme, render_buf);
  synchronized_output_into(render_buf, sync_buf);
  VT_CHECK_EQ(sync_buf, expected_bytes2);
}

VT_TEST(cockpit_model_cache_reuses_and_invalidates) {
  Snapshot s = fake_snapshot();
  CockpitState state = fake_state();
  CockpitModelCache cache;

  const auto& r1 = cached_workload_rows(s, state, false, cache);
  const auto* ptr1 = &r1;
  const auto& r2 = cached_workload_rows(s, state, false, cache);
  VT_CHECK_EQ(&r2, ptr1);
  VT_CHECK(!r1.empty());

  state.filter = "nonexistent_proc_xyz";
  const auto& r3 = cached_workload_rows(s, state, false, cache);
  VT_CHECK(r3.empty());

  state.filter.clear();
  state.sort = SortColumn::Memory;
  const auto& r4 = cached_workload_rows(s, state, false, cache);
  VT_CHECK(!r4.empty());

  s.at += std::chrono::seconds{1};
  const auto& r5 = cached_workload_rows(s, state, false, cache);
  VT_CHECK(!r5.empty());
}

VT_TEST(cell_is_16_bytes_and_preserves_equality_and_combining_marks) {
  static_assert(sizeof(Cell) == 16);
  Frame f1(4, 1);
  Frame f2(4, 1);
  f1.put_text(0, 0, "e\u0301x", Style{});
  f2.put_text(0, 0, "e\u0301x", Style{});
  VT_CHECK(f1 == f2);
  VT_CHECK_EQ(f1.at(0, 0).text_view(), std::string_view{"e\u0301"});
  VT_CHECK_EQ(f1.at(1, 0).text_view(), std::string_view{"x"});
}

VT_TEST(cockpit_apps_group_keeps_summed_cpu_when_new_sibling_lacks_rate) {
  Snapshot s = fake_snapshot();
  auto all = (*s.processes)->all;
  for (int i = 0; i < 7; ++i) {
    ProcessSample p;
    p.pid = Pid{9000 + i};
    p.ppid = 8999;
    p.name = "cc1plus";
    p.user = "user";
    p.state_char = 'R';
    p.cpu_percent = 100.0;
    p.rss = Bytes{64ULL * 1024 * 1024};
    all.push_back(std::move(p));
  }
  ProcessSample newborn;
  newborn.pid = Pid{9007};
  newborn.ppid = 8999;
  newborn.name = "cc1plus";
  newborn.user = "user";
  newborn.state_char = 'R';
  newborn.cpu_percent = std::nullopt;  // <1 scan window old
  newborn.rss = Bytes{16ULL * 1024 * 1024};
  all.push_back(std::move(newborn));

  auto summary = std::make_shared<ProcessSummary>();
  summary->total = all.size();
  summary->all = std::move(all);
  s.processes = Metric<std::shared_ptr<const ProcessSummary>>::ok(summary, kFakeSource);

  const CockpitState state = fake_state();
  const auto rows = build_process_rows(s, state);
  VT_CHECK(!rows.empty());
  VT_CHECK_EQ(rows[0].name, std::string{"cc1plus"});
  VT_CHECK_EQ(rows[0].count, 8);
  VT_CHECK(rows[0].cpu.has_value());
  VT_CHECK(*rows[0].cpu >= 699.9);
}

VT_TEST(cockpit_core_grid_renders_100_percent_without_ellipsis) {
  Snapshot s = fake_snapshot();
  CpuSample cpu = *s.cpu;
  cpu.total_percent = 100.0;
  for (auto& core : cpu.cores) core.percent = 100.0;
  s.cpu = Metric<CpuSample>::ok(std::move(cpu), kFakeSource);

  const CockpitState state = fake_state();
  for (const int width : {120, 180}) {
    const std::string text = build_cockpit(width, 40, s, state, GlyphMode::Ascii).to_text();
    VT_CHECK(text.find("100.0%") != std::string::npos);
    VT_CHECK(text.find("100...") == std::string::npos);
  }
}

VT_TEST(cockpit_fan_zero_rpm_warns_only_when_previously_active) {
  Snapshot s = fake_snapshot();
  SensorSet set = *s.sensors;
  set.temps[0].celsius = 92.0;
  set.temps[0].hot = true;
  set.fans = {FanReading{"cpu_fan", 0, "Cooling", false}};
  s.sensors = Metric<SensorSet>::ok(set, kFakeSource);

  const CockpitState state = fake_state();
  const std::string ec_text = build_cockpit(180, 54, s, state, GlyphMode::Ascii).to_text();
  VT_CHECK(ec_text.find("0 rpm (EC)") != std::string::npos);
  VT_CHECK(ec_text.find("0 rpm (!)") == std::string::npos);

  set.fans[0].seen_nonzero = true;
  s.sensors = Metric<SensorSet>::ok(set, kFakeSource);
  const std::string stall_text = build_cockpit(180, 54, s, state, GlyphMode::Ascii).to_text();
  VT_CHECK(stall_text.find("0 rpm (!)") != std::string::npos);
}

VT_TEST(cockpit_cpu_panel_shows_hypervisor_steal_when_active) {
  Snapshot s = fake_snapshot();
  CpuSample cpu = *s.cpu;
  cpu.total_percent = 55.0;
  cpu.usr_percent = 10.0;
  cpu.sys_percent = 5.0;
  cpu.iow_percent = 0.0;
  cpu.steal_percent = 40.0;
  s.cpu = Metric<CpuSample>::ok(std::move(cpu), kFakeSource);
  const CockpitState state = fake_state();
  const std::string text = build_cockpit(180, 54, s, state, GlyphMode::Ascii).to_text();
  VT_CHECK(text.find("stl 40.0%") != std::string::npos);
  VT_CHECK(text.find("HYPERVISOR STEAL") != std::string::npos);
}

VT_TEST(cockpit_memory_shows_container_cgroup_quota_and_dropped_pids) {
  Snapshot s = fake_snapshot();
  MemSample mem = *s.mem;
  mem.cgroup_used = Bytes{1024ULL * 1024ULL * 1024ULL};
  mem.cgroup_limit = Bytes{2ULL * 1024ULL * 1024ULL * 1024ULL};
  s.mem = Metric<MemSample>::ok(std::move(mem), kFakeSource);

  auto summary = std::make_shared<ProcessSummary>(**s.processes);
  summary->dropped = 42;
  s.processes = Metric<std::shared_ptr<const ProcessSummary>>::ok(summary, kFakeSource);

  const CockpitState state = fake_state();
  const std::string text = build_cockpit(180, 54, s, state, GlyphMode::Ascii).to_text();
  VT_CHECK(text.find("Ctr 1.0/2.0G") != std::string::npos);
  VT_CHECK(text.find("+42 dropped") != std::string::npos);
}

VT_TEST(cockpit_network_shows_ipv6_when_ipv4_is_absent) {
  Snapshot s = fake_snapshot();
  NetSample net = (*s.net)[0];
  net.ipv4.clear();
  net.ipv6 = "2001:db8::42";
  s.net = Metric<std::vector<NetSample>>::ok({net}, kFakeSource);

  const CockpitState state = fake_state();
  const std::string text = build_cockpit(180, 54, s, state, GlyphMode::Ascii).to_text();
  VT_CHECK(text.find("2001:db8::42") != std::string::npos);
}

VT_TEST(cockpit_multi_disk_server_renders_all_mounts_cleanly) {
  Snapshot s = fake_snapshot();
  auto make_disk = [](std::string mnt, std::string dev, double pct, double r_mb) {
    DiskSample d;
    d.mount_point = std::move(mnt);
    d.mounts = {d.mount_point};
    d.device = std::move(dev);
    d.fstype = "ext4";
    d.total = Bytes{200ULL * 1024 * 1024 * 1024};
    d.used = Bytes{static_cast<std::uint64_t>(pct * 2.0) * 1024ULL * 1024ULL * 1024ULL};
    d.available = Bytes{d.total.v - d.used.v};
    d.use_percent = pct;
    d.read_bps = r_mb * 1024.0 * 1024.0;
    return d;
  };
  s.disks = Metric<std::vector<DiskSample>>::ok(
      {make_disk("/", "/dev/nvme0n1p2", 52.0, 12.0),
       make_disk("/home", "/dev/nvme0n1p3", 68.0, 4.0),
       make_disk("/var/log", "/dev/sda1", 21.0, 0.0),
       make_disk("/mnt/data", "/dev/sdb1", 84.0, 35.0),
       make_disk("/mnt/backup", "/dev/sdc1", 39.0, 0.0)},
      kFakeSource);

  const CockpitState state = fake_state();
  const CockpitPlan plan = plan_cockpit(180, 54, s, state);
  const auto* mem_box = find_region(plan, PanelId::Memory);
  const auto* cpu_box = find_region(plan, PanelId::Cpu);
  VT_CHECK(mem_box != nullptr && mem_box->box.h >= 8);
  VT_CHECK(cpu_box != nullptr && cpu_box->box.h >= 9);

  const std::string text = build_cockpit(180, 54, s, state, GlyphMode::Ascii).to_text();
  VT_CHECK(text.find("/mnt/data") != std::string::npos);
  VT_CHECK(text.find("/mnt/backup") != std::string::npos);
  VT_CHECK(text.find("all: : hidden") == std::string::npos);
  VT_CHECK(text.find("Used") != std::string::npos);
  VT_CHECK(text.find("Cache") != std::string::npos);
  VT_CHECK(text.find("Avail") != std::string::npos);
}

VT_TEST(cockpit_tabs_3_and_4_render_upgraded_layout_and_ipv6_ifaces) {
  Snapshot s = fake_snapshot();
  NetSample net = (*s.net)[0];
  net.ipv4.clear();
  net.ipv6 = "2001:db8::99";
  s.net = Metric<std::vector<NetSample>>::ok({net}, kFakeSource);

  CockpitState state = fake_state();
  state.workspace = 3;
  const CockpitPlan plan3 = plan_cockpit(180, 54, s, state);
  const auto* cpu3 = find_region(plan3, PanelId::Cpu);
  VT_CHECK(cpu3 != nullptr && cpu3->box.h >= 9);

  state.workspace = 4;
  state.focus = PanelId::Ports;
  state.port_lens = PortLens::Ifaces;
  const std::string text4 = build_cockpit(180, 54, s, state, GlyphMode::Ascii).to_text();
  VT_CHECK(text4.find("2001:db8::99") != std::string::npos);
  VT_CHECK(text4.find("ACTIVE DISK I/O") != std::string::npos);
}

VT_TEST(cockpit_eight_and_128_core_cpus_never_overlap_or_truncate_cores) {
  // 8-core: all c00..c07 must appear cleanly alongside the Core 0 telemetry line.
  {
    const Snapshot s = fake_snapshot(8);
    const CockpitState state = fake_state();
    const std::string text = build_cockpit(180, 54, s, state, GlyphMode::Ascii).to_text();
    for (int i = 0; i < 8; ++i) {
      VT_CHECK(text.find(std::format("c{:02d}", i)) != std::string::npos);
    }
    VT_CHECK(text.find("> Core 0") != std::string::npos);
  }
  // 128-core NUMA server: heatmap chunks NUMA nodes cleanly and numeric grid shows c127.
  {
    const Snapshot s = fake_snapshot(128);
    CockpitState state = fake_state();
    const std::string heat = build_cockpit(180, 54, s, state, GlyphMode::Ascii).to_text();
    VT_CHECK(heat.find("N0+") != std::string::npos);
    state.cpu_view = CpuView::Grid;
    state.workspace = 3;
    const std::string grid = build_cockpit(180, 54, s, state, GlyphMode::Ascii).to_text();
    VT_CHECK(grid.find("c127") != std::string::npos);
  }
}
