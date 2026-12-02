#pragma once
// procfs access through a held directory descriptor, so a recycled PID cannot
// be read through a stale path.
#include <dirent.h>

#include <memory>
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

struct DirCloser {
  void operator()(DIR* d) const noexcept {
    if (d != nullptr) ::closedir(d);
  }
};
using UniqueDir = std::unique_ptr<DIR, DirCloser>;

[[nodiscard]] UniqueFd open_proc_dir();

[[nodiscard]] Result<std::string> read_proc_entry(int dirfd, std::string_view name, SourceId id);

#if TRIAGE_HAS_GENERATOR
[[nodiscard]] std::generator<Pid> enumerate_pids();
#else
[[nodiscard]] std::vector<Pid> enumerate_pids();
#endif

}  // namespace vt::platform
