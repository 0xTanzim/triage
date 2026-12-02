#include "sampling/snapshot.hpp"
#include "sampling/collect_internal.hpp"

#include <arpa/inet.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <netpacket/packet.h>
#include <pwd.h>
#include <sys/stat.h>
#include <sys/statfs.h>
#include <sys/utsname.h>
#include <unistd.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>
#include "compat/features.hpp"
#if TRIAGE_HAS_FLAT_MAP
#include <flat_map>
#endif

#include "parsers/tokenize.hpp"
#include "platform/fd.hpp"
#include "platform/linux/sources.hpp"
#include "sampling/rates.hpp"

namespace vt::collect_internal {
void collect_ports(Snapshot& s, Baselines& baselines, const CollectOptions& options,
                   std::chrono::steady_clock::time_point now,
                   const Metric<SocketSummary>* shared_sockets) {
  const bool ports_wanted = baselines.need_live_ports || baselines.collect_connections;
  const bool due =
      !baselines.ports || baselines.ports_at == std::chrono::steady_clock::time_point{} ||
      (ports_wanted && !baselines.ports_built_live) ||
      (ports_wanted ? (options.port_period <= std::chrono::milliseconds{0} ||
                       now - baselines.ports_at >= options.port_period)
                    : (shared_sockets != nullptr));
  if (!due) {
    if (baselines.ports) {
      s.ports = *baselines.ports;
      s.ports_age =
          std::chrono::duration_cast<std::chrono::milliseconds>(now - baselines.ports_at);
    }
    if (baselines.tcp_health.has_value()) {
      TcpHealthStats th = *baselines.tcp_health;
      if (s.tcp_health.has_value() && s.tcp_health->retrans_per_sec.has_value()) {
        th.retrans_per_sec = s.tcp_health->retrans_per_sec;
      }
      s.tcp_health = th;
    }
    return;
  }

  std::optional<Metric<SocketSummary>> fallback_sockets;
  const Metric<SocketSummary>& sockets =
      shared_sockets != nullptr
          ? *shared_sockets
          : (fallback_sockets = linux_sources::socket_summary(baselines.collect_connections),
             *fallback_sockets);
  if (!sockets.available()) {
    baselines.ports = Metric<std::vector<PortSample>>::absent(sockets.why(), sockets.source());
    baselines.ports_at = now;
    baselines.ports_built_live = ports_wanted;
    s.ports = *baselines.ports;
    s.ports_age = std::chrono::milliseconds{0};
    return;
  }

  TcpHealthStats tcp_health = s.tcp_health.value_or(TcpHealthStats{});
  tcp_health.established = sockets->tcp_established;
  tcp_health.time_wait = sockets->tcp_time_wait;
  tcp_health.close_wait = sockets->tcp_close_wait;
  tcp_health.syn_sent = sockets->tcp_syn_sent;
  baselines.tcp_health = tcp_health;
  s.tcp_health = tcp_health;

  if (!ports_wanted && baselines.ports) {
    baselines.ports_at = now;
    baselines.ports_built_live = false;
    s.ports = *baselines.ports;
    s.ports_age = std::chrono::milliseconds{0};
    return;
  }

  std::unordered_map<std::uint64_t, const TcpSocket*> listening;
  listening.reserve(sockets->sockets.size());
  for (const auto& socket : sockets->sockets) {
    if (socket.listening) listening.emplace(socket.inode, &socket);
  }

  // New listeners must not wait for the 30 s fd-detail tier to acquire an
  // owner. Scan fds only when a listening inode is unknown to every cached
  // map; in steady state this costs nothing, and a freshly started dev server
  // becomes actionable on the next one-second port refresh.
  std::unordered_set<std::uint64_t> known_inodes;
  for (const auto& [key, detail] : baselines.process_details) {
    (void)key;
    for (const auto inode : detail.socket_inodes) known_inodes.insert(inode);
  }
  constexpr auto kOwnerRetry = std::chrono::seconds{10};
  for (auto it = baselines.socket_owner_misses.begin();
       it != baselines.socket_owner_misses.end();) {
    if (!listening.contains(it->first)) {
      it = baselines.socket_owner_misses.erase(it);
    } else {
      ++it;
    }
  }
  const uid_t self_uid = ::geteuid();
  std::unordered_set<std::uint64_t> missing;
  for (const auto& [inode, socket] : listening) {
    if (known_inodes.contains(inode)) continue;
    // A socket created by another user can never have its /proc/<pid>/fd map
    // read by this unprivileged monitor. It is honestly reported as
    // `root (perm)`; scanning every process again would only burn CPU.
    if (socket->uid != self_uid) continue;
    const auto miss = baselines.socket_owner_misses.find(inode);
    if (miss != baselines.socket_owner_misses.end() && now - miss->second < kOwnerRetry) {
      continue;
    }
    missing.insert(inode);
  }
  const ProcessSummary* processes =
      s.processes.available() ? (*s.processes).get() : nullptr;
  if (!missing.empty() && processes != nullptr) {
    // Sweeping every /proc/<pid>/fd on every new ephemeral socket (browsers
    // and gvfs open them constantly) was measurable idle cost. First scan the
    // processes already known to own sockets; that covers a new listener from
    // an existing server. Only when that fails does a full sweep follow, and a
    // failed identity is then cached for 10 s.
    std::unordered_set<int> known_servers;
    for (const auto& [key, detail] : baselines.process_details) {
      (void)key;
      if (!detail.socket_inodes.empty()) known_servers.insert(detail.pid.v);
    }
    std::unordered_set<int> scanned;
    const auto sweep = [&](bool only_known_servers) {
      for (const auto& process : processes->all) {
        if (missing.empty()) break;
        if (process.kernel_thread) continue;
        if (only_known_servers && !known_servers.contains(process.pid.v)) continue;
        if (!scanned.insert(process.pid.v).second) continue;
        const auto fds = linux_sources::process_fds(process.pid, baselines.collect_gpu_processes);
        if (!fds.available()) continue;
        const std::uint64_t key =
            (static_cast<std::uint64_t>(static_cast<std::uint32_t>(process.pid.v)) << 32) |
            (process.starttime & 0xFFFFFFFFULL);
        const auto detail_it = baselines.process_details.find(key);
        if (detail_it == baselines.process_details.end()) continue;
        for (const auto inode : fds->socket_inodes) {
          const auto want = missing.find(inode);
          if (want == missing.end()) continue;
          if (std::find(detail_it->second.socket_inodes.begin(),
                        detail_it->second.socket_inodes.end(),
                        inode) == detail_it->second.socket_inodes.end()) {
            detail_it->second.socket_inodes.push_back(inode);
          }
          baselines.socket_owner_misses.erase(inode);
          missing.erase(want);
        }
      }
    };
    sweep(true);
    if (!missing.empty()) sweep(false);
  }
  for (const auto inode : missing) baselines.socket_owner_misses[inode] = now;

  std::unordered_map<std::uint64_t, const Baselines::ProcessDetail*> owner_by_inode;
  for (const auto& [key, detail] : baselines.process_details) {
    (void)key;
    for (const auto inode : detail.socket_inodes) {
      if (!listening.contains(inode)) continue;
      // When master + forked workers share a listening socket inode, prefer the
      // lowest PID (master/listener creator) deterministically over hash order.
      const auto it = owner_by_inode.find(inode);
      if (it == owner_by_inode.end() || detail.pid.v < it->second->pid.v) {
        owner_by_inode[inode] = &detail;
      }
    }
  }

  std::vector<std::pair<int, std::size_t>> pid_index;
  std::vector<std::pair<int, std::size_t>> child_edges;
  if (processes != nullptr) {
    pid_index.reserve(processes->all.size());
    child_edges.reserve(processes->all.size());
    for (std::size_t i = 0; i < processes->all.size(); ++i) {
      const auto& process = processes->all[i];
      pid_index.emplace_back(process.pid.v, i);
      if (process.ppid > 0) child_edges.emplace_back(process.ppid, i);
    }
    std::sort(pid_index.begin(), pid_index.end(),
              [](const auto& a, const auto& b) { return a.first < b.first; });
    std::sort(child_edges.begin(), child_edges.end(),
              [](const auto& a, const auto& b) { return a.first < b.first; });
  }
  const auto find_proc = [&](int pid) -> const ProcessSample* {
    const auto it = std::lower_bound(pid_index.begin(), pid_index.end(), pid,
                                     [](const auto& entry, int target) { return entry.first < target; });
    if (it == pid_index.end() || it->first != pid) return nullptr;
    return &processes->all[it->second];
  };
  std::vector<int> desc_stack;
  std::vector<int> desc_seen;
  const auto descendant_count = [&](int root) {
    int count = 0;
    desc_stack.clear();
    desc_seen.clear();
    desc_stack.push_back(root);
    while (!desc_stack.empty() && count < 512) {
      const int pid = desc_stack.back();
      desc_stack.pop_back();
      if (std::find(desc_seen.begin(), desc_seen.end(), pid) != desc_seen.end()) continue;
      desc_seen.push_back(pid);
      auto it = std::lower_bound(child_edges.begin(), child_edges.end(), pid,
                                 [](const auto& entry, int target) { return entry.first < target; });
      for (; it != child_edges.end() && it->first == pid; ++it) {
        const auto& child = processes->all[it->second];
        if (child.kernel_thread) continue;
        ++count;
        desc_stack.push_back(child.pid.v);
      }
    }
    return count;
  };

  struct PortMergeKey {
    std::uint16_t port{0};
    std::int32_t pid{0};
    bool udp{false};
    bool mapped{false};
    std::string_view label;
    bool operator==(const PortMergeKey&) const = default;
  };
  struct PortMergeHash {
    std::size_t operator()(const PortMergeKey& k) const noexcept {
      std::size_t h = std::hash<std::uint16_t>{}(k.port);
      h ^= std::hash<std::int32_t>{}(k.pid) + 0x9e3779b9U + (h << 6) + (h >> 2);
      h ^= std::hash<std::string_view>{}(k.label) + 0x9e3779b9U + (h << 6) + (h >> 2);
      h ^= static_cast<std::size_t>((k.udp ? 2U : 0U) | (k.mapped ? 1U : 0U));
      return h;
    }
  };

  std::vector<PortSample> rows;
  rows.reserve(listening.size());
  std::unordered_map<PortMergeKey, std::size_t, PortMergeHash> index_of;
  for (const auto& [inode, socket] : listening) {
    (void)inode;
    PortSample row;
    row.port = socket->local_port;
    row.inode = socket->inode;
    row.udp = socket->udp;
    row.bind_address = socket->local_ip;
    row.bind_any = socket->bind_any;
    row.bind_loopback = socket->bind_loopback;
    row.hidden_default = is_hidden_default_port(row.port);
    const auto owner = owner_by_inode.find(socket->inode);
    if (owner != owner_by_inode.end()) {
      const auto& detail = *owner->second;
      row.pid = detail.pid;
      row.starttime = detail.starttime;
      row.process = detail.name;
      row.user = detail.user;
      row.container = detail.container;
      row.app = detail.app;
      row.cwd = detail.cwd;
      row.cmdline = detail.cmdline;
      row.service = detail.service;
      row.stop_command = detail.stop_command;
      row.container_managed = !detail.container.empty();
      row.system_service = !detail.service.empty();
      row.mapped = true;
      row.child_count = descendant_count(row.pid.v);
      // Walk at most six ancestors; stop before an interactive shell,
      // terminal multiplexer or the system manager. A runner/watcher is the
      // actionable owner, because killing only its child respawns the server.
      int cursor = row.pid.v;
      for (int level = 0; level < 6; ++level) {
        const auto* proc = find_proc(cursor);
        if (proc == nullptr) break;
        const int parent = proc->ppid;
        if (parent <= 2) break;
        const auto* ancestor = find_proc(parent);
        if (ancestor == nullptr) break;
        if (is_watcher_stop_process(ancestor->name)) break;
        if (is_watcher_process(ancestor->name) || ancestor->name == proc->name) {
          row.parent = std::format("\u2190 {} (+{})", ancestor->name, descendant_count(parent));
          break;
        }
        cursor = parent;
      }
      if (row.parent.empty()) {
        if (!detail.container.empty()) {
          row.parent = "container " + detail.container;
        } else if (!detail.service.empty()) {
          row.parent = "systemd (" + detail.service + ")";
        } else {
          // Walk up past sudo / session wrappers (up to 6 hops) to find a
          // supervising systemd service or container.
          int anc = row.pid.v;
          for (int hop = 0; hop < 6; ++hop) {
            const auto* proc = find_proc(anc);
            if (proc == nullptr) break;
            const int ppid = proc->ppid;
            if (ppid <= 2) break;
            const auto* parent_proc = find_proc(ppid);
            if (parent_proc == nullptr) break;
            const std::uint64_t pkey =
                (static_cast<std::uint64_t>(static_cast<std::uint32_t>(ppid)) << 32) |
                (parent_proc->starttime & 0xFFFFFFFFULL);
            const auto pdet = baselines.process_details.find(pkey);
            if (pdet != baselines.process_details.end()) {
              if (!pdet->second.service.empty()) {
                row.service = pdet->second.service;
                row.system_service = true;
                row.stop_command = pdet->second.stop_command;
                row.parent = "systemd (" + pdet->second.service + ") \u2191";
                break;
              }
              if (!pdet->second.container.empty()) {
                row.container = pdet->second.container;
                row.container_managed = true;
                row.stop_command = pdet->second.stop_command;
                row.parent = "container " + pdet->second.container + " \u2191";
                break;
              }
            }
            anc = ppid;
          }
          if (row.parent.empty()) row.parent = "host";
        }
      }
    } else {
      row.user = username_of(static_cast<std::int32_t>(socket->uid), baselines.users);
      row.process = row.user.empty() ? "unmapped (perm)" : row.user + " (perm)";
      row.parent = socket->uid == 0
                       ? "root (perm)"
                       : (row.user.empty() ? std::format("uid {} (perm)", socket->uid)
                                           : row.user + " (perm)");
    }
    const auto count_it =
        sockets->port_counts.find(SocketSummary::port_key(row.port, row.udp));
    if (count_it != sockets->port_counts.end()) {
      row.established = count_it->second.established;
      row.time_wait = count_it->second.time_wait;
      row.close_wait = count_it->second.close_wait;
    }
    // IPv4/IPv6 duplicates, and multiple sockets of one service, are one row
    // with a socket count. Exposure merges upward: any wildcard bind wins.
    const PortMergeKey key{
        row.port,
        row.mapped ? row.pid.v : 0,
        row.udp,
        row.mapped,
        row.mapped ? std::string_view{row.container} : std::string_view{row.user},
    };
    const auto existing = index_of.find(key);
    if (existing == index_of.end()) {
      rows.push_back(std::move(row));
      const PortMergeKey stable_key{
          rows.back().port,
          rows.back().mapped ? rows.back().pid.v : 0,
          rows.back().udp,
          rows.back().mapped,
          rows.back().mapped ? std::string_view{rows.back().container}
                             : std::string_view{rows.back().user},
      };
      index_of.emplace(stable_key, rows.size() - 1);
    } else {
      auto& merged = rows[existing->second];
      ++merged.sockets;
      if (row.bind_any && !merged.bind_any) {
        merged.bind_any = true;
        merged.bind_loopback = false;
        merged.bind_address = row.bind_address;
      } else if (!row.bind_loopback && merged.bind_loopback) {
        merged.bind_loopback = false;
        merged.bind_address = row.bind_address;
      }
    }
  }
  std::sort(rows.begin(), rows.end(), [](const PortSample& a, const PortSample& b) {
    if (a.port != b.port) return a.port < b.port;
    if (a.udp != b.udp) return !a.udp;
    if (a.mapped != b.mapped) return a.mapped;
    return a.process < b.process;
  });
  baselines.ports = Metric<std::vector<PortSample>>::ok(
      std::move(rows), SourceId{"/proc/net/tcp + /proc/<pid>/fd"});
  baselines.ports_at = now;
  baselines.ports_built_live = ports_wanted;
  s.ports = *baselines.ports;
  s.ports_age = std::chrono::milliseconds{0};

  if (baselines.collect_connections && processes != nullptr) {
    std::unordered_map<std::uint64_t, const TcpSocket*> active_owned_by_inode;
    for (const auto& socket : sockets->sockets) {
      if (socket.listening || socket.inode == 0) continue;
      if (socket.uid != self_uid) continue;
      if (socket.state == SocketState::Established || socket.state == SocketState::CloseWait ||
          socket.state == SocketState::SynSent || socket.state == SocketState::SynRecv) {
        const auto miss = baselines.socket_owner_misses.find(socket.inode);
        if (miss != baselines.socket_owner_misses.end() && now - miss->second < kOwnerRetry) {
          continue;
        }
        active_owned_by_inode.emplace(socket.inode, &socket);
      }
    }
    std::unordered_map<std::uint64_t, const ProcessSample*> owner_of_active;
    // Reuse cached process_details socket inodes before falling back to live fd walks.
    for (const auto& [pkey, detail] : baselines.process_details) {
      (void)pkey;
      if (detail.socket_inodes.empty()) continue;
      const auto* proc = find_proc(detail.pid.v);
      if (proc == nullptr || proc->starttime != detail.starttime) continue;
      for (const auto inode : detail.socket_inodes) {
        if (active_owned_by_inode.contains(inode)) owner_of_active.emplace(inode, proc);
      }
    }
    if (owner_of_active.size() < active_owned_by_inode.size()) {
      for (const auto& process : processes->all) {
        if (process.kernel_thread) continue;
        const auto fds = linux_sources::process_fds(process.pid, baselines.collect_gpu_processes);
        if (!fds.available()) continue;
        for (const auto inode : fds->socket_inodes) {
          if (active_owned_by_inode.contains(inode)) owner_of_active.try_emplace(inode, &process);
        }
      }
      for (const auto& [inode, sock] : active_owned_by_inode) {
        (void)sock;
        if (!owner_of_active.contains(inode)) baselines.socket_owner_misses[inode] = now;
      }
    }
    struct ConnMergeKey {
      std::int32_t pid{0};
      std::uint16_t remote_port{0};
      SocketState state{SocketState::Other};
      bool udp{false};
      std::string_view remote_ip;
      bool operator==(const ConnMergeKey&) const = default;
    };
    struct ConnMergeHash {
      std::size_t operator()(const ConnMergeKey& k) const noexcept {
        std::size_t h = std::hash<std::int32_t>{}(k.pid);
        h ^= std::hash<std::uint16_t>{}(k.remote_port) + 0x9e3779b9U + (h << 6) + (h >> 2);
        h ^= std::hash<std::string_view>{}(k.remote_ip) + 0x9e3779b9U + (h << 6) + (h >> 2);
        h ^= static_cast<std::size_t>(k.state) << 1 | (k.udp ? 1U : 0U);
        return h;
      }
    };
    std::vector<ConnectionSample> conns;
    conns.reserve(sockets->sockets.size());
    std::unordered_map<ConnMergeKey, std::size_t, ConnMergeHash> conn_idx;
    for (const auto& socket : sockets->sockets) {
      if (socket.listening) continue;
      if (socket.state != SocketState::Established && socket.state != SocketState::CloseWait &&
          socket.state != SocketState::SynSent && socket.state != SocketState::SynRecv &&
          socket.state != SocketState::TimeWait) {
        continue;
      }
      ConnectionSample c;
      c.udp = socket.udp;
      c.state = socket.state;
      c.local_port = socket.local_port;
      c.remote_ip = socket.remote_ip;
      c.remote_port = socket.remote_port;
      if (const auto own = owner_of_active.find(socket.inode); own != owner_of_active.end()) {
        c.pid = own->second->pid;
        c.starttime = own->second->starttime;
        c.process = own->second->name;
        c.user = own->second->user;
      } else if (socket.state == SocketState::TimeWait) {
        c.process = "[kernel time_wait]";
      } else {
        c.process = socket.uid == 0 ? "root (perm)" : "unmapped";
      }
      const ConnMergeKey ckey{c.pid.v, c.remote_port, c.state, c.udp, c.remote_ip};
      const auto found = conn_idx.find(ckey);
      if (found == conn_idx.end()) {
        conns.push_back(std::move(c));
        const ConnMergeKey stable_ckey{conns.back().pid.v, conns.back().remote_port,
                                       conns.back().state, conns.back().udp,
                                       conns.back().remote_ip};
        conn_idx.emplace(stable_ckey, conns.size() - 1);
      } else {
        ++conns[found->second].count;
      }
    }
    std::sort(conns.begin(), conns.end(), [](const ConnectionSample& a, const ConnectionSample& b) {
      if (a.state != b.state) return static_cast<int>(a.state) < static_cast<int>(b.state);
      if (a.count != b.count) return a.count > b.count;
      return a.process < b.process;
    });
    s.connections = Metric<std::vector<ConnectionSample>>::ok(
        std::move(conns), SourceId{"/proc/net/tcp + /proc/<pid>/fd"});
  }
}
}  // namespace vt::collect_internal
