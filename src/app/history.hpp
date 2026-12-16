#pragma once

#include <algorithm>
#include <cstddef>
#include <deque>
#include <limits>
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

template <class T>
class SnapshotRing {
 public:
  static constexpr std::size_t kUnboundedBytes = std::numeric_limits<std::size_t>::max();

  explicit SnapshotRing(std::size_t capacity, std::size_t byte_budget = kUnboundedBytes)
      : capacity_(capacity == 0 ? 1 : capacity), byte_budget_(byte_budget) {}

  [[nodiscard]] std::vector<std::shared_ptr<const T>> push(std::shared_ptr<const T> item,
                                                          std::size_t bytes = 0) {
    std::vector<std::shared_ptr<const T>> evicted;
    items_.push_back(std::move(item));
    costs_.push_back(bytes);
    retained_bytes_ += bytes;
    while (items_.size() > capacity_) {
      evicted.push_back(std::move(items_.front()));
      retained_bytes_ -= costs_.front();
      items_.pop_front();
      costs_.pop_front();
    }
    while (retained_bytes_ > byte_budget_ && items_.size() > 1) {
      evicted.push_back(std::move(items_.front()));
      retained_bytes_ -= costs_.front();
      items_.pop_front();
      costs_.pop_front();
    }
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
  [[nodiscard]] std::size_t retained_bytes() const noexcept { return retained_bytes_; }

 private:
  std::deque<std::shared_ptr<const T>> items_;
  std::deque<std::size_t> costs_;
  std::size_t capacity_{1};
  std::size_t byte_budget_{kUnboundedBytes};
  std::size_t retained_bytes_{0};
};

}
