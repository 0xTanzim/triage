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
  // cgroup v2 container paths look like /system.slice/docker-<id>.scope or
  // /kubepods.slice/.../cri-containerd-<id>.scope. Only report a container
  // when a runtime marker is present; a plain systemd unit is not a container.
  static constexpr std::string_view kMarkers[] = {"docker",  "containerd", "kubepods",
                                                  "podman",  "libpod",      "lxc"};
  bool container = false;
  for (const auto marker : kMarkers) {
    if (cgroup.find(marker) != std::string_view::npos) {
      container = true;
      break;
    }
  }
  if (!container) return {};
  const auto slash = cgroup.rfind('/');
  std::string leaf(cgroup.substr(slash == std::string_view::npos ? 0 : slash + 1));
  const auto dot = leaf.rfind(".scope");
  if (dot != std::string::npos) leaf.resize(dot);
  for (const std::string_view prefix : {"docker-", "libpod-", "cri-containerd-"}) {
    if (leaf.starts_with(prefix)) {
      leaf.erase(0, prefix.size());
      break;
    }
  }
  if (leaf.size() > 12) leaf.resize(12);
  return leaf;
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

std::string state_name(char state) {
  switch (state) {
    case 'R': return "running";
    case 'S': return "sleeping";
    case 'D': return "disk sleep";
    case 'Z': return "zombie";
    case 'T': return "stopped";
    case 'I': return "idle";
    default: return std::string(1, state);
  }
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

  struct utsname uts {};
  if (::uname(&uts) == 0) {
    info.kernel = uts.release;
    info.arch = uts.machine;
  }

  const auto osr = linux_sources::os_release();
  if (osr.available()) {
    info.os_name = osr->pretty_name.empty() ? osr->name : osr->pretty_name;
    info.os_version = osr->version_id;
  }

  const auto up = linux_sources::uptime_seconds();
  if (up.available()) {
    info.uptime_seconds = *up;
    info.boot_time = std::chrono::system_clock::now() -
                     std::chrono::seconds(static_cast<std::int64_t>(*up));
  }
  s.system = Metric<SystemInfo>::ok(std::move(info), SourceId{"system"});
}

void collect_cpu(Snapshot& s, Baselines& baselines, double seconds) {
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
  sample.procs_running = stat->procs_running;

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
    sample.sockets = baselines.cpu_info->sockets;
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
    sample.context_switches_per_sec = compute_rate(baselines.cpu->ctxt, stat->ctxt, seconds);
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
    baselines.frequency_probe_micros = probe.micros;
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
  sample.frequency_source = baselines.frequency_source;
  double mhz_sum = 0;
  int mhz_count = 0;
  for (const auto& core : sample.cores) {
    if (!core.mhz.has_value()) continue;
    mhz_sum += *core.mhz;
    ++mhz_count;
  }
  if (mhz_count > 0) {
    sample.total_mhz = mhz_sum / static_cast<double>(mhz_count);
  } else {
    sample.frequency_source = FrequencySource::None;
    if (!baselines.frequency_why.has_value()) {
      baselines.frequency_why = Availability::NotExposed;
    }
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
    sample.load5 = la->five;
    sample.load15 = la->fifteen;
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
      const auto name = device_basename(d.device);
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
      if (cur.io_ms >= prev.io_ms && cur_ios > prev_ios) {
        d.latency_ms = static_cast<double>(cur.io_ms - prev.io_ms) /
                       static_cast<double>(cur_ios - prev_ios);
      }
    }
    s.disks = Metric<std::vector<DiskSample>>::ok(std::move(out),
                                                 SourceId{"/proc/self/mountinfo"});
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
    sample.rx_errs = iface.rx_errs;
    sample.tx_errs = iface.tx_errs;
    if (const auto it = baselines.net_identity.find(iface.name);
        it != baselines.net_identity.end()) {
      sample.ipv4 = it->second.ipv4;
      sample.ipv6 = it->second.ipv6;
      sample.mac = it->second.mac;
    }
    if (const auto it = baselines.net_states.find(iface.name); it != baselines.net_states.end()) {
      sample.state = it->second;
    }
    if (const auto it = previous.find(iface.name); it != previous.end()) {
      sample.rx_bps = compute_rate(it->second->rx_bytes, iface.rx_bytes, seconds);
      sample.tx_bps = compute_rate(it->second->tx_bytes, iface.tx_bytes, seconds);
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
    if (baselines.process_details_at != std::chrono::steady_clock::time_point{}) {
      s.details_age =
          std::chrono::duration_cast<std::chrono::milliseconds>(now - baselines.process_details_at);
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

  // Listening sockets are cheap to read; the fd walk that maps them to PIDs is
  // on the detail tier. The port table changes slowly, so a cached map is
  // enough for the rows rendered between detail refreshes.
  std::unordered_map<std::uint64_t, std::string> ports;
  if (details_due) {
    if (const auto sockets = linux_sources::listening_sockets(); sockets.available()) {
      ports.reserve(sockets->size());
      for (const auto& socket : *sockets) {
        ports.emplace(socket.inode, ":" + std::to_string(socket.local_port));
      }
    }
  }
  // One memory.max read per cgroup, not per process.
  std::unordered_map<std::string, std::optional<std::uint64_t>> cgroup_limits;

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
    switch (record.stat.state) {
      case 'R': ++summary.running; break;
      case 'Z': ++summary.zombie; break;
      case 'T': ++summary.stopped; break;
      default: ++summary.sleeping; break;
    }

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
    // ppid is kthreadd (2).
    sample.kernel_thread = record.stat.ppid == 2 || record.stat.pid.v <= 2;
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
      // I/O counters are one small read per process; refresh them with every
      // process scan so the DISK I/O column tracks a useful window.
      if (!detail.io_denied) {
        if (const auto io = linux_sources::process_io(record.stat.pid); io.available()) {
          if (seconds > 0.0 && io->read_bytes >= detail.read_bytes &&
              io->write_bytes >= detail.write_bytes) {
            const double bytes =
                static_cast<double>(io->read_bytes - detail.read_bytes) +
                static_cast<double>(io->write_bytes - detail.write_bytes);
            detail.io_bps = bytes / seconds;
          }
          detail.read_bytes = io->read_bytes;
          detail.write_bytes = io->write_bytes;
        } else if (io.why() == Availability::PermissionDenied) {
          detail.io_denied = true;
        }
      }
      if (details_due) {
        // The fd table walk is the expensive part: it runs on its own slower
        // tier together with the limits and cgroup reads.
        if (const auto fds = linux_sources::process_fds(record.stat.pid); fds.available()) {
          detail.fds = fds->count;
          detail.port.clear();
          for (const auto inode : fds->socket_inodes) {
            const auto port = ports.find(inode);
            if (port != ports.end()) {
              detail.port = port->second;
              break;
            }
          }
        } else {
          detail.fds.reset();
          detail.port.clear();
        }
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
          if (!detail.container.empty()) {
            auto cached = cgroup_limits.find(detail.cgroup);
            if (cached == cgroup_limits.end()) {
              std::optional<std::uint64_t> limit;
              if (const auto read = linux_sources::cgroup_memory_max(detail.cgroup);
                  read.available()) {
                limit = *read;
              }
              cached = cgroup_limits.emplace(detail.cgroup, limit).first;
            }
            if (cached->second.has_value()) detail.cgroup_mem_limit = *cached->second;
          }
        } else {
          detail.cgroup.clear();
          detail.container.clear();
          detail.cgroup_mem_limit.reset();
        }
      }
      sample.io_bps = detail.io_bps;
      sample.fds = detail.fds;
      sample.fd_limit = detail.fd_limit;
      sample.port = detail.port;
      sample.cgroup = detail.cgroup;
      sample.container = detail.container;
      if (detail.cgroup_mem_limit.has_value()) {
        sample.cgroup_mem_limit = Bytes{*detail.cgroup_mem_limit};
      }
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

  // Rank through pointers and copy only the winners: sorting two full copies
  // of every process (with its strings) was the most expensive part of the
  // scan after the /proc walk itself.
  const auto top_by = [&](auto better) {
    const std::size_t wanted = std::min(options.top_processes, summary.all.size());
    std::vector<const ProcessSample*> order;
    order.reserve(summary.all.size());
    for (const auto& sample : summary.all) order.push_back(&sample);
    std::partial_sort(order.begin(), order.begin() + static_cast<std::ptrdiff_t>(wanted),
                      order.end(), better);
    std::vector<ProcessSample> ranked;
    ranked.reserve(wanted);
    for (std::size_t i = 0; i < wanted; ++i) ranked.push_back(*order[i]);
    return ranked;
  };
  summary.top_cpu = top_by([](const ProcessSample* a, const ProcessSample* b) {
    return a->cpu_percent.value_or(-1.0) > b->cpu_percent.value_or(-1.0);
  });
  summary.top_mem = top_by([](const ProcessSample* a, const ProcessSample* b) {
    return a->rss.v > b->rss.v;
  });

  auto shared_summary = std::make_shared<const ProcessSummary>(std::move(summary));
  s.processes = Metric<std::shared_ptr<const ProcessSummary>>::ok(shared_summary, scan.source());
  s.processes_age = std::chrono::milliseconds{0};
  baselines.processes = s.processes;
  baselines.processes_at = now;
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
  s.details_age =
      baselines.process_details_at == std::chrono::steady_clock::time_point{}
          ? std::chrono::milliseconds{0}
          : std::chrono::duration_cast<std::chrono::milliseconds>(now -
                                                                  baselines.process_details_at);
  baselines.last_task_by_cpu.clear();
  for (const auto& [cpu, entry] : best_cpu_score) {
    const auto name = best_cpu_name.find(cpu);
    baselines.last_task_by_cpu[cpu] = {entry.second, name == best_cpu_name.end() ? std::string{} : name->second};
  }
  apply_last_tasks(s, baselines);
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
  sample.state = state_name(record.stat.state);
  sample.threads = record.stat.num_threads;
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
  collect_cpu(snapshot, baselines, seconds);
  collect_memory(snapshot, baselines, options, effective_page_size(options));
  collect_disks(snapshot, baselines, options, seconds);
  collect_network(snapshot, baselines, options, now, seconds);
  collect_processes(snapshot, baselines, options, now, process_due, details_due);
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
