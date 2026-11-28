#include "cli/info.hpp"

#include <algorithm>
#include <format>
#include <string>
#include <vector>

#include "cli/options.hpp"
#include "domain/format.hpp"
#include "domain/text.hpp"
#include "terminal/driver.hpp"

namespace vt {
namespace {

bool wanted(const std::vector<std::string>& sections, std::string_view name) {
  if (sections.empty()) return true;
  return std::find(sections.begin(), sections.end(), name) != sections.end();
}

std::string pad(std::string_view label) {
  std::string out(label);
  while (display_width(out) < 10) out.push_back(' ');
  return out;
}

template <class T, class F>
std::string value_or_dash(const Metric<T>& metric, F&& formatter, const InfoRenderOptions& o) {
  if (metric.available()) return formatter(*metric);
  return std::string(o.plain ? "-" : kDash);
}

template <class T>
std::string explain_suffix(const Metric<T>& m, const InfoRenderOptions& o) {
  if (m.available() || !o.explain) return {};
  return std::format("  [{}: {}]", to_string(m.why()),
                     m.source().path.empty() ? "unknown" : m.source().path);
}

}  // namespace

std::string render_info(const Snapshot& s, const InfoRenderOptions& o, const Capabilities& caps) {
  Capabilities effective = caps;
  if (o.no_color || o.plain) effective.color = ColorDepth::None;

  std::vector<std::string> lines;
  const auto label = [&](std::string_view text) {
    return color_sequence(default_theme(), effective, ColorRole::Accent) + pad(text) +
           reset_sequence(effective);
  };
  // Every string that came from the system is untrusted display text: a mount
  // path or interface name containing ESC would otherwise reach the terminal.
  const auto clean = [](std::string_view text) { return sanitize_for_display(text); };

  if (wanted(o.sections, kSectionSystem)) {
    if (s.system.available()) {
      const auto& v = *s.system;
      lines.push_back(std::format("{} {}", label("host"), clean(v.hostname)));
      std::string os = clean(v.os_name);
      if (!v.os_version.empty() && os.find(v.os_version) == std::string::npos) {
        os.append(" ").append(clean(v.os_version));
      }
      lines.push_back(std::format("{} {} · {} · {}", label("os"), os, clean(v.kernel),
                                  clean(v.arch)));
      if (v.uptime_seconds.has_value()) {
        lines.push_back(std::format("{} {}", label("uptime"),
                                    format_duration(std::chrono::seconds{
                                        static_cast<std::int64_t>(*v.uptime_seconds)})));
      }
    } else {
      lines.push_back(std::format("{} {}{}", label("host"), o.plain ? "-" : kDash,
                                  explain_suffix(s.system, o)));
    }
  }

  if (wanted(o.sections, kSectionCpu)) {
    if (s.cpu.available()) {
      const auto& c = *s.cpu;
      const std::string physical =
          c.physical_cores.has_value() ? std::to_string(*c.physical_cores) : "unknown";
      lines.push_back(std::format("{} {} · {} logical / {} physical · {}", label("cpu"),
                                  c.model.empty() ? "unknown" : clean(c.model), c.logical_cores,
                                  physical,
                                  c.total_percent.has_value()
                                      ? std::format("{:.1f}%", *c.total_percent)
                                      : std::string(o.plain ? "-" : kDash)));
      if (c.load1.has_value() && c.load5.has_value() && c.load15.has_value()) {
        lines.push_back(std::format("{} load {:.2f} {:.2f} {:.2f} · {} running",
                                    label("load"), *c.load1, *c.load5, *c.load15,
                                    c.procs_running));
      } else {
        lines.push_back(std::format("{} load {}{}", label("load"), o.plain ? "-" : kDash,
                                    " (loadavg unreadable)"));
      }
    } else {
      lines.push_back(std::format("{} {}{}", label("cpu"), o.plain ? "-" : kDash,
                                  explain_suffix(s.cpu, o)));
    }
  }

  if (wanted(o.sections, kSectionMemory)) {
    if (s.mem.available()) {
      const auto& m = *s.mem;
      lines.push_back(std::format("{} {} / {} ({:.1f}%)", label("memory"),
                                  format_bytes(m.used), format_bytes(m.total),
                                  m.used_percent));
      lines.push_back(std::format("{} {} / {}", label("swap"), format_bytes(m.swap_used),
                                  format_bytes(m.swap_total)));
    } else {
      lines.push_back(std::format("{} {}{}", label("memory"), o.plain ? "-" : kDash,
                                  explain_suffix(s.mem, o)));
    }
  }

  if (wanted(o.sections, kSectionDisks)) {
    if (s.disks.available()) {
      std::string last_device;
      for (const auto& d : *s.disks) {
        if (d.fstype == "squashfs" || d.fstype == "selinuxfs" || d.fstype == "nsfs") continue;
        if (!d.device.empty() && d.device == last_device) continue;
        last_device = d.device;
        std::string io;
        if (d.read_bps.has_value() && d.write_bps.has_value()) {
          io = std::format(" · r {} w {}", format_rate(BytesPerSec{*d.read_bps}),
                           format_rate(BytesPerSec{*d.write_bps}));
        }
        lines.push_back(std::format("{} {} ({}) {} / {} ({:.1f}%){}{}", label("disk"),
                                    clean(d.mount_point), clean(d.fstype), format_bytes(d.used),
                                    format_bytes(d.total), d.use_percent,
                                    d.read_only ? " [ro]" : "", io));
      }
    } else {
      lines.push_back(std::format("{} {}{}", label("disk"), o.plain ? "-" : kDash,
                                  explain_suffix(s.disks, o)));
    }
  }

  if (wanted(o.sections, kSectionNetwork)) {
    if (s.net.available()) {
      for (const auto& n : *s.net) {
        if (n.name == "lo") continue;
        std::string rates;
        if (n.rx_bps.has_value() && n.tx_bps.has_value()) {
          rates = std::format(" · {} / {}", format_rate(BytesPerSec{*n.rx_bps}),
                              format_rate(BytesPerSec{*n.tx_bps}));
        }
        lines.push_back(std::format("{} {} {} {}{}", label("net"), clean(n.name),
                                    n.state.empty() ? "?" : clean(n.state),
                                    n.ipv4.empty() ? "-" : clean(n.ipv4), rates));
      }
    } else {
      lines.push_back(std::format("{} {}{}", label("net"), o.plain ? "-" : kDash,
                                  explain_suffix(s.net, o)));
    }
  }

  if (wanted(o.sections, kSectionProcesses)) {
    if (s.processes.available()) {
      const auto& p = *s.processes;
      lines.push_back(std::format("{} {} total · {} running · {} sleeping · {} zombie",
                                  label("process"), p.total, p.running, p.sleeping, p.zombie));
      for (const auto& proc : p.top_cpu) {
        lines.push_back(std::format("{} {} [{}] {} {}% · {}", label("top"),
                                    sanitize_for_display(proc.name), proc.pid.v,
                                    clean(proc.user),
                                    proc.cpu_percent.has_value()
                                        ? std::format("{:.1f}", *proc.cpu_percent)
                                        : std::string(o.plain ? "-" : kDash),
                                    format_bytes(proc.rss)));
      }
    } else {
      lines.push_back(std::format("{} {}{}", label("process"), o.plain ? "-" : kDash,
                                  explain_suffix(s.processes, o)));
    }
  }

  if (wanted(o.sections, kSectionGpu)) {
    if (s.gpus.available()) {
      for (const auto& g : *s.gpus) {
        lines.push_back(std::format("{} {} {} ({}){}", label("gpu"), clean(g.vendor),
                                    clean(g.device_id),
                                    g.driver.empty() ? "?" : clean(g.driver),
                                    g.model_known ? " · " + clean(g.model)
                                                  : " · model unavailable"));
      }
    } else {
      lines.push_back(std::format("{} {}{}", label("gpu"), o.plain ? "-" : kDash,
                                  explain_suffix(s.gpus, o)));
    }
  }

  if (wanted(o.sections, kSectionSensors)) {
    if (s.sensors.available()) {
      std::string text;
      for (const auto& t : s.sensors->temps) {
        if (!text.empty()) text.append(" · ");
        text.append(std::format("{} {:.1f}C", clean(t.label), t.celsius));
      }
      for (const auto& f : s.sensors->fans) {
        if (!text.empty()) text.append(" · ");
        text.append(std::format("{} {} rpm", clean(f.label), f.rpm));
      }
      if (s.sensors->battery.has_value()) {
        if (!text.empty()) text.append(" · ");
        text.append(s.sensors->battery->percent.has_value()
                        ? std::format("battery {}% {}", *s.sensors->battery->percent,
                                      clean(s.sensors->battery->state))
                        : std::format("battery -- {}", clean(s.sensors->battery->state)));
      }
      if (!text.empty()) lines.push_back(std::format("{} {}", label("sensors"), text));
    } else {
      lines.push_back(std::format("{} {}{}", label("sensors"), o.plain ? "-" : kDash,
                                  explain_suffix(s.sensors, o)));
    }
  }

  if (wanted(o.sections, kSectionEnvironment)) {
    if (s.environment.available()) {
      const auto& e = *s.environment;
      std::string text = clean(e.detail);
      if (e.cgroup_memory_limit.has_value()) {
        text.append(" · memory limit ").append(format_bytes(Bytes{*e.cgroup_memory_limit}));
      }
      if (e.cgroup_cpu_limit.has_value()) {
        text.append(std::format(" · cpu limit {:.2f}", *e.cgroup_cpu_limit));
      }
      lines.push_back(std::format("{} {}", label("env"), text));
    } else {
      lines.push_back(std::format("{} {}{}", label("env"), o.plain ? "-" : kDash,
                                  explain_suffix(s.environment, o)));
    }
  }

  std::string out;
  for (const auto& line : lines) {
    out.append(line);
    out.push_back('\n');
  }
  return out;
}

}  // namespace vt
