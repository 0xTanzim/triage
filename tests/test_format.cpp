#include <clocale>
#include <cmath>
#include <string>

#include "domain/format.hpp"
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

VT_TEST(bytes_format_units) {
  VT_CHECK_EQ(format_bytes(Bytes{0}), std::string("0 B"));
  VT_CHECK_EQ(format_bytes(Bytes{1024}), std::string("1.0 KiB"));
  VT_CHECK_EQ(format_bytes(Bytes{1536}), std::string("1.5 KiB"));
  VT_CHECK_EQ(format_bytes(Bytes{1024ULL * 1024 * 1024}), std::string("1.0 GiB"));
  VT_CHECK_EQ(format_bytes(Bytes{1024ULL * 1024 * 1024 * 1024}), std::string("1.0 TiB"));
}

VT_TEST(rate_and_percent_formatting) {
  VT_CHECK_EQ(format_rate(BytesPerSec{0}), std::string("0 B/s"));
  VT_CHECK_EQ(format_rate(BytesPerSec{2048}), std::string("2.0 KiB/s"));
  VT_CHECK_EQ(format_percent(*Percent::of(1, 8)), std::string("12.5%"));
}

VT_TEST(hertz_formatting) {
  VT_CHECK_EQ(format_hertz(Hertz{800'000'000}), std::string("800 MHz"));
  VT_CHECK_EQ(format_hertz(3'600'000'000.0), std::string("3.60 GHz"));
  VT_CHECK_EQ(format_hertz(Hertz{50}), std::string("50 Hz"));
}

VT_TEST(duration_formatting) {
  VT_CHECK_EQ(format_duration(std::chrono::seconds{5}), std::string("5s"));
  VT_CHECK_EQ(format_duration(std::chrono::seconds{65}), std::string("1m 05s"));
  VT_CHECK_EQ(format_duration(std::chrono::seconds{3661}), std::string("1h 01m"));
  VT_CHECK_EQ(format_duration(std::chrono::seconds{90061}), std::string("1d 01h 01m"));
}

VT_TEST(iso8601_is_utc_and_the_clock_is_local) {
  const auto epoch = std::chrono::system_clock::from_time_t(0);
  VT_CHECK_EQ(format_iso8601(epoch), std::string("1970-01-01T00:00:00+00:00"));
  // The footer is a human clock: it must agree with the desktop, not with the
  // JSON timestamp. Pin the zone so the test is host-independent.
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

VT_TEST(formatting_is_locale_independent) {
  const std::string before = format_percent(*Percent::of(1, 8)) + format_bytes(Bytes{1536});
  const char* previous = std::setlocale(LC_ALL, "de_DE.UTF-8");
  const std::string after = format_percent(*Percent::of(1, 8)) + format_bytes(Bytes{1536});
  if (previous != nullptr) std::setlocale(LC_ALL, "C");
  VT_CHECK_EQ(before, after);
  VT_CHECK_EQ(after, std::string("12.5%1.5 KiB"));
}

VT_TEST(metric_renders_unavailable_as_dash) {
  const auto absent = Metric<int>::absent(Availability::NeedsRoot, SourceId{"/proc/x"});
  VT_CHECK_EQ(format_metric(absent, [](int v) { return std::to_string(v); }),
              std::string(kDash));
  VT_CHECK_EQ(format_metric(absent, [](int v) { return std::to_string(v); }, "-"),
              std::string("-"));
}
