#include "compat/features.hpp"

namespace vt {

std::vector<Feature> feature_report() {
  return {
      // Only features the binary actually exercises are reported, with the
      // fallback that is compiled in when the feature is unavailable. Features
      // detected in compat/ but unused (std::print, ranges::to, std::stacktrace,
      // std::jthread) are deliberately absent: they would be a claim, not a fact.
      {"std::expected", VITALS_HAS_EXPECTED != 0},
      {"std::mdspan", VITALS_HAS_MDSPAN != 0},
      {"std::generator", VITALS_HAS_GENERATOR != 0},
      {"std::format", 1},
      {"std::span", 1},
      {"concepts", 1},
  };
}

}  // namespace vt
