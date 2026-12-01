#include "input/fsm.hpp"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <format>
#include <optional>
#include <string>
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

std::vector<ProcRow> rows_for(const CockpitState& state, const Snapshot* shown) {
  if (shown == nullptr) return {};
  return build_process_rows(*shown, state);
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

void move_process_selection(CockpitState& state, const Snapshot* shown, int delta) {
  if (shown == nullptr) return;
  const auto rows = rows_for(state, shown);
  if (rows.empty()) return;
  freeze_order(state, shown);
  int index = -1;
  for (int i = 0; i < static_cast<int>(rows.size()); ++i) {
    if (rows[static_cast<std::size_t>(i)].pid.v == state.selected_pid.v) {
      index = i;
      break;
    }
  }
  if (index < 0) {
    state.selected_pid = rows.front().pid;
    return;
  }
  index = std::clamp(index + delta, 0, static_cast<int>(rows.size()) - 1);
  state.selected_pid = rows[static_cast<std::size_t>(index)].pid;
}

void move_port_selection(CockpitState& state, const Snapshot* shown, int delta) {
  if (shown == nullptr) return;
  const auto rows = build_port_rows(*shown, state);
  if (rows.empty()) return;
  int index = -1;
  for (int i = 0; i < static_cast<int>(rows.size()); ++i) {
    if (rows[static_cast<std::size_t>(i)].pid.v == state.selected_pid.v) {
      index = i;
      break;
    }
  }
  if (index < 0) {
    state.selected_pid = rows.front().pid;
    return;
  }
  index = std::clamp(index + delta, 0, static_cast<int>(rows.size()) - 1);
  state.selected_pid = rows[static_cast<std::size_t>(index)].pid;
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


void move_vertical(CockpitState& state, const Snapshot* shown, int delta, int page) {
  switch (state.focus) {
    case PanelId::Cpu:
      move_core_selection(state, shown, delta * page);
      break;
    case PanelId::Processes:
      move_process_selection(state, shown, delta * page);
      break;
    case PanelId::Ports:
      move_port_selection(state, shown, delta * page);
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

void open_signal_confirm(CockpitState& state, const Snapshot* shown) {
  if (shown == nullptr || !shown->processes.available()) return;
  // The signal must target a row the user can actually see in the active
  // panel. A filtered-out or scrolled-away selection is not a valid target.
  const auto visible = state.focus == PanelId::Ports ? build_port_rows(*shown, state)
                                                     : build_process_rows(*shown, state);
  if (std::none_of(visible.begin(), visible.end(), [&state](const ProcRow& row) {
        return row.pid.v == state.selected_pid.v;
      })) {
    set_toast(state, "Select a visible process row first");
    return;
  }
  for (const auto& process : (*shown->processes)->all) {
    if (process.pid.v != state.selected_pid.v) continue;
    if (process.pid.v <= 2) {
      set_toast(state, "Refusing to signal PID 1 or 2");
      return;
    }
    if (process.kernel_thread) {
      set_toast(state, "Kernel threads are not signal targets");
      return;
    }
    state.confirm = true;
    state.signal_pid = process.pid;
    state.signal_starttime = process.starttime;
    state.signal_critical = critical_process_name(process.name);
    state.signal_target = std::format("{} (PID {})", process.name, process.pid.v);
    return;
  }
}

// The dialog stays open only while the exact process it names is still in the
// current snapshot. A recycled PID with a different start time is not the same
// target and must not receive the signal.
bool signal_target_present(const CockpitState& state, const Snapshot* shown) {
  if (shown == nullptr || !shown->processes.available()) return false;
  for (const auto& process : (*shown->processes)->all) {
    if (process.pid.v == state.signal_pid.v &&
        process.starttime == state.signal_starttime) {
      return true;
    }
  }
  return false;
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
    state.confirm = false;
    state.signal_target.clear();
    state.signal_pid = Pid{};
    state.signal_starttime = 0;
    state.signal_critical = false;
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
      state.confirm = false;
      state.signal_target.clear();
      set_toast(state, "Signal target changed or exited; reopen with x");
      result.redraw = true;
      return;
    }
    std::optional<SignalKind> kind;
    if (key == 't') {
      kind = SignalKind::Terminate;
    } else if (key == 's') {
      // Freeze a running process, resume a stopped one.
      bool stopped = false;
      for (const auto& process : (*shown->processes)->all) {
        if (process.pid.v == state.signal_pid.v) {
          stopped = process.state_char == 'T';
          break;
        }
      }
      kind = stopped ? SignalKind::Continue : SignalKind::Stop;
    } else if (key == 'K') {  // Shift+K: SIGKILL is never on a movement key
      kind = SignalKind::Kill;
    }
    if (kind.has_value()) {
      result.signal = SignalRequest{state.signal_pid, state.signal_starttime, *kind};
      state.confirm = false;
      state.signal_target.clear();
      state.signal_critical = false;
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
        cycle_lens(state, direction);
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
        state.drawer = state.drawer == Drawer::Inspect ? Drawer::None : Drawer::Inspect;
      } else if (state.focus == PanelId::Ports) {
        state.drawer = state.drawer == Drawer::Inspect ? Drawer::None : Drawer::Inspect;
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
      if (state.focus == PanelId::Processes) {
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
      result.redraw = true;
      return;
    case 'l':
      if (state.focus == PanelId::Cpu) move_core_selection(state, shown, 1);
      result.redraw = true;
      return;
    case 'd':
      if (state.drawer == Drawer::Explain) {
        state.overlay_scroll += kPageRows;
      } else if (state.focus == PanelId::Processes) {
        move_process_selection(state, shown, kPageRows);
      }
      result.redraw = true;
      return;
    case 'u':
      if (state.drawer == Drawer::Explain) {
        state.overlay_scroll = std::max(0, state.overlay_scroll - kPageRows);
      } else if (state.focus == PanelId::Processes) {
        move_process_selection(state, shown, -kPageRows);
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
      if (state.focus == PanelId::Cpu) move_core_selection(state, shown, 1);
      else if (state.focus == PanelId::Processes) move_process_selection(state, shown, 1);
      break;
    case 'D':
      if (state.focus == PanelId::Cpu) move_core_selection(state, shown, -1);
      else if (state.focus == PanelId::Processes) move_process_selection(state, shown, -1);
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
      if (region->panel == PanelId::Processes) {
        move_process_selection(state, shown, b == 64 ? -3 : 3);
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
  if (region->panel == PanelId::Processes && shown != nullptr) {
    const int header_y = region->box.y + 1;
    if (row == header_y) {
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
      const auto rows = rows_for(state, shown);
      const ProcViewport viewport =
          process_viewport(rows, state.selected_pid, region->box.h - 2);
      const int index = row - content_y + viewport.first;
      if (index >= 0 && index < static_cast<int>(rows.size())) {
        freeze_order(state, shown);
        state.selected_pid = rows[static_cast<std::size_t>(index)].pid;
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
    if (row.pid.v == state.selected_pid.v) return;
  }
  state.selected_pid = rows.front().pid;
}

void ensure_core_selection(CockpitState& state, const Snapshot& snapshot) {
  if (!snapshot.cpu.available() || snapshot.cpu->cores.empty()) return;
  if (core_position(*snapshot.cpu, state.selected_core) >= 0) return;
  state.selected_core = snapshot.cpu->cores.front().index;
}

}  // namespace vt
