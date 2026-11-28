// Verifies the parsers against verbatim captures from a real host, so the
// synthetic fixtures cannot drift into a shape that never occurs in practice.
#include <string>

#include "fixtures.hpp"
#include "harness.hpp"
#include "parsers/linux.hpp"

using namespace vt;
using namespace vt::parsers;

VT_TEST(real_proc_stat_parses) {
  const auto r = parse_proc_stat(read_fixture("real_proc_stat.txt"));
  VT_CHECK(r.has_value());
  VT_CHECK(!r->cores.empty());
  VT_CHECK(r->total.total() > 0);
  VT_CHECK_EQ(r->cores.front().index, 0);
}

VT_TEST(real_meminfo_parses) {
  const auto r = parse_meminfo(read_fixture("real_meminfo.txt"));
  VT_CHECK(r.has_value());
  VT_CHECK(r->total > 0);
  VT_CHECK(r->available > 0);
  VT_CHECK(r->available <= r->total);
}

VT_TEST(real_loadavg_parses) {
  const auto r = parse_loadavg(read_fixture("real_loadavg.txt"));
  VT_CHECK(r.has_value());
  VT_CHECK(r->one >= 0.0);
  VT_CHECK(r->total >= r->running);
}

VT_TEST(real_uptime_parses) {
  const auto r = parse_uptime_seconds(read_fixture("real_uptime.txt"));
  VT_CHECK(r.has_value());
  VT_CHECK(*r > 0.0);
}

VT_TEST(real_diskstats_parses) {
  const auto r = parse_diskstats(read_fixture("real_diskstats.txt"));
  VT_CHECK(r.has_value());
  VT_CHECK(!r->devices.empty());
}

VT_TEST(real_net_dev_parses) {
  const auto r = parse_net_dev(read_fixture("real_net_dev.txt"));
  VT_CHECK(r.has_value());
  VT_CHECK(!r->ifaces.empty());
  bool has_lo = false;
  for (const auto& i : r->ifaces) {
    if (i.name == "lo") has_lo = true;
  }
  VT_CHECK(has_lo);
}

VT_TEST(real_mountinfo_parses) {
  const auto r = parse_mountinfo(read_fixture("real_mountinfo.txt"));
  VT_CHECK(r.has_value());
  bool has_root = false;
  for (const auto& m : r->mounts) {
    if (m.mount_point == "/") {
      has_root = true;
      VT_CHECK(!m.fstype.empty());
    }
  }
  VT_CHECK(has_root);
}

VT_TEST(real_pid_stat_parses) {
  const auto r = parse_proc_pid_stat(Pid{2237291}, read_fixture("real_pid_stat.txt"));
  VT_CHECK(r.has_value());
  VT_CHECK(!r->comm.empty());
  VT_CHECK(r->num_threads >= 1);
  VT_CHECK(r->starttime > 0);
}

VT_TEST(real_pid_status_parses) {
  const auto r = parse_proc_pid_status(read_fixture("real_pid_status.txt"));
  VT_CHECK(r.has_value());
  VT_CHECK(!r->name.empty());
  VT_CHECK(r->uid >= 0);
}
