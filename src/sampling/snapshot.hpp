#pragma once

#include <chrono>
#include <limits>
#include <map>
#include <memory>
#include <cstdint>
#include <optional>
#include <set>
#include <stop_token>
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

struct CoreSample {
  int index{0};
  std::optional<double> percent;

  std::optional<double> usr_percent;
  std::optional<double> sys_percent;
  std::optional<double> iow_percent;
  std::optional<double> steal_percent;
  std::optional<double> mhz;
  std::optional<double> temp_celsius;

  std::optional<Pid> last_pid;
  std::string last_name;
  std::optional<int> package_id;
  std::optional<int> core_id;
  std::optional<int> numa_node;
  bool in_cpuset{true};
};

enum class FrequencySource : std::uint8_t { None, Sysfs, CpuInfo };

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

  std::optional<int> physical_cores;
  int logical_cores{0};
  std::optional<double> total_percent;
  std::optional<double> usr_percent;
  std::optional<double> sys_percent;
  std::optional<double> iow_percent;
  std::optional<double> steal_percent;
  std::vector<CoreSample> cores;
  std::optional<int> numa_nodes;
  bool cpuset_known{false};

  std::optional<Availability> frequency_why;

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

  std::optional<double> swap_in_bps;
  std::optional<Bytes> dirty;
  std::optional<Bytes> writeback;
  std::optional<Bytes> cgroup_used;
  std::optional<Bytes> cgroup_limit;
};

struct DiskSample {

  std::string mount_point;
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

  bool hidden_default{false};
  std::optional<double> read_bps;
  std::optional<double> write_bps;

  std::optional<double> iops;

  std::optional<double> latency_ms;
};

struct NetSample {
  std::string name;
  std::string state;
  std::string ipv4;
  std::string ipv6;
  std::optional<double> rx_bps;
  std::optional<double> tx_bps;

  std::optional<int> speed_mbps;
  std::uint64_t rx_drop{0};
  std::uint64_t tx_drop{0};
  std::uint64_t rx_errs{0};
  std::uint64_t tx_errs{0};

  bool is_virtual{false};
};

inline const std::string& shared_str(const std::shared_ptr<const std::string>& field) {
  static const std::string empty;
  return field != nullptr ? *field : empty;
}

struct ProcessSample {

  std::optional<double> cpu_percent;
  std::optional<double> io_bps;

  std::optional<double> io_read_bps;
  std::optional<double> io_write_bps;
  Bytes rss{};
  std::uint64_t starttime{0};
  std::optional<std::uint64_t> session_io_read;
  std::optional<std::uint64_t> session_io_write;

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

  std::vector<std::string> ports;
  std::shared_ptr<const std::string> cgroup;
  std::shared_ptr<const std::string> container;
  std::shared_ptr<const std::string> service;
  std::string stop_command;
};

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

  std::string bind_address;
  bool bind_any{false};
  bool bind_loopback{false};
  std::string app;
  std::string cwd;
  std::string cmdline;
  std::string parent;
  std::string service;
  std::string stop_command;
  int child_count{0};
  int sockets{1};
  int established{0};
  int time_wait{0};
  int close_wait{0};
  bool hidden_default{false};
  bool container_managed{false};
  bool system_service{false};
};

using PortTable = std::vector<PortSample>;

struct DeviceSample {
  std::string name;
  std::string model;
  std::string type;
  std::string parent;
  Bytes size{};
  bool rotational{false};
  std::optional<double> read_bps;
  std::optional<double> write_bps;
  std::optional<double> iops;
  std::optional<double> latency_ms;
  std::optional<double> util_percent;

  std::optional<double> temp_celsius;
  std::string smart;
};

struct ProcessSummary {
  std::uint64_t total{0};
  std::uint64_t dropped{0};

  std::vector<ProcessSample> all;
};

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

  Metric<std::shared_ptr<const PortTable>> ports;
  Metric<std::vector<ConnectionSample>> connections;
  std::optional<TcpHealthStats> tcp_health;
  std::optional<DefaultRoute> default_route;
  std::vector<std::string> dns_servers;
  std::uint64_t oom_kills_since_start{0};
  Metric<SensorSet> sensors;
  Metric<std::vector<GpuInfo>> gpus;
  Metric<std::vector<GpuProcessSample>> gpu_processes;
  Metric<EnvironmentInfo> environment;

  Metric<PressureReading> pressure;

  std::vector<FailingSection> failing;

  std::chrono::milliseconds processes_age{0};
  std::chrono::milliseconds sensors_age{0};
  std::chrono::milliseconds ports_age{0};
};

[[nodiscard]] inline const PortTable& ports_of(const Snapshot& snapshot) {
  return **snapshot.ports;
}

inline constexpr int kFailureThreshold = 3;

struct Baselines {
  bool valid{false};
  bool collect_connections{false};
  bool collect_io{true};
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
  ArenaHashMap<std::uint64_t, std::uint64_t> process_ticks;

  std::unordered_map<std::int32_t, std::string> users;

  ArenaHashMap<std::uint64_t, std::int32_t> process_uids;

  BumpArena scratch;
  BumpArena scratch_prev;

  struct ProcessDetail {
    std::uint64_t read_bytes{0};
    std::uint64_t write_bytes{0};
    std::uint64_t first_read_bytes{0};
    std::uint64_t first_write_bytes{0};
    bool io_baseline_set{false};
    std::chrono::steady_clock::time_point io_at{};
    std::optional<double> io_bps;
    std::optional<double> io_read_bps;
    std::optional<double> io_write_bps;
    std::optional<int> fds;
    std::optional<int> fd_limit;
    std::vector<std::string> ports;
    std::vector<std::uint64_t> socket_inodes;
    std::vector<int> drm_fds;
    std::shared_ptr<const std::string> cgroup;
    std::shared_ptr<const std::string> container;

    Pid pid{};
    std::uint64_t starttime{0};
    std::string name;
    std::string user;

    std::string app;
    std::string cwd;
    std::string cmdline;
    std::shared_ptr<const std::string> service;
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

  std::optional<Metric<std::shared_ptr<const PortTable>>> ports;
  std::chrono::steady_clock::time_point ports_at{};
  bool ports_built_live{false};
  std::optional<TcpHealthStats> tcp_health;

  std::unordered_map<std::uint64_t, std::chrono::steady_clock::time_point>
      socket_owner_misses;

  std::unordered_map<int, std::pair<Pid, std::string>> last_task_by_cpu;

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

  std::optional<std::vector<DiskSample>> disk_usage;
  std::chrono::steady_clock::time_point disk_usage_at{};

  std::optional<std::vector<BlockDeviceInfo>> block_devices;
  std::chrono::steady_clock::time_point block_devices_at{};

  std::optional<Metric<std::shared_ptr<const ProcessSummary>>> processes;
  std::optional<Metric<SensorSet>> sensors;
  std::chrono::steady_clock::time_point processes_at{};
  bool processes_primed{false};
  std::chrono::steady_clock::time_point sensors_at{};

  struct NetIdentity {
    std::string ipv4;
    std::string ipv6;
    std::string mac;
  };
  std::map<std::string, NetIdentity> net_identity;
  std::map<std::string, std::string> net_states;
  std::map<std::string, int> net_speeds;
  std::chrono::steady_clock::time_point net_identity_at{};

  std::optional<MountTable> mounts;
  std::chrono::steady_clock::time_point mounts_at{};
  std::optional<CpuInfo> cpu_info;
  std::chrono::steady_clock::time_point cpu_info_at{};

  std::optional<std::map<int, int>> numa;
  std::chrono::steady_clock::time_point numa_at{};
  std::optional<std::set<int>> cpuset;
  std::chrono::steady_clock::time_point cpuset_at{};

  std::optional<std::map<int, double>> frequencies;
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

  std::unordered_map<std::string, std::weak_ptr<const std::string>, StringHash, StringEqual>
      string_pool;
  std::shared_ptr<const std::string> intern_string(std::string_view value) {
    const auto it = string_pool.find(value);
    if (it != string_pool.end()) {
      if (auto existing = it->second.lock()) return existing;
    }
    auto made = std::make_shared<const std::string>(value);
    string_pool.insert_or_assign(std::string(value), made);
    return made;
  }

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
    if (it->second.failures < std::numeric_limits<int>::max()) ++it->second.failures;
  }

};

struct CollectOptions {

  std::chrono::milliseconds process_period{4000};
  std::chrono::milliseconds vmstat_period{2000};
  std::chrono::milliseconds disk_usage_period{2000};

  std::chrono::milliseconds process_detail_period{30000};

  std::chrono::milliseconds port_period{1000};
  std::chrono::milliseconds context_period{10000};
  std::chrono::milliseconds sensor_period{5000};
  std::chrono::milliseconds net_identity_period{5000};

  long page_size{0};
  long clock_ticks{0};

  bool include_sensors{true};
};

ProcessSample make_process_sample(const ProcessRecord& record,
                                  std::optional<std::uint64_t> previous_ticks, double seconds,
                                  long clock_ticks, long page_size);

std::vector<CoreSample> build_core_samples(const CpuStat& current, const CpuStat* previous,
                                           const CpuInfo* info,
                                           const std::map<int, int>* numa,
                                           const std::set<int>* cpuset, bool cpuset_known);

Snapshot collect(const CollectOptions& options, Baselines& baselines,
                 const std::stop_token& stop = std::stop_token{});

}
