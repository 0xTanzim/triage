#pragma once



#include <chrono>
#include <cstdint>
#include <expected>
#include <string>
#include <vector>

#include "domain/units.hpp"
#include "input/fsm.hpp"

namespace vt {



[[nodiscard]] std::expected<void, std::string> send_process_signal(
    Pid pid, std::uint64_t expected_starttime, SignalKind kind);




[[nodiscard]] std::expected<void, std::string> send_process_signals(
    const std::vector<ProcTarget>& targets, SignalKind kind);

enum class FreeWatchVerdict { Wait, Freed, StillHeld, Unavailable };

enum class PortsFreshness { Fresh, Stale, Unavailable };

[[nodiscard]] FreeWatchVerdict free_watch_verdict(std::chrono::milliseconds elapsed,
                                                  bool holder_present, PortsFreshness freshness);

}
