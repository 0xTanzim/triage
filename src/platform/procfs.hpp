#pragma once
// procfs access through a held directory descriptor, so a recycled PID cannot
// be read through a stale path.
#include <string>
#include <string_view>
#include <vector>

#include "compat/features.hpp"
#include "domain/result.hpp"
#include "domain/samples.hpp"
#include "platform/fd.hpp"

#if TRIAGE_HAS_GENERATOR
#include <generator>
#endif

namespace vt::platform {

UniqueFd open_proc_dir();

Result<std::string> read_proc_entry(int dirfd, std::string_view name, SourceId id);

#if TRIAGE_HAS_GENERATOR
std::generator<Pid> enumerate_pids();
#else
std::vector<Pid> enumerate_pids();
#endif

}  // namespace vt::platform
