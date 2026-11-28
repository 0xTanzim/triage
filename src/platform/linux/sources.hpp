#pragma once
// Linux source adapters: syscalls plus parsers, producing Metrics that carry
// either a value or an explicit reason. No policy about presentation.
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "domain/metric.hpp"
#include "domain/records.hpp"
#include "domain/samples.hpp"

namespace vt::linux_sources {

Metric<CpuStat> cpu_stat();
Metric<CpuInfo> cpu_info();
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

// Injectable roots for tests.
Metric<SensorSet> sensors_at(std::string_view sys_root);
Metric<std::vector<GpuInfo>> gpus_at(std::string_view sys_root);
Metric<EnvironmentInfo> environment_at(std::string_view proc_root,
                                       std::string_view sys_root);

inline constexpr std::size_t kProcessCap = 8192;

}  // namespace vt::linux_sources
