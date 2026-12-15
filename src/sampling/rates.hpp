#pragma once
#include <cstdint>
#include <optional>

namespace vt {


inline std::optional<double> compute_rate(std::uint64_t previous, std::uint64_t current,
                                          double seconds) {
  if (seconds <= 0.0) return std::nullopt;
  if (current < previous) return std::nullopt;
  return static_cast<double>(current - previous) / seconds;
}

inline constexpr double kRateGapSeconds = 5.0;

}
