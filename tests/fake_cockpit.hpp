#pragma once

#include <chrono>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "render/cockpit.hpp"
#include "sampling/snapshot.hpp"

namespace vt::test {

inline constexpr SourceId kFakeSource{"fake"};

inline Metric<std::shared_ptr<const PortTable>> fake_ports(std::vector<PortSample> rows) {
  return Metric<std::shared_ptr<const PortTable>>::ok(
      std::make_shared<const PortTable>(std::move(rows)), kFakeSource);
}

inline ProcessSample process(int pid, std::string name, double cpu, std::uint64_t rss_mb,
                             char state = 'S') {
  ProcessSample p;
  p.pid = Pid{pid};
  p.name = std::move(name);
  p.user = "tester";
  p.state_char = state;
  p.cpu_percent = cpu;
  p.rss = Bytes{rss_mb * 1024ULL * 1024ULL};
  p.starttime = 1000;
  p.ppid = 1;
  p.fds = 20;
  p.fd_limit = 1024;
  p.io_bps = cpu > 0.0 ? 1024.0 : 0.0;
  return p;
}

inline PortSample port_sample(std::uint16_t port, Pid pid, std::uint64_t starttime,
                              std::string process, std::string user, bool udp = false,
                              bool mapped = true) {
  PortSample sample;
  sample.port = port;
  sample.pid = pid;
  sample.starttime = starttime;
  sample.process = std::move(process);
  sample.user = std::move(user);
  sample.udp = udp;
  sample.mapped = mapped;
  return sample;
}

inline Snapshot fake_snapshot(int cores = 8, bool with_gpu = true) {
  Snapshot s;
  s.at = std::chrono::steady_clock::now();
  s.wall = std::chrono::system_clock::now();
  s.window = std::chrono::milliseconds{1000};

  SystemInfo system;
  system.hostname = "testhost";
  system.uptime_seconds = 7200.0;
  s.system = Metric<SystemInfo>::ok(std::move(system), kFakeSource);

  CpuSample cpu;
  cpu.model = "Intel(R) Core(TM) i5-8300H CPU @ 2.30GHz";
  cpu.physical_cores = cores / 2;
  cpu.logical_cores = cores;
  cpu.total_percent = 25.0;
  cpu.usr_percent = 20.0;
  cpu.sys_percent = 5.0;
  cpu.iow_percent = 0.0;
  cpu.numa_nodes = cores > 16 ? 2 : 1;
  for (int i = 0; i < cores; ++i) {
    CoreSample core;
    core.index = i;
    core.percent = 10.0 + static_cast<double>(i % 8) * 5.0;
    core.usr_percent = *core.percent - 2.0;
    core.sys_percent = 2.0;
    core.iow_percent = 0.0;
    core.mhz = 3000.0;
    core.temp_celsius = 55.0;
    core.numa_node = cpu.numa_nodes.value_or(1) > 1 ? (i < cores / 2 ? 0 : 1) : 0;
    core.last_pid = Pid{100 + i};
    core.last_name = "worker";
    cpu.cores.push_back(core);
  }
  s.cpu = Metric<CpuSample>::ok(std::move(cpu), kFakeSource);

  MemSample mem;
  mem.total = Bytes{16ULL * 1024 * 1024 * 1024};
  mem.used = Bytes{8ULL * 1024 * 1024 * 1024};
  mem.available = Bytes{8ULL * 1024 * 1024 * 1024};
  mem.cached = Bytes{4ULL * 1024 * 1024 * 1024};
  mem.swap_total = Bytes{8ULL * 1024 * 1024 * 1024};
  mem.swap_used = Bytes{2ULL * 1024 * 1024 * 1024};
  mem.used_percent = 50.0;
  mem.swap_in_bps = 0.0;
  s.mem = Metric<MemSample>::ok(std::move(mem), kFakeSource);

  DiskSample disk;
  disk.mount_point = "/";
  disk.mounts = {"/", "/home"};
  disk.device = "/dev/nvme0n1p1";
  disk.fstype = "ext4";
  disk.total = Bytes{100ULL * 1024 * 1024 * 1024};
  disk.used = Bytes{50ULL * 1024 * 1024 * 1024};
  disk.use_percent = 50.0;
  disk.read_bps = 1024.0 * 1024.0;
  disk.write_bps = 2048.0 * 1024.0;
  disk.iops = 120.0;
  disk.latency_ms = 0.5;
  s.disks = Metric<std::vector<DiskSample>>::ok({disk}, kFakeSource);

  DeviceSample device;
  device.name = "nvme0n1";
  device.model = "Test NVMe";
  device.type = "disk";
  device.size = Bytes{256ULL * 1024 * 1024 * 1024};
  device.read_bps = 1024.0 * 1024.0;
  device.write_bps = 2048.0 * 1024.0;
  device.iops = 120.0;
  device.latency_ms = 0.5;
  device.util_percent = 12.0;
  device.temp_celsius = 42.0;
  s.devices = Metric<std::vector<DeviceSample>>::ok({device}, kFakeSource);

  NetSample net;
  net.name = "enp1s0";
  net.state = "up";
  net.ipv4 = "192.0.2.10";
  net.rx_bps = 1024.0;
  net.tx_bps = 512.0;
  s.net = Metric<std::vector<NetSample>>::ok({net}, kFakeSource);

  auto processes = std::make_shared<ProcessSummary>();
  processes->total = 5;
  processes->all = {
      process(101, "alpha", 12.5, 200, 'R'),
      process(102, "chrome", 4.0, 500),
      process(103, "chrome", 2.0, 300),
      process(104, "idle", 0.0, 10),
      process(105, "zzsentinel", 0.0, 5),
  };
  processes->all[0].ports = {":8080"};
  processes->all[3].kernel_thread = true;
  processes->all[3].ppid = 2;
  s.processes = Metric<std::shared_ptr<const ProcessSummary>>::ok(processes, kFakeSource);

  SensorSet sensors;
  TempReading package;
  package.label = "Package id 0";
  package.category = "CPU";
  package.celsius = 62.0;
  package.max_celsius = 100.0;
  package.crit_celsius = 100.0;
  TempReading core0;
  core0.label = "Core 0";
  core0.category = "CPU";
  core0.celsius = 58.0;
  core0.crit_celsius = 100.0;
  sensors.temps = {package, core0};
  FanReading fan;
  fan.label = "Chassis";
  fan.rpm = 1200;
  sensors.fans = {fan};
  BatteryReading battery;
  battery.name = "BAT0";
  battery.percent = 80;
  battery.state = "Discharging";
  battery.power_watts = 12.5;
  sensors.battery = battery;
  s.sensors = Metric<SensorSet>::ok(std::move(sensors), kFakeSource);

  if (with_gpu) {
    GpuInfo gpu;
    gpu.vendor = "NVIDIA";
    gpu.model = "Test GPU";
    gpu.model_known = true;
    gpu.util_percent = 42.0;
    gpu.vram_used_mb = 1024.0;
    gpu.vram_total_mb = 4096.0;
    gpu.temp_celsius = 60.0;
    gpu.power_watts = 55.0;
    s.gpus = Metric<std::vector<GpuInfo>>::ok({gpu}, kFakeSource);
  } else {
    s.gpus = Metric<std::vector<GpuInfo>>::absent(Availability::NotExposed, kFakeSource);
  }

  PressureReading pressure;
  pressure.cpu_some_avg10 = 1.0;
  pressure.memory_full_avg10 = 0.5;
  pressure.io_full_avg10 = 0.2;
  s.pressure = Metric<PressureReading>::ok(std::move(pressure), kFakeSource);

  EnvironmentInfo env;
  env.detail = "bare metal";
  s.environment = Metric<EnvironmentInfo>::ok(std::move(env), kFakeSource);
  return s;
}

inline CockpitState fake_state() {
  CockpitState state;
  state.selected_pid = Pid{101};
  state.clock = "12:34:56";
  return state;
}

}
