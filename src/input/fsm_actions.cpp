#include "input/fsm.hpp"
#include "input/fsm_internal.hpp"

#include <algorithm>
#include <array>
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
namespace {
bool critical_process_name(std::string_view name) {
  std::string lowered(name);
  std::transform(lowered.begin(), lowered.end(), lowered.begin(),
                 [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  static constexpr std::array<std::string_view, 16> kCritical{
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

  int root = owner_pid.v;
  int cursor = owner_pid.v;
  for (int level = 0; level < 6; ++level) {
    const auto current = by_pid.find(cursor);
    if (current == by_pid.end()) break;
    const int parent = current->second->ppid;
    if (parent <= 2) break;
    const auto parent_it = by_pid.find(parent);
    if (parent_it == by_pid.end()) break;
    const auto& ancestor = *parent_it->second;
    if (is_watcher_stop_process(ancestor.name)) break;
    if (is_watcher_process(ancestor.name) || ancestor.name == current->second->name) {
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
}  // namespace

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
  const bool disk_context = state.focus == PanelId::Disk;
  const bool gpu_context = state.focus == PanelId::Gpu;
  const bool port_context =
      state.focus == PanelId::Ports || (state.focus == PanelId::Processes &&
                                        state.lens == Lens::Ports);
  Pid target_pid = state.selected_pid;
  int selected_group_count = 1;
  if (gpu_context) {
    if (!shown->gpu_processes.available()) {
      set_toast(state, "No GPU process list available");
      return;
    }
    const auto& procs = *shown->gpu_processes;
    const auto found = std::find_if(procs.begin(), procs.end(), [&state](const GpuProcessSample& p) {
      return p.pid.v == state.selected_gpu_pid.v;
    });
    if (found == procs.end()) {
      set_toast(state, "Select a visible GPU process first");
      return;
    }
    target_pid = found->pid;
  } else if (disk_context) {
    const auto culprits = build_io_culprits(*shown, state);
    const auto found = std::find_if(culprits.begin(), culprits.end(), [&state](const ProcessSample* p) {
      return p->pid.v == state.selected_io_pid.v;
    });
    if (found == culprits.end()) {
      set_toast(state, "Select a visible disk I/O process first");
      return;
    }
    target_pid = (*found)->pid;
  } else {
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
      std::string stop_hint;
      for (const auto& proc : (*shown->processes)->all) {
        if (proc.pid.v == selected_row->pid.v && !proc.stop_command.empty()) {
          stop_hint = proc.stop_command;
          break;
        }
      }
      set_toast(state, stop_hint.empty()
                           ? "Container rows are not signal targets; inspect a process"
                           : "Container group: run " + stop_hint + " (or Enter to inspect PIDs)");
      return;
    }
    selected_group_count = selected_row->count;
    if (state.selected_pid.v <= 0) {
      set_toast(state, "This socket's owner is not readable (root/perm)");
      return;
    }
  }
  const ProcessSample* target = nullptr;
  for (const auto& process : (*shown->processes)->all) {
    if (process.pid.v != target_pid.v) continue;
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
    state.signal_target =
        selected_group_count > 1
            ? std::format("{} (PID {} · 1 of {}; Enter expands)", target->name, target->pid.v,
                          selected_group_count)
            : std::format("{} (PID {})", target->name, target->pid.v);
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
  Pid target = *diagnosis.culprit;
  // When Apps collapses multiple workers into one group row, the diagnosed
  // culprit PID may be a non-leader sibling; resolve to the visible group row.
  const auto rows = build_process_rows(*shown, state);
  const bool visible_direct = std::any_of(rows.begin(), rows.end(),
                                          [&](const ProcRow& r) { return r.pid.v == target.v; });
  if (!visible_direct && shown->processes.available()) {
    std::string_view culprit_name;
    for (const auto& p : (*shown->processes)->all) {
      if (p.pid.v == target.v) {
        culprit_name = p.name;
        break;
      }
    }
    if (!culprit_name.empty()) {
      for (const auto& r : rows) {
        if (r.name == culprit_name) {
          target = r.pid;
          break;
        }
      }
    }
  }
  state.selected_pid = target;
  freeze_order(state, shown);
  state.selected_pid = target;
  set_toast(state, std::format("Focused culprit PID {}", target.v));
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
}  // namespace vt::fsm_internal
