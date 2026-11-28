#pragma once
// Pure dashboard construction: snapshot + UI state -> frame. No terminal, no
// clock, no I/O, so every layout decision is testable as text.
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
  std::string mode{"normal"};  // normal | filter | help
  std::string_view help{};     // prebuilt key listing for the help overlay
  std::string filter;
  SortColumn sort_column{SortColumn::Cpu};
  bool descending{true};
  int scroll{0};
  int focus{0};
  bool paused{false};
  std::string paused_at;  // wall clock of the frozen sample
  std::string stale;      // whole-snapshot age, when the sampler is late
  std::string interval;   // active sampling interval, e.g. "1s"
  std::string_view theme_name{"default"};  // active theme, for the footer badge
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
};

[[nodiscard]] const PanelSpec* panel_for_focus(int focus);

struct PanelRegion {
  PanelId panel{PanelId::Header};
  int focus{-1};  // -1 for the header and footer bands
  Box box{};
};

struct LayoutPlan {
  std::vector<PanelRegion> regions;
  std::vector<std::string_view> hidden;  // panels dropped for lack of height
};

// Panels are dropped in a fixed priority order when the terminal is short:
// CPU, memory and processes are kept; disk and network go first.
LayoutPlan plan_layout(int width, int height, const Snapshot& snapshot);

Frame build_dashboard(int width, int height, const Snapshot& snapshot,
                      const DashboardState& state, GlyphMode glyphs);

// The layout is computed once by the caller (the monitor needs the same plan
// for hit-testing, so planning twice per redraw was wasted work).
Frame build_dashboard(int width, int height, const Snapshot& snapshot,
                      const DashboardState& state, GlyphMode glyphs,
                      const LayoutPlan& plan);

Frame build_too_small(int width, int height, GlyphMode glyphs);

// Convenience for the input layer, which only needs the hit regions.
std::vector<PanelRegion> dashboard_regions(int width, int height, const Snapshot& snapshot);

}  // namespace vt
