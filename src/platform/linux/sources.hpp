#pragma once
// Linux source adapters: syscalls plus parsers, producing Metrics that carry
// either a value or an explicit reason. No policy about presentation.
#include <chrono>
#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "domain/metric.hpp"
#include "domain/records.hpp"
#include "domain/samples.hpp"

namespace vt::linux_sources {

Metric<CpuStat> cpu_stat();
Metric<CpuInfo> cpu_info();
Metric<std::map<int, int>> numa_nodes();
Metric<std::map<int, int>> numa_nodes_at(std::string_view sys_root);
Metric<std::set<int>> cpu_cpuset();
Metric<std::set<int>> cpu_cpuset_at(std::string_view cgroup_root);
// Exposed so the /proc/self/cgroup resolution can be tested with fixture text.
Metric<std::set<int>> cpu_cpuset_from(std::string_view cgroup_root,
                                      std::string_view self_cgroup);

// Timing one cpufreq read distinguishes a healthy sysfs from the multi-second
// stalls seen on very large EPYC/Threadripper hosts.
struct FrequencyProbe {
  bool present{false};
  double micros{0};
};
FrequencyProbe probe_cpu_frequency();
FrequencyProbe probe_cpu_frequency_at(std::string_view sys_root);
Metric<std::map<int, double>> cpu_frequencies();  // kernel index -> MHz
Metric<std::map<int, double>> cpu_frequencies_at(std::string_view sys_root);
Metric<MemInfo> meminfo();
Metric<LoadAvg> loadavg();
Metric<double> uptime_seconds();
Metric<OsRelease> os_release();
Metric<MountTable> mounts();
Metric<DiskStats> diskstats();
Metric<NetDev> net_dev();
Metric<ProcessScan> processes();
Metric<ProcStatus> process_status(Pid pid);
std::optional<std::int32_t> process_uid(Pid pid);
Metric<SensorSet> sensors();
Metric<std::vector<GpuInfo>> gpus();
Metric<EnvironmentInfo> environment();

// Cockpit v2 sources.
Metric<PressureReading> pressure();   // /proc/pressure/{cpu,memory,io}
Metric<VmStat> vmstat();              // /proc/vmstat (swap-in counters)
Metric<ProcessIo> process_io(Pid pid);
Metric<std::uint64_t> process_starttime(Pid pid);
Metric<ProcessLimits> process_limits(Pid pid);
Metric<CgroupPath> process_cgroup(Pid pid);
Metric<ProcessFds> process_fds(Pid pid);
Metric<std::vector<TcpSocket>> listening_sockets();
// memory.max for a cgroup v2 path ("/" is the root cgroup). Absent when the
// cgroup is unlimited ("max") or unreadable.
Metric<std::uint64_t> cgroup_memory_max(std::string_view cgroup_path);
Metric<std::string> process_cmdline(Pid pid);

// Injectable roots for tests.
Metric<SensorSet> sensors_at(std::string_view sys_root);
Metric<std::vector<GpuInfo>> gpus_at(std::string_view sys_root);
Metric<EnvironmentInfo> environment_at(std::string_view proc_root,
                                       std::string_view sys_root);

inline constexpr std::size_t kProcessCap = 8192;

}  // namespace vt::linux_sources
