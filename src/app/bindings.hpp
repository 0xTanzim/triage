#pragma once
// The binding table is the only place that decides what a key does, and the
// only place the help view reads from. Dispatch and documentation cannot drift.
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace vt {

enum class Mode : std::uint8_t { Normal, Filter, Help, Detail, Explain };

enum class Action : std::uint8_t {
  Quit,
  Pause,
  FilterStart,
  FilterAccept,
  FilterCancel,
  FilterBackspace,
  SortNext,
  SortReverse,
  ThemeToggle,
  ZoomToggle,
  HelpOpen,
  HelpClose,
  ExplainOpen,
  ExplainClose,
  OpenDetail,
  CloseDetail,
  ScrollUp,
  ScrollDown,
  PageUp,
  PageDown,
  ScrollTop,
  ScrollBottom,
  DetailScrollUp,
  DetailScrollDown,
  DetailPageUp,
  DetailPageDown,
  DetailScrollTop,
  DetailScrollBottom,
  Focus,
};

struct Binding {
  std::optional<Mode> mode;  // nullopt means "in every mode"
  char key;
  Action action;
  std::string_view help;
};

inline std::span<const Binding> bindings() {
  static constexpr Binding kTable[] = {
      {Mode::Normal, 'q', Action::Quit, "quit"},
      {Mode::Normal, 'p', Action::Pause, "pause / resume"},
      {Mode::Normal, '/', Action::FilterStart, "filter processes (Enter apply, Esc cancel)"},
      {Mode::Normal, 's', Action::SortNext, "sort by the next column"},
      {Mode::Normal, 'r', Action::SortReverse, "reverse the sort order"},
      {Mode::Normal, 't', Action::ThemeToggle, "cycle theme (default, light, high contrast)"},
      {Mode::Normal, 'z', Action::ZoomToggle, "zoom the focused panel (z or Esc restores)"},
      {Mode::Normal, '?', Action::HelpOpen, "show this help"},
      {Mode::Normal, 'e', Action::ExplainOpen, "explain this snapshot's availability"},
      {Mode::Normal, '\r', Action::OpenDetail, "inspect every core (CPU focus)"},
      {Mode::Normal, '\n', Action::OpenDetail, "inspect every core (CPU focus)"},
      {Mode::Normal, 'j', Action::ScrollDown, "scroll down"},
      {Mode::Normal, 'k', Action::ScrollUp, "scroll up"},
      {Mode::Normal, 'd', Action::PageDown, "page down"},
      {Mode::Normal, 'u', Action::PageUp, "page up"},
      {Mode::Normal, 'g', Action::ScrollTop, "jump to the top"},
      {Mode::Normal, 'G', Action::ScrollBottom, "jump to the end"},
      {Mode::Normal, '1', Action::Focus, "focus the CPU panel"},
      {Mode::Normal, '2', Action::Focus, "focus the memory panel"},
      {Mode::Normal, '3', Action::Focus, "focus the disk panel"},
      {Mode::Normal, '4', Action::Focus, "focus the network panel"},
      {Mode::Normal, '5', Action::Focus, "focus the process panel"},
      {Mode::Filter, '\r', Action::FilterAccept, "apply the filter"},
      {Mode::Filter, '\n', Action::FilterAccept, "apply the filter"},
      {Mode::Filter, 127, Action::FilterBackspace, "erase the last character"},
      {Mode::Filter, 8, Action::FilterBackspace, "erase the last character"},
      {Mode::Help, '?', Action::HelpClose, "close this help"},
      {Mode::Help, 'q', Action::HelpClose, "close this help"},
      {Mode::Help, 'j', Action::ScrollDown, "scroll the help down"},
      {Mode::Help, 'k', Action::ScrollUp, "scroll the help up"},
      {Mode::Help, 'd', Action::PageDown, "page the help down"},
      {Mode::Help, 'u', Action::PageUp, "page the help up"},
      {Mode::Explain, 'q', Action::ExplainClose, "close the explain overlay"},
      {Mode::Explain, 'j', Action::ScrollDown, "scroll the explain overlay down"},
      {Mode::Explain, 'k', Action::ScrollUp, "scroll the explain overlay up"},
      {Mode::Explain, 'd', Action::PageDown, "page the explain overlay down"},
      {Mode::Explain, 'u', Action::PageUp, "page the explain overlay up"},
      {Mode::Explain, 'g', Action::ScrollTop, "jump to the first line"},
      {Mode::Explain, 'G', Action::ScrollBottom, "jump to the last line"},
      {Mode::Detail, '\r', Action::CloseDetail, "close the core detail"},
      {Mode::Detail, '\n', Action::CloseDetail, "close the core detail"},
      {Mode::Detail, 'q', Action::CloseDetail, "close the core detail"},
      {Mode::Detail, 'j', Action::DetailScrollDown, "scroll the core list down"},
      {Mode::Detail, 'k', Action::DetailScrollUp, "scroll the core list up"},
      {Mode::Detail, 'd', Action::DetailPageDown, "page the core list down"},
      {Mode::Detail, 'u', Action::DetailPageUp, "page the core list up"},
      {Mode::Detail, 'g', Action::DetailScrollTop, "jump to the first core"},
      {Mode::Detail, 'G', Action::DetailScrollBottom, "jump to the last core"},
  };
  return kTable;
}

inline std::optional<Action> lookup_binding(Mode mode, char key) {
  for (const auto& binding : bindings()) {
    if (binding.key != key) continue;
    if (binding.mode && *binding.mode != mode) continue;
    return binding.action;
  }
  return std::nullopt;
}

// Human-readable key name for the help view.
inline std::string key_name(char key) {
  switch (key) {
    case '\r':
    case '\n': return "Enter";
    case 127:
    case 8: return "Backspace";
    default: return std::string(1, key);
  }
}

// Generated from bindings(), plus the gestures that are escape sequences or
// mouse events and therefore cannot live in a (mode, char) table.
//
// One row per action per mode: alias keys (CR/LF for apply, both backspace
// bytes, `?`/`q` for closing help) collapse into their first key, and the rows
// are grouped under the mode they apply in rather than interleaved. The panel
// border already titles the view, so no interior "KEYS" heading is repeated.
//
// The text is immutable for the life of the process, so it is built once into
// a function-local static and handed out as a view. Returning an owning string
// let callers do `state.help = help_text();` — the view outlived the temporary
// and the dashboard read freed memory. The return type now makes that
// impossible to write.
inline std::string_view help_text() {
  static const std::string text = [] {
    std::string out;
    const auto add_mode = [&out](std::string_view heading, Mode mode) {
      std::optional<Action> previous_action;
      std::string_view previous_help;
      for (const auto& binding : bindings()) {
        if (!binding.mode || *binding.mode != mode) continue;
        // Keys that alias the same action with the same wording are one row;
        // parameterised keys (1-5 focus) keep their own rows.
        if (previous_action.has_value() && *previous_action == binding.action &&
            previous_help == binding.help) {
          continue;
        }
        if (!previous_action.has_value()) {
          if (!out.empty()) out += '\n';
          out += heading;
          out += '\n';
        }
        out += "  ";
        out += key_name(binding.key);
        out += "  ";
        out += binding.help;
        out += '\n';
        previous_action = binding.action;
        previous_help = binding.help;
      }
    };
    add_mode("NORMAL", Mode::Normal);
    add_mode("FILTER", Mode::Filter);
    add_mode("HELP", Mode::Help);
    add_mode("EXPLAIN", Mode::Explain);
    add_mode("DETAIL", Mode::Detail);
    if (!out.empty()) out += '\n';
    out += "GESTURES\n";
    out += "  Esc  close the detail, filter or help\n";
    out += "  up/down  scroll one row\n";
    out += "  wheel  scroll the process list\n";
    out += "  click  focus a panel; the process header sorts a column\n";
    out += "  Ctrl-C  quit\n";
    return out;
  }();
  return text;
}

}  // namespace vt
