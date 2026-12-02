#include <array>
#include <cstdint>
#include <random>
#include <string>
#include <string_view>

#include "cli/parse.hpp"
#include "fixtures.hpp"
#include "harness.hpp"
#include "parsers/linux.hpp"

namespace {

std::string mutate_bytes(std::string base, std::mt19937_64& rng) {
  const std::size_t ops = (rng() % 4) + 1;
  for (std::size_t i = 0; i < ops; ++i) {
    if (base.empty() || (rng() % 5) == 0) {
      base.push_back(static_cast<char>(rng() & 0xffU));
      continue;
    }
    const std::size_t pos = rng() % base.size();
    switch (rng() % 4) {
      case 0:
        base[pos] = static_cast<char>(rng() & 0xffU);
        break;
      case 1:
        base.erase(pos, 1);
        break;
      case 2:
        base.insert(pos, 1, static_cast<char>(rng() & 0xffU));
        break;
      case 3:
        if (base.size() > 8) base.resize(pos + 1);
        break;
      default:
        break;
    }
  }
  return base;
}

}  // namespace

VT_TEST(property_parsers_survive_mutated_and_adversarial_inputs) {
  std::mt19937_64 rng{0xC0FFEE26ULL};
  const std::array<std::string_view, 6> seeds{
      "cpu  100 0 200 5000 10 0 0 0 0 0\ncpu0 50 0 100 2500 5 0 0 0 0 0\n",
      "MemTotal: 16384000 kB\nMemFree: 2048000 kB\nMemAvailable: 8192000 kB\n",
      "1234 (node (v20)) S 1 1234 1234 0 -1 4194304 0 0 0 0 10 5 0 0 20 0 4 0 12345 0 1024 0 0\n",
      "29 1 259:2 / / rw,relatime - btrfs /dev/nvme0n1p3 rw\n",
      "  sl  local_address rem_address   st tx_queue rx_queue tr tm->when retrnsmt   uid  timeout inode\n"
      "   0: 0100007F:0BB8 00000000:0000 0A 00000000:00000000 00:00000000 00000000  1000        0 98765 1\n",
      "drm-driver:\ti915\ndrm-pdev:\t0000:00:02.0\ndrm-client-id:\t7\ndrm-engine-render:\t12345 ns\ndrm-resident-memory:\t64 MiB\n",
  };

  for (int iter = 0; iter < 400; ++iter) {
    const std::string_view seed = seeds[static_cast<std::size_t>(iter) % seeds.size()];
    const std::string payload = mutate_bytes(std::string(seed), rng);
    (void)vt::parsers::parse_proc_stat(payload);
    (void)vt::parsers::parse_meminfo(payload);
    (void)vt::parsers::parse_loadavg(payload);
    (void)vt::parsers::parse_uptime_seconds(payload);
    (void)vt::parsers::parse_mountinfo(payload);
    (void)vt::parsers::parse_diskstats(payload);
    (void)vt::parsers::parse_net_dev(payload);
    (void)vt::parsers::parse_proc_pid_stat(vt::Pid{42}, payload);
    (void)vt::parsers::parse_cpuinfo(payload);
    (void)vt::parsers::parse_pressure(payload);
    (void)vt::parsers::parse_vmstat(payload);
    (void)vt::parsers::parse_proc_pid_io(payload);
    (void)vt::parsers::parse_proc_pid_limits(payload);
    (void)vt::parsers::parse_proc_pid_cgroup(payload);
    (void)vt::parsers::parse_proc_net_sockets(payload, (iter & 1) != 0);
    (void)vt::parsers::parse_proc_net_snmp(payload);
    (void)vt::parsers::parse_proc_net_route(payload);
    (void)vt::parsers::parse_resolv_conf(payload);
    (void)vt::parsers::parse_drm_fdinfo(payload);
    (void)vt::parsers::parse_cpu_list(payload);
    (void)vt::parsers::unescape_octal(payload);
    (void)vt::parse_interval_ms(payload);
  }
  VT_CHECK(true);
}
