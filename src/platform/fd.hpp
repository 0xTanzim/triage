#pragma once
// Minimal RAII descriptors plus a read helper that handles EINTR, short reads
// and the input cap. No I/O policy beyond that lives here.
#include <cstddef>
#include <string>
#include <string_view>

#include "domain/result.hpp"

namespace vt::platform {

class UniqueFd {
 public:
  UniqueFd() = default;
  explicit UniqueFd(int fd) : fd_(fd) {}
  ~UniqueFd();

  UniqueFd(const UniqueFd&) = delete;
  UniqueFd& operator=(const UniqueFd&) = delete;
  UniqueFd(UniqueFd&& other) noexcept;
  UniqueFd& operator=(UniqueFd&& other) noexcept;

  [[nodiscard]] int get() const { return fd_; }
  [[nodiscard]] bool valid() const { return fd_ >= 0; }
  int release();

 private:
  int fd_{-1};
};

[[nodiscard]] Result<bool> read_all_into(int fd, std::string& out, std::size_t max_bytes,
                                         SourceId id);
[[nodiscard]] Result<bool> read_fd_at_zero_into(int fd, std::string& out, std::size_t max_bytes,
                                                SourceId id);
[[nodiscard]] Result<std::string> read_all(int fd, std::size_t max_bytes, SourceId id);
[[nodiscard]] Result<std::string> read_file(std::string_view path, SourceId id);
[[nodiscard]] Result<bool> read_file_into(std::string_view path, std::string& out,
                                          std::size_t max_bytes, SourceId id);
[[nodiscard]] Result<bool> read_cached_into(std::string_view path, std::string& out,
                                            std::size_t max_bytes, SourceId id);

}  // namespace vt::platform
