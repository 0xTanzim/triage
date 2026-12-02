#pragma once
// What this terminal can actually do. Nothing is assumed.
#include <functional>
#include <optional>
#include <string>
#include <string_view>

#include "compat/features.hpp"
#include "render/theme.hpp"

namespace vt {

#if TRIAGE_HAS_COPYABLE_FUNCTION
using EnvLookupFn = std::copyable_function<std::optional<std::string>(std::string_view) const>;
#else
using EnvLookupFn = std::move_only_function<std::optional<std::string>(std::string_view) const>;
#endif

struct EnvView {
  EnvLookupFn get;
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

  [[nodiscard]] bool ascii() const noexcept { return !utf8; }
};

[[nodiscard]] Capabilities detect_capabilities(const EnvView& env, bool is_tty, int width,
                                               int height);
[[nodiscard]] Capabilities detect_terminal(int fd);

}  // namespace vt
