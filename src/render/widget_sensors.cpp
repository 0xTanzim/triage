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
void render_thermals(Frame& frame, const Box& box, const Snapshot& snapshot,
                     const CockpitState& state, bool ascii) {
  const bool focused = state.focus == PanelId::Thermals;
  const PanelContent area =
      draw_panel(frame, box, "THERMALS & POWER", "[3] matrix", focused, ascii);
  struct Rollup {
    std::string category;
    std::string label;
    std::string value;
    double numeric{0.0};
    bool hot{false};
    bool warn{false};
  };
  const auto rank = [](std::string_view category) {
    if (category == "CPU") return 0;
    if (category == "GPU") return 1;
    if (category == "Storage") return 2;
    if (category == "Memory") return 3;
    if (category == "VRM/Board") return 4;
    if (category == "Cooling") return 5;
    return 6;
  };
  std::vector<Rollup> rollups;
  if (snapshot.sensors.available()) {
    for (const auto& temp : snapshot.sensors->temps) {
      if (temp.category.empty() || temp.category == "Other") continue;
      auto found = std::find_if(rollups.begin(), rollups.end(), [&](const Rollup& r) {
        return r.category == temp.category;
      });
      if (found == rollups.end()) {
        rollups.push_back(Rollup{temp.category, temp.label, fmt_temp(temp.celsius, ascii),
                                 temp.celsius, temp.hot, temp.warn});
      } else if (temp.celsius > found->numeric) {
        found->label = temp.label;
        found->value = fmt_temp(temp.celsius, ascii);
        found->numeric = temp.celsius;
        found->hot = found->hot || temp.hot;
        found->warn = found->warn || temp.warn;
      } else {
        found->hot = found->hot || temp.hot;
        found->warn = found->warn || temp.warn;
      }
    }
    // One row for the cooling group: the fastest fan is the useful summary.
    if (!snapshot.sensors->fans.empty()) {
      const auto fan = std::max_element(
          snapshot.sensors->fans.begin(), snapshot.sensors->fans.end(),
          [](const FanReading& a, const FanReading& b) { return a.rpm < b.rpm; });
      double max_temp = 0.0;
      for (const auto& r : rollups) {
        if (r.category == "CPU" || r.category == "GPU") max_temp = std::max(max_temp, r.numeric);
      }
      const bool fan_stopped_hot = fan->rpm == 0 && fan->seen_nonzero && max_temp >= 80.0;
      const std::string fan_val =
          fan->rpm == 0
              ? (fan_stopped_hot ? "0 rpm (!)"
                                 : (max_temp >= 80.0 ? "0 rpm (EC)" : "0 rpm (idle)"))
              : std::format("{} rpm", fan->rpm);
      rollups.push_back(Rollup{"Cooling", fan->label, fan_val,
                               static_cast<double>(fan->rpm), false, fan_stopped_hot});
    }
  }
  // NVIDIA temperatures live behind NVML, not hwmon. Merge them into the GPU
  // rollup so the thermal panel is complete even when the vendor driver does
  // not expose a temperature sensor through /sys/class/hwmon.
  if (snapshot.gpus.available()) {
    for (const auto& gpu : *snapshot.gpus) {
      if (!gpu.temp_celsius.has_value()) continue;
      auto found = std::find_if(rollups.begin(), rollups.end(), [](const Rollup& r) {
        return r.category == "GPU";
      });
      const std::string label = gpu.model_known && !gpu.model.empty() ? gpu.model : "GPU";
      if (found == rollups.end()) {
        rollups.push_back(Rollup{"GPU", label, fmt_temp(gpu.temp_celsius, ascii),
                                 *gpu.temp_celsius, *gpu.temp_celsius >= 90.0,
                                 *gpu.temp_celsius >= 80.0});
      } else if (*gpu.temp_celsius > found->numeric) {
        found->label = label;
        found->value = fmt_temp(gpu.temp_celsius, ascii);
        found->numeric = *gpu.temp_celsius;
        found->hot = found->hot || *gpu.temp_celsius >= 90.0;
        found->warn = found->warn || *gpu.temp_celsius >= 80.0;
      }
    }
  }
  const bool has_battery = snapshot.sensors.available() && snapshot.sensors->battery.has_value();
  if (rollups.empty() && !has_battery) {
    put(frame, area.x, area.y, area.w,
        std::format("sensors {} ({})", to_string(snapshot.sensors.why()),
                    snapshot.sensors.source().path),
        make_style(ColorRole::Dim), ascii);
    return;
  }
  std::sort(rollups.begin(), rollups.end(), [&rank](const Rollup& a, const Rollup& b) {
    if (a.hot != b.hot) return a.hot;
    if (a.warn != b.warn) return a.warn;
    const int ra = rank(a.category);
    const int rb = rank(b.category);
    if (ra != rb) return ra < rb;
    return a.category < b.category;
  });
  const int battery_rows = has_battery ? (area.h >= 12 ? 2 : 1) : 0;
  int y = area.y;
  for (const auto& roll : rollups) {
    if (y >= area.y + area.h - battery_rows) break;
    Pen row(frame, area.x, y++, area.w, ascii);
    if (roll.hot) row.add("[!] ", make_style(ColorRole::Critical, ColorRole::Panel, true));
    row.add(roll.category + " ", make_style(ColorRole::Dim));
    const bool draw_gauge = area.w >= 38 && roll.category != "Cooling" && roll.numeric > 0.0;
    const int label_max = std::max(4, area.w - (draw_gauge ? 22 : 16));
    row.add(clip_text(roll.label, label_max, ascii), make_style(ColorRole::Default));
    if (draw_gauge) {
      const int gauge_x = area.x + area.w - 16;
      if (gauge_x > row.col + 1) {
        draw_meter(frame, gauge_x, row.y, 6, roll.numeric / 100.0,
                   roll.hot ? ColorRole::Critical : roll.warn ? ColorRole::Warn : ColorRole::Bar,
                   ascii);
      }
    }
    row.right(roll.value, make_style(roll.hot ? ColorRole::Critical
                                             : roll.warn ? ColorRole::Warn : ColorRole::Default,
                                     ColorRole::Panel, roll.hot));
  }
  if (snapshot.sensors.available() && y + 2 < area.y + area.h - battery_rows && area.h >= 10) {
    const auto& sens = *snapshot.sensors;
    const bool has_power = !sens.power_rails.empty() || sens.cpu_policy.has_value();
    if (has_power) {
      ++y;
      draw_rule(frame, area.x, y++, area.w, ascii, "POWER & POLICY");
      if (y < area.y + area.h - battery_rows && !sens.power_rails.empty()) {
        std::string p_str;
        for (const auto& rail : sens.power_rails) {
          if (!rail.watts.has_value()) continue;
          if (!p_str.empty()) p_str += " \u00b7 ";
          p_str += std::format("{}: {:.1f}W", rail.name, *rail.watts);
        }
        if (!p_str.empty()) {
          put(frame, area.x, y++, area.w, p_str, make_style(ColorRole::Default), ascii);
        }
      }
      if (y < area.y + area.h - battery_rows && sens.cpu_policy.has_value()) {
        const auto& pol = *sens.cpu_policy;
        std::string pol_str = pol.governor.empty() ? std::string(dash(ascii)) : pol.governor;
        if (!pol.epp.empty()) pol_str += " \u00b7 " + pol.epp;
        if (pol.cur_mhz.has_value()) pol_str += std::format(" \u00b7 {:.0f}MHz", *pol.cur_mhz);
        put(frame, area.x, y++, area.w, pol_str, make_style(ColorRole::Dim), ascii);
      }
    }
  }
  if (area.h >= 1 && snapshot.sensors.available() && snapshot.sensors->battery.has_value()) {
    const auto& battery = *snapshot.sensors->battery;
    if (battery_rows == 2) {
      draw_rule(frame, area.x, area.y + area.h - 2, area.w, ascii);
    }
    Pen row(frame, area.x, area.y + area.h - 1, area.w, ascii);
    row.add("Battery ", make_style(ColorRole::Dim));
    row.add(battery.percent.has_value() ? std::format("{}%", *battery.percent)
                                        : std::string(dash(ascii)),
            make_style(ColorRole::Default));
    if (battery.percent.has_value() && area.w >= 38) {
      row.add("  ", make_style(ColorRole::Default));
      draw_meter(frame, row.col, row.y, 6, static_cast<double>(*battery.percent) / 100.0,
                 *battery.percent <= 20 ? ColorRole::Warn : ColorRole::Good, ascii);
      row.col += 6;
    }
    row.right(std::format("{}{}", battery.power_watts.has_value()
                                     ? std::format("{:.1f}W \u00b7 ", *battery.power_watts)
                                     : std::string(),
                          battery.state.empty() ? std::string(dash(ascii)) : battery.state),
              make_style(ColorRole::Dim));
  }
}

void render_topology(Frame& frame, const Box& box, const Snapshot& snapshot, bool ascii) {
  const PanelContent area = draw_panel(frame, box, "TOPOLOGY & POWER", "headless", false, ascii);
  put(frame, area.x, area.y, area.w, "No discrete GPU detected", make_style(ColorRole::Bright),
      ascii);
  put(frame, area.x, area.y + 1, area.w,
      "GPU telemetry is absent; the CPU topology uses the full workspace.", make_style(ColorRole::Dim),
      ascii);
  int y = area.y + 3;
  if (snapshot.cpu.available()) {
    const auto& cpu = *snapshot.cpu;
    const auto line = [&](std::string_view key, std::string_view value) {
      if (y >= area.y + area.h) return;
      Pen row(frame, area.x, y++, area.w, ascii);
      row.add(std::format("{:<12}", key), make_style(ColorRole::Dim));
      row.add(value, make_style(ColorRole::Default));
    };
    line("NUMA nodes", cpu.numa_nodes.has_value() ? std::to_string(*cpu.numa_nodes)
                                                   : std::string(dash(ascii)));
    line("Threads", std::to_string(cpu.logical_cores));
    line("Physical", cpu.physical_cores.has_value() ? std::to_string(*cpu.physical_cores)
                                                     : std::string(dash(ascii)));
    if (cpu.load1.has_value()) {
      line("Load 1m", std::format("{:.2f}", *cpu.load1));
    }
  }
  if (snapshot.system.available() && snapshot.system->uptime_seconds.has_value() && y < area.y + area.h) {
    Pen row(frame, area.x, y++, area.w, ascii);
    row.add(std::format("{:<12}", "Uptime"), make_style(ColorRole::Dim));
    row.add(fmt_uptime(*snapshot.system->uptime_seconds), make_style(ColorRole::Default));
  }
}

void render_sensor_matrix(Frame& frame, const Box& box, const Snapshot& snapshot,
                          const CockpitState& state, bool ascii) {
  const std::string_view meta = box.w >= 70 ? "/ filter (nvme, fan, hot) · j/k" : "hwmon";
  const PanelContent area =
      draw_panel(frame, box, "FULL SENSOR MATRIX", meta, state.focus == PanelId::Thermals, ascii);
  if (!snapshot.sensors.available()) {
    put(frame, area.x, area.y, area.w,
        std::format("sensors {} ({})", to_string(snapshot.sensors.why()),
                    snapshot.sensors.source().path),
        make_style(ColorRole::Dim), ascii);
    return;
  }
  struct SensorRow {
    std::string group;
    std::string name;
    std::string current;
    std::string min_val;
    std::string peak_val;
    std::string crit;
    bool hot{false};
    bool warn{false};
  };
  std::vector<SensorRow> rows;
  std::string query = state.filter;
  std::transform(query.begin(), query.end(), query.begin(),
                 [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  bool any_temp_hot = false;
  bool has_gpu_temp = false;
  for (const auto& temp : snapshot.sensors->temps) {
    if (temp.celsius >= 70.0) any_temp_hot = true;
    if (temp.category == "GPU") has_gpu_temp = true;
    std::string haystack = temp.category + " " + temp.label + " " + temp.raw_name;
    std::transform(haystack.begin(), haystack.end(), haystack.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    if (!query.empty() && haystack.find(query) == std::string::npos &&
        !(query == "hot" && temp.hot)) {
      continue;
    }
    rows.push_back(SensorRow{temp.category, temp.label, fmt_temp(temp.celsius, ascii),
                             fmt_temp(temp.session_min_celsius, ascii),
                             fmt_temp(temp.session_peak_celsius, ascii),
                             fmt_temp(temp.crit_celsius, ascii), temp.hot, temp.warn});
  }
  if (!has_gpu_temp && snapshot.gpus.available()) {
    for (const auto& gpu : *snapshot.gpus) {
      if (!gpu.temp_celsius.has_value()) continue;
      if (*gpu.temp_celsius >= 70.0) any_temp_hot = true;
      const std::string label = gpu.model_known && !gpu.model.empty() ? gpu.model : "GPU";
      std::string haystack = "gpu " + label;
      std::transform(haystack.begin(), haystack.end(), haystack.begin(),
                     [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
      const bool hot = *gpu.temp_celsius >= 90.0;
      const bool warn = *gpu.temp_celsius >= 80.0 && !hot;
      if (!query.empty() && haystack.find(query) == std::string::npos && !(query == "hot" && hot)) {
        continue;
      }
      rows.push_back(SensorRow{"GPU", label, fmt_temp(gpu.temp_celsius, ascii),
                               std::string(dash(ascii)), std::string(dash(ascii)),
                               fmt_temp(90.0, ascii), hot, warn});
    }
  }
  for (const auto& fan : snapshot.sensors->fans) {
    std::string haystack = fan.category + " " + fan.label;
    std::transform(haystack.begin(), haystack.end(), haystack.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    if (!query.empty() && haystack.find(query) == std::string::npos) continue;
    const bool fan_warn = fan.rpm == 0 && fan.seen_nonzero && any_temp_hot;
    std::string val = fan.rpm == 0
                          ? (fan_warn ? "0 (WARN)" : "0 (silent)")
                          : std::format("{} RPM", fan.rpm);
    rows.push_back(SensorRow{fan.category, fan.label, std::move(val),
                             std::string(dash(ascii)), std::string(dash(ascii)),
                             std::string(dash(ascii)), false, fan_warn});
  }
  std::sort(rows.begin(), rows.end(), [](const SensorRow& a, const SensorRow& b) {
    if (a.hot != b.hot) return a.hot;
    if (a.warn != b.warn) return a.warn;
    return a.group < b.group;
  });
  if (rows.empty()) {
    put(frame, area.x, area.y, area.w,
        state.filter.empty() ? "no sensors reported by this host"
                             : std::format("no sensors match \"{}\" (Esc clears)", state.filter),
        make_style(ColorRole::Dim), ascii);
    return;
  }

  const bool has_strip =
      area.h >= 12 &&
      (!snapshot.sensors->power_rails.empty() || snapshot.sensors->battery.has_value() ||
       snapshot.sensors->cpu_policy.has_value());
  const int strip_rows = has_strip ? 4 : 0;  // 1 separator + up to 3 telemetry lines
  const int table_h = std::max(2, area.h - strip_rows);

  const bool show_peak = area.w >= 62;
  const bool show_crit = area.w >= 72;
  const bool show_min = area.w >= 82;
  const int group_w = std::clamp(area.w / 9, 6, 9);
  const int curr_w = area.w >= 64 ? 10 : 8;
  // group + gap + name + gap + curr + optional min/peak/crit + "  STATUS"
  const int fixed = group_w + 1 + curr_w + 1 + (show_min ? 8 : 0) + (show_peak ? 8 : 0) +
                    (show_crit ? 8 : 0) + 8;
  const int name_w = std::max(8, area.w - fixed);
  std::string heading = std::format("{:<{}} {:<{}} {:>{}}", "GROUP", group_w, "SENSOR", name_w,
                                     "CURR", curr_w);
  if (show_min) heading += std::format(" {:>7}", "MIN");
  if (show_peak) heading += std::format(" {:>7}", "PEAK");
  if (show_crit) heading += std::format(" {:>7}", "CRIT");
  heading += "  STATUS";
  Pen header(frame, area.x, area.y, area.w, ascii);
  header.add(heading, make_style(ColorRole::Dim));

  const int visible_rows = std::max(1, table_h - 1);
  const int sel = clamp_int(state.selected_sensor, 0, static_cast<int>(rows.size()) - 1);
  int start = 0;
  if (sel >= visible_rows) start = sel - visible_rows + 1;
  const bool show_sel = state.focus == PanelId::Thermals &&
                        (state.workspace == 3 || state.zoom == PanelId::Thermals);

  for (int i = 0; i < visible_rows && start + i < static_cast<int>(rows.size()); ++i) {
    const int idx = start + i;
    const auto& row = rows[static_cast<std::size_t>(idx)];
    const bool selected = show_sel && idx == sel;
    const ColorRole bg = selected ? ColorRole::Selected : ColorRole::Panel;
    if (selected) {
      frame.fill_rect(area.x, area.y + 1 + i, area.w, 1,
                      make_style(ColorRole::Default, bg, true));
    }
    Pen line(frame, area.x, area.y + 1 + i, area.w, ascii);
    line.add(std::format("{:<{}} ", clip_text(row.group, group_w, ascii), group_w),
             make_style(ColorRole::Dim, bg));
    line.add(std::format("{:<{}} ", clip_text(row.name, name_w, ascii), name_w),
             make_style(row.hot ? ColorRole::Bright : ColorRole::Default, bg, selected));
    line.add(std::format("{:>{}} ", clip_text(row.current, curr_w, ascii), curr_w),
             make_style(row.hot ? ColorRole::Critical : row.warn ? ColorRole::Warn
                                                                  : ColorRole::Default,
                        bg));
    if (show_min) line.add(std::format("{:>7} ", row.min_val), make_style(ColorRole::Dim, bg));
    if (show_peak) line.add(std::format("{:>7} ", row.peak_val), make_style(ColorRole::Dim, bg));
    if (show_crit) line.add(std::format("{:>7} ", row.crit), make_style(ColorRole::Dim, bg));
    line.add(row.hot ? "ALERT" : row.warn ? "WARN" : "OK",
             make_style(row.hot ? ColorRole::Critical : row.warn ? ColorRole::Warn
                                                                  : ColorRole::Good,
                        bg));
  }

  if (!has_strip) return;
  draw_rule(frame, area.x, area.y + table_h, area.w, ascii, "POWER & POLICY");
  int sy = area.y + table_h + 1;
  const int bottom = area.y + area.h;
  if (sy < bottom) {
    std::string power_line = "POWER  ";
    bool any_power = false;
    bool rapl_perm_denied = false;
    for (const auto& rail : snapshot.sensors->power_rails) {
      if (rail.status == Availability::PermissionDenied) {
        rapl_perm_denied = true;
        continue;
      }
      if (rail.watts.has_value()) {
        if (any_power) power_line += " · ";
        power_line += std::format("{}: {:.1f}W", rail.name, *rail.watts);
        any_power = true;
      }
    }
    if (!any_power && rapl_perm_denied) {
      power_line += "RAPL: perm denied";
      any_power = true;
    }
    if (snapshot.gpus.available()) {
      for (const auto& gpu : *snapshot.gpus) {
        if (!gpu.power_watts.has_value()) continue;
        if (any_power) power_line += " · ";
        power_line += std::format("GPU: {:.0f}W", *gpu.power_watts);
        any_power = true;
      }
    }
    if (snapshot.sensors->battery.has_value() && snapshot.sensors->battery->power_watts.has_value()) {
      if (any_power) power_line += " · ";
      power_line += std::format("Batt: {:.1f}W", *snapshot.sensors->battery->power_watts);
      any_power = true;
    }
    if (!any_power) power_line += std::string(dash(ascii));
    put(frame, area.x, sy++, area.w, power_line, make_style(ColorRole::Dim), ascii);
  }
  if (sy < bottom && snapshot.sensors->battery.has_value()) {
    const auto& bat = *snapshot.sensors->battery;
    std::string b_line = "BATT   ";
    b_line += bat.percent.has_value() ? std::format("{}%", *bat.percent) : std::string(dash(ascii));
    if (!bat.state.empty()) b_line += " " + bat.state;
    if (bat.health_percent.has_value()) b_line += std::format(" · {:.0f}% health", *bat.health_percent);
    if (bat.cycle_count.has_value()) b_line += std::format(" · {} cyc", *bat.cycle_count);
    if (bat.voltage_volts.has_value()) b_line += std::format(" · {:.1f}V", *bat.voltage_volts);
    if (bat.ac_online.has_value()) b_line += *bat.ac_online ? " · AC on" : " · on batt";
    put(frame, area.x, sy++, area.w, b_line, make_style(ColorRole::Dim), ascii);
  }
  if (sy < bottom && snapshot.sensors->cpu_policy.has_value()) {
    const auto& pol = *snapshot.sensors->cpu_policy;
    std::string c_line = "POLICY ";
    c_line += pol.governor.empty() ? std::string(dash(ascii)) : pol.governor;
    if (!pol.epp.empty()) c_line += " (" + pol.epp + ")";
    if (pol.cur_mhz.has_value()) {
      c_line += std::format(" · {:.0f} MHz", *pol.cur_mhz);
    }
    if (pol.min_mhz.has_value() && pol.max_mhz.has_value()) {
      c_line += std::format(" [{:.0f}{}{:.0f}]", *pol.min_mhz, ascii ? "-" : "\u2013",
                            *pol.max_mhz);
    }
    put(frame, area.x, sy++, area.w, c_line, make_style(ColorRole::Dim), ascii);
  }
}
}  // namespace vt::render_internal
