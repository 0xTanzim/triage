#pragma once


#include <chrono>
#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "domain/metric.hpp"
#include "domain/records.hpp"
#include "domain/samples.hpp"

namespace vt::linux_sources {

[[nodiscard]] Metric<CpuStat> cpu_stat();
[[nodiscard]] Metric<CpuInfo> cpu_info();
[[nodiscard]] Metric<std::map<int, int>> numa_nodes();
[[nodiscard]] Metric<std::map<int, int>> numa_nodes_at(std::string_view sys_root);
[[nodiscard]] Metric<std::set<int>> cpu_cpuset();
[[nodiscard]] Metric<std::set<int>> cpu_cpuset_at(std::string_view cgroup_root);

[[nodiscard]] Metric<std::set<int>> cpu_cpuset_from(std::string_view cgroup_root,
                                                    std::string_view self_cgroup);



struct FrequencyProbe {
  bool present{false};
  double micros{0};
};
FrequencyProbe probe_cpu_frequency();
FrequencyProbe probe_cpu_frequency_at(std::string_view sys_root);
Metric<std::map<int, double>> cpu_frequencies();
Metric<std::map<int, double>> cpu_frequencies_at(std::string_view sys_root);
Metric<MemInfo> meminfo();
Metric<LoadAvg> loadavg();
Metric<double> uptime_seconds();
Metric<MountTable> mounts();
Metric<DiskStats> diskstats();
Metric<NetDev> net_dev();
Metric<ProcessScan> processes();
std::optional<std::int32_t> process_uid(Pid pid);
Metric<SensorSet> sensors();
Metric<std::vector<GpuInfo>> gpus(bool detailed = true);
[[nodiscard]] bool should_skip_nvml_for_d3cold(const std::vector<GpuInfo>& drm_gpus,
                                               bool detailed) noexcept;
Metric<std::vector<GpuProcessSample>> nvml_gpu_processes();
Metric<EnvironmentInfo> environment();

struct RaplEnergy {
  std::string name;
  std::uint64_t energy_uj{0};
  std::uint64_t max_energy_range_uj{0};
  Availability status{Availability::Available};
};
std::vector<RaplEnergy> rapl_energies();
std::vector<RaplEnergy> rapl_energies_at(std::string_view sys_root);
Metric<CpuPolicyInfo> cpu_policy();
Metric<CpuPolicyInfo> cpu_policy_at(std::string_view sys_root);
Metric<std::vector<DrmFdInfo>> process_drm_fdinfo(Pid pid, std::span<const int> drm_fds);


Metric<PressureReading> pressure();
Metric<VmStat> vmstat();
Metric<ProcessIo> process_io(Pid pid);
Metric<std::uint64_t> process_starttime(Pid pid);
Metric<ProcessLimits> process_limits(Pid pid);
Metric<CgroupPath> process_cgroup(Pid pid);
Metric<ProcessFds> process_fds(Pid pid, bool collect_drm = true, bool collect_sockets = true);
Metric<std::vector<TcpSocket>> listening_sockets();



Metric<std::vector<TcpSocket>> all_sockets();
[[nodiscard]] Metric<SocketSummary> socket_summary(bool include_active);
Metric<TcpSnmpStats> tcp_snmp();
Metric<DefaultRoute> default_route();
Metric<std::vector<std::string>> resolv_conf();


Metric<std::uint64_t> cgroup_memory_max(std::string_view cgroup_path);


Metric<std::uint64_t> cgroup_memory_current(std::string_view cgroup_path);


Metric<double> cgroup_cpu_throttle_percent(std::string_view cgroup_path);
struct CgroupCpuStat {
  std::uint64_t nr_periods{0};
  std::uint64_t nr_throttled{0};
};
Metric<CgroupCpuStat> cgroup_cpu_stat(std::string_view cgroup_path);
Metric<std::string> process_cmdline(Pid pid);


Metric<std::string> process_cwd(Pid pid);


Metric<int> net_speed_mbps(std::string_view iface);

Metric<std::vector<BlockDeviceInfo>> block_devices();
Metric<std::vector<BlockDeviceInfo>> block_devices_at(std::string_view sys_root);


Metric<SensorSet> sensors_at(std::string_view sys_root);
Metric<std::vector<GpuInfo>> gpus_at(std::string_view sys_root);
Metric<EnvironmentInfo> environment_at(std::string_view proc_root,
                                       std::string_view sys_root);

inline constexpr std::size_t kProcessCap = 32768;

}
