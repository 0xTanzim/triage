# AI Coding Agent Implementation Guide

Use this folder as the single source of truth to refactor and replace the legacy TUI implementation:

1. **`specs/PRD.md`** — Full functional requirements, capability probe rules, diagnostic thresholds, and performance budgets (`<0.5%` CPU, `<15 MB` RSS, zero `fork/exec`).
2. **`specs/UX_ARCHITECTURE_SPEC.md`** — Exact 4-tier luminance palette, `XL/MD/SM/XS` breakpoint matrix, 3-tier high-core-count CPU widget, zero-conflict unified keymap FSM, and hand-rolled C++20 double-buffered cell renderer layout (`DEC Mode 2026`).
3. **`prototype/index.html` + `styles.css` + `app.js`** — Interactive reference implementation demonstrating exact layout proportions, focus rings, dynamic context footer, and overload triage UX.
4. **`NAME_SUGGESTIONS.md`** — Candidate CLI names (`triage`, `kmon`, `ward`, `syspulse`, `vex`) to replace `vitals`.

## Suggested Refactor Order for the Agent
1. Replace the old monolithic UI loop with `render/screen_buf` (2D cell grid + differential ANSI emitter with `\x1b[?2026h` synchronized output).
2. Implement `core/capabilities` + `collectors/scheduler` (tiered `1s`/`2s`/`5s` background workers with `200ms` timeout and atomic `SystemSnapshot` swap).
3. Build `input/fsm` with the zero-conflict unified keymap (`Tab`/`g`-jump, `Arrows`/`hjkl`, `[/]`, `/`, `:`, `Esc`).
4. Implement the 4 responsive breakpoints (`XL`, `MD`, `SM`, `XS`), 3-tier CPU widget, deduplicated Storage/Network panels, and Workload lenses (`Apps`, `Containers`, `Ports`, `Tree`).
5. Wire `core/diagnostics` (PSI + Swap + `D`-state + Thermal banner, `[f] focus culprit`, and offline `e` Explain drawer).
