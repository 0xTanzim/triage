#pragma once
#include <initializer_list>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "render/cockpit.hpp"

namespace vt::render_internal {

inline constexpr int kPanelGap = 1;

bool is_ascii(GlyphMode glyphs);
std::string_view corner_tl(bool ascii);
std::string_view corner_tr(bool ascii);
std::string_view corner_bl(bool ascii);
std::string_view corner_br(bool ascii);
std::string_view line_h(bool ascii);
std::string_view line_v(bool ascii);
std::string_view dash(bool ascii);
std::string_view dot(bool ascii);
std::string_view arrow_down(bool ascii);
std::string_view arrow_up(bool ascii);
std::string_view bullet(bool ascii);

Style make_style(ColorRole fg, ColorRole bg = ColorRole::Panel, bool bold = false);
int clamp_int(int value, int low, int high);
std::string ascii_fold(std::string_view text);
std::string clip_text(std::string_view text, int width, bool ascii);
std::string clip_middle(std::string_view text, int width, bool ascii);
bool plain_ascii(std::string_view text);
void put(Frame& frame, int x, int y, int max_width, std::string_view text, Style style, bool ascii);
void put_right(Frame& frame, int x, int y, int width, std::string_view text, Style style, bool ascii);

struct Pen {
  Frame& frame;
  int x{0};
  int y{0};
  int end{0};
  int col{0};
  bool ascii{false};

  Pen(Frame& f, int x0, int y0, int width, bool ascii_mode);
  void add(std::string_view text, Style style);
  void right(std::string_view text, Style style);
};

struct PanelContent {
  int x{0};
  int y{0};
  int w{0};
  int h{0};
};

PanelContent draw_panel(Frame& frame, const Box& box, std::string_view title,
                        std::string_view meta, bool focused, bool ascii);
void draw_bar(Frame& frame, int x, int y, int length, double fraction, ColorRole fill, bool ascii);
void draw_split_bar(Frame& frame, int x, int y, int length, double used_fraction,
                    double cache_fraction, bool ascii);
void draw_meter(Frame& frame, int x, int y, int length, double fraction, ColorRole fill, bool ascii,
                ColorRole bg = ColorRole::Panel);
void draw_split_meter(Frame& frame, int x, int y, int length, double used_fraction,
                      double cache_fraction, bool ascii);
void draw_rule(Frame& frame, int x, int y, int width, bool ascii, std::string_view label = {});
ColorRole severity_role(double percent);
ColorRole cpu_color(double percent);
std::string fmt_compact_bytes(std::uint64_t bytes);
std::string fmt_rate(std::optional<double> bytes_per_sec, bool ascii);
std::string fmt_percent(std::optional<double> percent, bool ascii);
std::string fmt_replay_age(double seconds);
std::string fmt_temp(std::optional<double> celsius, bool ascii);
std::string fmt_ghz(std::optional<double> mhz, bool ascii);
std::string fmt_uptime(double seconds);
std::string short_cpu_model(std::string_view model);
int core_grid_rows(const CpuSample& cpu, int panel_width);
std::string pad_core(int index, int total);
std::string proc_state(const ProcessSample& process);
ColorRole state_color(char state);
std::string cpu_state_text(char state, bool ascii);
std::string fmt_ratio(int used, int limit, bool ascii);
std::string fmt_fd_ratio(std::optional<int> fds, std::optional<int> limit, bool ascii);
std::string pad_field(std::string_view text, int width, bool ascii);

struct ProcColumnLayout {
  bool show_io{false};
  bool show_fds{false};
  bool show_delta{false};
  int name_width{8};
};
ProcColumnLayout proc_columns(int area_width, bool with_delta);
std::vector<Box> split_columns(const Box& area, std::initializer_list<int> weights);
std::vector<Box> split_stacked(const Box& area, std::initializer_list<int> heights);
std::vector<std::string> wrap_text(std::string_view text, int width);
int panel_focus_index(PanelId panel);

std::string mounts_text(const DiskSample& disk);
std::string fmt_iops(std::optional<double> iops, bool ascii);
std::string fmt_latency(std::optional<double> ms, bool ascii);
std::string device_short(std::string_view device);

bool port_matches(const PortSample& port, std::string_view query);
std::string port_bind_label(const PortSample& port);

void draw_topbar(Frame& frame, const Box& box, const Snapshot& snapshot,
                 const CockpitState& state, const Diagnosis& diagnosis, bool ascii);
void draw_triage_bar(Frame& frame, const Box& box, const Diagnosis& diagnosis, bool ascii);
void draw_replay_bar(Frame& frame, const Box& box, const CockpitState& state, bool ascii);
void draw_footer(Frame& frame, const Box& box, const CockpitState& state, bool ascii);
void draw_xs_summary(Frame& frame, const Box& box, const Snapshot& snapshot, bool ascii);

void render_cpu(Frame& frame, const Box& box, const Snapshot& snapshot, const CockpitState& state,
                bool ascii, const Snapshot* baseline);
void render_gpu(Frame& frame, const Box& box, const Snapshot& snapshot, const CockpitState& state,
                bool ascii);
void render_memory(Frame& frame, const Box& box, const Snapshot& snapshot,
                   const CockpitState& state, bool ascii, const Snapshot* baseline);
void render_disk(Frame& frame, const Box& box, const Snapshot& snapshot,
                 const CockpitState& state, bool ascii);
void render_network(Frame& frame, const Box& box, const Snapshot& snapshot,
                    const CockpitState& state, bool ascii);
void render_thermals(Frame& frame, const Box& box, const Snapshot& snapshot,
                     const CockpitState& state, bool ascii);
void render_port_table(Frame& frame, const PanelContent& area, const std::vector<ProcRow>& rows,
                       const CockpitState& state, bool ascii);
void render_ifaces(Frame& frame, const PanelContent& area, const Snapshot& snapshot,
                   const CockpitState& state, bool ascii);
void render_connections(Frame& frame, const PanelContent& area, const Snapshot& snapshot,
                        const CockpitState& state, bool ascii);
void render_processes(Frame& frame, const Box& box, const Snapshot& snapshot,
                      const CockpitState& state, bool ascii, bool ports_panel,
                      const Snapshot* baseline, CockpitModelCache* cache = nullptr);
void render_topology(Frame& frame, const Box& box, const Snapshot& snapshot, bool ascii);
void render_sensor_matrix(Frame& frame, const Box& box, const Snapshot& snapshot,
                          const CockpitState& state, bool ascii);

void draw_help(Frame& frame, const Box& area, const CockpitState& state, bool ascii);
void draw_palette(Frame& frame, const Box& area, const CockpitState& state, bool ascii);
void draw_confirm(Frame& frame, const Box& area, const CockpitState& state, bool ascii);
void draw_explain(Frame& frame, const Box& box, const Snapshot& snapshot, const Diagnosis& diagnosis,
                  const CockpitState& state, bool ascii);
void draw_inspect(Frame& frame, const Box& box, const Snapshot& snapshot,
                  const CockpitState& state, bool ascii);
void draw_toast(Frame& frame, const Box& area, const CockpitState& state, bool ascii);

}  // namespace vt::render_internal
