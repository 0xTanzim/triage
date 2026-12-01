#include "platform/linux/sources.hpp"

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
#include <fstream>
#include <format>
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
namespace {

constexpr SourceId kProcStat{"/proc/stat"};
constexpr SourceId kMemInfo{"/proc/meminfo"};
constexpr SourceId kLoadAvg{"/proc/loadavg"};
constexpr SourceId kUptime{"/proc/uptime"};
constexpr SourceId kMountInfo{"/proc/self/mountinfo"};
constexpr SourceId kDiskStats{"/proc/diskstats"};
constexpr SourceId kNetDev{"/proc/net/dev"};
constexpr SourceId kSockets{"/proc/net/tcp"};
constexpr SourceId kSensors{"/sys/class/hwmon"};
constexpr SourceId kPower{"/sys/class/power_supply"};
constexpr SourceId kDrm{"/sys/class/drm"};
constexpr SourceId kEnvironment{"/proc/self/cgroup"};

template <class T>
Metric<T> metric_from(Result<T> r, SourceId id) {
  if (r.has_value()) return Metric<T>::ok(std::move(*r), id);
  const SourceId src = r.error().source.path.empty() ? id : r.error().source;
  return Metric<T>::absent(r.error().why, src);
}

std::string join_path(std::string_view a, std::string_view b) {
  std::string out(a);
  if (!out.empty() && out.back() != '/') out.push_back('/');
  out.append(b);
  return out;
}

std::vector<std::string> list_dir(std::string_view path) {
  std::vector<std::string> names;
  DIR* d = ::opendir(std::string(path).c_str());
  if (d == nullptr) return names;
  while (const dirent* ent = ::readdir(d)) {
    const std::string name(ent->d_name);
    if (name == "." || name == "..") continue;
    names.push_back(name);
  }
  ::closedir(d);
  std::sort(names.begin(), names.end());
  return names;
}

bool exists(std::string_view path) {
  struct stat st {};
  return ::stat(std::string(path).c_str(), &st) == 0;
}

std::optional<std::string> read_text(std::string_view path) {
  const auto r = platform::read_file(path, SourceId{path});
  if (!r.has_value()) return std::nullopt;
  return *r;
}

std::optional<std::uint64_t> read_u64(std::string_view path) {
  const auto text = read_text(path);
  if (!text) return std::nullopt;
  const auto trimmed = trim(*text);
  if (trimmed == "max") return std::nullopt;
  return parse_u64(trimmed);
}

std::string read_trimmed(std::string_view path) {
  const auto text = read_text(path);
  if (!text) return {};
  return std::string(trim(*text));
}

bool is_hex4(std::string_view text) {
  if (text.size() != 4) return false;
  for (const char c : text) {
    if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'))) {
      return false;
    }
  }
  return true;
}

std::string lower_hex(std::string_view text) {
  std::string out(text);
  std::transform(out.begin(), out.end(), out.begin(),
                 [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  return out;
}

// Marketing names are not in sysfs, but the PCI id database is. Reading it is
// optional and read-only: when it is absent the caller keeps the vendor name
// rather than inventing a model. The device sections are large, so the lookup
// streams until it finds the pair and caches the answer.
std::string pci_device_name(std::string_view vendor_id, std::string_view device_id) {
  const std::string vendor = lower_hex(vendor_id.starts_with("0x") ? vendor_id.substr(2)
                                                                  : vendor_id);
  const std::string device = lower_hex(device_id.starts_with("0x") ? device_id.substr(2)
                                                                  : device_id);
  if (vendor.size() != 4 || device.size() != 4) return {};
  static std::mutex cache_mutex;
  static std::map<std::string, std::string> cache;
  const std::string key = vendor + ":" + device;
  {
    const std::lock_guard lock(cache_mutex);
    if (const auto it = cache.find(key); it != cache.end()) return it->second;
  }
  std::string found;
  for (const char* path : {"/usr/share/hwdata/pci.ids", "/usr/share/misc/pci.ids",
                           "/usr/share/pci.ids"}) {
    std::ifstream in(path);
    if (!in) continue;
    std::string line;
    bool in_vendor = false;
    while (std::getline(in, line)) {
      if (line.empty() || line[0] == '#') continue;
      if (line[0] != '\t') {
        in_vendor = is_hex4(std::string_view(line).substr(0, 4)) &&
                    lower_hex(std::string_view(line).substr(0, 4)) == vendor;
        continue;
      }
      if (!in_vendor || line.size() < 6 || line[1] == '\t') continue;
      if (!is_hex4(std::string_view(line).substr(1, 4))) continue;
      if (lower_hex(std::string_view(line).substr(1, 4)) != device) continue;
      std::size_t name_at = 5;
      while (name_at < line.size() && (line[name_at] == ' ' || line[name_at] == '\t')) {
        ++name_at;
      }
      found = std::string(trim(std::string_view(line).substr(name_at)));
      break;
    }
    if (!found.empty()) break;
  }
  const std::lock_guard lock(cache_mutex);
  cache.emplace(key, found);
  return found;
}

std::string vendor_name(std::string_view id) {
  if (id == "0x8086") return "Intel";
  if (id == "0x10de") return "NVIDIA";
  if (id == "0x1002") return "AMD";
  if (id == "0x106b") return "Apple";
  if (id == "0x1af4") return "Red Hat (virtio)";
  if (id == "0x15ad") return "VMware";
  return std::string(id);
}

std::string sensor_category(std::string_view chip, std::string_view label) {
  const auto has = [](std::string_view haystack, std::string_view needle) {
    return haystack.find(needle) != std::string_view::npos;
  };
  if (has(chip, "coretemp") || has(chip, "k10temp") || has(chip, "zenpower") ||
      has(label, "Core") || has(label, "Tctl") || has(label, "Tdie") ||
      has(label, "Package") || has(label, "CPU")) {
    return "CPU";
  }
  if (has(chip, "nvme") || has(chip, "drivetemp") || has(label, "NVMe")) return "Storage";
  if (has(chip, "amdgpu") || has(chip, "nouveau") || has(chip, "i915") ||
      has(chip, "nvidia") || has(label, "GPU")) {
    return "GPU";
  }
  if (has(chip, "spd5118") || has(chip, "jc42") || has(label, "DIMM")) return "Memory";
  if (has(chip, "acpitz") || has(chip, "nct") || has(chip, "it87") || has(chip, "asus")) {
    return "VRM/Board";
  }
  return "Other";
}

BatteryReading read_battery(std::string_view base, std::string_view name) {
  BatteryReading b;
  b.name = std::string(name);
  if (const auto cap = read_u64(join_path(base, "capacity"))) {
    b.percent = static_cast<int>(*cap);
  }
  b.state = read_trimmed(join_path(base, "status"));

  const auto energy = read_u64(join_path(base, "energy_now"));
  const auto power = read_u64(join_path(base, "power_now"));
  if (power && *power > 0) {
    b.power_watts = static_cast<double>(*power) / 1'000'000.0;
  }
  const auto charge = read_u64(join_path(base, "charge_now"));
  const auto current = read_u64(join_path(base, "current_now"));
  // Some batteries expose current/voltage but not power_now. current is in
  // microamps and voltage in microvolts, so the product is picowatts.
  if (!b.power_watts.has_value()) {
    const auto voltage = read_u64(join_path(base, "voltage_now"));
    if (current && voltage && *current > 0 && *voltage > 0) {
      b.power_watts =
          static_cast<double>(*current) * static_cast<double>(*voltage) / 1.0e12;
    }
  }
  if (energy && power && *power > 0) {
    b.seconds_left = (*energy * 3600ULL) / *power;
  } else if (charge && current && *current > 0) {
    b.seconds_left = (*charge * 3600ULL) / *current;
  }
  return b;
}

// One read of the four kernel socket tables. Both public adapters use it so
// the listening filter cannot drift from the full state view.
Metric<std::vector<TcpSocket>> read_socket_table() {
  std::vector<TcpSocket> out;
  bool any_file = false;
  const auto take = [&](std::string_view path, bool udp) {
    const auto text = platform::read_file(path, kSockets);
    if (!text.has_value()) return;
    const auto parsed = parsers::parse_proc_net_sockets(*text, udp);
    if (!parsed.has_value()) return;
    any_file = true;
    for (auto& socket : *parsed) out.push_back(std::move(socket));
  };
  take("/proc/net/tcp", false);
  take("/proc/net/tcp6", false);
  take("/proc/net/udp", true);
  take("/proc/net/udp6", true);
  if (!any_file) {
    return Metric<std::vector<TcpSocket>>::absent(Availability::TransientFailure, kSockets);
  }
  return Metric<std::vector<TcpSocket>>::ok(std::move(out), kSockets);
}

}  // namespace

Metric<CpuStat> cpu_stat() {
  const auto text = platform::read_file("/proc/stat", kProcStat);
  if (!text.has_value()) return Metric<CpuStat>::absent(text.error().why, text.error().source);
  return metric_from(parsers::parse_proc_stat(*text), kProcStat);
}

Metric<CpuInfo> cpu_info() {
  constexpr SourceId kCpuInfoId{"/proc/cpuinfo"};
  const auto text = platform::read_file("/proc/cpuinfo", kCpuInfoId);
  if (!text.has_value()) return Metric<CpuInfo>::absent(text.error().why, text.error().source);
  return metric_from(parsers::parse_cpuinfo(*text), kCpuInfoId);
}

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

Metric<MemInfo> meminfo() {  const auto text = platform::read_file("/proc/meminfo", kMemInfo);
  if (!text.has_value()) return Metric<MemInfo>::absent(text.error().why, text.error().source);
  return metric_from(parsers::parse_meminfo(*text), kMemInfo);
}

Metric<LoadAvg> loadavg() {
  const auto text = platform::read_file("/proc/loadavg", kLoadAvg);
  if (!text.has_value()) return Metric<LoadAvg>::absent(text.error().why, text.error().source);
  return metric_from(parsers::parse_loadavg(*text), kLoadAvg);
}

Metric<double> uptime_seconds() {
  const auto text = platform::read_file("/proc/uptime", kUptime);
  if (!text.has_value()) return Metric<double>::absent(text.error().why, text.error().source);
  return metric_from(parsers::parse_uptime_seconds(*text), kUptime);
}


Metric<MountTable> mounts() {
  const auto text = platform::read_file("/proc/self/mountinfo", kMountInfo);
  if (!text.has_value()) return Metric<MountTable>::absent(text.error().why, text.error().source);
  return metric_from(parsers::parse_mountinfo(*text), kMountInfo);
}

Metric<DiskStats> diskstats() {
  const auto text = platform::read_file("/proc/diskstats", kDiskStats);
  if (!text.has_value()) return Metric<DiskStats>::absent(text.error().why, text.error().source);
  return metric_from(parsers::parse_diskstats(*text), kDiskStats);
}

Metric<NetDev> net_dev() {
  const auto text = platform::read_file("/proc/net/dev", kNetDev);
  if (!text.has_value()) return Metric<NetDev>::absent(text.error().why, text.error().source);
  return metric_from(parsers::parse_net_dev(*text), kNetDev);
}

Metric<ProcessScan> processes() {
  ProcessScan scan;
  platform::UniqueFd dir = platform::open_proc_dir();
  if (!dir.valid()) {
    return Metric<ProcessScan>::absent(Availability::NotExposed, SourceId{"/proc"});
  }
  // The sweep runs every few seconds over every PID. openat + one stack-buffer
  // read avoids a std::string and a Result allocation per process.
  std::array<char, 4096> buffer;
  for (const Pid pid : platform::enumerate_pids()) {
    if (scan.records.size() >= kProcessCap) {
      ++scan.dropped;
      continue;
    }
    char relative[32];
    const auto number = std::to_chars(relative, relative + sizeof relative - 6, pid.v);
    if (number.ec != std::errc{}) continue;
    char* end = number.ptr;
    std::memcpy(end, "/stat", 6);  // includes the terminator
    const int fd = ::openat(dir.get(), relative, O_RDONLY | O_CLOEXEC);
    if (fd < 0) continue;  // vanished mid-scan
    ssize_t n = 0;
    do {
      n = ::read(fd, buffer.data(), buffer.size());
    } while (n < 0 && errno == EINTR);
    ::close(fd);
    if (n <= 0) continue;
    const auto stat =
        parsers::parse_proc_pid_stat(pid, std::string_view(buffer.data(), static_cast<std::size_t>(n)));
    if (!stat.has_value()) continue;
    ProcessRecord record;
    record.stat = std::move(*stat);
    scan.records.push_back(std::move(record));
  }
  return Metric<ProcessScan>::ok(std::move(scan), SourceId{"/proc"});
}

std::optional<std::int32_t> process_uid(Pid pid) {
  platform::UniqueFd dir = platform::open_proc_dir();
  if (!dir.valid()) return std::nullopt;
  const std::string name = std::to_string(pid.v);
  struct stat dir_stat {};
  if (::fstatat(dir.get(), name.c_str(), &dir_stat, 0) != 0) return std::nullopt;
  return static_cast<std::int32_t>(dir_stat.st_uid);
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
        std::string label = read_trimmed(join_path(base, stem + "_label"));
        if (label.empty()) label = chip_name.empty() ? stem : chip_name + " " + stem;
        if (is_temp) {
          TempReading reading;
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
  for (const auto& supply : list_dir(power_root)) {
    const std::string base = join_path(power_root, supply);
    if (read_trimmed(join_path(base, "type")) != "Battery") continue;
    set.battery = read_battery(base, supply);
    break;
  }

  if (set.temps.empty() && set.fans.empty() && !set.battery) {
    return Metric<SensorSet>::absent(Availability::NotExposed, kSensors);
  }
  return Metric<SensorSet>::ok(std::move(set), kSensors);
}

Metric<std::vector<GpuInfo>> gpus() {
  // NVML owns NVIDIA telemetry when it is installed; DRM still supplies the
  // Intel/AMD adapters and remains the only source when NVML is absent.
  const auto drm = gpus_at("/sys");
  const auto nvml = nvml_gpus();
  if (!nvml.available()) return drm;
  std::vector<GpuInfo> out = *nvml;
  if (drm.available()) {
    for (const auto& gpu : *drm) {
      if (gpu.vendor == "NVIDIA") continue;
      out.push_back(gpu);
    }
  }
  return Metric<std::vector<GpuInfo>>::ok(std::move(out), SourceId{"drm+nvml"});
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
    if (sys_root == "/sys" && vendor_id == "0x10de") {
      std::string busid;
      const auto slot = uevent.find("PCI_SLOT_NAME=");
      if (slot != std::string::npos) {
        const auto end = uevent.find('\n', slot);
        busid = uevent.substr(slot + 14, end == std::string::npos ? std::string::npos
                                                                 : end - slot - 14);
      }
      if (!busid.empty()) {
        const std::string information =
            "/proc/driver/nvidia/gpus/" + busid + "/information";
        const std::string information_text = read_trimmed(information);
        for (const auto line : split_lines(information_text)) {
          if (!line.starts_with("Model:")) continue;
          info.model = std::string(trim(line.substr(6)));
          info.model_known = !info.model.empty();
          break;
        }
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

Metric<EnvironmentInfo> environment() { return environment_at("/proc", "/sys"); }

Metric<EnvironmentInfo> environment_at(std::string_view proc_root,
                                       std::string_view sys_root) {
  EnvironmentInfo info;
  bool saw_evidence = false;
  const auto cgroup = read_text(join_path(proc_root, "/1/cgroup"));
  if (cgroup) {
    saw_evidence = true;
    for (const std::string_view marker : {"docker", "kubepods", "containerd", "lxc", "podman"}) {
      if (cgroup->find(marker) != std::string::npos) {
        info.container = true;
        info.detail = std::string(marker);
        break;
      }
    }
  }
  if (info.detail.empty() && exists("/run/.containerenv")) {
    info.container = true;
    info.detail = "containerenv";
  }

  const auto version = read_text(join_path(proc_root, "/version"));
  if (version) saw_evidence = true;
  if (version && version->find("microsoft") != std::string::npos) {
    info.wsl = true;
    if (info.detail.empty()) info.detail = "wsl";
  }

  const std::string product = read_trimmed(join_path(sys_root, "/class/dmi/id/product_name"));
  if (!product.empty()) saw_evidence = true;
  for (const std::string_view marker : {"KVM", "VirtualBox", "VMware", "QEMU", "Virtual Machine"}) {
    if (product.find(marker) != std::string::npos) {
      info.virtual_machine = true;
      if (info.detail.empty()) info.detail = std::string(marker);
      break;
    }
  }

  if (const auto limit = read_u64(join_path(sys_root, "/fs/cgroup/memory.max"))) {
    info.cgroup_memory_limit = *limit;
  } else if (const auto v1 = read_u64(
                 join_path(sys_root, "/fs/cgroup/memory/memory.limit_in_bytes"))) {
    // cgroup v1 reports "unlimited" as a page-rounded huge number.
    if (*v1 < (1ULL << 60)) info.cgroup_memory_limit = *v1;
  }

  const auto cpu_max = read_text(join_path(sys_root, "/fs/cgroup/cpu.max"));
  if (cpu_max) {
    const auto fields = split_ws(trim(*cpu_max));
    if (fields.size() == 2 && fields[0] != "max") {
      const auto quota = parse_u64(fields[0]);
      const auto period = parse_u64(fields[1]);
      if (quota && period && *period > 0) {
        info.cgroup_cpu_limit = static_cast<double>(*quota) / static_cast<double>(*period);
      }
    }
  } else {
    const auto quota = read_u64(join_path(sys_root, "/fs/cgroup/cpu/cpu.cfs_quota_us"));
    const auto period = read_u64(join_path(sys_root, "/fs/cgroup/cpu/cpu.cfs_period_us"));
    if (quota && period && *period > 0 &&
        *quota != std::numeric_limits<std::uint64_t>::max()) {
      info.cgroup_cpu_limit = static_cast<double>(*quota) / static_cast<double>(*period);
    }
  }

  // "bare metal" is a conclusion, not a default. If the sources that would
  // support it could not be read at all, say so instead of inventing it.
  if (!saw_evidence) {
    return Metric<EnvironmentInfo>::absent(Availability::TransientFailure, kEnvironment);
  }
  if (info.detail.empty()) info.detail = "bare metal";
  return Metric<EnvironmentInfo>::ok(std::move(info), kEnvironment);
}

Metric<PressureReading> pressure() {
  constexpr SourceId kPressure{"/proc/pressure"};
  PressureReading out;
  bool any = false;
  const auto read_one = [](std::string_view path) -> std::optional<PressureFile> {
    const auto text = read_text(path);
    if (!text) return std::nullopt;
    auto parsed = parsers::parse_pressure(*text);
    if (!parsed.has_value()) return std::nullopt;
    return *parsed;
  };
  if (const auto cpu = read_one("/proc/pressure/cpu"); cpu && cpu->some_avg10) {
    out.cpu_some_avg10 = cpu->some_avg10;
    any = true;
  }
  if (const auto mem = read_one("/proc/pressure/memory"); mem) {
    // The kernel exposes `full` for memory and I/O: the whole system was
    // stalled, not just one task. Prefer it, fall back to `some` on kernels
    // that only carry that stanza.
    if (mem->full_avg10) {
      out.memory_full_avg10 = mem->full_avg10;
      any = true;
    } else if (mem->some_avg10) {
      out.memory_full_avg10 = mem->some_avg10;
      any = true;
    }
  }
  if (const auto io = read_one("/proc/pressure/io"); io) {
    if (io->full_avg10) {
      out.io_full_avg10 = io->full_avg10;
      any = true;
    } else if (io->some_avg10) {
      out.io_full_avg10 = io->some_avg10;
      any = true;
    }
  }
  if (!any) return Metric<PressureReading>::absent(Availability::NotExposed, kPressure);
  return Metric<PressureReading>::ok(std::move(out), kPressure);
}

Metric<VmStat> vmstat() {
  constexpr SourceId kVmStat{"/proc/vmstat"};
  const auto text = platform::read_file("/proc/vmstat", kVmStat);
  if (!text.has_value()) return Metric<VmStat>::absent(text.error().why, text.error().source);
  return metric_from(parsers::parse_vmstat(*text), kVmStat);
}

Metric<ProcessIo> process_io(Pid pid) {
  constexpr SourceId kPidIo{"/proc/<pid>/io"};
  const std::string path = std::format("/proc/{}/io", pid.v);
  const auto text = platform::read_file(path, kPidIo);
  if (!text.has_value()) return Metric<ProcessIo>::absent(text.error().why, text.error().source);
  return metric_from(parsers::parse_proc_pid_io(*text), kPidIo);
}

Metric<std::uint64_t> process_starttime(Pid pid) {
  constexpr SourceId kPidStat{"/proc/<pid>/stat"};
  const std::string path = std::format("/proc/{}/stat", pid.v);
  const auto text = platform::read_file(path, kPidStat);
  if (!text.has_value()) {
    return Metric<std::uint64_t>::absent(text.error().why, text.error().source);
  }
  const auto parsed = parsers::parse_proc_pid_stat(pid, *text);
  if (!parsed.has_value()) {
    return Metric<std::uint64_t>::absent(parsed.error().why, parsed.error().source);
  }
  return Metric<std::uint64_t>::ok(parsed->starttime, kPidStat);
}

Metric<ProcessLimits> process_limits(Pid pid) {
  constexpr SourceId kPidLimits{"/proc/<pid>/limits"};
  const std::string path = std::format("/proc/{}/limits", pid.v);
  const auto text = platform::read_file(path, kPidLimits);
  if (!text.has_value()) {
    return Metric<ProcessLimits>::absent(text.error().why, text.error().source);
  }
  return metric_from(parsers::parse_proc_pid_limits(*text), kPidLimits);
}

Metric<CgroupPath> process_cgroup(Pid pid) {
  constexpr SourceId kPidCgroup{"/proc/<pid>/cgroup"};
  const std::string path = std::format("/proc/{}/cgroup", pid.v);
  const auto text = platform::read_file(path, kPidCgroup);
  if (!text.has_value()) {
    return Metric<CgroupPath>::absent(text.error().why, text.error().source);
  }
  return metric_from(parsers::parse_proc_pid_cgroup(*text), kPidCgroup);
}

Metric<ProcessFds> process_fds(Pid pid) {
  constexpr SourceId kPidFds{"/proc/<pid>/fd"};
  ProcessFds out;
  const std::string path = std::format("/proc/{}/fd", pid.v);
  DIR* dir = ::opendir(path.c_str());
  if (dir == nullptr) {
    const Availability why = errno == EACCES ? Availability::PermissionDenied
                                             : Availability::TransientFailure;
    return Metric<ProcessFds>::absent(why, kPidFds);
  }
  while (const dirent* ent = ::readdir(dir)) {
    const std::string name(ent->d_name);
    if (name == "." || name == "..") continue;
    if (out.count < 65535) ++out.count;
    if (out.socket_inodes.size() >= 64) continue;
    char target[64]{};
    const std::string entry = path + "/" + name;
    const ssize_t n = ::readlink(entry.c_str(), target, sizeof target - 1);
    if (n <= 0) continue;
    const std::string_view link(target, static_cast<std::size_t>(n));
    constexpr std::string_view kSocket = "socket:[";
    if (!link.starts_with(kSocket) || link.back() != ']') continue;
    const auto inode = parse_u64(link.substr(kSocket.size(), link.size() - kSocket.size() - 1));
    if (inode) out.socket_inodes.push_back(*inode);
  }
  ::closedir(dir);
  return Metric<ProcessFds>::ok(std::move(out), kPidFds);
}

Metric<std::vector<TcpSocket>> all_sockets() { return read_socket_table(); }

Metric<std::vector<TcpSocket>> listening_sockets() {
  auto table = read_socket_table();
  if (!table.available()) return table;
  std::vector<TcpSocket> out;
  out.reserve(table->size());
  for (auto& socket : *table) {
    if (socket.listening) out.push_back(std::move(socket));
  }
  return Metric<std::vector<TcpSocket>>::ok(std::move(out), kSockets);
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

Metric<std::string> process_cmdline(Pid pid) {
  constexpr SourceId kPidCmdline{"/proc/<pid>/cmdline"};
  const std::string path = std::format("/proc/{}/cmdline", pid.v);
  const auto text = platform::read_file(path, kPidCmdline);
  if (!text.has_value()) {
    return Metric<std::string>::absent(text.error().why, text.error().source);
  }
  std::string out(*text);
  // cmdline is a NUL-separated argv vector; the inspect drawer shows it as one
  // line. Kernel threads have an empty file.
  for (char& c : out) {
    if (c == '\0') c = ' ';
  }
  while (!out.empty() && out.back() == ' ') out.pop_back();
  if (out.empty()) return Metric<std::string>::absent(Availability::NotExposed, kPidCmdline);
  if (out.size() > 1024) out.resize(1024);
  return Metric<std::string>::ok(std::move(out), kPidCmdline);
}

Metric<std::string> process_cwd(Pid pid) {
  constexpr SourceId kPidCwd{"/proc/<pid>/cwd"};
  const std::string path = std::format("/proc/{}/cwd", pid.v);
  // PATH_MAX is 4096 including the terminator, so a longer target cannot be
  // a complete path and a truncated one would be a fabricated directory.
  std::array<char, 4096> buffer{};
  ssize_t length = 0;
  do {
    length = ::readlink(path.c_str(), buffer.data(), buffer.size());
  } while (length < 0 && errno == EINTR);
  if (length < 0) {
    const int error = errno;
    Availability why = Availability::TransientFailure;
    if (error == EACCES || error == EPERM) {
      why = Availability::PermissionDenied;
    } else if (error == ENOENT || error == ENOTDIR || error == ESRCH) {
      why = Availability::NotExposed;
    }
    return Metric<std::string>::absent(why, kPidCwd);
  }
  if (length == 0) return Metric<std::string>::absent(Availability::TransientFailure, kPidCwd);
  if (static_cast<std::size_t>(length) >= buffer.size()) {
    return Metric<std::string>::absent(Availability::ParseFailure, kPidCwd);
  }
  return Metric<std::string>::ok(
      std::string(buffer.data(), static_cast<std::size_t>(length)), kPidCwd);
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

}  // namespace vt::linux_sources
