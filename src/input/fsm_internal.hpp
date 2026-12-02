#pragma once
#include <string>
#include <string_view>
#include <vector>

#include "input/fsm.hpp"

namespace vt::fsm_internal {

inline constexpr int kPageRows = 10;

void freeze_order(CockpitState& state, const Snapshot* shown);
void unlock_order(CockpitState& state);
void set_toast(CockpitState& state, std::string text);
void move_workspace(CockpitState& state, int workspace);
void move_focus(CockpitState& state, const CockpitPlan& plan, int direction);
void switch_lens(CockpitState& state, const Snapshot* shown, int direction);
void cycle_port_lens(CockpitState& state, const Snapshot* shown, int direction);
void cycle_cpu_view(CockpitState& state, int direction);
void cycle_theme(CockpitState& state);
void toggle_replay(CockpitState& state);
bool row_selected(const ProcRow& row, const CockpitState& state, bool port_rows);
void select_row(CockpitState& state, const ProcRow& row, bool port_rows);
const ProcRow* default_port_row(const std::vector<ProcRow>& rows);
void move_process_selection(CockpitState& state, const Snapshot* shown, int delta);
void move_port_selection(CockpitState& state, const Snapshot* shown, int delta);
void toggle_app_expansion(CockpitState& state, const Snapshot* shown, int mode);
int core_position(const CpuSample& cpu, int index);
void move_core_selection(CockpitState& state, const Snapshot* shown, int delta);
void move_disk_io_selection(CockpitState& state, const Snapshot* shown, int delta);
void move_iface_selection(CockpitState& state, const Snapshot* shown, int delta);
void move_vertical(CockpitState& state, const Snapshot* shown, int delta, int page);
void choose_sort(CockpitState& state, SortColumn column);

void clear_signal_dialog(CockpitState& state);
void open_signal_confirm(CockpitState& state, const Snapshot* shown);
bool signal_target_present(const CockpitState& state, const Snapshot* shown);
void focus_culprit(CockpitState& state, const Snapshot* shown);
void run_palette_action(CockpitState& state, const Snapshot* shown, PaletteAction action,
                        InputOutcome& result);
std::vector<const PaletteCommand*> filtered_palette(const std::string& query);
void handle_escape(CockpitState& state, InputOutcome& result);

}  // namespace vt::fsm_internal
