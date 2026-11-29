# Design

## Context

The frame is composed by `build_dashboard`: the planner's regions draw every
panel first, then the help/explain/detail branches overpaint the interior.
`help_panel` (used by help and explain) and `detail_panel` draw their border
and text lines but never fill the interior, so cells not written keep panel
content — the diff renderer then paints exactly that mixed frame. The zoom
path is clean because `plan_layout` returns a one-region plan instead of
overpainting; that is the mechanism the overlays need.

The narrow layout's sacrifice loop shrinks the CPU budget toward a process
target before disk/network collapse, so at 80–100 columns the budget reaches
zero content rows and `choose_cpu_layout` lands on the summary tier with
`hidden == cores.size()` — even though the heat strip (one glyph row) exists
and would fit once disk/net are compact. The badge and summary row both print
the shown count. Bars quantise with `lround(fraction*length)`, so a 4-cell
track loses every load below 12.5%. The sensors row budget counts stopped fans
the panel skips. The help text builder walks raw table rows, so alias keys and
other modes' rows repeat.

## Goals / Non-Goals

**Goals:**
- Every reading surface (help, explain, detail) is complete on its own: the
  user never has to disentangle overlay lines from live data.
- Every supported size lands on the best available core representation the
  spec already promises, and the summary is a named dead end with a way out.
- The render paths stop disagreeing with their printed values (counts, bars,
  card heights).

**Non-Goals:**
- Footer hint priority, network interface grouping, GPU model names, header
  enrichment, cross-face parity — queued as the follow-up changes from the
  same audit.
- The wide-layout shrink path (110+ columns shows every core today; leaving it
  untouched bounds the blast radius).
- No new keys, flags, config, JSON fields or sampling changes.

## Decisions

### D1 — Clear the overlay interior, don't reinvent composition

`help_panel` and `detail_panel` fill their interior with the dashboard canvas
style (`Style{ColorRole::Default}`, the same one `build_dashboard` uses for the
frame fill) before drawing the border and lines. One mechanism covers help,
explain and detail; the too-small path is unreachable for overlays because
`build_dashboard` returns the message before any overlay branch. Edge cases
pinned by tests: interior degenerating at tiny sizes (skip the fill when
`w ≤ 2` or `h ≤ 2`), zoom and pause beneath the overlay (the plan still places
header/footer first/last; closing restores the same plan), `--only`
selections, ASCII glyphs, and the detail overlay's own hint row.

### D2 — Reorder the narrow sacrifice steps and floor the CPU at the heat tier

New documented narrow order: context strips → **disk and network collapse to
their summary rows** → CPU shrinks Cells→Heat and never below the heat strip
while the process table still has rows → swap row drops → process table gives
way → CPU may fall to Summary and disk/net hide. Rationale: the previous order
spent the CPU budget to protect panels that were themselves about to collapse;
compacting the one-row summaries first buys the heat strip its row. The ladder
(`choose_cpu_layout`) still decides feasibility: 256 cores cannot fit as
glyphs, so the summary stays reachable — with the affordance of D3, it is an
honest fallback rather than a silent dead end. The wide path is untouched.

### D3 — One owner per count; the summary names the way out

The title badge shows the tier age (existing behaviour) or the static core
count; the summary content row owns the single `x/y shown` count. When
`hidden > 0` and the width permits it (fit check, never truncating the honest
numbers), the summary appends the affordance naming the per-core detail key —
the overlay that already exists and works from every fallback tier.

### D4 — Card budgets count what the card renders

The sensors row budget counts temperatures, running fans (`rpm > 0`, exactly
the panel's own filter) and the battery row. A card that deliberately skips a
stopped fan must not reserve a row for it; the wide layout's absorber then
cannot grow the card past its content.

### D5 — Bars: nonzero is never empty

`Frame::bar` fills `fraction <= 0 ? 0 : clamp(lround(fraction * length), 1,
length)` cells. Exact zero stays empty — the honesty rule is about zero, not
about small values; 8% on a four-cell track shows one cell next to "8%". The
same expression covers ASCII mode because both modes share the fill path.

### D6 — Help groups by mode and collapses aliases

`help_text()` emits one row per action per mode: alias keys (CR/LF for apply,
127/8 for backspace) collapse to the canonical key name, rows are grouped under
`NORMAL`, `FILTER`, `HELP`, `EXPLAIN`, `DETAIL` headings, and the duplicated
interior `KEYS` heading is dropped because the panel border already titles the
view. Edge cases: every action still appears exactly once (the requirement's
"every key the dashboard responds to" holds — both alias bytes still work),
the filter-mode rows keep their exact help strings (smoke asserts them), and
the pty smoke's paging still reaches the final rows.

## Risks / Trade-offs

- [Layout re-baseline touches many pinned expectations] → re-baseline the
  matrix deliberately (60×14, 72, 80×24, 100×24, 109×24, 110×24, 120×40,
  200×52; 8/32/128/256-core, sparse-topology and cpuset fixtures) and review
  each change rather than updating totals.
- [The 110-column wide threshold remains a cliff] → core visibility becomes
  consistent across 80–109 once the rebalance lands; the layout style still
  flips at 110 by design. Recorded, not changed.
- [Overlay fill could hide a real panel bug] → frame-level tests assert the
  overlay's own content plus canvas emptiness, not merely "no crash"; the pty
  smoke asserts no dashboard tokens inside the boxes.
- [Bar minimum cell could misstate a tiny-but-nonzero load] → the cell means
  "nonzero", the printed value stays exact; the requirement says exactly that.

## Migration Plan

UI-only; no data, CLI or config changes. Rollback is reverting the commit. The
spec change strengthens conformance (80×24 heat representation was already
required) rather than loosening it.

## Open Questions

None — the spec scenarios fix the observable behaviour for every decision.
