#pragma once
// Pure cockpit construction: snapshot + UI state -> frame. No terminal, no
// clock, no I/O. The monitor owns the event loop and supplies the local clock
// text, so every layout and colour decision is testable as text.
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "core/diagnostics.hpp"
#include "render/frame.hpp"
#include "render/layout.hpp"
#include "sampling/snapshot.hpp"

namespace vt {

enum class PanelId : std::uint8_t {
  Cpu,
  Gpu,
  Memory,
  Disk,
  Network,
  Processes,
  Thermals,
  Ports,      // I/O workspace: listening sockets and ownership
  Topology,   // I/O workspace right card when the host is headless
  Header,
  Footer,
  Canvas,  // "no panel": zoom sentinel and deliberate emptiness
};

enum class Breakpoint : std::uint8_t { XL, MD, SM, XS };
enum class Lens : std::uint8_t { Apps, Containers, Ports, Tree };
enum class CpuView : std::uint8_t { Heatmap, Grid, Table };
enum class Drawer : std::uint8_t { None, Explain, Inspect };
enum class GlyphMode : std::uint8_t { Unicode, Ascii };

// Workloads table sort identities. The renderer, the header click and the
// header arrow all read this one enum.
enum class SortColumn : std::uint8_t { Cpu, Memory, Pid, Name, State, Io, Fds };

struct CockpitState {
  int workspace{1};  // 1 Overview, 2 Workloads, 3 Hardware, 4 I/O & Net
  PanelId focus{PanelId::Processes};
  PanelId zoom{PanelId::Canvas};
  Lens lens{Lens::Apps};
  CpuView cpu_view{CpuView::Heatmap};
  int selected_core{0};
  Pid selected_pid{};
  SortColumn sort{SortColumn::Cpu};
  bool sort_descending{true};
  std::string filter;
  bool filter_prompt{false};
  bool go_pending{false};
  bool help{false};
  bool palette{false};
  std::string palette_query;
  int palette_index{0};
  bool confirm{false};
  Drawer drawer{Drawer::None};
  bool paused{false};
  bool replay{false};
  int replay_ago{0};
  double replay_age_seconds{0.0};  // actual age of the replayed snapshot
  bool baseline{false};
  bool order_locked{false};
  // When navigation starts, the current row order is frozen so rows cannot
  // jump under the cursor while a signal is being considered.
  std::vector<Pid> locked_order;
  bool show_kernel{false};
  bool show_hidden{false};
  int theme_index{0};
  std::string stale;   // sampler age, when the worker is late
  std::string clock;   // local wall clock, supplied by the monitor
  std::string toast;
  std::string signal_target;  // "app (pid)" for the confirmation dialog
  // The exact identity the confirmation dialog was opened for. The signal is
  // sent to this captured pair, never to whatever is selected when the user
  // presses the key.
  Pid signal_pid{};
  std::uint64_t signal_starttime{0};
  bool signal_critical{false};
  Pid inspect_pid{};          // process whose command line is in inspect_command
  std::string inspect_command;
  int overlay_scroll{0};
  std::span<const double> cpu_history{};
};

struct PanelRegion {
  PanelId panel{PanelId::Canvas};
  Box box{};
  int focus{-1};  // index in the cockpit focus order, -1 when not focusable
};

struct CockpitPlan {
  Breakpoint bp{Breakpoint::XL};
  Box topbar{};
  Box triage{};
  Box replay{};
  Box workspace{};
  Box bottom_bar{};  // filter prompt or go-jump helper
  Box footer{};
  bool has_triage{false};
  bool has_replay{false};
  bool has_bottom_bar{false};
  bool show_gpu{false};
  bool show_thermals{false};
  Diagnosis diagnosis;  // computed once per plan/frame
  std::vector<PanelRegion> regions;
};

// One row of the Workloads table. Apps aggregate same-named processes (the
// prototype's "msedge (4)"); the other lenses keep one row per process.
struct ProcRow {
  Pid pid{};
  std::string name;
  std::string user;
  char state{'?'};
  std::optional<double> cpu;  // absent until the rate window exists
  Bytes mem{};
  std::optional<double> io_bps;
  std::optional<int> fds;
  std::optional<int> fd_limit;
  std::string port;
  std::string container;
  int count{1};
  int depth{0};
};

[[nodiscard]] Breakpoint breakpoint_for(int width, int height);
[[nodiscard]] CockpitPlan plan_cockpit(int width, int height, const Snapshot& snapshot,
                                       const CockpitState& state);
[[nodiscard]] Frame build_cockpit(int width, int height, const Snapshot& snapshot,
                                  const CockpitState& state, GlyphMode glyphs,
                                  const Snapshot* baseline = nullptr);
[[nodiscard]] Frame build_cockpit(int width, int height, const Snapshot& snapshot,
                                  const CockpitState& state, GlyphMode glyphs,
                                  const CockpitPlan& plan,
                                  const Snapshot* baseline = nullptr);

// The visible, sorted workload rows. Shared by the renderer and the input
// layer so navigation and drawing always agree on what a "row" is.
[[nodiscard]] std::vector<ProcRow> build_process_rows(const Snapshot& snapshot,
                                                      const CockpitState& state);
// Listening sockets owned by visible processes. Renderer and input share this
// exact list, including the universal filter, so navigation cannot leave the
// panel.
[[nodiscard]] std::vector<ProcRow> build_port_rows(const Snapshot& snapshot,
                                                   const CockpitState& state);
// The viewport the renderer actually drew. Input uses the same result for
// mouse hit-testing, so a click can never resolve a different row than the one
// under the pointer.
struct ProcViewport {
  int first{0};
  int rows{0};
  int selected{-1};
};
[[nodiscard]] ProcViewport process_viewport(const std::vector<ProcRow>& rows, Pid selected,
                                            int area_height);
// Which column a click at `offset` cells into the table header hits.
[[nodiscard]] std::optional<SortColumn> process_sort_column_at(int area_width, int offset,
                                                                    bool with_delta = false);

// Focus helpers. The order matches the prototype: CPU, GPU, Memory, Disk,
// Network, Processes, Thermals, limited to the panels the workspace shows.
[[nodiscard]] std::vector<PanelId> focus_order(const CockpitPlan& plan);
[[nodiscard]] bool panel_focusable(PanelId panel);

// Mouse hit-testing.
[[nodiscard]] const PanelRegion* region_at(const CockpitPlan& plan, int row, int column);

// Help overlay content, generated from the same keymap vocabulary as the
// input state machine. One row per binding, grouped by purpose.
[[nodiscard]] std::string cockpit_help_text();

enum class PaletteAction : std::uint8_t {
  Theme,
  Baseline,
  Replay,
  Explain,
  Inspect,
  Signal,
  Kernel,
  Hidden,
  Quit,
};

struct PaletteCommand {
  PaletteAction action;
  std::string_view label;
  std::string_view hint;
};
[[nodiscard]] std::span<const PaletteCommand> palette_commands();

// The offline evidence lines for the explain drawer.
[[nodiscard]] std::string cockpit_explain_text(const Snapshot& snapshot, bool ascii);

// A terminal this small cannot show the cockpit; the frame states the minimum
// instead of drawing a lie.
inline constexpr int kMinCockpitWidth = 50;
inline constexpr int kMinCockpitHeight = 10;

}  // namespace vt
