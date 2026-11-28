#pragma once
// Functional composite layout: an area is split into nested rows and columns.
#include <span>
#include <vector>

namespace vt {

struct Box {
  int x{0};
  int y{0};
  int w{0};
  int h{0};

  friend bool operator==(const Box&, const Box&) = default;
};

// fixed >= 0 reserves an exact size; fixed < 0 distributes remaining space by
// weight.
struct SplitSpec {
  int fixed{-1};
  int weight{1};
};

std::vector<Box> split_rows(const Box& area, std::span<const SplitSpec> specs);
std::vector<Box> split_cols(const Box& area, std::span<const SplitSpec> specs);

Box inset(const Box& area, int margin);

}  // namespace vt
