#pragma once

#include <array>
#include <charconv>
#include <chrono>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "domain/units.hpp"

namespace vt {


inline constexpr std::string_view kSectionCpu = "cpu";
inline constexpr std::string_view kSectionMemory = "memory";
inline constexpr std::string_view kSectionDisks = "disks";
inline constexpr std::string_view kSectionNetwork = "network";
inline constexpr std::string_view kSectionProcesses = "processes";
inline constexpr std::string_view kSectionGpu = "gpu";
inline constexpr std::string_view kSectionSensors = "sensors";

inline constexpr std::size_t kMaxSourceBytes = 1U << 20;

struct CpuTimes {
  std::uint64_t user{0}, nice{0}, system{0}, idle{0}, iowait{0};
  std::uint64_t irq{0}, softirq{0}, steal{0}, guest{0}, guest_nice{0};

  [[nodiscard]] std::uint64_t idle_total() const { return idle + iowait; }
  [[nodiscard]] std::uint64_t total() const {
    return user + nice + system + idle + iowait + irq + softirq + steal;
  }
  [[nodiscard]] std::uint64_t busy() const { return total() - idle_total(); }
};

struct CoreTimes {
  int index{0};
  CpuTimes times{};
};

struct CpuStat {
  CpuTimes total{};
  std::vector<CoreTimes> cores;
  std::uint64_t ctxt{0};
  std::uint64_t processes{0};
  std::uint64_t procs_running{0};
  std::uint64_t procs_blocked{0};
};

struct MemInfo {
  std::uint64_t total{0};
  std::uint64_t free{0};
  std::uint64_t available{0};
  std::uint64_t buffers{0};
  std::uint64_t cached{0};
  std::uint64_t sreclaimable{0};
  std::uint64_t swap_total{0};
  std::uint64_t swap_free{0};
  std::uint64_t dirty{0};
  std::uint64_t writeback{0};
  std::uint64_t page_faults{0};
  bool available_was_derived{false};
};

struct LoadAvg {
  double one{0}, five{0}, fifteen{0};
  std::uint64_t running{0}, total{0};
};



struct MountEntry {
  std::uint64_t mount_id{0};
  std::string device;
  std::string mount_point;
  std::string fstype;
  bool read_only{false};
};

struct MountTable {
  std::vector<MountEntry> mounts;
};

struct DiskStat {
  std::string name;
  std::uint64_t reads_completed{0};
  std::uint64_t sectors_read{0};
  std::uint64_t read_ms{0};
  std::uint64_t writes_completed{0};
  std::uint64_t sectors_written{0};
  std::uint64_t write_ms{0};
  std::uint64_t io_in_progress{0};
  std::uint64_t io_ms{0};
};

struct DiskStats {
  std::vector<DiskStat> devices;
};

struct NetIfaceStat {
  std::string name;
  std::uint64_t rx_bytes{0}, rx_packets{0}, rx_errs{0}, rx_drop{0};
  std::uint64_t tx_bytes{0}, tx_packets{0}, tx_errs{0}, tx_drop{0};
};

struct NetDev {
  std::vector<NetIfaceStat> ifaces;
};

struct ProcStat {
  Pid pid{};
  std::string comm;
  char state{'?'};
  int ppid{0};
  std::uint64_t utime{0};
  std::uint64_t stime{0};
  std::uint64_t num_threads{0};
  std::uint64_t starttime{0};
  std::int64_t rss_pages{0};


  int processor{-1};
};


struct PressureFile {
  std::optional<double> some_avg10;
  std::optional<double> full_avg10;
};

struct VmStat {
  std::uint64_t pswpin{0};
  std::uint64_t pswpout{0};
  std::uint64_t oom_kill{0};
};


struct ProcessIo {
  std::uint64_t read_bytes{0};
  std::uint64_t write_bytes{0};
};

struct ProcessLimits {
  std::optional<std::uint64_t> open_files;
};



struct ProcessFds {
  int count{0};
  std::vector<std::uint64_t> socket_inodes;
  std::vector<int> drm_fds;
};

struct DrmFdInfo {
  std::string driver;
  std::string pdev;
  std::uint64_t client_id{0};
  std::uint64_t memory_bytes{0};
  std::uint64_t engine_ns{0};
};

enum class SocketState : std::uint8_t {
  Listening,
  Established,
  SynSent,
  SynRecv,
  TimeWait,
  CloseWait,
  Other,
};


struct TcpSocket {
  std::string local_address;



  std::string local_ip;
  std::uint16_t local_port{0};
  std::string remote_ip;
  std::uint16_t remote_port{0};
  std::uint64_t inode{0};



  std::uint32_t uid{0};
  SocketState state{SocketState::Other};
  bool listening{false};
  bool bind_any{false};
  bool bind_loopback{false};
  bool udp{false};
};

struct TcpSnmpStats {
  std::uint64_t retrans_segs{0};
  std::uint64_t out_segs{0};
};

struct DefaultRoute {
  std::string iface;
  std::string gateway;
};


struct CgroupPath {
  std::string path;
};




struct CpuInfoCore {
  int index{0};
  std::optional<int> package_id;
  std::optional<int> core_id;
  std::optional<double> mhz;
};

struct CpuInfo {
  std::string model;
  std::string vendor;
  int logical_cores{0};


  std::optional<int> physical_cores;
  std::optional<int> sockets;
  std::vector<CpuInfoCore> cores;
};



[[nodiscard]] inline constexpr bool is_hidden_default_port(std::uint16_t port) {
  return port >= 32768 || port == 53 || port == 68 || port == 123 || port == 323 ||
         port == 631 || port == 1900 || port == 5353 || port == 5355 || port == 3702 ||
         port == 27500;
}

[[nodiscard]] inline std::uint16_t parse_port_tag(std::string_view tag) {
  if (tag.size() <= 1 || tag.front() != ':') return 0;
  std::uint16_t port = 0;
  const auto res = std::from_chars(tag.data() + 1, tag.data() + tag.size(), port);
  return res.ec == std::errc{} ? port : std::uint16_t{0};
}

[[nodiscard]] inline bool is_watcher_process(std::string_view name) {
  if (name.empty()) return false;
  std::string lower;
  lower.reserve(name.size());
  for (const char c : name) {
    lower.push_back(c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c);
  }

  for (const std::string_view pat : {"watch", "reload", "supervis", "-fpm"}) {
    if (lower.find(pat) != std::string::npos) return true;
  }

  for (const std::string_view prefix :
       {"pm2", "gunicorn", "uvicorn", "hypercorn", "php-fpm", "s6-", "celery", "gradle"}) {
    if (lower.starts_with(prefix)) return true;
  }
  static constexpr auto kWatchers = std::to_array<std::string_view>({

      "npm", "pnpm", "yarn", "bun", "deno", "tsx", "tsup", "vite", "turbo", "nx",
      "forever", "node-dev", "ts-node-dev",

      "air", "reflex", "compiledaemon", "realize", "modd", "wgo",

      "bacon", "trunk", "dx", "systemfd", "catflap",

      "daphne", "honcho", "circusd", "hupper", "uwsgi",

      "mvn", "mvnw", "gradlew", "sbt", "mill", "puma", "unicorn", "foreman",
      "overmind", "rerun", "guard", "frankenphp", "mix",

      "entr", "tilt", "skaffold", "make", "ninja", "just", "bazel", "buck2",
      "runsv", "supervise", "monit"});
  for (const auto candidate : kWatchers) {
    if (lower == candidate) return true;
  }
  return false;
}

[[nodiscard]] inline bool is_watcher_stop_process(std::string_view name) {
  std::string lower;
  lower.reserve(name.size());
  for (const char c : name) {
    lower.push_back(c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c);
  }
  static constexpr auto kStops = std::to_array<std::string_view>({
      "sh",       "dash",    "ash",      "bash",           "zsh",       "fish",
      "tmux",     "tmux: server", "screen", "sshd",        "systemd",   "init",
      "login",    "su",      "sudo",     "gnome-terminal", "ptyxis",    "kgx",
      "alacritty","kitty",   "wezterm",  "kubelet"});
  for (const auto candidate : kStops) {
    if (lower == candidate) return true;
  }
  return false;
}

}
