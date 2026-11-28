#pragma once
#include <chrono>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "sampling/snapshot.hpp"

// The desktop-shaped fixture: four threads on two physical cores, one mount,
// one link, one process. Tests that care about a particular panel use this.
inline vt::Snapshot fake_snapshot() {
  using namespace vt;
  Snapshot s;
  s.wall = std::chrono::system_clock::from_time_t(0);
  s.window = std::chrono::milliseconds{1000};

  SystemInfo system;
  system.hostname = "testhost";
  system.os_name = "TestOS";
  system.os_version = "1.0";
  system.kernel = "6.0.0-test";
  system.arch = "x86_64";
  system.uptime_seconds = 3661.0;
  system.boot_time = std::chrono::system_clock::from_time_t(0);
  s.system = Metric<SystemInfo>::ok(std::move(system), SourceId{"test"});

  CpuSample cpu;
  cpu.model = "TestCPU";
  cpu.physical_cores = 2;
  cpu.logical_cores = 4;
  cpu.sockets = 1;
  cpu.total_percent = 12.5;
  cpu.total_mhz = 2400.0;
  cpu.frequency_source = FrequencySource::CpuInfo;
  const double percents[4] = {10.0, 20.0, 0.0, 20.0};
  for (int i = 0; i < 4; ++i) {
    CoreSample core;
    core.index = i;
    core.percent = percents[i];
    core.mhz = 2400.0;
    core.package_id = 0;
    core.core_id = i / 2;  // two cores, two threads each
    cpu.cores.push_back(core);
  }
  cpu.load1 = 0.5;
  cpu.load5 = 0.6;
  cpu.load15 = 0.7;
  cpu.procs_running = 2;
  s.cpu = Metric<CpuSample>::ok(std::move(cpu), SourceId{"test"});

  MemSample mem;
  mem.total = Bytes{16ULL * 1024 * 1024 * 1024};
  mem.used = Bytes{4ULL * 1024 * 1024 * 1024};
  mem.available = Bytes{12ULL * 1024 * 1024 * 1024};
  mem.swap_total = Bytes{2ULL * 1024 * 1024 * 1024};
  mem.swap_used = Bytes{0};
  mem.used_percent = 25.0;
  s.mem = Metric<MemSample>::ok(std::move(mem), SourceId{"test"});

  DiskSample disk;
  disk.mount_point = "/";
  disk.device = "/dev/sda1";
  disk.fstype = "ext4";
  disk.total = Bytes{100ULL * 1024 * 1024 * 1024};
  disk.used = Bytes{40ULL * 1024 * 1024 * 1024};
  disk.available = Bytes{60ULL * 1024 * 1024 * 1024};
  disk.use_percent = 40.0;
  s.disks = Metric<std::vector<DiskSample>>::ok({disk}, SourceId{"test"});

  NetSample net;
  net.name = "eth0";
  net.state = "up";
  net.ipv4 = "192.0.2.10";
  net.rx_bps = 1024.0;
  net.tx_bps = 512.0;
  s.net = Metric<std::vector<NetSample>>::ok({net}, SourceId{"test"});

  ProcessSummary procs;
  procs.total = 100;
  procs.running = 2;
  procs.sleeping = 97;
  procs.zombie = 1;
  ProcessSample proc;
  proc.pid = Pid{4242};
  proc.name = "testproc";
  proc.user = "tester";
  proc.state = "running";
  proc.cpu_percent = 3.5;
  proc.rss = Bytes{64ULL * 1024 * 1024};
  procs.top_cpu = {proc};
  procs.top_mem = {proc};
  s.processes = Metric<ProcessSummary>::ok(std::move(procs), SourceId{"test"});

  s.gpus = Metric<std::vector<GpuInfo>>::absent(Availability::NotExposed,
                                                SourceId{"/sys/class/drm"});
  s.sensors = Metric<SensorSet>::absent(Availability::NotExposed,
                                        SourceId{"/sys/class/hwmon"});
  EnvironmentInfo env;
  env.detail = "bare metal";
  s.environment = Metric<EnvironmentInfo>::ok(std::move(env), SourceId{"test"});
  return s;
}

// Shape of a synthetic CPU topology. The builder never reads /proc; every field
// a scale test needs (indices, packages, NUMA nodes, cpuset, frequency,
// unreadable samples) is expressed here so a 256-core frame costs nothing but
// arithmetic.
struct FakeMachine {
  int cores{4};
  int sockets{1};
  bool topology{true};  // false -> physical count/package/core are unknown
  std::optional<int> numa_nodes{};
  bool frequency{true};
  bool cpuset_known{false};
  std::set<int> allowed_cpus{};
  std::optional<double> total_percent{12.5};
  int unread_percent_every{0};  // 0 disables; N marks every Nth core's rate unread
  std::string model{"TestCPU"};
};

inline vt::Snapshot fake_machine(const FakeMachine& machine) {
  using namespace vt;
  Snapshot s = fake_snapshot();
  CpuSample cpu;
  cpu.model = machine.model;
  cpu.logical_cores = machine.cores;
  cpu.total_percent = machine.total_percent;
  cpu.cpuset_known = machine.cpuset_known;
  if (machine.topology && machine.cores > 0) {
    cpu.physical_cores = machine.cores;  // synthetic: one thread per core
    cpu.sockets = machine.sockets;
  }
  if (machine.numa_nodes.has_value()) cpu.numa_nodes = machine.numa_nodes;

  cpu.cores.reserve(static_cast<std::size_t>(machine.cores));
  double mhz_sum = 0;
  int mhz_count = 0;
  for (int i = 0; i < machine.cores; ++i) {
    CoreSample core;
    core.index = i;  // contiguous by construction; sparse sets are explicit
    core.percent = static_cast<double>((i * 37) % 101);
    if (machine.unread_percent_every > 0 && i % machine.unread_percent_every == 0) {
      core.percent = std::nullopt;
    }
    if (machine.topology && machine.cores > 0 && machine.sockets > 0) {
      core.package_id = i % machine.sockets;
      core.core_id = i / machine.sockets;
    }
    if (machine.numa_nodes.has_value() && *machine.numa_nodes > 0) {
      core.numa_node = i % *machine.numa_nodes;
    }
    if (machine.frequency) {
      core.mhz = 2400.0 + static_cast<double>(i % 8) * 100.0;
      mhz_sum += *core.mhz;
      ++mhz_count;
    }
    if (machine.cpuset_known) core.in_cpuset = machine.allowed_cpus.contains(i);
    cpu.cores.push_back(std::move(core));
  }
  if (mhz_count > 0) {
    cpu.frequency_source = FrequencySource::CpuInfo;
    cpu.total_mhz = mhz_sum / static_cast<double>(mhz_count);
  } else {
    cpu.frequency_why = Availability::NotExposed;
  }
  s.cpu = Metric<CpuSample>::ok(std::move(cpu), SourceId{"test"});
  return s;
}
