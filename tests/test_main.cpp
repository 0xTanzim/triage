#include <cstdlib>

#include "harness.hpp"



VT_TEST(deliberate_failure_for_harness_selftest) {
  VT_CHECK(std::getenv("VT_SELFTEST_FAIL") == nullptr);
}

int main(int argc, char** argv) { return vt::test::run_all(argc, argv); }
