#include <string>

#include "fixtures.hpp"
#include "harness.hpp"
#include "parsers/linux.hpp"

using namespace vt;
using namespace vt::parsers;

VT_TEST(proc_stat_aggregate_and_cores) {
  const auto r = parse_proc_stat(read_fixture("proc_stat_8cpu.txt"));
  VT_CHECK(r.has_value());
  VT_CHECK_EQ(r->cores.size(), std::size_t{8});
  VT_CHECK_EQ(r->total.user, std::uint64_t{10132153});
  VT_CHECK_EQ(r->total.idle, std::uint64_t{46828483});
  VT_CHECK_EQ(r->ctxt, std::uint64_t{38014093});
  VT_CHECK_EQ(r->procs_running, std::uint64_t{2});
  VT_CHECK_EQ(r->cores[0].index, 0);
  VT_CHECK_EQ(r->cores[7].index, 7);
}

VT_TEST(proc_stat_truncated_is_parse_failure) {
  const auto r = parse_proc_stat(read_fixture("proc_stat_truncated.txt"));
  VT_CHECK(!r.has_value());
  VT_CHECK_EQ(r.error().why, Availability::ParseFailure);
  VT_CHECK_EQ(r.error().source.path, std::string_view{"/proc/stat"});
}

VT_TEST(proc_stat_missing_aggregate_fails) {
  const auto r = parse_proc_stat("cpu0 1 2 3 4\n");
  VT_CHECK(!r.has_value());
}

VT_TEST(meminfo_prefers_mem_available) {
  const auto r = parse_meminfo(read_fixture("meminfo.txt"));
  VT_CHECK(r.has_value());
  VT_CHECK_EQ(r->total, std::uint64_t{16316352} * 1024);
  VT_CHECK_EQ(r->available, std::uint64_t{9418104} * 1024);
  VT_CHECK(!r->available_was_derived);
  VT_CHECK_EQ(r->swap_total, std::uint64_t{8396796} * 1024);
}

VT_TEST(meminfo_derives_available_when_missing) {
  const auto r = parse_meminfo(read_fixture("meminfo_no_available.txt"));
  VT_CHECK(r.has_value());
  VT_CHECK(r->available_was_derived);
  const std::uint64_t expected = (2827740ULL + 6744688ULL + 482112ULL) * 1024;
  VT_CHECK_EQ(r->available, expected);
}

VT_TEST(meminfo_without_total_fails) {
  const auto r = parse_meminfo("MemFree: 100 kB\n");
  VT_CHECK(!r.has_value());
}

VT_TEST(loadavg_parses_running_over_total) {
  const auto r = parse_loadavg(read_fixture("loadavg.txt"));
  VT_CHECK(r.has_value());
  VT_CHECK_NEAR(r->one, 0.52, 1e-9);
  VT_CHECK_EQ(r->running, std::uint64_t{2});
  VT_CHECK_EQ(r->total, std::uint64_t{1234});
}

VT_TEST(uptime_parses_seconds) {
  const auto r = parse_uptime_seconds(read_fixture("uptime.txt"));
  VT_CHECK(r.has_value());
  VT_CHECK_NEAR(*r, 12345.67, 1e-6);
}

VT_TEST(os_release_strips_quotes) {
  const auto r = parse_os_release(read_fixture("os_release.txt"));
  VT_CHECK(r.has_value());
  VT_CHECK_EQ(r->id, std::string{"fedora"});
  VT_CHECK_EQ(r->version_id, std::string{"44"});
  VT_CHECK_EQ(r->pretty_name, std::string{"Fedora Linux 44 (Workstation Edition)"});
}

VT_TEST(os_release_empty_fails) {
  const auto r = parse_os_release("# nothing here\n");
  VT_CHECK(!r.has_value());
}

VT_TEST(mountinfo_unescapes_and_flags_read_only) {
  const auto r = parse_mountinfo(read_fixture("mountinfo.txt"));
  VT_CHECK(r.has_value());
  VT_CHECK_EQ(r->mounts.size(), std::size_t{6});
  bool found_space = false;
  bool found_backslash = false;
  for (const auto& m : r->mounts) {
    if (m.mount_point == "/media/My Disk") { found_space = true; VT_CHECK(m.read_only); }
    if (m.mount_point == "/run/media/tanzim/back\\slash") found_backslash = true;
  }
  VT_CHECK(found_space);
  VT_CHECK(found_backslash);
  VT_CHECK_EQ(r->mounts[0].fstype, std::string{"ext4"});
  VT_CHECK_EQ(r->mounts[0].device, std::string{"/dev/nvme0n1p2"});
}

VT_TEST(unescape_octal_is_single_pass) {
  VT_CHECK_EQ(unescape_octal("a\\040b"), std::string{"a b"});
  VT_CHECK_EQ(unescape_octal("back\\134slash"), std::string{"back\\slash"});
  VT_CHECK_EQ(unescape_octal("tab\\011x"), std::string{"tab\tx"});
  VT_CHECK_EQ(unescape_octal("\\134040"), std::string{"\\040"});
}

VT_TEST(diskstats_tolerates_extra_fields) {
  const auto r = parse_diskstats(read_fixture("diskstats.txt"));
  VT_CHECK(r.has_value());
  VT_CHECK_EQ(r->devices.size(), std::size_t{3});
  VT_CHECK_EQ(r->devices[0].name, std::string{"nvme0n1"});
  VT_CHECK_EQ(r->devices[0].reads_completed, std::uint64_t{123456});
  VT_CHECK_EQ(r->devices[0].sectors_written, std::uint64_t{12345678});
  VT_CHECK_EQ(r->devices[0].io_in_progress, std::uint64_t{0});
}

VT_TEST(diskstats_short_line_fails) {
  const auto r = parse_diskstats(read_fixture("diskstats_short.txt"));
  VT_CHECK(!r.has_value());
  VT_CHECK_EQ(r.error().why, Availability::ParseFailure);
}

VT_TEST(net_dev_skips_headers) {
  const auto r = parse_net_dev(read_fixture("net_dev.txt"));
  VT_CHECK(r.has_value());
  VT_CHECK_EQ(r->ifaces.size(), std::size_t{2});
  VT_CHECK_EQ(r->ifaces[0].name, std::string{"lo"});
  VT_CHECK_EQ(r->ifaces[1].name, std::string{"eth0"});
  VT_CHECK_EQ(r->ifaces[1].rx_bytes, std::uint64_t{9876543210});
  VT_CHECK_EQ(r->ifaces[1].tx_drop, std::uint64_t{4});
}

VT_TEST(pid_stat_handles_parentheses_in_comm) {
  const auto r = parse_proc_pid_stat(Pid{1234}, read_fixture("pid_stat_paren.txt"));
  VT_CHECK(r.has_value());
  VT_CHECK_EQ(r->comm, std::string{"my (weird) proc"});
  VT_CHECK_EQ(r->state, 'S');
  VT_CHECK_EQ(r->utime, std::uint64_t{5});
  VT_CHECK_EQ(r->stime, std::uint64_t{7});
  VT_CHECK_EQ(r->num_threads, std::uint64_t{8});
  VT_CHECK_EQ(r->starttime, std::uint64_t{123456});
  VT_CHECK_EQ(r->rss_pages, std::int64_t{512});
}

VT_TEST(pid_stat_without_parens_fails) {
  const auto r = parse_proc_pid_stat(Pid{1}, "1 no parentheses here");
  VT_CHECK(!r.has_value());
}

VT_TEST(pid_status_reads_name_uid_and_rss) {
  const auto r = parse_proc_pid_status(read_fixture("pid_status.txt"));
  VT_CHECK(r.has_value());
  VT_CHECK_EQ(r->name, std::string{"my (weird) proc"});
  VT_CHECK_EQ(r->uid, 1000);
  VT_CHECK_EQ(r->vm_rss_bytes, std::uint64_t{1234} * 1024);
}

VT_TEST(oversized_input_is_rejected) {
  std::string huge(kMaxSourceBytes + 1, 'x');
  VT_CHECK(!parse_proc_stat(huge).has_value());
  VT_CHECK(!parse_meminfo(huge).has_value());
  VT_CHECK(!parse_mountinfo(huge).has_value());
  VT_CHECK(!parse_diskstats(huge).has_value());
  VT_CHECK(!parse_net_dev(huge).has_value());
  VT_CHECK(!parse_proc_pid_status(huge).has_value());
}

VT_TEST(cpuinfo_two_sockets_reports_packages_and_physical_cores) {
  const auto r = parse_cpuinfo(read_fixture("cpuinfo_two_socket.txt"));
  VT_CHECK(r.has_value());
  VT_CHECK_EQ(r->logical_cores, 8);
  VT_CHECK(r->physical_cores.has_value());
  VT_CHECK_EQ(*r->physical_cores, 8);
  VT_CHECK(r->sockets.has_value());
  VT_CHECK_EQ(*r->sockets, 2);
  VT_CHECK_EQ(r->cores.size(), std::size_t{8});
  VT_CHECK_EQ(r->cores[4].index, 4);
  VT_CHECK(r->cores[4].package_id.has_value());
  VT_CHECK_EQ(*r->cores[4].package_id, 1);
  VT_CHECK(r->cores[4].core_id.has_value());
  VT_CHECK_EQ(*r->cores[4].core_id, 0);
  VT_CHECK(r->cores[4].mhz.has_value());
  VT_CHECK_NEAR(*r->cores[4].mhz, 2600.0, 1e-9);
}

VT_TEST(cpuinfo_sparse_core_ids_are_not_renumbered) {
  const auto r = parse_cpuinfo(read_fixture("cpuinfo_sparse.txt"));
  VT_CHECK(r.has_value());
  VT_CHECK_EQ(r->logical_cores, 3);
  VT_CHECK_EQ(r->cores.size(), std::size_t{3});
  VT_CHECK_EQ(r->cores[0].index, 0);
  VT_CHECK_EQ(r->cores[1].index, 2);
  VT_CHECK_EQ(r->cores[2].index, 3);
  VT_CHECK(r->physical_cores.has_value());
  VT_CHECK_EQ(*r->physical_cores, 3);
  VT_CHECK_EQ(*r->sockets, 1);
}

VT_TEST(cpuinfo_without_topology_does_not_invent_physical_cores) {
  const auto r = parse_cpuinfo(read_fixture("cpuinfo_no_topology.txt"));
  VT_CHECK(r.has_value());
  VT_CHECK_EQ(r->logical_cores, 4);
  VT_CHECK_EQ(r->cores.size(), std::size_t{4});
  VT_CHECK(!r->physical_cores.has_value());  // unknown, not 4 and not 0
  VT_CHECK(!r->sockets.has_value());
  VT_CHECK(!r->cores[0].package_id.has_value());
  VT_CHECK(!r->cores[0].core_id.has_value());
  VT_CHECK(!r->cores[0].mhz.has_value());
}

VT_TEST(cpuinfo_partial_topology_does_not_report_a_partial_count) {
  const auto r = parse_cpuinfo(read_fixture("cpuinfo_partial_topology.txt"));
  VT_CHECK(r.has_value());
  VT_CHECK_EQ(r->logical_cores, 2);
  VT_CHECK(!r->physical_cores.has_value());  // one block lacked package/core
  VT_CHECK(!r->sockets.has_value());
}

VT_TEST(cpu_list_parses_ranges_and_sparse_indices) {
  const auto r = parse_cpu_list("0-3,8,10-12");
  VT_CHECK(r.has_value());
  const std::vector<int> expected{0, 1, 2, 3, 8, 10, 11, 12};
  VT_CHECK(*r == expected);

  const auto single = parse_cpu_list("7\n");
  VT_CHECK(single.has_value());
  VT_CHECK_EQ(single->size(), std::size_t{1});
  VT_CHECK_EQ((*single)[0], 7);

  const auto empty = parse_cpu_list("  \n");
  VT_CHECK(empty.has_value());
  VT_CHECK(empty->empty());

  const auto duplicate = parse_cpu_list("1,1,0-0");
  VT_CHECK(duplicate.has_value());
  VT_CHECK_EQ(duplicate->size(), std::size_t{2});
}

VT_TEST(cpu_list_rejects_reversed_and_malformed_ranges) {
  VT_CHECK(!parse_cpu_list("5-3").has_value());
  VT_CHECK(!parse_cpu_list("1-x").has_value());
  VT_CHECK(!parse_cpu_list("1,,2").has_value());
  VT_CHECK(!parse_cpu_list("70000").has_value());
}
