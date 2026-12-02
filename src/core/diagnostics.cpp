#include "core/diagnostics.hpp"

#include <algorithm>
#include <format>
#include <string_view>

namespace vt {
namespace {

const ProcessSample* top_by(const ProcessSummary& processes, auto better) {
  const ProcessSample* best = nullptr;
  for (const auto& process : processes.all) {
    if (process.kernel_thread) continue;  // a kworker cannot be focused or paused
    if (best == nullptr || better(&process, best)) best = &process;
  }
  return best;
}

std::string bytes_text(double bytes) {
  constexpr double kMib = 1024.0 * 1024.0;
  constexpr double kGib = 1024.0 * kMib;
  if (bytes >= kGib) return std::format("{:.1f}G", bytes / kGib);
  if (bytes >= kMib) return std::format("{:.0f}M", bytes / kMib);
  return std::format("{:.0f}K", bytes / 1024.0);
}

std::string percent_text(const std::optional<double>& value) {
  if (!value.has_value()) return "—";
  return std::format("{:.1f}%", *value);
}

double process_score(const ProcessSample& process) {
  return process.cpu_percent.value_or(0.0);
}

Diagnosis nominal(const Snapshot& snapshot) {
  Diagnosis d;
  d.level = HealthLevel::Nominal;
  d.label = "● NOMINAL";
  d.reason = "System healthy.";
  if (snapshot.mem.available() && snapshot.mem->used_percent > 0.0) {
    d.reason += std::format(" Memory is {:.0f}% used.", snapshot.mem->used_percent);
    if (snapshot.mem->cached.v > 0) {
      d.reason += std::format(" {:.1f} GiB is reclaimable page cache.",
                              static_cast<double>(snapshot.mem->cached.v) /
                                  (1024.0 * 1024.0 * 1024.0));
    }
  }
  d.action = "Press p to scrub the last minute, or i to inspect a workload.";
  return d;
}

}  // namespace

Diagnosis diagnose(const Snapshot& snapshot) {
  // "NOMINAL" is a claim about the system. With no health-bearing source it
  // would be a claim about nothing, so the verdict is explicitly Unknown.
  const bool any_health_evidence =
      snapshot.cpu.available() || snapshot.mem.available() || snapshot.pressure.available() ||
      snapshot.processes.available() || snapshot.sensors.available();
  if (!any_health_evidence) {
    Diagnosis d;
    d.level = HealthLevel::Unknown;
    d.label = "\u25cf NO DATA";
    d.reason = "None of the health-bearing sources (CPU, memory, PSI, processes, sensors) "
               "could be read, so no health claim can be made.";
    d.action = "Press e to see which sources were attempted and why they are absent.";
    return d;
  }
  const bool pressure_ok = snapshot.pressure.available();
  const auto memory_psi = pressure_ok ? snapshot.pressure->memory_full_avg10 : std::nullopt;
  const auto io_psi = pressure_ok ? snapshot.pressure->io_full_avg10 : std::nullopt;
  const std::optional<double> swap_in =
      snapshot.mem.available() ? snapshot.mem->swap_in_bps : std::nullopt;

  const bool memory_thrash =
      (memory_psi.has_value() && *memory_psi >= kMemoryPressureThreshold) ||
      (swap_in.has_value() && *swap_in >= kSwapInThresholdBps);
  if (memory_thrash) {
    Diagnosis d;
    d.level = HealthLevel::Critical;
    d.label = "● MEMORY THRASHING";
    const ProcessSample* culprit = nullptr;
    if (snapshot.processes.available()) {
      culprit = top_by(**snapshot.processes, [](const ProcessSample* a, const ProcessSample* b) {
        return a->rss.v > b->rss.v;
      });
    }
    d.summary = std::format("PSI mem {} · swap-in {}/s", percent_text(memory_psi),
                            swap_in.has_value() ? bytes_text(*swap_in) : "—");
    if (culprit != nullptr) {
      d.summary += std::format(" · culprit {} ({:.1f}G)", culprit->name,
                               static_cast<double>(culprit->rss.v) /
                                   (1024.0 * 1024.0 * 1024.0));
      d.culprit = culprit->pid;
    }
    d.reason =
        std::format("Kernel memory pressure is {} and swap-in is {} per second: tasks are "
                    "stalling on page reclaim, not on CPU.",
                    percent_text(memory_psi),
                    swap_in.has_value() ? bytes_text(*swap_in) : "not reported");
    d.action = "Press f to focus the largest resident process; e explains every source.";
    return d;
  }

  bool d_state = false;
  if (snapshot.processes.available()) {
    for (const auto& process : (*snapshot.processes)->all) {
      if (process.kernel_thread) continue;
      if (process.state_char == 'D') {
        d_state = true;
        break;
      }
    }
  }
  const bool io_stall = (io_psi.has_value() && *io_psi >= kIoPressureThreshold) || d_state;
  if (io_stall) {
    Diagnosis d;
    d.level = HealthLevel::Critical;
    d.label = "● DISK I/O STALL";
    const ProcessSample* culprit = nullptr;
    if (snapshot.processes.available()) {
      culprit = top_by(**snapshot.processes, [](const ProcessSample* a, const ProcessSample* b) {
        if (a->state_char == 'D' && b->state_char != 'D') return true;
        if (b->state_char == 'D' && a->state_char != 'D') return false;
        return a->io_bps.value_or(0.0) > b->io_bps.value_or(0.0);
      });
    }
    d.summary = std::format("PSI io {}{}", percent_text(io_psi),
                            d_state ? " · task in D state" : "");
    if (culprit != nullptr) {
      d.summary += std::format(" · culprit {}", culprit->name);
      d.culprit = culprit->pid;
    }
    std::string latency;
    if (snapshot.disks.available()) {
      for (const auto& disk : *snapshot.disks) {
        if (!disk.latency_ms.has_value()) continue;
        latency = std::format(" {} at {:.1f} ms/IO", disk.mount_point, *disk.latency_ms);
        if (*disk.latency_ms > 15.0) break;
      }
    }
    d.reason = std::format(
        "Tasks are blocked in uninterruptible I/O sleep; kernel I/O pressure is {}.{}",
        percent_text(io_psi), latency);
    d.action = "Press f to focus the blocked task; 4 opens storage queues.";
    return d;
  }

  if (snapshot.sensors.available()) {
    const TempReading* hot = nullptr;
    for (const auto& temp : snapshot.sensors->temps) {
      if (!temp.hot) continue;
      if (hot == nullptr || temp.celsius > hot->celsius) hot = &temp;
    }
    if (hot != nullptr) {
      Diagnosis d;
      d.level = HealthLevel::Warning;
      d.label = "● THERMAL THROTTLING";
      d.summary = std::format("{} {:.1f}°C", hot->label, hot->celsius);
      if (hot->crit_celsius.has_value()) {
        d.summary += std::format(" (crit {:.0f}°C)", *hot->crit_celsius);
      }
      const ProcessSample* culprit = nullptr;
      if (snapshot.processes.available()) {
        culprit = top_by(**snapshot.processes, [](const ProcessSample* a, const ProcessSample* b) {
          return process_score(*a) > process_score(*b);
        });
      }
      if (culprit != nullptr) {
        d.summary += std::format(" · top load {}", culprit->name);
        d.culprit = culprit->pid;
      }
      d.reason = std::format(
          "{} is at {:.1f}°C, at or above 90% of its critical limit; the hardware governor "
          "is likely reducing boost clocks.",
          hot->label, hot->celsius);
      d.action = "Press f to focus the top CPU task; 3 opens the full sensor matrix.";
      return d;
    }
  }

  if (snapshot.cpu.available() && snapshot.cpu->steal_percent.has_value() &&
      *snapshot.cpu->steal_percent >= 15.0) {
    Diagnosis d;
    d.level = *snapshot.cpu->steal_percent >= 30.0 ? HealthLevel::Critical : HealthLevel::Warning;
    d.label = "\u25cf HYPERVISOR STEAL";
    d.summary = std::format("{:.1f}% CPU steal from host hypervisor", *snapshot.cpu->steal_percent);
    d.reason =
        "The VM hypervisor is withholding physical CPU time (noisy neighbor or vCPU throttling).";
    d.action = "Check host hypervisor load or vCPU quota; OS processes are not the cause.";
    return d;
  }

  if (snapshot.mem.available() && snapshot.mem->cgroup_limit.has_value() &&
      snapshot.mem->cgroup_used.has_value() && snapshot.mem->cgroup_limit->v > 0) {
    const double ratio = static_cast<double>(snapshot.mem->cgroup_used->v) /
                         static_cast<double>(snapshot.mem->cgroup_limit->v);
    if (ratio >= 0.90) {
      Diagnosis d;
      d.level = ratio >= 0.97 ? HealthLevel::Critical : HealthLevel::Warning;
      d.label = "\u25cf CONTAINER MEMORY PRESSURE";
      d.summary = std::format("Cgroup RAM {:.0f}% ({} / {})", ratio * 100.0,
                              bytes_text(static_cast<double>(snapshot.mem->cgroup_used->v)),
                              bytes_text(static_cast<double>(snapshot.mem->cgroup_limit->v)));
      d.reason =
          "Container memory usage is approaching its cgroup memory.max cap (OOM kill risk).";
      d.action = "Press 2 to inspect memory-heavy processes inside this container.";
      return d;
    }
  }

  if (snapshot.oom_kills_since_start > 0) {
    Diagnosis d;
    d.level = HealthLevel::Critical;
    d.label = "\u25cf OOM KILL DETECTED";
    d.summary = std::format("{} process(es) terminated by Linux OOM killer",
                            snapshot.oom_kills_since_start);
    d.reason = "The kernel OOM killer terminated a task due to memory exhaustion.";
    d.action = "Press 2 to inspect memory-heavy workloads; e explains every source.";
    return d;
  }

  if (snapshot.processes.available()) {
    for (const auto& p : (*snapshot.processes)->all) {
      if (p.kernel_thread || !p.fds.has_value() || !p.fd_limit.has_value() || *p.fd_limit <= 0) {
        continue;
      }
      if (static_cast<std::int64_t>(*p.fds) * 100 >= static_cast<std::int64_t>(*p.fd_limit) * 85) {
        Diagnosis d;
        d.level = HealthLevel::Warning;
        d.label = "\u25cf FD EXHAUSTION RISK";
        d.summary = std::format("{} (PID {}) at {}/{} FDs", p.name, p.pid.v, *p.fds, *p.fd_limit);
        d.culprit = p.pid;
        d.reason = "A single process is approaching its per-PID RLIMIT_NOFILE cap (EMFILE risk).";
        d.action = "Press f to focus the process, i to inspect.";
        return d;
      }
    }
  }

  if (snapshot.tcp_health.has_value() && snapshot.tcp_health->close_wait >= 10) {
    Diagnosis d;
    d.level = HealthLevel::Warning;
    d.label = "\u25cf CLOSE_WAIT LEAK";
    d.summary = std::format("{} sockets stuck in CLOSE_WAIT", snapshot.tcp_health->close_wait);
    d.reason = "A local process is not closing sockets after the remote peer disconnected.";
    d.action = "Press 4 and switch to Conns to identify the leaking app.";
    return d;
  }

  if (snapshot.tcp_health.has_value() && snapshot.tcp_health->retrans_per_sec.has_value() &&
      *snapshot.tcp_health->retrans_per_sec >= 5.0) {
    Diagnosis d;
    d.level = HealthLevel::Warning;
    d.label = "\u25cf NET RETRANS SPIKE";
    d.summary = std::format("{:.1f} TCP retransmits/s", *snapshot.tcp_health->retrans_per_sec);
    d.reason = "High TCP segment retransmission indicates packet loss or link congestion.";
    d.action = "Press 4 -> Ifaces to inspect drops, gateway, and DNS.";
    return d;
  }

  return nominal(snapshot);
}

}  // namespace vt
