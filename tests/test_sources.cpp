#include <unistd.h>

#include <string>

#include "fixtures.hpp"
#include "harness.hpp"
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

VT_TEST(host_os_release_is_available) {
  const auto m = os_release();
  VT_CHECK(m.available());
  VT_CHECK(!m->pretty_name.empty());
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
}

VT_TEST(sensors_absent_when_tree_missing) {
  const auto m = sensors_at("/nonexistent-vitals-root");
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
