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

std::string& sys_scratch() {
  thread_local std::string buf = [] {
    std::string s;
    s.reserve(256);
    return s;
  }();
  return buf;
}

std::optional<std::uint64_t> read_cached_u64(std::string_view path) {
  auto& scratch = sys_scratch();
  if (!platform::read_cached_into(path, scratch, kMaxSourceBytes, SourceId{path}).has_value()) {
    return std::nullopt;
  }
  const auto trimmed = trim(scratch);
  if (trimmed == "max") return std::nullopt;
  return parse_u64(trimmed);
}

std::string read_cached_trimmed(std::string_view path) {
  auto& scratch = sys_scratch();
  if (!platform::read_cached_into(path, scratch, kMaxSourceBytes, SourceId{path}).has_value()) {
    return {};
  }
  return std::string(trim(scratch));
}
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
  std::map<int, double> mhz;
  if (sys_root == "/sys") {
    struct CpuFreqPath {
      int index{0};
      std::string path;
    };
    static std::mutex cpu_freq_mutex;
    static bool cpu_freq_probed = false;
    static std::vector<CpuFreqPath> cpu_freq_paths;
    std::vector<CpuFreqPath> paths_copy;
    {
      const std::lock_guard lock(cpu_freq_mutex);
      if (!cpu_freq_probed) {
        const std::string root = join_path(sys_root, "/devices/system/cpu");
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
          cpu_freq_paths.push_back(
              CpuFreqPath{static_cast<int>(*index),
                          join_path(root, name + "/cpufreq/scaling_cur_freq")});
        }
        cpu_freq_probed = true;
      }
      paths_copy = cpu_freq_paths;
    }
    for (const auto& entry : paths_copy) {
      const auto khz = read_cached_u64(entry.path);
      if (!khz || *khz == 0) continue;
      mhz[entry.index] = static_cast<double>(*khz) / 1000.0;
    }
  } else {
    const std::string root = join_path(sys_root, "/devices/system/cpu");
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
  }
  if (mhz.empty()) {
    return Metric<std::map<int, double>>::absent(Availability::NotExposed, kCpuFreq);
  }
  return Metric<std::map<int, double>>::ok(std::move(mhz), kCpuFreq);
}

Metric<SensorSet> sensors() { return sensors_at("/sys"); }

Metric<SensorSet> sensors_at(std::string_view sys_root) {
  SensorSet set;
  if (sys_root == "/sys") {
    struct CachedSensorItem {
      bool is_temp{true};
      std::string input_path;
      std::string key;
      std::string raw_name;
      std::string label;
      std::string category;
      std::optional<double> max_celsius;
      std::optional<double> crit_celsius;
    };
    struct CachedSensorTopology {
      bool probed{false};
      std::chrono::steady_clock::time_point probed_at{};
      std::vector<CachedSensorItem> items;
      std::string battery_base;
      std::string battery_name;
      std::string mains_online_path;
    };
    static std::mutex sensor_cache_mutex;
    static CachedSensorTopology sensor_cache;
    CachedSensorTopology topo;
    {
      const std::lock_guard lock(sensor_cache_mutex);
      const auto now_tp = std::chrono::steady_clock::now();
      if (!sensor_cache.probed || now_tp - sensor_cache.probed_at >= std::chrono::seconds{60}) {
        sensor_cache.items.clear();
        sensor_cache.battery_base.clear();
        sensor_cache.battery_name.clear();
        sensor_cache.mains_online_path.clear();
        const std::string hwmon_root = "/sys/class/hwmon";
        for (const auto& chip : list_dir(hwmon_root)) {
          const std::string base = join_path(hwmon_root, chip);
          const std::string chip_name = read_trimmed(join_path(base, "name"));
          for (const auto& entry : list_dir(base)) {
            if (entry.size() <= 6 || entry.substr(entry.size() - 6) != "_input") continue;
            const std::string stem = entry.substr(0, entry.size() - 6);
            const bool is_fan = stem.rfind("fan", 0) == 0;
            const bool is_temp = stem.rfind("temp", 0) == 0;
            if (!is_fan && !is_temp) continue;
            const std::string full = join_path(base, entry);
            if (!read_u64(full).has_value()) continue;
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
            CachedSensorItem item;
            item.is_temp = is_temp;
            item.input_path = full;
            if (is_temp) {
              item.key = chip_name.empty() ? stem : std::format("{}/{}", chip_name, stem);
              item.raw_name = raw_name;
              item.category = sensor_category(chip_name, label);
              if (const auto max = read_u64(join_path(base, stem + "_max")); max && *max > 0) {
                item.max_celsius = static_cast<double>(*max) / 1000.0;
              }
              if (const auto crit = read_u64(join_path(base, stem + "_crit")); crit && *crit > 0) {
                item.crit_celsius = static_cast<double>(*crit) / 1000.0;
              }
            }
            item.label = std::move(label);
            sensor_cache.items.push_back(std::move(item));
          }
        }
        const std::string power_root = "/sys/class/power_supply";
        for (const auto& supply : list_dir(power_root)) {
          const std::string base = join_path(power_root, supply);
          const std::string ptype = read_trimmed(join_path(base, "type"));
          if (ptype == "Battery" && sensor_cache.battery_base.empty()) {
            sensor_cache.battery_base = base;
            sensor_cache.battery_name = supply;
          } else if (ptype == "Mains" && sensor_cache.mains_online_path.empty()) {
            sensor_cache.mains_online_path = join_path(base, "online");
          }
        }
        sensor_cache.probed = true;
        sensor_cache.probed_at = now_tp;
      }
      topo = sensor_cache;
    }
    set.temps.reserve(topo.items.size());
    for (const auto& item : topo.items) {
      const auto value = read_cached_u64(item.input_path);
      if (!value) continue;
      if (item.is_temp) {
        TempReading reading;
        reading.key = item.key;
        reading.raw_name = item.raw_name;
        reading.label = item.label;
        reading.celsius = static_cast<double>(*value) / 1000.0;
        reading.category = item.category;
        reading.max_celsius = item.max_celsius;
        reading.crit_celsius = item.crit_celsius;
        const auto limit =
            reading.crit_celsius.has_value() ? reading.crit_celsius : reading.max_celsius;
        if (limit.has_value() && *limit > 0.0) {
          const double ratio = reading.celsius / *limit;
          reading.hot = ratio >= 0.9;
          reading.warn = ratio >= 0.8 && !reading.hot;
        }
        set.temps.push_back(std::move(reading));
      } else {
        set.fans.push_back(FanReading{item.label, *value, "Cooling"});
      }
    }
    if (!topo.battery_base.empty()) {
      set.battery = read_battery(topo.battery_base, topo.battery_name);
    }
    if (!topo.mains_online_path.empty() && set.battery) {
      if (const auto online = read_cached_u64(topo.mains_online_path)) {
        set.battery->ac_online = (*online != 0);
      }
    }
    if (set.temps.empty() && set.fans.empty() && !set.battery) {
      return Metric<SensorSet>::absent(Availability::NotExposed, kSensors);
    }
    return Metric<SensorSet>::ok(std::move(set), kSensors);
  }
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
  struct CachedCardProbe {
    std::string vendor_name;
    std::string device_id;
    std::string driver;
    std::string pci_slot;
    std::string model;
    bool model_known{false};
    std::optional<double> min_freq_mhz;
    std::optional<double> max_freq_mhz;
    std::string busy_path;
    std::string vram_used_path;
    std::string vram_total_path;
    std::string memory_label{"VRAM"};
    std::string cur_freq_path;
    std::string temp_path;
    std::string power_path;
    bool probed{false};
  };
  static std::mutex probe_mutex;
  static std::map<std::string, CachedCardProbe> probe_cache;
  static bool cards_probed = false;
  static std::chrono::steady_clock::time_point cards_probed_at{};
  static std::vector<std::string> cached_cards;

  std::vector<GpuInfo> out;
  const std::string drm_root = join_path(sys_root, "/class/drm");
  const bool use_cache = (sys_root == "/sys");
  std::vector<std::string> cards;
  if (use_cache) {
    const std::lock_guard lock(probe_mutex);
    const auto now_tp = std::chrono::steady_clock::now();
    if (!cards_probed || now_tp - cards_probed_at >= std::chrono::seconds{60}) {
      cached_cards.clear();
      probe_cache.clear();
      for (const auto& card : list_dir(drm_root)) {
        if (card.rfind("card", 0) != 0) continue;
        if (card.find('-') != std::string::npos) continue;
        cached_cards.push_back(card);
      }
      cards_probed = true;
      cards_probed_at = now_tp;
    }
    cards = cached_cards;
  } else {
    for (const auto& card : list_dir(drm_root)) {
      if (card.rfind("card", 0) != 0) continue;
      if (card.find('-') != std::string::npos) continue;
      cards.push_back(card);
    }
  }
  for (const auto& card : cards) {
    const std::string device = join_path(drm_root, card + "/device");

    CachedCardProbe cached;
    if (use_cache) {
      const std::lock_guard lock(probe_mutex);
      const auto it = probe_cache.find(card);
      if (it != probe_cache.end() && it->second.probed) cached = it->second;
    }

    if (!cached.probed) {
      const std::string vendor_id = read_trimmed(join_path(device, "vendor"));
      const std::string device_id = read_trimmed(join_path(device, "device"));
      if (vendor_id.empty() && device_id.empty()) continue;
      cached.vendor_name = vendor_name(vendor_id);
      cached.device_id = device_id;
      const std::string uevent = read_trimmed(join_path(device, "uevent"));
      if (const auto pos = uevent.find("DRIVER="); pos != std::string::npos) {
        const auto end = uevent.find('\n', pos);
        cached.driver = uevent.substr(pos + 7, end == std::string::npos ? std::string::npos
                                                                        : end - pos - 7);
      }
      if (const auto slot = uevent.find("PCI_SLOT_NAME="); slot != std::string::npos) {
        const auto end = uevent.find('\n', slot);
        cached.pci_slot = uevent.substr(slot + 14, end == std::string::npos ? std::string::npos
                                                                            : end - slot - 14);
      }
      for (const char* rel : {"gpu_busy_percent", "gt_busy_percent"}) {
        const std::string p = join_path(device, rel);
        if (const auto v = read_u64(p); v && *v <= 100) {
          cached.busy_path = p;
          break;
        }
      }
      const std::string vram_u = join_path(device, "mem_info_vram_used");
      const std::string vram_t = join_path(device, "mem_info_vram_total");
      if (read_u64(vram_u).has_value() || read_u64(vram_t).has_value()) {
        cached.vram_used_path = vram_u;
        cached.vram_total_path = vram_t;
        cached.memory_label = "VRAM";
      } else {
        const std::string gtt_u = join_path(device, "mem_info_gtt_used");
        const std::string gtt_t = join_path(device, "mem_info_gtt_total");
        if (read_u64(gtt_u).has_value() || read_u64(gtt_t).has_value()) {
          cached.vram_used_path = gtt_u;
          cached.vram_total_path = gtt_t;
          cached.memory_label = "GTT";
        }
      }
      for (const char* relative : {"device/gt_cur_freq_mhz", "gt_cur_freq_mhz",
                                   "device/gt/gt0/rps/cur_freq_mhz",
                                   "gt/gt0/rps/cur_freq_mhz",
                                   "device/tile0/gt0/freq0/cur_freq"}) {
        const std::string p = join_path(drm_root, std::string(card) + "/" + relative);
        if (const auto mhz = read_u64(p); mhz && *mhz > 0) {
          cached.cur_freq_path = p;
          break;
        }
      }
      for (const char* relative : {"device/gt_min_freq_mhz", "gt_min_freq_mhz",
                                   "device/gt/gt0/rps/min_freq_mhz",
                                   "gt/gt0/rps/min_freq_mhz",
                                   "device/tile0/gt0/freq0/min_freq"}) {
        if (const auto mhz = read_u64(join_path(drm_root, std::string(card) + "/" + relative));
            mhz && *mhz > 0) {
          cached.min_freq_mhz = static_cast<double>(*mhz);
          break;
        }
      }
      for (const char* relative : {"device/gt_max_freq_mhz", "device/gt_RP0_freq_mhz",
                                   "gt_max_freq_mhz", "device/gt/gt0/rps/max_freq_mhz",
                                   "gt/gt0/rps/max_freq_mhz",
                                   "device/tile0/gt0/freq0/max_freq"}) {
        if (const auto mhz = read_u64(join_path(drm_root, std::string(card) + "/" + relative));
            mhz && *mhz > 0) {
          cached.max_freq_mhz = static_cast<double>(*mhz);
          break;
        }
      }
      for (const auto& hw : list_dir(join_path(device, "hwmon"))) {
        const std::string p = join_path(join_path(device, "hwmon"), hw + "/temp1_input");
        if (const auto temp = read_u64(p); temp && *temp > 0) {
          cached.temp_path = p;
          break;
        }
      }
      for (const char* rel : {"power1_average", "power1_input"}) {
        const std::string p = join_path(device, rel);
        if (const auto power = read_u64(p); power && *power > 0) {
          cached.power_path = p;
          break;
        }
      }
      if (sys_root == "/sys" && vendor_id == "0x10de" && !cached.pci_slot.empty() &&
          cached.pci_slot.find('/') == std::string::npos &&
          cached.pci_slot.find("..") == std::string::npos) {
        const std::string information =
            "/proc/driver/nvidia/gpus/" + cached.pci_slot + "/information";
        const std::string information_text = read_trimmed(information);
        for (const auto line : split_lines(information_text)) {
          if (!line.starts_with("Model:")) continue;
          cached.model = std::string(trim(line.substr(6)));
          cached.model_known = !cached.model.empty();
          break;
        }
      }
      if (!cached.model_known && sys_root == "/sys") {
        const std::string name = pci_device_name(vendor_id, device_id);
        if (!name.empty()) {
          cached.model = cached.vendor_name.empty() ? name : cached.vendor_name + " " + name;
          cached.model_known = true;
        }
      }
      cached.probed = true;
      if (use_cache) {
        const std::lock_guard lock(probe_mutex);
        probe_cache[card] = cached;
      }
    }

    GpuInfo info;
    info.vendor = cached.vendor_name;
    info.device_id = cached.device_id;
    info.driver = cached.driver;
    info.pci_slot = cached.pci_slot;
    info.model = cached.model;
    info.model_known = cached.model_known;
    info.min_freq_mhz = cached.min_freq_mhz;
    info.max_freq_mhz = cached.max_freq_mhz;
    info.memory_label = cached.memory_label;
    const auto read_opt_u64 = [use_cache](std::string_view path) {
      return use_cache ? read_cached_u64(path) : read_u64(path);
    };
    info.power_state = use_cache ? read_cached_trimmed(join_path(device, "power_state"))
                                 : read_trimmed(join_path(device, "power_state"));
    if (!cached.busy_path.empty()) {
      if (const auto busy = read_opt_u64(cached.busy_path); busy && *busy <= 100) {
        info.util_percent = static_cast<double>(*busy);
      }
    }
    if (!cached.vram_used_path.empty()) {
      if (const auto used = read_opt_u64(cached.vram_used_path)) {
        info.vram_used_mb = static_cast<double>(*used) / (1024.0 * 1024.0);
      }
    }
    if (!cached.vram_total_path.empty()) {
      if (const auto total = read_opt_u64(cached.vram_total_path)) {
        info.vram_total_mb = static_cast<double>(*total) / (1024.0 * 1024.0);
      }
    }
    if (!cached.cur_freq_path.empty()) {
      if (const auto mhz = read_opt_u64(cached.cur_freq_path); mhz && *mhz > 0) {
        info.freq_mhz = static_cast<double>(*mhz);
      }
    }
    if (!cached.temp_path.empty()) {
      if (const auto temp = read_opt_u64(cached.temp_path); temp && *temp > 0) {
        info.temp_celsius = static_cast<double>(*temp) / 1000.0;
      }
    }
    if (!cached.power_path.empty()) {
      if (const auto power = read_opt_u64(cached.power_path); power && *power > 0) {
        info.power_watts = static_cast<double>(*power) / 1'000'000.0;
      }
    }
    out.push_back(std::move(info));
  }
  if (out.empty()) return Metric<std::vector<GpuInfo>>::absent(Availability::NotExposed, kDrm);
  return Metric<std::vector<GpuInfo>>::ok(std::move(out), kDrm);
}

Metric<std::uint64_t> cgroup_memory_max(std::string_view cgroup_path) {
  constexpr SourceId kCgroupMax{"/sys/fs/cgroup<path>/memory.max"};
  std::string_view cur = cgroup_path;
  Availability last_err = Availability::TransientFailure;
  while (true) {
    std::string path = "/sys/fs/cgroup";
    if (cur != "/" && !cur.empty()) path.append(cur);
    path.append("/memory.max");
    if (const auto text = read_text(path)) {
      const auto value = trim(*text);
      if (value != "max") {
        const auto parsed = parse_u64(value);
        if (!parsed) return Metric<std::uint64_t>::absent(Availability::ParseFailure, kCgroupMax);
        return Metric<std::uint64_t>::ok(*parsed, kCgroupMax);
      }
      last_err = Availability::NotExposed;
    }
    std::string v1_path = "/sys/fs/cgroup/memory";
    if (cur != "/" && !cur.empty()) v1_path.append(cur);
    v1_path.append("/memory.limit_in_bytes");
    if (const auto v1 = read_u64(v1_path); v1 && *v1 < (1ULL << 60)) {
      return Metric<std::uint64_t>::ok(*v1, kCgroupMax);
    }
    if (cur.empty() || cur == "/") break;
    const auto slash = cur.rfind('/');
    if (slash == std::string_view::npos || slash == 0) break;
    cur = cur.substr(0, slash);
  }
  return Metric<std::uint64_t>::absent(last_err, kCgroupMax);
}

Metric<std::uint64_t> cgroup_memory_current(std::string_view cgroup_path) {
  constexpr SourceId kCgroupCurrent{"/sys/fs/cgroup<path>/memory.current"};
  std::string path = "/sys/fs/cgroup";
  if (cgroup_path != "/" && !cgroup_path.empty()) path.append(cgroup_path);
  path.append("/memory.current");
  if (const auto value = read_u64(path)) {
    return Metric<std::uint64_t>::ok(*value, kCgroupCurrent);
  }
  std::string v1_path = "/sys/fs/cgroup/memory";
  if (cgroup_path != "/" && !cgroup_path.empty()) v1_path.append(cgroup_path);
  v1_path.append("/memory.usage_in_bytes");
  if (const auto v1 = read_u64(v1_path)) {
    return Metric<std::uint64_t>::ok(*v1, kCgroupCurrent);
  }
  return Metric<std::uint64_t>::absent(Availability::TransientFailure, kCgroupCurrent);
}

Metric<CgroupCpuStat> cgroup_cpu_stat(std::string_view cgroup_path) {
  constexpr SourceId kCgroupCpuStat{"/sys/fs/cgroup<path>/cpu.stat"};
  thread_local std::string path;
  path.assign("/sys/fs/cgroup");
  if (cgroup_path != "/" && !cgroup_path.empty()) path.append(cgroup_path);
  path.append("/cpu.stat");
  auto& text = sys_scratch();
  if (!platform::read_cached_into(path, text, kMaxSourceBytes, SourceId{path}).has_value()) {
    return Metric<CgroupCpuStat>::absent(Availability::TransientFailure, kCgroupCpuStat);
  }
  std::optional<std::uint64_t> periods;
  std::optional<std::uint64_t> throttled;
  std::size_t start = 0;
  while (start < text.size()) {
    const std::size_t nl = text.find('\n', start);
    const std::string_view line =
        nl == std::string_view::npos ? std::string_view(text).substr(start)
                                     : std::string_view(text).substr(start, nl - start);
    start = nl == std::string_view::npos ? text.size() : nl + 1;
    std::array<std::string_view, 3> fields{};
    if (split_ws_fixed(line, fields) != 2) continue;
    if (fields[0] == "nr_periods") periods = parse_u64(fields[1]);
    if (fields[0] == "nr_throttled") throttled = parse_u64(fields[1]);
  }
  if (!periods.has_value() || *periods == 0) {
    return Metric<CgroupCpuStat>::absent(Availability::NotExposed, kCgroupCpuStat);
  }
  return Metric<CgroupCpuStat>::ok(CgroupCpuStat{*periods, throttled.value_or(0)}, kCgroupCpuStat);
}

Metric<double> cgroup_cpu_throttle_percent(std::string_view cgroup_path) {
  const auto stat = cgroup_cpu_stat(cgroup_path);
  if (!stat.available()) return Metric<double>::absent(stat.why(), stat.source());
  const double share =
      100.0 * static_cast<double>(stat->nr_throttled) / static_cast<double>(stat->nr_periods);
  return Metric<double>::ok(std::clamp(share, 0.0, 100.0), stat.source());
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
  if (sys_root == "/sys") {
    struct CachedRaplZone {
      std::string name;
      std::uint64_t max_range{0};
      std::string energy_path;
    };
    static std::mutex rapl_mutex;
    static bool rapl_probed = false;
    static std::chrono::steady_clock::time_point rapl_probed_at{};
    static std::vector<CachedRaplZone> rapl_zones;
    std::vector<CachedRaplZone> zones;
    {
      const std::lock_guard lock(rapl_mutex);
      const auto now_tp = std::chrono::steady_clock::now();
      if (!rapl_probed || now_tp - rapl_probed_at >= std::chrono::seconds{60}) {
        rapl_zones.clear();
        const std::string root = "/sys/class/powercap";
        for (const auto& entry : list_dir(root)) {
          if (entry.rfind("intel-rapl:", 0) != 0) continue;
          const std::string base = join_path(root, entry);
          const std::string name = read_trimmed(join_path(base, "name"));
          if (name.empty()) continue;
          const std::uint64_t max_range =
              read_u64(join_path(base, "max_energy_range_uj")).value_or(0);
          rapl_zones.push_back(CachedRaplZone{name, max_range, join_path(base, "energy_uj")});
        }
        rapl_probed = true;
        rapl_probed_at = now_tp;
      }
      zones = rapl_zones;
    }
    out.reserve(zones.size());
    auto& scratch = sys_scratch();
    for (const auto& zone : zones) {
      const auto r = platform::read_cached_into(zone.energy_path, scratch, kMaxSourceBytes, kRapl);
      if (!r.has_value()) {
        out.push_back(RaplEnergy{zone.name, 0, zone.max_range, r.error().why});
        continue;
      }
      const auto val = parse_u64(trim(scratch));
      if (!val) {
        out.push_back(RaplEnergy{zone.name, 0, zone.max_range, Availability::ParseFailure});
        continue;
      }
      out.push_back(RaplEnergy{zone.name, *val, zone.max_range, Availability::Available});
    }
    return out;
  }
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
