#include "sampling/sampler.hpp"

#include <sys/eventfd.h>
#include <unistd.h>

#include <cerrno>
#include <algorithm>
#include <condition_variable>
#include <cstdint>
#include <utility>

namespace vt {

struct Sampler::Shared {
  ~Shared() {
    if (notify_fd >= 0) ::close(notify_fd);
  }
  int notify_fd{-1};  // owned here so a detached worker cannot write a closed fd
  mutable std::mutex mutex;
  std::condition_variable request_cv;
  std::condition_variable done_cv;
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
  // The expensive sources (a /proc scan, the hwmon walk) are refreshed on their
  // own cadence; the panels say how old their value is instead of pretending.
  options.collect.process_period =
      std::clamp(interval * 5, std::chrono::milliseconds{2000}, std::chrono::milliseconds{15000});
  options.collect.sensor_period =
      std::clamp(interval * 10, std::chrono::milliseconds{10000}, std::chrono::milliseconds{60000});
  // Sensors feed the dashboard's one-row strip; the walk runs on its own
  // period, so the cost stays off the fast tick.
  options.collect.include_sensors = true;
  return options;
}

Sampler::Sampler(SamplerOptions options, CollectFn fn)
    : options_(options),
      collect_(std::move(fn)),
      shared_(std::make_shared<Shared>()) {
  shared_->notify_fd = ::eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK);
  if (!collect_) {
    const CollectOptions collect_options = options_.collect;
    auto shared = shared_;
    collect_ = [collect_options, shared = std::move(shared)](Baselines& baselines) {
      baselines.collect_connections = shared->collect_connections.load(std::memory_order_relaxed);
      baselines.collect_gpu_processes =
          shared->collect_gpu_processes.load(std::memory_order_relaxed);
      baselines.disable_gpu = shared->disable_gpu.load(std::memory_order_relaxed);
      return collect(collect_options, baselines);
    };
  }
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
  auto shared = shared_;
  auto collect_fn = collect_;
  SamplerOptions options = options_;
  worker_ = std::thread([shared, collect_fn = std::move(collect_fn)]() mutable {
    work(std::move(shared), collect_fn);
  });
  ticker_ = std::thread([shared = std::move(shared), options]() mutable {
    tick(std::move(shared), options);
  });
}

void Sampler::stop() {
  if (!started_) return;
  std::unique_lock lock(shared_->mutex);
  if (shared_->stop) {
    lock.unlock();
  } else {
    shared_->stop = true;
    lock.unlock();
    shared_->request_cv.notify_all();
    shared_->done_cv.notify_all();
  }
  if (ticker_.joinable()) ticker_.join();

  if (worker_.joinable()) {
    std::unique_lock done(shared_->mutex);
    const bool finished = shared_->done_cv.wait_for(done, std::chrono::milliseconds{250},
                                                    [this] { return !shared_->busy; });
    done.unlock();
    if (finished) {
      worker_.join();
    } else {
      // A syscall is still blocked. The worker owns only shared state, which
      // outlives this object, so detaching is safe; one thread exits with the
      // process.
      worker_.detach();
    }
  }
  started_ = false;
}

void Sampler::tick(std::shared_ptr<Shared> shared, SamplerOptions options) {
  std::unique_lock lock(shared->mutex);
  bool first = true;
  while (!shared->stop) {
    // The first sample is requested immediately: waiting a whole interval
    // first leaves the dashboard saying "collecting" for up to 10 s.
    if (!first) {
      shared->done_cv.wait_for(lock, options.interval, [&] { return shared->stop; });
      if (shared->stop) break;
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
        lock, options.deadline, [&] { return !shared->busy || shared->stop; });
    if (!finished) {
      shared->stale = true;
      ++shared->skipped;
    }
  }
}

void Sampler::work(std::shared_ptr<Shared> shared, const CollectFn& collect) {
  std::unique_lock lock(shared->mutex);
  while (!shared->stop) {
    shared->request_cv.wait(lock, [&] { return shared->stop || shared->request; });
    if (shared->stop) break;
    shared->request = false;
    lock.unlock();

    Snapshot snapshot;
    bool ok = true;
    try {
      snapshot = collect(shared->baselines);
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
      // A full counter just means a wakeup is already pending; nothing is lost.
      const ssize_t ignored = ::write(shared->notify_fd, &one, sizeof one);
      (void)ignored;
    }
    shared->busy = false;
    shared->done_cv.notify_all();
    if (shared->stop) break;
  }
}

std::shared_ptr<const Snapshot> Sampler::latest() const {
  std::lock_guard lock(shared_->mutex);
  return shared_->latest;
}

bool Sampler::stale() const {
  std::lock_guard lock(shared_->mutex);
  return shared_->stale;
}

int Sampler::notify_fd() const { return shared_->notify_fd; }

std::uint64_t Sampler::completed_ticks() const {
  std::lock_guard lock(shared_->mutex);
  return shared_->completed;
}

std::uint64_t Sampler::skipped_ticks() const {
  std::lock_guard lock(shared_->mutex);
  return shared_->skipped;
}

}  // namespace vt
