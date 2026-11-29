#include "app/monitor.hpp"

#include <poll.h>
#include <signal.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <format>
#include <cstdlib>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>

#include "app/history.hpp"
#include "app/input.hpp"
#include "domain/format.hpp"
#include "render/dashboard.hpp"
#include "render/frame.hpp"
#include "render/theme.hpp"
#include "sampling/sampler.hpp"
#include "terminal/capabilities.hpp"
#include "terminal/driver.hpp"
#include "terminal/guard.hpp"
#include "terminal/probe.hpp"

namespace vt {
namespace {

std::atomic<bool> g_quit{false};
std::atomic<bool> g_resize{false};

void on_signal(int sig) {
  if (sig == SIGWINCH) {
    g_resize.store(true);
  } else {
    g_quit.store(true);
  }
}

void install_handlers() {
  struct sigaction action {};
  action.sa_handler = on_signal;
  sigemptyset(&action.sa_mask);
  action.sa_flags = 0;
  for (const int sig : {SIGINT, SIGTERM, SIGHUP, SIGWINCH}) sigaction(sig, &action, nullptr);
}

std::string format_interval(std::int64_t milliseconds) {
  if (milliseconds % 1000 == 0) return std::format("{}s", milliseconds / 1000);
  return std::format("{}ms", milliseconds);
}

DashboardState to_dashboard_state(const UiState& ui, const std::string& stale,
                                  const std::string& paused_at, const std::string& interval,
                                  std::string_view help, std::string_view explain,
                                  std::span<const double> history,
                                  std::span<const NetSeries> net_history) {
  DashboardState state;
  state.help = help;
  state.explain = explain;
  switch (ui.mode) {
    case Mode::Filter: state.mode = "filter"; break;
    case Mode::Help: state.mode = "help"; break;
    case Mode::Detail: state.mode = "detail"; break;
    case Mode::Explain: state.mode = "explain"; break;
    default: state.mode = "normal"; break;
  }
  state.filter = ui.filter;
  state.sort_column = ui.sort_column;
  state.descending = ui.descending;
  state.scroll = ui.scroll;
  state.detail_scroll = ui.detail_scroll;
  state.focus = ui.focus;
  state.paused = ui.paused;
  state.paused_at = paused_at;
  state.theme_name = theme_at_index(ui.theme_index).name;
  state.zoomed = ui.zoomed;
  state.stale = stale;
  state.interval = interval;
  state.cpu_history = history;
  state.net_history = net_history;
  return state;
}

std::string stale_text(bool stale, std::optional<std::chrono::steady_clock::time_point>& since) {
  const auto now = std::chrono::steady_clock::now();
  if (stale) {
    if (!since) since = now;
    const auto seconds = std::chrono::duration_cast<std::chrono::seconds>(now - *since);
    return format_duration(seconds);
  }
  since.reset();
  return {};
}

}  // namespace

int run_monitor(const MonitorOptions& options) {
  Capabilities caps = detect_terminal(STDOUT_FILENO);
  if (!caps.is_tty) {
    std::fprintf(stderr, "vitals monitor requires a terminal; use 'vitals info' instead\n");
    return 2;
  }
  if (options.no_color) caps.color = ColorDepth::None;

  install_handlers();
  // Raw mode first, then the mouse probe: a canonical pty holds back the
  // unterminated DECRQM reply, so probing before the guard made mouse support
  // silently unavailable. The guard is created without mouse reporting; the
  // call below enables it only if the terminal actually answers.
  TerminalGuard guard(STDIN_FILENO, STDOUT_FILENO, caps, false);
  const bool mouse = options.mouse && guard.active() &&
                     probe_mouse(STDIN_FILENO, STDOUT_FILENO);
  if (mouse) guard.enable_mouse();
  caps.mouse = mouse;

#ifdef VITALS_DEBUG_FAULTS
  // Debug-only fault injection: proves the guard restores the terminal when
  // initialisation fails after the alternate screen is active.
  if (std::getenv("VITALS_TEST_FAIL_AFTER_INIT") != nullptr) {
    throw std::runtime_error("injected startup failure");
  }
#endif

  Sampler sampler{make_sampler_options(options.interval_ms)};
  sampler.start();

  const std::string interval_text = format_interval(options.interval_ms);
  const std::string_view help_lines = help_text();
  // The panel selection is stable for the whole run; the zoom target changes
  // with the focus and is layered on per redraw.
  PanelSelection selection;
  if (!options.only.empty()) {
    selection.limited = true;
    for (const auto& name : options.only) {
      if (const auto id = panel_for_section(name)) selection.panels.push_back(*id);
    }
  }
  const GlyphMode glyphs = caps.ascii() ? GlyphMode::Ascii : GlyphMode::Unicode;
  UiState ui;
  ui.mouse = mouse;
  ui.theme_index = theme_index_by_name(options.theme);
  std::shared_ptr<const Snapshot> shown;
  std::unique_ptr<Frame> previous;
  std::optional<std::chrono::steady_clock::time_point> stale_since;
  History cpu_history{60};
  // Receive-rate history for the interfaces the network panel shows. Tracks
  // are keyed by name and bounded: four interfaces, sixty samples each. The
  // vector is reserved up front and never grows past the cap, so track objects
  // (and the string_views the dashboard holds) stay put for the whole run.
  struct NetTrack {
    std::string name;
    double peak{0};
    History rx{60};    // raw bytes per second, the authoritative record
    History norm{60};  // the same series relative to the peak, for the sparkline
  };
  std::vector<NetTrack> net_tracks;
  net_tracks.reserve(4);
  std::vector<NetSeries> net_series;
  std::string pending;
  std::string last_stale_age;
  std::string paused_at;
  auto last_input = std::chrono::steady_clock::now();
  bool was_paused = false;
  bool redraw = true;

  struct pollfd fds[2] {};
  fds[0].fd = STDIN_FILENO;
  fds[0].events = POLLIN;
  fds[1].fd = sampler.notify_fd();
  fds[1].events = POLLIN;

  while (!g_quit.load()) {
    // Sleep until input or a published snapshot; the one-second timeout only
    // refreshes the clock and the stale marker when the sampler is quiet.
    const int ready = ::poll(fds, 2, 1000);
    if (ready > 0 && (fds[1].revents & POLLIN) != 0) {
      std::uint64_t drained = 0;
      const ssize_t ignored = ::read(fds[1].fd, &drained, sizeof drained);
      (void)ignored;
    }
    if (ready > 0 && (fds[0].revents & POLLIN) != 0) {
      char buffer[256];
      const ssize_t n = ::read(STDIN_FILENO, buffer, sizeof buffer);
      if (n > 0) {
        pending.append(buffer, static_cast<std::size_t>(n));
        last_input = std::chrono::steady_clock::now();
        const InputResult result = process_input(ui, pending);
        if (result.quit) break;
        if (result.redraw) redraw = true;
      } else if (n == 0) {
        break;
      }
    }

    // A lone Esc must not wait forever for a sequence that will never come.
    if (!pending.empty() &&
        std::chrono::steady_clock::now() - last_input > std::chrono::milliseconds{25}) {
      const InputResult flushed = process_pending_escape(ui, pending);
      if (flushed.quit) break;
      if (flushed.redraw) redraw = true;
    }

    if (ui.paused != was_paused) {
      if (ui.paused) {
        paused_at = shown ? format_clock(shown->wall) : format_clock(std::chrono::system_clock::now());
      } else {
        paused_at.clear();
      }
      was_paused = ui.paused;
      redraw = true;
    }

    if (g_resize.exchange(false)) {
      const Capabilities resized = detect_terminal(STDOUT_FILENO);
      if (resized.width != caps.width || resized.height != caps.height) {
        caps.width = resized.width;
        caps.height = resized.height;
        previous.reset();
        redraw = true;
      }
    }

    auto latest = sampler.latest();
    if (latest != shown && !ui.paused) {
      shown = std::move(latest);
      if (shown && shown->cpu.available() && shown->cpu->total_percent.has_value()) {
        cpu_history.push(std::clamp(*shown->cpu->total_percent / 100.0, 0.0, 1.0));
      }
      if (shown && shown->net.available()) {
        std::size_t tracked = 0;
        for (const auto& iface : *shown->net) {
          if (iface.name == "lo" || tracked >= 4) continue;
          if (!iface.rx_bps.has_value()) continue;
          NetTrack* track = nullptr;
          for (auto& candidate : net_tracks) {
            if (candidate.name == iface.name) {
              track = &candidate;
              break;
            }
          }
          if (track == nullptr) {
            if (net_tracks.size() >= net_tracks.capacity()) continue;
            net_tracks.push_back(NetTrack{iface.name, 0.0, History{60}, History{60}});
            track = &net_tracks.back();
          }
          const double bps = *iface.rx_bps;
          track->rx.push(bps);
          track->peak = std::max(track->peak, bps);
          track->norm.push(std::clamp(bps / std::max(track->peak, 1.0), 0.0, 1.0));
          ++tracked;
        }
        redraw = true;
      }
    }
    const bool stale = sampler.stale();
    const std::string stale_age = stale_text(stale, stale_since);
    if (stale_age != last_stale_age) {
      last_stale_age = stale_age;
      redraw = true;
    }

    if (redraw) {
      const Theme& theme = theme_at_index(ui.theme_index);
      // Series spans are rebuilt every redraw, after the pushes above, so they
      // always describe the tracks' current buffers. The normalised series is
      // relative to each interface's own peak, which keeps the shape readable
      // for both a slow and a busy link; the numeric rate on the row stays the
      // authoritative figure.
      net_series.clear();
      for (const auto& track : net_tracks) {
        if (track.norm.size() == 0) continue;
        net_series.push_back(NetSeries{track.name, track.norm.values()});
      }
      // Build directly into the frame that will be diffed; the old code
      // allocated a full blank frame first and immediately overwrote it.
      Frame frame = [&]() -> Frame {
        if (shown) {
          PanelSelection zoomed = selection;
          if (ui.zoomed) {
            if (const PanelSpec* spec = panel_for_focus(ui.focus)) zoomed.zoom = spec->id;
          }
          LayoutPlan plan = plan_layout(caps.width, caps.height, *shown, zoomed);
          // The overlay explains the snapshot actually on screen, so it is
          // rebuilt with every redraw; the string outlives the frame build.
          const std::string explain =
              ui.mode == Mode::Explain ? explain_text(*shown, caps.ascii()) : std::string{};
          Frame built = build_dashboard(
              caps.width, caps.height, *shown,
              to_dashboard_state(ui, stale_age, paused_at, interval_text, help_lines, explain,
                                 cpu_history.values(), net_series),
              glyphs, plan);
          ui.regions = std::move(plan.regions);
          return built;
        }
        Frame collecting(std::max(caps.width, 1), std::max(caps.height, 1));
        collecting.put_text(0, 0,
                            caps.ascii() ? "vitals - collecting..."
                                         : "vitals \u2014 collecting\u2026",
                            Style{ColorRole::Dim});
        return collecting;
      }();
      const std::string bytes = render_frame(frame, previous.get(), caps, theme);
      if (!write_all(STDOUT_FILENO, bytes)) break;
      // Keep the rendered frame for the next diff by moving its buffer, not by
      // allocating a second copy.
      previous = std::make_unique<Frame>(std::move(frame));
      redraw = false;
    }
  }

  sampler.stop();
  return 0;
}

}  // namespace vt
