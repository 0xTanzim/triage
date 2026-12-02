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

#if !defined(TRIAGE_FORCE_FALLBACKS) && defined(__cpp_lib_jthread)
#define TRIAGE_HAS_JTHREAD 1
#else
#define TRIAGE_HAS_JTHREAD 0
#endif

#if !defined(TRIAGE_FORCE_FALLBACKS) && defined(__cpp_lib_print)
#define TRIAGE_HAS_PRINT 1
#else
#define TRIAGE_HAS_PRINT 0
#endif

#if !defined(TRIAGE_FORCE_FALLBACKS) && defined(__cpp_lib_flat_map)
#define TRIAGE_HAS_FLAT_MAP 1
#else
#define TRIAGE_HAS_FLAT_MAP 0
#endif

#if !defined(TRIAGE_FORCE_FALLBACKS) && defined(__cpp_lib_function_ref)
#define TRIAGE_HAS_FUNCTION_REF 1
#else
#define TRIAGE_HAS_FUNCTION_REF 0
#endif

#if !defined(TRIAGE_FORCE_FALLBACKS) && defined(__cpp_lib_move_only_function)
#define TRIAGE_HAS_MOVE_ONLY_FUNCTION 1
#else
#define TRIAGE_HAS_MOVE_ONLY_FUNCTION 0
#endif

#if !defined(TRIAGE_FORCE_FALLBACKS) && defined(__cpp_lib_copyable_function)
#define TRIAGE_HAS_COPYABLE_FUNCTION 1
#else
#define TRIAGE_HAS_COPYABLE_FUNCTION 0
#endif

#if !defined(TRIAGE_FORCE_FALLBACKS) && defined(__cpp_lib_saturation_arithmetic) && 0
#define TRIAGE_HAS_SATURATION 1
#else
#define TRIAGE_HAS_SATURATION 0
#endif

#if !defined(TRIAGE_FORCE_FALLBACKS) && defined(__cpp_contracts)
#define TRIAGE_HAS_CONTRACTS 1
#else
#define TRIAGE_HAS_CONTRACTS 0
#endif

namespace vt {

struct Feature {
  std::string name;
  bool enabled;
};

[[nodiscard]] std::vector<Feature> feature_report();

}  // namespace vt
