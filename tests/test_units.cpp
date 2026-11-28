#include "domain/units.hpp"
#include "harness.hpp"

using namespace vt;

VT_TEST(bytes_holds_exact_counts) {
  const Bytes b{std::uint64_t{1} << 40};
  VT_CHECK_EQ(b.v, std::uint64_t{1} << 40);
}

VT_TEST(percent_roundtrip_fraction) {
  const auto p = Percent::of(1, 4);
  VT_CHECK(p.has_value());
  VT_CHECK_NEAR(p->fraction(), 0.25, 1e-12);
}

VT_TEST(pid_holds_negative_sentinel) {
  const Pid p{-1};
  VT_CHECK_EQ(p.v, -1);
}
