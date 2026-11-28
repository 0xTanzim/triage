#pragma once
#include <string>
#include <string_view>
#include <vector>

#include "sampling/snapshot.hpp"

namespace vt {

// Stable, additive-only document. Integers are exact; rates are formatted with
// two decimals and never emit NaN or infinity.
std::string snapshot_to_json(const Snapshot& snapshot, const std::vector<std::string>& sections);

std::string json_escape(std::string_view text);

}  // namespace vt
