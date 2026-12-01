#include "input/fsm.hpp"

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

namespace vt {
namespace {

constexpr int kPageRows = 10;

std::optional<int> read_int(std::string_view text, std::size_t& pos) {
  const char* first = text.data() + pos;
  const char* last = text.data() + text.size();
  int value = 0;
  const auto result = std::from_chars(first, last, value);
  if (result.ec != std::errc{}) return std::nullopt;
  pos = static_cast<std::size_t>(result.ptr - text.data());
  return value;
}

bool starts_with(std::string_view buffer, std::size_t at, std::string_view prefix) {
  return buffer.substr(at, prefix.size()) == prefix;
}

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
  state.workspace = std::clamp(workspace, 1, 4);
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

void cycle_lens(CockpitState& state, int direction) {
  const int count = 4;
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
    if (!rows.empty()) state.selected_pid = rows.front().pid;
  }
}

void cycle_port_lens(CockpitState& state, const Snapshot* shown, int direction) {
  const int count = 4;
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

void move_vertical(CockpitState& state, const Snapshot* shown, int delta, int page) {
  switch (state.focus) {
    case PanelId::Cpu:
      move_core_selection(state, shown, delta * page);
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

bool critical_process_name(std::string_view name) {
  std::string lowered(name);
  std::transform(lowered.begin(), lowered.end(), lowered.begin(),
                 [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  static constexpr std::string_view kCritical[] = {
      "systemd", "init", "gnome-shell", "xorg", "xwayland",  "plasmashell",
      "weston",  "sway", "hyprland",   "kwin", "kwin_wayland", "kwin_x11",
      "xfce4-session", "mate-session", "lxsession", "dbus-daemon"};
  for (const auto candidate : kCritical) {
    if (lowered == candidate) return true;
  }
  return false;
}

const PortSample* selected_port_sample(const Snapshot& snapshot, const CockpitState& state) {
  if (!snapshot.ports.available()) return nullptr;
  for (const auto& port : *snapshot.ports) {
    if (port.pid.v == state.selected_pid.v && port.port == state.selected_port &&
        port.udp == state.selected_udp) {
      return &port;
    }
  }
  return nullptr;
}

// Smart Free target set: the owner plus every descendant, and the nearest
// runner/watcher ancestor so the operation removes the thing that respawns it.
std::vector<ProcTarget> build_tree_targets(const Snapshot& snapshot, Pid owner_pid,
                                           std::uint64_t owner_starttime, int& child_count) {
  child_count = 0;
  if (!snapshot.processes.available()) return {};
  const ProcessSummary& processes = **snapshot.processes;
  std::unordered_map<int, const ProcessSample*> by_pid;
  std::unordered_map<int, std::vector<const ProcessSample*>> children;
  for (const auto& process : processes.all) {
    by_pid.emplace(process.pid.v, &process);
    if (process.ppid > 0) children[process.ppid].push_back(&process);
  }
  const auto owner_it = by_pid.find(owner_pid.v);
  if (owner_it == by_pid.end() || owner_it->second->starttime != owner_starttime) return {};
  static constexpr std::string_view kWatchers[] = {
      "npm", "pnpm", "yarn", "bun", "nodemon", "tsx", "vite", "cargo-watch",
      "watchexec", "air", "make", "ninja"};
  static constexpr std::string_view kStops[] = {
      "bash", "zsh", "fish", "sh", "tmux", "screen", "sshd", "systemd",
      "init", "login", "gnome-terminal", "ptyxis", "kgx"};
  const auto one_of = [](std::string_view name, const auto& list) {
    for (const auto candidate : list) {
      if (name == candidate) return true;
    }
    return false;
  };
  int root = owner_pid.v;
  int cursor = owner_pid.v;
  for (int level = 0; level < 3; ++level) {
    const auto current = by_pid.find(cursor);
    if (current == by_pid.end()) break;
    const int parent = current->second->ppid;
    if (parent <= 2) break;
    const auto parent_it = by_pid.find(parent);
    if (parent_it == by_pid.end()) break;
    const auto& ancestor = *parent_it->second;
    if (one_of(ancestor.name, kStops)) break;
    if (one_of(ancestor.name, kWatchers)) {
      root = parent;
      break;
    }
    cursor = parent;
  }
  std::vector<ProcTarget> targets;
  std::unordered_set<int> seen;
  std::vector<int> stack{root};
  while (!stack.empty()) {
    const int pid = stack.back();
    stack.pop_back();
    if (!seen.insert(pid).second) continue;
    const auto found = by_pid.find(pid);
    if (found == by_pid.end()) continue;
    const auto& process = *found->second;
    if (process.kernel_thread || process.pid.v <= 2) continue;
    targets.push_back(ProcTarget{process.pid, process.starttime, process.name});
    const auto children_it = children.find(pid);
    if (children_it == children.end()) continue;
    for (const auto* child : children_it->second) stack.push_back(child->pid.v);
  }
  // The dialog says "owner (+N children)", so N counts every descendant of the
  // owner. A watcher ancestor and its other children are in the signal set but
  // are not the owner's children and must not inflate the number shown.
  child_count = 0;
  std::unordered_set<int> counted;
  std::vector<int> count_stack{owner_pid.v};
  while (!count_stack.empty()) {
    const int pid = count_stack.back();
    count_stack.pop_back();
    const auto found_children = children.find(pid);
    if (found_children == children.end()) continue;
    for (const auto* child : found_children->second) {
      if (!counted.insert(child->pid.v).second) continue;
      ++child_count;
      count_stack.push_back(child->pid.v);
    }
  }
  return targets;
}

void clear_signal_dialog(CockpitState& state) {
  state.confirm = false;
  state.signal_target.clear();
  state.signal_pid = Pid{};
  state.signal_starttime = 0;
  state.signal_critical = false;
  state.signal_free_port = false;
  state.signal_managed = false;
  state.signal_override_only = false;
  state.signal_tree.clear();
  state.signal_owner_pid = Pid{};
  state.signal_owner_starttime = 0;
  state.signal_owner.clear();
  state.signal_parent.clear();
  state.signal_project.clear();
  state.signal_stop_command.clear();
  state.signal_children = 0;
  state.signal_port = 0;
  state.signal_udp = false;
}

void open_signal_confirm(CockpitState& state, const Snapshot* shown) {
  if (shown == nullptr || !shown->processes.available()) return;
  if (state.focus == PanelId::Ports && state.port_lens == PortLens::Ifaces) {
    set_toast(state, "Interfaces are not signal targets; choose a port lens");
    return;
  }
  // The signal must target a row the user can actually see in the active
  // panel. A filtered-out or scrolled-away selection is not a valid target.
  const bool port_context =
      state.focus == PanelId::Ports || (state.focus == PanelId::Processes &&
                                        state.lens == Lens::Ports);
  const auto visible = port_context ? build_port_rows(*shown, state)
                                    : build_process_rows(*shown, state);
  const auto selected_row = std::find_if(
      visible.begin(), visible.end(), [&state, port_context](const ProcRow& row) {
        if (row.pid.v != state.selected_pid.v) return false;
        if (!port_context) return true;
        return row.port_number == state.selected_port && row.udp == state.selected_udp;
      });
  if (selected_row == visible.end()) {
    set_toast(state, "Select a visible process row first");
    return;
  }
  if (selected_row->container_row) {
    set_toast(state, "Container rows are not signal targets; inspect a process");
    return;
  }
  if (state.selected_pid.v <= 0) {
    set_toast(state, "This socket's owner is not readable (root/perm)");
    return;
  }
  const ProcessSample* target = nullptr;
  for (const auto& process : (*shown->processes)->all) {
    if (process.pid.v != state.selected_pid.v) continue;
    target = &process;
    break;
  }
  if (target == nullptr) {
    set_toast(state, "Selected process is no longer in the snapshot");
    return;
  }
  if (target->pid.v <= 2) {
    set_toast(state, "Refusing to signal PID 1 or 2");
    return;
  }
  if (target->kernel_thread) {
    set_toast(state, "Kernel threads are not signal targets");
    return;
  }
  clear_signal_dialog(state);
  state.confirm = true;
  state.signal_pid = target->pid;
  state.signal_starttime = target->starttime;
  state.signal_owner_pid = target->pid;
  state.signal_owner_starttime = target->starttime;
  state.signal_owner = std::format("{} (PID {})", target->name, target->pid.v);
  state.signal_critical = critical_process_name(target->name);
  if (port_context) {
    const PortSample* port = selected_port_sample(*shown, state);
    if (port == nullptr) {
      clear_signal_dialog(state);
      set_toast(state, "Port row changed; reselect it");
      return;
    }
    state.signal_free_port = true;
    state.signal_port = port->port;
    state.signal_udp = port->udp;
    state.signal_project = port->cwd;
    state.signal_parent = port->parent;
    state.signal_stop_command = port->stop_command;
    state.signal_managed = port->system_service || port->container_managed;
    state.signal_override_only = state.signal_managed;
    state.signal_critical = state.signal_critical || state.signal_managed;
    state.signal_target = std::format(
        "Free :{} \u00b7 {}", port->port,
        port->cwd.empty() ? (port->app.empty() ? target->name : port->app) : port->cwd);
    state.signal_tree =
        build_tree_targets(*shown, target->pid, target->starttime, state.signal_children);
    if (state.signal_tree.empty()) {
      state.signal_tree.push_back(
          ProcTarget{target->pid, target->starttime, target->name});
    }
  } else {
    state.signal_target = std::format("{} (PID {})", target->name, target->pid.v);
    state.signal_tree = {ProcTarget{target->pid, target->starttime, target->name}};
  }
}

// The dialog stays open only while every exact process it names is still in
// the current snapshot. A recycled PID with a different start time is not the
// same target and must not receive the signal.
bool signal_target_present(const CockpitState& state, const Snapshot* shown) {
  if (shown == nullptr || !shown->processes.available() || state.signal_tree.empty()) {
    return false;
  }
  for (const auto& target : state.signal_tree) {
    bool found = false;
    for (const auto& process : (*shown->processes)->all) {
      if (process.pid.v == target.pid.v && process.starttime == target.starttime) {
        found = true;
        break;
      }
    }
    if (!found) return false;
  }
  return true;
}

void focus_culprit(CockpitState& state, const Snapshot* shown) {
  if (shown == nullptr) return;
  const Diagnosis diagnosis = diagnose(*shown);
  if (!diagnosis.culprit.has_value()) {
    set_toast(state, "No culprit in the current diagnosis");
    return;
  }
  move_workspace(state, 1);
  state.focus = PanelId::Processes;
  state.lens = Lens::Apps;
  state.selected_port = 0;
  state.selected_udp = false;
  state.filter.clear();
  state.selected_pid = *diagnosis.culprit;
  freeze_order(state, shown);
  state.selected_pid = *diagnosis.culprit;
  set_toast(state, std::format("Focused culprit PID {}", diagnosis.culprit->v));
}

void run_palette_action(CockpitState& state, const Snapshot* shown, PaletteAction action,
                        InputOutcome& result) {
  switch (action) {
    case PaletteAction::Theme: cycle_theme(state); break;
    case PaletteAction::Baseline:
      state.baseline = !state.baseline;
      set_toast(state, state.baseline ? "Baseline locked" : "Baseline cleared");
      break;
    case PaletteAction::Replay: toggle_replay(state); break;
    case PaletteAction::Explain:
      state.drawer = state.drawer == Drawer::Explain ? Drawer::None : Drawer::Explain;
      break;
    case PaletteAction::Inspect:
      if (state.focus == PanelId::Ports && state.port_lens == PortLens::Ifaces) {
        set_toast(state, "Interface inspect is not available; choose a port lens");
        break;
      }
      state.drawer = state.drawer == Drawer::Inspect ? Drawer::None : Drawer::Inspect;
      break;
    case PaletteAction::Signal: open_signal_confirm(state, shown); break;
    case PaletteAction::Kernel:
      state.show_kernel = !state.show_kernel;
      set_toast(state, state.show_kernel ? "Kernel threads shown" : "Kernel threads hidden");
      break;
    case PaletteAction::Hidden:
      state.show_hidden = !state.show_hidden;
      set_toast(state, state.show_hidden ? "Hidden mounts and interfaces shown"
                                         : "Hidden mounts and interfaces hidden");
      break;
    case PaletteAction::Quit: result.quit = true; break;
  }
}

std::vector<const PaletteCommand*> filtered_palette(const std::string& query) {
  std::string lowered = query;
  std::transform(lowered.begin(), lowered.end(), lowered.begin(),
                 [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  std::vector<const PaletteCommand*> out;
  for (const auto& command : palette_commands()) {
    std::string label(command.label);
    std::transform(label.begin(), label.end(), label.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    if (lowered.empty() || label.find(lowered) != std::string::npos) out.push_back(&command);
  }
  return out;
}

void handle_escape(CockpitState& state, InputOutcome& result) {
  if (state.filter_prompt) {
    state.filter_prompt = false;
    state.filter.clear();
    set_toast(state, "Filter cleared");
  } else if (state.go_pending) {
    state.go_pending = false;
  } else if (state.help) {
    state.help = false;
  } else if (state.confirm) {
    clear_signal_dialog(state);
  } else if (state.palette) {
    state.palette = false;
  } else if (state.drawer != Drawer::None) {
    state.drawer = Drawer::None;
  } else if (!state.filter.empty()) {
    state.filter.clear();
    set_toast(state, "Filter cleared");
  } else if (state.order_locked) {
    unlock_order(state);
    set_toast(state, "Live sort resumed");
  } else if (state.zoom != PanelId::Canvas) {
    state.zoom = PanelId::Canvas;
  }
  result.redraw = true;
}

void handle_char(CockpitState& state, char key, const Snapshot* shown, const CockpitPlan& plan,
                 InputOutcome& result) {
  const unsigned char byte = static_cast<unsigned char>(key);
  if (byte == 3) {  // Ctrl-C
    result.quit = true;
    return;
  }

  if (state.filter_prompt) {
    if (key == '\r' || key == '\n') {
      state.filter_prompt = false;
    } else if (key == 127 || key == 8) {
      if (!state.filter.empty()) state.filter.pop_back();
    } else if (byte == 21) {  // Ctrl-U clears the prompt
      state.filter.clear();
    } else if (byte >= 0x20 && byte < 0x7f) {
      state.filter.push_back(key);
    }
    result.redraw = true;
    return;
  }

  if (state.palette) {
    if (key == '\r' || key == '\n') {
      const auto commands = filtered_palette(state.palette_query);
      if (!commands.empty()) {
        const auto index = std::clamp(state.palette_index, 0,
                                      static_cast<int>(commands.size()) - 1);
        const auto action = commands[static_cast<std::size_t>(index)]->action;
        state.palette = false;
        run_palette_action(state, shown, action, result);
      } else {
        state.palette = false;
      }
    } else if (key == 127 || key == 8) {
      if (!state.palette_query.empty()) state.palette_query.pop_back();
      state.palette_index = 0;
    } else if (byte >= 0x20 && byte < 0x7f) {
      state.palette_query.push_back(key);
      state.palette_index = 0;
    }
    result.redraw = true;
    return;
  }

  if (state.help) {
    switch (key) {
      case 'j': state.overlay_scroll = std::max(0, state.overlay_scroll + 1); break;
      case 'k': state.overlay_scroll = std::max(0, state.overlay_scroll - 1); break;
      case 'd': state.overlay_scroll += kPageRows; break;
      case 'u': state.overlay_scroll = std::max(0, state.overlay_scroll - kPageRows); break;
      case '?': state.help = false; break;
      default: break;
    }
    result.redraw = true;
    return;
  }

  if (state.confirm) {
    if (!signal_target_present(state, shown)) {
      clear_signal_dialog(state);
      set_toast(state, "Signal target changed or exited; reopen with x");
      result.redraw = true;
      return;
    }
    const auto owner_targets = [&state] {
      std::vector<ProcTarget> out;
      for (const auto& target : state.signal_tree) {
        if (target.pid.v == state.signal_owner_pid.v &&
            target.starttime == state.signal_owner_starttime) {
          out.push_back(target);
        }
      }
      if (out.empty() && state.signal_owner_pid.v > 0) {
        out.push_back(ProcTarget{state.signal_owner_pid, state.signal_owner_starttime,
                                 state.signal_owner});
      }
      return out;
    };
    if (key == 'y' && state.signal_managed && !state.signal_stop_command.empty()) {
      result.copy_text = state.signal_stop_command;
      clear_signal_dialog(state);
      set_toast(state, "Stop command copied to the terminal clipboard");
      result.redraw = true;
      return;
    }
    std::optional<SignalRequest> request;
    if (key == 't') {
      if (state.signal_managed) {
        set_toast(state, "Managed service: y copies the stop command, o overrides");
      } else {
        request = SignalRequest{state.signal_tree, SignalKind::Terminate,
                                state.signal_free_port ? state.signal_port
                                                       : std::uint16_t{0},
                                true, state.signal_free_port && state.signal_udp};
      }
    } else if (key == 'p' && state.signal_free_port) {
      if (state.signal_managed) {
        set_toast(state, "Managed service: y copies the stop command, o overrides");
      } else {
        request = SignalRequest{owner_targets(), SignalKind::Terminate, state.signal_port,
                                false, state.signal_udp};
      }
    } else if (key == 'K') {  // Shift+K: SIGKILL is never on a movement key
      request = SignalRequest{state.signal_tree, SignalKind::Kill,
                              state.signal_free_port ? state.signal_port
                                                     : std::uint16_t{0},
                              true, state.signal_free_port && state.signal_udp};
    } else if (key == 'o' && state.signal_free_port && state.signal_managed) {
      request = SignalRequest{owner_targets(), SignalKind::Terminate, state.signal_port,
                              false, state.signal_udp};
    } else if (key == 's' && !state.signal_free_port) {
      // Freeze a running process, resume a stopped one.
      bool stopped = false;
      for (const auto& process : (*shown->processes)->all) {
        if (process.pid.v == state.signal_owner_pid.v &&
            process.starttime == state.signal_owner_starttime) {
          stopped = process.state_char == 'T';
          break;
        }
      }
      const SignalKind kind = stopped ? SignalKind::Continue : SignalKind::Stop;
      request = SignalRequest{state.signal_tree, kind, 0, false, false};
    }
    if (request.has_value()) {
      result.signal = std::move(*request);
      clear_signal_dialog(state);
    }
    result.redraw = true;
    return;
  }

  if (state.go_pending) {
    state.go_pending = false;
    PanelId target = PanelId::Cpu;
    switch (key) {
      case 'c': target = PanelId::Cpu; break;
      case 'u': target = PanelId::Gpu; break;
      case 'm': target = PanelId::Memory; break;
      case 's': target = PanelId::Disk; break;
      case 'n': target = PanelId::Network; break;
      case 'p': target = PanelId::Processes; break;
      case 't': target = PanelId::Thermals; break;
      case 'g': target = PanelId::Cpu; break;
      default:
        result.redraw = true;
        return;
    }
    if (target == PanelId::Gpu && !(shown != nullptr && shown->gpus.available() &&
                                    !shown->gpus->empty())) {
      target = PanelId::Cpu;
    }
    state.workspace = 1;
    state.zoom = PanelId::Canvas;
    state.focus = target;
    result.redraw = true;
    return;
  }

  // Global shortcuts.
  if (byte == 6) {  // Ctrl-F
    state.filter_prompt = true;
    result.redraw = true;
    return;
  }
  if (byte == 16) {  // Ctrl-P
    state.palette = true;
    state.palette_query.clear();
    state.palette_index = 0;
    result.redraw = true;
    return;
  }
  if (key >= '1' && key <= '4') {
    move_workspace(state, key - '0');
    result.redraw = true;
    return;
  }
  if (key == '\t') {
    move_focus(state, plan, 1);
    result.redraw = true;
    return;
  }
  if (key == 'g') {
    state.go_pending = true;
    result.redraw = true;
    return;
  }
  switch (key) {
    case '/':
      state.filter_prompt = true;
      result.redraw = true;
      return;
    case ':':
      state.palette = true;
      state.palette_query.clear();
      state.palette_index = 0;
      result.redraw = true;
      return;
    case '?':
      state.help = !state.help;
      state.overlay_scroll = 0;
      result.redraw = true;
      return;
    case '[':
    case ']': {
      const int direction = key == ']' ? 1 : -1;
      if (state.replay) {
        state.replay_ago = std::clamp(state.replay_ago - direction, 0, 59);
      } else if (state.focus == PanelId::Cpu && shown != nullptr && shown->cpu.available() &&
                 shown->cpu->logical_cores > 16) {
        cycle_cpu_view(state, direction);
      } else if (state.focus == PanelId::Processes) {
        switch_lens(state, shown, direction);
      } else if (state.focus == PanelId::Ports) {
        cycle_port_lens(state, shown, direction);
      }
      result.redraw = true;
      return;
    }
    case 'z':
      if (state.zoom == PanelId::Canvas) {
        state.zoom = state.focus;
      } else {
        state.zoom = PanelId::Canvas;
      }
      result.redraw = true;
      return;
    case '\r':
    case '\n':
      if (state.focus == PanelId::Processes) {
        // Apps is the only lens with a hierarchy to expand. Enter on a group
        // toggles it; Enter on a process opens Inspect.
        if (state.lens == Lens::Apps && shown != nullptr) {
          const auto rows = build_process_rows(*shown, state);
          const auto selected = std::find_if(rows.begin(), rows.end(), [&state](const ProcRow& row) {
            return row.pid.v == state.selected_pid.v && !row.child;
          });
          if (selected != rows.end() && selected->has_children) {
            toggle_app_expansion(state, shown, 0);
            result.redraw = true;
            return;
          }
        }
        if (state.lens == Lens::Ports && state.selected_pid.v <= 0) {
          set_toast(state, "This socket's owner is not readable");
          result.redraw = true;
          return;
        }
        state.drawer = state.drawer == Drawer::Inspect ? Drawer::None : Drawer::Inspect;
      } else if (state.focus == PanelId::Ports) {
        if (state.selected_pid.v <= 0) {
          set_toast(state, "This socket's owner is not readable");
        } else {
          state.drawer = state.drawer == Drawer::Inspect ? Drawer::None : Drawer::Inspect;
        }
      } else {
        state.zoom = state.zoom == PanelId::Canvas ? state.focus : PanelId::Canvas;
      }
      result.redraw = true;
      return;
    case 'e':
      state.drawer = state.drawer == Drawer::Explain ? Drawer::None : Drawer::Explain;
      result.redraw = true;
      return;
    case 'i':
      if (state.focus == PanelId::Ports && state.port_lens == PortLens::Ifaces) {
        set_toast(state, "Interface inspect is not available; choose a port lens");
        result.redraw = true;
        return;
      }
      state.drawer = state.drawer == Drawer::Inspect ? Drawer::None : Drawer::Inspect;
      result.redraw = true;
      return;
    case 'f':
      focus_culprit(state, shown);
      result.redraw = true;
      return;
    case 'p':
      toggle_replay(state);
      result.redraw = true;
      return;
    case 'b':
      state.baseline = !state.baseline;
      set_toast(state, state.baseline ? "Baseline locked" : "Baseline cleared");
      result.redraw = true;
      return;
    case 't':
      cycle_theme(state);
      result.redraw = true;
      return;
    case 'x':
      open_signal_confirm(state, shown);
      result.redraw = true;
      return;
    case 's':
      // The port table is ordered by port number and the tree by hierarchy;
      // sorting either by a column would make it jump without adding value.
      if (state.focus == PanelId::Processes && state.lens != Lens::Ports &&
          state.lens != Lens::Tree) {
        const int count = 7;
        int value = (static_cast<int>(state.sort) + 1) % count;
        choose_sort(state, static_cast<SortColumn>(value));
      }
      result.redraw = true;
      return;
    case 'j':
      move_vertical(state, shown, 1, 1);
      result.redraw = true;
      return;
    case 'k':
      move_vertical(state, shown, -1, 1);
      result.redraw = true;
      return;
    case 'h':
      if (state.focus == PanelId::Cpu) move_core_selection(state, shown, -1);
      else if (state.focus == PanelId::Processes) toggle_app_expansion(state, shown, -1);
      result.redraw = true;
      return;
    case 'l':
      if (state.focus == PanelId::Cpu) move_core_selection(state, shown, 1);
      else if (state.focus == PanelId::Processes) toggle_app_expansion(state, shown, 1);
      result.redraw = true;
      return;
    case 'H':
    case 'L':
      // Shift+H/L are the second lens chord, alongside [ and ]. They never
      // move focus: Tab/Shift+Tab owns outer-panel cycling.
      if (state.focus == PanelId::Processes) {
        switch_lens(state, shown, key == 'L' ? 1 : -1);
      } else if (state.focus == PanelId::Ports) {
        cycle_port_lens(state, shown, key == 'L' ? 1 : -1);
      }
      result.redraw = true;
      return;
    case 'a':
      // Reveal hidden OS plumbing, ephemeral ports, virtual interfaces,
      // /boot/loop mounts and unmounted partitions. This is the one toggle
      // shared by the [4] workbench and the Workloads Ports lens.
      if (state.focus == PanelId::Disk || state.focus == PanelId::Ports ||
          state.focus == PanelId::Network ||
          (state.focus == PanelId::Processes && state.lens == Lens::Ports)) {
        state.show_hidden = !state.show_hidden;
        set_toast(state, state.show_hidden ? "Hidden items shown"
                                          : "Hidden items hidden");
      }
      result.redraw = true;
      return;
    case 'd':
      if (state.drawer == Drawer::Explain) {
        state.overlay_scroll += kPageRows;
      } else if (state.focus == PanelId::Processes) {
        move_process_selection(state, shown, kPageRows);
      } else if (state.focus == PanelId::Disk) {
        move_disk_io_selection(state, shown, kPageRows);
      } else if (state.focus == PanelId::Ports) {
        if (state.port_lens == PortLens::Ifaces) {
          move_iface_selection(state, shown, kPageRows);
        } else {
          move_port_selection(state, shown, kPageRows);
        }
      }
      result.redraw = true;
      return;
    case 'u':
      if (state.drawer == Drawer::Explain) {
        state.overlay_scroll = std::max(0, state.overlay_scroll - kPageRows);
      } else if (state.focus == PanelId::Processes) {
        move_process_selection(state, shown, -kPageRows);
      } else if (state.focus == PanelId::Disk) {
        move_disk_io_selection(state, shown, -kPageRows);
      } else if (state.focus == PanelId::Ports) {
        if (state.port_lens == PortLens::Ifaces) {
          move_iface_selection(state, shown, -kPageRows);
        } else {
          move_port_selection(state, shown, -kPageRows);
        }
      }
      result.redraw = true;
      return;
    case ' ': {
      state.paused = !state.paused;
      set_toast(state, state.paused ? "Paused" : "Resumed");
      result.redraw = true;
      return;
    }
    case 'q':
      result.quit = true;
      return;
    default:
      break;
  }
  if (key == '?') {
    state.help = true;
    result.redraw = true;
  }
}

void handle_arrow(CockpitState& state, const Snapshot* shown, char code, InputOutcome& result) {
  if (state.palette) {
    const int count = static_cast<int>(filtered_palette(state.palette_query).size());
    if (code == 'A' && count > 0) {
      state.palette_index = std::max(0, state.palette_index - 1);
    } else if (code == 'B' && count > 0) {
      state.palette_index = std::min(count - 1, state.palette_index + 1);
    }
    result.redraw = true;
    return;
  }
  if (state.help) {
    if (code == 'A') state.overlay_scroll = std::max(0, state.overlay_scroll - 1);
    if (code == 'B') state.overlay_scroll += 1;
    result.redraw = true;
    return;
  }
  if (state.replay && (code == 'C' || code == 'D')) {
    const int direction = code == 'C' ? 1 : -1;
    state.replay_ago = std::clamp(state.replay_ago + direction, 0, 59);
    result.redraw = true;
    return;
  }
  switch (code) {
    case 'A': move_vertical(state, shown, -1, 1); break;
    case 'B': move_vertical(state, shown, 1, 1); break;
    case 'C':
      if (state.focus == PanelId::Cpu) {
        move_core_selection(state, shown, 1);
      } else if (state.focus == PanelId::Processes) {
        // Outside the 2D core grid, Left/Right cycle the Workloads lens. Row
        // movement stays on Up/Down and j/k, so the two axes never collide.
        switch_lens(state, shown, 1);
      } else if (state.focus == PanelId::Ports) {
        cycle_port_lens(state, shown, 1);
      }
      break;
    case 'D':
      if (state.focus == PanelId::Cpu) {
        move_core_selection(state, shown, -1);
      } else if (state.focus == PanelId::Processes) {
        switch_lens(state, shown, -1);
      } else if (state.focus == PanelId::Ports) {
        cycle_port_lens(state, shown, -1);
      }
      break;
    case 'H': move_process_selection(state, shown, -10000); break;
    case 'F': move_process_selection(state, shown, 10000); break;
    default: break;
  }
  result.redraw = true;
}

void handle_mouse(CockpitState& state, std::string_view sequence, const Snapshot* shown,
                  const CockpitPlan& plan, InputOutcome& result) {
  if (state.help || state.palette || state.confirm || state.filter_prompt) return;
  const bool press = !sequence.empty() && sequence.back() == 'M';
  std::size_t pos = esc::kCsi.size() + 1;
  const auto button = read_int(sequence, pos);
  if (!button || pos >= sequence.size() || sequence[pos] != ';') return;
  ++pos;
  const auto x = read_int(sequence, pos);
  if (!x || pos >= sequence.size() || sequence[pos] != ';') return;
  ++pos;
  const auto y = read_int(sequence, pos);
  if (!y) return;
  const int row = *y - 1;
  const int column = *x - 1;
  const int b = *button;

  if (b == 64 || b == 65) {
    if (const auto* region = region_at(plan, row, column); region != nullptr) {
      if (region->panel == PanelId::Processes && state.lens == Lens::Ports) {
        move_port_selection(state, shown, b == 64 ? -3 : 3);
      } else if (region->panel == PanelId::Processes) {
        move_process_selection(state, shown, b == 64 ? -3 : 3);
      } else if (region->panel == PanelId::Ports) {
        move_port_selection(state, shown, b == 64 ? -3 : 3);
      } else if (region->panel == PanelId::Cpu) {
        move_core_selection(state, shown, b == 64 ? -8 : 8);
      }
      result.redraw = true;
    }
    return;
  }
  if (b != 0 || !press) return;
  const auto* region = region_at(plan, row, column);
  if (region == nullptr) return;
  if (panel_focusable(region->panel)) state.focus = region->panel;
  if ((region->panel == PanelId::Processes || region->panel == PanelId::Ports) &&
      shown != nullptr) {
    const bool port_table = region->panel == PanelId::Ports || state.lens == Lens::Ports;
    const int header_y = region->box.y + 1;
    if (region->panel == PanelId::Processes && !port_table && row == header_y) {
      const int offset = column - (region->box.x + 2);
      if (const auto column_hit =
              process_sort_column_at(region->box.w - 4, offset, state.baseline);
          column_hit.has_value()) {
        choose_sort(state, *column_hit);
      }
      result.redraw = true;
      return;
    }
    const int content_y = region->box.y + 2;  // border + table header
    if (row >= content_y) {
      const auto rows = port_table ? build_port_rows(*shown, state)
                                   : build_process_rows(*shown, state);
      int first = 0;
      if (port_table) {
        int selected = -1;
        for (int i = 0; i < static_cast<int>(rows.size()); ++i) {
          if (row_selected(rows[static_cast<std::size_t>(i)], state, true)) selected = i;
        }
        const int list_rows = std::max(1, region->box.h - 3);
        if (selected >= list_rows) first = selected - list_rows + 1;
        first = std::clamp(first, 0, std::max(0, static_cast<int>(rows.size()) - list_rows));
      } else {
        first = process_viewport(rows, state.selected_pid, region->box.h - 2).first;
      }
      const int index = row - content_y + first;
      if (index >= 0 && index < static_cast<int>(rows.size())) {
        if (!port_table) freeze_order(state, shown);
        select_row(state, rows[static_cast<std::size_t>(index)], port_table);
      }
    }
  }
  result.redraw = true;
}

}  // namespace

InputOutcome process_cockpit_input(CockpitState& state, std::string& buffer,
                                   const Snapshot* shown, const CockpitPlan& plan,
                                   bool mouse_enabled) {
  InputOutcome result;
  std::size_t i = 0;
  while (i < buffer.size()) {
    if (starts_with(buffer, i, esc::kPasteStart)) {
      const auto end = buffer.find(esc::kPasteEnd, i + esc::kPasteStart.size());
      if (end == std::string::npos) break;
      if (state.filter_prompt) {
        const auto text = std::string_view(buffer).substr(
            i + esc::kPasteStart.size(), end - i - esc::kPasteStart.size());
        for (const char c : text) {
          if (static_cast<unsigned char>(c) >= 0x20) state.filter.push_back(c);
        }
      }
      i = end + esc::kPasteEnd.size();
      result.redraw = true;
      continue;
    }
    if (buffer[i] == esc::kEscape) {
      if (starts_with(buffer, i, esc::kCsi)) {
        if (i + 2 < buffer.size() && buffer[i + 2] == '<') {
          const auto end = buffer.find_first_of("Mm", i + 3);
          if (end == std::string::npos) break;
          if (mouse_enabled) {
            handle_mouse(state, std::string_view(buffer).substr(i, end - i + 1), shown, plan,
                         result);
          }
          i = end + 1;
          continue;
        }
        if (i + 2 >= buffer.size()) break;
        if (buffer[i + 2] == 'Z') {  // Shift+Tab
          move_focus(state, plan, -1);
          result.redraw = true;
          i += 3;
          continue;
        }
        std::size_t end = i + 2;
        while (end < buffer.size() && !(buffer[end] >= 0x40 && buffer[end] <= 0x7e)) ++end;
        if (end >= buffer.size()) break;  // incomplete sequence; timeout resyncs
        const char code = buffer[end];
        if (code == '~') {
          if (end >= i + 3 && buffer[end - 1] == '5') {
            move_vertical(state, shown, -1, kPageRows);
          } else if (end >= i + 3 && buffer[end - 1] == '6') {
            move_vertical(state, shown, 1, kPageRows);
          }
          result.redraw = true;
        } else if (code == 'A' || code == 'B' || code == 'C' || code == 'D' ||
                   code == 'H' || code == 'F') {
          handle_arrow(state, shown, code, result);
        }  // any other final (DECRPM reply, focus event, ...) is consumed inertly
        i = end + 1;
        continue;
      }
      if (i + 1 >= buffer.size()) break;  // incomplete lone escape
      handle_escape(state, result);
      i += 1;
      continue;
    }
    handle_char(state, buffer[i], shown, plan, result);
    ++i;
    if (result.quit) break;
  }
  buffer.erase(0, i);
  return result;
}

InputOutcome process_cockpit_escape(CockpitState& state, std::string& buffer,
                                    const Snapshot* shown) {
  (void)shown;
  InputOutcome result;
  if (buffer.empty() || buffer.front() != esc::kEscape) return result;
  if (buffer.size() == 1) {
    buffer.clear();
    handle_escape(state, result);
    return result;
  }
  // An incomplete/unknown escape sequence sat past the ambiguity timeout. Treat
  // the leading ESC as the key and drop the fragment so it can never wedge the
  // parser. The alternative (waiting forever) made every later key unreachable.
  buffer.clear();
  handle_escape(state, result);
  return result;
}

void ensure_selection(CockpitState& state, const Snapshot& snapshot) {
  if (state.focus == PanelId::Disk) {
    const auto culprits = build_io_culprits(snapshot, state);
    if (culprits.empty()) {
      state.selected_io_pid = Pid{};
      return;
    }
    for (const auto* process : culprits) {
      if (process->pid.v == state.selected_io_pid.v) return;
    }
    state.selected_io_pid = culprits.front()->pid;
    return;
  }
  if (state.focus == PanelId::Ports && state.port_lens == PortLens::Ifaces) {
    const auto visible = visible_interfaces(snapshot, state);
    if (visible.empty()) {
      state.selected_iface = 0;
      return;
    }
    state.selected_iface =
        std::clamp(state.selected_iface, 0, static_cast<int>(visible.size()) - 1);
    return;
  }
  const bool port_context =
      state.focus == PanelId::Ports ||
      (state.focus == PanelId::Processes && state.lens == Lens::Ports);
  if (port_context) {
    if (!snapshot.ports.available() && !snapshot.processes.available()) return;
    const auto rows = build_port_rows(snapshot, state);
    if (rows.empty()) return;
    for (const auto& row : rows) {
      if (row_selected(row, state, true)) return;
    }
    if (const ProcRow* row = default_port_row(rows); row != nullptr) {
      select_row(state, *row, true);
    }
    return;
  }
  if (!snapshot.processes.available()) return;
  // Common case: the selected PID is still in the snapshot and no filter is
  // hiding rows. Avoid building and sorting the whole table on every tick.
  if (state.filter.empty() && (state.lens == Lens::Apps || state.lens == Lens::Tree)) {
    for (const auto& process : (*snapshot.processes)->all) {
      if (process.pid.v == state.selected_pid.v) return;
    }
  }
  const auto rows = build_process_rows(snapshot, state);
  if (rows.empty()) return;
  for (const auto& row : rows) {
    if (row.pid.v == state.selected_pid.v) {
      state.selected_port = 0;
      state.selected_udp = false;
      return;
    }
  }
  state.selected_pid = rows.front().pid;
  state.selected_port = 0;
  state.selected_udp = false;
}

void ensure_core_selection(CockpitState& state, const Snapshot& snapshot) {
  if (!snapshot.cpu.available() || snapshot.cpu->cores.empty()) return;
  if (core_position(*snapshot.cpu, state.selected_core) >= 0) return;
  state.selected_core = snapshot.cpu->cores.front().index;
}

}  // namespace vt
