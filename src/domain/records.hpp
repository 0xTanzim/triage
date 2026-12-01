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

// One process as the platform scan saw it: the /proc-shaped stat plus the
// directory owner read from fstatat.
struct ProcessRecord {
  ProcStat stat;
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
  // Integrated GPUs expose shared graphics memory (GTT) rather than dedicated
  // VRAM. The label keeps the panel from calling system memory "VRAM".
  std::string memory_label{"VRAM"};
  // i915/xe expose a current GT frequency even where busyness is unavailable.
  std::optional<double> freq_mhz;
  std::optional<double> temp_celsius;
  std::optional<double> power_watts;
};

// One block device or partition as /sys/block describes it. Usage comes from
// the mount table; this record supplies the hardware identity and size.
struct BlockDeviceInfo {
  std::string name;
  std::string model;
  std::string type{"disk"};  // "disk" or "part"
  std::string parent;        // partition parent, empty for a whole disk
  std::uint64_t sectors{0};  // 512-byte sectors, from sysfs
  bool rotational{false};
  // SMART Composite Temperature when the driver exposes it through hwmon.
  // Health verdicts need a privileged ioctl and stay absent.
  std::optional<double> temp_celsius;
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
