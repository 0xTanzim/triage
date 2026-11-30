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
  // The cockpit groups sensors by subsystem and bubbles anything near its
  // critical limit. Both stay empty when the chip does not expose them: a
  // guessed threshold would create false alarms.
  std::string category;
  std::optional<double> max_celsius;
  std::optional<double> crit_celsius;
  bool hot{false};
  bool warn{false};
};

struct FanReading {
  std::string label;
  std::uint64_t rpm{0};
  std::string category{"Cooling"};
};

struct BatteryReading {
  std::string name;
  std::optional<int> percent;
  std::string state;
  std::optional<std::uint64_t> seconds_left;
  std::optional<double> power_watts;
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
  // Runtime telemetry. Every field is optional: NVML may not be installed and
  // the DRM sysfs attributes differ per vendor. Absent is never zero.
  std::optional<double> util_percent;
  std::optional<double> vram_used_mb;
  std::optional<double> vram_total_mb;
  std::optional<double> temp_celsius;
  std::optional<double> power_watts;
};

// Linux pressure-stall information. The kernel exposes `some` for every
// resource and `full` only for memory and I/O; each is a percentage of the
// last ten seconds. Kept per resource so a caller can distinguish "healthy"
// from "not exposed".
struct PressureReading {
  std::optional<double> cpu_some_avg10;
  std::optional<double> memory_full_avg10;
  std::optional<double> io_full_avg10;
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
