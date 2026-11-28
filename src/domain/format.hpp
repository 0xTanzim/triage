#pragma once
// Every externally visible value has exactly one textual form, and it does not
// depend on the process locale.
#include <chrono>
#include <cstdint>
#include <string>
#include <string_view>

#include "domain/metric.hpp"
#include "domain/units.hpp"

namespace vt {

std::string format_bytes(Bytes b);
std::string format_rate(BytesPerSec r);
std::string format_percent(Percent p);
std::string format_hertz(Hertz h);
std::string format_hertz(double hz);
std::string format_duration(std::chrono::seconds s);
std::string format_iso8601(std::chrono::system_clock::time_point tp);
std::string format_clock(std::chrono::system_clock::time_point tp);
std::string format_count(std::uint64_t n);

// Renders an unavailable metric as an em dash. Callers that need ASCII pass
// the dash they want (typically "-").
inline constexpr std::string_view kDash = "\u2014";

template <class T, class F>
std::string format_metric(const Metric<T>& m, F&& formatter,
                          std::string_view dash = kDash) {
  if (!m.available()) return std::string(dash);
  return formatter(*m);
}

}  // namespace vt
