#pragma once
// One macro per optional modern-C++ feature. VITALS_FORCE_FALLBACKS disables
// every optional feature so the fallback paths are compiled and tested.
#include <string>
#include <vector>
#include <version>

#if !defined(VITALS_FORCE_FALLBACKS) && defined(__cpp_lib_expected)
#define VITALS_HAS_EXPECTED 1
#else
#define VITALS_HAS_EXPECTED 0
#endif

#if !defined(VITALS_FORCE_FALLBACKS) && defined(__cpp_lib_print)
#define VITALS_HAS_PRINT 1
#else
#define VITALS_HAS_PRINT 0
#endif

#if !defined(VITALS_FORCE_FALLBACKS) && defined(__cpp_lib_mdspan)
#define VITALS_HAS_MDSPAN 1
#else
#define VITALS_HAS_MDSPAN 0
#endif

#if !defined(VITALS_FORCE_FALLBACKS) && defined(__cpp_lib_generator)
#define VITALS_HAS_GENERATOR 1
#else
#define VITALS_HAS_GENERATOR 0
#endif

#if !defined(VITALS_FORCE_FALLBACKS) && defined(__cpp_lib_ranges_to_container)
#define VITALS_HAS_RANGES_TO 1
#else
#define VITALS_HAS_RANGES_TO 0
#endif

#if !defined(VITALS_FORCE_FALLBACKS) && defined(__cpp_lib_stacktrace)
#define VITALS_HAS_STACKTRACE 1
#else
#define VITALS_HAS_STACKTRACE 0
#endif

namespace vt {

struct Feature {
  std::string name;
  bool enabled;
};

std::vector<Feature> feature_report();

}  // namespace vt
