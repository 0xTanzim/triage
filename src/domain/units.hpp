#pragma once

#include <cstdint>
#include <optional>

namespace vt {

struct Bytes {
  std::uint64_t v{};
};

struct Pid {
  std::int32_t v{};
};



class Percent {
 public:
  static std::optional<Percent> of(std::uint64_t part, std::uint64_t total) {
    if (total == 0) return std::nullopt;
    double p = (static_cast<double>(part) * 100.0) / static_cast<double>(total);
    if (p > 100.0) p = 100.0;
    return Percent(p);
  }


  [[nodiscard]] double value() const { return value_; }

 private:
  explicit Percent(double v) : value_(v) {}
  double value_{0.0};
};

}
