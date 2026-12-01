#pragma once
// Shared rectangle type for pure layout and hit-testing.
namespace vt {

struct Box {
  int x{0};
  int y{0};
  int w{0};
  int h{0};

  friend bool operator==(const Box&, const Box&) = default;
};

}  // namespace vt
