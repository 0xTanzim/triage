#include <atomic>
#include <chrono>
#include <string>
#include <thread>
#include <vector>

#include "harness.hpp"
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

}  // namespace

VT_TEST(collect_populates_sections_on_this_host) {
  Baselines baselines;
  const auto s = collect(CollectOptions{}, baselines);
  VT_CHECK(s.system.available());
  VT_CHECK(!s.system->hostname.empty());
  VT_CHECK(s.cpu.available());
  VT_CHECK(!s.cpu->core_percent.empty());
  VT_CHECK(s.mem.available());
  VT_CHECK(s.mem->total.v > 0);
  VT_CHECK(s.disks.available());
  VT_CHECK(s.net.available());
  VT_CHECK(s.processes.available());
  VT_CHECK(s.processes->total > 0);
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

VT_TEST(top_processes_are_bounded) {
  Baselines baselines;
  CollectOptions options;
  options.top_processes = 5;
  const auto s = collect(options, baselines);
  VT_CHECK(s.processes.available());
  VT_CHECK(s.processes->top_cpu.size() <= 5);
  VT_CHECK(s.processes->top_mem.size() <= 5);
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
  Sampler sampler(SamplerOptions{10ms, 20ms, {}}, [release](Baselines&) {
    while (!release->load()) std::this_thread::sleep_for(2ms);
    return make_snapshot(3);
  });
  sampler.start();
  std::this_thread::sleep_for(50ms);
  const auto start = std::chrono::steady_clock::now();
  sampler.stop();
  const auto elapsed = std::chrono::steady_clock::now() - start;
  release->store(true);
  std::this_thread::sleep_for(50ms);
  VT_CHECK(elapsed < 2s);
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
  VT_CHECK(!snapshot.cpu->context_switches_per_sec.has_value());
  bool any_core_rate = false;
  for (const auto& core : snapshot.cpu->core_percent) {
    if (core.has_value()) any_core_rate = true;
  }
  VT_CHECK(!any_core_rate);
}
