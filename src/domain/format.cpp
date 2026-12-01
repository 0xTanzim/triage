#include "domain/format.hpp"

#include <ctime>
#include <format>

namespace vt {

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

}  // namespace vt
