#include "compat/features.hpp"

namespace vt {

std::vector<Feature> feature_report() {
  return {
      {"std::expected", TRIAGE_HAS_EXPECTED != 0},
      {"std::generator", TRIAGE_HAS_GENERATOR != 0},
      {"std::jthread", TRIAGE_HAS_JTHREAD != 0},
      {"std::print", TRIAGE_HAS_PRINT != 0},
      {"std::flat_map", TRIAGE_HAS_FLAT_MAP != 0},
      {"std::function_ref", TRIAGE_HAS_FUNCTION_REF != 0},
      {"std::move_only_function", TRIAGE_HAS_MOVE_ONLY_FUNCTION != 0},
      {"std::mul_sat", TRIAGE_HAS_SATURATION != 0},
      {"contracts", TRIAGE_HAS_CONTRACTS != 0},
      {"std::format", true},
      {"std::span", true},
  };
}

}  // namespace vt
