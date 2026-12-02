#include "sampling/snapshot.hpp"
#include "sampling/collect_internal.hpp"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include "platform/linux/sources.hpp"
#include "sampling/rates.hpp"

namespace vt {
namespace collect_internal {
void attach_core_temps(Snapshot& s) {
  if (!s.cpu.available() || !s.sensors.available()) return;
  const SourceId source = s.cpu.source();
  CpuSample cpu = *s.cpu;
  // hwmon core sensors label themselves "Core N"; the index is the kernel CPU
  // index. Only a label with an exact index is used — a package sensor or an
  // AMD Tccd group cannot be attributed to one core.
  for (const auto& temp : s.sensors->temps) {
    if (temp.category != "CPU") continue;
    const auto pos = temp.label.find("Core ");
    if (pos == std::string::npos) continue;
    std::size_t i = pos + 5;
    int index = 0;
    bool digits = false;
    while (i < temp.label.size() && temp.label[i] >= '0' && temp.label[i] <= '9') {
      index = index * 10 + (temp.label[i] - '0');
      ++i;
      digits = true;
    }
    if (!digits || index < 0) continue;
    for (auto& core : cpu.cores) {
      if (core.index == index && !core.temp_celsius.has_value()) {
        core.temp_celsius = temp.celsius;
        break;
      }
    }
  }
  s.cpu = Metric<CpuSample>::ok(std::move(cpu), source);
}

void collect_sensors(Snapshot& s, Baselines& baselines, std::chrono::steady_clock::time_point now,
                     bool due) {
  if (!due) {
    if (baselines.sensors) {
      s.sensors = *baselines.sensors;
      s.sensors_age =
          std::chrono::duration_cast<std::chrono::milliseconds>(now - baselines.sensors_at);
    }
    return;
  }
  auto raw = linux_sources::sensors();
  s.sensors_age = std::chrono::milliseconds{0};
  if (raw.available()) {
    SensorSet set = *raw;
    for (auto& temp : set.temps) {
      const std::string& hkey = temp.key.empty() ? temp.label : temp.key;
      auto it = baselines.temp_history.find(hkey);
      if (it == baselines.temp_history.end()) {
        baselines.temp_history.emplace(
            hkey, Baselines::TempHistory{temp.celsius, temp.celsius, now});
        temp.session_min_celsius = temp.celsius;
        temp.session_peak_celsius = temp.celsius;
        temp.peak_age_seconds = 0;
      } else {
        if (temp.celsius < it->second.min_c) it->second.min_c = temp.celsius;
        if (temp.celsius >= it->second.peak_c) {
          it->second.peak_c = temp.celsius;
          it->second.peak_at = now;
        }
        temp.session_min_celsius = it->second.min_c;
        temp.session_peak_celsius = it->second.peak_c;
        temp.peak_age_seconds = static_cast<int>(
            std::chrono::duration_cast<std::chrono::seconds>(now - it->second.peak_at).count());
      }
    }
    for (auto& fan : set.fans) {
      auto& peak = baselines.fan_peak_rpm[fan.label];
      if (fan.rpm > peak) peak = fan.rpm;
      fan.seen_nonzero = peak > 0;
    }
    for (const auto& r : linux_sources::rapl_energies()) {
      PowerRailReading rail;
      rail.name = r.name;
      if (r.status != Availability::Available) {
        rail.status = r.status;
      } else {
        const auto prev = baselines.rapl_prev.find(r.name);
        if (prev != baselines.rapl_prev.end()) {
          const double dt = std::chrono::duration<double>(now - prev->second.at).count();
          std::uint64_t delta_uj = 0;
          bool valid_delta = false;
          if (r.energy_uj >= prev->second.energy_uj) {
            delta_uj = r.energy_uj - prev->second.energy_uj;
            valid_delta = true;
          } else if (r.max_energy_range_uj > prev->second.energy_uj) {
            delta_uj = (r.max_energy_range_uj - prev->second.energy_uj) + r.energy_uj;
            valid_delta = true;
          }
          if (valid_delta && dt > 0.05) {
            rail.watts = static_cast<double>(delta_uj) / 1'000'000.0 / dt;
            rail.status = Availability::Available;
          } else {
            rail.status = Availability::TransientFailure;
          }
        } else {
          rail.status = Availability::TransientFailure;
        }
        baselines.rapl_prev.insert_or_assign(
            r.name, Baselines::RaplBaseline{r.energy_uj, now});
      }
      set.power_rails.push_back(std::move(rail));
    }
    constexpr auto kPolicyPeriod = std::chrono::seconds{60};
    if (!baselines.cpu_policy || now - baselines.cpu_policy_at >= kPolicyPeriod) {
      if (const auto policy = linux_sources::cpu_policy(); policy.available()) {
        baselines.cpu_policy = *policy;
        baselines.cpu_policy_at = now;
      }
    }
    if (baselines.cpu_policy) {
      CpuPolicyInfo policy = *baselines.cpu_policy;
      if (s.cpu.available()) {
        double max_mhz = 0.0;
        for (const auto& core : s.cpu->cores) {
          if (core.mhz.has_value() && *core.mhz > max_mhz) max_mhz = *core.mhz;
        }
        if (max_mhz > 0.0) policy.cur_mhz = max_mhz;
      }
      set.cpu_policy = std::move(policy);
    }
    s.sensors = Metric<SensorSet>::ok(std::move(set), raw.source());
    baselines.sensors = s.sensors;
    baselines.sensors_at = now;
  } else {
    s.sensors = std::move(raw);
    baselines.sensors.reset();
  }
}

static void collect_gpus(Snapshot& s, Baselines& baselines,
                         std::chrono::steady_clock::time_point now) {
  if (baselines.disable_gpu) {
    s.gpus = Metric<std::vector<GpuInfo>>::absent(Availability::NotExposed, SourceId{"drm+nvml"});
    s.gpu_processes = Metric<std::vector<GpuProcessSample>>::absent(Availability::NotExposed,
                                                                    SourceId{"drm+nvml"});
    return;
  }
  constexpr auto kGpuPeriod = std::chrono::milliseconds{4750};
  if (baselines.gpus && now - baselines.gpus_at < kGpuPeriod) {
    s.gpus = *baselines.gpus;
    if (baselines.gpu_processes) s.gpu_processes = *baselines.gpu_processes;
    else s.gpu_processes = Metric<std::vector<GpuProcessSample>>::absent(Availability::NotExposed,
                                                                         SourceId{"drm+nvml"});
    return;
  }
  s.gpus = linux_sources::gpus(baselines.collect_gpu_processes);
  baselines.gpus = s.gpus;
  baselines.gpus_at = now;

  if (!baselines.collect_gpu_processes) {
    if (baselines.gpu_processes) s.gpu_processes = *baselines.gpu_processes;
    else s.gpu_processes = Metric<std::vector<GpuProcessSample>>::absent(Availability::NotExposed,
                                                                         SourceId{"drm+nvml"});
    return;
  }

  std::vector<GpuProcessSample> procs;
  struct PidSlotHash {
    std::size_t operator()(const std::pair<std::int32_t, std::string>& k) const noexcept {
      return std::hash<std::int32_t>{}(k.first) ^ (std::hash<std::string>{}(k.second) << 1);
    }
  };
  std::unordered_set<std::pair<std::int32_t, std::string>, PidSlotHash> seen_pid_slots;
  std::unordered_map<std::int32_t, std::string_view> name_by_pid;
  name_by_pid.reserve(baselines.process_details.size());
  for (const auto& [key, d] : baselines.process_details) {
    (void)key;
    name_by_pid.emplace(d.pid.v, d.name);
  }
  SourceId proc_src{"drm+nvml"};
  bool any_source = false;

  if (const auto nvml_procs = linux_sources::nvml_gpu_processes(); nvml_procs.available()) {
    any_source = true;
    for (const auto& entry : *nvml_procs) {
      GpuProcessSample p = entry;
      if (p.name.empty()) {
        if (const auto it = name_by_pid.find(p.pid.v); it != name_by_pid.end()) {
          p.name = std::string(it->second);
        }
      }
      seen_pid_slots.emplace(p.pid.v, p.pci_slot);
      procs.push_back(std::move(p));
    }
  }

  const double dt_ns = baselines.drm_at == std::chrono::steady_clock::time_point{}
                           ? 0.0
                           : std::chrono::duration<double, std::nano>(now - baselines.drm_at)
                                 .count();
  std::unordered_map<std::uint64_t, std::uint64_t> next_drm;
  for (const auto& [key, detail] : baselines.process_details) {
    if (detail.drm_fds.empty()) continue;
    const auto fdinfos = linux_sources::process_drm_fdinfo(detail.pid, detail.drm_fds);
    if (!fdinfos.available() || fdinfos->empty()) continue;
    any_source = true;
    DrmFdInfo merged;
    std::unordered_set<std::uint64_t> seen_clients;
    for (const auto& item : *fdinfos) {
      if (merged.driver.empty()) merged.driver = item.driver;
      if (merged.pdev.empty()) merged.pdev = item.pdev;
      if (item.client_id == 0 || seen_clients.insert(item.client_id).second) {
        merged.memory_bytes += item.memory_bytes;
        merged.engine_ns += item.engine_ns;
      }
    }
    next_drm[key] = merged.engine_ns;
    if (seen_pid_slots.contains({detail.pid.v, merged.pdev})) continue;

    GpuProcessSample sample;
    sample.pid = detail.pid;
    sample.name = detail.name;
    sample.gpu_name = merged.driver.empty() ? "DRM" : merged.driver;
    sample.pci_slot = merged.pdev;
    sample.type = "DRM";
    if (merged.memory_bytes > 0) sample.vram_bytes = merged.memory_bytes;
    if (dt_ns > 0.0) {
      if (const auto prev_it = baselines.drm_engine_ns.find(key);
          prev_it != baselines.drm_engine_ns.end() && merged.engine_ns >= prev_it->second) {
        const std::uint64_t delta_ns = merged.engine_ns - prev_it->second;
        sample.engine_percent =
            std::clamp(100.0 * static_cast<double>(delta_ns) / dt_ns, 0.0, 100.0);
      }
    }
    if (sample.vram_bytes.has_value() || sample.engine_percent.has_value()) {
      procs.push_back(std::move(sample));
    }
  }
  baselines.drm_engine_ns = std::move(next_drm);
  baselines.drm_at = now;

  if (any_source) {
    std::sort(procs.begin(), procs.end(), [](const GpuProcessSample& a, const GpuProcessSample& b) {
      const double ua = a.engine_percent.value_or(-1.0);
      const double ub = b.engine_percent.value_or(-1.0);
      if (ua != ub) return ua > ub;
      return a.vram_bytes.value_or(0) > b.vram_bytes.value_or(0);
    });
    s.gpu_processes = Metric<std::vector<GpuProcessSample>>::ok(std::move(procs), proc_src);
    baselines.gpu_processes = s.gpu_processes;
  } else {
    s.gpu_processes = Metric<std::vector<GpuProcessSample>>::absent(Availability::NotExposed, proc_src);
    baselines.gpu_processes.reset();
  }
}
}  // namespace collect_internal

using namespace collect_internal;

Snapshot collect(const CollectOptions& options, Baselines& baselines) {
  Snapshot snapshot;
  const auto now = std::chrono::steady_clock::now();
  snapshot.at = now;
  snapshot.wall = std::chrono::system_clock::now();
  snapshot.window = baselines.valid
                        ? std::chrono::duration_cast<std::chrono::milliseconds>(now - baselines.at)
                        : std::chrono::milliseconds{0};
  double seconds =
      baselines.valid ? std::chrono::duration<double>(now - baselines.at).count() : 0.0;

  // A suspend or a long stall makes an average across the gap meaningless, so
  // the baselines are dropped and this sample becomes a new baseline.
  if (baselines.valid && seconds > kRateGapSeconds) {
    baselines.cpu.reset();
    baselines.disks.reset();
    baselines.net.reset();
    baselines.process_ticks.clear();
    baselines.processes_at = {};
    baselines.processes_primed = false;
    baselines.sensors_at = {};
    baselines.vmstat.reset();
    baselines.vmstat_at = {};
    baselines.swap_in_bps.reset();
    baselines.rapl_prev.clear();
    baselines.drm_engine_ns.clear();
    baselines.drm_at = {};
    baselines.ports_at = {};
    baselines.gpus_at = {};
    baselines.valid = false;
    seconds = 0.0;
  }

  const auto tier_period = [](std::chrono::milliseconds p) {
    return p >= std::chrono::seconds{2} ? (p - std::chrono::milliseconds{250}) : p;
  };
  const bool process_due =
      !baselines.processes || !baselines.processes_primed ||
      options.process_period <= std::chrono::milliseconds{0} ||
      now - baselines.processes_at >= tier_period(options.process_period);
  const bool sensor_due =
      !baselines.sensors || options.sensor_period <= std::chrono::milliseconds{0} ||
      now - baselines.sensors_at >= tier_period(options.sensor_period);
  const bool details_due =
      baselines.process_details_at == std::chrono::steady_clock::time_point{} ||
      options.process_detail_period <= std::chrono::milliseconds{0} ||
      now - baselines.process_details_at >= tier_period(options.process_detail_period);

  const bool ports_wanted = baselines.need_live_ports || baselines.collect_connections;
  const bool port_due =
      !baselines.ports || baselines.ports_at == std::chrono::steady_clock::time_point{} ||
      (ports_wanted ? (options.port_period <= std::chrono::milliseconds{0} ||
                       now - baselines.ports_at >= tier_period(options.port_period))
                    : process_due);

  collect_system(snapshot, baselines);
  collect_cpu(snapshot, baselines);
  collect_memory(snapshot, baselines, options, effective_page_size(options));
  collect_disks(snapshot, baselines, options, seconds);
  collect_network(snapshot, baselines, options, now, seconds);
  std::optional<Metric<SocketSummary>> shared_sockets;
  if (process_due || port_due) {
    shared_sockets = linux_sources::socket_summary(baselines.collect_connections);
  }
  const Metric<SocketSummary>* sockets_ptr =
      shared_sockets.has_value() ? &*shared_sockets : nullptr;
  collect_processes(snapshot, baselines, options, now, process_due, details_due, sockets_ptr);
  collect_ports(snapshot, baselines, options, now, sockets_ptr);
  if (options.include_sensors) collect_sensors(snapshot, baselines, now, sensor_due);
  attach_core_temps(snapshot);
  snapshot.pressure = linux_sources::pressure();

  collect_gpus(snapshot, baselines, now);
  constexpr auto kEnvironmentPeriod = std::chrono::seconds{30};
  if (!baselines.environment || now - baselines.environment_at >= kEnvironmentPeriod) {
    snapshot.environment = linux_sources::environment();
    if (snapshot.environment.available()) {
      baselines.environment = *snapshot.environment;
      baselines.environment_at = now;
    }
  } else {
    snapshot.environment = Metric<EnvironmentInfo>::ok(*baselines.environment,
                                                                      SourceId{"/proc/self/cgroup"});
  }

  baselines.note(kSectionCpu, snapshot.cpu.available(), now, snapshot.cpu.why());
  baselines.note(kSectionMemory, snapshot.mem.available(), now, snapshot.mem.why());
  baselines.note(kSectionDisks, snapshot.disks.available(), now, snapshot.disks.why());
  baselines.note(kSectionNetwork, snapshot.net.available(), now, snapshot.net.why());
  baselines.note(kSectionProcesses, snapshot.processes.available(), now,
                 snapshot.processes.why());
  if (options.include_sensors) {
    baselines.note(kSectionSensors, snapshot.sensors.available(), now, snapshot.sensors.why());
  }
  baselines.note(kSectionGpu, snapshot.gpus.available(), now, snapshot.gpus.why());
  baselines.note("pressure", snapshot.pressure.available(), now, snapshot.pressure.why());

  for (const auto& [name, health] : baselines.health) {
    if (health.failures < kFailureThreshold) continue;
    FailingSection section;
    section.name = name;
    section.why = health.why;
    // Convert the steady-clock instant into wall clock for display.
    section.since = snapshot.wall - (now - health.since);
    snapshot.failing.push_back(std::move(section));
  }

  baselines.at = now;
  baselines.valid = true;
  return snapshot;
}

}  // namespace vt
