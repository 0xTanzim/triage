#pragma once
// Linux source parsers. Total functions over bytes: no I/O, no exceptions,
// bounded input, and any byte sequence yields Ok or ParseFailure.
#include <string_view>
#include <vector>

#include "domain/result.hpp"
#include "domain/samples.hpp"

namespace vt::parsers {

Result<CpuStat> parse_proc_stat(std::string_view text);
Result<MemInfo> parse_meminfo(std::string_view text);
Result<LoadAvg> parse_loadavg(std::string_view text);
Result<double> parse_uptime_seconds(std::string_view text);
Result<OsRelease> parse_os_release(std::string_view text);
Result<MountTable> parse_mountinfo(std::string_view text);
Result<DiskStats> parse_diskstats(std::string_view text);
Result<NetDev> parse_net_dev(std::string_view text);
Result<ProcStat> parse_proc_pid_stat(Pid pid, std::string_view text);
Result<ProcStatus> parse_proc_pid_status(std::string_view text);
Result<CpuInfo> parse_cpuinfo(std::string_view text);

// "0-3,8,10-12" -> ascending, de-duplicated indices. An empty document is a
// valid empty list; callers decide whether empty means "unrestricted" or
// "unknown". Out-of-range and reversed ranges are parse failures.
Result<std::vector<int>> parse_cpu_list(std::string_view text);

// Exposed for tests: single-pass octal unescaping used by mountinfo.
std::string unescape_octal(std::string_view s);

}  // namespace vt::parsers
