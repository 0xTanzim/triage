#include "render/dashboard.hpp"

#include <algorithm>
#include <cmath>
#include <format>
#include <string>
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

// How many core-bar columns fit a panel of `width` cells. Wide panels split the
// cores over two columns so an 8-thread CPU shows every core; narrow ones keep
// a single column.
int core_columns(int width, std::size_t cores) {
  return (width >= 56 && cores > 4) ? 2 : 1;
}

int core_rows(std::size_t cores, int columns) {
  return columns <= 1 ? static_cast<int>(cores)
                      : static_cast<int>((cores + 1) / 2);
}

void draw_core_bar(Frame& frame, int x, int y, int bar_width, std::size_t index,
                   const std::optional<double>& percent, bool ascii) {
  frame.put_text(x, y, std::format("c{:<2}", index), Style{ColorRole::Dim});
  if (!percent.has_value()) {
    // A core with no delta this tick is not idle; it is unread. Render the
    // dash where the value belongs and leave the track unpainted.
    frame.put_text(x + 5 + bar_width, y, "--", Style{ColorRole::Dim});
    return;
  }
  frame.bar(x + 4, y, bar_width, *percent / 100.0, Style{ColorRole::Bar},
            Style{ColorRole::BarEmpty}, ascii);
  frame.put_text(x + 5 + bar_width, y, std::format("{:>4.0f}%", *percent),
                 Style{ColorRole::Default});
}

void cpu_panel(Frame& frame, const Box& box, const Snapshot& snapshot,
               const DashboardState& state, bool ascii, bool focused) {
  panel_title(frame, box, "CPU", {}, ascii, focused);
  if (box.h < 2 || box.w < 8) return;
  if (!snapshot.cpu.available()) {
    frame.put_text(box.x + 2, box.y + 1, fit(unavailable_text(snapshot, kSectionCpu, ascii),
                                             box.w - 4, ascii),
                   Style{ColorRole::Warn});
    return;
  }
  const auto& cpu = *snapshot.cpu;

  // The sparkline of recent total utilisation sits at the right of the summary
  // row when there is room for it. The summary leads with the load and core
  // count so a narrow panel truncates the model name, never the numbers.
  const int spark_width = (box.w >= 44 && state.cpu_history.size() > 1)
                              ? std::min<int>(16, box.w / 3)
                              : 0;
  const int summary_width = box.w - 4 - (spark_width > 0 ? spark_width + 2 : 0);
  const int columns = core_columns(box.w - 4, cpu.core_percent.size());
  const int rows_reserved = box.y + box.h - 1 - (box.y + 2);
  // A core the panel has no row for is never rendered as if it were fine: the
  // summary carries a "+N more" note. It lives on the summary line because a
  // height-starved panel may have no other row to put it on.
  const int missing =
      static_cast<int>(cpu.core_percent.size()) - std::min<int>(rows_reserved * columns,
                                                                static_cast<int>(cpu.core_percent.size()));
  const std::string more = missing > 0 ? std::format("  +{} more", missing) : std::string{};
  // Order matters: the summary leads with the numbers, and a truncating panel
  // eats the model name before it ever eats the "+N more" honesty note.
  const std::string summary =
      std::format("{}  {}C / {}T{}  {}",
                  cpu.total_percent.has_value() ? std::format("{:.1f}%", *cpu.total_percent)
                                                : std::string("--"),
                  cpu.physical_cores, cpu.logical_cores, more,
                  cpu.model.empty() ? "CPU" : cpu.model);
  frame.put_text(box.x + 2, box.y + 1, fit(summary, summary_width, ascii), Style{ColorRole::Header});
  if (spark_width > 0) {
    frame.sparkline(box.x + box.w - spark_width - 2, box.y + 1, spark_width, state.cpu_history,
                    Style{ColorRole::Accent}, ascii);
  }

  const int bar_x = box.x + 2;
  int row = box.y + 2;
  if (columns == 1) {
    const int bar_width = std::max(4, box.w - 16);
    for (std::size_t i = 0; i < cpu.core_percent.size() && row < box.y + box.h - 1; ++i) {
      draw_core_bar(frame, bar_x, row++, bar_width, i, cpu.core_percent[i], ascii);
    }
  } else {
    // Two columns of label + bar + percent; each column is half the interior
    // width, and the bars leave room for the four-digit percentage.
    const int col_width = (box.w - 4) / 2;
    const int bar_width = std::max(4, col_width - 10);
    const int second_x = bar_x + col_width;
    const int pairs = std::min<int>(rows_reserved,
                                    core_rows(cpu.core_percent.size(), 2));
    for (int pair = 0; pair < pairs; ++pair) {
      const std::size_t left = static_cast<std::size_t>(pair) * 2;
      const std::size_t right = left + 1;
      const int y = box.y + 2 + pair;
      draw_core_bar(frame, bar_x, y, bar_width, left, cpu.core_percent[left], ascii);
      if (right < cpu.core_percent.size()) {
        draw_core_bar(frame, second_x, y, bar_width, right, cpu.core_percent[right], ascii);
      }
    }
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
    const int bar_width = std::min(24, box.x + box.w - 2 - tail_width - 1 - bar_x);
    if (bar_width >= 6) {
      frame.put_text(box.x + 2, row, head, Style{ColorRole::Default});
      // The fill colour escalates as the disk fills; the percentage stays, so
      // colour is never the only signal.
      frame.bar(bar_x, row, bar_width, d.use_percent / 100.0,
                Style{severity(d.use_percent, ColorRole::Bar)}, Style{ColorRole::BarEmpty},
                ascii);
      frame.put_text(box.x + box.w - 2 - tail_width, row, tail, Style{ColorRole::Default});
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
    const std::string line =
        box.w >= 68
            ? std::format("{:<10} {:<8} {:<15} {}", name, state_text, clean(n.ipv4), rates)
            : std::format("{:<10} {:<6} {}", name, state_text, rates);
    // An interface with no traffic recedes; a busy one stands out. State text
    // stays on every row, so colour is never the only signal.
    frame.put_text(box.x + 2, row, fit(line, box.w - 4, ascii),
                   Style{active ? ColorRole::Default : ColorRole::Dim});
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
  panel_title(frame, box, "SENSORS", {}, ascii, focused);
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
    frame.put_text(box.x + 2, row,
                   fit(std::format("{:<14} {} {}", "battery", charge, clean(battery.state)),
                       box.w - 4, ascii),
                   Style{low ? ColorRole::Warn : ColorRole::Dim});
  }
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
    badge = age.empty() ? std::format("{} procs", summary.total)
                        : std::format("{} procs  {}", summary.total, age);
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
          if (p.cpu_percent.has_value()) role = severity(*p.cpu_percent, ColorRole::Default);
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
void help_panel(Frame& frame, const Box& box, bool ascii, std::string_view text, int offset) {
  frame.box(box.x, box.y, box.w, box.h, Style{ColorRole::Border}, ascii);
  frame.put_text(box.x + 2, box.y, " KEYS ",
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
  if (!plan.hidden.empty()) {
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
  if (box.w >= 110) {
    hint = joined("q quit", separator) + joined("p pause", separator) +
           joined("/ filter", separator) + joined("s sort", separator) +
           joined("r reverse", separator) + joined("t theme", separator) + "? help";
  } else {
    hint = joined("q quit", separator) + joined("/ filter", separator) +
           joined("t theme", separator) + "? help";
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
                                        {SortColumn::Cpu, "CPU%", 6},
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

LayoutPlan plan_layout(int width, int height, const Snapshot& snapshot) {
  LayoutPlan plan;
  if (width < kMinDashboardWidth || height < kMinDashboardHeight) return plan;

  const int cores = snapshot.cpu.available()
                        ? static_cast<int>(snapshot.cpu->core_percent.size())
                        : 0;
  const bool sensors_available = snapshot.sensors.available();

  // Wide terminals move the process table into a tall right-hand column and
  // stack the gauges on the left, so a long process list and every gauge are
  // visible at once. Narrow or short terminals keep the original single stack.
  if (width >= kWideLayoutWidth && height >= kWideLayoutHeight) {
    constexpr int kLeftMin = 50;   // keeps a full down-reason line readable
    const int left_w = std::clamp(width / 4, kLeftMin, 64);
    const Box interior{0, 1, width, height - 2};
    const auto column_boxes =
        split_cols(interior, std::vector<SplitSpec>{{left_w, 0}, {-1, 1}});
    const Box& left = column_boxes[0];
    const Box& right = column_boxes[1];

    // Height = two borders + one summary row + the core grid.
    int cpu_height = 3 + core_rows(static_cast<std::size_t>(cores),
                                   core_columns(left.w - 4, static_cast<std::size_t>(cores)));
    int mem_height = (snapshot.mem.available() && snapshot.mem->swap_total.v > 0) ? 4 : 3;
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
    const int sensor_rows =
        snapshot.sensors.available()
            ? static_cast<int>(snapshot.sensors->temps.size() + snapshot.sensors->fans.size() +
                               (snapshot.sensors->battery.has_value() ? 1 : 0))
            : 0;
    const int sensors_max = sensors_available ? 2 + std::min(12, sensor_rows) : 0;
    int sensors_height = sensors_available ? 2 + std::min(4, sensor_rows) : 0;
    enum class PanelMode { Full, Compact, Hidden };
    PanelMode disk_mode = PanelMode::Full;
    PanelMode net_mode = PanelMode::Full;
    bool show_sensors = sensors_available;

    const auto height_of = [](PanelMode mode, int full) {
      return mode == PanelMode::Full ? full : (mode == PanelMode::Compact ? 1 : 0);
    };
    const auto left_total = [&]() {
      return cpu_height + mem_height + height_of(disk_mode, disk_full) +
             height_of(net_mode, net_full) + (show_sensors ? sensors_height : 0);
    };
    {
      int slack = left.h - left_total();
      if (slack > 0) {
        const int disk_grow = std::min(slack, std::max(0, disk_max - disk_full));
        disk_full += disk_grow;
        slack -= disk_grow;
        const int net_grow = std::min(slack, std::max(0, net_max - net_full));
        net_full += net_grow;
        slack -= net_grow;
        const int mem_grow = std::min(slack, std::max(0, kMemMax - mem_height));
        mem_height += mem_grow;
        slack -= mem_grow;
        // The sensor card is the natural filler: it turns every remaining row
        // into another reading instead of blank canvas.
        const int sensors_grow = std::min(slack, std::max(0, sensors_max - sensors_height));
        sensors_height += sensors_grow;
      }
    }

    // The process column always keeps the rest of the screen, so the left
    // column gives things up on its own: sensors, spare CPU rows, the swap
    // row, then disk and network collapse to summaries and disappear.
    if (left_total() > left.h && show_sensors) {
      show_sensors = false;
      plan.hidden.push_back("sensors");
    }
    while (left_total() > left.h && cpu_height > 3) --cpu_height;
    while (left_total() > left.h && mem_height > 3) --mem_height;
    if (left_total() > left.h) disk_mode = PanelMode::Compact;
    if (left_total() > left.h) net_mode = PanelMode::Compact;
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
      plan.regions.push_back({PanelId::Header, -1, Box{0, 0, width, 1}});
      plan.regions.push_back({PanelId::Processes, 4, right});
      plan.regions.push_back({PanelId::Footer, -1, Box{0, height - 1, width, 1}});
      return plan;
    }

    plan.regions.push_back({PanelId::Header, -1, Box{0, 0, width, 1}});
    std::vector<SplitSpec> specs = {{cpu_height, 0}, {mem_height, 0}};
    if (disk_mode != PanelMode::Hidden) specs.push_back({height_of(disk_mode, disk_full), 0});
    if (net_mode != PanelMode::Hidden) specs.push_back({height_of(net_mode, net_full), 0});
    if (show_sensors) specs.push_back({sensors_height, 0});
    specs.push_back({-1, 0});  // anything the sacrifice rounds down to zero
    const auto left_boxes = split_rows(left, specs);
    std::size_t i = 0;
    plan.regions.push_back({PanelId::Cpu, 0, left_boxes[i++]});
    plan.regions.push_back({PanelId::Memory, 1, left_boxes[i++]});
    if (disk_mode != PanelMode::Hidden) plan.regions.push_back({PanelId::Disk, 2, left_boxes[i++]});
    if (net_mode != PanelMode::Hidden) plan.regions.push_back({PanelId::Network, 3, left_boxes[i++]});
    if (show_sensors) plan.regions.push_back({PanelId::Sensors, -1, left_boxes[i++]});
    plan.regions.push_back({PanelId::Processes, 4, right});
    plan.regions.push_back({PanelId::Footer, -1, Box{0, height - 1, width, 1}});
    return plan;
  }

  int cpu_height = 3 + core_rows(static_cast<std::size_t>(cores),
                                 core_columns(width - 4, static_cast<std::size_t>(cores)));
  // Usage plus a swap row need four rows (two borders, two interior); without
  // swap the panel closes up.
  int mem_height =
      (snapshot.mem.available() && snapshot.mem->swap_total.v > 0) ? 4 : 3;
  const int disk_full =
      2 + std::min<int>(4, snapshot.disks.available() ? static_cast<int>(snapshot.disks->size()) : 0);
  const int net_full =
      2 + std::min<int>(3, snapshot.net.available() ? static_cast<int>(snapshot.net->size()) : 0);
  enum class PanelMode { Full, Compact, Hidden };
  PanelMode disk_mode = PanelMode::Full;
  PanelMode net_mode = PanelMode::Full;
  bool show_sensors = sensors_available;
  bool show_processes = true;

  constexpr int kProcessMin = 3;     // title + heading + one row
  constexpr int kProcessTarget = 8;  // what a usable table wants when it fits
  const auto height_of = [](PanelMode mode, int full) {
    return mode == PanelMode::Full ? full : (mode == PanelMode::Compact ? 1 : 0);
  };
  const auto total = [&](int cpu_h, int mem_h) {
    return 1 + cpu_h + mem_h + (show_sensors ? 1 : 0) + height_of(disk_mode, disk_full) +
           height_of(net_mode, net_full) + 1;
  };

  // Sacrifice in order: the sensor strip, spare CPU rows, the swap row, then
  // the disk and network panels shrink to a single summary line each, then the
  // process table gives way. CPU and memory usage are the last things to go.
  if (total(cpu_height, mem_height) + kProcessTarget > height && show_sensors) {
    show_sensors = false;
    plan.hidden.push_back("sensors");
  }
  while (total(cpu_height, mem_height) + kProcessTarget > height && cpu_height > 3) {
    --cpu_height;
  }
  while (total(cpu_height, mem_height) + kProcessTarget > height && mem_height > 3) {
    --mem_height;
  }
  if (total(cpu_height, mem_height) + kProcessTarget > height) disk_mode = PanelMode::Compact;
  if (total(cpu_height, mem_height) + kProcessTarget > height) net_mode = PanelMode::Compact;
  const auto required = [&](int cpu_h, int mem_h) {
    return total(cpu_h, mem_h) + (show_processes ? kProcessMin : 0);
  };
  if (required(cpu_height, mem_height) > height) {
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

  int fixed = total(cpu_height, mem_height);
  int process_height = show_processes ? std::max(kProcessMin, height - fixed) : 0;
  if (!show_processes) {
    // Nothing else may grow by a fractional row, so the memory panel absorbs
    // the slack and the layout still exactly fills the screen.
    mem_height += std::max(0, height - fixed);
    fixed = total(cpu_height, mem_height);
  }

  std::vector<SplitSpec> specs = {{1, 0}, {cpu_height, 0}, {mem_height, 0}};
  if (show_sensors) specs.push_back({1, 0});
  if (disk_mode != PanelMode::Hidden) specs.push_back({height_of(disk_mode, disk_full), 0});
  if (net_mode != PanelMode::Hidden) specs.push_back({height_of(net_mode, net_full), 0});
  if (show_processes) specs.push_back({process_height, 0});
  specs.push_back({1, 0});

  const Box area{0, 0, width, height};
  const auto boxes = split_rows(area, specs);
  std::size_t index = 0;
  plan.regions.push_back({PanelId::Header, -1, boxes[index++]});
  plan.regions.push_back({PanelId::Cpu, 0, boxes[index++]});
  plan.regions.push_back({PanelId::Memory, 1, boxes[index++]});
  if (show_sensors) plan.regions.push_back({PanelId::Sensors, -1, boxes[index++]});
  if (disk_mode != PanelMode::Hidden) plan.regions.push_back({PanelId::Disk, 2, boxes[index++]});
  if (net_mode != PanelMode::Hidden) plan.regions.push_back({PanelId::Network, 3, boxes[index++]});
  if (show_processes) plan.regions.push_back({PanelId::Processes, 4, boxes[index++]});
  plan.regions.push_back({PanelId::Footer, -1, boxes[index++]});
  return plan;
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

  for (const auto& region : plan.regions) {
    switch (region.panel) {
      case PanelId::Header: header(frame, region.box, snapshot, state, ascii); break;
      case PanelId::Cpu: cpu_panel(frame, region.box, snapshot, state, ascii, state.focus == 0); break;
      case PanelId::Memory:
        memory_panel(frame, region.box, snapshot, ascii, state.focus == 1);
        break;
      case PanelId::Disk: disk_panel(frame, region.box, snapshot, ascii, state.focus == 2); break;
      case PanelId::Network:
        network_panel(frame, region.box, snapshot, state, ascii, state.focus == 3);
        break;
      case PanelId::Processes: process_panel(frame, region.box, snapshot, state, ascii); break;
      case PanelId::Sensors: sensors_panel(frame, region.box, snapshot, ascii, false); break;
      case PanelId::Footer: footer(frame, region.box, state, snapshot, plan, ascii); break;
      default: break;
    }
  }

  if (state.mode == "help") {
    // The help view replaces the data panels so every binding fits; the header
    // and footer stay so the context is not lost.
    const Box area{0, 1, width, height - 2};
    help_panel(frame, area, ascii, state.help, state.scroll);
    const auto& header_region = plan.regions.front();
    header(frame, header_region.box, snapshot, state, ascii);
    const auto& footer_region = plan.regions.back();
    footer(frame, footer_region.box, state, snapshot, plan, ascii);
  }
  return frame;
}

}  // namespace vt
