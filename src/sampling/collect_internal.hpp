#pragma once
#include <chrono>
#include <cstdint>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "sampling/snapshot.hpp"

namespace vt::collect_internal {

struct CpuSplit {
  std::optional<double> usr;
  std::optional<double> sys;
  std::optional<double> iow;
  std::optional<double> steal;
};
std::optional<double> cpu_percent_between(const CpuTimes& prev, const CpuTimes& cur);
CpuSplit cpu_split_between(const CpuTimes& prev, const CpuTimes& cur);

std::string container_name(std::string_view cgroup);
std::string app_name_from(std::string_view cmdline, std::string_view comm);
std::string home_shortened(std::string_view path);
std::string service_from_cgroup(std::string_view cgroup);
std::string stop_command_for(std::string_view cgroup, std::string_view service,
                             std::string_view container);
std::string device_basename(std::string_view device);
[[nodiscard]] bool is_remote_fs(std::string_view type) noexcept;
const std::string& username_of(std::int32_t uid,
                               std::unordered_map<std::int32_t, std::string>& cache);
std::uint64_t process_key(const ProcStat& stat);
[[nodiscard]] inline std::chrono::milliseconds tier_period(std::chrono::milliseconds period) {
  return period >= std::chrono::seconds{2} ? period - std::chrono::milliseconds{250} : period;
}
[[nodiscard]] inline bool tier_due(std::chrono::milliseconds period,
                                   std::chrono::steady_clock::time_point at,
                                   std::chrono::steady_clock::time_point now) {
  return period <= std::chrono::milliseconds{0} || now - at >= tier_period(period);
}
long effective_page_size(const CollectOptions& options);
long effective_clock_ticks(const CollectOptions& options);

void collect_system(Snapshot& s, Baselines& baselines);
void collect_cpu(Snapshot& s, Baselines& baselines);
void collect_memory(Snapshot& s, Baselines& baselines, const CollectOptions& options,
                    long page_size);
void collect_disks(Snapshot& s, Baselines& baselines, const CollectOptions& options,
                   double seconds);
void collect_network(Snapshot& s, Baselines& baselines, const CollectOptions& options,
                     std::chrono::steady_clock::time_point now, double seconds);
void apply_last_tasks(Snapshot& s, const Baselines& baselines);
void collect_processes(Snapshot& s, Baselines& baselines, const CollectOptions& options,
                       std::chrono::steady_clock::time_point now, bool due, bool details_due,
                       const Metric<SocketSummary>* shared_sockets,
                       const std::stop_token& stop);
void collect_ports(Snapshot& s, Baselines& baselines, const CollectOptions& options,
                   std::chrono::steady_clock::time_point now,
                   const Metric<SocketSummary>* shared_sockets);
void attach_core_temps(Snapshot& s);
void collect_sensors(Snapshot& s, Baselines& baselines, std::chrono::steady_clock::time_point now,
                     bool due);

}
