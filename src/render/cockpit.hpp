#pragma once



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
  Ports,
  Topology,
  Header,
  Footer,
  Canvas,
};

enum class Breakpoint : std::uint8_t { XL, MD, SM, XS };
enum class Lens : std::uint8_t { Apps, Services, Containers, Ports, Tree };


enum class PortLens : std::uint8_t { Dev, Exposed, All, Conns, Ifaces };
enum class CpuView : std::uint8_t { Heatmap, Grid, Table };



struct ProcTarget {
  Pid pid{};
  std::uint64_t starttime{0};
  std::string name;
};
enum class Drawer : std::uint8_t { None, Explain, Inspect };
enum class GlyphMode : std::uint8_t { Unicode, Ascii };



enum class SortColumn : std::uint8_t { Cpu, Memory, Pid, Name, State, Io, Fds };

struct CockpitState {
  int workspace{1};
  PanelId focus{PanelId::Processes};
  PanelId zoom{PanelId::Canvas};
  Lens lens{Lens::Apps};
  CpuView cpu_view{CpuView::Heatmap};
  int selected_core{0};
  Pid selected_pid{};
  Pid saved_proc_pid{};


  std::uint16_t selected_port{0};
  bool selected_udp{false};
  PortLens port_lens{PortLens::Dev};

  Pid selected_io_pid{};
  int selected_iface{0};
  Pid selected_gpu_pid{};
  int selected_sensor{0};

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
  double replay_age_seconds{0.0};
  bool baseline{false};
  bool order_locked{false};


  std::vector<Pid> locked_order;
  bool show_kernel{false};
  bool show_hidden{false};
  int theme_index{0};
  std::string stale;
  std::string clock;
  std::string toast;
  std::string signal_target;



  Pid signal_pid{};
  std::uint64_t signal_starttime{0};
  bool signal_critical{false};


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


  std::uint16_t signal_port{0};
  bool signal_udp{false};


  std::uint16_t pending_free_port{0};
  bool pending_free_udp{false};
  Pid inspect_pid{};
  std::uint64_t inspect_starttime{0};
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
  int focus{-1};
};

struct CockpitPlan {
  Breakpoint bp{Breakpoint::XL};
  Box topbar{};
  Box triage{};
  Box replay{};
  Box workspace{};
  Box bottom_bar{};
  Box footer{};
  bool has_triage{false};
  bool has_replay{false};
  bool has_bottom_bar{false};
  bool show_gpu{false};
  bool show_thermals{false};
  Diagnosis diagnosis;
  std::vector<PanelRegion> regions;
};



struct ProcRow {
  Pid pid{};
  std::string name;
  std::string user;
  char state{'?'};
  std::optional<double> cpu;
  Bytes mem{};
  std::optional<double> io_bps;
  std::optional<int> fds;
  std::optional<int> fd_limit;
  double worst_fd_ratio{-1.0};
  bool fd_grouped{false};
  std::string port;
  std::uint16_t port_number{0};
  bool udp{false};

  std::string bind;
  std::string cwd;
  std::string parent;
  std::shared_ptr<const std::string> service;
  int sockets{1};
  int established{0};
  int time_wait{0};
  int close_wait{0};
  bool bind_any{false};
  bool hidden_default{false};
  std::uint64_t starttime{0};
  std::shared_ptr<const std::string> container;
  int count{1};
  int depth{0};


  bool has_children{false};
  bool expanded{false};
  bool child{false};
  bool last_child{false};
  std::uint32_t ancestor_last_mask{0};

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



[[nodiscard]] std::vector<ProcRow> build_process_rows(const Snapshot& snapshot,
                                                      const CockpitState& state);



[[nodiscard]] std::vector<ProcRow> build_port_rows(const Snapshot& snapshot,
                                                   const CockpitState& state);
[[nodiscard]] const std::vector<ProcRow>& cached_workload_rows(const Snapshot& snapshot,
                                                               const CockpitState& state,
                                                               bool ports_panel,
                                                               CockpitModelCache& cache);



[[nodiscard]] std::vector<const NetSample*> visible_interfaces(const Snapshot& snapshot,
                                                               const CockpitState& state);
[[nodiscard]] std::vector<const ProcessSample*> build_io_culprits(
    const Snapshot& snapshot, const CockpitState& state);



struct ProcViewport {
  int first{0};
  int rows{0};
  int selected{-1};
};
[[nodiscard]] ProcViewport process_viewport(const std::vector<ProcRow>& rows, Pid selected,
                                            int area_height);

[[nodiscard]] std::optional<SortColumn> process_sort_column_at(int area_width, int offset,
                                                                    bool with_delta = false);



[[nodiscard]] std::vector<PanelId> focus_order(const CockpitPlan& plan);
[[nodiscard]] bool panel_focusable(PanelId panel);


[[nodiscard]] const PanelRegion* region_at(const CockpitPlan& plan, int row, int column);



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


[[nodiscard]] std::string cockpit_explain_text(const Snapshot& snapshot, bool ascii);



inline constexpr int kMinCockpitWidth = 50;
inline constexpr int kMinCockpitHeight = 10;

}
