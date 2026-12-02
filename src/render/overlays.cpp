#include "render/cockpit.hpp"
#include "render/cockpit_internal.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <charconv>
#include <cmath>
#include <format>
#include <limits>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include "domain/format.hpp"
#include "domain/text.hpp"

namespace vt {
namespace render_internal {
namespace {
void draw_overlay_base(Frame& frame, const Box& area) {
  frame.fill_rect(area.x, area.y, area.w, area.h, make_style(ColorRole::Default, ColorRole::Canvas));
}

Box centered_box(const Box& area, int width, int height) {
  const int w = std::min(width, std::max(10, area.w - 2));
  const int h = std::min(height, std::max(5, area.h - 2));
  return Box{area.x + (area.w - w) / 2, area.y + (area.h - h) / 2, w, h};
}
}  // namespace

void draw_help(Frame& frame, const Box& area, const CockpitState& state, bool ascii) {
  draw_overlay_base(frame, area);
  const Box box = centered_box(area, 140, 34);
  const PanelContent content =
      draw_panel(frame, box, "UNIFIED KEYMAP", "j/k scroll", true, ascii);
  const std::string help = cockpit_help_text();
  // Single column: the key column needs its alignment more than the overlay
  // needs two panes, and a full-width line stops the descriptions from being
  // clipped mid-word at 80 columns.
  int row = content.y;
  int line_no = 0;
  std::size_t pos = 0;
  while (pos <= help.size() && row < content.y + content.h - 1) {
    const auto nl = help.find('\n', pos);
    const auto line = help.substr(pos, nl == std::string::npos ? help.size() - pos : nl - pos);
    if (line_no >= state.overlay_scroll) {
      if (line.empty()) {
        ++row;
      } else {
        const bool heading = line.starts_with("# ");
        put(frame, content.x, row++, content.w, heading ? line.substr(2) : line,
            make_style(heading ? ColorRole::Accent : ColorRole::Default, ColorRole::Panel,
                       heading),
            ascii);
      }
    }
    ++line_no;
    if (nl == std::string::npos) break;
    pos = nl + 1;
  }
  put(frame, content.x, content.y + content.h - 1, content.w,
      "[Esc / ?] close   [j/k] scroll", make_style(ColorRole::Dim), ascii);
}

void draw_palette(Frame& frame, const Box& area, const CockpitState& state, bool ascii) {
  draw_overlay_base(frame, area);
  const Box box = centered_box(area, 68, 18);
  const PanelContent content = draw_panel(frame, box, "COMMAND PALETTE", ": or Ctrl+P", true, ascii);
  Pen query(frame, content.x, content.y, content.w, ascii);
  query.add(": ", make_style(ColorRole::Accent, ColorRole::Panel, true));
  query.add(state.palette_query.empty() ? std::string("type a command")
                                        : state.palette_query,
            make_style(state.palette_query.empty() ? ColorRole::Dim : ColorRole::Bright));
  query.add("_", make_style(ColorRole::Accent));
  const auto commands = palette_commands();
  std::string filter = state.palette_query;
  std::transform(filter.begin(), filter.end(), filter.begin(),
                 [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  std::vector<const PaletteCommand*> matches;
  for (const auto& command : commands) {
    std::string label(command.label);
    std::transform(label.begin(), label.end(), label.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    if (filter.empty() || label.find(filter) != std::string::npos) matches.push_back(&command);
  }
  const int list_rows = std::max(0, content.h - 2);  // query row + hint row
  const int first = std::clamp(
      state.palette_index - list_rows + 1, 0,
      std::max(0, static_cast<int>(matches.size()) - list_rows));
  if (matches.empty()) {
    put(frame, content.x, content.y + 1, content.w, "no commands match this query",
        make_style(ColorRole::Dim), ascii);
  }
  int row = content.y + 1;
  for (int i = first; i < static_cast<int>(matches.size()) && row < content.y + content.h - 1;
       ++i) {
    const bool selected = i == state.palette_index;
    if (selected) frame.fill_rect(content.x, row, content.w, 1,
                                  make_style(ColorRole::Default, ColorRole::Selected));
    Pen line(frame, content.x, row++, content.w, ascii);
    line.add(std::format(" {}", matches[static_cast<std::size_t>(i)]->label),
             make_style(selected ? ColorRole::Bright : ColorRole::Default,
                        selected ? ColorRole::Selected : ColorRole::Panel, selected));
    line.right(std::string(matches[static_cast<std::size_t>(i)]->hint) + " ",
               make_style(selected ? ColorRole::Default : ColorRole::Dim,
                          selected ? ColorRole::Selected : ColorRole::Panel));
  }
  put(frame, content.x, content.y + content.h - 1, content.w,
      "Up/Down select · Enter run · Esc close", make_style(ColorRole::Dim), ascii);
}

void draw_confirm(Frame& frame, const Box& area, const CockpitState& state, bool ascii) {
  draw_overlay_base(frame, area);
  const bool free = state.signal_free_port;
  const Box box = centered_box(area, free ? 86 : 80, free ? 14 : 11);
  const PanelContent content = draw_panel(
      frame, box, free ? "SMART FREE PORT" : "SAFE PROCESS SIGNAL", state.signal_target, true,
      ascii);
  int y = content.y;
  const auto line = [&](std::string_view text, Style style) {
    if (y >= content.y + content.h - 1) return;
    put(frame, content.x, y++, content.w, text, style, ascii);
  };
  if (free) {
    line("This stops the listener; a watcher may respawn a lone child.", make_style(ColorRole::Warn));
    if (!state.signal_project.empty()) {
      line("Project: " + state.signal_project, make_style(ColorRole::Default));
    }
    std::string tree = "Tree: ";
    if (!state.signal_parent.empty() && state.signal_parent != "host") {
      tree += state.signal_parent + " \u2192 ";
    }
    tree += state.signal_owner + std::format(" (+{} children)", state.signal_children);
    line(tree, make_style(ColorRole::Bright, ColorRole::Panel, true));
    if (state.signal_managed) {
      line("! Managed service: a raw kill can be restarted automatically.",
           make_style(ColorRole::Critical, ColorRole::Panel, true));
      if (!state.signal_stop_command.empty()) {
        line("Stop: " + state.signal_stop_command, make_style(ColorRole::Warn));
      }
      line("[y] copy stop command   [o] override SIGTERM owner", make_style(ColorRole::Accent));
      line("[Shift+K] Force SIGKILL tree (destructive)", make_style(ColorRole::Critical));
    } else {
      line("[t] Stop process + children (SIGTERM)", make_style(ColorRole::Accent));
      line("[p] Stop this PID only (keep child/parent alive)", make_style(ColorRole::Default));
      line("[Shift+K] Force SIGKILL tree (destructive)", make_style(ColorRole::Critical));
    }
  } else {
    line("This sends a real signal. Verify the target before acting.",
         make_style(ColorRole::Warn));
    if (state.signal_critical) {
      line("! Critical system/desktop process: this can end your session.",
           make_style(ColorRole::Critical, ColorRole::Panel, true));
    }
    line("[t] SIGTERM   [s] freeze/resume (SIGSTOP/SIGCONT)",
         make_style(ColorRole::Accent));
    line("[Shift+K] SIGKILL (destructive, cannot be caught)", make_style(ColorRole::Critical));
  }
  put(frame, content.x, content.y + content.h - 1, content.w, "[Esc] cancel",
      make_style(ColorRole::Accent), ascii);
}

void draw_explain(Frame& frame, const Box& box, const Snapshot& snapshot, const Diagnosis& diagnosis,
                  const CockpitState& state, bool ascii) {
  const int width = std::min(64, std::max(34, box.w * 42 / 100));
  const Box drawer{box.x + box.w - width, box.y, width, box.h};
  const PanelContent content = draw_panel(frame, drawer, "EXPLAIN", "offline", true, ascii);
  struct StyledLine {
    std::string text;
    Style style;
  };
  std::vector<StyledLine> lines;
  const auto push_line = [&](std::string_view text, Style style) {
    for (const auto& wrapped : wrap_text(text, content.w)) {
      lines.push_back(StyledLine{wrapped, style});
    }
  };
  const ColorRole level = diagnosis.level == HealthLevel::Critical
                              ? ColorRole::Critical
                              : diagnosis.level == HealthLevel::Warning
                                    ? ColorRole::Warn
                                    : diagnosis.level == HealthLevel::Unknown ? ColorRole::Dim
                                                                              : ColorRole::Good;
  push_line(diagnosis.label, make_style(level, ColorRole::Panel, true));
  push_line(diagnosis.reason, make_style(ColorRole::Default));
  if (!diagnosis.action.empty()) {
    push_line("\u2192 " + diagnosis.action, make_style(ColorRole::Accent));
  }
  lines.push_back(StyledLine{"", make_style(ColorRole::Dim)});
  push_line(ascii ? "-- EVIDENCE --" : "\u2500\u2500 EVIDENCE \u2500\u2500",
            make_style(ColorRole::Accent, ColorRole::Panel, true));
  const std::string evidence = cockpit_explain_text(snapshot, ascii);
  std::size_t pos = 0;
  while (pos <= evidence.size()) {
    const auto nl = evidence.find('\n', pos);
    const auto row = evidence.substr(pos, nl == std::string::npos ? evidence.size() - pos
                                                                  : nl - pos);
    push_line(row, make_style(ColorRole::Dim));
    if (nl == std::string::npos) break;
    pos = nl + 1;
  }
  lines.push_back(StyledLine{"", make_style(ColorRole::Dim)});
  push_line(ascii ? "-- LIVE SUMMARY --" : "\u2500\u2500 LIVE SUMMARY \u2500\u2500",
            make_style(ColorRole::Accent, ColorRole::Panel, true));
  if (snapshot.processes.available() && !(*snapshot.processes)->all.empty()) {
    const ProcessSample* top_cpu = nullptr;
    const ProcessSample* top_ram = nullptr;
    for (const auto& p : (*snapshot.processes)->all) {
      if (p.kernel_thread) continue;
      if (top_cpu == nullptr || p.cpu_percent.value_or(-1.0) > top_cpu->cpu_percent.value_or(-1.0)) {
        top_cpu = &p;
      }
      if (top_ram == nullptr || p.rss.v > top_ram->rss.v) top_ram = &p;
    }
    if (top_cpu != nullptr) {
      push_line(std::format("Top CPU: {} ({}) {}", top_cpu->name, top_cpu->pid.v,
                            fmt_percent(top_cpu->cpu_percent, ascii)),
                make_style(ColorRole::Default));
    }
    if (top_ram != nullptr) {
      push_line(std::format("Top RAM: {} ({}) {}", top_ram->name, top_ram->pid.v,
                            fmt_compact_bytes(top_ram->rss.v)),
                make_style(ColorRole::Default));
    }
  }
  if (snapshot.sensors.available() && !snapshot.sensors->temps.empty()) {
    const TempReading* hottest = nullptr;
    for (const auto& t : snapshot.sensors->temps) {
      if (hottest == nullptr || t.celsius > hottest->celsius) hottest = &t;
    }
    if (hottest != nullptr) {
      std::string th = std::format("Hottest: {} {}", hottest->label, fmt_temp(hottest->celsius, ascii));
      if (hottest->crit_celsius.has_value()) {
        th += std::format(" (headroom {:.0f}C)", *hottest->crit_celsius - hottest->celsius);
      }
      push_line(th, make_style(hottest->hot ? ColorRole::Critical
                                            : hottest->warn ? ColorRole::Warn : ColorRole::Dim));
    }
  }
  const int body_h = std::max(0, content.h - 1);
  const int max_scroll = std::max(0, static_cast<int>(lines.size()) - body_h);
  const int scroll = std::clamp(state.overlay_scroll, 0, max_scroll);
  for (int i = 0; i < body_h && scroll + i < static_cast<int>(lines.size()); ++i) {
    const auto& l = lines[static_cast<std::size_t>(scroll) + static_cast<std::size_t>(i)];
    put(frame, content.x, content.y + i, content.w, l.text, l.style, ascii);
  }
  put(frame, content.x, content.y + content.h - 1, content.w, "[d/u] scroll  [Esc] close",
      make_style(ColorRole::Dim), ascii);
}

void draw_inspect(Frame& frame, const Box& box, const Snapshot& snapshot,
                  const CockpitState& state, bool ascii) {
  const int width = std::min(72, std::max(36, box.w * 55 / 100));
  const Box drawer{box.x + box.w - width, box.y, width, box.h};
  const bool port_context =
      (state.focus == PanelId::Ports && state.port_lens != PortLens::Ifaces) ||
      (state.focus == PanelId::Processes && state.lens == Lens::Ports);
  const PortSample* port = nullptr;
  if (port_context && snapshot.ports.available()) {
    for (const auto& candidate : *snapshot.ports) {
      if (candidate.pid.v == state.selected_pid.v && candidate.port == state.selected_port &&
          candidate.udp == state.selected_udp) {
        port = &candidate;
        break;
      }
    }
  }
  const Pid target_pid = state.focus == PanelId::Disk
                             ? state.selected_io_pid
                             : (state.focus == PanelId::Gpu ? state.selected_gpu_pid
                                                            : state.selected_pid);
  const ProcessSample* selected = nullptr;
  if (snapshot.processes.available() && target_pid.v > 0) {
    for (const auto& process : (*snapshot.processes)->all) {
      if (process.pid.v == target_pid.v) {
        selected = &process;
        break;
      }
    }
  }
  const std::string meta =
      port != nullptr ? std::format(":{} / {}", port->port, port->udp ? "udp" : "tcp")
                      : "selected process";
  const PanelContent content = draw_panel(frame, drawer, "INSPECT", meta, true, ascii);
  if (selected == nullptr && port == nullptr) {
    put(frame, content.x, content.y, content.w, "no process selected",
        make_style(ColorRole::Dim), ascii);
    return;
  }
  int y = content.y;
  const auto kv = [&](std::string_view key, std::string_view value,
                      ColorRole role = ColorRole::Default) {
    if (y >= content.y + content.h - 1) return;
    Pen row(frame, content.x, y++, content.w, ascii);
    row.add(std::format("{:<15} ", key), make_style(ColorRole::Dim));
    row.add(clip_text(value, std::max(4, content.w - 17), ascii), make_style(role));
  };
  if (port != nullptr) {
    kv("Port", std::format(":{} / {}{}", port->port, port->udp ? "udp" : "tcp",
                           port->sockets > 1 ? std::format("  ({} sockets)", port->sockets)
                                             : std::string{}),
       ColorRole::Accent);
    const std::string bind = port_bind_label(*port);
    if (port->bind_any) {
      kv("Bind", bind + "  (exposed to the network)", ColorRole::Warn);
    } else if (port->bind_loopback) {
      kv("Bind", bind + "  (loopback only)", ColorRole::Good);
    } else {
      kv("Bind", bind.empty() ? std::string(dash(ascii)) : bind, ColorRole::Default);
    }
    kv("Project", port->cwd.empty() ? std::string(dash(ascii)) : port->cwd);
    if (port->mapped) {
      kv("Owner", std::format("{} (PID {})", port->process, port->pid.v));
    } else {
      kv("Owner", port->process + "  (ownership unreadable)", ColorRole::Warn);
    }
    kv("Parent", port->parent.empty() ? std::string(dash(ascii)) : port->parent);
    if (selected != nullptr && snapshot.processes.available()) {
      std::string children;
      int child_count = 0;
      int omitted = 0;
      for (const auto& process : (*snapshot.processes)->all) {
        if (process.ppid != selected->pid.v) continue;
        ++child_count;
        if (children.size() > 40) {
          ++omitted;
          continue;
        }
        if (!children.empty()) children += ", ";
        children += std::format("{} ({})", process.name, process.pid.v);
      }
      if (child_count > 0) {
        if (omitted > 0) children += std::format(" +{}", omitted);
        kv("Children", children);
      }
    }
    if (!port->service.empty()) kv("Service", port->service);
    if (!port->stop_command.empty()) {
      kv("Stop", port->stop_command, ColorRole::Warn);
    }
    kv("Connections", std::format("{} established \u00b7 {} time-wait \u00b7 {} close-wait",
                                  port->established, port->time_wait, port->close_wait),
       port->close_wait > 0 ? ColorRole::Warn : ColorRole::Default);
  }
  if (selected != nullptr) {
    if (port == nullptr) {
      kv("Process", std::format("{} (PID {})", selected->name, selected->pid.v));
    }
    kv("User / State", std::format("{} / {}", selected->user.empty() ? "?" : selected->user,
                                    proc_state(*selected)));
    kv("CPU / RAM", std::format("{} / {}", fmt_percent(selected->cpu_percent, ascii),
                                 fmt_compact_bytes(selected->rss.v)));
    kv("Open FDs", selected->fds.has_value() && selected->fd_limit.has_value()
                       ? fmt_ratio(*selected->fds, *selected->fd_limit, ascii)
                       : std::string(dash(ascii)),
       selected->fds.has_value() && selected->fd_limit.has_value() &&
               *selected->fd_limit > 0 && *selected->fds * 4 > *selected->fd_limit * 3
           ? ColorRole::Warn
           : ColorRole::Default);
    if (port == nullptr) {
      std::string ports;
      for (const auto& item : selected->ports) {
        if (!ports.empty()) ports += " ";
        ports += item;
        if (ports.size() > 60) break;
      }
      kv("Listening Port", ports.empty() ? "none" : ports,
         ports.empty() ? ColorRole::Dim : ColorRole::Accent);
    }
    if (port == nullptr && selected != nullptr && !state.inspect_cwd.empty() &&
        state.inspect_pid.v == selected->pid.v &&
        (state.inspect_starttime == 0 ||
         state.inspect_starttime == selected->starttime)) {
      kv("cwd", state.inspect_cwd);
    }
    kv("cgroup", selected->container.empty()
                     ? (selected->cgroup.empty() ? std::string(dash(ascii)) : selected->cgroup)
                     : selected->container);
    if (selected->cgroup_memory_current.has_value() ||
        selected->cgroup_mem_limit.has_value()) {
      const std::string used = selected->cgroup_memory_current.has_value()
                                   ? fmt_compact_bytes(selected->cgroup_memory_current->v)
                                   : std::string(dash(ascii));
      const std::string limit = selected->cgroup_mem_limit.has_value()
                                    ? fmt_compact_bytes(selected->cgroup_mem_limit->v)
                                    : std::string(dash(ascii));
      kv("cgroup memory", used + " / " + limit);
    }
    if (selected->cgroup_throttle_percent.has_value()) {
      kv("CPU throttled", std::format("{:.1f}%", *selected->cgroup_throttle_percent),
         *selected->cgroup_throttle_percent >= 5.0 ? ColorRole::Warn : ColorRole::Default);
    }
    kv("I/O", fmt_rate(selected->io_bps, ascii));
    if (selected->session_io_read.has_value() || selected->session_io_write.has_value()) {
      kv("Session I/O",
         std::format("R {} · W {}",
                     selected->session_io_read.has_value()
                         ? fmt_compact_bytes(*selected->session_io_read)
                         : std::string(dash(ascii)),
                     selected->session_io_write.has_value()
                         ? fmt_compact_bytes(*selected->session_io_write)
                         : std::string(dash(ascii))));
    }
    if (port == nullptr && selected->ppid > 0 && snapshot.processes.available()) {
      std::string pname = "?";
      for (const auto& p : (*snapshot.processes)->all) {
        if (p.pid.v == selected->ppid) {
          pname = p.name;
          break;
        }
      }
      kv("Parent", std::format("{} ({})", pname, selected->ppid));
    }
    if (snapshot.gpu_processes.available()) {
      for (const auto& gp : *snapshot.gpu_processes) {
        if (gp.pid.v != selected->pid.v) continue;
        std::string ginfo = gp.gpu_name.empty() ? gp.type : gp.gpu_name;
        if (gp.engine_percent.has_value()) ginfo += std::format(" · {:.1f}%", *gp.engine_percent);
        if (gp.vram_bytes.has_value()) ginfo += " · " + fmt_compact_bytes(*gp.vram_bytes);
        kv("GPU", ginfo);
        break;
      }
    }
    if (state.focus == PanelId::Processes && state.lens == Lens::Apps) {
      int grp_count = 0;
      double grp_cpu = 0.0;
      std::uint64_t grp_rss = 0;
      for (const auto& p : (*snapshot.processes)->all) {
        if (!p.kernel_thread && p.name == selected->name) {
          ++grp_count;
          grp_cpu += p.cpu_percent.value_or(0.0);
          grp_rss += p.rss.v;
        }
      }
      if (grp_count > 1) {
        kv("App group", std::format("{} procs · {:.1f}% CPU · {}", grp_count, grp_cpu,
                                    fmt_compact_bytes(grp_rss)));
      }
    }
  }
  if (y + 2 < content.y + content.h - 1) {
    ++y;
    put(frame, content.x, y++, content.w, "COMMAND", make_style(ColorRole::Accent), ascii);
    std::string command;
    // An explicit Inspect reads the command line on demand and is fresher than
    // the cached port-context copy; fall back to the cache if that read failed.
    if (selected != nullptr && state.inspect_pid.v == selected->pid.v &&
        (state.inspect_starttime == 0 ||
         state.inspect_starttime == selected->starttime) &&
        !state.inspect_command.empty()) {
      command = state.inspect_command;
    } else if (port != nullptr && !port->cmdline.empty()) {
      command = port->cmdline;
    }
    if (command.empty()) {
      if (y < content.y + content.h - 1) {
        put(frame, content.x, y++, content.w, "\u2014 (permission denied or unavailable)",
            make_style(ColorRole::Dim), ascii);
      }
    } else {
      for (const auto& wrapped : wrap_text(command, content.w)) {
        if (y >= content.y + content.h - 1) break;
        put(frame, content.x, y++, content.w, wrapped, make_style(ColorRole::Dim), ascii);
      }
    }
  }
  put(frame, content.x, content.y + content.h - 1, content.w, "[x] signal  [Esc] close",
      make_style(ColorRole::Dim), ascii);
}

void draw_toast(Frame& frame, const Box& area, const CockpitState& state, bool ascii) {
  if (state.toast.empty()) return;
  const int width = std::min(area.w - 2, display_width(state.toast) + 4);
  const int x = area.x + (area.w - width) / 2;
  const int y = area.y + area.h - 1;
  frame.fill_rect(x, y, width, 1, make_style(ColorRole::Default, ColorRole::Selected));
  put(frame, x + 2, y, width - 4, state.toast, make_style(ColorRole::Bright, ColorRole::Selected),
      ascii);
}
}  // namespace render_internal

using namespace render_internal;

std::string cockpit_help_text() {
  return
      "# NAVIGATION (ALL PANELS)\n"
      "Tab / Shift+Tab       cycle panel focus\n"
      "g + c/u/m/s/n/p/t     jump to a panel\n"
      "Up/Down or j/k        move in a core/process/port list\n"
      "d / u                 page down / page up\n"
      "Left/Right            core cursor; in Workloads cycle lens\n"
      "h / l                 Apps lens: collapse / expand a group\n"
      "[ / ] or Shift+H/L    cycle lens, CPU view, or replay offset\n"
      "z                     zoom the focused panel (Esc restores)\n"
      "Enter                 expand group; else zoom/Inspect\n"
      "1-4                   switch workspace\n"
      "Esc                   step back: modal, drawer, filter, lock, zoom\n"
      "\n"
      "# TRIAGE & ACTIONS\n"
      "/ or Ctrl+F           universal filter\n"
      ": or Ctrl+P           command palette\n"
      "e / i                 explain / inspect drawer\n"
      "a                     toggle hidden mounts, interfaces, and system ports\n"
      "x then t/s/K          SIGTERM / stop-or-resume / SIGKILL (or Smart Free on Ports)\n"
      "p                     time-travel replay\n"
      "b / t / ?             baseline / theme / help\n"
      "Space                 pause or resume\n"
      "s                     next sort column (workloads)\n"
      "q or Ctrl+C           quit when no modal is open\n";
}

std::span<const PaletteCommand> palette_commands() {
  static constexpr PaletteCommand kCommands[] = {
      {PaletteAction::Theme, "Cycle theme (Dark Cockpit / Light / TTY-16)", "t"},
      {PaletteAction::Baseline, "Toggle baseline diff", "b"},
      {PaletteAction::Replay, "Toggle time-travel replay", "p"},
      {PaletteAction::Explain, "Open the explain drawer", "e"},
      {PaletteAction::Inspect, "Inspect the selected process", "i"},
      {PaletteAction::Signal, "Signal the selected process", "x"},
      {PaletteAction::Kernel, "Toggle kernel threads", ":kernel"},
      {PaletteAction::Hidden, "Toggle hidden mounts and interfaces", ":all"},
      {PaletteAction::Quit, "Quit", "q"},
  };
  return kCommands;
}

std::string cockpit_explain_text(const Snapshot& snapshot, bool ascii) {
  std::string out;
  const auto add = [&out](std::string_view name, const auto& metric, std::string detail) {
    if (metric.available()) {
      out += std::format("{:<12} available", name);
      if (!detail.empty()) out += std::format(" \u00b7 {}", detail);
      out += '\n';
    } else {
      out += std::format("{:<12} {} ({})\n", name, to_string(metric.why()),
                         metric.source().path);
    }
  };
  add("SYSTEM", snapshot.system,
      snapshot.system.available() && !snapshot.system->hostname.empty()
          ? snapshot.system->hostname
          : "");
  add("CPU", snapshot.cpu,
      snapshot.cpu.available() ? std::format("{} cores", snapshot.cpu->logical_cores) : "");
  add("MEMORY", snapshot.mem,
      snapshot.mem.available()
          ? std::format("{:.1f}/{:.1f} GiB",
                        static_cast<double>(snapshot.mem->used.v) / 1073741824.0,
                        static_cast<double>(snapshot.mem->total.v) / 1073741824.0)
          : "");
  add("DISKS", snapshot.disks,
      snapshot.disks.available()
          ? std::format("{} filesystems{}", snapshot.disks->size(),
                        [&snapshot] {
                          int hidden = 0;
                          for (const auto& disk : *snapshot.disks) {
                            if (disk.hidden_default) ++hidden;
                          }
                          return hidden > 0 ? std::format(" ({} hidden)", hidden) : std::string{};
                        }())
          : "");
  add("NETWORK", snapshot.net,
      snapshot.net.available() ? std::format("{} interfaces", snapshot.net->size()) : "");
  add("PROCESSES", snapshot.processes,
      snapshot.processes.available()
          ? std::format("{} scanned \u00b7 {} dropped \u00b7 age {}ms",
                        (*snapshot.processes)->total, (*snapshot.processes)->dropped,
                        snapshot.processes_age.count())
          : "");
  add("SENSORS", snapshot.sensors,
      snapshot.sensors.available()
          ? std::format("{} temps \u00b7 {} fans{}", snapshot.sensors->temps.size(),
                        snapshot.sensors->fans.size(),
                        snapshot.sensors->battery.has_value() ? " \u00b7 battery" : "")
          : "");
  add("GPU", snapshot.gpus,
      snapshot.gpus.available() ? std::format("{} adapters", snapshot.gpus->size()) : "");
  add("PRESSURE", snapshot.pressure,
      snapshot.pressure.available()
          ? std::format("cpu {} \u00b7 mem {} \u00b7 io {}",
                        fmt_percent(snapshot.pressure->cpu_some_avg10, ascii),
                        fmt_percent(snapshot.pressure->memory_full_avg10, ascii),
                        fmt_percent(snapshot.pressure->io_full_avg10, ascii))
          : "");
  add("ENVIRONMENT", snapshot.environment,
      snapshot.environment.available() ? snapshot.environment->detail : "");
  out += '\n';
  out += std::format("window {}ms \u00b7 process age {}ms \u00b7 sensor age {}ms\n",
                     snapshot.window.count(), snapshot.processes_age.count(),
                     snapshot.sensors_age.count());
  if (snapshot.cpu.available()) {
    int no_rate = 0;
    for (const auto& core : snapshot.cpu->cores) {
      if (!core.percent.has_value()) ++no_rate;
    }
    if (no_rate > 0) out += std::format("{} cores have no rate window yet\n", no_rate);
    if (snapshot.cpu->frequency_why.has_value()) {
      out += std::format("frequency: {}\n", to_string(*snapshot.cpu->frequency_why));
    }
  }
  if (snapshot.processes.available()) {
    int no_cpu = 0;
    double sum_proc_cpu = 0.0;
    for (const auto& process : (*snapshot.processes)->all) {
      if (!process.cpu_percent.has_value()) ++no_cpu;
      else sum_proc_cpu += *process.cpu_percent;
    }
    if (no_cpu > 0) out += std::format("{} processes have no CPU rate yet\n", no_cpu);
    if (snapshot.cpu.available() && snapshot.cpu->total_percent.has_value() &&
        snapshot.cpu->logical_cores > 0) {
      const double host_core_cpu =
          *snapshot.cpu->total_percent * static_cast<double>(snapshot.cpu->logical_cores);
      const double gap = host_core_cpu - sum_proc_cpu;
      if (gap >= 25.0) {
        out += std::format(
            "burst/exited: ~{:.0f}% core-CPU from short-lived tasks between scans\n", gap);
      }
    }
  }
  for (const auto& failure : snapshot.failing) {
    out += std::format("down: {} \u00b7 {} \u00b7 since {}\n", failure.name,
                       to_string(failure.why), format_clock(failure.since));
  }
  return out;
}
}  // namespace vt
