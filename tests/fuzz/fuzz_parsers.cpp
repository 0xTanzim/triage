#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "parsers/linux.hpp"

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  if (size == 0 || data == nullptr) return 0;
  const std::span<const std::byte> raw = std::as_bytes(std::span{data, size});
  const std::uint8_t selector = static_cast<std::uint8_t>(raw[0]);
  const std::string_view text(reinterpret_cast<const char*>(raw.subspan(1).data()),
                              raw.size() - 1);
  switch (selector % 14) {
    case 0: (void)vt::parsers::parse_proc_stat(text); break;
    case 1: (void)vt::parsers::parse_meminfo(text); break;
    case 2: (void)vt::parsers::parse_loadavg(text); break;
    case 3: (void)vt::parsers::parse_mountinfo(text); break;
    case 4: (void)vt::parsers::parse_diskstats(text); break;
    case 5: (void)vt::parsers::parse_net_dev(text); break;
    case 6: (void)vt::parsers::parse_proc_pid_stat(vt::Pid{100}, text); break;
    case 7: (void)vt::parsers::parse_cpuinfo(text); break;
    case 8: (void)vt::parsers::parse_proc_net_sockets(text, false); break;
    case 9: (void)vt::parsers::parse_proc_net_sockets(text, true); break;
    case 10: (void)vt::parsers::parse_proc_net_snmp(text); break;
    case 11: (void)vt::parsers::parse_proc_net_route(text); break;
    case 12: (void)vt::parsers::parse_drm_fdinfo(text); break;
    case 13: (void)vt::parsers::parse_cpu_list(text); break;
    default: break;
  }
  return 0;
}
