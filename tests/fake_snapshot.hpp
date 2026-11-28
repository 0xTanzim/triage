#pragma once
#include <chrono>

#include "sampling/snapshot.hpp"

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
  cpu.total_percent = 12.5;
  cpu.core_percent = {10.0, 20.0, 0.0, 20.0};
  cpu.core_mhz = {2400.0, 2400.0, 2400.0, 2400.0};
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

  s.gpus = Metric<std::vector<linux_sources::GpuInfo>>::absent(Availability::NotExposed,
                                                              SourceId{"/sys/class/drm"});
  s.sensors = Metric<linux_sources::SensorSet>::absent(Availability::NotExposed,
                                                       SourceId{"/sys/class/hwmon"});
  linux_sources::EnvironmentInfo env;
  env.detail = "bare metal";
  s.environment = Metric<linux_sources::EnvironmentInfo>::ok(std::move(env), SourceId{"test"});
  return s;
}
