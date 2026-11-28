#include "parsers/linux.hpp"

#include <algorithm>
#include <cctype>
#include <limits>
#include <set>

#include "parsers/tokenize.hpp"

namespace vt::parsers {
namespace {

constexpr SourceId kProcStat{"/proc/stat"};
constexpr SourceId kMemInfo{"/proc/meminfo"};
constexpr SourceId kLoadAvg{"/proc/loadavg"};
constexpr SourceId kUptime{"/proc/uptime"};
constexpr SourceId kOsRelease{"/etc/os-release"};
constexpr SourceId kMountInfo{"/proc/self/mountinfo"};
constexpr SourceId kDiskStats{"/proc/diskstats"};
constexpr SourceId kNetDev{"/proc/net/dev"};
constexpr SourceId kPidStat{"/proc/<pid>/stat"};
constexpr SourceId kPidStatus{"/proc/<pid>/status"};
constexpr SourceId kCpuInfo{"/proc/cpuinfo"};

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
      out.push_back(static_cast<char>(v));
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
      out.cores.push_back(std::move(core));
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

Result<OsRelease> parse_os_release(std::string_view text) {
  if (too_large(text)) return fail(Availability::ParseFailure, kOsRelease, "input too large");
  OsRelease out;
  bool any = false;
  for (const auto line : split_lines(text)) {
    const auto eq = line.find('=');
    if (eq == std::string_view::npos) continue;
    const auto key = trim(line.substr(0, eq));
    auto value = trim(line.substr(eq + 1));
    if (value.size() >= 2 && value.front() == '"' && value.back() == '"') {
      value = value.substr(1, value.size() - 2);
    }
    if (key == "ID") { out.id = std::string(value); any = true; }
    else if (key == "VERSION_ID") { out.version_id = std::string(value); any = true; }
    else if (key == "PRETTY_NAME") { out.pretty_name = std::string(value); any = true; }
    else if (key == "NAME") { out.name = std::string(value); any = true; }
  }
  if (!any) return fail(Availability::ParseFailure, kOsRelease, "no recognised keys");
  return out;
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

  const auto t = split_ws(text.substr(close + 1));
  if (t.size() < 22) return fail(Availability::ParseFailure, kPidStat, "too few fields");
  if (t[0].empty()) return fail(Availability::ParseFailure, kPidStat, "empty state");
  out.state = t[0][0];
  out.utime = parse_u64(t[11]).value_or(0);
  out.stime = parse_u64(t[12]).value_or(0);
  out.num_threads = parse_u64(t[17]).value_or(0);
  out.starttime = parse_u64(t[19]).value_or(0);
  out.rss_pages = parse_i64(t[21]).value_or(0);
  return out;
}

Result<ProcStatus> parse_proc_pid_status(std::string_view text) {  if (too_large(text)) return fail(Availability::ParseFailure, kPidStatus, "input too large");
  ProcStatus out;
  bool any = false;
  for (const auto line : split_lines(text)) {
    const auto colon = line.find(':');
    if (colon == std::string_view::npos) continue;
    const auto key = trim(line.substr(0, colon));
    const auto value = trim(line.substr(colon + 1));
    if (key == "Name") { out.name = std::string(value); any = true; }
    else if (key == "Uid") {
      const auto t = split_ws(value);
      if (!t.empty()) { out.uid = static_cast<std::int32_t>(parse_u64(t[0]).value_or(0)); any = true; }
    } else if (key == "VmRSS") {
      const auto t = split_ws(value);
      if (!t.empty()) {
        const auto kb = parse_u64(t[0]).value_or(0);
        out.vm_rss_bytes = saturating_mul(kb, 1024);
        any = true;
      }
    }
  }
  if (!any) return fail(Availability::ParseFailure, kPidStatus, "no recognised keys");
  return out;
}

Result<CpuInfo> parse_cpuinfo(std::string_view text) {
  if (too_large(text)) return fail(Availability::ParseFailure, kCpuInfo, "input too large");
  CpuInfo out;
  int logical = 0;
  std::set<std::pair<int, int>> cores;
  int physical_id = -1;
  bool any = false;
  for (const auto line : split_lines(text)) {
    const auto colon = line.find(':');
    if (colon == std::string_view::npos) continue;
    const auto key = trim(line.substr(0, colon));
    const auto value = trim(line.substr(colon + 1));
    if (key == "processor") {
      ++logical;
      any = true;
    } else if (key == "model name") {
      if (out.model.empty()) out.model = std::string(value);
    } else if (key == "vendor_id") {
      if (out.vendor.empty()) out.vendor = std::string(value);
    } else if (key == "physical id") {
      physical_id = static_cast<int>(parse_u64(value).value_or(0));
    } else if (key == "core id") {
      if (physical_id >= 0) {
        cores.insert({physical_id, static_cast<int>(parse_u64(value).value_or(0))});
      }
    }
  }
  if (!any) return fail(Availability::ParseFailure, kCpuInfo, "no processor entries");
  out.logical_cores = logical;
  out.physical_cores = cores.empty() ? logical : static_cast<int>(cores.size());
  return out;
}

}  // namespace vt::parsers
