#include <cstdlib>

#include "harness.hpp"

// Proves the harness actually detects failures: run with VT_SELFTEST_FAIL=1
// and the suite must exit non-zero with this case reported.
VT_TEST(deliberate_failure_for_harness_selftest) {
  VT_CHECK(std::getenv("VT_SELFTEST_FAIL") == nullptr);
}

int main(int argc, char** argv) { return vt::test::run_all(argc, argv); }
