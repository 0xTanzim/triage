#include "render/cockpit.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <format>
#include <limits>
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
namespace {

constexpr int kPanelGap = 1;

bool is_ascii(GlyphMode glyphs) { return glyphs == GlyphMode::Ascii; }

std::string_view corner_tl(bool ascii) { return ascii ? "+" : "\u256d"; }
std::string_view corner_tr(bool ascii) { return ascii ? "+" : "\u256e"; }
std::string_view corner_bl(bool ascii) { return ascii ? "+" : "\u2570"; }
std::string_view corner_br(bool ascii) { return ascii ? "+" : "\u256f"; }
std::string_view line_h(bool ascii) { return ascii ? "-" : "\u2500"; }
std::string_view line_v(bool ascii) { return ascii ? "|" : "\u2502"; }

std::string_view dash(bool ascii) { return ascii ? "-" : "\u2014"; }
std::string_view dot(bool ascii) { return ascii ? "." : "\u00b7"; }
std::string_view arrow_down(bool ascii) { return ascii ? "v" : "\u2193"; }
std::string_view arrow_up(bool ascii) { return ascii ? "^" : "\u2191"; }
std::string_view bullet(bool ascii) { return ascii ? "*" : "\u25cf"; }

Style make_style(ColorRole fg, ColorRole bg = ColorRole::Panel, bool bold = false) {
  return Style{fg, bg, bold};
}

int clamp_int(int value, int low, int high) {
  if (high < low) return low;
  return std::max(low, std::min(value, high));
}

std::string ascii_fold(std::string_view text) {
  std::string out;
  out.reserve(text.size());
  std::size_t i = 0;
  while (i < text.size()) {
    const Utf8Unit unit = decode_at(text, i);
    if (unit.valid && unit.bytes > 1) {
      switch (unit.cp) {
        case 0x00b7: out += '-'; break;           // middle dot
        case 0x2014: out += '-'; break;           // em dash
        case 0x2192: out += "->"; break;          // right arrow
        case 0x2190: out += "<-"; break;          // left arrow
        case 0x2191: out += '^'; break;           // up arrow
        case 0x2193: out += 'v'; break;           // down arrow
        case 0x25cf: out += '*'; break;           // black circle
        case 0x258f: out += '#'; break;           // left block (cursor)
        case 0x23f8: out += "||"; break;          // pause sign
        case 0x00b0: break;                       // degree sign
        case 0x2026: out += ".."; break;          // ellipsis
        case 0x25bc: out += 'v'; break;           // sort down
        case 0x25b2: out += '^'; break;           // sort up
        case 0x2502: out += '|'; break;           // vertical rule
        case 0x2500: out += '-'; break;           // horizontal rule
        case 0x256d: case 0x256e: case 0x2570: case 0x256f: out += '+'; break;
        default: out += '?'; break;
      }
      i += unit.bytes;
      continue;
    }
    out.push_back(text[i]);
    ++i;
  }
  return out;
}

std::string clip_text(std::string_view text, int width, bool ascii) {
  if (width <= 0) return {};
  const std::string folded = ascii ? ascii_fold(text) : std::string(text);
  if (display_width(folded) <= width) return folded;
  return truncate_to_width(folded, width, ascii ? ".." : "\u2026");
}

bool plain_ascii(std::string_view text) {
  for (const char raw : text) {
    if (static_cast<unsigned char>(raw) >= 0x80) return false;
  }
  return true;
}

void put(Frame& frame, int x, int y, int max_width, std::string_view text, Style style,
         bool ascii) {
  if (max_width <= 0 || y < 0 || y >= frame.height() || x < 0 || x >= frame.width()) return;
  // Untrusted labels are sanitized before width/clipping math so an escape byte
  // cannot distort measurement; Frame::put_text repeats the check defensively.
  if (std::any_of(text.begin(), text.end(), [](char raw) {
        const auto byte = static_cast<unsigned char>(raw);
        return byte < 0x20 || byte == 0x7f;
      })) {
    const std::string cleaned = sanitize_for_display(text);
    put(frame, x, y, max_width, cleaned, style, ascii);
    return;
  }
  if (plain_ascii(text) && static_cast<int>(text.size()) <= max_width) {
    frame.put_text(x, y, text, style);
    return;
  }
  const std::string clipped = clip_text(text, max_width, ascii);
  if (!clipped.empty()) frame.put_text(x, y, clipped, style);
}

void put_right(Frame& frame, int x, int y, int width, std::string_view text, Style style,
               bool ascii) {
  if (width <= 0 || y < 0 || y >= frame.height()) return;
  const std::string clipped = clip_text(text, width, ascii);
  const int w = display_width(clipped);
  if (w <= 0) return;
  frame.put_text(x + width - w, y, clipped, style);
}

struct Pen {
  Frame& frame;
  int x;
  int y;
  int end;
  int col;
  bool ascii;

  Pen(Frame& f, int x0, int y0, int width, bool ascii_mode)
      : frame(f), x(x0), y(y0), end(x0 + width), col(x0), ascii(ascii_mode) {}

  void add(std::string_view text, Style style) {
    const int room = end - col;
    if (room <= 0) return;
    if (plain_ascii(text) && static_cast<int>(text.size()) <= room) {
      frame.put_text(col, y, text, style);
      col += static_cast<int>(text.size());
      return;
    }
    const std::string clipped = clip_text(text, room, ascii);
    if (clipped.empty()) return;
    frame.put_text(col, y, clipped, style);
    col += display_width(clipped);
  }

  void right(std::string_view text, Style style) {
    const std::string clipped = clip_text(text, end - col, ascii);
    const int w = display_width(clipped);
    if (w <= 0) return;
    frame.put_text(end - w, y, clipped, style);
  }
};

struct PanelContent {
  int x{0};
  int y{0};
  int w{0};
  int h{0};
};

PanelContent draw_panel(Frame& frame, const Box& box, std::string_view title,
                        std::string_view meta, bool focused, bool ascii) {
  if (box.w < 4 || box.h < 2) return {};
  frame.fill_rect(box.x, box.y, box.w, box.h, make_style(ColorRole::Default, ColorRole::Panel));
  const ColorRole border_role = focused ? ColorRole::Focus : ColorRole::Border;
  const ColorRole title_role = focused ? ColorRole::Accent : ColorRole::Header;
  const Style border = make_style(border_role, ColorRole::Panel, focused);
  const Style title_style = make_style(title_role, ColorRole::Panel, focused);
  const Style meta_style = make_style(ColorRole::Dim, ColorRole::Panel);

  // Borders are the hottest drawing path; write cells directly instead of
  // running each glyph through clipping and a temporary string.
  const auto border_cell = [&](int x, int y, std::string_view glyph) {
    if (x < 0 || y < 0 || x >= frame.width() || y >= frame.height()) return;
    Cell& cell = frame.at(x, y);
    cell.text = glyph;
    cell.style = border;
    cell.width = 1;
    cell.continuation = false;
  };
  for (int x = box.x + 1; x < box.x + box.w - 1; ++x) {
    border_cell(x, box.y, line_h(ascii));
    border_cell(x, box.y + box.h - 1, line_h(ascii));
  }
  border_cell(box.x, box.y, corner_tl(ascii));
  border_cell(box.x + box.w - 1, box.y, corner_tr(ascii));
  border_cell(box.x, box.y + box.h - 1, corner_bl(ascii));
  border_cell(box.x + box.w - 1, box.y + box.h - 1, corner_br(ascii));
  for (int y = box.y + 1; y < box.y + box.h - 1; ++y) {
    border_cell(box.x, y, line_v(ascii));
    border_cell(box.x + box.w - 1, y, line_v(ascii));
  }

  // Embedded title and right-aligned meta, both carved out of the top border.
  int meta_start = box.x + box.w - 1;
  if (!meta.empty()) {
    const std::string meta_text = " " + std::string(meta) + " ";
    const int meta_w = display_width(meta_text);
    if (meta_w <= box.w - 10) {
      meta_start = box.x + box.w - 1 - meta_w;
      put(frame, meta_start, box.y, meta_w, meta_text, meta_style, ascii);
    }
  }
  if (!title.empty()) {
    const int room = meta_start - (box.x + 1) - 2;
    if (room > 2) {
      const std::string title_text = " " + std::string(title) + " ";
      put(frame, box.x + 1, box.y, room, title_text, title_style, ascii);
    }
  }
  return PanelContent{box.x + 2, box.y + 1, std::max(0, box.w - 4), std::max(0, box.h - 2)};
}

void draw_bar(Frame& frame, int x, int y, int length, double fraction, ColorRole fill,
              bool ascii) {
  if (length <= 0) return;
  frame.bar(x, y, length, fraction, make_style(fill, ColorRole::Panel),
            make_style(ColorRole::BarEmpty, ColorRole::BarEmpty), ascii);
}

void draw_split_bar(Frame& frame, int x, int y, int length, double used_fraction,
                    double cache_fraction, bool ascii) {
  if (length <= 0) return;
  frame.bar(x, y, length, used_fraction,
            make_style(ColorRole::Bar, ColorRole::Panel),
            make_style(ColorRole::BarEmpty, ColorRole::BarEmpty), ascii);
  const int used_cells = used_fraction <= 0.0
                             ? 0
                             : std::clamp(static_cast<int>(std::lround(used_fraction *
                                                                       static_cast<double>(length))),
                                          1, length);
  const int cache_cells = cache_fraction <= 0.0
                              ? 0
                              : static_cast<int>(std::lround(cache_fraction *
                                                             static_cast<double>(length)));
  const int begin = std::max(0, used_cells - cache_cells);
  for (int i = begin; i < used_cells; ++i) {
    const auto& cell = frame.at(x + i, y);
    frame.at(x + i, y).style = make_style(ColorRole::Ghost, ColorRole::Panel);
    frame.at(x + i, y).text = cell.text;
  }
}

ColorRole severity_role(double percent) {
  if (percent >= 90.0) return ColorRole::Critical;
  if (percent >= 75.0) return ColorRole::Warn;
  return ColorRole::Bar;
}

ColorRole cpu_color(double percent) {
  if (percent >= 85.0) return ColorRole::Critical;
  if (percent >= 65.0) return ColorRole::Warn;
  return ColorRole::Default;
}

std::string fmt_compact_bytes(std::uint64_t bytes) {
  constexpr double kib = 1024.0;
  constexpr double mib = 1024.0 * kib;
  constexpr double gib = 1024.0 * mib;
  const double v = static_cast<double>(bytes);
  if (v <= 0.0) return std::string(dot(false));
  if (v >= gib) return std::format("{:.1f}G", v / gib);
  if (v >= mib) return std::format("{:.0f}M", v / mib);
  if (v >= kib) return std::format("{:.0f}K", v / kib);
  return std::format("{:.0f}B", v);
}

std::string fmt_rate(std::optional<double> bytes_per_sec, bool ascii) {
  if (!bytes_per_sec.has_value()) return std::string(dash(ascii));
  const double v = *bytes_per_sec;
  if (v < 1.0) return std::string(dot(ascii));
  constexpr double mib = 1024.0 * 1024.0;
  constexpr double kib = 1024.0;
  if (v >= mib) return std::format("{:.1f}M/s", v / mib);
  if (v >= kib) return std::format("{:.0f}K/s", v / kib);
  return std::format("{:.0f}B/s", v);
}

std::string fmt_percent(std::optional<double> percent, bool ascii) {
  if (!percent.has_value()) return std::string(dash(ascii));
  return std::format("{:.1f}%", *percent);
}

std::string fmt_replay_age(double seconds) {
  const double clamped = seconds < 0.0 ? 0.0 : seconds;
  if (clamped < 1.0) return std::format("{:.2f}s", clamped);
  if (clamped < 10.0) return std::format("{:.1f}s", clamped);
  return std::format("{:.0f}s", clamped);
}

std::string fmt_temp(std::optional<double> celsius, bool ascii) {
  if (!celsius.has_value()) return std::string(dash(ascii));
  return ascii ? std::format("{:.1f}C", *celsius) : std::format("{:.1f}\u00b0C", *celsius);
}

std::string fmt_ghz(std::optional<double> mhz, bool ascii) {
  if (!mhz.has_value() || *mhz <= 0.0) return std::string(dash(ascii));
  return std::format("{:.2f}G", *mhz / 1000.0);
}

std::string fmt_uptime(double seconds) {
  if (!(seconds > 0.0)) return std::string(dot(false));
  const long long total = static_cast<long long>(seconds);
  const long long days = total / 86400;
  const long long hours = (total % 86400) / 3600;
  const long long minutes = (total % 3600) / 60;
  if (days > 0) return std::format("up {}d {:02}h", days, hours);
  if (hours > 0) return std::format("up {}h {:02}m", hours, minutes);
  return std::format("up {}m", minutes);
}

std::string short_cpu_model(std::string_view model) {
  std::string out(model);
  const auto replace_all = [&out](std::string_view from, std::string_view to) {
    std::size_t pos = 0;
    while ((pos = out.find(from, pos)) != std::string::npos) {
      out.replace(pos, from.size(), to);
      pos += to.size();
    }
  };
  replace_all("Intel(R) Core(TM) ", "");
  replace_all("Intel(R) ", "");
  replace_all("AMD Ryzen ", "Ryzen ");
  replace_all("(R)", "");
  replace_all("(TM)", "");
  replace_all(" CPU", "");
  replace_all("@ ", "@");
  while (!out.empty() && out.back() == ' ') out.pop_back();
  while (!out.empty() && out.front() == ' ') out.erase(out.begin());
  return out;
}

int core_grid_rows(const CpuSample& cpu, int panel_width) {
  if (cpu.logical_cores <= 0) return 0;
  const int content = std::max(0, panel_width - 4);
  const int columns = clamp_int(content / 22, 1, 4);
  return (cpu.logical_cores + columns - 1) / columns;
}

std::string pad_core(int index, int total) {
  const int digits = total >= 100 ? 3 : 2;
  return std::format("c{:0{}d}", index, digits);
}

std::string proc_state(const ProcessSample& process) {
  return process.state_char == '?' ? std::string{"?"} : std::string(1, process.state_char);
}

ColorRole state_color(char state) {
  switch (state) {
    case 'R': return ColorRole::Good;
    case 'D': return ColorRole::Critical;
    case 'T': return ColorRole::Warn;
    case 'Z': return ColorRole::Critical;
    default: return ColorRole::Dim;
  }
}

std::string cpu_state_text(char state, bool ascii) {
  if (state == 'S' || state == 'I' || state == '?') return std::string(dot(ascii));
  return std::string(1, state);
}

std::string fmt_ratio(int used, int limit, bool ascii) {
  if (limit <= 0) return std::string(dash(ascii));
  return std::format("{}/{}", used, limit);
}

std::string fmt_fd_ratio(std::optional<int> fds, std::optional<int> limit, bool ascii) {
  if (!limit.has_value() || *limit <= 0) return std::string(dash(ascii));
  std::string cap;
  if (*limit >= 1'000'000'000) {
    cap = std::format("{:.1f}G", static_cast<double>(*limit) / 1'000'000'000.0);
  } else if (*limit >= 1'000'000) {
    cap = std::format("{:.1f}M", static_cast<double>(*limit) / 1'000'000.0);
  } else if (*limit >= 100'000) {
    cap = std::format("{:.0f}K", static_cast<double>(*limit) / 1'000.0);
  } else {
    cap = std::to_string(*limit);
  }
  const std::string used = fds.has_value() ? std::to_string(*fds) : std::string(dash(ascii));
  return used + "/" + cap;
}

std::string pad_field(std::string_view text, int width, bool ascii) {
  std::string out = clip_text(text, width, ascii);
  const int w = display_width(out);
  if (w < width) out.append(static_cast<std::size_t>(width - w), ' ');
  return out;
}

struct ProcColumnLayout {
  bool show_io{false};
  bool show_fds{false};
  bool show_delta{false};
  int name_width{8};
};

ProcColumnLayout proc_columns(int area_width, bool with_delta) {
  ProcColumnLayout layout;
  layout.show_fds = area_width >= 78;
  layout.show_io = area_width >= 62;
  layout.show_delta = with_delta && area_width >= 90;
  const int fixed = 7 + 2 + 2 + 2 + 1 + 7 + 1 + 7 + (layout.show_io ? 11 : 0) +
                    (layout.show_fds ? 12 : 0) + (layout.show_delta ? 9 : 0);
  layout.name_width = std::max(8, area_width - fixed);
  return layout;
}

std::vector<Box> split_columns(const Box& area, std::initializer_list<int> weights) {
  std::vector<Box> out;
  const int n = static_cast<int>(weights.size());
  if (n <= 0) return out;
  const int gaps = kPanelGap * (n - 1);
  int total_weight = 0;
  for (const int w : weights) total_weight += std::max(0, w);
  int usable = std::max(0, area.w - gaps);
  int x = area.x;
  int i = 0;
  for (const int weight : weights) {
    int w = total_weight > 0 ? usable * std::max(0, weight) / total_weight : 0;
    if (i == n - 1) w = std::max(0, area.x + area.w - x);
    out.push_back(Box{x, area.y, std::max(0, w), area.h});
    x += w + kPanelGap;
    ++i;
  }
  return out;
}

std::vector<Box> split_stacked(const Box& area, std::initializer_list<int> heights) {
  std::vector<Box> out;
  const int n = static_cast<int>(heights.size());
  int y = area.y;
  int remaining = area.h;
  int i = 0;
  for (const int h : heights) {
    int height = (i == n - 1) ? remaining : std::min(std::max(0, h), remaining);
    out.push_back(Box{area.x, y, area.w, height});
    y += height;
    remaining -= height;
    ++i;
  }
  return out;
}

std::vector<std::string> wrap_text(std::string_view text, int width) {
  std::vector<std::string> lines;
  if (width <= 4) return lines;
  std::string current;
  std::size_t pos = 0;
  while (pos <= text.size()) {
    const auto space = text.find(' ', pos);
    const auto word = text.substr(pos, space == std::string_view::npos ? text.size() - pos
                                                                      : space - pos);
    if (!word.empty()) {
      const int candidate = current.empty() ? display_width(word)
                                            : display_width(current) + 1 + display_width(word);
      if (candidate > width && !current.empty()) {
        lines.push_back(current);
        current = std::string(word);
      } else {
        if (!current.empty()) current.push_back(' ');
        current.append(word);
      }
    }
    if (space == std::string_view::npos) break;
    pos = space + 1;
  }
  if (!current.empty()) lines.push_back(current);
  return lines;
}

int panel_focus_index(PanelId panel) {
  switch (panel) {
    case PanelId::Cpu: return 0;
    case PanelId::Gpu: return 1;
    case PanelId::Memory: return 2;
    case PanelId::Disk: return 3;
    case PanelId::Network: return 4;
    case PanelId::Processes: return 5;
    case PanelId::Thermals: return 6;
    case PanelId::Ports: return 7;
    default: return -1;
  }
}

// ---------------------------------------------------------------------------
// Top and bottom chrome
// ---------------------------------------------------------------------------

void draw_topbar(Frame& frame, const Box& box, const Snapshot& snapshot,
                 const CockpitState& state, const Diagnosis& diagnosis, bool ascii) {
  if (box.w < 20 || box.h <= 0) return;
  frame.fill_rect(box.x, box.y, box.w, box.h, make_style(ColorRole::Default, ColorRole::Elevated));
  const Style brand = make_style(ColorRole::Bright, ColorRole::Elevated, true);
  const Style sep = make_style(ColorRole::Ghost, ColorRole::Elevated);
  const Style muted = make_style(ColorRole::Dim, ColorRole::Elevated);
  const Style ghost = make_style(ColorRole::Dim, ColorRole::Elevated);
  const ColorRole health = diagnosis.level == HealthLevel::Critical
                               ? ColorRole::Critical
                               : diagnosis.level == HealthLevel::Warning ? ColorRole::Warn
                               : diagnosis.level == HealthLevel::Unknown ? ColorRole::Dim
                                                                         : ColorRole::Good;
  const Style health_style = make_style(health, ColorRole::Elevated, true);

  Pen left(frame, box.x + 1, box.y, box.w / 2, ascii);
  left.add("triage", brand);
  left.add(" \u2502 ", sep);
  if (snapshot.system.available() && !snapshot.system->hostname.empty()) {
    left.add(snapshot.system->hostname, muted);
    left.add(" \u2502 ", sep);
  }
  left.add(diagnosis.label, health_style);
  if (diagnosis.level == HealthLevel::Nominal) {
    // At narrow widths the verdict is the useful part; a clipped "CPU 9.0% M"
    // is worse than omitting the optional figures.
    if (box.w >= 100) {
      left.add("  ", muted);
      if (snapshot.cpu.available()) {
        left.add(std::format("CPU {}  ", fmt_percent(snapshot.cpu->total_percent, ascii)), muted);
      }
      if (snapshot.mem.available()) {
        left.add(std::format("MEM {:.0f}%", snapshot.mem->used_percent), muted);
      }
    }
  }
  // Right side. Visual order is badges -> PSI -> uptime -> clock; drawing
  // right-to-left keeps the clock pinned to the far right. PSI and uptime are
  // shed at the same widths the prototype hides them (.hide-sm/.hide-xs).
  struct Segment {
    std::string text;
    Style style;
  };
  std::vector<Segment> essential;
  if (!state.filter.empty()) {
    essential.push_back({"FILTER " + state.filter,
                         make_style(ColorRole::Accent, ColorRole::Elevated, true)});
  }
  if (state.zoom != PanelId::Canvas) {
    essential.push_back({"ZOOM [Esc]", make_style(ColorRole::Accent, ColorRole::Elevated, true)});
  }
  if (state.baseline) {
    essential.push_back({"DIFF", make_style(ColorRole::Accent, ColorRole::Elevated, true)});
  }
  if (state.replay) {
    essential.push_back({std::format("REPLAY -{}", fmt_replay_age(state.replay_age_seconds)),
                         make_style(ColorRole::Warn, ColorRole::Elevated, true)});
  }
  if (state.paused) {
    essential.push_back({"PAUSED", make_style(ColorRole::Warn, ColorRole::Elevated, true)});
  }
  if (!state.stale.empty()) {
    essential.push_back({"stale " + state.stale, make_style(ColorRole::Warn, ColorRole::Elevated)});
  }
  std::vector<Segment> optional;
  if (box.w >= 110 && snapshot.pressure.available()) {
    const auto psi = *snapshot.pressure;
    optional.push_back({"PSI", ghost});
    const auto add_psi = [&optional](std::string_view label, std::optional<double> value) {
      if (!value.has_value()) return;
      const ColorRole role = *value >= 15.0 ? (*value >= 30.0 ? ColorRole::Critical
                                                              : ColorRole::Warn)
                                            : ColorRole::Dim;
      optional.push_back({std::format("{}:{:.1f}%", label, *value),
                          make_style(role, ColorRole::Elevated)});
    };
    add_psi("C", psi.cpu_some_avg10);
    add_psi("M", psi.memory_full_avg10);
    add_psi("IO", psi.io_full_avg10);
  }
  if (box.w < 110 && snapshot.sensors.available()) {
    std::optional<double> hottest;
    for (const auto& temp : snapshot.sensors->temps) {
      if (temp.category != "CPU") continue;
      if (!hottest.has_value() || temp.celsius > *hottest) hottest = temp.celsius;
    }
    if (hottest.has_value()) {
      optional.push_back({"TEMP " + fmt_temp(hottest, ascii),
                          make_style(ColorRole::Warn, ColorRole::Elevated)});
    }
  }
  if (box.w >= 75 && snapshot.system.available() &&
      snapshot.system->uptime_seconds.has_value()) {
    optional.push_back({fmt_uptime(*snapshot.system->uptime_seconds), muted});
  }
  Segment clock_segment;
  if (!state.clock.empty()) clock_segment = {state.clock, ghost};

  const int limit = box.w / 2 + box.w / 4;
  const auto width_of = [](const std::vector<Segment>& segments) {
    int total = 0;
    for (const auto& segment : segments) total += display_width(segment.text) + 1;
    return total;
  };
  int total = width_of(essential) + width_of(optional) + display_width(clock_segment.text) + 1;
  while (total > limit && !optional.empty()) {
    total -= display_width(optional.back().text) + 1;
    optional.pop_back();
  }
  std::vector<Segment> right = essential;
  right.insert(right.end(), optional.begin(), optional.end());
  if (!clock_segment.text.empty()) right.push_back(clock_segment);
  int x = box.x + box.w - 1;
  for (auto it = right.rbegin(); it != right.rend(); ++it) {
    const int w = display_width(it->text);
    x -= w;
    if (x < box.x + box.w / 2) break;
    put(frame, x, box.y, w, it->text, it->style, ascii);
    --x;
  }
}

void draw_triage_bar(Frame& frame, const Box& box, const Diagnosis& diagnosis, bool ascii) {
  if (box.w < 20 || box.h <= 0) return;
  const ColorRole role = diagnosis.level == HealthLevel::Warning ||
                                 diagnosis.level == HealthLevel::Unknown
                             ? ColorRole::Warn
                             : ColorRole::Critical;
  frame.fill_rect(box.x, box.y, box.w, box.h, make_style(role, ColorRole::Elevated));
  const std::string actions = diagnosis.culprit.has_value()
                                  ? (box.w >= 100 ? "[f] focus culprit  [e] explain"
                                                  : "[f] focus  [e] explain")
                                  : "[e] explain";
  const int hint_width = display_width(actions);
  const int text_width = std::max(4, box.w - 2 - hint_width - 1);
  Pen pen(frame, box.x + 1, box.y, text_width, ascii);
  pen.add("[!] ", make_style(role, ColorRole::Elevated, true));
  pen.add(diagnosis.summary.empty() ? diagnosis.label : diagnosis.summary,
          make_style(ColorRole::Bright, ColorRole::Elevated));
  put_right(frame, box.x + 1, box.y, box.w - 2, actions,
            make_style(ColorRole::Dim, ColorRole::Elevated), ascii);
}

void draw_replay_bar(Frame& frame, const Box& box, const CockpitState& state, bool ascii) {
  if (box.w < 20 || box.h <= 0) return;
  frame.fill_rect(box.x, box.y, box.w, box.h, make_style(ColorRole::Warn, ColorRole::Elevated));
  Pen pen(frame, box.x + 1, box.y, box.w - 2, ascii);
  pen.add(ascii ? "|| TIME-TRAVEL REPLAY" : "\u23f8 TIME-TRAVEL REPLAY",
          make_style(ColorRole::Warn, ColorRole::Elevated, true));
  pen.add("  -" + fmt_replay_age(state.replay_age_seconds),
          make_style(ColorRole::Bright, ColorRole::Elevated));
  pen.add("  [/] scrub  [p] live", make_style(ColorRole::Dim, ColorRole::Elevated));
}

void draw_footer(Frame& frame, const Box& box, const CockpitState& state, bool ascii) {
  if (box.w < 20 || box.h <= 0) return;
  frame.fill_rect(box.x, box.y, box.w, box.h, make_style(ColorRole::Default, ColorRole::Elevated));
  const Style muted = make_style(ColorRole::Dim, ColorRole::Elevated);
  const Style key = make_style(ColorRole::Accent, ColorRole::Elevated, true);
  const bool compact_tabs = box.w < 90;
  Pen tabs(frame, box.x + 1, box.y, std::max(0, box.w - 2), ascii);
  const std::array<std::string_view, 4> full_names = {"Overview", "Workloads", "Hardware",
                                                      "I/O & Net"};
  const std::array<std::string_view, 4> short_names = {"Ov", "Wk", "Hw", "I/O"};
  const auto& names = compact_tabs ? short_names : full_names;
  for (int i = 0; i < 4; ++i) {
    const bool active = state.workspace == i + 1;
    tabs.add(" ", muted);
    tabs.add(std::format("[{}]", i + 1), active ? key : muted);
    tabs.add(std::string(" ") + std::string(names[static_cast<std::size_t>(i)]), active
                                                                                   ? make_style(ColorRole::Accent, ColorRole::Elevated, true)
                                                                                   : muted);
    tabs.add("  ", muted);
  }

  struct Hint {
    std::string_view key;
    std::string_view label;
  };
  std::vector<Hint> hints;
  const bool modal = state.help || state.palette || state.confirm || state.filter_prompt;
  if (state.help) {
    hints = {{"Esc", "close"}, {"j/k", "scroll"}};
  } else if (state.palette) {
    hints = {{"Enter", "run"}, {"Esc", "close"}};
  } else if (state.confirm) {
    hints = {{"t/s/K", "signal"}, {"Esc", "cancel"}};
  } else if (state.filter_prompt) {
    hints = {{"Enter", "apply"}, {"Esc", "clear"}};
  } else switch (state.focus) {
    case PanelId::Cpu:
      hints = {{"Tab", "panel"}, {"h/j/k/l", "core"}, {"[/]", "view"}, {"z", "zoom"},
               {"e", "explain"}, {"/", "filter"}};
      break;
    case PanelId::Gpu:
      hints = {{"Tab", "panel"}, {"z", "zoom"}, {"e", "explain"}};
      break;
    case PanelId::Memory:
      hints = {{"Tab", "panel"}, {"z", "zoom"}, {"b", "diff"}, {"e", "explain"}};
      break;
    case PanelId::Disk:
      hints = {{"Tab", "panel"}, {"z", "zoom"}, {"e", "explain"}};
      break;
    case PanelId::Network:
      hints = {{"Tab", "panel"}, {"z", "zoom"}, {"e", "explain"}};
      break;
    case PanelId::Thermals:
      hints = {{"Tab", "panel"}, {"3", "all sensors"}, {"z", "zoom"}, {"e", "explain"}};
      break;
    case PanelId::Ports:
      hints = {{"Tab", "panel"}, {"j/k", "port"}, {"x", "signal"}};
      break;
    default:
      hints = {{"Tab", "panel"}, {"j/k", "select"}, {"[/]", "lens"}, {"Enter", "expand"},
               {"i", "inspect"}, {"x", "signal"}, {"s", "sort"}, {"/", "filter"}};
      break;
  }
  // The hint region starts after the four workspace tabs. Movement hints stay
  // pinned at its left edge and help/quit at its right edge; the rest yield.
  if (box.w < 60) return;
  const int region_x = box.x + (compact_tabs ? 38 : 64);
  std::string primary;
  for (std::size_t i = 0; i < hints.size() && i < 2; ++i) {
    if (!primary.empty()) primary += "  ";
    primary += std::format("{} {}", hints[i].key, hints[i].label);
  }
  const int primary_w = display_width(primary);
  const int primary_end = region_x + primary_w;
  int x = box.x + box.w - 1;
  const auto draw_right = [&](std::string_view text) {
    const int w = display_width(text);
    if (x - w < primary_end + 2) return false;
    x -= w;
    put(frame, x, box.y, w, text, muted, ascii);
    x -= 2;
    return true;
  };
  if (!modal) {
    draw_right("q quit");
    draw_right("? help");
  }
  if (!modal && hints.size() > 2 && x > primary_end + 2) {
    for (auto it = hints.rbegin(); it != hints.rend() - 2; ++it) {
      const std::string text = std::format("{} {}", it->key, it->label);
      const int w = display_width(text);
      if (x - w < primary_end + 2) break;
      x -= w;
      put(frame, x, box.y, w, text, muted, ascii);
      x -= 2;
    }
  }
  if (region_x + primary_w < box.x + box.w) {
    put(frame, region_x, box.y, primary_w, primary, make_style(ColorRole::Dim, ColorRole::Elevated),
        ascii);
  }
}

void draw_xs_summary(Frame& frame, const Box& box, const Snapshot& snapshot, bool ascii) {
  if (box.w < 20 || box.h <= 0) return;
  frame.fill_rect(box.x, box.y, box.w, box.h, make_style(ColorRole::Default, ColorRole::Elevated));
  Pen pen(frame, box.x + 1, box.y, box.w - 2, ascii);
  const Style muted = make_style(ColorRole::Dim, ColorRole::Elevated);
  const Style value = make_style(ColorRole::Default, ColorRole::Elevated);
  pen.add("CPU ", muted);
  pen.add(snapshot.cpu.available() ? fmt_percent(snapshot.cpu->total_percent, ascii)
                                   : std::string(dash(ascii)),
          value);
  pen.add("  MEM ", muted);
  pen.add(snapshot.mem.available() ? std::format("{:.0f}%", snapshot.mem->used_percent)
                                    : std::string(dash(ascii)),
          value);
  pen.add("  TEMP ", muted);
  std::optional<double> hottest;
  if (snapshot.sensors.available()) {
    for (const auto& temp : snapshot.sensors->temps) {
      if (temp.category != "CPU") continue;
      if (!hottest.has_value() || temp.celsius > *hottest) hottest = temp.celsius;
    }
  }
  pen.add(fmt_temp(hottest, ascii), value);
}

// ---------------------------------------------------------------------------
// Panels
// ---------------------------------------------------------------------------

// selected_core is a kernel CPU index, not an array position: CPU indexes can
// be sparse after hotplug. Resolve the position at the point of use.
int core_position(const CpuSample& cpu, int index) {
  for (int i = 0; i < static_cast<int>(cpu.cores.size()); ++i) {
    if (cpu.cores[static_cast<std::size_t>(i)].index == index) return i;
  }
  return -1;
}

int draw_core_grid(Frame& frame, const PanelContent& area, const CpuSample& cpu,
                   int selected_core, bool ascii) {
  const int n = static_cast<int>(cpu.cores.size());
  if (n <= 0 || area.h <= 0) return 0;
  const int columns = clamp_int(area.w / 22, 1, 4);
  const int cell_w = std::max(14, area.w / columns);
  const int bar_w = std::max(4, cell_w - 12);
  int drawn_rows = 0;
  for (int i = 0; i < n; ++i) {
    const int row = i / columns;
    const int col = i % columns;
    if (row >= area.h) break;
    const auto& core = cpu.cores[static_cast<std::size_t>(i)];
    const double pct = core.percent.value_or(0.0);
    const int x = area.x + col * cell_w;
    const int y = area.y + row;
    const bool selected = core.index == selected_core;
    if (selected) {
      frame.fill_rect(x, y, cell_w - 1, 1, make_style(ColorRole::Default, ColorRole::Selected));
    }
    const ColorRole bg = selected ? ColorRole::Selected : ColorRole::Panel;
    Pen pen(frame, x, y, cell_w - 2, ascii);
    pen.add(pad_core(core.index, n), make_style(ColorRole::Dim, bg));
    pen.add(" ", make_style(ColorRole::Default, bg));
    if (bar_w >= 4) {
      draw_bar(frame, pen.col, y, bar_w, pct / 100.0,
               pct >= 85.0 ? ColorRole::Critical : pct >= 65.0 ? ColorRole::Warn : ColorRole::Bar,
               ascii);
      pen.col += bar_w + 1;
    }
    pen.add(fmt_percent(core.percent, ascii),
            make_style(core.percent.has_value() ? cpu_color(pct) : ColorRole::Dim, bg,
                       selected));
    drawn_rows = row + 1;
  }
  return drawn_rows;
}

std::string core_last_text(const CoreSample& core, bool ascii) {
  if (!core.last_pid.has_value()) return std::string(dash(ascii));
  return std::format("{} ({})", core.last_name.empty() ? "?" : core.last_name,
                     core.last_pid->v);
}

void draw_heatmap(Frame& frame, const PanelContent& area, const CpuSample& cpu,
                  const CockpitState& state, int rows, bool ascii) {
  const int n = static_cast<int>(cpu.cores.size());
  if (n <= 0 || rows <= 0) return;
  const int left_w = std::max(24, area.w * 62 / 100);
  const int right_x = area.x + left_w + 2;
  const int right_w = std::max(0, area.x + area.w - right_x);

  // Group by NUMA node when the kernel exposes it; otherwise draw chunks of
  // eight so the CCX/CCD pattern is visible on a uniform topology.
  std::vector<std::pair<std::string, std::vector<const CoreSample*>>> groups;
  if (cpu.numa_nodes.has_value() && *cpu.numa_nodes > 1) {
    std::vector<int> nodes;
    for (const auto& core : cpu.cores) {
      if (core.numa_node.has_value()) nodes.push_back(*core.numa_node);
    }
    std::sort(nodes.begin(), nodes.end());
    nodes.erase(std::unique(nodes.begin(), nodes.end()), nodes.end());
    for (const int node : nodes) {
      std::vector<const CoreSample*> members;
      for (const auto& core : cpu.cores) {
        if (core.numa_node.value_or(-1) == node) members.push_back(&core);
      }
      groups.emplace_back("N" + std::to_string(node), std::move(members));
    }
  }
  if (groups.empty()) {
    for (int start = 0; start < n; start += 8) {
      std::vector<const CoreSample*> members;
      for (int i = start; i < std::min(n, start + 8); ++i) {
        members.push_back(&cpu.cores[static_cast<std::size_t>(i)]);
      }
      groups.emplace_back("CCD" + std::to_string(start / 8), std::move(members));
    }
  }

  int y = area.y;
  const int label_w = 7;
  for (const auto& [label, members] : groups) {
    if (y >= area.y + rows) break;
    int total = 0;
    int present = 0;
    for (const auto* core : members) {
      if (!core->percent.has_value()) continue;
      total += static_cast<int>(*core->percent);
      ++present;
    }
    const bool complete = present == static_cast<int>(members.size()) && present > 0;
    const int avg = present > 0 ? total / present : 0;
    Pen pen(frame, area.x, y, label_w, ascii);
    pen.add(label, make_style(ColorRole::Dim));
    pen.add(complete ? std::format("{:>3}%", avg) : std::string("   ") + std::string(dash(ascii)),
            make_style(complete && avg >= 75 ? ColorRole::Warn : ColorRole::Dim));
    int x = area.x + label_w + 1;
    for (const auto* core : members) {
      if (x + 1 > area.x + left_w) break;
      const double pct = core->percent.value_or(0.0);
      const ColorRole heat =
          static_cast<ColorRole>(std::to_underlying(ColorRole::Heat0) + heat_bucket(pct));
      const bool cursor = core->index == state.selected_core;
      frame.at(x, y).style = Style{cursor ? ColorRole::Bright : ColorRole::Dim, heat, cursor};
      frame.at(x, y).text = !core->percent.has_value()
                                ? std::string(dash(ascii))
                                : (cursor ? (ascii ? "#" : "\u258f") : " ");
      frame.at(x, y).width = 1;
      frame.at(x, y).continuation = false;
      x += 2;  // one cell per core plus a gap
    }
    ++y;
  }

  // Outlier column.
  int right_y = area.y;
  int pinned = 0;
  int idle = 0;
  for (const auto& core : cpu.cores) {
    if (!core.percent.has_value()) continue;
    if (*core.percent >= 90.0) ++pinned;
    if (*core.percent <= 5.0) ++idle;
  }
  if (right_w > 8 && right_y < area.y + rows) {
    Pen pin(frame, right_x, right_y++, right_w, ascii);
    pin.add("PINNED >=90%: ", make_style(ColorRole::Dim));
    pin.add(std::to_string(pinned), make_style(pinned > 0 ? ColorRole::Warn : ColorRole::Default));
    pin.add("  IDLE: ", make_style(ColorRole::Dim));
    pin.add(std::to_string(idle), make_style(ColorRole::Default));
    Pen title(frame, right_x, right_y++, right_w, ascii);
    title.add("TOP BUSY CORES", make_style(ColorRole::Dim));
    std::vector<const CoreSample*> sorted;
    for (const auto& core : cpu.cores) sorted.push_back(&core);
    std::partial_sort(sorted.begin(),
                      sorted.begin() +
                          static_cast<std::ptrdiff_t>(std::min<std::size_t>(4, sorted.size())),
                      sorted.end(),
                      [](const CoreSample* a, const CoreSample* b) {
                        return a->percent.value_or(-1.0) > b->percent.value_or(-1.0);
                      });
    for (std::size_t i = 0; i < std::min<std::size_t>(4, sorted.size()) &&
                            right_y < area.y + rows;
         ++i) {
      const auto* core = sorted[i];
      const double pct = core->percent.value_or(0.0);
      Pen row(frame, right_x, right_y++, right_w, ascii);
      row.add(pad_core(core->index, n), make_style(ColorRole::Default));
      row.add(" " + fmt_percent(core->percent, ascii),
              make_style(core->percent.has_value() ? cpu_color(pct) : ColorRole::Dim));
      row.add(" " + fmt_ghz(core->mhz, ascii), make_style(ColorRole::Dim));
      row.add(" " + fmt_temp(core->temp_celsius, ascii),
              make_style(core->temp_celsius.value_or(0.0) > 88.0 ? ColorRole::Critical
                                                                 : ColorRole::Dim));
    }
  }
}

void draw_cpu_table(Frame& frame, const PanelContent& area, const CpuSample& cpu, bool ascii) {
  if (area.h < 2 || area.w < 60) return;
  const int n = static_cast<int>(cpu.cores.size());
  Pen header(frame, area.x, area.y, area.w, ascii);
  header.add("CORE  NUMA  TOTAL   USR   SYS   IOW  FREQ   TEMP  LAST", make_style(ColorRole::Dim));
  std::vector<const CoreSample*> sorted;
  for (const auto& core : cpu.cores) sorted.push_back(&core);
  std::sort(sorted.begin(), sorted.end(), [](const CoreSample* a, const CoreSample* b) {
    return a->percent.value_or(0.0) > b->percent.value_or(0.0);
  });
  for (int i = 0; i < area.h - 1 && i < static_cast<int>(sorted.size()); ++i) {
    const auto* core = sorted[static_cast<std::size_t>(i)];
    const double pct = core->percent.value_or(0.0);
    Pen row(frame, area.x, area.y + 1 + i, area.w, ascii);
    row.add(pad_core(core->index, n), make_style(ColorRole::Default));
    row.add(std::format("  N{}", core->numa_node.value_or(0)), make_style(ColorRole::Dim));
    const std::string total_text = fmt_percent(core->percent, ascii);
    const int total_pad = std::max(0, 5 - display_width(total_text));
    std::string total_field(static_cast<std::size_t>(total_pad), ' ');
    total_field += total_text;
    row.add("  " + total_field,
            make_style(core->percent.has_value() ? cpu_color(pct) : ColorRole::Dim));
    row.add("  " + fmt_percent(core->usr_percent, ascii), make_style(ColorRole::Dim));
    row.add("  " + fmt_percent(core->sys_percent, ascii), make_style(ColorRole::Dim));
    row.add("  " + fmt_percent(core->iow_percent, ascii), make_style(ColorRole::Dim));
    row.add("  " + fmt_ghz(core->mhz, ascii), make_style(ColorRole::Dim));
    row.add("  " + fmt_temp(core->temp_celsius, ascii), make_style(ColorRole::Dim));
    row.add("  " + core_last_text(*core, ascii), make_style(ColorRole::Dim));
  }
}

void draw_cpu_numeric(Frame& frame, const PanelContent& area, const CpuSample& cpu, bool ascii) {
  const int n = static_cast<int>(cpu.cores.size());
  if (n <= 0) return;
  const int cells_w = 13;
  const int columns = std::max(1, area.w / cells_w);
  for (int i = 0; i < n && i / columns < area.h; ++i) {
    const auto& core = cpu.cores[static_cast<std::size_t>(i)];
    const int x = area.x + (i % columns) * cells_w;
    const int y = area.y + i / columns;
    const double pct = core.percent.value_or(0.0);
    Pen pen(frame, x, y, cells_w - 1, ascii);
    pen.add(pad_core(core.index, n), make_style(ColorRole::Dim));
    pen.add(std::format(" {:>3.0f}%", pct), make_style(cpu_color(pct)));
  }
}

void render_cpu(Frame& frame, const Box& box, const Snapshot& snapshot, const CockpitState& state,
                bool ascii, const Snapshot* baseline) {
  const bool focused = state.focus == PanelId::Cpu;
  std::string meta;
  if (snapshot.cpu.available()) {
    const auto& cpu = *snapshot.cpu;
    if (!cpu.model.empty()) meta = short_cpu_model(cpu.model);
    if (cpu.physical_cores.has_value()) {
      meta += (meta.empty() ? "" : " \u00b7 ");
      meta += std::format("{:d}C/{:d}T", *cpu.physical_cores, cpu.logical_cores);
    } else if (cpu.logical_cores > 0) {
      meta += (meta.empty() ? "" : " \u00b7 ");
      meta += std::format("{:d}T", cpu.logical_cores);
    }
    if (cpu.numa_nodes.has_value() && *cpu.numa_nodes > 1) {
      meta += std::format(" \u00b7 {}N", *cpu.numa_nodes);
    }
  }
  const PanelContent area = draw_panel(frame, box, "CPU", meta, focused, ascii);
  if (!snapshot.cpu.available()) {
    put(frame, area.x, area.y, area.w,
        std::format("CPU {} ({})", to_string(snapshot.cpu.why()), snapshot.cpu.source().path),
        make_style(ColorRole::Dim), ascii);
    return;
  }
  const auto& cpu = *snapshot.cpu;
  if (area.h <= 0) return;

  // Row 0: total, split, sparkline.
  Pen row(frame, area.x, area.y, area.w, ascii);
  row.add(std::format("{:.1f}%", cpu.total_percent.value_or(0.0)),
          make_style(ColorRole::Bright, ColorRole::Panel, true));
  row.add("  usr ", make_style(ColorRole::Dim));
  row.add(fmt_percent(cpu.usr_percent, ascii), make_style(ColorRole::Default));
  row.add(" sys ", make_style(ColorRole::Dim));
  row.add(fmt_percent(cpu.sys_percent, ascii), make_style(ColorRole::Default));
  row.add(" iow ", make_style(ColorRole::Dim));
  row.add(fmt_percent(cpu.iow_percent, ascii), make_style(ColorRole::Default));
  if (baseline != nullptr && baseline->cpu.available() &&
      cpu.total_percent.has_value() && baseline->cpu->total_percent.has_value()) {
    const double delta = *cpu.total_percent - *baseline->cpu->total_percent;
    row.add("  d ", make_style(ColorRole::Dim));
    row.add(std::format("{:+.1f}%", delta),
            make_style(delta > 0.0 ? ColorRole::Warn : delta < 0.0 ? ColorRole::Good
                                                                  : ColorRole::Dim));
  }

  if (!state.cpu_history.empty() && area.h >= 2) {
    const int spark_w = std::min(24, std::max(8, area.w / 3));
    const int spark_x = area.x + area.w - spark_w;
    if (spark_x > row.col + 2) {
      std::vector<double> normalized(state.cpu_history.begin(), state.cpu_history.end());
      double low = 1.0;
      double high = 0.0;
      for (const double value : normalized) {
        low = std::min(low, value);
        high = std::max(high, value);
      }
      frame.sparkline(spark_x, area.y, spark_w, normalized, make_style(ColorRole::Accent), ascii);
      put_right(frame, area.x, area.y, area.w,
                std::format("({:.0f}-{:.0f}%)", low * 100.0, high * 100.0),
                make_style(ColorRole::Dim), ascii);
    }
  }

  const int body_rows = area.h - 1;
  if (body_rows <= 0) return;
  const int n = static_cast<int>(cpu.cores.size());
  if (n > 16) {
    if (state.cpu_view == CpuView::Table) {
      draw_cpu_table(frame, PanelContent{area.x, area.y + 1, area.w, body_rows}, cpu, ascii);
    } else if (state.cpu_view == CpuView::Grid) {
      draw_cpu_numeric(frame, PanelContent{area.x, area.y + 1, area.w, body_rows}, cpu, ascii);
    } else if (body_rows >= 4) {
      draw_heatmap(frame, PanelContent{area.x, area.y + 1, area.w, body_rows - 1}, cpu, state,
                   body_rows - 1, ascii);
      // Telemetry strip for the selected core.
      const int position = core_position(cpu, state.selected_core);
      if (position >= 0) {
        const auto& core = cpu.cores[static_cast<std::size_t>(position)];
        const std::string line = std::format(
            "> Core {} (N{}): {:.0f}% (usr {} sys {} iow {}) \u00b7 {} \u00b7 {} \u00b7 last {}",
            core.index, core.numa_node.value_or(0),
            core.percent.value_or(0.0), fmt_percent(core.usr_percent, ascii),
            fmt_percent(core.sys_percent, ascii), fmt_percent(core.iow_percent, ascii),
            fmt_ghz(core.mhz, ascii), fmt_temp(core.temp_celsius, ascii),
            core_last_text(core, ascii));
        put(frame, area.x, area.y + area.h - 1, area.w, line, make_style(ColorRole::Dim), ascii);
      }
    } else {
      const auto busiest = std::max_element(cpu.cores.begin(), cpu.cores.end(),
                                            [](const CoreSample& a, const CoreSample& b) {
                                              return a.percent.value_or(0.0) <
                                                     b.percent.value_or(0.0);
                                            });
      int pinned = 0;
      for (const auto& core : cpu.cores) {
        if (core.percent.value_or(0.0) >= 90.0) ++pinned;
      }
      const std::string summary = std::format(
          "{} cores {} pinned >=90% \u00b7 busiest {} {:.0f}% \u00b7 [/] view",
          cpu.logical_cores, pinned,
          busiest != cpu.cores.end() ? pad_core(busiest->index, n) : std::string("?"),
          busiest != cpu.cores.end() ? busiest->percent.value_or(0.0) : 0.0);
      put(frame, area.x, area.y + 1, area.w, summary, make_style(ColorRole::Dim), ascii);
    }
  } else {
    const int used = draw_core_grid(frame, PanelContent{area.x, area.y + 1, area.w, body_rows},
                                    cpu, state.selected_core, ascii);
    const int position = core_position(cpu, state.selected_core);
    if (position >= 0 && used + 1 < body_rows) {
      const auto& core = cpu.cores[static_cast<std::size_t>(position)];
      const std::string line = std::format(
          "> Core {} (N{}): {:.0f}% (usr {} sys {} iow {}) \u00b7 {} \u00b7 {} \u00b7 last {}",
          core.index, core.numa_node.value_or(0), core.percent.value_or(0.0),
          fmt_percent(core.usr_percent, ascii), fmt_percent(core.sys_percent, ascii),
          fmt_percent(core.iow_percent, ascii), fmt_ghz(core.mhz, ascii),
          fmt_temp(core.temp_celsius, ascii), core_last_text(core, ascii));
      put(frame, area.x, area.y + used + 1, area.w, line, make_style(ColorRole::Dim), ascii);
    }
  }
}

void render_gpu(Frame& frame, const Box& box, const Snapshot& snapshot, const CockpitState& state,
                bool ascii) {
  const bool focused = state.focus == PanelId::Gpu;
  const int count = snapshot.gpus.available() ? static_cast<int>(snapshot.gpus->size()) : 0;
  const PanelContent area =
      draw_panel(frame, box, "GPU", count > 0 ? std::format("{} adapter{}", count,
                                                            count == 1 ? "" : "s")
                                              : "not detected",
                 focused, ascii);
  if (!snapshot.gpus.available()) {
    put(frame, area.x, area.y, area.w,
        std::format("GPU {} ({})", to_string(snapshot.gpus.why()), snapshot.gpus.source().path),
        make_style(ColorRole::Dim), ascii);
    return;
  }
  int y = area.y;
  for (const auto& gpu : *snapshot.gpus) {
    if (y + 1 >= area.y + area.h) break;
    const std::string name = gpu.model_known && !gpu.model.empty()
                                 ? gpu.model
                                 : (gpu.vendor.empty() ? gpu.device_id : gpu.vendor);
    Pen head(frame, area.x, y++, area.w, ascii);
    head.add(name, make_style(ColorRole::Default));
    std::string right;
    if (gpu.temp_celsius.has_value()) {
      right += fmt_temp(gpu.temp_celsius, ascii);
      if (gpu.power_watts.has_value()) right += std::format(" \u00b7 {:.0f}W", *gpu.power_watts);
    }
    if (!right.empty()) {
      head.right(right, make_style(gpu.temp_celsius.value_or(0.0) > 80.0 ? ColorRole::Critical
                                                                       : ColorRole::Default));
    }
    Pen util(frame, area.x, y++, area.w, ascii);
    util.add("UTIL ", make_style(ColorRole::Dim));
    const int bar_w = std::max(6, area.w / 3);
    draw_bar(frame, util.col, util.y, bar_w, gpu.util_percent.value_or(0.0) / 100.0,
             gpu.util_percent.value_or(0.0) > 85.0 ? ColorRole::Warn : ColorRole::Bar, ascii);
    util.col += bar_w + 1;
    util.add(fmt_percent(gpu.util_percent, ascii), make_style(ColorRole::Default));
    util.add("  VRAM ", make_style(ColorRole::Dim));
    if (gpu.vram_used_mb.has_value() && gpu.vram_total_mb.has_value() &&
        *gpu.vram_total_mb > 0.0) {
      util.add(std::format("{:.1f}/{:.1f}G", *gpu.vram_used_mb / 1024.0,
                           *gpu.vram_total_mb / 1024.0),
               make_style(ColorRole::Default));
      util.add(std::format(" ({:.0f}%)", *gpu.vram_used_mb / *gpu.vram_total_mb * 100.0),
               make_style(ColorRole::Dim));
    } else {
      util.add(std::string(dash(ascii)), make_style(ColorRole::Dim));
    }
  }
}

void render_memory(Frame& frame, const Box& box, const Snapshot& snapshot,
                   const CockpitState& state, bool ascii, const Snapshot* baseline) {
  const bool focused = state.focus == PanelId::Memory;
  std::string mem_meta;
  if (snapshot.mem.available()) {
    mem_meta = std::format("{:.0f}% used", snapshot.mem->used_percent);
    if (baseline != nullptr && baseline->mem.available()) {
      const double delta = static_cast<double>(snapshot.mem->used.v) -
                           static_cast<double>(baseline->mem->used.v);
      mem_meta += std::format(" \u00b7 d {:+.1f}G", delta / (1024.0 * 1024.0 * 1024.0));
    }
  }
  const PanelContent area = draw_panel(frame, box, "MEMORY", mem_meta, focused, ascii);
  if (!snapshot.mem.available()) {
    put(frame, area.x, area.y, area.w,
        std::format("memory {} ({})", to_string(snapshot.mem.why()),
                    snapshot.mem.source().path),
        make_style(ColorRole::Dim), ascii);
    return;
  }
  const auto& mem = *snapshot.mem;
  if (area.h <= 0) return;
  const double total = static_cast<double>(mem.total.v);
  const double used = static_cast<double>(mem.used.v);
  const double cache = static_cast<double>(mem.cached.v);
  const double used_frac = total > 0.0 ? used / total : 0.0;
  const double cache_frac = total > 0.0 ? std::min(used_frac, cache / total) : 0.0;
  const int bar_w = std::max(10, area.w - 26);
  {
    Pen row(frame, area.x, area.y, area.w, ascii);
    row.add("RAM ", make_style(ColorRole::Dim));
    draw_split_bar(frame, row.col, row.y, bar_w, used_frac, cache_frac, ascii);
    row.col += bar_w + 1;
    row.add(std::format("{:.1f}/{:.1f}G", used / (1024.0 * 1024.0 * 1024.0),
                        total / (1024.0 * 1024.0 * 1024.0)),
            make_style(ColorRole::Default));
  }
  if (area.h >= 2) {
    Pen row(frame, area.x, area.y + 1, area.w, ascii);
    row.add("SWAP", make_style(ColorRole::Dim));
    row.add(" ", make_style(ColorRole::Default));
    if (mem.swap_total.v > 0) {
      const double swap_frac =
          static_cast<double>(mem.swap_used.v) / static_cast<double>(mem.swap_total.v);
      draw_bar(frame, row.col, row.y, bar_w, swap_frac, severity_role(swap_frac * 100.0), ascii);
      row.col += bar_w + 1;
      row.add(std::format("{:.1f}/{:.1f}G", static_cast<double>(mem.swap_used.v) /
                                                (1024.0 * 1024.0 * 1024.0),
                          static_cast<double>(mem.swap_total.v) / (1024.0 * 1024.0 * 1024.0)),
              make_style(ColorRole::Default));
    } else {
      row.add("disabled", make_style(ColorRole::Dim));
    }
  }
  if (area.h >= 3) {
    Pen row(frame, area.x, area.y + 2, area.w, ascii);
    row.add(std::format("Avail {:.1f}G", static_cast<double>(mem.available.v) /
                                             (1024.0 * 1024.0 * 1024.0)),
            make_style(ColorRole::Dim));
    row.add(std::format("  Cache {:.1f}G", cache / (1024.0 * 1024.0 * 1024.0)),
            make_style(ColorRole::Dim));
    row.add("  SwIn ", make_style(ColorRole::Dim));
    const bool hot_swap = mem.swap_in_bps.value_or(0.0) > 10.0 * 1024.0 * 1024.0;
    row.add(fmt_rate(mem.swap_in_bps, ascii),
            make_style(hot_swap ? ColorRole::Critical : ColorRole::Dim));
  }
}

std::string mounts_text(const DiskSample& disk) {
  if (disk.mounts.empty()) return disk.mount_point;
  std::string out = disk.mounts.front();
  for (std::size_t i = 1; i < disk.mounts.size() && i < 3; ++i) {
    out += ", " + disk.mounts[i];
  }
  if (disk.mounts.size() > 3) out += ", ...";
  return out;
}

void render_disk(Frame& frame, const Box& box, const Snapshot& snapshot,
                 const CockpitState& state, bool ascii) {
  const bool focused = state.focus == PanelId::Disk;
  std::vector<const DiskSample*> visible;
  int hidden = 0;
  std::string disk_query = state.filter;
  std::transform(disk_query.begin(), disk_query.end(), disk_query.begin(),
                 [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  const auto disk_matches = [&disk_query](const DiskSample& disk) {
    if (disk_query.empty()) return true;
    std::string haystack = disk.mount_point + " " + disk.device + " " + disk.fstype;
    for (const auto& mount : disk.mounts) haystack += " " + mount;
    std::transform(haystack.begin(), haystack.end(), haystack.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return haystack.find(disk_query) != std::string::npos;
  };
  if (snapshot.disks.available()) {
    for (const auto& disk : *snapshot.disks) {
      if (!state.show_hidden && disk.hidden_default) {
        ++hidden;
        continue;
      }
      if (!disk_matches(disk)) continue;
      visible.push_back(&disk);
    }
  }
  std::string meta = hidden > 0 ? std::format("+{} hidden (:all)", hidden) : "all mounts";
  const PanelContent area = draw_panel(frame, box, "STORAGE", meta, focused, ascii);
  if (!snapshot.disks.available()) {
    put(frame, area.x, area.y, area.w,
        std::format("storage {} ({})", to_string(snapshot.disks.why()),
                    snapshot.disks.source().path),
        make_style(ColorRole::Dim), ascii);
    return;
  }
  if (visible.empty()) {
    const std::string message =
        !state.filter.empty()
            ? std::format("no mounts match \"{}\"", state.filter)
            : hidden > 0 ? std::format("{} mounts hidden; :all shows them", hidden)
                         : "no filesystems";
    put(frame, area.x, area.y, area.w, message, make_style(ColorRole::Dim), ascii);
    return;
  }
  int y = area.y;
  const bool two_lines = area.h >= static_cast<int>(visible.size()) * 2;
  const bool overflow =
      visible.size() > static_cast<std::size_t>(std::max(1, area.h / (two_lines ? 2 : 1)));
  const int bottom = area.y + area.h - (overflow ? 1 : 0);
  std::size_t drawn = 0;
  for (const auto* disk : visible) {
    if (y >= bottom) break;
    ++drawn;
    const int bar_w = std::max(8, area.w / 3);
    {
      Pen row(frame, area.x, y++, area.w, ascii);
      row.add(std::format("{:<12}", clip_text(mounts_text(*disk), 12, ascii)),
              make_style(ColorRole::Default));
      draw_bar(frame, row.col, row.y, bar_w, disk->use_percent / 100.0,
               severity_role(disk->use_percent), ascii);
      row.col += bar_w + 1;
      row.add(std::format("{:.0f}%", disk->use_percent), make_style(ColorRole::Default));
      if (!two_lines && y - 1 < bottom) {
        row.add("  ", make_style(ColorRole::Dim));
        row.add(fmt_rate(disk->read_bps, ascii), make_style(ColorRole::Dim));
        row.add(" ", make_style(ColorRole::Dim));
        row.add(fmt_rate(disk->write_bps, ascii), make_style(ColorRole::Dim));
      }
    }
    if (two_lines && y < bottom) {
      Pen row(frame, area.x, y++, area.w, ascii);
      row.add(std::format("{} \u00b7 {}", clip_text(disk->device, 18, ascii),
                          clip_text(disk->fstype, 12, ascii)),
              make_style(ColorRole::Dim));
      row.add("  R:", make_style(ColorRole::Dim));
      row.add(fmt_rate(disk->read_bps, ascii), make_style(ColorRole::Dim));
      row.add(" W:", make_style(ColorRole::Dim));
      row.add(fmt_rate(disk->write_bps, ascii), make_style(ColorRole::Dim));
      if (disk->latency_ms.has_value()) {
        row.add(std::format("  {:.1f}ms", *disk->latency_ms),
                make_style(*disk->latency_ms > 15.0 ? ColorRole::Critical : ColorRole::Dim));
      }
    }
  }
  if (overflow && drawn < visible.size()) {
    put(frame, area.x, area.y + area.h - 1, area.w,
        std::format("+{} more (all: : hidden)", visible.size() - drawn),
        make_style(ColorRole::Dim), ascii);
  }
}

void render_network(Frame& frame, const Box& box, const Snapshot& snapshot,
                    const CockpitState& state, bool ascii) {
  const bool focused = state.focus == PanelId::Network;
  std::vector<const NetSample*> visible;
  int hidden = 0;
  std::string net_query = state.filter;
  std::transform(net_query.begin(), net_query.end(), net_query.begin(),
                 [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  const auto net_matches = [&net_query](const NetSample& iface) {
    if (net_query.empty()) return true;
    std::string haystack = iface.name + " " + iface.ipv4 + " " + iface.state;
    std::transform(haystack.begin(), haystack.end(), haystack.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return haystack.find(net_query) != std::string::npos;
  };
  if (snapshot.net.available()) {
    for (const auto& iface : *snapshot.net) {
      const bool quiet = iface.name == "lo" || iface.is_virtual || iface.state == "down";
      if (!state.show_hidden && quiet) {
        ++hidden;
        continue;
      }
      if (!net_matches(iface)) continue;
      visible.push_back(&iface);
    }
  }
  const PanelContent area =
      draw_panel(frame, box, "NETWORK",
                 hidden > 0 ? std::format("+{} hidden (:all)", hidden) : "all ifaces", focused,
                 ascii);
  if (!snapshot.net.available()) {
    put(frame, area.x, area.y, area.w,
        std::format("network {} ({})", to_string(snapshot.net.why()),
                    snapshot.net.source().path),
        make_style(ColorRole::Dim), ascii);
    return;
  }
  if (visible.empty()) {
    const std::string message =
        !state.filter.empty()
            ? std::format("no interfaces match \"{}\"", state.filter)
            : hidden > 0 ? std::format("{} interfaces hidden; :all shows them", hidden)
                         : "no interfaces";
    put(frame, area.x, area.y, area.w, message, make_style(ColorRole::Dim), ascii);
    return;
  }
  int y = area.y;
  for (const auto* iface : visible) {
    if (y >= area.y + area.h) break;
    Pen row(frame, area.x, y++, area.w, ascii);
    const bool up = iface->state == "up";
    row.add(std::string(bullet(ascii)) + " ",
            make_style(up ? ColorRole::Good : ColorRole::Dim));
    row.add(clip_text(iface->name, 14, ascii), make_style(ColorRole::Default));
    row.add(up ? " up " : " down ", make_style(up ? ColorRole::Good : ColorRole::Warn));
    row.add(iface->ipv4.empty() ? std::string(dash(ascii)) : iface->ipv4,
            make_style(ColorRole::Dim));
    row.right(std::format("{} {} {} {}", arrow_down(ascii), fmt_rate(iface->rx_bps, ascii),
                          arrow_up(ascii), fmt_rate(iface->tx_bps, ascii)),
              make_style(ColorRole::Default));
  }
}

void render_thermals(Frame& frame, const Box& box, const Snapshot& snapshot,
                     const CockpitState& state, bool ascii) {
  const bool focused = state.focus == PanelId::Thermals;
  const PanelContent area =
      draw_panel(frame, box, "THERMALS & POWER", "rolled up \u00b7 [3] all", focused, ascii);
  if (!snapshot.sensors.available()) {
    put(frame, area.x, area.y, area.w,
        std::format("sensors {} ({})", to_string(snapshot.sensors.why()),
                    snapshot.sensors.source().path),
        make_style(ColorRole::Dim), ascii);
    return;
  }
  struct Rollup {
    std::string category;
    std::string label;
    double celsius{0.0};
    bool hot{false};
    bool warn{false};
  };
  std::vector<Rollup> rollups;
  for (const auto& temp : snapshot.sensors->temps) {
    if (temp.category.empty() || temp.category == "Other") continue;
    auto found = std::find_if(rollups.begin(), rollups.end(), [&](const Rollup& r) {
      return r.category == temp.category;
    });
    if (found == rollups.end()) {
      rollups.push_back(Rollup{temp.category, temp.label, temp.celsius, temp.hot, temp.warn});
    } else if (temp.celsius > found->celsius) {
      found->label = temp.label;
      found->celsius = temp.celsius;
      found->hot = found->hot || temp.hot;
      found->warn = found->warn || temp.warn;
    }
  }
  std::sort(rollups.begin(), rollups.end(), [](const Rollup& a, const Rollup& b) {
    if (a.hot != b.hot) return a.hot;
    if (a.warn != b.warn) return a.warn;
    return a.category < b.category;
  });
  const int battery_rows = snapshot.sensors->battery.has_value() ? 1 : 0;
  int y = area.y;
  for (const auto& roll : rollups) {
    if (y >= area.y + area.h - battery_rows) break;
    Pen row(frame, area.x, y++, area.w, ascii);
    if (roll.hot) row.add("[!] ", make_style(ColorRole::Critical, ColorRole::Panel, true));
    row.add(roll.category + " ", make_style(ColorRole::Dim));
    row.add(clip_text(roll.label, std::max(4, area.w - 22), ascii),
            make_style(ColorRole::Default));
    row.right(fmt_temp(roll.celsius, ascii),
              make_style(roll.hot ? ColorRole::Critical
                                   : roll.warn ? ColorRole::Warn : ColorRole::Default,
                         ColorRole::Panel, roll.hot));
  }
  if (snapshot.sensors->battery.has_value() && area.h >= 1) {
    const auto& battery = *snapshot.sensors->battery;
    Pen row(frame, area.x, area.y + area.h - 1, area.w, ascii);
    row.add("Battery ", make_style(ColorRole::Dim));
    row.add(battery.percent.has_value() ? std::format("{}%", *battery.percent)
                                        : std::string(dash(ascii)),
            make_style(ColorRole::Default));
    row.right(std::format("{}{}", battery.power_watts.has_value()
                                     ? std::format("{:.1f}W \u00b7 ", *battery.power_watts)
                                     : std::string(),
                          battery.state.empty() ? std::string(dash(ascii)) : battery.state),
              make_style(ColorRole::Dim));
  }
}

void render_processes(Frame& frame, const Box& box, const Snapshot& snapshot,
                      const CockpitState& state, bool ascii, bool ports_panel,
                      const Snapshot* baseline) {
  const bool focused = state.focus == (ports_panel ? PanelId::Ports : PanelId::Processes);
  const std::vector<ProcRow> rows =
      ports_panel ? build_port_rows(snapshot, state) : build_process_rows(snapshot, state);

  std::string meta;
  if (ports_panel) {
    const int capacity = std::max(0, box.h - 3);
    meta = std::format("{} listening", rows.size());
    if (rows.size() > static_cast<std::size_t>(capacity)) {
      meta += std::format(" \u00b7 +{} more", rows.size() - static_cast<std::size_t>(capacity));
    }
  } else {
    static constexpr std::string_view kLensNames[] = {"Apps", "Containers", "Ports", "Tree"};
    meta = std::format("{} shown \u00b7 lens {}", rows.size(),
                       kLensNames[static_cast<std::size_t>(state.lens)]);
    if (!state.filter.empty()) meta += std::format(" \u00b7 filter \"{}\"", state.filter);
    if (state.order_locked) meta += " \u00b7 ORDER LOCKED";
  }
  const PanelContent area =
      draw_panel(frame, box, ports_panel ? "LISTENING PORTS" : "WORKLOADS", meta, focused, ascii);
  if (!snapshot.processes.available()) {
    put(frame, area.x, area.y, area.w,
        std::format("processes {} ({})", to_string(snapshot.processes.why()),
                    snapshot.processes.source().path),
        make_style(ColorRole::Dim), ascii);
    return;
  }
  if (area.h <= 0) return;

  if (ports_panel) {
    Pen header(frame, area.x, area.y, area.w, ascii);
    header.add("PORT    PROCESS              PID     SCOPE", make_style(ColorRole::Dim));
    if (rows.empty()) {
      put(frame, area.x, area.y + 1, area.w,
          "no listening sockets owned by visible processes (permission-gated)",
          make_style(ColorRole::Dim), ascii);
      return;
    }
    for (int i = 0; i < area.h - 1 && i < static_cast<int>(rows.size()); ++i) {
      const auto& row = rows[static_cast<std::size_t>(i)];
      Pen line(frame, area.x, area.y + 1 + i, area.w, ascii);
      line.add(std::format("{:<7}", row.port), make_style(ColorRole::Accent));
      line.add(" ", make_style(ColorRole::Default));
      line.add(std::format("{:<20}", clip_text(row.name, 20, ascii)),
               make_style(ColorRole::Default));
      line.add(std::format(" {:<7}", row.pid.v), make_style(ColorRole::Dim));
      line.add(" " + (row.container.empty() ? "host" : row.container),
               make_style(ColorRole::Dim));
    }
    return;
  }

  // Workloads table. Width selects the column set, mirroring the prototype's
  // breakpoint shedding: FDs goes first, then disk I/O. Header and rows share
  // one width contract so a value can never shift its column.
  const ProcColumnLayout columns =
      proc_columns(area.w, baseline != nullptr && baseline->processes.available());
  const bool show_delta = columns.show_delta;
  const bool show_io = columns.show_io;
  const bool show_fds = columns.show_fds;
  const int name_width = columns.name_width;
  const auto sort_label = [&](std::string_view label, SortColumn column) {
    if (state.sort != column || state.order_locked || column == SortColumn::State) {
      return std::string(label);
    }
    return std::string(label) + (state.sort_descending ? "\u25bc" : "\u25b2");
  };
  const auto header_line = [&] {
    std::string out = std::format("{:>7}  {}", sort_label("PID", SortColumn::Pid),
                                  pad_field(sort_label("PROCESS / APP", SortColumn::Name),
                                            name_width, ascii));
    out += std::format("  {:>2} {:>7} {:>7}", sort_label("ST", SortColumn::State),
                       sort_label("CPU%", SortColumn::Cpu),
                       sort_label("MEM", SortColumn::Memory));
    if (show_delta) out += std::format(" {:>8}", "DELTA");
    if (show_io) out += std::format(" {:>10}", sort_label("DISK I/O", SortColumn::Io));
    if (show_fds) out += std::format(" {:>11}", sort_label("FDs", SortColumn::Fds));
    put(frame, area.x, area.y, area.w, out, make_style(ColorRole::Dim), ascii);
  };
  header_line();

  if (rows.empty()) {
    const std::string message =
        state.filter.empty()
            ? "no processes match the current lens"
            : std::format("no workloads match \"{}\" (Esc clears)", state.filter);
    put(frame, area.x, area.y + 1, area.w, message, make_style(ColorRole::Dim), ascii);
    return;
  }

  const ProcViewport viewport = process_viewport(rows, state.selected_pid, area.h);
  const int list_rows = viewport.rows;
  const int selected_index = viewport.selected;
  const int first = viewport.first;
  for (int i = 0; i < list_rows && first + i < static_cast<int>(rows.size()); ++i) {
    const int index = first + i;
    const auto& row = rows[static_cast<std::size_t>(index)];
    const bool selected = index == selected_index;
    const Style base = make_style(selected ? ColorRole::Default : ColorRole::Default,
                                  selected ? ColorRole::Selected : ColorRole::Panel,
                                  selected);
    Pen line(frame, area.x, area.y + 1 + i, area.w, ascii);
    if (selected) {
      frame.fill_rect(area.x, line.y, area.w, 1, base);
    }
    const ColorRole row_bg = selected ? ColorRole::Selected : ColorRole::Panel;
    std::string name_prefix;
    if (selected) name_prefix = ascii ? "> " : "\u25b8 ";
    if (state.lens == Lens::Tree) {
      name_prefix.append(static_cast<std::size_t>(row.depth) * 2, ' ');
    }
    std::string base_name = name_prefix + row.name;
    if (row.count > 1) base_name += std::format(" ({})", row.count);
    line.add(std::format("{:>7}  ", row.pid.v),
             make_style(selected ? ColorRole::Bright : ColorRole::Dim, row_bg));
    const int port_width = row.port.empty() ? 0 : display_width(row.port) + 1;
    if (port_width > 0 && display_width(base_name) + port_width <= name_width) {
      line.add(clip_text(base_name, name_width - port_width, ascii),
               make_style(row.state == 'D' ? ColorRole::Critical : ColorRole::Default, row_bg,
                          selected));
      line.add(" ", make_style(ColorRole::Default, row_bg));
      line.add(row.port, make_style(ColorRole::Accent, row_bg, selected));
      const int used = display_width(base_name) + port_width;
      if (used < name_width) {
        line.add(std::string(static_cast<std::size_t>(name_width - used), ' '),
                 make_style(ColorRole::Default, row_bg));
      }
    } else {
      line.add(pad_field(base_name, name_width, ascii),
               make_style(row.state == 'D' ? ColorRole::Critical : ColorRole::Default, row_bg,
                          selected));
    }
    line.add(std::format("  {:>2}", cpu_state_text(row.state, ascii)),
             make_style(state_color(row.state), row_bg));
    std::string cpu_field = fmt_percent(row.cpu, ascii);
    if (const int width = display_width(cpu_field); width < 7) {
      cpu_field.insert(0, static_cast<std::size_t>(7 - width), ' ');
    }
    line.add(" " + cpu_field,
             make_style(cpu_color(row.cpu.value_or(0.0)), row_bg));
    line.add(std::format(" {:>7}", fmt_compact_bytes(row.mem.v)),
             make_style(ColorRole::Default, row_bg));
    if (show_delta) {
      std::optional<long long> delta;
      if (baseline != nullptr && baseline->processes.available()) {
        long long base_rss = -1;
        if (state.lens == Lens::Apps) {
          long long sum = 0;
          bool found = false;
          for (const auto& process : (*baseline->processes)->all) {
            if (process.name != row.name) continue;
            sum += static_cast<long long>(process.rss.v);
            found = true;
          }
          if (found) base_rss = sum;
        } else {
          for (const auto& process : (*baseline->processes)->all) {
            if (process.pid.v != row.pid.v) continue;
            base_rss = static_cast<long long>(process.rss.v);
            break;
          }
        }
        if (base_rss >= 0) {
          delta = static_cast<long long>(row.mem.v) - base_rss;
        }
      }
      if (!delta.has_value()) {
        line.add(std::format(" {:>8}", std::string(dot(ascii))),
                 make_style(selected ? ColorRole::Default : ColorRole::Dim, row_bg));
      } else {
        const long long magnitude = *delta < 0 ? -*delta : *delta;
        const std::string text = std::format("{}{}{}", *delta > 0 ? "+" : *delta < 0 ? "-" : " ",
                                             magnitude == 0 ? "" : "",
                                             fmt_compact_bytes(static_cast<std::uint64_t>(magnitude)));
        line.add(std::format(" {:>8}", text),
                 make_style(*delta > 0 ? ColorRole::Warn
                                       : *delta < 0 ? ColorRole::Good : ColorRole::Dim,
                            row_bg));
      }
    }
    if (show_io) {
      line.add(std::format(" {:>10}", fmt_rate(row.io_bps, ascii)),
               make_style(selected ? ColorRole::Default : ColorRole::Dim, row_bg));
    }
    if (show_fds) {
      const bool tight = row.fd_limit.has_value() && row.fds.has_value() &&
                         *row.fd_limit > 0 && *row.fds * 4 > *row.fd_limit * 3;
      line.add(std::format(" {:>11}", fmt_fd_ratio(row.fds, row.fd_limit, ascii)),
               make_style(tight ? ColorRole::Warn : selected ? ColorRole::Default
                                                             : ColorRole::Dim,
                          row_bg));
    }
  }
}

void render_topology(Frame& frame, const Box& box, const Snapshot& snapshot, bool ascii) {
  const PanelContent area = draw_panel(frame, box, "TOPOLOGY & POWER", "headless", false, ascii);
  put(frame, area.x, area.y, area.w, "No discrete GPU detected", make_style(ColorRole::Bright),
      ascii);
  put(frame, area.x, area.y + 1, area.w,
      "GPU telemetry is absent; the CPU topology uses the full workspace.", make_style(ColorRole::Dim),
      ascii);
  int y = area.y + 3;
  if (snapshot.cpu.available()) {
    const auto& cpu = *snapshot.cpu;
    const auto line = [&](std::string_view key, std::string value) {
      if (y >= area.y + area.h) return;
      Pen row(frame, area.x, y++, area.w, ascii);
      row.add(std::format("{:<12}", key), make_style(ColorRole::Dim));
      row.add(value, make_style(ColorRole::Default));
    };
    line("NUMA nodes", cpu.numa_nodes.has_value() ? std::to_string(*cpu.numa_nodes)
                                                   : std::string(dash(ascii)));
    line("Threads", std::to_string(cpu.logical_cores));
    line("Physical", cpu.physical_cores.has_value() ? std::to_string(*cpu.physical_cores)
                                                     : std::string(dash(ascii)));
    if (cpu.load1.has_value()) {
      line("Load 1m", std::format("{:.2f}", *cpu.load1));
    }
  }
  if (snapshot.system.available() && snapshot.system->uptime_seconds.has_value() && y < area.y + area.h) {
    Pen row(frame, area.x, y++, area.w, ascii);
    row.add(std::format("{:<12}", "Uptime"), make_style(ColorRole::Dim));
    row.add(fmt_uptime(*snapshot.system->uptime_seconds), make_style(ColorRole::Default));
  }
}

void render_sensor_matrix(Frame& frame, const Box& box, const Snapshot& snapshot,
                          const CockpitState& state, bool ascii) {
  const std::string_view meta = box.w >= 70 ? "/ filter (nvme, fan, hot)" : "hwmon";
  const PanelContent area =
      draw_panel(frame, box, "FULL SENSOR MATRIX", meta, state.focus == PanelId::Thermals, ascii);
  if (!snapshot.sensors.available()) {
    put(frame, area.x, area.y, area.w,
        std::format("sensors {} ({})", to_string(snapshot.sensors.why()),
                    snapshot.sensors.source().path),
        make_style(ColorRole::Dim), ascii);
    return;
  }
  struct SensorRow {
    std::string group;
    std::string name;
    std::string current;
    std::string max;
    std::string crit;
    bool hot{false};
    bool warn{false};
  };
  std::vector<SensorRow> rows;
  std::string query = state.filter;
  std::transform(query.begin(), query.end(), query.begin(),
                 [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  for (const auto& temp : snapshot.sensors->temps) {
    std::string haystack = temp.category + " " + temp.label;
    std::transform(haystack.begin(), haystack.end(), haystack.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    if (!query.empty() && haystack.find(query) == std::string::npos &&
        !(query == "hot" && temp.hot)) {
      continue;
    }
    rows.push_back(SensorRow{temp.category, temp.label, fmt_temp(temp.celsius, ascii),
                             fmt_temp(temp.max_celsius, ascii), fmt_temp(temp.crit_celsius, ascii),
                             temp.hot, temp.warn});
  }
  for (const auto& fan : snapshot.sensors->fans) {
    if (fan.rpm == 0) continue;
    std::string haystack = fan.category + " " + fan.label;
    std::transform(haystack.begin(), haystack.end(), haystack.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    if (!query.empty() && haystack.find(query) == std::string::npos) continue;
    rows.push_back(SensorRow{fan.category, fan.label, std::format("{} RPM", fan.rpm),
                             std::string(dash(ascii)), std::string(dash(ascii)), false, false});
  }
  std::sort(rows.begin(), rows.end(), [](const SensorRow& a, const SensorRow& b) {
    if (a.hot != b.hot) return a.hot;
    if (a.warn != b.warn) return a.warn;
    return a.group < b.group;
  });
  if (rows.empty()) {
    put(frame, area.x, area.y, area.w,
        state.filter.empty() ? "no sensors reported by this host"
                             : std::format("no sensors match \"{}\" (Esc clears)", state.filter),
        make_style(ColorRole::Dim), ascii);
    return;
  }
  const bool show_max = area.w >= 72;
  const bool show_crit = area.w >= 64;
  const int group_w = std::clamp(area.w / 8, 6, 10);
  // group + gap + name + gap + current + optional max/crit + "  STATUS"
  const int fixed = group_w + 1 + 8 + 1 + (show_max ? 9 : 0) + (show_crit ? 9 : 0) + 8;
  const int name_w = std::max(8, area.w - fixed);
  std::string heading = std::format("{:<{}} {:<{}} {:>8}", "GROUP", group_w, "SENSOR", name_w,
                                     "CURR");
  if (show_max) heading += std::format(" {:>8}", "MAX");
  if (show_crit) heading += std::format(" {:>8}", "CRIT");
  heading += "  STATUS";
  Pen header(frame, area.x, area.y, area.w, ascii);
  header.add(heading, make_style(ColorRole::Dim));
  for (int i = 0; i < area.h - 1 && i < static_cast<int>(rows.size()); ++i) {
    const auto& row = rows[static_cast<std::size_t>(i)];
    Pen line(frame, area.x, area.y + 1 + i, area.w, ascii);
    line.add(std::format("{:<{}} ", clip_text(row.group, group_w, ascii), group_w),
             make_style(ColorRole::Dim));
    line.add(std::format("{:<{}} ", clip_text(row.name, name_w, ascii), name_w),
             make_style(row.hot ? ColorRole::Bright : ColorRole::Default));
    line.add(std::format("{:>8} ", row.current),
             make_style(row.hot ? ColorRole::Critical : row.warn ? ColorRole::Warn
                                                                  : ColorRole::Default));
    if (show_max) line.add(std::format("{:>8} ", row.max), make_style(ColorRole::Dim));
    if (show_crit) line.add(std::format("{:>8} ", row.crit), make_style(ColorRole::Dim));
    line.add(row.hot ? "ALERT" : row.warn ? "WARN" : "OK",
             make_style(row.hot ? ColorRole::Critical : row.warn ? ColorRole::Warn
                                                                  : ColorRole::Good));
  }
}

// ---------------------------------------------------------------------------
// Overlays
// ---------------------------------------------------------------------------

void draw_overlay_base(Frame& frame, const Box& area) {
  frame.fill_rect(area.x, area.y, area.w, area.h, make_style(ColorRole::Default, ColorRole::Canvas));
}

Box centered_box(const Box& area, int width, int height) {
  const int w = std::min(width, std::max(10, area.w - 2));
  const int h = std::min(height, std::max(5, area.h - 2));
  return Box{area.x + (area.w - w) / 2, area.y + (area.h - h) / 2, w, h};
}

void draw_help(Frame& frame, const Box& area, const CockpitState& state, bool ascii) {
  draw_overlay_base(frame, area);
  const Box box = centered_box(area, 140, 34);
  const PanelContent content =
      draw_panel(frame, box, "UNIFIED KEYMAP", "j/k scroll", true, ascii);
  const std::string help = cockpit_help_text();
  // Single column: the key column needs its alignment more than the overlay
  // needs two panes, and a full-width line stops the descriptions from being
  // clipped mid-word at 80 columns.
  int row = content.y;
  int line_no = 0;
  std::size_t pos = 0;
  while (pos <= help.size() && row < content.y + content.h - 1) {
    const auto nl = help.find('\n', pos);
    const auto line = help.substr(pos, nl == std::string::npos ? help.size() - pos : nl - pos);
    if (line_no >= state.overlay_scroll) {
      if (line.empty()) {
        ++row;
      } else {
        const bool heading = line.starts_with("# ");
        put(frame, content.x, row++, content.w, heading ? line.substr(2) : line,
            make_style(heading ? ColorRole::Accent : ColorRole::Default, ColorRole::Panel,
                       heading),
            ascii);
      }
    }
    ++line_no;
    if (nl == std::string::npos) break;
    pos = nl + 1;
  }
  put(frame, content.x, content.y + content.h - 1, content.w,
      "[Esc / ?] close   [j/k] scroll", make_style(ColorRole::Dim), ascii);
}

void draw_palette(Frame& frame, const Box& area, const CockpitState& state, bool ascii) {
  draw_overlay_base(frame, area);
  const Box box = centered_box(area, 68, 18);
  const PanelContent content = draw_panel(frame, box, "COMMAND PALETTE", ": or Ctrl+P", true, ascii);
  Pen query(frame, content.x, content.y, content.w, ascii);
  query.add(": ", make_style(ColorRole::Accent, ColorRole::Panel, true));
  query.add(state.palette_query.empty() ? std::string("type a command")
                                        : state.palette_query,
            make_style(state.palette_query.empty() ? ColorRole::Dim : ColorRole::Bright));
  query.add("_", make_style(ColorRole::Accent));
  const auto commands = palette_commands();
  std::string filter = state.palette_query;
  std::transform(filter.begin(), filter.end(), filter.begin(),
                 [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  std::vector<const PaletteCommand*> matches;
  for (const auto& command : commands) {
    std::string label(command.label);
    std::transform(label.begin(), label.end(), label.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    if (filter.empty() || label.find(filter) != std::string::npos) matches.push_back(&command);
  }
  const int list_rows = std::max(0, content.h - 2);  // query row + hint row
  const int first = std::clamp(
      state.palette_index - list_rows + 1, 0,
      std::max(0, static_cast<int>(matches.size()) - list_rows));
  if (matches.empty()) {
    put(frame, content.x, content.y + 1, content.w, "no commands match this query",
        make_style(ColorRole::Dim), ascii);
  }
  int row = content.y + 1;
  for (int i = first; i < static_cast<int>(matches.size()) && row < content.y + content.h - 1;
       ++i) {
    const bool selected = i == state.palette_index;
    if (selected) frame.fill_rect(content.x, row, content.w, 1,
                                  make_style(ColorRole::Default, ColorRole::Selected));
    Pen line(frame, content.x, row++, content.w, ascii);
    line.add(std::format(" {}", matches[static_cast<std::size_t>(i)]->label),
             make_style(selected ? ColorRole::Bright : ColorRole::Default,
                        selected ? ColorRole::Selected : ColorRole::Panel, selected));
    line.right(std::string(matches[static_cast<std::size_t>(i)]->hint) + " ",
               make_style(selected ? ColorRole::Default : ColorRole::Dim,
                          selected ? ColorRole::Selected : ColorRole::Panel));
  }
  put(frame, content.x, content.y + content.h - 1, content.w,
      "Up/Down select · Enter run · Esc close", make_style(ColorRole::Dim), ascii);
}

void draw_confirm(Frame& frame, const Box& area, const CockpitState& state, bool ascii) {
  draw_overlay_base(frame, area);
  const Box box = centered_box(area, 80, 11);
  const PanelContent content =
      draw_panel(frame, box, "SAFE PROCESS SIGNAL", state.signal_target, true, ascii);
  put(frame, content.x, content.y, content.w,
      "This sends a real signal. Verify the target before acting.",
      make_style(ColorRole::Warn), ascii);
  if (!state.signal_target.empty()) {
    put(frame, content.x, content.y + 1, content.w, state.signal_target,
        make_style(ColorRole::Bright, ColorRole::Panel, true), ascii);
  }
  if (state.signal_critical) {
    put(frame, content.x, content.y + 2, content.w,
        "! Critical system/desktop process: this can end your session.",
        make_style(ColorRole::Critical, ColorRole::Panel, true), ascii);
  }
  // Reserve separate rows so every action and cancel stay visible at 50x10.
  put(frame, content.x, content.y + 3, content.w,
      "[t] SIGTERM   [s] freeze/resume (SIGSTOP/SIGCONT)",
      make_style(ColorRole::Dim), ascii);
  put(frame, content.x, content.y + 4, content.w,
      "[K] SIGKILL (destructive, cannot be caught)",
      make_style(ColorRole::Critical), ascii);
  put(frame, content.x, content.y + content.h - 1, content.w, "[Esc] cancel",
      make_style(ColorRole::Accent), ascii);
}

void draw_explain(Frame& frame, const Box& box, const Snapshot& snapshot, const Diagnosis& diagnosis,
                  const CockpitState& state, bool ascii) {
  const int width = std::min(64, std::max(34, box.w * 42 / 100));
  const Box drawer{box.x + box.w - width, box.y, width, box.h};
  const PanelContent content = draw_panel(frame, drawer, "EXPLAIN", "offline", true, ascii);
  int y = content.y;
  const auto line = [&](std::string_view text, Style style) {
    if (y >= content.y + content.h - 1) return;
    for (const auto& wrapped : wrap_text(text, content.w)) {
      if (y >= content.y + content.h - 1) return;
      put(frame, content.x, y++, content.w, wrapped, style, ascii);
    }
  };
  const ColorRole level = diagnosis.level == HealthLevel::Critical
                              ? ColorRole::Critical
                              : diagnosis.level == HealthLevel::Warning
                                    ? ColorRole::Warn
                                    : diagnosis.level == HealthLevel::Unknown ? ColorRole::Dim
                                                                              : ColorRole::Good;
  line(diagnosis.label, make_style(level, ColorRole::Panel, true));
  line(diagnosis.reason, make_style(ColorRole::Default));
  if (!diagnosis.action.empty()) line("\u2192 " + diagnosis.action, make_style(ColorRole::Accent));
  ++y;
  line("EVIDENCE", make_style(ColorRole::Accent, ColorRole::Panel, true));
  const std::string evidence = cockpit_explain_text(snapshot, ascii);
  std::size_t pos = 0;
  while (pos <= evidence.size() && y < content.y + content.h - 1) {
    const auto nl = evidence.find('\n', pos);
    const auto row = evidence.substr(pos, nl == std::string::npos ? evidence.size() - pos
                                                                  : nl - pos);
    if (y >= content.y + content.h - 1) break;
    put(frame, content.x, y++, content.w, row, make_style(ColorRole::Dim), ascii);
    if (nl == std::string::npos) break;
    pos = nl + 1;
  }
  (void)state;
  put(frame, content.x, content.y + content.h - 1, content.w, "[Esc] close",
      make_style(ColorRole::Dim), ascii);
}

void draw_inspect(Frame& frame, const Box& box, const Snapshot& snapshot,
                  const CockpitState& state, bool ascii) {
  const int width = std::min(64, std::max(34, box.w * 42 / 100));
  const Box drawer{box.x + box.w - width, box.y, width, box.h};
  const PanelContent content = draw_panel(frame, drawer, "INSPECT", "selected process", true, ascii);
  const ProcessSample* selected = nullptr;
  if (snapshot.processes.available()) {
    for (const auto& process : (*snapshot.processes)->all) {
      if (process.pid.v == state.selected_pid.v) {
        selected = &process;
        break;
      }
    }
  }
  if (selected == nullptr) {
    put(frame, content.x, content.y, content.w, "no process selected",
        make_style(ColorRole::Dim), ascii);
    return;
  }
  int y = content.y;
  const auto kv = [&](std::string_view key, std::string value, ColorRole role = ColorRole::Default) {
    if (y >= content.y + content.h - 1) return;
    Pen row(frame, content.x, y++, content.w, ascii);
    row.add(std::format("{:<12} ", key), make_style(ColorRole::Dim));
    row.add(clip_text(value, std::max(4, content.w - 14), ascii), make_style(role));
  };
  kv("Process", std::format("{} (PID {})", selected->name, selected->pid.v));
  kv("User / State", std::format("{} / {}", selected->user.empty() ? "?" : selected->user,
                                  proc_state(*selected)));
  kv("CPU / RAM", std::format("{:.1f}% / {}", selected->cpu_percent.value_or(0.0),
                               fmt_compact_bytes(selected->rss.v)));
  kv("Open FDs", selected->fds.has_value() && selected->fd_limit.has_value()
                     ? fmt_ratio(*selected->fds, *selected->fd_limit, ascii)
                     : std::string(dash(ascii)),
     selected->fds.has_value() && selected->fd_limit.has_value() &&
             *selected->fd_limit > 0 && *selected->fds * 4 > *selected->fd_limit * 3
         ? ColorRole::Warn
         : ColorRole::Default);
  kv("Listening Port", selected->port.empty() ? "none" : selected->port,
     selected->port.empty() ? ColorRole::Dim : ColorRole::Accent);
  kv("cgroup", selected->container.empty() ? (selected->cgroup.empty() ? std::string(dash(ascii))
                                                                       : selected->cgroup)
                                            : selected->container);
  if (selected->cgroup_mem_limit.has_value()) {
    kv("cgroup limit", fmt_compact_bytes(selected->cgroup_mem_limit->v));
  }
  kv("I/O", fmt_rate(selected->io_bps, ascii));
  ++y;
  put(frame, content.x, y, content.w, "COMMAND", make_style(ColorRole::Accent), ascii);
  ++y;
  const std::string command =
      state.inspect_pid.v == selected->pid.v ? state.inspect_command : std::string{};
  if (command.empty()) {
    put(frame, content.x, y++, content.w, "— (permission denied or unavailable)",
        make_style(ColorRole::Dim), ascii);
  } else {
    for (const auto& wrapped : wrap_text(command, content.w)) {
      if (y >= content.y + content.h - 1) break;
      put(frame, content.x, y++, content.w, wrapped, make_style(ColorRole::Dim), ascii);
    }
  }
  put(frame, content.x, content.y + content.h - 1, content.w, "[x] signal  [Esc] close",
      make_style(ColorRole::Dim), ascii);
}

void draw_toast(Frame& frame, const Box& area, const CockpitState& state, bool ascii) {
  if (state.toast.empty()) return;
  const int width = std::min(area.w - 2, display_width(state.toast) + 4);
  const int x = area.x + (area.w - width) / 2;
  const int y = area.y + area.h - 1;
  frame.fill_rect(x, y, width, 1, make_style(ColorRole::Default, ColorRole::Selected));
  put(frame, x + 2, y, width - 4, state.toast, make_style(ColorRole::Bright, ColorRole::Selected),
      ascii);
}

}  // namespace

// ---------------------------------------------------------------------------
// Public pure functions
// ---------------------------------------------------------------------------

Breakpoint breakpoint_for(int width, int height) {
  if (width < 75 || height < 20) return Breakpoint::XS;
  if (width >= 160) return Breakpoint::XL;
  if (width >= 110) return Breakpoint::MD;
  return Breakpoint::SM;
}

bool panel_focusable(PanelId panel) { return panel_focus_index(panel) >= 0; }


std::vector<PanelId> focus_order(const CockpitPlan& plan) {
  std::vector<PanelId> order;
  for (const auto& region : plan.regions) {
    if (region.focus < 0) continue;
    if (std::find(order.begin(), order.end(), region.panel) == order.end()) {
      order.push_back(region.panel);
    }
  }
  std::sort(order.begin(), order.end(), [](PanelId a, PanelId b) {
    return panel_focus_index(a) < panel_focus_index(b);
  });
  return order;
}

const PanelRegion* region_at(const CockpitPlan& plan, int row, int column) {
  for (const auto& region : plan.regions) {
    if (row >= region.box.y && row < region.box.y + region.box.h &&
        column >= region.box.x && column < region.box.x + region.box.w) {
      return &region;
    }
  }
  return nullptr;
}

CockpitPlan plan_cockpit(int width, int height, const Snapshot& snapshot,
                         const CockpitState& state) {
  CockpitPlan plan;
  plan.bp = breakpoint_for(width, height);
  if (width < kMinCockpitWidth || height < kMinCockpitHeight) {
    plan.topbar = Box{0, 0, width, 1};
    plan.workspace = Box{0, 0, width, height};
    return plan;
  }
  plan.show_gpu = snapshot.gpus.available() && !snapshot.gpus->empty();
  plan.show_thermals =
      snapshot.sensors.available() &&
      (!snapshot.sensors->temps.empty() || snapshot.sensors->battery.has_value());

  plan.diagnosis = diagnose(snapshot);
  plan.has_triage = plan.diagnosis.level != HealthLevel::Nominal;
  plan.has_replay = state.replay;

  int y = 0;
  plan.topbar = Box{0, y++, width, 1};
  if (plan.has_triage) plan.triage = Box{0, y++, width, 1};
  if (plan.has_replay) plan.replay = Box{0, y++, width, 1};
  int bottom = height - 1;
  plan.footer = Box{0, bottom, width, 1};
  plan.has_bottom_bar = state.filter_prompt || state.go_pending;
  if (plan.has_bottom_bar) plan.bottom_bar = Box{0, --bottom, width, 1};
  plan.workspace = Box{0, y, width, std::max(0, bottom - y)};
  const Box ws = plan.workspace;

  const auto add = [&plan](PanelId panel, const Box& box) {
    if (box.w <= 0 || box.h <= 0) return;
    plan.regions.push_back(PanelRegion{panel, box, panel_focus_index(panel)});
  };

  if (state.zoom != PanelId::Canvas) {
    PanelId zoom = state.zoom;
    if (zoom == PanelId::Gpu && !plan.show_gpu) zoom = PanelId::Cpu;
    add(zoom, ws);
    return plan;
  }

  if (state.workspace == 2) {
    add(PanelId::Processes, ws);
    return plan;
  }
  if (state.workspace == 3) {
    if (ws.h >= 16) {
      int wanted_cpu = ws.h * 55 / 100;
      if (snapshot.cpu.available() && snapshot.cpu->logical_cores <= 16) {
        wanted_cpu = 4 + core_grid_rows(*snapshot.cpu, ws.w) + 1;
      }
      const int cpu_h = clamp_int(wanted_cpu, 8, ws.h - 6);
      add(PanelId::Cpu, Box{ws.x, ws.y, ws.w, cpu_h});
      const Box bottom_area{ws.x, ws.y + cpu_h, ws.w, ws.h - cpu_h};
      const auto cols = split_columns(bottom_area, {60, 40});
      add(PanelId::Thermals, cols[0]);
      add(plan.show_gpu ? PanelId::Gpu : PanelId::Topology, cols[1]);
    } else {
      add(PanelId::Cpu, ws);
    }
    return plan;
  }
  if (state.workspace == 4) {
    if (ws.w >= 90 && ws.h >= 8) {
      const auto cols = split_columns(ws, {50, 50});
      add(PanelId::Disk, cols[0]);
      add(PanelId::Ports, cols[1]);
    } else if (ws.h >= 8) {
      const auto rows = split_stacked(ws, {ws.h / 2, ws.h - ws.h / 2});
      add(PanelId::Disk, rows[0]);
      add(PanelId::Ports, rows[1]);
    } else {
      add(PanelId::Disk, ws);
    }
    return plan;
  }

  // Workspace 1: Overview.
  const auto overview_three_rows = [&] {
    const int cpu_w = (plan.show_gpu && ws.w >= 70) ? (ws.w - 1) * 66 / 100 : ws.w;
    int wanted_top = ws.h * 42 / 100;
    if (snapshot.cpu.available() && snapshot.cpu->logical_cores <= 16) {
      wanted_top = 4 + core_grid_rows(*snapshot.cpu, cpu_w) + 1;
    }
    const int top_h = clamp_int(wanted_top, 8, ws.h - 14);
    const int mid_h = clamp_int(ws.h * 25 / 100, 7, ws.h - top_h - 7);
    const int bot_h = ws.h - top_h - mid_h;
    const Box top{ws.x, ws.y, ws.w, top_h};
    const Box mid{ws.x, ws.y + top_h, ws.w, mid_h};
    const Box bot{ws.x, ws.y + top_h + mid_h, ws.w, bot_h};
    if (plan.show_gpu && top.w >= 70) {
      const auto cols = split_columns(top, {66, 34});
      add(PanelId::Cpu, cols[0]);
      add(PanelId::Gpu, cols[1]);
    } else {
      add(PanelId::Cpu, top);
    }
    const auto mid_cols = split_columns(mid, {34, 33, 33});
    add(PanelId::Memory, mid_cols[0]);
    add(PanelId::Disk, mid_cols[1]);
    add(PanelId::Network, mid_cols[2]);
    if (plan.show_thermals && bot.w >= 100) {
      const auto bot_cols = split_columns(bot, {72, 28});
      add(PanelId::Processes, bot_cols[0]);
      add(PanelId::Thermals, bot_cols[1]);
    } else {
      add(PanelId::Processes, bot);
    }
  };
  const auto overview_sm = [&] {
    int wanted_cpu = ws.h * 38 / 100;
    if (snapshot.cpu.available() && snapshot.cpu->logical_cores <= 16) {
      wanted_cpu = 4 + core_grid_rows(*snapshot.cpu, ws.w) + 1;
    }
    const int cpu_h = clamp_int(wanted_cpu, 6, ws.h - 10);
    const int mid_h = clamp_int(ws.h * 25 / 100, 5, ws.h - cpu_h - 5);
    const int rest = ws.h - cpu_h - mid_h;
    add(PanelId::Cpu, Box{ws.x, ws.y, ws.w, cpu_h});
    const Box mid{ws.x, ws.y + cpu_h, ws.w, mid_h};
    const auto mid_cols = split_columns(mid, {50, 50});
    add(PanelId::Memory, mid_cols[0]);
    add(PanelId::Disk, mid_cols[1]);
    const int y2 = ws.y + cpu_h + mid_h;
    if (rest >= 7) {
      const int net_h = std::min(5, std::max(3, rest / 2));
      add(PanelId::Network, Box{ws.x, y2, ws.w, net_h});
      add(PanelId::Processes, Box{ws.x, y2 + net_h, ws.w, rest - net_h});
    } else {
      add(PanelId::Processes, Box{ws.x, y2, ws.w, rest});
    }
  };
  const auto overview_xs = [&] {
    // One summary line, then the workload table.
    add(PanelId::Processes, Box{ws.x, ws.y + (ws.h >= 2 ? 1 : 0), ws.w,
                                std::max(0, ws.h - (ws.h >= 2 ? 1 : 0))});
  };

  if (plan.bp == Breakpoint::XL || plan.bp == Breakpoint::MD) {
    if (ws.h >= 21) {
      overview_three_rows();
    } else if (ws.h >= 15) {
      overview_sm();
    } else {
      overview_xs();
    }
  } else if (plan.bp == Breakpoint::SM) {
    if (ws.h >= 15) {
      overview_sm();
    } else {
      overview_xs();
    }
  } else {
    overview_xs();
  }
  return plan;
}

ProcViewport process_viewport(const std::vector<ProcRow>& rows, Pid selected,
                              int area_height) {
  ProcViewport view;
  view.rows = std::max(0, area_height - 1);
  for (int i = 0; i < static_cast<int>(rows.size()); ++i) {
    if (rows[static_cast<std::size_t>(i)].pid.v == selected.v) {
      view.selected = i;
      break;
    }
  }
  if (view.selected < 0 && !rows.empty() && selected.v == 0) view.selected = 0;
  int first = 0;
  if (view.selected >= 0) {
    if (view.selected < first) first = view.selected;
    if (view.selected >= first + view.rows) first = view.selected - view.rows + 1;
  }
  view.first = std::clamp(first, 0, std::max(0, static_cast<int>(rows.size()) - view.rows));
  return view;
}

namespace {
bool contains_lowered(std::string_view value, std::string_view lowered_query) {
  std::string lowered(value);
  std::transform(lowered.begin(), lowered.end(), lowered.begin(),
                 [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  return lowered.find(lowered_query) != std::string::npos;
}

bool process_matches(const ProcessSample& process, std::string_view query) {
  if (query.empty()) return true;
  std::string lowered(query);
  std::transform(lowered.begin(), lowered.end(), lowered.begin(),
                 [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  // PRD token semantics: ":port" matches the owned listening port, "@name"
  // matches the container/cgroup; everything else is a general substring.
  if (lowered.front() == ':') {
    return contains_lowered(process.port, lowered);
  }
  if (lowered.front() == '@') {
    return contains_lowered(process.container, lowered.substr(1));
  }
  return contains_lowered(process.name, lowered) ||
         contains_lowered(std::to_string(process.pid.v), lowered) ||
         contains_lowered(process.user, lowered) || contains_lowered(process.port, lowered) ||
         contains_lowered(process.container, lowered);
}
}  // namespace

std::vector<ProcRow> build_port_rows(const Snapshot& snapshot, const CockpitState& state) {
  std::vector<ProcRow> rows;
  if (!snapshot.processes.available()) return rows;
  for (const auto& process : (*snapshot.processes)->all) {
    if (process.kernel_thread && !state.show_kernel) continue;
    if (process.port.empty()) continue;
    if (!process_matches(process, state.filter)) continue;
    ProcRow row;
    row.pid = process.pid;
    row.name = process.name;
    row.user = process.user;
    row.state = process.state_char;
    row.cpu = process.cpu_percent.value_or(0.0);
    row.mem = process.rss;
    row.port = process.port;
    row.container = process.container;
    rows.push_back(std::move(row));
  }
  std::sort(rows.begin(), rows.end(), [](const ProcRow& a, const ProcRow& b) {
    return a.port < b.port;
  });
  return rows;
}

std::vector<ProcRow> build_process_rows(const Snapshot& snapshot, const CockpitState& state) {
  std::vector<ProcRow> rows;
  if (!snapshot.processes.available()) return rows;
  const ProcessSummary& processes = **snapshot.processes;
  const auto matches = [&state](const ProcessSample& process) {
    return process_matches(process, state.filter);
  };
  const auto allowed = [&state](const ProcessSample& process) {
    return state.show_kernel || !process.kernel_thread;
  };
  if (state.lens == Lens::Apps) {
    struct Group {
      ProcRow row;
      std::size_t index{0};
    };
    std::vector<Group> groups;
    std::unordered_map<std::string, std::size_t> group_index;
    for (const auto& process : processes.all) {
      if (!allowed(process) || !matches(process)) continue;
      const auto found_it = group_index.find(process.name);
      if (found_it == group_index.end()) {
        ProcRow row;
        row.pid = process.pid;
        row.name = process.name;
        row.user = process.user;
        row.state = process.state_char;
        row.cpu = process.cpu_percent;
        row.mem = process.rss;
        row.io_bps = process.io_bps;
        row.fds = process.fds;
        row.fd_limit = process.fd_limit;
        row.port = process.port;
        row.container = process.container;
        group_index.emplace(process.name, groups.size());
        groups.push_back(Group{std::move(row), groups.size()});
      } else {
        auto& row = groups[found_it->second].row;
        // A group total is only meaningful if every member has a rate. A new
        // process without a window must not silently read as zero.
        if (row.cpu.has_value() && process.cpu_percent.has_value()) {
          *row.cpu += *process.cpu_percent;
        } else {
          row.cpu.reset();
        }
        row.mem.v += process.rss.v;
        if (process.io_bps.has_value()) {
          row.io_bps = row.io_bps.value_or(0.0) + *process.io_bps;
        }
        if (process.fds.has_value()) row.fds = row.fds.value_or(0) + *process.fds;
        if (process.fd_limit.has_value()) row.fd_limit = row.fd_limit.value_or(0) + *process.fd_limit;
        if (row.port.empty()) row.port = process.port;
        if (row.container.empty()) row.container = process.container;
        if (process.state_char == 'D' || (process.state_char == 'R' && row.state != 'D')) {
          row.state = process.state_char;
        }
        ++row.count;
      }
    }
    for (auto& group : groups) rows.push_back(std::move(group.row));
  } else {
    for (const auto& process : processes.all) {
      if (!allowed(process) || !matches(process)) continue;
      if (state.lens == Lens::Containers && process.container.empty()) continue;
      if (state.lens == Lens::Ports && process.port.empty()) continue;
      ProcRow row;
      row.pid = process.pid;
      row.name = process.name;
      row.user = process.user;
      row.state = process.state_char;
      row.cpu = process.cpu_percent;
      row.mem = process.rss;
      row.io_bps = process.io_bps;
      row.fds = process.fds;
      row.fd_limit = process.fd_limit;
      row.port = process.port;
      row.container = process.container;
      rows.push_back(std::move(row));
    }
  }
  if (state.lens == Lens::Tree) {
    std::unordered_map<int, int> parent_of;
    std::unordered_set<int> visible_pids;
    for (const auto& process : processes.all) parent_of[process.pid.v] = process.ppid;
    for (const auto& row : rows) visible_pids.insert(row.pid.v);
    for (auto& row : rows) {
      int depth = 0;
      int parent = parent_of.count(row.pid.v) != 0 ? parent_of[row.pid.v] : 0;
      while (parent > 0 && depth < 16 && visible_pids.count(parent) != 0) {
        ++depth;
        parent = parent_of.count(parent) != 0 ? parent_of[parent] : 0;
      }
      row.depth = depth;
    }
    // Depth-first order over the visible set so children sit under their
    // parent. A cycle (malformed /proc) falls back to pid order.
    std::unordered_map<int, std::vector<std::size_t>> children;
    std::vector<std::size_t> roots;
    for (std::size_t i = 0; i < rows.size(); ++i) {
      const int parent = parent_of.count(rows[i].pid.v) != 0 ? parent_of[rows[i].pid.v] : 0;
      if (parent > 0 && visible_pids.count(parent) != 0) {
        children[parent].push_back(i);
      } else {
        roots.push_back(i);
      }
    }
    std::vector<ProcRow> ordered;
    ordered.reserve(rows.size());
    std::unordered_set<std::size_t> visited;
    std::vector<std::size_t> stack(roots.rbegin(), roots.rend());
    while (!stack.empty()) {
      const std::size_t index = stack.back();
      stack.pop_back();
      if (!visited.insert(index).second) continue;
      ordered.push_back(rows[index]);
      const auto found = children.find(rows[index].pid.v);
      if (found != children.end()) {
        for (auto it = found->second.rbegin(); it != found->second.rend(); ++it) {
          stack.push_back(*it);
        }
      }
    }
    if (ordered.size() == rows.size()) {
      rows = std::move(ordered);
    } else {
      std::sort(rows.begin(), rows.end(), [](const ProcRow& a, const ProcRow& b) {
        return a.pid.v < b.pid.v;
      });
    }
  } else {
    const auto state_rank = [](char proc_state) {
      switch (proc_state) {
        case 'D': return 4;
        case 'R': return 3;
        case 'T': return 2;
        case 'S': return 1;
        default: return 0;
      }
    };
    const auto compare = [&](const ProcRow& a, const ProcRow& b) {
      int cmp = 0;
      switch (state.sort) {
        case SortColumn::Cpu: {
          const double cpu_a = a.cpu.value_or(-1.0);
          const double cpu_b = b.cpu.value_or(-1.0);
          cmp = cpu_a < cpu_b ? -1 : cpu_a > cpu_b ? 1 : 0;
          break;
        }
        case SortColumn::Memory:
          cmp = a.mem.v < b.mem.v ? -1 : a.mem.v > b.mem.v ? 1 : 0;
          break;
        case SortColumn::Pid:
          cmp = a.pid.v < b.pid.v ? -1 : a.pid.v > b.pid.v ? 1 : 0;
          break;
        case SortColumn::Name:
          cmp = a.name.compare(b.name);
          break;
        case SortColumn::State: {
          const int ra = state_rank(a.state);
          const int rb = state_rank(b.state);
          cmp = ra < rb ? -1 : ra > rb ? 1 : 0;
          break;
        }
        case SortColumn::Io: {
          const double ia = a.io_bps.value_or(-1.0);
          const double ib = b.io_bps.value_or(-1.0);
          cmp = ia < ib ? -1 : ia > ib ? 1 : 0;
          break;
        }
        case SortColumn::Fds: {
          const int fa = a.fds.value_or(-1);
          const int fb = b.fds.value_or(-1);
          cmp = fa < fb ? -1 : fa > fb ? 1 : 0;
          break;
        }
      }
      if (cmp == 0) cmp = a.pid.v < b.pid.v ? -1 : a.pid.v > b.pid.v ? 1 : 0;
      return state.sort_descending ? cmp > 0 : cmp < 0;
    };
    std::stable_sort(rows.begin(), rows.end(), compare);
    // Order lock: keep the rows where the user saw them. Rows that appeared
    // after the lock append at the end, so a snapshot taken while deciding on
    // a signal cannot silently point at a different process.
    if (!state.locked_order.empty()) {
      std::vector<ProcRow> ordered;
      ordered.reserve(rows.size());
      std::vector<bool> taken(rows.size(), false);
      for (const Pid pid : state.locked_order) {
        for (std::size_t i = 0; i < rows.size(); ++i) {
          if (!taken[i] && rows[i].pid.v == pid.v) {
            ordered.push_back(std::move(rows[i]));
            taken[i] = true;
            break;
          }
        }
      }
      for (std::size_t i = 0; i < rows.size(); ++i) {
        if (!taken[i]) ordered.push_back(std::move(rows[i]));
      }
      rows = std::move(ordered);
    }
  }
  return rows;
}


std::optional<SortColumn> process_sort_column_at(int area_width, int offset, bool with_delta) {
  const ProcColumnLayout columns = proc_columns(area_width, with_delta);
  const auto within = [offset](int start, int width) {
    return offset >= start && offset < start + width;
  };
  if (within(0, 7)) return SortColumn::Pid;
  if (within(9, columns.name_width)) return SortColumn::Name;
  const int state_start = 9 + columns.name_width + 2;
  if (within(state_start, 2)) return SortColumn::State;
  const int cpu_start = state_start + 3;
  if (within(cpu_start, 7)) return SortColumn::Cpu;
  const int mem_start = cpu_start + 8;
  if (within(mem_start, 7)) return SortColumn::Memory;
  int next = mem_start + 8;
  if (columns.show_delta) next += 9;
  if (columns.show_io && within(next, 10)) return SortColumn::Io;
  next += columns.show_io ? 11 : 0;
  if (columns.show_fds && within(next, 11)) return SortColumn::Fds;
  return std::nullopt;
}

std::string cockpit_help_text() {
  return
      "# NAVIGATION (ALL PANELS)\n"
      "Tab / Shift+Tab       cycle panel focus\n"
      "g + c/u/m/s/n/p/t     jump to a panel\n"
      "Up/Down or j/k        move in a core/process/port list\n"
      "Left/Right or h/l     move the selected core\n"
      "[ / ]                 cycle lens, CPU view, or replay offset\n"
      "z                     zoom the focused panel (Esc restores)\n"
      "Enter                 zoom; workloads/ports: open Inspect\n"
      "1-4                   switch workspace\n"
      "Esc                   step back: modal, drawer, filter, lock, zoom\n"
      "\n"
      "# TRIAGE & ACTIONS\n"
      "/ or Ctrl+F           universal filter\n"
      ": or Ctrl+P           command palette\n"
      "e / i                 explain / inspect drawer\n"
      "x then t/s/K          SIGTERM / stop-or-resume / SIGKILL\n"
      "p                     time-travel replay\n"
      "b / t / ?             baseline / theme / help\n"
      "Space                 pause or resume\n"
      "s                     next sort column (workloads)\n"
      "q or Ctrl+C           quit when no modal is open\n";
}

std::span<const PaletteCommand> palette_commands() {
  static constexpr PaletteCommand kCommands[] = {
      {PaletteAction::Theme, "Cycle theme (Dark Cockpit / Light / TTY-16)", "t"},
      {PaletteAction::Baseline, "Toggle baseline diff", "b"},
      {PaletteAction::Replay, "Toggle time-travel replay", "p"},
      {PaletteAction::Explain, "Open the explain drawer", "e"},
      {PaletteAction::Inspect, "Inspect the selected process", "i"},
      {PaletteAction::Signal, "Signal the selected process", "x"},
      {PaletteAction::Kernel, "Toggle kernel threads", ":kernel"},
      {PaletteAction::Hidden, "Toggle hidden mounts and interfaces", ":all"},
      {PaletteAction::Quit, "Quit", "q"},
  };
  return kCommands;
}

std::string cockpit_explain_text(const Snapshot& snapshot, bool ascii) {
  std::string out;
  const auto add = [&out](std::string_view name, const auto& metric, std::string detail) {
    if (metric.available()) {
      out += std::format("{:<12} available", name);
      if (!detail.empty()) out += std::format(" \u00b7 {}", detail);
      out += '\n';
    } else {
      out += std::format("{:<12} {} ({})\n", name, to_string(metric.why()),
                         metric.source().path);
    }
  };
  add("SYSTEM", snapshot.system,
      snapshot.system.available() && !snapshot.system->hostname.empty()
          ? snapshot.system->hostname
          : "");
  add("CPU", snapshot.cpu,
      snapshot.cpu.available() ? std::format("{} cores", snapshot.cpu->logical_cores) : "");
  add("MEMORY", snapshot.mem,
      snapshot.mem.available()
          ? std::format("{:.1f}/{:.1f} GiB",
                        static_cast<double>(snapshot.mem->used.v) / 1073741824.0,
                        static_cast<double>(snapshot.mem->total.v) / 1073741824.0)
          : "");
  add("DISKS", snapshot.disks,
      snapshot.disks.available()
          ? std::format("{} filesystems{}", snapshot.disks->size(),
                        [&snapshot] {
                          int hidden = 0;
                          for (const auto& disk : *snapshot.disks) {
                            if (disk.hidden_default) ++hidden;
                          }
                          return hidden > 0 ? std::format(" ({} hidden)", hidden) : std::string{};
                        }())
          : "");
  add("NETWORK", snapshot.net,
      snapshot.net.available() ? std::format("{} interfaces", snapshot.net->size()) : "");
  add("PROCESSES", snapshot.processes,
      snapshot.processes.available()
          ? std::format("{} scanned \u00b7 {} dropped \u00b7 age {}ms",
                        (*snapshot.processes)->total, (*snapshot.processes)->dropped,
                        snapshot.processes_age.count())
          : "");
  add("SENSORS", snapshot.sensors,
      snapshot.sensors.available()
          ? std::format("{} temps \u00b7 {} fans{}", snapshot.sensors->temps.size(),
                        snapshot.sensors->fans.size(),
                        snapshot.sensors->battery.has_value() ? " \u00b7 battery" : "")
          : "");
  add("GPU", snapshot.gpus,
      snapshot.gpus.available() ? std::format("{} adapters", snapshot.gpus->size()) : "");
  add("PRESSURE", snapshot.pressure,
      snapshot.pressure.available()
          ? std::format("cpu {} \u00b7 mem {} \u00b7 io {}",
                        fmt_percent(snapshot.pressure->cpu_some_avg10, ascii),
                        fmt_percent(snapshot.pressure->memory_full_avg10, ascii),
                        fmt_percent(snapshot.pressure->io_full_avg10, ascii))
          : "");
  add("ENVIRONMENT", snapshot.environment,
      snapshot.environment.available() ? snapshot.environment->detail : "");
  out += '\n';
  out += std::format("window {}ms \u00b7 process age {}ms \u00b7 sensor age {}ms\n",
                     snapshot.window.count(), snapshot.processes_age.count(),
                     snapshot.sensors_age.count());
  if (snapshot.cpu.available()) {
    int no_rate = 0;
    for (const auto& core : snapshot.cpu->cores) {
      if (!core.percent.has_value()) ++no_rate;
    }
    if (no_rate > 0) out += std::format("{} cores have no rate window yet\n", no_rate);
    if (snapshot.cpu->frequency_why.has_value()) {
      out += std::format("frequency: {}\n", to_string(*snapshot.cpu->frequency_why));
    }
  }
  if (snapshot.processes.available()) {
    int no_cpu = 0;
    for (const auto& process : (*snapshot.processes)->all) {
      if (!process.cpu_percent.has_value()) ++no_cpu;
    }
    if (no_cpu > 0) out += std::format("{} processes have no CPU rate yet\n", no_cpu);
  }
  for (const auto& failure : snapshot.failing) {
    out += std::format("down: {} \u00b7 {} \u00b7 since {}\n", failure.name,
                       to_string(failure.why), format_clock(failure.since));
  }
  return out;
}

Frame build_cockpit(int width, int height, const Snapshot& snapshot, const CockpitState& state,
                    GlyphMode glyphs, const Snapshot* baseline) {
  const CockpitPlan plan = plan_cockpit(width, height, snapshot, state);
  return build_cockpit(width, height, snapshot, state, glyphs, plan, baseline);
}

Frame build_cockpit(int width, int height, const Snapshot& snapshot, const CockpitState& state,
                    GlyphMode glyphs, const CockpitPlan& plan, const Snapshot* baseline) {
  const bool ascii = is_ascii(glyphs);
  Frame frame(width, height);
  frame.fill(make_style(ColorRole::Default, ColorRole::Canvas));
  if (width < kMinCockpitWidth || height < kMinCockpitHeight) {
    const std::string message =
        std::format("triage needs at least {}x{} (now {}x{})", kMinCockpitWidth,
                    kMinCockpitHeight, width, height);
    put(frame, 0, height / 2, width, message, make_style(ColorRole::Dim, ColorRole::Canvas,
                                                         true),
        ascii);
    return frame;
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
        render_processes(frame, region.box, snapshot, state, ascii, false, baseline);
        break;
      case PanelId::Thermals:
        if (state.workspace == 3) {
          render_sensor_matrix(frame, region.box, snapshot, state, ascii);
        } else {
          render_thermals(frame, region.box, snapshot, state, ascii);
        }
        break;
      case PanelId::Ports:
        render_processes(frame, region.box, snapshot, state, ascii, true, nullptr);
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
  return frame;
}

}  // namespace vt
