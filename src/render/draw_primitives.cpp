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

namespace vt::render_internal {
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

Style make_style(ColorRole fg, ColorRole bg, bool bold) {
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
        case 0x00b7:
        case 0x2014: out += '-'; break;           // middle dot / em dash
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
  std::string folded = ascii ? ascii_fold(text) : std::string(text);
  if (display_width(folded) <= width) return folded;
  return truncate_to_width(folded, width, ascii ? ".." : "\u2026");
}

// Paths are more useful with their tail visible. Keep the beginning and the
// project/directory tail, and only fall back to end clipping for non-ASCII
// strings where byte offsets are unsafe.
std::string clip_middle(std::string_view text, int width, bool ascii) {
  if (width <= 0) return {};
  if (display_width(text) <= width) return std::string(text);
  const std::string_view ellipsis = ascii ? ".." : "\u2026";
  const int ellipsis_width = display_width(ellipsis);
  if (width <= ellipsis_width + 4 || !plain_ascii(text)) {
    return clip_text(text, width, ascii);
  }
  const int keep = width - ellipsis_width;
  const int head = keep / 2;
  const int tail = keep - head;
  return std::string(text.substr(0, static_cast<std::size_t>(head))) +
         std::string(ellipsis) +
         std::string(text.substr(text.size() - static_cast<std::size_t>(tail)));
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

Pen::Pen(Frame& f, int x0, int y0, int width, bool ascii_mode)
    : frame(f), x(x0), y(y0), end(x0 + width), col(x0), ascii(ascii_mode) {}

void Pen::add(std::string_view text, Style style) {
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

void Pen::right(std::string_view text, Style style) {
  const std::string clipped = clip_text(text, end - col, ascii);
  const int w = display_width(clipped);
  if (w <= 0) return;
  frame.put_text(end - w, y, clipped, style);
}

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
    cell.set_sv(glyph);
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
    frame.at(x + i, y).style = make_style(ColorRole::Ghost, ColorRole::Panel);
  }
}

void draw_meter(Frame& frame, int x, int y, int length, double fraction, ColorRole fill,
                bool ascii, ColorRole bg) {
  if (length <= 0 || y < 0 || y >= frame.height()) return;
  const double clamped = std::clamp(fraction, 0.0, 1.0);
  const int filled_cells =
      clamped > 0.0
          ? std::clamp(static_cast<int>(std::lround(clamped * static_cast<double>(length))), 1,
                       length)
          : 0;
  for (int i = 0; i < length; ++i) {
    if (x + i < 0 || x + i >= frame.width()) continue;
    Cell& cell = frame.at(x + i, y);
    const bool on = i < filled_cells;
    cell.set_sv(ascii ? (on ? "=" : "-") : (on ? "\u2501" : "\u2500"));
    cell.style = make_style(on ? fill : ColorRole::Ghost, bg);
    cell.width = 1;
    cell.continuation = false;
  }
}

void draw_split_meter(Frame& frame, int x, int y, int length, double used_fraction,
                      double cache_fraction, bool ascii) {
  if (length <= 0 || y < 0 || y >= frame.height()) return;
  const double clamped_used = std::clamp(used_fraction, 0.0, 1.0);
  const double clamped_cache = std::clamp(cache_fraction, 0.0, clamped_used);
  const int used_cells =
      clamped_used > 0.0
          ? std::clamp(static_cast<int>(std::lround(clamped_used * static_cast<double>(length))),
                       1, length)
          : 0;
  const int cache_cells =
      clamped_cache > 0.0
          ? std::clamp(static_cast<int>(std::lround(clamped_cache * static_cast<double>(length))),
                       0, used_cells)
          : 0;
  const int active_cells = std::max(0, used_cells - cache_cells);
  for (int i = 0; i < length; ++i) {
    if (x + i < 0 || x + i >= frame.width()) continue;
    Cell& cell = frame.at(x + i, y);
    const bool on = i < used_cells;
    const ColorRole fg =
        !on ? ColorRole::Ghost : (i < active_cells ? ColorRole::Bar : ColorRole::Dim);
    cell.set_sv(ascii ? (on ? "=" : "-") : (on ? "\u2501" : "\u2500"));
    cell.style = make_style(fg, ColorRole::Panel);
    cell.width = 1;
    cell.continuation = false;
  }
}

void draw_rule(Frame& frame, int x, int y, int width, bool ascii, std::string_view label) {
  if (width <= 0 || y < 0 || y >= frame.height()) return;
  for (int i = 0; i < width; ++i) {
    if (x + i < 0 || x + i >= frame.width()) continue;
    Cell& cell = frame.at(x + i, y);
    cell.set_sv(ascii ? "-" : "\u2500");
    cell.style = make_style(ColorRole::Ghost, ColorRole::Panel);
    cell.width = 1;
    cell.continuation = false;
  }
  if (!label.empty() && width >= 6) {
    const std::string tag = " " + std::string(label) + " ";
    put(frame, x + 1, y, width - 2, tag, make_style(ColorRole::Dim, ColorRole::Panel), ascii);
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

namespace {

std::string format_fixed_suffix(double value, int precision, std::string_view suffix,
                                const char* format) {
  char buf[64];
  const auto res = std::to_chars(buf, buf + sizeof(buf), value, std::chars_format::fixed,
                                 precision);
  if (res.ec != std::errc{}) {
    std::string out = std::vformat(format, std::make_format_args(value));
    out.append(suffix);
    return out;
  }
  std::string out(buf, res.ptr);
  out.append(suffix);
  return out;
}

}  // namespace

std::string fmt_compact_bytes(std::uint64_t bytes) {
  constexpr double kib = 1024.0;
  constexpr double mib = 1024.0 * kib;
  constexpr double gib = 1024.0 * mib;
  const double v = static_cast<double>(bytes);
  if (v <= 0.0) return std::string(dot(false));
  if (v >= gib) return format_fixed_suffix(v / gib, 1, "G", "{:.1f}");
  if (v >= mib) return format_fixed_suffix(v / mib, 0, "M", "{:.0f}");
  if (v >= kib) return format_fixed_suffix(v / kib, 0, "K", "{:.0f}");
  return format_fixed_suffix(v, 0, "B", "{:.0f}");
}

std::string fmt_rate(std::optional<double> bytes_per_sec, bool ascii) {
  if (!bytes_per_sec.has_value()) return std::string(dash(ascii));
  const double v = *bytes_per_sec;
  if (v < 1.0) return std::string(dot(ascii));
  constexpr double mib = 1024.0 * 1024.0;
  constexpr double kib = 1024.0;
  if (v >= mib) return format_fixed_suffix(v / mib, 1, "M/s", "{:.1f}");
  if (v >= kib) return format_fixed_suffix(v / kib, 0, "K/s", "{:.0f}");
  return format_fixed_suffix(v, 0, "B/s", "{:.0f}");
}

std::string fmt_percent(std::optional<double> percent, bool ascii) {
  if (!percent.has_value()) return std::string(dash(ascii));
  return format_fixed_suffix(*percent, 1, "%", "{:.1f}");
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
  // A process whose fd table is unreadable has no count, not a count of zero.
  // Printing "-/1024" implied the former; a ghost dot says "not exposed".
  if (!fds.has_value()) return std::string(dot(ascii));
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
  return std::to_string(*fds) + "/" + cap;
}

std::string pad_field(std::string_view text, int width, bool ascii) {
  if (width <= 0) return {};
  if (plain_ascii(text)) {
    const int n = static_cast<int>(text.size());
    if (n <= width) {
      std::string out;
      out.reserve(static_cast<std::size_t>(width));
      out.append(text);
      if (n < width) out.append(static_cast<std::size_t>(width - n), ' ');
      return out;
    }
  }
  std::string out = clip_text(text, width, ascii);
  const int w = display_width(out);
  if (w < width) out.append(static_cast<std::size_t>(width - w), ' ');
  return out;
}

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

std::string mounts_text(const DiskSample& disk) {
  if (disk.mounts.empty()) return disk.mount_point;
  std::string out = disk.mounts.front();
  for (std::size_t i = 1; i < disk.mounts.size() && i < 3; ++i) {
    out += ", " + disk.mounts[i];
  }
  if (disk.mounts.size() > 3) out += ", ...";
  return out;
}

std::string fmt_iops(std::optional<double> iops, bool ascii) {
  if (!iops.has_value()) return std::string(dash(ascii));
  if (*iops < 0.5) return std::string(dot(ascii));
  if (*iops >= 1000.0) return std::format("{:.1f}k", *iops / 1000.0);
  return std::format("{:.0f}", *iops);
}

std::string fmt_latency(std::optional<double> ms, bool ascii) {
  if (!ms.has_value()) return std::string(dash(ascii));
  if (*ms < 0.05) return std::string(dot(ascii));
  return std::format("{:.1f}ms", *ms);
}

std::string device_short(std::string_view device) {
  if (device.starts_with("/dev/")) return std::string(device.substr(5));
  return std::string(device);
}
}  // namespace vt::render_internal
