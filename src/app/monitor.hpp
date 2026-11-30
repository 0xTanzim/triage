#pragma once
#include "domain/monitor_options.hpp"

namespace vt {

// Runs the full-screen cockpit. The options are already resolved by the CLI;
// this function never reads a file or the environment.
int run_monitor(const MonitorOptions& options);

}  // namespace vt
