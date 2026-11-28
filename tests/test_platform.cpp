#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cerrno>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <thread>

#include "harness.hpp"
#include "platform/decorators.hpp"
#include "platform/fd.hpp"
#include "platform/procfs.hpp"

using namespace vt;
using namespace vt::platform;

VT_TEST(read_file_missing_maps_to_not_exposed) {
  const auto r = read_file("/definitely/not/here/at/all", SourceId{"/definitely/not/here"});
  VT_CHECK(!r.has_value());
  VT_CHECK_EQ(r.error().why, Availability::NotExposed);
  VT_CHECK_EQ(r.error().sys_error, ENOENT);
  VT_CHECK_EQ(r.error().source.path, std::string_view{"/definitely/not/here"});
}

VT_TEST(read_all_rejects_oversized_input) {
  const int fd = ::open("/dev/zero", O_RDONLY);
  VT_CHECK(fd >= 0);
  UniqueFd guard(fd);
  const auto r = read_all(guard.get(), 16, SourceId{"/dev/zero"});
  VT_CHECK(!r.has_value());
  VT_CHECK_EQ(r.error().why, Availability::ParseFailure);
}

VT_TEST(read_all_handles_short_reads) {
  int fds[2];
  VT_CHECK(::pipe(fds) == 0);
  const char payload[] = "abc";
  VT_CHECK(::write(fds[1], payload, 3) == 3);
  ::close(fds[1]);
  UniqueFd read_end(fds[0]);
  const auto r = read_all(read_end.get(), 1024, SourceId{"pipe"});
  VT_CHECK(r.has_value());
  VT_CHECK_EQ(*r, std::string{"abc"});
}

VT_TEST(permission_denied_maps_precisely) {
  if (::geteuid() == 0) {
    // root bypasses file permission bits, so EACCES cannot be produced.
    std::printf("  skip: running as root\n");
    return;
  }
  char path[] = "/tmp/vitals-test-XXXXXX";
  const int fd = ::mkstemp(path);
  VT_CHECK(fd >= 0);
  ::close(fd);
  VT_CHECK(::chmod(path, 0) == 0);
  const auto r = read_file(path, SourceId{"temp"});
  ::unlink(path);
  VT_CHECK(!r.has_value());
  VT_CHECK_EQ(r.error().why, Availability::PermissionDenied);
}

VT_TEST(proc_dir_opens_and_reads_stat) {
  UniqueFd dir = open_proc_dir();
  VT_CHECK(dir.valid());
  const auto r = read_proc_entry(dir.get(), "stat", SourceId{"/proc/stat"});
  VT_CHECK(r.has_value());
  VT_CHECK(!r->empty());
}

VT_TEST(pid_enumeration_includes_self) {
  bool found = false;
  const auto self = ::getpid();
  for (const Pid p : enumerate_pids()) {
    if (p.v == self) found = true;
  }
  VT_CHECK(found);
}

VT_TEST(with_availability_refines_errno) {
  auto missing = fail(Availability::TransientFailure, SourceId{}, "x", ENOENT);
  const auto refined = decorate::with_availability(Result<int>(missing), SourceId{"/proc/x"},
                                                   Availability::NotExposed);
  VT_CHECK(!refined.has_value());
  VT_CHECK_EQ(refined.error().why, Availability::NotExposed);
  VT_CHECK_EQ(refined.error().source.path, std::string_view{"/proc/x"});

  auto denied = decorate::with_availability(
      Result<int>(fail(Availability::TransientFailure, SourceId{}, "x", EACCES)),
      SourceId{"y"}, Availability::NotExposed);
  VT_CHECK_EQ(denied.error().why, Availability::PermissionDenied);
}

VT_TEST(with_timing_records_without_changing_value) {
  std::chrono::nanoseconds elapsed{0};
  const auto r = decorate::with_timing(
      []() -> Result<int> { return 7; }, elapsed);
  VT_CHECK(r.has_value());
  VT_CHECK_EQ(*r, 7);
  VT_CHECK(elapsed.count() >= 0);
}

VT_TEST(with_deadline_detects_overrun) {
  const auto slow = decorate::with_deadline(
      []() -> Result<int> {
        std::this_thread::sleep_for(std::chrono::milliseconds{20});
        return 1;
      },
      std::chrono::milliseconds{1}, SourceId{"slow"});
  VT_CHECK(!slow.has_value());
  VT_CHECK_EQ(slow.error().why, Availability::TransientFailure);

  const auto fast = decorate::with_deadline([]() -> Result<int> { return 2; },
                                            std::chrono::milliseconds{1000},
                                            SourceId{"fast"});
  VT_CHECK(fast.has_value());
  VT_CHECK_EQ(*fast, 2);
}
