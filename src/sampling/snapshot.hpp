#pragma once
// One immutable, point-in-time description of the machine.
#include <chrono>
#include <map>
#include <cstdint>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

#include "domain/metric.hpp"
#include "domain/samples.hpp"
#include "domain/records.hpp"

namespace vt {

struct SystemInfo {
  std::string hostname;
  std::string os_name;
  std::string os_version;
  std::string kernel;
  std::string arch;
  std::optional<double> uptime_seconds;
  std::optional<std::chrono::system_clock::time_point> boot_time;
};

struct CpuSample {
  std::string model;
  int physical_cores{0};
  int logical_cores{0};
  std::optional<double> total_percent;
  std::vector<std::optional<double>> core_percent;
  std::vector<std::optional<double>> core_mhz;
  // Absent when /proc/loadavg could not be read. A default zero here would be
  // an invented measurement, which the product rules forbid.
  std::optional<double> load1, load5, load15;
  std::optional<double> context_switches_per_sec;
  std::uint64_t procs_running{0};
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
};

struct DiskSample {
  std::string mount_point;
  std::string device;
  std::string fstype;
  Bytes total{};
  Bytes used{};
  Bytes available{};
  double use_percent{0};
  bool read_only{false};
  std::optional<double> read_bps;
  std::optional<double> write_bps;
};

struct NetSample {
  std::string name;
  std::string state;
  std::string ipv4;
  std::string ipv6;
  std::string mac;
  std::optional<double> rx_bps;
  std::optional<double> tx_bps;
  std::uint64_t rx_errs{0};
  std::uint64_t tx_errs{0};
};

struct ProcessSample {
  Pid pid{};
  std::string name;
  std::string user;
  std::string state;
  std::optional<double> cpu_percent;
  Bytes rss{};
  std::uint64_t threads{0};
};

struct ProcessSummary {
  std::uint64_t total{0};
  std::uint64_t running{0};
  std::uint64_t sleeping{0};
  std::uint64_t zombie{0};
  std::uint64_t stopped{0};
  std::uint64_t dropped{0};
  // Complete, bounded list used by the dashboard for filtering and sorting.
  // top_cpu/top_mem stay the default ranking and the JSON contract.
  std::vector<ProcessSample> all;
  std::vector<ProcessSample> top_cpu;
  std::vector<ProcessSample> top_mem;
};

// A section that has failed often enough to be reported as down, with the wall
// clock instant it started failing.
struct FailingSection {
  std::string name;
  Availability why{Availability::TransientFailure};
  std::chrono::system_clock::time_point since{};
};

struct Snapshot {
  std::chrono::steady_clock::time_point at{};
  std::chrono::system_clock::time_point wall{};
  std::chrono::milliseconds window{0};
  Metric<SystemInfo> system;
  Metric<CpuSample> cpu;
  Metric<MemSample> mem;
  Metric<std::vector<DiskSample>> disks;
  Metric<std::vector<NetSample>> net;
  Metric<ProcessSummary> processes;
  Metric<SensorSet> sensors;
  Metric<std::vector<GpuInfo>> gpus;
  Metric<EnvironmentInfo> environment;
  // Which sections are down (after kFailureThreshold consecutive failures) and
  // since when. Empty while everything works.
  std::vector<FailingSection> failing;
  // Age of the slower sampling tiers, so a panel can say how old its value is
  // instead of pretending it is as fresh as the tick.
  std::chrono::milliseconds processes_age{0};
  std::chrono::milliseconds sensors_age{0};
};

// Counts consecutive failures so a single transient read does not flash the UI.
inline constexpr int kFailureThreshold = 3;

// Raw counters from the previous tick. Owned by the collection worker only.
struct Baselines {
  bool valid{false};
  std::chrono::steady_clock::time_point at{};
  std::optional<CpuStat> cpu;
  std::optional<DiskStats> disks;
  std::optional<NetDev> net;
  std::unordered_map<std::uint64_t, std::uint64_t> process_ticks;

  // Resolved uid -> user names, so NSS is consulted once per user, not per
  // process per sample.
  std::unordered_map<std::int32_t, std::string> users;
  // Process identity (pid + start time) -> uid. A stat per process is only
  // needed for processes that are new since the previous scan.
  std::unordered_map<std::uint64_t, std::int32_t> process_uids;

  // Slow tier caches: the last good value and when it was taken.
  std::optional<Metric<ProcessSummary>> processes;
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
  std::chrono::steady_clock::time_point net_identity_at{};

  // The mount table and CPU model change rarely; re-reading them every tick is
  // pure cost. Usage and rates still come from a fresh stat/read each tick.
  std::optional<MountTable> mounts;
  std::chrono::steady_clock::time_point mounts_at{};
  std::optional<CpuInfo> cpu_info;
  std::chrono::steady_clock::time_point cpu_info_at{};
  std::optional<Metric<std::vector<GpuInfo>>> gpus;
  std::chrono::steady_clock::time_point gpus_at{};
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
  // Transparent lookup: note/down/health_of run every tick and must not
  // allocate a std::string just to look up a section name.
  std::unordered_map<std::string, Health, StringHash, StringEqual> health;

  void note(std::string_view name, bool ok, std::chrono::steady_clock::time_point now,
            Availability why = Availability::TransientFailure) {
    if (ok) {
      health.erase(std::string(name));
      return;
    }
    auto& entry = health[std::string(name)];
    if (entry.failures == 0) entry.since = now;
    entry.why = why;
    ++entry.failures;
  }

  [[nodiscard]] bool down(std::string_view name) const {
    const auto it = health.find(std::string(name));
    return it != health.end() && it->second.failures >= kFailureThreshold;
  }

  [[nodiscard]] std::optional<Health> health_of(std::string_view name) const {
    const auto it = health.find(std::string(name));
    if (it == health.end()) return std::nullopt;
    return it->second;
  }
};

struct CollectOptions {
  std::size_t top_processes{12};
  // Slow tiers. 0 disables tiering for that section (every tick).
  std::chrono::milliseconds process_period{4000};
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

Snapshot collect(const CollectOptions& options, Baselines& baselines);

}  // namespace vt
