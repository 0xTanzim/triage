# Tasks

## 1. Overlay completeness (P1)

- [x] 1.1 Fill the interior in `help_panel` and `detail_panel` with the dashboard canvas style before drawing, so help, explain and the per-core detail never show panel content through. Verify: `tests/test_dashboard.cpp` — a busy snapshot at 100×24 and 120×40 renders overlay interiors (help, explain, detail) containing only overlay text plus header/footer, with no panel tokens (`procs`, `GiB`, process rows); tiny boxes (w≤2/h≤2) skip safely; zoom and pause beneath the overlay are preserved on close; ASCII mode holds.
- [x] 1.2 Bar quantization in `src/render/frame.cpp`: nonzero fraction yields at least one filled cell, exact zero yields none. Verify: `tests/test_render.cpp` table — 0%, 1%, 8%, 50%, 100% at track widths 4 and 11, Unicode and ASCII fills; existing contrast/geometry tests stay green.

## 2. CPU core representation (P1, spec conformance)

- [x] 2.1 Reorder the narrow sacrifice steps and floor the CPU budget: disk and network collapse before CPU rows are spent, and the CPU never shrinks below the heat strip while the process table still has rows; the wide path is untouched. Verify: `tests/test_dashboard.cpp` layout matrix — 60×14, 72, 80×24, 100×24, 109×24, 110×24, 120×40, 200×52 × fixtures 8/32/128/256 cores, sparse numbering, cpuset and unreadable rates: every size either shows every core as cells/heat, or states the hidden count; regions still tile; sacrifice order names only rendered-away panels.
- [x] 2.2 Count once and name the way out: the title badge no longer duplicates `x/y shown`; the summary row owns the single count and, when `hidden > 0` and width permits, appends the per-core detail affordance. Verify: `tests/test_dashboard.cpp` — badge/summary assertions at 80×24; affordance appears at 80 cols, is dropped (not truncated) where it cannot fit; Enter from the summary still opens the detail.

## 3. Card and help fidelity (P3)

- [x] 3.1 Sensors row budget counts only rows the card renders (stopped fans excluded, matching the panel's filter). Verify: `tests/test_dashboard.cpp` — stopped-only, mixed and no-fan fixtures at 200×52 and 120×40: no blank interior row, card height equals content rows, absorber behaviour intact.
- [x] 3.2 Help view: one row per action per mode, alias keys collapsed, mode groups, no duplicated interior `KEYS` heading. Verify: `tests/test_dashboard.cpp` — help text contains each action once, filter rows keep their exact strings, groups present; `tests/test_input.cpp` help assertions updated; pty smoke paging still reaches the final rows.

## 4. End-to-end verification

- [x] 4.1 Extend `tests/monitor_smoke.py`: bleed assertions (no `procs`/`GiB`/process-row tokens inside KEYS/EXPLAIN/CORES at 100×24 and 120×40), 80×24 shows every core (cells or heat glyphs for the host's core count), 200×52 sensor card has no blank interior row, ASCII overlay pass. Verify: smoke passes on dev and release binaries with no regressions in the existing 105 checks (re-baselined where the layout intentionally changed).
- [x] 4.2 Full verification matrix with `VITALS_SANITIZER_LIB_DIR` set (ASan, UBSan, TSan actually run), strict and fallbacks builds, containers; then strict-validate the change. Verify: no FAIL rows; `openspec validate dashboard-render-fixes --type change --strict` passes.
- [x] 4.3 Docs: README notes the corrected core representation and overlay behaviour where the dashboard paragraph describes them; `docs/verification.md` counts updated; record the audit-driven defects in the defects section. Verify: README/testing counts match the suite; wording matches the rendered behaviour.
