#include "platform/linux/sources.hpp"
#include "platform/linux/sources_internal.hpp"

#include <dirent.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <cerrno>
#include <charconv>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <format>
#include <fstream>
#include <limits>
#include <map>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

#include "parsers/linux.hpp"
#include "parsers/tokenize.hpp"
#include "platform/fd.hpp"
#include "platform/linux/nvml.hpp"
#include "platform/procfs.hpp"

namespace vt::linux_sources {
using namespace detail;
namespace {
constexpr SourceId kProcStat{"/proc/stat"};
constexpr SourceId kMemInfo{"/proc/meminfo"};
constexpr SourceId kLoadAvg{"/proc/loadavg"};
constexpr SourceId kUptime{"/proc/uptime"};
constexpr SourceId kMountInfo{"/proc/self/mountinfo"};
constexpr SourceId kDiskStats{"/proc/diskstats"};
constexpr SourceId kNetDev{"/proc/net/dev"};
constexpr SourceId kSockets{"/proc/net/tcp"};

int proc_dir_fd() {
  thread_local platform::UniqueFd dir = platform::open_proc_dir();
  return dir.get();
}

Result<bool> read_proc_pid_into(Pid pid, std::string_view suffix, std::string& out, SourceId id) {
  const int pfd = proc_dir_fd();
  if (pfd < 0) return fail(Availability::NotExposed, id, "/proc unavailable");
  if (out.capacity() > 65536) {
    std::string{}.swap(out);
  }
  std::array<char, 48> rel{};
  const auto num = std::to_chars(rel.data(), rel.data() + rel.size() - suffix.size() - 1, pid.v);
  if (num.ec != std::errc{}) return fail(Availability::TransientFailure, id, "bad pid");
  std::memcpy(num.ptr, suffix.data(), suffix.size());
  num.ptr[suffix.size()] = '\0';
  const int fd = ::openat(pfd, rel.data(), O_RDONLY | O_CLOEXEC);
  if (fd < 0) {
    const int err = errno;
    Availability why = Availability::TransientFailure;
    if (err == ENOENT || err == ESRCH) why = Availability::NotExposed;
    else if (err == EACCES || err == EPERM) why = Availability::PermissionDenied;
    return fail(why, id, "openat failed", err);
  }
  platform::UniqueFd guard(fd);
  return platform::read_all_into(guard.get(), out, kMaxSourceBytes, id);
}
std::string& proc_scratch() {
  thread_local std::string buf = [] {
    std::string s;
    s.reserve(16384);
    return s;
  }();
  return buf;
}

template <typename Fn>
auto parse_cached(std::string_view path, SourceId id, Fn&& parse) {
  auto& scratch = proc_scratch();
  const auto r = platform::read_cached_into(path, scratch, kMaxSourceBytes, id);
  using MetricType = decltype(metric_from(parse(std::string_view{}), id));
  if (!r.has_value()) return MetricType::absent(r.error().why, r.error().source);
  return metric_from(parse(std::string_view(scratch)), id);
}
}  // namespace

Metric<CpuStat> cpu_stat() {
  return parse_cached("/proc/stat", kProcStat, parsers::parse_proc_stat);
}

Metric<CpuInfo> cpu_info() {
  constexpr SourceId kCpuInfoId{"/proc/cpuinfo"};
  const auto text = platform::read_file("/proc/cpuinfo", kCpuInfoId);
  if (!text.has_value()) return Metric<CpuInfo>::absent(text.error().why, text.error().source);
  return metric_from(parsers::parse_cpuinfo(*text), kCpuInfoId);
}

Metric<MemInfo> meminfo() {
  return parse_cached("/proc/meminfo", kMemInfo, parsers::parse_meminfo);
}

Metric<LoadAvg> loadavg() {
  return parse_cached("/proc/loadavg", kLoadAvg, parsers::parse_loadavg);
}

Metric<double> uptime_seconds() {
  return parse_cached("/proc/uptime", kUptime, parsers::parse_uptime_seconds);
}


Metric<MountTable> mounts() {
  const auto text = platform::read_file("/proc/self/mountinfo", kMountInfo);
  if (!text.has_value()) return Metric<MountTable>::absent(text.error().why, text.error().source);
  return metric_from(parsers::parse_mountinfo(*text), kMountInfo);
}

Metric<DiskStats> diskstats() {
  return parse_cached("/proc/diskstats", kDiskStats, parsers::parse_diskstats);
}

Metric<NetDev> net_dev() {
  return parse_cached("/proc/net/dev", kNetDev, parsers::parse_net_dev);
}

Metric<ProcessScan> processes() {
  thread_local std::size_t expected_records = 512;
  ProcessScan scan;
  scan.records.reserve(expected_records);
  const int raw_fd = ::open("/proc", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
  platform::UniqueDir dir(raw_fd >= 0 ? ::fdopendir(raw_fd) : nullptr);
  if (!dir) {
    if (raw_fd >= 0) ::close(raw_fd);
    return Metric<ProcessScan>::absent(Availability::NotExposed, SourceId{"/proc"});
  }
  const int proc_fd = ::dirfd(dir.get());
  // Single /proc directory walk + stack buffer read avoids opening /proc twice
  // and avoids per-PID heap allocations across 300+ processes.
  std::array<char, 4096> buffer;
  while (const dirent* ent = ::readdir(dir.get())) {
    const char* name = ent->d_name;
    if (name == nullptr || *name == '\0') continue;
    bool numeric = true;
    for (const char* p = name; *p != '\0'; ++p) {
      if (*p < '0' || *p > '9') {
        numeric = false;
        break;
      }
    }
    if (!numeric) continue;
    const std::string_view sv(name);
    std::int32_t pid_val = 0;
    const auto [ptr, ec] = std::from_chars(sv.data(), sv.data() + sv.size(), pid_val);
    if (ec != std::errc{} || ptr != sv.data() + sv.size() || pid_val <= 0) continue;
    if (scan.records.size() >= kProcessCap) {
      ++scan.dropped;
      continue;
    }
    if (sv.size() + 6 > 32) continue;
    std::array<char, 32> relative{};
    std::memcpy(relative.data(), sv.data(), sv.size());
    std::memcpy(relative.data() + sv.size(), "/stat", 6);
    const int fd = ::openat(proc_fd, relative.data(), O_RDONLY | O_CLOEXEC);
    if (fd < 0) continue;  // vanished mid-scan
    ssize_t n = 0;
    do {
      n = ::read(fd, buffer.data(), buffer.size());
    } while (n < 0 && errno == EINTR);
    ::close(fd);
    if (n <= 0) continue;
    auto stat = parsers::parse_proc_pid_stat(
        Pid{pid_val}, std::string_view(buffer.data(), static_cast<std::size_t>(n)));
    if (!stat.has_value()) continue;
    ProcessRecord record;
    record.stat = std::move(*stat);
    scan.records.push_back(std::move(record));
  }
  expected_records = std::max<std::size_t>(256, scan.records.size() + 64);
  return Metric<ProcessScan>::ok(std::move(scan), SourceId{"/proc"});
}

std::optional<std::int32_t> process_uid(Pid pid) {
  const int pfd = proc_dir_fd();
  if (pfd < 0) return std::nullopt;
  std::array<char, 24> name{};
  const auto res = std::to_chars(name.data(), name.data() + name.size() - 1, pid.v);
  if (res.ec != std::errc{}) return std::nullopt;
  *res.ptr = '\0';
  struct stat dir_stat {};
  if (::fstatat(pfd, name.data(), &dir_stat, 0) != 0) return std::nullopt;
  return static_cast<std::int32_t>(dir_stat.st_uid);
}

Metric<PressureReading> pressure() {
  constexpr SourceId kPressure{"/proc/pressure"};
  PressureReading out;
  bool any = false;
  const auto read_one = [&](std::string_view path) -> std::optional<PressureFile> {
    auto& scratch = proc_scratch();
    const auto r = platform::read_cached_into(path, scratch, kMaxSourceBytes, kPressure);
    if (!r.has_value()) return std::nullopt;
    auto parsed = parsers::parse_pressure(scratch);
    if (!parsed.has_value()) return std::nullopt;
    return parsed.value();
  };
  if (const auto cpu = read_one("/proc/pressure/cpu"); cpu && cpu->some_avg10) {
    out.cpu_some_avg10 = cpu->some_avg10;
    any = true;
  }
  if (const auto mem = read_one("/proc/pressure/memory"); mem) {
    // The kernel exposes `full` for memory and I/O: the whole system was
    // stalled, not just one task. Prefer it, fall back to `some` on kernels
    // that only carry that stanza.
    if (mem->full_avg10) {
      out.memory_full_avg10 = mem->full_avg10;
      any = true;
    } else if (mem->some_avg10) {
      out.memory_full_avg10 = mem->some_avg10;
      any = true;
    }
  }
  if (const auto io = read_one("/proc/pressure/io"); io) {
    if (io->full_avg10) {
      out.io_full_avg10 = io->full_avg10;
      any = true;
    } else if (io->some_avg10) {
      out.io_full_avg10 = io->some_avg10;
      any = true;
    }
  }
  if (!any) return Metric<PressureReading>::absent(Availability::NotExposed, kPressure);
  return Metric<PressureReading>::ok(out, kPressure);
}

Metric<VmStat> vmstat() {
  constexpr SourceId kVmStat{"/proc/vmstat"};
  return parse_cached("/proc/vmstat", kVmStat, parsers::parse_vmstat);
}

Metric<TcpSnmpStats> tcp_snmp() {
  constexpr SourceId kSnmp{"/proc/net/snmp"};
  return parse_cached("/proc/net/snmp", kSnmp, parsers::parse_proc_net_snmp);
}

Metric<DefaultRoute> default_route() {
  constexpr SourceId kRoute{"/proc/net/route"};
  const auto text = platform::read_file("/proc/net/route", kRoute);
  if (!text.has_value()) return Metric<DefaultRoute>::absent(text.error().why, text.error().source);
  return metric_from(parsers::parse_proc_net_route(*text), kRoute);
}

Metric<std::vector<std::string>> resolv_conf() {
  constexpr SourceId kResolv{"/etc/resolv.conf"};
  const auto text = platform::read_file("/etc/resolv.conf", kResolv);
  if (!text.has_value()) {
    return Metric<std::vector<std::string>>::absent(text.error().why, text.error().source);
  }
  return metric_from(parsers::parse_resolv_conf(*text), kResolv);
}

Metric<ProcessIo> process_io(Pid pid) {
  constexpr SourceId kPidIo{"/proc/<pid>/io"};
  const int pfd = proc_dir_fd();
  if (pfd < 0) return Metric<ProcessIo>::absent(Availability::NotExposed, kPidIo);
  std::array<char, 48> rel{};
  const auto num = std::to_chars(rel.data(), rel.data() + rel.size() - 4, pid.v);
  if (num.ec != std::errc{}) return Metric<ProcessIo>::absent(Availability::TransientFailure, kPidIo);
  std::memcpy(num.ptr, "/io", 4);
  const int fd = ::openat(pfd, rel.data(), O_RDONLY | O_CLOEXEC);
  if (fd < 0) {
    const int err = errno;
    Availability why = Availability::TransientFailure;
    if (err == ENOENT || err == ESRCH) why = Availability::NotExposed;
    else if (err == EACCES || err == EPERM) why = Availability::PermissionDenied;
    return Metric<ProcessIo>::absent(why, kPidIo);
  }
  platform::UniqueFd guard(fd);
  std::array<char, 512> buf{};
  ssize_t n = 0;
  do {
    n = ::read(guard.get(), buf.data(), buf.size());
  } while (n < 0 && errno == EINTR);
  if (n < 0) return Metric<ProcessIo>::absent(Availability::TransientFailure, kPidIo);
  if (static_cast<std::size_t>(n) < buf.size()) {
    return metric_from(
        parsers::parse_proc_pid_io(std::string_view(buf.data(), static_cast<std::size_t>(n))),
        kPidIo);
  }
  thread_local std::string scratch;
  scratch.assign(buf.data(), static_cast<std::size_t>(n));
  std::array<char, 4096> tail{};
  while (true) {
    const ssize_t more = ::read(guard.get(), tail.data(), tail.size());
    if (more < 0) {
      if (errno == EINTR) continue;
      return Metric<ProcessIo>::absent(Availability::TransientFailure, kPidIo);
    }
    if (more == 0) break;
    scratch.append(tail.data(), static_cast<std::size_t>(more));
  }
  return metric_from(parsers::parse_proc_pid_io(scratch), kPidIo);
}

Metric<std::uint64_t> process_starttime(Pid pid) {
  constexpr SourceId kPidStat{"/proc/<pid>/stat"};
  thread_local std::string scratch;
  const auto status = read_proc_pid_into(pid, "/stat", scratch, kPidStat);
  if (!status.has_value()) {
    return Metric<std::uint64_t>::absent(status.error().why, status.error().source);
  }
  const auto parsed = parsers::parse_proc_pid_stat(pid, scratch);
  if (!parsed.has_value()) {
    return Metric<std::uint64_t>::absent(parsed.error().why, parsed.error().source);
  }
  return Metric<std::uint64_t>::ok(parsed->starttime, kPidStat);
}

Metric<ProcessLimits> process_limits(Pid pid) {
  constexpr SourceId kPidLimits{"/proc/<pid>/limits"};
  thread_local std::string scratch;
  const auto status = read_proc_pid_into(pid, "/limits", scratch, kPidLimits);
  if (!status.has_value()) {
    return Metric<ProcessLimits>::absent(status.error().why, status.error().source);
  }
  return metric_from(parsers::parse_proc_pid_limits(scratch), kPidLimits);
}

Metric<CgroupPath> process_cgroup(Pid pid) {
  constexpr SourceId kPidCgroup{"/proc/<pid>/cgroup"};
  thread_local std::string scratch;
  const auto status = read_proc_pid_into(pid, "/cgroup", scratch, kPidCgroup);
  if (!status.has_value()) {
    return Metric<CgroupPath>::absent(status.error().why, status.error().source);
  }
  return metric_from(parsers::parse_proc_pid_cgroup(scratch), kPidCgroup);
}

Metric<ProcessFds> process_fds(Pid pid, bool collect_drm, bool collect_sockets) {
  constexpr SourceId kPidFds{"/proc/<pid>/fd"};
  ProcessFds out;
  const int pfd = proc_dir_fd();
  if (pfd < 0) return Metric<ProcessFds>::absent(Availability::NotExposed, kPidFds);
  std::array<char, 32> rel{};
  const auto num = std::to_chars(rel.data(), rel.data() + rel.size() - 4, pid.v);
  if (num.ec != std::errc{}) return Metric<ProcessFds>::absent(Availability::TransientFailure, kPidFds);
  std::memcpy(num.ptr, "/fd", 4);
  const int dir_fd_raw = ::openat(pfd, rel.data(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
  platform::UniqueDir guard(dir_fd_raw >= 0 ? ::fdopendir(dir_fd_raw) : nullptr);
  if (!guard) {
    const int err = errno;
    if (dir_fd_raw >= 0) ::close(dir_fd_raw);
    Availability why = Availability::TransientFailure;
    if (err == EACCES || err == EPERM) why = Availability::PermissionDenied;
    else if (err == ENOENT || err == ENOTDIR || err == ESRCH) why = Availability::NotExposed;
    return Metric<ProcessFds>::absent(why, kPidFds);
  }
  DIR* dir = guard.get();
  const int dir_fd = ::dirfd(dir);
  const bool need_readlink = collect_sockets || collect_drm;
  while (const dirent* ent = ::readdir(dir)) {
    const std::string_view name(ent->d_name);
    if (name == "." || name == "..") continue;
    if (out.count < 65535) ++out.count;
    if (!need_readlink) continue;
    if ((!collect_sockets || out.socket_inodes.size() >= 4096) &&
        (!collect_drm || out.drm_fds.size() >= 16)) {
      continue;
    }
    std::array<char, 128> target{};
    const ssize_t n = dir_fd >= 0 ? ::readlinkat(dir_fd, ent->d_name, target.data(), target.size() - 1)
                                  : -1;
    if (n <= 0) continue;
    const std::string_view link(target.data(), static_cast<std::size_t>(n));
    constexpr std::string_view kSocket = "socket:[";
    if (collect_sockets && link.starts_with(kSocket) && link.back() == ']' &&
        out.socket_inodes.size() < 4096) {
      const auto inode = parse_u64(link.substr(kSocket.size(), link.size() - kSocket.size() - 1));
      if (inode) out.socket_inodes.push_back(*inode);
      continue;
    }
    if (collect_drm && link.starts_with("/dev/dri/") && out.drm_fds.size() < 16) {
      if (const auto fd_num = parse_u64(name); fd_num && *fd_num <= 1'000'000ULL) {
        out.drm_fds.push_back(static_cast<int>(*fd_num));
      }
    }
  }
  return Metric<ProcessFds>::ok(std::move(out), kPidFds);
}

Metric<std::vector<DrmFdInfo>> process_drm_fdinfo(Pid pid, std::span<const int> drm_fds) {
  constexpr SourceId kFdinfo{"/proc/<pid>/fdinfo/<fd>"};
  if (drm_fds.empty()) {
    return Metric<std::vector<DrmFdInfo>>::absent(Availability::NotExposed, kFdinfo);
  }
  std::vector<DrmFdInfo> out;
  Availability last_err = Availability::NotExposed;
  for (const int fd : drm_fds) {
    const std::string path = std::format("/proc/{}/fdinfo/{}", pid.v, fd);
    const auto text = platform::read_file(path, kFdinfo);
    if (!text.has_value()) {
      last_err = text.error().why;
      continue;
    }
    const auto parsed = parsers::parse_drm_fdinfo(*text);
    if (!parsed.has_value()) {
      last_err = parsed.error().why;
      continue;
    }
    out.push_back(*parsed);
  }
  if (out.empty()) return Metric<std::vector<DrmFdInfo>>::absent(last_err, kFdinfo);
  return Metric<std::vector<DrmFdInfo>>::ok(std::move(out), kFdinfo);
}

Metric<std::vector<TcpSocket>> all_sockets() { return read_socket_table(); }

Metric<SocketSummary> socket_summary(bool include_active) {
  return read_socket_table_summary(include_active);
}

Metric<std::vector<TcpSocket>> listening_sockets() {
  auto table = read_socket_table();
  if (!table.available()) return table;
  std::vector<TcpSocket> out;
  out.reserve(table->size());
  for (const auto& socket : *table) {
    if (socket.listening) out.push_back(socket);
  }
  return Metric<std::vector<TcpSocket>>::ok(std::move(out), kSockets);
}

Metric<std::string> process_cmdline(Pid pid) {
  constexpr SourceId kPidCmdline{"/proc/<pid>/cmdline"};
  const std::string path = std::format("/proc/{}/cmdline", pid.v);
  const auto text = platform::read_file(path, kPidCmdline);
  if (!text.has_value()) {
    return Metric<std::string>::absent(text.error().why, text.error().source);
  }
  std::string out(*text);
  // cmdline is a NUL-separated argv vector; the inspect drawer shows it as one
  // line. Kernel threads have an empty file.
  for (char& c : out) {
    if (c == '\0') c = ' ';
  }
  while (!out.empty() && out.back() == ' ') out.pop_back();
  if (out.empty()) return Metric<std::string>::absent(Availability::NotExposed, kPidCmdline);
  if (out.size() > 1024) out.resize(1024);
  return Metric<std::string>::ok(std::move(out), kPidCmdline);
}

Metric<std::string> process_cwd(Pid pid) {
  constexpr SourceId kPidCwd{"/proc/<pid>/cwd"};
  const std::string path = std::format("/proc/{}/cwd", pid.v);
  // PATH_MAX is 4096 including the terminator, so a longer target cannot be
  // a complete path and a truncated one would be a fabricated directory.
  std::array<char, 4096> buffer{};
  ssize_t length = 0;
  do {
    length = ::readlink(path.c_str(), buffer.data(), buffer.size());
  } while (length < 0 && errno == EINTR);
  if (length < 0) {
    const int error = errno;
    Availability why = Availability::TransientFailure;
    if (error == EACCES || error == EPERM) {
      why = Availability::PermissionDenied;
    } else if (error == ENOENT || error == ENOTDIR || error == ESRCH) {
      why = Availability::NotExposed;
    }
    return Metric<std::string>::absent(why, kPidCwd);
  }
  if (length == 0) return Metric<std::string>::absent(Availability::TransientFailure, kPidCwd);
  if (static_cast<std::size_t>(length) >= buffer.size()) {
    return Metric<std::string>::absent(Availability::ParseFailure, kPidCwd);
  }
  return Metric<std::string>::ok(
      std::string(buffer.data(), static_cast<std::size_t>(length)), kPidCwd);
}

}  // namespace vt::linux_sources
