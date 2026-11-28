#pragma once
// Cross-cutting source policy as higher-order functions: availability mapping,
// timing, and deadline detection. Nothing here re-implements a reader.
#include <cerrno>
#include <chrono>
#include <type_traits>
#include <utility>

#include "domain/result.hpp"

namespace vt::decorate {

// Maps a syscall errno to a precise availability reason.
inline Availability availability_from_errno(int err) {
  switch (err) {
    case ENOENT: return Availability::NotExposed;
    case EACCES:
    case EPERM: return Availability::PermissionDenied;
    case ENOTDIR:
    case EINVAL: return Availability::ParseFailure;
    default: return Availability::TransientFailure;
  }
}

// Attaches the source and refines a generic failure using its errno.
template <class T>
Result<T> with_availability(Result<T> r, SourceId id, Availability when_absent) {
  if (!r) {
    if (r.error().source.path.empty()) r.error().source = id;
    if (r.error().sys_error == ENOENT) {
      r.error().why = when_absent;
    } else if (r.error().sys_error != 0) {
      r.error().why = availability_from_errno(r.error().sys_error);
    }
  }
  return r;
}

template <class Fn>
auto with_timing(Fn&& fn, std::chrono::nanoseconds& elapsed)
    -> std::invoke_result_t<Fn> {
  const auto start = std::chrono::steady_clock::now();
  auto result = std::forward<Fn>(fn)();
  elapsed = std::chrono::steady_clock::now() - start;
  return result;
}

// A blocking syscall cannot be interrupted portably, so the deadline is
// detected rather than enforced: overrunning work is reported as transient.
template <class Fn>
auto with_deadline(Fn&& fn, std::chrono::milliseconds budget, SourceId id)
    -> std::invoke_result_t<Fn> {
  const auto start = std::chrono::steady_clock::now();
  auto result = std::forward<Fn>(fn)();
  const auto elapsed =
      std::chrono::duration_cast<std::chrono::milliseconds>(
          std::chrono::steady_clock::now() - start);
  if (result.has_value() && elapsed > budget) {
    return decltype(result)(fail(Availability::TransientFailure, id,
                                 "collection exceeded deadline"));
  }
  return result;
}

}  // namespace vt::decorate
