#include "domain/metric.hpp"
#include "domain/result.hpp"
#include "harness.hpp"

using namespace vt;

VT_TEST(metric_ok_carries_value_and_source) {
  const auto m = Metric<int>::ok(42, SourceId{"/proc/stat"});
  VT_CHECK(m.available());
  VT_CHECK_EQ(*m, 42);
  VT_CHECK_EQ(m.why(), Availability::Available);
  VT_CHECK_EQ(m.source().path, std::string_view{"/proc/stat"});
}

VT_TEST(metric_absent_has_no_value) {
  const auto m = Metric<double>::absent(Availability::ParseFailure, SourceId{"/proc/meminfo"});
  VT_CHECK(!m.available());
  VT_CHECK(!m.value().has_value());
  VT_CHECK_EQ(m.why(), Availability::ParseFailure);
}

VT_TEST(metric_is_copyable_and_movable) {
  auto m = Metric<int>::ok(7, SourceId{"s"});
  Metric<int> copy = m;
  Metric<int> moved = std::move(m);
  VT_CHECK_EQ(*copy, 7);
  VT_CHECK_EQ(*moved, 7);
}

VT_TEST(availability_strings) {
  VT_CHECK_EQ(to_string(Availability::Available), std::string_view{"available"});
  VT_CHECK_EQ(to_string(Availability::NotExposed), std::string_view{"not exposed"});
  VT_CHECK_EQ(to_string(Availability::NeedsRoot), std::string_view{"needs root"});
  VT_CHECK_EQ(to_string(Availability::PermissionDenied), std::string_view{"permission denied"});
  VT_CHECK_EQ(to_string(Availability::UnsupportedPlatform), std::string_view{"unsupported platform"});
  VT_CHECK_EQ(to_string(Availability::TransientFailure), std::string_view{"unavailable now"});
  VT_CHECK_EQ(to_string(Availability::ParseFailure), std::string_view{"unreadable source"});
}

VT_TEST(result_carries_failure_context) {
  const Result<int> r = fail(Availability::TransientFailure, SourceId{"/proc/stat"}, "timeout");
  VT_CHECK(!r.has_value());
  VT_CHECK_EQ(r.error().why, Availability::TransientFailure);
  VT_CHECK_EQ(r.error().source.path, std::string_view{"/proc/stat"});
  VT_CHECK_EQ(r.error().detail, std::string("timeout"));
}
