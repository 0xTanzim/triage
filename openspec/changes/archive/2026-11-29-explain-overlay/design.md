# Design

## Context

Everything the overlay states already lives in the model: `Metric<T>` carries
`why()` and `source()`; `Snapshot` carries `failing` (name, reason, since),
`processes_age`, `sensors_age`, `window`, and per-sample caveats
(`frequency_why`, `cpuset_known`, per-core `percent`/`in_cpuset`,
`rx_bps`/`tx_bps` optionals, `ProcessSummary::dropped`). `to_string(Availability)`
is the shared reason vocabulary `info --explain` prints. The dashboard already
has two modal full-screen overlays (help, core detail) with the exact shape
this needs: mode-scoped input, header/footer stay, scrollable interior. The
keys `e`, `E` are unbound; `q`, Esc, `j k d u g G` behaviour inside modal
overlays is established by Help mode.

## Goals / Non-Goals

**Goals:**
- One pure function turns a snapshot into the overlay's lines; the overlay is
  a renderer over it, so the whole content matrix is table-testable.
- The reason vocabulary, the down-since shape and the age shape reuse the
  exact strings the panels and `info --explain` already print — one honesty
  dictionary, not a second dialect.
- The overlay explains the snapshot actually on screen, so it is correct under
  pause and under sampler lag.

**Non-Goals:**
- No per-panel scoping (`e` shows every section; focusing first adds wiring
  without changing what can be said).
- No new collection, sources, flags, JSON keys or config keys.
- No cross-tick memory: the overlay states this snapshot's story only.

## Decisions

### D1 — `explain_text(const Snapshot&)` is pure and lives in render

`src/render/dashboard.{hpp,cpp}` gains
`std::string explain_text(const Snapshot& snapshot, bool ascii)` — one line per
claim,
built only from the snapshot, no clock, no I/O, exactly like the rest of the
renderer. The monitor builds the string from the shown snapshot each redraw
and passes it through a new `DashboardState::explain` (`std::string_view`,
same lifetime discipline as `state.help`: the string lives in the monitor's
frame buffer for the redraw, and the view is consumed within it). Building
per redraw is right because the content changes with every sample; the cost
is a few hundred bytes of formatting at redraw speed, far below the frame
budget.

Per-section block layout: a header line `cpu — current`, `sensors — absent`,
`network — down` followed by indented detail lines (source attempted, down
since, age, gaps). Healthy sections are listed too: "current" is a claim worth
seeing next to its neighbours, and the sampling window belongs to everyone.

### D2 — Mode::Explain reuses the Help overlay machinery

`Mode::Explain` in the mode enum; `e` binds to a new `ExplainOpen` action
(Normal mode only), Esc and `q` close it (the same overlay-close keys Help
uses), and the scroll actions route to `scroll_by` exactly as they do in Help
— `scroll_active`'s allowlist gains `Mode::Explain`. `DashboardState::mode`
gains `"explain"`, and `build_dashboard` gains a branch beside `"help"` that
renders the same scrollable panel. `help_panel` takes a title parameter
(help keeps ` KEYS `, explain gets ` EXPLAIN `) rather than duplicating the
renderer — one scrollable-text implementation, two users.

Esc ordering stays overlay-first: the existing `apply_escape` closes Detail,
then Filter, then Help, then unzooms; Explain joins the overlay group, so
zoom persists beneath exactly as it does under help.

### D3 — The footer hint advertises the key

The wide hint becomes `q quit · p pause · e explain · / filter · s sort · t
theme · ? help` (dropping `r reverse`, which stays in the help view) and the
narrow hint becomes `q quit · e explain · / filter · t theme · ? help`. Both
keep `? help` last so truncation on small widths hides the least useful item,
never the help key. Verified against the footer width math at 60 columns with
a long status prefix.

### D4 — The honesty dictionary is shared, not paraphrased

Absence lines use `to_string(Availability)` plus `format_clock`/`format_duration`
— the same primitives `render_info` and the panels' `unavailable_text` use —
so a reason reads identically in all three faces. The gap lines mirror the
panel badges' exact shapes (`+N dropped`, `out` for cpuset exclusions) with
the count made explicit.

## Risks / Trade-offs

- [Overlay length at small sizes] → it scrolls; the `1-N of M` hint row is
  the existing, tested mechanism.
- [`DashboardState::explain` is a view — dangling risk] → same pattern as
  `state.help`, which already has a static_assert guard and an ASan history;
  the monitor binds the view to a string it owns for the redraw.
- [Hint truncation at narrow widths] → `? help` stays last; the smoke asserts
  the hint on 60 and 110 column sessions.
- [Content drift from `info --explain`] → the shared primitives make drift
  structural, and the pure-function tests assert the exact reason/source
  strings against the fake snapshot matrix.

## Migration Plan

No data, CLI or config changes; the feature ships behind an unbound key and a
new overlay. Rollback is reverting the commit. Default dashboard layout and
all existing smoke checks are unchanged.

## Open Questions

None — the spec scenarios fix the observable behaviour.
