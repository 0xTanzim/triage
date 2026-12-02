#include "platform/linux/sources.hpp"
#include "platform/linux/sources_internal.hpp"

#include <dirent.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <cerrno>
#include <charconv>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <format>
#include <fstream>
#include <limits>
#include <map>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

#include "parsers/linux.hpp"
#include "parsers/tokenize.hpp"
#include "platform/fd.hpp"
#include "platform/linux/nvml.hpp"
#include "platform/procfs.hpp"

namespace vt::linux_sources {
using namespace detail;
namespace {
constexpr SourceId kSensors{"/sys/class/hwmon"};
constexpr SourceId kDrm{"/sys/class/drm"};
}  // namespace

Metric<std::map<int, int>> numa_nodes() { return numa_nodes_at("/sys"); }

Metric<std::map<int, int>> numa_nodes_at(std::string_view sys_root) {
  constexpr SourceId kNuma{"/sys/devices/system/node"};
  const std::string root = join_path(sys_root, "/devices/system/node");
  std::map<int, int> node_of_cpu;
  bool saw_node = false;
  for (const auto& name : list_dir(root)) {
    if (name.rfind("node", 0) != 0) continue;
    const auto suffix = std::string_view(name).substr(4);
    if (suffix.empty() ||
        !std::all_of(suffix.begin(), suffix.end(),
                     [](char c) { return c >= '0' && c <= '9'; })) {
      continue;
    }
    const auto node = parse_u64(suffix);
    if (!node) continue;
    const auto text = read_text(join_path(root, name + "/cpulist"));
    if (!text) continue;
    const auto cpus = parsers::parse_cpu_list(*text);
    if (!cpus.has_value()) continue;  // partial topology is not invented
    saw_node = true;
    for (const int cpu : *cpus) node_of_cpu[cpu] = static_cast<int>(*node);
  }
  if (!saw_node) return Metric<std::map<int, int>>::absent(Availability::NotExposed, kNuma);
  return Metric<std::map<int, int>>::ok(std::move(node_of_cpu), kNuma);
}

Metric<std::set<int>> cpu_cpuset() {
  const auto self = read_text("/proc/self/cgroup");
  return cpu_cpuset_from("/sys/fs/cgroup", self ? std::string_view(*self) : std::string_view{});
}

Metric<std::set<int>> cpu_cpuset_at(std::string_view cgroup_root) {
  return cpu_cpuset_from(cgroup_root, "");
}

Metric<std::set<int>> cpu_cpuset_from(std::string_view cgroup_root,
                                     std::string_view self_cgroup) {
  constexpr SourceId kCpuset{"/sys/fs/cgroup/cpuset.cpus.effective"};
  // The process's own cgroup, not the root cgroup: a container or a systemd
  // scope is usually confined below the root, whose cpuset says "all CPUs".
  std::string v2_path;
  std::string v1_path;
  for (const auto line : split_lines(self_cgroup)) {
    const auto first = line.find(':');
    if (first == std::string_view::npos) continue;
    const auto second = line.find(':', first + 1);
    if (second == std::string_view::npos) continue;
    const auto hierarchy = line.substr(0, first);
    const auto controllers = line.substr(first + 1, second - first - 1);
    const auto path = line.substr(second + 1);
    if (hierarchy == "0" && controllers.empty()) {
      v2_path = std::string(path);  // cgroup v2 unified hierarchy
    } else if (controllers.find("cpuset") != std::string_view::npos) {
      v1_path = std::string(path);
    }
  }

  const auto under = [cgroup_root](std::string_view path, std::string_view tail) {
    std::string out(cgroup_root);
    if (path == "/") {
      path = {};
    } else if (!path.empty() && path.front() == '/') {
      path.remove_prefix(1);
    }
    if (!out.empty() && out.back() != '/') out.push_back('/');
    out.append(path);
    if (!out.empty() && out.back() != '/') out.push_back('/');
    out.append(tail);
    return out;
  };
  std::vector<std::string> candidates;
  if (!v2_path.empty()) candidates.push_back(under(v2_path, "cpuset.cpus.effective"));
  if (!v1_path.empty()) {
    candidates.push_back(
        under(std::string{"/cpuset"} + (v1_path == "/" ? std::string{} : v1_path),
              "cpuset.cpus.effective"));
    candidates.push_back(
        under(std::string{"/cpuset"} + (v1_path == "/" ? std::string{} : v1_path),
              "cpuset.cpus"));
  }
  // Root-level fallbacks keep the report useful when /proc/self/cgroup is
  // unreadable or the controller is not mounted at the process's path.
  candidates.push_back(under("", "cpuset.cpus.effective"));
  candidates.push_back(under("/cpuset", "cpuset.cpus.effective"));
  candidates.push_back(under("/cpuset", "cpuset.cpus"));

  for (const auto& path : candidates) {
    const auto text = platform::read_file(path, kCpuset);
    if (!text.has_value()) continue;
    const auto trimmed = trim(*text);
    if (trimmed.empty()) continue;  // inherited/unknown, not unrestricted
    const auto cpus = parsers::parse_cpu_list(trimmed);
    if (!cpus.has_value()) {
      return Metric<std::set<int>>::absent(cpus.error().why, kCpuset);
    }
    return Metric<std::set<int>>::ok(std::set<int>(cpus->begin(), cpus->end()), kCpuset);
  }
  return Metric<std::set<int>>::absent(Availability::NotExposed, kCpuset);
}

FrequencyProbe probe_cpu_frequency() { return probe_cpu_frequency_at("/sys"); }

FrequencyProbe probe_cpu_frequency_at(std::string_view sys_root) {
  const auto start = std::chrono::steady_clock::now();
  const auto text =
      read_text(join_path(sys_root, "/devices/system/cpu/cpu0/cpufreq/scaling_cur_freq"));
  const auto elapsed = std::chrono::duration<double, std::micro>(
                           std::chrono::steady_clock::now() - start)
                           .count();
  return FrequencyProbe{text.has_value(), elapsed};
}

Metric<std::map<int, double>> cpu_frequencies() { return cpu_frequencies_at("/sys"); }

Metric<std::map<int, double>> cpu_frequencies_at(std::string_view sys_root) {
  constexpr SourceId kCpuFreq{"/sys/devices/system/cpu/cpu0/cpufreq"};
  const std::string root = join_path(sys_root, "/devices/system/cpu");
  std::map<int, double> mhz;
  for (const auto& name : list_dir(root)) {
    if (name.rfind("cpu", 0) != 0) continue;
    const auto suffix = std::string_view(name).substr(3);
    if (suffix.empty() ||
        !std::all_of(suffix.begin(), suffix.end(),
                     [](char c) { return c >= '0' && c <= '9'; })) {
      continue;
    }
    const auto index = parse_u64(suffix);
    if (!index) continue;
    const auto khz = read_u64(join_path(root, name + "/cpufreq/scaling_cur_freq"));
    if (!khz || *khz == 0) continue;
    mhz[static_cast<int>(*index)] = static_cast<double>(*khz) / 1000.0;
  }
  if (mhz.empty()) {
    return Metric<std::map<int, double>>::absent(Availability::NotExposed, kCpuFreq);
  }
  return Metric<std::map<int, double>>::ok(std::move(mhz), kCpuFreq);
}

Metric<SensorSet> sensors() { return sensors_at("/sys"); }

Metric<SensorSet> sensors_at(std::string_view sys_root) {
  SensorSet set;
  const std::string hwmon_root = join_path(sys_root, "/class/hwmon");
  for (const auto& chip : list_dir(hwmon_root)) {
    const std::string base = join_path(hwmon_root, chip);
    const std::string chip_name = read_trimmed(join_path(base, "name"));
    for (const auto& entry : list_dir(base)) {
      const std::string full = join_path(base, entry);
      if (entry.size() > 6 && entry.substr(entry.size() - 6) == "_input") {
        const auto value = read_u64(full);
        if (!value) continue;
        const std::string stem = entry.substr(0, entry.size() - 6);
        const bool is_fan = stem.rfind("fan", 0) == 0;
        const bool is_temp = stem.rfind("temp", 0) == 0;
        if (!is_fan && !is_temp) continue;
        std::string raw_label = read_trimmed(join_path(base, stem + "_label"));
        const std::string raw_name =
            raw_label.empty()
                ? (chip_name.empty() ? stem : std::format("{} {}", chip_name, stem))
                : raw_label;
        std::string label = raw_name;
        if (raw_label.empty()) {
          if (chip_name.rfind("pch_", 0) == 0) {
            label = "Chipset (PCH)";
          } else if (chip_name.rfind("iwlwifi", 0) == 0 || chip_name.rfind("rtw", 0) == 0 ||
                     chip_name.rfind("mt79", 0) == 0 || chip_name.rfind("ath", 0) == 0) {
            label = "Wi-Fi Radio";
          } else if (chip_name == "acpitz") {
            const std::string num = stem.size() > 4 ? stem.substr(4) : "1";
            label = "ACPI Board " + num;
          }
        } else if (chip_name == "nvme") {
          if (raw_label == "Composite") {
            label = "NVMe Composite";
          } else if (raw_label.rfind("Sensor ", 0) == 0) {
            label = "NVMe " + raw_label;
          }
        }
        if (is_temp) {
          TempReading reading;
          reading.key = chip_name.empty() ? stem : std::format("{}/{}", chip_name, stem);
          reading.raw_name = raw_name;
          reading.label = std::move(label);
          reading.celsius = static_cast<double>(*value) / 1000.0;
          reading.category = sensor_category(chip_name, reading.label);
          if (const auto max = read_u64(join_path(base, stem + "_max")); max && *max > 0) {
            reading.max_celsius = static_cast<double>(*max) / 1000.0;
          }
          if (const auto crit = read_u64(join_path(base, stem + "_crit")); crit && *crit > 0) {
            reading.crit_celsius = static_cast<double>(*crit) / 1000.0;
          }
          const auto limit = reading.crit_celsius.has_value() ? reading.crit_celsius
                                                              : reading.max_celsius;
          if (limit.has_value() && *limit > 0.0) {
            const double ratio = reading.celsius / *limit;
            reading.hot = ratio >= 0.9;
            reading.warn = ratio >= 0.8 && !reading.hot;
          }
          set.temps.push_back(std::move(reading));
        } else {
          set.fans.push_back(FanReading{std::move(label), *value, "Cooling"});
        }
      }
    }
  }

  const std::string power_root = join_path(sys_root, "/class/power_supply");
  std::optional<bool> ac_online;
  for (const auto& supply : list_dir(power_root)) {
    const std::string base = join_path(power_root, supply);
    const std::string ptype = read_trimmed(join_path(base, "type"));
    if (ptype == "Battery" && !set.battery) {
      set.battery = read_battery(base, supply);
    } else if (ptype == "Mains" && !ac_online.has_value()) {
      if (const auto online = read_u64(join_path(base, "online"))) {
        ac_online = (*online != 0);
      }
    }
  }
  if (set.battery && ac_online.has_value()) {
    set.battery->ac_online = ac_online;
  }

  if (set.temps.empty() && set.fans.empty() && !set.battery) {
    return Metric<SensorSet>::absent(Availability::NotExposed, kSensors);
  }
  return Metric<SensorSet>::ok(std::move(set), kSensors);
}

Metric<std::vector<GpuInfo>> gpus_at(std::string_view sys_root) {
  std::vector<GpuInfo> out;
  const std::string drm_root = join_path(sys_root, "/class/drm");
  for (const auto& card : list_dir(drm_root)) {
    if (card.rfind("card", 0) != 0) continue;
    if (card.find('-') != std::string::npos) continue;  // connector, not a card
    const std::string device = join_path(drm_root, card + "/device");
    const std::string vendor_id = read_trimmed(join_path(device, "vendor"));
    const std::string device_id = read_trimmed(join_path(device, "device"));
    if (vendor_id.empty() && device_id.empty()) continue;
    GpuInfo info;
    info.vendor = vendor_name(vendor_id);
    info.device_id = device_id;
    const std::string uevent = read_trimmed(join_path(device, "uevent"));
    info.driver = uevent;
    if (info.driver.find("DRIVER=") != std::string::npos) {
      const auto pos = info.driver.find("DRIVER=");
      const auto end = info.driver.find('\n', pos);
      info.driver = info.driver.substr(pos + 7, end == std::string::npos ? std::string::npos
                                                                        : end - pos - 7);
    } else {
      info.driver.clear();
    }
    if (const auto slot = uevent.find("PCI_SLOT_NAME="); slot != std::string::npos) {
      const auto end = uevent.find('\n', slot);
      info.pci_slot = uevent.substr(slot + 14, end == std::string::npos ? std::string::npos
                                                                       : end - slot - 14);
    }
    info.power_state = read_trimmed(join_path(device, "power_state"));
    // Vendor sysfs telemetry. Each attribute is optional and driver-specific;
    // an absent attribute stays nullopt.
    if (const auto busy = read_u64(join_path(device, "gpu_busy_percent")); busy && *busy <= 100) {
      info.util_percent = static_cast<double>(*busy);
    } else if (const auto gt_busy = read_u64(join_path(device, "gt_busy_percent"));
               gt_busy && *gt_busy <= 100) {
      info.util_percent = static_cast<double>(*gt_busy);
    }
    if (const auto used = read_u64(join_path(device, "mem_info_vram_used"))) {
      info.vram_used_mb = static_cast<double>(*used) / (1024.0 * 1024.0);
    }
    if (const auto total = read_u64(join_path(device, "mem_info_vram_total"))) {
      info.vram_total_mb = static_cast<double>(*total) / (1024.0 * 1024.0);
    }
    if (!info.vram_used_mb.has_value() || !info.vram_total_mb.has_value()) {
      // i915 and xe expose shared graphics memory (GTT/local memory) instead.
      // The label keeps the panel honest about what is being counted.
      if (const auto used = read_u64(join_path(device, "mem_info_gtt_used"))) {
        info.vram_used_mb = static_cast<double>(*used) / (1024.0 * 1024.0);
        info.memory_label = "GTT";
      }
      if (const auto total = read_u64(join_path(device, "mem_info_gtt_total"))) {
        info.vram_total_mb = static_cast<double>(*total) / (1024.0 * 1024.0);
        info.memory_label = "GTT";
      }
    }
    // i915 exposes the current GT frequency even when it cannot report a
    // busyness percentage. Showing 350 MHz is real; showing 0% would not be.
    for (const char* relative : {"device/gt_cur_freq_mhz", "gt_cur_freq_mhz",
                                 "device/gt/gt0/rps/cur_freq_mhz",
                                 "gt/gt0/rps/cur_freq_mhz",
                                 "device/tile0/gt0/freq0/cur_freq"}) {
      if (const auto mhz = read_u64(join_path(drm_root, std::string(card) + "/" + relative));
          mhz && *mhz > 0) {
        info.freq_mhz = static_cast<double>(*mhz);
        break;
      }
    }
    for (const char* relative : {"device/gt_min_freq_mhz", "gt_min_freq_mhz",
                                 "device/gt/gt0/rps/min_freq_mhz",
                                 "gt/gt0/rps/min_freq_mhz",
                                 "device/tile0/gt0/freq0/min_freq"}) {
      if (const auto mhz = read_u64(join_path(drm_root, std::string(card) + "/" + relative));
          mhz && *mhz > 0) {
        info.min_freq_mhz = static_cast<double>(*mhz);
        break;
      }
    }
    for (const char* relative : {"device/gt_max_freq_mhz", "device/gt_RP0_freq_mhz",
                                 "gt_max_freq_mhz", "device/gt/gt0/rps/max_freq_mhz",
                                 "gt/gt0/rps/max_freq_mhz",
                                 "device/tile0/gt0/freq0/max_freq"}) {
      if (const auto mhz = read_u64(join_path(drm_root, std::string(card) + "/" + relative));
          mhz && *mhz > 0) {
        info.max_freq_mhz = static_cast<double>(*mhz);
        break;
      }
    }
    for (const auto& hw : list_dir(join_path(device, "hwmon"))) {
      const auto temp = read_u64(join_path(join_path(device, "hwmon"), hw + "/temp1_input"));
      if (temp && *temp > 0) {
        info.temp_celsius = static_cast<double>(*temp) / 1000.0;
        break;
      }
    }
    if (const auto power = read_u64(join_path(device, "power1_average"));
        power && *power > 0) {
      info.power_watts = static_cast<double>(*power) / 1'000'000.0;
    } else if (const auto power_input = read_u64(join_path(device, "power1_input"));
               power_input && *power_input > 0) {
      info.power_watts = static_cast<double>(*power_input) / 1'000'000.0;
    }
    // NVIDIA does not expose its marketing name through DRM. The driver's
    // procfs node does; it is a read, not an NVML call, so it works without
    // any vendor library and without root.
    if (sys_root == "/sys" && vendor_id == "0x10de" && !info.pci_slot.empty() &&
        info.pci_slot.find('/') == std::string::npos &&
        info.pci_slot.find("..") == std::string::npos) {
      const std::string information =
          "/proc/driver/nvidia/gpus/" + info.pci_slot + "/information";
        const std::string information_text = read_trimmed(information);
        for (const auto line : split_lines(information_text)) {
          if (!line.starts_with("Model:")) continue;
          info.model = std::string(trim(line.substr(6)));
          info.model_known = !info.model.empty();
          break;
        }
    }
    // Intel/AMD marketing names come from the PCI id database. The vendor
    // prefix keeps the panel readable when the database only says
    // "UHD Graphics 630".
    if (!info.model_known && sys_root == "/sys") {
      const std::string name = pci_device_name(vendor_id, device_id);
      if (!name.empty()) {
        info.model = info.vendor.empty() ? name : info.vendor + " " + name;
        info.model_known = true;
      }
    }
    out.push_back(std::move(info));
  }
  if (out.empty()) return Metric<std::vector<GpuInfo>>::absent(Availability::NotExposed, kDrm);
  return Metric<std::vector<GpuInfo>>::ok(std::move(out), kDrm);
}

Metric<std::uint64_t> cgroup_memory_max(std::string_view cgroup_path) {
  constexpr SourceId kCgroupMax{"/sys/fs/cgroup<path>/memory.max"};
  std::string path = "/sys/fs/cgroup";
  if (cgroup_path != "/" && !cgroup_path.empty()) path.append(cgroup_path);
  path.append("/memory.max");
  const auto text = read_text(path);
  if (!text) return Metric<std::uint64_t>::absent(Availability::TransientFailure, kCgroupMax);
  const auto value = trim(*text);
  if (value == "max") return Metric<std::uint64_t>::absent(Availability::NotExposed, kCgroupMax);
  const auto parsed = parse_u64(value);
  if (!parsed) return Metric<std::uint64_t>::absent(Availability::ParseFailure, kCgroupMax);
  return Metric<std::uint64_t>::ok(*parsed, kCgroupMax);
}

Metric<std::uint64_t> cgroup_memory_current(std::string_view cgroup_path) {
  constexpr SourceId kCgroupCurrent{"/sys/fs/cgroup<path>/memory.current"};
  std::string path = "/sys/fs/cgroup";
  if (cgroup_path != "/" && !cgroup_path.empty()) path.append(cgroup_path);
  path.append("/memory.current");
  const auto value = read_u64(path);
  if (!value) return Metric<std::uint64_t>::absent(Availability::TransientFailure, kCgroupCurrent);
  return Metric<std::uint64_t>::ok(*value, kCgroupCurrent);
}

Metric<double> cgroup_cpu_throttle_percent(std::string_view cgroup_path) {
  constexpr SourceId kCgroupCpuStat{"/sys/fs/cgroup<path>/cpu.stat"};
  std::string path = "/sys/fs/cgroup";
  if (cgroup_path != "/" && !cgroup_path.empty()) path.append(cgroup_path);
  path.append("/cpu.stat");
  const auto text = read_text(path);
  if (!text) return Metric<double>::absent(Availability::TransientFailure, kCgroupCpuStat);
  std::optional<std::uint64_t> periods;
  std::optional<std::uint64_t> throttled;
  for (const auto line : split_lines(*text)) {
    const auto fields = split_ws(line);
    if (fields.size() != 2) continue;
    if (fields[0] == "nr_periods") periods = parse_u64(fields[1]);
    if (fields[0] == "nr_throttled") throttled = parse_u64(fields[1]);
  }
  // No periods means the cgroup has no CPU controller quota; a "0%" there
  // would claim the container is never throttled when it is simply unmanaged.
  if (!periods.has_value() || *periods == 0) {
    return Metric<double>::absent(Availability::NotExposed, kCgroupCpuStat);
  }
  const double share =
      100.0 * static_cast<double>(throttled.value_or(0)) / static_cast<double>(*periods);
  return Metric<double>::ok(std::clamp(share, 0.0, 100.0), kCgroupCpuStat);
}

Metric<std::vector<BlockDeviceInfo>> block_devices() { return block_devices_at("/sys"); }

Metric<std::vector<BlockDeviceInfo>> block_devices_at(std::string_view sys_root) {
  constexpr SourceId kBlock{"/sys/block"};
  const std::string root = join_path(sys_root, "/block");
  std::vector<BlockDeviceInfo> out;
  const auto skip = [](std::string_view name) {
    return name.starts_with("loop") || name.starts_with("ram") || name.starts_with("zram");
  };
  for (const auto& name : list_dir(root)) {
    if (skip(name)) continue;
    const std::string base = join_path(root, name);
    BlockDeviceInfo disk;
    disk.name = name;
    disk.type = "disk";
    disk.sectors = read_u64(join_path(base, "size")).value_or(0);
    disk.rotational = read_u64(join_path(base, "queue/rotational")).value_or(0) != 0;
    disk.model = read_trimmed(join_path(base, "device/model"));
    if (disk.model.empty()) disk.model = read_trimmed(join_path(base, "dm/name"));
    // NVMe/drivetemp expose the SMART Composite Temperature as a hwmon child
    // of the device. Health verdicts stay absent (privileged ioctl).
    for (const auto& hw : list_dir(join_path(base, "device"))) {
      if (!hw.starts_with("hwmon")) continue;
      const auto temp = read_u64(
          join_path(join_path(join_path(base, "device"), hw), "temp1_input"));
      if (temp && *temp > 0) {
        disk.temp_celsius = static_cast<double>(*temp) / 1000.0;
        break;
      }
    }
    out.push_back(disk);
    // Partitions are directories under the disk that carry a `partition` file.
    for (const auto& part : list_dir(base)) {
      if (part == name) continue;
      const std::string part_base = join_path(base, part);
      if (!exists(join_path(part_base, "partition"))) continue;
      BlockDeviceInfo info;
      info.name = part;
      info.type = "part";
      info.parent = name;
      info.model = disk.model;
      info.rotational = disk.rotational;
      info.temp_celsius = disk.temp_celsius;
      info.sectors = read_u64(join_path(part_base, "size")).value_or(0);
      out.push_back(std::move(info));
    }
  }
  if (out.empty()) return Metric<std::vector<BlockDeviceInfo>>::absent(Availability::NotExposed, kBlock);
  return Metric<std::vector<BlockDeviceInfo>>::ok(std::move(out), kBlock);
}

Metric<int> net_speed_mbps(std::string_view iface) {
  constexpr SourceId kNetSpeed{"/sys/class/net/<iface>/speed"};
  // An interface name is one path component. Refusing empty, traversal and
  // embedded-NUL names keeps this read inside /sys/class/net.
  if (iface.empty() || iface == "." || iface == ".." ||
      iface.find('/') != std::string_view::npos ||
      iface.find('\0') != std::string_view::npos) {
    return Metric<int>::absent(Availability::NotExposed, kNetSpeed);
  }
  std::string path{"/sys/class/net/"};
  path.append(iface);
  path.append("/speed");
  const auto text = platform::read_file(path, kNetSpeed);
  if (!text.has_value()) {
    return Metric<int>::absent(text.error().why, text.error().source);
  }
  const auto parsed = parse_i64(trim(*text));
  if (!parsed) return Metric<int>::absent(Availability::ParseFailure, kNetSpeed);
  // -1 means the driver cannot state a speed; 0 is not a real link rate.
  if (*parsed <= 0) return Metric<int>::absent(Availability::NotExposed, kNetSpeed);
  if (*parsed > static_cast<std::int64_t>(std::numeric_limits<int>::max())) {
    return Metric<int>::absent(Availability::ParseFailure, kNetSpeed);
  }
  return Metric<int>::ok(static_cast<int>(*parsed), kNetSpeed);
}

std::vector<RaplEnergy> rapl_energies_at(std::string_view sys_root) {
  constexpr SourceId kRapl{"/sys/class/powercap/intel-rapl"};
  std::vector<RaplEnergy> out;
  const std::string root = join_path(sys_root, "/class/powercap");
  for (const auto& entry : list_dir(root)) {
    if (entry.rfind("intel-rapl:", 0) != 0) continue;
    const std::string base = join_path(root, entry);
    const std::string name = read_trimmed(join_path(base, "name"));
    if (name.empty()) continue;
    const std::uint64_t max_range = read_u64(join_path(base, "max_energy_range_uj")).value_or(0);
    const auto text = platform::read_file(join_path(base, "energy_uj"), kRapl);
    if (!text.has_value()) {
      out.push_back(RaplEnergy{name, 0, max_range, text.error().why});
      continue;
    }
    const auto val = parse_u64(trim(*text));
    if (!val) {
      out.push_back(RaplEnergy{name, 0, max_range, Availability::ParseFailure});
      continue;
    }
    out.push_back(RaplEnergy{name, *val, max_range, Availability::Available});
  }
  return out;
}

std::vector<RaplEnergy> rapl_energies() { return rapl_energies_at("/sys"); }

Metric<CpuPolicyInfo> cpu_policy_at(std::string_view sys_root) {
  constexpr SourceId kCpuFreq{"/sys/devices/system/cpu/cpufreq"};
  CpuPolicyInfo info;
  const std::string cpu_root = join_path(sys_root, "/devices/system/cpu");
  const std::string cpu0 = join_path(cpu_root, "cpu0/cpufreq");
  info.governor = read_trimmed(join_path(cpu0, "scaling_governor"));
  info.epp = read_trimmed(join_path(cpu0, "energy_performance_preference"));
  if (const auto min_khz = read_u64(join_path(cpu0, "scaling_min_freq")); min_khz && *min_khz > 0) {
    info.min_mhz = static_cast<double>(*min_khz) / 1000.0;
  }
  if (const auto max_khz = read_u64(join_path(cpu0, "scaling_max_freq")); max_khz && *max_khz > 0) {
    info.max_mhz = static_cast<double>(*max_khz) / 1000.0;
  }
  double cur_min = 0.0;
  double cur_max = 0.0;
  for (const auto& entry : list_dir(cpu_root)) {
    if (entry.rfind("cpu", 0) != 0 || entry.size() < 4 ||
        !std::isdigit(static_cast<unsigned char>(entry[3]))) {
      continue;
    }
    const auto cur_khz =
        read_u64(join_path(join_path(cpu_root, entry), "cpufreq/scaling_cur_freq"));
    if (!cur_khz || *cur_khz == 0) continue;
    const double mhz = static_cast<double>(*cur_khz) / 1000.0;
    if (cur_min == 0.0 || mhz < cur_min) cur_min = mhz;
    if (mhz > cur_max) cur_max = mhz;
  }
  if (cur_max > 0.0) info.cur_mhz = cur_max;
  if (info.governor.empty() && !info.cur_mhz.has_value() && !info.max_mhz.has_value()) {
    return Metric<CpuPolicyInfo>::absent(Availability::NotExposed, kCpuFreq);
  }
  return Metric<CpuPolicyInfo>::ok(std::move(info), kCpuFreq);
}

Metric<CpuPolicyInfo> cpu_policy() { return cpu_policy_at("/sys"); }

}  // namespace vt::linux_sources
