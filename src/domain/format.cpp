#include "domain/format.hpp"

#include <array>
#include <cmath>
#include <ctime>
#include <format>

namespace vt {
namespace {

std::string format_scaled(double value, std::string_view suffix, int precision = 1) {
  constexpr std::array<std::string_view, 7> units{"B", "KiB", "MiB", "GiB",
                                                  "TiB", "PiB", "EiB"};
  std::size_t idx = 0;
  while (value >= 1024.0 && idx < units.size() - 1) {
    value /= 1024.0;
    ++idx;
  }
  if (idx == 0) {
    return std::format("{:.0f} {}{}", value, units[0], suffix);
  }
  if (value >= 100.0) {
    return std::format("{:.0f} {}{}", value, units[idx], suffix);
  }
  return std::format("{:.{}f} {}{}", value, precision, units[idx], suffix);
}

}  // namespace

std::string format_bytes(Bytes b) {
  return format_scaled(static_cast<double>(b.v), "");
}

std::string format_rate(BytesPerSec r) {
  if (!std::isfinite(r.v) || r.v < 0.0) return std::string(kDash);
  return format_scaled(r.v, "/s");
}

std::string format_percent(Percent p) { return std::format("{:.1f}%", p.value()); }

std::string format_hertz(Hertz h) { return format_hertz(static_cast<double>(h.v)); }

std::string format_hertz(double hz) {
  if (!std::isfinite(hz) || hz < 0.0) return std::string(kDash);
  if (hz >= 1e9) return std::format("{:.2f} GHz", hz / 1e9);
  if (hz >= 1e6) return std::format("{:.0f} MHz", hz / 1e6);
  return std::format("{:.0f} Hz", hz);
}

std::string format_duration(std::chrono::seconds s) {
  const auto total = s.count();
  if (total < 0) return std::string(kDash);
  const auto days = total / 86400;
  const auto hours = (total % 86400) / 3600;
  const auto minutes = (total % 3600) / 60;
  const auto seconds = total % 60;
  if (days > 0) return std::format("{}d {:02}h {:02}m", days, hours, minutes);
  if (hours > 0) return std::format("{}h {:02}m", hours, minutes);
  if (minutes > 0) return std::format("{}m {:02}s", minutes, seconds);
  return std::format("{}s", seconds);
}

std::string format_iso8601(std::chrono::system_clock::time_point tp) {
  const std::time_t t = std::chrono::system_clock::to_time_t(tp);
  std::tm tm{};
  gmtime_r(&t, &tm);
  return std::format("{:04}-{:02}-{:02}T{:02}:{:02}:{:02}+00:00",
                     tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday, tm.tm_hour,
                     tm.tm_min, tm.tm_sec);
}

std::string format_clock(std::chrono::system_clock::time_point tp) {
  const std::time_t t = std::chrono::system_clock::to_time_t(tp);
  std::tm tm{};
  // Human-facing clocks are local time: a monitor whose footer disagrees with
  // the desktop clock erodes trust in every other number. When the timezone is
  // unusable the fallback is UTC, explicitly labelled.
  if (localtime_r(&t, &tm) != nullptr) {
    return std::format("{:02}:{:02}:{:02}", tm.tm_hour, tm.tm_min, tm.tm_sec);
  }
  gmtime_r(&t, &tm);
  return std::format("{:02}:{:02}:{:02} UTC", tm.tm_hour, tm.tm_min, tm.tm_sec);
}

std::string format_count(std::uint64_t n) {
  if (n < 1000) return std::format("{}", n);
  if (n < 1'000'000) return std::format("{:.1f}k", static_cast<double>(n) / 1e3);
  if (n < 1'000'000'000) return std::format("{:.1f}M", static_cast<double>(n) / 1e6);
  return std::format("{:.1f}G", static_cast<double>(n) / 1e9);
}

}  // namespace vt
