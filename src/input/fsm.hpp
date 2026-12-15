#pragma once




#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "render/cockpit.hpp"

namespace vt {

enum class SignalKind : std::uint8_t { Stop, Continue, Terminate, Kill };




struct SignalRequest {
  std::vector<ProcTarget> targets;
  SignalKind kind{SignalKind::Terminate};
  std::uint16_t free_port{0};
  bool tree{false};
  bool free_udp{false};
};

struct InputOutcome {
  bool quit{false};
  bool redraw{false};
  std::optional<SignalRequest> signal;


  std::string copy_text;
};



InputOutcome process_cockpit_input(CockpitState& state, std::string& buffer,
                                   const Snapshot* shown, const CockpitPlan& plan,
                                   bool mouse_enabled);




InputOutcome process_cockpit_escape(CockpitState& state, std::string& buffer,
                                    const Snapshot* shown);



void ensure_selection(CockpitState& state, const Snapshot& snapshot,
                      CockpitModelCache* cache = nullptr);
void ensure_core_selection(CockpitState& state, const Snapshot& snapshot);

}
