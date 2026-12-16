#include <algorithm>
#include <atomic>
#include <deque>
#include <unordered_map>
#include <chrono>
#include <cstdint>
#include <limits>
#include <new>
#include <map>
#include <set>
#include <string>
#include <thread>
#include <vector>

#include "harness.hpp"
#include "app/history.hpp"
#include "sampling/arena.hpp"
#include "sampling/collect_internal.hpp"
#include "sampling/footprint.hpp"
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

}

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
  VT_CHECK(!vt::compute_rate(200, 100, 1.0).has_value());
  VT_CHECK(!vt::compute_rate(100, 200, 0.0).has_value());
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
  VT_CHECK_EQ(cores[1].index, 2);
  VT_CHECK_EQ(cores[2].index, 3);
  VT_CHECK(cores[0].percent.has_value());
  VT_CHECK_NEAR(*cores[0].percent, 50.0, 1e-9);
  VT_CHECK(!cores[1].percent.has_value());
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
  VT_CHECK(!cores[1].in_cpuset);
  VT_CHECK(cores[0].in_cpuset);
  VT_CHECK_EQ(*cores[2].numa_node, 1);

  const auto unknown = build_core_samples(current, nullptr, &info, &numa, &cpuset, false);
  for (const auto& core : unknown) VT_CHECK(core.in_cpuset);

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

  baselines.processes_at = std::chrono::steady_clock::now() - std::chrono::milliseconds{4996};
  const auto prev_at = baselines.processes_at;
  const Snapshot s2 = collect(options, baselines);
  VT_CHECK(s2.processes.available());
  VT_CHECK(baselines.processes_at > prev_at);
}

VT_TEST(tier_period_slack_contract) {
  using vt::collect_internal::tier_due;
  using vt::collect_internal::tier_period;
  VT_CHECK_EQ(tier_period(0ms), 0ms);
  VT_CHECK_EQ(tier_period(1000ms), 1000ms);
  VT_CHECK_EQ(tier_period(1999ms), 1999ms);
  VT_CHECK_EQ(tier_period(2000ms), 1750ms);
  VT_CHECK_EQ(tier_period(5000ms), 4750ms);
  VT_CHECK_EQ(tier_period(30000ms), 29750ms);
  const auto now = std::chrono::steady_clock::now();
  VT_CHECK(tier_due(0ms, now, now));
  VT_CHECK(tier_due(-1ms, now, now));
  VT_CHECK(!tier_due(5000ms, now - 4749ms, now));
  VT_CHECK(tier_due(5000ms, now - 4750ms, now));
  VT_CHECK(!tier_due(1000ms, now - 999ms, now));
  VT_CHECK(tier_due(1000ms, now - 1000ms, now));
  VT_CHECK(tier_due(5000ms, std::chrono::steady_clock::time_point{}, now));
}

VT_TEST(bump_arena_alignment_disjoint_and_stable) {
  BumpArena arena;
  struct Region {
    const std::byte* ptr;
    std::size_t size;
    unsigned char fill;
  };
  std::vector<Region> regions;
  std::uint64_t state = 0xabcdef0123456789ull;
  const auto rnd = [&]() {
    state = state * 6364136223846793005ull + 1442695040888963407ull;
    return state >> 33;
  };
  const std::size_t aligns[] = {1, 2, 4, 8, 16, 32, 64};
  for (int i = 0; i < 300; ++i) {
    const std::size_t size = 1 + (rnd() % 300);
    const std::size_t align = aligns[rnd() % 7];
    auto* ptr = static_cast<std::byte*>(arena.allocate(size, align));
    VT_CHECK(reinterpret_cast<std::uintptr_t>(ptr) % align == 0);
    const auto fill = static_cast<unsigned char>(i % 251 + 1);
    for (std::size_t b = 0; b < size; ++b) ptr[b] = static_cast<std::byte>(fill);
    regions.push_back(Region{ptr, size, fill});
    if (i == 150) {
      auto* big = arena.allocate_array<std::byte>(50000);
      big[0] = std::byte{0xAB};
      big[49999] = std::byte{0xCD};
      regions.push_back(Region{big, 50000, 0});
    }
  }
  VT_CHECK(arena.block_count() >= 2);
  std::vector<Region> sorted = regions;
  std::sort(sorted.begin(), sorted.end(),
            [](const Region& a, const Region& b) { return a.ptr < b.ptr; });
  for (std::size_t i = 1; i < sorted.size(); ++i) {
    VT_CHECK(sorted[i - 1].ptr + sorted[i - 1].size <= sorted[i].ptr);
  }
  for (const auto& region : regions) {
    if (region.fill == 0) continue;
    for (std::size_t b = 0; b < region.size; ++b) {
      VT_CHECK(region.ptr[b] == static_cast<std::byte>(region.fill));
    }
  }
}

VT_TEST(bump_arena_reset_reuses_retained_capacity) {
  BumpArena arena;
  auto* first = arena.allocate_array<std::uint64_t>(8);
  first[0] = 42;
  const std::size_t cap = arena.capacity();
  arena.reset();
  VT_CHECK_EQ(arena.capacity(), cap);
  auto* again = arena.allocate_array<std::uint64_t>(8);
  VT_CHECK_EQ(static_cast<void*>(again), static_cast<void*>(first));
  again[0] = 43;
  VT_CHECK_EQ(first[0], 43ull);
}

VT_TEST(bump_arena_overflow_throws_and_recovers) {
  BumpArena arena;
  bool threw = false;
  try {
    (void)arena.allocate(std::numeric_limits<std::size_t>::max() - 8, 16);
  } catch (const std::bad_alloc&) {
    threw = true;
  }
  VT_CHECK(threw);
  threw = false;
  try {
    (void)arena.allocate_array<std::uint64_t>(std::numeric_limits<std::size_t>::max() / 2);
  } catch (const std::bad_alloc&) {
    threw = true;
  }
  VT_CHECK(threw);
  auto* ptr = arena.allocate_array<std::uint64_t>(4);
  VT_CHECK(ptr != nullptr);
  ptr[0] = 7;
  VT_CHECK_EQ(ptr[0], 7ull);
}

VT_TEST(bump_arena_zero_and_large_allocations) {
  BumpArena arena;
  auto* zero = arena.allocate_array<std::uint64_t>(0);
  VT_CHECK(zero != nullptr);
  auto* big = arena.allocate_array<std::byte>(1u << 20);
  big[0] = std::byte{1};
  big[(1u << 20) - 1] = std::byte{2};
  VT_CHECK(big[0] == std::byte{1});
  VT_CHECK(big[(1u << 20) - 1] == std::byte{2});
  VT_CHECK(arena.block_count() >= 2);
}

VT_TEST(arena_hash_map_matches_unordered_map_oracle) {
  BumpArena arena;
  ArenaHashMap<std::uint64_t, std::uint64_t> map;
  map.init(arena, 8192);
  std::unordered_map<std::uint64_t, std::uint64_t> oracle;
  std::uint64_t state = 0x0badf00ddeadbeefull;
  const auto rnd = [&]() {
    state = state * 6364136223846793005ull + 1442695040888963407ull;
    return state >> 33;
  };
  for (int iter = 0; iter < 20000; ++iter) {
    const std::uint64_t key = rnd() % 5000;
    const std::uint64_t value = rnd();
    map.insert_or_assign(key, value);
    oracle[key] = value;
    if (iter % 1000 == 999) {
      VT_CHECK_EQ(map.size(), oracle.size());
      for (const auto& [k, v] : oracle) {
        const std::uint64_t* found = map.find(k);
        VT_CHECK(found != nullptr);
        VT_CHECK_EQ(*found, v);
      }
      VT_CHECK(map.find(999999ull) == nullptr);
    }
  }
  VT_CHECK_EQ(map.size(), oracle.size());
}

VT_TEST(arena_hash_map_clear_swap_and_full) {
  BumpArena arena;
  ArenaHashMap<std::uint64_t, std::int32_t> a;
  ArenaHashMap<std::uint64_t, std::int32_t> b;
  a.init(arena, 4);
  b.init(arena, 4);
  a.insert_or_assign(1, 10);
  b.insert_or_assign(2, 20);
  a.swap(b);
  VT_CHECK(a.find(2) != nullptr && *a.find(2) == 20);
  VT_CHECK(a.find(1) == nullptr);
  VT_CHECK(b.find(1) != nullptr && *b.find(1) == 10);
  a.clear();
  VT_CHECK_EQ(a.size(), std::size_t{0});
  VT_CHECK(a.find(2) == nullptr);
  a.insert_or_assign(3, 30);
  VT_CHECK(a.find(3) != nullptr && *a.find(3) == 30);

  BumpArena small_arena;
  ArenaHashMap<std::uint64_t, std::uint64_t> full;
  full.init(small_arena, 1);
  for (std::uint64_t i = 0; i < 16; ++i) full.insert_or_assign(i, i * 10);
  bool threw = false;
  try {
    full.insert_or_assign(999, 1);
  } catch (const std::bad_alloc&) {
    threw = true;
  }
  VT_CHECK(threw);
  VT_CHECK(full.find(999) == nullptr);
  full.insert_or_assign(3, 33);
  VT_CHECK(full.find(3) != nullptr && *full.find(3) == 33);
}

VT_TEST(published_collect_snapshot_is_not_mutated_by_next_collect) {
  Baselines baselines;
  CollectOptions options;
  options.include_sensors = false;
  const Snapshot s1 = collect(options, baselines);
  VT_CHECK(s1.system.available());
  VT_CHECK(s1.processes.available());
  const std::string hostname = s1.system->hostname;
  const std::size_t total = (*s1.processes)->total;
  std::this_thread::sleep_for(60ms);
  const Snapshot s2 = collect(options, baselines);
  VT_CHECK(s2.system.available());
  VT_CHECK_EQ(s1.system->hostname, hostname);
  VT_CHECK_EQ((*s1.processes)->total, total);
}

VT_TEST(retired_snapshot_stays_intact_while_sampler_continues) {
  std::atomic<std::uint64_t> sequence{0};
  Sampler sampler(SamplerOptions{15ms, 100ms, {}},
                  [&sequence](Baselines&) { return make_snapshot(++sequence); });
  sampler.start();
  std::this_thread::sleep_for(80ms);
  auto retained = sampler.latest();
  VT_CHECK(retained != nullptr);
  const std::string seen = retained->system->hostname;
  auto keep = retained;
  sampler.retire(std::move(retained));
  std::this_thread::sleep_for(120ms);
  sampler.stop();
  VT_CHECK_EQ(keep->system->hostname, seen);
}

VT_TEST(history_ring_matches_deque_oracle) {
  const std::size_t capacities[] = {0, 1, 2, 5, 60};
  for (const std::size_t cap : capacities) {
    History history(cap);
    std::deque<double> oracle;
    std::uint64_t state = 0x51ab3f9e12345678ull + cap;
    const auto rnd = [&]() {
      state = state * 6364136223846793005ull + 1442695040888963407ull;
      return state >> 33;
    };
    for (int iter = 0; iter < 5000; ++iter) {
      if (rnd() % 11 == 0) {
        history.clear();
        oracle.clear();
      } else {
        const double value = static_cast<double>(iter);
        history.push(value);
        if (cap > 0) {
          oracle.push_back(value);
          while (oracle.size() > cap) oracle.pop_front();
        }
      }
      VT_CHECK_EQ(history.capacity(), cap);
      VT_CHECK_EQ(history.size(), oracle.size());
      const auto values = history.values();
      VT_CHECK_EQ(values.size(), oracle.size());
      std::size_t i = 0;
      for (const double expected : oracle) {
        VT_CHECK_EQ(values[i], expected);
        ++i;
      }
    }
  }
}

VT_TEST(collect_io_demand_skips_and_rebaselines_without_spike) {
  Baselines baselines;
  CollectOptions options;
  options.include_sensors = false;
  options.process_period = 0ms;
  baselines.collect_io = false;
  const auto any_io = [](const Snapshot& s) {
    if (!s.processes.available()) return false;
    for (const auto& p : (*s.processes)->all) {
      if (p.io_bps.has_value()) return true;
    }
    return false;
  };
  const auto s1 = collect(options, baselines);
  VT_CHECK(s1.processes.available());
  VT_CHECK(!any_io(s1));
  baselines.collect_io = true;
  std::this_thread::sleep_for(60ms);
  const auto s2 = collect(options, baselines);
  VT_CHECK(s2.processes.available());
  VT_CHECK(!any_io(s2));
  std::this_thread::sleep_for(60ms);
  const auto s3 = collect(options, baselines);
  VT_CHECK(s3.processes.available());
  VT_CHECK(any_io(s3));
}

VT_TEST(snapshot_ring_cap_eviction_and_replay_clamp) {
  const auto snap = [](int v) { return std::make_shared<const int>(v); };
  SnapshotRing<int> ring{3};
  VT_CHECK(ring.empty());
  VT_CHECK(ring.from_back(0) == nullptr);
  VT_CHECK(ring.push(snap(1)).empty());
  VT_CHECK(ring.push(snap(2)).empty());
  VT_CHECK(ring.push(snap(3)).empty());
  VT_CHECK_EQ(ring.size(), std::size_t{3});
  const auto evicted = ring.push(snap(4));
  VT_CHECK_EQ(evicted.size(), std::size_t{1});
  VT_CHECK(evicted.front() != nullptr && *evicted.front() == 1);
  VT_CHECK_EQ(ring.size(), std::size_t{3});
  VT_CHECK(*ring.from_back(0) == 4);
  VT_CHECK(*ring.from_back(2) == 2);
  VT_CHECK(*ring.from_back(999) == 2);
  const auto evicted2 = ring.push(snap(5));
  VT_CHECK_EQ(evicted2.size(), std::size_t{1});
  VT_CHECK(evicted2.front() != nullptr && *evicted2.front() == 2);
  VT_CHECK(*ring.from_back(999) == 3);

  SnapshotRing<int> zero{0};
  VT_CHECK_EQ(zero.capacity(), std::size_t{1});
  VT_CHECK(zero.push(snap(7)).empty());
  const auto evicted3 = zero.push(snap(8));
  VT_CHECK_EQ(evicted3.size(), std::size_t{1});
  VT_CHECK(evicted3.front() != nullptr && *evicted3.front() == 7);
  VT_CHECK_EQ(zero.size(), std::size_t{1});
  VT_CHECK(*zero.from_back(5) == 8);
}

VT_TEST(snapshot_ring_byte_budget_evicts_oldest_and_keeps_newest) {
  const auto snap = [](int v) { return std::make_shared<const int>(v); };
  SnapshotRing<int> ring{10, 100};
  VT_CHECK(ring.push(snap(1), 60).empty());
  VT_CHECK_EQ(ring.retained_bytes(), std::size_t{60});
  const auto first = ring.push(snap(2), 60);
  VT_CHECK_EQ(first.size(), std::size_t{1});
  VT_CHECK(first.front() != nullptr && *first.front() == 1);
  VT_CHECK_EQ(ring.retained_bytes(), std::size_t{60});
  VT_CHECK_EQ(ring.size(), std::size_t{1});
  VT_CHECK(*ring.from_back(0) == 2);

  const auto over = ring.push(snap(3), 500);
  VT_CHECK_EQ(over.size(), std::size_t{1});
  VT_CHECK(over.front() != nullptr && *over.front() == 2);
  VT_CHECK_EQ(ring.size(), std::size_t{1});
  VT_CHECK_EQ(ring.retained_bytes(), std::size_t{500});
  VT_CHECK(*ring.from_back(0) == 3);
  VT_CHECK(*ring.from_back(99) == 3);

  SnapshotRing<int> cap_first{2, 1000};
  VT_CHECK(cap_first.push(snap(1), 10).empty());
  VT_CHECK(cap_first.push(snap(2), 10).empty());
  const auto third = cap_first.push(snap(3), 10);
  VT_CHECK_EQ(third.size(), std::size_t{1});
  VT_CHECK(third.front() != nullptr && *third.front() == 1);
  VT_CHECK_EQ(cap_first.retained_bytes(), std::size_t{20});
  VT_CHECK_EQ(cap_first.size(), std::size_t{2});
}

VT_TEST(snapshot_footprint_counts_process_and_port_storage) {
  Snapshot empty;
  const std::size_t base = footprint_bytes(empty);
  VT_CHECK(base >= sizeof(Snapshot));

  Snapshot loaded;
  ProcessSummary summary;
  summary.all.resize(1000);
  summary.all.front().name = std::string(64, 'x');
  loaded.processes = Metric<std::shared_ptr<const ProcessSummary>>::ok(
      std::make_shared<const ProcessSummary>(std::move(summary)), SourceId{"/proc"});
  const std::size_t with_processes = footprint_bytes(loaded);
  VT_CHECK(with_processes >= base + 1000 * sizeof(ProcessSample) + 64);
  VT_CHECK(with_processes <= base + sizeof(ProcessSummary) + 1000 * sizeof(ProcessSample) + 128);

  Snapshot ported;
  std::vector<PortSample> ports(3);
  ports.front().cmdline = std::string(4096, 'c');
  ported.ports = Metric<std::shared_ptr<const PortTable>>::ok(
      std::make_shared<const PortTable>(std::move(ports)), SourceId{"/proc/net/tcp"});
  const std::size_t with_ports = footprint_bytes(ported);
  VT_CHECK(with_ports >= base + 3 * sizeof(PortSample) + 4096);
  VT_CHECK(with_ports <= base + 3 * sizeof(PortSample) + 8192);
  VT_CHECK(with_ports > base);
}

VT_TEST(sampler_stale_clears_after_fast_collect_and_retire_null_is_noop) {
  std::atomic<int> calls{0};
  Sampler sampler(SamplerOptions{15ms, 25ms, {}}, [&calls](Baselines&) {
    if (++calls == 1) std::this_thread::sleep_for(60ms);
    return make_snapshot(7);
  });
  sampler.retire(nullptr);
  VT_CHECK(!sampler.stale());
  sampler.start();
  bool saw_stale = false;
  bool saw_clear = false;
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds{3};
  while (std::chrono::steady_clock::now() < deadline && !saw_clear) {
    if (sampler.stale()) {
      saw_stale = true;
    } else if (saw_stale && sampler.latest() != nullptr) {
      saw_clear = true;
    }
    std::this_thread::sleep_for(1ms);
  }
  sampler.stop();
  VT_CHECK(saw_stale);
  VT_CHECK(saw_clear);
  VT_CHECK(sampler.completed_ticks() >= 2);
}
