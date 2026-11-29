#pragma once
#include "domain/monitor_options.hpp"

namespace vt {

// Runs the live dashboard. The options are fully resolved — config file,
// preset and command-line flags merged by cli/config.hpp — so this function
// never reads a file or the environment.
int run_monitor(const MonitorOptions& options);

}  // namespace vt
