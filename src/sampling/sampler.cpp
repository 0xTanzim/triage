#include "sampling/sampler.hpp"

#include <sys/eventfd.h>
#include <unistd.h>
#if defined(__linux__) && defined(__GLIBC__)
#include <malloc.h>
#endif
#if defined(__linux__)
#include <pthread.h>
#endif

#include <algorithm>
#include <cerrno>
#include <condition_variable>
#include <cstdint>
#include <utility>

namespace vt {

struct Sampler::Shared {
  ~Shared() {
    if (notify_fd >= 0) ::close(notify_fd);
  }
  int notify_fd{-1};
  CollectStopFn collect;
  mutable std::mutex mutex;
  std::condition_variable_any request_cv;
  std::shared_ptr<const Snapshot> latest;
  std::vector<std::shared_ptr<const Snapshot>> retired;
  Baselines baselines;
  std::chrono::steady_clock::time_point collect_started_at{};
  bool busy{false};
  bool stop{false};
  bool stale{false};
  std::atomic<bool> collect_connections{false};
  std::atomic<bool> collect_io{true};
  std::atomic<bool> collect_gpu_processes{false};
  std::atomic<bool> disable_gpu{false};
  std::atomic<bool> need_live_ports{true};
  std::atomic<bool> show_hidden_mounts{false};
  std::atomic<bool> wake_now{false};
  std::uint64_t completed{0};
  std::uint64_t skipped{0};
};

SamplerOptions make_sampler_options(std::int64_t interval_ms) {
  const auto interval = std::chrono::milliseconds{interval_ms};
  SamplerOptions options;
  options.interval = interval;
  options.deadline = std::chrono::milliseconds{std::min<std::int64_t>(interval_ms * 3, 2000)};
  options.collect.process_period =
      std::clamp(interval * 2, std::chrono::milliseconds{2000}, std::chrono::milliseconds{8000});
  options.collect.sensor_period =
      std::clamp(interval * 10, std::chrono::milliseconds{10000}, std::chrono::milliseconds{60000});
  options.collect.include_sensors = true;
  return options;
}

Sampler::Sampler(SamplerOptions options, CollectFn fn)
    : options_(options), shared_(std::make_shared<Shared>()) {
  shared_->notify_fd = ::eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK);
  if (fn) {
    shared_->collect = [fn = std::move(fn)](Baselines& baselines, const std::stop_token&) mutable {
      return fn(baselines);
    };
  } else {
    const CollectOptions collect_options = options_.collect;
    std::weak_ptr<Shared> weak = shared_;
    shared_->collect = [collect_options, weak](Baselines& baselines, const std::stop_token& stop) {
      if (const auto s = weak.lock()) {
        baselines.collect_connections = s->collect_connections.load(std::memory_order_relaxed);
        baselines.collect_io = s->collect_io.load(std::memory_order_relaxed);
        baselines.collect_gpu_processes = s->collect_gpu_processes.load(std::memory_order_relaxed);
        baselines.disable_gpu = s->disable_gpu.load(std::memory_order_relaxed);
        baselines.need_live_ports = s->need_live_ports.load(std::memory_order_relaxed);
        baselines.show_hidden_mounts = s->show_hidden_mounts.load(std::memory_order_relaxed);
      }
      return collect(collect_options, baselines, stop);
    };
  }
}

Sampler::Sampler(SamplerOptions options, CollectStopFn fn)
    : options_(options), shared_(std::make_shared<Shared>()) {
  shared_->notify_fd = ::eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK);
  shared_->collect = std::move(fn);
}

void Sampler::set_demand(bool collect_connections, bool collect_gpu_processes, bool disable_gpu,
                         bool need_live_ports, bool show_hidden_mounts, bool collect_io) {
  const bool prev_conns =
      shared_->collect_connections.exchange(collect_connections, std::memory_order_relaxed);
  const bool prev_gpu =
      shared_->collect_gpu_processes.exchange(collect_gpu_processes, std::memory_order_relaxed);
  shared_->disable_gpu.store(disable_gpu, std::memory_order_relaxed);
  const bool prev_ports =
      shared_->need_live_ports.exchange(need_live_ports, std::memory_order_relaxed);
  const bool prev_mounts =
      shared_->show_hidden_mounts.exchange(show_hidden_mounts, std::memory_order_relaxed);
  const bool prev_io = shared_->collect_io.exchange(collect_io, std::memory_order_relaxed);
  if ((!prev_conns && collect_connections) || (!prev_gpu && collect_gpu_processes) ||
      (!prev_ports && need_live_ports) || (!prev_mounts && show_hidden_mounts) ||
      (!prev_io && collect_io)) {
    shared_->wake_now.store(true, std::memory_order_relaxed);
    shared_->request_cv.notify_one();
  }
}

Sampler::~Sampler() { stop(); }

void Sampler::start() {
  if (started_) return;
  started_ = true;
  {
    const std::scoped_lock lock{shared_->mutex};
    shared_->stop = false;
    shared_->busy = false;
    shared_->stale = false;
  }
  auto shared_work = shared_;
  const SamplerOptions options = options_;
  worker_ = std::jthread([shared_work = std::move(shared_work), options](std::stop_token st) mutable {
    work(std::move(shared_work), options, std::move(st));
  });
}

void Sampler::stop() {
  if (!started_) return;
  {
    const std::scoped_lock lock{shared_->mutex};
    shared_->stop = true;
  }
  worker_.request_stop();
  shared_->request_cv.notify_all();

  if (worker_.joinable()) worker_.join();
  started_ = false;
}

void Sampler::work(std::shared_ptr<Shared> shared, SamplerOptions options, std::stop_token stop) {
#if defined(__linux__)
  ::pthread_setname_np(::pthread_self(), "triage:sampler");
#endif
  std::unique_lock lock(shared->mutex);
  bool first = true;
  std::uint64_t tick_count = 0;
  auto next_tick = std::chrono::steady_clock::now();
  while (!shared->stop && !stop.stop_requested()) {
    if (!first) {
      next_tick += options.interval;
      const auto now_wait = std::chrono::steady_clock::now();
      if (next_tick < now_wait) next_tick = now_wait;
      shared->request_cv.wait_until(
          lock, stop, next_tick, [&] {
            return shared->stop || stop.stop_requested() ||
                   shared->wake_now.load(std::memory_order_relaxed);
          });
      shared->wake_now.store(false, std::memory_order_relaxed);
      if (shared->stop || stop.stop_requested()) break;
    }
    first = false;

    const auto started_at = std::chrono::steady_clock::now();
    shared->busy = true;
    shared->collect_started_at = started_at;
    std::vector<std::shared_ptr<const Snapshot>> to_free;
    to_free.swap(shared->retired);
    lock.unlock();

    to_free.clear();
#if defined(__linux__) && defined(__GLIBC__)
    if (++tick_count % 60 == 0) {
      ::malloc_trim(0);
    }
#endif

    Snapshot snapshot;
    bool ok = true;
    try {
      snapshot = shared->collect(shared->baselines, stop);
    } catch (...) {
      ok = false;
    }

    const auto finished_at = std::chrono::steady_clock::now();
    lock.lock();
    shared->busy = false;
    if (options.deadline > std::chrono::milliseconds{0} &&
        finished_at - started_at > options.deadline) {
      shared->stale = true;
      if (options.interval > std::chrono::milliseconds{0}) {
        shared->skipped += static_cast<std::uint64_t>(
            1 + (finished_at - started_at - options.deadline) / options.interval);
      }
    } else {
      shared->stale = !ok;
    }
    if (ok) {
      try {
        shared->latest = std::make_shared<const Snapshot>(std::move(snapshot));
        ++shared->completed;
      } catch (...) {
        shared->stale = true;
      }
    }
    if (shared->notify_fd >= 0) {
      const std::uint64_t one = 1;
      const ssize_t ignored = ::write(shared->notify_fd, &one, sizeof one);
      (void)ignored;
    }
    if (shared->stop || stop.stop_requested()) break;
  }
}

std::shared_ptr<const Snapshot> Sampler::latest() const {
  const std::scoped_lock lock{shared_->mutex};
  return shared_->latest;
}

void Sampler::retire(std::shared_ptr<const Snapshot> old) {
  if (!old) return;
  const std::scoped_lock lock{shared_->mutex};
  shared_->retired.push_back(std::move(old));
}

bool Sampler::stale() const {
  const std::scoped_lock lock{shared_->mutex};
  if (shared_->stale) return true;
  if (shared_->busy && options_.deadline > std::chrono::milliseconds{0} &&
      std::chrono::steady_clock::now() - shared_->collect_started_at >= options_.deadline) {
    return true;
  }
  return false;
}

int Sampler::notify_fd() const noexcept { return shared_->notify_fd; }

std::uint64_t Sampler::completed_ticks() const {
  const std::scoped_lock lock{shared_->mutex};
  return shared_->completed;
}

std::uint64_t Sampler::skipped_ticks() const {
  const std::scoped_lock lock{shared_->mutex};
  std::uint64_t total = shared_->skipped;
  if (shared_->busy && options_.interval > std::chrono::milliseconds{0}) {
    const auto elapsed = std::chrono::steady_clock::now() - shared_->collect_started_at;
    if (elapsed > options_.deadline) {
      total += 1 + static_cast<std::uint64_t>((elapsed - options_.deadline) / options_.interval);
    }
  }
  return total;
}

}
