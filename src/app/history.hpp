#pragma once
// A fixed-capacity series of recent samples, oldest first. Capacity is fixed at
// construction so the dashboard's history can never grow with uptime.
#include <algorithm>
#include <cstddef>
#include <deque>
#include <memory>
#include <span>
#include <utility>
#include <vector>

#include "compat/attributes.hpp"

namespace vt {

class History {
 public:
  explicit History(std::size_t capacity = 60)
      : buffer_(capacity * 2, 0.0), capacity_(capacity) {}

  void push(double value) noexcept {
    if (capacity_ == 0) return;
    if (size_ < capacity_) {
      buffer_[size_] = value;
      buffer_[size_ + capacity_] = value;
      ++size_;
      return;
    }
    buffer_[head_] = value;
    buffer_[head_ + capacity_] = value;
    head_ = (head_ + 1) % capacity_;
  }

  void clear() noexcept {
    head_ = 0;
    size_ = 0;
  }

  [[nodiscard]] std::span<const double> values() const noexcept TRIAGE_LIFETIMEBOUND {
    if (size_ == 0) return {};
    return {buffer_.data() + head_, size_};
  }
  [[nodiscard]] std::size_t size() const noexcept { return size_; }
  [[nodiscard]] std::size_t capacity() const noexcept { return capacity_; }

 private:
  std::vector<double> buffer_;
  std::size_t capacity_{0};
  std::size_t head_{0};
  std::size_t size_{0};
};

// Fixed-capacity ring of retained snapshots, oldest first. push() returns
// the evicted entry (once at capacity) so the caller can hand it back to
// its owner (the sampler worker) exactly once. from_back(ago) clamps the
// replay offset to the oldest retained entry.
template <class T>
class SnapshotRing {
 public:
  explicit SnapshotRing(std::size_t capacity) : capacity_(capacity == 0 ? 1 : capacity) {}

  std::shared_ptr<const T> push(std::shared_ptr<const T> item) {
    std::shared_ptr<const T> evicted;
    if (items_.size() >= capacity_) {
      evicted = items_.front();
      items_.pop_front();
    }
    items_.push_back(std::move(item));
    return evicted;
  }

  [[nodiscard]] std::shared_ptr<const T> from_back(std::size_t ago) const {
    if (items_.empty()) return nullptr;
    const std::size_t back = std::min(ago, items_.size() - 1);
    return items_[items_.size() - 1 - back];
  }

  [[nodiscard]] bool empty() const noexcept { return items_.empty(); }
  [[nodiscard]] std::size_t size() const noexcept { return items_.size(); }
  [[nodiscard]] std::size_t capacity() const noexcept { return capacity_; }

 private:
  std::deque<std::shared_ptr<const T>> items_;
  std::size_t capacity_{1};
};

}  // namespace vt
