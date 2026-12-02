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
std::string tree_prefix(const ProcRow& row, bool ascii) {
  std::string out;
  for (int level = 1; level < row.depth; ++level) {
    const bool ancestor_last = (row.ancestor_last_mask & (1U << (level - 1))) != 0;
    out += ancestor_last ? "   " : (ascii ? "|  " : "\u2502  ");
  }
  if (row.depth > 0) {
    out += row.last_child ? (ascii ? "`- " : "\u2514\u2500 ")
                          : (ascii ? "|- " : "\u251c\u2500 ");
  }
  return out;
}

void draw_workload_title(Frame& frame, const Box& box, const CockpitState& state, bool ascii,
                         int meta_start) {
  if (box.w < 8) return;
  const bool focused = state.focus == PanelId::Processes;
  const Style title = make_style(focused ? ColorRole::Accent : ColorRole::Header, ColorRole::Panel,
                                 focused);
  const Style dim = make_style(ColorRole::Dim, ColorRole::Panel);
  const Style active = make_style(ColorRole::Accent, ColorRole::Panel, true);
  const Style bracket = make_style(focused ? ColorRole::Focus : ColorRole::Dim, ColorRole::Panel,
                                   focused);
  int x = box.x + 1;
  const int limit = std::max(x + 2, meta_start - 1);
  const auto add = [&](std::string_view text, const Style& style) {
    if (x >= limit) return;
    const int width = display_width(text);
    if (x + width > limit) {
      put(frame, x, box.y, limit - x, text, style, ascii);
      x = limit;
      return;
    }
    put(frame, x, box.y, width, text, style, ascii);
    x += width;
  };
  add(" WORKLOADS ", title);
  // The full strip with arrows is the intended look at normal widths; the
  // compact strip keeps every lens reachable at the 50-column floor.
  const bool roomy = limit - x >= 44;
  if (focused) add(" [", bracket);
  if (focused && roomy) add(ascii ? "< " : "\u25c0 ", bracket);
  bool first = true;
  for (const Lens lens : {Lens::Apps, Lens::Services, Lens::Containers, Lens::Ports, Lens::Tree}) {
    if (!first) add(roomy ? " \u00b7 " : " ", dim);
    std::string_view label = lens_name(lens);
    if (!roomy) {
      if (lens == Lens::Services) label = "Svc";
      else if (lens == Lens::Containers) label = "Ctr";
    }
    add(label, lens == state.lens ? active : dim);
    first = false;
  }
  if (focused && roomy) add(ascii ? " >] " : " \u25b6] ", bracket);
  else if (focused) add("] ", bracket);
  else add(" ", dim);
}

void draw_port_title(Frame& frame, const Box& box, const CockpitState& state, bool ascii,
                     int meta_start) {
  if (box.w < 8) return;
  const bool focused = state.focus == PanelId::Ports;
  const Style title = make_style(focused ? ColorRole::Accent : ColorRole::Header, ColorRole::Panel,
                                 focused);
  const Style dim = make_style(ColorRole::Dim, ColorRole::Panel);
  const Style active = make_style(ColorRole::Accent, ColorRole::Panel, true);
  const Style bracket = make_style(focused ? ColorRole::Focus : ColorRole::Dim, ColorRole::Panel,
                                   focused);
  int x = box.x + 1;
  const int limit = std::max(x + 2, meta_start - 1);
  const auto add = [&](std::string_view text, const Style& style) {
    if (x >= limit) return;
    const int width = display_width(text);
    if (x + width > limit) {
      put(frame, x, box.y, limit - x, text, style, ascii);
      x = limit;
      return;
    }
    put(frame, x, box.y, width, text, style, ascii);
    x += width;
  };
  add(" PORTS & NET ", title);
  const bool roomy = limit - x >= 40;
  add(" [", bracket);
  if (roomy) add(ascii ? "< " : "\u25c0 ", bracket);
  bool first = true;
  for (const PortLens lens : {PortLens::Dev, PortLens::Exposed, PortLens::All,
                              PortLens::Conns, PortLens::Ifaces}) {
    if (!first) add(roomy ? " \u00b7 " : " ", dim);
    add(port_lens_name(lens), lens == state.port_lens ? active : dim);
    first = false;
  }
  if (roomy) add(ascii ? " >] " : " \u25b6] ", bracket);
  else add("] ", bracket);
}
void add_right_col(Pen& line, int width, std::string_view text, Style style,
                   bool leading_space = true) {
  static constexpr std::string_view kSpaces = "                ";
  if (leading_space) line.add(" ", style);
  const int w = display_width(text);
  int pad = width - w;
  while (pad > 0) {
    const int chunk = std::min(pad, static_cast<int>(kSpaces.size()));
    line.add(kSpaces.substr(0, static_cast<std::size_t>(chunk)), style);
    pad -= chunk;
  }
  line.add(text, style);
}

void add_pid_col(Pen& line, Pid pid, Style style) {
  std::array<char, 24> buf{};
  const auto [end, ec] = std::to_chars(buf.data(), buf.data() + buf.size(), pid.v);
  const std::string_view digits =
      ec == std::errc{} ? std::string_view(buf.data(), static_cast<std::size_t>(end - buf.data()))
                        : std::string_view{};
  add_right_col(line, 7, digits, style, false);
  line.add("  ", style);
}
}  // namespace

void render_processes(Frame& frame, const Box& box, const Snapshot& snapshot,
                      const CockpitState& state, bool ascii, bool ports_panel,
                      const Snapshot* baseline, CockpitModelCache* cache) {
  const bool focused = state.focus == (ports_panel ? PanelId::Ports : PanelId::Processes);
  std::vector<ProcRow> owned_rows;
  const std::vector<ProcRow>& rows =
      cache != nullptr
          ? cached_workload_rows(snapshot, state, ports_panel, *cache)
          : (owned_rows = ports_panel ? build_port_rows(snapshot, state)
                                      : build_process_rows(snapshot, state));

  int hidden_ports = 0;
  const bool need_hidden_ports =
      (ports_panel && state.port_lens == PortLens::Dev) ||
      (!ports_panel && state.lens == Lens::Ports);
  if (need_hidden_ports && !state.show_hidden && state.filter.empty() &&
      snapshot.ports.available()) {
    for (const auto& port : *snapshot.ports) {
      if (port.hidden_default && port_matches(port, state.filter)) ++hidden_ports;
    }
  }
  std::string meta;
  if (ports_panel) {
    if (state.port_lens == PortLens::Ifaces) {
      const auto visible = visible_interfaces(snapshot, state);
      const std::size_t total = snapshot.net.available() ? snapshot.net->size() : 0;
      meta = std::format("{} {}", visible.size(),
                         visible.size() == 1 ? "iface" : "ifaces");
      if (state.filter.empty() && total > visible.size()) {
        meta += std::format(" \u00b7 +{} hidden", total - visible.size());
      }
    } else if (state.port_lens == PortLens::Dev) {
      meta = std::format("{} dev", rows.size());
      // A search deliberately reveals matching hidden sockets, so claiming
      // they are still hidden would be false.
      if (hidden_ports > 0 && !state.show_hidden && state.filter.empty()) {
        meta += std::format(" \u00b7 +{} sys/ipc (:all)", hidden_ports);
      }
    } else if (state.port_lens == PortLens::Exposed) {
      meta = std::format("{} exposed", rows.size());
    } else if (state.port_lens == PortLens::Conns) {
      const std::size_t n = snapshot.connections.available() ? snapshot.connections->size() : 0;
      meta = std::format("{} flows", n);
    } else {
      meta = std::format("{} sockets", rows.size());
    }
    if (!state.filter.empty()) meta += std::format(" \u00b7 filter \"{}\"", state.filter);
  } else if (state.lens == Lens::Ports) {
    meta = std::format("{} ports", rows.size());
    if (hidden_ports > 0 && !state.show_hidden && state.filter.empty()) {
      meta += std::format(" \u00b7 +{} sys/ipc (:all)", hidden_ports);
    }
    if (!state.filter.empty()) meta += std::format(" \u00b7 filter \"{}\"", state.filter);
  } else {
    meta = std::format("{} shown", rows.size());
    if (snapshot.processes.available() && (*snapshot.processes)->dropped > 0) {
      meta += std::format(" \u00b7 +{} dropped", (*snapshot.processes)->dropped);
    }
    if (!state.filter.empty()) meta += std::format(" \u00b7 filter \"{}\"", state.filter);
    if (state.order_locked) meta += " \u00b7 locked";
  }
  PanelContent area;
  if (ports_panel) {
    const std::string panel_meta = box.w >= 56 ? meta : std::string{};
    area = draw_panel(frame, box, "", panel_meta, focused, ascii);
    int meta_start = box.x + box.w - 1;
    if (!panel_meta.empty()) {
      const std::string meta_text = " " + panel_meta + " ";
      const int meta_w = display_width(meta_text);
      if (meta_w <= box.w - 10) meta_start = box.x + box.w - 1 - meta_w;
    }
    draw_port_title(frame, box, state, ascii, meta_start);
  } else {
    // The lens strip outranks the count/status meta: at the 50-column floor
    // the meta would clip "Tree" into "T-", so it is shed first.
    const std::string panel_meta = box.w >= 56 ? meta : std::string{};
    // The title is painted as styled segments (active lens, dim inactive
    // lenses), so draw_panel leaves it empty and only carves out the meta.
    area = draw_panel(frame, box, "", panel_meta, focused, ascii);
    int meta_start = box.x + box.w - 1;
    if (!panel_meta.empty()) {
      const std::string meta_text = " " + panel_meta + " ";
      const int meta_w = display_width(meta_text);
      if (meta_w <= box.w - 10) meta_start = box.x + box.w - 1 - meta_w;
    }
    draw_workload_title(frame, box, state, ascii, meta_start);
  }

  if (area.h <= 0) return;
  if (ports_panel && state.port_lens == PortLens::Ifaces) {
    render_ifaces(frame, area, snapshot, state, ascii);
    return;
  }
  if (ports_panel && state.port_lens == PortLens::Conns) {
    render_connections(frame, area, snapshot, state, ascii);
    return;
  }
  if (!snapshot.processes.available() && !snapshot.ports.available()) {
    put(frame, area.x, area.y, area.w,
        std::format("processes {} ({})", to_string(snapshot.processes.why()),
                    snapshot.processes.source().path),
        make_style(ColorRole::Dim), ascii);
    return;
  }
  if (ports_panel || state.lens == Lens::Ports) {
    render_port_table(frame, area, rows, state, ascii);
    return;
  }
  if (!snapshot.processes.available()) {
    put(frame, area.x, area.y, area.w,
        std::format("processes {} ({})", to_string(snapshot.processes.why()),
                    snapshot.processes.source().path),
        make_style(ColorRole::Dim), ascii);
    return;
  }

  // Workloads table. Width selects the column set, mirroring the prototype's
  // breakpoint shedding: FDs goes first, then disk I/O. Header and rows share
  // one width contract so a value can never shift its column.
  const ProcColumnLayout columns =
      proc_columns(area.w, baseline != nullptr && baseline->processes.available());
  const bool show_delta = columns.show_delta;
  const bool show_io = columns.show_io;
  const bool show_fds = columns.show_fds;
  const int name_width = columns.name_width;
  const auto sort_label = [&](std::string_view label, SortColumn column) {
    if (state.sort != column || state.order_locked || state.lens == Lens::Tree) {
      return std::string(label);
    }
    return std::string(label) + (state.sort_descending ? "\u25bc" : "\u25b2");
  };
  const auto header_line = [&] {
    const std::string_view name_header =
        state.lens == Lens::Containers
            ? "CONTAINER"
            : (state.lens == Lens::Services ? "SERVICE / UNIT" : "PROCESS / APP");
    const Style dim = make_style(ColorRole::Dim);
    Pen hdr(frame, area.x, area.y, area.w, ascii);
    add_right_col(hdr, 7, sort_label("PID", SortColumn::Pid), dim, false);
    hdr.add("  ", dim);
    hdr.add(pad_field(sort_label(name_header, SortColumn::Name), name_width, ascii), dim);
    hdr.add("  ", dim);
    add_right_col(hdr, 2, sort_label("ST", SortColumn::State), dim, false);
    add_right_col(hdr, 7, sort_label("CPU%", SortColumn::Cpu), dim);
    add_right_col(hdr, 7, sort_label("MEM", SortColumn::Memory), dim);
    if (show_delta) add_right_col(hdr, 8, "DELTA", dim);
    if (show_io) add_right_col(hdr, 10, sort_label("DISK I/O", SortColumn::Io), dim);
    if (show_fds) add_right_col(hdr, 11, sort_label("FDs", SortColumn::Fds), dim);
  };
  header_line();

  if (rows.empty()) {
    std::string message;
    if (!state.filter.empty()) {
      message = std::format("no workloads match \"{}\" (Esc clears)", state.filter);
    } else if (state.lens == Lens::Containers) {
      message = "no container cgroups found (Docker/Podman/libpod)";
    } else if (state.lens == Lens::Services) {
      message = "no active systemd services or containers found";
    } else {
      message = "no processes match the current lens";
    }
    put(frame, area.x, area.y + 1, area.w, message, make_style(ColorRole::Dim), ascii);
    return;
  }

  const ProcViewport viewport = process_viewport(rows, state.selected_pid, area.h);
  const int list_rows = viewport.rows;
  const int selected_index = viewport.selected;
  const int first = viewport.first;
  for (int i = 0; i < list_rows && first + i < static_cast<int>(rows.size()); ++i) {
    const int index = first + i;
    const auto& row = rows[static_cast<std::size_t>(index)];
    const bool selected = index == selected_index;
    const Style base = make_style(ColorRole::Default, selected ? ColorRole::Selected : ColorRole::Panel,
                                  selected);
    Pen line(frame, area.x, area.y + 1 + i, area.w, ascii);
    if (selected) {
      frame.fill_rect(area.x, line.y, area.w, 1, base);
    }
    const ColorRole row_bg = selected ? ColorRole::Selected : ColorRole::Panel;
    std::string name_prefix;
    const bool structural =
        state.lens == Lens::Tree || row.child ||
        (state.lens == Lens::Apps && row.has_children);
    // The selection is already carried by the row background and bright PID.
    // A second triangle next to a group's expand glyph or a tree connector
    // made the hierarchy noisy.
    if (selected && !structural) name_prefix = ascii ? "> " : "\u25b8 ";
    if (state.lens == Lens::Tree) {
      name_prefix += tree_prefix(row, ascii);
    } else if (row.child) {
      name_prefix += ascii ? "  `- " : "  \u2514\u2500 ";
    } else if (state.lens == Lens::Apps && row.has_children) {
      name_prefix += row.expanded ? (ascii ? "v " : "\u25be ")
                                  : (ascii ? "> " : "\u25b8 ");
    }
    std::string base_name = name_prefix + row.name;
    if (row.count > 1) base_name += std::format(" ({})", row.count);

    std::string container_badge;
    ColorRole badge_role = ColorRole::Dim;
    if (row.container_row) {
      if (row.limit_percent.has_value()) {
        container_badge += std::format(" {:.0f}% lim", *row.limit_percent);
        if (*row.limit_percent >= 100.0) badge_role = ColorRole::Critical;
        else if (*row.limit_percent >= 85.0) badge_role = ColorRole::Warn;
      }
      if (row.throttle_percent.has_value() && *row.throttle_percent >= 0.5) {
        container_badge += std::format(" thr {:.0f}%", *row.throttle_percent);
        if (*row.throttle_percent >= 5.0) badge_role = ColorRole::Warn;
      }
    }
    const std::string_view port_tag = row.port;
    const int badge_width = container_badge.empty() ? 0 : display_width(container_badge);
    const int port_width = port_tag.empty() ? 0 : display_width(port_tag) + 1;

    add_pid_col(line, row.pid,
                make_style(selected ? ColorRole::Bright : ColorRole::Dim, row_bg));
    const auto name_style =
        make_style(row.state == 'D' ? ColorRole::Critical : ColorRole::Default, row_bg, selected);
    const int base_name_w = display_width(base_name);
    if (base_name_w + badge_width + port_width <= name_width) {
      // Gestalt proximity: place :port immediately after the process name rather
      // than detached across empty padding.
      line.add(base_name, name_style);
      if (port_width > 0) {
        line.add(" ", make_style(ColorRole::Default, row_bg));
        line.add(port_tag, make_style(ColorRole::Accent, row_bg, selected));
      }
      const int used_w = base_name_w + port_width;
      const int pad_after = std::max(0, name_width - badge_width - used_w);
      if (pad_after > 0) {
        line.add(std::string(static_cast<std::size_t>(pad_after), ' '), name_style);
      }
      if (badge_width > 0) {
        line.add(container_badge, make_style(badge_role, row_bg, selected));
      }
    } else if ((base_name_w + badge_width <= name_width) ||
               (badge_width > 0 && badge_width < name_width)) {
      // The container limit badge is diagnostic data; shed the port tag first.
      line.add(pad_field(base_name, name_width - badge_width, ascii), name_style);
      line.add(container_badge, make_style(badge_role, row_bg, selected));
    } else if (base_name_w + port_width <= name_width) {
      line.add(pad_field(base_name, name_width - port_width, ascii), name_style);
      line.add(" ", make_style(ColorRole::Default, row_bg));
      line.add(port_tag, make_style(ColorRole::Accent, row_bg, selected));
    } else {
      line.add(pad_field(base_name, name_width, ascii), name_style);
    }
    line.add("  ", make_style(state_color(row.state), row_bg));
    add_right_col(line, 2, cpu_state_text(row.state, ascii),
                  make_style(state_color(row.state), row_bg), false);
    const std::string cpu_field = fmt_percent(row.cpu, ascii);
    add_right_col(line, 7, cpu_field, make_style(cpu_color(row.cpu.value_or(0.0)), row_bg));
    add_right_col(line, 7, fmt_compact_bytes(row.mem.v),
                  make_style(ColorRole::Default, row_bg));
    if (show_delta) {
      std::optional<long long> delta;
      if (baseline != nullptr && baseline->processes.available()) {
        long long base_rss = -1;
        if (state.lens == Lens::Apps) {
          long long sum = 0;
          bool found = false;
          for (const auto& process : (*baseline->processes)->all) {
            if (process.name != row.name) continue;
            sum += static_cast<long long>(process.rss.v);
            found = true;
          }
          if (found) base_rss = sum;
        } else if (state.lens == Lens::Containers) {
          long long sum = 0;
          bool found = false;
          for (const auto& process : (*baseline->processes)->all) {
            if (process.container != row.name) continue;
            sum += static_cast<long long>(process.rss.v);
            found = true;
          }
          if (found) base_rss = sum;
        } else {
          for (const auto& process : (*baseline->processes)->all) {
            if (process.pid.v != row.pid.v) continue;
            base_rss = static_cast<long long>(process.rss.v);
            break;
          }
        }
        if (base_rss >= 0) {
          delta = static_cast<long long>(row.mem.v) - base_rss;
        }
      }
      if (!delta.has_value()) {
        line.add(std::format(" {:>8}", std::string(dot(ascii))),
                 make_style(selected ? ColorRole::Default : ColorRole::Dim, row_bg));
      } else {
        const long long magnitude = *delta < 0 ? -*delta : *delta;
        const std::string text = std::format(
            "{}{}", *delta > 0 ? "+" : *delta < 0 ? "-" : " ",
            fmt_compact_bytes(static_cast<std::uint64_t>(magnitude)));
        line.add(std::format(" {:>8}", text),
                 make_style(*delta > 0 ? ColorRole::Warn
                                       : *delta < 0 ? ColorRole::Good : ColorRole::Dim,
                            row_bg));
      }
    }
    if (show_io) {
      add_right_col(line, 10, fmt_rate(row.io_bps, ascii),
                    make_style(selected ? ColorRole::Default : ColorRole::Dim, row_bg));
    }
    if (show_fds) {
      const bool tight =
          row.fd_grouped
              ? (row.worst_fd_ratio > 0.75)
              : (row.fd_limit.has_value() && row.fds.has_value() && *row.fd_limit > 0 &&
                 static_cast<std::int64_t>(*row.fds) * 4 >
                     static_cast<std::int64_t>(*row.fd_limit) * 3);
      const std::string fd_text =
          (row.fd_grouped && row.fds.has_value() && row.worst_fd_ratio >= 0.0)
              ? std::format("{} ({:.0f}%)", *row.fds, row.worst_fd_ratio * 100.0)
              : fmt_fd_ratio(row.fds, row.fd_limit, ascii);
      add_right_col(line, 11, fd_text,
                    make_style(tight ? ColorRole::Warn : selected ? ColorRole::Default
                                                                  : ColorRole::Dim,
                               row_bg));
    }
  }
}
}  // namespace vt::render_internal
