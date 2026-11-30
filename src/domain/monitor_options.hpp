#pragma once
// The monitor's resolved runtime options. v2 is monitor-only: the one-shot
// info/batch faces of v1 are gone, so this type carries only what the cockpit
// loop needs.
#include <cstdint>
#include <string>

namespace vt {

struct MonitorOptions {
  std::int64_t interval_ms{1000};
  std::string theme{"dark"};
  bool mouse{true};
  bool no_color{false};
  bool ascii{false};
};

}  // namespace vt
