#pragma once
// Pure dashboard construction: snapshot + UI state -> frame. No terminal, no
// clock, no I/O, so every layout decision is testable as text.
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "render/frame.hpp"
#include "render/layout.hpp"
#include "sampling/snapshot.hpp"

namespace vt {

// Process table columns, in render order. Sorting is defined over the same
// identities so a header click and the `s` cycle always agree.
enum class SortColumn : std::uint8_t {
  Cpu,
  Memory,
  Pid,
  User,
  Command,
  State,
  Threads,
};

struct ProcessColumn {
  SortColumn sort;
  std::string_view label;
  int width;  // 0 = flexible (command)
};

// Columns that fit a table of `content_width` cells. Wide terminals get extra
// columns rather than wider empty ones.
std::vector<ProcessColumn> process_columns(int content_width);

// Which column, if any, a click at `offset` cells into the table hits.
struct ColumnHit {
  SortColumn column{SortColumn::Cpu};
  bool hit{false};
};
ColumnHit process_column_at(int content_width, int offset);

// Recent receive-rate history for one interface, normalised by the caller
// against the interface's own peak. The sparkline shows the shape of activity;
// the numeric rate on the row stays the authoritative figure.
struct NetSeries {
  std::string_view name;
  std::span<const double> rx;  // 0..1, oldest first
};

// How the renderer draws boxes, sort arrows and unit suffixes. The terminal
// layer decides which one applies; the renderer never looks at capabilities.
enum class GlyphMode : std::uint8_t { Unicode, Ascii };

struct DashboardState {
  std::string mode{"normal"};  // normal | filter | help | detail | explain
  std::string_view help{};     // prebuilt key listing for the help overlay
  std::string_view explain{};  // prebuilt explain lines for the shown snapshot
  std::string filter;
  SortColumn sort_column{SortColumn::Cpu};
  bool descending{true};
  int scroll{0};
  int detail_scroll{0};  // core detail overlay, independent of the process list
  int focus{0};
  bool paused{false};
  std::string paused_at;  // wall clock of the frozen sample
  std::string stale;      // whole-snapshot age, when the sampler is late
  std::string interval;   // active sampling interval, e.g. "1s"
  std::string_view theme_name{"default"};  // active theme, for the footer badge
  bool zoomed{false};                      // one panel spans the interior
  std::span<const double> cpu_history{};
  std::span<const NetSeries> net_history{};
};

inline constexpr int kMinDashboardWidth = 60;
inline constexpr int kMinDashboardHeight = 10;

// From here up, the process table moves into its own tall column and the
// gauges stack on the left.
inline constexpr int kWideLayoutWidth = 110;
inline constexpr int kWideLayoutHeight = 24;

enum class PanelId : std::uint8_t {
  Header,
  Cpu,
  Memory,
  Disk,
  Network,
  Processes,
  Footer,
  Sensors,
  Gpu,
  Environment,
  Canvas,  // deliberate emptiness: not a panel, never focusable or hidden-named
};

// One table for panel identity, focus index and footer name. Adding a panel
// means adding one row here instead of editing a switch, a name array and an
// index separately.
struct PanelSpec {
  PanelId id;
  std::string_view name;
  int focus;  // -1 = not focusable
};

inline constexpr PanelSpec kPanelSpecs[] = {
    {PanelId::Cpu, "cpu", 0},        {PanelId::Memory, "memory", 1},
    {PanelId::Disk, "disk", 2},      {PanelId::Network, "network", 3},
    {PanelId::Processes, "processes", 4},
    // Presentational cards: no focus slot, no number key, no click behaviour.
    {PanelId::Gpu, "gpu", -1},       {PanelId::Environment, "environment", -1},
};

[[nodiscard]] const PanelSpec* panel_for_focus(int focus);

// The `info` section identifier for a dashboard panel, used by `monitor
// --only` and the config `only` key. `system` maps to nothing: the header is
// the frame and always renders, so it is not a panel.
[[nodiscard]] std::optional<PanelId> panel_for_section(std::string_view section);

// Validates a monitor panel selection (the `--only` flag or the config `only`
// key): nullopt when every name maps to a panel, otherwise the message for a
// usage error. The identifiers are the `info` section names except `system`.
[[nodiscard]] std::optional<std::string> validate_panel_selection(
    const std::vector<std::string>& names);

// Which panels the planner may render: everything (limited = false), exactly
// the named panels, or one zoomed panel spanning the interior. Header and
// Footer are never selectable — they are the frame, not panels.
struct PanelSelection {
  bool limited{false};
  std::vector<PanelId> panels{};
  PanelId zoom{PanelId::Header};  // Header doubles as the "no zoom" sentinel
};

struct PanelRegion {
  PanelId panel{PanelId::Header};
  int focus{-1};  // -1 for the header and footer bands
  Box box{};
};

// How the CPU panel spends its bounded content rows. Cells keeps exact values
// while every core fits; Heat is one glyph per core; Summary is the honest
// fallback that carries an explicit hidden count.
enum class CpuViewMode : std::uint8_t { Cells, Heat, Summary };

struct CpuGroup {
  std::string label;  // "S0", "N1", or empty when the set is not grouped
  int begin{0};       // index into CpuLayout::order
  int count{0};
};

struct CpuLayout {
  bool valid{false};
  CpuViewMode mode{CpuViewMode::Summary};
  int columns{1};
  int rows{0};        // content rows, excluding borders and the summary row
  int cell_width{0};
  int tier{0};        // 2 = bar + frequency, 1 = frequency, 0 = percent only
  int shown{0};       // cores represented individually
  int hidden{0};      // cores only counted in the summary
  std::vector<int> order;    // kernel indices in draw order
  std::vector<CpuGroup> groups;
  std::vector<int> busiest;  // summary: up to three busiest indices
};

// Pure policy: choose the widest representation that fits `max_rows` content
// rows in `inner_width` cells. No Snapshot, no Frame, so every boundary is a
// table test.
CpuLayout choose_cpu_layout(int inner_width, int max_rows, const CpuSample& cpu);

struct LayoutPlan {
  std::vector<PanelRegion> regions;
  std::vector<std::string_view> hidden;  // panels dropped for lack of height
  CpuLayout cpu;
};

// Panels are dropped in a fixed priority order when the terminal is short:
// environment and gpu give way first, then sensors; CPU, memory and processes
// are kept; disk and network go next. A selection narrows the candidate set
// before presence gating, and the sacrifice order applies within it; a zoom
// renders exactly one panel across the interior. Excluded panels are never
// named in `hidden` — the footer names only panels dropped for height.
LayoutPlan plan_layout(int width, int height, const Snapshot& snapshot,
                       const PanelSelection& selection);
LayoutPlan plan_layout(int width, int height, const Snapshot& snapshot);

// Whether a context card has anything to say. The planner owns presence: a
// region exists only when its source reports something, so no card is ever
// drawn from an absent metric. Pure, exported for the layout tests.
bool gpu_speaks(const Snapshot& snapshot);
bool environment_speaks(const Snapshot& snapshot);

Frame build_dashboard(int width, int height, const Snapshot& snapshot,
                      const DashboardState& state, GlyphMode glyphs);

// The explain overlay's lines: one block per section stating what the sampler
// actually managed to read — current/absent/down per section with the shared
// reason vocabulary and the source attempted, slow tier ages, the sampling
// window, and the partial gaps (missing rate windows, unreadable or
// out-of-cpuset cores, the frequency source, dropped scans). Pure: built only
// from the snapshot, so the overlay is correct under pause and sampler lag.
[[nodiscard]] std::string explain_text(const Snapshot& snapshot, bool ascii);

// The layout is computed once by the caller (the monitor needs the same plan
// for hit-testing, so planning twice per redraw was wasted work).
Frame build_dashboard(int width, int height, const Snapshot& snapshot,
                      const DashboardState& state, GlyphMode glyphs,
                      const LayoutPlan& plan);

Frame build_too_small(int width, int height, GlyphMode glyphs);

// Convenience for the input layer, which only needs the hit regions.
std::vector<PanelRegion> dashboard_regions(int width, int height, const Snapshot& snapshot);

}  // namespace vt
