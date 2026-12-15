#include "parsers/linux.hpp"
#include "parsers/linux_internal.hpp"

#include <algorithm>
#include <limits>
#include <set>
#include <utility>
#if TRIAGE_HAS_FLAT_MAP
#include <flat_set>
#endif

#include "parsers/tokenize.hpp"

namespace vt::parsers {
using namespace detail;
namespace {

constexpr SourceId kPidStat{"/proc/<pid>/stat"};
constexpr SourceId kCpuInfo{"/proc/cpuinfo"};
constexpr SourceId kCpuSet{"/sys/devices/system/cpu"};

}  // namespace

Result<ProcStat> parse_proc_pid_stat(Pid pid, std::string_view text) {
  if (too_large(text)) return fail(Availability::ParseFailure, kPidStat, "input too large");
  const auto open = text.find('(');
  const auto close = text.rfind(')');
  if (open == std::string_view::npos || close == std::string_view::npos || close < open) {
    return fail(Availability::ParseFailure, kPidStat, "missing comm parentheses");
  }
  ProcStat out;
  out.pid = pid;
  out.comm = std::string(text.substr(open + 1, close - open - 1));

  // Scanning the fields without materialising a token vector keeps the process
  // sweep allocation-free: 400+ stat files arrive on every scan.
  std::string_view rest = text.substr(close + 1);
  std::string_view state_token;
  std::string_view ppid_token;
  std::string_view utime_token;
  std::string_view stime_token;
  std::string_view threads_token;
  std::string_view start_token;
  std::string_view rss_token;
  std::string_view processor_token;
  int field = 0;
  while (field < 37) {
    while (!rest.empty() && (rest.front() == ' ' || rest.front() == '\t')) {
      rest.remove_prefix(1);
    }
    if (rest.empty()) break;
    const auto end = rest.find_first_of(" \t");
    const auto token = rest.substr(0, end);
    switch (field) {
      case 0: state_token = token; break;
      case 1: ppid_token = token; break;
      case 11: utime_token = token; break;
      case 12: stime_token = token; break;
      case 17: threads_token = token; break;
      case 19: start_token = token; break;
      case 21: rss_token = token; break;
      case 36: processor_token = token; break;
      default: break;
    }
    if (end == std::string_view::npos) {
      ++field;
      break;
    }
    rest.remove_prefix(end + 1);
    ++field;
  }
  if (field < 22) return fail(Availability::ParseFailure, kPidStat, "too few fields");
  if (state_token.empty()) return fail(Availability::ParseFailure, kPidStat, "empty state");
  out.state = state_token[0];
  out.ppid = static_cast<int>(parse_i64(ppid_token).value_or(0));
  out.utime = parse_u64(utime_token).value_or(0);
  out.stime = parse_u64(stime_token).value_or(0);
  out.num_threads = parse_u64(threads_token).value_or(0);
  const auto st = parse_u64(start_token);
  if (!st) return fail(Availability::ParseFailure, kPidStat, "bad starttime");
  out.starttime = *st;
  out.rss_pages = parse_i64(rss_token).value_or(0);
  if (!processor_token.empty()) {
    if (const auto processor = parse_i64(processor_token); processor && *processor >= 0) {
      out.processor = static_cast<int>(*processor);
    }
  }
  return out;
}

Result<CpuInfo> parse_cpuinfo(std::string_view text) {
  if (too_large(text)) return fail(Availability::ParseFailure, kCpuInfo, "input too large");
  CpuInfo out;
  CpuInfoCore current;
  bool in_block = false;
  bool any = false;
  bool complete_topology = true;
#if TRIAGE_HAS_FLAT_MAP
  std::flat_set<std::pair<int, int>> physical;
  std::flat_set<int> packages;
#else
  std::set<std::pair<int, int>> physical;
  std::set<int> packages;
#endif

  const auto finish_block = [&] {
    if (!in_block) return;
    out.cores.push_back(current);
    if (current.package_id.has_value() && current.core_id.has_value()) {
      physical.insert({*current.package_id, *current.core_id});
      packages.insert(*current.package_id);
    } else {
      complete_topology = false;
    }
    current = CpuInfoCore{};
    in_block = false;
  };

  for (const auto line : split_lines(text)) {
    const auto colon = line.find(':');
    if (colon == std::string_view::npos) continue;
    const auto key = trim(line.substr(0, colon));
    const auto value = trim(line.substr(colon + 1));
    if (key == "processor") {
      const auto index = parse_u64(value);
      if (!index) return fail(Availability::ParseFailure, kCpuInfo, "bad processor index");
      finish_block();
      current.index = static_cast<int>(*index);
      in_block = true;
      any = true;
      ++out.logical_cores;
    } else if (key == "model name") {
      if (out.model.empty()) out.model = std::string(value);
    } else if (key == "vendor_id") {
      if (out.vendor.empty()) out.vendor = std::string(value);
    } else if (key == "physical id") {
      if (in_block) current.package_id = static_cast<int>(parse_u64(value).value_or(0));
    } else if (key == "core id") {
      if (in_block) current.core_id = static_cast<int>(parse_u64(value).value_or(0));
    } else if (key == "cpu MHz") {
      if (in_block) current.mhz = parse_double(value);
    }
  }
  finish_block();
  if (!any) return fail(Availability::ParseFailure, kCpuInfo, "no processor entries");

  std::sort(out.cores.begin(), out.cores.end(),
            [](const CpuInfoCore& a, const CpuInfoCore& b) { return a.index < b.index; });
  if (complete_topology && !physical.empty()) {
    out.physical_cores = static_cast<int>(physical.size());
    out.sockets = static_cast<int>(packages.size());
  }
  return out;
}

Result<std::vector<int>> parse_cpu_list(std::string_view text) {
  if (too_large(text)) return fail(Availability::ParseFailure, kCpuSet, "input too large");
  constexpr std::uint64_t kMaxCpuIndex = 65535;
#if TRIAGE_HAS_FLAT_MAP
  std::flat_set<int> unique;
#else
  std::set<int> unique;
#endif
  const auto body = trim(text);
  if (body.empty()) return std::vector<int>{};
  for (const auto raw : split_char(body, ',')) {
    const auto token = trim(raw);
    if (token.empty()) return fail(Availability::ParseFailure, kCpuSet, "empty range");
    const auto dash = token.find('-');
    if (dash == std::string_view::npos) {
      const auto one = parse_u64(token);
      if (!one || *one > kMaxCpuIndex) {
        return fail(Availability::ParseFailure, kCpuSet, "bad cpu index");
      }
      unique.insert(static_cast<int>(*one));
      continue;
    }
    const auto first = parse_u64(trim(token.substr(0, dash)));
    const auto last = parse_u64(trim(token.substr(dash + 1)));
    if (!first || !last || *last < *first || *last > kMaxCpuIndex) {
      return fail(Availability::ParseFailure, kCpuSet, "bad cpu range");
    }
    for (std::uint64_t cpu = *first; cpu <= *last; ++cpu) {
      unique.insert(static_cast<int>(cpu));
    }
  }
  return std::vector<int>(unique.begin(), unique.end());
}

Result<ProcessIo> parse_proc_pid_io(std::string_view text) {
  if (too_large(text)) return fail(Availability::ParseFailure, SourceId{"/proc/<pid>/io"}, "input too large");
  ProcessIo out;
  bool read = false;
  bool write = false;
  std::size_t start = 0;
  while (start < text.size()) {
    const std::size_t nl = text.find('\n', start);
    const std::string_view line =
        nl == std::string_view::npos ? text.substr(start) : text.substr(start, nl - start);
    start = nl == std::string_view::npos ? text.size() : nl + 1;
    const auto colon = line.find(':');
    if (colon == std::string_view::npos) continue;
    const auto key = trim(line.substr(0, colon));
    const auto value = parse_u64(trim(line.substr(colon + 1)));
    if (!value) continue;
    if (key == "read_bytes") { out.read_bytes = *value; read = true; }
    if (key == "write_bytes") { out.write_bytes = *value; write = true; }
  }
  if (!read || !write) return fail(Availability::ParseFailure, SourceId{"/proc/<pid>/io"}, "counters missing");
  return out;
}

Result<ProcessLimits> parse_proc_pid_limits(std::string_view text) {
  if (too_large(text)) return fail(Availability::ParseFailure, SourceId{"/proc/<pid>/limits"}, "input too large");
  std::size_t start = 0;
  while (start < text.size()) {
    const std::size_t nl = text.find('\n', start);
    const std::string_view line =
        nl == std::string_view::npos ? text.substr(start) : text.substr(start, nl - start);
    start = nl == std::string_view::npos ? text.size() : nl + 1;
    if (!line.starts_with("Max open files")) continue;
    std::array<std::string_view, 6> t{};
    if (split_ws_fixed(line, t) < 4) break;
    if (t[3] == "unlimited") return ProcessLimits{};
    const auto soft = parse_u64(t[3]);
    if (!soft) return fail(Availability::ParseFailure, SourceId{"/proc/<pid>/limits"}, "bad soft limit");
    return ProcessLimits{soft};
  }
  return fail(Availability::ParseFailure, SourceId{"/proc/<pid>/limits"}, "Max open files missing");
}

Result<CgroupPath> parse_proc_pid_cgroup(std::string_view text) {
  if (too_large(text)) return fail(Availability::ParseFailure, SourceId{"/proc/<pid>/cgroup"}, "input too large");
  std::string fallback;
  std::size_t start = 0;
  while (start < text.size()) {
    const std::size_t nl = text.find('\n', start);
    const std::string_view line =
        nl == std::string_view::npos ? text.substr(start) : text.substr(start, nl - start);
    start = nl == std::string_view::npos ? text.size() : nl + 1;
    const auto first = line.find(':');
    if (first == std::string_view::npos) continue;
    const auto second = line.find(':', first + 1);
    if (second == std::string_view::npos) continue;
    const auto controllers = line.substr(first + 1, second - first - 1);
    const auto path = line.substr(second + 1);
    if (path.empty()) continue;
    if (controllers.empty()) return CgroupPath{std::string(path)};
    if (fallback.empty()) fallback = std::string(path);
  }
  if (!fallback.empty()) return CgroupPath{std::move(fallback)};
  return fail(Availability::ParseFailure, SourceId{"/proc/<pid>/cgroup"}, "no cgroup path");
}

Result<DrmFdInfo> parse_drm_fdinfo(std::string_view text) {
  if (too_large(text)) return fail(Availability::ParseFailure, SourceId{"/proc/<pid>/fdinfo"}, "input too large");
  DrmFdInfo info;
  bool saw_driver = false;
  std::uint64_t resident_sum = 0;
  bool saw_resident = false;
  std::uint64_t total_sum = 0;
  bool saw_total = false;
  std::uint64_t vram_sum = 0;
  bool saw_vram = false;
  for (const auto raw_line : split_lines(text)) {
    const auto colon = raw_line.find(':');
    if (colon == std::string_view::npos) continue;
    const auto key = trim(raw_line.substr(0, colon));
    const auto val = trim(raw_line.substr(colon + 1));
    if (key == "drm-driver") {
      info.driver = std::string(val);
      saw_driver = !info.driver.empty();
    } else if (key == "drm-pdev") {
      info.pdev = std::string(val);
    } else if (key == "drm-client-id") {
      if (const auto v = parse_u64(val)) info.client_id = *v;
    } else if (key.starts_with("drm-engine-") && !key.starts_with("drm-engine-capacity-")) {
      const auto tokens = split_ws(val);
      if (!tokens.empty()) {
        if (const auto ns = parse_u64(tokens[0])) {
          info.engine_ns = sat_add_u64(info.engine_ns, *ns);
        }
      }
    } else if (key.starts_with("drm-resident-") || key.starts_with("drm-memory-vram") ||
               key.starts_with("drm-total-")) {
      const auto tokens = split_ws(val);
      if (tokens.empty()) continue;
      const auto num = parse_u64(tokens[0]);
      if (!num) continue;
      std::uint64_t bytes = *num;
      if (tokens.size() >= 2) {
        if (tokens[1] == "KiB") bytes = sat_mul_u64(*num, 1024ULL);
        else if (tokens[1] == "MiB") bytes = sat_mul_u64(*num, 1024ULL * 1024ULL);
        else if (tokens[1] == "GiB") bytes = sat_mul_u64(*num, 1024ULL * 1024ULL * 1024ULL);
      }
      if (key.starts_with("drm-memory-vram")) {
        vram_sum = sat_add_u64(vram_sum, bytes);
        saw_vram = true;
      } else if (key.starts_with("drm-resident-")) {
        resident_sum = sat_add_u64(resident_sum, bytes);
        saw_resident = true;
      } else if (key.starts_with("drm-total-")) {
        total_sum = sat_add_u64(total_sum, bytes);
        saw_total = true;
      }
    }
  }
  if (!saw_driver) return fail(Availability::ParseFailure, SourceId{"/proc/<pid>/fdinfo"}, "not a drm fdinfo");
  info.memory_bytes = saw_vram ? vram_sum : (saw_resident ? resident_sum : (saw_total ? total_sum : 0));
  return info;
}

}  // namespace vt::parsers
