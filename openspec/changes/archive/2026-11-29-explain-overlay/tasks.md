# Tasks

## 1. Pure overlay content

- [x] 1.1 Add `std::string explain_text(const Snapshot&)` to `src/render/dashboard.{hpp,cpp}`: one block per section (system, cpu, memory, disks, network, processes, gpu, sensors, environment) with a current/absent/down status line plus indented detail lines — source attempted and reason for absent sections (via `to_string(Availability)`), `down since <clock> (<reason>)` for failing sections, slow tier ages (`processes_age`, `sensors_age`), the sampling window, and gap lines for mounts/interfaces without a rate window, unreadable or out-of-cpuset cores (explicit count), the frequency source and its reason, and the dropped-process count. Verify: `tests/test_explain.cpp` — healthy snapshot shows `current` and the window; absent sections name reason and source with the exact `info --explain` strings; failing names since and why; stale tiers state their age; rate-window gaps and cpuset counts named; ASCII mode survives.
- [x] 1.2 Give the scrollable overlay panel a title parameter so help keeps ` KEYS ` and explain renders ` EXPLAIN `. Verify: existing help tests stay green; new test asserts the EXPLAIN title.

## 2. Interaction

- [x] 2.1 Add `Mode::Explain`, `ExplainOpen`/`ExplainClose` actions, the `e` binding (Normal mode, help text "explain this snapshot's availability"), Esc/`q` close, and scroll routing inside the overlay (`scroll_active` allowlist gains Explain; `g`/`G` bounds). Verify: `tests/test_input.cpp` — e opens, Esc and q close, j/k/d/u/g/G scroll, other keys inert, help lists `e`, zoom persists beneath.
- [x] 2.2 Thread the overlay through rendering: `DashboardState` gains `explain` (string view) and mode `"explain"`; `build_dashboard` renders the overlay beside the help branch; `to_dashboard_state` maps the mode and builds the view from `explain_text(shown)`. Verify: `tests/test_dashboard.cpp` — overlay replaces panels, header and footer stay, content matches the passed snapshot, scroll hint appears; `tests/test_availability_matrix.cpp` stays green.

## 3. Footer and docs

- [x] 3.1 Update the footer hints: wide gains `e explain` (drops `r reverse`), narrow gains `e explain`, `? help` stays last on both. Verify: footer test at 60 and 110 columns shows the explain key and an intact `? help`.
- [x] 3.2 Docs: README keys table gains `e`, a paragraph on the overlay beside the filter/zoom paragraphs; `docs/verification.md` counts updated. Verify: README wording matches `--help` and the help view; counts match the suite.

## 4. End-to-end verification

- [x] 4.1 Extend `tests/monitor_smoke.py`: press `e` on the pty — EXPLAIN overlay replaces panels, header/footer stay, Esc restores; host-conditional content assertions derived from `vitals info --only` (e.g. a section that reports absent on this host is named with its reason in the overlay); paused-then-explain shows the frozen story. Verify: smoke passes on dev and release binaries with the new checks and no regressions.
- [x] 4.2 Run the full verification matrix (`tests/ci_matrix.sh all`) with `VITALS_SANITIZER_LIB_DIR` set so ASan, UBSan and TSan actually run — no FAIL rows; then strict-validate the change. Verify: matrix summary clean; `openspec validate explain-overlay --type change --strict` passes.
