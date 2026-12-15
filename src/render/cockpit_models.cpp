#include "render/cockpit.hpp"
#include "render/cockpit_internal.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <charconv>
#include <cmath>
#include <format>
#include <limits>
#include <map>
#include <numeric>
#include <optional>
#include <ranges>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include "domain/format.hpp"
#include "domain/text.hpp"

namespace vt {
using namespace render_internal;

ProcViewport process_viewport(const std::vector<ProcRow>& rows, Pid selected,
                              int area_height) {
  ProcViewport view;
  view.rows = std::max(0, area_height - 1);
  for (int i = 0; i < static_cast<int>(rows.size()); ++i) {
    if (rows[static_cast<std::size_t>(i)].pid.v == selected.v) {
      view.selected = i;
      break;
    }
  }
  if (view.selected < 0 && !rows.empty() && selected.v == 0) view.selected = 0;
  int first = 0;
  if (view.selected >= 0) {
    if (view.selected < first) first = view.selected;
    if (view.selected >= first + view.rows) first = view.selected - view.rows + 1;
  }
  view.first = std::clamp(first, 0, std::max(0, static_cast<int>(rows.size()) - view.rows));
  return view;
}

namespace render_internal {
namespace {
bool process_matches(const ProcessSample& process, std::string_view query) {
  if (query.empty()) return true;
  // PRD token semantics: ":port" matches any owned listening port, "@name"
  // matches the container/cgroup; everything else is a general substring.
  const auto port_matches_query = [query](std::string_view port) {
    return contains_icase(port, query);
  };
  if (query.front() == ':') {
    return std::any_of(process.ports.begin(), process.ports.end(), port_matches_query);
  }
  if (query.front() == '@') {
    return contains_icase(process.container, query.substr(1));
  }
  std::array<char, 24> pid_buf{};
  const auto [pid_end, pid_ec] =
      std::to_chars(pid_buf.data(), pid_buf.data() + pid_buf.size(), process.pid.v);
  const std::string_view pid_sv =
      pid_ec == std::errc{}
          ? std::string_view(pid_buf.data(), static_cast<std::size_t>(pid_end - pid_buf.data()))
          : std::string_view{};
  if (contains_icase(process.name, query) || contains_icase(pid_sv, query) ||
      contains_icase(process.user, query) || contains_icase(process.container, query)) {
    return true;
  }
  return std::any_of(process.ports.begin(), process.ports.end(), port_matches_query);
}
}  // namespace

bool port_matches(const PortSample& port, std::string_view query) {
  if (query.empty()) return true;
  std::array<char, 16> port_buf{};
  port_buf[0] = ':';
  const auto [pend, pec] =
      std::to_chars(port_buf.data() + 1, port_buf.data() + port_buf.size(), port.port);
  const std::string_view text =
      pec == std::errc{}
          ? std::string_view(port_buf.data(), static_cast<std::size_t>(pend - port_buf.data()))
          : std::string_view{};
  if (query.front() == ':') return contains_icase(text, query);
  if (query.front() == '@') return contains_icase(port.container, query.substr(1));
  std::array<char, 24> pid_buf{};
  const auto [id_end, id_ec] =
      std::to_chars(pid_buf.data(), pid_buf.data() + pid_buf.size(), port.pid.v);
  const std::string_view pid_sv =
      id_ec == std::errc{}
          ? std::string_view(pid_buf.data(), static_cast<std::size_t>(id_end - pid_buf.data()))
          : std::string_view{};
  return contains_icase(text, query) || contains_icase(port.process, query) ||
         contains_icase(port.app, query) || contains_icase(port.cwd, query) ||
         contains_icase(port.parent, query) || contains_icase(port.service, query) ||
         contains_icase(port.cmdline, query) || contains_icase(port.bind_address, query) ||
         contains_icase(pid_sv, query) || contains_icase(port.user, query) ||
         contains_icase(port.container, query);
}

static bool multicast_bind(std::string_view address) {
  if (address.starts_with("ff")) return true;  // IPv6 ff00::/8
  int first = 0;
  std::size_t digits = 0;
  while (digits < address.size() && address[digits] >= '0' && address[digits] <= '9') {
    first = first * 10 + (address[digits] - '0');
    ++digits;
  }
  return digits > 0 && first >= 224 && first <= 239;  // IPv4 224.0.0.0/4
}

static bool port_is_exposed(const PortSample& port) {
  // A multicast group (mDNS, SSDP, WS-Discovery) is a local discovery socket,
  // not a service another host can connect to. Counting it as "exposed" buried
  // the three ports a developer actually cares about under 26 ephemeral ones.
  return port.bind_any ||
         (!port.bind_loopback && !port.bind_address.empty() &&
          !multicast_bind(port.bind_address));
}

std::string port_bind_label(const PortSample& port) {
  if (port.bind_any) {
    return (port.bind_address.empty() ? "0.0.0.0" : port.bind_address) + " *";
  }
  if (port.bind_loopback) return "local";
  return port.bind_address;
}
}  // namespace render_internal

using namespace render_internal;

std::string_view lens_name(Lens lens) {
  switch (lens) {
    case Lens::Apps: return "Apps";
    case Lens::Services: return "Services";
    case Lens::Containers: return "Containers";
    case Lens::Ports: return "Ports";
    case Lens::Tree: return "Tree";
  }
  return "Apps";
}

std::string_view port_lens_name(PortLens lens) {
  switch (lens) {
    case PortLens::Dev: return "Dev";
    case PortLens::Exposed: return "Exposed";
    case PortLens::All: return "All";
    case PortLens::Conns: return "Conns";
    case PortLens::Ifaces: return "Ifaces";
  }
  return "Dev";
}

std::vector<ProcRow> build_port_rows(const Snapshot& snapshot, const CockpitState& state) {
  std::vector<ProcRow> rows;
  const ProcessSummary* processes =
      snapshot.processes.available() ? (*snapshot.processes).get() : nullptr;
  const bool workspace4 = state.workspace == 4 && state.focus == PanelId::Ports;
  const PortLens lens = workspace4 ? state.port_lens : PortLens::Dev;
  const bool search = !state.filter.empty();
  const bool reveal = state.show_hidden;
  const auto fill_process = [&](ProcRow& row) {
    if (processes == nullptr || row.pid.v <= 0) return;
    for (const auto& process : processes->all) {
      if (process.pid.v != row.pid.v) continue;
      if (row.starttime != 0 && process.starttime != row.starttime) continue;
      row.state = process.state_char;
      row.cpu = process.cpu_percent;
      row.mem = process.rss;
      if (row.user.empty()) row.user = process.user;
      if (row.container.empty()) row.container = process.container;
      return;
    }
  };
  const auto append = [&](const PortSample& port) {
    ProcRow row;
    row.pid = port.pid;
    row.name = port.app.empty() ? port.process : port.app;
    row.user = port.user;
    row.starttime = port.starttime;
    row.port_number = port.port;
    row.udp = port.udp;
    row.port = ":" + std::to_string(port.port);
    row.bind = port_bind_label(port);
    row.bind_any = port.bind_any;
    row.cwd = port.cwd;
    row.parent = port.parent;
    row.service = port.service;
    row.sockets = port.sockets;
    row.established = port.established;
    row.time_wait = port.time_wait;
    row.close_wait = port.close_wait;
    row.hidden_default = port.hidden_default;
    row.container = port.container;
    fill_process(row);
    rows.push_back(std::move(row));
  };

  if (snapshot.ports.available()) {
    for (const auto& port : *snapshot.ports) {
      if (!port_matches(port, state.filter)) continue;
      if (lens == PortLens::Dev && !search && !reveal && port.hidden_default) continue;
      if (lens == PortLens::Exposed) {
        if (!port_is_exposed(port)) continue;
        // Exposed means "what I should care about is reachable", not the raw
        // discovery/UDP churn. `a` or a search still reveals the noise.
        if (!search && !reveal && port.hidden_default) continue;
      }
      append(port);
    }
  } else if (processes != nullptr) {
    // Compatibility path for snapshots built before the socket table existed
    // (tests and one-tick fallback): derive the rows from process metadata.
    for (const auto& process : processes->all) {
      if (process.kernel_thread && !state.show_kernel) continue;
      for (const auto& port : process.ports) {
        PortSample sample;
        sample.port = 0;
        sample.pid = process.pid;
        sample.starttime = process.starttime;
        sample.process = process.name;
        sample.app = process.name;
        sample.user = process.user;
        sample.container = process.container;
        sample.mapped = true;
        if (port.size() > 1) {
          const auto parsed = std::from_chars(port.data() + 1, port.data() + port.size(),
                                              sample.port);
          if (parsed.ec != std::errc{}) sample.port = 0;
        }
        sample.hidden_default = sample.port >= 32768 || sample.port == 53 ||
                                sample.port == 68 || sample.port == 123 ||
                                sample.port == 323 || sample.port == 631 ||
                                sample.port == 1900 || sample.port == 5353 ||
                                sample.port == 5355 || sample.port == 3702 ||
                                sample.port == 27500;
        if (!port_matches(sample, state.filter)) continue;
        if (lens == PortLens::Dev && !search && !reveal && sample.hidden_default) continue;
        if (lens == PortLens::Exposed) {
          if (!port_is_exposed(sample)) continue;
          if (!search && !reveal && sample.hidden_default) continue;
        }
        append(sample);
      }
    }
  }
  // All (and the Workloads "a" view) groups identical (proto, port, process)
  // sockets so four mDNS rows become one msedge (x2) row.
  if (lens == PortLens::All || (!workspace4 && state.show_hidden)) {
    std::vector<ProcRow> grouped;
    std::unordered_map<std::string, std::size_t> index;
    for (auto& row : rows) {
      const std::string key = std::format("{}:{}:{}", row.udp, row.port_number, row.name);
      const auto found = index.find(key);
      if (found == index.end()) {
        index.emplace(key, grouped.size());
        grouped.push_back(std::move(row));
      } else {
        grouped[found->second].sockets += row.sockets;
      }
    }
    rows = std::move(grouped);
  }
  std::sort(rows.begin(), rows.end(), [](const ProcRow& a, const ProcRow& b) {
    if (a.port_number != b.port_number) return a.port_number < b.port_number;
    if (a.udp != b.udp) return !a.udp;
    return a.name < b.name;
  });
  return rows;
}

std::vector<const NetSample*> visible_interfaces(const Snapshot& snapshot,
                                                 const CockpitState& state) {
  std::vector<const NetSample*> out;
  if (!snapshot.net.available()) return out;
  std::string query = state.filter;
  std::transform(query.begin(), query.end(), query.begin(),
                 [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  for (const auto& iface : *snapshot.net) {
    const bool quiet = iface.name == "lo" || iface.state == "down" ||
                       (iface.is_virtual && iface.rx_bps.value_or(0.0) <= 0.0 &&
                        iface.tx_bps.value_or(0.0) <= 0.0);
    if (!state.show_hidden && quiet) continue;
    if (!query.empty()) {
      std::string hay = iface.name + " " + iface.ipv4 + " " + iface.state;
      std::transform(hay.begin(), hay.end(), hay.begin(),
                     [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
      if (hay.find(query) == std::string::npos) continue;
    }
    out.push_back(&iface);
  }
  std::sort(out.begin(), out.end(), [](const NetSample* a, const NetSample* b) {
    return a->name < b->name;
  });
  return out;
}

std::vector<const ProcessSample*> build_io_culprits(const Snapshot& snapshot,
                                                    const CockpitState& state) {
  std::vector<const ProcessSample*> out;
  if (!snapshot.processes.available()) return out;
  const ProcessSummary& processes = **snapshot.processes;
  std::string query = state.filter;
  std::transform(query.begin(), query.end(), query.begin(),
                 [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  for (const auto& process : processes.all) {
    if (process.kernel_thread) continue;
    const double io = process.io_read_bps.value_or(0.0) + process.io_write_bps.value_or(0.0);
    const std::uint64_t sess_io =
        process.session_io_read.value_or(0) + process.session_io_write.value_or(0);
    if (io <= 0.0 && process.state_char != 'D' && sess_io == 0) continue;
    if (!query.empty()) {
      std::string hay = process.name + " " + std::to_string(process.pid.v);
      std::transform(hay.begin(), hay.end(), hay.begin(),
                     [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
      if (hay.find(query) == std::string::npos) continue;
    }
    out.push_back(&process);
  }
  std::sort(out.begin(), out.end(), [](const ProcessSample* a, const ProcessSample* b) {
    const double ia = a->io_read_bps.value_or(0.0) + a->io_write_bps.value_or(0.0);
    const double ib = b->io_read_bps.value_or(0.0) + b->io_write_bps.value_or(0.0);
    if (ia != ib) return ia > ib;
    if ((a->state_char == 'D') != (b->state_char == 'D')) return a->state_char == 'D';
    const std::uint64_t sa = a->session_io_read.value_or(0) + a->session_io_write.value_or(0);
    const std::uint64_t sb = b->session_io_read.value_or(0) + b->session_io_write.value_or(0);
    if (sa != sb) return sa > sb;
    return a->pid.v < b->pid.v;
  });
  return out;
}

std::vector<ProcRow> build_process_rows(const Snapshot& snapshot, const CockpitState& state) {
  if (state.lens == Lens::Ports) return build_port_rows(snapshot, state);
  std::vector<ProcRow> rows;
  if (!snapshot.processes.available()) return rows;
  const ProcessSummary& processes = **snapshot.processes;
  const auto matches = [&state](const ProcessSample& process) {
    return process_matches(process, state.filter);
  };
  const auto allowed = [&state](const ProcessSample& process) {
    return state.show_kernel || !process.kernel_thread;
  };
  const auto visible_port_badge = [&state](const std::vector<std::string>& ports) -> std::string {
    std::string first;
    int extra = 0;
    const bool filter_port = !state.filter.empty() && state.filter.front() == ':';
    for (const auto& tag : ports) {
      const std::uint16_t num = parse_port_tag(tag);
      const bool hidden = num != 0 && is_hidden_default_port(num);
      if (hidden && !state.show_hidden &&
          !(filter_port && contains_icase(tag, state.filter.substr(1)))) {
        continue;
      }
      if (first.empty()) {
        first = tag;
      } else {
        ++extra;
      }
    }
    if (first.empty()) return {};
    return extra > 0 ? std::format("{} +{}", first, extra) : first;
  };
  const auto make_row = [&visible_port_badge](const ProcessSample& process) {
    ProcRow row;
    row.pid = process.pid;
    row.name = process.name;
    row.user = process.user;
    row.state = process.state_char;
    row.cpu = process.cpu_percent;
    row.mem = process.rss;
    row.io_bps = process.io_bps;
    row.fds = process.fds;
    row.fd_limit = process.fd_limit;
    row.port = visible_port_badge(process.ports);
    row.starttime = process.starttime;
    row.container = process.container;
    return row;
  };
  const auto state_rank = [](char proc_state) {
    switch (proc_state) {
      case 'D': return 4;
      case 'R': return 3;
      case 'T': return 2;
      case 'S': return 1;
      default: return 0;
    }
  };
  const auto worse_state = [&state_rank](char a, char b) {
    return state_rank(a) >= state_rank(b) ? a : b;
  };
  const auto row_less = [&](const ProcRow& a, const ProcRow& b) {
    int cmp = 0;
    switch (state.sort) {
      case SortColumn::Cpu: {
        const double cpu_a = a.cpu.value_or(-1.0);
        const double cpu_b = b.cpu.value_or(-1.0);
        cmp = cpu_a < cpu_b ? -1 : cpu_a > cpu_b ? 1 : 0;
        break;
      }
      case SortColumn::Memory:
        cmp = a.mem.v < b.mem.v ? -1 : a.mem.v > b.mem.v ? 1 : 0;
        break;
      case SortColumn::Pid:
        cmp = a.pid.v < b.pid.v ? -1 : a.pid.v > b.pid.v ? 1 : 0;
        break;
      case SortColumn::Name:
        cmp = a.name.compare(b.name);
        break;
      case SortColumn::State: {
        const int ra = state_rank(a.state);
        const int rb = state_rank(b.state);
        cmp = ra < rb ? -1 : ra > rb ? 1 : 0;
        break;
      }
      case SortColumn::Io: {
        const double ia = a.io_bps.value_or(-1.0);
        const double ib = b.io_bps.value_or(-1.0);
        cmp = ia < ib ? -1 : ia > ib ? 1 : 0;
        break;
      }
      case SortColumn::Fds: {
        const int fa = a.fds.value_or(-1);
        const int fb = b.fds.value_or(-1);
        cmp = fa < fb ? -1 : fa > fb ? 1 : 0;
        break;
      }
    }
    if (cmp == 0) cmp = a.pid.v < b.pid.v ? -1 : a.pid.v > b.pid.v ? 1 : 0;
    return state.sort_descending ? cmp > 0 : cmp < 0;
  };
  const auto apply_order_lock = [&state](std::vector<ProcRow>& list) {
    if (state.locked_order.empty()) return;
    std::vector<ProcRow> ordered;
    ordered.reserve(list.size());
    std::vector<std::uint8_t> taken(list.size(), 0);
    for (const Pid pid : state.locked_order) {
      for (std::size_t i = 0; i < list.size(); ++i) {
        if (taken[i] == 0 && list[i].pid.v == pid.v) {
          ordered.push_back(std::move(list[i]));
          taken[i] = 1;
          break;
        }
      }
    }
    for (std::size_t i = 0; i < list.size(); ++i) {
      if (taken[i] == 0) ordered.push_back(std::move(list[i]));
    }
    list = std::move(ordered);
  };

  if (state.lens == Lens::Apps || state.lens == Lens::Services ||
      state.lens == Lens::Containers) {
    struct Group {
      ProcRow row;
      std::vector<const ProcessSample*> members;
      const ProcessSample* leader{nullptr};
      std::vector<std::string> all_ports;
      double worst_fd_ratio{-1.0};
      std::string_view key;
    };
    std::vector<Group> groups;
    groups.reserve(processes.all.size());
    const auto fd_ratio_of = [](const ProcessSample& p) -> double {
      if (!p.fds.has_value() || !p.fd_limit.has_value() || *p.fd_limit <= 0) return -1.0;
      return static_cast<double>(*p.fds) / static_cast<double>(*p.fd_limit);
    };
    struct GroupedProcess {
      std::string_view key;
      const ProcessSample* process;
    };
    std::vector<GroupedProcess> visible;
    visible.reserve(processes.all.size());
    for (const auto& process : processes.all) {
      if (!allowed(process) || !matches(process)) continue;
      std::string_view key;
      if (state.lens == Lens::Containers) {
        if (process.container.empty()) continue;
        key = process.container;
      } else if (state.lens == Lens::Services) {
        if (process.service.empty() && process.container.empty()) continue;
        key = !process.service.empty() ? std::string_view(process.service)
                                       : std::string_view(process.container);
      } else {
        key = process.name;
      }
      visible.push_back(GroupedProcess{key, &process});
    }
    std::stable_sort(visible.begin(), visible.end(), [](const GroupedProcess& a,
                                                        const GroupedProcess& b) {
      return a.key < b.key;
    });
    for (const auto& item : visible) {
      const ProcessSample& process = *item.process;
      if (groups.empty() || item.key != groups.back().key) {
        ProcRow row = make_row(process);
        row.name = std::string(item.key);
        row.container_row = state.lens == Lens::Containers;
        Group g{std::move(row), {&process}, &process, process.ports, fd_ratio_of(process),
                item.key};
        groups.push_back(std::move(g));
      } else {
        auto& group = groups.back();
        auto& row = group.row;
        if (process.cpu_percent.has_value()) {
          // Sum CPU across members that already have a rate window; a single
          // newly spawned sibling (<1 scan window) must not erase the group's
          // active CPU load and sink it below 0.0%.
          row.cpu = row.cpu.value_or(0.0) + *process.cpu_percent;
        }
        row.mem.v += process.rss.v;
        if (process.io_bps.has_value()) {
          row.io_bps = row.io_bps.value_or(0.0) + *process.io_bps;
        }
        if (process.fds.has_value()) {
          row.fds = row.fds.value_or(0) + *process.fds;
        }
        // RLIMIT_NOFILE is per-process, never additive across processes. Keep
        // the tightest member's limit so FD saturation warnings stay accurate.
        const double ratio = fd_ratio_of(process);
        if (ratio > group.worst_fd_ratio) {
          group.worst_fd_ratio = ratio;
          row.fd_limit = process.fd_limit;
        } else if (!row.fd_limit.has_value() && process.fd_limit.has_value()) {
          row.fd_limit = process.fd_limit;
        }
        for (const auto& port : process.ports) {
          if (std::find(group.all_ports.begin(), group.all_ports.end(), port) ==
              group.all_ports.end()) {
            group.all_ports.push_back(port);
          }
        }
        // Track heaviest active member as the group leader for Inspect/Signal.
        const double cur_cpu = process.cpu_percent.value_or(-1.0);
        const double lead_cpu = group.leader->cpu_percent.value_or(-1.0);
        if (cur_cpu > lead_cpu || (cur_cpu == lead_cpu && process.rss.v > group.leader->rss.v)) {
          group.leader = &process;
          row.pid = process.pid;
          row.starttime = process.starttime;
        }
        if (row.container.empty()) row.container = process.container;
        row.state = worse_state(row.state, process.state_char);
        ++row.count;
        group.members.push_back(&process);
      }
    }
    for (auto& group : groups) {
      if (group.all_ports.size() > 1) {
        std::sort(group.all_ports.begin(), group.all_ports.end(),
                  [](std::string_view a, std::string_view b) {
                    const auto pa = parse_port_tag(a);
                    const auto pb = parse_port_tag(b);
                    return pa != pb ? pa < pb : a < b;
                  });
      }
      group.row.port = visible_port_badge(group.all_ports);
    }
    // Container limits come from the cgroup, not the sum of RSS. When
    // memory.current is unavailable the RSS sum is the only defensible
    // numerator, so it is used and the badge still says "lim".
    for (auto& group : groups) {
      if (state.lens != Lens::Containers) continue;
      group.row.limit_percent.reset();
      group.row.throttle_percent.reset();
      for (const auto* member : group.members) {
        if (member->cgroup_throttle_percent.has_value() &&
            (!group.row.throttle_percent.has_value() ||
             *member->cgroup_throttle_percent > *group.row.throttle_percent)) {
          group.row.throttle_percent = member->cgroup_throttle_percent;
        }
        if (member->cgroup_mem_limit.has_value() && member->cgroup_mem_limit->v > 0) {
          const double used = member->cgroup_memory_current.has_value()
                                  ? static_cast<double>(member->cgroup_memory_current->v)
                                  : static_cast<double>(group.row.mem.v);
          const double pct = std::clamp(
              used / static_cast<double>(member->cgroup_mem_limit->v) * 100.0, 0.0, 100.0);
          if (!group.row.limit_percent.has_value() || pct > *group.row.limit_percent) {
            group.row.limit_percent = pct;
          }
        }
      }
    }
    for (auto& group : groups) {
      group.row.fd_grouped = group.members.size() > 1;
      group.row.worst_fd_ratio = group.worst_fd_ratio;
      group.row.has_children =
          (state.lens == Lens::Apps || state.lens == Lens::Services) && group.members.size() > 1;
      group.row.expanded =
          group.row.has_children &&
          std::find(state.expanded_apps.begin(), state.expanded_apps.end(), group.row.name) !=
              state.expanded_apps.end();
    }
    std::vector<ProcRow> parents;
    parents.reserve(groups.size());
    std::vector<std::pair<std::string, bool>> group_meta;
    group_meta.reserve(groups.size());
    for (auto& group : groups) {
      group_meta.emplace_back(group.row.name, group.row.expanded);
      parents.push_back(std::move(group.row));
    }
    std::stable_sort(parents.begin(), parents.end(), row_less);
    apply_order_lock(parents);
    // Flatten in the same order; children stay adjacent to their group.
    std::unordered_map<std::string_view, std::size_t> parent_index;
    std::vector<std::vector<ProcRow>> children(parents.size());
    if (state.lens == Lens::Apps || state.lens == Lens::Services) {
      bool any_expanded = false;
      for (const auto& meta : group_meta) any_expanded = any_expanded || meta.second;
      if (any_expanded) {
        parent_index.reserve(parents.size());
        for (std::size_t i = 0; i < parents.size(); ++i) parent_index.emplace(parents[i].name, i);
      }
      for (std::size_t g = 0; g < groups.size(); ++g) {
        const auto parent = parent_index.find(group_meta[g].first);
        if (parent == parent_index.end() || !group_meta[g].second) continue;
        auto& out = children[parent->second];
        for (const auto* member : groups[g].members) {
          if (member == groups[g].leader) continue;  // parent row is the leader
          ProcRow child = make_row(*member);
          child.child = true;
          child.depth = 1;
          out.push_back(std::move(child));
        }
        std::sort(out.begin(), out.end(), [](const ProcRow& a, const ProcRow& b) {
          return a.pid.v < b.pid.v;
        });
      }
    }
    rows.reserve(parents.size() + parents.size() / 2);
    for (std::size_t i = 0; i < parents.size(); ++i) {
      rows.push_back(std::move(parents[i]));
      for (auto& child : children[i]) rows.push_back(std::move(child));
    }
    return rows;
  }

  // Tree lens. Every visible process is one row; connectors are derived from
  // the visible parent/child relation, and filtered-out parents become roots.
  std::vector<int> ppids;
  ppids.reserve(processes.all.size());
  for (const auto& process : processes.all) {
    if (!allowed(process) || !matches(process)) continue;
    rows.push_back(make_row(process));
    ppids.push_back(process.ppid);
  }
  std::vector<std::size_t> by_pid(rows.size());
  std::iota(by_pid.begin(), by_pid.end(), std::size_t{0});
  std::sort(by_pid.begin(), by_pid.end(),
            [&](std::size_t a, std::size_t b) { return rows[a].pid.v < rows[b].pid.v; });
  const auto row_of_pid = [&](int pid) -> std::size_t {
    const auto it = std::lower_bound(by_pid.begin(), by_pid.end(), pid, [&](std::size_t idx,
                                                                            int value) {
      return rows[idx].pid.v < value;
    });
    return (it != by_pid.end() && rows[*it].pid.v == pid) ? *it : rows.size();
  };
  std::vector<std::vector<std::size_t>> children(rows.size());
  std::vector<std::size_t> roots;
  for (std::size_t i = 0; i < rows.size(); ++i) {
    const std::size_t parent_row = ppids[i] > 0 ? row_of_pid(ppids[i]) : rows.size();
    if (parent_row != rows.size()) {
      children[parent_row].push_back(i);
    } else {
      roots.push_back(i);
    }
  }
  // A PID-ordered tree anchors on PID 1 and buries an active user session
  // under idle daemons. Rank each sibling subtree by aggregate CPU and whether
  // anything inside it is running or blocked, so the heavy branch surfaces
  // first. Within a branch every descendant contributes to the score.
  std::vector<double> subtree_cpu(rows.size(), 0.0);
  std::vector<std::uint8_t> subtree_active(rows.size(), 0);
  std::vector<char> score_state(rows.size(), 0);
  const auto score_subtree = [&](auto&& self, std::size_t index) -> void {
    if (score_state[index] == 2 || score_state[index] == 1) return;
    score_state[index] = 1;
    double cpu = rows[index].cpu.value_or(0.0);
    bool active = rows[index].state == 'R' || rows[index].state == 'D';
    for (const std::size_t child : children[index]) {
      self(self, child);
      cpu += subtree_cpu[child];
      active = active || subtree_active[child] != 0;
    }
    subtree_cpu[index] = cpu;
    subtree_active[index] = active;
    score_state[index] = 2;
  };
  for (std::size_t i = 0; i < rows.size(); ++i) score_subtree(score_subtree, i);
  const auto sort_siblings = [&](std::vector<std::size_t>& list) {
    std::sort(list.begin(), list.end(), [&](std::size_t a, std::size_t b) {
      if (subtree_active[a] != subtree_active[b]) {
        return static_cast<bool>(subtree_active[a]);
      }
      if (subtree_cpu[a] != subtree_cpu[b]) return subtree_cpu[a] > subtree_cpu[b];
      return rows[a].pid.v < rows[b].pid.v;
    });
  };
  sort_siblings(roots);
  for (auto& list : children) sort_siblings(list);
  struct Visit {
    std::size_t index{0};
    std::uint32_t ancestor_last_mask{0};
    bool last_child{false};
    int depth{0};
  };
  std::vector<ProcRow> ordered;
  ordered.reserve(rows.size());
  std::vector<std::uint8_t> visited(rows.size(), 0);
  std::vector<Visit> stack;
  for (const std::size_t root : std::views::reverse(roots)) {
    stack.push_back(Visit{root, 0, false, 0});
  }
  while (!stack.empty()) {
    const Visit visit = stack.back();
    stack.pop_back();
    if (visited[visit.index] != 0) continue;
    visited[visit.index] = 1;
    ProcRow row = rows[visit.index];
    row.depth = visit.depth;
    row.ancestor_last_mask = visit.ancestor_last_mask;
    row.last_child = visit.last_child;
    row.child = visit.depth > 0;
    ordered.push_back(std::move(row));
    const auto& list = children[visit.index];
    if (list.empty()) continue;
    for (std::size_t i = list.size(); i-- > 0;) {
      std::uint32_t mask = visit.ancestor_last_mask;
      if (visit.depth > 0 && visit.last_child) mask |= (1U << (visit.depth - 1));
      stack.push_back(Visit{list[i], mask, i + 1 == list.size(), visit.depth + 1});
    }
  }
  if (ordered.size() == rows.size()) return ordered;
  // A cycle in malformed /proc data: keep every row, sorted by pid, rather
  // than dropping the tail of the tree.
  std::sort(rows.begin(), rows.end(), [](const ProcRow& a, const ProcRow& b) {
    return a.pid.v < b.pid.v;
  });
  for (auto& row : rows) {
    row.depth = 0;
    row.ancestor_last_mask = 0;
    row.last_child = false;
    row.child = false;
  }
  return rows;
}

std::optional<SortColumn> process_sort_column_at(int area_width, int offset, bool with_delta) {
  const ProcColumnLayout columns = proc_columns(area_width, with_delta);
  const auto within = [offset](int start, int width) {
    return offset >= start && offset < start + width;
  };
  if (within(0, 7)) return SortColumn::Pid;
  if (within(9, columns.name_width)) return SortColumn::Name;
  const int state_start = 9 + columns.name_width + 2;
  if (within(state_start, 2)) return SortColumn::State;
  const int cpu_start = state_start + 3;
  if (within(cpu_start, 7)) return SortColumn::Cpu;
  const int mem_start = cpu_start + 8;
  if (within(mem_start, 7)) return SortColumn::Memory;
  int next = mem_start + 8;
  if (columns.show_delta) next += 9;
  if (columns.show_io && within(next, 10)) return SortColumn::Io;
  next += columns.show_io ? 11 : 0;
  if (columns.show_fds && within(next, 11)) return SortColumn::Fds;
  return std::nullopt;
}

const std::vector<ProcRow>& cached_workload_rows(const Snapshot& snapshot,
                                                 const CockpitState& state, bool ports_panel,
                                                 CockpitModelCache& cache) {
  const bool hit = cache.valid && cache.snapshot_ptr == &snapshot &&
                   cache.snapshot_at == snapshot.at &&
                   cache.ports_panel == ports_panel && cache.workspace == state.workspace &&
                   cache.lens == state.lens && cache.port_lens == state.port_lens &&
                   cache.sort == state.sort && cache.sort_descending == state.sort_descending &&
                   cache.show_kernel == state.show_kernel &&
                   cache.show_hidden == state.show_hidden &&
                   cache.order_locked == state.order_locked && cache.filter == state.filter &&
                   cache.expanded_apps == state.expanded_apps &&
                   std::ranges::equal(cache.locked_order, state.locked_order, {}, &Pid::v, &Pid::v);
  if (hit) return cache.rows;

  cache.rows = ports_panel ? build_port_rows(snapshot, state) : build_process_rows(snapshot, state);
  cache.snapshot_ptr = &snapshot;
  cache.snapshot_at = snapshot.at;
  cache.ports_panel = ports_panel;
  cache.workspace = state.workspace;
  cache.lens = state.lens;
  cache.port_lens = state.port_lens;
  cache.sort = state.sort;
  cache.sort_descending = state.sort_descending;
  cache.show_kernel = state.show_kernel;
  cache.show_hidden = state.show_hidden;
  cache.order_locked = state.order_locked;
  cache.filter = state.filter;
  cache.expanded_apps = state.expanded_apps;
  cache.locked_order = state.locked_order;
  cache.valid = true;
  return cache.rows;
}
}  // namespace vt
