#pragma once
// Availability is a first-class value: an absent metric cannot be mistaken for
// a zero, because a zero can only exist inside a present value.
#include <cassert>
#include <cstdint>
#include <optional>
#include <ostream>
#include <string_view>
#include <utility>

#include "compat/attributes.hpp"

namespace vt {

enum class Availability : std::uint8_t {
  Available = 0,
  NotExposed,
  NeedsRoot,
  PermissionDenied,
  UnsupportedPlatform,
  TransientFailure,
  ParseFailure,
};

[[nodiscard]] constexpr std::string_view to_string(Availability a) {
  switch (a) {
    case Availability::Available: return "available";
    case Availability::NotExposed: return "not exposed";
    case Availability::NeedsRoot: return "needs root";
    case Availability::PermissionDenied: return "permission denied";
    case Availability::UnsupportedPlatform: return "unsupported platform";
    case Availability::TransientFailure: return "unavailable now";
    case Availability::ParseFailure: return "unreadable source";
  }
  return "unknown";
}

struct SourceId {
  std::string_view path;
};

inline std::ostream& operator<<(std::ostream& os, Availability a) {
  return os << to_string(a);
}

template <class T>
class Metric {
 public:
  // Default construction is always "absent": no value can appear by accident.
  Metric() : value_(std::nullopt), why_(Availability::NotExposed), source_{} {}

  [[nodiscard]] static Metric ok(T value, SourceId source) {
    return Metric(std::optional<T>(std::move(value)), Availability::Available, source);
  }

  [[nodiscard]] static Metric absent(Availability why, SourceId source) {
    assert(why != Availability::Available);
    return Metric(std::nullopt, why, source);
  }

  [[nodiscard]] bool available() const noexcept { return value_.has_value(); }
  [[nodiscard]] const T& operator*() const TRIAGE_LIFETIMEBOUND { return *value_; }
  [[nodiscard]] const T* operator->() const TRIAGE_LIFETIMEBOUND { return &*value_; }
  [[nodiscard]] const std::optional<T>& value() const noexcept TRIAGE_LIFETIMEBOUND {
    return value_;
  }
  [[nodiscard]] Availability why() const noexcept { return why_; }
  [[nodiscard]] SourceId source() const noexcept { return source_; }

 private:
  Metric(std::optional<T> value, Availability why, SourceId source)
      : value_(std::move(value)), why_(why), source_(source) {}

  std::optional<T> value_;
  Availability why_;
  SourceId source_;
};

}  // namespace vt
