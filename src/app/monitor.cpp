#include "app/monitor.hpp"

#include <poll.h>
#include <sys/signalfd.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <format>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <version>
#if !defined(TRIAGE_FORCE_FALLBACKS) && defined(__cpp_lib_print)
#include <print>
#endif

#include "app/history.hpp"
#include "app/signal.hpp"
#include "domain/format.hpp"
#include "input/fsm.hpp"
#include "platform/fd.hpp"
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

// Block SIGINT/SIGTERM/SIGHUP/SIGWINCH before spawning Sampler threads so worker
// threads inherit the blocked mask and Linux routes signals synchronously to
// signalfd on the UI poll() loop instead of hijacking wakeup.
class SignalFdGuard {
 public:
  SignalFdGuard() {
    sigemptyset(&mask_);
    for (const int sig : {SIGINT, SIGTERM, SIGHUP, SIGWINCH}) {
      sigaddset(&mask_, sig);
    }
    if (::pthread_sigmask(SIG_BLOCK, &mask_, &old_mask_) == 0) {
      masked_ = true;
      fd_ = platform::UniqueFd(::signalfd(-1, &mask_, SFD_NONBLOCK | SFD_CLOEXEC));
    }
  }
  ~SignalFdGuard() {
    fd_ = platform::UniqueFd{};
    if (masked_) {
      ::pthread_sigmask(SIG_SETMASK, &old_mask_, nullptr);
    }
  }

  SignalFdGuard(const SignalFdGuard&) = delete;
  SignalFdGuard& operator=(const SignalFdGuard&) = delete;

  [[nodiscard]] int fd() const noexcept { return fd_.get(); }

 private:
  sigset_t mask_{};
  sigset_t old_mask_{};
  bool masked_{false};
  platform::UniqueFd fd_;
};

std::string signal_name(SignalKind kind) {
  switch (kind) {
    case SignalKind::Stop: return "SIGSTOP";
    case SignalKind::Continue: return "SIGCONT";
    case SignalKind::Terminate: return "SIGTERM";
    case SignalKind::Kill: return "SIGKILL";
  }
  return "signal";
}

void execute_signal(CockpitState& state, const SignalRequest& request) {
  const std::string label = signal_name(request.kind);
  if (request.targets.empty()) {
    state.toast = "Signal failed: no verified target";
    return;
  }
  const auto result = send_process_signals(request.targets, request.kind);
  if (result.has_value()) {
    if (request.targets.size() == 1) {
      state.toast = std::format("Sent {} to {} (PID {})", label,
                                request.targets.front().name, request.targets.front().pid.v);
    } else {
      state.toast =
          std::format("Sent {} to {} processes", label, request.targets.size());
    }
  } else {
    state.toast = std::format("Signal failed: {}", result.error());
  }
  // A Smart Free is not done when the signal is delivered: the monitor waits
  // for the socket table to refresh, then reports whether the port is really
  // free or still held.
  if (request.free_port != 0) {
    state.pending_free_port = request.free_port;
    state.pending_free_udp = request.free_udp;
  }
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
  if (!caps.is_tty || ::isatty(STDIN_FILENO) == 0) {
#if !defined(TRIAGE_FORCE_FALLBACKS) && defined(__cpp_lib_print)
    std::println(stderr, "triage is a full-screen monitor and needs a terminal");
#else
    std::fputs("triage is a full-screen monitor and needs a terminal\n", stderr);
#endif
    return 2;
  }
  if (options.no_color) caps.color = ColorDepth::None;
  if (options.ascii) caps.utf8 = false;

  SignalFdGuard signal_guard;
  // Raw mode first, then the mouse probe: a canonical pty holds back the
  // unterminated DECRQM reply, so probing before the guard made mouse support
  // silently unavailable.
  TerminalGuard guard(STDIN_FILENO, STDOUT_FILENO, caps, false);
  const bool mouse =
      options.mouse && guard.active() && probe_mouse(STDIN_FILENO, STDOUT_FILENO);
  if (mouse) guard.enable_mouse();
  caps.mouse = mouse;

#ifdef TRIAGE_DEBUG_FAULTS
  // Debug-only fault injection: proves the guard restores the terminal when
  // initialisation fails after the alternate screen is active.
  if (std::getenv("TRIAGE_TEST_FAIL_AFTER_INIT") != nullptr) {
    throw std::runtime_error("injected startup failure");
  }
#endif

  Sampler sampler{make_sampler_options(options.interval_ms)};
  sampler.set_demand(false, false, options.no_gpu);
  sampler.start();

  CockpitState state;
  state.theme_index = theme_index_by_name(options.theme);
  const std::size_t history_cap = std::max<std::size_t>(1, options.history_cap);
  History cpu_history{history_cap};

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
  // Smart Free started at this point. The port table refreshes on its own
  // one-second tier, so the result is reported from 500 ms (freed) to 1500 ms
  // (still held) instead of claiming success from the signal return value.
  std::optional<std::chrono::steady_clock::time_point> free_watch;
  const GlyphMode glyphs = caps.ascii() ? GlyphMode::Ascii : GlyphMode::Unicode;
  const Snapshot empty_snapshot;

  std::array<pollfd, 3> fds{};
  fds[0].fd = STDIN_FILENO;
  fds[0].events = POLLIN;
  fds[1].fd = sampler.notify_fd();
  fds[1].events = POLLIN;
  fds[2].fd = signal_guard.fd();
  fds[2].events = POLLIN;

  bool quit_requested = false;
  bool resize_requested = false;
  while (!quit_requested) {
    // When an incomplete escape sits in the buffer, wake at the ambiguity
    // timeout instead of a full second; otherwise a following key can be
    // swallowed into a bogus CSI before the flush runs.
    const int timeout_ms = pending.empty() ? 1000 : 25;
    const int ready = ::poll(fds.data(), fds.size(), timeout_ms);
    if (ready > 0 && (fds[2].revents & POLLIN) != 0) {
      while (true) {
        signalfd_siginfo info{};
        const ssize_t n = ::read(fds[2].fd, &info, sizeof info);
        if (n != static_cast<ssize_t>(sizeof info)) break;
        if (info.ssi_signo == SIGWINCH) {
          resize_requested = true;
        } else {
          quit_requested = true;
        }
      }
      if (quit_requested) break;
    }
    if (ready > 0 && (fds[1].revents & POLLIN) != 0) {
      std::uint64_t drained = 0;
      const ssize_t ignored = ::read(fds[1].fd, &drained, sizeof drained);
      (void)ignored;
    }
    if (ready > 0 && (fds[0].revents & (POLLERR | POLLNVAL)) != 0) break;
    if (ready > 0 && (fds[0].revents & (POLLIN | POLLHUP)) != 0) {
      std::array<char, 256> buffer{};
      const ssize_t n = ::read(STDIN_FILENO, buffer.data(), buffer.size());
      if (n > 0) {
        pending.append(buffer.data(), static_cast<std::size_t>(n));
        if (pending.size() > 65536) pending.clear();
        last_input = std::chrono::steady_clock::now();
        const Snapshot& current = shown ? *shown : empty_snapshot;
        plan = plan_cockpit(caps.width, caps.height, current, state);
        const InputOutcome outcome =
            process_cockpit_input(state, pending, shown.get(), plan, mouse);
        sampler.set_demand(state.workspace == 4 && state.port_lens == PortLens::Conns,
                           state.workspace == 3 || state.zoom == PanelId::Gpu,
                           options.no_gpu);
        if (outcome.quit) break;
        if (outcome.signal.has_value()) {
          execute_signal(state, *outcome.signal);
          if (state.pending_free_port != 0) {
            free_watch = std::chrono::steady_clock::now();
          }
        }
        if (!outcome.copy_text.empty()) {
          state.toast = copy_to_clipboard(STDOUT_FILENO, outcome.copy_text)
                            ? "Stop command copied to the clipboard (OSC 52)"
                            : "Clipboard copy failed";
        }
        redraw = true;
      } else if (n == 0 || (errno != EINTR && errno != EAGAIN)) {
        break;  // EOF or tty hangup must not spin the loop
      }
    }

    // A lone Esc must not wait forever for a sequence that will never come.
    if (!pending.empty() && std::chrono::steady_clock::now() - last_input >
                                std::chrono::milliseconds{25}) {
      const InputOutcome flushed = process_cockpit_escape(state, pending, shown.get());
      if (flushed.quit) break;
      if (flushed.redraw) redraw = true;
    }

    if (resize_requested) {
      resize_requested = false;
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
      if (history.size() > history_cap) history.pop_front();
      if (!state.paused && !state.replay) {
        shown = live;
        ensure_selection(state, *shown);
        ensure_core_selection(state, *shown);
      }
      if (live->cpu.available() && live->cpu->total_percent.has_value()) {
        cpu_history.push(std::clamp(*live->cpu->total_percent / 100.0, 0.0, 1.0));
      }
      if (free_watch.has_value()) {
        const auto elapsed = std::chrono::steady_clock::now() - *free_watch;
        if (elapsed >= std::chrono::milliseconds{500}) {
          const PortSample* holder = nullptr;
          if (live->ports.available()) {
            for (const auto& candidate : *live->ports) {
              if (candidate.port == state.pending_free_port &&
                  candidate.udp == state.pending_free_udp) {
                holder = &candidate;
                break;
              }
            }
          }
          if (holder != nullptr) {
            if (elapsed >= std::chrono::milliseconds{1500}) {
              state.toast = std::format(
                  "Port :{} still held by {}", state.pending_free_port,
                  holder->app.empty() ? holder->process : holder->app);
              free_watch.reset();
              state.pending_free_port = 0;
              redraw = true;
            }
          } else if (!live->ports.available() &&
                     elapsed < std::chrono::milliseconds{1500}) {
            // The port tier has not produced a fresh table yet; keep waiting
            // instead of calling a stale absence "freed".
          } else {
            state.toast = std::format(
                "Port :{} {}", state.pending_free_port,
                live->ports.available() ? "freed" : "check unavailable (port table down)");
            free_watch.reset();
            state.pending_free_port = 0;
            redraw = true;
          }
        }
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
    if (state.replay && shown && live) {
      state.replay_age_seconds =
          std::chrono::duration<double>(live->at - shown->at).count();
    } else {
      state.replay_age_seconds = 0.0;
    }

    // The inspect drawer reads the selected process's command line on demand:
    // scanning every cmdline on every detail tick was both expensive and a
    // privacy surface nobody asked for.
    if (state.drawer == Drawer::Inspect && shown) {
      // The drawer can inspect the workload selection, a port owner, or the
      // active disk-I/O culprit; the fetch must follow the same target the
      // renderer resolves.
      const Pid inspect_target = state.focus == PanelId::Disk
                                   ? state.selected_io_pid
                                   : (state.focus == PanelId::Gpu ? state.selected_gpu_pid
                                                                  : state.selected_pid);
      std::uint64_t inspect_starttime = 0;
      if (shown->processes.available()) {
        for (const auto& process : (*shown->processes)->all) {
          if (process.pid.v == inspect_target.v) {
            inspect_starttime = process.starttime;
            break;
          }
        }
      }
      if (state.inspect_pid.v != inspect_target.v ||
          state.inspect_starttime != inspect_starttime) {
        state.inspect_pid = inspect_target;
        state.inspect_starttime = inspect_starttime;
        state.inspect_command.clear();
        state.inspect_cwd.clear();
        if (inspect_target.v > 0) {
          if (const auto command = linux_sources::process_cmdline(inspect_target);
              command.available()) {
            state.inspect_command = *command;
          }
          if (const auto cwd = linux_sources::process_cwd(inspect_target); cwd.available()) {
            state.inspect_cwd = *cwd;
          }
        }
        redraw = true;
      }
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
      state.cpu_history = cpu_history.values();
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
