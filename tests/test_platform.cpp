#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <string>

#include "harness.hpp"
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
  char path[] = "/tmp/triage-test-XXXXXX";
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

VT_TEST(read_all_reads_chunked_pipe_to_eof) {
  int fds[2]{-1, -1};
  VT_CHECK(::pipe(fds) == 0);
  const char* a = "hello ";
  const char* b = "world";
  VT_CHECK(::write(fds[1], a, 6) == 6);
  VT_CHECK(::write(fds[1], b, 5) == 5);
  ::close(fds[1]);
  const auto r = read_all(fds[0], 1024, SourceId{"pipe"});
  ::close(fds[0]);
  VT_CHECK(r.has_value());
  VT_CHECK_EQ(*r, std::string{"hello world"});
}
