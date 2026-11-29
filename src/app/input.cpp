#include "app/input.hpp"

#include <algorithm>
#include <charconv>
#include <optional>
#include <string>

#include "terminal/escapes.hpp"

namespace vt {
namespace {

constexpr int kPageRows = 10;

std::optional<int> read_int(std::string_view text, std::size_t& pos) {
  const char* first = text.data() + pos;
  const char* last = text.data() + text.size();
  int value = 0;
  const auto result = std::from_chars(first, last, value);
  if (result.ec != std::errc{}) return std::nullopt;
  pos = static_cast<std::size_t>(result.ptr - text.data());
  return value;
}

// Descending makes sense for "biggest first" columns; names read better
// ascending. A click on the active column flips whatever is set.
bool default_descending(SortColumn column) {
  switch (column) {
    case SortColumn::Cpu:
    case SortColumn::Memory:
    case SortColumn::Threads: return true;
    case SortColumn::Pid:
    case SortColumn::User:
    case SortColumn::Command:
    case SortColumn::State: return false;
  }
  return true;
}

SortColumn next_column(SortColumn column) {
  switch (column) {
    case SortColumn::Cpu: return SortColumn::Memory;
    case SortColumn::Memory: return SortColumn::Pid;
    case SortColumn::Pid: return SortColumn::User;
    case SortColumn::User: return SortColumn::Command;
    case SortColumn::Command: return SortColumn::State;
    case SortColumn::State: return SortColumn::Threads;
    case SortColumn::Threads: return SortColumn::Cpu;
  }
  return SortColumn::Cpu;
}

void choose_column(UiState& ui, SortColumn column) {
  if (ui.sort_column == column) {
    ui.descending = !ui.descending;
  } else {
    ui.sort_column = column;
    ui.descending = default_descending(column);
  }
}

void scroll_by(UiState& ui, int delta) {
  ui.scroll = std::max(0, ui.scroll + delta);
}

void detail_scroll_by(UiState& ui, int delta) {
  ui.detail_scroll = std::max(0, ui.detail_scroll + delta);
}

// Arrow keys and wheel gestures have no binding-table row, so they need the
// same mode-aware routing as the actions. In Detail they must never move the
// process list behind the overlay.
void scroll_active(UiState& ui, int delta) {
  if (ui.mode == Mode::Detail) {
    detail_scroll_by(ui, delta);
  } else if (ui.mode == Mode::Normal || ui.mode == Mode::Help || ui.mode == Mode::Explain) {
    scroll_by(ui, delta);
  }
}

const PanelRegion* region_at(const UiState& ui, int row, int column) {
  // The wide layout puts panels side by side on the same rows, so a hit needs
  // both coordinates; taking the first row match would always favour the left
  // column.
  for (const auto& region : ui.regions) {
    if (row >= region.box.y && row < region.box.y + region.box.h &&
        column >= region.box.x && column < region.box.x + region.box.w) {
      return &region;
    }
  }
  return nullptr;
}

void consume_mouse(UiState& ui, std::string_view sequence, InputResult& result) {
  // The detail overlay is modal: mouse hit-testing belongs to the dashboard.
  if (ui.mode != Mode::Normal) return;
  // CSI '<' button ';' x ';' y ('M' press | 'm' release)
  const bool press = !sequence.empty() && sequence.back() == 'M';
  std::size_t pos = esc::kCsi.size() + 1;
  const auto button = read_int(sequence, pos);
  if (!button || pos >= sequence.size() || sequence[pos] != ';') return;
  ++pos;
  const auto x = read_int(sequence, pos);
  if (!x || pos >= sequence.size() || sequence[pos] != ';') return;
  ++pos;
  const auto y = read_int(sequence, pos);
  if (!y) return;

  const int row = *y - 1;
  const int column = *x - 1;
  const int b = *button;

  if (b == 64 || b == 65) {  // wheel up / down
    if (const auto* region = region_at(ui, row, column);
        region != nullptr && region->panel == PanelId::Processes) {
      scroll_by(ui, b == 64 ? -3 : 3);
      result.redraw = true;
    }
    return;
  }
  if (b != 0 || !press) return;  // only a left-button press acts

  const auto* region = region_at(ui, row, column);
  if (region == nullptr) return;
  if (region->focus >= 0) {
    ui.focus = region->focus;
    result.redraw = true;
  }
  if (region->panel == PanelId::Processes && row == region->box.y + 1) {
    const int offset = column - (region->box.x + 2);
    if (offset >= 0) {
      const auto hit = process_column_at(region->box.w - 4, offset);
      if (hit.hit) {
        choose_column(ui, hit.column);
        result.redraw = true;
      }
    }
  }
}

bool starts_with(std::string_view buffer, std::size_t at, std::string_view prefix) {
  return buffer.substr(at, prefix.size()) == prefix;
}

void insert_text(UiState& ui, std::string_view text) {
  if (ui.mode != Mode::Filter) return;
  for (const char c : text) {
    if (static_cast<unsigned char>(c) >= 0x20) ui.filter.push_back(c);
  }
}

void apply(UiState& ui, Action action, char key, InputResult& result) {
  result.redraw = true;
  switch (action) {
    case Action::Quit: result.quit = true; break;
    case Action::Pause: ui.paused = !ui.paused; break;
    case Action::FilterStart:
      ui.filter_backup = ui.filter;
      ui.mode = Mode::Filter;
      break;
    case Action::FilterAccept: ui.mode = Mode::Normal; break;
    case Action::FilterCancel:
      ui.filter = ui.filter_backup;
      ui.mode = Mode::Normal;
      break;
    case Action::FilterBackspace:
      if (!ui.filter.empty()) ui.filter.pop_back();
      break;
    case Action::SortNext:
      ui.sort_column = next_column(ui.sort_column);
      ui.descending = default_descending(ui.sort_column);
      break;
    case Action::SortReverse: ui.descending = !ui.descending; break;
    case Action::ThemeToggle:
      ui.theme_index = (ui.theme_index + 1) % kThemeCount;
      break;
    case Action::ZoomToggle:
      // Only a focusable panel can zoom: the context cards have no focus slot
      // and can never hold the focus, so the toggle is a no-op there.
      if (panel_for_focus(ui.focus) != nullptr) ui.zoomed = !ui.zoomed;
      break;
    case Action::HelpOpen: ui.mode = Mode::Help; break;
    case Action::HelpClose: ui.mode = Mode::Normal; break;
    case Action::ExplainOpen:
      // Fresh content every open: the overlay always explains the snapshot
      // that is on screen right now.
      ui.scroll = 0;
      ui.mode = Mode::Explain;
      break;
    case Action::ExplainClose:
      if (ui.mode == Mode::Explain) ui.mode = Mode::Normal;
      break;
    case Action::OpenDetail:
      // Enter is documented as "inspect every core" but only means that when
      // the CPU panel is focused; elsewhere it is harmless.
      if (ui.mode == Mode::Normal && ui.focus == 0) {
        ui.mode = Mode::Detail;
        ui.detail_scroll = 0;
      }
      break;
    case Action::CloseDetail:
      if (ui.mode == Mode::Detail) ui.mode = Mode::Normal;
      break;
    case Action::ScrollUp: scroll_by(ui, -1); break;
    case Action::ScrollDown: scroll_by(ui, 1); break;
    case Action::PageUp: scroll_by(ui, -kPageRows); break;
    case Action::PageDown: scroll_by(ui, kPageRows); break;
    case Action::ScrollTop: ui.scroll = 0; break;
    case Action::ScrollBottom: ui.scroll = 1 << 20; break;
    case Action::DetailScrollUp: detail_scroll_by(ui, -1); break;
    case Action::DetailScrollDown: detail_scroll_by(ui, 1); break;
    case Action::DetailPageUp: detail_scroll_by(ui, -kPageRows); break;
    case Action::DetailPageDown: detail_scroll_by(ui, kPageRows); break;
    case Action::DetailScrollTop: ui.detail_scroll = 0; break;
    case Action::DetailScrollBottom: ui.detail_scroll = 1 << 20; break;
    case Action::Focus:
      // The zoom follows the focus on purpose: while zoomed, the number keys
      // move the zoomed panel, and unzoomed they just move the focus.
      if (key >= '1' && key <= '5') ui.focus = key - '1';
      break;
  }
}

void apply_escape(UiState& ui, InputResult& result) {
  if (ui.mode == Mode::Detail) {
    ui.mode = Mode::Normal;
  } else if (ui.mode == Mode::Filter) {
    ui.filter = ui.filter_backup;
    ui.mode = Mode::Normal;
  } else if (ui.mode == Mode::Help) {
    ui.mode = Mode::Normal;
  } else if (ui.mode == Mode::Explain) {
    ui.mode = Mode::Normal;
  } else if (ui.zoomed) {
    // Modal overlays close first; in normal mode Esc restores every panel.
    // Unzooming is deliberately one gesture, the same key that opened it.
    ui.zoomed = false;
  }
  result.redraw = true;
}

}  // namespace

InputResult process_pending_escape(UiState& ui, std::string& buffer) {
  InputResult result;
  if (buffer.empty() || buffer.back() != esc::kEscape) return result;
  if (buffer.size() >= 2 && buffer[buffer.size() - 2] == '[') return result;  // CSI in flight
  buffer.pop_back();
  apply_escape(ui, result);
  return result;
}

InputResult process_input(UiState& ui, std::string& buffer) {
  InputResult result;
  std::size_t i = 0;

  while (i < buffer.size()) {
    // Bracketed paste: insert literally, never as keystrokes.
    if (starts_with(buffer, i, esc::kPasteStart)) {
      const auto end = buffer.find(esc::kPasteEnd, i + esc::kPasteStart.size());
      if (end == std::string::npos) break;  // wait for the rest
      insert_text(ui, std::string_view(buffer).substr(i + esc::kPasteStart.size(),
                                                      end - (i + esc::kPasteStart.size())));
      i = end + esc::kPasteEnd.size();
      result.redraw = true;
      continue;
    }

    if (buffer[i] == esc::kEscape) {
      if (starts_with(buffer, i, esc::kCsi)) {
        if (i + 2 < buffer.size() && buffer[i + 2] == '<') {
          const auto end = buffer.find_first_of("Mm", i + 3);
          if (end == std::string::npos) break;
          consume_mouse(ui, std::string_view(buffer).substr(i, end - i + 1), result);
          i = end + 1;
          continue;
        }
        const auto end = buffer.find_first_of("ABCD~", i + 2);
        if (end == std::string::npos) break;
        const char code = buffer[end];
        switch (code) {
          case 'A': scroll_active(ui, -1); break;
          case 'B': scroll_active(ui, 1); break;
          case '~':
            // CSI 5~ / CSI 6~ are page up / page down; anything else is ignored.
            if (end >= i + 3 && buffer[end - 1] == '5') scroll_active(ui, -kPageRows);
            if (end >= i + 3 && buffer[end - 1] == '6') scroll_active(ui, kPageRows);
            break;
          default: break;
        }
        result.redraw = true;
        i = end + 1;
        continue;
      }
      if (i + 1 >= buffer.size()) break;  // incomplete lone escape
      apply_escape(ui, result);
      i += 1;
      continue;
    }

    const char c = buffer[i++];
    if (const auto action = lookup_binding(ui.mode, c); action.has_value()) {
      apply(ui, *action, c, result);
      continue;
    }
    if (ui.mode == Mode::Filter && static_cast<unsigned char>(c) >= 0x20) {
      ui.filter.push_back(c);
      result.redraw = true;
    }
  }

  buffer.erase(0, i);
  return result;
}

}  // namespace vt
