#pragma once
// Linux source adapters: syscalls plus parsers, producing Metrics that carry
// either a value or an explicit reason. No policy about presentation.
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "domain/metric.hpp"
#include "domain/samples.hpp"

namespace vt::linux_sources {

struct ProcessRecord {
  ProcStat stat;
  ProcStatus status;
  bool status_available{false};
  std::int32_t uid{-1};
};

struct ProcessScan {
  std::vector<ProcessRecord> records;
  std::uint64_t dropped{0};
};

struct TempReading {
  std::string label;
  double celsius{0};
};

struct FanReading {
  std::string label;
  std::uint64_t rpm{0};
};

struct BatteryReading {
  std::string name;
  std::optional<int> percent;
  std::string state;
  std::optional<std::uint64_t> seconds_left;
};

struct SensorSet {
  std::vector<TempReading> temps;
  std::vector<FanReading> fans;
  std::optional<BatteryReading> battery;
};

struct GpuInfo {
  std::string vendor;
  std::string device_id;
  std::string driver;
  std::string model;  // empty when only PCI ids are readable
  bool model_known{false};
};

struct EnvironmentInfo {
  bool container{false};
  bool wsl{false};
  bool virtual_machine{false};
  std::optional<std::uint64_t> cgroup_memory_limit;
  std::optional<double> cgroup_cpu_limit;
  std::string detail;
};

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
