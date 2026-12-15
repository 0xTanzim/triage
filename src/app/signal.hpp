#pragma once
// The only mutating operation in the product: a user-confirmed signal to one
// selected process. Identity is locked with (pid, starttime) and the signal is
// delivered through a pidfd, so a recycled PID can never receive it.
#include <chrono>
#include <cstdint>
#include <expected>
#include <string>
#include <vector>

#include "domain/units.hpp"
#include "input/fsm.hpp"

namespace vt {

// Sends `kind` to `pid` only when the process's current start time still
// matches `expected_starttime`. Refuses PID 1/2 and this process.
[[nodiscard]] std::expected<void, std::string> send_process_signal(
    Pid pid, std::uint64_t expected_starttime, SignalKind kind);

// Smart Free Port: delivers `kind` to every verified target. Each pidfd is
// opened and its starttime checked individually; failures are collected rather
// than allowing one vanished child to abort the rest of the tree.
[[nodiscard]] std::expected<void, std::string> send_process_signals(
    const std::vector<ProcTarget>& targets, SignalKind kind);

enum class FreeWatchVerdict { Wait, Freed, StillHeld, Unavailable };

// Smart Free completion rule: a port is only ever reported freed from a
// fresh, available port table. A missing table before the deadline waits;
// at the deadline it reports Unavailable, never Freed.
[[nodiscard]] FreeWatchVerdict free_watch_verdict(std::chrono::milliseconds elapsed,
                                                  bool holder_present, bool ports_available);

}  // namespace vt
