#include "cli/parse.hpp"
#include "harness.hpp"

VT_TEST(cli_parse_interval_rejects_signed_overflow_and_bounds) {
  VT_CHECK(!vt::parse_interval_ms("92233720368547758s").has_value());
  VT_CHECK(!vt::parse_interval_ms("-1s").has_value());
  VT_CHECK(!vt::parse_interval_ms("10ms").has_value());
  VT_CHECK_EQ(*vt::parse_interval_ms("2s"), 2000);
  VT_CHECK_EQ(*vt::parse_interval_ms("500ms"), 500);
}
