#include "parsers/linux.hpp"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <limits>
#include <set>

#include "parsers/tokenize.hpp"

namespace vt::parsers {
namespace {

constexpr SourceId kProcStat{"/proc/stat"};
constexpr SourceId kMemInfo{"/proc/meminfo"};
constexpr SourceId kLoadAvg{"/proc/loadavg"};
constexpr SourceId kUptime{"/proc/uptime"};
constexpr SourceId kMountInfo{"/proc/self/mountinfo"};
constexpr SourceId kDiskStats{"/proc/diskstats"};
constexpr SourceId kNetDev{"/proc/net/dev"};
constexpr SourceId kPidStat{"/proc/<pid>/stat"};
constexpr SourceId kCpuInfo{"/proc/cpuinfo"};
constexpr SourceId kCpuSet{"/sys/devices/system/cpu"};

bool too_large(std::string_view text) { return text.size() > kMaxSourceBytes; }

bool is_octal(char c) { return c >= '0' && c <= '7'; }

bool parse_cpu_fields(const std::vector<std::string_view>& tokens, std::size_t from,
                      CpuTimes& out) {
  if (tokens.size() < from + 4) return false;
  std::uint64_t* fields[] = {&out.user,  &out.nice,     &out.system, &out.idle,
                             &out.iowait, &out.irq,     &out.softirq, &out.steal,
                             &out.guest, &out.guest_nice};
  constexpr std::size_t kFields = sizeof(fields) / sizeof(fields[0]);
  for (std::size_t i = 0; i < kFields; ++i) {
    if (from + i >= tokens.size()) break;  // older kernels report fewer fields
    const auto v = parse_u64(tokens[from + i]);
    if (!v) return false;
    *fields[i] = *v;
  }
  return true;
}

std::uint64_t saturating_mul(std::uint64_t a, std::uint64_t b) {
  if (a != 0 && b > std::numeric_limits<std::uint64_t>::max() / a) {
    return std::numeric_limits<std::uint64_t>::max();
  }
  return a * b;
}

}  // namespace

std::string unescape_octal(std::string_view s) {
  std::string out;
  out.reserve(s.size());
  std::size_t i = 0;
  while (i < s.size()) {
    if (s[i] == '\\' && i + 3 < s.size() && is_octal(s[i + 1]) && is_octal(s[i + 2]) &&
        is_octal(s[i + 3])) {
      const int v = (s[i + 1] - '0') * 64 + (s[i + 2] - '0') * 8 + (s[i + 3] - '0');
      if (v > 0 && v <= 255) {
        out.push_back(static_cast<char>(v));
      } else {
        out.append(s.substr(i, 4));
      }
      i += 4;
    } else {
      out.push_back(s[i]);
      ++i;
    }
  }
  return out;
}

Result<CpuStat> parse_proc_stat(std::string_view text) {
  if (too_large(text)) return fail(Availability::ParseFailure, kProcStat, "input too large");
  CpuStat out;
  bool saw_total = false;
  for (const auto line : split_lines(text)) {
    // Cheap prefix gate before tokenising: /proc/stat carries very long lines
    // this parser never reads (the intr line alone has ~2,000 tokens), and
    // splitting them cost ~150 kB of allocation per sample.
    if (!line.starts_with("cpu") && !line.starts_with("ctxt") &&
        !line.starts_with("processes") && !line.starts_with("procs_")) {
      continue;
    }
    const auto t = split_ws(line);
    if (t.empty()) continue;
    const std::string_view key = t[0];
    if (key == "cpu") {
      if (!parse_cpu_fields(t, 1, out.total)) {
        return fail(Availability::ParseFailure, kProcStat, "bad aggregate cpu line");
      }
      saw_total = true;
    } else if (key.size() > 3 && key.substr(0, 3) == "cpu") {
      bool numeric = true;
      for (std::size_t i = 3; i < key.size(); ++i) {
        if (std::isdigit(static_cast<unsigned char>(key[i])) == 0) numeric = false;
      }
      if (!numeric) continue;
      CoreTimes core;
      const auto idx = parse_u64(key.substr(3));
      if (!idx) return fail(Availability::ParseFailure, kProcStat, "bad cpu index");
      core.index = static_cast<int>(*idx);
      if (!parse_cpu_fields(t, 1, core.times)) {
        return fail(Availability::ParseFailure, kProcStat, "bad per-core cpu line");
      }
      out.cores.push_back(core);
    } else if (key == "ctxt" && t.size() > 1) {
      out.ctxt = parse_u64(t[1]).value_or(0);
    } else if (key == "processes" && t.size() > 1) {
      out.processes = parse_u64(t[1]).value_or(0);
    } else if (key == "procs_running" && t.size() > 1) {
      out.procs_running = parse_u64(t[1]).value_or(0);
    } else if (key == "procs_blocked" && t.size() > 1) {
      out.procs_blocked = parse_u64(t[1]).value_or(0);
    }
  }
  if (!saw_total) return fail(Availability::ParseFailure, kProcStat, "no aggregate cpu line");
  std::sort(out.cores.begin(), out.cores.end(),
            [](const CoreTimes& a, const CoreTimes& b) { return a.index < b.index; });
  return out;
}

Result<MemInfo> parse_meminfo(std::string_view text) {
  if (too_large(text)) return fail(Availability::ParseFailure, kMemInfo, "input too large");
  MemInfo out;
  bool saw_total = false;
  bool saw_available = false;
  for (const auto line : split_lines(text)) {
    const auto colon = line.find(':');
    if (colon == std::string_view::npos) continue;
    const auto key = trim(line.substr(0, colon));
    const auto rest = trim(line.substr(colon + 1));
    const auto t = split_ws(rest);
    if (t.empty()) continue;
    const auto num = parse_u64(t[0]);
    if (!num) return fail(Availability::ParseFailure, kMemInfo, "non-numeric value");
    const bool is_kb = t.size() > 1 && t[1] == "kB";
    const std::uint64_t bytes = is_kb ? saturating_mul(*num, 1024) : *num;

    if (key == "MemTotal") { out.total = bytes; saw_total = true; }
    else if (key == "MemFree") { out.free = bytes; }
    else if (key == "MemAvailable") { out.available = bytes; saw_available = true; }
    else if (key == "Buffers") { out.buffers = bytes; }
    else if (key == "Cached") { out.cached = bytes; }
    else if (key == "SReclaimable") { out.sreclaimable = bytes; }
    else if (key == "SwapTotal") { out.swap_total = bytes; }
    else if (key == "SwapFree") { out.swap_free = bytes; }
    else if (key == "Dirty") { out.dirty = bytes; }
    else if (key == "Writeback") { out.writeback = bytes; }
  }
  if (!saw_total || out.total == 0) {
    return fail(Availability::ParseFailure, kMemInfo, "missing MemTotal");
  }
  if (!saw_available) {
    out.available = out.free + out.cached + out.sreclaimable;
    out.available_was_derived = true;
  }
  return out;
}

Result<LoadAvg> parse_loadavg(std::string_view text) {
  if (too_large(text)) return fail(Availability::ParseFailure, kLoadAvg, "input too large");
  const auto t = split_ws(text);
  if (t.size() < 3) return fail(Availability::ParseFailure, kLoadAvg, "too few fields");
  LoadAvg out;
  const auto one = parse_double(t[0]);
  const auto five = parse_double(t[1]);
  const auto fifteen = parse_double(t[2]);
  if (!one || !five || !fifteen) {
    return fail(Availability::ParseFailure, kLoadAvg, "bad load value");
  }
  out.one = *one;
  out.five = *five;
  out.fifteen = *fifteen;
  if (t.size() > 3) {
    const auto parts = split_char(t[3], '/');
    if (parts.size() == 2) {
      out.running = parse_u64(parts[0]).value_or(0);
      out.total = parse_u64(parts[1]).value_or(0);
    }
  }
  return out;
}

Result<double> parse_uptime_seconds(std::string_view text) {
  if (too_large(text)) return fail(Availability::ParseFailure, kUptime, "input too large");
  const auto t = split_ws(text);
  if (t.empty()) return fail(Availability::ParseFailure, kUptime, "empty");
  const auto v = parse_double(t[0]);
  if (!v || *v < 0.0) return fail(Availability::ParseFailure, kUptime, "bad uptime");
  return *v;
}


Result<MountTable> parse_mountinfo(std::string_view text) {
  if (too_large(text)) return fail(Availability::ParseFailure, kMountInfo, "input too large");
  MountTable out;
  for (const auto line : split_lines(text)) {
    const auto t = split_ws(line);
    if (t.size() < 7) continue;
    std::size_t sep = 0;
    for (std::size_t i = 0; i < t.size(); ++i) {
      if (t[i] == "-") { sep = i; break; }
    }
    if (sep == 0 || sep + 1 >= t.size()) continue;

    MountEntry entry;
    entry.mount_id = parse_u64(t[0]).value_or(0);
    entry.mount_point = unescape_octal(t[4]);
    entry.read_only = false;
    for (const auto opt : split_char(t[5], ',')) {
      if (opt == "ro") entry.read_only = true;
    }
    entry.fstype = std::string(t[sep + 1]);
    if (sep + 2 < t.size()) entry.device = unescape_octal(t[sep + 2]);
    out.mounts.push_back(std::move(entry));
  }
  if (out.mounts.empty()) {
    return fail(Availability::ParseFailure, kMountInfo, "no mount entries");
  }
  return out;
}

Result<DiskStats> parse_diskstats(std::string_view text) {
  if (too_large(text)) return fail(Availability::ParseFailure, kDiskStats, "input too large");
  DiskStats out;
  for (const auto line : split_lines(text)) {
    const auto t = split_ws(line);
    if (t.size() < 14) continue;
    DiskStat d;
    d.name = std::string(t[2]);
    const auto val = [&](std::size_t i) { return parse_u64(t[i]).value_or(0); };
    d.reads_completed = val(3);
    d.sectors_read = val(5);
    d.read_ms = val(6);
    d.writes_completed = val(7);
    d.sectors_written = val(9);
    d.write_ms = val(10);
    d.io_in_progress = val(11);
    d.io_ms = val(12);
    out.devices.push_back(std::move(d));
  }
  if (out.devices.empty()) {
    return fail(Availability::ParseFailure, kDiskStats, "no device lines");
  }
  return out;
}

Result<NetDev> parse_net_dev(std::string_view text) {
  if (too_large(text)) return fail(Availability::ParseFailure, kNetDev, "input too large");
  NetDev out;
  for (const auto line : split_lines(text)) {
    if (line.find('|') != std::string_view::npos) continue;  // header rows
    const auto colon = line.find(':');
    if (colon == std::string_view::npos) continue;
    const auto name = trim(line.substr(0, colon));
    const auto t = split_ws(line.substr(colon + 1));
    if (name.empty() || t.size() < 16) continue;
    NetIfaceStat s;
    s.name = std::string(name);
    s.rx_bytes = parse_u64(t[0]).value_or(0);
    s.rx_packets = parse_u64(t[1]).value_or(0);
    s.rx_errs = parse_u64(t[2]).value_or(0);
    s.rx_drop = parse_u64(t[3]).value_or(0);
    s.tx_bytes = parse_u64(t[8]).value_or(0);
    s.tx_packets = parse_u64(t[9]).value_or(0);
    s.tx_errs = parse_u64(t[10]).value_or(0);
    s.tx_drop = parse_u64(t[11]).value_or(0);
    out.ifaces.push_back(std::move(s));
  }
  if (out.ifaces.empty()) {
    return fail(Availability::ParseFailure, kNetDev, "no interface lines");
  }
  return out;
}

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
  // Field 39 (0-based token 36 after the comm) is the last CPU the task ran
  // on. Older or stripped kernels may omit it; -1 means "not reported".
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
  std::set<std::pair<int, int>> physical;
  std::set<int> packages;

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
  // A partial topology (some blocks with package/core and some without) gives
  // an undercount, which is worse than admitting the count is unknown.
  if (complete_topology && !physical.empty()) {
    out.physical_cores = static_cast<int>(physical.size());
    out.sockets = static_cast<int>(packages.size());
  }
  return out;
}

Result<std::vector<int>> parse_cpu_list(std::string_view text) {
  if (too_large(text)) return fail(Availability::ParseFailure, kCpuSet, "input too large");
  constexpr std::uint64_t kMaxCpuIndex = 65535;
  std::set<int> unique;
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

namespace {

std::optional<double> parse_double_token(std::string_view token) {
  double value = 0.0;
  const auto result = std::from_chars(token.data(), token.data() + token.size(), value);
  if (result.ec != std::errc{} || result.ptr != token.data() + token.size()) return std::nullopt;
  return value;
}

std::optional<std::uint64_t> parse_hex_token(std::string_view token) {
  std::uint64_t value = 0;
  const auto result = std::from_chars(token.data(), token.data() + token.size(), value, 16);
  if (result.ec != std::errc{} || result.ptr != token.data() + token.size()) return std::nullopt;
  return value;
}

}  // namespace

Result<PressureFile> parse_pressure(std::string_view text) {
  if (too_large(text)) return fail(Availability::ParseFailure, SourceId{"/proc/pressure"}, "input too large");
  PressureFile out;
  bool any = false;
  for (const auto line : split_lines(text)) {
    const auto t = split_ws(line);
    if (t.empty() || (t[0] != "some" && t[0] != "full")) continue;
    for (std::size_t i = 1; i < t.size(); ++i) {
      constexpr std::string_view kAvg10 = "avg10=";
      if (!t[i].starts_with(kAvg10)) continue;
      const auto value = parse_double_token(t[i].substr(kAvg10.size()));
      if (!value) return fail(Availability::ParseFailure, SourceId{"/proc/pressure"}, "bad avg10");
      if (t[0] == "some") {
        out.some_avg10 = value;
      } else {
        out.full_avg10 = value;
      }
      any = true;
      break;
    }
  }
  if (!any) return fail(Availability::ParseFailure, SourceId{"/proc/pressure"}, "no pressure lines");
  return out;
}

Result<VmStat> parse_vmstat(std::string_view text) {
  if (too_large(text)) return fail(Availability::ParseFailure, SourceId{"/proc/vmstat"}, "input too large");
  VmStat out;
  bool saw_in = false;
  for (const auto line : split_lines(text)) {
    const auto t = split_ws(line);
    if (t.size() < 2) continue;
    if (t[0] == "pswpin") {
      const auto value = parse_u64(t[1]);
      if (!value) return fail(Availability::ParseFailure, SourceId{"/proc/vmstat"}, "bad pswpin");
      out.pswpin = *value;
      saw_in = true;
    } else if (t[0] == "pswpout") {
      const auto value = parse_u64(t[1]);
      if (!value) return fail(Availability::ParseFailure, SourceId{"/proc/vmstat"}, "bad pswpout");
      out.pswpout = *value;
    } else if (t[0] == "oom_kill") {
      if (const auto value = parse_u64(t[1])) out.oom_kill = *value;
    }
  }
  if (!saw_in) return fail(Availability::ParseFailure, SourceId{"/proc/vmstat"}, "pswpin missing");
  return out;
}

Result<ProcessIo> parse_proc_pid_io(std::string_view text) {
  if (too_large(text)) return fail(Availability::ParseFailure, SourceId{"/proc/<pid>/io"}, "input too large");
  ProcessIo out;
  bool read = false;
  bool write = false;
  for (const auto line : split_lines(text)) {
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
  for (const auto line : split_lines(text)) {
    if (!line.starts_with("Max open files")) continue;
    const auto t = split_ws(line);
    if (t.size() < 4) break;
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
  for (const auto line : split_lines(text)) {
    const auto first = line.find(':');
    if (first == std::string_view::npos) continue;
    const auto second = line.find(':', first + 1);
    if (second == std::string_view::npos) continue;
    const auto controllers = line.substr(first + 1, second - first - 1);
    const auto path = line.substr(second + 1);
    if (path.empty()) continue;
    // cgroup v2 has one "0::<path>" line; prefer it over v1 controller lines.
    if (controllers.empty()) return CgroupPath{std::string(path)};
    if (fallback.empty()) fallback = std::string(path);
  }
  if (!fallback.empty()) return CgroupPath{std::move(fallback)};
  return fail(Availability::ParseFailure, SourceId{"/proc/<pid>/cgroup"}, "no cgroup path");
}

namespace {

int hex_digit(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  return -1;
}

// The kernel prints the address bytes in memory order, so this is text
// decoding, not a byte-order conversion.
bool decode_hex_bytes(std::string_view text, std::uint8_t* out, std::size_t count) {
  if (text.size() != count * 2) return false;
  for (std::size_t i = 0; i < count; ++i) {
    const int high = hex_digit(text[i * 2]);
    const int low = hex_digit(text[i * 2 + 1]);
    if (high < 0 || low < 0) return false;
    out[i] = static_cast<std::uint8_t>(high * 16 + low);
  }
  return true;
}

std::string format_ipv4(const std::uint8_t* bytes) {
  std::string out;
  for (std::size_t i = 4; i > 0; --i) {
    if (!out.empty()) out.push_back('.');
    out += std::to_string(static_cast<unsigned>(bytes[i - 1]));
  }
  return out;
}

std::string format_ipv6_word(std::uint16_t value) {
  char buffer[8];
  const auto result = std::to_chars(buffer, buffer + sizeof buffer, value, 16);
  if (result.ec != std::errc{}) return "0";
  return std::string(buffer, result.ptr);
}

// /proc/net/tcp6 prints four 32-bit groups, each in little-endian byte order.
// Reversing the bytes inside every group restores the 16-byte address.
void ipv6_words(const std::uint8_t* bytes, std::uint16_t* words) {
  for (std::size_t group = 0; group < 4; ++group) {
    const std::uint8_t* b = bytes + group * 4;
    words[group * 2] = static_cast<std::uint16_t>((b[3] << 8) | b[2]);
    words[group * 2 + 1] = static_cast<std::uint16_t>((b[1] << 8) | b[0]);
  }
}

std::string format_ipv6(const std::uint16_t* words) {
  // RFC 5952 text form: compress the longest run of zero groups, but keep a
  // lone zero group explicit. All-zero and ::1 fall out of the same rule.
  std::size_t run_start = 8;
  std::size_t run_length = 0;
  for (std::size_t i = 0; i < 8;) {
    if (words[i] != 0) {
      ++i;
      continue;
    }
    std::size_t end = i;
    while (end < 8 && words[end] == 0) ++end;
    if (end - i > run_length) {
      run_length = end - i;
      run_start = i;
    }
    i = end;
  }
  const bool compress = run_length >= 2;
  std::string out;
  std::size_t i = 0;
  while (i < 8) {
    if (compress && i == run_start) {
      out += "::";
      i += run_length;
      continue;
    }
    if (!out.empty() && out.back() != ':') out.push_back(':');
    out += format_ipv6_word(words[i]);
    ++i;
  }
  return out.empty() ? std::string{"::"} : out;
}

void present_local_address(TcpSocket& socket) {
  std::uint8_t bytes[16]{};
  if (socket.local_address.size() == 8) {
    if (!decode_hex_bytes(socket.local_address, bytes, 4)) return;
    socket.local_ip = format_ipv4(bytes);
    socket.bind_any = bytes[0] == 0 && bytes[1] == 0 && bytes[2] == 0 && bytes[3] == 0;
    socket.bind_loopback = bytes[3] == 127;
    return;
  }
  if (socket.local_address.size() == 32) {
    if (!decode_hex_bytes(socket.local_address, bytes, 16)) return;
    std::uint16_t words[8]{};
    ipv6_words(bytes, words);
    socket.local_ip = format_ipv6(words);
    socket.bind_any = true;
    socket.bind_loopback = true;
    for (std::size_t i = 0; i < 8; ++i) {
      if (words[i] != 0) socket.bind_any = false;
      if (i < 7 && words[i] != 0) socket.bind_loopback = false;
    }
    if (words[7] != 1) socket.bind_loopback = false;
  }
  // Any other length is not a kernel address this parser understands. The
  // row keeps its raw local_address and an empty local_ip rather than
  // inventing one.
}

bool all_zero_hex(std::string_view text) {
  if (text.empty()) return false;
  for (const char c : text) {
    if (c != '0') return false;
  }
  return true;
}

SocketState tcp_state(std::string_view state) {
  if (state == "0A") return SocketState::Listening;
  if (state == "01") return SocketState::Established;
  if (state == "02") return SocketState::SynSent;
  if (state == "03") return SocketState::SynRecv;
  if (state == "06") return SocketState::TimeWait;
  if (state == "08") return SocketState::CloseWait;
  return SocketState::Other;
}

}  // namespace

Result<std::vector<TcpSocket>> parse_proc_net_sockets(std::string_view text, bool udp) {
  const SourceId id = udp ? SourceId{"/proc/net/udp"} : SourceId{"/proc/net/tcp"};
  constexpr std::size_t kMaxSocketBytes = 32U << 20;  // 32 MiB streaming cap
  if (text.size() > kMaxSocketBytes) {
    return fail(Availability::ParseFailure, id, "input too large");
  }
  std::vector<TcpSocket> out;
  bool saw_header = false;
  for_each_line(text, [&](std::string_view line) {
    std::array<std::string_view, 12> t{};
    const std::size_t nt = split_ws_fixed(line, t);
    if (!saw_header) {
      if (nt >= 2 && t[0] == "sl" && t[1] == "local_address") saw_header = true;
      return;
    }
    if (nt < 10) return;
    const auto colon = t[1].rfind(':');
    if (colon == std::string_view::npos) return;
    const auto port = parse_hex_token(t[1].substr(colon + 1));
    const auto inode = parse_u64(t[9]);
    // Port 0 means there is no local endpoint to report. Inode 0 is a real
    // state: TIME_WAIT sockets are not backed by an open file.
    if (!port || *port == 0 || *port > 65535) return;
    if (!inode) return;
    TcpSocket socket;
    socket.local_address = std::string(t[1].substr(0, colon));
    socket.local_port = static_cast<std::uint16_t>(*port);
    socket.inode = *inode;
    // Field 7 is the owning uid. Keeping it lets the port table say
    // "root (perm)" when /proc/<pid>/fd is not readable.
    if (const auto uid = parse_u64(t[7]); uid && *uid <= 0xFFFFFFFFULL) {
      socket.uid = static_cast<std::uint32_t>(*uid);
    }
    socket.udp = udp;
    if (udp) {
      const auto remote_colon = t[2].rfind(':');
      const bool remote_unbound =
          remote_colon != std::string_view::npos &&
          t[2].substr(remote_colon + 1) == "0000" &&
          all_zero_hex(t[2].substr(0, remote_colon));
      socket.listening = remote_unbound;
      if (remote_unbound) {
        socket.state = SocketState::Listening;
      } else {
        socket.state = t[3] == "01" ? SocketState::Established : SocketState::Other;
      }
    } else {
      socket.state = tcp_state(t[3]);
      socket.listening = socket.state == SocketState::Listening;
    }
    present_local_address(socket);
    const auto rcolon = t[2].rfind(':');
    if (rcolon != std::string_view::npos) {
      const auto raddr = t[2].substr(0, rcolon);
      std::uint16_t rport = 0;
      const auto rport_sv = t[2].substr(rcolon + 1);
      if (const auto [ptr, ec] = std::from_chars(rport_sv.data(), rport_sv.data() + rport_sv.size(), rport, 16);
          ec == std::errc{}) {
        socket.remote_port = rport;
      }
      std::uint8_t rbytes[16]{};
      if (raddr.size() == 8 && decode_hex_bytes(raddr, rbytes, 4)) {
        socket.remote_ip = format_ipv4(rbytes);
      } else if (raddr.size() == 32 && decode_hex_bytes(raddr, rbytes, 16)) {
        std::uint16_t words[8]{};
        ipv6_words(rbytes, words);
        socket.remote_ip = format_ipv6(words);
      }
    }
    out.push_back(std::move(socket));
  });
  if (!saw_header) return fail(Availability::ParseFailure, id, "header missing");
  return out;
}

Result<TcpSnmpStats> parse_proc_net_snmp(std::string_view text) {
  constexpr SourceId id{"/proc/net/snmp"};
  if (too_large(text)) return fail(Availability::ParseFailure, id, "input too large");
  std::vector<std::string_view> headers;
  for (const auto line : split_lines(text)) {
    const auto t = split_ws(line);
    if (t.size() < 2 || t[0] != "Tcp:") continue;
    if (headers.empty()) {
      headers = t;
      continue;
    }
    TcpSnmpStats out;
    bool found = false;
    const std::size_t n = std::min(headers.size(), t.size());
    for (std::size_t i = 1; i < n; ++i) {
      if (headers[i] == "RetransSegs") {
        if (const auto v = parse_u64(t[i])) {
          out.retrans_segs = *v;
          found = true;
        }
      } else if (headers[i] == "OutSegs") {
        if (const auto v = parse_u64(t[i])) out.out_segs = *v;
      }
    }
    if (!found) return fail(Availability::ParseFailure, id, "RetransSegs missing");
    return out;
  }
  return fail(Availability::ParseFailure, id, "Tcp line missing");
}

Result<DefaultRoute> parse_proc_net_route(std::string_view text) {
  constexpr SourceId id{"/proc/net/route"};
  if (too_large(text)) return fail(Availability::ParseFailure, id, "input too large");
  bool first = true;
  for (const auto line : split_lines(text)) {
    if (first) { first = false; continue; }
    const auto t = split_ws(line);
    if (t.size() < 3) continue;
    if (t[1] != "00000000") continue;
    std::uint8_t bytes[4]{};
    if (t[2].size() == 8 && decode_hex_bytes(t[2], bytes, 4)) {
      return DefaultRoute{std::string(t[0]), format_ipv4(bytes)};
    }
  }
  return fail(Availability::ParseFailure, id, "no default route");
}

Result<std::vector<std::string>> parse_resolv_conf(std::string_view text) {
  constexpr SourceId id{"/etc/resolv.conf"};
  if (too_large(text)) return fail(Availability::ParseFailure, id, "input too large");
  std::vector<std::string> servers;
  for (const auto line : split_lines(text)) {
    const auto t = split_ws(line);
    if (t.size() >= 2 && t[0] == "nameserver" && !t[1].starts_with('#')) {
      servers.emplace_back(t[1]);
      if (servers.size() >= 3) break;
    }
  }
  return servers;
}

Result<DrmFdInfo> parse_drm_fdinfo(std::string_view text) {
  constexpr SourceId id{"/proc/<pid>/fdinfo"};
  if (too_large(text)) return fail(Availability::ParseFailure, id, "input too large");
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
      // Kernel reports cumulative nanoseconds (e.g. "123456 ns").
      const auto tokens = split_ws(val);
      if (!tokens.empty()) {
        if (const auto ns = parse_u64(tokens[0])) {
          if (info.engine_ns <= std::numeric_limits<std::uint64_t>::max() - *ns) {
            info.engine_ns += *ns;
          }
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
        if (tokens[1] == "KiB") bytes = saturating_mul(*num, 1024ULL);
        else if (tokens[1] == "MiB") bytes = saturating_mul(*num, 1024ULL * 1024ULL);
        else if (tokens[1] == "GiB") bytes = saturating_mul(*num, 1024ULL * 1024ULL * 1024ULL);
      }
      if (key.starts_with("drm-memory-vram")) {
        vram_sum += bytes;
        saw_vram = true;
      } else if (key.starts_with("drm-resident-")) {
        resident_sum += bytes;
        saw_resident = true;
      } else if (key.starts_with("drm-total-")) {
        total_sum += bytes;
        saw_total = true;
      }
    }
  }
  if (!saw_driver) return fail(Availability::ParseFailure, id, "not a drm fdinfo");
  info.memory_bytes = saw_vram ? vram_sum : (saw_resident ? resident_sum : (saw_total ? total_sum : 0));
  return info;
}

}  // namespace vt::parsers
