#pragma once
// Pure cockpit construction: snapshot + UI state -> frame. No terminal, no
// clock, no I/O. The monitor owns the event loop and supplies the local clock
// text, so every layout and colour decision is testable as text.
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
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
enum class Lens : std::uint8_t { Apps, Services, Containers, Ports, Tree };
// [4] I/O & Net right panel. Dev is the default: OS plumbing and ephemeral
// IDE/IPC sockets are hidden until the operator asks for them.
enum class PortLens : std::uint8_t { Dev, Exposed, All, Conns, Ifaces };
enum class CpuView : std::uint8_t { Heatmap, Grid, Table };

// One captured signal target. Identity is frozen when the confirmation opens;
// the monitor re-verifies every pair before delivering.
struct ProcTarget {
  Pid pid{};
  std::uint64_t starttime{0};
  std::string name;
};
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
  Pid saved_proc_pid{};
  // A process can own several listening sockets. The port number distinguishes
  // two rows with the same PID so navigation cannot stick on the first one.
  std::uint16_t selected_port{0};
  bool selected_udp{false};
  PortLens port_lens{PortLens::Dev};
  // [4] storage panel: active-I/O culprit cursor and Ifaces cursor.
  Pid selected_io_pid{};
  int selected_iface{0};
  Pid selected_gpu_pid{};
  int selected_sensor{0};
  // Apps lens: group names whose child PIDs are expanded.
  std::vector<std::string> expanded_apps;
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
  // Smart Free Port dialog. The tree is the recommended target set; the owner
  // pair is kept so "kill PID only" can be offered without rebuilding it.
  bool signal_free_port{false};
  bool signal_managed{false};
  bool signal_override_only{false};
  std::vector<ProcTarget> signal_tree;
  Pid signal_owner_pid{};
  std::uint64_t signal_owner_starttime{0};
  std::string signal_owner;
  std::string signal_parent;
  std::string signal_project;
  std::string signal_stop_command;
  int signal_children{0};
  // The port identity captured when the Smart Free dialog opened. The request
  // must name the socket the user confirmed, not whatever is selected later.
  std::uint16_t signal_port{0};
  bool signal_udp{false};
  // Set after a Smart Free action; the monitor re-checks the port on the next
  // snapshots and clears it with an honest freed/still-held toast.
  std::uint16_t pending_free_port{0};
  bool pending_free_udp{false};
  Pid inspect_pid{};          // process whose command line is in inspect_command
  std::uint64_t inspect_starttime{0};  // distinguishes a recycled PID
  std::string inspect_command;
  std::string inspect_cwd;
  int overlay_scroll{0};
  std::span<const double> cpu_history{};
  std::span<const double> net_rx_history{};
  std::span<const double> net_tx_history{};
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
  double worst_fd_ratio{-1.0};
  bool fd_grouped{false};
  std::string port;            // primary listening port tag (":3000")
  std::uint16_t port_number{0};  // 0 for process rows
  bool udp{false};             // port rows only
  // Port table context. Empty on process rows.
  std::string bind;            // "local", "0.0.0.0 *", or a LAN address
  std::string cwd;             // owner project directory, already ~-shortened
  std::string parent;          // owner/parent label ("← npm run dev (+2)")
  std::string service;         // systemd unit / container label
  int sockets{1};              // identical sockets merged into this row
  int established{0};
  int time_wait{0};
  int close_wait{0};
  bool bind_any{false};
  bool hidden_default{false};  // Dev lens hides it unless a/all/search
  std::uint64_t starttime{0};
  std::string container;
  int count{1};
  int depth{0};
  // Apps lens: a group row with children, whether it is expanded, and a child
  // row under it. Tree lens: the connector shape is derived from these.
  bool has_children{false};
  bool expanded{false};
  bool child{false};
  bool last_child{false};
  std::uint32_t ancestor_last_mask{0};
  // Containers lens: cgroup memory.current / memory.max and CPU throttling.
  std::optional<double> limit_percent;
  std::optional<double> throttle_percent;
  bool container_row{false};
};
static_assert(std::is_nothrow_move_constructible_v<ProcRow>);

[[nodiscard]] std::string_view lens_name(Lens lens);
[[nodiscard]] std::string_view port_lens_name(PortLens lens);

struct CockpitModelCache {
  const Snapshot* snapshot_ptr{nullptr};
  std::chrono::steady_clock::time_point snapshot_at{};
  bool ports_panel{false};
  int workspace{1};
  Lens lens{Lens::Apps};
  PortLens port_lens{PortLens::Dev};
  SortColumn sort{SortColumn::Cpu};
  bool sort_descending{true};
  bool show_kernel{false};
  bool show_hidden{false};
  bool order_locked{false};
  std::string filter;
  std::vector<std::string> expanded_apps;
  std::vector<Pid> locked_order;
  std::vector<ProcRow> rows;
  bool valid{false};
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
void build_cockpit_into(Frame& target, int width, int height, const Snapshot& snapshot,
                        const CockpitState& state, GlyphMode glyphs,
                        const CockpitPlan& plan, const Snapshot* baseline = nullptr,
                        CockpitModelCache* cache = nullptr);
void patch_cockpit_topbar(Frame& frame, const CockpitPlan& plan, const Snapshot& snapshot,
                          const CockpitState& state, GlyphMode glyphs);

// The visible, sorted workload rows. Shared by the renderer and the input
// layer so navigation and drawing always agree on what a "row" is.
[[nodiscard]] std::vector<ProcRow> build_process_rows(const Snapshot& snapshot,
                                                      const CockpitState& state);
// Listening sockets owned by visible processes. Renderer and input share this
// exact list, including the universal filter, so navigation cannot leave the
// panel.
[[nodiscard]] std::vector<ProcRow> build_port_rows(const Snapshot& snapshot,
                                                   const CockpitState& state);
[[nodiscard]] const std::vector<ProcRow>& cached_workload_rows(const Snapshot& snapshot,
                                                               const CockpitState& state,
                                                               bool ports_panel,
                                                               CockpitModelCache& cache);
// [4] Ifaces lens and the Disk I/O culprit table. Both are shared by the
// renderer and the input layer so a click/key cannot resolve a different row
// than the one under the cursor.
[[nodiscard]] std::vector<const NetSample*> visible_interfaces(const Snapshot& snapshot,
                                                               const CockpitState& state);
[[nodiscard]] std::vector<const ProcessSample*> build_io_culprits(
    const Snapshot& snapshot, const CockpitState& state);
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
