#include "platform/procfs.hpp"

#include <dirent.h>
#include <fcntl.h>
#include <unistd.h>

#include <cerrno>
#include <charconv>
#include <cstring>

namespace vt::platform {
namespace {

bool numeric_name(const char* name) {
  if (name == nullptr || *name == '\0') return false;
  for (const char* p = name; *p != '\0'; ++p) {
    if (*p < '0' || *p > '9') return false;
  }
  return true;
}

}  // namespace

UniqueFd open_proc_dir() {
  return UniqueFd(::open("/proc", O_RDONLY | O_DIRECTORY | O_CLOEXEC));
}

Result<std::string> read_proc_entry(int dirfd, std::string_view name, SourceId id) {
  const std::string n(name);
  const int fd = ::openat(dirfd, n.c_str(), O_RDONLY | O_CLOEXEC);
  if (fd < 0) {
    const int err = errno;
    Availability why = Availability::TransientFailure;
    if (err == ENOENT) why = Availability::NotExposed;
    else if (err == EACCES || err == EPERM) why = Availability::PermissionDenied;
    return fail(why, id, "openat failed", err);
  }
  UniqueFd guard(fd);
  return read_all(guard.get(), kMaxSourceBytes, id);
}

#if TRIAGE_HAS_GENERATOR
std::generator<Pid> enumerate_pids() {
  UniqueFd dir(::open("/proc", O_RDONLY | O_DIRECTORY | O_CLOEXEC));
  if (!dir.valid()) co_return;
  // fdopendir takes ownership only on success; guard owns DIR* thereafter.
  UniqueDir guard(::fdopendir(dir.get()));
  if (!guard) co_return;
  dir.release();
  while (const dirent* ent = ::readdir(guard.get())) {
    if (!numeric_name(ent->d_name)) continue;
    const std::string_view sv(ent->d_name);
    std::int32_t v = 0;
    const auto [ptr, ec] = std::from_chars(sv.data(), sv.data() + sv.size(), v);
    if (ec == std::errc{} && ptr == sv.data() + sv.size() && v > 0) co_yield Pid{v};
  }
}
#else
std::vector<Pid> enumerate_pids() {
  std::vector<Pid> out;
  UniqueFd dir(::open("/proc", O_RDONLY | O_DIRECTORY | O_CLOEXEC));
  if (!dir.valid()) return out;
  UniqueDir guard(::fdopendir(dir.get()));
  if (!guard) return out;
  dir.release();
  while (const dirent* ent = ::readdir(guard.get())) {
    if (!numeric_name(ent->d_name)) continue;
    const std::string_view sv(ent->d_name);
    std::int32_t v = 0;
    const auto [ptr, ec] = std::from_chars(sv.data(), sv.data() + sv.size(), v);
    if (ec == std::errc{} && ptr == sv.data() + sv.size() && v > 0) out.push_back(Pid{v});
  }
  return out;
}
#endif

}  // namespace vt::platform
