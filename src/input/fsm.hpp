#pragma once
// The cockpit's zero-conflict input state machine. Standard keys and vim keys
// resolve to the same actions; modal states (filter, palette, help, confirm,
// go-jump) own their keys. No terminal I/O happens here: the caller feeds raw
// bytes and writes the returned frame.
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "render/cockpit.hpp"

namespace vt {

enum class SignalKind : std::uint8_t { Stop, Continue, Terminate, Kill };

// A confirmed signal carries the identity the user saw in the dialog. The
// monitor verifies every pair again before the syscall; it must never
// re-resolve targets from mutable selection state.
struct SignalRequest {
  std::vector<ProcTarget> targets;
  SignalKind kind{SignalKind::Terminate};
  std::uint16_t free_port{0};  // nonzero when this is a Smart Free action
  bool tree{false};
  bool free_udp{false};
};

struct InputOutcome {
  bool quit{false};
  bool redraw{false};
  std::optional<SignalRequest> signal;
  // An explicit copy request (managed-service stop command). The monitor emits
  // it through the terminal layer; the FSM never writes escapes.
  std::string copy_text;
};

// Consumes every complete sequence in `buffer`, leaving an incomplete trailing
// escape sequence for the next read.
InputOutcome process_cockpit_input(CockpitState& state, std::string& buffer,
                                   const Snapshot* shown, const CockpitPlan& plan,
                                   bool mouse_enabled);

// A terminal sends Esc as a single byte that is indistinguishable from the
// start of a sequence until the next byte fails to arrive. After a short
// timeout the caller flushes it as a real Esc press.
InputOutcome process_cockpit_escape(CockpitState& state, std::string& buffer,
                                    const Snapshot* shown);

// Keeps the selected PID valid as processes come and go. Called by the monitor
// after a new snapshot; it never steals a valid selection.
void ensure_selection(CockpitState& state, const Snapshot& snapshot,
                      CockpitModelCache* cache = nullptr);
void ensure_core_selection(CockpitState& state, const Snapshot& snapshot);

}  // namespace vt
