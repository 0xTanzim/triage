#include "sampling/snapshot.hpp"

#include <arpa/inet.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <netpacket/packet.h>
#include <pwd.h>
#include <sys/stat.h>
#include <sys/statfs.h>
#include <sys/utsname.h>
#include <unistd.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <limits>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include "parsers/tokenize.hpp"
#include "platform/fd.hpp"
#include "platform/linux/sources.hpp"
#include "sampling/rates.hpp"

namespace vt {
namespace {

std::optional<double> cpu_percent_between(const CpuTimes& prev, const CpuTimes& cur) {
  if (cur.total() < prev.total() || cur.idle_total() < prev.idle_total()) return std::nullopt;
  const auto delta_total = cur.total() - prev.total();
  if (delta_total == 0) return std::nullopt;
  const auto delta_idle = cur.idle_total() - prev.idle_total();
  return 100.0 * static_cast<double>(delta_total - delta_idle) /
         static_cast<double>(delta_total);
}

struct CpuSplit {
  std::optional<double> usr;
  std::optional<double> sys;
  std::optional<double> iow;
};

// User/system/iowait split of the rate window. `usr` includes nice, `sys`
// includes IRQ and softirq, matching what the cockpit's CPU strip means.
CpuSplit cpu_split_between(const CpuTimes& prev, const CpuTimes& cur) {
  CpuSplit out;
  if (cur.total() < prev.total() || cur.idle_total() < prev.idle_total()) return out;
  const auto delta_total = cur.total() - prev.total();
  if (delta_total == 0) return out;
  const double total = static_cast<double>(delta_total);
  const auto delta = [](std::uint64_t a, std::uint64_t b) {
    return b >= a ? b - a : 0;
  };
  out.usr = 100.0 * static_cast<double>(delta(prev.user + prev.nice, cur.user + cur.nice)) / total;
  out.sys = 100.0 *
            static_cast<double>(delta(prev.system, cur.system) + delta(prev.irq, cur.irq) +
                                delta(prev.softirq, cur.softirq)) /
            total;
  out.iow = 100.0 * static_cast<double>(delta(prev.iowait, cur.iowait)) / total;
  return out;
}

bool virtual_iface(std::string_view name) {
  static constexpr std::string_view kPrefixes[] = {
      "veth", "docker", "br-", "virbr", "tun", "tap", "wg", "dummy", "vmnet", "cni"};
  for (const auto prefix : kPrefixes) {
    if (name.starts_with(prefix)) return true;
  }
  return false;
}

std::string container_name(std::string_view cgroup) {
  // Container workloads live in a runtime scope such as
  // /system.slice/docker-<id>.scope,
  // .../cri-containerd-<id>.scope, or /user.slice/.../libpod-<id>.scope.
  // A host daemon's cgroup is a .service unit and is not a container.
  std::string_view scope;
  std::size_t pos = 0;
  while (pos <= cgroup.size()) {
    const auto slash = cgroup.find('/', pos);
    const auto segment = cgroup.substr(
        pos, slash == std::string_view::npos ? cgroup.size() - pos : slash - pos);
    // A .service ancestor is normal for rootless Podman
    // (user@1000.service/user.slice/libpod-<id>.scope); only the absence of a
    // runtime scope marks a host daemon.
    if (segment.find(".service") != std::string_view::npos) {
      if (slash == std::string_view::npos) break;
      pos = slash + 1;
      continue;
    }
    for (const std::string_view prefix : {"docker-", "cri-containerd-", "containerd-",
                                          "libpod-"}) {
      if (segment.starts_with(prefix) && segment.find(".scope") != std::string_view::npos) {
        scope = segment;
      }
    }
    if (segment.starts_with("lxc.payload.")) scope = segment;
    if (slash == std::string_view::npos) break;
    pos = slash + 1;
  }
  if (scope.empty()) return {};
  std::string leaf(scope);
  const auto dot = leaf.rfind(".scope");
  if (dot != std::string::npos) leaf.resize(dot);
  for (const std::string_view prefix : {"docker-", "libpod-", "cri-containerd-", "containerd-",
                                        "lxc.payload."}) {
    if (leaf.starts_with(prefix)) {
      leaf.erase(0, prefix.size());
      break;
    }
  }
  // /proc/<pid>/cgroup carries the runtime id, not the container name.
  // Reject the infra pause scopes and implausibly short fragments; a row
  // labelled "c" would be worse than leaving the process in Apps.
  if (leaf.size() < 6 || leaf.find("pause") != std::string::npos) return {};
  if (leaf.size() > 16) leaf.resize(16);
  return leaf;
}

std::string base_name(std::string_view path) {
  const auto slash = path.rfind('/');
  return std::string(slash == std::string_view::npos ? path : path.substr(slash + 1));
}

// First argv element (or the comm) is the actionable app name. The full
// command line stays available in the Inspect drawer.
std::string app_name_from(std::string_view cmdline, std::string_view comm) {
  while (!cmdline.empty() && cmdline.front() == ' ') cmdline.remove_prefix(1);
  const auto space = cmdline.find(' ');
  const auto first = cmdline.substr(0, space);
  if (first.empty()) return std::string(comm);
  const std::string base = base_name(first);
  return base.empty() ? std::string(comm) : base;
}

std::string home_shortened(std::string_view path) {
  const char* home = std::getenv("HOME");
  if (home == nullptr || *home == '\0') return std::string(path);
  const std::string_view prefix(home);
  if (path == prefix) return "~";
  if (path.size() > prefix.size() && path.starts_with(prefix) && path[prefix.size()] == '/') {
    return "~" + std::string(path.substr(prefix.size()));
  }
  return std::string(path);
}

// Leaf *.service of a cgroup path, excluding the per-user session manager.
std::string service_from_cgroup(std::string_view cgroup) {
  std::string_view service;
  std::size_t pos = 0;
  while (pos <= cgroup.size()) {
    const auto slash = cgroup.find('/', pos);
    const auto segment = cgroup.substr(
        pos, slash == std::string_view::npos ? cgroup.size() - pos : slash - pos);
    if (segment.ends_with(".service") && !segment.starts_with("user@")) service = segment;
    if (slash == std::string_view::npos) break;
    pos = slash + 1;
  }
  return std::string(service);
}

std::string stop_command_for(std::string_view cgroup, std::string_view service,
                             std::string_view container) {
  if (!container.empty()) {
    if (cgroup.find("libpod") != std::string_view::npos) {
      return "podman stop " + std::string(container);
    }
    if (cgroup.find("kubepods") != std::string_view::npos ||
        cgroup.find("cri-containerd") != std::string_view::npos) {
      return "crictl stop " + std::string(container);
    }
    return "docker stop " + std::string(container);
  }
  if (service.empty()) return {};
  std::string unit(service);
  if (unit.ends_with(".service")) unit.resize(unit.size() - 8);
  const bool user = cgroup.find("/user.slice/") != std::string_view::npos;
  return user ? "systemctl --user stop " + unit : "sudo systemctl stop " + unit;
}

bool pseudo_fs(std::string_view type) {
  static constexpr std::string_view kPseudo[] = {
      "proc",    "sysfs",   "devtmpfs", "devpts",   "tmpfs",    "cgroup",
      "cgroup2", "securityfs", "debugfs", "tracefs", "pstore",   "bpf",
      "configfs", "mqueue", "hugetlbfs", "fusectl", "autofs",   "ramfs",
      "efivarfs", "binfmt_misc", "rpc_pipefs", "selinuxfs", "nsfs"};
  for (const auto t : kPseudo) {
    if (type == t) return true;
  }
  return false;
}

std::string device_basename(std::string_view device) {
  const auto slash = device.rfind('/');
  return std::string(slash == std::string_view::npos ? device : device.substr(slash + 1));
}


// Resolves a uid once per session, not once per process per sample.
const std::string& username_of(std::int32_t uid, std::unordered_map<std::int32_t, std::string>& cache) {
  auto it = cache.find(uid);
  if (it != cache.end()) return it->second;
  std::string name;
  passwd pw{};
  passwd* result = nullptr;
  char buffer[1024]{};
  const auto id = static_cast<uid_t>(uid);
  if (uid >= 0 && getpwuid_r(id, &pw, buffer, sizeof buffer, &result) == 0 &&
      result != nullptr) {
    name = result->pw_name;
  } else {
    name = std::to_string(uid);
  }
  return cache.emplace(uid, std::move(name)).first->second;
}

std::uint64_t process_key(const ProcStat& stat) {
  return (static_cast<std::uint64_t>(static_cast<std::uint32_t>(stat.pid.v)) << 32) |
         (stat.starttime & 0xFFFFFFFFULL);
}

long effective_page_size(const CollectOptions& options) {
  if (options.page_size > 0) return options.page_size;
  const long value = ::sysconf(_SC_PAGESIZE);
  return value > 0 ? value : 4096;
}

long effective_clock_ticks(const CollectOptions& options) {
  if (options.clock_ticks > 0) return options.clock_ticks;
  const long value = ::sysconf(_SC_CLK_TCK);
  return value > 0 ? value : 100;
}

void collect_system(Snapshot& s) {
  SystemInfo info;
  char host[256]{};
  if (::gethostname(host, sizeof host) == 0) info.hostname = host;

  const auto up = linux_sources::uptime_seconds();
  if (up.available()) info.uptime_seconds = *up;
  s.system = Metric<SystemInfo>::ok(std::move(info), SourceId{"system"});
}

void collect_cpu(Snapshot& s, Baselines& baselines) {
  const auto stat = linux_sources::cpu_stat();
  if (!stat.available()) {
    s.cpu = Metric<CpuSample>::absent(stat.why(), stat.source());
    return;
  }

  const auto now = std::chrono::steady_clock::now();
  constexpr auto kTopologyPeriod = std::chrono::seconds{60};
  constexpr auto kFrequencyPeriod = std::chrono::seconds{2};

  CpuSample sample;
  sample.logical_cores = static_cast<int>(stat->cores.size());

  if (!baselines.cpu_info || now - baselines.cpu_info_at >= kTopologyPeriod) {
    const auto info = linux_sources::cpu_info();
    if (info.available()) {
      baselines.cpu_info = *info;
      baselines.cpu_info_at = now;
    }
  }
  if (baselines.cpu_info) {
    sample.model = baselines.cpu_info->model;
    sample.physical_cores = baselines.cpu_info->physical_cores;
  }

  if (!baselines.numa || now - baselines.numa_at >= kTopologyPeriod) {
    const auto nodes = linux_sources::numa_nodes();
    if (nodes.available()) {
      baselines.numa = *nodes;
      baselines.numa_at = now;
    }
  }
  if (!baselines.cpuset || now - baselines.cpuset_at >= kTopologyPeriod) {
    const auto allowed = linux_sources::cpu_cpuset();
    if (allowed.available()) {
      baselines.cpuset = *allowed;
      baselines.cpuset_at = now;
    }
  }
  sample.cpuset_known = baselines.cpuset.has_value();

  if (baselines.valid && baselines.cpu) {
    sample.total_percent = cpu_percent_between(baselines.cpu->total, stat->total);
    const CpuSplit split = cpu_split_between(baselines.cpu->total, stat->total);
    sample.usr_percent = split.usr;
    sample.sys_percent = split.sys;
    sample.iow_percent = split.iow;
  }
  sample.cores = build_core_samples(*stat, baselines.valid && baselines.cpu ? &*baselines.cpu : nullptr,
                                    baselines.cpu_info ? &*baselines.cpu_info : nullptr,
                                    baselines.numa ? &*baselines.numa : nullptr,
                                    baselines.cpuset ? &*baselines.cpuset : nullptr,
                                    sample.cpuset_known);

  // One timed probe decides whether sysfs frequency is affordable at all. A
  // slow source is abandoned for the whole run; retrying it every few seconds
  // is how a monitor turns into the stall it is meant to observe.
  if (!baselines.frequency_probed) {
    const auto probe = linux_sources::probe_cpu_frequency();
    bool cpuinfo_mhz = false;
    if (baselines.cpu_info) {
      for (const auto& core : baselines.cpu_info->cores) {
        if (core.mhz.has_value()) {
          cpuinfo_mhz = true;
          break;
        }
      }
    }
    baselines.frequency_source =
        choose_frequency_source(probe.present, probe.micros, cpuinfo_mhz);
    baselines.frequency_why = baselines.frequency_source == FrequencySource::None
                                  ? std::optional<Availability>{Availability::NotExposed}
                                  : std::nullopt;
    baselines.frequency_probed = true;
  }
  if (baselines.frequency_source == FrequencySource::Sysfs &&
      (!baselines.frequencies || now - baselines.freq_at >= kFrequencyPeriod)) {
    const auto fresh = linux_sources::cpu_frequencies();
    if (fresh.available()) {
      baselines.frequencies = *fresh;
      baselines.freq_at = now;
    } else {
      // The probe passed but the full walk did not: do not repeat it per tick.
      baselines.freq_at = now;
      baselines.frequencies.reset();
      bool cpuinfo_mhz = false;
      for (const auto& core : sample.cores) {
        if (core.mhz.has_value()) {
          cpuinfo_mhz = true;
          break;
        }
      }
      baselines.frequency_source =
          cpuinfo_mhz ? FrequencySource::CpuInfo : FrequencySource::None;
      baselines.frequency_why =
          cpuinfo_mhz ? std::nullopt
                      : std::optional<Availability>{Availability::TransientFailure};
    }
  }
  if (baselines.frequency_source == FrequencySource::Sysfs && baselines.frequencies) {
    for (auto& core : sample.cores) {
      const auto it = baselines.frequencies->find(core.index);
      if (it != baselines.frequencies->end()) core.mhz = it->second;
    }
  }
  const bool any_mhz = std::any_of(sample.cores.begin(), sample.cores.end(),
                                   [](const CoreSample& core) { return core.mhz.has_value(); });
  if (!any_mhz && !baselines.frequency_why.has_value()) {
    baselines.frequency_why = Availability::NotExposed;
  }
  sample.frequency_why = baselines.frequency_why;

  // Node count is only reported when every online CPU could be mapped; a
  // partial map would understate the machine.
  bool all_mapped = !sample.cores.empty();
  std::set<int> nodes;
  for (const auto& core : sample.cores) {
    if (!core.numa_node.has_value()) {
      all_mapped = false;
      break;
    }
    nodes.insert(*core.numa_node);
  }
  if (all_mapped) sample.numa_nodes = static_cast<int>(nodes.size());

  const auto la = linux_sources::loadavg();
  if (la.available()) {
    sample.load1 = la->one;
  }
  s.cpu = Metric<CpuSample>::ok(std::move(sample), stat.source());
  baselines.cpu = *stat;
}

void collect_memory(Snapshot& s, Baselines& baselines, const CollectOptions& options,
                    long page_size) {
  const auto m = linux_sources::meminfo();
  if (!m.available()) {
    s.mem = Metric<MemSample>::absent(m.why(), m.source());
    return;
  }
  MemSample sample;
  sample.total = Bytes{m->total};
  sample.available = Bytes{std::min(m->available, m->total)};
  sample.used = Bytes{m->total - sample.available.v};
  sample.cached = Bytes{m->cached + m->sreclaimable};
  sample.buffers = Bytes{m->buffers};
  sample.swap_total = Bytes{m->swap_total};
  sample.swap_used = Bytes{m->swap_total >= m->swap_free ? m->swap_total - m->swap_free : 0};
  if (const auto pct = Percent::of(sample.used.v, sample.total.v)) {
    sample.used_percent = pct->value();
  }
  // /proc/vmstat is a large file; the swap-in rate is computed over its own
  // window and reused on the ticks between reads.
  const auto now = std::chrono::steady_clock::now();
  const bool due = !baselines.vmstat || options.vmstat_period <= std::chrono::milliseconds{0} ||
                   now - baselines.vmstat_at >= options.vmstat_period;
  if (due) {
    const auto vs = linux_sources::vmstat();
    if (vs.available()) {
      const double elapsed = baselines.vmstat_at == std::chrono::steady_clock::time_point{}
                                 ? 0.0
                                 : std::chrono::duration<double>(now - baselines.vmstat_at).count();
      if (baselines.vmstat && elapsed > 0.0 && vs->pswpin >= baselines.vmstat->pswpin) {
        const double pages = static_cast<double>(vs->pswpin - baselines.vmstat->pswpin);
        baselines.swap_in_bps = pages * static_cast<double>(page_size) / elapsed;
      }
      baselines.vmstat = *vs;
      baselines.vmstat_at = now;
    } else {
      baselines.vmstat.reset();
      baselines.vmstat_at = {};
      baselines.swap_in_bps.reset();
    }
  }
  sample.swap_in_bps = baselines.swap_in_bps;
  s.mem = Metric<MemSample>::ok(std::move(sample), m.source());
}

std::vector<DiskSample> build_disk_usage(const MountTable& table) {
  // One row per backing filesystem. Btrfs subvolumes and bind mounts share a
  // device path, so / and /home become one row with both mount points named.
  struct MountStat {
    std::string mount;
    std::string device;
    std::string fstype;
    bool read_only{false};
    bool hidden_default{false};
    std::uint64_t st_dev{0};
    std::uint64_t block{0};
    std::uint64_t blocks{0};
    std::uint64_t free_blocks{0};
    std::uint64_t avail_blocks{0};
  };
  std::vector<MountStat> mounts;
  for (const auto& mount : table.mounts) {
    const bool pseudo = pseudo_fs(mount.fstype) || mount.fstype.rfind("fuse.", 0) == 0 ||
                        mount.device.starts_with("/dev/loop");
    struct statfs st {};
    if (::statfs(mount.mount_point.c_str(), &st) != 0) continue;
    if (st.f_blocks == 0) continue;  // pseudo or empty view
    struct stat meta {};
    if (::stat(mount.mount_point.c_str(), &meta) != 0) continue;
    MountStat entry;
    entry.mount = mount.mount_point;
    entry.device = mount.device;
    entry.fstype = mount.fstype;
    entry.read_only = mount.read_only;
    entry.hidden_default = pseudo || mount.mount_point.starts_with("/boot");
    entry.st_dev = static_cast<std::uint64_t>(meta.st_dev);
    entry.block = static_cast<std::uint64_t>(st.f_bsize);
    entry.blocks = static_cast<std::uint64_t>(st.f_blocks);
    entry.free_blocks = static_cast<std::uint64_t>(st.f_bfree);
    entry.avail_blocks = static_cast<std::uint64_t>(st.f_bavail);
    mounts.push_back(std::move(entry));
  }

  std::vector<DiskSample> out;
  std::map<std::string, std::size_t> group_of;
  for (const auto& mount : mounts) {
    std::string key;
    if (mount.device.starts_with("/dev/")) {
      key = "dev:" + device_basename(mount.device);
    } else {
      key = "st:" + std::to_string(mount.st_dev);
    }
    const auto found = group_of.find(key);
    if (found == group_of.end()) {
      DiskSample d;
      d.mount_point = mount.mount;
      d.device = mount.device;
      d.fstype = mount.fstype;
      d.read_only = mount.read_only;
      d.hidden_default = mount.hidden_default;
      d.st_dev = mount.st_dev;
      d.total = Bytes{mount.blocks * mount.block};
      d.available = Bytes{mount.avail_blocks * mount.block};
      d.used = Bytes{(mount.blocks - mount.free_blocks) * mount.block};
      if (const auto pct = Percent::of(d.used.v, d.total.v)) d.use_percent = pct->value();
      d.mounts.push_back(mount.mount);
      group_of.emplace(std::move(key), out.size());
      out.push_back(std::move(d));
    } else {
      auto& d = out[found->second];
      d.mounts.push_back(mount.mount);
      if (!mount.hidden_default) d.hidden_default = false;
      if (mount.mount == "/" || d.mount_point != "/") d.mount_point = mount.mount;
    }
  }
  return out;
}

void collect_disks(Snapshot& s, Baselines& baselines, const CollectOptions& options,
                   double seconds) {
  constexpr auto kMountTablePeriod = std::chrono::seconds{30};
  const auto now = std::chrono::steady_clock::now();
  if (!baselines.mounts || now - baselines.mounts_at >= kMountTablePeriod) {
    const auto fresh = linux_sources::mounts();
    if (fresh.available()) {
      baselines.mounts = *fresh;
      baselines.mounts_at = now;
    }
  }
  if (!baselines.block_devices ||
      now - baselines.block_devices_at >= kMountTablePeriod) {
    const auto fresh = linux_sources::block_devices();
    if (fresh.available()) {
      baselines.block_devices = *fresh;
      baselines.block_devices_at = now;
    }
  }
  if (!baselines.mounts) {
    s.disks = Metric<std::vector<DiskSample>>::absent(Availability::TransientFailure,
                                                     SourceId{"/proc/self/mountinfo"});
    return;
  }

  // Usage is a two-second tier; the counters that produce read/write rates are
  // read every tick.
  const bool usage_due =
      !baselines.disk_usage || options.disk_usage_period <= std::chrono::milliseconds{0} ||
      now - baselines.disk_usage_at >= options.disk_usage_period;
  if (usage_due) {
    baselines.disk_usage = build_disk_usage(*baselines.mounts);
    baselines.disk_usage_at = now;
  }

  const auto stats = linux_sources::diskstats();
  std::map<std::string, const DiskStat*> current;
  std::map<std::string, const DiskStat*> previous;
  if (stats.available()) {
    for (const auto& d : stats->devices) current[d.name] = &d;
    if (baselines.valid && baselines.disks) {
      for (const auto& d : baselines.disks->devices) previous[d.name] = &d;
    }
  }

  if (!baselines.disk_usage || baselines.disk_usage->empty()) {
    s.disks = Metric<std::vector<DiskSample>>::absent(Availability::NotExposed,
                                                     SourceId{"/proc/self/mountinfo"});
  } else {
    std::vector<DiskSample> out = *baselines.disk_usage;
    for (auto& d : out) {
      std::string name = device_basename(d.device);
      // LVM mounts name the mapper node (/dev/mapper/vg-root) while
      // /proc/diskstats uses dm-0. The block-device cache carries the dm name.
      if (!current.contains(name) && baselines.block_devices) {
        for (const auto& info : *baselines.block_devices) {
          if (info.model == name) {
            name = info.name;
            break;
          }
        }
      }
      const auto cur_it = current.find(name);
      if (cur_it == current.end()) continue;
      const auto prev_it = previous.find(name);
      if (prev_it == previous.end()) continue;
      const auto& cur = *cur_it->second;
      const auto& prev = *prev_it->second;
      d.read_bps = compute_rate(prev.sectors_read, cur.sectors_read, seconds)
                       .transform([](double v) { return v * 512.0; });
      d.write_bps = compute_rate(prev.sectors_written, cur.sectors_written, seconds)
                        .transform([](double v) { return v * 512.0; });
      const auto cur_ios = cur.reads_completed + cur.writes_completed;
      const auto prev_ios = prev.reads_completed + prev.writes_completed;
      d.iops = compute_rate(prev_ios, cur_ios, seconds);
      if (cur.io_ms >= prev.io_ms && cur_ios > prev_ios) {
        d.latency_ms = static_cast<double>(cur.io_ms - prev.io_ms) /
                       static_cast<double>(cur_ios - prev_ios);
      }
    }
    s.disks = Metric<std::vector<DiskSample>>::ok(std::move(out),
                                                 SourceId{"/proc/self/mountinfo"});
  }
  // Block devices are the hardware side of the same table. They exist even
  // when no filesystem is mounted on them.
  if (baselines.block_devices) {
    std::vector<DeviceSample> devices;
    devices.reserve(baselines.block_devices->size());
    for (const auto& info : *baselines.block_devices) {
      DeviceSample d;
      d.name = info.name;
      d.model = info.model;
      d.type = info.type;
      d.parent = info.parent;
      d.size = Bytes{info.sectors * 512ULL};
      d.rotational = info.rotational;
      d.temp_celsius = info.temp_celsius;
      const auto cur_it = current.find(info.name);
      const auto prev_it = previous.find(info.name);
      if (cur_it != current.end() && prev_it != previous.end()) {
        const auto& cur = *cur_it->second;
        const auto& prev = *prev_it->second;
        d.read_bps = compute_rate(prev.sectors_read, cur.sectors_read, seconds)
                         .transform([](double v) { return v * 512.0; });
        d.write_bps = compute_rate(prev.sectors_written, cur.sectors_written, seconds)
                          .transform([](double v) { return v * 512.0; });
        const auto cur_ios = cur.reads_completed + cur.writes_completed;
        const auto prev_ios = prev.reads_completed + prev.writes_completed;
        d.iops = compute_rate(prev_ios, cur_ios, seconds);
        if (cur.io_ms >= prev.io_ms && cur_ios > prev_ios) {
          d.latency_ms = static_cast<double>(cur.io_ms - prev.io_ms) /
                         static_cast<double>(cur_ios - prev_ios);
        }
        if (seconds > 0.0 && cur.io_ms >= prev.io_ms) {
          const double busy_ms = static_cast<double>(cur.io_ms - prev.io_ms);
          d.util_percent = std::clamp(busy_ms / (seconds * 1000.0) * 100.0, 0.0, 100.0);
        }
      }
      devices.push_back(std::move(d));
    }
    s.devices = Metric<std::vector<DeviceSample>>::ok(
        std::move(devices), SourceId{"/proc/diskstats + /sys/block"});
  } else {
    s.devices = Metric<std::vector<DeviceSample>>::absent(Availability::NotExposed,
                                                         SourceId{"/sys/block"});
  }
  if (stats.available()) {
    baselines.disks = *stats;
  } else {
    baselines.disks.reset();
  }
}

void collect_network(Snapshot& s, Baselines& baselines, const CollectOptions& options,
                     std::chrono::steady_clock::time_point now, double seconds) {
  const auto net = linux_sources::net_dev();
  if (!net.available()) {
    s.net = Metric<std::vector<NetSample>>::absent(net.why(), net.source());
    return;
  }

  // Addresses and link state are a slow tier: refresh them on their own
  // period, not on every tick.
  const bool identity_due =
      baselines.net_identity_at == std::chrono::steady_clock::time_point{} ||
      options.net_identity_period <= std::chrono::milliseconds{0} ||
      now - baselines.net_identity_at >= options.net_identity_period;
  if (identity_due) {
    baselines.net_identity.clear();
    ifaddrs* list = nullptr;
    if (::getifaddrs(&list) == 0) {
      for (ifaddrs* it = list; it != nullptr; it = it->ifa_next) {
        if (it->ifa_addr == nullptr) continue;
        auto& entry = baselines.net_identity[it->ifa_name];
        if (it->ifa_addr->sa_family == AF_INET) {
          char buf[INET_ADDRSTRLEN]{};
          const auto* addr = reinterpret_cast<const sockaddr_in*>(it->ifa_addr);
          if (::inet_ntop(AF_INET, &addr->sin_addr, buf, sizeof buf) != nullptr) {
            entry.ipv4 = buf;
          }
        } else if (it->ifa_addr->sa_family == AF_INET6) {
          char buf[INET6_ADDRSTRLEN]{};
          const auto* addr = reinterpret_cast<const sockaddr_in6*>(it->ifa_addr);
          if (::inet_ntop(AF_INET6, &addr->sin6_addr, buf, sizeof buf) != nullptr) {
            entry.ipv6 = buf;
          }
        } else if (it->ifa_addr->sa_family == AF_PACKET) {
          const auto* addr = reinterpret_cast<const sockaddr_ll*>(it->ifa_addr);
          if (addr->sll_halen == 6) {
            char buf[18]{};
            std::snprintf(buf, sizeof buf, "%02x:%02x:%02x:%02x:%02x:%02x",
                          addr->sll_addr[0], addr->sll_addr[1], addr->sll_addr[2],
                          addr->sll_addr[3], addr->sll_addr[4], addr->sll_addr[5]);
            entry.mac = buf;
          }
        }
      }
      ::freeifaddrs(list);
    }
    baselines.net_states.clear();
    for (const auto& iface : net->ifaces) {
      const auto state = platform::read_file("/sys/class/net/" + iface.name + "/operstate",
                                             SourceId{"/sys/class/net/<if>/operstate"});
      if (state.has_value()) baselines.net_states[iface.name] = std::string(trim(*state));
    }
    baselines.net_identity_at = now;
  }

  std::map<std::string, const NetIfaceStat*> previous;
  if (baselines.valid && baselines.net) {
    for (const auto& i : baselines.net->ifaces) previous[i.name] = &i;
  }

  std::vector<NetSample> out;
  for (const auto& iface : net->ifaces) {
    NetSample sample;
    sample.name = iface.name;
    sample.is_virtual = virtual_iface(iface.name);
    if (const auto it = baselines.net_identity.find(iface.name);
        it != baselines.net_identity.end()) {
      sample.ipv4 = it->second.ipv4;
    }
    if (const auto it = baselines.net_states.find(iface.name); it != baselines.net_states.end()) {
      sample.state = it->second;
    }
    if (const auto it = previous.find(iface.name); it != previous.end()) {
      sample.rx_bps = compute_rate(it->second->rx_bytes, iface.rx_bytes, seconds);
      sample.tx_bps = compute_rate(it->second->tx_bytes, iface.tx_bytes, seconds);
    }
    sample.rx_drop = iface.rx_drop;
    sample.tx_drop = iface.tx_drop;
    sample.rx_errs = iface.rx_errs;
    sample.tx_errs = iface.tx_errs;
    if (const auto speed = linux_sources::net_speed_mbps(iface.name); speed.available()) {
      sample.speed_mbps = *speed;
    }
    out.push_back(std::move(sample));
  }
  s.net = Metric<std::vector<NetSample>>::ok(std::move(out), net.source());
  baselines.net = *net;
}

void apply_last_tasks(Snapshot& s, const Baselines& baselines) {
  if (!s.cpu.available()) return;
  // Metric deliberately exposes only a const view; rebuild the sample instead
  // of mutating it through a back door.
  const SourceId source = s.cpu.source();
  CpuSample cpu = *s.cpu;
  for (auto& core : cpu.cores) {
    const auto it = baselines.last_task_by_cpu.find(core.index);
    if (it == baselines.last_task_by_cpu.end()) continue;
    core.last_pid = it->second.first;
    core.last_name = it->second.second;
  }
  s.cpu = Metric<CpuSample>::ok(std::move(cpu), source);
}

void collect_processes(Snapshot& s, Baselines& baselines, const CollectOptions& options,
                       std::chrono::steady_clock::time_point now, bool due, bool details_due) {
  if (!due) {
    if (baselines.processes) {
      s.processes = *baselines.processes;
      s.processes_age =
          std::chrono::duration_cast<std::chrono::milliseconds>(now - baselines.processes_at);
    }
    apply_last_tasks(s, baselines);
    return;
  }

  const auto scan = linux_sources::processes();
  if (!scan.available()) {
    s.processes = Metric<std::shared_ptr<const ProcessSummary>>::absent(scan.why(), scan.source());
    baselines.processes.reset();
    return;
  }

  const long hz = effective_clock_ticks(options);
  const long page_size = effective_page_size(options);
  // The rate window is the time since the previous scan of this tier, not the
  // tick: a four-second tier must not divide by one second.
  const double seconds = baselines.processes_at == std::chrono::steady_clock::time_point{}
                             ? 0.0
                             : std::chrono::duration<double>(now - baselines.processes_at).count();

  // Listening sockets are cheap to read. The fd walk that maps them to PIDs is
  // on the detail tier, but a newly seen process is walked immediately so a
  // freshly started dev server gets an owner without waiting 30 s.
  std::unordered_map<std::uint64_t, std::string> port_of_inode;
  if (const auto listening = linux_sources::listening_sockets(); listening.available()) {
    port_of_inode.reserve(listening->size());
    for (const auto& socket : *listening) {
      port_of_inode.emplace(socket.inode, ":" + std::to_string(socket.local_port));
    }
  }
  // One cgroup read per path, not per process. A process can own several
  // sockets; ownership is joined after the scan.
  struct CgroupInfo {
    std::optional<std::uint64_t> current;
    std::optional<std::uint64_t> limit;
    std::optional<double> throttle_percent;
  };
  std::unordered_map<std::string, CgroupInfo> cgroup_info;
  bool ports_dirty = false;

  ProcessSummary summary;
  summary.dropped = scan->dropped;
  std::vector<ProcessSample> all;
  all.reserve(scan->records.size());
  auto& ticks_now = baselines.process_ticks_scratch;
  ticks_now.clear();
  ticks_now.reserve(scan->records.size());
  auto& uids_now = baselines.process_uids_scratch;
  uids_now.clear();
  uids_now.reserve(scan->records.size());
  std::unordered_set<std::uint64_t> seen_details;
  seen_details.reserve(scan->records.size());
  std::unordered_map<int, std::pair<double, Pid>> best_cpu_score;
  std::unordered_map<int, std::string> best_cpu_name;

  for (const auto& record : scan->records) {
    ++summary.total;
    const auto key = process_key(record.stat);
    ticks_now[key] = record.stat.utime + record.stat.stime;

    std::optional<std::uint64_t> previous;
    if (const auto it = baselines.process_ticks.find(key); it != baselines.process_ticks.end()) {
      previous = it->second;
    }
    ProcessSample sample = make_process_sample(record, previous, seconds, hz, page_size);
    sample.starttime = record.stat.starttime;
    sample.ppid = record.stat.ppid;
    sample.state_char = record.stat.state;
    // Kernel threads have no /proc/<pid>/io or fd table of interest, and their
    // ppid is kthreadd (2). PID 1 is init, not a kernel thread: hiding it broke
    // the process tree and the Apps grouping.
    sample.kernel_thread = record.stat.ppid == 2 || record.stat.pid.v == 2;
    // The owner is resolved once per process identity, not once per scan.
    auto uid_it = baselines.process_uids.find(key);
    std::int32_t uid = uid_it != baselines.process_uids.end() ? uid_it->second : -1;
    if (uid_it == baselines.process_uids.end()) {
      if (const auto fresh = linux_sources::process_uid(record.stat.pid)) uid = *fresh;
    }
    uids_now.emplace(key, uid);
    if (uid >= 0) sample.user = username_of(uid, baselines.users);

    if (!sample.kernel_thread) {
      seen_details.insert(key);
      // The detail map is mutated in place: copying 400 entries (with strings)
      // every scan was measurable work, and the map is owned by this worker.
      Baselines::ProcessDetail& detail = baselines.process_details[key];
      detail.pid = sample.pid;
      detail.starttime = sample.starttime;
      detail.name = sample.name;
      detail.user = sample.user;
      // I/O counters are one small read per process; refresh them with every
      // process scan so the DISK I/O column and culprit table share a window.
      if (!detail.io_denied) {
        if (const auto io = linux_sources::process_io(record.stat.pid); io.available()) {
          if (seconds > 0.0 && io->read_bytes >= detail.read_bytes) {
            detail.io_read_bps =
                static_cast<double>(io->read_bytes - detail.read_bytes) / seconds;
          } else {
            detail.io_read_bps.reset();
          }
          if (seconds > 0.0 && io->write_bytes >= detail.write_bytes) {
            detail.io_write_bps =
                static_cast<double>(io->write_bytes - detail.write_bytes) / seconds;
          } else {
            detail.io_write_bps.reset();
          }
          if (detail.io_read_bps.has_value() && detail.io_write_bps.has_value()) {
            detail.io_bps = *detail.io_read_bps + *detail.io_write_bps;
          } else {
            detail.io_bps.reset();
          }
          detail.read_bytes = io->read_bytes;
          detail.write_bytes = io->write_bytes;
        } else if (io.why() == Availability::PermissionDenied) {
          detail.io_denied = true;
          detail.io_bps.reset();
          detail.io_read_bps.reset();
          detail.io_write_bps.reset();
        }
      }
      // The fd walk is the expensive part. It runs on the 30 s detail tier,
      // and immediately for a process that has never been inspected.
      const bool first_detail = detail.fds_at == std::chrono::steady_clock::time_point{};
      const bool fd_due = details_due || first_detail;
      if (fd_due) {
        if (const auto fds = linux_sources::process_fds(record.stat.pid); fds.available()) {
          detail.fds = fds->count;
          detail.ports.clear();
          detail.socket_inodes.clear();
          for (const auto inode : fds->socket_inodes) {
            const auto port = port_of_inode.find(inode);
            if (port == port_of_inode.end()) continue;
            if (std::find(detail.ports.begin(), detail.ports.end(), port->second) ==
                detail.ports.end()) {
              detail.ports.push_back(port->second);
            }
            detail.socket_inodes.push_back(inode);
          }
          std::sort(detail.ports.begin(), detail.ports.end());
        } else {
          detail.fds.reset();
          detail.ports.clear();
          detail.socket_inodes.clear();
        }
        detail.fds_at = now;
        if (const auto limits = linux_sources::process_limits(record.stat.pid);
            limits.available() && limits->open_files.has_value()) {
          detail.fd_limit = static_cast<int>(std::min<std::uint64_t>(
              *limits->open_files, static_cast<std::uint64_t>(std::numeric_limits<int>::max())));
        } else {
          detail.fd_limit.reset();
        }
        if (const auto cg = linux_sources::process_cgroup(record.stat.pid); cg.available()) {
          detail.cgroup = cg->path;
          detail.container = container_name(cg->path);
          detail.service = service_from_cgroup(cg->path);
          detail.stop_command =
              stop_command_for(cg->path, detail.service, detail.container);
          if (!detail.container.empty()) {
            auto cached = cgroup_info.find(detail.cgroup);
            if (cached == cgroup_info.end()) {
              CgroupInfo info;
              if (const auto read = linux_sources::cgroup_memory_max(detail.cgroup);
                  read.available()) {
                info.limit = *read;
              }
              if (const auto read = linux_sources::cgroup_memory_current(detail.cgroup);
                  read.available()) {
                info.current = *read;
              }
              if (const auto read = linux_sources::cgroup_cpu_throttle_percent(detail.cgroup);
                  read.available()) {
                info.throttle_percent = *read;
              }
              cached = cgroup_info.emplace(detail.cgroup, std::move(info)).first;
            }
            detail.cgroup_mem_current = cached->second.current;
            detail.cgroup_mem_limit = cached->second.limit;
            detail.cgroup_throttle_percent = cached->second.throttle_percent;
          } else {
            // A process that left a container scope must not keep its old
            // memory limit or throttle badge.
            detail.cgroup_mem_current.reset();
            detail.cgroup_mem_limit.reset();
            detail.cgroup_throttle_percent.reset();
          }
        } else {
          detail.cgroup.clear();
          detail.container.clear();
          detail.service.clear();
          detail.stop_command.clear();
          detail.cgroup_mem_current.reset();
          detail.cgroup_mem_limit.reset();
          detail.cgroup_throttle_percent.reset();
        }
        ports_dirty = true;
      }
      // cmdline/cwd are only paid for socket owners, and only on the 10 s
      // context tier. The app name is what a developer recognizes; comm is the
      // fallback when cmdline is unreadable.
      if (!detail.socket_inodes.empty() &&
          (detail.context_at == std::chrono::steady_clock::time_point{} ||
           now - detail.context_at >= options.context_period)) {
        detail.cmdline.clear();
        detail.cwd.clear();
        if (const auto command = linux_sources::process_cmdline(detail.pid);
            command.available()) {
          detail.cmdline = *command;
        }
        if (const auto cwd = linux_sources::process_cwd(detail.pid); cwd.available()) {
          detail.cwd = home_shortened(*cwd);
        }
        detail.app = app_name_from(detail.cmdline, detail.name);
        detail.context_at = now;
        ports_dirty = true;
      }
      sample.io_bps = detail.io_bps;
      sample.io_read_bps = detail.io_read_bps;
      sample.io_write_bps = detail.io_write_bps;
      sample.fds = detail.fds;
      sample.fd_limit = detail.fd_limit;
      sample.ports = detail.ports;
      sample.cgroup = detail.cgroup;
      sample.container = detail.container;
      if (detail.cgroup_mem_current.has_value()) {
        sample.cgroup_memory_current = Bytes{*detail.cgroup_mem_current};
      }
      if (detail.cgroup_mem_limit.has_value()) {
        sample.cgroup_mem_limit = Bytes{*detail.cgroup_mem_limit};
      }
      sample.cgroup_throttle_percent = detail.cgroup_throttle_percent;
    }

    // Which task last ran on a CPU is the kernel's own accounting (field 39),
    // not a live assignment; the UI labels it "last".
    if (record.stat.processor >= 0) {
      const double score = sample.cpu_percent.value_or(0.0);
      const auto found = best_cpu_score.find(record.stat.processor);
      if (found == best_cpu_score.end() || score > found->second.first) {
        best_cpu_score[record.stat.processor] = {score, record.stat.pid};
        best_cpu_name[record.stat.processor] = record.stat.comm;
      }
    }

    all.push_back(std::move(sample));
  }

  summary.all = std::move(all);

  auto shared_summary = std::make_shared<const ProcessSummary>(std::move(summary));
  s.processes = Metric<std::shared_ptr<const ProcessSummary>>::ok(shared_summary, scan.source());
  s.processes_age = std::chrono::milliseconds{0};
  baselines.processes = s.processes;
  baselines.processes_at = now;

  // The port table is rebuilt by collect_ports on its short tier. A detail or
  // context refresh invalidates the cached rows immediately.
  if (ports_dirty) baselines.ports_at = {};
  // The first scan has no previous counters, so it cannot show a rate. Mark it
  // unprimed and rescan on the next tick to get a real window.
  baselines.processes_primed = seconds > 0.0;
  baselines.process_ticks.swap(ticks_now);
  baselines.process_uids.swap(uids_now);
  ticks_now.clear();
  uids_now.clear();
  if (details_due) baselines.process_details_at = now;
  for (auto it = baselines.process_details.begin(); it != baselines.process_details.end();) {
    if (seen_details.contains(it->first)) {
      ++it;
    } else {
      it = baselines.process_details.erase(it);
    }
  }
  baselines.last_task_by_cpu.clear();
  for (const auto& [cpu, entry] : best_cpu_score) {
    const auto name = best_cpu_name.find(cpu);
    baselines.last_task_by_cpu[cpu] = {entry.second, name == best_cpu_name.end() ? std::string{} : name->second};
  }
  apply_last_tasks(s, baselines);
}

void collect_ports(Snapshot& s, Baselines& baselines, const CollectOptions& options,
                   std::chrono::steady_clock::time_point now) {
  const bool due =
      !baselines.ports || baselines.ports_at == std::chrono::steady_clock::time_point{} ||
      options.port_period <= std::chrono::milliseconds{0} ||
      now - baselines.ports_at >= options.port_period;
  if (!due) {
    if (baselines.ports) {
      s.ports = *baselines.ports;
      s.ports_age =
          std::chrono::duration_cast<std::chrono::milliseconds>(now - baselines.ports_at);
    }
    return;
  }

  const auto sockets = linux_sources::all_sockets();
  if (!sockets.available()) {
    baselines.ports = Metric<std::vector<PortSample>>::absent(sockets.why(), sockets.source());
    baselines.ports_at = now;
    s.ports = *baselines.ports;
    s.ports_age = std::chrono::milliseconds{0};
    return;
  }

  struct Counts {
    int established{0};
    int time_wait{0};
    int close_wait{0};
  };
  std::map<std::pair<std::uint16_t, bool>, Counts> counts;
  std::unordered_map<std::uint64_t, const TcpSocket*> listening;
  for (const auto& socket : *sockets) {
    auto& entry = counts[{socket.local_port, socket.udp}];
    switch (socket.state) {
      case SocketState::Established: ++entry.established; break;
      case SocketState::TimeWait: ++entry.time_wait; break;
      case SocketState::CloseWait: ++entry.close_wait; break;
      default: break;
    }
    if (socket.listening) listening.emplace(socket.inode, &socket);
  }

  // New listeners must not wait for the 30 s fd-detail tier to acquire an
  // owner. Scan fds only when a listening inode is unknown to every cached
  // map; in steady state this costs nothing, and a freshly started dev server
  // becomes actionable on the next one-second port refresh.
  std::unordered_set<std::uint64_t> known_inodes;
  for (const auto& [key, detail] : baselines.process_details) {
    (void)key;
    for (const auto inode : detail.socket_inodes) known_inodes.insert(inode);
  }
  constexpr auto kOwnerRetry = std::chrono::seconds{10};
  for (auto it = baselines.socket_owner_misses.begin();
       it != baselines.socket_owner_misses.end();) {
    if (!listening.contains(it->first)) {
      it = baselines.socket_owner_misses.erase(it);
    } else {
      ++it;
    }
  }
  const uid_t self_uid = ::geteuid();
  std::unordered_set<std::uint64_t> missing;
  for (const auto& [inode, socket] : listening) {
    if (known_inodes.contains(inode)) continue;
    // A socket created by another user can never have its /proc/<pid>/fd map
    // read by this unprivileged monitor. It is honestly reported as
    // `root (perm)`; scanning every process again would only burn CPU.
    if (socket->uid != self_uid) continue;
    const auto miss = baselines.socket_owner_misses.find(inode);
    if (miss != baselines.socket_owner_misses.end() && now - miss->second < kOwnerRetry) {
      continue;
    }
    missing.insert(inode);
  }
  const ProcessSummary* processes =
      s.processes.available() ? (*s.processes).get() : nullptr;
  if (!missing.empty() && processes != nullptr) {
    // Sweeping every /proc/<pid>/fd on every new ephemeral socket (browsers
    // and gvfs open them constantly) was measurable idle cost. First scan the
    // processes already known to own sockets; that covers a new listener from
    // an existing server. Only when that fails does a full sweep follow, and a
    // failed identity is then cached for 10 s.
    std::unordered_set<int> known_servers;
    for (const auto& [key, detail] : baselines.process_details) {
      (void)key;
      if (!detail.socket_inodes.empty()) known_servers.insert(detail.pid.v);
    }
    std::unordered_set<int> scanned;
    const auto sweep = [&](bool only_known_servers) {
      for (const auto& process : processes->all) {
        if (missing.empty()) break;
        if (process.kernel_thread) continue;
        if (only_known_servers && !known_servers.contains(process.pid.v)) continue;
        if (!scanned.insert(process.pid.v).second) continue;
        const auto fds = linux_sources::process_fds(process.pid);
        if (!fds.available()) continue;
        const std::uint64_t key =
            (static_cast<std::uint64_t>(static_cast<std::uint32_t>(process.pid.v)) << 32) |
            (process.starttime & 0xFFFFFFFFULL);
        const auto detail_it = baselines.process_details.find(key);
        if (detail_it == baselines.process_details.end()) continue;
        for (const auto inode : fds->socket_inodes) {
          const auto want = missing.find(inode);
          if (want == missing.end()) continue;
          if (std::find(detail_it->second.socket_inodes.begin(),
                        detail_it->second.socket_inodes.end(),
                        inode) == detail_it->second.socket_inodes.end()) {
            detail_it->second.socket_inodes.push_back(inode);
          }
          baselines.socket_owner_misses.erase(inode);
          missing.erase(want);
        }
      }
    };
    sweep(true);
    if (!missing.empty()) sweep(false);
  }
  for (const auto inode : missing) baselines.socket_owner_misses[inode] = now;

  std::unordered_map<std::uint64_t, const Baselines::ProcessDetail*> owner_by_inode;
  for (const auto& [key, detail] : baselines.process_details) {
    (void)key;
    for (const auto inode : detail.socket_inodes) {
      if (listening.contains(inode)) owner_by_inode.emplace(inode, &detail);
    }
  }

  std::unordered_map<int, const ProcessSample*> by_pid;
  std::unordered_map<int, std::vector<const ProcessSample*>> children;
  if (processes != nullptr) {
    by_pid.reserve(processes->all.size());
    for (const auto& process : processes->all) by_pid.emplace(process.pid.v, &process);
    for (const auto& process : processes->all) {
      if (process.ppid > 0) children[process.ppid].push_back(&process);
    }
  }
  const auto descendant_count = [&children](int root) {
    int count = 0;
    std::vector<int> stack{root};
    std::unordered_set<int> seen;
    while (!stack.empty() && count < 512) {
      const int pid = stack.back();
      stack.pop_back();
      if (!seen.insert(pid).second) continue;
      const auto found = children.find(pid);
      if (found == children.end()) continue;
      for (const auto* child : found->second) {
        if (child->kernel_thread) continue;
        ++count;
        stack.push_back(child->pid.v);
      }
    }
    return count;
  };

  static constexpr std::string_view kWatchers[] = {
      "npm",  "pnpm", "yarn",       "bun",   "nodemon", "tsx",
      "vite", "cargo-watch", "watchexec", "air",   "make", "ninja"};
  static constexpr std::string_view kStops[] = {
      "bash", "zsh", "fish", "sh", "tmux", "screen", "sshd", "systemd",
      "init", "login", "gnome-terminal", "ptyxis", "kgx"};
  const auto is_one_of = [](std::string_view name, const auto& list) {
    for (const auto candidate : list) {
      if (name == candidate) return true;
    }
    return false;
  };

  std::vector<PortSample> rows;
  std::unordered_map<std::string, std::size_t> index_of;
  for (const auto& [inode, socket] : listening) {
    (void)inode;
    PortSample row;
    row.port = socket->local_port;
    row.inode = socket->inode;
    row.udp = socket->udp;
    row.bind_address = socket->local_ip;
    row.bind_any = socket->bind_any;
    row.bind_loopback = socket->bind_loopback;
    row.hidden_default = row.port >= 32768 || row.port == 53 || row.port == 68 ||
                         row.port == 123 || row.port == 323 || row.port == 631 ||
                         row.port == 1900 || row.port == 5353 || row.port == 5355 ||
                         row.port == 3702 || row.port == 27500;
    const auto owner = owner_by_inode.find(socket->inode);
    if (owner != owner_by_inode.end()) {
      const auto& detail = *owner->second;
      row.pid = detail.pid;
      row.starttime = detail.starttime;
      row.process = detail.name;
      row.user = detail.user;
      row.container = detail.container;
      row.app = detail.app;
      row.cwd = detail.cwd;
      row.cmdline = detail.cmdline;
      row.service = detail.service;
      row.stop_command = detail.stop_command;
      row.container_managed = !detail.container.empty();
      row.system_service = !detail.service.empty();
      row.mapped = true;
      row.child_count = descendant_count(row.pid.v);
      // Walk at most three ancestors; stop before an interactive shell,
      // terminal multiplexer or the system manager. A runner/watcher is the
      // actionable owner, because killing only its child respawns the server.
      int cursor = row.pid.v;
      for (int level = 0; level < 3; ++level) {
        const auto process_it = by_pid.find(cursor);
        if (process_it == by_pid.end()) break;
        const int parent = process_it->second->ppid;
        if (parent <= 2) break;
        const auto parent_it = by_pid.find(parent);
        if (parent_it == by_pid.end()) break;
        const auto& ancestor = *parent_it->second;
        if (is_one_of(ancestor.name, kStops)) break;
        if (is_one_of(ancestor.name, kWatchers)) {
          row.parent = std::format("\u2190 {} (+{})", ancestor.name, descendant_count(parent));
          break;
        }
        cursor = parent;
      }
      if (row.parent.empty()) {
        if (!detail.container.empty()) {
          row.parent = "container " + detail.container;
        } else if (!detail.service.empty()) {
          row.parent = "systemd (" + detail.service + ")";
        } else {
          row.parent = "host";
        }
      }
    } else {
      row.user = username_of(static_cast<std::int32_t>(socket->uid), baselines.users);
      row.process = row.user.empty() ? "unmapped (perm)" : row.user + " (perm)";
      row.parent = "root (perm)";
    }
    const auto count_it = counts.find({row.port, row.udp});
    if (count_it != counts.end()) {
      row.established = count_it->second.established;
      row.time_wait = count_it->second.time_wait;
      row.close_wait = count_it->second.close_wait;
    }
    // IPv4/IPv6 duplicates, and multiple sockets of one service, are one row
    // with a socket count. Exposure merges upward: any wildcard bind wins.
    const std::string key = std::format(
        "{}:{}:{}:{}:{}", row.udp, row.port, row.mapped ? row.pid.v : 0,
        row.mapped ? row.container : row.user, row.mapped ? "m" : "p");
    const auto existing = index_of.find(key);
    if (existing == index_of.end()) {
      index_of.emplace(key, rows.size());
      rows.push_back(std::move(row));
    } else {
      auto& merged = rows[existing->second];
      ++merged.sockets;
      if (row.bind_any && !merged.bind_any) {
        merged.bind_any = true;
        merged.bind_loopback = false;
        merged.bind_address = row.bind_address;
      } else if (!row.bind_loopback && merged.bind_loopback) {
        merged.bind_loopback = false;
        merged.bind_address = row.bind_address;
      }
    }
  }
  std::sort(rows.begin(), rows.end(), [](const PortSample& a, const PortSample& b) {
    if (a.port != b.port) return a.port < b.port;
    if (a.udp != b.udp) return !a.udp;
    if (a.mapped != b.mapped) return a.mapped;
    return a.process < b.process;
  });
  baselines.ports = Metric<std::vector<PortSample>>::ok(
      std::move(rows), SourceId{"/proc/net/tcp + /proc/<pid>/fd"});
  baselines.ports_at = now;
  s.ports = *baselines.ports;
  s.ports_age = std::chrono::milliseconds{0};
}

void attach_core_temps(Snapshot& s) {
  if (!s.cpu.available() || !s.sensors.available()) return;
  const SourceId source = s.cpu.source();
  CpuSample cpu = *s.cpu;
  // hwmon core sensors label themselves "Core N"; the index is the kernel CPU
  // index. Only a label with an exact index is used — a package sensor or an
  // AMD Tccd group cannot be attributed to one core.
  for (const auto& temp : s.sensors->temps) {
    if (temp.category != "CPU") continue;
    const auto pos = temp.label.find("Core ");
    if (pos == std::string::npos) continue;
    std::size_t i = pos + 5;
    int index = 0;
    bool digits = false;
    while (i < temp.label.size() && temp.label[i] >= '0' && temp.label[i] <= '9') {
      index = index * 10 + (temp.label[i] - '0');
      ++i;
      digits = true;
    }
    if (!digits || index < 0) continue;
    for (auto& core : cpu.cores) {
      if (core.index == index && !core.temp_celsius.has_value()) {
        core.temp_celsius = temp.celsius;
        break;
      }
    }
  }
  s.cpu = Metric<CpuSample>::ok(std::move(cpu), source);
}

void collect_sensors(Snapshot& s, Baselines& baselines, std::chrono::steady_clock::time_point now,
                     bool due) {
  if (!due) {
    if (baselines.sensors) {
      s.sensors = *baselines.sensors;
      s.sensors_age =
          std::chrono::duration_cast<std::chrono::milliseconds>(now - baselines.sensors_at);
    }
    return;
  }
  s.sensors = linux_sources::sensors();
  s.sensors_age = std::chrono::milliseconds{0};
  if (s.sensors.available()) {
    baselines.sensors = s.sensors;
    baselines.sensors_at = now;
  } else {
    baselines.sensors.reset();
  }
}

}  // namespace

std::vector<CoreSample> build_core_samples(const CpuStat& current, const CpuStat* previous,
                                           const CpuInfo* info,
                                           const std::map<int, int>* numa,
                                           const std::set<int>* cpuset, bool cpuset_known) {
  std::map<int, const CpuTimes*> previous_cores;
  if (previous != nullptr) {
    for (const auto& core : previous->cores) previous_cores[core.index] = &core.times;
  }
  std::vector<CoreSample> out;
  out.reserve(current.cores.size());
  // /proc/stat and /proc/cpuinfo are both ascending; walk the topology once
  // instead of a find per core (256 cores would be 65k comparisons per tick).
  std::size_t info_index = 0;
  for (const auto& core : current.cores) {
    CoreSample sample;
    sample.index = core.index;
    const auto it = previous_cores.find(core.index);
    if (it != previous_cores.end()) {
      sample.percent = cpu_percent_between(*it->second, core.times);
      const CpuSplit split = cpu_split_between(*it->second, core.times);
      sample.usr_percent = split.usr;
      sample.sys_percent = split.sys;
      sample.iow_percent = split.iow;
    }
    if (info != nullptr) {
      while (info_index < info->cores.size() && info->cores[info_index].index < core.index) {
        ++info_index;
      }
      if (info_index < info->cores.size() && info->cores[info_index].index == core.index) {
        const auto& topology = info->cores[info_index];
        sample.package_id = topology.package_id;
        sample.core_id = topology.core_id;
        sample.mhz = topology.mhz;
      }
    }
    if (numa != nullptr) {
      const auto node = numa->find(core.index);
      if (node != numa->end()) sample.numa_node = node->second;
    }
    if (cpuset_known && cpuset != nullptr) {
      sample.in_cpuset = cpuset->find(core.index) != cpuset->end();
    }
    out.push_back(std::move(sample));
  }
  return out;
}

ProcessSample make_process_sample(const ProcessRecord& record,
                                  std::optional<std::uint64_t> previous_ticks, double seconds,
                                  long clock_ticks, long page_size) {
  ProcessSample sample;
  sample.pid = record.stat.pid;
  sample.name = record.stat.comm;
  if (record.stat.rss_pages > 0 && page_size > 0) {
    sample.rss = Bytes{static_cast<std::uint64_t>(record.stat.rss_pages) *
                       static_cast<std::uint64_t>(page_size)};
  }
  const auto ticks = record.stat.utime + record.stat.stime;
  if (previous_ticks.has_value() && seconds > 0.0 && clock_ticks > 0 &&
      ticks >= *previous_ticks) {
    sample.cpu_percent = 100.0 * static_cast<double>(ticks - *previous_ticks) /
                         static_cast<double>(clock_ticks) / seconds;
  }
  return sample;
}

Snapshot collect(const CollectOptions& options, Baselines& baselines) {
  Snapshot snapshot;
  const auto now = std::chrono::steady_clock::now();
  snapshot.at = now;
  snapshot.wall = std::chrono::system_clock::now();
  snapshot.window = baselines.valid
                        ? std::chrono::duration_cast<std::chrono::milliseconds>(now - baselines.at)
                        : std::chrono::milliseconds{0};
  double seconds =
      baselines.valid ? std::chrono::duration<double>(now - baselines.at).count() : 0.0;

  // A suspend or a long stall makes an average across the gap meaningless, so
  // the baselines are dropped and this sample becomes a new baseline.
  if (baselines.valid && seconds > kRateGapSeconds) {
    baselines.cpu.reset();
    baselines.disks.reset();
    baselines.net.reset();
    baselines.process_ticks.clear();
    baselines.processes_at = {};
    baselines.processes_primed = false;
    baselines.sensors_at = {};
    baselines.valid = false;
    seconds = 0.0;
  }

  const bool process_due =
      !baselines.processes || !baselines.processes_primed ||
      options.process_period <= std::chrono::milliseconds{0} ||
      now - baselines.processes_at >= options.process_period;
  const bool sensor_due =
      !baselines.sensors || options.sensor_period <= std::chrono::milliseconds{0} ||
      now - baselines.sensors_at >= options.sensor_period;
  const bool details_due =
      baselines.process_details_at == std::chrono::steady_clock::time_point{} ||
      !baselines.processes_primed ||
      options.process_detail_period <= std::chrono::milliseconds{0} ||
      now - baselines.process_details_at >= options.process_detail_period;

  collect_system(snapshot);
  collect_cpu(snapshot, baselines);
  collect_memory(snapshot, baselines, options, effective_page_size(options));
  collect_disks(snapshot, baselines, options, seconds);
  collect_network(snapshot, baselines, options, now, seconds);
  collect_processes(snapshot, baselines, options, now, process_due, details_due);
  collect_ports(snapshot, baselines, options, now);
  if (options.include_sensors) collect_sensors(snapshot, baselines, now, sensor_due);
  attach_core_temps(snapshot);
  snapshot.pressure = linux_sources::pressure();

  constexpr auto kGpuPeriod = std::chrono::seconds{15};
  constexpr auto kEnvironmentPeriod = std::chrono::seconds{30};
  if (!baselines.gpus || now - baselines.gpus_at >= kGpuPeriod) {
    snapshot.gpus = linux_sources::gpus();
    if (snapshot.gpus.available()) {
      baselines.gpus = snapshot.gpus;
      baselines.gpus_at = now;
    }
  } else {
    snapshot.gpus = *baselines.gpus;
  }
  if (!baselines.environment || now - baselines.environment_at >= kEnvironmentPeriod) {
    snapshot.environment = linux_sources::environment();
    if (snapshot.environment.available()) {
      baselines.environment = *snapshot.environment;
      baselines.environment_at = now;
    }
  } else {
    snapshot.environment = Metric<EnvironmentInfo>::ok(*baselines.environment,
                                                                      SourceId{"/proc/self/cgroup"});
  }

  baselines.note(kSectionCpu, snapshot.cpu.available(), now, snapshot.cpu.why());
  baselines.note(kSectionMemory, snapshot.mem.available(), now, snapshot.mem.why());
  baselines.note(kSectionDisks, snapshot.disks.available(), now, snapshot.disks.why());
  baselines.note(kSectionNetwork, snapshot.net.available(), now, snapshot.net.why());
  baselines.note(kSectionProcesses, snapshot.processes.available(), now,
                 snapshot.processes.why());
  if (options.include_sensors) {
    baselines.note(kSectionSensors, snapshot.sensors.available(), now, snapshot.sensors.why());
  }
  baselines.note(kSectionGpu, snapshot.gpus.available(), now, snapshot.gpus.why());
  baselines.note("pressure", snapshot.pressure.available(), now, snapshot.pressure.why());

  for (const auto& [name, health] : baselines.health) {
    if (health.failures < kFailureThreshold) continue;
    FailingSection section;
    section.name = name;
    section.why = health.why;
    // Convert the steady-clock instant into wall clock for display.
    section.since = snapshot.wall - (now - health.since);
    snapshot.failing.push_back(std::move(section));
  }

  baselines.at = now;
  baselines.valid = true;
  return snapshot;
}

}  // namespace vt
