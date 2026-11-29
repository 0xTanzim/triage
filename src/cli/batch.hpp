#pragma once
// Batch mode: the sampling loop without a terminal. It lives in cli because
// its output is rendered by render_info and snapshot_to_json (cli modules)
// and the layer table forbids same-level app -> cli includes.
#include <string>
#include <vector>

#include "domain/monitor_options.hpp"
#include "sampling/snapshot.hpp"

namespace vt {

// One sample's bytes. Text is the divider line carrying the ISO 8601 sample
// time, then exactly what `info --plain` would print for the same snapshot
// and section list. JSON is one compact document on a single line. Exposed
// for the output-contract tests.
std::string batch_sample_text(const Snapshot& snapshot, const std::vector<std::string>& sections);
std::string batch_sample_json(const Snapshot& snapshot, const std::vector<std::string>& sections);

// Runs until `count` samples are written (0 = unbounded), the process is
// interrupted, or the output stream closes — always exiting 0 without a
// diagnostic. Never requires a terminal.
int run_batch(const MonitorOptions& options);

}  // namespace vt
