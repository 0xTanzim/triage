#include "sampling/snapshot.hpp"
#include "sampling/collect_internal.hpp"

#include <arpa/inet.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <netpacket/packet.h>
#include <pwd.h>
#include <sys/stat.h>
#include <sys/statfs.h>
#include <sys/sysmacros.h>
#include <sys/utsname.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <format>
#include <limits>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>
#include "compat/features.hpp"
#if TRIAGE_HAS_FLAT_MAP
#include <flat_map>
#include <flat_set>
#endif

#include "parsers/tokenize.hpp"
#include "platform/fd.hpp"
#include "platform/linux/sources.hpp"
#include "sampling/rates.hpp"

namespace vt {
using namespace collect_internal;
namespace {

bool virtual_iface(std::string_view name) {
  static constexpr std::array<std::string_view, 22> kPrefixes{
      "veth",   "docker", "br-",       "virbr",   "tun",    "tap",
      "wg",     "dummy",  "vmnet",     "cni",     "cali",   "flannel",
      "cilium", "podman", "tailscale", "lxc",     "kube-",  "tunl",
      "vxlan",  "genev",  "erspan",    "nodelocal"};
  for (const auto prefix : kPrefixes) {
    if (name.starts_with(prefix)) return true;
  }
  return false;
}
bool pseudo_fs(std::string_view type) {
  static constexpr std::array<std::string_view, 24> kPseudo{
      "proc",       "sysfs",    "devtmpfs",    "devpts",     "tmpfs",       "cgroup",
      "cgroup2",    "securityfs", "debugfs",   "tracefs",    "pstore",      "bpf",
      "configfs",   "mqueue",   "hugetlbfs",   "fusectl",    "autofs",      "ramfs",
      "efivarfs",   "binfmt_misc", "rpc_pipefs", "selinuxfs", "nsfs",       "overlay"};
  for (const auto t : kPseudo) {
    if (type == t) return true;
  }
  return false;
}
bool probe_remote_statfs(const std::string& path, struct statfs& out_st,
                         struct stat& out_meta) {
  struct ProbeState {
    std::mutex mutex;
    std::condition_variable cv;
    bool done{false};
    bool ok{false};
    struct statfs st {};
    struct stat meta {};
  };
  static std::atomic<bool> busy{false};
  if (busy.exchange(true, std::memory_order_acq_rel)) return false;
  auto state = std::make_shared<ProbeState>();
  std::jthread([state, path]() {
    struct statfs st {};
    struct stat meta {};
    const bool ok = (::statfs(path.c_str(), &st) == 0) && (::stat(path.c_str(), &meta) == 0);
    {
      const std::lock_guard lock(state->mutex);
      state->st = st;
      state->meta = meta;
      state->ok = ok;
      state->done = true;
    }
    busy.store(false, std::memory_order_release);
    state->cv.notify_one();
  }).detach();
  std::unique_lock lock(state->mutex);
  if (!state->cv.wait_for(lock, std::chrono::milliseconds{150},
                          [&] { return state->done; }) ||
      !state->ok) {
    return false;
  }
  out_st = state->st;
  out_meta = state->meta;
  return true;
}

std::vector<DiskSample> build_disk_usage(const MountTable& table, bool show_hidden_mounts) {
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
    std::optional<double> inode_percent;
  };
  std::vector<MountStat> mounts;
  mounts.reserve(table.mounts.size());
  for (const auto& mount : table.mounts) {
    const bool remote = is_remote_fs(mount.fstype);
    const bool pseudo = pseudo_fs(mount.fstype) || mount.fstype.rfind("fuse.", 0) == 0 ||
                        mount.device.starts_with("/dev/loop");
    const bool hidden_default = pseudo || remote || mount.mount_point.starts_with("/boot");
    if ((pseudo || remote) && !show_hidden_mounts) continue;
    struct statfs st {};
    struct stat meta {};
    if (remote) {
      if (!probe_remote_statfs(mount.mount_point, st, meta)) continue;
    } else {
      if (::statfs(mount.mount_point.c_str(), &st) != 0) continue;
      if (::stat(mount.mount_point.c_str(), &meta) != 0) continue;
    }
    if (st.f_blocks == 0) continue;  // pseudo or empty view
    MountStat entry;
    entry.mount = mount.mount_point;
    entry.device = mount.device;
    entry.fstype = mount.fstype;
    entry.read_only = mount.read_only;
    entry.hidden_default = hidden_default;
    entry.st_dev = static_cast<std::uint64_t>(meta.st_dev);
    entry.block = static_cast<std::uint64_t>(st.f_bsize);
    entry.blocks = static_cast<std::uint64_t>(st.f_blocks);
    entry.free_blocks = static_cast<std::uint64_t>(st.f_bfree);
    entry.avail_blocks = static_cast<std::uint64_t>(st.f_bavail);
    if (st.f_files > 0 && st.f_files >= st.f_ffree) {
      entry.inode_percent =
          100.0 * static_cast<double>(st.f_files - st.f_ffree) / static_cast<double>(st.f_files);
    }
    mounts.push_back(std::move(entry));
  }

  std::vector<DiskSample> out;
  out.reserve(mounts.size());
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
      const std::uint64_t used_blocks =
          mount.blocks >= mount.free_blocks ? mount.blocks - mount.free_blocks : 0;
      d.used = Bytes{used_blocks * mount.block};
      d.inode_percent = mount.inode_percent;
      if (const auto pct = Percent::of(d.used.v, d.total.v)) d.use_percent = pct->value();
      d.mounts.push_back(mount.mount);
      group_of.emplace(std::move(key), out.size());
      out.push_back(std::move(d));
    } else {
      auto& d = out[found->second];
      d.mounts.push_back(mount.mount);
      if (!mount.hidden_default) d.hidden_default = false;
      if (mount.mount == "/" ||
          (d.mount_point != "/" && mount.mount.size() < d.mount_point.size())) {
        d.mount_point = mount.mount;
      }
    }
  }
  return out;
}
}  // namespace

namespace collect_internal {
bool is_remote_fs(std::string_view type) noexcept {
  static constexpr std::array<std::string_view, 15> kRemote{
      "nfs",   "nfs4",  "cifs",   "smb3",   "smbfs",
      "sshfs", "9p",    "ceph",   "glusterfs", "lustre",
      "afs",   "ncpfs", "davfs",  "fuse.sshfs", "fuse.rclone"};
  for (const auto candidate : kRemote) {
    if (type == candidate) return true;
  }
  return false;
}

std::optional<double> cpu_percent_between(const CpuTimes& prev, const CpuTimes& cur) {
  if (cur.total() < prev.total() || cur.idle_total() < prev.idle_total()) return std::nullopt;
  const auto delta_total = cur.total() - prev.total();
  if (delta_total == 0) return std::nullopt;
  const auto delta_idle = cur.idle_total() - prev.idle_total();
  return 100.0 * static_cast<double>(delta_total - delta_idle) /
         static_cast<double>(delta_total);
}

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
  out.steal = 100.0 * static_cast<double>(delta(prev.steal, cur.steal)) / total;
  return out;
}

std::string device_basename(std::string_view device) {
  const auto slash = device.rfind('/');
  return std::string(slash == std::string_view::npos ? device : device.substr(slash + 1));
}
void collect_system(Snapshot& s, Baselines& baselines) {
  SystemInfo info;
  if (baselines.cached_hostname.empty()) {
    std::array<char, 256> host{};
    if (::gethostname(host.data(), host.size()) == 0) baselines.cached_hostname = host.data();
  }
  info.hostname = baselines.cached_hostname;

  const auto up = linux_sources::uptime_seconds();
  if (up.available()) info.uptime_seconds = *up;
  s.system = Metric<SystemInfo>::ok(std::move(info), SourceId{"system"});
}

void collect_cpu(Snapshot& s, Baselines& baselines) {
  const auto stat = linux_sources::cpu_stat();
  if (!stat.available()) {
    s.cpu = Metric<CpuSample>::absent(stat.why(), stat.source());
    baselines.cpu.reset();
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
    sample.steal_percent = split.steal;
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
#if TRIAGE_HAS_FLAT_MAP
  std::flat_set<int> nodes;
#else
  std::set<int> nodes;
#endif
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
  for (auto& core : sample.cores) {
    const auto it = baselines.last_task_by_cpu.find(core.index);
    if (it == baselines.last_task_by_cpu.end()) continue;
    core.last_pid = it->second.first;
    core.last_name = it->second.second;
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
  sample.dirty = Bytes{m->dirty};
  sample.writeback = Bytes{m->writeback};
  if (const auto pct = Percent::of(sample.used.v, sample.total.v)) {
    sample.used_percent = pct->value();
  }
  // /proc/vmstat is a large file; the swap-in rate is computed over its own
  // window and reused on the ticks between reads.
  const auto tier_period = [](std::chrono::milliseconds p) {
    return p >= std::chrono::seconds{2} ? (p - std::chrono::milliseconds{250}) : p;
  };
  const auto now = std::chrono::steady_clock::now();
  const bool due = !baselines.vmstat || options.vmstat_period <= std::chrono::milliseconds{0} ||
                   now - baselines.vmstat_at >= tier_period(options.vmstat_period);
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
      if (!baselines.baseline_oom_kills.has_value()) {
        baselines.baseline_oom_kills = vs->oom_kill;
      }
      baselines.vmstat = *vs;
      baselines.vmstat_at = now;
    } else {
      baselines.vmstat.reset();
      baselines.vmstat_at = {};
      baselines.swap_in_bps.reset();
    }
  }
  if (baselines.vmstat && baselines.baseline_oom_kills &&
      baselines.vmstat->oom_kill >= *baselines.baseline_oom_kills) {
    s.oom_kills_since_start = baselines.vmstat->oom_kill - *baselines.baseline_oom_kills;
  }
  sample.swap_in_bps = baselines.swap_in_bps;
  if (s.environment.available() && s.environment->container &&
      s.environment->cgroup_memory_limit.has_value() &&
      *s.environment->cgroup_memory_limit < sample.total.v) {
    sample.cgroup_limit = Bytes{*s.environment->cgroup_memory_limit};
    if (const auto cg_cur = linux_sources::cgroup_memory_current("/"); cg_cur.available()) {
      sample.cgroup_used = Bytes{*cg_cur};
    }
  }
  s.mem = Metric<MemSample>::ok(sample, m.source());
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
  const auto tier_period = [](std::chrono::milliseconds p) {
    return p >= std::chrono::seconds{2} ? (p - std::chrono::milliseconds{250}) : p;
  };
  const bool usage_due =
      !baselines.disk_usage || baselines.disk_usage_hidden != baselines.show_hidden_mounts ||
      options.disk_usage_period <= std::chrono::milliseconds{0} ||
      now - baselines.disk_usage_at >= tier_period(options.disk_usage_period);
  if (usage_due) {
    baselines.disk_usage = build_disk_usage(*baselines.mounts, baselines.show_hidden_mounts);
    baselines.disk_usage_hidden = baselines.show_hidden_mounts;
    baselines.disk_usage_at = now;
  }

  const auto stats = linux_sources::diskstats();
  const auto find_disk_stat = [](const DiskStats& ds, std::string_view name) -> const DiskStat* {
    for (const auto& entry : ds.devices) {
      if (entry.name == name) return &entry;
    }
    return nullptr;
  };
  const auto has_disk_stat = [&](std::string_view name) -> bool {
    return stats.available() && find_disk_stat(*stats, name) != nullptr;
  };

  if (!baselines.disk_usage || baselines.disk_usage->empty()) {
    s.disks = Metric<std::vector<DiskSample>>::absent(Availability::NotExposed,
                                                     SourceId{"/proc/self/mountinfo"});
  } else {
    std::vector<DiskSample> out = *baselines.disk_usage;
    for (auto& d : out) {
      std::string name = device_basename(d.device);
      // LVM mounts name the mapper node (/dev/mapper/vg-root) while
      // /proc/diskstats uses dm-0. The block-device cache carries the dm name.
      if (!has_disk_stat(name) && baselines.block_devices) {
        for (const auto& info : *baselines.block_devices) {
          if (info.model == name) {
            name = info.name;
            break;
          }
        }
      }
      // Fallback for /dev/disk/by-uuid/* or encrypted mapper mounts: resolve via st_dev.
      if (!has_disk_stat(name) && d.st_dev != 0) {
        const auto dev = static_cast<dev_t>(d.st_dev);
        const std::string uevent_path =
            std::format("/sys/dev/block/{}:{}/uevent", major(dev), minor(dev));
        std::string uevent;
        if (platform::read_cached_into(uevent_path, uevent, kMaxSourceBytes,
                                       SourceId{"/sys/dev/block/uevent"})
                .has_value()) {
          for (const auto line : split_lines(uevent)) {
            if (line.starts_with("DEVNAME=")) {
              name = std::string(trim(line.substr(8)));
              break;
            }
          }
        }
      }
      const DiskStat* cur = stats.available() ? find_disk_stat(*stats, name) : nullptr;
      if (cur == nullptr) continue;
      const DiskStat* prev =
          (baselines.valid && baselines.disks) ? find_disk_stat(*baselines.disks, name) : nullptr;
      if (prev == nullptr) continue;
      d.read_bps = compute_rate(prev->sectors_read, cur->sectors_read, seconds)
                       .transform([](double v) { return v * 512.0; });
      d.write_bps = compute_rate(prev->sectors_written, cur->sectors_written, seconds)
                        .transform([](double v) { return v * 512.0; });
      const auto cur_ios = cur->reads_completed + cur->writes_completed;
      const auto prev_ios = prev->reads_completed + prev->writes_completed;
      d.iops = compute_rate(prev_ios, cur_ios, seconds);
      if (cur->io_ms >= prev->io_ms && cur_ios > prev_ios) {
        d.latency_ms = static_cast<double>(cur->io_ms - prev->io_ms) /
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
      const DiskStat* cur = stats.available() ? find_disk_stat(*stats, info.name) : nullptr;
      const DiskStat* prev =
          (baselines.valid && baselines.disks) ? find_disk_stat(*baselines.disks, info.name)
                                               : nullptr;
      if (cur != nullptr && prev != nullptr) {
        d.read_bps = compute_rate(prev->sectors_read, cur->sectors_read, seconds)
                         .transform([](double v) { return v * 512.0; });
        d.write_bps = compute_rate(prev->sectors_written, cur->sectors_written, seconds)
                          .transform([](double v) { return v * 512.0; });
        const auto cur_ios = cur->reads_completed + cur->writes_completed;
        const auto prev_ios = prev->reads_completed + prev->writes_completed;
        d.iops = compute_rate(prev_ios, cur_ios, seconds);
        if (cur->io_ms >= prev->io_ms && cur_ios > prev_ios) {
          d.latency_ms = static_cast<double>(cur->io_ms - prev->io_ms) /
                         static_cast<double>(cur_ios - prev_ios);
        }
        if (seconds > 0.0 && cur->io_ms >= prev->io_ms) {
          const double busy_ms = static_cast<double>(cur->io_ms - prev->io_ms);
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
    baselines.net.reset();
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
    struct IfaddrsDeleter {
      void operator()(ifaddrs* p) const noexcept {
        if (p != nullptr) ::freeifaddrs(p);
      }
    };
    std::unique_ptr<ifaddrs, IfaddrsDeleter> list;
    if (::getifaddrs(std::out_ptr(list)) == 0) {
      for (ifaddrs* it = list.get(); it != nullptr; it = it->ifa_next) {
        if (it->ifa_addr == nullptr) continue;
        auto& entry = baselines.net_identity[it->ifa_name];
        if (it->ifa_addr->sa_family == AF_INET) {
          std::array<char, INET_ADDRSTRLEN> buf{};
          sockaddr_in addr{};
          std::memcpy(&addr, it->ifa_addr, sizeof addr);
          if (::inet_ntop(AF_INET, &addr.sin_addr, buf.data(), buf.size()) != nullptr) {
            entry.ipv4 = buf.data();
          }
        } else if (it->ifa_addr->sa_family == AF_INET6) {
          std::array<char, INET6_ADDRSTRLEN> buf{};
          sockaddr_in6 addr{};
          std::memcpy(&addr, it->ifa_addr, sizeof addr);
          if (::inet_ntop(AF_INET6, &addr.sin6_addr, buf.data(), buf.size()) != nullptr) {
            entry.ipv6 = buf.data();
          }
        } else if (it->ifa_addr->sa_family == AF_PACKET) {
          sockaddr_ll addr{};
          std::memcpy(&addr, it->ifa_addr, sizeof addr);
          if (addr.sll_halen == 6) {
            entry.mac = std::format("{:02x}:{:02x}:{:02x}:{:02x}:{:02x}:{:02x}",
                                    addr.sll_addr[0], addr.sll_addr[1], addr.sll_addr[2],
                                    addr.sll_addr[3], addr.sll_addr[4], addr.sll_addr[5]);
          }
        }
      }
    }
    baselines.net_states.clear();
    baselines.net_speeds.clear();
    std::string operstate_buf;
    for (const auto& iface : net->ifaces) {
      const bool is_virtual = virtual_iface(iface.name) || iface.name == "lo";
      if (is_virtual && !baselines.collect_connections && !baselines.show_hidden_mounts) {
        continue;
      }
      const std::string op_path = "/sys/class/net/" + iface.name + "/operstate";
      if (platform::read_cached_into(op_path, operstate_buf, kMaxSourceBytes,
                                     SourceId{"/sys/class/net/<if>/operstate"})
              .has_value()) {
        baselines.net_states[iface.name] = std::string(trim(operstate_buf));
      }
      if (!is_virtual && !baselines.unsupported_net_speeds.contains(iface.name)) {
        if (const auto speed = linux_sources::net_speed_mbps(iface.name); speed.available()) {
          baselines.net_speeds[iface.name] = *speed;
        } else if (speed.why() == Availability::NotExposed) {
          baselines.unsupported_net_speeds.insert(iface.name);
        }
      }
    }
    baselines.net_identity_at = now;
  }

  const auto find_prev_iface = [&](std::size_t idx, std::string_view name) -> const NetIfaceStat* {
    if (!baselines.valid || !baselines.net) return nullptr;
    const auto& ifaces = baselines.net->ifaces;
    if (idx < ifaces.size() && ifaces[idx].name == name) return &ifaces[idx];
    for (const auto& entry : ifaces) {
      if (entry.name == name) return &entry;
    }
    return nullptr;
  };

  std::vector<NetSample> out;
  out.reserve(net->ifaces.size());
  for (std::size_t idx = 0; idx < net->ifaces.size(); ++idx) {
    const auto& iface = net->ifaces[idx];
    NetSample sample;
    sample.name = iface.name;
    const bool is_default_uplink =
        baselines.default_route.has_value() && baselines.default_route->iface == iface.name;
    sample.is_virtual = virtual_iface(iface.name) && !is_default_uplink;
    if (const auto it = baselines.net_identity.find(iface.name);
        it != baselines.net_identity.end()) {
      sample.ipv4 = it->second.ipv4;
      sample.ipv6 = it->second.ipv6;
    }
    if (const auto it = baselines.net_states.find(iface.name); it != baselines.net_states.end()) {
      sample.state = it->second;
    }
    if (const NetIfaceStat* prev = find_prev_iface(idx, iface.name)) {
      sample.rx_bps = compute_rate(prev->rx_bytes, iface.rx_bytes, seconds);
      sample.tx_bps = compute_rate(prev->tx_bytes, iface.tx_bytes, seconds);
    }
    sample.rx_drop = iface.rx_drop;
    sample.tx_drop = iface.tx_drop;
    sample.rx_errs = iface.rx_errs;
    sample.tx_errs = iface.tx_errs;
    if (const auto it = baselines.net_speeds.find(iface.name); it != baselines.net_speeds.end()) {
      sample.speed_mbps = it->second;
    }
    out.push_back(std::move(sample));
  }
  s.net = Metric<std::vector<NetSample>>::ok(std::move(out), net.source());
  baselines.net = *net;

  // TCP retransmissions (2 s tier) and default route/DNS (15 s tier).
  const auto now_net = std::chrono::steady_clock::now();
  if (!baselines.tcp_snmp || now_net - baselines.tcp_snmp_at >= std::chrono::seconds{2}) {
    const auto snmp = linux_sources::tcp_snmp();
    const auto snmp_now = std::chrono::steady_clock::now();
    if (snmp.available()) {
      const double elapsed = baselines.tcp_snmp_at == std::chrono::steady_clock::time_point{}
                                 ? 0.0
                                 : std::chrono::duration<double>(snmp_now - baselines.tcp_snmp_at).count();
      if (baselines.tcp_snmp && elapsed > 0.0 &&
          snmp->retrans_segs >= baselines.tcp_snmp->retrans_segs) {
        baselines.retrans_per_sec =
            static_cast<double>(snmp->retrans_segs - baselines.tcp_snmp->retrans_segs) / elapsed;
      }
      baselines.tcp_snmp = *snmp;
      baselines.tcp_snmp_at = snmp_now;
    }
  }
  if (baselines.retrans_per_sec.has_value()) {
    TcpHealthStats th = s.tcp_health.value_or(TcpHealthStats{});
    th.retrans_per_sec = baselines.retrans_per_sec;
    s.tcp_health = th;
  }
  if (!baselines.default_route || now_net - baselines.net_route_at >= std::chrono::seconds{15}) {
    if (const auto rt = linux_sources::default_route(); rt.available()) {
      baselines.default_route = *rt;
    }
    if (const auto dns = linux_sources::resolv_conf(); dns.available()) {
      baselines.dns_servers = *dns;
    }
    baselines.net_route_at = now_net;
  }
  s.default_route = baselines.default_route;
  s.dns_servers = baselines.dns_servers;
}
}  // namespace collect_internal
}  // namespace vt
