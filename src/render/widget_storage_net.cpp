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
void render_storage_detail(Frame& frame, const PanelContent& area, const Snapshot& snapshot,
                           const CockpitState& state, const std::vector<const DiskSample*>& mounts,
                           bool ascii) {
  int y = area.y;
  const int bottom = area.y + area.h;
  std::string query = state.filter;
  std::transform(query.begin(), query.end(), query.begin(),
                 [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  const auto matches = [&query](std::string_view text) {
    if (query.empty()) return true;
    std::string hay(text);
    std::transform(hay.begin(), hay.end(), hay.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return hay.find(query) != std::string::npos;
  };
  std::map<std::string, const DiskSample*> mount_by_device;
  for (const auto* mount : mounts) {
    mount_by_device.emplace(device_short(mount->device), mount);
  }

  const bool show_model = area.w >= 68;
  const bool show_smart = area.w >= 76;
  const int model_width = show_smart ? 18 : 12;
  if (y < bottom) {
    std::string header = std::format("{:<10}", "DEVICE");
    if (show_model) header += " " + pad_field("MODEL", model_width, ascii);
    header += std::format(" {:>6} {:>8} {:>8} {:>5} {:>5} {:>4}", "SIZE", "READ", "WRITE",
                          "IOPS", "LAT", "UTIL");
    if (show_smart) header += std::format(" {:>4}", "TEMP");
    put(frame, area.x, y++, area.w, header, make_style(ColorRole::Dim), ascii);
  }

  struct Row {
    const DeviceSample* device{nullptr};
    const DiskSample* mount{nullptr};
    bool child{false};
    bool last{false};
    std::string label;
  };
  std::vector<Row> rows;
  if (snapshot.devices.available()) {
    const auto& devices = *snapshot.devices;
    for (const auto& disk : devices) {
      if (disk.type != "disk") continue;
      std::vector<Row> children;
      for (const auto& part : devices) {
        if (part.type != "part" || part.parent != disk.name) continue;
        const auto mount_it = mount_by_device.find(part.name);
        const DiskSample* mount = mount_it == mount_by_device.end() ? nullptr : mount_it->second;
        if (mount == nullptr && !state.show_hidden) continue;
        std::string hay = part.name;
        if (mount != nullptr) hay += " " + mounts_text(*mount) + " " + mount->fstype;
        if (!matches(hay) && !matches(disk.name) && !matches(disk.model)) continue;
        children.push_back(Row{&part, mount, true, false, {}});
      }
      // A whole-disk mount (rare) and a disk with no partition child.
      const auto disk_mount = mount_by_device.find(disk.name);
      if (children.empty() && disk_mount == mount_by_device.end()) {
        if (!matches(disk.name) && !matches(disk.model)) continue;
      } else if (!matches(disk.name) && !matches(disk.model) &&
                 !std::any_of(children.begin(), children.end(), [&](const Row& row) {
                   return row.mount != nullptr && matches(mounts_text(*row.mount));
                 })) {
        continue;
      }
      if (!children.empty()) children.back().last = true;
      rows.push_back(Row{&disk, nullptr, false, false, {}});
      for (auto& child : children) rows.push_back(std::move(child));
    }
  }
  if (rows.empty()) {
    // No /sys/block metadata: show the mount rows rather than an empty panel.
    for (const auto* mount : mounts) {
      if (!matches(mounts_text(*mount) + " " + mount->device + " " + mount->fstype)) continue;
      rows.push_back(Row{nullptr, mount, false, false, {}});
    }
  }
  std::size_t drawn = 0;
  for (const auto& row : rows) {
    if (y >= bottom) break;
    ++drawn;
    if (!row.child) {
      if (row.device != nullptr) {
        const auto& device = *row.device;
        Pen line(frame, area.x, y++, area.w, ascii);
        line.add(pad_field(device.name, 10, ascii),
                 make_style(ColorRole::Bright));
        if (show_model) {
          line.add(" " + pad_field(device.model, model_width, ascii),
                   make_style(ColorRole::Dim));
        }
        line.add(std::format(" {:>6}", fmt_compact_bytes(device.size.v)),
                 make_style(ColorRole::Default));
        line.add(std::format(" {:>8}", fmt_rate(device.read_bps, ascii)),
                 make_style(ColorRole::Dim));
        line.add(std::format(" {:>8}", fmt_rate(device.write_bps, ascii)),
                 make_style(ColorRole::Dim));
        line.add(std::format(" {:>5}", fmt_iops(device.iops, ascii)),
                 make_style(ColorRole::Dim));
        line.add(std::format(" {:>5}", fmt_latency(device.latency_ms, ascii)),
                 make_style(device.latency_ms.value_or(0.0) > 15.0 ? ColorRole::Critical
                                                                   : ColorRole::Dim));
        line.add(std::format(" {:>4}", device.util_percent.has_value()
                                           ? std::format("{:.0f}%", *device.util_percent)
                                           : std::string(dash(ascii))),
                 make_style(device.util_percent.value_or(0.0) > 80.0 ? ColorRole::Warn
                                                                     : ColorRole::Dim));
        if (show_smart) {
          const std::string smart = device.temp_celsius.has_value()
                                        ? std::format("{:.0f}C", *device.temp_celsius)
                                        : device.smart;
          line.add(" " + pad_field(smart.empty() ? std::string(dot(ascii)) : smart, 4, ascii),
                   make_style(device.temp_celsius.value_or(0.0) >= 70.0 ? ColorRole::Warn
                                                                        : ColorRole::Dim));
        }
      } else if (row.mount != nullptr) {
        // Fallback when /sys/block is unavailable.
        const auto& mount = *row.mount;
        Pen line(frame, area.x, y++, area.w, ascii);
        line.add(pad_field(device_short(mount.device), 10, ascii),
                 make_style(ColorRole::Bright));
        line.add(" " + pad_field(mounts_text(mount), 22, ascii),
                 make_style(ColorRole::Default));
        line.add(" " + pad_field(mount.fstype, 7, ascii), make_style(ColorRole::Dim));
        line.add(std::format(" {:>4.0f}%", mount.use_percent),
                 make_style(severity_role(mount.use_percent)));
      }
    } else {
      const auto& part = *row.device;
      Pen line(frame, area.x, y++, area.w, ascii);
      line.add(row.last ? (ascii ? "`- " : "\u2514\u2500 ") : (ascii ? "|- " : "\u251c\u2500 "),
               make_style(ColorRole::Border));
      line.add(pad_field(part.name, 10, ascii), make_style(ColorRole::Dim));
      if (row.mount != nullptr) {
        const int mount_w = area.w >= 78 ? 16 : 12;
        line.add(" " + pad_field(mounts_text(*row.mount), mount_w, ascii),
                 make_style(ColorRole::Default));
        line.add(" " + pad_field(row.mount->fstype, 6, ascii), make_style(ColorRole::Dim));
        if (area.w >= 72 && row.mount->total.v > 0) {
          const std::string cap = std::format("{}/{}", fmt_compact_bytes(row.mount->used.v),
                                              fmt_compact_bytes(row.mount->total.v));
          const std::uint64_t avail_b =
              row.mount->total.v >= row.mount->used.v ? row.mount->total.v - row.mount->used.v : 0;
          line.add(std::format(" {:>11} {:>6}", cap, fmt_compact_bytes(avail_b)),
                   make_style(ColorRole::Dim));
        }
        if (area.w >= 64) {
          line.add(" ", make_style(ColorRole::Dim));
          draw_meter(frame, line.col, line.y, 8, row.mount->use_percent / 100.0,
                     severity_role(row.mount->use_percent), ascii);
          line.col += 8;
        }
        line.add(std::format(" {:>3.0f}%", row.mount->use_percent),
                 make_style(severity_role(row.mount->use_percent)));
      } else {
        line.add(" " + fmt_compact_bytes(part.size.v) + " unmounted",
                 make_style(ColorRole::Dim));
      }
    }
  }
  if (drawn < rows.size() && y < bottom) {
    put(frame, area.x, y++, area.w,
        std::format("+{} more (:all / filter)", rows.size() - drawn),
        make_style(ColorRole::Dim), ascii);
  }

  // Bottom section: who is actually driving this disk right now?
  if (y + 2 < bottom) {
    ++y;
    draw_rule(frame, area.x, y++, area.w, ascii, "ACTIVE DISK I/O");
    const auto culprits = build_io_culprits(snapshot, state);
    if (culprits.empty()) {
      put(frame, area.x, y, area.w, "no active disk I/O", make_style(ColorRole::Dim), ascii);
      return;
    }
    const bool show_tot = area.w >= 68;
    std::string io_hdr =
        std::format("{:>7} {:<16} {:>2} {:>8} {:>8}", "PID", "PROCESS", "ST", "READ/s", "WRITE/s");
    if (show_tot) io_hdr += std::format(" {:>7} {:>7}", "TOT R", "TOT W");
    put(frame, area.x, y++, area.w, io_hdr, make_style(ColorRole::Dim), ascii);
    const int list_rows = std::max(0, bottom - y);
    int sel_idx = 0;
    for (int i = 0; i < static_cast<int>(culprits.size()); ++i) {
      if (culprits[static_cast<std::size_t>(i)]->pid.v == state.selected_io_pid.v) {
        sel_idx = i;
        break;
      }
    }
    const int first = list_rows > 0 && sel_idx >= list_rows ? sel_idx - list_rows + 1 : 0;
    for (int i = 0; i < list_rows && first + i < static_cast<int>(culprits.size()); ++i) {
      const auto& process = *culprits[static_cast<std::size_t>(first) +
                                      static_cast<std::size_t>(i)];
      const bool selected = process.pid.v == state.selected_io_pid.v;
      Pen line(frame, area.x, y + i, area.w, ascii);
      if (selected) {
        frame.fill_rect(area.x, line.y, area.w, 1,
                        make_style(ColorRole::Default, ColorRole::Selected, true));
      }
      const ColorRole bg = selected ? ColorRole::Selected : ColorRole::Panel;
      line.add(std::format("{:>7}", process.pid.v),
               make_style(selected ? ColorRole::Bright : ColorRole::Dim, bg));
      line.add(" " + pad_field(process.name, 16, ascii),
               make_style(ColorRole::Default, bg, selected));
      line.add(std::format(" {:>2}", process.state_char == 'D' ? "D" : "·"),
               make_style(process.state_char == 'D' ? ColorRole::Critical : ColorRole::Dim, bg));
      line.add(std::format(" {:>8}", fmt_rate(process.io_read_bps, ascii)),
               make_style(ColorRole::Dim, bg));
      line.add(std::format(" {:>8}", fmt_rate(process.io_write_bps, ascii)),
               make_style(ColorRole::Dim, bg));
      if (show_tot) {
        line.add(std::format(" {:>7}", process.session_io_read.has_value()
                                           ? fmt_compact_bytes(*process.session_io_read)
                                           : std::string(dash(ascii))),
                 make_style(ColorRole::Dim, bg));
        line.add(std::format(" {:>7}", process.session_io_write.has_value()
                                           ? fmt_compact_bytes(*process.session_io_write)
                                           : std::string(dash(ascii))),
                 make_style(ColorRole::Dim, bg));
      }
    }
  }
}
}  // namespace

void render_disk(Frame& frame, const Box& box, const Snapshot& snapshot,
                 const CockpitState& state, bool ascii) {
  const bool focused = state.focus == PanelId::Disk;
  std::vector<const DiskSample*> visible;
  std::vector<const DiskSample*> detail_mounts;
  int hidden = 0;
  std::string disk_query = state.filter;
  std::transform(disk_query.begin(), disk_query.end(), disk_query.begin(),
                 [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  const auto disk_matches = [&disk_query](const DiskSample& disk) {
    if (disk_query.empty()) return true;
    std::string haystack = disk.mount_point + " " + disk.device + " " + disk.fstype;
    for (const auto& mount : disk.mounts) haystack += " " + mount;
    std::transform(haystack.begin(), haystack.end(), haystack.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return haystack.find(disk_query) != std::string::npos;
  };
  const bool detail = state.workspace == 4 || state.zoom == PanelId::Disk;
  if (snapshot.disks.available()) {
    for (const auto& disk : *snapshot.disks) {
      const bool real_block =
          disk.device.rfind("/dev/", 0) == 0 && disk.device.rfind("/dev/loop", 0) != 0;
      if (detail && real_block && disk_matches(disk)) {
        detail_mounts.push_back(&disk);
      }
      // /boot, loop devices and pseudo filesystems stay behind the hidden
      // toggle; `a`/`:all` reveals them. The disk tree shows physical disks
      // separately, so the mount table is not the only storage evidence.
      if (!state.show_hidden && disk.hidden_default) {
        ++hidden;
        continue;
      }
      if (!disk_matches(disk)) continue;
      visible.push_back(&disk);
      if (detail && !real_block) detail_mounts.push_back(&disk);
    }
  }
  std::string meta = hidden > 0 ? std::format("+{} (:all)", hidden) : "all mounts";
  if (detail) {
    const std::size_t devices = snapshot.devices.available() ? snapshot.devices->size() : 0;
    meta = std::format("{} {} \u00b7 {} {}", visible.size(),
                       visible.size() == 1 ? "mount" : "mounts", devices,
                       devices == 1 ? "device" : "devices");
    if (snapshot.mem.available() && snapshot.mem->dirty.has_value() &&
        snapshot.mem->dirty->v >= 16ULL * 1024ULL * 1024ULL) {
      meta += std::format(" \u00b7 Dirty {}", fmt_compact_bytes(snapshot.mem->dirty->v));
    }
    if (hidden > 0) meta += std::format(" \u00b7 +{} hidden", hidden);
  }
  const PanelContent area = draw_panel(frame, box, "STORAGE", meta, focused, ascii);
  if (!snapshot.disks.available()) {
    // The hardware table can still be useful when the mount table failed.
    if (detail && snapshot.devices.available()) {
      render_storage_detail(frame, area, snapshot, state, detail_mounts, ascii);
      return;
    }
    put(frame, area.x, area.y, area.w,
        std::format("storage {} ({})", to_string(snapshot.disks.why()),
                    snapshot.disks.source().path),
        make_style(ColorRole::Dim), ascii);
    return;
  }
  if (detail) {
    render_storage_detail(frame, area, snapshot, state, detail_mounts, ascii);
    return;
  }
  if (visible.empty()) {
    const std::string message =
        !state.filter.empty()
            ? std::format("no mounts match \"{}\"", state.filter)
            : hidden > 0 ? std::format("{} mounts hidden; :all shows them", hidden)
                         : "no filesystems";
    put(frame, area.x, area.y, area.w, message, make_style(ColorRole::Dim), ascii);
    return;
  }
  int y = area.y;
  const int n_disks = static_cast<int>(visible.size());
  const bool two_lines = area.h >= n_disks * 2;
  const bool gap_between = two_lines && n_disks > 1 && area.h >= n_disks * 3 - 1;
  const bool overflow =
      n_disks > std::max(1, area.h / (two_lines ? 2 : 1));
  const int bottom = area.y + area.h - (overflow ? 1 : 0);
  std::size_t drawn = 0;
  for (std::size_t di = 0; di < visible.size(); ++di) {
    const auto* disk = visible[di];
    if (di > 0 && gap_between && y < bottom) ++y;
    if (y >= bottom) break;
    ++drawn;
    if (two_lines) {
      const int bar_w = clamp_int(area.w - 28, 6, std::max(8, area.w / 3));
      {
        Pen row(frame, area.x, y++, area.w, ascii);
        row.add(std::format("{:<11}", clip_text(mounts_text(*disk), 11, ascii)),
                make_style(ColorRole::Default));
        row.add(" ", make_style(ColorRole::Default));
        draw_meter(frame, row.col, row.y, bar_w, disk->use_percent / 100.0,
                   severity_role(disk->use_percent), ascii);
        row.col += bar_w + 1;
        row.add(std::format("{:>3.0f}%", disk->use_percent),
                make_style(severity_role(disk->use_percent)));
        if (disk->total.v > 0 && area.w >= 34) {
          row.right(std::format("{}/{}", fmt_compact_bytes(disk->used.v),
                                fmt_compact_bytes(disk->total.v)),
                    make_style(ColorRole::Dim));
        }
      }
      if (y < bottom) {
        Pen row(frame, area.x, y++, area.w, ascii);
        row.add(std::format("{} \u00b7 {}", clip_text(disk->device, 18, ascii),
                            clip_text(disk->fstype, 10, ascii)),
                make_style(ColorRole::Dim));
        row.add("  R:", make_style(ColorRole::Dim));
        row.add(fmt_rate(disk->read_bps, ascii), make_style(ColorRole::Dim));
        row.add(" W:", make_style(ColorRole::Dim));
        row.add(fmt_rate(disk->write_bps, ascii), make_style(ColorRole::Dim));
        if (disk->latency_ms.has_value()) {
          row.add(std::format("  {:.1f}ms", *disk->latency_ms),
                  make_style(*disk->latency_ms > 15.0 ? ColorRole::Critical : ColorRole::Dim));
        }
      }
    } else {
      // Multi-disk server mode: preserve mount, gauge, %, used/total, and I/O on 1 row.
      const int bar_w = clamp_int(area.w - 40, 5, 10);
      Pen row(frame, area.x, y++, area.w, ascii);
      row.add(std::format("{:<12}", clip_text(mounts_text(*disk), 12, ascii)),
              make_style(ColorRole::Default));
      row.add(" ", make_style(ColorRole::Default));
      draw_meter(frame, row.col, row.y, bar_w, disk->use_percent / 100.0,
                 severity_role(disk->use_percent), ascii);
      row.col += bar_w + 1;
      row.add(std::format("{:>3.0f}%", disk->use_percent),
              make_style(severity_role(disk->use_percent)));
      if (disk->total.v > 0 && area.w >= 36) {
        row.add(std::format(" {:>9}", std::format("{}/{}", fmt_compact_bytes(disk->used.v),
                                                  fmt_compact_bytes(disk->total.v))),
                make_style(ColorRole::Dim));
      }
      if (area.w >= 46) {
        std::string io_tag;
        if (disk->write_bps.value_or(0.0) >= disk->read_bps.value_or(0.0) &&
            disk->write_bps.value_or(0.0) >= 1.0) {
          io_tag = "W:" + fmt_rate(disk->write_bps, ascii);
        } else if (disk->read_bps.value_or(0.0) >= 1.0) {
          io_tag = "R:" + fmt_rate(disk->read_bps, ascii);
        } else if (disk->latency_ms.has_value()) {
          io_tag = std::format("{:.1f}ms", *disk->latency_ms);
        } else {
          io_tag = std::string(dot(ascii));
        }
        row.right(io_tag, make_style(disk->latency_ms.value_or(0.0) > 15.0 ? ColorRole::Critical
                                                                           : ColorRole::Dim));
      }
    }
  }
  if (overflow && drawn < visible.size()) {
    put(frame, area.x, area.y + area.h - 1, area.w,
        std::format("+{} more (:all)", visible.size() - drawn),
        make_style(ColorRole::Dim), ascii);
  }
}

void render_network(Frame& frame, const Box& box, const Snapshot& snapshot,
                    const CockpitState& state, bool ascii) {
  const bool focused = state.focus == PanelId::Network;
  std::vector<const NetSample*> visible;
  int hidden = 0;
  std::string net_query = state.filter;
  std::transform(net_query.begin(), net_query.end(), net_query.begin(),
                 [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  const auto net_matches = [&net_query](const NetSample& iface) {
    if (net_query.empty()) return true;
    std::string haystack = iface.name + " " + iface.ipv4 + " " + iface.state;
    std::transform(haystack.begin(), haystack.end(), haystack.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return haystack.find(net_query) != std::string::npos;
  };
  if (snapshot.net.available()) {
    for (const auto& iface : *snapshot.net) {
      const bool quiet = iface.name == "lo" || iface.is_virtual || iface.state == "down";
      if (!state.show_hidden && quiet) {
        ++hidden;
        continue;
      }
      if (!net_matches(iface)) continue;
      visible.push_back(&iface);
    }
  }
  const PanelContent area =
      draw_panel(frame, box, "NETWORK",
                 hidden > 0 ? std::format("+{} (:all)", hidden) : "all ifaces", focused,
                 ascii);
  if (!snapshot.net.available()) {
    put(frame, area.x, area.y, area.w,
        std::format("network {} ({})", to_string(snapshot.net.why()),
                    snapshot.net.source().path),
        make_style(ColorRole::Dim), ascii);
    return;
  }
  if (visible.empty()) {
    const std::string message =
        !state.filter.empty()
            ? std::format("no interfaces match \"{}\"", state.filter)
            : hidden > 0 ? std::format("{} interfaces hidden; :all shows them", hidden)
                         : "no interfaces";
    put(frame, area.x, area.y, area.w, message, make_style(ColorRole::Dim), ascii);
    return;
  }
  int y = area.y;
  for (const auto* iface : visible) {
    if (y >= area.y + area.h) break;
    Pen row(frame, area.x, y++, area.w, ascii);
    const bool up = iface->state == "up";
    row.add(std::string(bullet(ascii)) + " ",
            make_style(up ? ColorRole::Good : ColorRole::Dim));
    row.add(clip_text(iface->name, 14, ascii), make_style(ColorRole::Default));
    row.add(up ? " up " : " down ", make_style(up ? ColorRole::Good : ColorRole::Warn));
    const std::string& ip = !iface->ipv4.empty() ? iface->ipv4 : iface->ipv6;
    row.add(ip.empty() ? std::string(dash(ascii)) : clip_text(ip, 24, ascii),
            make_style(ColorRole::Dim));
    row.right(std::format("{} {} {} {}", arrow_down(ascii), fmt_rate(iface->rx_bps, ascii),
                          arrow_up(ascii), fmt_rate(iface->tx_bps, ascii)),
              make_style(ColorRole::Default));
  }
  if (y + 2 <= area.y + area.h &&
      (!state.net_rx_history.empty() || !state.net_tx_history.empty() ||
       snapshot.tcp_health.has_value())) {
    draw_rule(frame, area.x, y++, area.w, ascii);
    auto draw_hist_row = [&](std::string_view label, std::span<const double> hist, ColorRole role) {
      if (y >= area.y + area.h || hist.empty()) return;
      double peak = 1.0;
      for (const double v : hist) peak = std::max(peak, v);
      std::vector<double> norm;
      norm.reserve(hist.size());
      for (const double v : hist) norm.push_back(std::clamp(v / peak, 0.0, 1.0));
      Pen line(frame, area.x, y, area.w, ascii);
      line.add(label, make_style(ColorRole::Dim));
      const int spark_w = clamp_int(area.w - 18, 6, 24);
      frame.sparkline(line.col, y, spark_w, norm, make_style(role), ascii);
      line.right("pk " + fmt_rate(peak, ascii), make_style(ColorRole::Dim));
      ++y;
    };
    draw_hist_row(ascii ? "v RX " : "\u2193 RX ", state.net_rx_history, ColorRole::Accent);
    draw_hist_row(ascii ? "^ TX " : "\u2191 TX ", state.net_tx_history, ColorRole::Good);
    if (y < area.y + area.h && snapshot.tcp_health.has_value()) {
      const auto& th = *snapshot.tcp_health;
      std::string summary = std::format("TCP {} estab · {} tw", th.established, th.time_wait);
      if (th.retrans_per_sec.has_value() && *th.retrans_per_sec > 0.0) {
        summary += std::format(" · {:.1f}/s retr", *th.retrans_per_sec);
      }
      put(frame, area.x, y++, area.w, summary, make_style(ColorRole::Dim), ascii);
    }
  }
}

void render_port_table(Frame& frame, const PanelContent& area, const std::vector<ProcRow>& rows,
                       const CockpitState& state, bool ascii) {
  if (area.h <= 0) return;
  const bool show_proto = area.w >= 40;
  const bool show_bind = area.w >= 50;
  const bool show_owner = area.w >= 72;
  const bool show_conns = area.w >= 84;
  // "  [x] free" is ten cells; declaring nine silently clipped the cue to
  // "[x] fre" on a 100-column terminal.
  const int cue_width = show_conns ? 10 : 0;
  const int owner_width = area.w >= 150 ? 24 : 18;
  int fixed = 0;
  if (show_proto) fixed += 6;  // PROTO is five cells plus its separator
  fixed += 8;                  // PORT + separator
  if (show_bind) fixed += 13;
  if (show_owner) fixed += owner_width + 1;
  if (show_conns) fixed += 8;
  fixed += cue_width;
  // A flexible column should not push OWNER and CONNS to the far edge of a
  // 220-column terminal; the project path matters, but not 100 cells of it.
  const int app_width = std::clamp(area.w - fixed, 8, 52);

  std::string header;
  const auto field = [&header](std::string_view text, int width, bool ascii_fold) {
    if (!header.empty()) header.push_back(' ');
    header += pad_field(text, width, ascii_fold);
  };
  if (show_proto) field("PROTO", 5, ascii);
  field("PORT", 7, ascii);
  if (show_bind) field("BIND", 12, ascii);
  field("APP / PROJECT", app_width, ascii);
  if (show_owner) field("OWNER / PARENT", owner_width, ascii);
  if (show_conns) field("CONNS", 7, ascii);
  // The action cue is a row-only affordance; reserving a blank header field
  // for it pushed the header one cell past the panel and clipped it with "…".
  put(frame, area.x, area.y, area.w, header, make_style(ColorRole::Dim), ascii);

  if (rows.empty()) {
    const std::string message =
        state.filter.empty()
            ? "no listening sockets found (permission-gated sockets show as root (perm))"
            : std::format("no ports match \"{}\" (Esc clears)", state.filter);
    put(frame, area.x, area.y + 1, area.w, message, make_style(ColorRole::Dim), ascii);
    return;
  }

  int selected = -1;
  for (int i = 0; i < static_cast<int>(rows.size()); ++i) {
    if (rows[static_cast<std::size_t>(i)].pid.v == state.selected_pid.v &&
        rows[static_cast<std::size_t>(i)].port_number == state.selected_port &&
        rows[static_cast<std::size_t>(i)].udp == state.selected_udp) {
      selected = i;
      break;
    }
  }
  const int list_rows = std::max(1, area.h - 1);
  int first = 0;
  if (selected >= list_rows) first = selected - list_rows + 1;
  first = std::clamp(first, 0, std::max(0, static_cast<int>(rows.size()) - list_rows));
  for (int i = 0; i < list_rows && first + i < static_cast<int>(rows.size()); ++i) {
    const int index = first + i;
    const auto& row = rows[static_cast<std::size_t>(index)];
    const bool focused = index == selected;
    const ColorRole row_bg = focused ? ColorRole::Selected : ColorRole::Panel;
    Pen line(frame, area.x, area.y + 1 + i, area.w, ascii);
    if (focused) {
      frame.fill_rect(area.x, line.y, area.w, 1,
                      make_style(ColorRole::Default, ColorRole::Selected, true));
    }
    const auto add_field = [&line, row_bg, ascii](std::string_view text, int width,
                                                  ColorRole role, bool bold = false) {
      if (line.col > line.x) line.add(" ", make_style(role, row_bg));
      line.add(pad_field(text, width, ascii), make_style(role, row_bg, bold));
    };
    if (show_proto) {
      add_field(row.udp ? "udp" : "tcp", 5, ColorRole::Dim);
    }
    add_field(row.port, 7, ColorRole::Accent, focused);
    if (show_bind) {
      const ColorRole bind_role = row.bind_any ? ColorRole::Warn
                                 : row.bind == "local" ? ColorRole::Dim
                                                       : ColorRole::Default;
      add_field(row.bind.empty() ? std::string(dash(ascii)) : row.bind, 12, bind_role);
    }
    std::string app = row.name;
    if (row.sockets > 1) app += ascii ? std::format(" x{}", row.sockets)
                                      : std::format(" \u00d7{}", row.sockets);
    if (!row.cwd.empty()) app += " \u00b7 " + row.cwd;
    add_field(clip_middle(app, app_width, ascii), app_width,
              row.name.ends_with("(perm)") ? ColorRole::Dim : ColorRole::Default, focused);
    if (show_owner) {
      const std::string owner = row.parent.empty() ? row.service : row.parent;
      const ColorRole role = owner.starts_with("\u2190") ? ColorRole::Default : ColorRole::Dim;
      add_field(clip_text(owner.empty() ? std::string(dash(ascii)) : owner, owner_width, ascii),
                owner_width, role);
    }
    if (show_conns) {
      std::string conns;
      ColorRole role = ColorRole::Dim;
      if (row.close_wait > 0 && row.established > 0) {
        conns = std::format("{}+{}cw", row.established, row.close_wait);
        role = ColorRole::Warn;
      } else if (row.close_wait > 0) {
        conns = std::format("{} cw", row.close_wait);
        role = ColorRole::Warn;
      } else if (row.established > 0) {
        conns = std::format("{} est", row.established);
        role = ColorRole::Good;
      } else {
        conns = std::string(dot(ascii));
      }
      add_field(conns, 7, role);
    }
    if (cue_width > 0) {
      // An unowned root/permission socket cannot be freed by this monitor;
      // offering the cue there would promise an action that must refuse.
      const bool actionable = focused && row.pid.v > 0;
      line.add(actionable ? "  [x] free"
                          : std::string(static_cast<std::size_t>(cue_width), ' '),
               make_style(actionable ? ColorRole::Accent : ColorRole::Dim,
                          focused ? ColorRole::Selected : ColorRole::Panel));
    }
  }
}

void render_ifaces(Frame& frame, const PanelContent& area, const Snapshot& snapshot,
                   const CockpitState& state, bool ascii) {
  if (area.h <= 0) return;
  const std::vector<const NetSample*> visible = visible_interfaces(snapshot, state);
  const bool show_speed = area.w >= 60;
  const bool show_drops = area.w >= 82;
  const int iface_width = 14;
  std::string header;
  const auto field = [&header](std::string_view text, int width) {
    if (!header.empty()) header.push_back(' ');
    header += pad_field(text, width, true);
  };
  field("IFACE", iface_width);
  field("STATE", 5);
  field("IP", 16);
  if (show_speed) field("SPEED", 6);
  field("RX/s", 8);
  field("TX/s", 8);
  if (show_drops) field("DROPS/ERRS", 10);
  put(frame, area.x, area.y, area.w, header, make_style(ColorRole::Dim), ascii);
  if (!snapshot.net.available()) {
    put(frame, area.x, area.y + 1, area.w,
        std::format("interfaces {} ({})", to_string(snapshot.net.why()),
                    snapshot.net.source().path),
        make_style(ColorRole::Dim), ascii);
    return;
  }
  if (visible.empty()) {
    put(frame, area.x, area.y + 1, area.w,
        state.filter.empty() ? "no interfaces visible (:all shows hidden)"
                             : std::format("no interfaces match \"{}\"", state.filter),
        make_style(ColorRole::Dim), ascii);
    return;
  }
  int selected = std::clamp(state.selected_iface, 0, static_cast<int>(visible.size()) - 1);
  const int list_rows = std::max(1, area.h - 1);
  int first = 0;
  if (selected >= list_rows) first = selected - list_rows + 1;
  first = std::clamp(first, 0, std::max(0, static_cast<int>(visible.size()) - list_rows));
  for (int i = 0; i < list_rows && first + i < static_cast<int>(visible.size()); ++i) {
    const int index = first + i;
    const auto& net = *visible[static_cast<std::size_t>(index)];
    const bool focused = index == selected;
    const ColorRole row_bg = focused ? ColorRole::Selected : ColorRole::Panel;
    Pen line(frame, area.x, area.y + 1 + i, area.w, ascii);
    if (focused) {
      frame.fill_rect(area.x, line.y, area.w, 1,
                      make_style(ColorRole::Default, ColorRole::Selected, true));
    }
    const auto add = [&](std::string_view text, int width, ColorRole role, bool bold = false) {
      if (line.col > line.x) line.add(" ", make_style(role, row_bg));
      line.add(pad_field(text, width, ascii), make_style(role, row_bg, bold));
    };
    const bool up = net.state == "up";
    add(net.name, iface_width, up ? ColorRole::Default : ColorRole::Dim, focused);
    add(up ? "up" : "down", 5, up ? ColorRole::Good : ColorRole::Warn);
    const std::string& net_ip = !net.ipv4.empty() ? net.ipv4 : net.ipv6;
    add(net_ip.empty() ? std::string(dash(ascii)) : clip_text(net_ip, 16, ascii), 16,
        ColorRole::Dim);
    if (show_speed) {
      const std::string speed =
          net.speed_mbps.has_value()
              ? (*net.speed_mbps >= 1000
                     ? std::format("{:.0f}G", static_cast<double>(*net.speed_mbps) / 1000.0)
                     : std::format("{}M", *net.speed_mbps))
              : std::string(dash(ascii));
      add(speed, 6, ColorRole::Dim);
    }
    add(fmt_rate(net.rx_bps, ascii), 8, ColorRole::Dim);
    add(fmt_rate(net.tx_bps, ascii), 8, ColorRole::Dim);
    if (show_drops) {
      const bool any = net.rx_drop + net.tx_drop + net.rx_errs + net.tx_errs > 0;
      add(any ? std::format("D{} E{}", net.rx_drop + net.tx_drop, net.rx_errs + net.tx_errs)
              : std::string(dot(ascii)),
          10, any ? ColorRole::Warn : ColorRole::Dim);
    }
  }
  if (snapshot.default_route.has_value() && area.h >= 3) {
    if (area.h >= 5) draw_rule(frame, area.x, area.y + area.h - 2, area.w, ascii);
    std::string route_info =
        std::format("GW {} ({})", snapshot.default_route->gateway, snapshot.default_route->iface);
    if (!snapshot.dns_servers.empty()) {
      route_info += std::format(" \u00b7 DNS {}", snapshot.dns_servers.front());
    }
    if (snapshot.tcp_health.has_value() && snapshot.tcp_health->retrans_per_sec.has_value()) {
      route_info +=
          std::format(" \u00b7 Retrans {:.1f}/s", *snapshot.tcp_health->retrans_per_sec);
    }
    put(frame, area.x, area.y + area.h - 1, area.w, route_info, make_style(ColorRole::Dim), ascii);
  }
}

void render_connections(Frame& frame, const PanelContent& area, const Snapshot& snapshot,
                        const CockpitState& state, bool ascii) {
  if (area.h <= 0) return;
  int y = area.y;
  if (area.h >= 3) {
    std::string sub = "Active flows";
    if (snapshot.tcp_health.has_value()) {
      const auto& th = *snapshot.tcp_health;
      sub += std::format(" \u00b7 ESTAB {} \u00b7 TW {} \u00b7 CW {} \u00b7 SYN {}",
                         th.established, th.time_wait, th.close_wait, th.syn_sent);
    }
    put(frame, area.x, y++, area.w, sub, make_style(ColorRole::Dim), ascii);
  }
  if (!snapshot.connections.available()) {
    put(frame, area.x, y, area.w, "collecting active connections...", make_style(ColorRole::Dim),
        ascii);
    return;
  }
  const int app_w = std::clamp(area.w - 44, 10, 24);
  const int rem_w = std::clamp(area.w - app_w - 28, 16, 36);
  std::string hdr = std::format("{:<5} {:<9} {:<{}} {:<{}} {:>5}", "PROTO", "STATE", "APP",
                                app_w, "REMOTE", rem_w, "FLOWS");
  put(frame, area.x, y++, area.w, hdr, make_style(ColorRole::Dim), ascii);
  const auto state_label = [](SocketState st) -> std::string_view {
    switch (st) {
      case SocketState::Established: return "ESTAB";
      case SocketState::CloseWait: return "CLOSE_WAIT";
      case SocketState::SynSent: return "SYN_SENT";
      case SocketState::SynRecv: return "SYN_RECV";
      case SocketState::TimeWait: return "TIME_WAIT";
      default: return "OTHER";
    }
  };
  std::string q = state.filter;
  std::transform(q.begin(), q.end(), q.begin(),
                 [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  for (const auto& c : *snapshot.connections) {
    if (y >= area.y + area.h) break;
    const std::string remote = std::format("{}:{}", c.remote_ip, c.remote_port);
    if (!q.empty()) {
      std::string hay = c.process + " " + remote + " " + std::string(state_label(c.state));
      std::transform(hay.begin(), hay.end(), hay.begin(),
                     [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
      if (hay.find(q) == std::string::npos) continue;
    }
    const ColorRole st_role =
        (c.state == SocketState::CloseWait || c.state == SocketState::SynSent)
            ? ColorRole::Warn
            : (c.state == SocketState::Established ? ColorRole::Good : ColorRole::Dim);
    Pen row(frame, area.x, y++, area.w, ascii);
    row.add(pad_field(c.udp ? "udp" : "tcp", 5, ascii) + " ", make_style(ColorRole::Dim));
    row.add(pad_field(state_label(c.state), 9, ascii) + " ", make_style(st_role));
    row.add(pad_field(clip_text(c.process, app_w, ascii), app_w, ascii) + " ",
            make_style(ColorRole::Default));
    row.add(pad_field(clip_text(remote, rem_w, ascii), rem_w, ascii) + " ",
            make_style(ColorRole::Dim));
    row.add(std::format("{:>5}", c.count > 1 ? std::format("x{}", c.count) : "1"),
            make_style(ColorRole::Accent));
  }
}
}  // namespace vt::render_internal
