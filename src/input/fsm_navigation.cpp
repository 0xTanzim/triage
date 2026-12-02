#include "input/fsm.hpp"
#include "input/fsm_internal.hpp"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <format>
#include <optional>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "core/diagnostics.hpp"
#include "terminal/escapes.hpp"

namespace vt::fsm_internal {
void freeze_order(CockpitState& state, const Snapshot* shown) {
  if (state.order_locked || shown == nullptr) return;
  state.order_locked = true;
  for (const auto& row : build_process_rows(*shown, state)) {
    state.locked_order.push_back(row.pid);
  }
}

void unlock_order(CockpitState& state) {
  state.order_locked = false;
  state.locked_order.clear();
}

void set_toast(CockpitState& state, std::string text) { state.toast = std::move(text); }

void move_workspace(CockpitState& state, int workspace) {
  const int next = std::clamp(workspace, 1, 4);
  if (state.workspace != 4 && next == 4 && state.lens != Lens::Ports &&
      state.selected_pid.v > 0) {
    state.saved_proc_pid = state.selected_pid;
  } else if (state.workspace == 4 && next != 4 && state.lens != Lens::Ports &&
             state.saved_proc_pid.v > 0) {
    state.selected_pid = state.saved_proc_pid;
    state.selected_port = 0;
    state.selected_udp = false;
  }
  state.workspace = next;
  state.zoom = PanelId::Canvas;
  state.drawer = Drawer::None;
  switch (state.workspace) {
    case 2: state.focus = PanelId::Processes; break;
    case 3: state.focus = PanelId::Cpu; break;
    case 4: state.focus = PanelId::Disk; break;
    default: state.focus = PanelId::Processes; break;
  }
}

void move_focus(CockpitState& state, const CockpitPlan& plan, int direction) {
  const auto order = focus_order(plan);
  if (order.empty()) return;
  int index = -1;
  for (int i = 0; i < static_cast<int>(order.size()); ++i) {
    if (order[static_cast<std::size_t>(i)] == state.focus) {
      index = i;
      break;
    }
  }
  const int n = static_cast<int>(order.size());
  const int next = index < 0 ? 0 : ((index + direction) % n + n) % n;
  state.focus = order[static_cast<std::size_t>(next)];
  if (state.zoom != PanelId::Canvas) state.zoom = state.focus;
}

static void cycle_lens(CockpitState& state, int direction) {
  const int count = 5;
  int value = static_cast<int>(state.lens);
  value = ((value + direction) % count + count) % count;
  state.lens = static_cast<Lens>(value);
}

// The first port a user can actually act on. Root/permission sockets are kept
// in the table for honesty but cannot be freed by this process, so parking the
// cursor on one would hide the `[x] free` affordance behind a refusal.
const ProcRow* default_port_row(const std::vector<ProcRow>& rows) {
  for (const auto& row : rows) {
    if (row.pid.v > 0) return &row;
  }
  return rows.empty() ? nullptr : &rows.front();
}

// Switching lens changes what a "row" is, so the old PID/port is usually not
// valid. Pick the first actionable row of the new lens immediately; waiting for
// the next sampler tick would leave the footer and modal pointing at nothing.
void switch_lens(CockpitState& state, const Snapshot* shown, int direction) {
  const Lens prev = state.lens;
  if (prev != Lens::Ports && state.selected_pid.v > 0) {
    state.saved_proc_pid = state.selected_pid;
  }
  cycle_lens(state, direction);
  unlock_order(state);
  state.selected_port = 0;
  state.selected_udp = false;
  if (shown == nullptr) return;
  if (state.lens == Lens::Ports) {
    const auto rows = build_port_rows(*shown, state);
    if (const ProcRow* row = default_port_row(rows); row != nullptr) {
      state.selected_pid = row->pid;
      state.selected_port = row->port_number;
      state.selected_udp = row->udp;
    }
  } else {
    const auto rows = build_process_rows(*shown, state);
    if (prev == Lens::Ports && state.saved_proc_pid.v > 0) {
      const auto found = std::find_if(rows.begin(), rows.end(), [&state](const ProcRow& r) {
        return r.pid.v == state.saved_proc_pid.v;
      });
      if (found != rows.end()) {
        state.selected_pid = found->pid;
        return;
      }
    }
    if (!rows.empty()) state.selected_pid = rows.front().pid;
  }
}

void cycle_port_lens(CockpitState& state, const Snapshot* shown, int direction) {
  const int count = 5;
  int value = static_cast<int>(state.port_lens);
  value = ((value + direction) % count + count) % count;
  state.port_lens = static_cast<PortLens>(value);
  state.selected_iface = 0;
  // The drawer documents a socket or process; after a lens change it would
  // describe a row that is no longer on screen.
  if (state.drawer == Drawer::Inspect) state.drawer = Drawer::None;
  if (shown == nullptr) return;
  if (state.port_lens == PortLens::Ifaces) return;
  const auto rows = build_port_rows(*shown, state);
  if (const ProcRow* row = default_port_row(rows); row != nullptr) {
    state.selected_pid = row->pid;
    state.selected_port = row->port_number;
    state.selected_udp = row->udp;
  }
}

void cycle_cpu_view(CockpitState& state, int direction) {
  const int count = 3;
  int value = static_cast<int>(state.cpu_view);
  value = ((value + direction) % count + count) % count;
  state.cpu_view = static_cast<CpuView>(value);
}

void cycle_theme(CockpitState& state) {
  state.theme_index = (state.theme_index + 1) % kThemeCount;
  set_toast(state, std::format("Theme: {}", theme_at_index(state.theme_index).name));
}

void toggle_replay(CockpitState& state) {
  state.replay = !state.replay;
  state.replay_ago = 0;
  set_toast(state, state.replay ? "Time-travel replay: [ / ] scrub, p live"
                                : "Live sampling resumed");
}

bool row_selected(const ProcRow& row, const CockpitState& state, bool port_rows) {
  if (row.pid.v != state.selected_pid.v) return false;
  if (!port_rows) return true;
  return row.port_number == state.selected_port && row.udp == state.selected_udp;
}

void select_row(CockpitState& state, const ProcRow& row, bool port_rows) {
  state.selected_pid = row.pid;
  state.selected_port = port_rows ? row.port_number : 0;
  state.selected_udp = port_rows ? row.udp : false;
}

void move_process_selection(CockpitState& state, const Snapshot* shown, int delta) {
  if (shown == nullptr) return;
  const bool port_rows = state.lens == Lens::Ports;
  const auto rows = port_rows ? build_port_rows(*shown, state) : build_process_rows(*shown, state);
  if (rows.empty()) return;
  if (!port_rows) freeze_order(state, shown);
  int index = -1;
  for (int i = 0; i < static_cast<int>(rows.size()); ++i) {
    if (row_selected(rows[static_cast<std::size_t>(i)], state, port_rows)) {
      index = i;
      break;
    }
  }
  if (index < 0) {
    select_row(state, rows.front(), port_rows);
    return;
  }
  index = std::clamp(index + delta, 0, static_cast<int>(rows.size()) - 1);
  select_row(state, rows[static_cast<std::size_t>(index)], port_rows);
}

void move_port_selection(CockpitState& state, const Snapshot* shown, int delta) {
  if (shown == nullptr) return;
  const auto rows = build_port_rows(*shown, state);
  if (rows.empty()) return;
  int index = -1;
  for (int i = 0; i < static_cast<int>(rows.size()); ++i) {
    if (row_selected(rows[static_cast<std::size_t>(i)], state, true)) {
      index = i;
      break;
    }
  }
  if (index < 0) {
    select_row(state, rows.front(), true);
    return;
  }
  index = std::clamp(index + delta, 0, static_cast<int>(rows.size()) - 1);
  select_row(state, rows[static_cast<std::size_t>(index)], true);
}

// Apps lens: the parent row expands into the group's child PIDs. `mode` is
// +1 expand, -1 collapse, 0 toggle. Selecting a child and collapsing returns
// the cursor to the group row rather than leaving it on a vanished row.
void toggle_app_expansion(CockpitState& state, const Snapshot* shown, int mode) {
  if (shown == nullptr || state.lens != Lens::Apps) return;
  const auto rows = build_process_rows(*shown, state);
  const ProcRow* selected = nullptr;
  for (const auto& row : rows) {
    if (row.pid.v != state.selected_pid.v) continue;
    if (!row.child) {
      selected = &row;
      break;
    }
    if (selected == nullptr) selected = &row;
  }
  if (selected == nullptr) return;
  const std::string group_name = selected->name;
  auto found = std::find(state.expanded_apps.begin(), state.expanded_apps.end(), group_name);
  const bool expanded = found != state.expanded_apps.end();
  const bool collapse = mode < 0 || (mode == 0 && (expanded || selected->child));
  if (collapse) {
    if (expanded) state.expanded_apps.erase(found);
    for (const auto& row : rows) {
      if (!row.child && row.name == group_name) {
        state.selected_pid = row.pid;
        break;
      }
    }
    return;
  }
  if (!selected->has_children || expanded) return;
  state.expanded_apps.push_back(group_name);
}

int core_position(const CpuSample& cpu, int index) {
  for (int i = 0; i < static_cast<int>(cpu.cores.size()); ++i) {
    if (cpu.cores[static_cast<std::size_t>(i)].index == index) return i;
  }
  return -1;
}

void move_core_selection(CockpitState& state, const Snapshot* shown, int delta) {
  if (shown == nullptr || !shown->cpu.available()) return;
  const int n = static_cast<int>(shown->cpu->cores.size());
  if (n <= 0) return;
  int position = core_position(*shown->cpu, state.selected_core);
  if (position < 0) position = 0;
  position = ((position + delta) % n + n) % n;
  state.selected_core = shown->cpu->cores[static_cast<std::size_t>(position)].index;
}


void move_disk_io_selection(CockpitState& state, const Snapshot* shown, int delta) {
  if (shown == nullptr) return;
  const auto culprits = build_io_culprits(*shown, state);
  if (culprits.empty()) return;
  int index = -1;
  for (int i = 0; i < static_cast<int>(culprits.size()); ++i) {
    if (culprits[static_cast<std::size_t>(i)]->pid.v == state.selected_io_pid.v) {
      index = i;
      break;
    }
  }
  if (index < 0) {
    state.selected_io_pid = culprits.front()->pid;
    return;
  }
  index = std::clamp(index + delta, 0, static_cast<int>(culprits.size()) - 1);
  state.selected_io_pid = culprits[static_cast<std::size_t>(index)]->pid;
}

void move_iface_selection(CockpitState& state, const Snapshot* shown, int delta) {
  if (shown == nullptr) return;
  const auto visible = visible_interfaces(*shown, state);
  if (visible.empty()) return;
  const int last = static_cast<int>(visible.size()) - 1;
  state.selected_iface = std::clamp(state.selected_iface + delta, 0, last);
}

static void move_gpu_selection(CockpitState& state, const Snapshot* shown, int delta) {
  if (shown == nullptr || !shown->gpu_processes.available() || shown->gpu_processes->empty()) {
    return;
  }
  const auto& procs = *shown->gpu_processes;
  int index = -1;
  for (int i = 0; i < static_cast<int>(procs.size()); ++i) {
    if (procs[static_cast<std::size_t>(i)].pid.v == state.selected_gpu_pid.v) {
      index = i;
      break;
    }
  }
  if (index < 0) {
    state.selected_gpu_pid = procs.front().pid;
    return;
  }
  index = std::clamp(index + delta, 0, static_cast<int>(procs.size()) - 1);
  state.selected_gpu_pid = procs[static_cast<std::size_t>(index)].pid;
}

void move_vertical(CockpitState& state, const Snapshot* shown, int delta, int page) {
  switch (state.focus) {
    case PanelId::Cpu:
      move_core_selection(state, shown, delta * page);
      break;
    case PanelId::Gpu:
      move_gpu_selection(state, shown, delta * page);
      break;
    case PanelId::Thermals:
      state.selected_sensor = std::max(0, state.selected_sensor + delta * page);
      break;
    case PanelId::Processes:
      move_process_selection(state, shown, delta * page);
      break;
    case PanelId::Ports:
      if (state.port_lens == PortLens::Ifaces) {
        move_iface_selection(state, shown, delta * page);
      } else {
        move_port_selection(state, shown, delta * page);
      }
      break;
    case PanelId::Disk:
      move_disk_io_selection(state, shown, delta * page);
      break;
    default:
      break;
  }
}

void choose_sort(CockpitState& state, SortColumn column) {
  if (state.sort == column) {
    state.sort_descending = !state.sort_descending;
  } else {
    state.sort = column;
    state.sort_descending = !(column == SortColumn::Pid || column == SortColumn::Name ||
                              column == SortColumn::State);
  }
  // A deliberate sort replaces the frozen order: the user asked the rows to
  // move. Navigation then locks a new order.
  unlock_order(state);
}
}  // namespace vt::fsm_internal
