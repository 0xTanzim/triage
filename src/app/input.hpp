#pragma once
// Interaction state machine. Keys mean different things in different modes,
// and the transition table is the only place that decides which.
#include <string>
#include <string_view>
#include <vector>

#include "app/bindings.hpp"
#include "render/dashboard.hpp"
#include "render/theme.hpp"

namespace vt {

struct UiState {
  Mode mode{Mode::Normal};
  bool paused{false};
  std::string filter;
  std::string filter_backup;  // restored when the filter is cancelled
  SortColumn sort_column{SortColumn::Cpu};
  bool descending{true};
  int focus{0};
  int scroll{0};
  int detail_scroll{0};  // core detail overlay, independent of the process list
  bool mouse{false};
  int theme_index{0};  // cycles through theme_at_index(); `t` advances it
  bool zoomed{false};  // the focused panel spans the interior; deliberately
                       // not a Mode: filter, sort, scrolling and pause keep
                       // working on the zoomed panel
  std::vector<PanelRegion> regions;
};

struct InputResult {
  bool quit{false};
  bool redraw{false};
};

// Consumes every complete sequence in the buffer and leaves an incomplete
// trailing escape sequence for the next read.
InputResult process_input(UiState& ui, std::string& buffer);

// A terminal sends Esc as a single byte that is indistinguishable from the
// start of a sequence until the next byte fails to arrive. After a short
// timeout the caller flushes it as a real Esc press.
InputResult process_pending_escape(UiState& ui, std::string& buffer);

}  // namespace vt
