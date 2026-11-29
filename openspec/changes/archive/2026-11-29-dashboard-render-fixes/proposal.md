# Proposal

## Why

A pty-based UX audit of the real binary (35 screen captures across sizes, themes
and overlays, plus a full renderer read) found two defects that make the
dashboard lie about itself:

1. **The help, explain and core-detail overlays do not clear their interior.**
   They draw their box and lines over the live panels, so panel text, borders
   and sparklines show through the "replaced" view ("435 procs 1s" and process
   rows inside the KEYS list; a garbled header inside the core detail). The
   spec already says an overlay replaces the data panels; the renderer does not
   deliver it.
2. **At 80–100 columns the CPU panel shows zero cores** ("0/8 shown", printed
   twice) because the height-sacrifice loop spends the CPU budget before disk
   and network collapse. The product's own spec mandates heat-strip-or-better
   representation at 80×24, and the well-tested heat-strip code exists — it is
   simply never reached.

Both are user-visible on the most common terminal sizes and both are
conformance failures, not taste. The same audit surfaced three small honesty
blemishes in the same render paths: a sensors card with a blank interior row
(the planner counts stopped fans the panel deliberately skips), per-core bars
that render blank for an 8–12% load right next to the printed number, and a
help view that lists alias keys twice and mixes modes without grouping.

## What Changes

- **Overlay interiors are cleared** before drawing: help, explain and the
  per-core detail replace the panels completely — no content shows through at
  any size or glyph mode, including underneath zoom, pause, a filter and a
  panel selection.
- **CPU core representation is rebalanced**: at 80–100 columns every core
  renders as a cell or heat-strip glyph (as the spec already requires); disk
  and network compact before CPU rows are spent, and the CPU budget never falls
  below the heat tier while the process table still has rows to give. When even
  the heat strip cannot fit, the summary keeps its explicit count, printed
  once, and names the key that opens the per-core detail view.
- **The duplicated shown-count is deduplicated**: the title badge and the
  summary row no longer both print `0/8 shown`.
- **Bars never disagree with their printed value**: any nonzero value renders
  at least one filled cell when a track fits; exactly zero renders none.
- **The sensors card height matches what it renders**: stopped fans are not
  counted into the card's row budget, so no bordered card carries a blank
  interior row.
- **The help view lists each action once, grouped by mode**: alias keys
  (`Enter` for CR/LF, both backspace bytes) collapse to one row per action and
  filter/overlay keys are grouped under their mode instead of interleaved.
- Footer hint priority, network interface grouping, GPU model names, header
  enrichment and cross-face parity stay queued as the follow-up changes from
  the same audit.

## Capabilities

### New Capabilities

None — every requirement changed or added belongs to the capabilities that
already own dashboard interaction and terminal presentation.

### Modified Capabilities

- `live-monitoring`: the CPU core-visibility requirement gains the
  summary-affordance and single-count rules; keyboard/help control gains
  "each action once, grouped by mode"; a new requirement makes overlay
  replacement complete (interior cleared).
- `terminal-presentation`: layout adaptation gains the sensor-card
  row-accuracy scenario; a new requirement fixes bar/value agreement.

## Impact

- `src/render/dashboard.cpp`: `help_panel`/`detail_panel` interior fills;
  `plan_layout` narrow-path sacrifice order and CPU budget floor; cpu panel
  badge vs summary count; sensor row budget; summary affordance line.
- `src/render/frame.cpp`: bar fill quantization (minimum one cell for any
  nonzero fraction, exact zero stays empty).
- `src/app/bindings.hpp`: help text builder groups by mode and dedupes aliases.
- Tests: frame-level overlay-clear assertions, layout re-baselines across
  60×14/72/80×24/100×24/109×24/110×24/120×40/200×52 including 256-core and
  sparse-topology fixtures, bar quantization table, help dedupe, pty smoke
  bleed and core-coverage assertions.
- No CLI, config, JSON or sampling changes; honesty guarantees unchanged
  (absent is still never zero; the summary still states any hidden count).
