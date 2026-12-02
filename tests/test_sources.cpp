#include <unistd.h>

#include <cstdint>
#include <set>
#include <string>

#include "fixtures.hpp"
#include "harness.hpp"
#include "platform/fd.hpp"
#include "platform/linux/sources.hpp"

using namespace vt;
using namespace vt::linux_sources;

namespace {
std::string fixture_root(std::string_view sub) {
  return std::string(VT_FIXTURE_DIR) + "/" + std::string(sub);
}
bool has_self(const ProcessScan& scan) {
  const auto self = ::getpid();
  for (const auto& r : scan.records) {
    if (r.stat.pid.v == self) return true;
  }
  return false;
}
}  // namespace

VT_TEST(host_cpu_stat_is_available) {
  const auto m = cpu_stat();
  VT_CHECK(m.available());
  VT_CHECK(!m->cores.empty());
  VT_CHECK(m->total.total() > 0);
}

VT_TEST(host_memory_is_available) {
  const auto m = meminfo();
  VT_CHECK(m.available());
  VT_CHECK(m->total > 0);
}

VT_TEST(host_load_and_uptime_are_available) {
  VT_CHECK(loadavg().available());
  VT_CHECK(uptime_seconds().available());
  VT_CHECK(*uptime_seconds() > 0.0);
}

VT_TEST(host_mounts_and_disks_are_available) {
  const auto mounts_metric = mounts();
  VT_CHECK(mounts_metric.available());
  VT_CHECK(!mounts_metric->mounts.empty());
  const auto disk_metric = diskstats();
  VT_CHECK(disk_metric.available());
  VT_CHECK(!disk_metric->devices.empty());
}

VT_TEST(host_network_is_available) {
  const auto m = net_dev();
  VT_CHECK(m.available());
  VT_CHECK(!m->ifaces.empty());
}

VT_TEST(host_processes_include_self) {
  const auto m = processes();
  VT_CHECK(m.available());
  VT_CHECK(has_self(*m));
  VT_CHECK(m->records.size() <= kProcessCap);
}

VT_TEST(sensors_read_from_fixture_tree) {
  const auto m = sensors_at(fixture_root("sys"));
  VT_CHECK(m.available());
  VT_CHECK_EQ(m->temps.size(), std::size_t{1});
  VT_CHECK_NEAR(m->temps[0].celsius, 45.0, 1e-9);
  VT_CHECK_EQ(m->temps[0].label, std::string{"Package id 0"});
  VT_CHECK_EQ(m->fans.size(), std::size_t{1});
  VT_CHECK_EQ(m->fans[0].rpm, std::uint64_t{1200});
  VT_CHECK(m->battery.has_value());
  VT_CHECK_EQ(*m->battery->percent, 87);
  VT_CHECK_EQ(m->battery->state, std::string{"Discharging"});
  VT_CHECK_EQ(*m->battery->seconds_left, std::uint64_t{18000});
  VT_CHECK_NEAR(*m->battery->power_watts, 10.0, 1e-9);
}

VT_TEST(block_devices_read_disks_and_partitions_from_fixture_tree) {
  const auto m = block_devices_at(fixture_root("sys"));
  VT_CHECK(m.available());
  VT_CHECK_EQ(m->size(), std::size_t{3});
  VT_CHECK_EQ((*m)[0].name, std::string{"nvme0n1"});
  VT_CHECK_EQ((*m)[0].type, std::string{"disk"});
  VT_CHECK_EQ((*m)[0].model, std::string{"Test NVMe"});
  VT_CHECK_EQ((*m)[0].sectors, std::uint64_t{500118192});
  VT_CHECK(!(*m)[0].rotational);
  VT_CHECK((*m)[0].temp_celsius.has_value());
  VT_CHECK_NEAR((*m)[0].temp_celsius.value_or(0.0), 46.85, 1e-9);
  VT_CHECK_EQ((*m)[1].name, std::string{"nvme0n1p1"});
  VT_CHECK_EQ((*m)[1].type, std::string{"part"});
  VT_CHECK_EQ((*m)[1].parent, std::string{"nvme0n1"});
  VT_CHECK_EQ((*m)[1].model, std::string{"Test NVMe"});
}

VT_TEST(sensors_absent_when_tree_missing) {
  const auto m = sensors_at("/nonexistent-triage-root");
  VT_CHECK(!m.available());
  VT_CHECK_EQ(m.why(), Availability::NotExposed);
}

VT_TEST(gpu_identifiers_from_fixture_tree) {
  const auto m = gpus_at(fixture_root("sys"));
  VT_CHECK(m.available());
  VT_CHECK_EQ(m->size(), std::size_t{1});
  VT_CHECK_EQ((*m)[0].vendor, std::string{"Intel"});
  VT_CHECK_EQ((*m)[0].device_id, std::string{"0x3e9b"});
  VT_CHECK_EQ((*m)[0].driver, std::string{"i915"});
  VT_CHECK(!(*m)[0].model_known);  // no marketing name is invented
}

VT_TEST(environment_detects_container_vm_and_limits) {
  const auto m = environment_at(fixture_root("proc"), fixture_root("sys"));
  VT_CHECK(m.available());
  VT_CHECK(m->container);
  VT_CHECK(m->wsl);
  VT_CHECK(m->virtual_machine);
  VT_CHECK(m->cgroup_memory_limit.has_value());
  VT_CHECK_EQ(*m->cgroup_memory_limit, std::uint64_t{1073741824});
  VT_CHECK(m->cgroup_cpu_limit.has_value());
  VT_CHECK_NEAR(*m->cgroup_cpu_limit, 0.5, 1e-9);
}

VT_TEST(numa_nodes_map_cpus_to_nodes) {
  const auto m = numa_nodes_at(fixture_root("sys"));
  VT_CHECK(m.available());
  VT_CHECK_EQ(m->size(), std::size_t{4});
  VT_CHECK_EQ(m->at(0), 0);
  VT_CHECK_EQ(m->at(1), 0);
  VT_CHECK_EQ(m->at(2), 1);
  VT_CHECK_EQ(m->at(3), 1);
}

VT_TEST(numa_single_node_and_absent_are_distinct) {
  const auto single = numa_nodes_at(fixture_root("sys_numa_single"));
  VT_CHECK(single.available());
  VT_CHECK_EQ(single->size(), std::size_t{4});
  for (const auto& [cpu, node] : *single) {
    (void)cpu;
    VT_CHECK_EQ(node, 0);
  }
  const auto absent = numa_nodes_at("/nonexistent-triage-sys");
  VT_CHECK(!absent.available());
  VT_CHECK_EQ(absent.why(), Availability::NotExposed);
}

VT_TEST(cpuset_reads_v2_effective_and_v1_paths) {
  const auto v2 = cpu_cpuset_at(fixture_root("sys/fs/cgroup"));
  VT_CHECK(v2.available());
  const std::set<int> expected{0, 1, 3};
  VT_CHECK(*v2 == expected);

  const auto v1 = cpu_cpuset_at(fixture_root("sys_cgroup_v1"));
  VT_CHECK(v1.available());
  const std::set<int> expected_v1{0, 1, 2};
  VT_CHECK(*v1 == expected_v1);

  const auto absent = cpu_cpuset_at("/nonexistent-triage-cgroup");
  VT_CHECK(!absent.available());
  VT_CHECK_EQ(absent.why(), Availability::NotExposed);
}

VT_TEST(cpuset_resolves_the_process_cgroup_before_the_root) {
  // The root cgroup says 0-1,3; the process's own scope says 0-1. Reading the
  // root would overstate what this process may use.
  const auto scoped = cpu_cpuset_from(
      fixture_root("cgroup_v2_scoped"), "0::/user.slice/app.scope\n");
  VT_CHECK(scoped.available());
  const std::set<int> expected{0, 1};
  VT_CHECK(*scoped == expected);

  // A path that does not exist in the tree falls back to the root file.
  const auto fallback =
      cpu_cpuset_from(fixture_root("sys/fs/cgroup"), "0::/missing.scope\n");
  VT_CHECK(fallback.available());
  const std::set<int> root_expected{0, 1, 3};
  VT_CHECK(*fallback == root_expected);
}

VT_TEST(cpu_frequencies_and_probe_read_the_fixture_tree) {
  const auto probe = probe_cpu_frequency_at(fixture_root("sys"));
  VT_CHECK(probe.present);
  VT_CHECK(probe.micros >= 0);

  const auto m = cpu_frequencies_at(fixture_root("sys"));
  VT_CHECK(m.available());
  VT_CHECK_EQ(m->size(), std::size_t{2});
  VT_CHECK_NEAR(m->at(0), 2400.0, 1e-9);
  VT_CHECK_NEAR(m->at(1), 2600.0, 1e-9);  // cpu2 has no cpufreq and is skipped

  const auto absent = cpu_frequencies_at("/nonexistent-triage-sys");
  VT_CHECK(!absent.available());
  VT_CHECK_EQ(absent.why(), Availability::NotExposed);
  VT_CHECK(!probe_cpu_frequency_at("/nonexistent-triage-sys").present);
}

VT_TEST(environment_without_readable_evidence_is_absent_not_bare_metal) {
  const auto m = environment_at("/nonexistent-triage-proc", "/nonexistent-triage-sys");
  VT_CHECK(!m.available());
  VT_CHECK(m.why() == Availability::TransientFailure);
}

VT_TEST(all_sockets_carry_states_and_the_listening_view_is_filtered) {
  const auto all = all_sockets();
  VT_CHECK(all.available());
  for (const auto& socket : *all) {
    // Every real /proc row has an address the pure formatter can render.
    VT_CHECK(!socket.local_address.empty());
    VT_CHECK(!socket.local_ip.empty());
    VT_CHECK((socket.state == SocketState::Listening) == socket.listening);
  }
  const auto listening = listening_sockets();
  VT_CHECK(listening.available());
  for (const auto& socket : *listening) {
    VT_CHECK(socket.listening);
  }
}

VT_TEST(process_cwd_reads_the_current_directory) {
  if (::access("/proc/self/cwd", F_OK) != 0) return;  // no procfs here
  char buffer[4096];
  const char* cwd = ::getcwd(buffer, sizeof buffer);
  const auto m = process_cwd(Pid{::getpid()});
  VT_CHECK(m.available());
  if (cwd != nullptr) {
    VT_CHECK_EQ(*m, std::string{cwd});
  } else {
    VT_CHECK(!m->empty());
  }
}

VT_TEST(process_cwd_is_absent_for_a_missing_process) {
  const auto m = process_cwd(Pid{2147483646});
  VT_CHECK(!m.available());
}

VT_TEST(net_speed_is_positive_or_honestly_absent) {
  const auto ifaces = net_dev();
  VT_CHECK(ifaces.available());
  VT_CHECK(!ifaces->ifaces.empty());
  for (const auto& iface : ifaces->ifaces) {
    const auto speed = net_speed_mbps(iface.name);
    if (speed.available()) {
      // The test host may be a VM, a bridge or a wireless link; only the
      // invariant is asserted, never a specific link rate.
      VT_CHECK(*speed > 0);
      return;
    }
  }
  // Every interface reporting no speed (-1 or no sysfs file) is a truthful
  // absence, not a zero-speed link.
}

VT_TEST(net_speed_rejects_empty_and_path_like_names) {
  VT_CHECK(!net_speed_mbps("").available());
  VT_CHECK(!net_speed_mbps(".").available());
  VT_CHECK(!net_speed_mbps("..").available());
  VT_CHECK(!net_speed_mbps("eth0/../lo").available());
  VT_CHECK(!net_speed_mbps("lo/").available());
}

VT_TEST(read_cached_into_refreshes_proc_uptime) {
  std::string first;
  std::string second;
  const auto r1 =
      platform::read_cached_into("/proc/uptime", first, kMaxSourceBytes, SourceId{"/proc/uptime"});
  VT_CHECK(r1.has_value());
  VT_CHECK(!first.empty());
  ::usleep(30000);
  const auto r2 =
      platform::read_cached_into("/proc/uptime", second, kMaxSourceBytes, SourceId{"/proc/uptime"});
  VT_CHECK(r2.has_value());
  VT_CHECK(!second.empty());
  VT_CHECK(first != second);
}

VT_TEST(process_fds_count_only_skips_socket_inodes) {
  const Pid self{::getpid()};
  const auto count_only = process_fds(self, false, false);
  VT_CHECK(count_only.available());
  VT_CHECK(count_only->count >= 3);
  VT_CHECK(count_only->socket_inodes.empty());
  VT_CHECK(count_only->drm_fds.empty());
}

VT_TEST(gpu_d3cold_skips_nvml_when_not_detailed) {
  GpuInfo igpu;
  igpu.vendor = "Intel";
  igpu.power_state = "D0";
  GpuInfo dgpu;
  dgpu.vendor = "NVIDIA";
  dgpu.power_state = "D3cold";
  VT_CHECK(should_skip_nvml_for_d3cold({igpu, dgpu}, false));
  VT_CHECK(!should_skip_nvml_for_d3cold({igpu, dgpu}, true));
  dgpu.power_state = "D0";
  VT_CHECK(!should_skip_nvml_for_d3cold({igpu, dgpu}, false));
}

VT_TEST(environment_composes_nested_container_and_vm_detail) {
  const auto m = environment_at(fixture_root("proc"), fixture_root("sys"));
  VT_CHECK(m.available());
  VT_CHECK(m->container);
  VT_CHECK(m->wsl);
  VT_CHECK(m->virtual_machine);
  // Nested container + outer WSL/VM should compose rather than drop layers.
  VT_CHECK(m->detail.find(" in ") != std::string::npos);
}

VT_TEST(watcher_classification_includes_server_process_managers) {
  // JS/TS, PM2 comm-rewrites, Go, Rust, Python, JVM, Ruby, PHP, Elixir, pattern matching
  VT_CHECK(is_watcher_process("pm2"));
  VT_CHECK(is_watcher_process("PM2 v5.3.0: Go"));
  VT_CHECK(is_watcher_process("supervisord"));
  VT_CHECK(is_watcher_process("gunicorn3"));
  VT_CHECK(is_watcher_process("uvicorn"));
  VT_CHECK(is_watcher_process("s6-supervise"));
  VT_CHECK(is_watcher_process("php-fpm8.2"));
  VT_CHECK(is_watcher_process("GradleDaemon"));
  VT_CHECK(is_watcher_process("CompileDaemon"));
  VT_CHECK(is_watcher_process("reflex"));
  VT_CHECK(is_watcher_process("bacon"));
  VT_CHECK(is_watcher_process("puma"));
  VT_CHECK(is_watcher_process("mix"));
  VT_CHECK(is_watcher_process("custom-hot-reload"));
  VT_CHECK(is_watcher_process("file-watcher"));
  VT_CHECK(!is_watcher_process("postgres"));
  VT_CHECK(!is_watcher_process("nginx"));
  VT_CHECK(is_watcher_stop_process("sh"));
  VT_CHECK(is_watcher_stop_process("kubelet"));
}
