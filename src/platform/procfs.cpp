#include "platform/procfs.hpp"

#include <dirent.h>
#include <fcntl.h>
#include <unistd.h>

#include <cerrno>
#include <cstdlib>

namespace vt::platform {
namespace {

constexpr SourceId kProcRoot{"/proc"};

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
  // fdopendir does not close the descriptor on failure; keep the owner until
  // it succeeds, then hand ownership to the DIR guard.
  DIR* raw = ::fdopendir(dir.get());
  if (raw == nullptr) co_return;
  dir.release();
  struct DirGuard {
    DIR* d{nullptr};
    ~DirGuard() { if (d != nullptr) ::closedir(d); }
  } guard{raw};
  while (const dirent* ent = ::readdir(guard.d)) {
    if (!numeric_name(ent->d_name)) continue;
    const long v = std::strtol(ent->d_name, nullptr, 10);
    if (v > 0) co_yield Pid{static_cast<std::int32_t>(v)};
  }
}
#else
std::vector<Pid> enumerate_pids() {
  std::vector<Pid> out;
  UniqueFd dir(::open("/proc", O_RDONLY | O_DIRECTORY | O_CLOEXEC));
  if (!dir.valid()) return out;
  DIR* raw = ::fdopendir(dir.get());
  if (raw == nullptr) return out;
  dir.release();
  struct DirGuard {
    DIR* d{nullptr};
    ~DirGuard() { if (d != nullptr) ::closedir(d); }
  } guard{raw};
  while (const dirent* ent = ::readdir(guard.d)) {
    if (!numeric_name(ent->d_name)) continue;
    const long v = std::strtol(ent->d_name, nullptr, 10);
    if (v > 0) out.push_back(Pid{static_cast<std::int32_t>(v)});
  }
  return out;
}
#endif

}  // namespace vt::platform
