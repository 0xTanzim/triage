#include <string>

#include "app/input.hpp"
#include "harness.hpp"

using namespace vt;

namespace {

UiState with_regions() {
  UiState ui;
  ui.regions = {PanelRegion{PanelId::Header, -1, Box{0, 0, 80, 1}},
                PanelRegion{PanelId::Cpu, 0, Box{0, 1, 80, 6}},
                PanelRegion{PanelId::Memory, 1, Box{0, 7, 80, 3}},
                PanelRegion{PanelId::Disk, 2, Box{0, 10, 80, 4}},
                PanelRegion{PanelId::Network, 3, Box{0, 14, 80, 3}},
                PanelRegion{PanelId::Processes, 4, Box{0, 17, 80, 10}},
                PanelRegion{PanelId::Footer, -1, Box{0, 27, 80, 1}}};
  return ui;
}

}  // namespace

VT_TEST(q_quits_in_normal_mode) {
  UiState ui;
  std::string buffer = "q";
  const auto result = process_input(ui, buffer);
  VT_CHECK(result.quit);
  VT_CHECK(buffer.empty());
}

VT_TEST(q_is_text_in_filter_mode) {
  UiState ui;
  ui.mode = Mode::Filter;
  std::string buffer = "q";
  const auto result = process_input(ui, buffer);
  VT_CHECK(!result.quit);
  VT_CHECK_EQ(ui.filter, std::string{"q"});
}

VT_TEST(escape_cancels_the_filter_and_restores_it) {
  UiState ui;
  ui.filter = "abc";
  std::string buffer = "/";
  (void)process_input(ui, buffer);  // opens the filter, remembers "abc"
  buffer = "d";
  (void)process_input(ui, buffer);
  VT_CHECK_EQ(ui.filter, std::string{"abcd"});
  buffer = "\x1b";
  const auto result = process_pending_escape(ui, buffer);
  VT_CHECK(!result.quit);
  VT_CHECK(ui.mode == Mode::Normal);
  VT_CHECK_EQ(ui.filter, std::string{"abc"});  // cancel restores the old filter
}

VT_TEST(enter_keeps_the_edited_filter) {
  UiState ui;
  ui.filter = "ab";
  std::string buffer = "/";
  (void)process_input(ui, buffer);
  buffer = "c\r";
  (void)process_input(ui, buffer);
  VT_CHECK(ui.mode == Mode::Normal);
  VT_CHECK_EQ(ui.filter, std::string{"abc"});
}

VT_TEST(backspace_erases_one_character) {
  UiState ui;
  ui.mode = Mode::Filter;
  ui.filter = "abc";
  std::string buffer = "\x7f";
  (void)process_input(ui, buffer);
  VT_CHECK_EQ(ui.filter, std::string{"ab"});
}

VT_TEST(bracketed_paste_never_triggers_actions) {
  UiState ui;
  ui.mode = Mode::Filter;
  std::string buffer = "\x1b[200~q p s\x1b[201~";
  const auto result = process_input(ui, buffer);
  VT_CHECK(!result.quit);
  VT_CHECK(ui.mode == Mode::Filter);
  VT_CHECK_EQ(ui.filter, std::string{"q p s"});
}

VT_TEST(sort_cycles_every_column) {
  UiState ui;
  std::string buffer;
  buffer = "s";
  (void)process_input(ui, buffer);
  VT_CHECK(ui.sort_column == SortColumn::Memory);
  VT_CHECK(ui.descending);
  buffer = "s";
  (void)process_input(ui, buffer);
  VT_CHECK(ui.sort_column == SortColumn::Pid);
  VT_CHECK(!ui.descending);
  for (int i = 0; i < 5; ++i) {
    buffer = "s";
    (void)process_input(ui, buffer);
  }
  VT_CHECK(ui.sort_column == SortColumn::Cpu);  // full cycle returns home
}

VT_TEST(reverse_flips_direction_without_changing_column) {
  UiState ui;
  std::string buffer = "r";
  (void)process_input(ui, buffer);
  VT_CHECK(ui.sort_column == SortColumn::Cpu);
  VT_CHECK(!ui.descending);
  buffer = "r";
  (void)process_input(ui, buffer);
  VT_CHECK(ui.descending);
}

VT_TEST(pause_toggles) {
  UiState ui;
  std::string buffer = "p";
  (void)process_input(ui, buffer);
  VT_CHECK(ui.paused);
  buffer = "p";
  (void)process_input(ui, buffer);
  VT_CHECK(!ui.paused);
}

VT_TEST(scroll_never_goes_negative) {
  UiState ui;
  std::string buffer = "kkkk";
  (void)process_input(ui, buffer);
  VT_CHECK_EQ(ui.scroll, 0);
  buffer = "jjj";
  (void)process_input(ui, buffer);
  VT_CHECK_EQ(ui.scroll, 3);
}

VT_TEST(page_and_home_keys_move_further) {
  UiState ui;
  std::string buffer = "d";
  (void)process_input(ui, buffer);
  VT_CHECK_EQ(ui.scroll, 10);
  buffer = "u";
  (void)process_input(ui, buffer);
  VT_CHECK_EQ(ui.scroll, 0);
  buffer = "G";
  (void)process_input(ui, buffer);
  VT_CHECK(ui.scroll > 0);
  buffer = "g";
  (void)process_input(ui, buffer);
  VT_CHECK_EQ(ui.scroll, 0);
}

VT_TEST(help_mode_closes_without_quitting) {
  UiState ui;
  std::string buffer = "?";
  (void)process_input(ui, buffer);
  VT_CHECK(ui.mode == Mode::Help);
  buffer = "q";
  const auto result = process_input(ui, buffer);
  VT_CHECK(!result.quit);
  VT_CHECK(ui.mode == Mode::Normal);
}

VT_TEST(help_closes_on_escape) {
  UiState ui;
  ui.mode = Mode::Help;
  std::string buffer = "\x1b";
  (void)process_input(ui, buffer);  // waits: could be the start of a sequence
  VT_CHECK(ui.mode == Mode::Help);
  (void)process_pending_escape(ui, buffer);
  VT_CHECK(ui.mode == Mode::Normal);
}

VT_TEST(a_lone_escape_is_not_flushed_while_a_sequence_is_in_flight) {
  UiState ui;
  ui.mode = Mode::Help;
  std::string buffer = "\x1b[";
  (void)process_pending_escape(ui, buffer);
  VT_CHECK(ui.mode == Mode::Help);
  VT_CHECK_EQ(buffer, std::string{"\x1b["});
}

VT_TEST(incomplete_escape_is_retained_for_the_next_read) {
  UiState ui;
  std::string buffer = "\x1b[";
  (void)process_input(ui, buffer);
  VT_CHECK_EQ(buffer, std::string{"\x1b["});
  buffer.append("A");
  (void)process_input(ui, buffer);
  VT_CHECK(buffer.empty());
}

VT_TEST(mouse_wheel_scrolls_only_over_the_process_panel) {
  UiState ui = with_regions();
  std::string buffer = "\x1b[<65;10;20M";  // row 20 is inside the process panel
  const auto result = process_input(ui, buffer);
  VT_CHECK(result.redraw);
  VT_CHECK_EQ(ui.scroll, 3);

  ui.scroll = 0;
  buffer = "\x1b[<65;10;3M";  // row 3 is the CPU panel
  (void)process_input(ui, buffer);
  VT_CHECK_EQ(ui.scroll, 0);
}

VT_TEST(mouse_click_focuses_panel_under_cursor) {
  UiState ui = with_regions();
  std::string buffer = "\x1b[<0;5;9M";  // row 9 is inside the memory panel
  (void)process_input(ui, buffer);
  VT_CHECK_EQ(ui.focus, 1);
}

VT_TEST(mouse_release_does_not_change_focus) {
  UiState ui = with_regions();
  std::string buffer = "\x1b[<0;5;9m";  // release
  (void)process_input(ui, buffer);
  VT_CHECK_EQ(ui.focus, 0);
}

VT_TEST(mouse_click_on_a_header_sorts_by_that_column) {
  UiState ui = with_regions();
  // Process panel starts at y 17, so its heading is y 18; the table starts at
  // x 2. Offset 2..8 is PID, 10..19 USER, 21..26 CPU%, 28..35 MEM.
  const std::string user_header = "\x1b[<0;12;19M";
  std::string buffer = user_header;
  (void)process_input(ui, buffer);
  VT_CHECK(ui.sort_column == SortColumn::User);
  VT_CHECK(!ui.descending);

  buffer = user_header;  // clicking the active column flips the direction
  (void)process_input(ui, buffer);
  VT_CHECK(ui.sort_column == SortColumn::User);
  VT_CHECK(ui.descending);
}

VT_TEST(number_keys_focus_panels) {
  UiState ui;
  std::string buffer = "5";
  const auto result = process_input(ui, buffer);
  VT_CHECK_EQ(ui.focus, 4);
  VT_CHECK(result.redraw);
}

VT_TEST(arrow_keys_scroll) {
  UiState ui;
  std::string buffer = "\x1b[B\x1b[B\x1b[A";
  (void)process_input(ui, buffer);
  VT_CHECK_EQ(ui.scroll, 1);
}

VT_TEST(every_help_line_comes_from_the_binding_table) {
  const auto text = help_text();
  // The gesture block repeats a few words on purpose ("Ctrl-C quit"); the
  // binding rows themselves must list each action once, alias keys collapsed.
  const std::string actions(std::string(text).substr(0, text.find("GESTURES")));
  const auto occurrences = [&actions](std::string_view needle) {
    int count = 0;
    for (auto pos = actions.find(needle); pos != std::string_view::npos;
         pos = actions.find(needle, pos + needle.size())) {
      ++count;
    }
    return count;
  };
  for (const auto& binding : bindings()) {
    VT_CHECK_EQ(occurrences(binding.help), 1);
  }
}

VT_TEST(help_groups_the_actions_by_mode) {
  const std::string text(help_text());
  std::size_t previous = std::string::npos;
  for (const std::string_view heading : {"NORMAL", "FILTER", "HELP", "EXPLAIN", "DETAIL",
                                         "GESTURES"}) {
    const std::size_t found = text.find(std::string(heading) + "\n");
    VT_CHECK(found != std::string::npos);
    VT_CHECK(previous == std::string::npos || found > previous);  // documented order
    previous = found;
  }
  // Alias keys collapse to the canonical gesture, and the border — not the
  // text — titles the view.
  VT_CHECK(text.find("Enter  apply the filter") != std::string::npos);
  VT_CHECK(text.find("Backspace  erase the last character") != std::string::npos);
  VT_CHECK(text.find("KEYS") == std::string::npos);
}

VT_TEST(enter_opens_detail_only_when_the_cpu_panel_is_focused) {
  UiState ui;
  std::string buffer = "\r";
  (void)process_input(ui, buffer);
  VT_CHECK(ui.mode == Mode::Detail);

  UiState elsewhere;
  elsewhere.focus = 1;
  buffer = "\r";
  (void)process_input(elsewhere, buffer);
  VT_CHECK(elsewhere.mode == Mode::Normal);
}

VT_TEST(detail_closes_without_quitting_and_keeps_its_own_scroll) {
  UiState ui;
  std::string buffer = "\r";
  (void)process_input(ui, buffer);
  buffer = "jjd";
  (void)process_input(ui, buffer);
  VT_CHECK_EQ(ui.scroll, 0);  // the process list behind the overlay did not move
  VT_CHECK_EQ(ui.detail_scroll, 12);  // 2 rows + one page
  buffer = "g";
  (void)process_input(ui, buffer);
  VT_CHECK_EQ(ui.detail_scroll, 0);
  buffer = "G";
  (void)process_input(ui, buffer);
  VT_CHECK(ui.detail_scroll > 0);

  buffer = "q";
  const auto result = process_input(ui, buffer);
  VT_CHECK(!result.quit);
  VT_CHECK(ui.mode == Mode::Normal);
}

VT_TEST(detail_closes_on_enter_and_escape) {
  UiState ui;
  std::string buffer = "\r";
  (void)process_input(ui, buffer);
  buffer = "\r";
  (void)process_input(ui, buffer);
  VT_CHECK(ui.mode == Mode::Normal);

  buffer = "\r";
  (void)process_input(ui, buffer);
  VT_CHECK(ui.mode == Mode::Detail);
  buffer = "\x1b";
  (void)process_input(ui, buffer);  // could be the start of a sequence
  (void)process_pending_escape(ui, buffer);
  VT_CHECK(ui.mode == Mode::Normal);
}

VT_TEST(mouse_events_are_ignored_in_detail) {
  UiState ui = with_regions();
  ui.mode = Mode::Detail;
  std::string buffer = "\x1b[<0;5;9M";  // would focus memory in Normal
  (void)process_input(ui, buffer);
  VT_CHECK(ui.mode == Mode::Detail);
  VT_CHECK_EQ(ui.focus, 0);
  buffer = "\x1b[<65;10;20M";  // would scroll processes in Normal
  (void)process_input(ui, buffer);
  VT_CHECK_EQ(ui.scroll, 0);
}

VT_TEST(help_lists_the_detail_bindings) {
  const std::string text(help_text());
  VT_CHECK(text.find("inspect every core") != std::string::npos);
  VT_CHECK(text.find("close the core detail") != std::string::npos);
  VT_CHECK(text.find("scroll the core list down") != std::string::npos);
}

// --- panel zoom (ui-shell-and-config) ---------------------------------------

VT_TEST(z_toggles_zoom_on_the_focused_panel) {
  UiState ui;
  std::string buffer = "z";
  (void)process_input(ui, buffer);
  VT_CHECK(ui.zoomed);
  buffer = "z";
  (void)process_input(ui, buffer);
  VT_CHECK(!ui.zoomed);
}

VT_TEST(escape_unzooms_in_normal_mode) {
  UiState ui;
  ui.zoomed = true;
  std::string buffer = "\x1b";
  const auto result = process_pending_escape(ui, buffer);
  VT_CHECK(result.redraw);
  VT_CHECK(!ui.zoomed);
}

VT_TEST(escape_closes_an_overlay_before_unzooming) {
  // Zoom persists beneath an overlay: Esc closes the help first, a second Esc
  // restores the panels.
  UiState ui;
  ui.zoomed = true;
  ui.mode = Mode::Help;
  std::string buffer = "\x1b";
  (void)process_pending_escape(ui, buffer);
  VT_CHECK(ui.mode == Mode::Normal);
  VT_CHECK(ui.zoomed);
  buffer = "\x1b";
  (void)process_pending_escape(ui, buffer);
  VT_CHECK(!ui.zoomed);
}

VT_TEST(number_keys_move_the_zoom_while_zoomed) {
  UiState ui;
  ui.zoomed = true;
  ui.focus = 3;  // network
  std::string buffer = "1";
  (void)process_input(ui, buffer);
  VT_CHECK(ui.zoomed);  // the zoom follows the focus instead of ending
  VT_CHECK_EQ(ui.focus, 0);
}

VT_TEST(filter_and_sort_keep_working_while_zoomed) {
  UiState ui;
  ui.zoomed = true;
  std::string buffer = "/proc";
  (void)process_input(ui, buffer);
  VT_CHECK(ui.zoomed);
  VT_CHECK(ui.mode == Mode::Filter);
  VT_CHECK_EQ(ui.filter, std::string{"proc"});
  buffer = "\r";  // accept the filter
  (void)process_input(ui, buffer);
  VT_CHECK(ui.zoomed);
  VT_CHECK(ui.mode == Mode::Normal);
  buffer = "s";  // sort by the next column
  (void)process_input(ui, buffer);
  VT_CHECK(ui.zoomed);
  VT_CHECK(ui.sort_column != SortColumn::Cpu);
}

VT_TEST(help_lists_the_zoom_key) {
  VT_CHECK(help_text().find("zoom") != std::string_view::npos);
}

// --- explain overlay (explain-overlay) --------------------------------------

VT_TEST(e_opens_the_explain_overlay_from_a_fresh_scroll) {
  UiState ui;
  ui.scroll = 40;
  std::string buffer = "e";
  (void)process_input(ui, buffer);
  VT_CHECK(ui.mode == Mode::Explain);
  VT_CHECK_EQ(ui.scroll, 0);  // fresh content every open
}

VT_TEST(q_closes_the_explain_overlay_without_quitting) {
  UiState ui;
  ui.mode = Mode::Explain;
  std::string buffer = "q";
  const auto result = process_input(ui, buffer);
  VT_CHECK(!result.quit);
  VT_CHECK(ui.mode == Mode::Normal);
}

VT_TEST(escape_closes_the_explain_overlay) {
  UiState ui;
  ui.mode = Mode::Explain;
  std::string buffer = "\x1b";
  (void)process_pending_escape(ui, buffer);
  VT_CHECK(ui.mode == Mode::Normal);
}

VT_TEST(scroll_keys_reach_the_explain_overlay) {
  UiState ui;
  ui.mode = Mode::Explain;
  std::string buffer = "jddG";
  (void)process_input(ui, buffer);
  VT_CHECK(ui.scroll > 0);
  buffer = "g";
  (void)process_input(ui, buffer);
  VT_CHECK_EQ(ui.scroll, 0);
  // Other keys stay inert inside the modal.
  buffer = "srt";
  (void)process_input(ui, buffer);
  VT_CHECK(ui.mode == Mode::Explain);
  VT_CHECK(ui.sort_column == SortColumn::Cpu);
  VT_CHECK_EQ(ui.theme_index, 0);
}

VT_TEST(zoom_persists_beneath_the_explain_overlay) {
  UiState ui;
  ui.zoomed = true;
  std::string buffer = "e";
  (void)process_input(ui, buffer);
  VT_CHECK(ui.mode == Mode::Explain);
  VT_CHECK(ui.zoomed);
  buffer = "\x1b";
  (void)process_pending_escape(ui, buffer);
  VT_CHECK(ui.mode == Mode::Normal);  // the overlay closed first
  VT_CHECK(ui.zoomed);
  buffer = "\x1b";
  (void)process_pending_escape(ui, buffer);
  VT_CHECK(!ui.zoomed);  // the second Esc restores the panels
}

VT_TEST(help_lists_the_explain_key) {
  VT_CHECK(help_text().find("explain this snapshot") != std::string_view::npos);
}
