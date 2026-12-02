#pragma once
// Result<T>: either a value or a Failure carrying reason, source and detail.
// Uses std::expected when available and a variant-based fallback otherwise.
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <variant>

#include "compat/attributes.hpp"
#include "compat/features.hpp"
#include "domain/metric.hpp"

#if TRIAGE_HAS_EXPECTED
#include <expected>
#endif

namespace vt {

enum class RecoveryAction : std::uint8_t { Retryable, FixInput, EscalateHuman };

enum class ErrorCode : std::uint16_t {
  None = 0,
  TransientIo = 1001,
  ParseError = 2001,
  InvalidInput = 2002,
  PermissionDenied = 3001,
  Unsupported = 3002,
};

[[nodiscard]] constexpr RecoveryAction default_recovery(Availability why) noexcept {
  switch (why) {
    case Availability::TransientFailure: return RecoveryAction::Retryable;
    case Availability::ParseFailure: return RecoveryAction::FixInput;
    case Availability::Available:
    case Availability::NotExposed:
    case Availability::NeedsRoot:
    case Availability::PermissionDenied:
    case Availability::UnsupportedPlatform: return RecoveryAction::EscalateHuman;
  }
  return RecoveryAction::EscalateHuman;
}

struct Failure {
  Availability why{Availability::TransientFailure};
  SourceId source{};
  std::string detail{};
  int sys_error{0};  // errno, when the failure came from a syscall
  ErrorCode code{ErrorCode::None};
  RecoveryAction action{RecoveryAction::Retryable};
  std::string fix_hint{};
};

#if TRIAGE_HAS_EXPECTED

template <class T>
using Result = std::expected<T, Failure>;

inline std::unexpected<Failure> fail(Availability why, SourceId source,
                                    std::string detail = {}, int sys_error = 0) {
  return std::unexpected(Failure{why, source, std::move(detail), sys_error});
}

#else

struct FailureBox {
  Failure payload;
};

template <class T>
class Result {
 public:
  Result(T value) : storage_(std::move(value)) {}
  Result(FailureBox box) : storage_(std::move(box.payload)) {}

  [[nodiscard]] bool has_value() const { return storage_.index() == 0; }
  explicit operator bool() const { return has_value(); }
  [[nodiscard]] T& value() & { return std::get<0>(storage_); }
  [[nodiscard]] const T& value() const& { return std::get<0>(storage_); }
  [[nodiscard]] T&& value() && { return std::get<0>(std::move(storage_)); }
  [[nodiscard]] T& operator*() & { return value(); }
  [[nodiscard]] const T& operator*() const& { return value(); }
  [[nodiscard]] T* operator->() { return &value(); }
  [[nodiscard]] const T* operator->() const { return &value(); }
  [[nodiscard]] Failure& error() & { return std::get<1>(storage_); }
  [[nodiscard]] const Failure& error() const& { return std::get<1>(storage_); }

 private:
  std::variant<T, Failure> storage_;
};

inline FailureBox fail(Availability why, SourceId source, std::string detail = {},
                       int sys_error = 0) {
  return FailureBox{Failure{why, source, std::move(detail), sys_error}};
}

#endif

}  // namespace vt
