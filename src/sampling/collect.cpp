#include "sampling/snapshot.hpp"

#include <arpa/inet.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <netpacket/packet.h>
#include <pwd.h>
#include <sys/statfs.h>
#include <sys/utsname.h>
#include <unistd.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <unordered_map>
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

void collect_memory(Snapshot& s) {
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
  s.mem = Metric<MemSample>::ok(std::move(sample), m.source());
}

void collect_disks(Snapshot& s, Baselines& baselines, double seconds) {
  constexpr auto kMountTablePeriod = std::chrono::seconds{30};
  if (!baselines.mounts ||
      std::chrono::steady_clock::now() - baselines.mounts_at >= kMountTablePeriod) {
    const auto fresh = linux_sources::mounts();
    if (fresh.available()) {
      baselines.mounts = *fresh;
      baselines.mounts_at = std::chrono::steady_clock::now();
    }
  }
  if (!baselines.mounts) {
    s.disks = Metric<std::vector<DiskSample>>::absent(Availability::TransientFailure,
                                                     SourceId{"/proc/self/mountinfo"});
    return;
  }
  const MountTable& table = *baselines.mounts;

  const auto stats = linux_sources::diskstats();
  std::map<std::string, const DiskStat*> current;
  std::map<std::string, const DiskStat*> previous;
  if (stats.available()) {
    for (const auto& d : stats->devices) current[d.name] = &d;
    if (baselines.valid && baselines.disks) {
      for (const auto& d : baselines.disks->devices) previous[d.name] = &d;
    }
  }

  std::vector<DiskSample> out;
  for (const auto& mount : table.mounts) {
    if (pseudo_fs(mount.fstype)) continue;
    if (mount.fstype.rfind("fuse.", 0) == 0) continue;
    struct statfs st {};
    if (::statfs(mount.mount_point.c_str(), &st) != 0) continue;
    if (st.f_blocks == 0) continue;  // pseudo or empty view

    DiskSample d;
    d.mount_point = mount.mount_point;
    d.device = mount.device;
    d.fstype = mount.fstype;
    d.read_only = mount.read_only;

    const auto block = static_cast<std::uint64_t>(st.f_bsize);
    const auto blocks = static_cast<std::uint64_t>(st.f_blocks);
    const auto free_blocks = static_cast<std::uint64_t>(st.f_bfree);
    const auto avail_blocks = static_cast<std::uint64_t>(st.f_bavail);
    d.total = Bytes{blocks * block};
    d.available = Bytes{avail_blocks * block};
    d.used = Bytes{(blocks - free_blocks) * block};
    if (const auto pct = Percent::of(d.used.v, d.total.v)) d.use_percent = pct->value();

    const auto name = device_basename(mount.device);
    const auto cur_it = current.find(name);
    if (cur_it != current.end()) {
      const auto prev_it = previous.find(name);
      if (prev_it != previous.end()) {
        d.read_bps = compute_rate(prev_it->second->sectors_read,
                                  cur_it->second->sectors_read, seconds)
                         .transform([](double v) { return v * 512.0; });
        d.write_bps = compute_rate(prev_it->second->sectors_written,
                                   cur_it->second->sectors_written, seconds)
                          .transform([](double v) { return v * 512.0; });
      }
    }
    out.push_back(std::move(d));
  }

  if (out.empty()) {
    s.disks = Metric<std::vector<DiskSample>>::absent(Availability::NotExposed,
                                                     SourceId{"/proc/self/mountinfo"});
  } else {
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

void collect_processes(Snapshot& s, Baselines& baselines, const CollectOptions& options,
                       std::chrono::steady_clock::time_point now, bool due) {
  if (!due) {
    if (baselines.processes) {
      s.processes = *baselines.processes;
      s.processes_age =
          std::chrono::duration_cast<std::chrono::milliseconds>(now - baselines.processes_at);
    }
    return;
  }

  const auto scan = linux_sources::processes();
  if (!scan.available()) {
    s.processes = Metric<ProcessSummary>::absent(scan.why(), scan.source());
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

  ProcessSummary summary;
  summary.dropped = scan->dropped;
  std::vector<ProcessSample> all;
  all.reserve(scan->records.size());
  std::unordered_map<std::uint64_t, std::uint64_t> ticks_now;
  ticks_now.reserve(scan->records.size());
  std::unordered_map<std::uint64_t, std::int32_t> uids_now;
  uids_now.reserve(scan->records.size());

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
    // The owner is resolved once per process identity, not once per scan.
    auto uid_it = baselines.process_uids.find(key);
    std::int32_t uid = uid_it != baselines.process_uids.end() ? uid_it->second : -1;
    if (uid_it == baselines.process_uids.end()) {
      if (const auto fresh = linux_sources::process_uid(record.stat.pid)) uid = *fresh;
    }
    uids_now.emplace(key, uid);
    if (uid >= 0) sample.user = username_of(uid, baselines.users);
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

  s.processes = Metric<ProcessSummary>::ok(std::move(summary), scan.source());
  s.processes_age = std::chrono::milliseconds{0};
  baselines.processes = s.processes;
  baselines.processes_at = now;
  // The first scan has no previous counters, so it cannot show a rate. Mark it
  // unprimed and rescan on the next tick to get a real window.
  baselines.processes_primed = seconds > 0.0;
  baselines.process_ticks = std::move(ticks_now);
  baselines.process_uids = std::move(uids_now);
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

  collect_system(snapshot);
  collect_cpu(snapshot, baselines, seconds);
  collect_memory(snapshot);
  collect_disks(snapshot, baselines, seconds);
  collect_network(snapshot, baselines, options, now, seconds);
  collect_processes(snapshot, baselines, options, now, process_due);
  if (options.include_sensors) collect_sensors(snapshot, baselines, now, sensor_due);

  constexpr auto kGpuPeriod = std::chrono::seconds{5};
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
