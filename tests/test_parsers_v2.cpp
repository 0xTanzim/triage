


#include <string>
#include <string_view>

#include <array>
#include <cstdint>

#include "domain/text.hpp"
#include "harness.hpp"
#include "parsers/linux.hpp"
#include "parsers/linux_internal.hpp"
#include "parsers/tokenize.hpp"

using namespace vt;
using namespace vt::parsers;

namespace {
constexpr std::string_view kPressure =
    "some avg10=1.23 avg60=0.50 avg300=0.10 total=12345\n"
    "full avg10=0.75 avg60=0.20 avg300=0.05 total=6789\n";
constexpr std::string_view kNetTcp =
    "  sl  local_address rem_address   st tx_queue rx_queue tr tm->when retrnsmt   uid  "
    "timeout inode\n"
    "   0: 0100007F:1F90 00000000:0000 0A 00000000:00000000 00:00000000 00000000  1000  "
    "      0 12345 1 0000000000000000 100 0 0 10 0\n"
    "   1: 0100007F:0050 0100007F:9C40 01 00000000:00000000 00:00000000 00000000  1000  "
    "      0 22222 1 0000000000000000 20 4 30 10 -1\n";



constexpr std::string_view kNetMixed =
    "  sl  local_address rem_address   st tx_queue rx_queue tr tm->when retrnsmt   uid  "
    "timeout inode\n"
    "   0: 00000000:0016 00000000:0000 0A 00000000:00000000 00:00000000 00000000 0 0 111\n"
    "   1: 0100007F:1F90 00000000:0000 0A 00000000:00000000 00:00000000 00000000 1000 0 222\n"
    "   2: 0501A8C0:9C40 0100007F:01BB 01 00000000:00000000 00:00000000 00000000 1000 0 333\n"
    "   3: 6500A8C0:E0E6 B7480D31:01BB 06 00000000:00000000 03:00001192 00000000 0 0 0\n"
    "   4: 6500A8C0:8082 ABC8669B:01BB 08 00000000:00000000 00:00000000 00000000 1000 0 444\n"
    "   5: 6500A8C0:C6B8 1CCDBE04:01BB 02 00000000:00000000 00:00000000 00000000 1000 0 555\n"
    "   6: 0100007F:0000 00000000:0000 0A 00000000:00000000 00:00000000 00000000 0 0 666\n";

constexpr std::string_view kNetV6 =
    "  sl  local_address remote_address                        st tx_queue rx_queue tr "
    "tm->when retrnsmt   uid  timeout inode\n"
    "   0: 00000000000000000000000000000000:14EB "
    "00000000000000000000000000000000:0000 0A 00000000:00000000 00:00000000 "
    "00000000 0 0 777\n"
    "   1: 00000000000000000000000001000000:0277 "
    "00000000000000000000000000000000:0000 0A 00000000:00000000 00:00000000 "
    "00000000 0 0 888\n"
    "   2: B80D0120000000000000000001000000:01BB "
    "2AC1FA8E000000000000000000000000:9C40 01 00000000:00000000 00:00000000 "
    "00000000 1000 0 999\n"
    "   3: 000000000000000000000000000000:1F90 "
    "00000000000000000000000000000000:0000 0A 00000000:00000000 00:00000000 "
    "00000000 0 0 1000\n"
    "   4: B80D0120010000000100010001000100:01BB "
    "2AC1FA8E000000000000000000000000:9C40 01 00000000:00000000 00:00000000 "
    "00000000 1000 0 1001\n";



constexpr std::string_view kNetUdpStates =
    "  sl  local_address rem_address   st tx_queue rx_queue tr tm->when retrnsmt   uid  "
    "timeout inode\n"
    "   0: 0501A8C0:BB43 00000000:0000 07 00000000:00000000 00:00000000 00000000 1000 0 5000\n"
    "   1: 0501A8C0:BB44 2AC1FA8E:01BB 01 00000000:00000000 00:00000000 00000000 1000 0 5001\n"
    "   2: 0501A8C0:BB45 2AC1FA8E:01BB 07 00000000:00000000 00:00000000 00000000 1000 0 5002\n";
}

VT_TEST(parse_pressure_reads_some_and_full) {
  const auto r = parse_pressure(kPressure);
  VT_CHECK(r.has_value());
  VT_CHECK(r->some_avg10.has_value());
  VT_CHECK_NEAR(*r->some_avg10, 1.23, 1e-9);
  VT_CHECK(r->full_avg10.has_value());
  VT_CHECK_NEAR(*r->full_avg10, 0.75, 1e-9);
}

VT_TEST(parse_pressure_rejects_missing_fields) {
  VT_CHECK(parse_pressure("some avg10=1.0\n").has_value());
  VT_CHECK(!parse_pressure("").has_value());
  VT_CHECK(!parse_pressure("some avg10=abc avg60=1.0\n").has_value());
  const auto full_only = parse_pressure("full avg10=1.0\n");
  VT_CHECK(full_only.has_value());
  VT_CHECK(!full_only->some_avg10.has_value());
  VT_CHECK(full_only->full_avg10.has_value());
}

VT_TEST(parse_pressure_ignores_unknown_stanzas_and_fields) {
  const auto r = parse_pressure(
      "full avg10=4.0 avg60=1.0\n"
      "some avg10=2.0 avg60=1.0 total=3\n"
      "garbage line\n");
  VT_CHECK(r.has_value());
  VT_CHECK_NEAR(*r->some_avg10, 2.0, 1e-9);
  VT_CHECK_NEAR(*r->full_avg10, 4.0, 1e-9);
}

VT_TEST(parse_vmstat_reads_swap_counters) {
  const auto r = parse_vmstat("nr_free_pages 100\npswpin 42\npswpout 7\n");
  VT_CHECK(r.has_value());
  VT_CHECK_EQ(r->pswpin, 42U);
  VT_CHECK_EQ(r->pswpout, 7U);
}

VT_TEST(parse_vmstat_requires_pswpin) {
  VT_CHECK(!parse_vmstat("pswpout 7\n").has_value());
  VT_CHECK(!parse_vmstat("pswpin nope\n").has_value());
}

VT_TEST(parse_proc_pid_io_reads_counters) {
  const auto r = parse_proc_pid_io(
      "rchar: 10\nwchar: 20\nsyscr: 1\nsyscw: 2\nread_bytes: 4096\nwrite_bytes: 8192\n");
  VT_CHECK(r.has_value());
  VT_CHECK_EQ(r->read_bytes, 4096U);
  VT_CHECK_EQ(r->write_bytes, 8192U);
}

VT_TEST(parse_proc_pid_io_requires_both_counters) {
  VT_CHECK(!parse_proc_pid_io("read_bytes: 4096\n").has_value());
  VT_CHECK(!parse_proc_pid_io("write_bytes: 8192\n").has_value());
}

VT_TEST(parse_proc_pid_limits_reads_soft_open_files) {
  const auto r = parse_proc_pid_limits(
      "Limit                     Soft Limit           Hard Limit           Units\n"
      "Max open files            1024                 1048576              files\n");
  VT_CHECK(r.has_value());
  VT_CHECK(r->open_files.has_value());
  VT_CHECK_EQ(*r->open_files, 1024U);
}

VT_TEST(parse_proc_pid_limits_unlimited_stays_absent) {
  const auto r = parse_proc_pid_limits(
      "Max open files            unlimited            unlimited            files\n");
  VT_CHECK(r.has_value());
  VT_CHECK(!r->open_files.has_value());
}

VT_TEST(parse_proc_pid_cgroup_prefers_v2_line) {
  const auto r = parse_proc_pid_cgroup(
      "12:memory:/user.slice/user-1000.slice\n"
      "0::/user.slice/user-1000.slice/session-2.scope\n");
  VT_CHECK(r.has_value());
  VT_CHECK_EQ(r->path,
              std::string{"/user.slice/user-1000.slice/session-2.scope"});
}

VT_TEST(parse_proc_pid_cgroup_falls_back_to_v1_path) {
  const auto r = parse_proc_pid_cgroup("4:cpu,cpuacct:/docker/abc\n");
  VT_CHECK(r.has_value());
  VT_CHECK_EQ(r->path, std::string{"/docker/abc"});
}

VT_TEST(parse_proc_pid_cgroup_rejects_empty_documents) {
  VT_CHECK(!parse_proc_pid_cgroup("").has_value());
  VT_CHECK(!parse_proc_pid_cgroup("0::\n").has_value());
}

VT_TEST(parse_proc_net_sockets_returns_every_tcp_state) {
  const auto r = parse_proc_net_sockets(kNetTcp, false);
  VT_CHECK(r.has_value());
  VT_CHECK_EQ(r->size(), std::size_t{2});
  const auto& listener = (*r)[0];
  VT_CHECK(listener.listening);
  VT_CHECK(listener.state == SocketState::Listening);
  VT_CHECK(!listener.udp);
  VT_CHECK_EQ(listener.local_address, std::string{"0100007F"});
  VT_CHECK_EQ(listener.local_ip, std::string{"127.0.0.1"});
  VT_CHECK(listener.bind_loopback);
  VT_CHECK(!listener.bind_any);
  VT_CHECK_EQ(listener.local_port, static_cast<std::uint16_t>(8080));
  VT_CHECK_EQ(listener.inode, 12345U);
  VT_CHECK_EQ(listener.uid, 1000U);


  const auto& connected = (*r)[1];
  VT_CHECK(!connected.listening);
  VT_CHECK(connected.state == SocketState::Established);
  VT_CHECK_EQ(connected.local_port, static_cast<std::uint16_t>(80));
  VT_CHECK_EQ(connected.inode, 22222U);
}

VT_TEST(parse_proc_net_sockets_maps_state_and_ipv4_bind_addresses) {
  const auto r = parse_proc_net_sockets(kNetMixed, false);
  VT_CHECK(r.has_value());

  VT_CHECK_EQ(r->size(), std::size_t{6});

  VT_CHECK_EQ((*r)[0].local_address, std::string{"00000000"});
  VT_CHECK_EQ((*r)[0].local_ip, std::string{"0.0.0.0"});
  VT_CHECK((*r)[0].bind_any);
  VT_CHECK(!(*r)[0].bind_loopback);
  VT_CHECK((*r)[0].state == SocketState::Listening);
  VT_CHECK_EQ((*r)[0].local_port, static_cast<std::uint16_t>(22));

  VT_CHECK_EQ((*r)[1].local_ip, std::string{"127.0.0.1"});
  VT_CHECK((*r)[1].bind_loopback);
  VT_CHECK(!(*r)[1].bind_any);

  VT_CHECK_EQ((*r)[2].local_ip, std::string{"192.168.1.5"});
  VT_CHECK(!(*r)[2].bind_any);
  VT_CHECK(!(*r)[2].bind_loopback);
  VT_CHECK((*r)[2].state == SocketState::Established);
  VT_CHECK(!(*r)[2].listening);



  VT_CHECK((*r)[3].state == SocketState::TimeWait);
  VT_CHECK(!(*r)[3].listening);
  VT_CHECK_EQ((*r)[3].inode, 0U);
  VT_CHECK_EQ((*r)[3].local_ip, std::string{"192.168.0.101"});

  VT_CHECK((*r)[4].state == SocketState::CloseWait);
  VT_CHECK(!(*r)[4].listening);
  VT_CHECK((*r)[5].state == SocketState::SynSent);
  VT_CHECK(!(*r)[5].listening);
}

VT_TEST(parse_proc_net_sockets_maps_state_and_ipv6_bind_addresses) {
  const auto r = parse_proc_net_sockets(kNetV6, false);
  VT_CHECK(r.has_value());
  VT_CHECK_EQ(r->size(), std::size_t{5});

  VT_CHECK_EQ((*r)[0].local_ip, std::string{"::"});
  VT_CHECK((*r)[0].bind_any);
  VT_CHECK(!(*r)[0].bind_loopback);
  VT_CHECK((*r)[0].state == SocketState::Listening);

  VT_CHECK_EQ((*r)[1].local_ip, std::string{"::1"});
  VT_CHECK((*r)[1].bind_loopback);
  VT_CHECK(!(*r)[1].bind_any);

  VT_CHECK_EQ((*r)[2].local_ip, std::string{"2001:db8::1"});
  VT_CHECK(!(*r)[2].bind_any);
  VT_CHECK(!(*r)[2].bind_loopback);
  VT_CHECK((*r)[2].state == SocketState::Established);



  VT_CHECK((*r)[3].local_ip.empty());
  VT_CHECK(!(*r)[3].bind_any);
  VT_CHECK(!(*r)[3].bind_loopback);
  VT_CHECK((*r)[3].state == SocketState::Listening);


  VT_CHECK_EQ((*r)[4].local_ip, std::string{"2001:db8:0:1:1:1:1:1"});
}

VT_TEST(parse_proc_net_sockets_udp_marks_only_unconnected_as_listening) {
  const auto r = parse_proc_net_sockets(kNetUdpStates, true);
  VT_CHECK(r.has_value());
  VT_CHECK_EQ(r->size(), std::size_t{3});

  VT_CHECK((*r)[0].udp);
  VT_CHECK((*r)[0].listening);
  VT_CHECK((*r)[0].state == SocketState::Listening);

  VT_CHECK((*r)[1].udp);
  VT_CHECK(!(*r)[1].listening);
  VT_CHECK((*r)[1].state == SocketState::Established);

  VT_CHECK((*r)[2].udp);
  VT_CHECK(!(*r)[2].listening);
  VT_CHECK((*r)[2].state == SocketState::Other);
}

VT_TEST(parse_proc_net_sockets_udp_returns_connected_rows_too) {
  const auto r = parse_proc_net_sockets(kNetTcp, true);
  VT_CHECK(r.has_value());

  VT_CHECK_EQ(r->size(), std::size_t{2});
  VT_CHECK((*r)[0].listening);
  VT_CHECK((*r)[0].state == SocketState::Listening);
  VT_CHECK(!(*r)[1].listening);
  VT_CHECK((*r)[1].state == SocketState::Established);
}

VT_TEST(parse_proc_net_sockets_requires_header) {
  VT_CHECK(!parse_proc_net_sockets("", false).has_value());
  VT_CHECK(!parse_proc_net_sockets("garbage\n", false).has_value());
}

VT_TEST(parse_proc_net_sockets_skips_zero_port_but_keeps_zero_inode) {
  const auto r = parse_proc_net_sockets(
      "  sl  local_address rem_address   st\n"
      "   0: 0100007F:0000 00000000:0000 0A 00000000:00000000 00:00000000 00000000 0 0 "
      "12345\n"
      "   1: 0100007F:1F90 00000000:0000 06 00000000:00000000 00:00000000 00000000 0 0 0\n"
      "   2: 0100007F:1F91 00000000:0000 0A 00000000:00000000 00:00000000 00000000 0 0 77\n",
      false);
  VT_CHECK(r.has_value());
  VT_CHECK_EQ(r->size(), std::size_t{2});
  VT_CHECK_EQ((*r)[0].local_port, static_cast<std::uint16_t>(8080));
  VT_CHECK_EQ((*r)[0].inode, 0U);
  VT_CHECK((*r)[0].state == SocketState::TimeWait);
  VT_CHECK_EQ((*r)[1].local_port, static_cast<std::uint16_t>(8081));
  VT_CHECK((*r)[1].state == SocketState::Listening);
}

VT_TEST(parse_proc_pid_stat_exposes_processor_and_ppid) {
  const auto r = parse_proc_pid_stat(Pid{42},
                                     "42 (a (b) name) S 1 42 42 0 -1 4194560 100 0 0 0 "
                                     "10 20 0 0 20 0 4 0 1234 1000000 5000 18446744073709551615 "
                                     "0 0 0 0 0 0 0 0 0 0 0 0 0 17 0\n");
  VT_CHECK(r.has_value());
  VT_CHECK_EQ(r->comm, std::string{"a (b) name"});
  VT_CHECK_EQ(r->state, 'S');
  VT_CHECK_EQ(r->ppid, 1);
  VT_CHECK_EQ(r->utime, 10U);
  VT_CHECK_EQ(r->stime, 20U);
  VT_CHECK_EQ(r->num_threads, 4U);
  VT_CHECK_EQ(r->starttime, 1234U);
  VT_CHECK_EQ(r->processor, 17);
}

VT_TEST(parse_proc_pid_stat_rejects_short_documents) {
  VT_CHECK(!parse_proc_pid_stat(Pid{1}, "1 (init) S 0\n").has_value());
  VT_CHECK(!parse_proc_pid_stat(Pid{1}, "no parentheses\n").has_value());
}

VT_TEST(parse_drm_fdinfo_extracts_driver_memory_and_engine) {
  const auto r = parse_drm_fdinfo(
      "pos:\t0\n"
      "drm-driver:\ti915\n"
      "drm-pdev:\t0000:00:02.0\n"
      "drm-client-id:\t42\n"
      "drm-resident-memory:\t128 MiB\n"
      "drm-engine-render:\t1500000000 ns\n"
      "drm-engine-video:\t500000000 ns\n");
  VT_CHECK(r.has_value());
  VT_CHECK_EQ(r->driver, std::string{"i915"});
  VT_CHECK_EQ(r->pdev, std::string{"0000:00:02.0"});
  VT_CHECK_EQ(r->client_id, 42U);
  VT_CHECK_EQ(r->memory_bytes, 128ULL * 1024ULL * 1024ULL);
  VT_CHECK_EQ(r->engine_ns, 2000000000ULL);
}

VT_TEST(parse_drm_fdinfo_rejects_oversized_input) {
  std::string big(kMaxSourceBytes + 16, 'x');
  VT_CHECK(!parse_drm_fdinfo(big).has_value());
}

VT_TEST(parse_proc_pid_stat_rejects_non_numeric_starttime) {
  const auto r = parse_proc_pid_stat(
      Pid{42},
      "42 (app) S 1 42 42 0 -1 4194560 100 0 0 0 10 20 0 0 20 0 4 0 badstart 1000000 5000\n");
  VT_CHECK(!r.has_value());
}

VT_TEST(parse_mountinfo_preserves_nul_octal_escape) {
  const auto r = parse_mountinfo(
      "22 1 8:1 / /mnt/a\\000b rw,relatime - ext4 /dev/sda1 rw\n");
  VT_CHECK(r.has_value());
  VT_CHECK_EQ(r->mounts.size(), std::size_t{1});
  VT_CHECK(r->mounts[0].mount_point.find('\0') == std::string::npos);
}

VT_TEST(parse_proc_net_sockets_summary_counts_listening_and_tcp_states) {
  const std::string_view tcp_text =
      "  sl  local_address rem_address   st tx_queue rx_queue tr tm->when retrnsmt   uid  timeout inode\n"
      "   0: 00000000:0BB8 00000000:0000 0A 00000000:00000000 00:00000000 00000000  1000        0 1001 1 0 0 0\n"
      "   1: 0100007F:1F90 00000000:0000 0A 00000000:00000000 00:00000000 00000000  1000        0 1002 1 0 0 0\n"
      "   2: 0100007F:0BB8 0100007F:C350 01 00000000:00000000 00:00000000 00000000  1000        0 1003 1 0 0 0\n"
      "   3: 0100007F:0BB8 0100007F:C351 06 00000000:00000000 00:00000000 00000000  1000        0 1004 1 0 0 0\n";
  SocketSummary summary;
  VT_CHECK(parse_proc_net_sockets_summary(tcp_text, false, true, summary));
  VT_CHECK_EQ(summary.tcp_established, 1);
  VT_CHECK_EQ(summary.tcp_time_wait, 1);
  VT_CHECK_EQ(summary.tcp_close_wait, 0);
  VT_CHECK_EQ(summary.tcp_syn_sent, 0);
  const auto it3000 = summary.port_counts.find(SocketSummary::port_key(3000, false));
  VT_CHECK(it3000 != summary.port_counts.end());
  VT_CHECK_EQ(it3000->second.established, 1);
  VT_CHECK_EQ(it3000->second.time_wait, 1);
}

VT_TEST(display_width_ascii_fast_path_matches_utf8) {
  VT_CHECK_EQ(display_width(""), 0);
  VT_CHECK_EQ(display_width("hello world"), 11);
  VT_CHECK_EQ(display_width("abc" "\x01" "def"), 6);
  VT_CHECK_EQ(display_width("caf\xc3\xa9"), 4);
}

namespace {

std::uint64_t splitmix64(std::uint64_t& state) {
  state += 0x9e3779b97f4a7c15ull;
  std::uint64_t z = state;
  z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ull;
  z = (z ^ (z >> 27)) * 0x94d049bb133111ebull;
  return z ^ (z >> 31);
}

}

VT_TEST(split_ws_fixed_and_lines_match_independent_oracle) {
  std::uint64_t state = 0x123456789abcdef0ull;
  static constexpr char kAlphabet[] = "ab01 \t\r\n";
  for (int iter = 0; iter < 20000; ++iter) {
    std::string input;
    const std::uint64_t n = splitmix64(state) % 96;
    for (std::uint64_t i = 0; i < n; ++i) {
      input.push_back(kAlphabet[splitmix64(state) % (sizeof(kAlphabet) - 1)]);
    }
    std::vector<std::string_view> oracle_ws;
    for (std::size_t i = 0; i < input.size();) {
      while (i < input.size() && (input[i] == ' ' || input[i] == '\t' || input[i] == '\r')) ++i;
      const std::size_t token_start = i;
      while (i < input.size() && input[i] != ' ' && input[i] != '\t' && input[i] != '\r') ++i;
      if (i > token_start) {
        oracle_ws.push_back(std::string_view(input).substr(token_start, i - token_start));
      }
    }
    std::array<std::string_view, 64> fixed{};
    const std::size_t nf = split_ws_fixed(input, fixed);
    const std::size_t want = std::min(oracle_ws.size(), fixed.size());
    VT_CHECK_EQ(nf, want);
    for (std::size_t i = 0; i < nf; ++i) VT_CHECK(fixed[i] == oracle_ws[i]);

    std::vector<std::string_view> oracle_lines;
    for (std::size_t start = 0; start < input.size();) {
      const std::size_t nl = input.find('\n', start);
      if (nl == std::string::npos) {
        oracle_lines.push_back(std::string_view(input).substr(start));
        break;
      }
      oracle_lines.push_back(std::string_view(input).substr(start, nl - start));
      start = nl + 1;
    }
    std::vector<std::string_view> lines;
    for_each_line(input, [&](std::string_view line) { lines.push_back(line); });
    VT_CHECK_EQ(lines.size(), oracle_lines.size());
    for (std::size_t i = 0; i < lines.size(); ++i) VT_CHECK(lines[i] == oracle_lines[i]);
    std::vector<std::string_view> ranged;
    for (const auto line : lines_of(input)) ranged.push_back(line);
    VT_CHECK_EQ(ranged.size(), oracle_lines.size());
    for (std::size_t i = 0; i < ranged.size(); ++i) VT_CHECK(ranged[i] == oracle_lines[i]);
  }
}

VT_TEST(saturating_arithmetic_matches_overflow_oracle) {
  using vt::parsers::detail::sat_add_u64;
  using vt::parsers::detail::sat_mul_u64;
  constexpr std::uint64_t kMax = 0xffffffffffffffffull;
  const std::uint64_t edges[][2] = {
      {0, 0}, {0, kMax}, {kMax, 0}, {kMax, 1}, {kMax, kMax}, {1, kMax},
      {kMax / 2, 2}, {kMax / 2 + 1, 2}, {1ull << 32, 1ull << 32},
  };
  const auto check_pair = [](std::uint64_t a, std::uint64_t b) {
    std::uint64_t want_mul = 0;
    if (__builtin_mul_overflow(a, b, &want_mul)) want_mul = kMax;
    VT_CHECK_EQ(sat_mul_u64(a, b), want_mul);
    std::uint64_t want_add = 0;
    if (__builtin_add_overflow(a, b, &want_add)) want_add = kMax;
    VT_CHECK_EQ(sat_add_u64(a, b), want_add);
    VT_CHECK_EQ(sat_mul_u64(b, a), want_mul);
    VT_CHECK_EQ(sat_add_u64(b, a), want_add);
  };
  for (const auto& e : edges) check_pair(e[0], e[1]);
  std::uint64_t state = 0xfedcba9876543210ull;
  for (int i = 0; i < 50000; ++i) {
    check_pair(splitmix64(state), splitmix64(state));
  }
}

VT_TEST(parse_u64_strict_decimal_contract) {
  VT_CHECK(!parse_u64("").has_value());
  VT_CHECK(!parse_u64("-1").has_value());
  VT_CHECK(!parse_u64("+1").has_value());
  VT_CHECK(!parse_u64("12a").has_value());
  VT_CHECK(!parse_u64(" 12").has_value());
  VT_CHECK(!parse_u64("12 ").has_value());
  VT_CHECK(!parse_u64("18446744073709551616").has_value());
  VT_CHECK_EQ(parse_u64("0").value_or(9), 0ull);
  VT_CHECK_EQ(parse_u64("0012").value_or(9), 12ull);
  VT_CHECK_EQ(parse_u64("18446744073709551615").value_or(0), 0xffffffffffffffffull);
}

VT_TEST(parse_proc_pid_stat_rejects_malformed_required_fields) {
  const std::string good =
      "1234 (bash) S 1 1234 1234 1024 4096 4194304 100 0 0 0 20 10 0 0 20 0 1 0 1000 "
      "10000000 1234 18446744073709551615 0 0 0 0 0 0 0 0 0 0 0 0 0 17 0 0 0 0 0 0";
  const auto parsed = parse_proc_pid_stat(Pid{1234}, good);
  VT_CHECK(parsed.has_value());
  VT_CHECK_EQ(parsed->processor, 17);
  std::string bad_utime = good;
  const std::size_t utime_pos = bad_utime.find(" 20 10 ");
  VT_CHECK(utime_pos != std::string::npos);
  bad_utime.replace(utime_pos, 7, " x 10 ");
  VT_CHECK(!parse_proc_pid_stat(Pid{1234}, bad_utime).has_value());
  std::string huge_processor = good;
  const std::size_t proc_pos = huge_processor.rfind(" 17 0 0");
  VT_CHECK(proc_pos != std::string::npos);
  huge_processor.replace(proc_pos, 9, " 4294967297 0");
  const auto clamped = parse_proc_pid_stat(Pid{1234}, huge_processor);
  VT_CHECK(clamped.has_value());
  VT_CHECK_EQ(clamped->processor, -1);
}

VT_TEST(parse_cpuinfo_malformed_ids_yield_incomplete_topology) {
  const std::string text =
      "processor\t: 0\nphysical id\t: x\ncore id\t: 0\ncpu MHz\t\t: 3000.000\n"
      "processor\t: 1\nphysical id\t: 0\ncore id\t: 1\ncpu MHz\t\t: 3000.000\n";
  const auto parsed = parsers::parse_cpuinfo(text);
  VT_CHECK(parsed.has_value());
  VT_CHECK(!parsed->physical_cores.has_value());
}

VT_TEST(parse_net_dev_skips_malformed_counter_lines) {
  const std::string text =
      "Inter-|   Receive                                                |  Transmit\n"
      " face |bytes    packets errs drop fifo frame compressed multicast|bytes    packets "
      "errs drop fifo colls carrier compressed\n"
      "    lo: 100 10 0 0 0 0 0 0 200 20 0 0 0 0 0 0\n"
      "  eth9: x 10 0 0 0 0 0 0 200 20 0 0 0 0 0 0\n";
  const auto parsed = parsers::parse_net_dev(text);
  VT_CHECK(parsed.has_value());
  VT_CHECK_EQ(parsed->ifaces.size(), std::size_t{1});
  VT_CHECK_EQ(parsed->ifaces.front().name, std::string{"lo"});
}

VT_TEST(parse_proc_stat_rejects_malformed_counter_line) {
  const std::string text =
      "cpu  100 0 200 3000 50 0 10 0 0 0\nctxt x\nprocesses 111\n";
  VT_CHECK(!parsers::parse_proc_stat(text).has_value());
}
