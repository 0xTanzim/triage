# Design

## Context

Evidence from the running dashboard and code:

- `plan_layout` wide branch: `const int left_w = std::clamp(width / 4, kLeftMin, 64);` with `kLeftMin = 50` (`src/render/dashboard.cpp` ~1450). At 180 columns the gauges get 50 (28 %), the process column 130. The clamp caps the gauge column at 64 for every terminal wider than 256.
- The post-sacrifice leftover block hands the entire remainder to one card unbounded: `sensors_height += leftover` or `net_full += leftover` or `disk_full += leftover` or `mem_height += leftover` (`dashboard.cpp` ~1655). At 180×50 with one interface and no sensors, NETWORK becomes `2 + 40` rows — a bordered box that is 95 % blank. The growth chain above it (disk → net → mem → gpu → sensors) already respects `disk_max` / `net_max` / `kMemMax` / `gpu_max` / `sensors_max`; only this leftover block ignores them.
- Filter mode: `FilterStart` stores `filter_backup` and switches mode; Enter accepts, Esc cancels (`apply_escape`, Filter branch), a lone Esc flushes after a 25 ms idle (`process_pending_escape`). A pty probe confirms all three work. What the user cannot see: the renderer consumes `state.mode == "filter"` for nothing — the dashboard looks identical in filter mode; only the process list narrows. `q` in Filter mode is unbound and types into the filter (correct for a text field — filters like `qemu` must keep working — but invisible).
- `kPanelSpecs` is the focus/name table; the footer prints `plan.hidden`. Regions must tile (`sum of areas == width × height`, enforced by `check_frame_invariants`).

## Goals / Non-Goals

**Goals:**

- Both columns carry data on wide terminals; the gauge column keeps a minimum but grows with the terminal.
- No bordered card is mostly blank; surplus height is visible as plain canvas, not as a fake panel.
- Filter mode and its exit keys are visible while typing; an accepted filter is named in normal mode.
- Zero changes to sampling, JSON, CLI, bindings dispatch (Enter/Esc already work).

**Non-Goals:**

- Focused panel views / Tab cycling, presets, persisted config, compat mode (next roadmap changes).
- Mouse behaviour, new data surfaces, process-tree views.
- Changing the stacked (narrow) layout: it already fills exactly via the process panel absorbing slack.

## Decisions

### D1. Gauge column: `clamp(width / 3, 50, 100)`

The left column width becomes `clamp(width / 3, 50, 100)`. At 110 columns the minimum (50) still holds; at 180 the gauges get 60; at 240, 80; from 300, the 100 cap. 100 is chosen because the interior (96) is exactly the width tier where the network panel shows IPv6 and comfortably above the ~75-cell tier where disk rates fit — the wide terminal finally shows what narrow ones drop.

- Why: the split must stay proportional or the gauges starve; 100 keeps the process table (which only needs ~112 content columns for its widest column set, and stretches only the command field beyond that) dominant.
- Alternatives rejected: `width / 2` (the process table at 180 would drop to 90 content cells and lose columns); no cap (a 400-column terminal gives the gauges 133 cells of mostly-empty boxes).

### D2. Leftover: cap every card, then a canvas region

The post-sacrifice leftover block distributes the remainder in the existing preference order (sensors → gpu → net → disk → mem) but each card only up to its existing max (`sensors_max`, `gpu_max`, `net_max`, `disk_max`, `kMemMax`). Whatever remains becomes a new `PanelId::Canvas` region at the bottom of the left column whose renderer draws nothing — the background fill from `Frame` construction shows through.

- Why: a bordered box of blank rows reads as a broken panel; plain canvas reads as "the gauges end here". The regions still tile, so the invariant test needs no exception.
- Alternatives rejected: relaxing the tiling invariant (loses the strongest layout guarantee); letting net/disk grow unbounded (the current defect); moving cards to the right column (changes the panel hierarchy users know).

### D3. `PanelId::Canvas` is not a panel

Canvas joins the `PanelId` enum but gets **no** `kPanelSpecs` row: it is not focusable, never appears in the footer's hidden list, and is never named. `build_dashboard` handles it with a `break` (draw nothing).

- Why: the footer hidden list names data panels a user might miss; canvas is deliberate emptiness, not hidden data.
- Alternatives rejected: reusing the sensors region with a transparent renderer (confuses hit-testing and hidden naming).

### D4. Filter prompt lives in the footer

When `state.mode == "filter"`, the footer's hint area becomes `filter: <text>_ · Enter apply · Esc cancel` (fitted to width; the text is the live `state.filter`). The status segments (paused, stale, theme, hidden, focus) stay. In normal mode the footer is unchanged. ASCII mode uses the same shapes (all-ASCII already).

- Why: the footer is the one band visible in every mode except detail/help; replacing the hint (whose keys are meaningless mid-typing) with the prompt reuses the exact space the user is looking at.
- Alternatives rejected: a header segment (the header is dense and truncates); a separate prompt row (steals a data row); rendering the prompt inside the process panel (the filter applies there but the field is global).

### D5. Active filter named on the process badge

The process badge composes `filter: <text>` as its last segment when `state.filter` is non-empty and the mode is not filter: `447 procs (+12 dropped) 5s · filter: nginx`. The existing badge-width guard drops it first if the panel is too narrow (badge is auxiliary; the no-match state still names the filter in the table body).

- Why: an accepted filter silently narrowing the list is the "stuck" feeling; naming it on the panel it acts on makes clearing discoverable (re-open `/`, erase, Enter).
- Alternatives rejected: a footer segment (footer already carries status and would truncate on narrow terminals); colour-only marking (violates the no-colour-alone rule).

### D6. Esc and Enter keep their meanings; `q` stays text

No dispatch change. Esc cancels (flushes within 25 ms + one poll tick — measured working), Enter accepts, `q` types into the field. The prompt now *shows* the exit keys, which is the discoverability fix; hijacking `q` would break filters containing the letter.

- Alternatives rejected: `q`-cancels (breaks `qemu`, `sqlite3`, …); `q`-accepts (the user's muscle memory still lands in the field with no exit).

### D7. Help text

The filter binding's help string in `kTable` becomes "filter processes (Enter apply, Esc cancel)" so the help view names the exit keys, satisfying the help-lists-them scenario without a new binding row.

### D8. No model, JSON or CLI changes

`DashboardState` already carries `mode` and `filter`; the footer and process panel already receive it. `docs/json-schema.md` is untouched.

## Low-level design

### Planner (wide layout)

```cpp
constexpr int kGaugeMin = 50;
constexpr int kGaugeMax = 100;
const int left_w = std::clamp(width / 3, kGaugeMin, kGaugeMax);
```

Leftover block replacement:

```cpp
if (const int leftover = left.h - left_total(); leftover > 0) {
  // Preference order unchanged; every card capped at its existing max.
  const auto absorb = [&](int& card, int max) {
    const int grow = std::min(leftover_pending, std::max(0, max - card));
    card += grow; leftover_pending -= grow;
  };
  int pending = leftover;
  if (show_sensors) absorb(sensors_height, sensors_max);
  if (pending > 0 && show_gpu) absorb(gpu_height, gpu_max);
  if (pending > 0 && net_mode == PanelMode::Full) absorb(net_full, net_max);
  if (pending > 0 && disk_mode == PanelMode::Full) absorb(disk_full, disk_max);
  if (pending > 0) absorb(mem_height, kMemMax);
  if (pending > 0) canvas_height = pending;  // plain background, no border
}
```

`canvas_height > 0` appends a `PanelId::Canvas` region spec after the cards; the `-1` filler spec is then only needed for degenerate zero cases. In the stacked layout nothing changes (the process panel absorbs all slack).

### Renderer

```cpp
case PanelId::Canvas: break;  // deliberate emptiness: no border, no title, no text
```

Process badge (in `process_panel`):

```cpp
if (!state.filter.empty()) badge += std::format(" \u00b7 filter: {}", state.filter);
```

Footer hint (in `footer`):

```cpp
if (state.mode == "filter") {
  hint = std::format("filter: {}_ \u00b7 Enter apply \u00b7 Esc cancel", state.filter);
} else if (box.w >= 110) { ... existing wide hint ... } else { ... existing short hint ... }
```

The prompt text is `fit()`-ted with the rest of the left footer segment; the clock keeps its reserved right slot.

### Patterns

- **Table-driven registry**: canvas intentionally stays out of `kPanelSpecs` (identity without behaviour).
- **Presenter / pure function**: prompt, badge and canvas are pure render decisions from `DashboardState`/`LayoutPlan`.
- **Honest emptiness**: canvas is the first deliberately blank region; the invariant "regions tile" is preserved, and "no fake data" is preserved because the blank strip asserts nothing.

## Edge-case matrix

| Case | Expected behaviour | Test |
|---|---|---|
| 110×24 (minimum wide) | Gauge column 50 as today; process column 60 | unit |
| 180×50 | Gauge column 60; no card over its max; remainder is canvas | golden |
| 240×60 | Gauge column 80; disk rates fit; remainder canvas | golden |
| 300×80 | Gauge column capped at 100; IPv6 column present | golden |
| 1 interface, tall column | NET keeps ≤ `net_max` rows; canvas absorbs the rest | unit |
| Sensors + GPU speaking | Filler order sensors → gpu → capped; canvas last | unit |
| Regions tile with canvas | Invariant holds at 60×10, 80×24, 120×40, 180×50, 240×60, 318×80 | unit |
| Canvas not in footer hidden list | Never named; not focusable; hit-testing unaffected | unit |
| Filter prompt while typing | `filter: zzzz_ · Enter apply · Esc cancel` visible in footer | unit + pty |
| Prompt disappears on Enter/Esc | Footer back to hints | pty |
| `q` typed in filter | Field gains `q`, app keeps running (qemu case) | unit |
| Esc cancels | Filter text restored to pre-open value | unit (existing) + pty |
| Accepted filter named in badge | `100 procs · filter: nginx` on the process title | unit |
| Empty filter | No badge segment, no prompt | unit |
| Narrow process panel | Badge truncated by the existing width guard; no-match text still names the filter | unit |
| ASCII mode | Prompt and badge all-ASCII (`·` → ascii separator already handled by `joined`) | golden |
| Footer clock | Keeps its right slot with the prompt present | unit |

## Risks / Trade-offs

- **Wider gauge column changes golden frames** → all wide golden frames are re-pinned; the smoke's 80×24/60×10 assertions are untouched (below the wide threshold).
- **Canvas rows may look like a gap** → preferable to a stretched box; the alternative (more data surfaces) belongs to future changes.
- **Footer prompt truncation on narrow terminals** → filter mode can only be entered at ≥60 columns; the prompt fits because it replaces the longer hint line, and `fit` guarantees no overflow.
- **`q`-stays-text may disappoint the user's habit** → the prompt shows `Esc cancel` on screen; the alternative breaks `q`-containing filters.

## Migration Plan

- Planner changes first with invariant tests, then canvas region, then prompt + badge, then docs.
- Rollback is a revert; no persisted state, flags or contracts change.

## Open Questions

- Exact cap (100) and split divisor (3) are tunable after seeing real frames; the spec requires growth-with-width and capped cards, not specific numbers.
