// Diagnostic engine contract: one health verdict, measured evidence, and a
// culprit that the operator can actually act on.
#include <string>

#include "core/diagnostics.hpp"
#include "fake_cockpit.hpp"
#include "harness.hpp"

using namespace vt;
using namespace vt::test;

namespace {

void set_mem(Snapshot& s, MemSample mem) {
  s.mem = Metric<MemSample>::ok(std::move(mem), kFakeSource);
}

void set_pressure(Snapshot& s, double memory_full, double io_full) {
  PressureReading p;
  p.cpu_some_avg10 = 1.0;
  p.memory_full_avg10 = memory_full;
  p.io_full_avg10 = io_full;
  s.pressure = Metric<PressureReading>::ok(std::move(p), kFakeSource);
}

void set_processes(Snapshot& s, std::vector<ProcessSample> all) {
  auto summary = std::make_shared<ProcessSummary>();
  summary->total = all.size();
  summary->all = std::move(all);
  s.processes =
      Metric<std::shared_ptr<const ProcessSummary>>::ok(std::move(summary), kFakeSource);
}

}  // namespace

VT_TEST(diagnose_nominal_reports_measured_memory) {
  const Snapshot s = fake_snapshot();
  const Diagnosis d = diagnose(s);
  VT_CHECK(d.level == HealthLevel::Nominal);
  VT_CHECK_EQ(d.label, std::string{"● NOMINAL"});
  VT_CHECK(d.reason.find("Memory is 50% used") != std::string::npos);
  VT_CHECK(!d.culprit.has_value());
}

VT_TEST(diagnose_memory_pressure_is_critical_with_largest_rss_culprit) {
  Snapshot s = fake_snapshot();
  set_pressure(s, kMemoryPressureThreshold, 0.0);
  const Diagnosis d = diagnose(s);
  VT_CHECK(d.level == HealthLevel::Critical);
  VT_CHECK_EQ(d.label, std::string{"● MEMORY THRASHING"});
  VT_CHECK(d.summary.find("PSI mem") != std::string::npos);
  // chrome holds 500 MiB across two processes; the first one is the culprit.
  VT_CHECK(d.culprit.has_value());
  VT_CHECK_EQ(d.culprit->v, 102);
  VT_CHECK(d.summary.find("culprit chrome") != std::string::npos);
}

VT_TEST(diagnose_swap_in_alone_triggers_memory_thrash) {
  Snapshot s = fake_snapshot();
  MemSample mem = *s.mem;
  mem.swap_in_bps = kSwapInThresholdBps;
  set_mem(s, mem);
  const Diagnosis d = diagnose(s);
  VT_CHECK(d.level == HealthLevel::Critical);
  VT_CHECK_EQ(d.label, std::string{"● MEMORY THRASHING"});
  VT_CHECK(d.summary.find("swap-in") != std::string::npos);
}

VT_TEST(diagnose_kernel_threads_are_never_the_culprit) {
  Snapshot s = fake_snapshot();
  set_pressure(s, 40.0, 0.0);
  ProcessSample kthread = process(900, "kworker/0:1", 0.0, 8000);
  kthread.kernel_thread = true;
  std::vector<ProcessSample> all = (*s.processes)->all;
  all.push_back(kthread);
  set_processes(s, std::move(all));
  const Diagnosis d = diagnose(s);
  VT_CHECK(d.culprit.has_value());
  VT_CHECK_EQ(d.culprit->v, 102);  // chrome at 500 MiB, not the 8 GiB kthread
}

VT_TEST(diagnose_kernel_d_state_does_not_fake_an_io_stall) {
  Snapshot s = fake_snapshot();
  std::vector<ProcessSample> all = (*s.processes)->all;
  all[3].state_char = 'D';  // the fake kernel thread
  set_processes(s, std::move(all));
  const Diagnosis d = diagnose(s);
  VT_CHECK(d.level == HealthLevel::Nominal);
}

VT_TEST(diagnose_user_d_state_is_an_io_stall) {
  Snapshot s = fake_snapshot();
  std::vector<ProcessSample> all = (*s.processes)->all;
  all[0].state_char = 'D';  // alpha
  set_processes(s, std::move(all));
  const Diagnosis d = diagnose(s);
  VT_CHECK(d.level == HealthLevel::Critical);
  VT_CHECK_EQ(d.label, std::string{"● DISK I/O STALL"});
  VT_CHECK(d.summary.find("task in D state") != std::string::npos);
  VT_CHECK(d.culprit.has_value());
  VT_CHECK_EQ(d.culprit->v, 101);
}

VT_TEST(diagnose_io_pressure_is_an_io_stall) {
  Snapshot s = fake_snapshot();
  set_pressure(s, 0.0, kIoPressureThreshold);
  const Diagnosis d = diagnose(s);
  VT_CHECK(d.label == "● DISK I/O STALL");
  VT_CHECK(d.summary.find("PSI io") != std::string::npos);
  // No task is in D state, so the banner must not claim one.
  VT_CHECK(d.summary.find("task in D state") == std::string::npos);
  VT_CHECK(d.culprit.has_value());
  VT_CHECK_EQ(d.culprit->v, 101);  // highest I/O among user tasks
}

VT_TEST(diagnose_thermal_warning_names_the_hottest_sensor) {
  Snapshot s = fake_snapshot();
  SensorSet sensors = *s.sensors;
  sensors.temps[0].celsius = 96.0;
  sensors.temps[0].hot = true;
  sensors.temps[1].hot = false;
  s.sensors = Metric<SensorSet>::ok(std::move(sensors), kFakeSource);
  const Diagnosis d = diagnose(s);
  VT_CHECK(d.level == HealthLevel::Warning);
  VT_CHECK_EQ(d.label, std::string{"● THERMAL THROTTLING"});
  VT_CHECK(d.summary.find("Package id 0 96.0°C") != std::string::npos);
  VT_CHECK(d.summary.find("top load alpha") != std::string::npos);
  VT_CHECK(d.culprit.has_value());
  VT_CHECK_EQ(d.culprit->v, 101);
}

VT_TEST(diagnose_thresholds_are_inclusive_and_exact) {
  {
    Snapshot s = fake_snapshot();
    set_pressure(s, kMemoryPressureThreshold - 0.01, 0.0);
    VT_CHECK(diagnose(s).level == HealthLevel::Nominal);
  }
  {
    Snapshot s = fake_snapshot();
    set_pressure(s, kMemoryPressureThreshold, 0.0);
    VT_CHECK(diagnose(s).label == "● MEMORY THRASHING");
  }
  {
    Snapshot s = fake_snapshot();
    MemSample mem = *s.mem;
    mem.swap_in_bps = kSwapInThresholdBps - 1.0;
    set_mem(s, mem);
    VT_CHECK(diagnose(s).level == HealthLevel::Nominal);
  }
  {
    Snapshot s = fake_snapshot();
    set_pressure(s, 0.0, kIoPressureThreshold - 0.01);
    VT_CHECK(diagnose(s).level == HealthLevel::Nominal);
  }
}

VT_TEST(diagnose_absent_sources_do_not_invent_pressure) {
  Snapshot s = fake_snapshot();
  s.pressure = Metric<PressureReading>::absent(Availability::NotExposed, kFakeSource);
  MemSample mem = *s.mem;
  mem.swap_in_bps = 0.0;
  set_mem(s, mem);
  const Diagnosis d = diagnose(s);
  VT_CHECK(d.level == HealthLevel::Nominal);
}

VT_TEST(diagnose_thermal_uses_hot_flag_not_only_temperature) {
  Snapshot s = fake_snapshot();
  SensorSet sensors = *s.sensors;
  sensors.temps[0].celsius = 99.0;
  sensors.temps[0].hot = false;  // below the reported critical ratio
  s.sensors = Metric<SensorSet>::ok(std::move(sensors), kFakeSource);
  VT_CHECK(diagnose(s).level == HealthLevel::Nominal);
}

VT_TEST(diagnose_with_no_evidence_is_unknown_not_nominal) {
  const Snapshot empty;
  const Diagnosis d = diagnose(empty);
  VT_CHECK(d.level == HealthLevel::Unknown);
  VT_CHECK_EQ(d.label, std::string{"● NO DATA"});
  VT_CHECK(d.reason.find("no health claim") != std::string::npos);
  VT_CHECK(!d.culprit.has_value());
}

VT_TEST(diagnose_flags_hypervisor_steal_when_high) {
  Snapshot s;
  CpuSample cpu;
  cpu.logical_cores = 4;
  cpu.total_percent = 50.0;
  cpu.steal_percent = 25.0;
  s.cpu = Metric<CpuSample>::ok(std::move(cpu), SourceId{"/proc/stat"});
  const Diagnosis warn = diagnose(s);
  VT_CHECK(warn.level == HealthLevel::Warning);
  VT_CHECK(warn.label.find("HYPERVISOR STEAL") != std::string::npos);

  CpuSample crit_cpu = *s.cpu;
  crit_cpu.steal_percent = 35.0;
  s.cpu = Metric<CpuSample>::ok(std::move(crit_cpu), SourceId{"/proc/stat"});
  const Diagnosis crit = diagnose(s);
  VT_CHECK(crit.level == HealthLevel::Critical);
}

VT_TEST(diagnose_flags_container_memory_pressure) {
  Snapshot s;
  MemSample mem;
  mem.total = Bytes{64ULL * 1024 * 1024 * 1024};
  mem.used = Bytes{8ULL * 1024 * 1024 * 1024};
  mem.available = Bytes{56ULL * 1024 * 1024 * 1024};
  mem.used_percent = 12.5;
  mem.cgroup_limit = Bytes{2ULL * 1024 * 1024 * 1024};
  mem.cgroup_used = Bytes{1900ULL * 1024 * 1024};
  s.mem = Metric<MemSample>::ok(std::move(mem), SourceId{"/proc/meminfo"});

  const Diagnosis d = diagnose(s);
  VT_CHECK(d.level == HealthLevel::Warning);
  VT_CHECK(d.label.find("CONTAINER MEMORY PRESSURE") != std::string::npos);
}
