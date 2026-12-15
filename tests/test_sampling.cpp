#include <atomic>
#include <chrono>
#include <map>
#include <set>
#include <string>
#include <thread>
#include <vector>

#include "harness.hpp"
#include "sampling/collect_internal.hpp"
#include "sampling/rates.hpp"
#include "sampling/sampler.hpp"

using namespace vt;
using namespace std::chrono_literals;

namespace {

Snapshot make_snapshot(std::uint64_t sequence) {
  Snapshot s;
  s.at = std::chrono::steady_clock::now();
  SystemInfo info;
  info.hostname = std::to_string(sequence);
  s.system = Metric<SystemInfo>::ok(std::move(info), SourceId{"test"});
  return s;
}

CpuTimes ticks(std::uint64_t busy, std::uint64_t idle) {
  CpuTimes t;
  t.user = busy;
  t.idle = idle;
  return t;
}

}  // namespace

VT_TEST(collect_populates_sections_on_this_host) {
  Baselines baselines;
  const auto s = collect(CollectOptions{}, baselines);
  VT_CHECK(s.system.available());
  VT_CHECK(!s.system->hostname.empty());
  VT_CHECK(s.cpu.available());
  VT_CHECK(!s.cpu->cores.empty());
  VT_CHECK(s.mem.available());
  VT_CHECK(s.mem->total.v > 0);
  VT_CHECK(s.disks.available());
  VT_CHECK(s.net.available());
  VT_CHECK(s.processes.available());
  VT_CHECK((*s.processes)->total > 0);
}

VT_TEST(second_collection_produces_rates) {
  Baselines baselines;
  (void)collect(CollectOptions{}, baselines);
  std::this_thread::sleep_for(60ms);
  const auto s = collect(CollectOptions{}, baselines);
  VT_CHECK(s.cpu.available());
  VT_CHECK(s.cpu->total_percent.has_value());
  VT_CHECK(*s.cpu->total_percent >= 0.0);
  VT_CHECK(*s.cpu->total_percent <= 100.0);
  VT_CHECK(s.window > 0ms);
}

VT_TEST(sampler_publishes_snapshots) {
  Sampler sampler(SamplerOptions{20ms, 100ms, {}},
                  [](Baselines&) { return make_snapshot(1); });
  sampler.start();
  std::this_thread::sleep_for(120ms);
  const auto latest = sampler.latest();
  sampler.stop();
  VT_CHECK(latest != nullptr);
  VT_CHECK(sampler.completed_ticks() > 0);
}

VT_TEST(sampler_skips_ticks_while_a_collection_overruns) {
  auto release = std::make_shared<std::atomic<bool>>(false);
  Sampler sampler(SamplerOptions{10ms, 20ms, {}}, [release](Baselines&) {
    while (!release->load()) std::this_thread::sleep_for(2ms);
    return make_snapshot(2);
  });
  sampler.start();
  std::this_thread::sleep_for(100ms);
  const auto skipped_during_block = sampler.skipped_ticks();
  const auto completed_during_block = sampler.completed_ticks();
  release->store(true);
  std::this_thread::sleep_for(100ms);
  const auto completed_after = sampler.completed_ticks();
  sampler.stop();

  VT_CHECK(skipped_during_block > 0);
  VT_CHECK(completed_after > completed_during_block);
}

VT_TEST(sampler_stops_cleanly_while_blocked) {
  auto release = std::make_shared<std::atomic<bool>>(false);
  Sampler sampler(SamplerOptions{10ms, 20ms, {}},
                  [release](Baselines&, const std::stop_token& st) {
                    while (!release->load() && !st.stop_requested()) {
                      std::this_thread::sleep_for(2ms);
                    }
                    return make_snapshot(3);
                  });
  sampler.start();
  std::this_thread::sleep_for(50ms);
  const auto start = std::chrono::steady_clock::now();
  sampler.stop();
  const auto elapsed = std::chrono::steady_clock::now() - start;
  release->store(true);
  VT_CHECK(elapsed < 2s);
}

VT_TEST(sampler_concurrent_demand_and_stop_tsan_stress) {
  Sampler sampler(SamplerOptions{5ms, 50ms, {}}, [](Baselines& b, const std::stop_token&) {
    return make_snapshot(b.collect_connections ? 10 : 1);
  });
  sampler.start();
  std::atomic<bool> done{false};
  std::jthread mutator([&] {
    for (int i = 0; i < 50 && !done.load(); ++i) {
      sampler.set_demand((i & 1) != 0, (i & 2) != 0, (i & 4) != 0);
      (void)sampler.latest();
      (void)sampler.stale();
      std::this_thread::sleep_for(1ms);
    }
  });
  std::this_thread::sleep_for(40ms);
  done.store(true);
  mutator.join();
  sampler.stop();
  VT_CHECK(sampler.completed_ticks() > 0);
}

VT_TEST(concurrent_readers_never_see_a_torn_snapshot) {
  Sampler sampler(SamplerOptions{5ms, 50ms, {}}, [](Baselines&) { return make_snapshot(4); });
  sampler.start();
  std::atomic<bool> stop{false};
  std::vector<std::thread> readers;
  for (int i = 0; i < 4; ++i) {
    readers.emplace_back([&] {
      while (!stop.load()) {
        const auto snapshot = sampler.latest();
        if (snapshot && snapshot->system.available()) {
          VT_CHECK(!snapshot->system->hostname.empty());
        }
      }
    });
  }
  std::this_thread::sleep_for(150ms);
  stop.store(true);
  for (auto& t : readers) t.join();
  sampler.stop();
}

VT_TEST(rate_maths_rejects_reset_and_zero_window) {
  const auto normal = vt::compute_rate(100, 200, 1.0);
  VT_CHECK(normal.has_value());
  VT_CHECK_EQ(*normal, 100.0);
  VT_CHECK(!vt::compute_rate(200, 100, 1.0).has_value());  // counter reset
  VT_CHECK(!vt::compute_rate(100, 200, 0.0).has_value());  // no time passed
  VT_CHECK(!vt::compute_rate(100, 200, -1.0).has_value());
}

VT_TEST(a_suspend_sized_gap_invalidates_rates) {
  Baselines baselines;
  (void)collect(CollectOptions{}, baselines);
  baselines.at = std::chrono::steady_clock::now() - std::chrono::seconds{12};
  const auto snapshot = collect(CollectOptions{}, baselines);
  VT_CHECK(snapshot.cpu.available());
  VT_CHECK(!snapshot.cpu->total_percent.has_value());
  bool any_core_rate = false;
  for (const auto& core : snapshot.cpu->cores) {
    if (core.percent.has_value()) any_core_rate = true;
  }
  VT_CHECK(!any_core_rate);
}

VT_TEST(core_samples_preserve_sparse_indices_and_hotplug) {
  CpuStat previous;
  previous.cores = {{0, CpuTimes{}}, {1, CpuTimes{}}, {3, CpuTimes{}}};
  CpuStat current;
  current.cores = {{0, ticks(50, 50)}, {2, ticks(25, 75)}, {3, ticks(100, 0)}};

  const auto cores = build_core_samples(current, &previous, nullptr, nullptr, nullptr, false);
  VT_CHECK_EQ(cores.size(), std::size_t{3});
  VT_CHECK_EQ(cores[0].index, 0);
  VT_CHECK_EQ(cores[1].index, 2);  // sparse: not relabelled 1
  VT_CHECK_EQ(cores[2].index, 3);
  VT_CHECK(cores[0].percent.has_value());
  VT_CHECK_NEAR(*cores[0].percent, 50.0, 1e-9);
  VT_CHECK(!cores[1].percent.has_value());  // added since the last sample
  VT_CHECK(cores[2].percent.has_value());
  VT_CHECK_NEAR(*cores[2].percent, 100.0, 1e-9);

  CpuStat removed;
  removed.cores = {{0, ticks(60, 40)}, {1, ticks(60, 40)}};
  const auto after = build_core_samples(removed, &current, nullptr, nullptr, nullptr, false);
  VT_CHECK_EQ(after.size(), std::size_t{2});
  VT_CHECK_EQ(after[0].index, 0);
  VT_CHECK_EQ(after[1].index, 1);
}

VT_TEST(core_samples_attach_topology_by_kernel_index) {
  CpuStat current;
  current.cores = {{0, ticks(10, 90)}, {2, ticks(20, 80)}, {4, ticks(30, 70)}};
  CpuInfo info;
  info.cores = {CpuInfoCore{0, 0, 0, 2400.0}, CpuInfoCore{2, 1, 3, 2200.0},
                CpuInfoCore{4, 1, 4, 2000.0}};
  const std::map<int, int> numa{{0, 0}, {2, 0}, {4, 1}};
  const std::set<int> cpuset{0, 4};

  const auto cores =
      build_core_samples(current, nullptr, &info, &numa, &cpuset, true);
  VT_CHECK_EQ(cores.size(), std::size_t{3});
  VT_CHECK(cores[1].package_id.has_value());
  VT_CHECK_EQ(*cores[1].package_id, 1);
  VT_CHECK_EQ(*cores[1].core_id, 3);
  VT_CHECK_NEAR(*cores[1].mhz, 2200.0, 1e-9);
  VT_CHECK_EQ(*cores[1].numa_node, 0);
  VT_CHECK(!cores[1].in_cpuset);  // 2 is outside the fixture set
  VT_CHECK(cores[0].in_cpuset);
  VT_CHECK_EQ(*cores[2].numa_node, 1);

  // Without a known cpuset no core is marked as excluded.
  const auto unknown = build_core_samples(current, nullptr, &info, &numa, &cpuset, false);
  for (const auto& core : unknown) VT_CHECK(core.in_cpuset);

  // Without topology the indices still come from the kernel, and nothing is
  // invented for package/core.
  const auto bare = build_core_samples(current, nullptr, nullptr, nullptr, nullptr, false);
  VT_CHECK_EQ(bare[1].index, 2);
  VT_CHECK(!bare[1].package_id.has_value());
  VT_CHECK(!bare[1].mhz.has_value());
}

VT_TEST(frequency_source_policy_respects_the_probe_budget) {
  VT_CHECK(choose_frequency_source(true, 120.0, false) == FrequencySource::Sysfs);
  VT_CHECK(choose_frequency_source(true, 500.0, false) == FrequencySource::Sysfs);
  VT_CHECK(choose_frequency_source(true, 501.0, true) == FrequencySource::CpuInfo);
  VT_CHECK(choose_frequency_source(true, 900.0, false) == FrequencySource::None);
  VT_CHECK(choose_frequency_source(false, 0.0, true) == FrequencySource::CpuInfo);
  VT_CHECK(choose_frequency_source(false, 0.0, false) == FrequencySource::None);
}

VT_TEST(collect_details_not_doubled_and_live_ports_respects_demand) {
  Baselines baselines;
  baselines.need_live_ports = false;
  baselines.collect_connections = false;
  CollectOptions options;
  options.include_sensors = false;
  options.process_detail_period = std::chrono::seconds{30};

  const Snapshot s1 = collect(options, baselines);
  VT_CHECK(s1.processes.available());
  VT_CHECK(baselines.process_details_at != std::chrono::steady_clock::time_point{});
  VT_CHECK(!baselines.ports_built_live);
  const auto first_details_at = baselines.process_details_at;

  const Snapshot s2 = collect(options, baselines);
  VT_CHECK(s2.processes.available());
  VT_CHECK(baselines.process_details_at == first_details_at);
  VT_CHECK(!baselines.ports_built_live);

  baselines.need_live_ports = true;
  const Snapshot s3 = collect(options, baselines);
  VT_CHECK(s3.ports.available());
  VT_CHECK(baselines.ports_built_live);
}

VT_TEST(sampler_retire_and_single_thread_staleness) {
  auto release = std::make_shared<std::atomic<bool>>(false);
  Sampler sampler(SamplerOptions{10ms, 20ms, {}}, [release](Baselines&) {
    while (!release->load()) std::this_thread::sleep_for(2ms);
    return make_snapshot(5);
  });
  sampler.start();
  std::this_thread::sleep_for(50ms);
  VT_CHECK(sampler.stale());
  VT_CHECK(sampler.skipped_ticks() > 0);
  release->store(true);
  std::this_thread::sleep_for(50ms);
  auto snap = sampler.latest();
  VT_CHECK(snap != nullptr);
  sampler.retire(std::move(snap));
  std::this_thread::sleep_for(30ms);
  sampler.stop();
  VT_CHECK(sampler.completed_ticks() > 0);
}

VT_TEST(process_tier_fires_without_quantized_drift_on_jitter) {
  Baselines baselines;
  baselines.need_live_ports = false;
  CollectOptions options;
  options.include_sensors = false;
  options.process_period = std::chrono::milliseconds{5000};

  const Snapshot s1 = collect(options, baselines);
  VT_CHECK(s1.processes.available());
  // Simulate 4ms collection jitter so elapsed is 4996ms at the 5s tick.
  baselines.processes_at = std::chrono::steady_clock::now() - std::chrono::milliseconds{4996};
  const auto prev_at = baselines.processes_at;
  const Snapshot s2 = collect(options, baselines);
  VT_CHECK(s2.processes.available());
  VT_CHECK(baselines.processes_at > prev_at);
}

VT_TEST(tier_period_slack_contract) {
  using vt::collect_internal::tier_period;
  VT_CHECK_EQ(tier_period(0ms), 0ms);
  VT_CHECK_EQ(tier_period(1000ms), 1000ms);
  VT_CHECK_EQ(tier_period(1999ms), 1999ms);
  VT_CHECK_EQ(tier_period(2000ms), 1750ms);
  VT_CHECK_EQ(tier_period(5000ms), 4750ms);
  VT_CHECK_EQ(tier_period(30000ms), 29750ms);
}
