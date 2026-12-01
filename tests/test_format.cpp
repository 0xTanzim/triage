#include <chrono>
#include <cstdlib>
#include <string>

#include "domain/format.hpp"
#include "domain/units.hpp"
#include "harness.hpp"

using namespace vt;

VT_TEST(percent_zero_total_is_unrepresentable) {
  VT_CHECK(!Percent::of(0, 0).has_value());
  VT_CHECK(!Percent::of(10, 0).has_value());
}

VT_TEST(percent_basic_ratios) {
  VT_CHECK_NEAR(Percent::of(50, 200)->value(), 25.0, 1e-9);
  VT_CHECK_NEAR(Percent::of(100, 100)->value(), 100.0, 1e-9);
  VT_CHECK_NEAR(Percent::of(1, 3)->value(), 100.0 / 3.0, 1e-9);
}

VT_TEST(percent_clamps_double_input) {
  VT_CHECK_NEAR(Percent::from_ratio(200.0, 100.0)->value(), 100.0, 1e-9);
  VT_CHECK(!Percent::from_ratio(-1.0, 100.0).has_value());
  VT_CHECK(!Percent::from_ratio(1.0, 0.0).has_value());
}

VT_TEST(duration_formatting) {
  VT_CHECK_EQ(format_duration(std::chrono::seconds{5}), std::string("5s"));
  VT_CHECK_EQ(format_duration(std::chrono::seconds{65}), std::string("1m 05s"));
  VT_CHECK_EQ(format_duration(std::chrono::seconds{3661}), std::string("1h 01m"));
  VT_CHECK_EQ(format_duration(std::chrono::seconds{90061}), std::string("1d 01h 01m"));
}

VT_TEST(clock_is_local_and_tz_controlled) {
  const auto epoch = std::chrono::system_clock::from_time_t(0);
  // The footer is a human clock: it must agree with the desktop. Pin the zone
  // so the test is host-independent.
  const char* previous = std::getenv("TZ");
  const std::string saved = previous != nullptr ? previous : "";
  setenv("TZ", "UTC", 1);
  tzset();
  VT_CHECK_EQ(format_clock(epoch), std::string("00:00:00"));
  setenv("TZ", "UTC-6", 1);  // POSIX sign: six hours ahead of UTC
  tzset();
  VT_CHECK_EQ(format_clock(epoch), std::string("06:00:00"));
  if (saved.empty()) {
    unsetenv("TZ");
  } else {
    setenv("TZ", saved.c_str(), 1);
  }
  tzset();
}
