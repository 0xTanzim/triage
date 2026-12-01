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
  d.action = "Press e to inspect the evidence, p to scrub the last minute.";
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

  return nominal(snapshot);
}

}  // namespace vt
