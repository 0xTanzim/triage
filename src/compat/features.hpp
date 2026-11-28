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

#if !defined(VITALS_FORCE_FALLBACKS) && defined(__cpp_lib_generator)
#define VITALS_HAS_GENERATOR 1
#else
#define VITALS_HAS_GENERATOR 0
#endif

namespace vt {

struct Feature {
  std::string name;
  bool enabled;
};

std::vector<Feature> feature_report();

}  // namespace vt
