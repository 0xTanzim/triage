#pragma once
// The two textual time forms the cockpit needs. The locale is irrelevant:
// durations are fixed-width components and the clock is local wall time.
#include <chrono>
#include <string>
#include <string_view>

namespace vt {

std::string format_duration(std::chrono::seconds s);
std::string format_clock(std::chrono::system_clock::time_point tp);

// The unavailable-value dash; callers that need ASCII pass their own.
inline constexpr std::string_view kDash = "\u2014";

}  // namespace vt
