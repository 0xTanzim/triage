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
#include <ranges>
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
void draw_topbar(Frame& frame, const Box& box, const Snapshot& snapshot,
                 const CockpitState& state, const Diagnosis& diagnosis, bool ascii) {
  if (box.w < 20 || box.h <= 0) return;
  frame.fill_rect(box.x, box.y, box.w, box.h, make_style(ColorRole::Default, ColorRole::Elevated));
  const Style brand = make_style(ColorRole::Bright, ColorRole::Elevated, true);
  const Style sep = make_style(ColorRole::Ghost, ColorRole::Elevated);
  const Style muted = make_style(ColorRole::Dim, ColorRole::Elevated);
  const Style ghost = make_style(ColorRole::Dim, ColorRole::Elevated);
  const ColorRole health = diagnosis.level == HealthLevel::Critical
                               ? ColorRole::Critical
                               : diagnosis.level == HealthLevel::Warning ? ColorRole::Warn
                               : diagnosis.level == HealthLevel::Unknown ? ColorRole::Dim
                                                                         : ColorRole::Good;
  const Style health_style = make_style(health, ColorRole::Elevated, true);

  Pen left(frame, box.x + 1, box.y, box.w / 2, ascii);
  left.add("triage", brand);
  left.add(" \u2502 ", sep);
  if (snapshot.system.available() && !snapshot.system->hostname.empty()) {
    left.add(snapshot.system->hostname, muted);
    left.add(" \u2502 ", sep);
  }
  left.add(diagnosis.label, health_style);
  if (diagnosis.level == HealthLevel::Nominal) {
    // At narrow widths the verdict is the useful part; a clipped "CPU 9.0% M"
    // is worse than omitting the optional figures.
    if (box.w >= 100) {
      left.add("  ", muted);
      if (snapshot.cpu.available()) {
        left.add(std::format("CPU {}  ", fmt_percent(snapshot.cpu->total_percent, ascii)), muted);
      }
      if (snapshot.mem.available()) {
        left.add(std::format("MEM {:.0f}%", snapshot.mem->used_percent), muted);
      }
    }
  }
  // Right side. Visual order is badges -> PSI -> uptime -> clock; drawing
  // right-to-left keeps the clock pinned to the far right. PSI and uptime are
  // shed at the same widths the prototype hides them (.hide-sm/.hide-xs).
  struct Segment {
    std::string text;
    Style style;
  };
  std::vector<Segment> essential;
  if (!state.filter.empty()) {
    essential.push_back({"FILTER " + state.filter,
                         make_style(ColorRole::Accent, ColorRole::Elevated, true)});
  }
  if (state.zoom != PanelId::Canvas) {
    essential.push_back({"ZOOM [Esc]", make_style(ColorRole::Accent, ColorRole::Elevated, true)});
  }
  if (state.baseline) {
    essential.push_back({"DIFF", make_style(ColorRole::Accent, ColorRole::Elevated, true)});
  }
  if (state.replay) {
    essential.push_back({std::format("REPLAY -{}", fmt_replay_age(state.replay_age_seconds)),
                         make_style(ColorRole::Warn, ColorRole::Elevated, true)});
  }
  if (state.paused) {
    essential.push_back({"PAUSED", make_style(ColorRole::Warn, ColorRole::Elevated, true)});
  }
  if (!state.stale.empty()) {
    essential.push_back({"stale " + state.stale, make_style(ColorRole::Warn, ColorRole::Elevated)});
  }
  std::vector<Segment> optional;
  if (box.w >= 110 && snapshot.pressure.available()) {
    const auto psi = *snapshot.pressure;
    optional.push_back({"PSI", ghost});
    const auto add_psi = [&optional](std::string_view label, std::optional<double> value) {
      if (!value.has_value()) return;
      const ColorRole role = *value >= 15.0 ? (*value >= 30.0 ? ColorRole::Critical
                                                              : ColorRole::Warn)
                                            : ColorRole::Dim;
      optional.push_back({std::format("{}:{:.1f}%", label, *value),
                          make_style(role, ColorRole::Elevated)});
    };
    add_psi("C", psi.cpu_some_avg10);
    add_psi("M", psi.memory_full_avg10);
    add_psi("IO", psi.io_full_avg10);
  }
  if (box.w < 110 && snapshot.sensors.available()) {
    std::optional<double> hottest;
    for (const auto& temp : snapshot.sensors->temps) {
      if (temp.category != "CPU") continue;
      if (!hottest.has_value() || temp.celsius > *hottest) hottest = temp.celsius;
    }
    if (hottest.has_value()) {
      optional.push_back({"TEMP " + fmt_temp(hottest, ascii),
                          make_style(ColorRole::Warn, ColorRole::Elevated)});
    }
  }
  if (box.w >= 75 && snapshot.system.available() &&
      snapshot.system->uptime_seconds.has_value()) {
    if (!optional.empty()) optional.push_back({ascii ? "|" : "\u2502", sep});
    optional.push_back({fmt_uptime(*snapshot.system->uptime_seconds), muted});
  }
  Segment clock_segment;
  if (!state.clock.empty()) {
    if (box.w >= 90 && !optional.empty()) optional.push_back({ascii ? "|" : "\u2502", sep});
    clock_segment = {state.clock, ghost};
  }

  const int limit = box.w / 2 + box.w / 4;
  const auto width_of = [](const std::vector<Segment>& segments) {
    int total = 0;
    for (const auto& segment : segments) total += display_width(segment.text) + 1;
    return total;
  };
  int total = width_of(essential) + width_of(optional) + display_width(clock_segment.text) + 1;
  while (total > limit && !optional.empty()) {
    total -= display_width(optional.back().text) + 1;
    optional.pop_back();
  }
  std::vector<Segment> right = essential;
  right.insert(right.end(), optional.begin(), optional.end());
  if (!clock_segment.text.empty()) right.push_back(clock_segment);
  int x = box.x + box.w - 1;
  for (const auto& chip : std::views::reverse(right)) {
    const int w = display_width(chip.text);
    x -= w;
    if (x < box.x + box.w / 2) break;
    put(frame, x, box.y, w, chip.text, chip.style, ascii);
    --x;
  }
}

void draw_triage_bar(Frame& frame, const Box& box, const Diagnosis& diagnosis, bool ascii) {
  if (box.w < 20 || box.h <= 0) return;
  const ColorRole role = diagnosis.level == HealthLevel::Warning ||
                                 diagnosis.level == HealthLevel::Unknown
                             ? ColorRole::Warn
                             : ColorRole::Critical;
  frame.fill_rect(box.x, box.y, box.w, box.h, make_style(role, ColorRole::Elevated));
  const std::string actions = diagnosis.culprit.has_value()
                                  ? (box.w >= 100 ? "[f] focus culprit  [e] explain"
                                                  : "[f] focus  [e] explain")
                                  : "[e] explain";
  const int hint_width = display_width(actions);
  const int text_width = std::max(4, box.w - 2 - hint_width - 1);
  Pen pen(frame, box.x + 1, box.y, text_width, ascii);
  pen.add("[!] ", make_style(role, ColorRole::Elevated, true));
  pen.add(diagnosis.summary.empty() ? diagnosis.label : diagnosis.summary,
          make_style(ColorRole::Bright, ColorRole::Elevated));
  put_right(frame, box.x + 1, box.y, box.w - 2, actions,
            make_style(ColorRole::Dim, ColorRole::Elevated), ascii);
}

void draw_replay_bar(Frame& frame, const Box& box, const CockpitState& state, bool ascii) {
  if (box.w < 20 || box.h <= 0) return;
  frame.fill_rect(box.x, box.y, box.w, box.h, make_style(ColorRole::Warn, ColorRole::Elevated));
  Pen pen(frame, box.x + 1, box.y, box.w - 2, ascii);
  pen.add(ascii ? "|| TIME-TRAVEL REPLAY" : "\u23f8 TIME-TRAVEL REPLAY",
          make_style(ColorRole::Warn, ColorRole::Elevated, true));
  pen.add("  -" + fmt_replay_age(state.replay_age_seconds),
          make_style(ColorRole::Bright, ColorRole::Elevated));
  pen.add("  [/] scrub  [p] live", make_style(ColorRole::Dim, ColorRole::Elevated));
}

void draw_footer(Frame& frame, const Box& box, const CockpitState& state, bool ascii) {
  if (box.w < 20 || box.h <= 0) return;
  frame.fill_rect(box.x, box.y, box.w, box.h, make_style(ColorRole::Default, ColorRole::Elevated));
  const Style muted = make_style(ColorRole::Dim, ColorRole::Elevated);
  const Style key = make_style(ColorRole::Accent, ColorRole::Elevated, true);
  const bool compact_tabs = box.w < 90;
  Pen tabs(frame, box.x + 1, box.y, std::max(0, box.w - 2), ascii);
  const std::array<std::string_view, 4> full_names = {"Overview", "Workloads", "Hardware",
                                                      "I/O & Net"};
  const std::array<std::string_view, 4> short_names = {"Ov", "Wk", "Hw", "I/O"};
  const auto& names = compact_tabs ? short_names : full_names;
  for (int i = 0; i < 4; ++i) {
    const bool active = state.workspace == i + 1;
    tabs.add(" ", muted);
    tabs.add(std::format("[{}]", i + 1), active ? key : muted);
    tabs.add(std::string(" ") + std::string(names[static_cast<std::size_t>(i)]), active
                                                                                   ? make_style(ColorRole::Accent, ColorRole::Elevated, true)
                                                                                   : muted);
    tabs.add("  ", muted);
  }

  struct Hint {
    std::string_view key;
    std::string_view label;
  };
  std::vector<Hint> hints;
  const bool modal = state.help || state.palette || state.confirm || state.filter_prompt;
  if (state.help) {
    hints = {{"Esc", "close"}, {"j/k", "scroll"}};
  } else if (state.palette) {
    hints = {{"Enter", "run"}, {"Esc", "close"}};
  } else if (state.confirm) {
    hints = {{"t/s/K", "signal"}, {"Esc", "cancel"}};
  } else if (state.filter_prompt) {
    hints = {{"Enter", "apply"}, {"Esc", "clear"}};
  } else switch (state.focus) {
    case PanelId::Cpu:
      hints = {{"Tab", "panel"}, {"h/j/k/l", "core"}, {"[/]", "view"}, {"z", "zoom"},
               {"e", "explain"}, {"/", "filter"}};
      break;
    case PanelId::Gpu:
      if (state.workspace == 3 || state.zoom == PanelId::Gpu) {
        hints = {{"Tab", "panel"}, {"j/k", "GPU proc"}, {"x", "signal"}, {"i", "inspect"},
                 {"z", "zoom"}, {"e", "explain"}};
      } else {
        hints = {{"Tab", "panel"}, {"z", "zoom"}, {"e", "explain"}};
      }
      break;
    case PanelId::Memory:
      hints = {{"Tab", "panel"}, {"z", "zoom"}, {"b", "diff"}, {"e", "explain"}};
      break;
    case PanelId::Disk:
      // [4] storage workbench: the storage tree is one panel, so j/k belongs
      // to the active-I/O culprit list.
      hints = {{"Tab", "panel"}, {"j/k", "I/O proc"}, {"x", "signal"}, {"i", "inspect"},
               {"a", "all"}, {"z", "zoom"}, {"e", "explain"}, {"/", "filter"}};
      break;
    case PanelId::Network:
      hints = {{"Tab", "panel"}, {"z", "zoom"}, {"e", "explain"}};
      break;
    case PanelId::Thermals:
      if (state.workspace == 3 || state.zoom == PanelId::Thermals) {
        hints = {{"Tab", "panel"}, {"j/k", "scroll"}, {"/", "filter"}, {"z", "zoom"},
                 {"e", "explain"}};
      } else {
        hints = {{"Tab", "panel"}, {"3", "all sensors"}, {"z", "zoom"}, {"e", "explain"}};
      }
      break;
    case PanelId::Ports:
      if (state.port_lens == PortLens::Ifaces) {
        hints = {{"Tab", "panel"}, {"j/k", "iface"}, {"a", "all"}, {"[ ] / H L", "lens"},
                 {"z", "zoom"}, {"e", "explain"}, {"/", "filter"}};
      } else {
        hints = {{"Tab", "panel"}, {"j/k", "port"}, {"x", "free"}, {"i", "inspect"},
                 {"a", "all"}, {"[ ] / H L", "lens"}, {"z", "zoom"}, {"e", "explain"},
                 {"/", "filter"}};
      }
      break;
    default:
      if (state.lens == Lens::Ports) {
        hints = {{"Tab", "panel"}, {"j/k", "port"}, {"x", "free"}, {"i", "inspect"},
                 {"a", "all"}, {"[ ] / H L", "lens"}, {"/", "filter"}};
        break;
      }
      hints = {{"Tab", "panel"}, {"j/k", "select"}, {"[ ] / H L", "lens"}, {"Enter", "expand"},
               {"i", "inspect"}, {"x", "signal"}};
      if (state.lens != Lens::Tree) {
        hints.push_back({"s", "sort"});
      }
      hints.push_back({"/", "filter"});
      break;
  }
  // The hint region starts after the four workspace tabs. Movement hints stay
  // pinned at its left edge and help/quit at its right edge; the rest yield.
  if (box.w < 60) return;
  const int region_x = box.x + (compact_tabs ? 38 : 64);
  std::string primary;
  for (std::size_t i = 0; i < hints.size() && i < 2; ++i) {
    if (!primary.empty()) primary += "  ";
    primary += std::format("{} {}", hints[i].key, hints[i].label);
  }
  const int primary_w = display_width(primary);
  const int primary_end = region_x + primary_w;
  int x = box.x + box.w - 1;
  const auto draw_right = [&](std::string_view text) {
    const int w = display_width(text);
    if (x - w < primary_end + 2) return false;
    x -= w;
    put(frame, x, box.y, w, text, muted, ascii);
    x -= 2;
    return true;
  };
  if (!modal) {
    draw_right("q quit");
    draw_right("? help");
  }
  if (!modal && hints.size() > 2 && x > primary_end + 2) {
    for (auto it = hints.rbegin(); it != hints.rend() - 2; ++it) {
      const std::string text = std::format("{} {}", it->key, it->label);
      const int w = display_width(text);
      if (x - w < primary_end + 2) break;
      x -= w;
      put(frame, x, box.y, w, text, muted, ascii);
      x -= 2;
    }
  }
  if (region_x + primary_w < box.x + box.w) {
    put(frame, region_x, box.y, primary_w, primary, make_style(ColorRole::Dim, ColorRole::Elevated),
        ascii);
  }
}

void draw_xs_summary(Frame& frame, const Box& box, const Snapshot& snapshot, bool ascii) {
  if (box.w < 20 || box.h <= 0) return;
  frame.fill_rect(box.x, box.y, box.w, box.h, make_style(ColorRole::Default, ColorRole::Elevated));
  Pen pen(frame, box.x + 1, box.y, box.w - 2, ascii);
  const Style muted = make_style(ColorRole::Dim, ColorRole::Elevated);
  const Style value = make_style(ColorRole::Default, ColorRole::Elevated);
  pen.add("CPU ", muted);
  pen.add(snapshot.cpu.available() ? fmt_percent(snapshot.cpu->total_percent, ascii)
                                   : std::string(dash(ascii)),
          value);
  pen.add("  MEM ", muted);
  pen.add(snapshot.mem.available() ? std::format("{:.0f}%", snapshot.mem->used_percent)
                                    : std::string(dash(ascii)),
          value);
  pen.add("  TEMP ", muted);
  std::optional<double> hottest;
  if (snapshot.sensors.available()) {
    for (const auto& temp : snapshot.sensors->temps) {
      if (temp.category != "CPU") continue;
      if (!hottest.has_value() || temp.celsius > *hottest) hottest = temp.celsius;
    }
  }
  pen.add(fmt_temp(hottest, ascii), value);
}
}  // namespace render_internal

using namespace render_internal;

Breakpoint breakpoint_for(int width, int height) {
  if (width < 75 || height < 20) return Breakpoint::XS;
  if (width >= 160) return Breakpoint::XL;
  if (width >= 110) return Breakpoint::MD;
  return Breakpoint::SM;
}

bool panel_focusable(PanelId panel) { return panel_focus_index(panel) >= 0; }


std::vector<PanelId> focus_order(const CockpitPlan& plan) {
  std::vector<PanelId> order;
  for (const auto& region : plan.regions) {
    if (region.focus < 0) continue;
    if (std::find(order.begin(), order.end(), region.panel) == order.end()) {
      order.push_back(region.panel);
    }
  }
  std::sort(order.begin(), order.end(), [](PanelId a, PanelId b) {
    return panel_focus_index(a) < panel_focus_index(b);
  });
  return order;
}

const PanelRegion* region_at(const CockpitPlan& plan, int row, int column) {
  for (const auto& region : plan.regions) {
    if (row >= region.box.y && row < region.box.y + region.box.h &&
        column >= region.box.x && column < region.box.x + region.box.w) {
      return &region;
    }
  }
  return nullptr;
}

CockpitPlan plan_cockpit(int width, int height, const Snapshot& snapshot,
                         const CockpitState& state) {
  CockpitPlan plan;
  plan.bp = breakpoint_for(width, height);
  if (width < kMinCockpitWidth || height < kMinCockpitHeight) {
    plan.topbar = Box{0, 0, width, 1};
    plan.workspace = Box{0, 0, width, height};
    return plan;
  }
  plan.show_gpu = snapshot.gpus.available() && !snapshot.gpus->empty();
  plan.show_thermals =
      snapshot.sensors.available() &&
      (!snapshot.sensors->temps.empty() || snapshot.sensors->battery.has_value());

  plan.diagnosis = diagnose(snapshot);
  plan.has_triage = plan.diagnosis.level != HealthLevel::Nominal;
  plan.has_replay = state.replay;

  int y = 0;
  plan.topbar = Box{0, y++, width, 1};
  if (plan.has_triage) plan.triage = Box{0, y++, width, 1};
  if (plan.has_replay) plan.replay = Box{0, y++, width, 1};
  int bottom = height - 1;
  plan.footer = Box{0, bottom, width, 1};
  plan.has_bottom_bar = state.filter_prompt || state.go_pending;
  if (plan.has_bottom_bar) plan.bottom_bar = Box{0, --bottom, width, 1};
  plan.workspace = Box{0, y, width, std::max(0, bottom - y)};
  const Box ws = plan.workspace;

  const auto add = [&plan](PanelId panel, const Box& box) {
    if (box.w <= 0 || box.h <= 0) return;
    plan.regions.push_back(PanelRegion{panel, box, panel_focus_index(panel)});
  };

  if (state.zoom != PanelId::Canvas) {
    PanelId zoom = state.zoom;
    if (zoom == PanelId::Gpu && !plan.show_gpu) zoom = PanelId::Cpu;
    add(zoom, ws);
    return plan;
  }

  if (state.workspace == 2) {
    add(PanelId::Processes, ws);
    return plan;
  }
  if (state.workspace == 3) {
    if (ws.h >= 16) {
      int wanted_cpu = ws.h * 34 / 100;
      if (snapshot.cpu.available() && snapshot.cpu->logical_cores <= 16) {
        wanted_cpu = std::max(wanted_cpu, 4 + core_grid_rows(*snapshot.cpu, ws.w) + 3);
      }
      const int cpu_h = clamp_int(wanted_cpu, 9, std::max(9, ws.h - 10));
      add(PanelId::Cpu, Box{ws.x, ws.y, ws.w, cpu_h});
      const Box bottom_area{ws.x, ws.y + cpu_h, ws.w, ws.h - cpu_h};
      const auto cols = split_columns(bottom_area, {60, 40});
      add(PanelId::Thermals, cols[0]);
      add(plan.show_gpu ? PanelId::Gpu : PanelId::Topology, cols[1]);
    } else {
      add(PanelId::Cpu, ws);
    }
    return plan;
  }
  if (state.workspace == 4) {
    if (ws.w >= 90 && ws.h >= 8) {
      const auto cols = split_columns(ws, {50, 50});
      add(PanelId::Disk, cols[0]);
      add(PanelId::Ports, cols[1]);
    } else if (ws.h >= 8) {
      const auto rows = split_stacked(ws, {ws.h / 2, ws.h - ws.h / 2});
      add(PanelId::Disk, rows[0]);
      add(PanelId::Ports, rows[1]);
    } else {
      add(PanelId::Disk, ws);
    }
    return plan;
  }

  // Workspace 1: Overview.
  const auto overview_three_rows = [&] {
    const int cpu_w = (plan.show_gpu && ws.w >= 70) ? (ws.w - 1) * 66 / 100 : ws.w;
    int wanted_top = ws.h * 34 / 100;
    if (snapshot.cpu.available() && snapshot.cpu->logical_cores <= 16) {
      wanted_top = 4 + core_grid_rows(*snapshot.cpu, cpu_w) + (ws.h >= 28 ? 3 : 1);
    }
    if (plan.show_gpu && ws.h >= 28) {
      const int gpu_rows = 2 + static_cast<int>(snapshot.gpus->size()) * 3;
      wanted_top = std::max(wanted_top, gpu_rows);
    }
    const int top_cap = ws.h >= 28 ? std::max(10, ws.h * 28 / 100) : ws.h - 13;
    const int top_h = clamp_int(wanted_top, ws.h >= 28 ? 9 : 7, std::max(7, top_cap));

    int visible_disks = 0;
    if (snapshot.disks.available()) {
      for (const auto& d : *snapshot.disks) {
        if (state.show_hidden || !d.hidden_default) ++visible_disks;
      }
    }
    int wanted_mid = ws.h >= 34 ? 9 : 6;
    if (ws.h >= 34 && visible_disks >= 5) {
      wanted_mid = std::min(11, 3 + visible_disks);
    }
    const int mid_cap = ws.h >= 34 ? std::max(9, ws.h * 24 / 100) : std::max(6, ws.h - top_h - 7);
    const int mid_h = clamp_int(wanted_mid, ws.h >= 34 ? 8 : 6, std::max(6, mid_cap));
    const int bot_h = ws.h - top_h - mid_h;
    const Box top{ws.x, ws.y, ws.w, top_h};
    const Box mid{ws.x, ws.y + top_h, ws.w, mid_h};
    const Box bot{ws.x, ws.y + top_h + mid_h, ws.w, bot_h};
    if (plan.show_gpu && top.w >= 70) {
      const auto cols = split_columns(top, {66, 34});
      add(PanelId::Cpu, cols[0]);
      add(PanelId::Gpu, cols[1]);
    } else {
      add(PanelId::Cpu, top);
    }
    const auto mid_cols = split_columns(mid, {34, 33, 33});
    add(PanelId::Memory, mid_cols[0]);
    add(PanelId::Disk, mid_cols[1]);
    add(PanelId::Network, mid_cols[2]);
    if (plan.show_thermals && bot.w >= 100) {
      const auto bot_cols = split_columns(bot, {72, 28});
      add(PanelId::Processes, bot_cols[0]);
      add(PanelId::Thermals, bot_cols[1]);
    } else {
      add(PanelId::Processes, bot);
    }
  };
  const auto overview_sm = [&] {
    int wanted_cpu = ws.h * 38 / 100;
    if (snapshot.cpu.available() && snapshot.cpu->logical_cores <= 16) {
      wanted_cpu = 4 + core_grid_rows(*snapshot.cpu, ws.w) + 1;
    }
    const int cpu_h = clamp_int(wanted_cpu, 6, ws.h - 10);
    const int mid_h = clamp_int(6, 5, std::max(5, ws.h - cpu_h - 5));
    const int rest = ws.h - cpu_h - mid_h;
    add(PanelId::Cpu, Box{ws.x, ws.y, ws.w, cpu_h});
    const Box mid{ws.x, ws.y + cpu_h, ws.w, mid_h};
    const auto mid_cols = split_columns(mid, {50, 50});
    add(PanelId::Memory, mid_cols[0]);
    add(PanelId::Disk, mid_cols[1]);
    const int y2 = ws.y + cpu_h + mid_h;
    if (rest >= 7) {
      const int net_h = std::min(5, std::max(3, rest / 2));
      add(PanelId::Network, Box{ws.x, y2, ws.w, net_h});
      add(PanelId::Processes, Box{ws.x, y2 + net_h, ws.w, rest - net_h});
    } else {
      add(PanelId::Processes, Box{ws.x, y2, ws.w, rest});
    }
  };
  const auto overview_xs = [&] {
    // One summary line, then the workload table.
    add(PanelId::Processes, Box{ws.x, ws.y + (ws.h >= 2 ? 1 : 0), ws.w,
                                std::max(0, ws.h - (ws.h >= 2 ? 1 : 0))});
  };

  if (plan.bp == Breakpoint::XL || plan.bp == Breakpoint::MD) {
    if (ws.h >= 21) {
      overview_three_rows();
    } else if (ws.h >= 15) {
      overview_sm();
    } else {
      overview_xs();
    }
  } else if (plan.bp == Breakpoint::SM) {
    if (ws.h >= 15) {
      overview_sm();
    } else {
      overview_xs();
    }
  } else {
    overview_xs();
  }
  return plan;
}
}  // namespace vt
