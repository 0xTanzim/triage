#pragma once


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




[[nodiscard]] Result<std::vector<int>> parse_cpu_list(std::string_view text);


[[nodiscard]] std::string unescape_octal(std::string_view s);

}
