#pragma once
// One macro per optional modern-C++ feature. TRIAGE_FORCE_FALLBACKS disables
// every optional feature so the fallback paths are compiled and tested.
#include <string>
#include <vector>
#include <version>

#if !defined(TRIAGE_FORCE_FALLBACKS) && defined(__cpp_lib_expected)
#define TRIAGE_HAS_EXPECTED 1
#else
#define TRIAGE_HAS_EXPECTED 0
#endif

#if !defined(TRIAGE_FORCE_FALLBACKS) && defined(__cpp_lib_generator)
#define TRIAGE_HAS_GENERATOR 1
#else
#define TRIAGE_HAS_GENERATOR 0
#endif

namespace vt {

struct Feature {
  std::string name;
  bool enabled;
};

std::vector<Feature> feature_report();

}  // namespace vt
