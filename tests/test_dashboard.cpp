// Golden-frame tests for the dashboard: pure construction, no terminal.
#include <algorithm>
#include <cctype>
#include <format>
#include <set>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>

#include "app/bindings.hpp"
#include "domain/text.hpp"
#include "fake_snapshot.hpp"
#include "harness.hpp"
#include "render/dashboard.hpp"
#include "render/theme.hpp"
#include "terminal/driver.hpp"

using namespace vt;

// DashboardState::help is a view into static storage. If help_text() ever goes
// back to returning an owning string, `state.help = help_text();` starts
// dangling again; fail the build instead of the sanitizer run.
static_assert(std::is_same_v<decltype(help_text()), std::string_view>);

namespace {

GlyphMode plain_caps(bool utf8 = true) {
  return utf8 ? GlyphMode::Unicode : GlyphMode::Ascii;
}

std::string render(const vt::Frame& frame) { return frame.to_text(); }

int widest_line(const std::string& text) {
  int widest = 0;
  std::size_t start = 0;
  while (start <= text.size()) {
    const auto nl = text.find('\n', start);
    const auto line = text.substr(start, nl == std::string::npos ? text.size() - start
                                                                : nl - start);
    widest = std::max(widest, display_width(line));
    if (nl == std::string::npos) break;
    start = nl + 1;
  }
  return widest;
}

Snapshot with_processes(std::vector<ProcessSample> processes) {
  Snapshot snapshot = fake_snapshot();
  ProcessSummary summary = *snapshot.processes;
  summary.all = std::move(processes);
  summary.total = summary.all.size();
  snapshot.processes = Metric<ProcessSummary>::ok(std::move(summary), SourceId{"test"});
  return snapshot;
}

Snapshot with_processes_on(Snapshot snapshot, std::vector<ProcessSample> processes) {
  ProcessSummary summary;
  if (snapshot.processes.available()) summary = *snapshot.processes;
  summary.all = std::move(processes);
  summary.total = summary.all.size();
  snapshot.processes = Metric<ProcessSummary>::ok(std::move(summary), SourceId{"test"});
  return snapshot;
}

int coloured_cells(const vt::Frame& frame, const vt::LayoutPlan& plan, vt::PanelId panel,
                   vt::ColorRole role) {
  int count = 0;
  for (const auto& region : plan.regions) {
    if (region.panel != panel) continue;
    for (int y = region.box.y; y < region.box.y + region.box.h; ++y) {
      for (int x = region.box.x; x < region.box.x + region.box.w; ++x) {
        if (frame.at(x, y).style.fg == role) ++count;
      }
    }
  }
  return count;
}

ProcessSample process(int pid, std::string name, std::string user, double cpu,
                      std::uint64_t rss_mb) {
  ProcessSample sample;
  sample.pid = Pid{pid};
  sample.name = std::move(name);
  sample.user = std::move(user);
  sample.state = "sleeping";
  sample.cpu_percent = cpu;
  sample.rss = Bytes{rss_mb * 1024ULL * 1024ULL};
  sample.threads = 3;
  return sample;
}

std::string row_text(const vt::Frame& frame, int y) {
  std::string out;
  for (int x = 0; x < frame.width(); ++x) {
    const auto& cell = frame.at(x, y);
    if (!cell.continuation) out += cell.text;
  }
  return out;
}

std::string cpu_content_text(const vt::Frame& frame, const vt::LayoutPlan& plan) {
  std::string out;
  for (const auto& region : plan.regions) {
    if (region.panel != vt::PanelId::Cpu) continue;
    for (int y = region.box.y + 2; y < region.box.y + region.box.h - 1; ++y) {
      out += row_text(frame, y);
      out += '\n';
    }
  }
  return out;
}

bool is_heat_glyph(std::string_view text) {
  static const std::string_view kGlyphs[] = {
      "\u2581", "\u2582", "\u2583", "\u2584", "\u2585", "\u2586", "\u2587", "\u2588",
      ".",      ":",      "-",      "=",      "+",      "*",      "#",      "@",
      "?",      "-",
  };
  for (const auto glyph : kGlyphs) {
    if (text == glyph) return true;
  }
  return false;
}

struct CoreCoverage {
  std::set<int> labels;
  int glyphs{0};
};

// What a person can actually see: numeric cN labels, or a one-glyph-per-core
// strip. A "+N more" note is a count, not a representation.
CoreCoverage core_coverage(const vt::Frame& frame, const vt::LayoutPlan& plan) {
  CoreCoverage out;
  for (const auto& region : plan.regions) {
    if (region.panel != vt::PanelId::Cpu) continue;
    for (int y = region.box.y + 2; y < region.box.y + region.box.h - 1; ++y) {
      const std::string text = row_text(frame, y);
      std::set<int> row_labels;
      for (std::size_t i = 0; i + 1 < text.size(); ++i) {
        if (text[i] != 'c' || std::isdigit(static_cast<unsigned char>(text[i + 1])) == 0) {
          continue;
        }
        int value = 0;
        std::size_t j = i + 1;
        while (j < text.size() && std::isdigit(static_cast<unsigned char>(text[j])) != 0) {
          value = value * 10 + (text[j] - '0');
          ++j;
        }
        row_labels.insert(value);
        i = j - 1;
      }
      if (!row_labels.empty()) {
        out.labels.insert(row_labels.begin(), row_labels.end());
        continue;  // a cell row also draws bars; those are not heat glyphs
      }
      for (int x = region.box.x + 1; x < region.box.x + region.box.w - 1; ++x) {
        const auto& cell = frame.at(x, y);
        if (!cell.continuation && is_heat_glyph(cell.text)) ++out.glyphs;
      }
    }
  }
  return out;
}

void require_core_coverage(const vt::Frame& frame, const vt::LayoutPlan& plan, int expected) {
  const CoreCoverage coverage = core_coverage(frame, plan);
  bool every_label = !coverage.labels.empty();
  for (int i = 0; i < expected; ++i) {
    if (!coverage.labels.contains(i)) {
      every_label = false;
      break;
    }
  }
  const bool every_glyph = coverage.labels.empty() && coverage.glyphs >= expected;
  if (every_label || every_glyph) return;
  throw vt::test::Failure(std::format(
      "only {} of {} cores represented ({} cN labels, {} heat glyphs); the summary "
      "count is not a representation",
      coverage.labels.size() + static_cast<std::size_t>(coverage.glyphs), expected,
      coverage.labels.size(), coverage.glyphs));
}

// Invariants every frame must hold, independent of layout mode. Contrast is
// checked against the painted canvas: a Default background means the theme's
// Canvas role, exactly as the terminal driver maps it.
void check_frame_invariants(const vt::Frame& frame, const vt::LayoutPlan& plan, int width,
                            int height) {
  const std::string text = frame.to_text();
  VT_CHECK(widest_line(text) <= width);
  VT_CHECK(text.find('\x1b') == std::string::npos);
  const vt::Theme& theme = vt::default_theme();
  for (int y = 0; y < frame.height(); ++y) {
    for (int x = 0; x < frame.width(); ++x) {
      const vt::Cell& cell = frame.at(x, y);
      const vt::ColorRole bg =
          cell.style.bg == vt::ColorRole::Default ? vt::ColorRole::Canvas : cell.style.bg;
      const vt::Rgb fg = theme.rgb(cell.style.fg);
      const vt::Rgb back = theme.rgb(bg);
      // A blank cell may be a solid block (the unfilled part of a bar is
      // deliberately fg == bg). Text painted in its own background is the
      // illegibility bug this invariant exists to catch.
      if (cell.text != " " && fg.r == back.r && fg.g == back.g && fg.b == back.b) {
        throw vt::test::Failure(std::format(
            "cell {},{} '{}' paints fg role {} and bg role {} with the same colour",
            x, y, cell.text, static_cast<int>(cell.style.fg), static_cast<int>(bg)));
      }
    }
  }

  int area = 0;
  for (std::size_t i = 0; i < plan.regions.size(); ++i) {
    const auto& box = plan.regions[i].box;
    VT_CHECK(box.w > 0 && box.h > 0);
    VT_CHECK(box.x >= 0 && box.y >= 0);
    VT_CHECK(box.x + box.w <= width);
    VT_CHECK(box.y + box.h <= height);
    area += box.w * box.h;
    for (std::size_t j = i + 1; j < plan.regions.size(); ++j) {
      const auto& other = plan.regions[j].box;
      const bool overlap = box.x < other.x + other.w && other.x < box.x + box.w &&
                           box.y < other.y + other.h && other.y < box.y + box.h;
      VT_CHECK(!overlap);
    }
  }
  VT_CHECK_EQ(area, width * height);  // the regions tile the whole screen
}

}  // namespace

VT_TEST(dashboard_large_frame_has_every_panel) {
  const auto frame = build_dashboard(220, 50, fake_snapshot(), DashboardState{}, plain_caps());
  const auto text = render(frame);
  VT_CHECK(text.find("CPU") != std::string::npos);
  VT_CHECK(text.find("MEMORY") != std::string::npos);
  VT_CHECK(text.find("DISK") != std::string::npos);
  VT_CHECK(text.find("NETWORK") != std::string::npos);
  VT_CHECK(text.find("PROCESSES") != std::string::npos);
  VT_CHECK(text.find("testhost") != std::string::npos);
  VT_CHECK(text.find("testproc") != std::string::npos);
  VT_CHECK_EQ(frame.width(), 220);
  VT_CHECK_EQ(frame.height(), 50);
}

VT_TEST(dashboard_header_shows_host_os_load_uptime_and_interval) {
  DashboardState state;
  state.interval = "1s";
  const auto text = render(build_dashboard(220, 50, fake_snapshot(), state, plain_caps()));
  VT_CHECK(text.find("testhost") != std::string::npos);
  VT_CHECK(text.find("TestOS") != std::string::npos);
  VT_CHECK(text.find("load 0.50 0.60 0.70") != std::string::npos);
  VT_CHECK(text.find("up 1h 01m") != std::string::npos);
  VT_CHECK(text.find("1s") != std::string::npos);
}

VT_TEST(dashboard_shows_every_panel_at_standard_and_narrow_sizes) {
  for (const auto& size : {std::pair{120, 40}, std::pair{80, 24}}) {
    const auto frame = build_dashboard(size.first, size.second, fake_snapshot(), DashboardState{},
                                       plain_caps());
    const auto text = render(frame);
    VT_CHECK(text.find("MEMORY") != std::string::npos);
    VT_CHECK(text.find("DISK") != std::string::npos);
    VT_CHECK(text.find("NETWORK") != std::string::npos);
    VT_CHECK(text.find("PROCESSES") != std::string::npos);
    VT_CHECK(text.find("[+") == std::string::npos);  // nothing dropped
    VT_CHECK(widest_line(text) <= size.first);
  }
  // At 72x20 the disk and network panels collapse to their one-line summaries
  // first, which is what keeps every core individually visible
  // (dashboard-render-fixes): no panel is lost and every core is shown.
  const Snapshot snapshot = fake_snapshot();
  const auto plan = plan_layout(72, 20, snapshot);
  const auto frame = build_dashboard(72, 20, snapshot, DashboardState{}, plain_caps(), plan);
  const auto text = render(frame);
  VT_CHECK(text.find("MEMORY") != std::string::npos);
  VT_CHECK(text.find(" DISK ") != std::string::npos);  // compact summary
  VT_CHECK(text.find(" NET ") != std::string::npos);   // compact summary
  VT_CHECK(text.find("PROCESSES") != std::string::npos);
  VT_CHECK(text.find("[+") == std::string::npos);
  require_core_coverage(frame, plan, 4);
  VT_CHECK(widest_line(text) <= 72);
}

VT_TEST(dashboard_summarises_low_priority_panels_when_short) {
  const auto frame = build_dashboard(80, 14, fake_snapshot(), DashboardState{}, plain_caps());
  const auto text = render(frame);
  VT_CHECK(text.find("CPU") != std::string::npos);
  VT_CHECK(text.find("MEMORY") != std::string::npos);
  VT_CHECK(text.find("PROCESSES") != std::string::npos);
  // Disk and network are still present, as one summary line each.
  VT_CHECK(text.find(" DISK / 40%") != std::string::npos);
  VT_CHECK(text.find(" NET eth0") != std::string::npos);
  VT_CHECK(text.find("[+") == std::string::npos);  // nothing dropped yet
  VT_CHECK(widest_line(text) <= 80);
}

VT_TEST(dashboard_keeps_a_multi_row_process_table_at_eighty_by_twenty_four) {
  // A machine-shaped snapshot: eight cores, four mounts, three interfaces.
  Snapshot snapshot = fake_snapshot();
  CpuSample cpu = *snapshot.cpu;
  cpu.cores.clear();
  for (int i = 0; i < 8; ++i) {
    CoreSample core;
    core.index = i;
    core.percent = 12.0;
    cpu.cores.push_back(core);
  }
  cpu.logical_cores = 8;
  cpu.physical_cores = 8;
  snapshot.cpu = Metric<CpuSample>::ok(std::move(cpu), SourceId{"test"});
  std::vector<DiskSample> disks;
  for (const auto mount : {"/", "/home", "/boot", "/boot/efi"}) {
    DiskSample disk = *snapshot.disks->begin();
    disk.mount_point = mount;
    disks.push_back(disk);
  }
  snapshot.disks = Metric<std::vector<DiskSample>>::ok(std::move(disks), SourceId{"test"});
  std::vector<NetSample> ifaces;
  for (const auto name : {"enp3s0", "br-a", "br-b"}) {
    NetSample net = *snapshot.net->begin();
    net.name = name;
    ifaces.push_back(net);
  }
  snapshot.net = Metric<std::vector<NetSample>>::ok(std::move(ifaces), SourceId{"test"});

  const auto text = render(build_dashboard(80, 24, snapshot, DashboardState{}, plain_caps()));
  VT_CHECK(text.find("PROCESSES") != std::string::npos);
  VT_CHECK(text.find("testproc") != std::string::npos);  // a real row, not just a heading
  VT_CHECK(text.find(" DISK / 40%") != std::string::npos);
  VT_CHECK(text.find("enp3s0") != std::string::npos);
  VT_CHECK(widest_line(text) <= 80);
}

VT_TEST(dashboard_at_the_minimum_size_keeps_the_summaries_and_drops_processes) {
  const Snapshot snapshot = fake_snapshot();
  const auto plan = plan_layout(60, 10, snapshot);
  const auto frame = build_dashboard(60, 10, snapshot, DashboardState{}, plain_caps(), plan);
  const auto text = render(frame);
  VT_CHECK(text.find("CPU") != std::string::npos);
  VT_CHECK(text.find("MEMORY") != std::string::npos);
  VT_CHECK(text.find(" NET eth0") != std::string::npos);  // the network summary stays
  // The process table and the disk gauge are the last things off the screen;
  // the footer names them, and the core representation is what was bought.
  VT_CHECK(text.find("hidden: processes disk") != std::string::npos);
  require_core_coverage(frame, plan, 4);
  VT_CHECK(widest_line(text) <= 60);
}

VT_TEST(dashboard_below_minimum_shows_a_message) {
  const auto frame = build_dashboard(50, 8, fake_snapshot(), DashboardState{}, plain_caps());
  const auto text = render(frame);
  VT_CHECK(text.find("too small") != std::string::npos);
  VT_CHECK(widest_line(text) <= 50);
}

VT_TEST(dashboard_handles_a_snapshot_with_every_section_absent) {
  Snapshot empty;
  empty.wall = fake_snapshot().wall;
  const auto frame = build_dashboard(80, 24, empty, DashboardState{}, plain_caps());
  const auto text = render(frame);
  VT_CHECK(text.find("\u2014") != std::string::npos);  // em dash for absent values
  VT_CHECK(widest_line(text) <= 80);
}

VT_TEST(dashboard_shows_stale_marker_and_pause_timestamp) {
  DashboardState state;
  state.stale = "3s";
  state.paused = true;
  state.paused_at = "14:03:22";
  const auto text = render(build_dashboard(120, 24, fake_snapshot(), state, plain_caps()));
  VT_CHECK(text.find("[STALE 3s]") != std::string::npos);
  VT_CHECK(text.find("[PAUSED @14:03:22]") != std::string::npos);
}

VT_TEST(dashboard_filter_shows_no_match_state) {
  DashboardState state;
  state.mode = "filter";
  state.filter = "zzzz";
  const auto text = render(build_dashboard(80, 24, fake_snapshot(), state, plain_caps()));
  VT_CHECK(text.find("no match for 'zzzz'") != std::string::npos);
}

VT_TEST(dashboard_filter_matches_name_user_and_pid) {
  auto snapshot = with_processes({process(11, "alpha", "alice", 1.0, 10),
                                  process(22, "beta", "bob", 2.0, 20)});
  DashboardState state;
  state.filter = "bob";
  auto text = render(build_dashboard(120, 30, snapshot, state, plain_caps()));
  VT_CHECK(text.find("beta") != std::string::npos);
  VT_CHECK(text.find("alpha") == std::string::npos);

  state.filter = "11";
  text = render(build_dashboard(120, 30, snapshot, state, plain_caps()));
  VT_CHECK(text.find("alpha") != std::string::npos);
  VT_CHECK(text.find("beta") == std::string::npos);
}

VT_TEST(dashboard_sort_by_memory_uses_rss_order) {
  auto snapshot = with_processes({process(10, "small", "u", 90.0, 1),
                                  process(20, "bigmem", "u", 1.0, 900)});
  DashboardState state;
  state.sort_column = SortColumn::Memory;
  state.descending = true;
  const auto text = render(build_dashboard(100, 30, snapshot, state, plain_caps()));
  VT_CHECK(text.find("bigmem") < text.find("small"));
}

VT_TEST(dashboard_sort_by_user_is_ascending_by_default) {
  auto snapshot = with_processes({process(10, "one", "zed", 1.0, 1),
                                  process(20, "two", "amy", 1.0, 2)});
  DashboardState state;
  state.sort_column = SortColumn::User;
  state.descending = false;
  const auto text = render(build_dashboard(100, 30, snapshot, state, plain_caps()));
  VT_CHECK(text.find("two") < text.find("one"));
}

VT_TEST(dashboard_sort_by_pid_and_command) {
  auto snapshot = with_processes({process(300, "ccc", "u", 1.0, 1),
                                  process(100, "aaa", "u", 1.0, 2)});
  DashboardState by_pid;
  by_pid.sort_column = SortColumn::Pid;
  by_pid.descending = false;
  auto text = render(build_dashboard(100, 30, snapshot, by_pid, plain_caps()));
  VT_CHECK(text.find("aaa") < text.find("ccc"));

  DashboardState by_command;
  by_command.sort_column = SortColumn::Command;
  by_command.descending = true;
  text = render(build_dashboard(100, 30, snapshot, by_command, plain_caps()));
  VT_CHECK(text.find("ccc") < text.find("aaa"));
}

VT_TEST(dashboard_heading_marks_the_active_sort) {
  DashboardState state;
  state.sort_column = SortColumn::Memory;
  state.descending = false;
  const auto text = render(build_dashboard(120, 30, fake_snapshot(), state, plain_caps()));
  VT_CHECK(text.find("MEM\u25b2") != std::string::npos);  // ascending arrow in UTF-8 mode
  const auto ascii_text =
      render(build_dashboard(120, 30, fake_snapshot(), state, plain_caps(false)));
  VT_CHECK(ascii_text.find("MEM^") != std::string::npos);
}

VT_TEST(dashboard_ascii_mode_emits_no_unicode_glyphs) {
  const auto frame = build_dashboard(80, 24, fake_snapshot(), DashboardState{}, plain_caps(false));
  const auto text = render(frame);
  for (const char c : text) VT_CHECK(static_cast<unsigned char>(c) < 0x80);
}

VT_TEST(dashboard_ascii_help_emits_no_unicode_glyphs) {
  DashboardState state;
  state.mode = "help";
  const auto frame = build_dashboard(100, 30, fake_snapshot(), state, plain_caps(false));
  for (const char c : render(frame)) VT_CHECK(static_cast<unsigned char>(c) < 0x80);
}

VT_TEST(dashboard_process_scroll_is_bounded) {
  std::vector<ProcessSample> processes;
  for (int i = 0; i < 200; ++i) {
    processes.push_back(
        process(i + 1, "proc" + std::to_string(i), "u", i / 100.0,
                static_cast<std::uint64_t>(i)));
  }
  const auto snapshot = with_processes(std::move(processes));
  DashboardState state;
  state.scroll = 1000000;  // deliberately far past the end
  const auto frame = build_dashboard(100, 30, snapshot, state, plain_caps());
  VT_CHECK_EQ(frame.width(), 100);
  VT_CHECK_EQ(frame.height(), 30);
  VT_CHECK(render(frame).find("proc") != std::string::npos);
}

VT_TEST(dashboard_marks_the_focused_panel_twice_over) {
  DashboardState state;
  state.focus = 4;
  const auto frame = build_dashboard(100, 30, fake_snapshot(), state, plain_caps());
  const auto text = render(frame);
  VT_CHECK(text.find("focus:processes") != std::string::npos);
  bool found_focus_border = false;
  for (int y = 0; y < frame.height(); ++y) {
    for (int x = 0; x < frame.width(); ++x) {
      if (frame.at(x, y).style.fg == ColorRole::Accent) found_focus_border = true;
    }
  }
  VT_CHECK(found_focus_border);  // the focused panel's border takes the accent
}

VT_TEST(dashboard_with_two_thousand_processes_stays_bounded) {
  std::vector<ProcessSample> processes;
  for (int i = 0; i < 2000; ++i) {
    processes.push_back(
        process(i + 1, "p" + std::to_string(i), "u", i / 1000.0,
                static_cast<std::uint64_t>(i)));
  }
  const auto snapshot = with_processes(std::move(processes));
  DashboardState state;
  state.scroll = 1990;
  const auto frame = build_dashboard(100, 30, snapshot, state, plain_caps());
  VT_CHECK_EQ(frame.width(), 100);
  VT_CHECK_EQ(frame.height(), 30);
  VT_CHECK(render(frame).find("PROCESSES") != std::string::npos);
}

VT_TEST(dashboard_shows_process_tier_age) {
  Snapshot snapshot = fake_snapshot();
  snapshot.processes_age = std::chrono::milliseconds{4000};
  const auto text = render(build_dashboard(120, 30, snapshot, DashboardState{}, plain_caps()));
  VT_CHECK(text.find("4s") != std::string::npos);
}

VT_TEST(dashboard_reports_a_down_section_with_timestamp_and_reason) {
  Snapshot snapshot = fake_snapshot();
  snapshot.mem = Metric<MemSample>::absent(Availability::ParseFailure, SourceId{"/proc/meminfo"});
  snapshot.failing.push_back(
      FailingSection{std::string{kSectionMemory}, Availability::ParseFailure, snapshot.wall});
  const auto text = render(build_dashboard(120, 30, snapshot, DashboardState{}, plain_caps()));
  VT_CHECK(text.find("down since") != std::string::npos);
  VT_CHECK(text.find("unreadable source") != std::string::npos);
}

VT_TEST(dashboard_help_lists_every_binding) {
  DashboardState state;
  state.mode = "help";
  state.help = help_text();
  // Tall enough that the whole table is visible at once; the short-terminal
  // scrolling path has its own test.
  const auto text = render(build_dashboard(120, 80, fake_snapshot(), state, plain_caps()));
  for (const auto& binding : bindings()) {
    VT_CHECK(text.find(binding.help) != std::string::npos);
  }
  VT_CHECK(text.find("KEYS") != std::string::npos);
}

VT_TEST(dashboard_help_scrolls_on_a_short_terminal) {
  DashboardState state;
  state.mode = "help";
  state.help = help_text();
  const auto first = render(build_dashboard(80, 10, fake_snapshot(), state, plain_caps()));
  VT_CHECK(first.find("KEYS") != std::string::npos);
  VT_CHECK(first.find(" of ") != std::string::npos);  // "1-5 of 33"
  VT_CHECK(widest_line(first) <= 80);

  state.scroll = 1000;  // far past the end; clamped
  const auto last = render(build_dashboard(80, 10, fake_snapshot(), state, plain_caps()));
  VT_CHECK(last.find("Ctrl-C") != std::string::npos);  // the final line
  VT_CHECK(widest_line(last) <= 80);
}

VT_TEST(dashboard_ultrawide_adds_process_columns) {
  auto wide = render(build_dashboard(220, 40, fake_snapshot(), DashboardState{}, plain_caps()));
  VT_CHECK(wide.find("STATE") != std::string::npos);
  VT_CHECK(wide.find("THR") != std::string::npos);
  auto narrow = render(build_dashboard(80, 24, fake_snapshot(), DashboardState{}, plain_caps()));
  VT_CHECK(narrow.find("STATE") == std::string::npos);
  VT_CHECK(narrow.find("THR") == std::string::npos);
}

VT_TEST(dashboard_sparkline_reflects_the_history) {
  DashboardState low;
  const double zeros[] = {0.0, 0.0, 0.0, 0.0};
  low.cpu_history = zeros;
  DashboardState high;
  const double full[] = {1.0, 1.0, 1.0, 1.0};
  high.cpu_history = full;
  const auto a = render(build_dashboard(120, 24, fake_snapshot(), low, plain_caps()));
  const auto b = render(build_dashboard(120, 24, fake_snapshot(), high, plain_caps()));
  VT_CHECK(a != b);
}

VT_TEST(dashboard_wide_layout_moves_processes_into_a_column) {
  Snapshot snapshot = fake_snapshot();
  CpuSample cpu = *snapshot.cpu;
  cpu.logical_cores = 8;
  cpu.cores.clear();
  const double percents[8] = {10.0, 20.0, 0.0, 20.0, 5.0, 15.0, 8.0, 30.0};
  for (int i = 0; i < 8; ++i) {
    CoreSample core;
    core.index = i;
    core.percent = percents[i];
    cpu.cores.push_back(core);
  }
  snapshot.cpu = Metric<CpuSample>::ok(std::move(cpu), SourceId{"test"});

  const auto plan = plan_layout(240, 47, snapshot);
  bool saw_processes_left = false;
  int process_rows = 0;
  for (const auto& region : plan.regions) {
    if (region.panel != PanelId::Processes) continue;
    saw_processes_left = region.box.x > 0;  // the right-hand column
    process_rows = region.box.h;
  }
  VT_CHECK(saw_processes_left);
  VT_CHECK(process_rows >= 20);  // the full interior, not a sliver
  for (const auto& region : plan.regions) {
    if (region.panel == PanelId::Cpu) {
      VT_CHECK_EQ(region.box.h, 3 + plan.cpu.rows);  // borders + summary + budgeted rows
      VT_CHECK(plan.cpu.rows > 0);
    }
  }

  const auto text = render(build_dashboard(240, 47, snapshot, DashboardState{}, plain_caps()));
  for (int i = 0; i < 8; ++i) {
    VT_CHECK(text.find("c" + std::to_string(i)) != std::string::npos);
  }
  VT_CHECK(text.find("PROCESSES") != std::string::npos);
}

VT_TEST(dashboard_below_the_wide_threshold_keeps_the_stack) {
  Snapshot snapshot = fake_snapshot();
  const auto plan = plan_layout(109, 40, snapshot);  // one column short of wide
  int count = 0;
  for (const auto& region : plan.regions) {
    if (region.panel == PanelId::Processes) {
      VT_CHECK_EQ(region.box.x, 0);  // full-width stacked table
    }
    ++count;
  }
  VT_CHECK(count >= 5);
}

VT_TEST(dashboard_network_orders_live_links_first_and_admits_overflow) {
  Snapshot snapshot = fake_snapshot();
  std::vector<NetSample> ifaces;
  NetSample live;
  live.name = "live0";
  live.state = "up";
  live.ipv4 = "10.0.0.2";
  live.rx_bps = 4096.0;
  live.tx_bps = 1024.0;
  ifaces.push_back(live);
  for (int i = 0; i < 6; ++i) {
    NetSample idle;
    idle.name = "idle" + std::to_string(i);
    idle.state = "down";
    idle.ipv4 = "10.0.1." + std::to_string(i);
    idle.rx_bps = 0.0;
    idle.tx_bps = 0.0;
    ifaces.push_back(idle);
  }
  snapshot.net = Metric<std::vector<NetSample>>::ok(std::move(ifaces), SourceId{"test"});

  const auto text = render(build_dashboard(80, 24, snapshot, DashboardState{}, plain_caps()));
  VT_CHECK(text.find("live0") != std::string::npos);
  VT_CHECK(text.find("idle0") != std::string::npos);
  VT_CHECK(text.find("live0") < text.find("idle0"));  // traffic beats the idle tail
  VT_CHECK(text.find("more interfaces") != std::string::npos);
}

VT_TEST(dashboard_process_cpu_severity_colours_the_cell) {
  // On a one-core host a 96 % process really is using almost the whole machine.
  // The fixture has no other source of Critical: memory is a quarter full,
  // disks are not critical, sensors are absent.
  Snapshot snapshot = with_processes({process(10, "hotproc", "u", 96.0, 10)});
  CpuSample cpu = *snapshot.cpu;
  cpu.logical_cores = 1;
  cpu.physical_cores = 1;
  cpu.cores = {CoreSample{0, 5.0, 2400.0, 0, 0, std::nullopt, true}};
  snapshot.cpu = Metric<CpuSample>::ok(std::move(cpu), SourceId{"test"});
  const auto frame = build_dashboard(120, 30, snapshot, DashboardState{}, plain_caps());
  int critical_cells = 0;
  for (int y = 0; y < frame.height(); ++y) {
    for (int x = 0; x < frame.width(); ++x) {
      if (frame.at(x, y).style.fg == ColorRole::Critical) ++critical_cells;
    }
  }
  VT_CHECK(critical_cells >= 4);  // "96.0" is four cells
}

VT_TEST(process_cpu_value_stays_per_core_but_colour_uses_machine_share) {
  FakeMachine machine;
  machine.cores = 128;
  machine.sockets = 2;
  Snapshot snapshot = fake_machine(machine);
  CpuSample cpu = *snapshot.cpu;
  for (auto& core : cpu.cores) core.percent = 1.0;  // calm CPU panel
  snapshot.cpu = Metric<CpuSample>::ok(std::move(cpu), SourceId{"test"});
  snapshot = with_processes_on(std::move(snapshot),
                               {process(10, "wideproc", "u", 400.0, 10)});
  const auto plan = plan_layout(120, 40, snapshot);
  const auto frame =
      build_dashboard(120, 40, snapshot, DashboardState{}, plain_caps(), plan);
  VT_CHECK(render(frame).find("400.0") != std::string::npos);
  // 400 / 128 = 3.1 % of the machine: not an emergency.
  VT_CHECK_EQ(coloured_cells(frame, plan, PanelId::Processes, ColorRole::Critical), 0);
}

VT_TEST(process_cpu_colour_is_critical_when_the_machine_is_saturated) {
  FakeMachine machine;
  machine.cores = 8;
  Snapshot snapshot = fake_machine(machine);
  CpuSample cpu = *snapshot.cpu;
  for (auto& core : cpu.cores) core.percent = 1.0;
  snapshot.cpu = Metric<CpuSample>::ok(std::move(cpu), SourceId{"test"});
  snapshot = with_processes_on(std::move(snapshot),
                               {process(10, "hotproc", "u", 700.0, 10)});
  const auto plan = plan_layout(120, 40, snapshot);
  const auto frame =
      build_dashboard(120, 40, snapshot, DashboardState{}, plain_caps(), plan);
  VT_CHECK(render(frame).find("700.0") != std::string::npos);
  VT_CHECK(coloured_cells(frame, plan, PanelId::Processes, ColorRole::Critical) >= 4);
}

VT_TEST(process_cpu_colour_falls_back_when_logical_count_is_unknown) {
  Snapshot snapshot = with_processes({process(10, "hotproc", "u", 96.0, 10)});
  CpuSample cpu = *snapshot.cpu;
  cpu.logical_cores = 0;
  snapshot.cpu = Metric<CpuSample>::ok(std::move(cpu), SourceId{"test"});
  const auto plan = plan_layout(120, 30, snapshot);
  const auto frame =
      build_dashboard(120, 30, snapshot, DashboardState{}, plain_caps(), plan);
  VT_CHECK(coloured_cells(frame, plan, PanelId::Processes, ColorRole::Critical) >= 4);
}

VT_TEST(process_cpu_column_holds_values_above_999_percent) {
  Snapshot snapshot = with_processes({process(10, "wideproc", "u", 12345.6, 10)});
  const auto text = render(build_dashboard(120, 40, snapshot, DashboardState{}, plain_caps()));
  VT_CHECK(text.find("12345.6") != std::string::npos);  // no silent digit loss
}

VT_TEST(dashboard_never_emits_control_bytes_from_system_data) {
  // A mount point, interface name or sensor label containing ESC must not
  // reach the terminal: it would move the cursor or recolour it.
  Snapshot snapshot = fake_snapshot();
  auto disks = *snapshot.disks;
  disks[0].mount_point = "/evil\x1b[31mred";
  snapshot.disks = Metric<std::vector<DiskSample>>::ok(std::move(disks), SourceId{"test"});
  auto ifaces = *snapshot.net;
  ifaces[0].name = "eth\x1b[2J0";
  ifaces[0].ipv4 = "10.0.0.1\x1b[1m";
  snapshot.net = Metric<std::vector<NetSample>>::ok(std::move(ifaces), SourceId{"test"});
  SensorSet sensors;
  sensors.temps.push_back({"pkg\x1b[0m", 90.0});
  sensors.battery = BatteryReading{"BAT0", 50, "Discharging", std::nullopt};
  snapshot.sensors =
      Metric<SensorSet>::ok(std::move(sensors), SourceId{"/sys/class/hwmon"});
  snapshot.gpus = Metric<std::vector<GpuInfo>>::ok(
      std::vector<GpuInfo>{GpuInfo{"NV\x1b[31mIDIA", "0x268\x1b[2J4", "nvi\x1b[1mdia",
                                   "Ge\x1b[0mForce", true}},
      SourceId{"/sys/class/drm"});
  auto processes = std::vector<ProcessSample>{process(9, "safe", "us\x1b[31mer", 1.0, 1)};
  ProcessSummary summary;
  summary.all = std::move(processes);
  summary.total = 1;
  snapshot.processes = Metric<ProcessSummary>::ok(std::move(summary), SourceId{"test"});

  const auto wide = render(build_dashboard(190, 47, snapshot, DashboardState{}, plain_caps()));
  VT_CHECK(wide.find('\x1b') == std::string::npos);
  const auto narrow = render(build_dashboard(80, 24, snapshot, DashboardState{}, plain_caps(false)));
  VT_CHECK(narrow.find('\x1b') == std::string::npos);
}

VT_TEST(dashboard_absent_load_and_battery_are_not_zero) {
  Snapshot snapshot = fake_snapshot();
  CpuSample cpu = *snapshot.cpu;
  cpu.load1 = cpu.load5 = cpu.load15 = std::nullopt;
  snapshot.cpu = Metric<CpuSample>::ok(std::move(cpu), SourceId{"test"});
  SensorSet sensors;
  sensors.battery = BatteryReading{"BAT0", std::nullopt, "Unknown", std::nullopt};
  snapshot.sensors =
      Metric<SensorSet>::ok(std::move(sensors), SourceId{"/sys/class/hwmon"});

  const auto text = render(build_dashboard(190, 47, snapshot, DashboardState{}, plain_caps()));
  VT_CHECK(text.find("load 0.00") == std::string::npos);   // no invented zero
  VT_CHECK(text.find("load ") == std::string::npos);       // the segment is absent
  VT_CHECK(text.find("0% Unknown") == std::string::npos);  // no fabricated charge
  VT_CHECK(text.find("battery") != std::string::npos);
  VT_CHECK(text.find("-- Unknown") != std::string::npos);  // honest placeholder

  // The one-row strip form (stacked layouts keeping sensors as a strip) says
  // the same thing.
  const auto strip = render(build_dashboard(80, 40, snapshot, DashboardState{}, plain_caps()));
  VT_CHECK(strip.find("batt --") != std::string::npos);
}

VT_TEST(dashboard_ascii_mode_has_no_non_ascii_sensors) {
  Snapshot snapshot = fake_snapshot();
  SensorSet sensors;
  sensors.temps.push_back({"Package id 0", 87.0});
  sensors.battery = BatteryReading{"BAT0", 55, "Charging", std::nullopt};
  snapshot.sensors =
      Metric<SensorSet>::ok(std::move(sensors), SourceId{"/sys/class/hwmon"});
  const auto frame = build_dashboard(160, 40, snapshot, DashboardState{}, plain_caps(false));
  for (const char c : render(frame)) {
    VT_CHECK(static_cast<unsigned char>(c) < 0x80);
  }
}

VT_TEST(dashboard_sensor_strip_only_when_source_speaks) {
  Snapshot snapshot = fake_snapshot();
  SensorSet sensors;
  sensors.temps.push_back({"Package id 0", 87.0});
  sensors.temps.push_back({"acpitz temp1", 45.0});
  BatteryReading battery;
  battery.percent = 80;
  battery.state = "Discharging";
  sensors.battery = battery;
  snapshot.sensors = Metric<SensorSet>::ok(std::move(sensors), SourceId{"/sys/class/hwmon"});

  const auto text = render(build_dashboard(240, 47, snapshot, DashboardState{}, plain_caps()));
  VT_CHECK(text.find("SENSORS") != std::string::npos);
  VT_CHECK(text.find("87.0\u00b0C") != std::string::npos);  // the hottest reading wins
  VT_CHECK(text.find("battery") != std::string::npos);
  VT_CHECK(text.find("80% Discharging") != std::string::npos);

  const auto without = render(build_dashboard(240, 47, fake_snapshot(), DashboardState{}, plain_caps()));
  VT_CHECK(without.find("SENSORS") == std::string::npos);  // absent source stays absent
}

VT_TEST(dashboard_regions_cover_the_screen_without_overlap) {
  const auto plan = plan_layout(100, 30, fake_snapshot());
  VT_CHECK(!plan.regions.empty());
  VT_CHECK(plan.hidden.empty());
  int expected_y = 0;
  for (const auto& region : plan.regions) {
    VT_CHECK_EQ(region.box.y, expected_y);
    VT_CHECK_EQ(region.box.w, 100);
    VT_CHECK(region.box.h > 0);
    expected_y += region.box.h;
  }
  VT_CHECK_EQ(expected_y, 30);
}

VT_TEST(dashboard_column_hit_testing_matches_the_rendered_headers) {
  const int content = 116;  // wide table
  const auto columns = process_columns(content);
  int x = 0;
  for (const auto& column : columns) {
    const int width = column.width > 0 ? column.width : content - x;
    const auto hit = process_column_at(content, x + width / 2);
    VT_CHECK(hit.hit);
    VT_CHECK(hit.column == column.sort);
    x += width + 1;
  }
  const auto miss = process_column_at(content, content + 5);
  VT_CHECK(!miss.hit);
}

VT_TEST(diff_emits_the_footer_when_focus_changes) {
  const auto before = build_dashboard(80, 24, fake_snapshot(), DashboardState{}, plain_caps());
  DashboardState focused;
  focused.focus = 4;
  const auto after = build_dashboard(80, 24, fake_snapshot(), focused, plain_caps());
  Capabilities caps;
  caps.is_tty = true;
  caps.color = ColorDepth::None;
  caps.utf8 = true;
  const std::string bytes = render_frame(after, &before, caps, default_theme());
  VT_CHECK(bytes.find("processes") != std::string::npos);
}

VT_TEST(cpu_layout_handles_empty_one_four_five_and_eight_cores) {
  CpuSample empty;
  const auto none = choose_cpu_layout(40, 4, empty);
  VT_CHECK(none.mode == CpuViewMode::Summary);
  VT_CHECK_EQ(none.rows, 0);
  VT_CHECK_EQ(none.hidden, 0);

  for (const int count : {1, 4, 5, 8}) {
    FakeMachine machine;
    machine.cores = count;
    const auto snapshot = fake_machine(machine);
    const auto layout = choose_cpu_layout(76, 4, *snapshot.cpu);
    VT_CHECK(layout.valid);
    VT_CHECK(layout.mode == CpuViewMode::Cells);
    VT_CHECK_EQ(layout.shown, count);
    VT_CHECK_EQ(layout.hidden, 0);
    VT_CHECK_EQ(static_cast<int>(layout.order.size()), count);
    VT_CHECK(layout.rows <= 4);
    for (int i = 0; i < count; ++i) VT_CHECK_EQ(layout.order[static_cast<std::size_t>(i)], i);
  }
}

VT_TEST(cpu_layout_prefers_the_widest_tier_that_fits) {
  FakeMachine machine;
  machine.cores = 8;
  const auto snapshot = fake_machine(machine);
  const auto wide = choose_cpu_layout(76, 4, *snapshot.cpu);
  VT_CHECK(wide.mode == CpuViewMode::Cells);
  VT_CHECK_EQ(wide.tier, 2);  // bar + frequency
  VT_CHECK_EQ(wide.columns, 4);
  VT_CHECK_EQ(wide.rows, 2);

  const auto narrow = choose_cpu_layout(40, 3, *snapshot.cpu);
  VT_CHECK(narrow.mode == CpuViewMode::Cells);
  VT_CHECK_EQ(narrow.tier, 0);  // percentages only
  VT_CHECK_EQ(narrow.columns, 5);
  VT_CHECK_EQ(narrow.rows, 2);

  // Sixteen cores at 46 cells: tier 0 is the only one that fits in four rows.
  FakeMachine sixteen;
  sixteen.cores = 16;
  const auto s16 = fake_machine(sixteen);
  const auto cells16 = choose_cpu_layout(46, 4, *s16.cpu);
  VT_CHECK(cells16.mode == CpuViewMode::Cells);
  VT_CHECK_EQ(cells16.tier, 0);
  VT_CHECK_EQ(cells16.columns, 5);
  VT_CHECK_EQ(cells16.rows, 4);

  // 48 cores fit as cells in ten rows; 49 need heat at the same budget.
  FakeMachine m48;
  m48.cores = 48;
  const auto s48 = fake_machine(m48);
  const auto cells48 = choose_cpu_layout(46, 10, *s48.cpu);
  VT_CHECK(cells48.mode == CpuViewMode::Cells);
  VT_CHECK_EQ(cells48.rows, 10);

  FakeMachine m49;
  m49.cores = 49;
  const auto s49 = fake_machine(m49);
  const auto heat49 = choose_cpu_layout(46, 9, *s49.cpu);
  VT_CHECK(heat49.mode == CpuViewMode::Heat);
  VT_CHECK_EQ(heat49.rows, 2);  // 46 glyphs, then 3
  VT_CHECK_EQ(heat49.shown, 49);
}

VT_TEST(cpu_layout_heat_rows_account_for_group_labels) {
  FakeMachine machine;
  machine.cores = 128;
  machine.sockets = 2;
  const auto snapshot = fake_machine(machine);

  const auto at46 = choose_cpu_layout(46, 16, *snapshot.cpu);
  VT_CHECK(at46.mode == CpuViewMode::Heat);
  VT_CHECK_EQ(at46.rows, 4);  // each socket: 43 + 21 glyphs
  VT_CHECK_EQ(at46.groups.size(), std::size_t{2});
  VT_CHECK_EQ(at46.groups[0].label, std::string{"S0"});
  VT_CHECK_EQ(at46.groups[0].count, 64);
  VT_CHECK_EQ(at46.groups[1].label, std::string{"S1"});
  VT_CHECK_EQ(static_cast<int>(at46.order.size()), 128);

  VT_CHECK_EQ(choose_cpu_layout(56, 16, *snapshot.cpu).rows, 4);
  VT_CHECK_EQ(choose_cpu_layout(76, 16, *snapshot.cpu).rows, 2);  // 64 fits per group row

  FakeMachine single;
  single.cores = 128;
  single.sockets = 1;
  const auto one = fake_machine(single);
  const auto ungrouped = choose_cpu_layout(46, 16, *one.cpu);
  VT_CHECK(ungrouped.mode == CpuViewMode::Heat);
  VT_CHECK_EQ(ungrouped.rows, 3);  // 46 + 46 + 36, no label lost
  VT_CHECK_EQ(ungrouped.groups.size(), std::size_t{1});
  VT_CHECK(ungrouped.groups[0].label.empty());
}

VT_TEST(cpu_layout_summary_counts_every_hidden_core) {
  FakeMachine machine;
  machine.cores = 128;
  machine.sockets = 2;
  const auto snapshot = fake_machine(machine);
  const auto layout = choose_cpu_layout(10, 3, *snapshot.cpu);
  VT_CHECK(layout.mode == CpuViewMode::Summary);
  VT_CHECK_EQ(layout.shown, 0);
  VT_CHECK_EQ(layout.hidden, 128);
  VT_CHECK_EQ(layout.busiest.size(), std::size_t{3});
  VT_CHECK_EQ(layout.groups.size(), std::size_t{2});
  VT_CHECK(layout.rows <= 3);

  FakeMachine big;
  big.cores = 256;
  const auto s256 = fake_machine(big);
  const auto summary = choose_cpu_layout(8, 3, *s256.cpu);
  VT_CHECK(summary.mode == CpuViewMode::Summary);
  VT_CHECK_EQ(summary.hidden, 256);
}

VT_TEST(cpu_plan_budget_bounds_the_panel_and_keeps_the_cores_visible) {
  FakeMachine machine;
  machine.cores = 128;
  machine.sockets = 2;
  const auto snapshot = fake_machine(machine);

  for (const auto& size : {std::pair{80, 24}, std::pair{120, 40}, std::pair{240, 60}}) {
    const auto plan = plan_layout(size.first, size.second, snapshot);
    VT_CHECK(plan.cpu.valid);
    VT_CHECK(plan.cpu.shown + plan.cpu.hidden == 128);
    VT_CHECK(plan.cpu.rows <= 16);  // budgeted, not linear
    for (const auto& region : plan.regions) {
      if (region.panel == PanelId::Cpu) {
        VT_CHECK_EQ(region.box.h, 3 + plan.cpu.rows);
        VT_CHECK(region.box.h <= 3 + 16);
      }
    }
  }

  FakeMachine eight;
  eight.cores = 8;
  const auto s8 = fake_machine(eight);
  const auto plan = plan_layout(80, 24, s8);
  VT_CHECK(plan.cpu.mode == CpuViewMode::Cells);
  // Disk and network compacted to their summaries, so the widest cell tier —
  // bar and frequency — still fits two rows of eight cores.
  VT_CHECK_EQ(plan.cpu.tier, 2);
  VT_CHECK_EQ(plan.cpu.shown, 8);
  VT_CHECK_EQ(plan.cpu.hidden, 0);
}

VT_TEST(cpu_cells_render_every_label_at_one_twenty_by_forty) {
  for (const int count : {8, 16, 32}) {
    FakeMachine machine;
    machine.cores = count;
    const auto snapshot = fake_machine(machine);
    const auto plan = plan_layout(120, 40, snapshot);
    const auto frame =
        build_dashboard(120, 40, snapshot, DashboardState{}, plain_caps(), plan);
    VT_CHECK(plan.cpu.mode == CpuViewMode::Cells);
    VT_CHECK(plan.cpu.tier >= 1);  // frequency is shown at this size
    require_core_coverage(frame, plan, count);
  }
}

VT_TEST(cpu_heat_preserves_the_unicode_and_ascii_glyph_sets) {
  FakeMachine machine;
  machine.cores = 128;
  machine.sockets = 2;
  const auto snapshot = fake_machine(machine);
  const auto plan = plan_layout(120, 40, snapshot);
  VT_CHECK(plan.cpu.mode == CpuViewMode::Heat);

  const auto unicode =
      build_dashboard(120, 40, snapshot, DashboardState{}, plain_caps(), plan);
  const std::string unicode_text = cpu_content_text(unicode, plan);
  bool saw_block = false;
  for (const std::string_view glyph :
       {"\u2581", "\u2582", "\u2583", "\u2584", "\u2585", "\u2586", "\u2587", "\u2588"}) {
    if (unicode_text.find(glyph) != std::string::npos) saw_block = true;
  }
  VT_CHECK(saw_block);

  const auto ascii =
      build_dashboard(120, 40, snapshot, DashboardState{}, plain_caps(false), plan);
  const std::string ascii_text = cpu_content_text(ascii, plan);
  for (const char c : ascii_text) VT_CHECK(static_cast<unsigned char>(c) < 0x80);
  bool saw_ascii_level = false;
  for (const char glyph : std::string(".:-=+*#@")) {
    if (ascii_text.find(glyph) != std::string::npos) saw_ascii_level = true;
  }
  VT_CHECK(saw_ascii_level);
}

VT_TEST(cpu_heat_marks_unread_and_out_of_set_cores_in_text) {
  FakeMachine machine;
  machine.cores = 128;
  machine.sockets = 2;
  machine.unread_percent_every = 7;
  machine.cpuset_known = true;
  for (int i = 0; i < 128; ++i) {
    if (i != 5) machine.allowed_cpus.insert(i);
  }
  const auto snapshot = fake_machine(machine);
  const auto plan = plan_layout(120, 40, snapshot);
  const auto frame =
      build_dashboard(120, 40, snapshot, DashboardState{}, plain_caps(), plan);
  const std::string content = cpu_content_text(frame, plan);
  VT_CHECK(content.find('?') != std::string::npos);  // unread core is not idle
  VT_CHECK(content.find('-') != std::string::npos);  // cpuset-excluded core
}

VT_TEST(cpu_cells_show_out_and_unread_markers) {
  FakeMachine machine;
  machine.cores = 4;
  machine.unread_percent_every = 3;  // cores 0 and 3 unread
  machine.cpuset_known = true;
  machine.allowed_cpus = {0, 2, 3};  // core 1 is outside the cpuset
  const auto snapshot = fake_machine(machine);
  const auto plan = plan_layout(120, 40, snapshot);
  const auto frame =
      build_dashboard(120, 40, snapshot, DashboardState{}, plain_caps(), plan);
  const std::string content = cpu_content_text(frame, plan);
  VT_CHECK(content.find("out") != std::string::npos);
  VT_CHECK(content.find('?') != std::string::npos);  // unread, not idle
}

VT_TEST(cpu_summary_names_the_hidden_count_and_the_busiest_cores) {
  FakeMachine machine;
  machine.cores = 128;
  machine.sockets = 2;
  const auto snapshot = fake_machine(machine);
  // 60x10 is the minimum size: with 128 cores even the heat strip cannot fit,
  // so the summary tier is the honest last resort (dashboard-render-fixes).
  const auto plan = plan_layout(60, 10, snapshot);
  VT_CHECK(plan.cpu.mode == CpuViewMode::Summary);
  VT_CHECK_EQ(plan.cpu.hidden, 128);
  const auto frame =
      build_dashboard(60, 10, snapshot, DashboardState{}, plain_caps(), plan);
  const std::string text = render(frame);
  const std::string content = cpu_content_text(frame, plan);
  VT_CHECK(text.find("0/128 shown") != std::string::npos);
  VT_CHECK(content.find("hot c") != std::string::npos);
  VT_CHECK(text.find("0C") == std::string::npos);
}

VT_TEST(cpu_high_core_counts_keep_the_sensors_panel) {
  FakeMachine machine;
  machine.cores = 64;
  machine.sockets = 2;
  Snapshot snapshot = fake_machine(machine);
  SensorSet sensors;
  sensors.temps.push_back({"Package id 0", 61.0});
  sensors.temps.push_back({"Core 0", 55.0});
  snapshot.sensors = Metric<SensorSet>::ok(std::move(sensors), SourceId{"test"});

  const auto plan = plan_layout(120, 40, snapshot);
  bool saw_sensors = false;
  for (const auto& region : plan.regions) {
    if (region.panel == PanelId::Sensors) saw_sensors = true;
    if (region.panel == PanelId::Cpu) VT_CHECK(region.box.h <= 3 + 16);
  }
  VT_CHECK(saw_sensors);
}

VT_TEST(dashboard_detail_reaches_the_last_of_256_cores) {
  FakeMachine machine;
  machine.cores = 256;
  machine.sockets = 2;
  const auto snapshot = fake_machine(machine);
  DashboardState state;
  state.mode = "detail";
  auto frame = build_dashboard(100, 30, snapshot, state, plain_caps());
  std::string text = render(frame);
  VT_CHECK(text.find("CORES") != std::string::npos);
  VT_CHECK(text.find("c0") != std::string::npos);
  VT_CHECK(text.find("of 256") != std::string::npos);
  VT_CHECK(widest_line(text) <= 100);

  state.detail_scroll = 1 << 20;  // G
  frame = build_dashboard(100, 30, snapshot, state, plain_caps());
  text = render(frame);
  VT_CHECK(text.find("c255") != std::string::npos);
  VT_CHECK(text.find("232-256 of 256") != std::string::npos);
  VT_CHECK(widest_line(text) <= 100);
}

VT_TEST(dashboard_detail_keeps_the_header_footer_and_replaces_panels) {
  DashboardState state;
  state.mode = "detail";
  state.paused = true;
  state.paused_at = "14:03:22";
  state.stale = "3s";
  const auto frame = build_dashboard(120, 40, fake_snapshot(), state, plain_caps());
  const std::string text = render(frame);
  VT_CHECK(text.find("testhost") != std::string::npos);  // header retained
  VT_CHECK(text.find("quit") != std::string::npos);      // footer retained
  VT_CHECK(text.find("[PAUSED @14:03:22]") != std::string::npos);
  VT_CHECK(text.find("[STALE 3s]") != std::string::npos);
  VT_CHECK(text.find("PROCESSES") == std::string::npos);  // data panels replaced
  VT_CHECK(text.find("CORES") != std::string::npos);
}

VT_TEST(dashboard_detail_marks_unreadable_frequency_with_a_reason) {
  FakeMachine machine;
  machine.cores = 8;
  machine.frequency = false;
  const auto snapshot = fake_machine(machine);
  DashboardState state;
  state.mode = "detail";
  const auto text = render(build_dashboard(120, 40, snapshot, state, plain_caps()));
  VT_CHECK(text.find("--") != std::string::npos);
  VT_CHECK(text.find("freq not exposed") != std::string::npos);
}

VT_TEST(dashboard_detail_shows_the_cpu_unavailable_reason) {
  Snapshot snapshot = fake_snapshot();
  snapshot.cpu = Metric<CpuSample>::absent(Availability::ParseFailure, SourceId{"/proc/stat"});
  snapshot.failing.push_back(
      FailingSection{std::string{kSectionCpu}, Availability::ParseFailure, snapshot.wall});
  DashboardState state;
  state.mode = "detail";
  const auto text = render(build_dashboard(120, 40, snapshot, state, plain_caps()));
  VT_CHECK(text.find("CORES") != std::string::npos);
  VT_CHECK(text.find("down since") != std::string::npos);
  VT_CHECK(text.find("c0") == std::string::npos);  // no invented rows
}

VT_TEST(dashboard_detail_drops_columns_as_width_shrinks) {
  FakeMachine machine;
  machine.cores = 8;
  const auto snapshot = fake_machine(machine);
  DashboardState state;
  state.mode = "detail";

  const std::string narrow = render(build_dashboard(60, 20, snapshot, state, plain_caps()));
  VT_CHECK(narrow.find("PKG") == std::string::npos);
  VT_CHECK(narrow.find("FREQ") == std::string::npos);
  VT_CHECK(narrow.find("SET") == std::string::npos);
  VT_CHECK(widest_line(narrow) <= 60);

  const std::string medium = render(build_dashboard(90, 30, snapshot, state, plain_caps()));
  VT_CHECK(medium.find("FREQ") != std::string::npos);
  VT_CHECK(medium.find("PKG") == std::string::npos);

  const std::string wide = render(build_dashboard(120, 40, snapshot, state, plain_caps()));
  VT_CHECK(wide.find("PKG") != std::string::npos);
  VT_CHECK(wide.find("CORE") != std::string::npos);
  VT_CHECK(wide.find("SET") != std::string::npos);
}

VT_TEST(dashboard_detail_scroll_is_clamped_after_resize) {
  FakeMachine machine;
  machine.cores = 256;
  const auto snapshot = fake_machine(machine);
  DashboardState state;
  state.mode = "detail";
  state.detail_scroll = 1 << 20;
  const auto tall = build_dashboard(120, 60, snapshot, state, plain_caps());
  VT_CHECK(render(tall).find("c255") != std::string::npos);
  const auto short_frame = build_dashboard(80, 24, snapshot, state, plain_caps());
  const std::string text = render(short_frame);
  VT_CHECK(text.find("c255") != std::string::npos);  // clamped start, still the tail
  VT_CHECK(widest_line(text) <= 80);
}

VT_TEST(dashboard_recomputes_a_cpu_layout_when_a_plan_lacks_one) {
  FakeMachine machine;
  machine.cores = 8;
  const auto snapshot = fake_machine(machine);
  LayoutPlan plan;
  plan.regions.push_back({PanelId::Header, -1, Box{0, 0, 80, 1}});
  plan.regions.push_back({PanelId::Cpu, 0, Box{0, 1, 80, 6}});
  plan.regions.push_back({PanelId::Footer, -1, Box{0, 9, 80, 1}});
  const auto frame =
      build_dashboard(80, 10, snapshot, DashboardState{}, plain_caps(), plan);
  require_core_coverage(frame, plan, 8);
}

VT_TEST(cpu_scale_matrix_never_loses_a_core_or_overflows) {
  for (const int count : {8, 16, 64, 128, 256}) {
    for (const auto& size :
         {std::pair{80, 24}, std::pair{120, 40}, std::pair{240, 60}, std::pair{318, 80}}) {
      FakeMachine machine;
      machine.cores = count;
      machine.sockets = 2;
      const auto snapshot = fake_machine(machine);
      const auto plan = plan_layout(size.first, size.second, snapshot);
      const auto frame = build_dashboard(size.first, size.second, snapshot,
                                        DashboardState{}, plain_caps(), plan);
      VT_CHECK_EQ(plan.cpu.shown + plan.cpu.hidden, count);
      check_frame_invariants(frame, plan, size.first, size.second);
      if (plan.cpu.mode == CpuViewMode::Summary) {
        VT_CHECK_EQ(plan.cpu.hidden, count);
        const std::string content = cpu_content_text(frame, plan);
        VT_CHECK(content.find("shown") != std::string::npos ||
                 render(frame).find("shown") != std::string::npos);
      } else {
        require_core_coverage(frame, plan, count);
      }
    }
  }
}

VT_TEST(dashboard_unknown_physical_topology_never_prints_zero_cores) {
  FakeMachine machine;
  machine.cores = 8;
  machine.topology = false;
  const auto snapshot = fake_machine(machine);
  const auto text = render(build_dashboard(120, 40, snapshot, DashboardState{}, plain_caps()));
  VT_CHECK(text.find("0C") == std::string::npos);  // unknown is not zero
  VT_CHECK(text.find("8T") != std::string::npos);  // the logical count is still known
}

VT_TEST(dashboard_renders_a_synthetic_128_core_snapshot_without_proc) {
  // The fixture is arithmetic only: no /proc, no clock, no I/O. If this test
  // ever needs a real machine it has stopped being a scale test.
  FakeMachine machine;
  machine.cores = 128;
  machine.sockets = 2;
  machine.numa_nodes = 4;
  const auto snapshot = fake_machine(machine);
  const auto plan = plan_layout(120, 40, snapshot);
  const auto frame =
      build_dashboard(120, 40, snapshot, DashboardState{}, plain_caps(), plan);
  VT_CHECK_EQ(frame.width(), 120);
  VT_CHECK_EQ(frame.height(), 40);
  VT_CHECK(render(frame).find("CPU") != std::string::npos);
  VT_CHECK(widest_line(render(frame)) <= 120);
}

VT_TEST(dashboard_frame_invariants_hold_at_every_supported_size) {
  for (const auto& size :
       {std::pair{60, 10}, std::pair{80, 24}, std::pair{120, 40}, std::pair{240, 60}}) {
    const auto snapshot = fake_machine(FakeMachine{.cores = 8, .sockets = 2});
    const auto plan = plan_layout(size.first, size.second, snapshot);
    const auto frame = build_dashboard(size.first, size.second, snapshot, DashboardState{},
                                       plain_caps(), plan);
    check_frame_invariants(frame, plan, size.first, size.second);
  }
}

VT_TEST(dashboard_represents_all_eight_cores_at_eighty_by_twenty_four) {
  FakeMachine machine;
  machine.cores = 8;
  machine.sockets = 2;
  const auto snapshot = fake_machine(machine);
  const auto plan = plan_layout(80, 24, snapshot);
  const auto frame =
      build_dashboard(80, 24, snapshot, DashboardState{}, plain_caps(), plan);
  require_core_coverage(frame, plan, 8);
}

VT_TEST(dashboard_represents_all_128_cores_at_one_twenty_by_forty) {
  FakeMachine machine;
  machine.cores = 128;
  machine.sockets = 2;
  const auto snapshot = fake_machine(machine);
  const auto plan = plan_layout(120, 40, snapshot);
  const auto frame =
      build_dashboard(120, 40, snapshot, DashboardState{}, plain_caps(), plan);
  require_core_coverage(frame, plan, 128);
}

// --- data surfaces: GPU and environment cards, disk rates, network
// --- diagnostics, battery time, sensor age, dropped processes.

GpuInfo test_gpu(std::string vendor, std::string device, std::string driver, std::string model,
                 bool known) {
  GpuInfo g;
  g.vendor = std::move(vendor);
  g.device_id = std::move(device);
  g.driver = std::move(driver);
  g.model = std::move(model);
  g.model_known = known;
  return g;
}

Snapshot with_gpus(std::vector<GpuInfo> gpus, Snapshot snapshot = fake_snapshot()) {
  snapshot.gpus = Metric<std::vector<GpuInfo>>::ok(std::move(gpus), SourceId{"/sys/class/drm"});
  return snapshot;
}

Snapshot with_environment(EnvironmentInfo env, Snapshot snapshot = fake_snapshot()) {
  snapshot.environment = Metric<EnvironmentInfo>::ok(std::move(env), SourceId{"test"});
  return snapshot;
}

std::string region_text(const vt::Frame& frame, const vt::LayoutPlan& plan, vt::PanelId panel) {
  std::string out;
  for (const auto& region : plan.regions) {
    if (region.panel != panel) continue;
    for (int y = region.box.y; y < region.box.y + region.box.h; ++y) out += row_text(frame, y) + '\n';
  }
  return out;
}

std::size_t hidden_index(const LayoutPlan& plan, std::string_view name) {
  for (std::size_t i = 0; i < plan.hidden.size(); ++i) {
    if (plan.hidden[i] == name) return i;
  }
  throw vt::test::Failure(std::format("'{}' is not in the hidden list", name));
}

VT_TEST(gpu_and_environment_cards_exist_only_when_their_source_speaks) {
  // Bare-metal defaults: no GPU adapters, nothing to say about the environment.
  Snapshot silent = fake_snapshot();
  VT_CHECK(!gpu_speaks(silent));
  VT_CHECK(!environment_speaks(silent));
  const auto silent_plan = plan_layout(120, 40, silent);
  for (const auto& region : silent_plan.regions) {
    VT_CHECK(region.panel != PanelId::Gpu && region.panel != PanelId::Environment);
  }
  VT_CHECK(silent_plan.hidden.empty());
  const auto silent_text = render(build_dashboard(120, 40, silent, DashboardState{}, plain_caps()));
  VT_CHECK(silent_text.find("GPU") == std::string::npos);
  VT_CHECK(silent_text.find("ENVIRONMENT") == std::string::npos);

  // Speaking sources each own exactly one region, with nothing hidden.
  Snapshot speaking = with_gpus({test_gpu("NVIDIA", "0x2684", "nvidia", "GeForce RTX 3080", true)});
  EnvironmentInfo env;
  env.container = true;
  env.detail = "docker";
  speaking.environment = Metric<EnvironmentInfo>::ok(env, SourceId{"test"});
  VT_CHECK(gpu_speaks(speaking));
  VT_CHECK(environment_speaks(speaking));
  const auto plan = plan_layout(120, 40, speaking);
  int gpu_regions = 0;
  int env_regions = 0;
  for (const auto& region : plan.regions) {
    gpu_regions += region.panel == PanelId::Gpu ? 1 : 0;
    env_regions += region.panel == PanelId::Environment ? 1 : 0;
  }
  VT_CHECK_EQ(gpu_regions, 1);
  VT_CHECK_EQ(env_regions, 1);
  VT_CHECK(plan.hidden.empty());

  // A source that dies mid-session simply stops having a region on the next
  // plan; no blank card survives it.
  const auto gone_plan = plan_layout(120, 40, fake_snapshot());
  for (const auto& region : gone_plan.regions) {
    VT_CHECK(region.panel != PanelId::Gpu && region.panel != PanelId::Environment);
  }
}

VT_TEST(gpu_card_renders_model_or_device_id_per_adapter) {
  const auto one = with_gpus({test_gpu("NVIDIA", "0x2684", "nvidia", "GeForce RTX 3080", true)});
  const auto one_text = render(build_dashboard(120, 40, one, DashboardState{}, plain_caps()));
  VT_CHECK(one_text.find("NVIDIA GeForce RTX 3080 (nvidia)") != std::string::npos);
  VT_CHECK(one_text.find("1 adapter") != std::string::npos);

  // Unknown model falls back to the PCI device id, never to a guessed name.
  const auto unknown =
      with_gpus({test_gpu("AMD", "0x73bf", "amdgpu", "", false)});
  const auto unknown_text =
      render(build_dashboard(120, 40, unknown, DashboardState{}, plain_caps()));
  VT_CHECK(unknown_text.find("AMD 0x73bf (amdgpu)") != std::string::npos);

  // Four adapters: one line each, all visible.
  std::vector<GpuInfo> four;
  for (int i = 0; i < 4; ++i) {
    four.push_back(test_gpu("NVIDIA", std::format("0x{:04x}", 0x2684 + i), "nvidia",
                            std::format("GPU {}", i), true));
  }
  const auto four_text = render(build_dashboard(120, 40, with_gpus(std::move(four)),
                                                DashboardState{}, plain_caps()));
  for (int i = 0; i < 4; ++i) {
    VT_CHECK(four_text.find(std::format("NVIDIA GPU {} (nvidia)", i)) != std::string::npos);
  }
  VT_CHECK(four_text.find("4 adapters") != std::string::npos);

  // Six adapters: the card grows into the slack and still shows every one.
  std::vector<GpuInfo> six;
  for (int i = 0; i < 6; ++i) {
    six.push_back(test_gpu("AMD", std::format("0x{:04x}", 0x73bf + i), "amdgpu",
                           std::format("Radeon {}", i), true));
  }
  const auto six_text = render(build_dashboard(120, 40, with_gpus(std::move(six)),
                                               DashboardState{}, plain_caps()));
  for (int i = 0; i < 6; ++i) {
    VT_CHECK(six_text.find(std::format("AMD Radeon {} (amdgpu)", i)) != std::string::npos);
  }
  VT_CHECK(six_text.find("more adapters") == std::string::npos);

  // ASCII mode: same facts, no Unicode.
  const auto ascii = render(build_dashboard(120, 40, one, DashboardState{}, plain_caps(false)));
  VT_CHECK(ascii.find("NVIDIA GeForce RTX 3080 (nvidia)") != std::string::npos);
  for (const char c : ascii) {
    VT_CHECK(static_cast<unsigned char>(c) < 0x80);
  }
}

VT_TEST(gpu_card_counts_adapters_it_cannot_show) {
  std::vector<GpuInfo> ten;
  for (int i = 0; i < 10; ++i) {
    ten.push_back(test_gpu("NVIDIA", std::format("0x{:04x}", 0x2680 + i), "nvidia",
                           std::format("A100 {}", i), true));
  }
  const auto text =
      render(build_dashboard(120, 40, with_gpus(std::move(ten)), DashboardState{}, plain_caps()));
  // The card is capped at eight adapter rows; the rest are counted, not lost.
  VT_CHECK(text.find("+3 more adapters") != std::string::npos);
  VT_CHECK(text.find("A100 6") != std::string::npos);
  VT_CHECK(text.find("A100 7 (") == std::string::npos);
}

VT_TEST(environment_strip_names_markers_and_limits) {
  EnvironmentInfo container;
  container.container = true;
  container.detail = "docker";
  container.cgroup_memory_limit = 8ULL << 30;
  const auto container_text =
      render(build_dashboard(100, 40, with_environment(container), DashboardState{}, plain_caps()));
  VT_CHECK(container_text.find(" ENV ") != std::string::npos);
  VT_CHECK(container_text.find("container") != std::string::npos);
  VT_CHECK(container_text.find("docker") != std::string::npos);
  VT_CHECK(container_text.find("mem limit 8.0 GiB") != std::string::npos);

  EnvironmentInfo vm;
  vm.virtual_machine = true;
  vm.detail = "KVM";
  const auto vm_text =
      render(build_dashboard(100, 40, with_environment(vm), DashboardState{}, plain_caps()));
  VT_CHECK(vm_text.find("vm") != std::string::npos);
  VT_CHECK(vm_text.find("KVM") != std::string::npos);

  EnvironmentInfo wsl;
  wsl.wsl = true;
  wsl.detail = "wsl";
  const auto wsl_text =
      render(build_dashboard(100, 40, with_environment(wsl), DashboardState{}, plain_caps()));
  VT_CHECK(wsl_text.find(" ENV wsl") != std::string::npos);  // no duplicated marker
  VT_CHECK(wsl_text.find("wsl wsl") == std::string::npos);

  EnvironmentInfo limited;
  limited.cgroup_cpu_limit = 1.5;
  const auto limit_text =
      render(build_dashboard(100, 40, with_environment(limited), DashboardState{}, plain_caps()));
  VT_CHECK(limit_text.find("cpu limit 1.50") != std::string::npos);
  VT_CHECK(limit_text.find("container") == std::string::npos);

  // The wide layout presents the same content as a titled card.
  const auto card_text =
      render(build_dashboard(240, 60, with_environment(container), DashboardState{}, plain_caps()));
  VT_CHECK(card_text.find("ENVIRONMENT") != std::string::npos);
  VT_CHECK(card_text.find("container \u00b7 docker \u00b7 mem limit 8.0 GiB") != std::string::npos);
}

VT_TEST(bare_metal_with_no_limits_renders_no_environment_surface) {
  Snapshot snapshot = fake_snapshot();  // detail says bare metal, no markers
  VT_CHECK(!environment_speaks(snapshot));
  for (const auto& size : {std::pair{100, 40}, std::pair{240, 60}, std::pair{80, 24}}) {
    const auto text = render(build_dashboard(size.first, size.second, snapshot, DashboardState{},
                                             plain_caps()));
    VT_CHECK(text.find("ENVIRONMENT") == std::string::npos);
    VT_CHECK(text.find(" ENV ") == std::string::npos);
    VT_CHECK(text.find("environment") == std::string::npos);  // not even in the footer
  }
}

VT_TEST(cpu_panel_is_byte_identical_with_and_without_a_cgroup_limit) {
  Snapshot plain = fake_snapshot();
  EnvironmentInfo capped;
  capped.container = true;
  capped.detail = "kubepods";
  capped.cgroup_cpu_limit = 4.0;
  Snapshot limited = plain;
  limited.environment = Metric<EnvironmentInfo>::ok(capped, SourceId{"test"});

  const auto plan_a = plan_layout(120, 40, plain);
  const auto frame_a = build_dashboard(120, 40, plain, DashboardState{}, plain_caps(), plan_a);
  const auto plan_b = plan_layout(120, 40, limited);
  const auto frame_b = build_dashboard(120, 40, limited, DashboardState{}, plain_caps(), plan_b);
  const Box* box_a = nullptr;
  const Box* box_b = nullptr;
  for (const auto& region : plan_a.regions) {
    if (region.panel == PanelId::Cpu) box_a = &region.box;
  }
  for (const auto& region : plan_b.regions) {
    if (region.panel == PanelId::Cpu) box_b = &region.box;
  }
  VT_CHECK(box_a != nullptr && box_b != nullptr);
  VT_CHECK_EQ(box_a->x, box_b->x);
  VT_CHECK_EQ(box_a->y, box_b->y);
  VT_CHECK_EQ(box_a->w, box_b->w);
  VT_CHECK_EQ(box_a->h, box_b->h);
  for (int y = box_a->y; y < box_a->y + box_a->h; ++y) {
    for (int x = box_a->x; x < box_a->x + box_a->w; ++x) {
      const auto& a = frame_a.at(x, y);
      const auto& b = frame_b.at(x, y);
      if (a.text != b.text || a.style.fg != b.style.fg || a.style.bg != b.style.bg ||
          a.style.bold != b.style.bold || a.continuation != b.continuation) {
        throw vt::test::Failure(std::format(
            "cpu cell {},{} differs once a cgroup cpu limit is present: '{}' vs '{}'", x, y,
            a.text, b.text));
      }
    }
  }
}

VT_TEST(context_cards_are_hidden_before_sensors_and_the_core_panels) {
  Snapshot snapshot = with_gpus({test_gpu("NVIDIA", "0x2684", "nvidia", "GeForce", true)});
  EnvironmentInfo env;
  env.container = true;
  env.detail = "docker";
  snapshot.environment = Metric<EnvironmentInfo>::ok(env, SourceId{"test"});
  SensorSet sensors;
  sensors.temps.push_back({"Package id 0", 87.0});
  snapshot.sensors = Metric<SensorSet>::ok(std::move(sensors), SourceId{"/sys/class/hwmon"});

  // At the documented minimum everything optional gives way, in the declared
  // order: environment, gpu, sensors, then the rest of the existing order.
  const auto plan = plan_layout(60, 10, snapshot);
  VT_CHECK(!plan.hidden.empty());
  VT_CHECK(hidden_index(plan, "environment") < hidden_index(plan, "gpu"));
  VT_CHECK(hidden_index(plan, "gpu") < hidden_index(plan, "sensors"));
  const auto text = render(build_dashboard(60, 10, snapshot, DashboardState{}, plain_caps(), plan));
  VT_CHECK(text.find("hidden: environment gpu sensors") != std::string::npos);

  // At 80x24 the process table still survives the cards being dropped.
  const auto plan_24 = plan_layout(80, 24, snapshot);
  const auto frame_24 =
      build_dashboard(80, 24, snapshot, DashboardState{}, plain_caps(), plan_24);
  const auto text_24 = render(frame_24);
  VT_CHECK(text_24.find("PROCESSES") != std::string::npos);
  VT_CHECK(text_24.find("testproc") != std::string::npos);
  bool gpu_visible = false;
  for (const auto& region : plan_24.regions) gpu_visible |= region.panel == PanelId::Gpu;
  VT_CHECK(!gpu_visible);
  VT_CHECK(text_24.find("hidden: environment gpu") != std::string::npos);
}

VT_TEST(frame_invariants_hold_with_context_cards_speaking) {
  Snapshot snapshot =
      with_gpus({test_gpu("NVIDIA", "0x2684", "nvidia", "GeForce RTX 3080", true),
                 test_gpu("AMD", "0x73bf", "amdgpu", "Radeon RX 6800", true)});
  EnvironmentInfo env;
  env.virtual_machine = true;
  env.detail = "KVM";
  env.cgroup_memory_limit = 16ULL << 30;
  snapshot.environment = Metric<EnvironmentInfo>::ok(env, SourceId{"test"});
  for (const auto& size : {std::pair{60, 10}, std::pair{80, 24}, std::pair{120, 40},
                           std::pair{240, 60}}) {
    const auto plan = plan_layout(size.first, size.second, snapshot);
    const auto frame = build_dashboard(size.first, size.second, snapshot, DashboardState{},
                                       plain_caps(), plan);
    check_frame_invariants(frame, plan, size.first, size.second);
  }
}

VT_TEST(disk_rows_show_throughput_when_the_window_exists) {
  Snapshot snapshot = fake_snapshot();
  auto disks = *snapshot.disks;
  disks[0].read_bps = 1024.0;
  disks[0].write_bps = 512.0;
  snapshot.disks = Metric<std::vector<DiskSample>>::ok(std::move(disks), SourceId{"test"});

  // 80x24: the full-width disk row has room for the rates after the tail.
  const auto text = render(build_dashboard(80, 24, snapshot, DashboardState{}, plain_caps()));
  VT_CHECK(text.find("r 1.0 KiB/s w 512 B/s") != std::string::npos);

  // 120x40: the gauge column is only 50 cells wide, so the rates yield their
  // place to the bar and tail instead of squeezing them.
  const auto narrow_text =
      render(build_dashboard(120, 40, snapshot, DashboardState{}, plain_caps()));
  VT_CHECK(narrow_text.find("r 1.0 KiB/s") == std::string::npos);
  const auto plan = plan_layout(120, 40, snapshot);
  const auto frame = build_dashboard(120, 40, snapshot, DashboardState{}, plain_caps(), plan);
  check_frame_invariants(frame, plan, 120, 40);
}

VT_TEST(disk_rates_drop_before_the_bar_and_show_no_placeholder) {
  Snapshot snapshot = fake_snapshot();
  auto disks = *snapshot.disks;
  // First tick: the window is absent, so neither rate exists yet.
  disks[0].read_bps = std::nullopt;
  disks[0].write_bps = std::nullopt;
  snapshot.disks = Metric<std::vector<DiskSample>>::ok(std::move(disks), SourceId{"test"});
  // The rate tiers live in the full disk table. 100x28 renders it (at 80x24
  // the disk compacts to its summary line to keep the cores visible, and the
  // compact path has no rates by design).
  const auto no_plan = plan_layout(100, 28, snapshot);
  const auto no_frame = build_dashboard(100, 28, snapshot, DashboardState{}, plain_caps(), no_plan);
  // Scoped to the disk panel: stray "r " letters live in process names and the
  // footer hints, so the panel region is the honest scope.
  const auto disk_text = region_text(no_frame, no_plan, PanelId::Disk);
  VT_CHECK(disk_text.find("r ") == std::string::npos);
  VT_CHECK(disk_text.find("w ") == std::string::npos);
  // A single-sided window is still no rate: both are required.
  auto half = *snapshot.disks;
  half[0].read_bps = 1024.0;
  snapshot.disks = Metric<std::vector<DiskSample>>::ok(std::move(half), SourceId{"test"});
  const auto one_sided = render(build_dashboard(100, 28, snapshot, DashboardState{}, plain_caps()));
  VT_CHECK(one_sided.find("r 1.0 KiB/s") == std::string::npos);

  // Per-mount independence: a second mount without rates stays quiet while the
  // first one speaks.
  auto two = *snapshot.disks;
  DiskSample second = two[0];
  second.mount_point = "/data";
  second.read_bps = 1024.0;
  second.write_bps = 512.0;
  two.push_back(second);
  two[0].read_bps = std::nullopt;
  two[0].write_bps = std::nullopt;
  snapshot.disks = Metric<std::vector<DiskSample>>::ok(std::move(two), SourceId{"test"});
  const auto mixed = render(build_dashboard(100, 28, snapshot, DashboardState{}, plain_caps()));
  VT_CHECK(mixed.find("r 1.0 KiB/s w 512 B/s") != std::string::npos);
  // The compact one-line summary is unchanged by any of this.
  const auto summary = render(build_dashboard(80, 14, snapshot, DashboardState{}, plain_caps()));
  VT_CHECK(summary.find(" DISK / 40%") != std::string::npos);
}

VT_TEST(network_rows_surface_error_counters_as_text) {
  Snapshot healthy = fake_snapshot();
  const auto healthy_text =
      render(build_dashboard(80, 24, healthy, DashboardState{}, plain_caps()));
  VT_CHECK(healthy_text.find("err ") == std::string::npos);

  Snapshot rx = fake_snapshot();
  auto ifaces = *rx.net;
  ifaces[0].rx_errs = 3;
  rx.net = Metric<std::vector<NetSample>>::ok(std::move(ifaces), SourceId{"test"});
  const auto plan = plan_layout(80, 24, rx);
  const auto frame = build_dashboard(80, 24, rx, DashboardState{}, plain_caps(), plan);
  const auto text = render(frame);
  VT_CHECK(text.find("err 3") != std::string::npos);
  // The count is emphasised in the warn role, but it is text either way.
  bool warn_seen = false;
  for (const auto& region : plan.regions) {
    if (region.panel != PanelId::Network) continue;
    for (int y = region.box.y; y < region.box.y + region.box.h; ++y) {
      const std::string row = row_text(frame, y);
      const auto pos = row.find("err 3");
      if (pos != std::string::npos) {
        const auto& cell = frame.at(static_cast<int>(pos), y);
        VT_CHECK_EQ(static_cast<int>(cell.style.fg), static_cast<int>(ColorRole::Warn));
        warn_seen = true;
      }
    }
  }
  VT_CHECK(warn_seen);

  // Transmit errors count the same way.
  Snapshot tx = fake_snapshot();
  auto tx_ifaces = *tx.net;
  tx_ifaces[0].tx_errs = 5;
  tx.net = Metric<std::vector<NetSample>>::ok(std::move(tx_ifaces), SourceId{"test"});
  VT_CHECK(render(build_dashboard(80, 24, tx, DashboardState{}, plain_caps()))
               .find("err 5") != std::string::npos);
}

VT_TEST(network_ipv6_shows_at_wide_widths_only) {
  Snapshot snapshot = fake_snapshot();
  auto ifaces = *snapshot.net;
  ifaces[0].ipv6 = "2001:db8::1";
  NetSample plain = ifaces[0];
  plain.name = "eth1";
  plain.ipv6 = "";
  ifaces.push_back(plain);
  snapshot.net = Metric<std::vector<NetSample>>::ok(std::move(ifaces), SourceId{"test"});

  // A stacked layout at 160 columns gives the network panel the full width, so
  // the second address column earns its place. (The wide layout's gauge column
  // never reaches the 96-cell tier.)
  const auto wide_text =
      render(build_dashboard(160, 23, snapshot, DashboardState{}, plain_caps()));
  VT_CHECK(wide_text.find("2001:db8::1") != std::string::npos);
  // An interface without an address keeps its row shape; the column shows
  // nothing in its place.
  const auto wide_plan = plan_layout(160, 23, snapshot);
  const auto wide_frame =
      build_dashboard(160, 23, snapshot, DashboardState{}, plain_caps(), wide_plan);
  int v6_rows = 0;
  for (const auto& region : wide_plan.regions) {
    if (region.panel != PanelId::Network) continue;
    for (int y = region.box.y; y < region.box.y + region.box.h; ++y) {
      if (row_text(wide_frame, y).find("2001:db8::1") != std::string::npos) ++v6_rows;
    }
  }
  VT_CHECK_EQ(v6_rows, 1);
  VT_CHECK(wide_text.find("eth1") != std::string::npos);

  const auto narrow_text =
      render(build_dashboard(80, 24, snapshot, DashboardState{}, plain_caps()));
  VT_CHECK(narrow_text.find("2001:db8::1") == std::string::npos);
}

VT_TEST(network_idle_dimming_and_overflow_survive_the_new_segments) {
  Snapshot snapshot = fake_snapshot();
  auto ifaces = *snapshot.net;
  // The interface with errors carries the most traffic, so it survives the
  // overflow cut; the idle tail is what gets counted away.
  ifaces[0].rx_bps = 200000.0;
  ifaces[0].tx_bps = 100000.0;
  ifaces[0].rx_errs = 2;
  for (const auto& name : {"br-a", "br-b", "br-c"}) {
    NetSample bridge = ifaces[0];
    bridge.name = name;
    bridge.rx_bps = 1000.0;
    bridge.tx_bps = 500.0;
    bridge.rx_errs = 0;
    ifaces.push_back(bridge);
  }
  snapshot.net = Metric<std::vector<NetSample>>::ok(std::move(ifaces), SourceId{"test"});
  // Four interfaces against a three-row panel force the overflow path.
  const auto plan = plan_layout(80, 24, snapshot);
  const auto frame = build_dashboard(80, 24, snapshot, DashboardState{}, plain_caps(), plan);
  const auto text = region_text(frame, plan, PanelId::Network);
  VT_CHECK(text.find("err 2") != std::string::npos);
  VT_CHECK(text.find("+2 more interfaces") != std::string::npos);
  check_frame_invariants(frame, plan, 80, 24);
}

VT_TEST(battery_time_renders_when_reported) {
  Snapshot snapshot = fake_snapshot();
  SensorSet sensors;
  sensors.temps.push_back({"Package id 0", 60.0});
  sensors.battery = BatteryReading{"BAT0", 64, "Discharging", 7500};
  snapshot.sensors = Metric<SensorSet>::ok(std::move(sensors), SourceId{"/sys/class/hwmon"});

  const auto text = render(build_dashboard(190, 47, snapshot, DashboardState{}, plain_caps()));
  VT_CHECK(text.find("battery") != std::string::npos);
  VT_CHECK(text.find("64% Discharging 2h 05m") != std::string::npos);
  const auto strip = render(build_dashboard(80, 40, snapshot, DashboardState{}, plain_caps()));
  VT_CHECK(strip.find("batt 64% Discharging 2h 05m") != std::string::npos);

  // Without an estimate the row keeps its original shape: charge and state
  // render, no duration appears.
  SensorSet untimed;
  untimed.temps.push_back({"Package id 0", 60.0});
  untimed.battery = BatteryReading{"BAT0", 64, "Discharging", std::nullopt};
  Snapshot plain = fake_snapshot();
  plain.sensors = Metric<SensorSet>::ok(std::move(untimed), SourceId{"/sys/class/hwmon"});
  const auto no_time = render(build_dashboard(190, 47, plain, DashboardState{}, plain_caps()));
  VT_CHECK(no_time.find("64% Discharging") != std::string::npos);
  VT_CHECK(no_time.find("2h 05m") == std::string::npos);

  // ASCII: the separator changes, the duration does not.
  const auto ascii = render(build_dashboard(80, 40, snapshot, DashboardState{}, plain_caps(false)));
  VT_CHECK(ascii.find("batt 64% Discharging 2h 05m") != std::string::npos);
}

VT_TEST(sensors_badge_states_the_tier_age) {
  Snapshot stale = fake_snapshot();
  SensorSet sensors;
  sensors.temps.push_back({"Package id 0", 87.0});
  stale.sensors = Metric<SensorSet>::ok(std::move(sensors), SourceId{"/sys/class/hwmon"});
  stale.sensors_age = std::chrono::milliseconds{8000};

  const auto plan = plan_layout(190, 47, stale);
  const auto frame = build_dashboard(190, 47, stale, DashboardState{}, plain_caps(), plan);
  bool badge_seen = false;
  for (const auto& region : plan.regions) {
    if (region.panel != PanelId::Sensors) continue;
    const std::string title = row_text(frame, region.box.y);
    VT_CHECK(title.find("SENSORS") != std::string::npos);
    VT_CHECK(title.find("8s") != std::string::npos);
    badge_seen = true;
  }
  VT_CHECK(badge_seen);

  // Fresh readings say nothing about age.
  Snapshot fresh = stale;
  fresh.sensors_age = std::chrono::milliseconds{0};
  const auto fresh_plan = plan_layout(190, 47, fresh);
  const auto fresh_frame = build_dashboard(190, 47, fresh, DashboardState{}, plain_caps(), fresh_plan);
  for (const auto& region : fresh_plan.regions) {
    if (region.panel != PanelId::Sensors) continue;
    const std::string title = row_text(fresh_frame, region.box.y);
    VT_CHECK(title.find("SENSORS") != std::string::npos);
    VT_CHECK(title.find("s") == std::string::npos);  // no age digits on a fresh tier
  }
}

VT_TEST(process_badge_names_dropped_processes_only_when_there_are_any) {
  Snapshot complete = fake_snapshot();
  const auto complete_text =
      render(build_dashboard(80, 24, complete, DashboardState{}, plain_caps()));
  VT_CHECK(complete_text.find("100 procs") != std::string::npos);
  VT_CHECK(complete_text.find("dropped") == std::string::npos);

  Snapshot overflow = fake_snapshot();
  ProcessSummary summary = *overflow.processes;
  summary.dropped = 12;
  overflow.processes = Metric<ProcessSummary>::ok(std::move(summary), SourceId{"test"});
  const auto overflow_text =
      render(build_dashboard(80, 24, overflow, DashboardState{}, plain_caps()));
  VT_CHECK(overflow_text.find("100 procs (+12 dropped)") != std::string::npos);

  // Dropped and age compose in that order.
  overflow.processes_age = std::chrono::milliseconds{5000};
  const auto aged = render(build_dashboard(80, 24, overflow, DashboardState{}, plain_caps()));
  VT_CHECK(aged.find("100 procs (+12 dropped)  5s") != std::string::npos);
}

// --- wide-layout balance and filter-mode visibility.

int left_column_width(const LayoutPlan& plan) {
  for (const auto& region : plan.regions) {
    if (region.panel == PanelId::Cpu) return region.box.w;
  }
  return 0;
}

VT_TEST(gauge_column_grows_with_width_and_caps) {
  const std::pair<int, int> expected[] = {{110, 50}, {120, 50}, {180, 60},
                                          {220, 73}, {240, 80}, {300, 100}, {318, 100}};
  for (const auto& [width, want] : expected) {
    const auto plan = plan_layout(width, 40, fake_snapshot());
    VT_CHECK_EQ(left_column_width(plan), want);
  }
}

VT_TEST(surplus_height_becomes_canvas_not_a_stretched_box) {
  // One interface, one mount, no sensors, no GPU: nothing can honestly use
  // 31 spare rows, so the cards stay at their maxima and the rest is canvas.
  const auto plan = plan_layout(180, 50, fake_snapshot());
  int net_height = 0;
  int canvas_height = 0;
  for (const auto& region : plan.regions) {
    if (region.panel == PanelId::Network) net_height = region.box.h;
    if (region.panel == PanelId::Canvas) canvas_height = region.box.h;
  }
  VT_CHECK_EQ(net_height, 3);  // title + one interface row + border, not 34
  VT_CHECK_EQ(canvas_height, 31);
  check_frame_invariants(build_dashboard(180, 50, fake_snapshot(), DashboardState{}, plain_caps(),
                                         plan),
                         plan, 180, 50);
  // Canvas is never named: not in the hidden list, not focusable.
  VT_CHECK(plan.hidden.empty());
  VT_CHECK(panel_for_focus(-1) == nullptr || panel_for_focus(-1)->id != PanelId::Canvas);
  const auto text = render(build_dashboard(180, 50, fake_snapshot(), DashboardState{}, plain_caps(), plan));
  VT_CHECK(text.find("hidden: canvas") == std::string::npos);
}

VT_TEST(canvas_region_renders_nothing_but_background) {
  const auto plan = plan_layout(180, 50, fake_snapshot());
  const auto frame = build_dashboard(180, 50, fake_snapshot(), DashboardState{}, plain_caps(), plan);
  for (const auto& region : plan.regions) {
    if (region.panel != PanelId::Canvas) continue;
    for (int y = region.box.y; y < region.box.y + region.box.h; ++y) {
      const std::string row = row_text(frame, y);
      const std::string trimmed = row.substr(static_cast<std::size_t>(region.box.x),
                                             static_cast<std::size_t>(region.box.w));
      VT_CHECK(trimmed.find_first_not_of(' ') == std::string::npos);
    }
  }
}

VT_TEST(filler_caps_apply_when_cards_speak) {
  Snapshot snapshot = fake_snapshot();
  SensorSet sensors;
  sensors.temps.push_back({"Package id 0", 87.0});
  snapshot.sensors = Metric<SensorSet>::ok(std::move(sensors), SourceId{"/sys/class/hwmon"});
  snapshot.gpus = Metric<std::vector<GpuInfo>>::ok(
      std::vector<GpuInfo>{GpuInfo{"NVIDIA", "0x2684", "nvidia", "GeForce", true}},
      SourceId{"/sys/class/drm"});
  EnvironmentInfo env;
  env.container = true;
  snapshot.environment = Metric<EnvironmentInfo>::ok(env, SourceId{"test"});

  const auto plan = plan_layout(180, 50, snapshot);
  int sensors_height = 0;
  int gpu_height = 0;
  int canvas_height = 0;
  for (const auto& region : plan.regions) {
    if (region.panel == PanelId::Sensors) sensors_height = region.box.h;
    if (region.panel == PanelId::Gpu) gpu_height = region.box.h;
    if (region.panel == PanelId::Canvas) canvas_height = region.box.h;
  }
  // Two temps + no battery/fans: sensors_max = 2 + 2. One adapter: gpu 3.
  VT_CHECK(sensors_height <= 4);
  VT_CHECK(gpu_height <= 3);
  VT_CHECK(canvas_height >= 0);
  check_frame_invariants(build_dashboard(180, 50, snapshot, DashboardState{}, plain_caps(), plan),
                         plan, 180, 50);
}

VT_TEST(filter_prompt_shows_while_the_field_is_open) {
  DashboardState filtering;
  filtering.mode = "filter";
  filtering.filter = "zzz";
  const auto plan = plan_layout(120, 40, fake_snapshot());
  const auto frame = build_dashboard(120, 40, fake_snapshot(), filtering, plain_caps(), plan);
  const auto footer = region_text(frame, plan, PanelId::Footer);
  VT_CHECK(footer.find("filter: zzz_") != std::string::npos);
  VT_CHECK(footer.find("Enter apply") != std::string::npos);
  VT_CHECK(footer.find("Esc cancel") != std::string::npos);
  VT_CHECK(footer.find("q quit") == std::string::npos);  // the hint made way

  // An empty field still names the mode.
  DashboardState empty_field;
  empty_field.mode = "filter";
  const auto empty_frame =
      build_dashboard(120, 40, fake_snapshot(), empty_field, plain_caps(), plan);
  VT_CHECK(region_text(empty_frame, plan, PanelId::Footer).find("filter: _") != std::string::npos);

  // Normal mode keeps the hints and shows no prompt.
  const auto normal = region_text(
      build_dashboard(120, 40, fake_snapshot(), DashboardState{}, plain_caps(), plan),
      plan, PanelId::Footer);
  VT_CHECK(normal.find("filter: ") == std::string::npos);
  VT_CHECK(normal.find("q quit") != std::string::npos);

  // ASCII: same shapes, no Unicode.
  const auto ascii_footer = region_text(
      build_dashboard(120, 40, fake_snapshot(), filtering, plain_caps(false), plan),
      plan, PanelId::Footer);
  VT_CHECK(ascii_footer.find("filter: zzz_") != std::string::npos);
  VT_CHECK(ascii_footer.find("Enter apply") != std::string::npos);
  for (const char c : ascii_footer) {
    VT_CHECK(static_cast<unsigned char>(c) < 0x80);
  }
}

VT_TEST(active_filter_is_named_on_the_process_badge) {
  DashboardState filtered;
  filtered.filter = "nginx";
  const auto plan = plan_layout(120, 40, fake_snapshot());
  const auto frame = build_dashboard(120, 40, fake_snapshot(), filtered, plain_caps(), plan);
  const auto processes = region_text(frame, plan, PanelId::Processes);
  VT_CHECK(processes.find("filter: nginx") != std::string::npos);
  VT_CHECK(processes.find("100 procs") != std::string::npos);

  // While the field is open the footer prompt carries the text instead.
  DashboardState editing = filtered;
  editing.mode = "filter";
  const auto editing_frame =
      build_dashboard(120, 40, fake_snapshot(), editing, plain_caps(), plan);
  VT_CHECK(region_text(editing_frame, plan, PanelId::Processes).find("filter: nginx") ==
           std::string::npos);
  VT_CHECK(region_text(editing_frame, plan, PanelId::Footer).find("filter: nginx_") !=
           std::string::npos);

  // An empty filter adds nothing.
  const auto plain_text = region_text(
      build_dashboard(120, 40, fake_snapshot(), DashboardState{}, plain_caps(), plan),
      plan, PanelId::Processes);
  VT_CHECK(plain_text.find("filter:") == std::string::npos);
}

VT_TEST(frame_invariants_hold_at_wide_and_ultrawide_sizes) {
  for (const auto& size : {std::pair{180, 50}, std::pair{318, 80}}) {
    const auto snapshot = fake_machine(FakeMachine{.cores = 8, .sockets = 2});
    const auto plan = plan_layout(size.first, size.second, snapshot);
    const auto frame =
        build_dashboard(size.first, size.second, snapshot, DashboardState{}, plain_caps(), plan);
    check_frame_invariants(frame, plan, size.first, size.second);
  }
}

// --- panel selection and zoom (ui-shell-and-config) -------------------------

namespace {

int covered_area(const LayoutPlan& plan) {
  int area = 0;
  for (const auto& region : plan.regions) area += region.box.w * region.box.h;
  return area;
}

bool has_panel(const LayoutPlan& plan, PanelId id) {
  for (const auto& region : plan.regions) {
    if (region.panel == id) return true;
  }
  return false;
}

const Box& box_of(const LayoutPlan& plan, PanelId id) {
  for (const auto& region : plan.regions) {
    if (region.panel == id) return region.box;
  }
  throw vt::test::Failure(std::format("no region for panel {}", static_cast<int>(id)));
}

}  // namespace

VT_TEST(panel_for_section_maps_the_info_vocabulary) {
  const auto cpu = panel_for_section("cpu");
  VT_CHECK(cpu.has_value());
  VT_CHECK(*cpu == PanelId::Cpu);
  const auto environment = panel_for_section("environment");
  VT_CHECK(environment.has_value());
  VT_CHECK(*environment == PanelId::Environment);
  VT_CHECK(!panel_for_section("system").has_value());  // the header is not a panel
  VT_CHECK(!panel_for_section("nope").has_value());
}

VT_TEST(validate_panel_selection_names_system_and_unknown) {
  const auto system_error = validate_panel_selection({"cpu", "system"});
  VT_CHECK(system_error.has_value());
  VT_CHECK(system_error->find("header is always shown") != std::string::npos);
  const auto unknown = validate_panel_selection({"nope"});
  VT_CHECK(unknown.has_value());
  VT_CHECK(unknown->find("valid panels") != std::string::npos);
  VT_CHECK(unknown->find("memory") != std::string::npos);
  VT_CHECK(!validate_panel_selection({"cpu", "network"}).has_value());
}

VT_TEST(panel_selection_limits_the_plan_and_still_tiles) {
  const Snapshot snapshot = fake_snapshot();
  PanelSelection selection;
  selection.limited = true;
  selection.panels = {PanelId::Cpu, PanelId::Network};
  const auto plan = plan_layout(120, 40, snapshot, selection);
  VT_CHECK_EQ(covered_area(plan), 120 * 40);
  VT_CHECK(has_panel(plan, PanelId::Cpu));
  VT_CHECK(has_panel(plan, PanelId::Network));
  VT_CHECK(!has_panel(plan, PanelId::Memory));
  VT_CHECK(!has_panel(plan, PanelId::Disk));
  VT_CHECK(!has_panel(plan, PanelId::Processes));
  // Excluded panels were chosen away, not dropped for height: no hidden note.
  VT_CHECK(plan.hidden.empty());
}

VT_TEST(panel_selection_absent_card_vanishes_leaving_canvas) {
  // fake_snapshot exposes no sensors: selecting sensors alone shows no card,
  // no placeholder, and the interior is deliberate canvas.
  const Snapshot snapshot = fake_snapshot();
  PanelSelection selection;
  selection.limited = true;
  selection.panels = {PanelId::Sensors};
  const auto plan = plan_layout(80, 24, snapshot, selection);
  VT_CHECK_EQ(covered_area(plan), 80 * 24);
  VT_CHECK(!has_panel(plan, PanelId::Sensors));
  VT_CHECK(!has_panel(plan, PanelId::Cpu));
  VT_CHECK(has_panel(plan, PanelId::Canvas));
  VT_CHECK(plan.hidden.empty());
  const auto text = render(
      build_dashboard(80, 24, snapshot, DashboardState{}, plain_caps(), plan));
  VT_CHECK(text.find("SENSORS") == std::string::npos);
  VT_CHECK(text.find("Package") == std::string::npos);
}

VT_TEST(panel_selection_sacrifice_names_only_selected_panels) {
  // At the minimum size the unzoomed default plan drops processes; with a
  // selection of the same three panels the drop is named exactly the same,
  // while disk and network (excluded, not dropped) are never named.
  const Snapshot snapshot = fake_snapshot();
  PanelSelection selection;
  selection.limited = true;
  selection.panels = {PanelId::Cpu, PanelId::Memory, PanelId::Processes};
  const auto plan = plan_layout(60, 10, snapshot, selection);
  VT_CHECK_EQ(covered_area(plan), 60 * 10);
  VT_CHECK(!plan.hidden.empty());
  bool named_processes = false;
  for (const auto& name : plan.hidden) {
    named_processes = named_processes || name == "processes";
    VT_CHECK(name != "disk");
    VT_CHECK(name != "network");
  }
  VT_CHECK(named_processes);
}

VT_TEST(zoom_plan_spans_the_interior_and_tiles) {
  const Snapshot snapshot = fake_snapshot();
  PanelSelection selection;
  selection.zoom = PanelId::Processes;
  const auto plan = plan_layout(120, 40, snapshot, selection);
  VT_CHECK_EQ(plan.regions.size(), std::size_t{3});
  VT_CHECK_EQ(covered_area(plan), 120 * 40);
  const Box& box = box_of(plan, PanelId::Processes);
  VT_CHECK_EQ(box.x, 0);
  VT_CHECK_EQ(box.y, 1);
  VT_CHECK_EQ(box.w, 120);
  VT_CHECK_EQ(box.h, 38);
  VT_CHECK(plan.hidden.empty());
  // Header and footer keep their bands.
  VT_CHECK_EQ(box_of(plan, PanelId::Header).h, 1);
  VT_CHECK_EQ(box_of(plan, PanelId::Footer).h, 1);
}

VT_TEST(zoom_recomputes_the_cpu_layout_for_the_tall_interior) {
  const Snapshot snapshot = fake_machine(FakeMachine{.cores = 8});
  PanelSelection selection;
  selection.zoom = PanelId::Cpu;
  const auto plan = plan_layout(80, 40, snapshot, selection);
  VT_CHECK(plan.cpu.valid);
  VT_CHECK_EQ(plan.cpu.hidden, 0);  // every core individually visible
}

VT_TEST(zoom_footer_names_the_restore_key_and_never_hidden_panels) {
  const Snapshot snapshot = fake_snapshot();
  DashboardState state;
  state.zoomed = true;
  PanelSelection selection;
  selection.zoom = PanelId::Memory;
  const auto plan = plan_layout(60, 10, snapshot, selection);
  const auto text =
      render(build_dashboard(60, 10, snapshot, state, plain_caps(), plan));
  VT_CHECK(text.find("z restore all panels") != std::string::npos);
  VT_CHECK(text.find("hidden") == std::string::npos);

  // The same size unzoomed does name what it dropped: the suppression is the
  // zoom's, not the size's.
  const auto unzoomed_text =
      render(build_dashboard(60, 10, snapshot, DashboardState{}, plain_caps()));
  VT_CHECK(unzoomed_text.find("hidden") != std::string::npos);
}

// --- explain overlay rendering (explain-overlay) -----------------------------

VT_TEST(explain_overlay_replaces_panels_and_keeps_the_frame) {
  const Snapshot snapshot = fake_snapshot();
  DashboardState state;
  state.mode = "explain";
  const std::string explain = explain_text(snapshot, false);
  state.explain = explain;
  const auto text = render(build_dashboard(120, 40, snapshot, state, plain_caps()));
  VT_CHECK(text.find("EXPLAIN") != std::string::npos);
  VT_CHECK(text.find("sampling window") != std::string::npos);
  VT_CHECK(text.find("cpu \u2014 current") != std::string::npos);
  VT_CHECK(text.find("sensors \u2014 absent") != std::string::npos);
  // The data panels are replaced; the header and footer are not.
  VT_CHECK(text.find("MEMORY") == std::string::npos);
  VT_CHECK(text.find("PROCESSES") == std::string::npos);
  VT_CHECK(text.find("load ") != std::string::npos);
  VT_CHECK(text.find("focus:") != std::string::npos);
}

VT_TEST(explain_overlay_hints_at_overflow) {
  // More lines than rows: the scroll hint row names the range, like help.
  Snapshot snapshot = fake_machine(FakeMachine{.cores = 64});
  DashboardState state;
  state.mode = "explain";
  const std::string explain = explain_text(snapshot, false);
  state.explain = explain;
  const auto text = render(build_dashboard(80, 14, snapshot, state, plain_caps()));
  VT_CHECK(text.find(" EXPLAIN ") != std::string::npos);
  VT_CHECK(text.find(" of ") != std::string::npos);  // the 1-N of M scroll hint
  // The clipped content is reachable by scrolling, not lost.
  state.scroll = 100;
  const auto scrolled = render(build_dashboard(80, 14, snapshot, state, plain_caps()));
  VT_CHECK(scrolled.find("environment \u2014 current") != std::string::npos);
}

VT_TEST(explain_overlay_survives_ascii_mode) {
  const Snapshot snapshot = fake_snapshot();
  DashboardState state;
  state.mode = "explain";
  const std::string explain = explain_text(snapshot, true);
  state.explain = explain;
  const auto text = render(build_dashboard(80, 24, snapshot, state, plain_caps(false)));
  VT_CHECK(text.find("EXPLAIN") != std::string::npos);
  VT_CHECK(text.find("cpu - current") != std::string::npos);
}

// --- overlay replacement completeness (dashboard-render-fixes) ---------------

namespace {

std::string row_slice(const vt::Frame& frame, int y, int x0, int x1) {
  std::string out;
  for (int x = x0; x <= x1 && x < frame.width(); ++x) {
    const auto& cell = frame.at(x, y);
    if (!cell.continuation) out += cell.text;
  }
  return out;
}

// An overlay box spans the interior band: rows 0 and height-1 keep the header
// and footer, so its content is rows 2..height-3 between the border columns.
std::string overlay_interior(const vt::Frame& frame) {
  std::string out;
  for (int y = 2; y + 2 < frame.height(); ++y) {
    out += row_slice(frame, y, 1, frame.width() - 2);
    out += '\n';
  }
  return out;
}

// A dashboard worth bleeding: process rows, memory gauges and mount rows are
// all present behind the overlay.
Snapshot busy_dashboard_snapshot() {
  return with_processes_on(fake_snapshot(),
                           {process(4242, "bleedproc", "bleeduser", 42.0, 512),
                            process(5353, "secondproc", "bleeduser", 12.0, 256)});
}

void require_clean_interior(const vt::Frame& frame, bool ascii) {
  const std::string interior = overlay_interior(frame);
  for (const std::string_view token : {"bleedproc", "secondproc", "bleeduser", "GiB",
                                       "PROCESSES", "MEMORY", "NETWORK", "DISK"}) {
    if (interior.find(token) != std::string::npos) {
      throw vt::test::Failure(
          std::format("overlay interior still shows '{}':\n{}", token, interior));
    }
  }
  // Borders from the panels underneath are the other half of the bleed.
  if (ascii) {
    VT_CHECK(interior.find('|') == std::string::npos);
  } else {
    VT_CHECK(interior.find("\u2502") == std::string::npos);
    VT_CHECK(interior.find("\u2500") == std::string::npos);
  }
}

}  // namespace

VT_TEST(overlay_help_clears_the_underlying_panels) {
  const Snapshot snapshot = busy_dashboard_snapshot();
  DashboardState open;
  open.mode = "help";
  open.help = help_text();
  for (const int width : {100, 120}) {
    const int height = width == 100 ? 24 : 40;
    // Positive control: the same frame without the overlay does show the data,
    // so an empty interior would mean the fixture, not just the fix.
    const std::string base =
        render(build_dashboard(width, height, snapshot, DashboardState{}, plain_caps()));
    VT_CHECK(base.find("bleedproc") != std::string::npos);
    VT_CHECK(base.find("GiB") != std::string::npos);

    const auto frame = build_dashboard(width, height, snapshot, open, plain_caps());
    require_clean_interior(frame, false);
    const std::string text = render(frame);
    VT_CHECK(text.find("KEYS") != std::string::npos);
    VT_CHECK(text.find("testhost") != std::string::npos);  // header kept
    VT_CHECK(text.find("focus:") != std::string::npos);     // footer kept
    VT_CHECK(text.find("filter processes") != std::string::npos);  // help content present
  }
}

VT_TEST(overlay_explain_clears_the_underlying_panels) {
  const Snapshot snapshot = busy_dashboard_snapshot();
  DashboardState state;
  state.mode = "explain";
  const std::string explain = explain_text(snapshot, false);
  state.explain = explain;
  for (const int width : {100, 120}) {
    const int height = width == 100 ? 24 : 40;
    const auto frame = build_dashboard(width, height, snapshot, state, plain_caps());
    require_clean_interior(frame, false);
    const std::string text = render(frame);
    VT_CHECK(text.find(" EXPLAIN ") != std::string::npos);
    VT_CHECK(text.find("cpu \u2014 current") != std::string::npos);
    VT_CHECK(text.find("testhost") != std::string::npos);
    VT_CHECK(text.find("focus:") != std::string::npos);
  }
}

VT_TEST(overlay_detail_clears_the_underlying_panels) {
  const Snapshot snapshot = busy_dashboard_snapshot();
  DashboardState state;
  state.mode = "detail";
  for (const int width : {100, 120}) {
    const int height = width == 100 ? 24 : 40;
    const auto frame = build_dashboard(width, height, snapshot, state, plain_caps());
    require_clean_interior(frame, false);
    const std::string text = render(frame);
    VT_CHECK(text.find(" CORES ") != std::string::npos);
    VT_CHECK(text.find("c0") != std::string::npos);
    VT_CHECK(text.find("testhost") != std::string::npos);
    VT_CHECK(text.find("focus:") != std::string::npos);
  }
}

VT_TEST(overlay_clearing_holds_in_ascii_mode) {
  const Snapshot snapshot = busy_dashboard_snapshot();
  for (const std::string_view mode : {"help", "explain", "detail"}) {
    DashboardState state;
    state.mode = std::string(mode);
    const std::string help{help_text()};
    const std::string explain = explain_text(snapshot, true);
    state.help = help;
    state.explain = explain;
    const auto frame = build_dashboard(80, 24, snapshot, state, plain_caps(false));
    require_clean_interior(frame, true);
    for (const char c : render(frame)) VT_CHECK(static_cast<unsigned char>(c) < 0x80);
  }
}

VT_TEST(overlay_tiny_boxes_are_unreachable_and_safe) {
  // Below the minimum size the dashboard never reaches an overlay branch; the
  // guard in help_panel/detail_panel is belt and braces for hand-built plans.
  const Snapshot snapshot = busy_dashboard_snapshot();
  DashboardState state;
  state.mode = "help";
  state.help = help_text();
  const std::string text = render(build_dashboard(40, 8, snapshot, state, plain_caps()));
  VT_CHECK(text.find("too small") != std::string::npos);
}

VT_TEST(overlay_close_restores_the_zoomed_paused_dashboard) {
  const Snapshot snapshot = busy_dashboard_snapshot();
  DashboardState zoomed;
  zoomed.zoomed = true;
  zoomed.paused = true;
  zoomed.paused_at = "14:03:22";
  PanelSelection selection;
  selection.zoom = PanelId::Processes;
  const auto plan = plan_layout(120, 40, snapshot, selection);

  const Frame baseline = build_dashboard(120, 40, snapshot, zoomed, plain_caps(), plan);
  VT_CHECK(render(baseline).find("bleedproc") != std::string::npos);  // zoomed table

  DashboardState with_help = zoomed;
  with_help.mode = "help";
  with_help.help = help_text();
  const Frame help_frame = build_dashboard(120, 40, snapshot, with_help, plain_caps(), plan);
  require_clean_interior(help_frame, false);
  const std::string help_text_rendered = render(help_frame);
  VT_CHECK(help_text_rendered.find("[PAUSED @14:03:22]") != std::string::npos);
  VT_CHECK(help_text_rendered.find("z restore all panels") != std::string::npos);
  VT_CHECK(help_frame != baseline);  // the overlay replaced the interior

  // Closing is a state change only: the zoomed, paused dashboard is unchanged.
  const Frame restored = build_dashboard(120, 40, snapshot, zoomed, plain_caps(), plan);
  VT_CHECK(restored == baseline);
  VT_CHECK(render(restored).find("bleedproc") != std::string::npos);
}

// The narrow sacrifice order: the context strips, then disk and network to
// their one-line summaries, then the CPU down to the heat strip — never to the
// summary while a row can still be found elsewhere. Every supported size must
// either represent every core (numeric cells or one glyph per core) or state
// the hidden count, and only panels that really left the screen may be named.
VT_TEST(narrow_layout_matrix_keeps_cores_or_states_the_count) {
  const std::pair<int, int> sizes[] = {{60, 14}, {72, 20}, {80, 24}, {100, 24},
                                       {109, 24}, {110, 24}, {120, 40}, {200, 52}};
  std::vector<std::pair<std::string, Snapshot>> fixtures;
  for (const int cores : {8, 32, 128, 256}) {
    FakeMachine machine;
    machine.cores = cores;
    machine.sockets = 2;
    fixtures.emplace_back(std::format("{} cores", cores), fake_machine(machine));
  }
  {  // Sparse kernel numbering: cpu0, cpu2, cpu3 and cpu5 exist; 1 and 4 do not.
    Snapshot sparse = fake_machine(FakeMachine{.cores = 4, .sockets = 1});
    CpuSample cpu = *sparse.cpu;
    const int indices[4] = {0, 2, 3, 5};
    for (int i = 0; i < 4; ++i) cpu.cores[static_cast<std::size_t>(i)].index = indices[i];
    sparse.cpu = Metric<CpuSample>::ok(std::move(cpu), SourceId{"test"});
    fixtures.emplace_back("sparse", std::move(sparse));
  }
  {  // A cgroup that excludes every fifth core, and unreadable rates besides.
    FakeMachine machine;
    machine.cores = 32;
    machine.sockets = 2;
    machine.cpuset_known = true;
    for (int i = 0; i < 32; ++i) {
      if (i % 5 != 0) machine.allowed_cpus.insert(i);
    }
    machine.unread_percent_every = 7;
    fixtures.emplace_back("cpuset/unread", fake_machine(machine));
  }

  const auto absent = [](const LayoutPlan& plan, PanelId id) {
    for (const auto& region : plan.regions) {
      if (region.panel == id) return false;
    }
    return true;
  };

  for (const auto& [name, snapshot] : fixtures) {
    for (const auto& [width, height] : sizes) {
      const auto plan = plan_layout(width, height, snapshot);
      const auto frame = build_dashboard(width, height, snapshot, DashboardState{},
                                         plain_caps(), plan);
      check_frame_invariants(frame, plan, width, height);
      VT_CHECK(plan.cpu.shown + plan.cpu.hidden > 0);
      const std::string text = render(frame);
      if (plan.cpu.mode == CpuViewMode::Summary) {
        // The representation is allowed to degrade; silence is not.
        VT_CHECK(text.find("shown") != std::string::npos);
      } else if (name == "sparse") {
        const CoreCoverage coverage = core_coverage(frame, plan);
        for (const int index : {0, 2, 3, 5}) VT_CHECK(coverage.labels.contains(index));
        VT_CHECK(!coverage.labels.contains(1));
        VT_CHECK(!coverage.labels.contains(4));
      } else {
        require_core_coverage(frame, plan, plan.cpu.shown);
      }
      for (const auto& hidden : plan.hidden) {
        const bool gone =
            hidden == "gauges" ||
            (hidden == "disk" && absent(plan, PanelId::Disk)) ||
            (hidden == "network" && absent(plan, PanelId::Network)) ||
            (hidden == "processes" && absent(plan, PanelId::Processes)) ||
            (hidden == "sensors" && absent(plan, PanelId::Sensors)) ||
            (hidden == "gpu" && absent(plan, PanelId::Gpu)) ||
            (hidden == "environment" && absent(plan, PanelId::Environment));
        if (!gone) {
          throw vt::test::Failure(std::format("{} at {}x{} names '{}' hidden but renders it",
                                              name, width, height, hidden));
        }
      }
    }
  }
}

VT_TEST(narrow_sizes_never_collapse_to_the_summary_while_a_strip_fits) {
  // The audit's P1: at 72–109 columns the CPU used to fall to the summary tier
  // ("0/8 shown") even though the one-glyph-per-core strip fit once disk and
  // network compacted. These sizes and fixtures are the regression witness.
  const Snapshot eight = fake_machine(FakeMachine{.cores = 8, .sockets = 2});
  const Snapshot big = fake_machine(FakeMachine{.cores = 128, .sockets = 2});
  for (const auto& [width, height] :
       {std::pair{72, 20}, {80, 20}, {80, 24}, {100, 18}, {100, 24}, {109, 24}}) {
    const auto plan = plan_layout(width, height, eight);
    VT_CHECK(plan.cpu.mode != CpuViewMode::Summary);
    VT_CHECK_EQ(plan.cpu.hidden, 0);
    const auto frame =
        build_dashboard(width, height, eight, DashboardState{}, plain_caps(), plan);
    require_core_coverage(frame, plan, 8);
  }
  for (const auto& [width, height] :
       {std::pair{72, 20}, {80, 24}, {100, 24}, {109, 24}}) {
    const auto plan = plan_layout(width, height, big);
    VT_CHECK(plan.cpu.mode != CpuViewMode::Summary);  // the strip fits here
    VT_CHECK_EQ(plan.cpu.hidden, 0);
    const auto frame =
        build_dashboard(width, height, big, DashboardState{}, plain_caps(), plan);
    require_core_coverage(frame, plan, 128);
  }
}

VT_TEST(cpu_summary_prints_the_count_once_and_names_the_detail_key) {
  FakeMachine machine;
  machine.cores = 256;
  machine.sockets = 2;
  const auto snapshot = fake_machine(machine);
  const auto plan = plan_layout(80, 10, snapshot);
  VT_CHECK(plan.cpu.mode == CpuViewMode::Summary);
  const auto frame = build_dashboard(80, 10, snapshot, DashboardState{}, plain_caps(), plan);
  const std::string panel = region_text(frame, plan, PanelId::Cpu);
  // The count appears once — in the summary — and the badge only states the
  // static total; the summary also names the key that reaches every core.
  int shown_tokens = 0;
  for (std::size_t pos = panel.find("shown"); pos != std::string::npos;
       pos = panel.find("shown", pos + 5)) {
    ++shown_tokens;
  }
  VT_CHECK_EQ(shown_tokens, 1);
  VT_CHECK(panel.find("0/256 shown") != std::string::npos);
  VT_CHECK(panel.find("256 cores") != std::string::npos);
  VT_CHECK(panel.find("Enter detail") != std::string::npos);
}

VT_TEST(cpu_summary_drops_the_detail_hint_rather_than_truncating_it) {
  FakeMachine machine;
  machine.cores = 128;
  machine.sockets = 2;
  const auto snapshot = fake_machine(machine);
  const auto plan = plan_layout(60, 10, snapshot);
  DashboardState state;
  // The sparkline takes the right third of the summary row at this width, so
  // the hint cannot fit whole and must be dropped, never cut in half.
  const double history[] = {0.1, 0.2, 0.3, 0.4, 0.5, 0.6, 0.7, 0.8};
  state.cpu_history = history;
  const auto frame = build_dashboard(60, 10, snapshot, state, plain_caps(), plan);
  const std::string panel = region_text(frame, plan, PanelId::Cpu);
  VT_CHECK(panel.find("0/128 shown") != std::string::npos);  // the honest count stays
  VT_CHECK(panel.find("Enter") == std::string::npos);
  VT_CHECK(panel.find("Enter det") == std::string::npos);
}

namespace {

int sensor_content_rows(const Snapshot& snapshot) {
  if (!snapshot.sensors.available()) return 0;
  const auto& sensors = *snapshot.sensors;
  int rows = static_cast<int>(sensors.temps.size());
  for (const auto& fan : sensors.fans) {
    if (fan.rpm > 0) ++rows;
  }
  if (sensors.battery.has_value()) ++rows;
  return rows;
}

void require_no_blank_interior(const vt::Frame& frame, const vt::LayoutPlan& plan, PanelId id) {
  for (const auto& region : plan.regions) {
    if (region.panel != id) continue;
    for (int y = region.box.y + 1; y < region.box.y + region.box.h - 1; ++y) {
      bool any = false;
      for (int x = region.box.x + 1; x < region.box.x + region.box.w - 1; ++x) {
        if (frame.at(x, y).text != " ") {
          any = true;
          break;
        }
      }
      if (!any) {
        throw vt::test::Failure(
            std::format("panel {} has a blank interior row at y={}", static_cast<int>(id), y));
      }
    }
  }
}

Snapshot with_sensors(SensorSet sensors) {
  Snapshot snapshot = fake_machine(FakeMachine{.cores = 8});
  snapshot.sensors = Metric<SensorSet>::ok(std::move(sensors), SourceId{"test"});
  return snapshot;
}

}  // namespace

VT_TEST(sensors_card_height_counts_only_the_rows_it_renders) {
  // Two stopped fans are filtered out of the panel, so they must not reserve
  // rows: before dashboard-render-fixes the card was two rows taller than its
  // readings and carried blank interior rows inside the border.
  SensorSet stopped;
  stopped.temps = {{"Package id 0", 61.0}, {"Core 0", 55.0}};
  stopped.fans = {{"fan1", 0}, {"fan2", 0}};
  BatteryReading battery;
  battery.name = "BAT0";
  battery.percent = 80;
  battery.state = "discharging";
  stopped.battery = battery;

  SensorSet mixed = stopped;
  mixed.fans = {{"fan1", 1200}, {"fan2", 0}};

  SensorSet no_fan;
  no_fan.temps = {{"Package id 0", 61.0}, {"Core 0", 55.0}};

  for (const auto& size : {std::pair{200, 52}, std::pair{120, 40}}) {
    for (const auto* sensors : {&stopped, &mixed, &no_fan}) {
      const Snapshot snapshot = with_sensors(*sensors);
      const auto plan = plan_layout(size.first, size.second, snapshot);
      const auto frame = build_dashboard(size.first, size.second, snapshot, DashboardState{},
                                         plain_caps(), plan);
      bool saw_sensors = false;
      for (const auto& region : plan.regions) {
        if (region.panel != PanelId::Sensors) continue;
        saw_sensors = true;
        VT_CHECK_EQ(region.box.h, 2 + sensor_content_rows(snapshot));
      }
      VT_CHECK(saw_sensors);
      require_no_blank_interior(frame, plan, PanelId::Sensors);
      check_frame_invariants(frame, plan, size.first, size.second);  // tiling intact
    }
  }
}

VT_TEST(help_overlay_titles_once_and_groups_by_mode) {
  DashboardState state;
  state.mode = "help";
  state.help = help_text();
  const auto text = render(build_dashboard(120, 80, fake_snapshot(), state, plain_caps()));
  int keys = 0;
  for (std::size_t pos = text.find("KEYS"); pos != std::string::npos;
       pos = text.find("KEYS", pos + 4)) {
    ++keys;
  }
  VT_CHECK_EQ(keys, 1);  // the border title; the text does not repeat it
  std::size_t previous = 0;
  for (const std::string_view heading : {"NORMAL", "FILTER", "HELP", "EXPLAIN", "DETAIL",
                                         "GESTURES"}) {
    const std::size_t found = text.find(heading);
    VT_CHECK(found != std::string::npos);
    VT_CHECK(found >= previous);
    previous = found;
  }
  VT_CHECK(text.find("Enter  apply the filter") != std::string::npos);
  VT_CHECK(text.find("Enter  inspect every core") != std::string::npos);
}
