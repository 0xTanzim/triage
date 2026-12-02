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
#include <cmath>
#include <cstdint>
#include <cstring>
#include <format>
#include <fstream>
#include <limits>
#include <map>
#include <mutex>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "parsers/linux.hpp"
#include "parsers/tokenize.hpp"
#include "platform/fd.hpp"
#include "platform/linux/nvml.hpp"
#include "platform/procfs.hpp"

namespace vt::linux_sources {
namespace detail {
constexpr SourceId kSockets{"/proc/net/tcp"};
constexpr SourceId kEnvironment{"/proc/self/cgroup"};
std::string join_path(std::string_view a, std::string_view b) {
  std::string out(a);
  if (!b.empty() && b.front() == '/') {
    if (!out.empty() && out.back() == '/') out.pop_back();
  } else if (!out.empty() && out.back() != '/') {
    out.push_back('/');
  }
  out.append(b);
  return out;
}

std::vector<std::string> list_dir(std::string_view path) {
  std::vector<std::string> names;
  const platform::UniqueDir d(::opendir(std::string(path).c_str()));
  if (!d) return names;
  while (const dirent* ent = ::readdir(d.get())) {
    const std::string name(ent->d_name);
    if (name == "." || name == "..") continue;
    names.push_back(name);
  }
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

static bool is_hex4(std::string_view text) {
  if (text.size() != 4) return false;
  for (const char c : text) {
    if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'))) {
      return false;
    }
  }
  return true;
}

static std::string lower_hex(std::string_view text) {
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
  std::uint32_t key = 0;
  std::uint16_t v_num = 0;
  std::uint16_t d_num = 0;
  if (std::from_chars(vendor.data(), vendor.data() + vendor.size(), v_num, 16).ec != std::errc{} ||
      std::from_chars(device.data(), device.data() + device.size(), d_num, 16).ec != std::errc{}) {
    return {};
  }
  key = (static_cast<std::uint32_t>(v_num) << 16) | d_num;
  static std::mutex cache_mutex;
  static std::unordered_map<std::uint32_t, std::string> cache;
  constexpr std::size_t kMaxPciCacheEntries = 512;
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
  if (cache.size() >= kMaxPciCacheEntries) cache.clear();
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
  if (has(chip, "iwlwifi") || has(chip, "rtw") || has(chip, "mt79") || has(chip, "ath")) {
    return "Network";
  }
  if (has(chip, "acpitz") || has(chip, "pch_") || has(chip, "nct") || has(chip, "it87") ||
      has(chip, "asus")) {
    return "VRM/Board";
  }
  return "Other";
}

BatteryReading read_battery(std::string_view base, std::string_view name) {
  BatteryReading b;
  b.name = std::string(name);
  b.model = read_trimmed(join_path(base, "model_name"));
  if (const auto cap = read_u64(join_path(base, "capacity"))) {
    b.percent = static_cast<int>(*cap);
  }
  b.state = read_trimmed(join_path(base, "status"));

  const auto energy = read_u64(join_path(base, "energy_now"));
  const auto energy_full = read_u64(join_path(base, "energy_full"));
  const auto energy_design = read_u64(join_path(base, "energy_full_design"));
  if (energy_full && energy_design && *energy_design > 0) {
    const double pct = 100.0 * static_cast<double>(*energy_full) /
                       static_cast<double>(*energy_design);
    b.health_percent = static_cast<int>(std::lround(std::clamp(pct, 0.0, 100.0)));
  }
  const auto charge_full = read_u64(join_path(base, "charge_full"));
  const auto charge_design = read_u64(join_path(base, "charge_full_design"));
  if (!b.health_percent && charge_full && charge_design && *charge_design > 0) {
    const double pct = 100.0 * static_cast<double>(*charge_full) /
                       static_cast<double>(*charge_design);
    b.health_percent = static_cast<int>(std::lround(std::clamp(pct, 0.0, 100.0)));
  }
  if (const auto cycles = read_u64(join_path(base, "cycle_count")); cycles && *cycles > 0) {
    b.cycle_count = static_cast<int>(*cycles);
  }
  const auto voltage = read_u64(join_path(base, "voltage_now"));
  if (voltage && *voltage > 0) {
    b.voltage_volts = static_cast<double>(*voltage) / 1'000'000.0;
  }

  const auto power = read_u64(join_path(base, "power_now"));
  if (power && *power > 0) {
    b.power_watts = static_cast<double>(*power) / 1'000'000.0;
  }
  const auto charge = read_u64(join_path(base, "charge_now"));
  const auto current = read_u64(join_path(base, "current_now"));
  // Some batteries expose current/voltage but not power_now. current is in
  // microamps and voltage in microvolts, so the product is picowatts.
  if (!b.power_watts.has_value()) {
    if (current && voltage && *current > 0 && *voltage > 0) {
      b.power_watts =
          static_cast<double>(*current) * static_cast<double>(*voltage) / 1.0e12;
    }
  }
  if (b.state == "Discharging") {
    if (energy && power && *power > 0) {
      b.seconds_left = (*energy * 3600ULL) / *power;
    } else if (charge && current && *current > 0) {
      b.seconds_left = (*charge * 3600ULL) / *current;
    }
  }
  return b;
}

// One read of the four kernel socket tables. Both public adapters use it so
// the listening filter cannot drift from the full state view.
Metric<std::vector<TcpSocket>> read_socket_table() {
  constexpr std::size_t kMaxSocketBytes = 32U << 20;
  thread_local std::string scratch;
  std::vector<TcpSocket> out;
  bool any_file = false;
  const auto take = [&](std::string_view path, bool udp) {
    if (!platform::read_file_into(path, scratch, kMaxSocketBytes, kSockets).has_value()) return;
    auto parsed = parsers::parse_proc_net_sockets(scratch, udp);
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

Metric<SocketSummary> read_socket_table_summary(bool include_active) {
  constexpr std::size_t kMaxSocketBytes = 32U << 20;
  thread_local std::string scratch;
  if (scratch.capacity() < 32768) scratch.reserve(32768);
  SocketSummary out;
  bool any_file = false;
  const auto take = [&](std::string_view path, bool udp) {
    if (!platform::read_file_into(path, scratch, kMaxSocketBytes, kSockets).has_value()) return;
    if (parsers::parse_proc_net_sockets_summary(scratch, udp, include_active, out).has_value()) {
      any_file = true;
    }
  };
  take("/proc/net/tcp", false);
  take("/proc/net/tcp6", false);
  take("/proc/net/udp", true);
  take("/proc/net/udp6", true);
  if (!any_file) {
    return Metric<SocketSummary>::absent(Availability::TransientFailure, kSockets);
  }
  return Metric<SocketSummary>::ok(std::move(out), kSockets);
}
}  // namespace detail

using namespace detail;

bool should_skip_nvml_for_d3cold(const std::vector<GpuInfo>& drm_gpus, bool detailed) noexcept {
  if (detailed) return false;
  bool has_nvidia = false;
  for (const auto& gpu : drm_gpus) {
    if (gpu.vendor != "NVIDIA") continue;
    has_nvidia = true;
    if (gpu.power_state != "D3cold") return false;
  }
  return has_nvidia;
}

Metric<std::vector<GpuInfo>> gpus(bool detailed) {
  // NVML owns NVIDIA telemetry when it is installed; DRM still supplies the
  // Intel/AMD adapters and remains the only source when NVML is absent.
  auto drm = gpus_at("/sys");
  if (drm.available() && should_skip_nvml_for_d3cold(*drm, detailed)) {
    return drm;
  }
  const auto nvml = nvml_gpus(detailed);
  if (!nvml.available()) return drm;
  std::vector<GpuInfo> out = *nvml;
  if (drm.available()) {
    for (auto& g : out) {
      if (g.vendor != "NVIDIA") continue;
      for (const auto& d : *drm) {
        if (d.vendor != "NVIDIA") continue;
        if (!g.pci_slot.empty() && !d.pci_slot.empty() && g.pci_slot != d.pci_slot) continue;
        if (g.power_state.empty()) g.power_state = d.power_state;
        if (g.pci_slot.empty()) g.pci_slot = d.pci_slot;
        break;
      }
    }
    for (const auto& gpu : *drm) {
      if (gpu.vendor == "NVIDIA") continue;
      out.push_back(gpu);
    }
  }
  return Metric<std::vector<GpuInfo>>::ok(std::move(out), SourceId{"drm+nvml"});
}

Metric<EnvironmentInfo> environment() { return environment_at("/proc", "/sys"); }

Metric<EnvironmentInfo> environment_at(std::string_view proc_root,
                                       std::string_view sys_root) {
  EnvironmentInfo info;
  bool saw_evidence = false;
  std::string container_tag;
  std::string wsl_tag;
  std::string vm_tag;

  const auto scan_cgroup_markers = [&](std::string_view text) {
    for (const std::string_view marker :
         {"docker", "kubepods", "containerd", "lxc", "podman", "crio"}) {
      if (text.find(marker) != std::string::npos) {
        info.container = true;
        if (container_tag.empty()) container_tag = std::string(marker);
        break;
      }
    }
  };
  const auto cgroup1 = read_text(join_path(proc_root, "/1/cgroup"));
  if (cgroup1) {
    saw_evidence = true;
    scan_cgroup_markers(*cgroup1);
  }
  const auto self_cgroup = read_text(join_path(proc_root, "/self/cgroup"));
  if (self_cgroup) {
    saw_evidence = true;
    if (!info.container) scan_cgroup_markers(*self_cgroup);
  }
  if (!info.container) {
    // cgroupns=private hides runtime paths in /proc/1/cgroup (reads "0::/");
    // check mountinfo and standard container marker files too.
    if (const auto mountinfo = read_text(join_path(proc_root, "/1/mountinfo"))) {
      saw_evidence = true;
      for (const std::string_view marker : {"/docker/", "/containerd/", "/podman/", "/kubepods/"}) {
        if (mountinfo->find(marker) != std::string::npos) {
          info.container = true;
          container_tag = std::string(marker.substr(1, marker.size() - 2));
          break;
        }
      }
    }
  }
  if (!info.container && proc_root == "/proc") {
    if (exists("/.dockerenv")) {
      info.container = true;
      container_tag = "docker";
    } else if (exists("/run/.containerenv")) {
      info.container = true;
      container_tag = "podman";
    } else if (const auto systemd_ctr = read_text("/run/systemd/container");
               systemd_ctr && !trim(*systemd_ctr).empty()) {
      info.container = true;
      container_tag = std::string(trim(*systemd_ctr));
    }
  }

  const auto version = read_text(join_path(proc_root, "/version"));
  if (version) saw_evidence = true;
  if (version &&
      (version->find("microsoft") != std::string::npos ||
       version->find("WSL") != std::string::npos)) {
    info.wsl = true;
    wsl_tag = "wsl";
  }

  for (const char* dmi_field : {"/class/dmi/id/product_name", "/class/dmi/id/sys_vendor",
                                "/class/dmi/id/bios_vendor", "/class/dmi/id/board_vendor"}) {
    const std::string dmi = read_trimmed(join_path(sys_root, dmi_field));
    if (dmi.empty()) continue;
    saw_evidence = true;
    if (info.virtual_machine) continue;
    for (const std::string_view marker :
         {"KVM", "VirtualBox", "VMware", "QEMU", "Virtual Machine", "Amazon EC2", "Google",
          "Hetzner", "DigitalOcean", "Xen", "HVM domU", "Bochs", "Proxmox", "Parallels",
          "Apple Virtualization", "OpenStack"}) {
      if (dmi.find(marker) != std::string::npos) {
        info.virtual_machine = true;
        vm_tag = std::string(marker);
        break;
      }
    }
  }
  if (!info.virtual_machine) {
    if (const auto cpuinfo = read_text(join_path(proc_root, "/cpuinfo"))) {
      saw_evidence = true;
      for (const auto line : split_lines(*cpuinfo)) {
        if ((line.starts_with("flags") || line.starts_with("Features")) &&
            line.find("hypervisor") != std::string::npos) {
          info.virtual_machine = true;
          vm_tag = "hypervisor";
          break;
        }
      }
    }
  }

  // Resolve self cgroup subpath first so cgroupns=host, Kubernetes pods, and
  // systemd-run slices pick up their own quota before falling back to root.
  std::string self_v2_subpath;
  if (self_cgroup) {
    for (const auto line : split_lines(*self_cgroup)) {
      if (line.starts_with("0::")) {
        const auto sub = trim(line.substr(3));
        if (!sub.empty() && sub != "/") self_v2_subpath = std::string(sub);
        break;
      }
    }
  }
  const std::string cg_base = join_path(sys_root, "/fs/cgroup");
  const std::string self_cg_base =
      self_v2_subpath.empty() ? std::string{} : join_path(cg_base, self_v2_subpath);

  const auto read_cg_mem_limit = [&](const std::string& base) -> std::optional<std::uint64_t> {
    if (base.empty()) return std::nullopt;
    if (const auto limit = read_u64(join_path(base, "/memory.max"))) return limit;
    if (const auto v1 = read_u64(join_path(base, "/memory/memory.limit_in_bytes"))) {
      if (*v1 < (1ULL << 60)) return v1;
    }
    return std::nullopt;
  };
  if (auto limit = read_cg_mem_limit(self_cg_base)) {
    info.cgroup_memory_limit = limit;
  } else if (auto root_limit = read_cg_mem_limit(cg_base)) {
    info.cgroup_memory_limit = root_limit;
  }

  const auto read_cg_cpu_limit = [&](const std::string& base) -> std::optional<double> {
    if (base.empty()) return std::nullopt;
    if (const auto cpu_max = read_text(join_path(base, "/cpu.max"))) {
      const auto fields = split_ws(trim(*cpu_max));
      if (fields.size() == 2 && fields[0] != "max") {
        const auto quota = parse_u64(fields[0]);
        const auto period = parse_u64(fields[1]);
        if (quota && period && *period > 0) {
          return static_cast<double>(*quota) / static_cast<double>(*period);
        }
      }
    } else {
      const auto quota = read_u64(join_path(base, "/cpu/cpu.cfs_quota_us"));
      const auto period = read_u64(join_path(base, "/cpu/cpu.cfs_period_us"));
      if (quota && period && *period > 0 &&
          *quota != std::numeric_limits<std::uint64_t>::max()) {
        return static_cast<double>(*quota) / static_cast<double>(*period);
      }
    }
    return std::nullopt;
  };
  if (auto cpu_lim = read_cg_cpu_limit(self_cg_base)) {
    info.cgroup_cpu_limit = cpu_lim;
  } else if (auto root_cpu_lim = read_cg_cpu_limit(cg_base)) {
    info.cgroup_cpu_limit = root_cpu_lim;
  }

  // "bare metal" is a conclusion, not a default. If the sources that would
  // support it could not be read at all, say so instead of inventing it.
  if (!saw_evidence) {
    return Metric<EnvironmentInfo>::absent(Availability::TransientFailure, kEnvironment);
  }
  const std::string outer = !wsl_tag.empty() ? wsl_tag : vm_tag;
  if (!container_tag.empty() && !outer.empty()) {
    info.detail = container_tag + " in " + outer;
  } else if (!container_tag.empty()) {
    info.detail = container_tag;
  } else if (!outer.empty()) {
    info.detail = outer;
  } else {
    info.detail = "bare metal";
  }
  return Metric<EnvironmentInfo>::ok(std::move(info), kEnvironment);
}

}  // namespace vt::linux_sources
