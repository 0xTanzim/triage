#include "render/layout.hpp"

#include <algorithm>

namespace vt {
namespace {

std::vector<int> allocate(int total, std::span<const SplitSpec> specs) {
  std::vector<int> sizes(specs.size(), 0);
  if (specs.empty() || total <= 0) return sizes;

  int fixed_total = 0;
  int weight_total = 0;
  for (const auto& spec : specs) {
    if (spec.fixed >= 0) {
      fixed_total += spec.fixed;
    } else {
      weight_total += std::max(spec.weight, 0);
    }
  }
  const int flexible = std::max(0, total - fixed_total);

  int assigned = 0;
  int last_flexible = -1;
  for (std::size_t i = 0; i < specs.size(); ++i) {
    if (specs[i].fixed >= 0) {
      sizes[i] = std::max(0, std::min(specs[i].fixed, total - assigned));
    } else if (weight_total > 0) {
      sizes[i] = static_cast<int>(static_cast<long long>(flexible) *
                                  std::max(specs[i].weight, 0) / weight_total);
      last_flexible = static_cast<int>(i);
    }
    assigned += sizes[i];
  }
  if (last_flexible >= 0 && assigned < total) {
    sizes[static_cast<std::size_t>(last_flexible)] += total - assigned;
  }
  return sizes;
}

}  // namespace

std::vector<Box> split_rows(const Box& area, std::span<const SplitSpec> specs) {
  const auto heights = allocate(area.h, specs);
  std::vector<Box> out;
  out.reserve(specs.size());
  int y = area.y;
  for (const int h : heights) {
    out.push_back(Box{area.x, y, area.w, h});
    y += h;
  }
  return out;
}

std::vector<Box> split_cols(const Box& area, std::span<const SplitSpec> specs) {
  const auto widths = allocate(area.w, specs);
  std::vector<Box> out;
  out.reserve(specs.size());
  int x = area.x;
  for (const int w : widths) {
    out.push_back(Box{x, area.y, w, area.h});
    x += w;
  }
  return out;
}

Box inset(const Box& area, int margin) {
  return Box{area.x + margin, area.y + margin, std::max(0, area.w - 2 * margin),
             std::max(0, area.h - 2 * margin)};
}

}  // namespace vt
