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

namespace vt::render_internal {
namespace {
int core_position(const CpuSample& cpu, int index) {
  for (int i = 0; i < static_cast<int>(cpu.cores.size()); ++i) {
    if (cpu.cores[static_cast<std::size_t>(i)].index == index) return i;
  }
  return -1;
}

int draw_core_grid(Frame& frame, const PanelContent& area, const CpuSample& cpu,
                   int selected_core, bool ascii) {
  const int n = static_cast<int>(cpu.cores.size());
  if (n <= 0 || area.h <= 0) return 0;
  const int columns = clamp_int(area.w / 22, 1, 4);
  const int sep_total = columns - 1;
  const int cell_w = std::max(14, (area.w - sep_total) / columns);
  const bool show_temp = cell_w >= 26 &&
                         std::any_of(cpu.cores.begin(), cpu.cores.end(), [](const CoreSample& c) {
                           return c.temp_celsius.has_value();
                         });
  // Reserve prefix ("c00 " = 4 or "c100 " = 5), bar space (1), percent ("100.0%" = 6),
  // optional temp (" 58C" = 5), and right margin (1): 12/13 or 17/18 cells total.
  const int temp_reserve = show_temp ? 5 : 0;
  const int bar_w = cell_w - (n >= 100 ? 13 : 12) - temp_reserve;
  int drawn_rows = 0;
  for (int i = 0; i < n; ++i) {
    const int row = i / columns;
    const int col = i % columns;
    if (row >= area.h) break;
    const auto& core = cpu.cores[static_cast<std::size_t>(i)];
    const double pct = core.percent.value_or(0.0);
    const int x = area.x + col * (cell_w + 1);
    const int y = area.y + row;
    if (col > 0) {
      put(frame, x - 1, y, 1, line_v(ascii), make_style(ColorRole::Ghost), ascii);
    }
    const bool selected = core.index == selected_core;
    if (selected) {
      frame.fill_rect(x, y, cell_w - 1, 1, make_style(ColorRole::Default, ColorRole::Selected));
    }
    const ColorRole bg = selected ? ColorRole::Selected : ColorRole::Panel;
    Pen pen(frame, x, y, cell_w - 1, ascii);
    pen.add(pad_core(core.index, n), make_style(ColorRole::Dim, bg));
    pen.add(" ", make_style(ColorRole::Default, bg));
    if (bar_w >= 4) {
      draw_meter(frame, pen.col, y, bar_w, pct / 100.0,
                 pct >= 85.0 ? ColorRole::Critical : pct >= 65.0 ? ColorRole::Warn : ColorRole::Bar,
                 ascii, bg);
      pen.col += bar_w + 1;
    }
    pen.add(std::format("{:>6}", fmt_percent(core.percent, ascii)),
            make_style(core.percent.has_value() ? cpu_color(pct) : ColorRole::Dim, bg,
                       selected));
    if (show_temp) {
      const std::string t =
          core.temp_celsius.has_value()
              ? std::format(" {:>2.0f}{}", *core.temp_celsius, ascii ? "C" : "\u00b0")
              : std::string("    ");
      pen.add(t, make_style(core.temp_celsius.value_or(0.0) >= 85.0 ? ColorRole::Critical
                            : core.temp_celsius.value_or(0.0) >= 75.0 ? ColorRole::Warn
                                                                      : ColorRole::Dim,
                            bg));
    }
    drawn_rows = row + 1;
  }
  return drawn_rows;
}

std::string core_last_text(const CoreSample& core, bool ascii) {
  if (!core.last_pid.has_value()) return std::string(dash(ascii));
  return std::format("{} ({})", core.last_name.empty() ? "?" : core.last_name,
                     core.last_pid->v);
}

void draw_heatmap(Frame& frame, const PanelContent& area, const CpuSample& cpu,
                  const CockpitState& state, int rows, bool ascii) {
  const int n = static_cast<int>(cpu.cores.size());
  if (n <= 0 || rows <= 0) return;
  const int left_w = std::max(24, area.w * 62 / 100);
  const int right_x = area.x + left_w + 2;
  const int right_w = std::max(0, area.x + area.w - right_x);

  // Group by NUMA node when the kernel exposes it; otherwise draw chunks of
  // eight so the CCX/CCD pattern is visible on a uniform topology.
  const int label_w = 8;
  const int max_per_row = std::max(8, ((left_w - label_w - 2) / 2 / 8) * 8);
  std::vector<std::pair<std::string, std::vector<const CoreSample*>>> groups;
  if (cpu.numa_nodes.has_value() && *cpu.numa_nodes > 1) {
    std::vector<int> nodes;
    for (const auto& core : cpu.cores) {
      if (core.numa_node.has_value()) nodes.push_back(*core.numa_node);
    }
    std::sort(nodes.begin(), nodes.end());
    nodes.erase(std::unique(nodes.begin(), nodes.end()), nodes.end());
    for (const int node : nodes) {
      std::vector<const CoreSample*> all_node;
      for (const auto& core : cpu.cores) {
        if (core.numa_node.value_or(-1) == node) all_node.push_back(&core);
      }
      for (std::size_t off = 0; off < all_node.size(); off += static_cast<std::size_t>(max_per_row)) {
        const std::size_t end =
            std::min(all_node.size(), off + static_cast<std::size_t>(max_per_row));
        std::vector<const CoreSample*> chunk(all_node.begin() + static_cast<std::ptrdiff_t>(off),
                                             all_node.begin() + static_cast<std::ptrdiff_t>(end));
        const std::string lbl =
            off == 0 ? ("N" + std::to_string(node)) : ("N" + std::to_string(node) + "+");
        groups.emplace_back(lbl, std::move(chunk));
      }
    }
  }
  if (groups.empty()) {
    const int step = std::min(16, max_per_row);
    for (int start = 0; start < n; start += step) {
      std::vector<const CoreSample*> members;
      for (int i = start; i < std::min(n, start + step); ++i) {
        members.push_back(&cpu.cores[static_cast<std::size_t>(i)]);
      }
      groups.emplace_back("CCD" + std::to_string(start / step), std::move(members));
    }
  }

  int y = area.y;
  for (const auto& [label, members] : groups) {
    if (y >= area.y + rows) break;
    int total = 0;
    int present = 0;
    for (const auto* core : members) {
      if (!core->percent.has_value()) continue;
      total += static_cast<int>(*core->percent);
      ++present;
    }
    const bool complete = present == static_cast<int>(members.size()) && present > 0;
    const int avg = present > 0 ? total / present : 0;
    Pen pen(frame, area.x, y, label_w, ascii);
    pen.add(label, make_style(ColorRole::Dim));
    pen.add(complete ? std::format("{:>3}%", avg) : std::string("   ") + std::string(dash(ascii)),
            make_style(complete && avg >= 75 ? ColorRole::Warn : ColorRole::Dim));
    int x = area.x + label_w + 1;
    for (const auto* core : members) {
      if (x + 1 > area.x + left_w) break;
      const double pct = core->percent.value_or(0.0);
      const ColorRole heat =
          static_cast<ColorRole>(std::to_underlying(ColorRole::Heat0) + heat_bucket(pct));
      const bool cursor = core->index == state.selected_core;
      frame.at(x, y).style = Style{cursor ? ColorRole::Bright : ColorRole::Dim, heat, cursor};
      frame.at(x, y).set_sv(!core->percent.has_value()
                                ? dash(ascii)
                                : (cursor ? (ascii ? "#" : "\u258f") : " "));
      frame.at(x, y).width = 1;
      frame.at(x, y).continuation = false;
      x += 2;  // one cell per core plus a gap
    }
    ++y;
  }

  // Outlier column.
  int right_y = area.y;
  int pinned = 0;
  int idle = 0;
  for (const auto& core : cpu.cores) {
    if (!core.percent.has_value()) continue;
    if (*core.percent >= 90.0) ++pinned;
    if (*core.percent <= 5.0) ++idle;
  }
  if (right_w > 8 && right_y < area.y + rows) {
    Pen pin(frame, right_x, right_y++, right_w, ascii);
    pin.add("PINNED >=90%: ", make_style(ColorRole::Dim));
    pin.add(std::to_string(pinned), make_style(pinned > 0 ? ColorRole::Warn : ColorRole::Default));
    pin.add("  IDLE: ", make_style(ColorRole::Dim));
    pin.add(std::to_string(idle), make_style(ColorRole::Default));
    Pen title(frame, right_x, right_y++, right_w, ascii);
    title.add("TOP BUSY CORES", make_style(ColorRole::Dim));
    std::vector<const CoreSample*> sorted;
    sorted.reserve(cpu.cores.size());
    for (const auto& core : cpu.cores) sorted.push_back(&core);
    std::partial_sort(sorted.begin(),
                      sorted.begin() +
                          static_cast<std::ptrdiff_t>(std::min<std::size_t>(4, sorted.size())),
                      sorted.end(),
                      [](const CoreSample* a, const CoreSample* b) {
                        return a->percent.value_or(-1.0) > b->percent.value_or(-1.0);
                      });
    for (std::size_t i = 0; i < std::min<std::size_t>(4, sorted.size()) &&
                            right_y < area.y + rows;
         ++i) {
      const auto* core = sorted[i];
      const double pct = core->percent.value_or(0.0);
      Pen row(frame, right_x, right_y++, right_w, ascii);
      row.add(pad_core(core->index, n), make_style(ColorRole::Default));
      row.add(" " + fmt_percent(core->percent, ascii),
              make_style(core->percent.has_value() ? cpu_color(pct) : ColorRole::Dim));
      row.add(" " + fmt_ghz(core->mhz, ascii), make_style(ColorRole::Dim));
      row.add(" " + fmt_temp(core->temp_celsius, ascii),
              make_style(core->temp_celsius.value_or(0.0) > 88.0 ? ColorRole::Critical
                                                                 : ColorRole::Dim));
    }
  }
}

void draw_cpu_table(Frame& frame, const PanelContent& area, const CpuSample& cpu, bool ascii) {
  if (area.h < 2 || area.w < 60) return;
  const int n = static_cast<int>(cpu.cores.size());
  Pen header(frame, area.x, area.y, area.w, ascii);
  header.add("CORE  NUMA  TOTAL   USR   SYS   IOW  FREQ   TEMP  LAST", make_style(ColorRole::Dim));
  std::vector<const CoreSample*> sorted;
  sorted.reserve(cpu.cores.size());
  for (const auto& core : cpu.cores) sorted.push_back(&core);
  std::sort(sorted.begin(), sorted.end(), [](const CoreSample* a, const CoreSample* b) {
    return a->percent.value_or(0.0) > b->percent.value_or(0.0);
  });
  for (int i = 0; i < area.h - 1 && i < static_cast<int>(sorted.size()); ++i) {
    const auto* core = sorted[static_cast<std::size_t>(i)];
    const double pct = core->percent.value_or(0.0);
    Pen row(frame, area.x, area.y + 1 + i, area.w, ascii);
    row.add(pad_field(pad_core(core->index, n), 4, ascii), make_style(ColorRole::Default));
    row.add(pad_field("  N" + std::to_string(core->numa_node.value_or(0)), 5, ascii),
            make_style(ColorRole::Dim));
    const std::string total_text = fmt_percent(core->percent, ascii);
    const int total_pad = std::max(0, 5 - display_width(total_text));
    std::string total_field(static_cast<std::size_t>(total_pad), ' ');
    total_field += total_text;
    row.add("  " + total_field,
            make_style(core->percent.has_value() ? cpu_color(pct) : ColorRole::Dim));
    row.add("  " + fmt_percent(core->usr_percent, ascii), make_style(ColorRole::Dim));
    row.add("  " + fmt_percent(core->sys_percent, ascii), make_style(ColorRole::Dim));
    row.add("  " + fmt_percent(core->iow_percent, ascii), make_style(ColorRole::Dim));
    row.add("  " + fmt_ghz(core->mhz, ascii), make_style(ColorRole::Dim));
    row.add("  " + fmt_temp(core->temp_celsius, ascii), make_style(ColorRole::Dim));
    row.add("  " + core_last_text(*core, ascii), make_style(ColorRole::Dim));
  }
}

void draw_cpu_numeric(Frame& frame, const PanelContent& area, const CpuSample& cpu, bool ascii) {
  const int n = static_cast<int>(cpu.cores.size());
  if (n <= 0) return;
  const int cells_w = n >= 100 ? 15 : 14;
  const int columns = std::max(1, area.w / cells_w);
  for (int i = 0; i < n && i / columns < area.h; ++i) {
    const auto& core = cpu.cores[static_cast<std::size_t>(i)];
    const int col = i % columns;
    const int x = area.x + col * cells_w;
    const int y = area.y + i / columns;
    const double pct = core.percent.value_or(0.0);
    if (col > 0) {
      put(frame, x - 1, y, 1, line_v(ascii), make_style(ColorRole::Ghost), ascii);
    }
    Pen pen(frame, x, y, cells_w - 2, ascii);
    pen.add(pad_core(core.index, n) + " ", make_style(ColorRole::Dim));
    draw_meter(frame, pen.col, y, 4, pct / 100.0,
               pct >= 85.0 ? ColorRole::Critical : pct >= 65.0 ? ColorRole::Warn : ColorRole::Bar,
               ascii);
    pen.col += 4;
    pen.add(std::format(" {:>3.0f}%", pct), make_style(cpu_color(pct)));
  }
}
}  // namespace

void render_cpu(Frame& frame, const Box& box, const Snapshot& snapshot, const CockpitState& state,
                bool ascii, const Snapshot* baseline) {
  const bool focused = state.focus == PanelId::Cpu;
  std::string meta;
  if (snapshot.cpu.available()) {
    const auto& cpu = *snapshot.cpu;
    if (!cpu.model.empty()) meta = short_cpu_model(cpu.model);
    if (cpu.physical_cores.has_value()) {
      meta += (meta.empty() ? "" : " \u00b7 ");
      meta += std::format("{:d}C/{:d}T", *cpu.physical_cores, cpu.logical_cores);
    } else if (cpu.logical_cores > 0) {
      meta += (meta.empty() ? "" : " \u00b7 ");
      meta += std::format("{:d}T", cpu.logical_cores);
    }
    if (cpu.numa_nodes.has_value() && *cpu.numa_nodes > 1) {
      meta += std::format(" \u00b7 {}N", *cpu.numa_nodes);
    }
  }
  const PanelContent area = draw_panel(frame, box, "CPU", meta, focused, ascii);
  if (!snapshot.cpu.available()) {
    put(frame, area.x, area.y, area.w,
        std::format("CPU {} ({})", to_string(snapshot.cpu.why()), snapshot.cpu.source().path),
        make_style(ColorRole::Dim), ascii);
    return;
  }
  const auto& cpu = *snapshot.cpu;
  if (area.h <= 0) return;

  // Row 0: total, split, sparkline.
  Pen row(frame, area.x, area.y, area.w, ascii);
  row.add(std::format("{:.1f}%", cpu.total_percent.value_or(0.0)),
          make_style(ColorRole::Bright, ColorRole::Panel, true));
  row.add("  usr ", make_style(ColorRole::Dim));
  row.add(fmt_percent(cpu.usr_percent, ascii), make_style(ColorRole::Default));
  row.add(" sys ", make_style(ColorRole::Dim));
  row.add(fmt_percent(cpu.sys_percent, ascii), make_style(ColorRole::Default));
  row.add(" iow ", make_style(ColorRole::Dim));
  row.add(fmt_percent(cpu.iow_percent, ascii), make_style(ColorRole::Default));
  const bool show_steal =
      cpu.steal_percent.has_value() &&
      (*cpu.steal_percent >= 0.5 ||
       (snapshot.environment.available() && snapshot.environment->virtual_machine));
  if (show_steal) {
    row.add(" stl ", make_style(ColorRole::Dim));
    row.add(fmt_percent(cpu.steal_percent, ascii),
            make_style(*cpu.steal_percent >= 15.0 ? ColorRole::Critical
                       : *cpu.steal_percent >= 5.0 ? ColorRole::Warn
                                                   : ColorRole::Default));
  }
  if (baseline != nullptr && baseline->cpu.available() &&
      cpu.total_percent.has_value() && baseline->cpu->total_percent.has_value()) {
    const double delta = *cpu.total_percent - *baseline->cpu->total_percent;
    row.add("  d ", make_style(ColorRole::Dim));
    row.add(std::format("{:+.1f}%", delta),
            make_style(delta > 0.0 ? ColorRole::Warn : delta < 0.0 ? ColorRole::Good
                                                                  : ColorRole::Dim));
  }

  if (!state.cpu_history.empty() && area.h >= 2) {
    const int spark_w = std::min(24, std::max(8, area.w / 3));
    const int spark_x = area.x + area.w - spark_w;
    if (spark_x > row.col + 2) {
      std::vector<double> normalized(state.cpu_history.begin(), state.cpu_history.end());
      double low = 1.0;
      double high = 0.0;
      for (const double value : normalized) {
        low = std::min(low, value);
        high = std::max(high, value);
      }
      frame.sparkline(spark_x, area.y, spark_w, normalized, make_style(ColorRole::Accent), ascii);
    }
  }

  const int body_rows = area.h - 1;
  if (body_rows <= 0) return;
  const int n = static_cast<int>(cpu.cores.size());
  if (n > 16) {
    if (state.cpu_view == CpuView::Table) {
      draw_cpu_table(frame, PanelContent{area.x, area.y + 1, area.w, body_rows}, cpu, ascii);
    } else if (state.cpu_view == CpuView::Grid) {
      draw_cpu_numeric(frame, PanelContent{area.x, area.y + 1, area.w, body_rows}, cpu, ascii);
    } else if (body_rows >= 4) {
      draw_heatmap(frame, PanelContent{area.x, area.y + 1, area.w, body_rows - 1}, cpu, state,
                   body_rows - 1, ascii);
      // Telemetry strip for the selected core.
      const int position = core_position(cpu, state.selected_core);
      if (position >= 0) {
        const auto& core = cpu.cores[static_cast<std::size_t>(position)];
        const std::string line = std::format(
            "> Core {} (N{}): {:.0f}% (usr {} sys {} iow {}) \u00b7 {} \u00b7 {} \u00b7 last {}",
            core.index, core.numa_node.value_or(0),
            core.percent.value_or(0.0), fmt_percent(core.usr_percent, ascii),
            fmt_percent(core.sys_percent, ascii), fmt_percent(core.iow_percent, ascii),
            fmt_ghz(core.mhz, ascii), fmt_temp(core.temp_celsius, ascii),
            core_last_text(core, ascii));
        put(frame, area.x, area.y + area.h - 1, area.w, line, make_style(ColorRole::Dim), ascii);
      }
    } else {
      const auto busiest = std::max_element(cpu.cores.begin(), cpu.cores.end(),
                                            [](const CoreSample& a, const CoreSample& b) {
                                              return a.percent.value_or(0.0) <
                                                     b.percent.value_or(0.0);
                                            });
      int pinned = 0;
      for (const auto& core : cpu.cores) {
        if (core.percent.value_or(0.0) >= 90.0) ++pinned;
      }
      const std::string summary = std::format(
          "{} cores {} pinned >=90% \u00b7 busiest {} {:.0f}% \u00b7 [/] view",
          cpu.logical_cores, pinned,
          busiest != cpu.cores.end() ? pad_core(busiest->index, n) : std::string("?"),
          busiest != cpu.cores.end() ? busiest->percent.value_or(0.0) : 0.0);
      put(frame, area.x, area.y + 1, area.w, summary, make_style(ColorRole::Dim), ascii);
    }
  } else {
    const int grid_rows = core_grid_rows(cpu, area.w);
    const int top_pad = body_rows >= grid_rows + 3 ? 1 : 0;
    const int used =
        draw_core_grid(frame, PanelContent{area.x, area.y + 1 + top_pad, area.w, body_rows - top_pad},
                       cpu, state.selected_core, ascii);
    const int position = core_position(cpu, state.selected_core);
    if (position >= 0 && top_pad + used < body_rows) {
      const auto& core = cpu.cores[static_cast<std::size_t>(position)];
      const std::string line = std::format(
          "> Core {} (N{}): {:.0f}% (usr {} sys {} iow {}) \u00b7 {} \u00b7 {} \u00b7 last {}",
          core.index, core.numa_node.value_or(0), core.percent.value_or(0.0),
          fmt_percent(core.usr_percent, ascii), fmt_percent(core.sys_percent, ascii),
          fmt_percent(core.iow_percent, ascii), fmt_ghz(core.mhz, ascii),
          fmt_temp(core.temp_celsius, ascii), core_last_text(core, ascii));
      const int footer_gap = (top_pad + used + 1 < body_rows) ? 1 : 0;
      put(frame, area.x, area.y + 1 + top_pad + used + footer_gap, area.w, line,
          make_style(ColorRole::Dim), ascii);
    }
  }
}

void render_gpu(Frame& frame, const Box& box, const Snapshot& snapshot, const CockpitState& state,
                bool ascii) {
  const bool focused = state.focus == PanelId::Gpu;
  const int count = snapshot.gpus.available() ? static_cast<int>(snapshot.gpus->size()) : 0;
  const bool workbench = state.workspace == 3 || state.zoom == PanelId::Gpu;
  const std::string meta = workbench && snapshot.gpu_processes.available()
                               ? std::format("{} adapter{} · j/k proc · x signal", count,
                                             count == 1 ? "" : "s")
                               : (count > 0 ? std::format("{} adapter{}", count,
                                                          count == 1 ? "" : "s")
                                            : std::string("not detected"));
  const PanelContent area = draw_panel(frame, box, "GPU", meta, focused, ascii);
  if (!snapshot.gpus.available()) {
    put(frame, area.x, area.y, area.w,
        std::format("GPU {} ({})", to_string(snapshot.gpus.why()), snapshot.gpus.source().path),
        make_style(ColorRole::Dim), ascii);
    return;
  }
  int y = area.y;
  const int bottom = area.y + area.h;
  bool dgpu_awake_on_battery = false;
  const bool on_battery = snapshot.sensors.available() && snapshot.sensors->battery.has_value() &&
                          snapshot.sensors->battery->state == "Discharging";
  const bool space_between =
      !workbench && snapshot.gpus->size() > 1 &&
      area.h >= static_cast<int>(snapshot.gpus->size()) * 3 - 1;
  for (std::size_t gi = 0; gi < snapshot.gpus->size(); ++gi) {
    const auto& gpu = (*snapshot.gpus)[gi];
    if (gi > 0 && space_between && y < bottom) ++y;
    if (y + 1 >= bottom) break;
    const std::string name = gpu.model_known && !gpu.model.empty()
                                 ? gpu.model
                                 : (gpu.vendor.empty() ? gpu.device_id : gpu.vendor);
    if (on_battery && gpu.vendor == "NVIDIA" && gpu.power_state == "D0") {
      dgpu_awake_on_battery = true;
    }
    Pen head(frame, area.x, y++, area.w, ascii);
    head.add(name, make_style(ColorRole::Default, ColorRole::Panel, workbench));
    if (workbench) {
      std::string tag;
      if (!gpu.driver.empty()) tag += " [" + gpu.driver + "]";
      if (gpu.pstate.has_value()) tag += std::format(" P{}", *gpu.pstate);
      else if (!gpu.power_state.empty()) tag += " " + gpu.power_state;
      if (gpu.pcie_gen.has_value() && gpu.pcie_width.has_value()) {
        tag += std::format(" Gen{}x{}", *gpu.pcie_gen, *gpu.pcie_width);
      }
      if (!tag.empty()) head.add(tag, make_style(ColorRole::Dim));
    }
    std::string right;
    if (gpu.temp_celsius.has_value()) {
      right += fmt_temp(gpu.temp_celsius, ascii);
      if (gpu.power_watts.has_value()) {
        right += std::format(" \u00b7 {:.0f}W", *gpu.power_watts);
        if (workbench && gpu.power_limit_watts.has_value()) {
          right += std::format("/{:.0f}W", *gpu.power_limit_watts);
        }
      }
    }
    if (!right.empty()) {
      head.right(right, make_style(gpu.temp_celsius.value_or(0.0) > 80.0 ? ColorRole::Critical
                                                                       : ColorRole::Default));
    }
    Pen util(frame, area.x, y++, area.w, ascii);
    if (gpu.util_percent.has_value()) {
      util.add("UTIL ", make_style(ColorRole::Dim));
      const int bar_w = clamp_int(area.w - 30, 4, std::max(6, area.w / 3));
      draw_meter(frame, util.col, util.y, bar_w, *gpu.util_percent / 100.0,
                 *gpu.util_percent > 85.0 ? ColorRole::Warn : ColorRole::Bar, ascii);
      util.col += bar_w + 1;
      util.add(fmt_percent(gpu.util_percent, ascii), make_style(ColorRole::Default));
    } else if (gpu.freq_mhz.has_value()) {
      // i915 reports a real GT frequency but no busyness percentage. Showing
      // the frequency beats drawing a 0% bar for an absent measurement.
      util.add("FREQ ", make_style(ColorRole::Dim));
      if (workbench && gpu.min_freq_mhz.has_value() && gpu.max_freq_mhz.has_value()) {
        util.add(std::format("{:.0f} MHz ({:.0f}-{:.0f})", *gpu.freq_mhz, *gpu.min_freq_mhz,
                             *gpu.max_freq_mhz),
                 make_style(ColorRole::Default));
      } else {
        util.add(std::format("{:.0f} MHz", *gpu.freq_mhz), make_style(ColorRole::Default));
      }
    } else {
      util.add("UTIL ", make_style(ColorRole::Dim));
      util.add(std::string(dash(ascii)), make_style(ColorRole::Dim));
    }
    if (gpu.vram_used_mb.has_value() && gpu.vram_total_mb.has_value() &&
        *gpu.vram_total_mb > 0.0) {
      util.add("  " + gpu.memory_label + " ", make_style(ColorRole::Dim));
      util.add(std::format("{:.1f}/{:.1f}G", *gpu.vram_used_mb / 1024.0,
                           *gpu.vram_total_mb / 1024.0),
               make_style(ColorRole::Default));
      util.add(std::format(" ({:.0f}%)", *gpu.vram_used_mb / *gpu.vram_total_mb * 100.0),
               make_style(ColorRole::Dim));
    } else {
      util.add("  " + gpu.memory_label + " ", make_style(ColorRole::Dim));
      util.add("shared", make_style(ColorRole::Dim));
    }
    if (workbench && y < bottom &&
        (gpu.freq_mhz.has_value() || gpu.mem_freq_mhz.has_value() ||
         gpu.mem_util_percent.has_value() || gpu.enc_util_percent.has_value() ||
         !gpu.throttle_reason.empty())) {
      std::string det;
      if (gpu.util_percent.has_value() && gpu.freq_mhz.has_value()) {
        det += std::format("GFX {:.0f}", *gpu.freq_mhz);
        if (gpu.max_freq_mhz.has_value()) det += std::format("/{:.0f}", *gpu.max_freq_mhz);
        det += " MHz";
      }
      if (gpu.mem_freq_mhz.has_value()) {
        if (!det.empty()) det += " · ";
        det += std::format("MEM {:.0f} MHz", *gpu.mem_freq_mhz);
      }
      if (gpu.mem_util_percent.has_value()) {
        if (!det.empty()) det += " · ";
        det += std::format("MemCtrl {:.0f}%", *gpu.mem_util_percent);
      }
      if (gpu.enc_util_percent.has_value() || gpu.dec_util_percent.has_value()) {
        if (!det.empty()) det += " · ";
        det += std::format("Enc/Dec {:.0f}/{:.0f}%", gpu.enc_util_percent.value_or(0.0),
                           gpu.dec_util_percent.value_or(0.0));
      }
      if (!gpu.throttle_reason.empty()) {
        if (!det.empty()) det += " · ";
        det += "Throttle: " + gpu.throttle_reason;
      }
      if (!det.empty()) {
        put(frame, area.x, y++, area.w, det,
            make_style(gpu.throttle_reason.empty() ? ColorRole::Dim : ColorRole::Warn), ascii);
      }
    }
    if (workbench && y < bottom) ++y;
  }

  if (!workbench || y + 2 >= bottom) return;
  if (dgpu_awake_on_battery && snapshot.gpu_processes.available() &&
      !snapshot.gpu_processes->empty()) {
    put(frame, area.x, y++, area.w,
        "[!] Discrete GPU is awake (D0) while on battery",
        make_style(ColorRole::Warn), ascii);
  }
  draw_rule(frame, area.x, y++, area.w, ascii, "GPU PROCESSES");
  if (!snapshot.gpu_processes.available() || snapshot.gpu_processes->empty()) {
    put(frame, area.x, y, area.w,
        snapshot.gpu_processes.available() ? "no active GPU processes"
                                           : "GPU process list unavailable",
        make_style(ColorRole::Dim), ascii);
    return;
  }
  const int proc_w = std::max(10, area.w - 38);
  put(frame, area.x, y++, area.w,
      std::format("{:>7} {:<{}} {:<6} {:<4} {:>6} {:>7}", "PID", "PROCESS", proc_w, "TYPE",
                  "GPU", "UTIL", "VRAM"),
      make_style(ColorRole::Dim), ascii);
  const int list_rows = std::max(0, bottom - y);
  int sel_idx = 0;
  for (int i = 0; i < static_cast<int>(snapshot.gpu_processes->size()); ++i) {
    if ((*snapshot.gpu_processes)[static_cast<std::size_t>(i)].pid.v == state.selected_gpu_pid.v) {
      sel_idx = i;
      break;
    }
  }
  const int first = list_rows > 0 && sel_idx >= list_rows ? sel_idx - list_rows + 1 : 0;
  for (int i = 0; i < list_rows && first + i < static_cast<int>(snapshot.gpu_processes->size());
       ++i) {
    const auto& proc =
        (*snapshot.gpu_processes)[static_cast<std::size_t>(first) + static_cast<std::size_t>(i)];
    const bool selected = focused && proc.pid.v == state.selected_gpu_pid.v;
    const ColorRole bg = selected ? ColorRole::Selected : ColorRole::Panel;
    if (selected) {
      frame.fill_rect(area.x, y, area.w, 1, make_style(ColorRole::Default, bg, true));
    }
    Pen line(frame, area.x, y++, area.w, ascii);
    line.add(std::format("{:>7} ", proc.pid.v), make_style(ColorRole::Dim, bg));
    line.add(pad_field(proc.name.empty() ? "?" : proc.name, proc_w, ascii) + " ",
             make_style(ColorRole::Default, bg, selected));
    line.add(pad_field(proc.type.empty() ? "-" : proc.type, 6, ascii) + " ",
             make_style(ColorRole::Dim, bg));
    line.add(pad_field(proc.gpu_name.empty() ? "-" : proc.gpu_name, 4, ascii) + " ",
             make_style(ColorRole::Dim, bg));
    line.add(std::format("{:>6} ", fmt_percent(proc.engine_percent, ascii)),
             make_style(ColorRole::Default, bg));
    line.add(std::format("{:>7}", proc.vram_bytes.has_value()
                                      ? fmt_compact_bytes(*proc.vram_bytes)
                                      : std::string(dash(ascii))),
             make_style(ColorRole::Dim, bg));
  }
}

void render_memory(Frame& frame, const Box& box, const Snapshot& snapshot,
                   const CockpitState& state, bool ascii, const Snapshot* baseline) {
  const bool focused = state.focus == PanelId::Memory;
  std::string mem_meta;
  if (snapshot.mem.available()) {
    mem_meta = std::format("{:.0f}% used", snapshot.mem->used_percent);
    if (snapshot.mem->cgroup_limit.has_value() && snapshot.mem->cgroup_used.has_value()) {
      constexpr double kGib = 1024.0 * 1024.0 * 1024.0;
      mem_meta += std::format(" \u00b7 Ctr {:.1f}/{:.1f}G",
                              static_cast<double>(snapshot.mem->cgroup_used->v) / kGib,
                              static_cast<double>(snapshot.mem->cgroup_limit->v) / kGib);
    }
    if (baseline != nullptr && baseline->mem.available()) {
      const double delta = static_cast<double>(snapshot.mem->used.v) -
                           static_cast<double>(baseline->mem->used.v);
      mem_meta += std::format(" \u00b7 d {:+.1f}G", delta / (1024.0 * 1024.0 * 1024.0));
    }
  }
  const PanelContent area = draw_panel(frame, box, "MEMORY", mem_meta, focused, ascii);
  if (!snapshot.mem.available()) {
    put(frame, area.x, area.y, area.w,
        std::format("memory {} ({})", to_string(snapshot.mem.why()),
                    snapshot.mem.source().path),
        make_style(ColorRole::Dim), ascii);
    return;
  }
  const auto& mem = *snapshot.mem;
  if (area.h <= 0) return;
  const double total = static_cast<double>(mem.total.v);
  const double used = static_cast<double>(mem.used.v);
  const double cache = static_cast<double>(mem.cached.v);
  const double avail = static_cast<double>(mem.available.v);
  const double active = std::max(0.0, used - cache);
  const double used_frac = total > 0.0 ? used / total : 0.0;
  const double cache_frac = total > 0.0 ? std::min(used_frac, cache / total) : 0.0;
  const double active_frac = total > 0.0 ? std::min(1.0, active / total) : 0.0;
  const double avail_frac = total > 0.0 ? std::min(1.0, avail / total) : 0.0;
  constexpr double kGib = 1024.0 * 1024.0 * 1024.0;

  if (area.h >= 6) {
    const int bar_w = std::max(6, area.w - 26);
    auto mem_row = [&](int y, std::string_view label, double frac, ColorRole fill,
                       bool split, std::string_view right_text) {
      Pen row(frame, area.x, y, area.w, ascii);
      row.add(pad_field(label, 6, ascii), make_style(ColorRole::Dim));
      if (split) {
        draw_split_meter(frame, row.col, row.y, bar_w, used_frac, cache_frac, ascii);
      } else {
        draw_meter(frame, row.col, row.y, bar_w, frac, fill, ascii);
      }
      row.col += bar_w + 1;
      row.right(right_text, make_style(ColorRole::Default));
    };
    int y = area.y;
    mem_row(y++, "RAM", used_frac, ColorRole::Bar, true,
            std::format("{:>2.0f}%  {:.1f}/{:.1f}G", mem.used_percent, used / kGib, total / kGib));
    mem_row(y++, "Used", active_frac, ColorRole::Accent, false,
            std::format("{:>2.0f}%  {:.1f}G", active_frac * 100.0, active / kGib));
    mem_row(y++, "Cache", cache_frac, ColorRole::Dim, false,
            std::format("{:>2.0f}%  {:.1f}G", cache_frac * 100.0, cache / kGib));
    mem_row(y++, "Avail", avail_frac, ColorRole::Good, false,
            std::format("{:>2.0f}%  {:.1f}G", avail_frac * 100.0, avail / kGib));
    draw_rule(frame, area.x, y++, area.w, ascii);
    if (y < area.y + area.h) {
      if (mem.swap_total.v > 0) {
        const double swap_frac =
            static_cast<double>(mem.swap_used.v) / static_cast<double>(mem.swap_total.v);
        mem_row(y++, "Swap", swap_frac, severity_role(swap_frac * 100.0), false,
                std::format("{:>2.0f}%  {:.1f}/{:.1f}G", swap_frac * 100.0,
                            static_cast<double>(mem.swap_used.v) / kGib,
                            static_cast<double>(mem.swap_total.v) / kGib));
      } else {
        Pen row(frame, area.x, y++, area.w, ascii);
        row.add("Swap  disabled", make_style(ColorRole::Dim));
      }
    }
    if (y < area.y + area.h) {
      Pen row(frame, area.x, y++, area.w, ascii);
      row.add("SwIn ", make_style(ColorRole::Dim));
      const bool hot_swap = mem.swap_in_bps.value_or(0.0) > 10.0 * 1024.0 * 1024.0;
      row.add(fmt_rate(mem.swap_in_bps, ascii),
              make_style(hot_swap ? ColorRole::Critical : ColorRole::Dim));
    }
    return;
  }

  const int bar_w = std::max(10, area.w - 26);
  {
    Pen row(frame, area.x, area.y, area.w, ascii);
    row.add("RAM ", make_style(ColorRole::Dim));
    draw_split_meter(frame, row.col, row.y, bar_w, used_frac, cache_frac, ascii);
    row.col += bar_w + 1;
    row.add(std::format("{:.1f}/{:.1f}G", used / kGib, total / kGib),
            make_style(ColorRole::Default));
  }
  if (area.h >= 2) {
    Pen row(frame, area.x, area.y + 1, area.w, ascii);
    row.add("SWAP", make_style(ColorRole::Dim));
    row.add(" ", make_style(ColorRole::Default));
    if (mem.swap_total.v > 0) {
      const double swap_frac =
          static_cast<double>(mem.swap_used.v) / static_cast<double>(mem.swap_total.v);
      draw_meter(frame, row.col, row.y, bar_w, swap_frac, severity_role(swap_frac * 100.0), ascii);
      row.col += bar_w + 1;
      row.add(std::format("{:.1f}/{:.1f}G", static_cast<double>(mem.swap_used.v) / kGib,
                          static_cast<double>(mem.swap_total.v) / kGib),
              make_style(ColorRole::Default));
    } else {
      row.add("disabled", make_style(ColorRole::Dim));
    }
  }
  if (area.h >= 3) {
    Pen row(frame, area.x, area.y + 2, area.w, ascii);
    row.add(std::format("Avail {:.1f}G", avail / kGib), make_style(ColorRole::Dim));
    row.add(std::format("  Cache {:.1f}G", cache / kGib), make_style(ColorRole::Dim));
    row.add("  SwIn ", make_style(ColorRole::Dim));
    const bool hot_swap = mem.swap_in_bps.value_or(0.0) > 10.0 * 1024.0 * 1024.0;
    row.add(fmt_rate(mem.swap_in_bps, ascii),
            make_style(hot_swap ? ColorRole::Critical : ColorRole::Dim));
  }
}
}  // namespace vt::render_internal
