#pragma once
// What this terminal can actually do. Nothing is assumed.
#include <functional>
#include <optional>
#include <string>
#include <string_view>

#include "render/theme.hpp"

namespace vt {

struct EnvView {
  std::function<std::optional<std::string>(std::string_view)> get;
};

struct Capabilities {
  bool is_tty{false};
  int width{80};
  int height{24};
  ColorDepth color{ColorDepth::None};
  bool utf8{false};
  bool mouse{false};
  bool bracketed_paste{false};
  bool alternate_screen{true};

  [[nodiscard]] bool ascii() const { return !utf8; }
};

Capabilities detect_capabilities(const EnvView& env, bool is_tty, int width, int height);
Capabilities detect_terminal(int fd);

}  // namespace vt
