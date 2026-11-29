#pragma once
// The monitor's resolved runtime options: what the sampler, the dashboard and
// the batch printer all read after the config file and the command line have
// been merged. This lives in domain because every layer consumer — app/monitor
// (the TUI loop), cli/config (resolution) and cli/batch (the no-terminal
// printer) — needs the same type and the layer table forbids app ↔ cli
// includes; domain hosts shared vocabulary for the same reason
// (kSection* in samples.hpp).
#include <cstdint>
#include <string>
#include <vector>

namespace vt {

struct MonitorOptions {
  std::int64_t interval_ms{1000};
  std::string theme{"default"};
  bool mouse{true};
  bool no_color{false};
  // Panel selection by section name ("cpu", "network", ...); empty = every
  // panel. The header and footer are the frame, never selectable.
  std::vector<std::string> only;
  bool batch{false};
  bool json{false};  // batch: one JSON document per line instead of text
  std::int64_t count{0};  // batch: stop after N samples; 0 = unbounded
};

}  // namespace vt
