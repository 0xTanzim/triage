#include "parsers/linux.hpp"
#include "parsers/linux_internal.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <span>

#include "parsers/tokenize.hpp"

namespace vt::parsers {
using namespace detail;
namespace {

constexpr SourceId kNetDev{"/proc/net/dev"};

std::optional<std::uint64_t> parse_hex_token(std::string_view token) {
  std::uint64_t value = 0;
  const auto result = std::from_chars(token.data(), token.data() + token.size(), value, 16);
  if (result.ec != std::errc{} || result.ptr != token.data() + token.size()) return std::nullopt;
  return value;
}

int hex_digit(char c) noexcept {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  return -1;
}

bool decode_hex_bytes(std::string_view text, std::span<std::uint8_t> out) {
  if (text.size() != out.size() * 2) return false;
  for (std::size_t i = 0; i < out.size(); ++i) {
    const int high = hex_digit(text[i * 2]);
    const int low = hex_digit(text[i * 2 + 1]);
    if (high < 0 || low < 0) return false;
    out[i] = static_cast<std::uint8_t>(high * 16 + low);
  }
  return true;
}

std::string format_ipv4(std::span<const std::uint8_t, 4> bytes) {
  std::array<char, 20> buf{};
  char* p = buf.data();
  char* const end = buf.data() + buf.size();
  for (std::size_t i = 4; i > 0; --i) {
    if (i < 4 && p < end) *p++ = '.';
    const auto res = std::to_chars(p, end, static_cast<unsigned>(bytes[i - 1]));
    if (res.ec == std::errc{}) p = res.ptr;
  }
  return std::string(buf.data(), static_cast<std::size_t>(p - buf.data()));
}

std::array<std::uint16_t, 8> ipv6_words(std::span<const std::uint8_t, 16> bytes) noexcept {
  std::array<std::uint16_t, 8> words{};
  for (std::size_t group = 0; group < 4; ++group) {
    const std::size_t off = group * 4;
    words[group * 2] = static_cast<std::uint16_t>((bytes[off + 3] << 8) | bytes[off + 2]);
    words[group * 2 + 1] = static_cast<std::uint16_t>((bytes[off + 1] << 8) | bytes[off]);
  }
  return words;
}

std::string format_ipv6(std::span<const std::uint16_t, 8> words) {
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
  std::array<char, 48> buf{};
  char* p = buf.data();
  char* const end = buf.data() + buf.size();
  std::size_t i = 0;
  while (i < 8) {
    if (compress && i == run_start) {
      *p++ = ':';
      *p++ = ':';
      i += run_length;
      continue;
    }
    if (p != buf.data() && p[-1] != ':') *p++ = ':';
    const auto res = std::to_chars(p, end, words[i], 16);
    p = res.ptr;
    ++i;
  }
  if (p == buf.data()) return std::string{"::"};
  return std::string(buf.data(), static_cast<std::size_t>(p - buf.data()));
}

void present_local_address(TcpSocket& socket) {
  if (socket.local_address.size() == 8) {
    std::array<std::uint8_t, 4> bytes{};
    if (!decode_hex_bytes(socket.local_address, bytes)) return;
    socket.local_ip = format_ipv4(bytes);
    socket.bind_any = bytes[0] == 0 && bytes[1] == 0 && bytes[2] == 0 && bytes[3] == 0;
    socket.bind_loopback = bytes[3] == 127;
    return;
  }
  if (socket.local_address.size() == 32) {
    std::array<std::uint8_t, 16> bytes{};
    if (!decode_hex_bytes(socket.local_address, bytes)) return;
    const auto words = ipv6_words(bytes);
    socket.local_ip = format_ipv6(words);
    socket.bind_any = true;
    socket.bind_loopback = true;
    for (std::size_t i = 0; i < 8; ++i) {
      if (words[i] != 0) socket.bind_any = false;
      if (i < 7 && words[i] != 0) socket.bind_loopback = false;
    }
    if (words[7] != 1) socket.bind_loopback = false;
  }
}

bool all_zero_hex(std::string_view text) noexcept {
  if (text.empty()) return false;
  for (const char c : text) {
    if (c != '0') return false;
  }
  return true;
}

SocketState tcp_state(std::string_view state) noexcept {
  if (state == "0A") return SocketState::Listening;
  if (state == "01") return SocketState::Established;
  if (state == "02") return SocketState::SynSent;
  if (state == "03") return SocketState::SynRecv;
  if (state == "06") return SocketState::TimeWait;
  if (state == "08") return SocketState::CloseWait;
  return SocketState::Other;
}

}  // namespace

Result<NetDev> parse_net_dev(std::string_view text) {
  if (too_large(text)) return fail(Availability::ParseFailure, kNetDev, "input too large");
  NetDev out;
  std::size_t start = 0;
  while (start < text.size()) {
    const std::size_t nl = text.find('\n', start);
    const std::string_view line =
        nl == std::string_view::npos ? text.substr(start) : text.substr(start, nl - start);
    start = nl == std::string_view::npos ? text.size() : nl + 1;
    if (line.find('|') != std::string_view::npos) continue;
    const auto colon = line.find(':');
    if (colon == std::string_view::npos) continue;
    const auto name = trim(line.substr(0, colon));
    std::array<std::string_view, 17> storage{};
    const std::size_t nt = split_ws_fixed(line.substr(colon + 1), storage);
    if (name.empty() || nt < 16) continue;
    const std::span<const std::string_view> t(storage.data(), nt);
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
    if (!port || *port == 0 || *port > 65535) return;
    if (!inode) return;
    TcpSocket socket;
    socket.local_address = std::string(t[1].substr(0, colon));
    socket.local_port = static_cast<std::uint16_t>(*port);
    socket.inode = *inode;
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
      if (const auto [ptr, ec] =
              std::from_chars(rport_sv.data(), rport_sv.data() + rport_sv.size(), rport, 16);
          ec == std::errc{}) {
        socket.remote_port = rport;
      }
      if (raddr.size() == 8) {
        std::array<std::uint8_t, 4> rbytes{};
        if (decode_hex_bytes(raddr, rbytes)) socket.remote_ip = format_ipv4(rbytes);
      } else if (raddr.size() == 32) {
        std::array<std::uint8_t, 16> rbytes{};
        if (decode_hex_bytes(raddr, rbytes)) {
          const auto words = ipv6_words(rbytes);
          socket.remote_ip = format_ipv6(words);
        }
      }
    }
    out.push_back(std::move(socket));
  });
  if (!saw_header) return fail(Availability::ParseFailure, id, "header missing");
  return out;
}

Result<bool> parse_proc_net_sockets_summary(std::string_view text, bool udp, bool include_active,
                                            SocketSummary& out) {
  const SourceId id = udp ? SourceId{"/proc/net/udp"} : SourceId{"/proc/net/tcp"};
  constexpr std::size_t kMaxSocketBytes = 32U << 20;
  if (text.size() > kMaxSocketBytes) {
    return fail(Availability::ParseFailure, id, "input too large");
  }
  bool saw_header = false;
  for_each_line(text, [&](std::string_view line) {
    std::array<std::string_view, 10> t{};
    const std::size_t nt = split_ws_fixed(line, t);
    if (!saw_header) {
      if (nt >= 2 && t[0] == "sl" && t[1] == "local_address") saw_header = true;
      return;
    }
    if (nt < 10) return;
    const auto colon = t[1].rfind(':');
    if (colon == std::string_view::npos) return;
    const auto port = parse_hex_token(t[1].substr(colon + 1));
    if (!port || *port == 0 || *port > 65535) return;
    const auto local_port = static_cast<std::uint16_t>(*port);

    bool is_listening = false;
    SocketState state = SocketState::Other;
    if (udp) {
      const auto remote_colon = t[2].rfind(':');
      is_listening = remote_colon != std::string_view::npos &&
                     t[2].substr(remote_colon + 1) == "0000" &&
                     all_zero_hex(t[2].substr(0, remote_colon));
      state = is_listening ? SocketState::Listening
                           : (t[3] == "01" ? SocketState::Established : SocketState::Other);
    } else {
      state = tcp_state(t[3]);
      is_listening = state == SocketState::Listening;
    }

    if (!is_listening) {
      auto& entry = out.port_counts[SocketSummary::port_key(local_port, udp)];
      switch (state) {
        case SocketState::Established:
          ++entry.established;
          if (!udp) ++out.tcp_established;
          break;
        case SocketState::TimeWait:
          ++entry.time_wait;
          if (!udp) ++out.tcp_time_wait;
          break;
        case SocketState::CloseWait:
          ++entry.close_wait;
          if (!udp) ++out.tcp_close_wait;
          break;
        case SocketState::SynSent:
          if (!udp) ++out.tcp_syn_sent;
          break;
        default: break;
      }
      if (!include_active ||
          (state != SocketState::Established && state != SocketState::CloseWait &&
           state != SocketState::SynSent && state != SocketState::SynRecv &&
           state != SocketState::TimeWait)) {
        return;
      }
    }

    const auto inode = parse_u64(t[9]);
    if (!inode) return;
    TcpSocket socket;
    socket.local_port = local_port;
    socket.inode = *inode;
    if (const auto uid = parse_u64(t[7]); uid && *uid <= 0xFFFFFFFFULL) {
      socket.uid = static_cast<std::uint32_t>(*uid);
    }
    socket.udp = udp;
    socket.state = state;
    socket.listening = is_listening;
    if (is_listening) {
      socket.local_address = std::string(t[1].substr(0, colon));
      present_local_address(socket);
    } else {
      const auto rcolon = t[2].rfind(':');
      if (rcolon != std::string_view::npos) {
        const auto raddr = t[2].substr(0, rcolon);
        std::uint16_t rport = 0;
        const auto rport_sv = t[2].substr(rcolon + 1);
        if (const auto [ptr, ec] =
                std::from_chars(rport_sv.data(), rport_sv.data() + rport_sv.size(), rport, 16);
            ec == std::errc{}) {
          socket.remote_port = rport;
        }
        if (raddr.size() == 8) {
          std::array<std::uint8_t, 4> rbytes{};
          if (decode_hex_bytes(raddr, rbytes)) socket.remote_ip = format_ipv4(rbytes);
        } else if (raddr.size() == 32) {
          std::array<std::uint8_t, 16> rbytes{};
          if (decode_hex_bytes(raddr, rbytes)) {
            const auto words = ipv6_words(rbytes);
            socket.remote_ip = format_ipv6(words);
          }
        }
      }
    }
    out.sockets.push_back(std::move(socket));
  });
  if (!saw_header) return fail(Availability::ParseFailure, id, "header missing");
  return true;
}

Result<TcpSnmpStats> parse_proc_net_snmp(std::string_view text) {
  constexpr SourceId id{"/proc/net/snmp"};
  if (too_large(text)) return fail(Availability::ParseFailure, id, "input too large");
  std::array<std::string_view, 32> header_storage{};
  std::size_t header_count = 0;
  std::size_t start = 0;
  while (start < text.size()) {
    const std::size_t nl = text.find('\n', start);
    const std::string_view line =
        nl == std::string_view::npos ? text.substr(start) : text.substr(start, nl - start);
    start = nl == std::string_view::npos ? text.size() : nl + 1;
    std::array<std::string_view, 32> storage{};
    const std::size_t nt = split_ws_fixed(line, storage);
    const std::span<const std::string_view> t(storage.data(), nt);
    if (nt < 2 || t[0] != "Tcp:") continue;
    if (header_count == 0) {
      header_storage = storage;
      header_count = nt;
      continue;
    }
    const std::span<const std::string_view> headers(header_storage.data(), header_count);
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
  std::size_t start = 0;
  while (start < text.size()) {
    const std::size_t nl = text.find('\n', start);
    const std::string_view line =
        nl == std::string_view::npos ? text.substr(start) : text.substr(start, nl - start);
    start = nl == std::string_view::npos ? text.size() : nl + 1;
    if (first) { first = false; continue; }
    std::array<std::string_view, 3> t{};
    if (split_ws_fixed(line, t) < 3) continue;
    if (t[1] != "00000000") continue;
    std::array<std::uint8_t, 4> bytes{};
    if (t[2].size() == 8 && decode_hex_bytes(t[2], bytes)) {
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

}  // namespace vt::parsers
