// Input state machine: the keymap, modal ownership, Esc precedence, order lock
// and the safe-signal confirmation. No terminal is involved.
#include <memory>
#include <string>
#include <string_view>

#include "fake_cockpit.hpp"
#include "harness.hpp"
#include "input/fsm.hpp"
#include "render/theme.hpp"

using namespace vt;
using namespace vt::test;

namespace {

struct Driver {
  Snapshot snapshot = fake_snapshot();
  CockpitState state = fake_state();
  int width = 140;
  int height = 40;

  CockpitPlan plan() const { return plan_cockpit(width, height, snapshot, state); }

  InputOutcome feed(std::string sequence) {
    std::string buffer = std::move(sequence);
    return process_cockpit_input(state, buffer, &snapshot, plan(), true);
  }

  // A lone Esc is ambiguous until the caller's timeout; this models that path.
  InputOutcome esc() {
    std::string buffer(1, '\x1b');
    process_cockpit_input(state, buffer, &snapshot, plan(), true);
    return process_cockpit_escape(state, buffer, &snapshot);
  }
};

}  // namespace

VT_TEST(fsm_workspace_keys_reset_zoom_and_focus) {
  Driver d;
  d.state.zoom = PanelId::Cpu;
  d.feed("2");
  VT_CHECK_EQ(d.state.workspace, 2);
  VT_CHECK(d.state.focus == PanelId::Processes);
  VT_CHECK(d.state.zoom == PanelId::Canvas);
  d.feed("3");
  VT_CHECK_EQ(d.state.workspace, 3);
  VT_CHECK(d.state.focus == PanelId::Cpu);
  d.feed("4");
  VT_CHECK(d.state.focus == PanelId::Disk);
  d.feed("1");
  VT_CHECK(d.state.focus == PanelId::Processes);
}

VT_TEST(fsm_tab_cycles_focus_order_and_wraps) {
  Driver d;
  d.state.focus = PanelId::Processes;
  const CockpitPlan plan = d.plan();
  d.feed("\t");
  VT_CHECK(d.state.focus == PanelId::Thermals);
  d.feed("\t");
  VT_CHECK(d.state.focus == PanelId::Cpu);
  d.feed("\x1b[Z");  // Shift+Tab
  VT_CHECK(d.state.focus == PanelId::Thermals);
}

VT_TEST(fsm_go_jump_reaches_every_panel) {
  Driver d;
  d.feed("g");
  VT_CHECK(d.state.go_pending);
  d.feed("m");
  VT_CHECK(!d.state.go_pending);
  VT_CHECK(d.state.focus == PanelId::Memory);
  VT_CHECK_EQ(d.state.workspace, 1);
  d.feed("g");
  d.feed("u");
  VT_CHECK(d.state.focus == PanelId::Gpu);
  d.feed("g");
  d.feed("x");  // unknown target cancels the jump without changing focus
  VT_CHECK(!d.state.go_pending);
  VT_CHECK(d.state.focus == PanelId::Gpu);
}

VT_TEST(fsm_filter_prompt_owns_its_keys_and_esc_clears) {
  Driver d;
  d.feed("/");
  VT_CHECK(d.state.filter_prompt);
  d.feed("CHROME");
  VT_CHECK_EQ(d.state.filter, std::string{"CHROME"});
  d.feed("2");  // typing, not a workspace switch
  VT_CHECK_EQ(d.state.filter, std::string{"CHROME2"});
  VT_CHECK_EQ(d.state.workspace, 1);
  d.feed("\x7f");
  VT_CHECK_EQ(d.state.filter, std::string{"CHROME"});
  d.feed("\r");
  VT_CHECK(!d.state.filter_prompt);
  VT_CHECK_EQ(d.state.filter, std::string{"CHROME"});  // Enter keeps the query
  d.esc();
  VT_CHECK(d.state.filter.empty());  // Esc outside the prompt clears it
}

VT_TEST(fsm_filter_prompt_esc_closes_and_clears_in_one_step) {
  Driver d;
  d.feed("/");
  d.feed("chrome");
  VT_CHECK(d.state.filter_prompt);
  VT_CHECK_EQ(d.state.filter, std::string{"chrome"});
  d.esc();
  VT_CHECK(!d.state.filter_prompt);
  VT_CHECK(d.state.filter.empty());
}

VT_TEST(fsm_palette_runs_the_selected_command) {
  Driver d;
  d.feed(":");
  VT_CHECK(d.state.palette);
  d.feed("baseline");
  d.feed("\r");
  VT_CHECK(!d.state.palette);
  VT_CHECK(d.state.baseline);
  // Ctrl-P is the same palette.
  d.feed("\x10");
  VT_CHECK(d.state.palette);
  d.esc();
  VT_CHECK(!d.state.palette);
}

VT_TEST(fsm_help_owns_j_k_and_esc) {
  Driver d;
  d.feed("?");
  VT_CHECK(d.state.help);
  d.feed("jjj");
  VT_CHECK_EQ(d.state.overlay_scroll, 3);
  d.feed("u");
  VT_CHECK_EQ(d.state.overlay_scroll, 0);
  d.feed("?");  // toggles closed
  VT_CHECK(!d.state.help);
  d.feed("?");
  d.esc();
  VT_CHECK(!d.state.help);
}

VT_TEST(fsm_signal_confirmation_requires_a_second_key) {
  Driver d;
  d.feed("x");
  VT_CHECK(d.state.confirm);
  VT_CHECK_EQ(d.state.signal_target, std::string{"alpha (PID 101)"});
  const InputOutcome out = d.feed("t");
  VT_CHECK(out.signal.has_value());
  VT_CHECK_EQ(out.signal->targets.size(), std::size_t{1});
  VT_CHECK_EQ(out.signal->targets.front().pid.v, 101);
  VT_CHECK_EQ(out.signal->targets.front().starttime, std::uint64_t{1000});
  VT_CHECK(out.signal->kind == SignalKind::Terminate);
  VT_CHECK(!d.state.confirm);
  VT_CHECK(d.state.signal_target.empty());
}

VT_TEST(fsm_signal_stop_resume_uses_the_process_state) {
  Driver d;
  d.feed("x");
  const InputOutcome stop = d.feed("s");
  VT_CHECK(stop.signal.has_value());
  VT_CHECK(stop.signal->kind == SignalKind::Stop);
  VT_CHECK_EQ(stop.signal->targets.size(), std::size_t{1});
  VT_CHECK_EQ(stop.signal->targets.front().pid.v, 101);
  // A stopped task gets SIGCONT instead.
  auto all = (*d.snapshot.processes)->all;
  for (auto& process : all) {
    if (process.pid.v == 101) process.state_char = 'T';
  }
  auto summary = std::make_shared<ProcessSummary>();
  summary->total = all.size();
  summary->all = std::move(all);
  d.snapshot.processes =
      Metric<std::shared_ptr<const ProcessSummary>>::ok(summary, kFakeSource);
  d.state.selected_pid = Pid{101};
  d.feed("x");
  VT_CHECK(d.state.confirm);
  const InputOutcome resume = d.feed("s");
  VT_CHECK(resume.signal.has_value());
  VT_CHECK(resume.signal->kind == SignalKind::Continue);
}

VT_TEST(fsm_confirmed_signal_cannot_drift_to_another_process) {
  Driver d;
  d.feed("x");
  VT_CHECK(d.state.confirm);
  VT_CHECK_EQ(d.state.signal_pid.v, 101);
  // The confirmed process disappears while the dialog is open; selection moves
  // to the first remaining row. The confirm key must not signal that new row.
  auto all = (*d.snapshot.processes)->all;
  all.erase(all.begin());  // 101 gone
  auto summary = std::make_shared<ProcessSummary>();
  summary->total = all.size();
  summary->all = std::move(all);
  d.snapshot.processes =
      Metric<std::shared_ptr<const ProcessSummary>>::ok(summary, kFakeSource);
  d.state.selected_pid = Pid{102};
  const InputOutcome out = d.feed("t");
  VT_CHECK(!out.signal.has_value());
  VT_CHECK(!d.state.confirm);
  VT_CHECK(d.state.toast.find("changed") != std::string::npos);
}

VT_TEST(fsm_recycled_pid_with_a_new_starttime_is_refused) {
  Driver d;
  d.feed("x");
  auto all = (*d.snapshot.processes)->all;
  all[0].starttime = 2000;  // same pid, different process
  auto summary = std::make_shared<ProcessSummary>();
  summary->total = all.size();
  summary->all = std::move(all);
  d.snapshot.processes =
      Metric<std::shared_ptr<const ProcessSummary>>::ok(summary, kFakeSource);
  const InputOutcome out = d.feed("t");
  VT_CHECK(!out.signal.has_value());
  VT_CHECK(!d.state.confirm);
}

VT_TEST(fsm_kernel_threads_are_not_signal_targets) {
  Driver d;
  d.state.show_kernel = true;
  d.state.selected_pid = Pid{104};  // the fake kernel thread
  d.feed("x");
  VT_CHECK(!d.state.confirm);
  VT_CHECK(d.state.toast.find("Kernel threads") != std::string::npos);
}

VT_TEST(fsm_signal_refuses_pid_one_and_two) {
  Driver d;
  auto all = (*d.snapshot.processes)->all;
  all[0].pid = Pid{1};
  auto summary = std::make_shared<ProcessSummary>();
  summary->total = all.size();
  summary->all = std::move(all);
  d.snapshot.processes =
      Metric<std::shared_ptr<const ProcessSummary>>::ok(summary, kFakeSource);
  d.state.selected_pid = Pid{1};
  d.feed("x");
  VT_CHECK(!d.state.confirm);
  VT_CHECK(d.state.toast.find("Refusing") != std::string::npos);
  VT_CHECK(d.state.signal_target.empty());
}

VT_TEST(fsm_esc_cancels_a_confirmation) {
  Driver d;
  d.feed("x");
  VT_CHECK(d.state.confirm);
  d.esc();
  VT_CHECK(!d.state.confirm);
  VT_CHECK(d.state.signal_target.empty());
}

VT_TEST(fsm_replay_and_scrub) {
  Driver d;
  d.feed("p");
  VT_CHECK(d.state.replay);
  VT_CHECK_EQ(d.state.replay_ago, 0);
  d.feed("[");
  VT_CHECK_EQ(d.state.replay_ago, 1);
  d.feed("]");
  VT_CHECK_EQ(d.state.replay_ago, 0);
  d.feed("]");
  VT_CHECK_EQ(d.state.replay_ago, 0);  // clamped at the live edge
  d.feed("p");
  VT_CHECK(!d.state.replay);
}

VT_TEST(fsm_baseline_and_theme_toggle) {
  Driver d;
  VT_CHECK(!d.state.baseline);
  d.feed("b");
  VT_CHECK(d.state.baseline);
  d.feed("b");
  VT_CHECK(!d.state.baseline);
  VT_CHECK_EQ(d.state.theme_index, 0);
  d.feed("t");
  VT_CHECK_EQ(d.state.theme_index, 1);
  for (int i = 1; i < kThemeCount; ++i) d.feed("t");
  VT_CHECK_EQ(d.state.theme_index, 0);
}

VT_TEST(fsm_sort_key_cycles_columns_and_direction) {
  Driver d;
  d.state.focus = PanelId::Processes;
  VT_CHECK(d.state.sort == SortColumn::Cpu);
  d.feed("s");
  VT_CHECK(d.state.sort == SortColumn::Memory);
  VT_CHECK(d.state.sort_descending);
  d.feed("s");
  VT_CHECK(d.state.sort == SortColumn::Pid);
  VT_CHECK(!d.state.sort_descending);  // identifiers default ascending
  d.feed("s");
  VT_CHECK(d.state.sort == SortColumn::Name);
  VT_CHECK(!d.state.sort_descending);
}

VT_TEST(fsm_navigation_locks_the_visible_order) {
  Driver d;
  VT_CHECK_EQ(d.state.selected_pid.v, 101);
  d.feed("j");
  VT_CHECK_EQ(d.state.selected_pid.v, 102);  // chrome group
  VT_CHECK(d.state.order_locked);
  VT_CHECK_EQ(d.state.locked_order.size(), std::size_t{3});
  d.esc();
  VT_CHECK(!d.state.order_locked);
  VT_CHECK(d.state.locked_order.empty());
}

VT_TEST(fsm_esc_precedence_modal_before_lock_before_zoom) {
  Driver d;
  d.state.zoom = PanelId::Processes;
  d.feed("j");  // lock
  VT_CHECK(d.state.order_locked);
  d.esc();
  VT_CHECK(!d.state.order_locked);
  VT_CHECK(d.state.zoom == PanelId::Processes);  // zoom survives the first Esc
  d.esc();
  VT_CHECK(d.state.zoom == PanelId::Canvas);
}

VT_TEST(fsm_zoom_and_drawers) {
  Driver d;
  d.state.focus = PanelId::Cpu;
  d.feed("z");
  VT_CHECK(d.state.zoom == PanelId::Cpu);
  d.feed("z");
  VT_CHECK(d.state.zoom == PanelId::Canvas);
  d.state.focus = PanelId::Processes;
  d.feed("z");
  VT_CHECK(d.state.zoom == PanelId::Processes);
  d.feed("e");
  VT_CHECK(d.state.drawer == Drawer::Explain);
  d.feed("e");
  VT_CHECK(d.state.drawer == Drawer::None);
  d.feed("i");
  VT_CHECK(d.state.drawer == Drawer::Inspect);
  d.esc();
  VT_CHECK(d.state.drawer == Drawer::None);
  VT_CHECK(d.state.zoom == PanelId::Processes);
}

VT_TEST(fsm_cpu_navigation_and_view_cycle_only_for_high_core) {
  Driver d;
  d.state.focus = PanelId::Cpu;
  d.feed("l");
  VT_CHECK_EQ(d.state.selected_core, 1);
  d.feed("h");
  VT_CHECK_EQ(d.state.selected_core, 0);
  d.feed("h");
  VT_CHECK_EQ(d.state.selected_core, 7);  // wraps
  // 8 threads: [ ] must not cycle CPU views (there are no hidden cores).
  const CpuView before = d.state.cpu_view;
  d.feed("[");
  VT_CHECK(d.state.cpu_view == before);
  // 32 threads: [ ] cycles heatmap -> table.
  d.snapshot = fake_snapshot(32);
  d.feed("]");
  VT_CHECK(d.state.cpu_view == CpuView::Grid);
}

VT_TEST(fsm_lens_cycles_only_when_workloads_are_focused) {
  Driver d;
  d.state.focus = PanelId::Processes;
  VT_CHECK(d.state.lens == Lens::Apps);
  d.feed("]");
  VT_CHECK(d.state.lens == Lens::Services);
  d.feed("]");
  VT_CHECK(d.state.lens == Lens::Containers);
  d.feed("]");
  VT_CHECK(d.state.lens == Lens::Ports);
  d.feed("[");
  VT_CHECK(d.state.lens == Lens::Containers);
  d.state.focus = PanelId::Cpu;
  d.feed("]");
  VT_CHECK(d.state.lens == Lens::Containers);
}

VT_TEST(fsm_arrows_move_the_focused_panel) {
  Driver d;
  d.state.focus = PanelId::Processes;
  d.feed("\x1b[B");
  VT_CHECK_EQ(d.state.selected_pid.v, 102);
  d.feed("\x1b[A");
  VT_CHECK_EQ(d.state.selected_pid.v, 101);
  d.feed("\x1b[F");  // End
  VT_CHECK_EQ(d.state.selected_pid.v, 105);
  d.feed("\x1b[H");  // Home
  VT_CHECK_EQ(d.state.selected_pid.v, 101);
}

VT_TEST(fsm_mouse_selects_rows_and_sorts_from_the_header) {
  Driver d;
  const CockpitPlan plan = d.plan();
  const PanelRegion* processes = nullptr;
  for (const auto& region : plan.regions) {
    if (region.panel == PanelId::Processes) processes = &region;
  }
  VT_CHECK(processes != nullptr);
  const int x = processes->box.x + 3;
  // Click the second data row: chrome (102).
  std::string click = "\x1b[<0;" + std::to_string(x + 1) + ";" +
                      std::to_string(processes->box.y + 3 + 1) + "M";
  d.feed(click);
  VT_CHECK_EQ(d.state.selected_pid.v, 102);

  // Click the MEM header: it must select Memory descending.
  const int area_width = processes->box.w - 4;
  const int name_width = std::max(8, area_width - 52);
  const int state_start = 9 + name_width + 2;
  const int mem_start = state_start + 3 + 8;
  std::string header = "\x1b[<0;" + std::to_string(processes->box.x + 2 + mem_start + 1) +
                       ";" + std::to_string(processes->box.y + 1 + 1) + "M";
  d.feed(header);
  VT_CHECK(d.state.sort == SortColumn::Memory);
  VT_CHECK(d.state.sort_descending);
  VT_CHECK(!d.state.order_locked);  // a deliberate sort releases the lock
}

VT_TEST(fsm_mouse_wheel_moves_selection) {
  Driver d;
  const CockpitPlan plan = d.plan();
  const PanelRegion* processes = nullptr;
  for (const auto& region : plan.regions) {
    if (region.panel == PanelId::Processes) processes = &region;
  }
  VT_CHECK(processes != nullptr);
  std::string wheel = "\x1b[<65;" + std::to_string(processes->box.x + 3) + ";" +
                      std::to_string(processes->box.y + 5) + "M";
  d.feed(wheel);
  VT_CHECK_EQ(d.state.selected_pid.v, 105);  // +3 rows, clamped at the end
}

VT_TEST(fsm_quit_keys) {
  Driver d;
  VT_CHECK(d.feed("q").quit);
  Driver c;
  VT_CHECK(c.feed("\x03").quit);  // Ctrl-C
}

VT_TEST(fsm_focus_culprit_selects_the_diagnosed_pid) {
  Driver d;
  PressureReading pressure;
  pressure.cpu_some_avg10 = 0.0;
  pressure.memory_full_avg10 = 60.0;
  pressure.io_full_avg10 = 0.0;
  d.snapshot.pressure = Metric<PressureReading>::ok(pressure, kFakeSource);
  d.feed("2");
  d.feed("f");
  VT_CHECK_EQ(d.state.workspace, 1);
  VT_CHECK(d.state.focus == PanelId::Processes);
  VT_CHECK_EQ(d.state.selected_pid.v, 102);  // largest RSS (chrome)
  VT_CHECK(d.state.toast.find("Focused culprit") != std::string::npos);
}

VT_TEST(fsm_focus_culprit_resolves_collapsed_group_leader_on_tie) {
  Driver d;
  auto all = (*d.snapshot.processes)->all;
  ProcessSample w1;
  w1.pid = Pid{5001};
  w1.name = "cc1plus";
  w1.user = "user";
  w1.state_char = 'R';
  w1.cpu_percent = 99.0;
  w1.rss = Bytes{32ULL * 1024 * 1024};
  ProcessSample w2 = w1;
  w2.pid = Pid{5002};
  w2.rss = Bytes{128ULL * 1024 * 1024};  // larger RSS becomes group leader
  all.push_back(w1);
  all.push_back(w2);
  auto summary = std::make_shared<ProcessSummary>();
  summary->total = all.size();
  summary->all = std::move(all);
  d.snapshot.processes = Metric<std::shared_ptr<const ProcessSummary>>::ok(summary, kFakeSource);

  CpuSample cpu = *d.snapshot.cpu;
  cpu.total_percent = 99.0;
  d.snapshot.cpu = Metric<CpuSample>::ok(std::move(cpu), kFakeSource);
  SensorSet sensors = *d.snapshot.sensors;
  sensors.temps[0].celsius = 95.0;
  sensors.temps[0].crit_celsius = 100.0;
  sensors.temps[0].hot = true;
  d.snapshot.sensors = Metric<SensorSet>::ok(std::move(sensors), kFakeSource);

  d.feed("f");
  VT_CHECK(d.state.lens == Lens::Apps);
  VT_CHECK_EQ(d.state.selected_pid.v, 5002);
}

VT_TEST(fsm_incomplete_escape_is_left_for_the_timeout) {
  Driver d;
  d.feed("/");
  std::string lone(1, '\x1b');
  const InputOutcome out =
      process_cockpit_input(d.state, lone, &d.snapshot, d.plan(), true);
  VT_CHECK(!out.redraw);
  VT_CHECK_EQ(lone.size(), std::size_t{1});  // not consumed as an Escape yet
  const InputOutcome flushed = process_cockpit_escape(d.state, lone, &d.snapshot);
  VT_CHECK(flushed.redraw);
  VT_CHECK(!d.state.filter_prompt);
  VT_CHECK(lone.empty());
}

VT_TEST(fsm_core_selection_uses_kernel_indexes_not_array_positions) {
  Driver d;
  CpuSample cpu = *d.snapshot.cpu;
  cpu.cores.resize(3);
  cpu.cores[0].index = 0;
  cpu.cores[1].index = 2;
  cpu.cores[2].index = 3;
  d.snapshot.cpu = Metric<CpuSample>::ok(std::move(cpu), kFakeSource);
  d.state.focus = PanelId::Cpu;
  d.state.selected_core = 0;
  d.feed("l");
  VT_CHECK_EQ(d.state.selected_core, 2);  // kernel index 2, not position 1
  d.feed("l");
  VT_CHECK_EQ(d.state.selected_core, 3);
  d.feed("l");
  VT_CHECK_EQ(d.state.selected_core, 0);  // wraps by position
  d.feed("h");
  VT_CHECK_EQ(d.state.selected_core, 3);
  d.state.selected_core = 1;  // an offline CPU
  ensure_core_selection(d.state, d.snapshot);
  VT_CHECK_EQ(d.state.selected_core, 0);
}

VT_TEST(fsm_mouse_click_uses_the_rendered_viewport) {
  Driver d;
  std::vector<ProcessSample> all;
  for (int i = 0; i < 30; ++i) {
    all.push_back(process(200 + i, "p" + std::to_string(i), 30.0 - i, 10));
  }
  auto summary = std::make_shared<ProcessSummary>();
  summary->total = all.size();
  summary->all = std::move(all);
  d.snapshot.processes =
      Metric<std::shared_ptr<const ProcessSummary>>::ok(summary, kFakeSource);
  d.state.selected_pid = Pid{229};  // last row: the list must have scrolled
  const CockpitPlan plan = d.plan();
  const PanelRegion* processes = nullptr;
  for (const auto& region : plan.regions) {
    if (region.panel == PanelId::Processes) processes = &region;
  }
  VT_CHECK(processes != nullptr);
  const auto rows = build_process_rows(d.snapshot, d.state);
  const ProcViewport view =
      process_viewport(rows, d.state.selected_pid, processes->box.h - 2);
  VT_CHECK(view.first > 0);
  const int x = processes->box.x + 3;
  const std::string click = "\x1b[<0;" + std::to_string(x + 1) + ";" +
                            std::to_string(processes->box.y + 2 + 1) + "M";
  d.feed(click);
  VT_CHECK_EQ(d.state.selected_pid.v, rows[static_cast<std::size_t>(view.first)].pid.v);
  VT_CHECK(d.state.selected_pid.v != rows.front().pid.v);
}

VT_TEST(fsm_port_navigation_stays_inside_the_filtered_panel) {
  Driver d;
  auto all = (*d.snapshot.processes)->all;
  all[0].ports = {":8080"};
  all[1].ports = {":3000"};
  auto summary = std::make_shared<ProcessSummary>();
  summary->total = all.size();
  summary->all = std::move(all);
  d.snapshot.processes =
      Metric<std::shared_ptr<const ProcessSummary>>::ok(summary, kFakeSource);
  d.state.workspace = 4;
  d.state.focus = PanelId::Ports;
  d.state.filter = "3000";
  d.state.selected_pid = Pid{101};  // filtered out
  d.feed("j");
  VT_CHECK_EQ(d.state.selected_pid.v, 102);  // chrome owns :3000
}

VT_TEST(fsm_sigkill_requires_shift_and_is_not_a_movement_key) {
  Driver d;
  d.feed("x");
  VT_CHECK(d.state.confirm);
  const InputOutcome lower = d.feed("k");  // movement/sort context, not SIGKILL
  VT_CHECK(!lower.signal.has_value());
  VT_CHECK(d.state.confirm);  // dialog stays open
  const InputOutcome upper = d.feed("K");
  VT_CHECK(upper.signal.has_value());
  VT_CHECK(upper.signal->kind == SignalKind::Kill);
}

VT_TEST(fsm_signal_refuses_a_selection_hidden_by_the_filter) {
  Driver d;
  d.state.focus = PanelId::Processes;
  d.state.filter = "chrome";
  d.state.selected_pid = Pid{101};  // alpha is filtered out
  d.feed("x");
  VT_CHECK(!d.state.confirm);
  VT_CHECK(d.state.toast.find("visible") != std::string::npos);
}

VT_TEST(fsm_palette_arrows_move_the_visible_selection) {
  Driver d;
  d.feed(":");
  d.feed("\x1b[B");
  VT_CHECK_EQ(d.state.palette_index, 1);
  d.feed("\r");
  VT_CHECK(d.state.baseline);  // second command: Toggle baseline diff
  Driver filtered;
  filtered.feed(":");
  filtered.feed("toggle");
  filtered.feed("\x1b[B");
  VT_CHECK_EQ(filtered.state.palette_index, 1);
  filtered.feed("\r");
  VT_CHECK(filtered.state.replay);  // Toggle time-travel replay
}

VT_TEST(fsm_palette_with_no_match_closes_without_running_anything) {
  Driver d;
  d.feed(":");
  d.feed("zzzz");
  d.feed("\r");
  VT_CHECK(!d.state.palette);
  VT_CHECK(!d.state.baseline);
  VT_CHECK(!d.state.replay);
}

VT_TEST(fsm_unknown_csi_is_consumed_not_a_permanent_wedge) {
  Driver d;
  d.feed("\x1b[?1006;1$y");  // late DECRPM mouse reply
  VT_CHECK(d.feed("q").quit);
}

VT_TEST(fsm_incomplete_csi_resyncs_after_the_escape_timeout) {
  Driver d;
  std::string buffer = "\x1b[";
  const InputOutcome pending =
      process_cockpit_input(d.state, buffer, &d.snapshot, d.plan(), true);
  VT_CHECK(!pending.quit);
  VT_CHECK_EQ(buffer.size(), std::size_t{2});  // waiting for a final byte
  const InputOutcome flushed = process_cockpit_escape(d.state, buffer, &d.snapshot);
  VT_CHECK(flushed.redraw);
  VT_CHECK(buffer.empty());
  VT_CHECK(d.feed("q").quit);  // the parser is usable again
}

VT_TEST(fsm_partial_mouse_sequence_does_not_wedge) {
  Driver d;
  d.feed("\x1b[<0;10;5");  // missing final byte
  d.feed("M");
  VT_CHECK(d.feed("?").redraw);
  VT_CHECK(d.state.help);
  d.esc();
  VT_CHECK(!d.state.help);
}

VT_TEST(fsm_lens_chords_and_arrows_leave_tab_alone) {
  Driver d;
  d.state.focus = PanelId::Processes;
  d.feed("\x1b[C");  // Right: next lens
  VT_CHECK(d.state.lens == Lens::Services);
  d.feed("H");  // previous lens
  VT_CHECK(d.state.lens == Lens::Apps);
  d.feed("L");  // next lens
  VT_CHECK(d.state.lens == Lens::Services);
  d.feed("\x1b[D");  // Left: previous lens
  VT_CHECK(d.state.lens == Lens::Apps);
  d.feed("\t");
  VT_CHECK(d.state.focus != PanelId::Processes);  // Tab still cycles outer panels
}

VT_TEST(fsm_apps_enter_h_l_expand_and_collapse) {
  Driver d;
  d.state.focus = PanelId::Processes;
  d.state.lens = Lens::Apps;
  d.state.selected_pid = Pid{102};  // chrome group leader
  d.feed("\r");
  VT_CHECK_EQ(d.state.expanded_apps.size(), std::size_t{1});
  VT_CHECK_EQ(d.state.expanded_apps.front(), std::string{"chrome"});
  d.feed("h");
  VT_CHECK(d.state.expanded_apps.empty());
  VT_CHECK_EQ(d.state.selected_pid.v, 102);
  d.feed("l");
  VT_CHECK_EQ(d.state.expanded_apps.size(), std::size_t{1});
  d.feed("\r");
  VT_CHECK(d.state.expanded_apps.empty());
}

VT_TEST(fsm_port_rows_are_keyed_by_pid_and_port) {
  Driver d;
  d.snapshot.ports = Metric<std::vector<PortSample>>::ok(
      {port_sample(3000, Pid{102}, 1000, "chrome", "tester"),
       port_sample(8080, Pid{101}, 1000, "alpha", "tester"),
       port_sample(8081, Pid{101}, 1000, "alpha", "tester")},
      kFakeSource);
  d.state.focus = PanelId::Processes;
  d.state.lens = Lens::Ports;
  d.state.selected_pid = Pid{101};
  d.state.selected_port = 8080;
  d.feed("j");
  VT_CHECK_EQ(d.state.selected_pid.v, 101);
  VT_CHECK_EQ(d.state.selected_port, 8081);
  // Rows are port-sorted, so :3000 (chrome) is above alpha's :8080/:8081.
  d.feed("k");
  VT_CHECK_EQ(d.state.selected_pid.v, 101);
  VT_CHECK_EQ(d.state.selected_port, 8080);
  d.feed("k");
  VT_CHECK_EQ(d.state.selected_pid.v, 102);
  VT_CHECK_EQ(d.state.selected_port, 3000);
}

VT_TEST(fsm_port_selection_prefers_an_actionable_owner) {
  Driver d;
  d.snapshot.ports = Metric<std::vector<PortSample>>::ok(
      {port_sample(3306, Pid{}, 0, "root (perm)", "root", false, false),
       port_sample(8080, Pid{101}, 1000, "alpha", "tester")},
      kFakeSource);
  d.state.workspace = 4;
  d.state.focus = PanelId::Ports;
  d.state.port_lens = PortLens::Dev;
  d.state.selected_pid = Pid{};
  d.state.selected_port = 0;
  ensure_selection(d.state, d.snapshot);
  VT_CHECK_EQ(d.state.selected_pid.v, 101);
  VT_CHECK_EQ(d.state.selected_port, std::uint16_t{8080});
}

VT_TEST(fsm_ports_workspace_cycles_lenses_and_reveals_hidden) {
  Driver d;
  d.state.workspace = 4;
  d.state.focus = PanelId::Ports;
  d.state.port_lens = PortLens::Dev;
  d.feed("]");
  VT_CHECK(d.state.port_lens == PortLens::Exposed);
  d.feed("]");
  VT_CHECK(d.state.port_lens == PortLens::All);
  d.feed("]");
  VT_CHECK(d.state.port_lens == PortLens::Conns);
  d.feed("]");
  VT_CHECK(d.state.port_lens == PortLens::Ifaces);
  d.feed("]");
  VT_CHECK(d.state.port_lens == PortLens::Dev);
  d.feed("L");
  VT_CHECK(d.state.port_lens == PortLens::Exposed);
  d.feed("H");
  VT_CHECK(d.state.port_lens == PortLens::Dev);
  d.feed("\x1b[C");
  VT_CHECK(d.state.port_lens == PortLens::Exposed);
  d.feed("\x1b[D");
  VT_CHECK(d.state.port_lens == PortLens::Dev);
  VT_CHECK(!d.state.show_hidden);
  d.feed("a");
  VT_CHECK(d.state.show_hidden);
  d.feed("a");
  VT_CHECK(!d.state.show_hidden);
  // Interface rows are not processes: neither inspect nor Smart Free may
  // resolve a stale port/process behind them.
  d.state.port_lens = PortLens::Ifaces;
  d.feed("x");
  VT_CHECK(!d.state.confirm);
  VT_CHECK(d.state.toast.find("not signal targets") != std::string::npos);
  d.feed("i");
  VT_CHECK(d.state.drawer == Drawer::None);
  VT_CHECK(d.state.toast.find("Interface inspect") != std::string::npos);
}

VT_TEST(fsm_smart_free_captures_the_port_and_managed_commands) {
  Driver d;
  PortSample sample = port_sample(3000, Pid{101}, 1000, "node", "tester");
  sample.app = "node";
  sample.cwd = "~/proj/web";
  sample.parent = "\u2190 npm run dev";
  sample.system_service = true;
  sample.stop_command = "sudo systemctl stop web.service";
  d.snapshot.ports = Metric<std::vector<PortSample>>::ok({sample}, kFakeSource);
  d.state.workspace = 2;
  d.state.focus = PanelId::Processes;
  d.state.lens = Lens::Ports;
  d.state.selected_pid = Pid{101};
  d.state.selected_port = 3000;

  d.feed("x");
  VT_CHECK(d.state.confirm);
  VT_CHECK(d.state.signal_free_port);
  VT_CHECK_EQ(d.state.signal_port, std::uint16_t{3000});
  VT_CHECK(d.state.signal_managed);
  const InputOutcome copy = d.feed("y");
  VT_CHECK_EQ(copy.copy_text, std::string{"sudo systemctl stop web.service"});
  VT_CHECK(!d.state.confirm);

  // The confirmation must deliver the socket that was open when x was pressed,
  // even if selection state has moved on before the second key.
  d.feed("x");
  d.state.selected_port = 9999;
  const InputOutcome managed_t = d.feed("t");
  VT_CHECK(!managed_t.signal.has_value());
  VT_CHECK(d.state.confirm);
  VT_CHECK(d.state.toast.find("Managed service") != std::string::npos);
  const InputOutcome override_req = d.feed("o");
  VT_CHECK(override_req.signal.has_value());
  VT_CHECK_EQ(override_req.signal->free_port, std::uint16_t{3000});
  VT_CHECK(!override_req.signal->tree);

  sample.system_service = false;
  sample.container_managed = false;
  sample.stop_command.clear();
  d.snapshot.ports = Metric<std::vector<PortSample>>::ok({sample}, kFakeSource);
  d.state.selected_port = 3000;
  d.feed("x");
  VT_CHECK(d.state.confirm);
  const InputOutcome free_tree = d.feed("t");
  VT_CHECK(free_tree.signal.has_value());
  VT_CHECK_EQ(free_tree.signal->free_port, std::uint16_t{3000});
  VT_CHECK(free_tree.signal->tree);
  VT_CHECK(!free_tree.signal->free_udp);
  VT_CHECK_EQ(free_tree.signal->targets.size(), std::size_t{1});
}

VT_TEST(fsm_smart_free_walks_to_the_watcher_but_counts_owner_children) {
  Driver d;
  auto all = (*d.snapshot.processes)->all;
  all.push_back(process(100, "npm", 0.0, 50, 'S'));
  all.push_back(process(200, "node", 2.0, 40, 'S'));
  all.back().ppid = 100;
  all.push_back(process(201, "worker", 0.0, 5, 'S'));
  all.back().ppid = 200;
  all.push_back(process(202, "other-server", 0.0, 5, 'S'));
  all.back().ppid = 100;
  auto summary = std::make_shared<ProcessSummary>();
  summary->total = all.size();
  summary->all = std::move(all);
  d.snapshot.processes =
      Metric<std::shared_ptr<const ProcessSummary>>::ok(summary, kFakeSource);
  PortSample sample = port_sample(3000, Pid{200}, 1000, "node", "tester");
  sample.app = "node";
  sample.parent = "\u2190 npm run dev";
  d.snapshot.ports = Metric<std::vector<PortSample>>::ok({sample}, kFakeSource);
  d.state.workspace = 2;
  d.state.focus = PanelId::Processes;
  d.state.lens = Lens::Ports;
  d.state.selected_pid = Pid{200};
  d.state.selected_port = 3000;

  d.feed("x");
  VT_CHECK(d.state.confirm);
  VT_CHECK_EQ(d.state.signal_children, 1);
  // The tree includes the watcher (npm), the owner, its child, and the
  // watcher's other child; child_count still reports only the owner's child.
  VT_CHECK_EQ(d.state.signal_tree.size(), std::size_t{4});
  const InputOutcome request = d.feed("t");
  VT_CHECK(request.signal.has_value());
  VT_CHECK_EQ(request.signal->targets.size(), std::size_t{4});
}

VT_TEST(fsm_replay_arrows_scrub_by_sample) {
  Driver d;
  d.feed("p");
  VT_CHECK(d.state.replay);
  d.feed("\x1b[C");
  VT_CHECK_EQ(d.state.replay_ago, 1);
  d.feed("\x1b[D");
  VT_CHECK_EQ(d.state.replay_ago, 0);
}

VT_TEST(fsm_gpu_panel_navigates_and_signals_gpu_process) {
  Driver d;
  GpuProcessSample g1;
  g1.pid = Pid{101};
  g1.name = "alpha";
  GpuProcessSample g2;
  g2.pid = Pid{102};
  g2.name = "chrome";
  d.snapshot.gpu_processes =
      Metric<std::vector<GpuProcessSample>>::ok({g1, g2}, kFakeSource);
  d.state.workspace = 3;
  d.state.focus = PanelId::Gpu;
  d.feed("j");
  VT_CHECK_EQ(d.state.selected_gpu_pid.v, 101);
  d.feed("j");
  VT_CHECK_EQ(d.state.selected_gpu_pid.v, 102);
  d.feed("x");
  VT_CHECK(d.state.confirm);
  VT_CHECK_EQ(d.state.signal_pid.v, 102);
}

VT_TEST(fsm_disk_panel_signals_selected_io_process) {
  Driver d;
  auto all = (*d.snapshot.processes)->all;
  all[0].io_read_bps = 4096.0;
  auto summary = std::make_shared<ProcessSummary>();
  summary->total = all.size();
  summary->all = std::move(all);
  d.snapshot.processes =
      Metric<std::shared_ptr<const ProcessSummary>>::ok(summary, kFakeSource);
  d.state.workspace = 4;
  d.state.focus = PanelId::Disk;
  d.feed("j");
  VT_CHECK_EQ(d.state.selected_io_pid.v, 101);
  d.feed("x");
  VT_CHECK(d.state.confirm);
  VT_CHECK_EQ(d.state.signal_pid.v, 101);
}

VT_TEST(fsm_workspace_switch_preserves_selected_proc_pid) {
  Driver d;
  d.state.workspace = 2;
  d.state.focus = PanelId::Processes;
  d.state.selected_pid = Pid{102};
  d.feed("4");
  VT_CHECK_EQ(d.state.workspace, 4);
  d.state.selected_pid = Pid{999};
  d.feed("2");
  VT_CHECK_EQ(d.state.workspace, 2);
  VT_CHECK_EQ(d.state.selected_pid.v, 102);
}

VT_TEST(fsm_ensure_selection_reanchors_hidden_app_child) {
  Driver d;
  auto all = (*d.snapshot.processes)->all;
  ProcessSample child = all[1];
  child.pid = Pid{202};
  child.name = all[0].name;  // same app group as all[0] (higher CPU leader)
  child.cpu_percent = 1.0;
  all.push_back(child);
  auto summary = std::make_shared<ProcessSummary>();
  summary->total = all.size();
  summary->all = std::move(all);
  d.snapshot.processes =
      Metric<std::shared_ptr<const ProcessSummary>>::ok(summary, kFakeSource);
  d.state.workspace = 2;
  d.state.focus = PanelId::Processes;
  d.state.lens = Lens::Apps;
  d.state.selected_pid = Pid{202};
  ensure_selection(d.state, d.snapshot);
  VT_CHECK(d.state.selected_pid.v != 202);
  d.feed("x");
  VT_CHECK(d.state.confirm);
}
