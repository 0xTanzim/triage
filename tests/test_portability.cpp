// Portability: the arithmetic that depends on platform constants must produce
// the same logical result when those constants change.
#include <cmath>
#include <cstdint>

#include "harness.hpp"
#include "parsers/tokenize.hpp"
#include "sampling/snapshot.hpp"

using namespace vt;

namespace {

linux_sources::ProcessRecord make_record(std::int64_t rss_pages, std::uint64_t utime,
                                         std::uint64_t stime) {
  linux_sources::ProcessRecord record;
  record.stat.pid = Pid{4242};
  record.stat.comm = "probe";
  record.stat.state = 'R';
  record.stat.utime = utime;
  record.stat.stime = stime;
  record.stat.rss_pages = rss_pages;
  record.stat.num_threads = 1;
  record.stat.starttime = 99;
  return record;
}

}  // namespace

VT_TEST(rss_uses_the_injected_page_size) {
  for (const long page : {4096L, 16384L, 65536L}) {
    const auto sample =
        make_process_sample(make_record(100, 0, 0), std::nullopt, 0.0, 100, page);
    VT_CHECK_EQ(sample.rss.v, static_cast<std::uint64_t>(100) * static_cast<std::uint64_t>(page));
  }
}

VT_TEST(cpu_percent_uses_the_injected_clock_ticks) {
  const auto record = make_record(0, 100, 100);  // 200 ticks since the baseline
  const auto fast = make_process_sample(record, 0, 1.0, 100, 4096);
  VT_CHECK(fast.cpu_percent.has_value());
  VT_CHECK(std::abs(*fast.cpu_percent - 200.0) < 1e-9);

  const auto slow = make_process_sample(record, 0, 1.0, 250, 4096);
  VT_CHECK(slow.cpu_percent.has_value());
  VT_CHECK(std::abs(*slow.cpu_percent - 80.0) < 1e-9);
}

VT_TEST(no_rate_is_invented_without_a_usable_window) {
  const auto record = make_record(10, 500, 500);
  VT_CHECK(!make_process_sample(record, std::nullopt, 5.0, 100, 4096).cpu_percent.has_value());
  VT_CHECK(!make_process_sample(record, 400, 0.0, 100, 4096).cpu_percent.has_value());
  VT_CHECK(!make_process_sample(record, 1200, 5.0, 100, 4096).cpu_percent.has_value());  // reset
}

VT_TEST(counters_wider_than_thirty_two_bits_survive) {
  constexpr std::uint64_t big = 5'000'000'000ULL;  // beyond a 32-bit long
  const auto record = make_record(1, big, 0);
  const auto sample = make_process_sample(record, big - 100, 1.0, 100, 4096);
  VT_CHECK(sample.cpu_percent.has_value());
  VT_CHECK(std::abs(*sample.cpu_percent - 100.0) < 1e-9);
}

VT_TEST(parse_u64_accepts_values_beyond_a_signed_32_bit_long) {
  VT_CHECK_EQ(parse_u64("4294967296").value_or(0), 4294967296ULL);
  VT_CHECK_EQ(parse_u64("18446744073709551615").value_or(0), 18446744073709551615ULL);
  VT_CHECK(!parse_u64("-1").has_value());
  VT_CHECK(!parse_u64("12x").has_value());
}

VT_TEST(page_size_and_clock_ticks_can_be_injected_into_collection) {
  CollectOptions options;
  options.page_size = 16384;
  options.clock_ticks = 250;
  options.include_sensors = false;
  options.process_period = std::chrono::milliseconds{0};  // every tick
  Baselines baselines;
  const auto first = collect(options, baselines);
  VT_CHECK(first.processes.available());
  const auto second = collect(options, baselines);
  VT_CHECK(second.processes.available());
  // The collection ran with the injected constants without failing.
  VT_CHECK(second.processes->total > 0);
}
