#pragma once
// One immutable, point-in-time description of the machine.
#include <chrono>
#include <map>
#include <memory>
#include <cstdint>
#include <optional>
#include <set>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "domain/metric.hpp"
#include "sampling/arena.hpp"
#include "domain/samples.hpp"
#include "domain/records.hpp"

namespace vt {

struct SystemInfo {
  std::string hostname;
  std::optional<double> uptime_seconds;
};

// One logical CPU. The kernel index is carried explicitly: array position is
// not identity when CPUs are sparse or hotplugged.
struct CoreSample {
  int index{0};
  std::optional<double> percent;
  // The CPU-time split for this core, all percentages of the rate window.
  std::optional<double> usr_percent;
  std::optional<double> sys_percent;
  std::optional<double> iow_percent;
  std::optional<double> steal_percent;
  std::optional<double> mhz;
  std::optional<double> temp_celsius;
  // Last task observed on this core (from /proc/<pid>/stat field 39); the UI
  // labels it "last", never "running".
  std::optional<Pid> last_pid;
  std::string last_name;
  std::optional<int> package_id;
  std::optional<int> core_id;
  std::optional<int> numa_node;
  bool in_cpuset{true};
};

enum class FrequencySource : std::uint8_t { None, Sysfs, CpuInfo };

// htop adopted this mitigation after a single cpufreq read stalled for seconds
// on large EPYC hosts: probe one path, and only read every core when the probe
// answered inside the budget.
inline constexpr double kFrequencyProbeBudgetMicros = 500.0;

inline FrequencySource choose_frequency_source(bool sysfs_present, double probe_micros,
                                               bool cpuinfo_has_mhz) {
  if (sysfs_present && probe_micros <= kFrequencyProbeBudgetMicros) {
    return FrequencySource::Sysfs;
  }
  if (cpuinfo_has_mhz) return FrequencySource::CpuInfo;
  return FrequencySource::None;
}

struct CpuSample {
  std::string model;
  // Null when the platform cannot report physical topology; never a false 0.
  std::optional<int> physical_cores;
  int logical_cores{0};
  std::optional<double> total_percent;
  std::optional<double> usr_percent;
  std::optional<double> sys_percent;
  std::optional<double> iow_percent;
  std::optional<double> steal_percent;
  std::vector<CoreSample> cores;  // ascending kernel index
  std::optional<int> numa_nodes;
  bool cpuset_known{false};
  // Why frequency is absent: not exposed by the platform, or a source that
  // existed but could not be read this run. Never a zero.
  std::optional<Availability> frequency_why;
  // Absent when /proc/loadavg could not be read. A default zero here would be
  // an invented measurement, which the product rules forbid.
  std::optional<double> load1;
};

struct MemSample {
  Bytes total{};
  Bytes used{};
  Bytes available{};
  Bytes cached{};
  Bytes buffers{};
  Bytes swap_total{};
  Bytes swap_used{};
  double used_percent{0};
  // Pages paged in per second: the thrashing signal the health banner needs.
  std::optional<double> swap_in_bps;
  std::optional<Bytes> dirty;
  std::optional<Bytes> writeback;
  std::optional<Bytes> cgroup_used;
  std::optional<Bytes> cgroup_limit;
};

struct DiskSample {
  // One row per backing device: mounts that share a st_dev (btrfs / and
  // /home, bind mounts) collapse into `mounts` instead of being reported as
  // separate filesystems.
  std::string mount_point;  // primary mount for this backing device
  std::vector<std::string> mounts;
  std::string device;
  std::string fstype;
  std::uint64_t st_dev{0};
  Bytes total{};
  Bytes used{};
  Bytes available{};
  double use_percent{0};
  std::optional<double> inode_percent;
  bool read_only{false};
  // Pseudo filesystems, loop devices and the boot partitions are collected
  // but hidden by default; `:all` reveals them.
  bool hidden_default{false};
  std::optional<double> read_bps;
  std::optional<double> write_bps;
  // Completed read+write operations per second over the rate window.
  std::optional<double> iops;
  // Average service time of completed I/Os over the rate window.
  std::optional<double> latency_ms;
};

struct NetSample {
  std::string name;
  std::string state;
  std::string ipv4;
  std::string ipv6;
  std::optional<double> rx_bps;
  std::optional<double> tx_bps;
  // Ifaces lens diagnostics. Absent speed means the driver does not expose it.
  std::optional<int> speed_mbps;
  std::uint64_t rx_drop{0};
  std::uint64_t tx_drop{0};
  std::uint64_t rx_errs{0};
  std::uint64_t tx_errs{0};
  // veth/docker/bridge interfaces are real, but on a workstation they bury the
  // physical link. The cockpit hides them by default and names the count.
  bool is_virtual{false};
};

struct ProcessSample {
  // Hot sorting & rendering fields packed first for L1 cache-line locality.
  std::optional<double> cpu_percent;
  std::optional<double> io_bps;
  // Split rates for the [4] disk-I/O culprit table. Both are optional for the
  // same reason: an unreadable /proc/<pid>/io is not zero.
  std::optional<double> io_read_bps;
  std::optional<double> io_write_bps;
  Bytes rss{};
  std::uint64_t starttime{0};
  std::optional<std::uint64_t> session_io_read;
  std::optional<std::uint64_t> session_io_write;
  // cgroup v2 memory.current / memory.max, and the share of CPU periods that
  // were throttled. Each is optional: unreadable stays absent.
  std::optional<Bytes> cgroup_memory_current;
  std::optional<Bytes> cgroup_mem_limit;
  std::optional<double> cgroup_throttle_percent;
  std::optional<int> fds;
  std::optional<int> fd_limit;
  Pid pid{};
  int ppid{0};
  char state_char{'?'};
  bool kernel_thread{false};
  std::string name;
  std::string user;
  // Workload-lens and inspect data. Each field is optional: /proc/<pid>/io
  // and /proc/<pid>/fd are permission-gated, so a missing value must stay
  // missing rather than become zero.
  // Every listening socket this process owns (":3000", ascending). A process
  // can listen on several ports; collapsing them to one hid rows from the
  // ownership table.
  std::vector<std::string> ports;
  std::string cgroup;     // cgroup v2 path ("" when unreadable), shown in Inspect drawer
  std::string container;  // cgroup leaf, the human-facing name
  std::string service;    // systemd unit (*.service) when present
  std::string stop_command;
};

// One listening socket and, when readable, its owning process. The row exists
// even when ownership cannot be resolved: the kernel records the owning uid,
// so an unprivileged cockpit can still name `root (perm)` instead of dropping
// the port from the table.
struct PortSample {
  std::uint16_t port{0};
  std::uint64_t inode{0};
  Pid pid{};
  std::uint64_t starttime{0};
  std::string process;
  std::string user;
  std::string container;
  bool mapped{false};
  bool udp{false};
  // Exposure and developer context. These are resolved on the slow context
  // tier and cached with the socket owner, never guessed by the renderer.
  std::string bind_address;  // "127.0.0.1", "0.0.0.0", "::", "192.168.1.5"
  bool bind_any{false};
  bool bind_loopback{false};
  std::string app;      // executable/script name from cmdline, fallback comm
  std::string cwd;      // /proc/<pid>/cwd (already ~-shortened)
  std::string cmdline;  // full argv joined by spaces, clipped by the source
  std::string parent;   // "← npm run dev (+2)", "systemd (mysqld)", ...
  std::string service;  // systemd unit or container name/ID
  std::string stop_command;  // exact command for a managed service
  int child_count{0};   // descendants of the owner (tree-free context)
  int sockets{1};       // identical (proto, port, owner) sockets merged
  int established{0};
  int time_wait{0};
  int close_wait{0};
  bool hidden_default{false};   // Dev lens hides this unless a/all/search
  bool container_managed{false};
  bool system_service{false};
};

// One disk or partition with the counters that make it diagnostic: throughput,
// IOPS, latency and the share of the window the device was busy.
struct DeviceSample {
  std::string name;
  std::string model;
  std::string type;    // "disk" or "part"
  std::string parent;  // partition parent, "" for a whole disk
  Bytes size{};
  bool rotational{false};
  std::optional<double> read_bps;
  std::optional<double> write_bps;
  std::optional<double> iops;
  std::optional<double> latency_ms;
  std::optional<double> util_percent;
  // SMART Composite Temperature; health/verdict needs a privileged ioctl and
  // is therefore not claimed when it is unreadable.
  std::optional<double> temp_celsius;
  std::string smart;  // empty when the host does not expose health unprivileged
};

struct ProcessSummary {
  std::uint64_t total{0};
  std::uint64_t dropped{0};
  // Complete, bounded list; the cockpit filters, groups and sorts it.
  std::vector<ProcessSample> all;
};

// A section that has failed often enough to be reported as down, with the wall
// clock instant it started failing.
struct FailingSection {
  std::string name;
  Availability why{Availability::TransientFailure};
  std::chrono::system_clock::time_point since{};
};

struct ConnectionSample {
  bool udp{false};
  SocketState state{SocketState::Other};
  std::uint16_t local_port{0};
  std::string remote_ip;
  std::uint16_t remote_port{0};
  Pid pid{};
  std::uint64_t starttime{0};
  std::string process;
  std::string app;
  std::string user;
  int count{1};
};

struct TcpHealthStats {
  int established{0};
  int time_wait{0};
  int close_wait{0};
  int syn_sent{0};
  std::optional<double> retrans_per_sec;
};

struct Snapshot {
  std::chrono::steady_clock::time_point at{};
  std::chrono::system_clock::time_point wall{};
  std::chrono::milliseconds window{0};
  Metric<SystemInfo> system;
  Metric<CpuSample> cpu;
  Metric<MemSample> mem;
  Metric<std::vector<DiskSample>> disks;
  Metric<std::vector<DeviceSample>> devices;
  Metric<std::vector<NetSample>> net;
  Metric<std::shared_ptr<const ProcessSummary>> processes;
  // Per-socket ownership, refreshed on the slow detail tier.
  Metric<std::vector<PortSample>> ports;
  Metric<std::vector<ConnectionSample>> connections;
  std::optional<TcpHealthStats> tcp_health;
  std::optional<DefaultRoute> default_route;
  std::vector<std::string> dns_servers;
  std::uint64_t oom_kills_since_start{0};
  Metric<SensorSet> sensors;
  Metric<std::vector<GpuInfo>> gpus;
  Metric<std::vector<GpuProcessSample>> gpu_processes;
  Metric<EnvironmentInfo> environment;
  // Kernel pressure stall information (/proc/pressure/*). Absent on kernels
  // without CONFIG_PSI; the banner then falls back to swap and D-state rules.
  Metric<PressureReading> pressure;
  // Which sections are down (after kFailureThreshold consecutive failures) and
  // since when. Empty while everything works.
  std::vector<FailingSection> failing;
  // Age of the slower sampling tiers, so a panel can say how old its value is
  // instead of pretending it is as fresh as the tick.
  std::chrono::milliseconds processes_age{0};
  std::chrono::milliseconds sensors_age{0};
  std::chrono::milliseconds ports_age{0};
};

// Counts consecutive failures so a single transient read does not flash the UI.
inline constexpr int kFailureThreshold = 3;

// Raw counters from the previous tick. Owned by the collection worker only.
struct Baselines {
  bool valid{false};
  bool collect_connections{false};
  bool collect_gpu_processes{false};
  bool disable_gpu{false};
  bool need_live_ports{true};
  bool show_hidden_mounts{false};
  bool disk_usage_hidden{false};
  std::string cached_hostname;
  std::chrono::steady_clock::time_point at{};
  std::optional<CpuStat> cpu;
  std::optional<DiskStats> disks;
  std::optional<NetDev> net;
  std::unordered_map<std::uint64_t, std::uint64_t> process_ticks;
  std::unordered_map<std::uint64_t, std::uint64_t> process_ticks_scratch;

  // Resolved uid -> user names, so NSS is consulted once per user, not per
  // process per sample.
  std::unordered_map<std::int32_t, std::string> users;
  // Process identity (pid + start time) -> uid. A stat per process is only
  // needed for processes that are new since the previous scan.
  std::unordered_map<std::uint64_t, std::int32_t> process_uids;
  std::unordered_map<std::uint64_t, std::int32_t> process_uids_scratch;
  std::unordered_set<std::uint64_t> seen_details_scratch;
  // Per-tick transient storage for collect_processes; reset at the start of
  // every due scan and never retained across ticks. Worker thread only.
  BumpArena scratch;

  // Per-process slow data (I/O counters, fd count/limit, cgroup, socket
  // inode → port). Keyed by pid+starttime so a recycled pid cannot inherit the
  // previous process's counters. Only the collection worker touches this.
  struct ProcessDetail {
    std::uint64_t read_bytes{0};
    std::uint64_t write_bytes{0};
    std::uint64_t first_read_bytes{0};
    std::uint64_t first_write_bytes{0};
    bool io_baseline_set{false};
    std::optional<double> io_bps;
    std::optional<double> io_read_bps;
    std::optional<double> io_write_bps;
    std::optional<int> fds;
    std::optional<int> fd_limit;
    std::vector<std::string> ports;
    std::vector<std::uint64_t> socket_inodes;
    std::vector<int> drm_fds;
    std::string cgroup;
    std::string container;
    // Identity copied from the process scan so the independent port refresh
    // (1 s) can name an owner without rebuilding the whole process table.
    Pid pid{};
    std::uint64_t starttime{0};
    std::string name;
    std::string user;
    // Slow developer context. Read only for socket owners, at most every 10 s.
    std::string app;
    std::string cwd;
    std::string cmdline;
    std::string service;
    std::string stop_command;
    std::chrono::steady_clock::time_point context_at{};
    std::chrono::steady_clock::time_point fds_at{};
    std::chrono::steady_clock::time_point limits_cgroup_at{};
    std::chrono::steady_clock::time_point next_fd_refresh_at{};
    std::optional<std::uint64_t> cgroup_mem_current;
    std::optional<std::uint64_t> cgroup_mem_limit;
    std::optional<double> cgroup_throttle_percent;
    bool io_denied{false};
  };
  std::unordered_map<std::uint64_t, ProcessDetail> process_details;
  std::chrono::steady_clock::time_point process_details_at{};

  // Listening sockets joined with their owners, rebuilt with the detail tier.
  // Published on every tick so the port table stays visible between walks.
  std::optional<Metric<std::vector<PortSample>>> ports;
  std::chrono::steady_clock::time_point ports_at{};
  bool ports_built_live{false};
  std::optional<TcpHealthStats> tcp_health;
  // Listening inodes whose owner could not be resolved (root/permission or a
  // process not yet scanned). Retrying the whole /proc/<pid>/fd sweep every
  // second for those would be pure cost, so a miss is retried on a slower tier.
  std::unordered_map<std::uint64_t, std::chrono::steady_clock::time_point>
      socket_owner_misses;

  // Last task observed per CPU, refreshed with the process scan. The value is
  // the kernel's last-executed-CPU field, not a live per-core assignment.
  std::unordered_map<int, std::pair<Pid, std::string>> last_task_by_cpu;

  // Swap-in counters and the rate derived from the previous reading.
  std::optional<VmStat> vmstat;
  std::chrono::steady_clock::time_point vmstat_at{};
  std::optional<double> swap_in_bps;
  std::optional<std::uint64_t> baseline_oom_kills;
  std::optional<TcpSnmpStats> tcp_snmp;
  std::chrono::steady_clock::time_point tcp_snmp_at{};
  std::optional<double> retrans_per_sec;
  std::optional<DefaultRoute> default_route;
  std::vector<std::string> dns_servers;
  std::chrono::steady_clock::time_point net_route_at{};

  // statfs/stat results are cached: usage moves slowly, while the diskstats
  // counters still produce a fresh rate every tick.
  std::optional<std::vector<DiskSample>> disk_usage;
  std::chrono::steady_clock::time_point disk_usage_at{};
  // /sys/block identity (model, size, rotational, partitions) changes only on
  // hotplug; refresh it with the mount table, not every tick.
  std::optional<std::vector<BlockDeviceInfo>> block_devices;
  std::chrono::steady_clock::time_point block_devices_at{};

  // Slow tier caches: the last good value and when it was taken.
  std::optional<Metric<std::shared_ptr<const ProcessSummary>>> processes;
  std::optional<Metric<SensorSet>> sensors;
  std::chrono::steady_clock::time_point processes_at{};
  bool processes_primed{false};  // false until one scan has a real rate window
  std::chrono::steady_clock::time_point sensors_at{};

  // Addresses and operstate change rarely; getifaddrs and one sysfs read per
  // interface every tick is pure cost. Rates still come from fresh counters.
  struct NetIdentity {
    std::string ipv4;
    std::string ipv6;
    std::string mac;
  };
  std::map<std::string, NetIdentity> net_identity;
  std::map<std::string, std::string> net_states;
  std::map<std::string, int> net_speeds;
  std::chrono::steady_clock::time_point net_identity_at{};

  // The mount table and CPU model change rarely; re-reading them every tick is
  // pure cost. Usage and rates still come from a fresh stat/read each tick.
  std::optional<MountTable> mounts;
  std::chrono::steady_clock::time_point mounts_at{};
  std::optional<CpuInfo> cpu_info;
  std::chrono::steady_clock::time_point cpu_info_at{};
  // Topology changes only on hotplug; the cpuset can change when the process is
  // moved. Both are re-read on the slow tier and never per tick.
  std::optional<std::map<int, int>> numa;  // kernel index -> NUMA node
  std::chrono::steady_clock::time_point numa_at{};
  std::optional<std::set<int>> cpuset;     // CPUs allowed by the cgroup cpuset
  std::chrono::steady_clock::time_point cpuset_at{};
  // cpufreq is cheap on most hosts and pathologically slow on some; the source
  // is probed once, then refreshed on a 2 s tier.
  std::optional<std::map<int, double>> frequencies;  // kernel index -> MHz
  std::chrono::steady_clock::time_point freq_at{};
  std::optional<CpuPolicyInfo> cpu_policy;
  std::chrono::steady_clock::time_point cpu_policy_at{};
  FrequencySource frequency_source{FrequencySource::None};
  std::optional<Availability> frequency_why;
  bool frequency_probed{false};
  std::optional<Metric<std::vector<GpuInfo>>> gpus;
  std::chrono::steady_clock::time_point gpus_at{};
  std::optional<Metric<std::vector<GpuProcessSample>>> gpu_processes;
  std::unordered_map<std::uint64_t, std::uint64_t> drm_engine_ns;
  std::chrono::steady_clock::time_point drm_at{};
  std::optional<EnvironmentInfo> environment;
  std::chrono::steady_clock::time_point environment_at{};

  // Consecutive-failure tracking per section name.
  struct Health {
    int failures{0};
    Availability why{Availability::TransientFailure};
    std::chrono::steady_clock::time_point since{};
  };
  struct StringHash {
    using is_transparent = void;
    [[nodiscard]] std::size_t operator()(std::string_view text) const noexcept {
      return std::hash<std::string_view>{}(text);
    }
  };
  struct StringEqual {
    using is_transparent = void;
    [[nodiscard]] bool operator()(std::string_view a, std::string_view b) const noexcept {
      return a == b;
    }
  };

  struct TempHistory {
    double min_c{0.0};
    double peak_c{0.0};
    std::chrono::steady_clock::time_point peak_at{};
  };
  std::unordered_map<std::string, TempHistory, StringHash, StringEqual> temp_history;
  std::unordered_map<std::string, std::uint64_t, StringHash, StringEqual> fan_peak_rpm;

  struct RaplBaseline {
    std::uint64_t energy_uj{0};
    std::chrono::steady_clock::time_point at{};
  };
  std::unordered_map<std::string, RaplBaseline, StringHash, StringEqual> rapl_prev;
  struct CgroupCpuBaseline {
    std::uint64_t nr_periods{0};
    std::uint64_t nr_throttled{0};
  };
  std::unordered_map<std::string, CgroupCpuBaseline, StringHash, StringEqual> cgroup_cpu_prev;
  // Transparent lookup: note runs every tick and must not
  // allocate a std::string just to look up a section name.
  std::unordered_map<std::string, Health, StringHash, StringEqual> health;
  std::unordered_set<std::string, StringHash, StringEqual> unsupported_net_speeds;

  void note(std::string_view name, bool ok, std::chrono::steady_clock::time_point now,
            Availability why = Availability::TransientFailure) {
    if (ok) {
      if (const auto it = health.find(name); it != health.end()) {
        health.erase(it);
      }
      return;
    }
    auto it = health.find(name);
    if (it == health.end()) {
      it = health.emplace(std::string(name), Health{}).first;
    }
    if (it->second.failures == 0) it->second.since = now;
    it->second.why = why;
    ++it->second.failures;
  }

};

struct CollectOptions {
  // Slow tiers. 0 disables tiering for that section (every tick).
  std::chrono::milliseconds process_period{4000};
  std::chrono::milliseconds vmstat_period{2000};
  std::chrono::milliseconds disk_usage_period{2000};
  // I/O counters, fd counts and listening sockets cost a /proc/<pid>/fd walk;
  // they refresh on a slower tier than the process list itself.
  std::chrono::milliseconds process_detail_period{30000};
  // Port ownership and connection counts are cheap to read but expensive to
  // attribute. The socket list is rebuilt on this short tier from the cached
  // fd map; the fd map itself refreshes with process_detail_period (and
  // immediately for a newly seen process).
  std::chrono::milliseconds port_period{1000};
  std::chrono::milliseconds context_period{10000};
  std::chrono::milliseconds sensor_period{5000};
  std::chrono::milliseconds net_identity_period{5000};
  // Injected overrides for portability tests; 0 means ask sysconf().
  long page_size{0};
  long clock_ticks{0};
  // Sensors feed `info`; the dashboard has no sensor panel and does not pay
  // for the sysfs walk at every tick.
  bool include_sensors{true};
};

// Pure conversion from a scanned record plus the previous counter reading.
// Exposed so portability tests can inject page size and clock tick values.
ProcessSample make_process_sample(const ProcessRecord& record,
                                  std::optional<std::uint64_t> previous_ticks, double seconds,
                                  long clock_ticks, long page_size);

// Pure per-core assembly, exposed for hotplug and sparse-numbering tests.
// Cores present in `current` but not in `previous` have no rate yet (nullopt);
// cores missing from `current` disappear entirely. Topology pointers may be
// null when the platform does not expose it.
std::vector<CoreSample> build_core_samples(const CpuStat& current, const CpuStat* previous,
                                           const CpuInfo* info,
                                           const std::map<int, int>* numa,
                                           const std::set<int>* cpuset, bool cpuset_known);

Snapshot collect(const CollectOptions& options, Baselines& baselines);

}  // namespace vt
