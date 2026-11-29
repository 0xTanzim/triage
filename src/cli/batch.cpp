#include "cli/batch.hpp"

#include <poll.h>
#include <signal.h>
#include <unistd.h>

#include <atomic>
#include <chrono>
#include <memory>

#include "cli/info.hpp"
#include "cli/json.hpp"
#include "domain/format.hpp"
#include "sampling/sampler.hpp"
#include "terminal/driver.hpp"

namespace vt {
namespace {

std::atomic<bool> g_quit{false};

void on_signal(int) { g_quit.store(true); }

void install_handlers() {
  // No terminal state to restore, so a plain quit flag is the whole story:
  // the loop wakes within a second and exits 0 without a diagnostic.
  struct sigaction action {};
  action.sa_handler = on_signal;
  sigemptyset(&action.sa_mask);
  action.sa_flags = 0;
  for (const int sig : {SIGINT, SIGTERM, SIGHUP}) sigaction(sig, &action, nullptr);
}

// Batch output is plain text by contract, whatever stdout happens to be.
Capabilities batch_caps() {
  Capabilities caps;
  caps.is_tty = false;
  caps.color = ColorDepth::None;
  caps.utf8 = true;
  return caps;
}

}  // namespace

std::string batch_sample_text(const Snapshot& snapshot, const std::vector<std::string>& sections) {
  std::string out = std::format("--- {} ---\n", format_iso8601(snapshot.wall));
  InfoRenderOptions text;
  text.plain = true;
  text.sections = sections;
  out += render_info(snapshot, text, batch_caps());
  return out;
}

std::string batch_sample_json(const Snapshot& snapshot, const std::vector<std::string>& sections) {
  // The JSON builder is already compact, so one snapshot is one line; the
  // trailing newline is what a line-oriented consumer expects.
  std::string line = snapshot_to_json(snapshot, sections);
  if (!line.empty() && line.back() != '\n') line.push_back('\n');
  return line;
}

int run_batch(const MonitorOptions& options) {
  install_handlers();
  Sampler sampler{make_sampler_options(options.interval_ms)};
  sampler.start();

  std::shared_ptr<const Snapshot> shown;
  std::int64_t printed = 0;
  struct pollfd fds[1] {};
  fds[0].fd = sampler.notify_fd();
  fds[0].events = POLLIN;

  while (!g_quit.load() && (options.count <= 0 || printed < options.count)) {
    // Sleep until a snapshot is published; the one-second timeout only moves
    // the quit check forward when the sampler is quiet.
    const int ready = ::poll(fds, 1, 1000);
    if (ready > 0 && (fds[0].revents & POLLIN) != 0) {
      std::uint64_t drained = 0;
      const ssize_t ignored = ::read(fds[0].fd, &drained, sizeof drained);
      (void)ignored;
    }
    auto latest = sampler.latest();
    if (!latest || latest == shown) continue;
    shown = std::move(latest);
    const std::string bytes = options.json ? batch_sample_json(*shown, options.only)
                                           : batch_sample_text(*shown, options.only);
    // A failed write is a closed downstream stream: normal termination.
    if (!write_all(STDOUT_FILENO, bytes)) break;
    ++printed;
  }

  sampler.stop();
  return 0;
}

}  // namespace vt
