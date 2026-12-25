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
#include <utility>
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
#include "sampling/footprint.hpp"
#include "sampling/sampler.hpp"
#include "terminal/capabilities.hpp"
#include "terminal/driver.hpp"
#include "terminal/guard.hpp"
#include "terminal/probe.hpp"

namespace vt {
namespace {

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
  [[nodiscard]] bool failed() const noexcept { return masked_ && fd_.get() < 0; }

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
    if (request.free_port != 0) {
      state.pending_free_port = request.free_port;
      state.pending_free_udp = request.free_udp;
    }
  } else {
    state.toast = std::format("Signal failed: {}", result.error());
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

constexpr std::size_t kHistoryByteBudget = 96U << 20;

}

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
  if (signal_guard.failed()) {
    std::fputs("triage: cannot create signal fd (out of file descriptors)\n", stderr);
    return 2;
  }

  CockpitState state;
  state.theme_index = theme_index_by_name(options.theme);
  const std::size_t history_cap = std::max<std::size_t>(1, options.history_cap);
  History cpu_history{history_cap};
  History net_rx_history{history_cap};
  History net_tx_history{history_cap};

  SnapshotRing<Snapshot> history{history_cap, kHistoryByteBudget};
  std::shared_ptr<const Snapshot> live;
  std::shared_ptr<const Snapshot> shown;
  std::shared_ptr<const Snapshot> baseline_snapshot;
  Frame current_frame(1, 1);
  Frame previous_frame(1, 1);
  bool has_previous = false;
  std::string render_bytes;
  std::string sync_bytes;
  CockpitModelCache model_cache;
  CockpitPlan plan;
  std::string pending;
  auto last_input = std::chrono::steady_clock::now();
  bool redraw = true;
  bool full_redraw = true;
  int last_theme = state.theme_index;
  std::optional<std::chrono::steady_clock::time_point> stale_since;
  std::string last_stale;
  std::string last_toast;
  auto toast_at = std::chrono::steady_clock::now();

  std::optional<std::chrono::steady_clock::time_point> free_watch;
  const GlyphMode glyphs = caps.ascii() ? GlyphMode::Ascii : GlyphMode::Unicode;
  const Snapshot empty_snapshot;

  Sampler sampler{make_sampler_options(options.interval_ms)};

  std::optional<TerminalGuard> guard;
  guard.emplace(STDIN_FILENO, STDOUT_FILENO, caps, false);
  bool mouse_probe_pending = options.mouse && guard->active();
  if (mouse_probe_pending) begin_mouse_probe(STDOUT_FILENO);
  caps.mouse = false;

#ifdef TRIAGE_DEBUG_FAULTS

  if (std::getenv("TRIAGE_TEST_FAIL_AFTER_INIT") != nullptr) {
    throw std::runtime_error("injected startup failure");
  }
#endif
  const auto update_demand = [&]() {
    const bool need_live_ports =
        state.workspace == 4 || state.lens == Lens::Ports || state.zoom == PanelId::Ports ||
        (!state.filter.empty() && state.filter.front() == ':') || free_watch.has_value();
    const bool collect_io = state.workspace != 3 || state.zoom == PanelId::Disk ||
                            state.drawer == Drawer::Inspect;
    sampler.set_demand(state.workspace == 4 && state.port_lens == PortLens::Conns,
                       state.workspace == 3 || state.zoom == PanelId::Gpu, options.no_gpu,
                       need_live_ports, state.show_hidden, collect_io);
  };

  update_demand();
  sampler.start();

  std::array<pollfd, 3> fds{};
  fds[0].fd = STDIN_FILENO;
  fds[0].events = POLLIN;
  fds[1].fd = sampler.notify_fd();
  fds[1].events = POLLIN;
  fds[2].fd = signal_guard.fd();
  fds[2].events = POLLIN;

  bool quit_requested = false;
  bool resize_requested = false;
  std::int64_t last_clock_sec = -1;
  while (!quit_requested) {

    const int timeout_ms = pending.empty() ? (state.paused ? 1000 : 1100) : 25;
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

    if (ready > 0 && (fds[0].revents & (POLLIN | POLLHUP)) != 0 && !mouse_probe_pending) {
      std::array<char, 256> buffer{};
      const ssize_t n = ::read(STDIN_FILENO, buffer.data(), buffer.size());
      if (n > 0) {
        pending.append(buffer.data(), static_cast<std::size_t>(n));
        if (pending.size() > 65536) pending.clear();
        last_input = std::chrono::steady_clock::now();
        const Snapshot& current = shown ? *shown : empty_snapshot;
        plan = plan_cockpit(caps.width, caps.height, current, state);
        const InputOutcome outcome =
            process_cockpit_input(state, pending, shown.get(), plan, caps.mouse);
        if (outcome.quit) break;
        if (outcome.signal.has_value()) {
          execute_signal(state, *outcome.signal);
          if (state.pending_free_port != 0) {
            free_watch = std::chrono::steady_clock::now();
          }
        }
        update_demand();
        if (!outcome.copy_text.empty()) {
          state.toast = copy_to_clipboard(STDOUT_FILENO, outcome.copy_text)
                            ? "Stop command copied to the clipboard (OSC 52)"
                            : "Clipboard copy failed";
        }
        redraw = true;
        full_redraw = true;
      } else if (n == 0 || (errno != EINTR && errno != EAGAIN)) {
        break;
      }
    }

    if (!pending.empty() && std::chrono::steady_clock::now() - last_input >
                                std::chrono::milliseconds{25}) {
      const InputOutcome flushed = process_cockpit_escape(state, pending, shown.get());
      update_demand();
      if (flushed.quit) break;
      if (flushed.redraw) {
        redraw = true;
        full_redraw = true;
      }
    }

    if (resize_requested) {
      resize_requested = false;
      const Capabilities resized = detect_terminal(STDOUT_FILENO);
      if (resized.width != caps.width || resized.height != caps.height) {
        caps.width = resized.width;
        caps.height = resized.height;
        has_previous = false;
        redraw = true;
        full_redraw = true;
      }
    }

    if (auto latest = sampler.latest(); latest != nullptr && latest != live) {
      live = std::move(latest);
      if (auto evicted = history.push(live, footprint_bytes(*live)); !evicted.empty()) {
        for (auto& old : evicted) sampler.retire(std::move(old));
      }
      if (!state.paused && !state.replay) {
        shown = live;
        ensure_core_selection(state, *shown);
      }
      if (live->cpu.available() && live->cpu->total_percent.has_value()) {
        cpu_history.push(std::clamp(*live->cpu->total_percent / 100.0, 0.0, 1.0));
      }
      if (live->net.available()) {
        double rx_sum = 0.0;
        double tx_sum = 0.0;
        bool any_net = false;
        for (const auto& iface : *live->net) {
          if (iface.name == "lo" || iface.is_virtual || iface.state == "down") continue;
          if (iface.rx_bps.has_value()) {
            rx_sum += *iface.rx_bps;
            any_net = true;
          }
          if (iface.tx_bps.has_value()) {
            tx_sum += *iface.tx_bps;
            any_net = true;
          }
        }
        if (any_net) {
          net_rx_history.push(rx_sum);
          net_tx_history.push(tx_sum);
        }
      }
      if (free_watch.has_value()) {
        const auto elapsed = std::chrono::steady_clock::now() - *free_watch;
        if (elapsed >= std::chrono::milliseconds{500}) {
          const PortSample* holder = nullptr;
          if (live->ports.available()) {
            for (const auto& candidate : ports_of(*live)) {
              if (candidate.port == state.pending_free_port &&
                  candidate.udp == state.pending_free_udp) {
                holder = &candidate;
                break;
              }
            }
          }
          PortsFreshness freshness = PortsFreshness::Unavailable;
          if (live->ports.available()) {
            const auto built_at = live->at - live->ports_age;
            freshness = built_at >= *free_watch ? PortsFreshness::Fresh : PortsFreshness::Stale;
          }
          const FreeWatchVerdict verdict = free_watch_verdict(
              std::chrono::duration_cast<std::chrono::milliseconds>(elapsed), holder != nullptr,
              freshness);
          if (verdict == FreeWatchVerdict::StillHeld) {
            state.toast = std::format("Port :{} still held by {}", state.pending_free_port,
                                      holder->app.empty() ? holder->process : holder->app);
            free_watch.reset();
            state.pending_free_port = 0;
            update_demand();
            redraw = true;
            full_redraw = true;
          } else if (verdict == FreeWatchVerdict::Freed) {
            state.toast = std::format("Port :{} freed", state.pending_free_port);
            free_watch.reset();
            state.pending_free_port = 0;
            update_demand();
            redraw = true;
            full_redraw = true;
          } else if (verdict == FreeWatchVerdict::Unavailable) {
            state.toast = std::format("Port :{} check unavailable (port table down)",
                                      state.pending_free_port);
            free_watch.reset();
            state.pending_free_port = 0;
            update_demand();
            redraw = true;
            full_redraw = true;
          }
        }
      }
      redraw = true;
      full_redraw = true;
    }

    if (state.replay && !history.empty()) {
      shown = history.from_back(static_cast<std::size_t>(state.replay_ago));
    } else if (!state.paused) {
      shown = live;
    }
    if (shown) ensure_selection(state, *shown, &model_cache);
    if (state.replay && shown && live) {
      state.replay_age_seconds =
          std::chrono::duration<double>(live->at - shown->at).count();
    } else {
      state.replay_age_seconds = 0.0;
    }

    if (state.drawer == Drawer::Inspect && shown) {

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
        if (inspect_target.v > 0 && inspect_starttime != 0) {
          const auto command = linux_sources::process_cmdline(inspect_target);
          const auto cwd = linux_sources::process_cwd(inspect_target);
          if (const auto now_start = linux_sources::process_starttime(inspect_target);
              now_start.available() && *now_start == inspect_starttime) {
            if (command.available()) {
              state.inspect_command = *command;
            }
            if (cwd.available()) {
              state.inspect_cwd = *cwd;
            }
          }
        }
        redraw = true;
        full_redraw = true;
      }
    }

    if (state.baseline && baseline_snapshot == nullptr && shown) baseline_snapshot = shown;
    if (!state.baseline) baseline_snapshot.reset();

    if (state.theme_index != last_theme) {
      last_theme = state.theme_index;
      has_previous = false;
      redraw = true;
      full_redraw = true;
    }

    const auto now_sys = std::chrono::system_clock::now();
    const auto now_sec =
        std::chrono::duration_cast<std::chrono::seconds>(now_sys.time_since_epoch()).count();
    if (now_sec != last_clock_sec) {
      last_clock_sec = now_sec;
      const std::string clock = format_clock(now_sys);
      if (clock != state.clock) {
        state.clock = clock;
        redraw = true;
      }
    }

    if (sampler.stale()) {
      const std::string age = stale_age(stale_since);
      if (age != last_stale) {
        last_stale = age;
        state.stale = age;
        redraw = true;
        full_redraw = true;
      }
    } else if (!state.stale.empty()) {
      stale_since.reset();
      last_stale.clear();
      state.stale.clear();
      redraw = true;
      full_redraw = true;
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
      full_redraw = true;
    }

    if (redraw) {
      const Snapshot& snapshot = shown ? *shown : empty_snapshot;
      if (!full_redraw && has_previous && previous_frame.width() == caps.width &&
          previous_frame.height() == caps.height && plan.topbar.w > 0 && plan.topbar.h > 0) {
        current_frame = previous_frame;
        patch_cockpit_topbar(current_frame, plan, snapshot, state, glyphs);
      } else {
        state.cpu_history = cpu_history.values();
        state.net_rx_history = net_rx_history.values();
        state.net_tx_history = net_tx_history.values();
        plan = plan_cockpit(caps.width, caps.height, snapshot, state);
        build_cockpit_into(current_frame, caps.width, caps.height, snapshot, state, glyphs, plan,
                           state.baseline ? baseline_snapshot.get() : nullptr, &model_cache);
      }
      const Theme& theme = theme_at_index(state.theme_index);
      render_frame_into(current_frame, has_previous ? &previous_frame : nullptr, caps, theme,
                        render_bytes);
      synchronized_output_into(render_bytes, sync_bytes);
      if (!write_all(STDOUT_FILENO, sync_bytes)) break;
      std::swap(current_frame, previous_frame);
      has_previous = true;
      redraw = false;
      full_redraw = false;
      if (mouse_probe_pending) {
        mouse_probe_pending = false;
        std::string probe_leftover;
        if (await_mouse_probe(STDIN_FILENO, 50, &probe_leftover)) {
          guard->enable_mouse();
          caps.mouse = true;
        }
        if (!probe_leftover.empty()) pending.insert(0, probe_leftover);
      }
    }
  }

  guard.reset();
  sampler.stop();
  return 0;
}

}
