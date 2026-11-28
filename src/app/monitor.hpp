#pragma once
#include <cstdint>
#include <string>

namespace vt {

struct MonitorOptions {
  std::int64_t interval_ms{1000};
  std::string theme{"default"};
  bool no_mouse{false};
  bool no_color{false};
};

int run_monitor(const MonitorOptions& options);

}  // namespace vt
