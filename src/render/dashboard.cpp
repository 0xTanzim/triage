#include "render/dashboard.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <format>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "domain/format.hpp"
#include "domain/text.hpp"
#include "render/theme.hpp"

namespace vt {
namespace {

std::string fit(std::string_view text, int width, bool ascii) {
  if (width <= 0) return {};
  return truncate_to_width(text, width, ascii ? "..." : "\u2026");
}

std::string pad(std::string_view text, int width, bool right, bool ascii) {
  if (width <= 0) return {};
  std::string fitted = fit(text, width, ascii);
  const int used = display_width(fitted);
  if (used >= width) return fitted;
  const std::string fill(static_cast<std::size_t>(width - used), ' ');
  return right ? fill + fitted : fitted + fill;
}

std::string joined(std::string_view text, std::string_view separator) {
  return std::string(text) + std::string(separator);
}

// Untrusted display text: mount points, interface names, sensor labels and
// user names all come from the system. Sanitise here, at the rendering
// boundary, never in the parsers: the JSON contract must carry exact bytes.
std::string clean(std::string_view text) { return sanitize_for_display(text); }

// An age only becomes worth showing once the value is visibly older than the
// tick; before that it is simply "this tick's value".
std::string age_text(std::chrono::milliseconds age) {
  if (age < std::chrono::milliseconds{1500}) return {};
  return format_duration(std::chrono::duration_cast<std::chrono::seconds>(age));
}

const FailingSection* failing_section(const Snapshot& snapshot, std::string_view name) {
  for (const auto& section : snapshot.failing) {
    if (section.name == name) return &section;
  }
  return nullptr;
}

// What a panel says when its source has no value: the em dash plus, once the
// source has been down long enough, when it went down and why.
std::string unavailable_text(const Snapshot& snapshot, std::string_view name, bool ascii) {
  const std::string dash = ascii ? "-" : std::string(kDash);
  if (const auto* section = failing_section(snapshot, name)) {
    return std::format("{}  down since {} ({})", dash, format_clock(section->since),
                       to_string(section->why));
  }
  return dash;
}

// Load severity shared by every gauge and value that has a "too much" notion:
// calm below 60%, attention up to 85%, trouble above.
ColorRole severity(double percent, ColorRole base) {
  if (percent >= 85.0) return ColorRole::Critical;
  if (percent >= 60.0) return ColorRole::Warn;
  return base;
}

void panel_title(Frame& frame, const Box& box, std::string_view title, std::string_view badge,
                 bool ascii, bool focused) {
  if (box.w < 4 || box.h < 2) return;
  // The focused panel takes the accent for both its border and its title: a
  // blue card among grey ones reads at a glance, where a white border did not.
  const ColorRole border = focused ? ColorRole::Accent : ColorRole::Border;
  frame.box(box.x, box.y, box.w, box.h, Style{border}, ascii);
  frame.put_text(box.x + 2, box.y, std::format(" {} ", title),
                 Style{focused ? ColorRole::Accent : ColorRole::Header, ColorRole::Default, true});
  const int badge_width = display_width(badge);
  if (badge_width > 0 && box.w > badge_width + 8) {
    frame.put_text(box.x + box.w - badge_width - 2, box.y, badge, Style{ColorRole::Dim});
  }
}

void header(Frame& frame, const Box& box, const Snapshot& snapshot, const DashboardState& state,
            bool ascii) {
  if (box.h < 1) return;
  frame.fill_rect(box.x, box.y, box.w, box.h,
                  Style{ColorRole::Header, ColorRole::Default, true});

  const std::string interval = state.interval;
  const int interval_width = display_width(interval);
  const bool show_interval = !interval.empty() && box.w > interval_width + 12;
  const int right_width = show_interval ? interval_width : 0;
  const int limit = std::max(8, box.w - 2 - (right_width > 0 ? right_width + 2 : 0));

  std::string left = "vitals";
  const auto append = [&left, limit](const std::string& segment) {
    if (segment.empty()) return;
    if (display_width(left) + 2 + display_width(segment) > limit) return;
    left += "  ";
    left += segment;
  };

  if (snapshot.system.available()) {
    const auto& system = *snapshot.system;
    append(sanitize_for_display(system.hostname));
    std::string os =
        sanitize_for_display(system.os_name.empty() ? system.kernel : system.os_name);
    // "Fedora Linux 44 (Workstation Edition)" truncates into "(Work..."; the
    // parenthetical is edition trivia, so drop it before fitting.
    if (const auto paren = os.find(" ("); paren != std::string::npos) os.resize(paren);
    append(fit(os, 24, true));
  }
  if (snapshot.cpu.available()) {
    const auto& cpu = *snapshot.cpu;
    // Load averages are optional: /proc/loadavg can be unreadable even though
    // /proc/stat worked. No reading means no segment, never "load 0.00".
    if (cpu.load1.has_value() && cpu.load5.has_value() && cpu.load15.has_value()) {
      append(std::format("load {:.2f} {:.2f} {:.2f}", *cpu.load1, *cpu.load5, *cpu.load15));
    }
  }
  if (snapshot.system.available() && snapshot.system->uptime_seconds.has_value()) {
    append(std::format("up {}",
                       format_duration(std::chrono::seconds{
                           static_cast<std::int64_t>(*snapshot.system->uptime_seconds)})));
  }

  frame.put_text(box.x + 1, box.y, fit(left, limit, ascii),
                 Style{ColorRole::Header, ColorRole::Default, true});
  if (show_interval) {
    frame.put_text(box.x + box.w - interval_width - 1, box.y, interval, Style{ColorRole::Dim});
  }
}

// One-row form used when the terminal is too short for a full panel. The title
// stays, the box does not.
void compact_panel(Frame& frame, const Box& box, std::string_view title, const std::string& body,
                   bool ascii, bool focused) {
  if (box.h < 1) return;
  frame.fill_rect(box.x, box.y, box.w, 1, Style{ColorRole::Default});
  const auto style = Style{focused ? ColorRole::Accent : ColorRole::Header, ColorRole::Default,
                           true};
  frame.put_text(box.x, box.y, std::format(" {} ", title), style);
  frame.put_text(box.x + static_cast<int>(title.size()) + 2, box.y,
                 fit(body, box.w - static_cast<int>(title.size()) - 4, ascii),
                 Style{ColorRole::Default});
}

// Pseudo-filesystems that are noise for a capacity view.
bool mount_visible(const DiskSample& d) {
  return d.fstype != "squashfs" && d.fstype != "selinuxfs" && d.fstype != "nsfs" &&
         d.fstype != "rpc_pipefs" && d.fstype.rfind("fuse.", 0) != 0;
}

int mount_row_count(const std::vector<DiskSample>& disks) {
  int count = 0;
  for (const auto& d : disks) {
    if (mount_visible(d)) ++count;
  }
  return count;
}

int iface_row_count(const std::vector<NetSample>& ifaces) {
  int count = 0;
  for (const auto& n : ifaces) {
    if (n.name != "lo") ++count;
  }
  return count;
}

std::string disk_summary(const std::vector<DiskSample>& disks) {
  std::string out;
  int shown = 0;
  for (const auto& d : disks) {
    if (shown == 4) break;
    if (!mount_visible(d)) continue;
    if (!out.empty()) out += "  ";
    out += std::format("{} {:.0f}%", clean(d.mount_point), d.use_percent);
    ++shown;
  }
  return out;
}

std::string net_summary(const std::vector<NetSample>& ifaces, bool ascii) {
  std::string out;
  int shown = 0;
  for (const auto& n : ifaces) {
    if (n.name == "lo") continue;
    if (shown == 4) break;
    if (!out.empty()) out += "  ";
    const std::string rx = n.rx_bps.has_value() ? format_rate(BytesPerSec{*n.rx_bps}) : "-";
    const std::string tx = n.tx_bps.has_value() ? format_rate(BytesPerSec{*n.tx_bps}) : "-";
    out += ascii ? std::format("{} rx {} tx {}", clean(n.name), rx, tx)
                 : std::format("{} \u2193{} \u2191{}", clean(n.name), rx, tx);
    ++shown;
  }
  return out;
}

const CoreSample* find_core(const CpuSample& cpu, int index) {
  const auto it = std::lower_bound(
      cpu.cores.begin(), cpu.cores.end(), index,
      [](const CoreSample& core, int value) { return core.index < value; });
  if (it == cpu.cores.end() || it->index != index) return nullptr;
  return &*it;
}

std::string format_mhz(const std::optional<double>& mhz) {
  if (!mhz.has_value()) return "--";
  if (*mhz >= 1000.0) return std::format("{:.1f}G", *mhz / 1000.0);
  return std::format("{:.0f}M", *mhz);
}

std::string_view heat_glyph(double percent, bool ascii) {
  static constexpr std::string_view kUnicode[] = {
      "\u2581", "\u2582", "\u2583", "\u2584", "\u2585", "\u2586", "\u2587", "\u2588"};
  static constexpr std::string_view kAscii = ".:-=+*#@";
  const int level =
      std::clamp(static_cast<int>(percent / 100.0 * 8.0), 0, 7);
  return ascii ? std::string_view(kAscii.data() + level, 1) : kUnicode[level];
}

int core_label_width(const CpuSample& cpu) {
  int max_index = 0;
  for (const auto& core : cpu.cores) max_index = std::max(max_index, core.index);
  int digits = 1;
  while (max_index >= 10) {
    max_index /= 10;
    ++digits;
  }
  return 1 + digits;
}

void draw_cpu_cells(Frame& frame, const Box& box, const CpuSample& cpu, const CpuLayout& layout,
                    bool ascii) {
  constexpr int kGap = 1;
  constexpr int kBarWidth = 4;
  constexpr int kPercentWidth = 4;
  constexpr int kFreqWidth = 5;
  const int label_width = core_label_width(cpu);
  const int stride = layout.cell_width + kGap;
  for (int row = 0; row < layout.rows; ++row) {
    for (int column = 0; column < layout.columns; ++column) {
      const auto position = static_cast<std::size_t>(row * layout.columns + column);
      if (position >= layout.order.size()) return;
      const CoreSample* core = find_core(cpu, layout.order[position]);
      if (core == nullptr) continue;
      int x = box.x + 2 + column * stride;
      const int y = box.y + 2 + row;
      frame.put_text(x, y, pad(std::format("c{}", core->index), label_width, false, ascii),
                     Style{ColorRole::Dim});
      x += label_width + kGap;
      const bool usable = !cpu.cpuset_known || core->in_cpuset;
      if (layout.tier == 2) {
        if (core->percent.has_value() && usable) {
          frame.bar(x, y, kBarWidth, *core->percent / 100.0,
                    Style{severity(*core->percent, ColorRole::Bar)},
                    Style{ColorRole::BarEmpty}, ascii);
        }
        x += kBarWidth + kGap;
      }
      std::string percent_text;
      ColorRole percent_role = ColorRole::Default;
      if (!usable) {
        percent_text = "out";
        percent_role = ColorRole::Dim;
      } else if (!core->percent.has_value()) {
        percent_text = "?";
        percent_role = ColorRole::Dim;
      } else {
        percent_text = std::format("{:>3.0f}%", *core->percent);
        percent_role = severity(*core->percent, ColorRole::Default);
      }
      frame.put_text(x, y, std::format("{:>4}", percent_text), Style{percent_role});
      x += kPercentWidth;
      if (layout.tier >= 1) {
        x += kGap;
        frame.put_text(x, y, std::format("{:>5}", format_mhz(core->mhz)),
                       Style{ColorRole::Dim});
        x += kFreqWidth;
      }
    }
  }
}

void draw_cpu_heat(Frame& frame, const Box& box, const CpuSample& cpu, const CpuLayout& layout,
                   bool ascii) {
  const int inner = box.w - 4;
  const int bottom = box.y + box.h - 2;
  int row = box.y + 2;
  for (const auto& group : layout.groups) {
    if (row > bottom) return;
    int x = box.x + 2;
    int capacity = inner;
    if (!group.label.empty()) {
      const std::string label = group.label + " ";
      frame.put_text(x, row, label, Style{ColorRole::Dim});
      x += display_width(label);
      capacity -= display_width(label);
    }
    if (capacity <= 0) return;
    int used = 0;
    for (int i = group.begin; i < group.begin + group.count; ++i) {
      if (used == capacity) {
        ++row;
        if (row > bottom) return;
        x = box.x + 2;
        capacity = inner;
        used = 0;
      }
      const std::size_t position = static_cast<std::size_t>(i);
      if (position >= layout.order.size()) return;
      const CoreSample* core = find_core(cpu, layout.order[position]);
      if (core == nullptr) continue;
      std::string_view glyph = "?";
      ColorRole role = ColorRole::Dim;
      if (cpu.cpuset_known && !core->in_cpuset) {
        glyph = "-";
      } else if (core->percent.has_value()) {
        glyph = heat_glyph(*core->percent, ascii);
        role = severity(*core->percent, ColorRole::Bar);
      }
      frame.put_text(x, row, glyph, Style{role});
      ++x;
      ++used;
    }
    ++row;  // every group starts on a new row
  }
}

void draw_cpu_summary(Frame& frame, const Box& box, const CpuSample& cpu,
                      const CpuLayout& layout, bool ascii) {
  const int bottom = box.y + box.h - 2;
  int row = box.y + 2;
  if (row <= bottom && !layout.busiest.empty()) {
    std::string line = "hot ";
    for (const int index : layout.busiest) {
      const CoreSample* core = find_core(cpu, index);
      if (core == nullptr || !core->percent.has_value()) continue;
      line += std::format("c{} {:.0f}%  ", index, *core->percent);
    }
    frame.put_text(box.x + 2, row, fit(line, box.w - 4, ascii), Style{ColorRole::Default});
    ++row;
  }
  if (row <= bottom && layout.groups.size() > 1) {
    std::string line;
    for (const auto& group : layout.groups) {
      double sum = 0;
      int count = 0;
      for (int i = group.begin; i < group.begin + group.count; ++i) {
        const std::size_t position = static_cast<std::size_t>(i);
        if (position >= layout.order.size()) continue;
        const CoreSample* core = find_core(cpu, layout.order[position]);
        if (core == nullptr || !core->percent.has_value()) continue;
        sum += *core->percent;
        ++count;
      }
      if (!line.empty()) line += "  ";
      line += group.label;
      line += count > 0 ? std::format(" {:.0f}%", sum / static_cast<double>(count))
                        : std::string{" --"};
    }
    frame.put_text(box.x + 2, row, fit(line, box.w - 4, ascii), Style{ColorRole::Dim});
  }
}

void cpu_panel(Frame& frame, const Box& box, const Snapshot& snapshot,
               const DashboardState& state, const CpuLayout& layout, bool ascii,
               bool focused) {
  // The badge states only the static core count; the shown/hidden count lives
  // once, in the summary row, together with the key that reaches every core.
  std::string badge;
  if (snapshot.cpu.available()) {
    const int total = static_cast<int>(snapshot.cpu->cores.size());
    if (total > 0) badge = std::format("{} cores", total);
  }
  panel_title(frame, box, "CPU", badge, ascii, focused);
  if (box.h < 2 || box.w < 8) return;
  if (!snapshot.cpu.available()) {
    frame.put_text(box.x + 2, box.y + 1, fit(unavailable_text(snapshot, kSectionCpu, ascii),
                                             box.w - 4, ascii),
                   Style{ColorRole::Warn});
    return;
  }
  const auto& cpu = *snapshot.cpu;

  // The sparkline of recent total utilisation sits at the right of the summary
  // row when there is room for it. The summary leads with the numbers so a
  // narrow panel truncates the model name, never the counts or the shown count.
  const int spark_width = (box.w >= 44 && state.cpu_history.size() > 1)
                              ? std::min<int>(16, box.w / 3)
                              : 0;
  const int summary_width = box.w - 4 - (spark_width > 0 ? spark_width + 2 : 0);
  const std::string physical =
      cpu.physical_cores.has_value() ? std::format("{}C", *cpu.physical_cores) : "?C";
  std::string counts = std::format("{} / {}T", physical, cpu.logical_cores);
  if (cpu.sockets.has_value() && *cpu.sockets > 1) {
    counts = std::format("{}S {}", *cpu.sockets, counts);
  }
  const std::string shown =
      layout.hidden > 0 ? std::format("{}/{} shown", layout.shown, layout.hidden + layout.shown)
                        : std::string{};
  const std::string frequency =
      cpu.total_mhz.has_value() ? std::format("{:.1f}G", *cpu.total_mhz / 1000.0)
                                : std::string{};
  std::string summary = cpu.total_percent.has_value()
                            ? std::format("{:.1f}%", *cpu.total_percent)
                            : std::string("--");
  summary += "  ";
  summary += counts;
  if (!shown.empty()) {
    summary += "  ";
    summary += shown;
    // A bare "0/128 shown" is a dead end. Name the key that opens the per-core
    // detail view, and drop the hint whole when the summary has no room left:
    // a truncated affordance would be worse than none.
    constexpr std::string_view kDetailHint = "  Enter detail";
    if (display_width(summary) + static_cast<int>(kDetailHint.size()) <= summary_width) {
      summary += kDetailHint;
    }
  }
  if (!frequency.empty()) {
    summary += "  ";
    summary += frequency;
  }
  summary += "  ";
  summary += cpu.model.empty() ? "CPU" : cpu.model;
  frame.put_text(box.x + 2, box.y + 1, fit(summary, summary_width, ascii),
                 Style{ColorRole::Header});
  if (spark_width > 0) {
    frame.sparkline(box.x + box.w - spark_width - 2, box.y + 1, spark_width, state.cpu_history,
                    Style{ColorRole::Accent}, ascii);
  }

  switch (layout.mode) {
    case CpuViewMode::Cells: draw_cpu_cells(frame, box, cpu, layout, ascii); break;
    case CpuViewMode::Heat: draw_cpu_heat(frame, box, cpu, layout, ascii); break;
    case CpuViewMode::Summary: draw_cpu_summary(frame, box, cpu, layout, ascii); break;
  }
}

void memory_panel(Frame& frame, const Box& box, const Snapshot& snapshot, bool ascii,
                  bool focused) {
  panel_title(frame, box, "MEMORY", {}, ascii, focused);
  if (box.h < 3) return;  // a two-row box has no interior to draw in
  if (!snapshot.mem.available()) {
    frame.put_text(box.x + 2, box.y + 1, fit(unavailable_text(snapshot, kSectionMemory, ascii),
                                             box.w - 4, ascii),
                   Style{ColorRole::Warn});
    return;
  }
  const auto& mem = *snapshot.mem;
  const int bar_x = box.x + 2;
  const int bar_width = std::max(6, box.w - 34);
  frame.put_text(bar_x, box.y + 1,
                 std::format("{} / {}", format_bytes(mem.used), format_bytes(mem.total)),
                 Style{ColorRole::Default});
  frame.bar(bar_x + 22, box.y + 1, bar_width, mem.used_percent / 100.0,
            Style{severity(mem.used_percent, ColorRole::Bar)}, Style{ColorRole::BarEmpty}, ascii);
  frame.put_text(bar_x + 23 + bar_width, box.y + 1,
                 std::format("{:>5.1f}%", mem.used_percent), Style{ColorRole::Default});
  if (box.h >= 4 && mem.swap_total.v > 0) {
    const double swap_percent =
        mem.swap_total.v > 0 ? 100.0 * static_cast<double>(mem.swap_used.v) /
                                   static_cast<double>(mem.swap_total.v)
                             : 0.0;
    const auto swap_text =
        std::format("swap {} / {}", format_bytes(mem.swap_used), format_bytes(mem.swap_total));
    frame.put_text(bar_x, box.y + 2, swap_text, Style{ColorRole::Dim});
    // The swap bar starts two cells past whatever the text actually rendered
    // as, so no byte-size shape can collide with it.
    const int swap_bar_x = bar_x + display_width(swap_text) + 2;
    const int swap_bar_width = std::min(bar_width, box.x + box.w - swap_bar_x - 2);
    if (swap_bar_width > 2) {
      frame.bar(swap_bar_x, box.y + 2, swap_bar_width, swap_percent / 100.0,
                Style{ColorRole::Bar}, Style{ColorRole::BarEmpty}, ascii);
    }
  }
  // The reclaimable breakdown only earns rows when the panel has grown into
  // the slack; the numbers come straight from the sample, never inferred.
  if (box.h >= 6) {
    frame.put_text(bar_x, box.y + 3,
                   std::format("cached {}", format_bytes(mem.cached)), Style{ColorRole::Dim});
    frame.put_text(bar_x, box.y + 4,
                   std::format("buffers {}", format_bytes(mem.buffers)), Style{ColorRole::Dim});
  } else if (box.h >= 5) {
    frame.put_text(bar_x, box.y + 3,
                   std::format("cached {} · buffers {}", format_bytes(mem.cached),
                               format_bytes(mem.buffers)),
                   Style{ColorRole::Dim});
  }
}

void disk_panel(Frame& frame, const Box& box, const Snapshot& snapshot, bool ascii,
                bool focused) {
  if (box.h < 2) {
    if (box.h == 1) {
      compact_panel(frame, box, "DISK",
                    snapshot.disks.available() ? disk_summary(*snapshot.disks)
                                               : unavailable_text(snapshot, kSectionDisks, ascii),
                    ascii, focused);
    }
    return;
  }
  panel_title(frame, box, "DISK", {}, ascii, focused);
  if (!snapshot.disks.available()) {
    frame.put_text(box.x + 2, box.y + 1,
                   fit(unavailable_text(snapshot, kSectionDisks, ascii), box.w - 4, ascii),
                   Style{ColorRole::Warn});
    return;
  }
  // Column widths shrink before the bar disappears: a gauge column at 50 cells
  // should still show a real bar per mount, not a bare table.
  const int content = box.w - 4;
  int row = box.y + 1;
  for (const auto& d : *snapshot.disks) {
    if (row >= box.y + box.h - 1) break;
    if (!mount_visible(d)) continue;
    const std::string mount = clean(d.mount_point);
    const auto tail = std::format("{} / {}", format_bytes(d.used), format_bytes(d.total));
    const int tail_width = display_width(tail);
    // Throughput rides the same row when there is room. Rates appear only when
    // the window exists (the first tick has none, and a zero would be invented)
    // and are dropped by width before the bar or the tail ever shrink.
    const bool both_rates = d.read_bps.has_value() && d.write_bps.has_value();
    const std::string rates =
        both_rates ? std::format("r {} w {}", format_rate(BytesPerSec{*d.read_bps}),
                                 format_rate(BytesPerSec{*d.write_bps}))
                   : std::string{};
    int rates_width = both_rates ? display_width(rates) : 0;
    int mount_width = 18;
    std::string percent = std::format("{:>6.1f}%", d.use_percent);
    auto head = std::format("{:<{}} {}", fit(mount, mount_width, ascii), mount_width, percent);
    if (display_width(head) + 1 + 6 + 1 + tail_width > content) {
      mount_width = 12;
      percent = std::format("{:>5.1f}%", d.use_percent);
      head = std::format("{:<{}} {}", fit(mount, mount_width, ascii), mount_width, percent);
    }
    const int head_width = display_width(head);
    const int bar_x = box.x + 2 + head_width + 1;
    // Two cells past the tail for the rates; below that tier the row keeps its
    // original shape instead of squeezing the gauge.
    int reserve = 0;
    if (rates_width > 0) {
      const int bar_with_rates =
          std::min(24, box.x + box.w - 2 - rates_width - 2 - tail_width - 1 - bar_x);
      if (bar_with_rates >= 6) reserve = rates_width + 2;
    }
    const int tail_x = box.x + box.w - 2 - reserve - tail_width;
    const int bar_width = std::min(24, tail_x - 1 - bar_x);
    if (bar_width >= 6) {
      frame.put_text(box.x + 2, row, head, Style{ColorRole::Default});
      // The fill colour escalates as the disk fills; the percentage stays, so
      // colour is never the only signal.
      frame.bar(bar_x, row, bar_width, d.use_percent / 100.0,
                Style{severity(d.use_percent, ColorRole::Bar)}, Style{ColorRole::BarEmpty},
                ascii);
      frame.put_text(tail_x, row, tail, Style{ColorRole::Default});
      if (reserve > 0) {
        frame.put_text(tail_x + tail_width + 2, row, rates, Style{ColorRole::Dim});
      }
    } else {
      frame.put_text(box.x + 2, row,
                     fit(std::format("{:<{}} {}", fit(mount, mount_width, ascii), mount_width,
                                     percent),
                         content, ascii),
                     Style{ColorRole::Default});
      frame.put_text(box.x + box.w - 2 - tail_width, row, tail, Style{ColorRole::Default});
    }
    ++row;
  }
}

const NetSeries* net_series_for(std::span<const NetSeries> series, std::string_view name) {
  for (const auto& s : series) {
    if (s.name == name) return &s;
  }
  return nullptr;
}

void network_panel(Frame& frame, const Box& box, const Snapshot& snapshot,
                   const DashboardState& state, bool ascii, bool focused) {
  if (box.h < 2) {
    if (box.h == 1) {
      compact_panel(frame, box, "NET",
                    snapshot.net.available()
                        ? net_summary(*snapshot.net, ascii)
                        : unavailable_text(snapshot, kSectionNetwork, ascii),
                    ascii, focused);
    }
    return;
  }
  panel_title(frame, box, "NETWORK", {}, ascii, focused);
  if (!snapshot.net.available()) {
    frame.put_text(box.x + 2, box.y + 1,
                   fit(unavailable_text(snapshot, kSectionNetwork, ascii), box.w - 4, ascii),
                   Style{ColorRole::Warn});
    return;
  }
  // Order by what a person wants to see: interfaces carrying traffic, then
  // enabled ones, then the idle tail. A fleet of down docker bridges should
  // never push the live link out of view.
  std::vector<const NetSample*> order;
  for (const auto& n : *snapshot.net) {
    if (n.name != "lo") order.push_back(&n);
  }
  const auto activity = [](const NetSample& n) {
    return n.rx_bps.value_or(0) + n.tx_bps.value_or(0);
  };
  const auto rank = [&](const NetSample& n) {
    const bool active = activity(n) > 0;
    const bool up = n.state == "up";
    return std::pair{active ? 0 : (up ? 1 : 2), std::string_view{n.name}};
  };
  std::stable_sort(order.begin(), order.end(), [&](const NetSample* a, const NetSample* b) {
    const auto ra = rank(*a);
    const auto rb = rank(*b);
    if (ra.first != rb.first) return ra.first < rb.first;
    if (activity(*a) != activity(*b)) return activity(*a) > activity(*b);
    return ra.second < rb.second;
  });

  const int rows_available = box.h - 2;
  // A second address column only earns its width on genuinely wide terminals;
  // below the tier IPv6 is dropped entirely, never clipped mid-address.
  const bool with_v6 = box.w - 4 >= 96;
  const bool overflow = static_cast<int>(order.size()) > rows_available;
  const std::size_t shown = overflow ? static_cast<std::size_t>(std::max(0, rows_available - 1))
                                     : order.size();
  int row = box.y + 1;
  for (std::size_t index = 0; index < shown; ++index) {
    const auto& n = *order[index];
    const bool active = activity(n) > 0;
    const std::string rates =
        (n.rx_bps.has_value() && n.tx_bps.has_value())
            ? (ascii ? std::format("rx {} tx {}", format_rate(BytesPerSec{*n.rx_bps}),
                                   format_rate(BytesPerSec{*n.tx_bps}))
                     : std::format("\u2193 {} \u2191 {}", format_rate(BytesPerSec{*n.rx_bps}),
                                   format_rate(BytesPerSec{*n.tx_bps})))
            : std::string{};
    // The rates are the point of the row; the address is secondary. A narrow
    // gauge column drops the IPv4 field rather than clip the rates off.
    const std::string name = clean(n.name);
    const std::string state_text = clean(n.state.empty() ? "?" : n.state);
    // Error counters are rare but actionable, so they speak in text between the
    // state and the addresses — never as a colour-only cue, and never when zero.
    const std::uint64_t errs = n.rx_errs + n.tx_errs;
    const std::string err_text = errs > 0 ? std::format("err {}", errs) : std::string{};
    const int state_width = box.w >= 68 ? 8 : 6;
    const std::string prefix = std::format("{:<10} {:<{}} ", name, state_text, state_width);
    std::string line = prefix;
    if (!err_text.empty()) line += std::format("{:<7} ", err_text);
    if (box.w >= 68) {
      line += std::format("{:<15} ", clean(n.ipv4));
      // The column exists by width; an interface without an address shows
      // nothing in its place.
      if (with_v6) line += std::format("{:<26} ", fit(clean(n.ipv6), 26, ascii));
    }
    line += rates;
    // An interface with no traffic recedes; a busy one stands out. State text
    // stays on every row, so colour is never the only signal.
    frame.put_text(box.x + 2, row, fit(line, box.w - 4, ascii),
                   Style{active ? ColorRole::Default : ColorRole::Dim});
    // The error segment keeps its own emphasis even inside a dim idle row; it
    // is over-painted only when the composed line actually rendered it there.
    if (!err_text.empty()) {
      const int err_offset = display_width(prefix);
      if (err_offset + display_width(err_text) <= box.w - 4) {
        frame.put_text(box.x + 2 + err_offset, row, err_text, Style{ColorRole::Warn});
      }
    }
    if (const NetSeries* series = net_series_for(state.net_history, n.name);
        series && !series->rx.empty() && active) {
      // The receive-rate sparkline rides at the end of the row, past the text,
      // only when the terminal is wide enough to keep them apart.
      int spark_width = std::min<int>(12, box.x + box.w - 3 - (box.x + 2 + display_width(line)));
      spark_width = std::min<int>(spark_width, static_cast<int>(series->rx.size()));
      if (spark_width >= 4) {
        frame.sparkline(box.x + box.w - 2 - spark_width, row, spark_width, series->rx,
                        Style{ColorRole::Accent}, ascii);
      }
    }
    ++row;
  }
  if (overflow) {
    const int hidden = static_cast<int>(order.size()) - static_cast<int>(shown);
    frame.put_text(box.x + 2, row, std::format("+{} more interfaces", hidden),
                   Style{ColorRole::Dim});
  }
}

// One compact row: the hottest reading, a fan that is actually turning, and
// the battery when the machine has one. Sources that say nothing render
// nothing — an absent sensor is never shown as zero.
std::string sensors_summary(const Snapshot& snapshot, bool ascii) {
  if (!snapshot.sensors.available()) return {};
  const auto& sensors = *snapshot.sensors;
  std::string out;
  double hottest = 0;
  std::string_view hottest_label;
  for (const auto& t : sensors.temps) {
    if (!hottest_label.empty() && t.celsius <= hottest) continue;
    hottest = t.celsius;
    hottest_label = t.label;
  }
  if (!hottest_label.empty()) {
    out += ascii ? std::format("{:.0f}C {}", hottest, hottest_label)
                 : std::format("{:.0f}\u00b0C {}", hottest, hottest_label);
  }
  for (const auto& f : sensors.fans) {
    if (f.rpm <= 0) continue;
    if (!out.empty()) out += ascii ? " | " : " \u00b7 ";
    out += std::format("{} {} rpm", clean(f.label), f.rpm);
    break;
  }
  if (sensors.battery.has_value()) {
    if (!out.empty()) out += ascii ? " | " : " \u00b7 ";
    // A battery with no readable charge level says so instead of claiming 0%.
    out += sensors.battery->percent.has_value()
               ? std::format("batt {}% {}", *sensors.battery->percent, sensors.battery->state)
               : std::format("batt -- % {}", sensors.battery->state);
    // Time-to-empty/full only when the source reports an estimate; a missing
    // reading is never rendered as zero minutes.
    if (sensors.battery->seconds_left.has_value()) {
      out += std::format(" {}", format_duration(std::chrono::seconds{
                                    static_cast<std::int64_t>(*sensors.battery->seconds_left)}));
    }
  }
  return out;
}

void sensors_panel(Frame& frame, const Box& box, const Snapshot& snapshot, bool ascii,
                   bool focused) {
  if (box.h < 1) return;
  if (box.h == 1) {
    // A one-row slot gets the summary strip, title and all, in one line.
    frame.fill_rect(box.x, box.y, box.w, 1, Style{ColorRole::Default});
    const std::string text = sensors_summary(snapshot, ascii);
    if (text.empty()) return;
    frame.put_text(box.x + 1, box.y, fit(text, box.w - 2, ascii), Style{ColorRole::Dim});
    return;
  }
  // The tier age is printed exactly like the process badge: fresh reads as
  // this tick's value, an older reading says how old it is.
  panel_title(frame, box, "SENSORS", age_text(snapshot.sensors_age), ascii, focused);
  if (!snapshot.sensors.available()) {
    frame.put_text(box.x + 2, box.y + 1,
                   fit(unavailable_text(snapshot, kSectionSensors, ascii), box.w - 4, ascii),
                   Style{ColorRole::Warn});
    return;
  }
  const auto& sensors = *snapshot.sensors;
  // Hottest first: the reading most likely to matter sits at the top. A
  // temperature cooks at 85; 70 wants a glance. The number is always printed,
  // so colour is never the only signal.
  std::vector<const TempReading*> temps;
  temps.reserve(sensors.temps.size());
  for (const auto& t : sensors.temps) temps.push_back(&t);
  std::sort(temps.begin(), temps.end(),
            [](const auto* a, const auto* b) { return a->celsius > b->celsius; });

  const int bottom = box.y + box.h - 1;
  const int rows_available = bottom - (box.y + 1);
  // A turning fan and the battery are one-liners with no substitute, so their
  // rows are reserved before the temperature list takes the rest.
  int reserved = sensors.battery.has_value() ? 1 : 0;
  bool fan_turning = false;
  for (const auto& f : sensors.fans) {
    if (f.rpm > 0) {
      fan_turning = true;
      break;
    }
  }
  if (fan_turning) ++reserved;

  int row = box.y + 1;
  const int temp_rows = std::max(0, rows_available - reserved);
  for (const auto* t : temps) {
    if (row >= box.y + 1 + temp_rows) break;
    const ColorRole role = t->celsius >= 85.0   ? ColorRole::Critical
                           : t->celsius >= 70.0 ? ColorRole::Warn
                                                : ColorRole::Default;
    frame.put_text(box.x + 2, row,
                   fit(ascii ? std::format("{:<14} {:>4.1f}C", fit(clean(t->label), 14, ascii),
                                           t->celsius)
                             : std::format("{:<14} {:>4.1f}\u00b0C",
                                           fit(clean(t->label), 14, ascii), t->celsius),
                       box.w - 4, ascii),
                   Style{role});
    ++row;
  }
  for (const auto& f : sensors.fans) {
    if (row >= bottom) break;
    if (f.rpm == 0) continue;  // a stopped fan is not news; the battery row matters more
    frame.put_text(box.x + 2, row,
                   fit(std::format("{:<14} {:>4} rpm", fit(clean(f.label), 14, ascii), f.rpm),
                       box.w - 4, ascii),
                   Style{ColorRole::Dim});
    ++row;
  }
  if (sensors.battery.has_value() && row < bottom) {
    const auto& battery = *sensors.battery;
    const bool low = battery.percent.has_value() && *battery.percent <= 20;
    const std::string charge = battery.percent.has_value()
                                   ? std::format("{:>3}%", *battery.percent)
                                   : std::string{"  --"};
    const std::string time = battery.seconds_left.has_value()
                                 ? format_duration(std::chrono::seconds{
                                       static_cast<std::int64_t>(*battery.seconds_left)})
                                 : std::string{};
    frame.put_text(box.x + 2, row,
                   fit(std::format("{:<14} {} {}{}", "battery", charge, clean(battery.state),
                                   time.empty() ? std::string{} : " " + time),
                       box.w - 4, ascii),
                   Style{low ? ColorRole::Warn : ColorRole::Dim});
  }
}

// One line per adapter: vendor + model when the PCI database knows it, vendor
// + device id when it does not, driver in parens. Text only — the sampler
// cannot read utilisation read-only, so none is claimed.
std::string gpu_adapter_line(const GpuInfo& g) {
  const std::string driver = g.driver.empty() ? std::string{"?"} : clean(g.driver);
  return g.model_known && !g.model.empty()
             ? std::format("{} {} ({})", clean(g.vendor), clean(g.model), driver)
             : std::format("{} {} ({})", clean(g.vendor), clean(g.device_id), driver);
}

void gpu_panel(Frame& frame, const Box& box, const Snapshot& snapshot, bool ascii, bool focused) {
  if (box.h < 1 || !snapshot.gpus.available() || snapshot.gpus->empty()) return;
  const auto& gpus = *snapshot.gpus;
  if (box.h == 1) {
    // The one-row form carries as many adapters as fit the shared strip shape.
    std::string body;
    for (std::size_t i = 0; i < gpus.size() && i < 4; ++i) {
      if (!body.empty()) body += ascii ? " | " : " \u00b7 ";
      body += gpu_adapter_line(gpus[i]);
    }
    if (gpus.size() > 4) body += std::format(" +{} more", gpus.size() - 4);
    compact_panel(frame, box, "GPU", body, ascii, focused);
    return;
  }
  const std::string badge =
      gpus.size() == 1 ? std::string{"1 adapter"} : std::format("{} adapters", gpus.size());
  panel_title(frame, box, "GPU", badge, ascii, focused);
  const int rows_available = box.h - 2;
  // One adapter per row; when the rows run out the remainder is counted, never
  // silently clipped — and the message costs a row only when it has something
  // to say.
  const bool overflow = static_cast<int>(gpus.size()) > rows_available;
  const std::size_t shown =
      overflow ? static_cast<std::size_t>(std::max(0, rows_available - 1)) : gpus.size();
  int row = box.y + 1;
  for (std::size_t i = 0; i < shown && row < box.y + box.h - 1; ++i, ++row) {
    frame.put_text(box.x + 2, row, fit(gpu_adapter_line(gpus[i]), box.w - 4, ascii),
                   Style{ColorRole::Default});
  }
  if (overflow && row < box.y + box.h - 1) {
    frame.put_text(box.x + 2, row, std::format("+{} more adapters", gpus.size() - shown),
                   Style{ColorRole::Dim});
  }
}

// The environment strip speaks only when there is something to say: a marker
// (container, VM, WSL) or a cgroup limit. Bare metal renders nothing at all —
// the planner never allocates the row, so there is no "environment: none".
std::string environment_text(const EnvironmentInfo& e, bool ascii) {
  const std::string sep = ascii ? " | " : " \u00b7 ";
  std::string out;
  const auto add = [&out, &sep](const std::string& part) {
    if (part.empty()) return;
    if (!out.empty()) out += sep;
    out += part;
  };
  if (e.container) add("container");
  if (e.virtual_machine) add("vm");
  if (e.wsl) add("wsl");
  // The detail string names the concrete marker ("docker", "KVM", ...). "wsl"
  // would duplicate its own marker; everything else adds information.
  if (!e.detail.empty() && (!e.wsl || e.detail != "wsl")) add(clean(e.detail));
  if (e.cgroup_memory_limit.has_value()) {
    add(std::format("mem limit {}", format_bytes(Bytes{*e.cgroup_memory_limit})));
  }
  if (e.cgroup_cpu_limit.has_value()) {
    add(std::format("cpu limit {:.2f}", *e.cgroup_cpu_limit));
  }
  return out;
}

void environment_panel(Frame& frame, const Box& box, const Snapshot& snapshot, bool ascii,
                       bool focused) {
  if (box.h < 1 || !snapshot.environment.available()) return;
  const std::string text = environment_text(*snapshot.environment, ascii);
  if (text.empty()) return;
  if (box.h == 1) {
    compact_panel(frame, box, "ENV", text, ascii, focused);
    return;
  }
  panel_title(frame, box, "ENVIRONMENT", {}, ascii, focused);
  frame.put_text(box.x + 2, box.y + 1, fit(text, box.w - 4, ascii), Style{ColorRole::Default});
}

bool matches_filter(const ProcessSample& sample, const std::string& filter) {
  if (filter.empty()) return true;
  const auto contains = [&filter](std::string_view hay) {
    return hay.find(filter) != std::string_view::npos;
  };
  return contains(sample.name) || contains(sample.user) ||
         contains(std::to_string(sample.pid.v));
}

bool column_less(SortColumn column, const ProcessSample& a, const ProcessSample& b) {
  switch (column) {
    case SortColumn::Pid: return a.pid.v < b.pid.v;
    case SortColumn::User: return a.user < b.user;
    case SortColumn::Cpu:
      return a.cpu_percent.value_or(-1.0) < b.cpu_percent.value_or(-1.0);
    case SortColumn::Memory: return a.rss.v < b.rss.v;
    case SortColumn::Command: return a.name < b.name;
    case SortColumn::State: return a.state < b.state;
    case SortColumn::Threads: return a.threads < b.threads;
  }
  return false;
}

void process_panel(Frame& frame, const Box& box, const Snapshot& snapshot,
                   const DashboardState& state, bool ascii) {
  std::string badge;
  if (snapshot.processes.available()) {
    const auto& summary = *snapshot.processes;
    const std::string age = age_text(snapshot.processes_age);
    // A scan that hit the cap names what it dropped; a complete scan stays
    // quiet about it.
    const std::string dropped = summary.dropped > 0
                                    ? std::format(" (+{} dropped)", summary.dropped)
                                    : std::string{};
    badge = age.empty() ? std::format("{} procs{}", summary.total, dropped)
                        : std::format("{} procs{}  {}", summary.total, dropped, age);
    // An accepted filter narrows the list silently unless the panel names it;
    // while the field is open the footer prompt already shows the text.
    if (!state.filter.empty() && state.mode != "filter") {
      badge += ascii ? std::format(" | filter: {}", state.filter)
                     : std::format(" \u00b7 filter: {}", state.filter);
    }
  }
  panel_title(frame, box, "PROCESSES", badge, ascii, state.focus == 4);
  if (box.h < 3) return;

  const int content_width = box.w - 4;
  if (content_width < 20) return;
  const auto columns = process_columns(content_width);

  // Heading row, with the active sort marked by a glyph and never by colour
  // alone.
  int x = box.x + 2;
  for (const auto& column : columns) {
    const int width = column.width > 0
                          ? column.width
                          : content_width - (x - (box.x + 2));
    std::string label(column.label);
    if (column.sort == state.sort_column) {
      label += ascii ? std::string(1, state.descending ? 'v' : '^')
                     : (state.descending ? "\u25bc" : "\u25b2");
    }
    frame.put_text(x, box.y + 1, pad(label, width, column.sort != SortColumn::Command, ascii),
                   Style{ColorRole::Header, ColorRole::Default, true});
    x += width + 1;
  }

  if (!snapshot.processes.available()) {
    frame.put_text(box.x + 2, box.y + 2,
                   fit(unavailable_text(snapshot, kSectionProcesses, ascii), content_width, ascii),
                   Style{ColorRole::Warn});
    return;
  }

  const auto& summary = *snapshot.processes;
  // Prefer the complete list; fall back to the ranked pair for snapshots that
  // only carry one (older fixtures, JSON-shaped data).
  std::vector<ProcessSample> merged;
  const std::vector<ProcessSample>* source = &summary.all;
  if (summary.all.empty()) {
    merged = summary.top_cpu;
    for (const auto& process : summary.top_mem) {
      const bool seen = std::any_of(merged.begin(), merged.end(), [&](const ProcessSample& p) {
        return p.pid.v == process.pid.v;
      });
      if (!seen) merged.push_back(process);
    }
    source = &merged;
  }

  std::vector<const ProcessSample*> rows;
  rows.reserve(source->size());
  for (const auto& process : *source) {
    if (matches_filter(process, state.filter)) rows.push_back(&process);
  }

  const auto less = [&state](const ProcessSample* a, const ProcessSample* b) {
    if (column_less(state.sort_column, *a, *b)) return true;
    if (column_less(state.sort_column, *b, *a)) return false;
    return a->pid.v < b->pid.v;  // deterministic tie-break
  };
  std::sort(rows.begin(), rows.end(), [&](const ProcessSample* a, const ProcessSample* b) {
    return state.descending ? less(b, a) : less(a, b);
  });

  const int visible = box.h - 3;
  const int max_start = std::max(0, static_cast<int>(rows.size()) - visible);
  const int start = std::clamp(state.scroll, 0, max_start);
  // The displayed value stays the per-core percentage (top/htop semantics);
  // the colour is the process's share of the whole machine, so 400 % on a
  // 128-thread host is not painted as an emergency.
  const int logical_cores =
      snapshot.cpu.available() ? snapshot.cpu->logical_cores : 0;
  int row = box.y + 2;
  for (int i = start; i < static_cast<int>(rows.size()) && i < start + visible; ++i) {
    const auto& p = *rows[static_cast<std::size_t>(i)];
    int cell_x = box.x + 2;
    for (const auto& column : columns) {
      const int width = column.width > 0 ? column.width : content_width - (cell_x - (box.x + 2));
      std::string text;
      bool right = true;
      ColorRole role = ColorRole::Default;
      switch (column.sort) {
        case SortColumn::Pid: text = std::to_string(p.pid.v); break;
        case SortColumn::User: text = clean(p.user); right = false; break;
        case SortColumn::Cpu:
          text = p.cpu_percent.has_value() ? std::format("{:.1f}", *p.cpu_percent) : "--";
          if (p.cpu_percent.has_value()) {
            const double share = logical_cores > 0
                                     ? *p.cpu_percent / static_cast<double>(logical_cores)
                                     : *p.cpu_percent;
            role = severity(share, ColorRole::Default);
          }
          break;
        case SortColumn::Memory: text = format_bytes(p.rss); break;
        case SortColumn::State:
          text = clean(p.state);
          right = false;
          if (p.state == "running") role = ColorRole::Good;
          else if (p.state == "zombie") role = ColorRole::Critical;
          else if (p.state == "disk sleep" || p.state == "uninterruptible") role = ColorRole::Warn;
          break;
        case SortColumn::Threads: text = std::to_string(p.threads); break;
        case SortColumn::Command: text = sanitize_for_display(p.name); right = false; break;
      }
      frame.put_text(cell_x, row, pad(text, width, right, ascii), Style{role});
      cell_x += width + 1;
      if (cell_x >= box.x + box.w - 1) break;
    }
    ++row;
  }

  if (rows.empty()) {
    frame.put_text(box.x + 2, box.y + 2,
                   state.filter.empty() ? "no processes"
                                        : std::format("no match for '{}'", state.filter),
                   Style{ColorRole::Dim});
  }
}

std::vector<std::string_view> split_newlines(std::string_view view) {
  std::vector<std::string_view> lines;
  std::size_t start = 0;
  while (start <= view.size()) {
    const auto end = view.find('\n', start);
    if (end == std::string_view::npos) {
      if (start < view.size()) lines.push_back(view.substr(start));
      break;
    }
    lines.push_back(view.substr(start, end - start));
    start = end + 1;
  }
  return lines;
}

// The help view must list every binding even when the terminal is short, so it
// scrolls rather than truncating.
void help_panel(Frame& frame, const Box& box, bool ascii, std::string_view title,
                std::string_view text, int offset) {
  // The overlay replaces the data panels, so its interior is cleared before the
  // border and lines are drawn: cells left unwritten must show canvas, not the
  // panel content underneath. Only the border cells are overwritten afterwards.
  if (box.w > 2 && box.h > 2) {
    frame.fill_rect(box.x + 1, box.y + 1, box.w - 2, box.h - 2, Style{ColorRole::Default});
  }
  frame.box(box.x, box.y, box.w, box.h, Style{ColorRole::Border}, ascii);
  frame.put_text(box.x + 2, box.y, std::string(title),
                 Style{ColorRole::Header, ColorRole::Default, true});
  const auto lines = split_newlines(text);
  const int usable_rows = box.h - 2;
  if (usable_rows <= 0 || lines.empty()) return;

  const int shown_rows = std::max(1, usable_rows - 1);  // one row for the hint
  const int max_start = std::max(0, static_cast<int>(lines.size()) - shown_rows);
  const int start = std::clamp(offset, 0, max_start);
  for (int r = 0; r < shown_rows; ++r) {
    const auto index = static_cast<std::size_t>(start + r);
    if (index >= lines.size()) break;
    frame.put_text(box.x + 2, box.y + 1 + r, fit(lines[index], box.w - 4, ascii),
                   Style{ColorRole::Default});
  }
  const int last = std::min<int>(static_cast<int>(lines.size()), start + shown_rows);
  const std::string hint =
      (start > 0 ? std::string{"^"} : std::string{" "}) + " more " +
      std::to_string(start + 1) + "-" + std::to_string(last) + " of " +
      std::to_string(lines.size()) + " " + (last < static_cast<int>(lines.size()) ? "v" : " ");
  frame.put_text(box.x + 2, box.y + box.h - 1, fit(hint, box.w - 4, ascii),
                 Style{ColorRole::Dim});
}

// The detail view lists every core, including the ones the panel cannot draw.
// It is modal like Help: header and footer stay, the data panels are replaced.
void detail_panel(Frame& frame, const Box& box, const Snapshot& snapshot,
                  const DashboardState& state, bool ascii) {
  if (box.h < 1 || box.w < 20) return;
  // Same replacement contract as help/explain: clear the interior first so no
  // dashboard fragment survives under the core rows.
  if (box.w > 2 && box.h > 2) {
    frame.fill_rect(box.x + 1, box.y + 1, box.w - 2, box.h - 2, Style{ColorRole::Default});
  }
  frame.box(box.x, box.y, box.w, box.h, Style{ColorRole::Border}, ascii);
  frame.put_text(box.x + 2, box.y, " CORES ",
                 Style{ColorRole::Header, ColorRole::Default, true});
  if (box.h < 3) return;
  if (!snapshot.cpu.available()) {
    frame.put_text(box.x + 2, box.y + 1,
                   fit(unavailable_text(snapshot, kSectionCpu, ascii), box.w - 4, ascii),
                   Style{ColorRole::Warn});
    return;
  }
  const auto& cpu = *snapshot.cpu;
  if (cpu.cores.empty()) {
    frame.put_text(box.x + 2, box.y + 1, "no CPUs reported", Style{ColorRole::Dim});
    return;
  }

  const bool wide = box.w >= 100;
  const bool with_freq = box.w >= 70;
  const bool with_bar = box.w >= 100;
  const int x_cpu = box.x + 2;
  const int x_pkg = x_cpu + 6;
  const int x_core = x_pkg + 5;
  const int x_use = wide ? x_core + 6 : x_cpu + 6;
  const int use_width = with_bar ? 13 : 4;  // 8-cell bar, space, 4-cell percent
  const int x_freq = x_use + use_width + 1;
  const int x_set = x_freq + 7;
  const auto header_style = Style{ColorRole::Header, ColorRole::Default, true};

  frame.put_text(x_cpu, box.y + 1, pad("CPU", 5, false, ascii), header_style);
  if (wide) {
    frame.put_text(x_pkg, box.y + 1, pad("PKG", 4, true, ascii), header_style);
    frame.put_text(x_core, box.y + 1, pad("CORE", 5, true, ascii), header_style);
  }
  frame.put_text(x_use, box.y + 1, pad("USE", with_bar ? 13 : 4, false, ascii),
                 header_style);
  if (with_freq) frame.put_text(x_freq, box.y + 1, pad("FREQ", 6, true, ascii), header_style);
  if (wide) frame.put_text(x_set, box.y + 1, pad("SET", 4, false, ascii), header_style);

  const int first_row = box.y + 2;
  const int hint_row = box.y + box.h - 1;
  const int visible = std::max(0, hint_row - first_row);
  const int count = static_cast<int>(cpu.cores.size());
  const int max_start = std::max(0, count - visible);
  const int start = std::clamp(state.detail_scroll, 0, max_start);

  for (int row = 0; row < visible; ++row) {
    const int index = start + row;
    if (index >= count) break;
    const CoreSample& core = cpu.cores[static_cast<std::size_t>(index)];
    const int y = first_row + row;
    const bool usable = !cpu.cpuset_known || core.in_cpuset;
    frame.put_text(x_cpu, y, pad(std::format("c{}", core.index), 5, false, ascii),
                   Style{ColorRole::Dim});
    if (wide) {
      frame.put_text(x_pkg, y,
                     core.package_id.has_value() ? std::format("{:>4}", *core.package_id)
                                                 : std::string{"   -"},
                     Style{ColorRole::Default});
      frame.put_text(x_core, y,
                     core.core_id.has_value() ? std::format("{:>5}", *core.core_id)
                                              : std::string{"    -"},
                     Style{ColorRole::Default});
    }
    if (with_bar) {
      if (usable && core.percent.has_value()) {
        frame.bar(x_use, y, 8, *core.percent / 100.0,
                  Style{severity(*core.percent, ColorRole::Bar)},
                  Style{ColorRole::BarEmpty}, ascii);
      }
    }
    std::string percent_text;
    ColorRole percent_role = ColorRole::Default;
    if (!usable) {
      percent_text = "out";
      percent_role = ColorRole::Dim;
    } else if (!core.percent.has_value()) {
      percent_text = "?";
      percent_role = ColorRole::Dim;
    } else {
      percent_text = std::format("{:>3.0f}%", *core.percent);
      percent_role = severity(*core.percent, ColorRole::Default);
    }
    frame.put_text(x_use + (with_bar ? 9 : 0), y, std::format("{:>4}", percent_text),
                   Style{percent_role});
    if (with_freq) {
      frame.put_text(x_freq, y, std::format("{:>6}", format_mhz(core.mhz)),
                     Style{ColorRole::Dim});
    }
    if (wide) {
      frame.put_text(x_set, y, pad(usable ? "yes" : "out", 4, false, ascii),
                     Style{usable ? ColorRole::Default : ColorRole::Dim});
    }
  }

  const int last = std::min(count, start + visible);
  std::string hint = std::format("{}-{} of {}  Esc back  j/k scroll", start + 1, last, count);
  if (cpu.frequency_source == FrequencySource::None) {
    hint += "  freq ";
    hint += to_string(cpu.frequency_why.value_or(Availability::NotExposed));
  }
  frame.put_text(box.x + 2, hint_row, fit(hint, box.w - 4, ascii), Style{ColorRole::Dim});
}

void footer(Frame& frame, const Box& box, const DashboardState& state, const Snapshot& snapshot,
            const LayoutPlan& plan, bool ascii) {
  if (box.h < 1) return;
  frame.fill_rect(box.x, box.y, box.w, box.h, Style{ColorRole::Dim});

  std::string status;
  if (state.paused) {
    status += state.paused_at.empty() ? "[PAUSED] " : std::format("[PAUSED @{}] ", state.paused_at);
  }
  if (!state.stale.empty()) status += std::format("[STALE {}] ", state.stale);
  if (state.theme_name == "light") status += "[light] ";
  if (state.theme_name == "high-contrast") status += "[HC] ";
  // While zoomed nothing was dropped for height — the other panels are the
  // user's explicit zoom choice — so the dropped-panel note must not appear.
  if (!state.zoomed && !plan.hidden.empty()) {
    status += std::format("[+{} hidden: ", plan.hidden.size());
    for (std::size_t i = 0; i < plan.hidden.size(); ++i) {
      if (i > 0) status += ' ';
      status += plan.hidden[i];
    }
    status += "] ";
  }

  const PanelSpec* focused_panel = panel_for_focus(state.focus);
  status += std::format("focus:{} ", focused_panel != nullptr ? focused_panel->name : "cpu");

  const std::string separator = ascii ? " | " : " \u00b7 ";
  std::string hint;
  if (state.mode == "filter") {
    // The prompt replaces the hint: mid-typing, the keys that matter are the
    // ones that leave the field, and the text must be visible as it grows.
    hint = joined(std::format("filter: {}_", state.filter), separator) +
           joined("Enter apply", separator) + "Esc cancel";
  } else if (box.w >= 110) {
    hint = joined("q quit", separator) + joined("p pause", separator) +
           joined("e explain", separator) + joined("/ filter", separator) +
           joined("s sort", separator) + joined("t theme", separator) + "? help";
  } else {
    hint = joined("q quit", separator) + joined("e explain", separator) +
           joined("/ filter", separator) + joined("t theme", separator) + "? help";
  }
  if (state.zoomed && state.mode != "filter") {
    // The restore gesture comes first so it survives narrowing: mid-zoom it
    // is the one key that matters.
    hint = joined("z restore all panels", separator) + hint;
  }

  int clock_width = 0;
  std::string clock;
  if (snapshot.wall.time_since_epoch().count() != 0) {
    clock = format_clock(snapshot.wall);
    clock_width = display_width(clock);
  }
  const int available = box.w - 2 - (clock_width > 0 ? clock_width + 1 : 0);
  const std::string left = status + hint;
  frame.put_text(box.x + 1, box.y, fit(left, available, ascii), Style{ColorRole::Dim});
  if (clock_width > 0) {
    frame.put_text(box.x + box.w - clock_width - 1, box.y, clock, Style{ColorRole::Dim});
  }
}

}  // namespace

std::vector<ProcessColumn> process_columns(int content_width) {
  std::vector<ProcessColumn> columns = {{SortColumn::Pid, "PID", 7},
                                        {SortColumn::User, "USER", 10},
                                        {SortColumn::Cpu, "CPU%", 8},
                                        {SortColumn::Memory, "MEM", 8}};
  if (content_width >= 112) {
    columns.push_back({SortColumn::State, "STATE", 11});
    columns.push_back({SortColumn::Threads, "THR", 4});
  }
  columns.push_back({SortColumn::Command, "COMMAND", 0});
  return columns;
}

ColumnHit process_column_at(int content_width, int offset) {
  const auto columns = process_columns(content_width);
  int x = 0;
  for (const auto& column : columns) {
    const int width = column.width > 0 ? column.width : content_width - x;
    if (offset >= x && offset < x + width) return {column.sort, true};
    x += width + 1;
  }
  return {SortColumn::Cpu, false};
}

namespace {

int decimal_digits(int value) {
  int digits = 1;
  while (value >= 10) {
    value /= 10;
    ++digits;
  }
  return digits;
}

// Grouping is only as strong as the data: sockets when every core has a
// package id, NUMA only when every core has a node, otherwise one set. Never
// infer a package from the index range.
struct CpuGrouping {
  std::vector<int> order;
  std::vector<CpuGroup> groups;
};

CpuGrouping group_cores(const CpuSample& cpu) {
  CpuGrouping out;
  const auto& cores = cpu.cores;
  std::set<int> packages;
  std::set<int> nodes;
  bool all_packages = !cores.empty();
  bool all_nodes = !cores.empty();
  for (const auto& core : cores) {
    if (core.package_id.has_value()) {
      packages.insert(*core.package_id);
    } else {
      all_packages = false;
    }
    if (core.numa_node.has_value()) {
      nodes.insert(*core.numa_node);
    } else {
      all_nodes = false;
    }
  }
  const bool by_socket = all_packages && packages.size() >= 2;
  const bool by_numa = !by_socket && all_nodes && nodes.size() >= 2;
  if (!by_socket && !by_numa) {
    out.order.reserve(cores.size());
    for (const auto& core : cores) out.order.push_back(core.index);
    out.groups.push_back(CpuGroup{"", 0, static_cast<int>(out.order.size())});
    return out;
  }
  const auto& keys = by_socket ? packages : nodes;
  for (const int key : keys) {
    CpuGroup group;
    group.label = std::format("{}{}", by_socket ? "S" : "N", key);
    group.begin = static_cast<int>(out.order.size());
    for (const auto& core : cores) {
      const auto& field = by_socket ? core.package_id : core.numa_node;
      if (field.has_value() && *field == key) out.order.push_back(core.index);
    }
    group.count = static_cast<int>(out.order.size()) - group.begin;
    if (group.count > 0) out.groups.push_back(std::move(group));
  }
  return out;
}

}  // namespace

CpuLayout choose_cpu_layout(int inner_width, int max_rows, const CpuSample& cpu) {
  CpuLayout layout;
  layout.valid = true;
  const int count = static_cast<int>(cpu.cores.size());
  const auto summarise = [&layout, count](int rows) {
    layout.mode = CpuViewMode::Summary;
    layout.columns = 1;
    layout.rows = rows;
    layout.cell_width = 0;
    layout.tier = 0;
    layout.shown = 0;
    layout.hidden = count;
  };
  if (count == 0 || inner_width < 8 || max_rows <= 0) {
    summarise(0);
    return layout;
  }

  // Numeric cells: exact values while every core fits. Widest tier first, so
  // a machine with room gets bar + frequency instead of bare percentages.
  constexpr int kGap = 1;
  constexpr int kPercentWidth = 4;  // "100%"
  constexpr int kFreqWidth = 5;     // "3.8G "
  constexpr int kBarWidth = 4;
  const int label_width = 1 + decimal_digits(cpu.cores.back().index);
  for (int tier = 2; tier >= 0; --tier) {
    const int cell_width = label_width + kGap + (tier == 2 ? kBarWidth + kGap : 0) +
                           kPercentWidth + (tier >= 1 ? kGap + kFreqWidth : 0);
    if (cell_width > inner_width) continue;
    const int columns = std::max(1, (inner_width + kGap) / (cell_width + kGap));
    if (columns * cell_width + (columns - 1) * kGap > inner_width) continue;
    const int rows = (count + columns - 1) / columns;
    if (rows > max_rows) continue;
    layout.mode = CpuViewMode::Cells;
    layout.columns = columns;
    layout.rows = rows;
    layout.cell_width = cell_width;
    layout.tier = tier;
    layout.shown = count;
    layout.hidden = 0;
    layout.order.reserve(static_cast<std::size_t>(count));
    for (const auto& core : cpu.cores) layout.order.push_back(core.index);
    return layout;
  }

  // Heat strip: one glyph per core. Groups start on a new row and their first
  // row loses the label width.
  const CpuGrouping grouping = group_cores(cpu);
  int heat_rows = 0;
  bool fits = true;
  for (const auto& group : grouping.groups) {
    const int group_label_width =
        group.label.empty() ? 0 : display_width(group.label) + 1;
    const int first_capacity = inner_width - group_label_width;
    if (first_capacity <= 0) {
      fits = false;
      break;
    }
    heat_rows += 1;
    if (group.count > first_capacity) {
      heat_rows += (group.count - first_capacity + inner_width - 1) / inner_width;
    }
    if (heat_rows > max_rows) {
      fits = false;
      break;
    }
  }
  if (fits && heat_rows > 0) {
    layout.mode = CpuViewMode::Heat;
    layout.columns = 1;
    layout.rows = heat_rows;
    layout.cell_width = 1;
    layout.tier = 0;
    layout.shown = count;
    layout.hidden = 0;
    layout.order = grouping.order;
    layout.groups = grouping.groups;
    return layout;
  }

  // Representation beats grouping. If per-socket rows do not fit but one
  // ungrouped strip does, drop the labels rather than the cores.
  if (grouping.groups.size() > 1) {
    const int ungrouped_rows = (count + inner_width - 1) / inner_width;
    if (ungrouped_rows <= max_rows) {
      layout.mode = CpuViewMode::Heat;
      layout.columns = 1;
      layout.rows = ungrouped_rows;
      layout.cell_width = 1;
      layout.tier = 0;
      layout.shown = count;
      layout.hidden = 0;
      layout.order.clear();
      for (const auto& core : cpu.cores) layout.order.push_back(core.index);
      layout.groups.push_back(CpuGroup{"", 0, count});
      return layout;
    }
  }

  // Summary: the number of hidden cores is explicit, and the busiest three keep
  // the panel useful when not even a strip fits.
  summarise(std::min(max_rows, (grouping.groups.size() > 1 ? 1 : 0) +
                                    (cpu.cores.empty() ? 0 : 1)));
  layout.order = grouping.order;
  layout.groups = grouping.groups;
  std::vector<std::pair<double, int>> ranked;
  ranked.reserve(cpu.cores.size());
  for (const auto& core : cpu.cores) {
    if (core.percent.has_value()) ranked.emplace_back(*core.percent, core.index);
  }
  const std::size_t top = std::min<std::size_t>(3, ranked.size());
  std::partial_sort(ranked.begin(), ranked.begin() + static_cast<std::ptrdiff_t>(top),
                    ranked.end(), [](const auto& a, const auto& b) {
                      if (a.first != b.first) return a.first > b.first;
                      return a.second < b.second;
                    });
  for (std::size_t i = 0; i < top; ++i) layout.busiest.push_back(ranked[i].second);
  return layout;
}

bool gpu_speaks(const Snapshot& snapshot) {
  return snapshot.gpus.available() && !snapshot.gpus->empty();
}

bool environment_speaks(const Snapshot& snapshot) {
  if (!snapshot.environment.available()) return false;
  const auto& e = *snapshot.environment;
  return e.container || e.wsl || e.virtual_machine || e.cgroup_memory_limit.has_value() ||
         e.cgroup_cpu_limit.has_value();
}

std::optional<PanelId> panel_for_section(std::string_view section) {
  if (section == kSectionCpu) return PanelId::Cpu;
  if (section == kSectionMemory) return PanelId::Memory;
  if (section == kSectionDisks) return PanelId::Disk;
  if (section == kSectionNetwork) return PanelId::Network;
  if (section == kSectionProcesses) return PanelId::Processes;
  if (section == kSectionSensors) return PanelId::Sensors;
  if (section == kSectionGpu) return PanelId::Gpu;
  if (section == kSectionEnvironment) return PanelId::Environment;
  return std::nullopt;  // "system" and everything unknown: not a panel
}

std::optional<std::string> validate_panel_selection(const std::vector<std::string>& names) {
  for (const auto& name : names) {
    if (name == kSectionSystem) {
      return std::string("'system' has no dashboard panel; the header is always shown");
    }
    if (!panel_for_section(name)) {
      // The panel list in known-section order: every section identifier except
      // `system`.
      std::string valid;
      for (const auto s : {kSectionCpu, kSectionMemory, kSectionDisks, kSectionNetwork,
                           kSectionProcesses, kSectionGpu, kSectionSensors,
                           kSectionEnvironment}) {
        if (!valid.empty()) valid.append(", ");
        valid.append(s);
      }
      return std::format("unknown panel '{}'; valid panels: {}", name, valid);
    }
  }
  return std::nullopt;
}

namespace {

// Slow tiers state their age only once it is visibly more than one fast tick —
// the same threshold the panel badges use, so the overlay and the panel never
// disagree about whether a value is "this tick's".
constexpr std::chrono::milliseconds kTierAgeVisible{1500};

}  // namespace

std::string explain_text(const Snapshot& snapshot, bool ascii) {
  const std::string sep = ascii ? " - " : " \u2014 ";
  std::string out;
  const auto line = [&out](std::string text) {
    out += std::move(text);
    out.push_back('\n');
  };

  const auto window_text = [](std::chrono::milliseconds window) {
    if (window.count() >= 1000 && window.count() % 1000 == 0) {
      return std::format("{}s", window.count() / 1000);
    }
    return std::format("{}ms", window.count());
  };
  line(std::format("sampling window {}", window_text(snapshot.window)));

  // Every section gets a status line and, when the model carries one, the
  // source attempted — the same reason vocabulary `info --explain` prints.
  const auto section = [&](std::string_view name, const auto& metric) {
    if (const auto* failed = failing_section(snapshot, name)) {
      line(std::format("{}{}down since {} ({})", name, sep, format_clock(failed->since),
                       to_string(failed->why)));
    } else if (!metric.available()) {
      line(std::format("{}{}absent ({})", name, sep, to_string(metric.why())));
    } else {
      line(std::format("{}{}current", name, sep));
    }
    if (!metric.source().path.empty()) {
      line(std::format("  source {}", metric.source().path));
    }
  };

  section(kSectionSystem, snapshot.system);

  section(kSectionCpu, snapshot.cpu);
  if (snapshot.cpu.available()) {
    const auto& cpu = *snapshot.cpu;
    if (cpu.frequency_source != FrequencySource::None) {
      line(std::format("  frequency from {}",
                       cpu.frequency_source == FrequencySource::Sysfs ? "sysfs" : "cpuinfo"));
    } else if (cpu.frequency_why.has_value()) {
      line(std::format("  frequency absent ({})", to_string(*cpu.frequency_why)));
    }
    if (cpu.cpuset_known) {
      int outside = 0;
      int unreadable = 0;
      for (const auto& core : cpu.cores) {
        if (!core.in_cpuset) {
          ++outside;
          continue;  // out-of-cpuset is its own gap, not an unreadable rate
        }
        if (!core.percent.has_value()) ++unreadable;
      }
      if (outside > 0) {
        line(std::format("  {} of {} cores outside the cpuset", outside, cpu.cores.size()));
      }
      if (unreadable > 0) line(std::format("  {} core rates unreadable", unreadable));
    } else {
      int unreadable = 0;
      for (const auto& core : cpu.cores) {
        if (!core.percent.has_value()) ++unreadable;
      }
      if (unreadable > 0) line(std::format("  {} core rates unreadable", unreadable));
    }
  }

  section(kSectionMemory, snapshot.mem);

  section(kSectionDisks, snapshot.disks);
  if (snapshot.disks.available()) {
    for (const auto& disk : *snapshot.disks) {
      if (!disk.read_bps.has_value() && !disk.write_bps.has_value()) {
        line(std::format("  {}: no rate window yet", clean(disk.mount_point)));
      }
    }
  }

  section(kSectionNetwork, snapshot.net);
  if (snapshot.net.available()) {
    for (const auto& iface : *snapshot.net) {
      if (!iface.rx_bps.has_value() && !iface.tx_bps.has_value()) {
        line(std::format("  {}: no rate window yet", clean(iface.name)));
      }
    }
  }

  section(kSectionProcesses, snapshot.processes);
  if (snapshot.processes.available()) {
    if (snapshot.processes_age >= kTierAgeVisible) {
      line(std::format(
          "  age {}",
          format_duration(std::chrono::duration_cast<std::chrono::seconds>(snapshot.processes_age))));
    }
    if (snapshot.processes->dropped > 0) {
      line(std::format("  {} processes dropped by the scan cap", snapshot.processes->dropped));
    }
  }

  section(kSectionGpu, snapshot.gpus);

  section(kSectionSensors, snapshot.sensors);
  if (snapshot.sensors.available() && snapshot.sensors_age >= kTierAgeVisible) {
    line(std::format(
        "  age {}",
        format_duration(std::chrono::duration_cast<std::chrono::seconds>(snapshot.sensors_age))));
  }

  section(kSectionEnvironment, snapshot.environment);
  return out;
}

namespace {

// Whether the selection allows the panel to be a candidate at all. Excluded
// panels are a user choice, never a height sacrifice, so they must not reach
// plan.hidden.
bool wanted(const PanelSelection& selection, PanelId id) {
  if (!selection.limited) return true;
  return std::find(selection.panels.begin(), selection.panels.end(), id) != selection.panels.end();
}

int focus_of(PanelId id) {
  for (const auto& spec : kPanelSpecs) {
    if (spec.id == id) return spec.focus;
  }
  return -1;
}

}  // namespace

LayoutPlan plan_layout(int width, int height, const Snapshot& snapshot,
                       const PanelSelection& selection) {
  LayoutPlan plan;
  if (width < kMinDashboardWidth || height < kMinDashboardHeight) return plan;

  // Zoom renders exactly one panel across the interior: the user's latest and
  // most specific intent, so it overrides a selection. Nothing is sacrificed
  // here — no hidden note, no negotiation with height.
  if (selection.zoom != PanelId::Header) {
    const Box interior{0, 1, width, height - 2};
    plan.regions.push_back({PanelId::Header, -1, Box{0, 0, width, 1}});
    plan.regions.push_back({selection.zoom, focus_of(selection.zoom), interior});
    plan.regions.push_back({PanelId::Footer, -1, Box{0, height - 1, width, 1}});
    if (selection.zoom == PanelId::Cpu && snapshot.cpu.available()) {
      plan.cpu = choose_cpu_layout(interior.w - 4, std::max(1, interior.h - 3), *snapshot.cpu);
    }
    return plan;
  }


  const bool sensors_available = snapshot.sensors.available();

  // Wide terminals move the process table into a tall right-hand column and
  // stack the gauges on the left, so a long process list and every gauge are
  // visible at once. Narrow or short terminals keep the original single stack.
  if (width >= kWideLayoutWidth && height >= kWideLayoutHeight) {
    // The gauge column keeps a workable minimum but grows with the terminal:
    // a 240-column display gives the panels 80 cells, enough for the disk
    // rates and second addresses narrow widths drop. 100 is the ceiling where
    // the interior (96) reaches the IPv6 tier; beyond it the process table,
    // which stretches only its command field, takes the rest.
    constexpr int kGaugeMin = 50;
    constexpr int kGaugeMax = 100;
    const int left_w = std::clamp(width / 3, kGaugeMin, kGaugeMax);
    const Box interior{0, 1, width, height - 2};
    const auto column_boxes =
        split_cols(interior, std::vector<SplitSpec>{{left_w, 0}, {-1, 1}});
    const Box& left = column_boxes[0];
    const Box& right = column_boxes[1];

    // Height = two borders + one summary row + the chosen content rows. The
    // row budget is a third of the available column, capped at 16: core count
    // can no longer evict the other panels.
    const int cpu_max_rows = std::clamp(left.h / 3, 3, 16);
    CpuLayout cpu_layout;
    const bool show_cpu = wanted(selection, PanelId::Cpu);
    const bool show_mem = wanted(selection, PanelId::Memory);
    int cpu_height = show_cpu ? 3 : 0;
    if (show_cpu && snapshot.cpu.available()) {
      cpu_layout = choose_cpu_layout(left.w - 4, cpu_max_rows, *snapshot.cpu);
      cpu_height = 3 + cpu_layout.rows;
    }
    int mem_height = show_mem ? ((snapshot.mem.available() && snapshot.mem->swap_total.v > 0) ? 4
                                                                                              : 3)
                              : 0;
    int disk_full =
        2 + std::min<int>(4, snapshot.disks.available() ? static_cast<int>(snapshot.disks->size())
                                                        : 0);
    int net_full =
        2 + std::min<int>(3, snapshot.net.available() ? static_cast<int>(snapshot.net->size())
                                                      : 0);
    // The spare rows the process column leaves over go to the panels that use
    // them best: more mounts, more interfaces, a memory breakdown, and only
    // then quiet canvas at the bottom of the column. A tall memory box with a
    // blank interior would read as missing data.
    const int disk_max =
        2 + std::min<int>(10, snapshot.disks.available() ? mount_row_count(*snapshot.disks) : 0);
    const int net_max =
        2 + std::min<int>(16, snapshot.net.available() ? iface_row_count(*snapshot.net) : 0);
    constexpr int kMemMax = 6;  // used, swap, cached, buffers + two borders
    // The budget counts exactly the rows the card renders: a stopped fan is
    // filtered out of the panel, so reserving a row for it would leave a blank
    // interior row inside a bordered card.
    int sensor_rows = 0;
    if (snapshot.sensors.available()) {
      sensor_rows = static_cast<int>(snapshot.sensors->temps.size());
      for (const auto& fan : snapshot.sensors->fans) {
        if (fan.rpm > 0) ++sensor_rows;
      }
      if (snapshot.sensors->battery.has_value()) ++sensor_rows;
    }
    const int sensors_max = sensors_available ? 2 + std::min(12, sensor_rows) : 0;
    int sensors_height = sensors_available ? 2 + std::min(4, sensor_rows) : 0;
    // Context cards: reserved only when their source has something to say, and
    // the first things given up when the column runs out of height.
    bool show_gpu = gpu_speaks(snapshot) && wanted(selection, PanelId::Gpu);
    bool show_environment = environment_speaks(snapshot) && wanted(selection, PanelId::Environment);
    const int adapters = show_gpu ? static_cast<int>(snapshot.gpus->size()) : 0;
    int gpu_height = show_gpu ? 2 + std::min(4, adapters) : 0;
    const int gpu_max = show_gpu ? 2 + std::min(8, adapters) : 0;
    const int environment_height = show_environment ? 3 : 0;  // title + one line, boxed
    enum class PanelMode { Full, Compact, Hidden };
    PanelMode disk_mode = wanted(selection, PanelId::Disk) ? PanelMode::Full : PanelMode::Hidden;
    PanelMode net_mode = wanted(selection, PanelId::Network) ? PanelMode::Full : PanelMode::Hidden;
    bool show_sensors = sensors_available && wanted(selection, PanelId::Sensors);

    const auto height_of = [](PanelMode mode, int full) {
      return mode == PanelMode::Full ? full : (mode == PanelMode::Compact ? 1 : 0);
    };
    const auto left_total = [&]() {
      return cpu_height + mem_height + height_of(disk_mode, disk_full) +
             height_of(net_mode, net_full) + (show_sensors ? sensors_height : 0) +
             (show_gpu ? gpu_height : 0) + (show_environment ? environment_height : 0);
    };
    {
      int slack = left.h - left_total();
      if (slack > 0) {
        // Growth is per visible panel: a selection-excluded panel must not
        // consume slack that belongs to the canvas, or the plan stops tiling.
        const auto grow = [&slack](int& card, int max) {
          const int g = std::min(slack, std::max(0, max - card));
          card += g;
          slack -= g;
        };
        if (disk_mode == PanelMode::Full) grow(disk_full, disk_max);
        if (net_mode == PanelMode::Full) grow(net_full, net_max);
        if (show_mem) grow(mem_height, kMemMax);
        // The GPU card is the next filler: one more adapter per row, capped at
        // eight so a GPU farm cannot balloon it.
        if (show_gpu) grow(gpu_height, gpu_max);
        // The sensor card is the natural filler: it turns every remaining row
        // into another reading instead of blank canvas. Its maximum is zero
        // when no sensor speaks, so this is a no-op there.
        if (show_sensors) grow(sensors_height, sensors_max);
      }
    }

    // The process column always keeps the rest of the screen, so the left
    // column gives things up on its own: the context cards first, then
    // sensors, spare CPU rows, the swap row, then disk and network collapse
    // to summaries and disappear.
    if (left_total() > left.h && show_environment) {
      show_environment = false;
      plan.hidden.push_back("environment");
    }
    if (left_total() > left.h && show_gpu) {
      show_gpu = false;
      plan.hidden.push_back("gpu");
    }
    if (left_total() > left.h && show_sensors) {
      show_sensors = false;
      plan.hidden.push_back("sensors");
    }
    // The CPU panel downgrades Cells -> Heat -> Summary instead of dropping the
    // tail: shrinking its rows without re-choosing the mode would hide cores.
    for (int budget = cpu_max_rows;
         show_cpu && snapshot.cpu.available() && left_total() > left.h && budget > 0;) {
      --budget;
      cpu_layout = choose_cpu_layout(left.w - 4, budget, *snapshot.cpu);
      cpu_height = 3 + cpu_layout.rows;
    }
    while (left_total() > left.h && mem_height > 3) --mem_height;
    if (left_total() > left.h && disk_mode == PanelMode::Full) disk_mode = PanelMode::Compact;
    if (left_total() > left.h && net_mode == PanelMode::Full) net_mode = PanelMode::Compact;
    if (left_total() > left.h && disk_mode != PanelMode::Hidden) {
      disk_mode = PanelMode::Hidden;
      plan.hidden.push_back("disk");
    }
    if (left_total() > left.h && net_mode != PanelMode::Hidden) {
      net_mode = PanelMode::Hidden;
      plan.hidden.push_back("network");
    }
    // Last resort: even a minimal gauge column cannot fit, so hide it all and
    // let the process table take the whole interior.
    if (left_total() > left.h) {
      plan.hidden.push_back("gauges");
      plan.cpu = cpu_layout;
      plan.regions.push_back({PanelId::Header, -1, Box{0, 0, width, 1}});
      if (wanted(selection, PanelId::Processes)) {
        plan.regions.push_back({PanelId::Processes, 4, right});
      } else {
        plan.regions.push_back({PanelId::Canvas, -1, right});
      }
      plan.regions.push_back({PanelId::Footer, -1, Box{0, height - 1, width, 1}});
      return plan;
    }
    // Content limits can leave slack that no card wants. Give it to the last
    // visible card instead of leaving unpainted canvas inside the column: the
    // panels must tile the interior, and a bordered card that is taller than
    // its readings is honest about having room.
    // Surplus height goes to the visible cards, each capped at the rows its
    // data can honestly fill. Whatever no card wants becomes plain canvas at
    // the bottom of the column: it reads as "the gauges end here", never as a
    // bordered box of blank rows pretending to be a panel.
    int canvas_height = 0;
    if (const int leftover = left.h - left_total(); leftover > 0) {
      int pending = leftover;
      const auto absorb = [&pending](int& card, int max) {
        const int grow = std::min(pending, std::max(0, max - card));
        card += grow;
        pending -= grow;
      };
      if (show_sensors) absorb(sensors_height, sensors_max);
      if (pending > 0 && show_gpu) absorb(gpu_height, gpu_max);
      if (pending > 0 && net_mode == PanelMode::Full) absorb(net_full, net_max);
      if (pending > 0 && disk_mode == PanelMode::Full) absorb(disk_full, disk_max);
      if (pending > 0 && show_mem) absorb(mem_height, kMemMax);
      canvas_height = pending;
    }

    plan.regions.push_back({PanelId::Header, -1, Box{0, 0, width, 1}});
    std::vector<SplitSpec> specs;
    if (show_cpu) specs.push_back({cpu_height, 0});
    if (show_mem) specs.push_back({mem_height, 0});
    if (disk_mode != PanelMode::Hidden) specs.push_back({height_of(disk_mode, disk_full), 0});
    if (net_mode != PanelMode::Hidden) specs.push_back({height_of(net_mode, net_full), 0});
    if (show_sensors) specs.push_back({sensors_height, 0});
    if (show_gpu) specs.push_back({gpu_height, 0});
    if (show_environment) specs.push_back({environment_height, 0});
    if (canvas_height > 0) specs.push_back({canvas_height, 0});
    specs.push_back({-1, 0});  // anything the sacrifice rounds down to zero
    const auto left_boxes = split_rows(left, specs);
    std::size_t i = 0;
    plan.cpu = cpu_layout;
    if (show_cpu) plan.regions.push_back({PanelId::Cpu, 0, left_boxes[i++]});
    if (show_mem) plan.regions.push_back({PanelId::Memory, 1, left_boxes[i++]});
    if (disk_mode != PanelMode::Hidden) plan.regions.push_back({PanelId::Disk, 2, left_boxes[i++]});
    if (net_mode != PanelMode::Hidden) plan.regions.push_back({PanelId::Network, 3, left_boxes[i++]});
    if (show_sensors) plan.regions.push_back({PanelId::Sensors, -1, left_boxes[i++]});
    if (show_gpu) plan.regions.push_back({PanelId::Gpu, -1, left_boxes[i++]});
    if (show_environment) plan.regions.push_back({PanelId::Environment, -1, left_boxes[i++]});
    if (canvas_height > 0) plan.regions.push_back({PanelId::Canvas, -1, left_boxes[i++]});
    if (wanted(selection, PanelId::Processes)) {
      plan.regions.push_back({PanelId::Processes, 4, right});
    } else {
      plan.regions.push_back({PanelId::Canvas, -1, right});
    }
    plan.regions.push_back({PanelId::Footer, -1, Box{0, height - 1, width, 1}});
    return plan;
  }

  const int cpu_max_rows = std::clamp((height - 2) / 3, 3, 16);
  CpuLayout cpu_layout;
  const bool show_cpu = wanted(selection, PanelId::Cpu);
  const bool show_mem = wanted(selection, PanelId::Memory);
  int cpu_height = show_cpu ? 3 : 0;
  if (show_cpu && snapshot.cpu.available()) {
    cpu_layout = choose_cpu_layout(width - 4, cpu_max_rows, *snapshot.cpu);
    cpu_height = 3 + cpu_layout.rows;
  }
  // Usage plus a swap row need four rows (two borders, two interior); without
  // swap the panel closes up.
  int mem_height =
      show_mem ? ((snapshot.mem.available() && snapshot.mem->swap_total.v > 0) ? 4 : 3) : 0;
  const int disk_full =
      2 + std::min<int>(4, snapshot.disks.available() ? static_cast<int>(snapshot.disks->size()) : 0);
  const int net_full =
      2 + std::min<int>(3, snapshot.net.available() ? static_cast<int>(snapshot.net->size()) : 0);
  enum class PanelMode { Full, Compact, Hidden };
  PanelMode disk_mode = wanted(selection, PanelId::Disk) ? PanelMode::Full : PanelMode::Hidden;
  PanelMode net_mode = wanted(selection, PanelId::Network) ? PanelMode::Full : PanelMode::Hidden;
  bool show_sensors = sensors_available && wanted(selection, PanelId::Sensors);
  bool show_gpu = gpu_speaks(snapshot) && wanted(selection, PanelId::Gpu);
  bool show_environment = environment_speaks(snapshot) && wanted(selection, PanelId::Environment);
  bool show_processes = wanted(selection, PanelId::Processes);

  constexpr int kProcessMin = 3;     // title + heading + one row
  constexpr int kProcessTarget = 8;  // what a usable table wants when it fits
  const auto height_of = [](PanelMode mode, int full) {
    return mode == PanelMode::Full ? full : (mode == PanelMode::Compact ? 1 : 0);
  };
  const auto total = [&](int cpu_h, int mem_h) {
    return 1 + cpu_h + mem_h + (show_sensors ? 1 : 0) + (show_gpu ? 1 : 0) +
           (show_environment ? 1 : 0) + height_of(disk_mode, disk_full) +
           height_of(net_mode, net_full) + 1;
  };

  // Sacrifice in order: the context strips, then disk and network collapse to
  // their one-line summaries, then the CPU gives up numeric cells but never the
  // heat strip (one glyph per core) while the process table still has rows to
  // give. Only after the swap row, the process table and even the disk and
  // network summaries are gone may the CPU fall to its summary tier: every core
  // represented outranks the peripheral panels.
  if (total(cpu_height, mem_height) + kProcessTarget > height && show_environment) {
    show_environment = false;
    plan.hidden.push_back("environment");
  }
  if (total(cpu_height, mem_height) + kProcessTarget > height && show_gpu) {
    show_gpu = false;
    plan.hidden.push_back("gpu");
  }
  if (total(cpu_height, mem_height) + kProcessTarget > height && show_sensors) {
    show_sensors = false;
    plan.hidden.push_back("sensors");
  }
  // The summaries are one row each; compacting them first buys the CPU its rows
  // instead of spending the core representation to protect panels that were
  // themselves about to collapse.
  if (total(cpu_height, mem_height) + kProcessTarget > height && disk_mode == PanelMode::Full) {
    disk_mode = PanelMode::Compact;
  }
  if (total(cpu_height, mem_height) + kProcessTarget > height && net_mode == PanelMode::Full) {
    net_mode = PanelMode::Compact;
  }
  // Re-choose rather than only shrinking: a smaller budget downgrades the mode
  // (Cells -> Heat) and keeps every core represented. A shrink that would land
  // on the summary tier is refused here — losing every core to buy a row is the
  // defect this order exists to prevent; the last-resort downgrade below runs
  // only once nothing else can give.
  for (int budget = cpu_max_rows;
       show_cpu && snapshot.cpu.available() &&
       total(cpu_height, mem_height) + kProcessTarget > height && budget > 0;) {
    --budget;
    const CpuLayout candidate = choose_cpu_layout(width - 4, budget, *snapshot.cpu);
    if (candidate.mode == CpuViewMode::Summary) break;
    cpu_layout = candidate;
    cpu_height = 3 + candidate.rows;
  }
  // The swap row is a memory detail, cheaper than any core.
  while (total(cpu_height, mem_height) + kProcessTarget > height && mem_height > 3) {
    --mem_height;
  }
  const auto required = [&](int cpu_h, int mem_h) {
    return total(cpu_h, mem_h) + (show_processes ? kProcessMin : 0);
  };
  if (required(cpu_height, mem_height) > height && show_processes) {
    show_processes = false;
    plan.hidden.push_back("processes");
  }
  if (required(cpu_height, mem_height) > height && disk_mode != PanelMode::Hidden) {
    disk_mode = PanelMode::Hidden;
    plan.hidden.push_back("disk");
  }
  if (required(cpu_height, mem_height) > height && net_mode != PanelMode::Hidden) {
    net_mode = PanelMode::Hidden;
    plan.hidden.push_back("network");
  }
  // Last resort: not even the heat strip plus everything that remains fits, so
  // the CPU falls to its summary tier — the one that states the hidden count
  // and names the key that still reaches every core. Two content rows are the
  // most the tier uses (hot list + socket/numa averages) and what fits at the
  // minimum size once disk, network and processes are gone.
  if (required(cpu_height, mem_height) > height && show_cpu && snapshot.cpu.available() &&
      cpu_layout.mode != CpuViewMode::Summary) {
    cpu_layout = choose_cpu_layout(width - 4, 2, *snapshot.cpu);
    cpu_height = 3 + cpu_layout.rows;
  }

  int fixed = total(cpu_height, mem_height);
  int process_height = show_processes ? std::max(kProcessMin, height - fixed) : 0;
  int canvas_height = 0;
  if (!show_processes) {
    // Nothing else may grow by a fractional row, so the memory panel absorbs
    // the slack and the layout still exactly fills the screen. A selection
    // that excluded memory leaves the slack as deliberate canvas instead of
    // rendering a panel the user did not ask for.
    const int slack = std::max(0, height - fixed);
    if (show_mem) {
      mem_height += slack;
    } else {
      canvas_height = slack;
    }
    fixed = total(cpu_height, mem_height);
  }

  std::vector<SplitSpec> specs;
  specs.push_back({1, 0});  // header
  if (show_cpu) specs.push_back({cpu_height, 0});
  if (show_mem) specs.push_back({mem_height, 0});
  if (show_sensors) specs.push_back({1, 0});
  if (show_gpu) specs.push_back({1, 0});
  if (show_environment) specs.push_back({1, 0});
  if (disk_mode != PanelMode::Hidden) specs.push_back({height_of(disk_mode, disk_full), 0});
  if (net_mode != PanelMode::Hidden) specs.push_back({height_of(net_mode, net_full), 0});
  if (show_processes) specs.push_back({process_height, 0});
  if (canvas_height > 0) specs.push_back({canvas_height, 0});
  specs.push_back({1, 0});  // footer

  const Box area{0, 0, width, height};
  const auto boxes = split_rows(area, specs);
  std::size_t index = 0;
  plan.cpu = cpu_layout;
  plan.regions.push_back({PanelId::Header, -1, boxes[index++]});
  if (show_cpu) plan.regions.push_back({PanelId::Cpu, 0, boxes[index++]});
  if (show_mem) plan.regions.push_back({PanelId::Memory, 1, boxes[index++]});
  if (show_sensors) plan.regions.push_back({PanelId::Sensors, -1, boxes[index++]});
  if (show_gpu) plan.regions.push_back({PanelId::Gpu, -1, boxes[index++]});
  if (show_environment) plan.regions.push_back({PanelId::Environment, -1, boxes[index++]});
  if (disk_mode != PanelMode::Hidden) plan.regions.push_back({PanelId::Disk, 2, boxes[index++]});
  if (net_mode != PanelMode::Hidden) plan.regions.push_back({PanelId::Network, 3, boxes[index++]});
  if (show_processes) plan.regions.push_back({PanelId::Processes, 4, boxes[index++]});
  if (canvas_height > 0) plan.regions.push_back({PanelId::Canvas, -1, boxes[index++]});
  plan.regions.push_back({PanelId::Footer, -1, boxes[index++]});
  return plan;
}

LayoutPlan plan_layout(int width, int height, const Snapshot& snapshot) {
  return plan_layout(width, height, snapshot, PanelSelection{});
}

std::vector<PanelRegion> dashboard_regions(int width, int height, const Snapshot& snapshot) {
  return plan_layout(width, height, snapshot).regions;
}

const PanelSpec* panel_for_focus(int focus) {
  for (const auto& spec : kPanelSpecs) {
    if (spec.focus == focus) return &spec;
  }
  return nullptr;
}

Frame build_too_small(int width, int height, GlyphMode glyphs) {
  Frame frame(std::max(width, 1), std::max(height, 1));
  frame.fill(Style{ColorRole::Default});
  const std::string message = std::format("terminal too small ({}x{}); need at least {}x{}",
                                          width, height, kMinDashboardWidth,
                                          kMinDashboardHeight);
  frame.put_text(0, 0, fit(message, frame.width(), glyphs == GlyphMode::Ascii),
                 Style{ColorRole::Warn});
  return frame;
}

Frame build_dashboard(int width, int height, const Snapshot& snapshot,
                      const DashboardState& state, GlyphMode glyphs) {
  return build_dashboard(width, height, snapshot, state, glyphs,
                         plan_layout(width, height, snapshot));
}

Frame build_dashboard(int width, int height, const Snapshot& snapshot,
                      const DashboardState& state, GlyphMode glyphs,
                      const LayoutPlan& plan) {
  Frame frame(std::max(width, 1), std::max(height, 1));
  if (width < kMinDashboardWidth || height < kMinDashboardHeight) {
    return build_too_small(width, height, glyphs);
  }
  const bool ascii = glyphs == GlyphMode::Ascii;
  frame.fill(Style{ColorRole::Default});

  // The monitor plans once and carries the CPU layout for hit-testing. A
  // hand-built plan may not have one; recompute from the box it allocated
  // rather than rendering the default Summary with zero content.
  CpuLayout cpu_layout = plan.cpu;
  if (!cpu_layout.valid && snapshot.cpu.available()) {
    for (const auto& region : plan.regions) {
      if (region.panel != PanelId::Cpu) continue;
      cpu_layout = choose_cpu_layout(region.box.w - 4, std::max(0, region.box.h - 3),
                                     *snapshot.cpu);
      break;
    }
  }

  for (const auto& region : plan.regions) {
    switch (region.panel) {
      case PanelId::Header: header(frame, region.box, snapshot, state, ascii); break;
      case PanelId::Cpu:
        cpu_panel(frame, region.box, snapshot, state, cpu_layout, ascii, state.focus == 0);
        break;
      case PanelId::Memory:
        memory_panel(frame, region.box, snapshot, ascii, state.focus == 1);
        break;
      case PanelId::Disk: disk_panel(frame, region.box, snapshot, ascii, state.focus == 2); break;
      case PanelId::Network:
        network_panel(frame, region.box, snapshot, state, ascii, state.focus == 3);
        break;
      case PanelId::Processes: process_panel(frame, region.box, snapshot, state, ascii); break;
      case PanelId::Sensors: sensors_panel(frame, region.box, snapshot, ascii, false); break;
      case PanelId::Gpu: gpu_panel(frame, region.box, snapshot, ascii, false); break;
      case PanelId::Environment:
        environment_panel(frame, region.box, snapshot, ascii, false);
        break;
      case PanelId::Canvas:
        break;  // deliberate emptiness: the background fill shows through
      case PanelId::Footer: footer(frame, region.box, state, snapshot, plan, ascii); break;
      default: break;
    }
  }

  if (state.mode == "detail") {
    // The per-core view replaces the data panels; the header and footer stay so
    // the host context and the quit hint are never lost.
    const Box area{0, 1, width, height - 2};
    detail_panel(frame, area, snapshot, state, ascii);
    const auto& header_region = plan.regions.front();
    header(frame, header_region.box, snapshot, state, ascii);
    const auto& footer_region = plan.regions.back();
    footer(frame, footer_region.box, state, snapshot, plan, ascii);
  } else if (state.mode == "help") {
    // The help view replaces the data panels so every binding fits; the header
    // and footer stay so the context is not lost.
    const Box area{0, 1, width, height - 2};
    help_panel(frame, area, ascii, " KEYS ", state.help, state.scroll);
    const auto& header_region = plan.regions.front();
    header(frame, header_region.box, snapshot, state, ascii);
    const auto& footer_region = plan.regions.back();
    footer(frame, footer_region.box, state, snapshot, plan, ascii);
  } else if (state.mode == "explain") {
    // The explain overlay is the help machinery over different content: the
    // shown snapshot's availability story, built by the monitor per redraw.
    const Box area{0, 1, width, height - 2};
    help_panel(frame, area, ascii, " EXPLAIN ", state.explain, state.scroll);
    const auto& header_region = plan.regions.front();
    header(frame, header_region.box, snapshot, state, ascii);
    const auto& footer_region = plan.regions.back();
    footer(frame, footer_region.box, state, snapshot, plan, ascii);
  }
  return frame;
}

}  // namespace vt
