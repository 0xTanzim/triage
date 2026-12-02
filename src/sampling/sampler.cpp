#include "sampling/sampler.hpp"

#include <sys/eventfd.h>
#include <unistd.h>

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
  std::condition_variable_any done_cv;
  std::shared_ptr<const Snapshot> latest;
  Baselines baselines;
  bool busy{false};
  bool stop{false};
  bool request{false};
  bool stale{false};
  std::atomic<bool> collect_connections{false};
  std::atomic<bool> collect_gpu_processes{false};
  std::atomic<bool> disable_gpu{false};
  std::uint64_t completed{0};
  std::uint64_t skipped{0};
};

SamplerOptions make_sampler_options(std::int64_t interval_ms) {
  const auto interval = std::chrono::milliseconds{interval_ms};
  SamplerOptions options;
  options.interval = interval;
  options.deadline = std::chrono::milliseconds{std::min<std::int64_t>(interval_ms * 3, 2000)};
  options.collect.process_period =
      std::clamp(interval * 5, std::chrono::milliseconds{2000}, std::chrono::milliseconds{15000});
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
    shared_->collect = [collect_options, weak](Baselines& baselines, const std::stop_token&) {
      if (const auto s = weak.lock()) {
        baselines.collect_connections = s->collect_connections.load(std::memory_order_relaxed);
        baselines.collect_gpu_processes = s->collect_gpu_processes.load(std::memory_order_relaxed);
        baselines.disable_gpu = s->disable_gpu.load(std::memory_order_relaxed);
      }
      return collect(collect_options, baselines);
    };
  }
}

Sampler::Sampler(SamplerOptions options, CollectStopFn fn)
    : options_(options), shared_(std::make_shared<Shared>()) {
  shared_->notify_fd = ::eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK);
  shared_->collect = std::move(fn);
}

void Sampler::set_collect_connections(bool enabled) {
  shared_->collect_connections.store(enabled, std::memory_order_relaxed);
}

void Sampler::set_demand(bool collect_connections, bool collect_gpu_processes, bool disable_gpu) {
  shared_->collect_connections.store(collect_connections, std::memory_order_relaxed);
  shared_->collect_gpu_processes.store(collect_gpu_processes, std::memory_order_relaxed);
  shared_->disable_gpu.store(disable_gpu, std::memory_order_relaxed);
}

Sampler::~Sampler() { stop(); }

void Sampler::start() {
  if (started_) return;
  started_ = true;
  {
    const std::scoped_lock lock{shared_->mutex};
    shared_->stop = false;
    shared_->request = false;
    shared_->busy = false;
  }
  auto shared_work = shared_;
  auto shared_tick = shared_;
  const SamplerOptions options = options_;
  worker_ = std::jthread([shared_work = std::move(shared_work)](std::stop_token st) mutable {
    work(std::move(shared_work), std::move(st));
  });
  ticker_ = std::jthread([shared_tick = std::move(shared_tick), options](std::stop_token st) mutable {
    tick(std::move(shared_tick), options, std::move(st));
  });
}

void Sampler::stop() {
  if (!started_) return;
  {
    const std::scoped_lock lock{shared_->mutex};
    shared_->stop = true;
  }
  ticker_.request_stop();
  worker_.request_stop();
  shared_->request_cv.notify_all();
  shared_->done_cv.notify_all();

  if (ticker_.joinable()) ticker_.join();
  if (worker_.joinable()) worker_.join();
  started_ = false;
}

void Sampler::tick(std::shared_ptr<Shared> shared, SamplerOptions options, std::stop_token stop) {
  std::unique_lock lock(shared->mutex);
  bool first = true;
  while (!shared->stop && !stop.stop_requested()) {
    if (!first) {
      shared->done_cv.wait_for(lock, stop, options.interval,
                               [&] { return shared->stop || stop.stop_requested(); });
      if (shared->stop || stop.stop_requested()) break;
    }
    first = false;
    if (shared->busy) {
      ++shared->skipped;
      continue;
    }
    shared->busy = true;
    shared->request = true;
    shared->request_cv.notify_one();

    const bool finished = shared->done_cv.wait_for(
        lock, stop, options.deadline,
        [&] { return !shared->busy || shared->stop || stop.stop_requested(); });
    if (!finished && !shared->stop && !stop.stop_requested()) {
      shared->stale = true;
      ++shared->skipped;
    }
  }
}

void Sampler::work(std::shared_ptr<Shared> shared, std::stop_token stop) {
  std::unique_lock lock(shared->mutex);
  while (!shared->stop && !stop.stop_requested()) {
    shared->request_cv.wait(lock, stop,
                            [&] { return shared->stop || shared->request || stop.stop_requested(); });
    if (shared->stop || stop.stop_requested()) break;
    shared->request = false;
    lock.unlock();

    Snapshot snapshot;
    bool ok = true;
    try {
      snapshot = shared->collect(shared->baselines, stop);
    } catch (...) {
      ok = false;
    }

    lock.lock();
    if (ok) {
      shared->latest = std::make_shared<const Snapshot>(std::move(snapshot));
      shared->stale = false;
      ++shared->completed;
    } else {
      shared->stale = true;
    }
    if (shared->notify_fd >= 0) {
      const std::uint64_t one = 1;
      const ssize_t ignored = ::write(shared->notify_fd, &one, sizeof one);
      (void)ignored;
    }
    shared->busy = false;
    shared->done_cv.notify_all();
    if (shared->stop || stop.stop_requested()) break;
  }
}

std::shared_ptr<const Snapshot> Sampler::latest() const {
  const std::scoped_lock lock{shared_->mutex};
  return shared_->latest;
}

bool Sampler::stale() const {
  const std::scoped_lock lock{shared_->mutex};
  return shared_->stale;
}

int Sampler::notify_fd() const noexcept { return shared_->notify_fd; }

std::uint64_t Sampler::completed_ticks() const {
  const std::scoped_lock lock{shared_->mutex};
  return shared_->completed;
}

std::uint64_t Sampler::skipped_ticks() const {
  const std::scoped_lock lock{shared_->mutex};
  return shared_->skipped;
}

}  // namespace vt
