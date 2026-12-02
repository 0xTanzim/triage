#pragma once
// Owns the sampling cadence, the collection worker and the immutable snapshot.
// One mutex guards only the published pointer and the small state flags.
#include <atomic>
#include <chrono>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <thread>

#include "sampling/snapshot.hpp"

namespace vt {

using CollectFn = std::function<Snapshot(Baselines&)>;

struct SamplerOptions {
  std::chrono::milliseconds interval{1000};
  std::chrono::milliseconds deadline{750};
  CollectOptions collect{};
};

// The monitor's sampler cadence for a given interval in milliseconds: the
// expensive sources (the /proc scan, the hwmon walk) refresh on their own
// longer period, so the panels say how old their value is instead of
// pretending. Shared by the dashboard loop and batch mode so both faces of
// the live monitor sample alike.
SamplerOptions make_sampler_options(std::int64_t interval_ms);

class Sampler {
 public:
  explicit Sampler(SamplerOptions options, CollectFn fn = {});
  ~Sampler();

  Sampler(const Sampler&) = delete;
  Sampler& operator=(const Sampler&) = delete;

  void start();
  void stop();
  void set_collect_connections(bool enabled);
  void set_demand(bool collect_connections, bool collect_gpu_processes, bool disable_gpu = false);

  [[nodiscard]] std::shared_ptr<const Snapshot> latest() const;
  // Readable whenever a new snapshot has been published, so the UI can sleep
  // instead of polling. Owned by the shared state, which outlives any detached
  // worker; -1 when eventfd is unavailable.
  [[nodiscard]] int notify_fd() const;
  [[nodiscard]] bool stale() const;
  [[nodiscard]] std::uint64_t completed_ticks() const;
  [[nodiscard]] std::uint64_t skipped_ticks() const;

 private:
  struct Shared;

  static void tick(std::shared_ptr<Shared> shared, SamplerOptions options);
  static void work(std::shared_ptr<Shared> shared, const CollectFn& collect);

  SamplerOptions options_;
  CollectFn collect_;
  std::shared_ptr<Shared> shared_;
  std::thread ticker_;
  std::thread worker_;
  bool started_{false};
};

}  // namespace vt
