#include "app/monitor.hpp"

#include <poll.h>
#include <signal.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <format>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>

#include "app/history.hpp"
#include "app/signal.hpp"
#include "domain/format.hpp"
#include "input/fsm.hpp"
#include "platform/linux/sources.hpp"
#include "render/cockpit.hpp"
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

std::string signal_name(SignalKind kind) {
  switch (kind) {
    case SignalKind::Stop: return "SIGSTOP";
    case SignalKind::Continue: return "SIGCONT";
    case SignalKind::Terminate: return "SIGTERM";
    case SignalKind::Kill: return "SIGKILL";
  }
  return "signal";
}

void execute_signal(CockpitState& state, const std::shared_ptr<const Snapshot>& shown,
                    SignalKind kind) {
  if (!shown || !shown->processes.available()) return;
  for (const auto& process : (*shown->processes)->all) {
    if (process.pid.v != state.selected_pid.v) continue;
    const auto result = send_process_signal(process.pid, process.starttime, kind);
    if (result.has_value()) {
      state.toast = std::format("Sent {} to {} (PID {})", signal_name(kind), process.name,
                                process.pid.v);
    } else {
      state.toast = std::format("Signal failed: {}", result.error());
    }
    return;
  }
  state.toast = "Signal failed: selected process is no longer in the snapshot";
}

std::string stale_age(std::optional<std::chrono::steady_clock::time_point>& since) {
  const auto now = std::chrono::steady_clock::now();
  if (!since.has_value()) {
    since = now;
    return "0s";
  }
  return format_duration(
      std::chrono::duration_cast<std::chrono::seconds>(now - *since));
}

}  // namespace

int run_monitor(const MonitorOptions& options) {
  Capabilities caps = detect_terminal(STDOUT_FILENO);
  if (!caps.is_tty) {
    std::fprintf(stderr, "triage is a full-screen monitor and needs a terminal\n");
    return 2;
  }
  if (options.no_color) caps.color = ColorDepth::None;
  if (options.ascii) caps.utf8 = false;

  install_handlers();
  // Raw mode first, then the mouse probe: a canonical pty holds back the
  // unterminated DECRQM reply, so probing before the guard made mouse support
  // silently unavailable.
  TerminalGuard guard(STDIN_FILENO, STDOUT_FILENO, caps, false);
  const bool mouse =
      options.mouse && guard.active() && probe_mouse(STDIN_FILENO, STDOUT_FILENO);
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

  CockpitState state;
  state.theme_index = theme_index_by_name(options.theme);
  state.interval = format_interval(options.interval_ms);
  History cpu_history{60};

  // The replay ring keeps shared ownership of published snapshots; the
  // collector shares the heavy process summary between ticks, so retaining
  // two minutes costs the summaries that actually changed, not one copy per
  // tick.
  constexpr std::size_t kHistoryCap = 60;
  std::deque<std::shared_ptr<const Snapshot>> history;
  std::shared_ptr<const Snapshot> live;
  std::shared_ptr<const Snapshot> shown;
  std::shared_ptr<const Snapshot> baseline_snapshot;
  std::unique_ptr<Frame> previous;
  CockpitPlan plan;
  std::string pending;
  auto last_input = std::chrono::steady_clock::now();
  bool redraw = true;
  int last_theme = state.theme_index;
  std::optional<std::chrono::steady_clock::time_point> stale_since;
  std::string last_stale;
  std::string last_toast;
  auto toast_at = std::chrono::steady_clock::now();
  const GlyphMode glyphs = caps.ascii() ? GlyphMode::Ascii : GlyphMode::Unicode;
  const Snapshot empty_snapshot;

  struct pollfd fds[2] {};
  fds[0].fd = STDIN_FILENO;
  fds[0].events = POLLIN;
  fds[1].fd = sampler.notify_fd();
  fds[1].events = POLLIN;

  while (!g_quit.load()) {
    const int ready = ::poll(fds, 2, 1000);
    if (ready > 0 && (fds[1].revents & POLLIN) != 0) {
      std::uint64_t drained = 0;
      const ssize_t ignored = ::read(fds[1].fd, &drained, sizeof drained);
      (void)ignored;
    }
    if (ready > 0 && (fds[0].revents & (POLLIN | POLLHUP)) != 0) {
      char buffer[256];
      const ssize_t n = ::read(STDIN_FILENO, buffer, sizeof buffer);
      if (n > 0) {
        pending.append(buffer, static_cast<std::size_t>(n));
        last_input = std::chrono::steady_clock::now();
        const Snapshot& current = shown ? *shown : empty_snapshot;
        plan = plan_cockpit(caps.width, caps.height, current, state);
        const InputOutcome outcome =
            process_cockpit_input(state, pending, shown.get(), plan, mouse);
        if (outcome.quit) break;
        if (outcome.signal.has_value()) execute_signal(state, shown, *outcome.signal);
        redraw = true;
      } else if (n == 0) {
        break;
      }
    }

    // A lone Esc must not wait forever for a sequence that will never come.
    if (!pending.empty() && std::chrono::steady_clock::now() - last_input >
                                std::chrono::milliseconds{25}) {
      const InputOutcome flushed = process_cockpit_escape(state, pending, shown.get());
      if (flushed.quit) break;
      if (flushed.redraw) redraw = true;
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

    if (auto latest = sampler.latest(); latest != nullptr && latest != live) {
      live = std::move(latest);
      history.push_back(live);
      if (history.size() > kHistoryCap) history.pop_front();
      if (!state.paused && !state.replay) {
        shown = live;
        ensure_selection(state, *shown);
      }
      if (live->cpu.available() && live->cpu->total_percent.has_value()) {
        cpu_history.push(std::clamp(*live->cpu->total_percent / 100.0, 0.0, 1.0));
      }
      redraw = true;
    }

    // Replay and pause choose which immutable snapshot is on screen.
    if (state.replay && !history.empty()) {
      const std::size_t back =
          std::min<std::size_t>(static_cast<std::size_t>(state.replay_ago),
                                history.size() - 1);
      shown = history[history.size() - 1 - back];
    } else if (!state.paused) {
      shown = live;
    }
    if (shown) ensure_selection(state, *shown);

    // The inspect drawer reads the selected process's command line on demand:
    // scanning every cmdline on every detail tick was both expensive and a
    // privacy surface nobody asked for.
    if (state.drawer == Drawer::Inspect && shown && shown->processes.available() &&
        state.inspect_pid.v != state.selected_pid.v) {
      state.inspect_pid = state.selected_pid;
      state.inspect_command.clear();
      if (const auto command = linux_sources::process_cmdline(state.inspect_pid);
          command.available()) {
        state.inspect_command = *command;
      }
      redraw = true;
    }

    if (state.baseline && baseline_snapshot == nullptr && shown) baseline_snapshot = shown;
    if (!state.baseline) baseline_snapshot.reset();

    if (state.theme_index != last_theme) {
      last_theme = state.theme_index;
      previous.reset();  // a diff cannot repaint colours when cells are equal
      redraw = true;
    }

    const std::string clock = format_clock(std::chrono::system_clock::now());
    if (clock != state.clock) {
      state.clock = clock;
      redraw = true;
    }

    if (sampler.stale()) {
      const std::string age = stale_age(stale_since);
      if (age != last_stale) {
        last_stale = age;
        state.stale = age;
        redraw = true;
      }
    } else if (!state.stale.empty()) {
      stale_since.reset();
      last_stale.clear();
      state.stale.clear();
      redraw = true;
    }

    if (state.toast != last_toast) {
      last_toast = state.toast;
      toast_at = std::chrono::steady_clock::now();
    } else if (!state.toast.empty() &&
               std::chrono::steady_clock::now() - toast_at >
                   std::chrono::milliseconds{2500}) {
      state.toast.clear();
      last_toast.clear();
      redraw = true;
    }

    if (redraw) {
      const Snapshot& snapshot = shown ? *shown : empty_snapshot;
      plan = plan_cockpit(caps.width, caps.height, snapshot, state);
      Frame frame = build_cockpit(caps.width, caps.height, snapshot, state, glyphs, plan,
                                  state.baseline ? baseline_snapshot.get() : nullptr);
      const Theme& theme = theme_at_index(state.theme_index);
      const std::string bytes = synchronized_output(render_frame(frame, previous.get(), caps, theme));
      if (!write_all(STDOUT_FILENO, bytes)) break;
      previous = std::make_unique<Frame>(std::move(frame));
      redraw = false;
    }
  }

  sampler.stop();
  return 0;
}

}  // namespace vt
