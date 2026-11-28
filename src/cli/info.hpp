#pragma once
#include <string>
#include <vector>

#include "sampling/snapshot.hpp"
#include "terminal/capabilities.hpp"

namespace vt {

struct InfoRenderOptions {
  bool plain{false};
  bool explain{false};
  bool no_color{false};
  std::vector<std::string> sections;
};

std::string render_info(const Snapshot& snapshot, const InfoRenderOptions& options,
                        const Capabilities& caps);

}  // namespace vt
