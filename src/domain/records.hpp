#pragma once
// Platform-neutral records shared by every adapter and consumer. These used to
// live in the Linux adapter header, which forced sampling, rendering and the
// CLI to depend on the platform namespaces just to name a sensor reading.
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "domain/samples.hpp"

namespace vt {

// One process as the platform scan saw it: the /proc-shaped stat/status pair
// plus whether the status file was readable.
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

}  // namespace vt
