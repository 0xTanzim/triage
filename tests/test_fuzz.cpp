// Deterministic fuzz harness: every parser must return Ok or ParseFailure for
// any byte sequence, never crash, never throw, never read out of bounds.
#include <charconv>
#include <cstdlib>
#include <cstring>
#include <random>
#include <string>
#include <vector>

#include "fixtures.hpp"
#include "harness.hpp"
#include "parsers/linux.hpp"

using namespace vt;
using namespace vt::parsers;

namespace {

std::size_t iterations() {
  if (const char* env = std::getenv("VT_FUZZ_ITERS")) {
    std::size_t value = 0;
    const auto* end = env + std::strlen(env);
    const auto parsed = std::from_chars(env, end, value);
    if (parsed.ec == std::errc{}) return value;
  }
  return 20'000;
}

std::string random_bytes(std::mt19937_64& rng) {
  static constexpr char alphabet[] =
      "0123456789 \t\n()[]:/\\-._abcpuidxetmswlro=Nab";
  std::uniform_int_distribution<std::size_t> len_dist(0, 512);
  std::uniform_int_distribution<std::size_t> char_dist(0, sizeof(alphabet) - 2);
  std::string s(len_dist(rng), 'x');
  for (auto& c : s) c = alphabet[char_dist(rng)];
  return s;
}

std::string mutated(std::mt19937_64& rng, const std::string& base) {
  std::string s = base;
  std::uniform_int_distribution<int> op_dist(0, 2);
  std::uniform_int_distribution<int> byte_dist(32, 126);
  const int ops = static_cast<int>(rng() % 4);
  for (int i = 0; i < ops && !s.empty(); ++i) {
    const std::size_t pos = rng() % s.size();
    switch (op_dist(rng)) {
      case 0: s[pos] = static_cast<char>(byte_dist(rng)); break;
      case 1: s.erase(pos, 1); break;
      default: s.insert(pos, 1, static_cast<char>(byte_dist(rng))); break;
    }
  }
  return s;
}

void invoke_all(const std::string& input) {
  const std::string_view v{input};
  (void)parse_proc_stat(v);
  (void)parse_meminfo(v);
  (void)parse_loadavg(v);
  (void)parse_uptime_seconds(v);
  (void)parse_os_release(v);
  (void)parse_mountinfo(v);
  (void)parse_diskstats(v);
  (void)parse_net_dev(v);
  (void)parse_proc_pid_stat(Pid{1}, v);
  (void)parse_proc_pid_status(v);
}

}  // namespace

VT_TEST(parsers_survive_random_input) {
  std::mt19937_64 rng(0xC0FFEE);
  const std::size_t n = iterations();
  for (std::size_t i = 0; i < n; ++i) {
    try {
      invoke_all(random_bytes(rng));
    } catch (...) {
      VT_FAIL_AT("parser threw on random input", __FILE__, __LINE__);
    }
  }
}

VT_TEST(parsers_survive_mutated_fixtures) {
  std::mt19937_64 rng(0xBADF00D);
  const std::vector<std::string> fixtures = {
      "proc_stat_8cpu.txt", "meminfo.txt", "loadavg.txt", "os_release.txt",
      "mountinfo.txt", "diskstats.txt", "net_dev.txt", "pid_stat_paren.txt",
      "pid_status.txt"};
  std::vector<std::string> bases;
  for (const auto& f : fixtures) bases.push_back(read_fixture(f));
  const std::size_t n = iterations();
  for (std::size_t i = 0; i < n; ++i) {
    const auto& base = bases[rng() % bases.size()];
    try {
      invoke_all(mutated(rng, base));
    } catch (...) {
      VT_FAIL_AT("parser threw on mutated fixture", __FILE__, __LINE__);
    }
  }
}
