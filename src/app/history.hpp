#pragma once
// A fixed-capacity series of recent samples, oldest first. Capacity is fixed at
// construction so the dashboard's history can never grow with uptime.
#include <cstddef>
#include <span>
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

}  // namespace vt
