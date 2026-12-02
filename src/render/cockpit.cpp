#include "render/cockpit.hpp"
#include "render/cockpit_internal.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <charconv>
#include <cmath>
#include <format>
#include <limits>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include "domain/format.hpp"
#include "domain/text.hpp"

namespace vt {
using namespace render_internal;

Frame build_cockpit(int width, int height, const Snapshot& snapshot, const CockpitState& state,
                    GlyphMode glyphs, const Snapshot* baseline) {
  const CockpitPlan plan = plan_cockpit(width, height, snapshot, state);
  return build_cockpit(width, height, snapshot, state, glyphs, plan, baseline);
}

Frame build_cockpit(int width, int height, const Snapshot& snapshot, const CockpitState& state,
                    GlyphMode glyphs, const CockpitPlan& plan, const Snapshot* baseline) {
  Frame frame(width, height);
  build_cockpit_into(frame, width, height, snapshot, state, glyphs, plan, baseline, nullptr);
  return frame;
}

void build_cockpit_into(Frame& target, int width, int height, const Snapshot& snapshot,
                        const CockpitState& state, GlyphMode glyphs, const CockpitPlan& plan,
                        const Snapshot* baseline, CockpitModelCache* cache) {
  const bool ascii = is_ascii(glyphs);
  target.reset(width, height, make_style(ColorRole::Default, ColorRole::Canvas));
  Frame& frame = target;
  if (width < kMinCockpitWidth || height < kMinCockpitHeight) {
    const std::string message =
        std::format("triage needs at least {}x{} (now {}x{})", kMinCockpitWidth,
                    kMinCockpitHeight, width, height);
    put(frame, 0, height / 2, width, message, make_style(ColorRole::Dim, ColorRole::Canvas,
                                                         true),
        ascii);
    return;
  }
  const Diagnosis& diagnosis = plan.diagnosis;
  draw_topbar(frame, plan.topbar, snapshot, state, diagnosis, ascii);
  if (plan.has_triage) draw_triage_bar(frame, plan.triage, diagnosis, ascii);
  if (plan.has_replay) draw_replay_bar(frame, plan.replay, state, ascii);

  for (const auto& region : plan.regions) {
    switch (region.panel) {
      case PanelId::Cpu: render_cpu(frame, region.box, snapshot, state, ascii, baseline); break;
      case PanelId::Gpu: render_gpu(frame, region.box, snapshot, state, ascii); break;
      case PanelId::Memory: render_memory(frame, region.box, snapshot, state, ascii, baseline); break;
      case PanelId::Disk: render_disk(frame, region.box, snapshot, state, ascii); break;
      case PanelId::Network: render_network(frame, region.box, snapshot, state, ascii); break;
      case PanelId::Processes:
        render_processes(frame, region.box, snapshot, state, ascii, false, baseline, cache);
        break;
      case PanelId::Thermals:
        if (state.workspace == 3 || state.zoom == PanelId::Thermals) {
          render_sensor_matrix(frame, region.box, snapshot, state, ascii);
        } else {
          render_thermals(frame, region.box, snapshot, state, ascii);
        }
        break;
      case PanelId::Ports:
        render_processes(frame, region.box, snapshot, state, ascii, true, nullptr, cache);
        break;
      case PanelId::Topology: render_topology(frame, region.box, snapshot, ascii); break;
      default: break;
    }
  }

  if (plan.bp == Breakpoint::XS && state.workspace == 1 && state.zoom == PanelId::Canvas &&
      plan.workspace.h >= 2) {
    draw_xs_summary(frame, Box{plan.workspace.x, plan.workspace.y, plan.workspace.w, 1},
                    snapshot, ascii);
  }

  if (plan.has_bottom_bar) {
    if (state.filter_prompt) {
      frame.fill_rect(plan.bottom_bar.x, plan.bottom_bar.y, plan.bottom_bar.w, 1,
                      make_style(ColorRole::Default, ColorRole::Elevated));
      Pen line(frame, plan.bottom_bar.x + 1, plan.bottom_bar.y, plan.bottom_bar.w - 2, ascii);
      line.add("/ ", make_style(ColorRole::Accent, ColorRole::Elevated, true));
      line.add(state.filter.empty() ? std::string("filter the active workspace (e.g. :3000, @ctr, nvme, core 12)")
                                    : state.filter,
               make_style(state.filter.empty() ? ColorRole::Dim : ColorRole::Bright,
                          ColorRole::Elevated));
      line.add("_", make_style(ColorRole::Accent, ColorRole::Elevated));
      line.right(plan.bottom_bar.w >= 80 ? "Enter apply \u00b7 Esc clear" : "Enter/Esc",
                 make_style(ColorRole::Dim, ColorRole::Elevated));
    } else {
      frame.fill_rect(plan.bottom_bar.x, plan.bottom_bar.y, plan.bottom_bar.w, 1,
                      make_style(ColorRole::Default, ColorRole::Elevated));
      Pen line(frame, plan.bottom_bar.x + 1, plan.bottom_bar.y, plan.bottom_bar.w - 2, ascii);
      line.add("go to \u2192 ", make_style(ColorRole::Accent, ColorRole::Elevated, true));
      const std::array<std::pair<std::string_view, std::string_view>, 7> jumps = {
          {{"c", "cpu"}, {"u", "gpu"}, {"m", "memory"}, {"s", "storage"}, {"n", "network"},
           {"p", "workloads"}, {"t", "thermals"}}};
      for (const auto& [key, label] : jumps) {
        line.add(std::format(" {} {} ", key, label), make_style(ColorRole::Dim, ColorRole::Elevated));
      }
      line.add(" Esc cancel", make_style(ColorRole::Dim, ColorRole::Elevated));
    }
  }
  draw_footer(frame, plan.footer, state, ascii);

  // Overlays replace the workspace; drawers slide over the right side.
  if (state.help) {
    draw_help(frame, plan.workspace, state, ascii);
  } else if (state.palette) {
    draw_palette(frame, plan.workspace, state, ascii);
  } else if (state.confirm) {
    draw_confirm(frame, plan.workspace, state, ascii);
  } else if (state.drawer == Drawer::Explain) {
    draw_explain(frame, plan.workspace, snapshot, diagnosis, state, ascii);
  } else if (state.drawer == Drawer::Inspect) {
    draw_inspect(frame, plan.workspace, snapshot, state, ascii);
  }
  draw_toast(frame, plan.workspace, state, ascii);
}

void patch_cockpit_topbar(Frame& frame, const CockpitPlan& plan, const Snapshot& snapshot,
                          const CockpitState& state, GlyphMode glyphs) {
  draw_topbar(frame, plan.topbar, snapshot, state, plan.diagnosis, is_ascii(glyphs));
}

}  // namespace vt
