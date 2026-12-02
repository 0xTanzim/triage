#pragma once
// Owns the sampling cadence, the collection worker and the immutable snapshot.
// Synchronized state guards only the published pointer and small control flags.
#include <atomic>
#include <chrono>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <stop_token>
#include <thread>

#include "compat/features.hpp"
#include "sampling/snapshot.hpp"

namespace vt {

using CollectFn = std::move_only_function<Snapshot(Baselines&)>;
using CollectStopFn = std::move_only_function<Snapshot(Baselines&, const std::stop_token&)>;

struct SamplerOptions {
  std::chrono::milliseconds interval{1000};
  std::chrono::milliseconds deadline{750};
  CollectOptions collect{};
};

[[nodiscard]] SamplerOptions make_sampler_options(std::int64_t interval_ms);

class Sampler {
 public:
  explicit Sampler(SamplerOptions options, CollectFn fn = {});
  Sampler(SamplerOptions options, CollectStopFn fn);
  ~Sampler();

  Sampler(const Sampler&) = delete;
  Sampler& operator=(const Sampler&) = delete;

  void start();
  void stop();
  void set_collect_connections(bool enabled);
  void set_demand(bool collect_connections, bool collect_gpu_processes, bool disable_gpu = false,
                  bool need_live_ports = true, bool show_hidden_mounts = false);

  [[nodiscard]] std::shared_ptr<const Snapshot> latest() const;
  void retire(std::shared_ptr<const Snapshot> old);
  // Readable whenever a new snapshot has been published, so the UI can sleep
  // instead of polling. Owned by the shared state; -1 when eventfd is unavailable.
  [[nodiscard]] int notify_fd() const noexcept;
  [[nodiscard]] bool stale() const;
  [[nodiscard]] std::uint64_t completed_ticks() const;
  [[nodiscard]] std::uint64_t skipped_ticks() const;

 private:
  struct Shared;

  static void work(std::shared_ptr<Shared> shared, SamplerOptions options, std::stop_token stop);

  SamplerOptions options_;
  std::shared_ptr<Shared> shared_;
  bool started_{false};
  // Thread is declared last so destruction stops and joins it before any
  // state or shared ownership is torn down.
  std::jthread worker_;
};

}  // namespace vt
