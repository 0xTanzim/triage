#pragma once

#include <cstddef>

namespace vt {

struct Snapshot;

[[nodiscard]] std::size_t footprint_bytes(const Snapshot& snapshot) noexcept;

}
