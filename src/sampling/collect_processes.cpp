#include "sampling/snapshot.hpp"
#include "sampling/collect_internal.hpp"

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
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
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
namespace collect_internal {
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
                                          "libpod-", "crio-"}) {
      if (segment.starts_with(prefix) && segment.find(".scope") != std::string_view::npos) {
        scope = segment;
      }
    }
    if (segment.starts_with("lxc.payload.")) scope = segment;
    // Non-systemd cgroupfs drivers (e.g., Alpine/WSL2 Docker) use /docker/<id>.
    if (scope.empty() && segment.size() >= 12) {
      const bool looks_hex = std::all_of(segment.begin(), segment.end(), [](unsigned char c) {
        return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
      });
      if (looks_hex &&
          (cgroup.find("/docker/") != std::string_view::npos ||
           cgroup.find("/containerd/") != std::string_view::npos ||
           cgroup.find("/crio/") != std::string_view::npos)) {
        scope = segment;
      }
    }
    if (slash == std::string_view::npos) break;
    pos = slash + 1;
  }
  if (scope.empty()) return {};
  std::string leaf(scope);
  const auto dot = leaf.rfind(".scope");
  if (dot != std::string::npos) leaf.resize(dot);
  for (const std::string_view prefix : {"docker-", "libpod-", "cri-containerd-", "containerd-",
                                        "crio-", "lxc.payload."}) {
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

static std::string base_name(std::string_view path) {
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

static bool is_safe_stop_token(std::string_view token) {
  if (token.empty() || token.size() > 128) return false;
  for (const char ch : token) {
    const auto c = static_cast<unsigned char>(ch);
    const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                    (c >= '0' && c <= '9') || c == ':' || c == '_' ||
                    c == '@' || c == '.' || c == '-';
    if (!ok) return false;
  }
  return true;
}

std::string stop_command_for(std::string_view cgroup, std::string_view service,
                             std::string_view container) {
  if (!container.empty()) {
    if (!is_safe_stop_token(container)) return {};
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
  if (!is_safe_stop_token(unit)) return {};
  const bool user = cgroup.find("/user.slice/") != std::string_view::npos;
  return user ? "systemctl --user stop " + unit : "sudo systemctl stop " + unit;
}
const std::string& username_of(std::int32_t uid, std::unordered_map<std::int32_t, std::string>& cache) {
  auto it = cache.find(uid);
  if (it != cache.end()) return it->second;
  std::string name;
  passwd pw{};
  passwd* result = nullptr;
  std::array<char, 1024> buffer{};
  const auto id = static_cast<uid_t>(uid);
  if (uid >= 0 && getpwuid_r(id, &pw, buffer.data(), buffer.size(), &result) == 0 &&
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
                       std::chrono::steady_clock::time_point now, bool due, bool details_due,
                       const Metric<SocketSummary>* shared_sockets) {
  (void)details_due;
  if (!due) {
    if (baselines.processes) {
      s.processes = *baselines.processes;
      s.processes_age =
          std::chrono::duration_cast<std::chrono::milliseconds>(now - baselines.processes_at);
    }
    return;
  }

  const auto scan = linux_sources::processes();
  const auto proc_now = std::chrono::steady_clock::now();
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
                             : std::chrono::duration<double>(proc_now - baselines.processes_at).count();

  // Listening sockets are shared from the single-pass scan in collect().
  // Per-tick lookups live in the scratch arena as sorted POD arrays: one
  // allocation per table instead of one hash node per entry.
  baselines.scratch.reset();
  struct PortTagEntry {
    std::uint64_t inode;
    std::uint16_t port;
  };
  PortTagEntry* port_tags = nullptr;
  std::size_t port_count = 0;
  const auto fill_port_tags = [&](const auto& sockets) {
    std::size_t n = 0;
    for (const auto& socket : sockets) {
      if (socket.listening) ++n;
    }
    port_tags = baselines.scratch.allocate_array<PortTagEntry>(n);
    std::size_t i = 0;
    for (const auto& socket : sockets) {
      if (socket.listening) port_tags[i++] = PortTagEntry{socket.inode, socket.local_port};
    }
    port_count = n;
    std::sort(port_tags, port_tags + port_count,
              [](const PortTagEntry& a, const PortTagEntry& b) { return a.inode < b.inode; });
  };
  if (shared_sockets != nullptr && shared_sockets->available()) {
    fill_port_tags((*shared_sockets)->sockets);
  } else if (shared_sockets == nullptr) {
    if (const auto listening = linux_sources::listening_sockets(); listening.available()) {
      fill_port_tags(*listening);
    }
  }
  const auto find_port = [&](std::uint64_t inode) -> const PortTagEntry* {
    const auto it =
        std::lower_bound(port_tags, port_tags + port_count, inode,
                         [](const PortTagEntry& e, std::uint64_t value) { return e.inode < value; });
    return (it != port_tags + port_count && it->inode == inode) ? it : nullptr;
  };
  bool has_unmapped_listening = false;
  if (port_count > 0 && !baselines.need_live_ports && !baselines.collect_connections) {
    std::size_t mapped_total = 0;
    for (const auto& [k, d] : baselines.process_details) {
      (void)k;
      mapped_total += d.socket_inodes.size();
    }
    std::uint64_t* mapped_inodes = baselines.scratch.allocate_array<std::uint64_t>(mapped_total);
    std::size_t mi = 0;
    for (const auto& [k, d] : baselines.process_details) {
      (void)k;
      for (const auto inode : d.socket_inodes) mapped_inodes[mi++] = inode;
    }
    std::sort(mapped_inodes, mapped_inodes + mapped_total);
    for (std::size_t i = 0; i < port_count; ++i) {
      const std::uint64_t inode = port_tags[i].inode;
      if (!std::binary_search(mapped_inodes, mapped_inodes + mapped_total, inode) &&
          !baselines.socket_owner_misses.contains(inode)) {
        has_unmapped_listening = true;
        break;
      }
    }
  }
  // One cgroup read per path, not per process. A process can own several
  // sockets; ownership is joined after the scan.
  struct CgroupInfo {
    std::optional<std::uint64_t> current;
    std::optional<std::uint64_t> limit;
    std::optional<double> throttle_percent;
  };
  struct CgroupEntry {
    std::string_view key;
    CgroupInfo info;
  };
  struct CgroupCache {
    BumpArena& arena;
    CgroupEntry* entries{nullptr};
    std::size_t count{0};
    std::size_t capacity{0};
    const CgroupInfo* find(std::string_view key) const {
      for (std::size_t i = 0; i < count; ++i) {
        if (entries[i].key == key) return &entries[i].info;
      }
      return nullptr;
    }
    void add(std::string_view key, const CgroupInfo& info) {
      if (count == capacity) {
        const std::size_t next = capacity == 0 ? 16 : capacity * 2;
        CgroupEntry* grown = arena.allocate_array<CgroupEntry>(next);
        for (std::size_t i = 0; i < count; ++i) grown[i] = entries[i];
        entries = grown;
        capacity = next;
      }
      entries[count++] = CgroupEntry{key, info};
    }
  };
  CgroupCache cgroup_cache{baselines.scratch};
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
  auto& seen_details = baselines.seen_details_scratch;
  seen_details.clear();
  seen_details.reserve(scan->records.size());
  struct BestCpuTask {
    bool set{false};
    double score{0.0};
    Pid pid{};
    std::string_view name;
  };
  std::vector<BestCpuTask> best_cpu(32);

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
    if (uid_it == baselines.process_uids.end() || uid < 0) {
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
      if (detail.name != sample.name) detail.name = sample.name;
      if (detail.user != sample.user) detail.user = sample.user;
      // I/O counters are one small read per process; refresh them with every
      // process scan so the DISK I/O column and culprit table share a window.
      if (!detail.io_denied) {
        if (const auto io = linux_sources::process_io(record.stat.pid); io.available()) {
          if (detail.io_baseline_set && seconds > 0.0 && io->read_bytes >= detail.read_bytes) {
            detail.io_read_bps =
                static_cast<double>(io->read_bytes - detail.read_bytes) / seconds;
          } else {
            detail.io_read_bps.reset();
          }
          if (detail.io_baseline_set && seconds > 0.0 && io->write_bytes >= detail.write_bytes) {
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
          if (!detail.io_baseline_set) {
            detail.first_read_bytes = io->read_bytes;
            detail.first_write_bytes = io->write_bytes;
            detail.io_baseline_set = true;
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
      // The fd walk is staggered across process scans after initial discovery so
      // 150+ PIDs never burst in a single 30 s tick; newly spawned PIDs scan
      // immediately.
      const bool first_detail = detail.fds_at == std::chrono::steady_clock::time_point{};
      const bool fd_due =
          first_detail ||
          (options.process_detail_period > std::chrono::milliseconds{0} &&
           (detail.next_fd_refresh_at == std::chrono::steady_clock::time_point{} ||
            now >= detail.next_fd_refresh_at)) ||
          options.process_detail_period <= std::chrono::milliseconds{0};
      if (fd_due) {
        const bool collect_sockets =
            first_detail || baselines.need_live_ports || baselines.collect_connections ||
            !detail.ports.empty() || has_unmapped_listening;
        if (const auto fds = linux_sources::process_fds(
                record.stat.pid, baselines.collect_gpu_processes, collect_sockets);
            fds.available()) {
          detail.fds = fds->count;
          if (baselines.collect_gpu_processes) detail.drm_fds = fds->drm_fds;
          if (collect_sockets) {
            detail.ports.clear();
            detail.socket_inodes.clear();
            for (const auto inode : fds->socket_inodes) {
              const PortTagEntry* port = find_port(inode);
              if (port == nullptr) continue;
              const std::string tag = ":" + std::to_string(port->port);
              if (std::find(detail.ports.begin(), detail.ports.end(), tag) ==
                  detail.ports.end()) {
                detail.ports.push_back(tag);
              }
              detail.socket_inodes.push_back(inode);
            }
            std::sort(detail.ports.begin(), detail.ports.end(),
                      [](std::string_view a, std::string_view b) {
                        const auto pa = parse_port_tag(a);
                        const auto pb = parse_port_tag(b);
                        return pa != pb ? pa < pb : a < b;
                      });
          }
        } else {
          detail.fds.reset();
          detail.drm_fds.clear();
          detail.ports.clear();
          detail.socket_inodes.clear();
        }
        detail.fds_at = now;
        const auto stagger =
            first_detail
                ? std::chrono::milliseconds{static_cast<std::int64_t>(std::max(0, record.stat.pid.v) % 7) * 4000}
                : std::chrono::milliseconds{0};
        detail.next_fd_refresh_at = now + options.process_detail_period + stagger;

        const bool limits_cgroup_due =
            detail.limits_cgroup_at == std::chrono::steady_clock::time_point{} ||
            now - detail.limits_cgroup_at >= std::chrono::seconds{120};
        if (limits_cgroup_due) {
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
          } else {
            detail.cgroup.clear();
            detail.container.clear();
            detail.service.clear();
            detail.stop_command.clear();
          }
          detail.limits_cgroup_at = now;
        }
        if (!detail.container.empty() && !detail.cgroup.empty()) {
          const CgroupInfo* cached = cgroup_cache.find(detail.cgroup);
          if (cached == nullptr) {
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
            cgroup_cache.add(detail.cgroup, info);
            cached = cgroup_cache.find(detail.cgroup);
          }
          detail.cgroup_mem_current = cached->current;
          detail.cgroup_mem_limit = cached->limit;
          detail.cgroup_throttle_percent = cached->throttle_percent;
        } else {
          // A process that left a container scope must not keep its old
          // memory limit or throttle badge.
          detail.cgroup_mem_current.reset();
          detail.cgroup_mem_limit.reset();
          detail.cgroup_throttle_percent.reset();
        }
        ports_dirty = true;
      }
      // Refresh per-container cgroup memory & windowed CPU throttle on every
      // process scan (1 read per active container cgroup, avoiding 28s FD lag).
      if (!detail.container.empty() && !detail.cgroup.empty()) {
        const CgroupInfo* cached = cgroup_cache.find(detail.cgroup);
        if (cached == nullptr) {
          CgroupInfo info;
          if (const auto read = linux_sources::cgroup_memory_max(detail.cgroup);
              read.available()) {
            info.limit = *read;
          }
          if (const auto read = linux_sources::cgroup_memory_current(detail.cgroup);
              read.available()) {
            info.current = *read;
          }
          if (const auto stat = linux_sources::cgroup_cpu_stat(detail.cgroup); stat.available()) {
            const auto prev = baselines.cgroup_cpu_prev.find(detail.cgroup);
            if (prev != baselines.cgroup_cpu_prev.end() &&
                stat->nr_periods > prev->second.nr_periods &&
                stat->nr_throttled >= prev->second.nr_throttled) {
              const double d_periods =
                  static_cast<double>(stat->nr_periods - prev->second.nr_periods);
              const double d_throttled =
                  static_cast<double>(stat->nr_throttled - prev->second.nr_throttled);
              info.throttle_percent = std::clamp(100.0 * d_throttled / d_periods, 0.0, 100.0);
            } else if (prev == baselines.cgroup_cpu_prev.end()) {
              info.throttle_percent = std::clamp(
                  100.0 * static_cast<double>(stat->nr_throttled) /
                      static_cast<double>(stat->nr_periods),
                  0.0, 100.0);
            }
            baselines.cgroup_cpu_prev[detail.cgroup] =
                Baselines::CgroupCpuBaseline{stat->nr_periods, stat->nr_throttled};
          }
          cgroup_cache.add(detail.cgroup, info);
          cached = cgroup_cache.find(detail.cgroup);
        }
        detail.cgroup_mem_current = cached->current;
        detail.cgroup_mem_limit = cached->limit;
        detail.cgroup_throttle_percent = cached->throttle_percent;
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
      if (detail.io_baseline_set && detail.read_bytes >= detail.first_read_bytes &&
          detail.write_bytes >= detail.first_write_bytes) {
        sample.session_io_read = detail.read_bytes - detail.first_read_bytes;
        sample.session_io_write = detail.write_bytes - detail.first_write_bytes;
      }
      sample.fds = detail.fds;
      sample.fd_limit = detail.fd_limit;
      sample.ports = detail.ports;
      sample.cgroup = detail.cgroup;
      sample.container = detail.container;
      sample.service = detail.service;
      sample.stop_command = detail.stop_command;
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
      const auto cpu_idx = static_cast<std::size_t>(record.stat.processor);
      if (cpu_idx < 4096) {
        if (cpu_idx >= best_cpu.size()) best_cpu.resize(cpu_idx + 1);
        const double score = sample.cpu_percent.value_or(0.0);
        if (!best_cpu[cpu_idx].set || score > best_cpu[cpu_idx].score) {
          best_cpu[cpu_idx] = BestCpuTask{true, score, record.stat.pid, record.stat.comm};
        }
      }
    }

    all.push_back(std::move(sample));
  }

  summary.all = std::move(all);

  auto shared_summary = std::make_shared<const ProcessSummary>(std::move(summary));
  s.processes = Metric<std::shared_ptr<const ProcessSummary>>::ok(shared_summary, scan.source());
  s.processes_age = std::chrono::milliseconds{0};
  baselines.processes = s.processes;
  baselines.processes_at = proc_now;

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
  for (std::size_t cpu = 0; cpu < best_cpu.size(); ++cpu) {
    if (!best_cpu[cpu].set) continue;
    baselines.last_task_by_cpu[static_cast<int>(cpu)] = {
        best_cpu[cpu].pid, std::string(best_cpu[cpu].name)};
  }
  apply_last_tasks(s, baselines);
}
}  // namespace collect_internal

using namespace collect_internal;

std::vector<CoreSample> build_core_samples(const CpuStat& current, const CpuStat* previous,
                                           const CpuInfo* info,
                                           const std::map<int, int>* numa,
                                           const std::set<int>* cpuset, bool cpuset_known) {
  std::vector<CoreSample> out;
  out.reserve(current.cores.size());
  // /proc/stat and /proc/cpuinfo are both ascending; walk both once with zero
  // heap allocations instead of building a per-tick std::map.
  std::size_t prev_index = 0;
  std::size_t info_index = 0;
  for (const auto& core : current.cores) {
    CoreSample sample;
    sample.index = core.index;
    if (previous != nullptr) {
      const auto& prev_cores = previous->cores;
      while (prev_index < prev_cores.size() && prev_cores[prev_index].index < core.index) {
        ++prev_index;
      }
      const CpuTimes* prev_times = nullptr;
      if (prev_index < prev_cores.size() && prev_cores[prev_index].index == core.index) {
        prev_times = &prev_cores[prev_index].times;
      } else {
        for (const auto& candidate : prev_cores) {
          if (candidate.index == core.index) {
            prev_times = &candidate.times;
            break;
          }
        }
      }
      if (prev_times != nullptr) {
        sample.percent = cpu_percent_between(*prev_times, core.times);
        const CpuSplit split = cpu_split_between(*prev_times, core.times);
        sample.usr_percent = split.usr;
        sample.sys_percent = split.sys;
        sample.iow_percent = split.iow;
      }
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

}  // namespace vt
