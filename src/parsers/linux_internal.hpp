#pragma once
// Shared internal helpers for the Linux parser slices.
#include <cstdint>
#include <limits>
#include <numeric>
#include <string_view>

#include "compat/features.hpp"
#include "domain/samples.hpp"

namespace vt::parsers::detail {

[[nodiscard]] inline bool too_large(std::string_view text) noexcept {
  return text.size() > kMaxSourceBytes;
}

[[nodiscard]] inline std::uint64_t sat_mul_u64(std::uint64_t a, std::uint64_t b) noexcept {
  if (a != 0 && b > std::numeric_limits<std::uint64_t>::max() / a) {
    return std::numeric_limits<std::uint64_t>::max();
  }
  return a * b;
}

[[nodiscard]] inline std::uint64_t sat_add_u64(std::uint64_t a, std::uint64_t b) noexcept {
  if (a > std::numeric_limits<std::uint64_t>::max() - b) {
    return std::numeric_limits<std::uint64_t>::max();
  }
  return a + b;
}

}  // namespace vt::parsers::detail
