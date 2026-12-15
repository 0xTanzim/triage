#include "parsers/linux.hpp"
#include "parsers/linux_internal.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <charconv>

#include "parsers/tokenize.hpp"

namespace vt::parsers {
using namespace detail;
namespace {

constexpr SourceId kProcStat{"/proc/stat"};
constexpr SourceId kMemInfo{"/proc/meminfo"};
constexpr SourceId kLoadAvg{"/proc/loadavg"};
constexpr SourceId kUptime{"/proc/uptime"};
constexpr SourceId kMountInfo{"/proc/self/mountinfo"};
constexpr SourceId kDiskStats{"/proc/diskstats"};

bool is_octal(char c) noexcept { return c >= '0' && c <= '7'; }

bool parse_cpu_fields(std::span<const std::string_view> tokens, std::size_t from,
                      CpuTimes& out) {
  if (tokens.size() < from + 4) return false;
  const std::array<std::uint64_t*, 10> fields{
      &out.user, &out.nice, &out.system, &out.idle,  &out.iowait,
      &out.irq,  &out.softirq, &out.steal, &out.guest, &out.guest_nice};
  for (std::size_t i = 0; i < fields.size(); ++i) {
    if (from + i >= tokens.size()) break;  // older kernels report fewer fields
    const auto v = parse_u64(tokens[from + i]);
    if (!v) return false;
    *fields[i] = *v;
  }
  return true;
}

std::optional<double> parse_double_token(std::string_view token) {
  double value = 0.0;
  const auto result = std::from_chars(token.data(), token.data() + token.size(), value);
  if (result.ec != std::errc{} || result.ptr != token.data() + token.size()) return std::nullopt;
  return value;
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
  std::size_t start = 0;
  while (start < text.size()) {
    const std::size_t nl = text.find('\n', start);
    const std::string_view line =
        nl == std::string_view::npos ? text.substr(start) : text.substr(start, nl - start);
    start = nl == std::string_view::npos ? text.size() : nl + 1;
    // Cheap prefix gate before tokenising: /proc/stat carries very long lines
    // this parser never reads (the intr line alone has ~2,000 tokens).
    if (!line.starts_with("cpu") && !line.starts_with("ctxt") &&
        !line.starts_with("processes") && !line.starts_with("procs_")) {
      continue;
    }
    std::array<std::string_view, 11> storage{};
    const std::size_t nt = split_ws_fixed(line, storage);
    if (nt == 0) continue;
    const std::span<const std::string_view> t(storage.data(), nt);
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
    } else if (key == "ctxt" && nt > 1) {
      out.ctxt = parse_u64(t[1]).value_or(0);
    } else if (key == "processes" && nt > 1) {
      out.processes = parse_u64(t[1]).value_or(0);
    } else if (key == "procs_running" && nt > 1) {
      out.procs_running = parse_u64(t[1]).value_or(0);
    } else if (key == "procs_blocked" && nt > 1) {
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
  std::size_t start = 0;
  while (start < text.size()) {
    const std::size_t nl = text.find('\n', start);
    const std::string_view line =
        nl == std::string_view::npos ? text.substr(start) : text.substr(start, nl - start);
    start = nl == std::string_view::npos ? text.size() : nl + 1;
    const auto colon = line.find(':');
    if (colon == std::string_view::npos) continue;
    const auto key = trim(line.substr(0, colon));
    std::array<std::string_view, 2> t{};
    const std::size_t nt = split_ws_fixed(line.substr(colon + 1), t);
    if (nt == 0) continue;
    const auto num = parse_u64(t[0]);
    if (!num) return fail(Availability::ParseFailure, kMemInfo, "non-numeric value");
    const bool is_kb = nt > 1 && t[1] == "kB";
    const std::uint64_t bytes = is_kb ? sat_mul_u64(*num, 1024) : *num;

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
    out.available = sat_add_u64(sat_add_u64(out.free, out.cached), out.sreclaimable);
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
  std::size_t start = 0;
  while (start < text.size()) {
    const std::size_t nl = text.find('\n', start);
    const std::string_view line =
        nl == std::string_view::npos ? text.substr(start) : text.substr(start, nl - start);
    start = nl == std::string_view::npos ? text.size() : nl + 1;
    std::array<std::string_view, 20> t{};
    if (split_ws_fixed(line, t) < 14) continue;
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

Result<PressureFile> parse_pressure(std::string_view text) {
  if (too_large(text)) return fail(Availability::ParseFailure, SourceId{"/proc/pressure"}, "input too large");
  PressureFile out;
  bool any = false;
  std::size_t start = 0;
  while (start < text.size()) {
    const std::size_t nl = text.find('\n', start);
    const std::string_view line =
        nl == std::string_view::npos ? text.substr(start) : text.substr(start, nl - start);
    start = nl == std::string_view::npos ? text.size() : nl + 1;
    std::array<std::string_view, 16> t{};
    const std::size_t nt = split_ws_fixed(line, t);
    if (nt == 0 || (t[0] != "some" && t[0] != "full")) continue;
    for (std::size_t i = 1; i < nt; ++i) {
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
  std::size_t start = 0;
  while (start < text.size()) {
    const std::size_t nl = text.find('\n', start);
    const std::string_view line =
        nl == std::string_view::npos ? text.substr(start) : text.substr(start, nl - start);
    start = nl == std::string_view::npos ? text.size() : nl + 1;
    std::array<std::string_view, 2> t{};
    if (split_ws_fixed(line, t) < 2) continue;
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

}  // namespace vt::parsers
