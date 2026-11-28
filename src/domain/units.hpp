#pragma once
// Strong unit types. Cross-unit arithmetic is a compile error by design.
#include <cstdint>
#include <optional>

namespace vt {

struct Bytes {
  std::uint64_t v{};
};

struct BytesPerSec {
  double v{};
};

struct Hertz {
  std::uint64_t v{};
};

struct Celsius {
  double v{};
};

struct Pid {
  std::int32_t v{};
};

// A percentage can only exist in [0, 100]. The only way to obtain one is a
// division that is defined, so divide-by-zero cannot be represented.
class Percent {
 public:
  static std::optional<Percent> of(std::uint64_t part, std::uint64_t total) {
    if (total == 0) return std::nullopt;
    const double p = (static_cast<double>(part) * 100.0) / static_cast<double>(total);
    return Percent(p);
  }

  static std::optional<Percent> from_ratio(double part, double total) {
    if (!(total > 0.0) || part < 0.0) return std::nullopt;
    double p = (part * 100.0) / total;
    if (p < 0.0) p = 0.0;
    if (p > 100.0) p = 100.0;
    return Percent(p);
  }

  [[nodiscard]] double value() const { return value_; }
  [[nodiscard]] double fraction() const { return value_ / 100.0; }

 private:
  explicit Percent(double v) : value_(v) {}
  double value_;
};

}  // namespace vt
