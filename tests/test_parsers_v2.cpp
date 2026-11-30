// V2 parser contracts. These are total functions over bytes; the tests feed
// both realistic documents and truncated/adversarial ones and assert that a
// missing field is a ParseFailure rather than a zero.
#include <string>
#include <string_view>

#include "harness.hpp"
#include "parsers/linux.hpp"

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
}  // namespace

VT_TEST(parse_pressure_reads_some_and_full) {
  const auto r = parse_pressure(kPressure);
  VT_CHECK(r.has_value());
  VT_CHECK(r->some_avg10.has_value());
  VT_CHECK_NEAR(*r->some_avg10, 1.23, 1e-9);
  VT_CHECK(r->full_avg10.has_value());
  VT_CHECK_NEAR(*r->full_avg10, 0.75, 1e-9);
}

VT_TEST(parse_pressure_rejects_missing_fields) {
  VT_CHECK(parse_pressure("some avg10=1.0\n").has_value());  // one stanza is usable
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

VT_TEST(parse_proc_net_sockets_keeps_listening_only) {
  const auto r = parse_proc_net_sockets(kNetTcp, false);
  VT_CHECK(r.has_value());
  VT_CHECK_EQ(r->size(), std::size_t{1});
  VT_CHECK_EQ((*r)[0].local_port, static_cast<std::uint16_t>(8080));
  VT_CHECK_EQ((*r)[0].inode, 12345U);
  VT_CHECK((*r)[0].listening);
}

VT_TEST(parse_proc_net_sockets_udp_is_always_listening) {
  const auto r = parse_proc_net_sockets(kNetTcp, true);
  VT_CHECK(r.has_value());
  VT_CHECK_EQ(r->size(), std::size_t{2});
  VT_CHECK((*r)[1].udp);
  VT_CHECK((*r)[1].listening);
}

VT_TEST(parse_proc_net_sockets_requires_header) {
  VT_CHECK(!parse_proc_net_sockets("", false).has_value());
  VT_CHECK(!parse_proc_net_sockets("garbage\n", false).has_value());
}

VT_TEST(parse_proc_net_sockets_skips_zero_port_and_inode) {
  const auto r = parse_proc_net_sockets(
      "  sl  local_address rem_address   st\n"
      "   0: 0100007F:0000 00000000:0000 0A 00000000:00000000 00:00000000 00000000 0 0 "
      "12345\n"
      "   1: 0100007F:1F90 00000000:0000 0A 00000000:00000000 00:00000000 00000000 0 0 0\n"
      "   2: 0100007F:1F91 00000000:0000 0A 00000000:00000000 00:00000000 00000000 0 0 77\n",
      false);
  VT_CHECK(r.has_value());
  VT_CHECK_EQ(r->size(), std::size_t{1});
  VT_CHECK_EQ((*r)[0].local_port, static_cast<std::uint16_t>(8081));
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
