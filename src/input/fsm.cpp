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

namespace vt {
using namespace fsm_internal;
namespace {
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
    } else if (key == 'k') {
      set_toast(state, "Press Shift+K for destructive SIGKILL tree");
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
    } else {
      set_toast(state, "Keys: t (tree), p (PID only), Shift+K (SIGKILL), y/o, Esc");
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
      if (state.drawer != Drawer::None) {
        state.overlay_scroll += kPageRows;
      } else {
        move_vertical(state, shown, 1, kPageRows);
      }
      result.redraw = true;
      return;
    case 'u':
      if (state.drawer != Drawer::None) {
        state.overlay_scroll = std::max(0, state.overlay_scroll - kPageRows);
      } else {
        move_vertical(state, shown, -1, kPageRows);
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
      if ((region->panel == PanelId::Processes && state.lens == Lens::Ports) ||
          region->panel == PanelId::Ports) {
        move_port_selection(state, shown, b == 64 ? -3 : 3);
      } else if (region->panel == PanelId::Processes) {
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
          int param = 0;
          std::size_t p = i + 2;
          while (p < end && buffer[p] >= '0' && buffer[p] <= '9') {
            param = param * 10 + (buffer[p] - '0');
            ++p;
          }
          if (p == end && param == 5) {
            move_vertical(state, shown, -1, kPageRows);
            result.redraw = true;
          } else if (p == end && param == 6) {
            move_vertical(state, shown, 1, kPageRows);
            result.redraw = true;
          }
        } else if (code == 'u') {
          // CSI-u (Kitty / VTE enhanced keyboard): <codepoint>[;<mod>]u
          int cp = 0;
          int mod = 1;
          std::size_t p = i + 2;
          while (p < end && buffer[p] >= '0' && buffer[p] <= '9') {
            cp = cp * 10 + (buffer[p] - '0');
            ++p;
          }
          if (p < end && buffer[p] == ';') {
            ++p;
            mod = 0;
            while (p < end && buffer[p] >= '0' && buffer[p] <= '9') {
              mod = mod * 10 + (buffer[p] - '0');
              ++p;
            }
          }
          if (cp >= 0x20 && cp <= 0x7e) {
            char ch = static_cast<char>(cp);
            if (((mod - 1) & 1) != 0 && ch >= 'a' && ch <= 'z') {
              ch = static_cast<char>(ch - 'a' + 'A');
            }
            handle_char(state, ch, shown, plan, result);
          }
        } else if (code == 'A' || code == 'B' || code == 'C' || code == 'D' ||
                   code == 'H' || code == 'F') {
          handle_arrow(state, shown, code, result);
        }  // any other final (DECRPM reply, focus event, ...) is consumed inertly
        i = end + 1;
        continue;
      }
      if (i + 1 >= buffer.size()) break;  // incomplete lone escape
      if (buffer[i + 1] == 'O') {
        if (i + 2 >= buffer.size()) break;
        const char code = buffer[i + 2];
        if (code == 'A' || code == 'B' || code == 'C' || code == 'D' ||
            code == 'H' || code == 'F') {
          handle_arrow(state, shown, code, result);
        }
        i += 3;
        continue;
      }
      // Alt+<key> or non-CSI two-byte sequence: consume without leaking into handle_char
      i += 2;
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

void ensure_selection(CockpitState& state, const Snapshot& snapshot, CockpitModelCache* cache) {
  if (snapshot.processes.available()) {
    const auto& all = (*snapshot.processes)->all;
    if (!state.expanded_apps.empty()) {
      std::erase_if(state.expanded_apps, [&](const std::string& app) {
        for (const auto& p : all) {
          if (p.name == app || p.service == app || p.container == app) return false;
        }
        return true;
      });
    }
    if (!state.locked_order.empty()) {
      std::erase_if(state.locked_order, [&](Pid pid) {
        for (const auto& p : all) {
          if (p.pid.v == pid.v) return false;
        }
        return true;
      });
    }
  }
  if (state.focus == PanelId::Gpu) {
    if (!snapshot.gpu_processes.available() || snapshot.gpu_processes->empty()) {
      state.selected_gpu_pid = Pid{};
      return;
    }
    for (const auto& gp : *snapshot.gpu_processes) {
      if (gp.pid.v == state.selected_gpu_pid.v) return;
    }
    state.selected_gpu_pid = snapshot.gpu_processes->front().pid;
    return;
  }
  if (state.focus == PanelId::Thermals) {
    if (state.selected_sensor < 0) state.selected_sensor = 0;
    return;
  }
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
    std::vector<ProcRow> owned;
    const std::vector<ProcRow>& rows =
        cache != nullptr ? cached_workload_rows(snapshot, state, true, *cache)
                         : (owned = build_port_rows(snapshot, state), owned);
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
  // Common case for ungrouped Tree rows: if the selected PID is in the
  // snapshot and passes the kernel-thread filter, avoid building/sorting rows.
  // Apps groups collapse children into one leader PID, so a collapsed child can
  // remain in `all` after disappearing from the visible table.
  if (state.filter.empty() && state.lens == Lens::Tree) {
    for (const auto& process : (*snapshot.processes)->all) {
      if (process.pid.v == state.selected_pid.v &&
          (!process.kernel_thread || state.show_kernel)) {
        return;
      }
    }
  }
  std::vector<ProcRow> owned;
  const std::vector<ProcRow>& rows =
      cache != nullptr ? cached_workload_rows(snapshot, state, false, *cache)
                       : (owned = build_process_rows(snapshot, state), owned);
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
