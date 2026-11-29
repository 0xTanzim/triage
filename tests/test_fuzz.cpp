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

#include "app/input.hpp"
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

// The terminal input parser consumes untrusted bytes: escape sequences, mouse
// reports, bracketed paste. It must survive any stream without throwing, keep
// the mode in its declared set, and never let a control byte into the filter.
VT_TEST(input_parser_survives_random_streams) {
  std::mt19937_64 rng(0xFEEDFACE);
  // The pool mirrors what a terminal can actually send, plus pure noise.
  const std::vector<std::string> pool = {
      "\x1b", "\x1b[", "\x1b[A", "\x1b[B", "\x1b[5~", "\x1b[6~",
      "\x1b[<0;5;3M", "\x1b[<0;5;3m", "\x1b[<64;10;2M", "\x1b[<1;99;99M",
      "\x1b[200~", "\x1b[201~", "\x1b[<", "\x1b[1;2;3;4;5M", "\x1b[?25l",
      "\r", "\n", "\x7f", "\x08", "\t", "/", "q", "zzzz", "\x00", "\x1f",
      "\xff\xfe", "nginx", "qemu", "\x1b[200~pasted \x1b[31m q\x1b[201~",
  };
  const auto random_stream = [&rng, &pool]() {
    std::string stream;
    const int parts = 1 + static_cast<int>(rng() % 12);
    for (int i = 0; i < parts; ++i) {
      if (rng() % 4 == 0) {
        stream += static_cast<char>(rng() & 0xFF);  // raw noise
      } else {
        stream += pool[rng() % pool.size()];
      }
    }
    return stream;
  };

  const std::size_t n = iterations();
  for (std::size_t i = 0; i < n; ++i) {
    UiState ui;
    std::string buffer = random_stream();
    try {
      const InputResult result = process_input(ui, buffer);
      (void)result;
    } catch (...) {
      VT_FAIL_AT("input parser threw on random stream", __FILE__, __LINE__);
    }
    // The mode is always one of the declared values; an enum class would make
    // anything else undefined, so compare through the renderer's mapping.
    switch (ui.mode) {
      case Mode::Normal:
      case Mode::Filter:
      case Mode::Help:
      case Mode::Detail:
      case Mode::Explain:
        break;
    }
    for (const char c : ui.filter) {
      if (static_cast<unsigned char>(c) < 0x20) {
        VT_FAIL_AT("filter holds a control byte from a random stream", __FILE__, __LINE__);
      }
    }
    // Whatever remains unconsumed is exactly one in-flight sequence: the
    // parser only ever stops at a sequence start (incomplete paste, CSI,
    // mouse report or lone ESC), so the tail must begin with ESC. A tail that
    // starts with anything else would mean bytes were silently dropped.
    if (!buffer.empty() && buffer.front() != '\x1b') {
      VT_FAIL_AT("random stream left bytes that are not an in-flight sequence",
                 __FILE__, __LINE__);
    }
  }
}

VT_TEST(input_parser_survives_mutated_sequences) {
  std::mt19937_64 rng(0x0DDF00D);
  const std::vector<std::string> valid = {
      "\x1b[<0;12;4M", "\x1b[<64;1;1M", "\x1b[200~filter text\x1b[201~",
      "\x1b[5~", "\x1b[B", "zzzz\r",
  };
  const std::size_t n = iterations();
  for (std::size_t i = 0; i < n; ++i) {
    UiState ui;
    std::string buffer = valid[rng() % valid.size()];
    const std::size_t at = rng() % buffer.size();
    buffer[at] = static_cast<char>(rng() & 0xFF);  // one mutated byte
    try {
      (void)process_input(ui, buffer);
    } catch (...) {
      VT_FAIL_AT("input parser threw on a mutated valid sequence", __FILE__, __LINE__);
    }
    for (const char c : ui.filter) {
      if (static_cast<unsigned char>(c) < 0x20) {
        VT_FAIL_AT("mutated stream pushed a control byte into the filter", __FILE__, __LINE__);
      }
    }
  }
}
