#pragma once
// A fixed-capacity series of recent samples, oldest first. Capacity is fixed at
// construction so the dashboard's history can never grow with uptime.
#include <cstddef>
#include <span>
#include <vector>

namespace vt {

class History {
 public:
  explicit History(std::size_t capacity = 60) : values_(0) {
    values_.reserve(capacity);
    capacity_ = capacity;
  }

  void push(double value) {
    if (capacity_ == 0) return;
    if (values_.size() == capacity_) values_.erase(values_.begin());
    values_.push_back(value);
  }

  void clear() { values_.clear(); }

  [[nodiscard]] std::span<const double> values() const { return values_; }
  [[nodiscard]] std::size_t size() const { return values_.size(); }
  [[nodiscard]] std::size_t capacity() const { return capacity_; }

 private:
  std::vector<double> values_;
  std::size_t capacity_{0};
};

}  // namespace vt
