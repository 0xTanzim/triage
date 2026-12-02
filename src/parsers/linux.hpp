#pragma once
// Linux source parsers. Total functions over bytes: no I/O, no exceptions,
// bounded input, and any byte sequence yields Ok or ParseFailure.
#include <string_view>
#include <vector>

#include "domain/records.hpp"
#include "domain/result.hpp"
#include "domain/samples.hpp"

namespace vt::parsers {

[[nodiscard]] Result<CpuStat> parse_proc_stat(std::string_view text);
[[nodiscard]] Result<MemInfo> parse_meminfo(std::string_view text);
[[nodiscard]] Result<LoadAvg> parse_loadavg(std::string_view text);
[[nodiscard]] Result<double> parse_uptime_seconds(std::string_view text);
[[nodiscard]] Result<MountTable> parse_mountinfo(std::string_view text);
[[nodiscard]] Result<DiskStats> parse_diskstats(std::string_view text);
[[nodiscard]] Result<NetDev> parse_net_dev(std::string_view text);
[[nodiscard]] Result<ProcStat> parse_proc_pid_stat(Pid pid, std::string_view text);
[[nodiscard]] Result<CpuInfo> parse_cpuinfo(std::string_view text);

// Cockpit v2 sources. All are total over bytes and return ParseFailure rather
// than a fabricated value when the document does not carry the field.
[[nodiscard]] Result<PressureFile> parse_pressure(std::string_view text);
[[nodiscard]] Result<VmStat> parse_vmstat(std::string_view text);
[[nodiscard]] Result<ProcessIo> parse_proc_pid_io(std::string_view text);
[[nodiscard]] Result<ProcessLimits> parse_proc_pid_limits(std::string_view text);
[[nodiscard]] Result<CgroupPath> parse_proc_pid_cgroup(std::string_view text);
[[nodiscard]] Result<std::vector<TcpSocket>> parse_proc_net_sockets(std::string_view text, bool udp);
[[nodiscard]] Result<bool> parse_proc_net_sockets_summary(std::string_view text, bool udp,
                                                          bool include_active,
                                                          SocketSummary& out);
[[nodiscard]] Result<TcpSnmpStats> parse_proc_net_snmp(std::string_view text);
[[nodiscard]] Result<DefaultRoute> parse_proc_net_route(std::string_view text);
[[nodiscard]] Result<std::vector<std::string>> parse_resolv_conf(std::string_view text);
[[nodiscard]] Result<DrmFdInfo> parse_drm_fdinfo(std::string_view text);

// "0-3,8,10-12" -> ascending, de-duplicated indices. An empty document is a
// valid empty list; callers decide whether empty means "unrestricted" or
// "unknown". Out-of-range and reversed ranges are parse failures.
[[nodiscard]] Result<std::vector<int>> parse_cpu_list(std::string_view text);

// Exposed for tests: single-pass octal unescaping used by mountinfo.
[[nodiscard]] std::string unescape_octal(std::string_view s);

}  // namespace vt::parsers
